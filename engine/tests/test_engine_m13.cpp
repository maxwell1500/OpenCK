// Standalone M13 test (no QtTest): TES3 DIAL/INFO/SCVR parsing and lazy INFO indexing,
// dialogue condition filtering, clickable topics/greeting formatting, journal save/load,
// NPC_ AI packages + exterior navmesh rebuild/wander, and conditional licensed Morrowind
// dialogue smoke coverage.
#include "game/DialogueSystem.hpp"
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

using namespace openck;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                                              \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const double a_ = double(actual);                                                                              \
        const double e_ = double(expected);                                                                            \
        if (!(std::fabs(a_ - e_) <= double(tol))) {                                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

double WorkingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ContainsCI(const std::string &text, const std::string &needle)
{
    return LowerAscii(text).find(LowerAscii(needle)) != std::string::npos;
}

bool ContainsStringCI(const std::vector<std::string> &values, const std::string &needle)
{
    for (const std::string &value : values) {
        if (LowerAscii(value) == LowerAscii(needle))
            return true;
    }
    return false;
}

struct Bytes {
    std::vector<uint8_t> b;

    Bytes() = default;
    Bytes(size_t count, uint8_t value) : b(count, value) {}

    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Raw(const void *data, size_t size)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        b.insert(b.end(), p, p + size);
    }
    void Str(const std::string &s) { Raw(s.data(), s.size()); }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

bool WriteBytes(const std::filesystem::path &path, const std::vector<uint8_t> &bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::string ReadText(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// ---- TES3 ESM fixture helpers -------------------------------------------------

void AddTes3Sub(Bytes &record, const char *tag, const Bytes &payload)
{
    record.Str(std::string(tag, 4));
    record.U32(static_cast<uint32_t>(payload.b.size()));
    record.Append(payload);
}

void AddTes3Record(Bytes &out, const char *tag, const Bytes &payload)
{
    out.Str(std::string(tag, 4));
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(0);
    out.U32(0);
    out.Append(payload);
}

void AppendTes3Header(Bytes &out)
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(1.2f);
    hedr.U32(1);
    hedr.U32(0);
    AddTes3Sub(payload, "HEDR", hedr);
    AddTes3Record(out, "TES3", payload);
}

void AddZStringSub(Bytes &payload, const char *tag, const std::string &value)
{
    Bytes sub;
    sub.Str(value);
    sub.U8(0);
    AddTes3Sub(payload, tag, sub);
}

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z)
{
    Bytes ref;
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(ref, "FRMR", frmr);
    AddZStringSub(ref, "NAME", base);
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.Zeros(12);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

void AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
                       const std::vector<Bytes> &refs)
{
    Bytes cell;
    AddZStringSub(cell, "NAME", editorId);
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    for (const Bytes &ref : refs)
        cell.Append(ref);
    AddTes3Record(out, "CELL", cell);
}

void AddDialogueRecord(Bytes &out, const std::string &name, uint8_t type)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", name);
    Bytes data;
    data.U8(type);
    AddTes3Sub(payload, "DATA", data);
    AddTes3Record(out, "DIAL", payload);
}

struct CondSpec {
    std::string rule;
    bool isFloat = false;
    int32_t intValue = 0;
    float floatValue = 0.0f;
};

CondSpec IntCond(const std::string &rule, int32_t value)
{
    CondSpec c;
    c.rule = rule;
    c.intValue = value;
    return c;
}

CondSpec FloatCond(const std::string &rule, float value)
{
    CondSpec c;
    c.rule = rule;
    c.isFloat = true;
    c.floatValue = value;
    return c;
}

struct InfoSpec {
    std::string id;
    std::string prev;
    std::string next;
    int32_t type = 0;
    int32_t disposition = 0;
    int8_t rank = -1;
    int8_t gender = -1;
    int8_t pcRank = -1;
    std::string onam;
    std::string rnam;
    std::string cnam;
    std::string fnam;
    std::string anam;
    std::string dnam;
    std::string response;
    std::string script;
    std::vector<CondSpec> conditions;
    bool deleted = false;
};

void AddInfoRecord(Bytes &out, const InfoSpec &spec)
{
    Bytes payload;
    AddZStringSub(payload, "INAM", spec.id);
    AddZStringSub(payload, "PNAM", spec.prev);
    AddZStringSub(payload, "NNAM", spec.next);
    Bytes data;
    data.I32(spec.type);
    data.I32(spec.disposition);
    data.U8(static_cast<uint8_t>(spec.rank));
    data.U8(static_cast<uint8_t>(spec.gender));
    data.U8(static_cast<uint8_t>(spec.pcRank));
    data.U8(0);
    AddTes3Sub(payload, "DATA", data);
    if (!spec.onam.empty())
        AddZStringSub(payload, "ONAM", spec.onam);
    if (!spec.rnam.empty())
        AddZStringSub(payload, "RNAM", spec.rnam);
    if (!spec.cnam.empty())
        AddZStringSub(payload, "CNAM", spec.cnam);
    if (!spec.fnam.empty())
        AddZStringSub(payload, "FNAM", spec.fnam);
    if (!spec.anam.empty())
        AddZStringSub(payload, "ANAM", spec.anam);
    if (!spec.dnam.empty())
        AddZStringSub(payload, "DNAM", spec.dnam);
    AddZStringSub(payload, "NAME", spec.response);
    for (const CondSpec &cond : spec.conditions) {
        Bytes scvr;
        scvr.Str(cond.rule);
        scvr.U8(0);
        AddTes3Sub(payload, "SCVR", scvr);
        Bytes value;
        if (cond.isFloat)
            value.F32(cond.floatValue);
        else
            value.I32(cond.intValue);
        AddTes3Sub(payload, cond.isFloat ? "FLTV" : "INTV", value);
    }
    if (!spec.script.empty())
        AddZStringSub(payload, "BNAM", spec.script);
    if (spec.deleted) {
        Bytes deleted;
        deleted.U8(0);
        AddTes3Sub(payload, "DELE", deleted);
    }
    AddTes3Record(out, "INFO", payload);
}

void AddAiWanderSub(Bytes &npcPayload, int16_t distance, int16_t duration, uint8_t timeOfDay,
                    const uint8_t idle[8], uint8_t repeat, const std::string &cellName)
{
    Bytes sub;
    sub.U16(static_cast<uint16_t>(distance));
    sub.U16(static_cast<uint16_t>(duration));
    sub.U8(timeOfDay);
    sub.Raw(idle, 8);
    sub.U8(repeat);
    AddTes3Sub(npcPayload, "AI_W", sub);
    if (!cellName.empty())
        AddZStringSub(npcPayload, "CNDT", cellName);
}

void AddAiTravelSub(Bytes &npcPayload, float x, float y, float z, uint8_t repeat)
{
    Bytes sub;
    sub.F32(x);
    sub.F32(y);
    sub.F32(z);
    sub.U8(repeat);
    sub.Zeros(3);
    AddTes3Sub(npcPayload, "AI_T", sub);
}

void AddAiFollowSub(Bytes &npcPayload, float x, float y, float z, int16_t duration, const std::string &target,
                    uint8_t repeat)
{
    Bytes sub;
    sub.F32(x);
    sub.F32(y);
    sub.F32(z);
    sub.U16(static_cast<uint16_t>(duration));
    Bytes targetBytes(32, 0);
    const size_t copyLen = std::min<size_t>(target.size(), 31);
    std::memcpy(targetBytes.b.data(), target.data(), copyLen);
    sub.Append(targetBytes);
    sub.U8(repeat);
    sub.U8(0);
    AddTes3Sub(npcPayload, "AI_F", sub);
}

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

std::vector<uint8_t> BuildQuadNif4()
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-100, -100, 0, 100, -100, 0, 100, 100, 0, -100, 100, 0};
        for (float v : verts)
            data.F32(v);
        data.I32(1);
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        for (float v : normals)
            data.F32(v);
        data.F32(0);
        data.F32(0);
        data.F32(0);
        data.F32(10.0f);
        data.I32(0);
        data.U16(1);
        data.I32(1);
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        for (float v : uvs)
            data.F32(v);
        data.U16(2);
        data.U32(6);
        const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
        for (uint16_t i : idx)
            data.U16(i);
        data.U16(0);
        AddNif4String(out, "NiTriShapeData");
        out.Append(data);
    }
    {
        Bytes node;
        AddNif4String(node, "TestRoot");
        node.I32(-1);
        node.I32(-1);
        node.U16(0);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            node.F32(v);
        node.F32(1.0f);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        node.U32(0);
        node.I32(0);
        node.U32(1);
        node.I32(2);
        node.U32(0);
        AddNif4String(out, "NiNode");
        out.Append(node);
    }
    {
        Bytes shape;
        AddNif4String(shape, "TestShape");
        shape.I32(-1);
        shape.I32(-1);
        shape.U16(0);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            shape.F32(v);
        shape.F32(1.0f);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        shape.U32(0);
        shape.I32(0);
        shape.I32(0);
        shape.I32(-1);
        AddNif4String(out, "NiTriShape");
        out.Append(shape);
    }
    out.U32(1);
    out.I32(1);
    return out.b;
}

// Builds a synthetic ESM exercising DIAL/INFO/SCVR, NPC_ AI packages and dialogue flow.
Bytes BuildSyntheticDialogueEsm()
{
    Bytes esm;
    AppendTes3Header(esm);

    {
        Bytes floorPayload;
        AddZStringSub(floorPayload, "NAME", "FloorStat");
        AddZStringSub(floorPayload, "FNAM", "Floor");
        AddZStringSub(floorPayload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "STAT", floorPayload);
    }

    {
        // NPC_ with 52-byte NPDT, inventory and AI_W + CNDT, AI_T, AI_F subrecords.
        Bytes payload;
        AddZStringSub(payload, "NAME", "npc_publican");
        AddZStringSub(payload, "FNAM", "Drelas Publican");
        AddZStringSub(payload, "RNAM", "imperial");
        AddZStringSub(payload, "CNAM", "PublicanClass");
        AddZStringSub(payload, "ANAM", "Thieves Guild");
        AddZStringSub(payload, "SCRI", "PublicanScript");
        Bytes npdt;
        npdt.U16(12);
        npdt.Zeros(42);
        npdt.U8(60); // disposition @44
        npdt.U8(5);  // reputation @45
        npdt.U8(3);  // rank @46
        npdt.U8(0);
        npdt.I32(250); // gold @48
        AddTes3Sub(payload, "NPDT", npdt);
        Bytes flag;
        flag.U32(0);
        AddTes3Sub(payload, "FLAG", flag);
        Bytes npco;
        npco.I32(2);
        npco.Str("mug");
        npco.U8(0);
        AddTes3Sub(payload, "NPCO", npco);
        const uint8_t idle[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        AddAiWanderSub(payload, 500, 120, 3, idle, 1, "TestCell");
        AddAiTravelSub(payload, 100.0f, 200.0f, 0.0f, 0);
        AddAiFollowSub(payload, 50.0f, 0.0f, 0.0f, 60, "fargoth", 1);
        AddTes3Record(esm, "NPC_", payload);
    }
    {
        // NPC_ with 12-byte short NPDT and female flag.
        Bytes payload;
        AddZStringSub(payload, "NAME", "npc_innkeeper");
        AddZStringSub(payload, "FNAM", "Innkeeper");
        AddZStringSub(payload, "RNAM", "breton");
        AddZStringSub(payload, "CNAM", "InnkeeperClass");
        AddZStringSub(payload, "ANAM", "Thieves Guild");
        Bytes npdt;
        npdt.U16(4);
        npdt.U8(45); // disposition @2
        npdt.U8(2);  // reputation @3
        npdt.U8(1);  // rank @4
        npdt.Zeros(7);
        AddTes3Sub(payload, "NPDT", npdt);
        Bytes flag;
        flag.U32(1);
        AddTes3Sub(payload, "FLAG", flag);
        const uint8_t idle[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        AddAiWanderSub(payload, 1200, 60, 2, idle, 0, "");
        AddTes3Record(esm, "NPC_", payload);
    }

    // Greeting chain: greet_choice -> greet_male -> greet_generic (written out of chain order).
    AddDialogueRecord(esm, "Greeting", 2);
    {
        InfoSpec generic;
        generic.id = "greet_generic";
        generic.prev = "greet_male";
        generic.next = "";
        generic.onam = "npc_publican";
        generic.response = "Generic greeting.";
        AddInfoRecord(esm, generic);

        InfoSpec male;
        male.id = "greet_male";
        male.prev = "greet_choice";
        male.next = "greet_generic";
        male.disposition = 50;
        male.gender = 0;
        male.onam = "npc_publican";
        male.response = "Welcome to %cell, %PCName. I am %name the %class of the %faction.";
        male.script = "Journal \"test_quest\" 10\nAddTopic \"rumor\"";
        male.conditions = {IntCond("01480", 1), IntCond("01420", 100)};
        AddInfoRecord(esm, male);

        InfoSpec choice;
        choice.id = "greet_choice";
        choice.prev = "";
        choice.next = "greet_male";
        choice.onam = "npc_publican";
        choice.response = "Choice greeting.";
        choice.conditions = {IntCond("01500", 5)};
        AddInfoRecord(esm, choice);
    }

    AddDialogueRecord(esm, "rumor", 0);
    {
        InfoSpec low;
        low.id = "rumor_low";
        low.prev = "rumor_high";
        low.next = "";
        low.disposition = 20;
        low.response = "The rumor is true.";
        low.conditions = {IntCond("04JX3test_quest", 10)};
        AddInfoRecord(esm, low);

        InfoSpec high;
        high.id = "rumor_high";
        high.prev = "";
        high.next = "rumor_low";
        high.disposition = 80;
        high.response = "High disposition secret.";
        AddInfoRecord(esm, high);
    }

    AddDialogueRecord(esm, "advance", 0);
    {
        InfoSpec advance;
        advance.id = "advance_info";
        advance.onam = "npc_publican";
        advance.response = "Advancing the quest.";
        advance.script = "Journal \"test_quest\" 20";
        AddInfoRecord(esm, advance);
    }
    AddDialogueRecord(esm, "farewell", 0);
    {
        InfoSpec farewell;
        farewell.id = "farewell_info";
        farewell.response = "Safe travels.";
        farewell.script = "Goodbye";
        AddInfoRecord(esm, farewell);
    }
    AddDialogueRecord(esm, "unlock", 0);
    {
        InfoSpec unlock;
        unlock.id = "unlock_info";
        unlock.response = "Consider it unlocked.";
        unlock.script = "AddTopic \"rumor\"";
        AddInfoRecord(esm, unlock);
    }

    AddDialogueRecord(esm, "supplies", 0);
    {
        InfoSpec enough;
        enough.id = "supplies_2";
        enough.prev = "";
        enough.next = "supplies_any";
        enough.response = "You have enough potions.";
        enough.conditions = {IntCond("05IX3potion", 2)};
        AddInfoRecord(esm, enough);
        InfoSpec any;
        any.id = "supplies_any";
        any.prev = "supplies_2";
        any.next = "";
        any.response = "You need more potions.";
        any.conditions = {IntCond("05IX4potion", 2)};
        AddInfoRecord(esm, any);
    }

    AddDialogueRecord(esm, "bounty", 0);
    {
        InfoSpec dead;
        dead.id = "bounty_dead";
        dead.prev = "";
        dead.next = "bounty_alive";
        dead.response = "The bandit is dead.";
        dead.conditions = {IntCond("06DX3bandit", 1)};
        AddInfoRecord(esm, dead);
        InfoSpec alive;
        alive.id = "bounty_alive";
        alive.prev = "bounty_dead";
        alive.next = "";
        alive.response = "The bandit still lives.";
        alive.conditions = {IntCond("06DX4bandit", 1)};
        AddInfoRecord(esm, alive);
    }

    AddDialogueRecord(esm, "weather_talk", 0);
    {
        InfoSpec storm;
        storm.id = "weather_storm";
        storm.prev = "";
        storm.next = "weather_fair";
        storm.response = "Ash storm is coming.";
        storm.conditions = {IntCond("02lX3g_weather", 3)};
        AddInfoRecord(esm, storm);
        InfoSpec fair;
        fair.id = "weather_fair";
        fair.prev = "weather_storm";
        fair.next = "";
        fair.response = "The weather is fair.";
        fair.conditions = {IntCond("02lX4g_weather", 3)};
        AddInfoRecord(esm, fair);
    }

    AddDialogueRecord(esm, "random_talk", 0);
    {
        InfoSpec randInfo;
        randInfo.id = "random_info";
        randInfo.response = "Random 100 is fifty.";
        randInfo.conditions = {IntCond("02lX0Random100", 50)};
        AddInfoRecord(esm, randInfo);
    }

    AddDialogueRecord(esm, "level_talk", 0);
    {
        InfoSpec high;
        high.id = "level_high";
        high.response = "You are experienced.";
        high.conditions = {IntCond("01063", 5)};
        AddInfoRecord(esm, high);
        InfoSpec low;
        low.id = "level_low";
        low.response = "You are a novice.";
        low.conditions = {IntCond("01064", 5)};
        AddInfoRecord(esm, low);
    }

    AddDialogueRecord(esm, "not_all", 0);
    {
        InfoSpec notAll;
        notAll.id = "not_all_info";
        notAll.response = "All inverted filters pass.";
        notAll.conditions = {IntCond("07XX0other_npc", 0), IntCond("08FX0MagesGuild", 0),
                             IntCond("09CX0MageClass", 0), IntCond("0ARX0breton", 0),
                             IntCond("0BLX0Balmora", 0), IntCond("0ClX0localvar", 0)};
        AddInfoRecord(esm, notAll);
    }

    AddDialogueRecord(esm, "float_talk", 0);
    {
        InfoSpec floatInfo;
        floatInfo.id = "float_info";
        floatInfo.response = "Float condition passed.";
        floatInfo.conditions = {FloatCond("02fX3g_float", 2.5f)};
        AddInfoRecord(esm, floatInfo);
    }

    AddDialogueRecord(esm, "malformed_talk", 0);
    {
        InfoSpec malformed;
        malformed.id = "malformed_info";
        malformed.response = "Malformed rule ignored.";
        CondSpec bad;
        bad.rule = "0"; // too short: dropped by the original engine
        malformed.conditions = {bad};
        AddInfoRecord(esm, malformed);
    }

    AddDialogueRecord(esm, "deleted_talk", 0);
    {
        InfoSpec deleted;
        deleted.id = "deleted_info";
        deleted.response = "Should not appear.";
        deleted.deleted = true;
        AddInfoRecord(esm, deleted);
    }

    AddDialogueRecord(esm, "test_quest", 4);
    {
        InfoSpec stage10;
        stage10.id = "quest_stage_10";
        stage10.disposition = 10; // journal index in DATA[1]
        stage10.response = "You asked about the rumor.";
        AddInfoRecord(esm, stage10);
        InfoSpec stage20;
        stage20.id = "quest_stage_20";
        stage20.disposition = 20;
        stage20.response = "The rumor led to the cache.";
        AddInfoRecord(esm, stage20);
    }

    AddTes3CellRecord(esm, "TestCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3Ref(2, "npc_publican", 50, 0, 0),
                       MakeTes3Ref(3, "npc_innkeeper", 500, 0, 0)});
    return esm;
}

DialogueActor MakeActorFromEsm(const EsmPlugin &esm, const std::string &baseId, const std::string &refId)
{
    DialogueActor actor;
    actor.baseEditorId = baseId;
    actor.refEditorId = refId;
    const EsmObject *obj = esm.FindObjectByEditorId(baseId);
    if (obj != nullptr) {
        actor.baseEditorId = obj->editorId;
        actor.name = obj->fullName.empty() ? obj->editorId : obj->fullName;
        actor.raceEditorId = obj->raceEditorId;
        actor.classEditorId = obj->classEditorId;
        actor.factionEditorId = obj->factionEditorId;
        actor.scriptEditorId = obj->scriptEditorId;
        actor.female = obj->female;
        actor.disposition = obj->npcDisposition >= 0 ? obj->npcDisposition : 50;
        actor.rank = obj->npcRank;
        actor.level = obj->npcLevel;
    }
    if (actor.name.empty())
        actor.name = baseId;
    return actor;
}

DialogueWorldState MakeWorld(const std::string &cellName, const std::string &cellEditorId)
{
    DialogueWorldState world;
    world.activeCellName = cellName;
    world.activeCellEditorId = cellEditorId;
    world.playerName = "Outlander";
    world.playerRace = "imperial";
    world.playerClass = "Adventurer";
    world.playerLevel = 1;
    world.detected = true;
    world.playerClothingMod = 100;
    world.choice = -1;
    return world;
}

// ---- Tests --------------------------------------------------------------------

void TestSyntheticDialogueParsing(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "dialogue_synth";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));
    const Bytes esmBytes = BuildSyntheticDialogueEsm();
    const std::filesystem::path esmPath = dataDir / "dialogue.esm";
    CHECK(WriteBytes(esmPath, esmBytes.b));

    // In-memory Parse() inlines and orders every INFO chain.
    EsmPlugin parsed;
    std::string error;
    CHECK(EsmReader::Parse(esmBytes.b.data(), esmBytes.b.size(), parsed, error));
    if (error.empty()) {
        const EsmDialogue *greetingMem = parsed.FindDialogue("Greeting");
        CHECK(greetingMem != nullptr);
        if (greetingMem != nullptr) {
            CHECK(greetingMem->type == 2);
            CHECK(greetingMem->infos.size() == 3);
            if (greetingMem->infos.size() == 3) {
                CHECK(greetingMem->infos[0].id == "greet_choice");
                CHECK(greetingMem->infos[1].id == "greet_male");
                CHECK(greetingMem->infos[2].id == "greet_generic");
                CHECK(greetingMem->infos[1].conditions.size() == 2);
                if (greetingMem->infos[1].conditions.size() == 2) {
                    CHECK(greetingMem->infos[1].conditions[0].function == '1');
                    CHECK(greetingMem->infos[1].conditions[0].functionNumber == 48);
                    CHECK(greetingMem->infos[1].conditions[0].comparison == '0');
                    CHECK(greetingMem->infos[1].conditions[0].intValue == 1);
                    CHECK(greetingMem->infos[1].conditions[1].functionNumber == 42);
                }
                CHECK(greetingMem->infos[1].resultScript == "Journal \"test_quest\" 10\nAddTopic \"rumor\"");
                CHECK(greetingMem->infos[1].responseText.find("%cell") != std::string::npos);
            }
        }
        const EsmDialogue *questMem = parsed.FindDialogue("test_quest");
        CHECK(questMem != nullptr && questMem->type == 4 && questMem->infos.size() == 2);
        if (questMem != nullptr && questMem->infos.size() == 2) {
            CHECK(questMem->infos[0].disposition == 10);
            CHECK(questMem->infos[1].disposition == 20);
        }
        const EsmDialogue *floatMem = parsed.FindDialogue("float_talk");
        CHECK(floatMem != nullptr && !floatMem->infos.empty());
        if (floatMem != nullptr && !floatMem->infos.empty())
            CHECK(floatMem->infos[0].conditions[0].isFloat &&
                  std::fabs(floatMem->infos[0].conditions[0].floatValue - 2.5f) < 1e-4f);

        // NPC_ fields and AI package subrecords.
        const EsmObject *pub = parsed.FindObjectByEditorId("npc_publican");
        CHECK(pub != nullptr);
        if (pub != nullptr) {
            CHECK(pub->fullName == "Drelas Publican");
            CHECK(pub->raceEditorId == "imperial");
            CHECK(pub->classEditorId == "PublicanClass");
            CHECK(pub->factionEditorId == "Thieves Guild");
            CHECK(pub->scriptEditorId == "PublicanScript");
            CHECK(!pub->female);
            CHECK(pub->npcLevel == 12);
            CHECK(pub->npcDisposition == 60);
            CHECK(pub->npcRank == 3);
            CHECK(pub->inventory.size() == 1);
            if (pub->inventory.size() == 1) {
                CHECK(pub->inventory[0].count == 2);
                CHECK(pub->inventory[0].itemEditorId == "mug");
            }
            CHECK(pub->aiPackages.size() == 3);
            if (pub->aiPackages.size() == 3) {
                const EsmAiPackage &wander = pub->aiPackages[0];
                CHECK(wander.type == EsmAiPackage::Type::Wander);
                CHECK(wander.distance == 500);
                CHECK(wander.duration == 120);
                CHECK(wander.timeOfDay == 3);
                CHECK(wander.shouldRepeat == 1);
                CHECK(wander.idle[0] == 1 && wander.idle[7] == 8);
                CHECK(wander.cellName == "TestCell");

                const EsmAiPackage &travel = pub->aiPackages[1];
                CHECK(travel.type == EsmAiPackage::Type::Travel);
                CHECK_NEAR(travel.position.x, 100.0f, 1e-4);
                CHECK_NEAR(travel.position.y, 200.0f, 1e-4);
                CHECK(travel.shouldRepeat == 0);

                const EsmAiPackage &follow = pub->aiPackages[2];
                CHECK(follow.type == EsmAiPackage::Type::Follow);
                CHECK_NEAR(follow.position.x, 50.0f, 1e-4);
                CHECK(follow.duration == 60);
                CHECK(follow.targetEditorId == "fargoth");
                CHECK(follow.shouldRepeat == 1);
            }
        }
        const EsmObject *inn = parsed.FindObjectByEditorId("npc_innkeeper");
        CHECK(inn != nullptr);
        if (inn != nullptr) {
            CHECK(inn->female);
            CHECK(inn->npcLevel == 4);
            CHECK(inn->npcDisposition == 45);
            CHECK(inn->npcRank == 1);
            CHECK(inn->aiPackages.size() == 1);
            if (!inn->aiPackages.empty()) {
                CHECK(inn->aiPackages[0].type == EsmAiPackage::Type::Wander);
                CHECK(inn->aiPackages[0].distance == 1200);
                CHECK(inn->aiPackages[0].shouldRepeat == 0);
            }
        }
    }

    // File-backed LoadFile() indexes INFO payloads by offset; INFO structs stay empty until requested.
    EsmPlugin plugin;
    error.clear();
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    CHECK(plugin.sourcePath == esmPath.u8string());
    const EsmDialogue *rumor = plugin.FindDialogue("rumor");
    CHECK(rumor != nullptr);
    if (rumor != nullptr) {
        CHECK(rumor->type == 0);
        CHECK(rumor->infos.empty());
        CHECK(rumor->infoRefs.size() == 2);
        std::vector<EsmDialogueInfo> infos;
        error.clear();
        CHECK(EsmReader::LoadDialogueInfos(plugin, *rumor, infos, &error));
        CHECK(error.empty());
        CHECK(infos.size() == 2);
        if (infos.size() == 2) {
            CHECK(infos[0].id == "rumor_high");
            CHECK(infos[0].disposition == 80);
            CHECK(infos[1].id == "rumor_low");
            CHECK(infos[1].prev == "rumor_high");
            CHECK(infos[1].disposition == 20);
            CHECK(infos[1].conditions.size() == 1);
            if (!infos[1].conditions.empty()) {
                CHECK(infos[1].conditions[0].function == '4');
                CHECK(infos[1].conditions[0].variable == "test_quest");
                CHECK(infos[1].conditions[0].comparison == '3');
                CHECK(infos[1].conditions[0].intValue == 10);
            }
        }
        // Truncated / out-of-range INFO refs must fail cleanly.
        EsmPlugin badPlugin = plugin;
        badPlugin.dialogues[plugin.dialogueIndex.at("rumor")].infoRefs.push_back(EsmDialogueInfoRef{0, 4});
        std::vector<EsmDialogueInfo> badInfos;
        error.clear();
        CHECK(!EsmReader::LoadDialogueInfos(badPlugin, badPlugin.dialogues[plugin.dialogueIndex.at("rumor")],
                                            badInfos, &error));
        CHECK(!error.empty());
        EsmPlugin badOffset = plugin;
        badOffset.dialogues[plugin.dialogueIndex.at("rumor")].infoRefs[0].fileOffset = 0xFFFFFFFFFFull;
        error.clear();
        CHECK(!EsmReader::LoadDialogueInfos(badOffset, badOffset.dialogues[plugin.dialogueIndex.at("rumor")],
                                            badInfos, &error));
        CHECK(!error.empty());
    }

    // ParseDialogueInfo rejects truncated or malformed INFO records.
    {
        EsmDialogueInfo out;
        std::string parseError;
        CHECK(!EsmReader::ParseDialogueInfo(nullptr, 0, out, parseError));
        Bytes noData;
        AddZStringSub(noData, "INAM", "x");
        CHECK(!EsmReader::ParseDialogueInfo(noData.b.data(), noData.b.size(), out, parseError));
        Bytes shortData;
        AddZStringSub(shortData, "INAM", "x");
        Bytes data8(8, 0);
        AddTes3Sub(shortData, "DATA", data8);
        CHECK(!EsmReader::ParseDialogueInfo(shortData.b.data(), shortData.b.size(), out, parseError));

        Bytes data12(12, 0);
        Bytes danglingScvr;
        AddZStringSub(danglingScvr, "INAM", "x");
        AddTes3Sub(danglingScvr, "DATA", data12);
        AddZStringSub(danglingScvr, "SCVR", "01480");
        CHECK(!EsmReader::ParseDialogueInfo(danglingScvr.b.data(), danglingScvr.b.size(), out, parseError));

        Bytes orphanIntv;
        AddZStringSub(orphanIntv, "INAM", "x");
        AddTes3Sub(orphanIntv, "DATA", data12);
        Bytes intv;
        intv.I32(1);
        AddTes3Sub(orphanIntv, "INTV", intv);
        CHECK(!EsmReader::ParseDialogueInfo(orphanIntv.b.data(), orphanIntv.b.size(), out, parseError));

        Bytes shortRule;
        AddZStringSub(shortRule, "INAM", "x");
        AddTes3Sub(shortRule, "DATA", data12);
        AddZStringSub(shortRule, "SCVR", "01");
        AddTes3Sub(shortRule, "INTV", intv);
        EsmDialogueInfo shortRuleOut;
        CHECK(EsmReader::ParseDialogueInfo(shortRule.b.data(), shortRule.b.size(), shortRuleOut, parseError));
        CHECK(shortRuleOut.conditions.size() == 1 && !shortRuleOut.conditions[0].valid);

        Bytes emptyScvr;
        AddZStringSub(emptyScvr, "INAM", "x");
        AddTes3Sub(emptyScvr, "DATA", data12);
        Bytes emptyScvrSub;
        AddTes3Sub(emptyScvr, "SCVR", emptyScvrSub);
        AddTes3Sub(emptyScvr, "INTV", intv);
        CHECK(!EsmReader::ParseDialogueInfo(emptyScvr.b.data(), emptyScvr.b.size(), out, parseError));

        Bytes validPayload;
        AddZStringSub(validPayload, "INAM", "ok");
        AddTes3Sub(validPayload, "DATA", data12);
        AddZStringSub(validPayload, "NAME", "Ok.");
        CHECK(EsmReader::ParseDialogueInfo(validPayload.b.data(), validPayload.b.size(), out, parseError));
        validPayload.U8(0);
        CHECK(!EsmReader::ParseDialogueInfo(validPayload.b.data(), validPayload.b.size(), out, parseError));

        Bytes overrun;
        overrun.Str("NAME");
        overrun.U32(1000);
        overrun.Str("abc");
        CHECK(!EsmReader::ParseDialogueInfo(overrun.b.data(), overrun.b.size(), out, parseError));

        // Malformed SCVR rule parses as invalid and now fails closed during evaluation.
        Bytes malformedPayload;
        AddZStringSub(malformedPayload, "INAM", "bad");
        AddTes3Sub(malformedPayload, "DATA", data12);
        AddZStringSub(malformedPayload, "SCVR", "0");
        AddTes3Sub(malformedPayload, "INTV", intv);
        AddZStringSub(malformedPayload, "NAME", "Bad rule.");
        CHECK(EsmReader::ParseDialogueInfo(malformedPayload.b.data(), malformedPayload.b.size(), out, parseError));
        CHECK(out.conditions.size() == 1 && !out.conditions[0].valid);
        DialogueActor actor;
        DialogueWorldState world;
        CHECK(!DialogueSystem::EvaluateCondition(out.conditions[0], actor, world));
    }

    // DIAL record validation: missing DATA fails the TES3 parse.
    {
        EsmPlugin bad;
        Bytes badEsm;
        AppendTes3Header(badEsm);
        Bytes payload;
        AddZStringSub(payload, "NAME", "Broken");
        AddTes3Record(badEsm, "DIAL", payload);
        error.clear();
        CHECK(!EsmReader::Parse(badEsm.b.data(), badEsm.b.size(), bad, error));
        CHECK(!error.empty());
    }
}

DialogueSystem *EnsureSys(DialogueSystem &system, const EsmPlugin &plugin)
{
    system.SetPlugin(&plugin);
    std::string error;
    CHECK(system.EnsureLoaded(&error));
    CHECK(error.empty());
    return &system;
}

void TestSyntheticDialogueFiltering(const std::filesystem::path &tempDir)
{
    const std::filesystem::path esmPath = tempDir / "dialogue_synth" / "dialogue.esm";
    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    if (!error.empty()) {
        std::fprintf(stderr, "synthetic load error: %s\n", error.c_str());
        return;
    }
    DialogueSystem system;
    EnsureSys(system, plugin);

    const DialogueActor actor = MakeActorFromEsm(plugin, "npc_publican", "npc_publican#2");
    CHECK(actor.name == "Drelas Publican");
    CHECK(actor.disposition == 60);
    CHECK(actor.rank == 3);
    DialogueWorldState world = MakeWorld("TestCell Interior", "TestCell");
    world.playerFaction = "";
    world.journalStages["test_quest"] = 0;

    // Greeting filters: failed Choice condition skipped, Detected/ClothingModifier pass, placeholders replaced.
    std::string greetingTopic;
    std::string greetingScript;
    const std::string greeting = system.FindGreeting(actor, world, &greetingTopic, &greetingScript);
    CHECK(greetingTopic == "Greeting");
    CHECK(greeting == "Welcome to TestCell Interior, Outlander. I am Drelas Publican the PublicanClass of the "
                     "Thieves Guild.");
    CHECK(greetingScript == "Journal \"test_quest\" 10\nAddTopic \"rumor\"");

    // Before the journal stage 10 is set, "rumor" has no matching INFO.
    std::string text, responseScript, infoId;
    CHECK(!system.FindResponse("rumor", actor, world, text, responseScript, &infoId));
    // Disposition 80 INFO fails; linked-list (PNAM/NNAM) next INFO with disposition 20 + Journal>=10 succeeds.
    world.journalStages["test_quest"] = 10;
    CHECK(system.FindResponse("rumor", actor, world, text, responseScript, &infoId));
    CHECK(text == "The rumor is true.");
    CHECK(infoId == "rumor_low");

    // Journal stage lookup (DIAL type 4 + INFO DATA[1]).
    CHECK(system.FindJournalText("test_quest", 10, actor, world, text));
    CHECK(text == "You asked about the rumor.");
    CHECK(system.FindJournalText("test_quest", 20, actor, world, text));
    CHECK(text == "The rumor led to the cache.");
    CHECK(!system.FindJournalText("test_quest", 99, actor, world, text));

    // SCVR item / dead / global / numeric-function / Random100 / local / inverted filters.
    world = MakeWorld("TestCell Interior", "TestCell");
    CHECK(system.FindResponse("supplies", actor, world, text, responseScript) && text == "You need more potions.");
    world.itemCounts["potion"] = 2;
    CHECK(system.FindResponse("supplies", actor, world, text, responseScript) && text == "You have enough potions.");
    world.itemCounts.clear();
    CHECK(system.FindResponse("bounty", actor, world, text, responseScript) && text == "The bandit still lives.");
    world.deadCounts["bandit"] = 1;
    CHECK(system.FindResponse("bounty", actor, world, text, responseScript) && text == "The bandit is dead.");
    world.deadCounts.clear();

    // Unknown globals fail closed (no false match); known globals evaluate normally.
    world.globals.clear();
    CHECK(!system.FindResponse("weather_talk", actor, world, text, responseScript));
    world.globals["g_weather"] = 1;
    CHECK(system.FindResponse("weather_talk", actor, world, text, responseScript) &&
          text == "The weather is fair.");
    world.globals["g_weather"] = 5;
    CHECK(system.FindResponse("weather_talk", actor, world, text, responseScript) &&
          text == "Ash storm is coming.");
    world.globals.clear();
    CHECK(system.FindResponse("random_talk", actor, world, text, responseScript) &&
          text == "Random 100 is fifty.");

    world.playerLevel = 1;
    CHECK(system.FindResponse("level_talk", actor, world, text, responseScript) && text == "You are a novice.");
    world.playerLevel = 5;
    CHECK(system.FindResponse("level_talk", actor, world, text, responseScript) && text == "You are experienced.");
    world.playerLevel = 1;

    CHECK(system.FindResponse("not_all", actor, world, text, responseScript) &&
          text == "All inverted filters pass.");
    CHECK(!system.FindResponse("float_talk", actor, world, text, responseScript));
    world.globals["g_float"] = 2;
    CHECK(!system.FindResponse("float_talk", actor, world, text, responseScript));
    world.globals["g_float"] = 3;
    CHECK(system.FindResponse("float_talk", actor, world, text, responseScript) &&
          text == "Float condition passed.");
    world.globals.clear();

    CHECK(!system.FindResponse("malformed_talk", actor, world, text, responseScript));
    CHECK(!system.FindResponse("deleted_talk", actor, world, text, responseScript));

    // Static filters are case-insensitive and respect actor gender/faction/rank/cell/PC faction.
    {
        EsmDialogueInfo info;
        info.disposition = 0;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.actorEditorId = "NPC_PUBLICAN";
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.actorEditorId = "npc_publican#2";
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.actorEditorId = "someone_else";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.actorEditorId.clear();

        info.raceEditorId = "IMPERIAL";
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.raceEditorId = "breton";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.raceEditorId.clear();

        info.classEditorId = "PublicanClass";
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.classEditorId = "MageClass";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.classEditorId.clear();

        info.factionEditorId = "thieves guild";
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.factionEditorId = "FFFF";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.factionEditorId = "MagesGuild";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.factionEditorId.clear();
        DialogueActor factionless = actor;
        factionless.factionEditorId.clear();
        info.factionEditorId = "FFFF";
        CHECK(DialogueSystem::MatchesInfo(info, factionless, world));
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.factionEditorId.clear();

        info.rank = 3;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.rank = 4;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.rank = -1;

        info.gender = 0;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.gender = 1;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.gender = -1;
        DialogueActor female = MakeActorFromEsm(plugin, "npc_innkeeper", "npc_innkeeper#3");
        info.gender = 1;
        CHECK(DialogueSystem::MatchesInfo(info, female, world));
        info.gender = 0;
        CHECK(!DialogueSystem::MatchesInfo(info, female, world));
        info.gender = -1;

        info.cellEditorId = "TestCell"; // prefix match against active cell name/editor id
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.cellEditorId = "Balmora";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.cellEditorId.clear();

        info.pcFactionEditorId = "Thieves Guild";
        world.playerFaction = "Thieves Guild";
        world.playerFactionRank = 2;
        info.pcRank = 2;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.pcRank = 3;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.pcRank = -1;
        world.playerFaction = "MagesGuild";
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.pcFactionEditorId.clear();
        world.playerFaction = "Thieves Guild";
        world.playerFactionRank = 2;
        info.pcRank = 2;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.pcRank = 3;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.pcRank = -1;
        world.playerFaction.clear();

        info.disposition = 60;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        info.disposition = 61;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
        info.disposition = 0;
        info.deleted = true;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
    }

    // Evaluate inverted conditions individually to confirm each flips with the corresponding actor/world state.
    {
        std::vector<EsmDialogueInfo> notInfos;
        CHECK(EsmReader::LoadDialogueInfos(plugin, *plugin.FindDialogue("not_all"), notInfos, nullptr));
        CHECK(notInfos.size() == 1 && notInfos[0].conditions.size() == 6);
        if (notInfos.size() == 1 && notInfos[0].conditions.size() == 6) {
            const EsmDialogueInfo &info = notInfos[0];
            const DialogueWorldState baseWorld = MakeWorld("TestCell", "TestCell");
            for (const EsmDialogueCondition &cond : info.conditions)
                CHECK(DialogueSystem::EvaluateCondition(cond, actor, baseWorld));
            DialogueActor changedActor = actor;
            changedActor.baseEditorId = "other_npc";
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[0], changedActor, baseWorld));
            changedActor = actor;
            changedActor.refEditorId = "other_npc";
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[0], changedActor, baseWorld));
            changedActor = actor;
            changedActor.factionEditorId = "MagesGuild";
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[1], changedActor, baseWorld));
            changedActor = actor;
            changedActor.classEditorId = "MageClass";
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[2], changedActor, baseWorld));
            changedActor = actor;
            changedActor.raceEditorId = "breton";
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[3], changedActor, baseWorld));
            DialogueWorldState changedWorld = baseWorld;
            changedWorld.activeCellName = "Balmora";
            changedWorld.activeCellEditorId = "Balmora";
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[4], actor, changedWorld));
            changedActor = actor;
            changedActor.locals["localvar"] = 0;
            CHECK(!DialogueSystem::EvaluateCondition(info.conditions[5], changedActor, baseWorld));
        }
    }

    // Numeric functions and globals read live actor/world state instead of hardcoded constants.
    {
        world = MakeWorld("TestCell", "TestCell");
        DialogueActor numericActor = actor;
        numericActor.healthPercent = 40;
        numericActor.fight = 95;
        numericActor.hello = 85;
        numericActor.alarm = 10;
        numericActor.flee = 20;
        numericActor.hostile = true;
        auto numeric = [](int fn, char cmp, int expected) {
            EsmDialogueCondition c;
            c.valid = true;
            c.function = '1';
            c.functionNumber = fn;
            c.comparison = cmp;
            c.intValue = expected;
            return c;
        };
        CHECK(DialogueSystem::EvaluateCondition(numeric(4, '0', 40), numericActor, world));
        CHECK(!DialogueSystem::EvaluateCondition(numeric(4, '0', 100), numericActor, world));
        CHECK(DialogueSystem::EvaluateCondition(numeric(67, '0', 95), numericActor, world));
        CHECK(DialogueSystem::EvaluateCondition(numeric(68, '0', 85), numericActor, world));
        CHECK(DialogueSystem::EvaluateCondition(numeric(69, '0', 10), numericActor, world));
        CHECK(DialogueSystem::EvaluateCondition(numeric(70, '0', 20), numericActor, world));
        CHECK(DialogueSystem::EvaluateCondition(numeric(49, '0', 1), numericActor, world));
        world.playerVampire = 1;
        CHECK(DialogueSystem::EvaluateCondition(numeric(60, '0', 1), numericActor, world));
        world.playerVampire = 0;
        CHECK(!DialogueSystem::EvaluateCondition(numeric(60, '0', 1), numericActor, world));
        world.random100 = 17;
        EsmDialogueCondition randCond;
        randCond.valid = true;
        randCond.function = '2';
        randCond.variable = "Random100";
        randCond.comparison = '0';
        randCond.intValue = 17;
        CHECK(DialogueSystem::EvaluateCondition(randCond, numericActor, world));
        world.random100 = 50;
        CHECK(!DialogueSystem::EvaluateCondition(randCond, numericActor, world));
        world.globals["g_float"] = 2.5;
        EsmDialogueCondition floatGlobal;
        floatGlobal.valid = true;
        floatGlobal.function = '2';
        floatGlobal.variable = "g_float";
        floatGlobal.isFloat = true;
        floatGlobal.floatValue = 2.5f;
        floatGlobal.comparison = '0';
        CHECK(DialogueSystem::EvaluateCondition(floatGlobal, numericActor, world));
        world.globals["g_float"] = 2.75;
        CHECK(DialogueSystem::EvaluateCondition(floatGlobal, numericActor, world) == false);
    }

    // AvailableTopics ranking: preferred-text mention first, then alpha; cap honored.
    world = MakeWorld("TestCell Interior", "TestCell");
    world.journalStages["test_quest"] = 10;
    std::vector<std::string> topics = system.AvailableTopics(actor, world, "Did you hear a rumor?", 64);
    CHECK(!topics.empty());
    if (!topics.empty())
        CHECK(topics[0] == "rumor");
    CHECK(ContainsStringCI(topics, "advance"));
    CHECK(ContainsStringCI(topics, "farewell"));
    CHECK(ContainsStringCI(topics, "unlock"));
    CHECK(!ContainsStringCI(topics, "Info Refusal"));
    std::vector<std::string> capped = system.AvailableTopics(actor, world, "advance", 3);
    CHECK(capped.size() == 3);
    if (!capped.empty())
        CHECK(capped[0] == "advance");
    std::printf("Synthetic dialogue filters: greeting='%s' topics=%zu first='%s' journal(10/20) ok\n",
                greeting.c_str(), topics.size(), topics.empty() ? "" : topics[0].c_str());
}

void TestSyntheticGameplayFlowAndJournal(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "dialogue_synth";
    const std::filesystem::path esmPath = dataDir / "dialogue.esm";
    const std::filesystem::path savePath = tempDir / "m13_save.json";
    const std::filesystem::path legacyPath = tempDir / "m13_legacy_save.json";
    const std::filesystem::path badJournalPath = tempDir / "m13_bad_journal.json";

    GameSession session;
    std::string error;
    CHECK(session.Initialize(esmPath.u8string(), &error, "TestCell"));
    if (!session.IsInitialized()) {
        std::fprintf(stderr, "synthetic GameSession init error: %s\n", error.c_str());
        return;
    }
    CHECK(session.Npcs().size() == 2);
    bool foundPublican = false, foundInnkeeper = false;
    Vec3 publicanPos{};
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "npc_publican") {
            foundPublican = true;
            publicanPos = npc.position;
            CHECK(npc.name == "Drelas Publican");
            CHECK(npc.aiPackage == "Wander");
        }
        if (npc.baseEditorId == "npc_innkeeper") {
            foundInnkeeper = true;
            CHECK(npc.name == "Innkeeper");
            CHECK(npc.aiPackage == "Wander");
        }
    }
    CHECK(foundPublican);
    CHECK(foundInnkeeper);

    session.SetPlayerPosition({publicanPos.x + 0.2f, publicanPos.y, publicanPos.z});
    CHECK(session.Interact());
    CHECK(session.Dialogue().active);
    CHECK(session.Dialogue().npcName == "Drelas Publican");
    CHECK(session.Dialogue().topic == "Greeting");
    CHECK(session.Dialogue().text ==
          "Welcome to TestCell, Outlander. I am Drelas Publican the PublicanClass of the Thieves Guild.");
    CHECK(!session.Dialogue().goodbye);
    // Greeting result script ran: Journal test_quest 10 + AddTopic rumor, with journal text from type 4 DIAL.
    CHECK(session.GetJournalStage("test_quest") == 10);
    CHECK(session.QuestStages().at("test_quest") == 10);
    CHECK(session.JournalEntries().size() == 1);
    if (!session.JournalEntries().empty()) {
        CHECK(session.JournalEntries().back().questId == "test_quest");
        CHECK(session.JournalEntries().back().stage == 10);
        CHECK(session.JournalEntries().back().text == "You asked about the rumor.");
    }
    CHECK(ContainsStringCI(session.KnownTopics(), "rumor"));
    CHECK(ContainsStringCI(session.Dialogue().topics, "rumor"));
    // Unknown topics are hidden until AddTopic makes them known.
    CHECK(!ContainsStringCI(session.Dialogue().topics, "advance"));
    CHECK(!ContainsStringCI(session.Dialogue().topics, "farewell"));
    CHECK(!ContainsStringCI(session.Dialogue().topics, "unlock"));
    error.clear();
    CHECK(session.ExecuteScriptSource("AddTopic \"advance\"\nAddTopic \"farewell\"\nAddTopic \"unlock\"\n", &error));
    CHECK(error.empty());
    CHECK(ContainsStringCI(session.Dialogue().topics, "advance"));
    CHECK(ContainsStringCI(session.Dialogue().topics, "farewell"));
    CHECK(ContainsStringCI(session.Dialogue().topics, "unlock"));
    CHECK(!ContainsStringCI(session.Dialogue().topics, "deleted_talk"));

    // Select a topic whose result script advances the journal stage.
    error.clear();
    CHECK(session.SelectDialogueTopic("advance", &error));
    CHECK(error.empty());
    CHECK(session.Dialogue().topic == "advance");
    CHECK(session.Dialogue().text == "Advancing the quest.");
    CHECK(session.GetJournalStage("test_quest") == 20);
    CHECK(session.JournalEntries().size() == 2);
    if (session.JournalEntries().size() == 2) {
        CHECK(session.JournalEntries()[1].stage == 20);
        CHECK(session.JournalEntries()[1].text == "The rumor led to the cache.");
    }
    // Journal change gates "rumor" (requires stage >= 10 still true) and swaps response text.
    error.clear();
    CHECK(session.SelectDialogueTopic("rumor", &error));
    CHECK(session.Dialogue().text == "The rumor is true.");

    error.clear();
    CHECK(session.SelectDialogueTopic("unlock", &error));
    CHECK(session.Dialogue().text == "Consider it unlocked.");

    error.clear();
    CHECK(session.SelectDialogueTopic("farewell", &error));
    CHECK(session.Dialogue().text == "Safe travels.");
    CHECK(session.Dialogue().goodbye);
    CHECK(!session.SelectDialogueTopic("does_not_exist", &error));
    CHECK(!error.empty());

    // Save/load persistence of journal entries, quest stages and dialogue state resets cleanly.
    error.clear();
    CHECK(session.Save(savePath.u8string(), &error));
    const std::string savedText = ReadText(savePath);
    CHECK(savedText.find("\"journal\"") != std::string::npos);
    CHECK(savedText.find("The rumor led to the cache.") != std::string::npos);

    GameSession loader;
    error.clear();
    CHECK(loader.Initialize(esmPath.u8string(), &error, "TestCell"));
    CHECK(loader.JournalEntries().empty());
    error.clear();
    CHECK(loader.Load(savePath.u8string(), &error));
    if (!error.empty())
        std::fprintf(stderr, "synthetic load error: %s\n", error.c_str());
    CHECK(loader.GetJournalStage("test_quest") == 20);
    CHECK(loader.GetQuestStage("test_quest") == 20);
    CHECK(loader.JournalEntries().size() == 2);
    if (loader.JournalEntries().size() == 2) {
        CHECK(loader.JournalEntries()[0].stage == 10);
        CHECK(loader.JournalEntries()[0].text == "You asked about the rumor.");
        CHECK(loader.JournalEntries()[1].stage == 20);
        CHECK(loader.JournalEntries()[1].text == "The rumor led to the cache.");
    }

    // Legacy saves without a "journal" array still load; journal history starts empty.
    std::string legacy = savedText;
    const size_t journalStart = legacy.find("  \"journal\": [");
    const size_t journalEnd = legacy.find("],\n", journalStart);
    CHECK(journalStart != std::string::npos && journalEnd != std::string::npos);
    if (journalStart != std::string::npos && journalEnd != std::string::npos)
        legacy.erase(journalStart, journalEnd + 3 - journalStart);
    CHECK(WriteBytes(legacyPath, std::vector<uint8_t>(legacy.begin(), legacy.end())));
    GameSession legacyLoader;
    CHECK(legacyLoader.Initialize(esmPath.u8string(), &error, "TestCell"));
    error.clear();
    CHECK(legacyLoader.Load(legacyPath.u8string(), &error));
    CHECK(legacyLoader.GetJournalStage("test_quest") == 20);
    CHECK(legacyLoader.JournalEntries().empty());

    // Malformed journal data is rejected atomically (existing state kept).
    std::string badJournal = savedText;
    const size_t badPos = badJournal.find("\"journal\": [");
    if (badPos != std::string::npos) {
        const size_t badEnd = badJournal.find("],\n", badPos);
        if (badEnd != std::string::npos)
            badJournal.replace(badPos, badEnd + 1 - badPos,
                               "\"journal\": [{\"quest\": \"test_quest\", \"stage\": -5, \"text\": \"bad\"}]");
    }
    CHECK(WriteBytes(badJournalPath, std::vector<uint8_t>(badJournal.begin(), badJournal.end())));
    error.clear();
    CHECK(!loader.Load(badJournalPath.u8string(), &error));
    CHECK(!error.empty());
    CHECK(loader.JournalEntries().size() == 2);

    // SetJournalStage clamps negative stages and ignores same-stage repeats (journal history order kept).
    loader.SetJournalStage("test_quest", -3);
    CHECK(loader.GetJournalStage("test_quest") == 0);
    CHECK(loader.JournalEntries().size() == 3);
    loader.SetJournalStage("test_quest", 0);
    CHECK(loader.JournalEntries().size() == 3);

    std::printf("Synthetic dialogue flow: greeting stage=10 advance stage=20 entries=%zu save/load=ok legacy=ok\n",
                loader.JournalEntries().size());
}

void TestRealMorrowindDialogueSmoke()
{
    const std::vector<OwnershipInstall> installs = OwnershipGuard::ScanLicensedInstalls();
    const OwnershipInstall *mwInstall = nullptr;
    for (const OwnershipInstall &inst : installs) {
        if (inst.game == "Morrowind") {
            mwInstall = &inst;
            break;
        }
    }
    if (mwInstall == nullptr) {
        std::printf("Morrowind M13 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M13 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    const double wsBefore = WorkingSetMb();
    {
        EsmPlugin plugin;
        std::string error;
        CHECK(EsmReader::LoadFile(realEsm.u8string(), plugin, error));
        if (!error.empty()) {
            std::fprintf(stderr, "Morrowind ESM load error: %s\n", error.c_str());
            return;
        }
        size_t infoRefTotal = 0, greetingCount = 0, topicDialogueCount = 0, journalCount = 0;
        bool lazyInfos = true;
        for (const EsmDialogue &dialogue : plugin.dialogues) {
            infoRefTotal += dialogue.infoRefs.size();
            if (!dialogue.infoRefs.empty() && !dialogue.infos.empty())
                lazyInfos = false;
            if (dialogue.type == 2)
                ++greetingCount;
            else if (dialogue.type == 0)
                ++topicDialogueCount;
            else if (dialogue.type == 4)
                ++journalCount;
        }
        CHECK(plugin.dialogues.size() >= 2000);
        CHECK(infoRefTotal >= 20000);
        CHECK(greetingCount >= 8);
        CHECK(topicDialogueCount >= 1500);
        CHECK(journalCount >= 500);
        CHECK(lazyInfos);
        const double wsParsed = WorkingSetMb();
        CHECK(wsParsed < 1024.0);

        // DialogueSystem lazily reads all INFO payloads from file offsets on first query.
        DialogueSystem system;
        system.SetPlugin(&plugin);
        error.clear();
        CHECK(system.EnsureLoaded(&error));
        CHECK(error.empty());
        const double wsInfos = WorkingSetMb();
        CHECK(wsInfos < 1024.0);

        // Item 12: every numeric dialogue condition function in Morrowind.esm maps to TES3 0..73.
        {
            std::vector<std::vector<EsmDialogueInfo>> allInfos;
            error.clear();
            CHECK(EsmReader::LoadAllDialogueInfos(plugin, allInfos, &error));
            size_t numericConditions = 0;
            size_t unhandledNumeric = 0;
            std::map<int, size_t> functionCounts;
            for (const std::vector<EsmDialogueInfo> &bucket : allInfos) {
                for (const EsmDialogueInfo &info : bucket) {
                    for (const EsmDialogueCondition &cond : info.conditions) {
                        if (!cond.valid || cond.function != '1')
                            continue;
                        ++numericConditions;
                        ++functionCounts[cond.functionNumber];
                        if (cond.functionNumber < 0 || cond.functionNumber > 73)
                            ++unhandledNumeric;
                    }
                }
            }
            CHECK(numericConditions >= 5000);
            CHECK(unhandledNumeric == 0);
            CHECK(functionCounts[39] >= 300);
            CHECK(functionCounts[47] >= 100);
            CHECK(functionCounts[2] >= 80);
            CHECK(functionCounts[59] >= 60);
            CHECK(functionCounts[66] >= 50);

            DialogueActor condActor;
            condActor.factionEditorId = "Mages Guild";
            condActor.rank = 2;
            condActor.reputation = 7;
            condActor.friendlyHits = 3;
            condActor.fight = 30;
            condActor.hello = 20;
            condActor.alarm = 5;
            condActor.flee = 10;
            condActor.attacked = 1;
            condActor.hostile = false;
            condActor.level = 4;
            DialogueWorldState condWorld;
            condWorld.playerFaction = "Mages Guild";
            condWorld.playerFactionRank = 5;
            condWorld.playerAttributes = {50, 60, 70, 80, 90, 100, 110, 120};
            for (int s = 0; s < 27; ++s)
                condWorld.playerSkills[static_cast<size_t>(s)] = static_cast<float>(10 + s);
            condWorld.expelledFactions.insert("mages guild");
            condWorld.playerCommonDisease = 1;
            condWorld.weather = 6;
            condWorld.playerWerewolfKills = 9;
            condWorld.playerWerewolf = 1;
            condWorld.playerHealth = 77;
            auto numericCond = [](int function, char op, int expected) {
                EsmDialogueCondition condition;
                condition.valid = true;
                condition.function = '1';
                condition.functionNumber = function;
                condition.comparison = op;
                condition.intValue = expected;
                condition.valueType = 'l';
                return condition;
            };
            CHECK(DialogueSystem::EvaluateCondition(numericCond(2, '0', 0), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(10, '0', 50), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(11, '0', 10), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(37, '0', 36), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(39, '0', 1), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(40, '0', 1), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(47, '0', 3), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(51, '0', 60), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(57, '0', 120), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(58, '0', 0), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(59, '0', 6), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(64, '0', 77), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(65, '0', 0), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(66, '0', 3), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(71, '0', 0), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(72, '0', 1), condActor, condWorld));
            CHECK(DialogueSystem::EvaluateCondition(numericCond(73, '0', 9), condActor, condWorld));
            EsmDialogueCondition missingGlobal;
            missingGlobal.valid = true;
            missingGlobal.function = '2';
            missingGlobal.variable = "no_such_global";
            missingGlobal.comparison = '0';
            missingGlobal.intValue = 0;
            CHECK(!DialogueSystem::EvaluateCondition(missingGlobal, condActor, condWorld));
            std::printf("Morrowind dialogue conditions: numeric=%zu unhandled=%zu fn39=%zu fn47=%zu fn2=%zu "
                        "fn59=%zu fn66=%zu\n",
                        numericConditions, unhandledNumeric, functionCounts[39], functionCounts[47], functionCounts[2],
                        functionCounts[59], functionCounts[66]);
        }

        // Fargoth in Seyda Neen exterior.
        DialogueWorldState outside = MakeWorld("Seyda Neen", "Seyda Neen");
        outside.playerName = "Outlander";
        outside.playerRace = "imperial";
        outside.playerClass = "Adventurer";
        const DialogueActor fargoth = MakeActorFromEsm(plugin, "fargoth", "fargoth#1");
        std::string fargothTopic;
        const std::string fargothGreeting = system.FindGreeting(fargoth, outside, &fargothTopic);
        CHECK(!fargothGreeting.empty());
        CHECK(ContainsCI(fargothGreeting, "ring"));
        CHECK(ContainsCI(fargothGreeting, "boat") || ContainsCI(fargothGreeting, "Are you the one"));
        const std::vector<std::string> fargothTopics = system.AvailableTopics(fargoth, outside, fargothGreeting);
        CHECK(fargothTopics.size() >= 12);
        CHECK(ContainsStringCI(fargothTopics, "ring"));
        CHECK(ContainsStringCI(fargothTopics, "Bitter Coast region"));
        CHECK(ContainsStringCI(fargothTopics, "little advice"));
        bool fargothTopicFound = false;
        std::string fargothResponse, fargothScript;
        for (const std::string &topic : std::vector<std::string>{"ring", "Bitter Coast region"}) {
            if (system.FindResponse(topic, fargoth, outside, fargothResponse, fargothScript)) {
                fargothTopicFound = true;
                break;
            }
        }
        CHECK(fargothTopicFound);
        // "Fargoth's hiding place" is gated by the MS_Lookout journal stage in Morrowind.esm.
        DialogueWorldState fargothGated = outside;
        fargothGated.journalStages["MS_Lookout"] = 10;
        const std::vector<std::string> gatedFargothTopics =
            system.AvailableTopics(fargoth, fargothGated, fargothGreeting);
        CHECK(ContainsStringCI(gatedFargothTopics, "Fargoth's hiding place"));
        CHECK(system.FindResponse("Fargoth's hiding place", fargoth, fargothGated, fargothResponse, fargothScript));
        CHECK(ContainsCI(fargothResponse, "Hiding place"));

        // Socucius Ergalla in the Census and Excise Office.
        DialogueWorldState inside = MakeWorld("Census and Excise Office", "Seyda Neen, Census and Excise Office");
        inside.playerName = "Outlander";
        inside.playerRace = "imperial";
        inside.playerClass = "Adventurer";
        const DialogueActor socucius = MakeActorFromEsm(plugin, "chargen class", "chargen class#1");
        CHECK(socucius.name.find("Socucius") != std::string::npos);
        std::string socuciusTopic;
        const std::string socuciusGreeting = system.FindGreeting(socucius, inside, &socuciusTopic);
        CHECK(!socuciusGreeting.empty());
        CHECK(ContainsCI(socuciusGreeting, "Swamp Fever"));
        CHECK(ContainsCI(socuciusGreeting, "Outlander"));
        const std::vector<std::string> socuciusTopics =
            system.AvailableTopics(socucius, inside, socuciusGreeting);
        CHECK(socuciusTopics.size() >= 12);
        CHECK(ContainsStringCI(socuciusTopics, "Morrowind"));
        CHECK(ContainsStringCI(socuciusTopics, "law in Morrowind"));
        CHECK(ContainsStringCI(socuciusTopics, "Imperial Legion"));
        CHECK(ContainsStringCI(socuciusTopics, "little advice"));
        bool socuciusTopicFound = false;
        std::string socuciusDummyText, socuciusDummyScript;
        for (const std::string &topic : std::vector<std::string>{"Morrowind", "law in Morrowind", "Imperial Legion"}) {
            if (system.FindResponse(topic, socucius, inside, socuciusDummyText, socuciusDummyScript)) {
                socuciusTopicFound = true;
                break;
            }
        }
        CHECK(socuciusTopicFound);
        // The taxman murder topic unlocks once the player carries the tax record and enough gold.
        DialogueWorldState socuciusGated = inside;
        socuciusGated.itemCounts["bk_seydaneentaxrecord"] = 1;
        socuciusGated.itemCounts["Gold_001"] = 250;
        const std::vector<std::string> gatedSocuciusTopics =
            system.AvailableTopics(socucius, socuciusGated, socuciusGreeting);
        CHECK(ContainsStringCI(gatedSocuciusTopics, "murder of Processus Vitellius"));
        CHECK(system.FindResponse("murder of Processus Vitellius", socucius, socuciusGated, socuciusDummyText,
                                  socuciusDummyScript));
        CHECK(ContainsCI(socuciusDummyText, "tax money"));
        std::printf("Morrowind ESM dialogue: dials=%zu infoRefs=%zu greetings=%zu topics=%zu journal=%zu "
                    "lazy=%d ws=%.1fMB\n",
                    plugin.dialogues.size(), infoRefTotal, greetingCount, topicDialogueCount, journalCount,
                    lazyInfos ? 1 : 0, wsInfos);

        // GameSession live dialogue flow + journal persistence in the Census office.
        {
            GameSession session;
            error.clear();
            CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
            if (session.IsInitialized()) {
                Vec3 socuciusPos{};
                bool haveSocucius = false;
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (LowerAscii(npc.baseEditorId) == "chargen class" || ContainsCI(npc.name, "Socucius")) {
                        socuciusPos = npc.position;
                        haveSocucius = true;
                        break;
                    }
                }
                CHECK(haveSocucius);
                std::string socuciusName;
                size_t socuciusTopicCount = 0;
                if (haveSocucius) {
                    session.SetPlayerPosition({socuciusPos.x + 0.4f, socuciusPos.y, socuciusPos.z});
                    CHECK(session.Interact());
                    CHECK(session.Dialogue().active);
                    socuciusName = session.Dialogue().npcName;
                    socuciusTopicCount = session.Dialogue().topics.size();
                    CHECK(ContainsCI(session.Dialogue().npcName, "Socucius"));
                    CHECK(ContainsCI(session.Dialogue().text, "Seyda Neen") ||
                          ContainsCI(session.Dialogue().text, "Swamp Fever"));
                    CHECK(session.Dialogue().topics.empty());
                    error.clear();
                    CHECK(session.ExecuteScriptSource(
                        "AddTopic \"Morrowind\"\nAddTopic \"law in Morrowind\"\n", &error));
                    CHECK(error.empty());
                    CHECK(session.Dialogue().topics.size() == 2);
                    std::string chosen;
                    for (const std::string &topic : session.Dialogue().topics) {
                        if (LowerAscii(topic) == "morrowind" || LowerAscii(topic) == "law in morrowind") {
                            chosen = topic;
                            break;
                        }
                    }
                    if (!chosen.empty()) {
                        error.clear();
                        CHECK(session.SelectDialogueTopic(chosen, &error));
                        CHECK(!session.Dialogue().text.empty());
                    }
                    CHECK(session.EndDialogue());
                }

                // Save/load the live session journal and verify persistence.
                session.SetJournalStage("test_m13_persist", 3);
                const std::filesystem::path liveSave = std::filesystem::temp_directory_path() / "openck_m13_live_save.json";
                error.clear();
                CHECK(session.Save(liveSave.u8string(), &error));
                const std::string saveText = ReadText(liveSave);
                CHECK(saveText.find("\"journal\"") != std::string::npos);
                GameSession liveLoad;
                error.clear();
                CHECK(liveLoad.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
                error.clear();
                CHECK(liveLoad.Load(liveSave.u8string(), &error));
                CHECK(liveLoad.GetJournalStage("test_m13_persist") == 3);
                bool persisted = false;
                for (const JournalEntry &entry : liveLoad.JournalEntries()) {
                    if (entry.questId == "test_m13_persist" && entry.stage == 3)
                        persisted = true;
                }
                CHECK(persisted);
                std::filesystem::remove(liveSave, ec);
                std::printf("Morrowind session dialogue: socucius='%s' topics=%zu journalSaveLoad=ok ws=%.1fMB\n",
                            socuciusName.c_str(), socuciusTopicCount, WorkingSetMb());
            }
        }

        // Exterior Seyda Neen: navmesh baked, NPC wander, streaming rebuilds navmesh without leaks.
        {
            GameSession session;
            error.clear();
            CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen"));
            if (session.IsInitialized()) {
                CHECK(session.World().cell.exterior);
                CHECK(session.World().cell.gridX == -2 && session.World().cell.gridY == -9);
                CHECK(session.IsNavMeshBaked());
                CHECK(session.Npcs().size() >= 10);
                bool fargothPresent = false;
                std::map<std::string, Vec3> initialPositions;
                for (const NpcSnapshot &npc : session.Npcs()) {
                    initialPositions[npc.refEditorId] = npc.position;
                    if (LowerAscii(npc.baseEditorId) == "fargoth")
                        fargothPresent = true;
                }
                CHECK(fargothPresent);

                // Run safe wander updates while player stays at spawn; at least one NPC should move locally.
                for (int i = 0; i < 100; ++i)
                    session.Update(0.05f);
                bool anyMoved = false;
                bool positionsFinite = true;
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (!std::isfinite(npc.position.x) || !std::isfinite(npc.position.y) ||
                        !std::isfinite(npc.position.z))
                        positionsFinite = false;
                    const auto it = initialPositions.find(npc.refEditorId);
                    if (it != initialPositions.end()) {
                        const float dx = npc.position.x - it->second.x;
                        const float dy = npc.position.y - it->second.y;
                        const float dz = npc.position.z - it->second.z;
                        CHECK(std::sqrt(dx * dx + dy * dy + dz * dz) < 25.0f);
                        if (dx * dx + dy * dy + dz * dz > 0.01f)
                            anyMoved = true;
                    }
                }
                CHECK(positionsFinite);
                CHECK(anyMoved);
                CHECK(WorkingSetMb() < 1024.0);

                // Drive the player across a cell boundary to force a 3x3 stream + local navmesh rebake.
                const auto cellCenter = [](int32_t gx, int32_t gy) {
                    return Vec3{static_cast<float>(gx) * 81.92f + 40.96f, 5.0f,
                                -(static_cast<float>(gy) * 81.92f + 40.96f)};
                };
                for (int cycle = 0; cycle < 2; ++cycle) {
                    const uint64_t revBefore = session.WorldRevision();
                    const Vec3 target = cellCenter(-1, -9);
                    session.SetPlayerPosition(target);
                    session.Update(0.016f);
                    CHECK(session.WorldRevision() > revBefore);
                    CHECK(session.World().cell.gridX == -1 && session.World().cell.gridY == -9);
                    CHECK(session.IsNavMeshBaked());
                    for (int i = 0; i < 20; ++i)
                        session.Update(0.05f);

                    const Vec3 back = cellCenter(-2, -9);
                    session.SetPlayerPosition(back);
                    session.Update(0.016f);
                    CHECK(session.World().cell.gridX == -2 && session.World().cell.gridY == -9);
                    CHECK(session.IsNavMeshBaked());
                    CHECK(session.Npcs().size() >= 10);
                    for (int i = 0; i < 20; ++i)
                        session.Update(0.05f);
                    CHECK(WorkingSetMb() < 1024.0);
                }
                std::printf("Morrowind exterior navmesh: streamCycles=2 navmeshBaked=1 npcs=%zu wanderMoved=%d "
                            "ws=%.1fMB (before=%.1fMB)\n",
                            session.Npcs().size(), anyMoved ? 1 : 0, WorkingSetMb(), wsBefore);
            }
        }
    }
    CHECK(WorkingSetMb() < 1024.0);
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m13_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestSyntheticDialogueParsing(tempDir);
    PhysicsWorld::InitializeJolt();
    TestSyntheticDialogueFiltering(tempDir);
    TestSyntheticGameplayFlowAndJournal(tempDir);
    TestRealMorrowindDialogueSmoke();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
