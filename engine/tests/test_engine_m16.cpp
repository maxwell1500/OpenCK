// Standalone M16 test (no QtTest): TES3 SCPT/REGN parsing, clean-room MWScript execution,
// region weather + day-night environment lighting, audio/music discovery fallback, and the
// conditional licensed Morrowind end-to-end Census -> Seyda Neen -> Balmora validation loop.
#include "audio/AudioEngine.hpp"
#include "game/DialogueSystem.hpp"
#include "game/GameSession.hpp"
#include "game/RpgSystem.hpp"
#include "io/EsmReader.hpp"
#include "render/CharacterAssembly.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "script/MwScript.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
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

void AddTestMgef(Bytes &out, int index)
{
    Bytes payload;
    Bytes indx;
    indx.I32(index);
    AddTes3Sub(payload, "INDX", indx);
    Bytes medt;
    medt.I32(0);
    medt.F32(1.0f);
    medt.I32(1536); // allow spellmaking/enchanting; fixed flags come from index table
    medt.I32(0);
    medt.I32(0);
    medt.I32(0);
    medt.F32(0.0f);
    medt.F32(1.0f);
    medt.F32(0.0f);
    AddTes3Sub(payload, "MEDT", medt);
    AddTes3Record(out, "MGEF", payload);
}

EsmSpellEffect MakeTestEffect(int index, int range, int duration, int magnitudeMin, int magnitudeMax = -1,
                              int skill = -1, int attribute = -1)
{
    EsmSpellEffect fx;
    fx.effectIndex = static_cast<int16_t>(index);
    fx.range = range;
    fx.duration = duration;
    fx.magnitudeMin = magnitudeMin;
    fx.magnitudeMax = magnitudeMax < 0 ? magnitudeMin : magnitudeMax;
    fx.skill = static_cast<int8_t>(skill);
    fx.attribute = static_cast<int8_t>(attribute);
    return fx;
}

void AddTestSpell(Bytes &out, const char *editorId, int cost, const std::vector<EsmSpellEffect> &effects,
                  int spellType = 0)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", editorId);
    AddZStringSub(payload, "FNAM", editorId);
    Bytes spdt;
    spdt.I32(spellType);
    spdt.I32(cost);
    spdt.I32(0);
    AddTes3Sub(payload, "SPDT", spdt);
    for (const EsmSpellEffect &fx : effects) {
        Bytes enam;
        enam.U16(static_cast<uint16_t>(fx.effectIndex));
        enam.U8(static_cast<uint8_t>(fx.skill));
        enam.U8(static_cast<uint8_t>(fx.attribute));
        enam.I32(fx.range);
        enam.I32(fx.area);
        enam.I32(fx.duration);
        enam.I32(fx.magnitudeMin);
        enam.I32(fx.magnitudeMax);
        AddTes3Sub(payload, "ENAM", enam);
    }
    AddTes3Record(out, "SPEL", payload);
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

Bytes MakeTes3RefRot(uint32_t refNum, const char *base, float x, float y, float z, float rx, float ry, float rz)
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
    data.F32(rx);
    data.F32(ry);
    data.F32(rz);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

void AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
                       const std::vector<Bytes> &refs, const std::string &regionId = {})
{
    Bytes cell;
    AddZStringSub(cell, "NAME", editorId);
    if (!regionId.empty())
        AddZStringSub(cell, "RGNN", regionId);
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    for (const Bytes &ref : refs)
        cell.Append(ref);
    AddTes3Record(out, "CELL", cell);
}

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

std::vector<uint8_t> BuildQuadNif4(float halfExtent = 100.0f)
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-halfExtent, -halfExtent, 0, halfExtent, -halfExtent, 0, halfExtent, halfExtent, 0,
                                 -halfExtent, halfExtent, 0};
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

Bytes BuildSchdPayload(const std::string &name, uint32_t shorts, uint32_t longs, uint32_t floats,
                       uint32_t dataSize, uint32_t stringTableSize)
{
    Bytes schd(52, 0);
    std::memcpy(schd.b.data(), name.data(), std::min<size_t>(name.size(), 31));
    schd.b[32] = static_cast<uint8_t>(shorts & 0xff);
    schd.b[33] = static_cast<uint8_t>((shorts >> 8) & 0xff);
    schd.b[34] = static_cast<uint8_t>((shorts >> 16) & 0xff);
    schd.b[35] = static_cast<uint8_t>((shorts >> 24) & 0xff);
    schd.b[36] = static_cast<uint8_t>(longs & 0xff);
    schd.b[37] = static_cast<uint8_t>((longs >> 8) & 0xff);
    schd.b[38] = static_cast<uint8_t>((longs >> 16) & 0xff);
    schd.b[39] = static_cast<uint8_t>((longs >> 24) & 0xff);
    schd.b[40] = static_cast<uint8_t>(floats & 0xff);
    schd.b[41] = static_cast<uint8_t>((floats >> 8) & 0xff);
    schd.b[42] = static_cast<uint8_t>((floats >> 16) & 0xff);
    schd.b[43] = static_cast<uint8_t>((floats >> 24) & 0xff);
    schd.b[44] = static_cast<uint8_t>(dataSize & 0xff);
    schd.b[45] = static_cast<uint8_t>((dataSize >> 8) & 0xff);
    schd.b[46] = static_cast<uint8_t>((dataSize >> 16) & 0xff);
    schd.b[47] = static_cast<uint8_t>((dataSize >> 24) & 0xff);
    schd.b[48] = static_cast<uint8_t>(stringTableSize & 0xff);
    schd.b[49] = static_cast<uint8_t>((stringTableSize >> 8) & 0xff);
    schd.b[50] = static_cast<uint8_t>((stringTableSize >> 16) & 0xff);
    schd.b[51] = static_cast<uint8_t>((stringTableSize >> 24) & 0xff);
    return schd;
}

const char *kSyntheticScript =
    "Begin TestScript\r\n"
    "short x\r\n"
    "long total\r\n"
    "float bonus\r\n"
    "set x to 2\r\n"
    "set total to 0\r\n"
    "set bonus to 1.5\r\n"
    "if ( x == 2 )\r\n"
    "  set total to total + ( x * 3 )\r\n"
    "  if ( GetJournalIndex \"m16_quest\" < 10 )\r\n"
    "    Journal \"m16_quest\" 10\r\n"
    "  endif\r\n"
    "  Journal \"m16_quest\" 20\r\n"
    "  AddItem \"TestTrinket\" 2\r\n"
    "  MessageBox \"M16 OK\"\r\n"
    "elseif ( x == 3 )\r\n"
    "  MessageBox \"wrong elseif\"\r\n"
    "else\r\n"
    "  MessageBox \"wrong else\"\r\n"
    "endif\r\n"
    "if ( GetItemCount \"TestTrinket\" >= 2 && MenuMode == 0 )\r\n"
    "  set total to total + 5\r\n"
    "endif\r\n"
    "set bonus to bonus + 2.5\r\n"
    "End TestScript\r\n";

Bytes BuildM16Esm(bool withNavFloor = false, bool withRuntimeFixture = false)
{
    Bytes esm;
    AppendTes3Header(esm);

    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "FloorStat");
        AddZStringSub(payload, "FNAM", "Floor");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "STAT", payload);
    }
    {
        static const char *kAutoTickScript =
            "Begin AutoTickScript\r\n"
            "float elapsed\r\n"
            "if ( GetDisabled == 1 )\r\n"
            "  return\r\n"
            "endif\r\n"
            "set elapsed to elapsed + GetSecondsPassed\r\n"
            "if ( elapsed >= 0.1 )\r\n"
            "  Journal \"auto_tick\" 10\r\n"
            "  set elapsed to 0\r\n"
            "endif\r\n"
            "End AutoTickScript\r\n";
        Bytes payload;
        const Bytes schd = BuildSchdPayload("AutoTickScript", 0, 0, 1, 0, 9);
        AddTes3Sub(payload, "SCHD", schd);
        Bytes scvr;
        scvr.Str("elapsed");
        scvr.U8(0);
        AddTes3Sub(payload, "SCVR", scvr);
        AddZStringSub(payload, "SCTX", kAutoTickScript);
        AddTes3Record(esm, "SCPT", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestTicker");
        AddZStringSub(payload, "FNAM", "Test Ticker");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddZStringSub(payload, "SCRI", "AutoTickScript");
        AddTes3Record(esm, "ACTI", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestTrinket");
        AddZStringSub(payload, "FNAM", "Test Trinket");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes mcdt;
        mcdt.F32(0.1f);
        mcdt.I32(5);
        mcdt.I32(0);
        AddTes3Sub(payload, "MCDT", mcdt);
        AddTes3Record(esm, "MISC", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestSoulGem");
        AddZStringSub(payload, "FNAM", "Test Soul Gem");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes mcdt;
        mcdt.F32(0.2f);
        mcdt.I32(10);
        mcdt.I32(0);
        AddTes3Sub(payload, "MCDT", mcdt);
        AddTes3Record(esm, "MISC", payload);
    }
    {
        Bytes payload;
        Bytes indx;
        indx.I32(58); // Soultrap magic effect
        AddTes3Sub(payload, "INDX", indx);
        Bytes medt;
        medt.I32(4);       // Mysticism
        medt.F32(350.0f);
        medt.I32(1536);    // raw allow-spellmaking/enchanting
        medt.I32(0);
        medt.I32(0);
        medt.I32(0);
        medt.F32(0.0f);
        medt.F32(1.0f);
        medt.F32(0.0f);
        AddTes3Sub(payload, "MEDT", medt);
        AddTes3Record(esm, "MGEF", payload);
    }
    for (int mgefIndex : {14, 15, 16, 27, 45, 46, 57, 68, 73, 75, 76, 77, 86})
        AddTestMgef(esm, mgefIndex);
    AddTestSpell(esm, "TestFireTarget", 1, {MakeTestEffect(RpgEffect::FireDamage, 2, 1, 5)});
    AddTestSpell(esm, "TestMultiTarget", 1,
                 {MakeTestEffect(RpgEffect::FireDamage, 2, 1, 5),
                  MakeTestEffect(RpgEffect::Paralyze, 2, 3, 1),
                  MakeTestEffect(RpgEffect::Poison, 2, 3, 2)});
    AddTestSpell(esm, "TestResistMultiTarget", 1,
                 {MakeTestEffect(RpgEffect::FireDamage, 2, 1, 20),
                  MakeTestEffect(RpgEffect::Paralyze, 2, 2, 2),
                  MakeTestEffect(RpgEffect::Poison, 2, 2, 10)});
    AddTestSpell(esm, "TestSilenceTarget", 1, {MakeTestEffect(RpgEffect::Silence, 2, 3, 1)});
    AddTestSpell(esm, "TestSelfReflect", 1, {MakeTestEffect(RpgEffect::Reflect, 0, 30, 100)});
    AddTestSpell(esm, "TestSelfParalyze", 1, {MakeTestEffect(RpgEffect::Paralyze, 0, 4, 1)});
    AddTestSpell(esm, "TestParalyzeTarget", 1, {MakeTestEffect(RpgEffect::Paralyze, 2, 5, 1)});
    AddTestSpell(esm, "TestAbsorbHealthTarget", 1, {MakeTestEffect(RpgEffect::AbsorbHealth, 2, 1, 5)});
    if (withRuntimeFixture) {
        {
            Bytes payload;
            AddZStringSub(payload, "NAME", "TestSkill");
            Bytes indx;
            indx.I32(0);
            AddTes3Sub(payload, "INDX", indx);
            Bytes skdt;
            skdt.I32(0);
            skdt.I32(0);
            for (int i = 0; i < 4; ++i)
                skdt.F32(1.0f);
            AddTes3Sub(payload, "SKDT", skdt);
            AddTes3Record(esm, "SKIL", payload);
        }
        {
            static const char *kEventProbeScript =
                "Begin EventProbe\r\n"
                "short count\r\n"
                "short OnActivate\r\n"
                "short OnPCAdd\r\n"
                "short OnPcEquip\r\n"
                "short OnDeath\r\n"
                "short OnMurder\r\n"
                "short OnKnockout\r\n"
                "if ( OnActivate == 1 )\r\n"
                "  set count to count + 1\r\n"
                "  if ( count >= 1 )\r\n"
                "    Journal \"evt_count\" 1\r\n"
                "  endif\r\n"
                "  if ( count >= 2 )\r\n"
                "    Journal \"evt_count\" 2\r\n"
                "  endif\r\n"
                "  if ( count >= 3 )\r\n"
                "    Journal \"evt_count\" 3\r\n"
                "  endif\r\n"
                "  if ( count >= 4 )\r\n"
                "    Journal \"evt_count\" 4\r\n"
                "  endif\r\n"
                "endif\r\n"
                "if ( OnPCAdd == 1 )\r\n"
                "  Journal \"evt_add\" 1\r\n"
                "endif\r\n"
                "if ( OnPcEquip == 1 )\r\n"
                "  Journal \"evt_equip\" 1\r\n"
                "endif\r\n"
                "if ( OnDeath == 1 )\r\n"
                "  Journal \"evt_death\" 1\r\n"
                "endif\r\n"
                "if ( OnMurder == 1 )\r\n"
                "  Journal \"evt_murder\" 1\r\n"
                "endif\r\n"
                "if ( OnKnockout == 1 )\r\n"
                "  Journal \"evt_knockout\" 1\r\n"
                "endif\r\n"
                "End EventProbe\r\n";
            Bytes payload;
            const Bytes schd = BuildSchdPayload("EventProbe", 7, 0, 0, 0, 0);
            AddTes3Sub(payload, "SCHD", schd);
            Bytes scvr;
            for (const char *name :
                 {"count", "OnActivate", "OnPCAdd", "OnPcEquip", "OnDeath", "OnMurder", "OnKnockout"}) {
                scvr.Str(name);
                scvr.U8(0);
            }
            AddTes3Sub(payload, "SCVR", scvr);
            AddZStringSub(payload, "SCTX", kEventProbeScript);
            AddTes3Record(esm, "SCPT", payload);
        }
        {
            Bytes payload;
            AddZStringSub(payload, "NAME", "EventNpc");
            AddZStringSub(payload, "FNAM", "Event NPC");
            AddZStringSub(payload, "SCRI", "EventProbe");
            Bytes npdt;
            npdt.U16(5);
            npdt.Zeros(42);
            npdt.U8(50);
            npdt.U8(0);
            npdt.U8(0);
            npdt.U8(0);
            npdt.I32(0);
            AddTes3Sub(payload, "NPDT", npdt);
            AddTes3Record(esm, "NPC_", payload);
        }
        auto makeWeapon = [&](const char *id, const char *fullName, int16_t type, float speed, float reach,
                              uint8_t minDamage, uint8_t maxDamage, const char *script) {
            Bytes payload;
            AddZStringSub(payload, "NAME", id);
            AddZStringSub(payload, "FNAM", fullName);
            AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
            if (script != nullptr)
                AddZStringSub(payload, "SCRI", script);
            Bytes wpdt;
            wpdt.F32(2.0f);
            wpdt.I32(10);
            wpdt.U16(static_cast<uint16_t>(type));
            wpdt.U16(100);
            wpdt.F32(speed);
            wpdt.F32(reach);
            wpdt.U16(0);
            wpdt.U8(minDamage);
            wpdt.U8(maxDamage);
            wpdt.U8(minDamage);
            wpdt.U8(maxDamage);
            wpdt.U8(minDamage);
            wpdt.U8(maxDamage);
            wpdt.I32(0);
            AddTes3Sub(payload, "WPDT", wpdt);
            AddTes3Record(esm, "WEAP", payload);
        };
        makeWeapon("EventBlade", "Event Blade", 0, 1.5f, 1.0f, 5, 8, "EventProbe");
        makeWeapon("EventSpear", "Event Spear", 6, 0.8f, 2.5f, 2, 4, nullptr);
        makeWeapon("EventBow", "Event Bow", 9, 1.2f, 1.0f, 10, 12, nullptr);
        {
            Bytes payload;
            AddZStringSub(payload, "NAME", "EventArrow");
            AddZStringSub(payload, "FNAM", "Event Arrow");
            AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
            Bytes data;
            data.F32(0.1f);
            data.I32(1);
            data.I32(0);
            AddTes3Sub(payload, "DATA", data);
            AddTes3Record(esm, "AMMO", payload);
        }
        AddTestSpell(esm, "TestPower", 0, {MakeTestEffect(RpgEffect::RestoreHealth, 0, 0, 5)}, 5);
        AddTestSpell(esm, "TestHealSelf", 1, {MakeTestEffect(RpgEffect::RestoreHealth, 0, 0, 10)});
        AddTestSpell(esm, "TestCalmTarget", 1, {MakeTestEffect(RpgEffect::CalmHumanoid, 2, 10, 1)});
        AddTestSpell(esm, "TestFrenzyTarget", 1, {MakeTestEffect(RpgEffect::FrenzyHumanoid, 2, 10, 1)});
        AddTestSpell(esm, "TestBurdenTarget", 1, {MakeTestEffect(RpgEffect::Burden, 2, 5, 50)});
        AddTestSpell(esm, "TestDrainAgility", 1,
                     {MakeTestEffect(RpgEffect::DrainAttribute, 2, 5, 10, -1, -1, RpgAttrAgility)});
        AddTestSpell(esm, "TestDisintegrateWeapon", 1,
                     {MakeTestEffect(RpgEffect::DisintegrateWeapon, 2, 5, 5)});
        EsmSpellEffect areaFire = MakeTestEffect(RpgEffect::FireDamage, 2, 1, 5);
        areaFire.area = 10;
        AddTestSpell(esm, "TestFireArea", 1, {areaFire});
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestSoulCreature");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddZStringSub(payload, "FNAM", "Test Soul Creature");
        Bytes npdt;
        npdt.I32(0);
        npdt.I32(1);
        for (int i = 0; i < 8; ++i)
            npdt.I32(20);
        npdt.I32(10);  // health
        npdt.I32(0);   // mana
        npdt.I32(100); // fatigue
        npdt.I32(15);  // soul value
        npdt.I32(10);
        npdt.I32(10);
        npdt.I32(10);
        for (int i = 0; i < 6; ++i)
            npdt.I32(2);
        npdt.I32(0);
        AddTes3Sub(payload, "NPDT", npdt);
        Bytes flag;
        flag.I32(72);
        AddTes3Sub(payload, "FLAG", flag);
        Bytes aidt;
        aidt.U16(20);
        aidt.U8(0);
        aidt.U8(0);
        aidt.U8(0);
        aidt.Zeros(3);
        aidt.I32(0);
        AddTes3Sub(payload, "AIDT", aidt);
        AddTes3Record(esm, "CREA", payload);
    }
    {
        Bytes payload;
        const Bytes schd = BuildSchdPayload("TestScript", 2, 1, 1, 0, 15);
        AddTes3Sub(payload, "SCHD", schd);
        Bytes scvr;
        scvr.Str("x");
        scvr.U8(0);
        scvr.Str("total");
        scvr.U8(0);
        scvr.Str("bonus");
        scvr.U8(0);
        AddTes3Sub(payload, "SCVR", scvr);
        AddZStringSub(payload, "SCTX", kSyntheticScript);
        AddTes3Record(esm, "SCPT", payload);
    }
    {
        static const char *kTimerScript = "Begin TimerScript\r\n"
                                          "float elapsed\r\n"
                                          "set elapsed to elapsed + GetSecondsPassed\r\n"
                                          "if ( elapsed > 0.25 )\r\n"
                                          "  MessageBox \"Timer fired\"\r\n"
                                          "  StopScript \"TimerScript\"\r\n"
                                          "endif\r\n"
                                          "End TimerScript\r\n";
        Bytes payload;
        const Bytes schd = BuildSchdPayload("TimerScript", 0, 0, 1, 0, 9);
        AddTes3Sub(payload, "SCHD", schd);
        Bytes scvr;
        scvr.Str("elapsed");
        scvr.U8(0);
        AddTes3Sub(payload, "SCVR", scvr);
        AddZStringSub(payload, "SCTX", kTimerScript);
        AddTes3Record(esm, "SCPT", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestRegion");
        AddZStringSub(payload, "FNAM", "Test Region");
        Bytes weat;
        const uint8_t probs[10] = {10, 20, 30, 10, 20, 0, 10, 0, 0, 0};
        weat.Raw(probs, 10);
        AddTes3Sub(payload, "WEAT", weat);
        Bytes cnam;
        cnam.I32(0x00AABBCC);
        AddTes3Sub(payload, "CNAM", cnam);
        AddTes3Record(esm, "REGN", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestDoor");
        AddZStringSub(payload, "FNAM", "Test Door");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "DOOR", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestLocalDoor");
        AddZStringSub(payload, "FNAM", "Local Door");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "DOOR", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestNpc");
        AddZStringSub(payload, "FNAM", "Test NPC");
        Bytes npdt;
        npdt.U16(5);
        npdt.Zeros(42);
        npdt.U8(50);
        npdt.U8(0);
        npdt.U8(0);
        npdt.U8(0);
        npdt.I32(0);
        AddTes3Sub(payload, "NPDT", npdt);
        AddTes3Record(esm, "NPC_", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestCaster");
        AddZStringSub(payload, "FNAM", "Test Caster");
        Bytes npdt;
        npdt.U16(5);
        npdt.Zeros(42);
        npdt.U8(50);
        npdt.U8(0);
        npdt.U8(0);
        npdt.U8(0);
        npdt.I32(0);
        AddTes3Sub(payload, "NPDT", npdt);
        AddZStringSub(payload, "NPCS", "TestParalyzeTarget");
        AddTes3Record(esm, "NPC_", payload);
    }
    if (withNavFloor) {
        Bytes payload;
        AddZStringSub(payload, "NAME", "NavFloor");
        AddZStringSub(payload, "FNAM", "Nav Floor");
        AddZStringSub(payload, "MODL", "meshes\\test\\navfloor.nif");
        AddTes3Record(esm, "STAT", payload);
    }
    std::vector<Bytes> cellRefs = {
        MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3Ref(2, "TestNpc", 70, 40, 0),
        MakeTes3Ref(5, "TestTicker", 1000, 1000, 0),
        MakeTes3Ref(7, "TestSoulCreature", 250, 60, 0),
        MakeTes3Ref(8, "TestCaster", 400, 400, 0),
        MakeTes3Ref(4, "TestLocalDoor", 200, 0, 40),
        [&]() {
            Bytes ref = MakeTes3Ref(3, "TestDoor", 0, 150, 40);
            Bytes dodt;
            for (int i = 0; i < 6; ++i)
                dodt.F32(0.0f);
            AddTes3Sub(ref, "DODT", dodt);
            AddZStringSub(ref, "DNAM", "DestCell");
            Bytes lockFltv;
            lockFltv.I32(25);
            AddTes3Sub(ref, "FLTV", lockFltv);
            AddZStringSub(ref, "KNAM", "TestKey");
            AddZStringSub(ref, "TNAM", "TestTrap");
            return ref;
        }()};
    if (withNavFloor)
        cellRefs.push_back(MakeTes3Ref(9, "NavFloor", 0, 0, -5));
    if (withRuntimeFixture) {
        cellRefs.push_back(MakeTes3Ref(20, "EventNpc", 90, 40, 0));
        Bytes owned = MakeTes3Ref(21, "TestTrinket", 600, 600, 0);
        AddZStringSub(owned, "ANAM", "SomeOwner");
        cellRefs.push_back(owned);
        cellRefs.push_back(MakeTes3RefRot(22, "FloorStat", 5000, 5000, 100, 0.0f, 1.5707963f, 0.0f));
    }
    AddTes3CellRecord(esm, "StartCell", 0x1, 0, 0, cellRefs, "TestRegion");
    AddTes3CellRecord(esm, "DestCell", 0x1, 0, 0, {MakeTes3Ref(1, "FloorStat", 0, 0, 0)});
    if (withRuntimeFixture) {
        AddTes3CellRecord(esm, "RegionCell", 0x1, 0, 0, {MakeTes3Ref(1, "FloorStat", 0, 0, 0)}, "TestRegion");
    }
    return esm;
}

bool ParseSingleObject(const char *type, const Bytes &payload)
{
    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Record(esm, type, payload);
    AddTes3CellRecord(esm, "DummyCell", 0x1, 0, 0, {});
    EsmPlugin plugin;
    std::string error;
    return EsmReader::Parse(esm.b.data(), esm.b.size(), plugin, error);
}

double Brightness(const RenderEnvironment &env)
{
    return env.sunColor.x + env.sunColor.y + env.sunColor.z + env.ambient.x + env.ambient.y + env.ambient.z;
}

std::filesystem::path tempDirM16()
{
    return std::filesystem::temp_directory_path() / "openck_m16_test";
}

void AimPlayerAt(GameSession &session, const Vec3 &targetPos, float targetHeight = 1.05f)
{
    const Vec3 p = session.PlayerPosition();
    const float dx = targetPos.x - p.x;
    const float dy = (targetPos.y + targetHeight) - (p.y + 1.5f * session.PlayerScale());
    const float dz = targetPos.z - p.z;
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    session.SetPlayerAim(std::atan2(dx, -dz), std::asin(dy / std::max(len, 1.0e-4f)));
}

// ---- Tests --------------------------------------------------------------------

void TestSyntheticScriptAndRegion(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "m16_synth";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));
    const Bytes esm = BuildM16Esm();
    const std::filesystem::path esmPath = dataDir / "m16.esm";
    CHECK(WriteBytes(esmPath, esm.b));
    const Bytes navEsm = BuildM16Esm(true);
    const std::filesystem::path navEsmPath = dataDir / "m16_nav.esm";
    CHECK(WriteBytes(navEsmPath, navEsm.b));
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "navfloor.nif", BuildQuadNif4(500.0f)));
    const Bytes runtimeEsm = BuildM16Esm(false, true);
    CHECK(WriteBytes(dataDir / "m16_runtime.esm", runtimeEsm.b));
    const Bytes runtimeNavEsm = BuildM16Esm(true, true);
    CHECK(WriteBytes(dataDir / "m16_runtime_nav.esm", runtimeNavEsm.b));

    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    CHECK(error.empty());

    const EsmObject *scriptObj = plugin.FindObjectByEditorId("TestScript");
    CHECK(scriptObj != nullptr && scriptObj->type == "SCPT" && scriptObj->mwScript.present);
    if (scriptObj != nullptr) {
        CHECK(scriptObj->mwScript.id == "TestScript");
        CHECK(scriptObj->mwScript.numShorts == 2 && scriptObj->mwScript.numLongs == 1 &&
              scriptObj->mwScript.numFloats == 1);
        CHECK(scriptObj->mwScript.stringTableSize == 15);
        CHECK(ContainsCI(scriptObj->mwScript.source, "Begin TestScript"));
        CHECK(ContainsCI(scriptObj->mwScript.source, "Journal \"m16_quest\" 20"));
        CHECK(scriptObj->mwScript.varNames.size() == 3);
        if (scriptObj->mwScript.varNames.size() == 3) {
            CHECK(scriptObj->mwScript.varNames[0] == "x");
            CHECK(scriptObj->mwScript.varNames[1] == "total");
            CHECK(scriptObj->mwScript.varNames[2] == "bonus");
        }
    }
    const EsmObject *regionObj = plugin.FindObjectByEditorId("TestRegion");
    CHECK(regionObj != nullptr && regionObj->type == "REGN" && regionObj->region.present);
    if (regionObj != nullptr) {
        CHECK(regionObj->fullName == "Test Region");
        const uint8_t expected[10] = {10, 20, 30, 10, 20, 0, 10, 0, 0, 0};
        bool matches = true;
        for (int i = 0; i < 10; ++i) {
            if (regionObj->region.weatherProbabilities[i] != expected[i])
                matches = false;
        }
        CHECK(matches);
        CHECK(regionObj->region.mapColor == 0x00AABBCC);
    }
    const EsmCell *startCell = plugin.FindCell("StartCell");
    CHECK(startCell != nullptr && startCell->regionEditorId == "TestRegion");

    // Truncated SCPT / REGN records are rejected.
    {
        Bytes badSchd;
        AddZStringSub(badSchd, "NAME", "BadScript"); // no SCHD
        CHECK(!ParseSingleObject("SCPT", badSchd));
        Bytes shortSchd;
        AddTes3Sub(shortSchd, "SCHD", Bytes(20, 0));
        AddZStringSub(shortSchd, "SCTX", "Begin Bad\nEnd Bad");
        CHECK(!ParseSingleObject("SCPT", shortSchd));
        Bytes badWeat;
        AddZStringSub(badWeat, "NAME", "BadRegion");
        AddTes3Sub(badWeat, "WEAT", Bytes(5, 0));
        CHECK(!ParseSingleObject("REGN", badWeat));
        Bytes badCnam;
        AddZStringSub(badCnam, "NAME", "BadRegion2");
        Bytes weat(10, 0);
        AddTes3Sub(badCnam, "WEAT", weat);
        AddTes3Sub(badCnam, "CNAM", Bytes(2, 0));
        CHECK(!ParseSingleObject("REGN", badCnam));
    }

    // GLOB / GMST / LEVI / LEVC / PGRD / CREA / BSGN parsing.
    {
        Bytes recs;
        AppendTes3Header(recs);
        {
            Bytes p;
            AddZStringSub(p, "NAME", "TestTimeScale");
            AddZStringSub(p, "FNAM", "f");
            Bytes fltv;
            fltv.F32(30.0f);
            AddTes3Sub(p, "FLTV", fltv);
            AddTes3Record(recs, "GLOB", p);
            Bytes p2;
            AddZStringSub(p2, "NAME", "TestDay");
            AddZStringSub(p2, "FNAM", "l");
            Bytes intv;
            intv.I32(16);
            AddTes3Sub(p2, "INTV", intv);
            AddTes3Record(recs, "GLOB", p2);
        }
        {
            Bytes p;
            AddZStringSub(p, "NAME", "fTestSetting");
            Bytes fltv;
            fltv.F32(0.25f);
            AddTes3Sub(p, "FLTV", fltv);
            AddTes3Record(recs, "GMST", p);
            Bytes p2;
            AddZStringSub(p2, "NAME", "iTestSetting");
            Bytes intv;
            intv.I32(7);
            AddTes3Sub(p2, "INTV", intv);
            AddTes3Record(recs, "GMST", p2);
        }
        {
            Bytes p;
            AddZStringSub(p, "NAME", "TestLevItem");
            Bytes data;
            data.I32(1);
            AddTes3Sub(p, "DATA", data);
            Bytes nnam;
            nnam.U8(25);
            AddTes3Sub(p, "NNAM", nnam);
            Bytes indx;
            indx.U32(2);
            AddTes3Sub(p, "INDX", indx);
            AddZStringSub(p, "INAM", "TestSword");
            Bytes lvl;
            lvl.U16(1);
            AddTes3Sub(p, "INTV", lvl);
            AddZStringSub(p, "INAM", "TestCuirass");
            Bytes lvl2;
            lvl2.U16(4);
            AddTes3Sub(p, "INTV", lvl2);
            AddTes3Record(recs, "LEVI", p);
            Bytes pc;
            AddZStringSub(pc, "NAME", "TestLevCreature");
            AddTes3Sub(pc, "DATA", data);
            AddTes3Sub(pc, "NNAM", nnam);
            AddTes3Sub(pc, "INDX", indx);
            AddZStringSub(pc, "INAM", "TestRat");
            AddTes3Sub(pc, "INTV", lvl);
            AddZStringSub(pc, "INAM", "TestGuar");
            AddTes3Sub(pc, "INTV", lvl2);
            AddTes3Record(recs, "LEVC", pc);
        }
        {
            Bytes p;
            AddZStringSub(p, "NAME", "TestPathCell");
            Bytes data;
            data.I32(3);
            data.I32(-2);
            data.U16(1024);
            data.U16(2);
            AddTes3Sub(p, "DATA", data);
            Bytes pgrp;
            pgrp.I32(10);
            pgrp.I32(20);
            pgrp.I32(30);
            pgrp.U8(0);
            pgrp.U8(1);
            pgrp.U16(0);
            pgrp.I32(110);
            pgrp.I32(120);
            pgrp.I32(130);
            pgrp.U8(0);
            pgrp.U8(0);
            pgrp.U16(0);
            AddTes3Sub(p, "PGRP", pgrp);
            Bytes pgrc;
            pgrc.U32(1);
            AddTes3Sub(p, "PGRC", pgrc);
            AddTes3Record(recs, "PGRD", p);
        }
        {
            Bytes p;
            AddZStringSub(p, "NAME", "TestRat");
            AddZStringSub(p, "MODL", "r\\TestRat.nif");
            AddZStringSub(p, "FNAM", "Test Rat");
            Bytes npdt;
            npdt.I32(0);
            npdt.I32(3);
            for (int i = 0; i < 8; ++i)
                npdt.I32(40 + i);
            npdt.I32(38);
            npdt.I32(5);
            npdt.I32(400);
            npdt.I32(0);
            npdt.I32(90);
            npdt.I32(20);
            npdt.I32(1);
            for (int i = 0; i < 6; ++i)
                npdt.I32(i + 1);
            npdt.I32(0);
            AddTes3Sub(p, "NPDT", npdt);
            Bytes flag;
            flag.I32(72);
            AddTes3Sub(p, "FLAG", flag);
            AddZStringSub(p, "NPCS", "TestBite");
            AddZStringSub(p, "SCRI", "TestScript");
            Bytes aidt;
            aidt.U16(20);
            aidt.U8(90);
            aidt.U8(20);
            aidt.U8(10);
            aidt.Zeros(3);
            aidt.I32(0);
            AddTes3Sub(p, "AIDT", aidt);
            AddTes3Record(recs, "CREA", p);
        }
        {
            Bytes p;
            AddZStringSub(p, "NAME", "TestSign");
            AddZStringSub(p, "FNAM", "Test Sign");
            AddZStringSub(p, "NPCS", "TestPower");
            AddTes3Record(recs, "BSGN", p);
        }
        AddTes3CellRecord(recs, "DummyCell", 0x1, 0, 0, {});
        Bytes lockedRef = MakeTes3Ref(9, "FloorStat", 10, 20, 30);
        Bytes lockFltv;
        lockFltv.I32(25);
        AddTes3Sub(lockedRef, "FLTV", lockFltv);
        AddZStringSub(lockedRef, "KNAM", "TestKey");
        AddZStringSub(lockedRef, "TNAM", "TestTrap");
        AddTes3CellRecord(recs, "LockCell", 0x1, 0, 0, {lockedRef});

        EsmPlugin extra;
        std::string parseError;
        CHECK(EsmReader::Parse(recs.b.data(), recs.b.size(), extra, parseError));
        const EsmCell *lockCell = extra.FindCell("LockCell");
        CHECK(lockCell != nullptr && lockCell->refs.size() == 1);
        if (lockCell != nullptr && !lockCell->refs.empty()) {
            CHECK(lockCell->refs[0].lockLevel == 25);
            CHECK(lockCell->refs[0].keyEditorId == "TestKey");
            CHECK(lockCell->refs[0].trapEditorId == "TestTrap");
        }
        float fval = 0.0f;
        int ival = 0;
        CHECK(extra.GetGlobalFloat("TestTimeScale", fval) && std::fabs(fval - 30.0f) < 1e-5f);
        CHECK(extra.GetGlobalFloat("TestDay", fval) && std::fabs(fval - 16.0f) < 1e-5f);
        CHECK(extra.GetGameSettingFloat("fTestSetting", fval) && std::fabs(fval - 0.25f) < 1e-6f);
        CHECK(extra.GetGameSettingInt("iTestSetting", ival) && ival == 7);
        const EsmObject *levi = extra.FindObjectByEditorId("TestLevItem");
        CHECK(levi != nullptr && levi->type == "LEVI" && levi->leveledList.present);
        if (levi != nullptr) {
            CHECK(levi->leveledList.flags == 1 && levi->leveledList.chanceNone == 25);
            CHECK(levi->leveledList.items.size() == 2);
            if (levi->leveledList.items.size() == 2) {
                CHECK(levi->leveledList.items[0].editorId == "TestSword" && levi->leveledList.items[0].level == 1);
                CHECK(levi->leveledList.items[1].editorId == "TestCuirass" && levi->leveledList.items[1].level == 4);
            }
        }
        const EsmObject *levc = extra.FindObjectByEditorId("TestLevCreature");
        CHECK(levc != nullptr && levc->type == "LEVC" && levc->leveledList.items.size() == 2);
        const EsmPathgridData *pg = extra.FindPathgrid("testpathcell");
        CHECK(pg != nullptr && pg->present && pg->gridX == 3 && pg->gridY == -2 && pg->granularity == 1024);
        if (pg != nullptr) {
            CHECK(pg->points.size() == 2 && pg->edges.size() == 1);
            if (pg->points.size() == 2 && pg->edges.size() == 1) {
                CHECK(pg->points[0].x == 10 && pg->points[0].z == 30 && pg->points[0].connectionCount == 1);
                CHECK(pg->points[1].x == 110 && pg->edges[0].first == 0 && pg->edges[0].second == 1);
            }
        }
        const EsmObject *crea = extra.FindObjectByEditorId("TestRat");
        CHECK(crea != nullptr && crea->type == "CREA" && crea->creature.present);
        if (crea != nullptr) {
            CHECK(crea->creature.level == 3 && crea->creature.health == 38 && crea->creature.fatigue == 400);
            CHECK(crea->creature.combat == 90 && crea->creature.stealth == 1 && crea->creature.attack[5] == 6);
            CHECK(crea->creature.flags == 72);
            CHECK(crea->spells.size() == 1 && crea->spells[0] == "TestBite");
            CHECK(crea->scriptEditorId == "TestScript");
            CHECK(crea->aiData.present && crea->aiData.hello == 20 && crea->aiData.fight == 90 &&
                  crea->aiData.flee == 20 && crea->aiData.alarm == 10);
        }
        const EsmObject *sign = extra.FindObjectByEditorId("TestSign");
        CHECK(sign != nullptr && sign->type == "BSGN" && sign->fullName == "Test Sign");
        if (sign != nullptr)
            CHECK(sign->spells.size() == 1 && sign->spells[0] == "TestPower");

        Bytes badCrea;
        AddZStringSub(badCrea, "NAME", "BadCrea");
        Bytes shortNpdt(40, 0);
        AddTes3Sub(badCrea, "NPDT", shortNpdt);
        CHECK(!ParseSingleObject("CREA", badCrea));
        Bytes badPgrp;
        AddZStringSub(badPgrp, "NAME", "BadPgrp");
        AddTes3Sub(badPgrp, "PGRP", Bytes(5, 0));
        CHECK(!ParseSingleObject("PGRD", badPgrp));
    }

    // Direct MWScript execution with mock host callbacks.
    {
        MwScriptHost host;
        std::map<std::string, int> journalStages;
        std::map<std::string, int> itemCounts;
        std::vector<std::string> messages;
        int addTopicCalls = 0;
        host.journal = [&](const std::string &id, int stage) {
            journalStages[id] = stage;
            return true;
        };
        host.addTopic = [&](const std::string &) {
            ++addTopicCalls;
            return true;
        };
        host.messageBox = [&](const std::string &text) { messages.push_back(text); };
        host.addItem = [&](const std::string &id, int count) {
            itemCounts[id] += count;
            return true;
        };
        host.removeItem = [&](const std::string &id, int count) {
            if (itemCounts[id] < count)
                return false;
            itemCounts[id] -= count;
            return true;
        };
        host.getItemCount = [&](const std::string &id) {
            const auto it = itemCounts.find(id);
            return it == itemCounts.end() ? 0 : it->second;
        };
        host.getJournalIndex = [&](const std::string &id) {
            const auto it = journalStages.find(id);
            return it == journalStages.end() ? 0 : it->second;
        };
        host.menuMode = []() { return 0; };
        host.goodbye = [&]() {};
        MwScriptResult result = MwScript::Execute(kSyntheticScript, host);
        CHECK(result.ok);
        if (!result.ok)
            std::fprintf(stderr, "MwScript error: %s\n", result.error.c_str());
        CHECK(result.locals["x"] == 2.0);
        CHECK_NEAR(result.locals["total"], 11.0, 1e-6);
        CHECK_NEAR(result.locals["bonus"], 4.0, 1e-6);
        CHECK(journalStages["m16_quest"] == 20);
        CHECK(itemCounts["TestTrinket"] == 2);
        CHECK(messages.size() == 1 && messages[0] == "M16 OK");
        CHECK(result.unsupported == 0);

        MwScriptHost host2;
        std::vector<std::string> branchMessages;
        host2.messageBox = [&](const std::string &text) { branchMessages.push_back(text); };
        MwScriptResult branchResult = MwScript::Execute(
            "short y\nset y to 3\nif ( y == 2 )\nMessageBox \"a\"\nelseif ( y == 3 )\nMessageBox \"b\"\n"
            "else\nMessageBox \"c\"\nendif\n",
            host2);
        CHECK(branchResult.ok);
        CHECK(branchMessages.size() == 1 && branchMessages[0] == "b");

        // Compiled SCDT bytecode fallback: same behavior with no SCTX source.
        {
            auto bytes = [](std::initializer_list<int> values) {
                std::vector<uint8_t> out;
                for (int v : values)
                    out.push_back(static_cast<uint8_t>(v));
                return out;
            };
            MwScriptRecord bc;
            bc.present = true;
            bc.numShorts = 1;
            bc.varNames = {"counter"};
            std::vector<uint8_t> program = bytes({
                0x06, 0x01, 0x02, 0x09, 0x20, 0x73, 0x01, 0x00, 0x20, 0x3d, 0x3d, 0x20, 0x30,
                0x05, 0x01, 0x73, 0x01, 0x00, 0x02, 0x20, 0x31,
                0x00, 0x10, 0x0b, 0x00,
                'c', 'o', 'm', 'p', 'i', 'l', 'e', 'd', ' ', 'o', 'k',
                0x00, 0x00,
                0x07, 0x01, 0x01,
                0x05, 0x01, 0x73, 0x01, 0x00, 0x02, 0x20, 0x32,
                0x09, 0x01,
            });
            // Second small program appends AddTopic "bc_topic" when GetJournalIndex == 20.
            const std::string topic = "bc_topic";
            program.insert(program.end(), {0x06, 0x01, 0x01, 0x15});
            program.insert(program.end(), {0x20, 0x58, 0xcd, 0x10, 0x20, 0x64, 0x08});
            program.insert(program.end(), topic.begin(), topic.end());
            program.insert(program.end(), {0x20, 0x3d, 0x3d, 0x20, 0x32, 0x30});
            program.insert(program.end(), {0x22, 0x10, 0x08});
            program.insert(program.end(), topic.begin(), topic.end());
            program.insert(program.end(), {0x09, 0x01, 0x01, 0x01});
            bc.compiled = program;

            MwScriptHost bcHost;
            std::vector<std::string> bcMessages;
            int bcTopics = 0;
            bcHost.messageBox = [&](const std::string &text) { bcMessages.push_back(text); };
            bcHost.addTopic = [&](const std::string &) {
                ++bcTopics;
                return true;
            };
            bcHost.getJournalIndex = [](const std::string &id) { return id == "bc_topic" ? 20 : 0; };
            MwScriptResult r1 = MwScript::ExecuteRecord(bc, bcHost);
            CHECK(r1.ok);
            CHECK(r1.unsupported == 0);
            CHECK(r1.locals["counter"] == 1.0);
            CHECK(bcMessages.size() == 1 && bcMessages[0] == "compiled ok");
            CHECK(bcTopics == 1);
            MwScriptResult r2 = MwScript::ExecuteRecord(bc, bcHost, &r1.locals);
            CHECK(r2.ok && r2.locals["counter"] == 2.0);
            CHECK(bcMessages.size() == 1);
            std::map<std::string, double> otherLocals{{"counter", 5.0}};
            MwScriptResult r3 = MwScript::ExecuteRecord(bc, bcHost, &otherLocals);
            CHECK(r3.ok && r3.locals["counter"] == 2.0);
            CHECK(bcMessages.size() == 1);

            // Expansion SCDT opcodes/functions: compiled execution through the real VM paths.
            {
                auto appendF32 = [](std::vector<uint8_t> &out, float v) {
                    uint8_t raw[4];
                    std::memcpy(raw, &v, 4);
                    out.insert(out.end(), raw, raw + 4);
                };
                MwScriptRecord eb;
                eb.present = true;
                eb.numShorts = 2;
                eb.numFloats = 2;
                eb.varNames = {"loopvar", "other", "time", "tmp"};
                std::vector<uint8_t> prog = bytes({
                    0x05, 0x01, 0x73, 0x01, 0x00, 0x02, 0x20, 0x30,             // set loopvar = 0
                    0x0a, 0x01, 0x01, 0x08, 0x20, 0x73, 0x01, 0x00, 0x20, 0x3c,
                    0x20, 0x33,                                                  // while ( loopvar < 3 )
                    0x05, 0x01, 0x73, 0x01, 0x00, 0x08, 0x20, 0x73, 0x01, 0x00,
                    0x20, 0x31, 0x20, 0x2b,                                     // set loopvar = loopvar + 1
                    0xdc, 0x10,                                                  // expression statement
                    0x0b, 0x01,                                                  // endwhile
                    0x05, 0x01, 0x66, 0x02, 0x00, 0x02, 0x20, 0x39,             // set tmp = 9
                    0x05, 0x01, 0x66, 0x01, 0x00, 0x09, 0x20, 0x58, 0xac, 0x11,
                    0x20, 0x66, 0x02, 0x00, 0x00,                               // set time = GetSquareRoot tmp
                    0x06, 0x01, 0x01, 0x07, 0x20, 0x66, 0x01, 0x00, 0x3e, 0x3d,
                    0x31,                                                        // if ( time>=1 ) compact
                    0xdc, 0x10,                                                  // expression statement
                    0x09, 0x01,                                                  // endif
                    0x05, 0x01, 0x73, 0x02, 0x00, 0x05, 0x20, 0x58, 0x57, 0x11,
                    0x00,                                                        // set other = GetLevel
                    0xb3, 0x11, 0xb7, 0x11, 0xb8, 0x11, 0xb4, 0x11, 0x9a, 0x11,
                    0xb9, 0x11,                                                  // werewolf/moon/forcerun/acrobatics
                    0x91, 0x11,                                                  // SetWaterLevel
                });
                appendF32(prog, 500.0f);
                prog.push_back(0x92); prog.push_back(0x11);                  // ModWaterLevel
                appendF32(prog, 100.0f);
                prog.push_back(0xa5); prog.push_back(0x11);                  // HurtCollidingActor
                appendF32(prog, 500.0f);
                prog.push_back(0x62); prog.push_back(0x11);                  // Face
                appendF32(prog, 1.0f);
                appendF32(prog, 0.0f);
                prog.push_back(0x8e); prog.push_back(0x11);                  // SetScale
                appendF32(prog, 1.5f);
                prog.push_back(0xad); prog.push_back(0x11); prog.push_back(0x01); prog.push_back('x');
                prog.push_back(0xab); prog.push_back(0x11); prog.push_back(0x01); prog.push_back(0x00);
                prog.push_back(0x05); prog.push_back(0x01); prog.push_back(0x6d); prog.push_back(0x10);
                const std::string memberRef = "werehungerScript";
                prog.insert(prog.end(), memberRef.begin(), memberRef.end());
                prog.insert(prog.end(), {0x73, 0x01, 0x00, 0x02, 0x20, 0x31}); // set ref.local
                for (int fid : {0x110b, 0x1114, 0x1182, 0x118a, 0x11a3, 0x11a4, 0x11ae, 0x11b5, 0x1190}) {
                    prog.insert(prog.end(), {0x05, 0x01, 0x66, 0x01, 0x00, 0x05, 0x20, 0x58,
                                             static_cast<uint8_t>(fid & 0xff),
                                             static_cast<uint8_t>((fid >> 8) & 0xff), 0x00});
                }
                prog.insert(prog.end(), {0x01, 0x01});
                eb.compiled = std::move(prog);

                MwScriptHost ebHost;
                std::vector<std::pair<std::string, std::vector<std::string>>> cmds;
                ebHost.executeCommand = [&](const std::string &target, const std::string &command,
                                            const std::vector<std::string> &args) {
                    cmds.emplace_back(command, args);
                    (void)target;
                    return true;
                };
                ebHost.getPlayerLevel = []() { return 12; };
                std::vector<std::string> fnNames;
                ebHost.evaluateFunction = [&](const std::string &name, const std::vector<std::string> &, double &out) {
                    fnNames.push_back(name);
                    out = name == "getsquareroot" ? 3.0 : 4.0;
                    return true;
                };
                bool refLocalSet = false;
                std::string refLocalName;
                int refLocalIndex = -1;
                bool refLocalFloat = true;
                double refLocalValue = 0.0;
                ebHost.setRefLocalIndexed = [&](const std::string &ref, int index, bool isFloat, double value) {
                    refLocalSet = true;
                    refLocalName = ref;
                    refLocalIndex = index;
                    refLocalFloat = isFloat;
                    refLocalValue = value;
                    return true;
                };
                MwScriptResult er = MwScript::ExecuteCompiled(eb, ebHost);
                CHECK(er.ok);
                CHECK(er.unsupported == 0);
                CHECK_NEAR(er.locals["loopvar"], 3.0, 1e-6);
                CHECK_NEAR(er.locals["other"], 12.0, 1e-6);
                CHECK_NEAR(er.locals["time"], 4.0, 1e-6);
                int exprStmts = 0;
                for (const auto &cmd : cmds)
                    if (cmd.first == "exprstmt")
                        ++exprStmts;
                CHECK(exprStmts == 4);
                auto hasCmd = [&](const char *name) {
                    return std::any_of(cmds.begin(), cmds.end(),
                                       [&](const std::pair<std::string, std::vector<std::string>> &cmd) {
                                           return cmd.first == name;
                                       });
                };
                CHECK(hasCmd("becomewerewolf") && hasCmd("turnmoonred") && hasCmd("turnmoonwhite") &&
                      hasCmd("undowerewolf") && hasCmd("forcerun") && hasCmd("setwerewolfacrobatics") &&
                      hasCmd("hurtcollidingactor") && hasCmd("face") && hasCmd("setscale") &&
                      hasCmd("explodespell") && hasCmd("setdelete"));
                auto cmdArgs = [&](const char *name) -> std::vector<std::string> {
                    for (const auto &cmd : cmds)
                        if (cmd.first == name)
                            return cmd.second;
                    return {};
                };
                CHECK(cmdArgs("setwaterlevel") == std::vector<std::string>{"500"});
                CHECK(cmdArgs("modwaterlevel") == std::vector<std::string>{"100"});
                CHECK(refLocalSet && refLocalName == "werehungerScript" && refLocalIndex == 1 &&
                      !refLocalFloat && refLocalValue == 1.0);
                auto hasFn = [&](const char *name) {
                    return std::find(fnNames.begin(), fnNames.end(), name) != fnNames.end();
                };
                CHECK(hasFn("getsquareroot") && hasFn("getinterior") && hasFn("getstandingactor") &&
                      hasFn("getparalysis") && hasFn("getpcsneaking") && hasFn("getcollidingpc") &&
                      hasFn("getcollidingactor") && hasFn("getweapondrawn") && hasFn("iswerewolf") &&
                      hasFn("getwaterlevel"));
            }

            // Talking animation layer nudges the head/jaw pose while preserving validity.
            const anim::Skeleton talkSkeleton = anim::MakeHumanoidSkeleton();
            std::vector<anim::Transform> talkPose;
            for (const anim::Bone &bone : talkSkeleton.bones)
                talkPose.push_back(bone.localBindPose);
            anim::Transform headBefore;
            size_t headIndex = talkSkeleton.bones.size();
            for (size_t i = 0; i < talkSkeleton.bones.size(); ++i) {
                if (LowerAscii(talkSkeleton.bones[i].name).find("head") != std::string::npos) {
                    headIndex = i;
                    headBefore = talkPose[i];
                    break;
                }
            }
            CHECK(headIndex < talkPose.size());
            ApplyTalkingPose(talkSkeleton, talkPose, 1.3f);
            if (headIndex < talkPose.size()) {
                CHECK(std::fabs(talkPose[headIndex].rotation.x - headBefore.rotation.x) > 1.0e-5f ||
                      std::fabs(talkPose[headIndex].rotation.w - headBefore.rotation.w) > 1.0e-5f);
                CHECK(std::isfinite(talkPose[headIndex].rotation.x) &&
                      std::isfinite(talkPose[headIndex].rotation.w));
            }
        }

        // Real-script syntax: unparenthesized/comma function calls, globals, events, ref locals, commands.
        MwScriptHost host3;
        std::map<std::string, double> globals3{{"m16_global", 2.5}};
        std::vector<std::pair<std::string, std::string>> commands3;
        host3.getJournalIndex = [](const std::string &id) { return id == "m16_quest" ? 20 : 0; };
        host3.getDistance = [](const std::string &id) { return id == "Player" ? 100.0 : 0.0; };
        host3.evaluateFunction = [](const std::string &name, const std::vector<std::string> &args, double &out) {
            if (name == "getcurrentweather") {
                out = 6.0;
                return true;
            }
            if (name == "onactivate") {
                out = 1.0;
                return true;
            }
            if (name == "random" && !args.empty()) {
                out = 7.0;
                return true;
            }
            return false;
        };
        host3.getRefLocal = [](const std::string &ref, const std::string &local) {
            return ref == "OtherRef" && local == "state" ? 5.0 : 0.0;
        };
        host3.evaluateFunctionOnTarget = [](const std::string &target, const std::string &name,
                                            const std::vector<std::string> &, double &out) {
            if (target == "OtherRef" && name == "getdisabled") {
                out = 0.0;
                return true;
            }
            return false;
        };
        std::map<std::string, double> refLocals3;
        host3.setRefLocal = [&](const std::string &ref, const std::string &local, double value) {
            refLocals3[LowerAscii(ref) + "." + LowerAscii(local)] = value;
            return true;
        };
        host3.getGlobal = [&](const std::string &name, double &out) {
            const auto it = globals3.find(LowerAscii(name));
            if (it == globals3.end())
                return false;
            out = it->second;
            return true;
        };
        host3.setGlobal = [&](const std::string &name, double value) {
            const std::string lower = LowerAscii(name);
            if (lower == "m16_global") {
                globals3[lower] = value;
                return true;
            }
            return false;
        };
        host3.executeCommand = [&](const std::string &target, const std::string &command,
                                   const std::vector<std::string> &args) {
            commands3.emplace_back(target, command);
            return true;
        };
        MwScriptResult syntaxResult = MwScript::Execute(
            "short flag\n"
            "if ( GetJournalIndex m16_quest == 20 && GetDistance, Player < 500 )\n"
            "  set flag to 1\n"
            "endif\n"
            "if ( GetCurrentWeather >= 5 && OnActivate == 1 )\n"
            "  set flag to flag + Random 10\n"
            "endif\n"
            "if ( \"OtherRef\".state == 5 )\n"
            "  set flag to flag + 100\n"
            "endif\n"
            "if ( OtherRef->GetDisabled == 0 )\n"
            "  set flag to flag + 1000\n"
            "endif\n"
            "if ( m16_global > 2 )\n"
            "  set m16_global to 9\n"
            "endif\n"
            "set \"Partner Ref\".doorLocked to 1\n"
            "SetAngle, y, 45\n"
            "Fargoth->ForceSneak\n",
            host3);
        CHECK(syntaxResult.ok);
        if (!syntaxResult.ok)
            std::fprintf(stderr, "MwScript syntax error: %s\n", syntaxResult.error.c_str());
        CHECK_NEAR(syntaxResult.locals["flag"], 1108.0, 1e-6);
        CHECK_NEAR(globals3["m16_global"], 9.0, 1e-6);
        CHECK_NEAR(refLocals3["partner ref.doorlocked"], 1.0, 1e-6);
        CHECK(commands3.size() == 2);
        if (commands3.size() == 2) {
            CHECK(commands3[0].first.empty() && commands3[0].second == "setangle");
            CHECK(commands3[1].first == "Fargoth" && commands3[1].second == "forcesneak");
        }

        // Phase 6d MwScript & SCDT parity: 0x56 unresolved locals, 0x6d/0x72 member read+write,
        // 0x10dc/0x1138/0x10c3/0x1197/0x1199/0x11b6/0x11bb/0x11bc opcodes, unary -1, &&/||/(),
        // % modulo, PlaceItem 0x66 local args, and source/compiled host fallback parity.
        {
            auto appendF32 = [](std::vector<uint8_t> &out, float v) {
                uint8_t raw[4];
                std::memcpy(raw, &v, 4);
                out.insert(out.end(), raw, raw + 4);
            };
            MwScriptRecord bc6d;
            bc6d.present = true;
            bc6d.numShorts = 2;
            bc6d.numFloats = 1;
            bc6d.varNames = {"a", "b", "xposi"};
            std::vector<uint8_t> prog;
            auto pushBytes = [&](std::initializer_list<uint8_t> b) {
                prog.insert(prog.end(), b);
            };
            // 1) 0x56 unresolved local: set __unresolved_1 = -1 (with negative literal -1), read back.
            pushBytes({0x05, 0x01, 0x56, 0x01, 0x00, 0x03, 0x20, 0x2d, 0x31});
            //    if ( __unresolved_1 == -1 ) -> set a = 7 else set a = 9
            pushBytes({0x06, 0x01, 0x01, 0x0a, 0x20, 0x56, 0x01, 0x00, 0x20, 0x3d, 0x3d, 0x20, 0x2d, 0x31});
            pushBytes({0x05, 0x01, 0x73, 0x01, 0x00, 0x02, 0x20, 0x37});
            pushBytes({0x07, 0x01, 0x01});
            pushBytes({0x05, 0x01, 0x73, 0x01, 0x00, 0x02, 0x20, 0x39});
            pushBytes({0x09, 0x01});
            // 2) Parentheses + && + || precedence: (a == 7 && a == 9 || a == 7) => true -> set b = 10 % 4 (= 2)
            pushBytes({0x06, 0x01, 0x01, 0x23,
                       0x28, 0x20, 0x73, 0x01, 0x00, 0x20, 0x3d, 0x3d, 0x20, 0x37,
                       0x20, 0x26, 0x26,
                       0x20, 0x73, 0x01, 0x00, 0x20, 0x3d, 0x3d, 0x20, 0x39,
                       0x20, 0x7c, 0x7c,
                       0x20, 0x73, 0x01, 0x00, 0x20, 0x3d, 0x3d, 0x20, 0x37, 0x29});
            pushBytes({0x05, 0x01, 0x73, 0x02, 0x00, 0x07, 0x20, 0x31, 0x30, 0x20, 0x34, 0x20, 0x25});
            pushBytes({0x09, 0x01});
            // 3) 0x6d member write + read inside evalExpr (set ref.m1 = 42, read back into xposi).
            const std::string refId = "ref6d";
            pushBytes({0x05, 0x01, 0x6d, static_cast<uint8_t>(refId.size())});
            prog.insert(prog.end(), refId.begin(), refId.end());
            pushBytes({0x73, 0x01, 0x00, 0x03, 0x20, 0x34, 0x32});
            pushBytes({0x05, 0x01, 0x66, 0x01, 0x00, static_cast<uint8_t>(3 + refId.size() + 3)});
            pushBytes({0x20, 0x6d, static_cast<uint8_t>(refId.size())});
            prog.insert(prog.end(), refId.begin(), refId.end());
            pushBytes({0x73, 0x01, 0x00});
            // 4) PlaceItem "rock" xposi 20.0 30.0 40.0 where xposi is encoded as local float slot (66 01 00 00).
            const std::string rockId = "rock";
            pushBytes({0x95, 0x11, static_cast<uint8_t>(rockId.size())});
            prog.insert(prog.end(), rockId.begin(), rockId.end());
            pushBytes({0x66, 0x01, 0x00, 0x00});
            appendF32(prog, 20.0f);
            appendF32(prog, 30.0f);
            appendF32(prog, 40.0f);
            // 5) Missing opcodes 0x10c3, 0x1197, 0x1199, 0x11b6, 0x11bb, 0x11bc, 0x1138, 0x10dc.
            for (int fid : {0x10c3, 0x1197, 0x11b6, 0x11bb, 0x11bc, 0x10dc}) {
                pushBytes({0x05, 0x01, 0x73, 0x01, 0x00, 0x05, 0x20, 0x58,
                           static_cast<uint8_t>(fid & 0xff), static_cast<uint8_t>((fid >> 8) & 0xff), 0x00});
            }
            const std::string eqItem = "steel saber";
            pushBytes({0x05, 0x01, 0x73, 0x01, 0x00, static_cast<uint8_t>(7 + eqItem.size()),
                       0x20, 0x58, 0x99, 0x11, 0x20, 0x6f, static_cast<uint8_t>(eqItem.size())});
            prog.insert(prog.end(), eqItem.begin(), eqItem.end());
            pushBytes({0x05, 0x01, 0x73, 0x01, 0x00, 0x05, 0x20, 0x58, 0x38, 0x11, 27}); // GetEffect 27
            // 6) Host fallback parity: addtopic/startscript/unlock/playsound/addspell fall back to executeCommand.
            const std::string fbArg = "fb";
            pushBytes({0x22, 0x10, 0x02, 'f', 'b'}); // AddTopic "fb"
            pushBytes({0x1b, 0x10, 0x02, 'f', 'b'}); // StartScript "fb"
            pushBytes({0x37, 0x11});                 // Unlock (with no unlockRef)
            pushBytes({0x02, 0x10, 0x02, 'f', 'b'}); // PlaySound "fb"
            pushBytes({0x1d, 0x11, 0x02, 'f', 'b'}); // AddSpell "fb"
            pushBytes({0x01, 0x01});
            bc6d.compiled = std::move(prog);

            MwScriptHost h6d;
            std::map<std::string, double> refMem;
            std::vector<std::string> evalFns6d;
            std::vector<std::pair<std::string, std::vector<std::string>>> fbCmds;
            h6d.setRefLocalIndexed = [&](const std::string &ref, int idx, bool, double val) {
                refMem[LowerAscii(ref) + ":" + std::to_string(idx)] = val;
                return true;
            };
            h6d.getRefLocalIndexed = [&](const std::string &ref, int idx, bool, double &out) {
                out = refMem[LowerAscii(ref) + ":" + std::to_string(idx)];
                return true;
            };
            h6d.evaluateFunction = [&](const std::string &name, const std::vector<std::string> &args, double &out) {
                evalFns6d.push_back(name + (args.empty() ? std::string() : ":" + args[0]));
                out = name == "geteffect" ? 1.0 : 0.0;
                return true;
            };
            h6d.executeCommand = [&](const std::string &, const std::string &cmd,
                                     const std::vector<std::string> &args) {
                fbCmds.emplace_back(cmd, args);
                return true;
            };
            MwScriptResult res6d = MwScript::ExecuteCompiled(bc6d, h6d);
            CHECK(res6d.ok && res6d.unsupported == 0);
            CHECK_NEAR(res6d.locals["__unresolved_1"], -1.0, 1e-6);
            CHECK_NEAR(res6d.locals["b"], 2.0, 1e-6);
            CHECK_NEAR(res6d.locals["xposi"], 42.0, 1e-6);
            bool sawPlaceItem42 = false, sawAddTopic = false, sawStartScript = false, sawUnlock = false,
                 sawPlaySound = false, sawAddSpell = false;
            for (const auto &c : fbCmds) {
                if (c.first == "placeitem" && c.second.size() >= 2 && c.second[1] == "42")
                    sawPlaceItem42 = true;
                sawAddTopic |= (c.first == "addtopic");
                sawStartScript |= (c.first == "startscript");
                sawUnlock |= (c.first == "unlock");
                sawPlaySound |= (c.first == "playsound");
                sawAddSpell |= (c.first == "addspell");
            }
            CHECK(sawPlaceItem42 && sawAddTopic && sawStartScript && sawUnlock && sawPlaySound && sawAddSpell);
            auto hasEval = [&](const std::string &needle) {
                return std::find(evalFns6d.begin(), evalFns6d.end(), needle) != evalFns6d.end();
            };
            CHECK(hasEval("getchameleon") && hasEval("getweapontype") && hasEval("getwerewolfkills") &&
                  hasEval("getpcinjail") && hasEval("getpctraveling") && hasEval("getdisabled") &&
                  hasEval("hasitemequipped:steel saber") && hasEval("geteffect:27"));

            // Source parity check: modulo %, unary -, variable arg resolution in PlaceItem, fallback.
            std::vector<std::pair<std::string, std::vector<std::string>>> srcCmds;
            MwScriptHost hSrc;
            hSrc.evaluateFunction = [&](const std::string &name, const std::vector<std::string> &args, double &out) {
                if (name == "geteffect" && !args.empty() && LowerAscii(args[0]) == "seffectpoison") {
                    out = 1.0;
                    return true;
                }
                return false;
            };
            hSrc.executeCommand = [&](const std::string &, const std::string &cmd,
                                      const std::vector<std::string> &args) {
                srcCmds.emplace_back(cmd, args);
                return true;
            };
            MwScriptResult src6d = MwScript::Execute(
                "float xposi\n"
                "set xposi to 14 % 5 + 38\n"
                "if ( -xposi == -42 && GetEffect sEffectPoison == 1 )\n"
                "  PlaceItem \"rock\" xposi 20 30 40\n"
                "  AddTopic \"fb\"\n"
                "endif\n",
                hSrc);
            CHECK(src6d.ok && src6d.unsupported == 0);
            CHECK_NEAR(src6d.locals["xposi"], 42.0, 1e-6);
            bool sawSrcPlaceItem42 = false, sawSrcTopic = false;
            for (const auto &c : srcCmds) {
                if (c.first == "placeitem" && c.second.size() >= 2 && c.second[1] == "42")
                    sawSrcPlaceItem42 = true;
                if (c.first == "addtopic")
                    sawSrcTopic = true;
            }
            CHECK(sawSrcPlaceItem42 && sawSrcTopic);
        }
    }

    // GameSession script runtime + REGN environment + clock progression.
    GameSession session;
    error.clear();
    CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
    CHECK(session.IsInitialized());
    if (session.IsInitialized()) {
        CHECK(session.IsScriptActive("AutoTickScript")); // attached SCRI auto-scheduled on cell load
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( MenuMode == 0 )\n"
            "  Journal \"m16_live\" 30\n"
            "  AddItem \"TestTrinket\" 2\n"
            "  MessageBox \"Session script ran\"\n"
            "  \"TestChest\"->Disable\n"
            "  \"TestChest\"->Unlock\n"
            "endif\n",
            &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("m16_live") == 30);
        CHECK(session.ItemCount("TestTrinket") == 2);
        CHECK(session.IsRefDisabled("TestChest"));
        CHECK(session.IsRefUnlocked("TestChest"));
        bool sawMessage = false;
        for (const std::string &note : session.Notifications()) {
            if (note == "Session script ran")
                sawMessage = true;
        }
        CHECK(sawMessage);
        session.ShowMessage("M16 repeated notice");
        session.ShowMessage("M16 repeated notice");
        int repeatedCount = 0;
        for (const std::string &note : session.Notifications())
            repeatedCount += note == "M16 repeated notice" ? 1 : 0;
        CHECK(repeatedCount == 1);
        CHECK(!session.Notifications().empty() && session.Notifications().back() == "M16 repeated notice");
        error.clear();
        CHECK(session.ExecuteScriptSource("\"TestChest\"->Enable\n", &error));
        CHECK(!session.IsRefDisabled("TestChest"));
        // Phase 6d GameSession command & function parity checks.
        {
            RpgActiveEffect poisonFx;
            poisonFx.effectIndex = RpgEffect::Poison;
            poisonFx.effectName = RpgSystem::EffectName(RpgEffect::Poison);
            poisonFx.remaining = 10.0f;
            poisonFx.duration = 10.0f;
            session.Character().activeEffects.push_back(poisonFx);
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "short sawPoison\n"
                "short noWep\n"
                "if ( GetEffect sEffectPoison == 1 && GetWeaponType == -1 )\n"
                "  set sawPoison to 1\n"
                "  set noWep to 1\n"
                "endif\n"
                "if ( GetChameleon == 0 && GetWerewolfKills == 0 && GetPCinJail == 0 && GetPCTraveling == 0 )\n"
                "  \"TestNpc\"->SetPos x 1200\n"
                "  \"TestNpc\"->MoveWorld y 100\n"
                "  \"TestNpc\"->RotateWorld z 15\n"
                "  ModPCFacRep 5 \"Imperial\"\n"
                "  ModFactionReaction \"Imperial\" \"Thieves\" -10\n"
                "  PlayBink \"intro.bik\" 1\n"
                "  EnablePlayerJumping\n"
                "  DisableTeleporting\n"
                "  EnableTeleporting\n"
                "endif\n",
                &error));
            CHECK(error.empty());
            CHECK(session.UnsupportedScriptCommands().empty());
            session.Character().activeEffects.pop_back();
            error.clear();
            CHECK(session.ExecuteScriptSource("\"TestNpc\"->SetAtStart\n", &error));
            CHECK(error.empty());
            CHECK(session.UnsupportedScriptCommands().empty());
            CHECK(GameSession::IsScriptCommandSupported("EnableNameMenu"));
            CHECK(GameSession::IsScriptCommandSupported("SetPos"));
            CHECK(GameSession::IsScriptCommandSupported("MoveWorld"));
            CHECK(GameSession::IsScriptCommandSupported("Resurrect"));
            CHECK(GameSession::IsScriptCommandSupported("ModFight"));
            CHECK(GameSession::IsScriptCommandSupported("RaiseRank"));
            CHECK(GameSession::IsScriptCommandSupported("SetAtStart"));
        }
        error.clear();
        CHECK(!session.ExecuteScriptSource("if ( 1 == 1 )\nMessageBox \"broken\"\n", &error));
        CHECK(!error.empty());
        // Script MessageBox opens a blocking modal until dismissed.
        error.clear();
        CHECK(session.ExecuteScriptSource("MessageBox \"M16 modal notice\"\n", &error));
        CHECK(error.empty());
        CHECK(session.MessageBoxOpen());
        CHECK(session.MessageBoxText() == "M16 modal notice");
        session.DismissMessageBox();
        CHECK(!session.MessageBoxOpen());

        // while/endwhile loops + running/stopping real SCPT scripts with persistent locals.
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "short n\n"
            "set n to 0\n"
            "while ( n < 3 )\n"
            "  set n to n + 1\n"
            "endwhile\n"
            "if ( n == 3 )\n"
            "  MessageBox \"Loop OK\"\n"
            "endif\n",
            &error));
        CHECK(error.empty());
        bool sawLoop = false;
        for (const std::string &note : session.Notifications())
            if (note == "Loop OK")
                sawLoop = true;
        CHECK(sawLoop);
        error.clear();
        CHECK(session.StartScript("TestScript", &error));
        CHECK(error.empty());
        CHECK(session.IsScriptActive("TestScript"));
        session.Update(0.25f);
        CHECK(session.IsScriptActive("TestScript"));
        CHECK(session.GetJournalStage("auto_tick") == 10);
        CHECK(session.StopScript("TestScript"));
        CHECK(!session.IsScriptActive("TestScript"));
        error.clear();
        CHECK(session.StartScript("TimerScript", &error));
        CHECK(error.empty());
        CHECK(session.IsScriptActive("TimerScript"));
        session.Update(0.6f);
        bool timerFired = false;
        for (const std::string &note : session.Notifications())
            if (note == "Timer fired")
                timerFired = true;
        CHECK(timerFired);
        CHECK(!session.IsScriptActive("TimerScript"));

        // Soultrap marks a creature, killing it fills the smallest carried soul gem.
        {
            session.AddItem("TestSoulGem", 1, "MISC");
            session.SetPlayerGold(1000);
            session.Stats().magicka = 5000.0f;
            session.Character().skills[RpgSkillMysticism] = 100.0f;
            error.clear();
            CHECK(session.CreateSpell("Test Soul Trap", RpgEffect::Soultrap, -1, &error, 1, 60));
            CHECK(error.empty());
            std::string soulSpellId;
            for (const std::string &spell : session.Spellbook()) {
                if (spell.rfind("__custom_spell_", 0) == 0)
                    soulSpellId = spell;
            }
            CHECK(!soulSpellId.empty());
            CHECK(session.SelectSpell(soulSpellId));
            Vec3 soulPos{};
            bool foundSoulCreature = false;
            for (const NpcSnapshot &npc : session.Npcs()) {
                if (npc.baseEditorId == "TestSoulCreature") {
                    soulPos = npc.position;
                    foundSoulCreature = true;
                    break;
                }
            }
            CHECK(foundSoulCreature);
            session.SetPlayerPosition({soulPos.x + 0.8f, soulPos.y, soulPos.z});
            AimPlayerAt(session, soulPos);
            error.clear();
            CHECK(session.CastActiveSpell(&error));
            CHECK(error.empty());
            const Vec3 castPos = session.PlayerPosition();
            const float soulYaw = std::atan2(soulPos.x - castPos.x, -(soulPos.z - castPos.z));
            session.SetPlayerAim(soulYaw, 0.0f);
            bool soulCreatureDead = false;
            for (int i = 0; i < 12 && !soulCreatureDead; ++i) {
                session.Update(0.5f);
                session.MeleeAttack();
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (npc.baseEditorId == "TestSoulCreature" && !npc.alive)
                        soulCreatureDead = true;
                }
            }
            CHECK(soulCreatureDead);
            CHECK(session.FilledSoulGemCount("TestSoulGem") == 1);
            CHECK(session.ItemCount("TestSoulGem") == 1);
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "if ( Player->HasSoulGem \"testsoulcreature\" == 1 )\n  Journal \"soulgem_probe\" 5\nendif\n",
                &error));
            CHECK(error.empty());
            CHECK(session.GetJournalStage("soulgem_probe") == 5);
        }

        // Script Disable/Enable updates rendering flags and removes collision/raycast hits.
        {
            size_t npcIndex = session.World().cell.instances.size();
            for (size_t i = 0; i < session.World().cell.instances.size(); ++i) {
                if (session.World().cell.instances[i].baseEditorId == "TestNpc") {
                    npcIndex = i;
                    break;
                }
            }
            CHECK(npcIndex < session.World().cell.instances.size());
            if (npcIndex < session.World().cell.instances.size()) {
                const GameInstance &npcInst = session.World().cell.instances[npcIndex];
                const std::string npcRef = npcInst.refEditorId;
                const openck::BodyId npcBody = npcInst.body;
                CHECK(npcBody.IsValid());
                const openck::Vec3 rayOrigin{npcInst.position.x - 2.0f, npcInst.position.y + 0.8f, npcInst.position.z};
                const openck::RayHit beforeHit = session.World().physics.CastRay(rayOrigin, {4.0f, 0.0f, 0.0f});
                CHECK(beforeHit.hit && beforeHit.body.value == npcBody.value);
                error.clear();
                CHECK(session.ExecuteScriptSource("\"" + npcRef + "\"->Disable\n", &error));
                CHECK(error.empty());
                CHECK(session.IsRefDisabled(npcRef));
                CHECK(session.World().cell.instances[npcIndex].disabled);
                const openck::RayHit disabledHit = session.World().physics.CastRay(rayOrigin, {4.0f, 0.0f, 0.0f});
                CHECK(!disabledHit.hit || disabledHit.body.value != npcBody.value);
                error.clear();
                CHECK(session.ExecuteScriptSource("\"" + npcRef + "\"->Enable\n", &error));
                CHECK(error.empty());
                CHECK(!session.IsRefDisabled(npcRef));
                CHECK(!session.World().cell.instances[npcIndex].disabled);
                const openck::RayHit afterHit = session.World().physics.CastRay(rayOrigin, {4.0f, 0.0f, 0.0f});
                CHECK(afterHit.hit && afterHit.body.value == npcBody.value);
            }
        }

        // Remaining script commands: controls, rest menu, Cast, soul-gem commands, PlaceAtPC.
        {
            CHECK(session.PlayerMovementEnabled() && session.PlayerFightingEnabled() &&
                  session.PlayerMagicEnabled() && session.PlayerLookingEnabled());
            error.clear();
            CHECK(session.ExecuteScriptSource("DisablePlayerControls\n", &error));
            CHECK(error.empty());
            CHECK(!session.PlayerMovementEnabled() && !session.PlayerFightingEnabled() &&
                  !session.PlayerMagicEnabled() && !session.PlayerLookingEnabled());
            CHECK(session.ExecuteScriptSource("EnablePlayerMovement\nEnablePlayerLooking\n", &error));
            CHECK(session.PlayerMovementEnabled() && session.PlayerLookingEnabled());
            CHECK(!session.PlayerFightingEnabled() && !session.PlayerMagicEnabled());
            CHECK(session.ExecuteScriptSource("EnablePlayerFighting\nEnablePlayerMagic\n", &error));
            CHECK(session.PlayerFightingEnabled() && session.PlayerMagicEnabled());
            CHECK(session.ExecuteScriptSource("EnableRest\nShowRestMenu\n", &error));
            CHECK(session.IsRestEnabled());
            CHECK(session.TakeRestMenuRequest());
            CHECK(!session.TakeRestMenuRequest());
            CHECK(!session.ActiveSpellId().empty() || session.SelectSpell("__custom_spell_1"));
            CHECK(session.ExecuteScriptSource("Cast \"__custom_spell_1\"\n", &error));
            CHECK(session.ActiveSpellId() == "__custom_spell_1");

            const int gemCountBefore = session.ItemCount("TestSoulGem");
            const int filledBefore = session.FilledSoulGemCount("TestSoulGem");
            error.clear();
            CHECK(session.ExecuteScriptSource("AddSoulGem \"TestSoulGem\" \"TestSoulCreature\"\n", &error));
            CHECK(error.empty());
            CHECK(session.ItemCount("TestSoulGem") == gemCountBefore + 1);
            CHECK(session.FilledSoulGemCount("TestSoulGem") == filledBefore + 1);
            error.clear();
            CHECK(session.ExecuteScriptSource("RemoveSoulGem \"TestSoulCreature\"\n", &error));
            CHECK(error.empty());
            CHECK(session.ItemCount("TestSoulGem") == gemCountBefore);
            CHECK(session.FilledSoulGemCount("TestSoulGem") == filledBefore);

            const size_t beforePlace = session.World().cell.instances.size();
            error.clear();
            CHECK(session.ExecuteScriptSource("PlaceAtPC \"TestTrinket\" 1 128 0\n", &error));
            CHECK(error.empty());
            CHECK(session.World().cell.instances.size() == beforePlace + 1);

            // PlaceItem / PlaceItemCell / PlaceAtMe spawn scripted items at explicit game coords
            // or relative to the calling ref.
            const uint64_t revisionBeforePlaceItem = session.WorldRevision();
            const size_t beforePlaceItem = session.World().cell.instances.size();
            error.clear();
            CHECK(session.ExecuteScriptSource("PlaceItem \"TestTrinket\" 2000 2200 2300 45\n", &error));
            CHECK(error.empty());
            CHECK(session.World().cell.instances.size() == beforePlaceItem + 1);
            CHECK(session.WorldRevision() > revisionBeforePlaceItem);
            if (session.World().cell.instances.size() == beforePlaceItem + 1) {
                const GameInstance &placed = session.World().cell.instances[beforePlaceItem];
                CHECK(placed.baseEditorId == "TestTrinket");
                CHECK_NEAR(placed.position.x, 20.0, 1e-3);
                CHECK_NEAR(placed.position.y, 23.0, 1e-3);
                CHECK_NEAR(placed.position.z, -22.0, 1e-3);
            }
            const size_t beforePlaceCell = session.World().cell.instances.size();
            error.clear();
            CHECK(session.ExecuteScriptSource("PlaceItemCell \"TestTrinket\" \"StartCell\" 1200 1300 1400 0\n", &error));
            CHECK(error.empty());
            CHECK(session.World().cell.instances.size() == beforePlaceCell + 1);
            if (session.World().cell.instances.size() == beforePlaceCell + 1) {
                const GameInstance &placed = session.World().cell.instances[beforePlaceCell];
                CHECK(placed.baseEditorId == "TestTrinket");
                CHECK_NEAR(placed.position.x, 12.0, 1e-3);
                CHECK_NEAR(placed.position.y, 14.0, 1e-3);
                CHECK_NEAR(placed.position.z, -13.0, 1e-3);
            }
            const size_t beforeBadCell = session.World().cell.instances.size();
            error.clear();
            CHECK(session.ExecuteScriptSource("PlaceItemCell \"TestTrinket\" \"NoSuchCell\" 1 2 3 0\n", &error));
            CHECK(session.World().cell.instances.size() == beforeBadCell);
            std::string testAnchorRef;
            Vec3 testAnchorPos{};
            for (const GameInstance &inst : session.World().cell.instances) {
                if (inst.baseEditorId == "TestTicker") {
                    testAnchorRef = inst.refEditorId;
                    testAnchorPos = inst.position;
                    break;
                }
            }
            CHECK(!testAnchorRef.empty());
            if (!testAnchorRef.empty()) {
                const size_t beforePlaceMe = session.World().cell.instances.size();
                error.clear();
                CHECK(session.ExecuteScriptSource("\"" + testAnchorRef + "\"->PlaceAtMe \"TestTrinket\" 2 100 0\n",
                                                  &error));
                CHECK(error.empty());
                CHECK(session.World().cell.instances.size() == beforePlaceMe + 2);
                for (size_t i = beforePlaceMe; i < session.World().cell.instances.size(); ++i) {
                    CHECK(session.World().cell.instances[i].baseEditorId == "TestTrinket");
                    const float dx = session.World().cell.instances[i].position.x - testAnchorPos.x;
                    const float dz = session.World().cell.instances[i].position.z - testAnchorPos.z;
                    CHECK(std::sqrt(dx * dx + dz * dz) < 1.5f);
                }
                error.clear();
                CHECK(session.ExecuteScriptSource("\"" + testAnchorRef + "\"->PlaceAtMe \"TestTrinket\" 0 100 0\n",
                                                  &error));
                CHECK(error.empty());
                CHECK(session.World().cell.instances.size() == beforePlaceMe + 2);
            }
        }

        // Encumbrance enforcement + dropping spawns a real world pickup.
        CHECK(session.AddItem("TestTrinket", 3000, "MISC"));
        CHECK(session.IsOverEncumbered());
        CHECK(session.CurrentWeight() > session.MaxEncumbrance());
        CHECK(session.RemoveItem("TestTrinket", 3000));
        CHECK(!session.IsOverEncumbered());
        CHECK(session.AddItem("TestTrinket", 1, "MISC"));
        const size_t instancesBeforeDrop = session.World().cell.instances.size();
        const int trinketsBeforeDrop = session.ItemCount("TestTrinket");
        error.clear();
        CHECK(session.DropItem("TestTrinket", 1, &error));
        CHECK(error.empty());
        CHECK(session.World().cell.instances.size() == instancesBeforeDrop + 1);
        CHECK(session.ItemCount("TestTrinket") == trinketsBeforeDrop - 1);
        CHECK(!session.World().cell.instances.empty() &&
              session.World().cell.instances.back().baseEditorId == "TestTrinket" &&
              session.World().cell.instances.back().dynamic);
        {
            GameInstance &dropped = session.World().cell.instances.back();
            if (dropped.body.IsValid()) {
                session.World().physics.RemoveBody(dropped.body);
                dropped.body = BodyId{};
            }
            dropped.collected = true;
        }

        const float initialHour = session.GameHour();
        CHECK(initialHour >= 0.0f && initialHour < 24.0f);
        session.SetGameHour(12.0f);
        const RenderEnvironment noon = session.CurrentEnvironment();
        session.SetGameHour(0.0f);
        const RenderEnvironment midnight = session.CurrentEnvironment();
        CHECK(Brightness(noon) > Brightness(midnight));
        CHECK(noon.sunDirection.y > 0.0f && midnight.sunDirection.y < 0.0f);
        CHECK(noon.ambient.x > midnight.ambient.x);
        CHECK(std::fabs(noon.fogEnd - midnight.fogEnd) < 1.0e-3f);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).sunColor.x >
              ComputeEnvironmentLighting(0.0f, WeatherType::Clear).sunColor.x);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).fogEnd >
              ComputeEnvironmentLighting(12.0f, WeatherType::Foggy).fogEnd);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).fogEnd >
              ComputeEnvironmentLighting(12.0f, WeatherType::Ashstorm).fogEnd);
        CHECK(Brightness(ComputeEnvironmentLighting(12.0f, WeatherType::Clear)) >
              Brightness(ComputeEnvironmentLighting(12.0f, WeatherType::Rain)));
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).weatherKind == 0);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Rain).weatherKind == 1);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Thunder).weatherIntensity >= 0.9f);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Ashstorm).weatherKind == 2);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Snow).weatherKind == 3);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Blizzard).weatherKind == 4);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Blizzard).fogEnd < 20.0f);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Overcast).cloudCover > 0.9f);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).cloudCover < 0.2f);
        CHECK(session.CurrentEnvironment().weatherKind == 0); // interior suppresses weather particles

        session.SetWeather(WeatherType::Foggy);
        CHECK(session.CurrentWeather() == WeatherType::Foggy);
        CHECK(std::string(WeatherTypeName(session.CurrentWeather())) == "foggy");
        CHECK(session.CurrentEnvironment().fogEnd > 30.0f);
        session.SetWeather(WeatherType::Ashstorm);
        CHECK(session.CurrentEnvironment().fogEnd > 30.0f);

        session.SetGameHour(10.0f);
        session.Update(60.0f);
        CHECK_NEAR(session.GameHour(), 11.0f, 0.05f);
        session.Update(std::numeric_limits<float>::quiet_NaN());
        CHECK(std::isfinite(session.GameHour()));
        session.SetGameHour(10.0f);
        error.clear();
        CHECK(session.Rest(&error));
        CHECK_NEAR(session.GameHour(), 18.0f, 1e-3f);

        // Expansion command state: alarm, force-run, hurt-colliding, resist effects, scale + collider, werewolf stats.
        {
            size_t npcIndex = session.World().cell.instances.size();
            size_t floorIndex = session.World().cell.instances.size();
            for (size_t i = 0; i < session.World().cell.instances.size(); ++i) {
                const std::string &base = session.World().cell.instances[i].baseEditorId;
                if (base == "TestNpc" && npcIndex == session.World().cell.instances.size())
                    npcIndex = i;
                if (base == "FloorStat" && floorIndex == session.World().cell.instances.size())
                    floorIndex = i;
            }
            CHECK(npcIndex < session.World().cell.instances.size());
            CHECK(floorIndex < session.World().cell.instances.size());
            if (npcIndex < session.World().cell.instances.size() &&
                floorIndex < session.World().cell.instances.size()) {
                const std::string npcRef = session.World().cell.instances[npcIndex].refEditorId;
                const std::string floorRef = session.World().cell.instances[floorIndex].refEditorId;
                auto findSnap = [&](const std::string &ref) -> const NpcSnapshot * {
                    for (const NpcSnapshot &snap : session.Npcs())
                        if (snap.refEditorId == ref)
                            return &snap;
                    return nullptr;
                };
                error.clear();
                CHECK(session.ExecuteScriptSource(
                    "\"" + npcRef + "\"->SetAlarm 80\n\"" + npcRef + "\"->ForceRun\n", &error));
                CHECK(error.empty());
                const NpcSnapshot *npcSnap = findSnap(npcRef);
                CHECK(npcSnap != nullptr && npcSnap->alarm == 80 && npcSnap->forcedRun);
                CHECK(session.ExecuteScriptSource("\"" + npcRef + "\"->ClearForceRun\n\"" + npcRef +
                                                  "\"->SetAlarm 0\n", &error));
                npcSnap = findSnap(npcRef);
                CHECK(npcSnap != nullptr && !npcSnap->forcedRun && npcSnap->alarm == 0);
                CHECK(!session.PlayerForceRun());
                CHECK(session.ExecuteScriptSource("ForceRun\n", &error));
                CHECK(session.PlayerForceRun());
                CHECK(session.ExecuteScriptSource("ClearForceRun\n", &error));
                CHECK(!session.PlayerForceRun());

                // Player ModResist* base effects feed RpgSystem resistance multipliers.
                // (HurtCollidingActor is covered in a fresh session below so no NPC turns hostile near the door tests.)
                const float fireBaseBefore = session.Character().baseEffectMagnitude[RpgEffect::ResistFire];
                CHECK(session.ExecuteScriptSource("ModResistFire 50\n", &error));
                CHECK_NEAR(session.Character().baseEffectMagnitude[RpgEffect::ResistFire], fireBaseBefore + 50.0f,
                           1.0e-4f);
                CHECK_NEAR(RpgSystem::ElementalMultiplier(session.Character(), RpgEffect::FireDamage), 0.5f, 1.0e-4f);
                CHECK(session.ExecuteScriptSource("ModResistFire -50\n", &error));
                CHECK_NEAR(RpgSystem::ElementalMultiplier(session.Character(), RpgEffect::FireDamage), 1.0f, 1.0e-4f);

                // SetScale updates visual scale and rebuilds collider for static mesh + NPC.
                const openck::BodyId oldFloorBody = session.World().cell.instances[floorIndex].body;
                CHECK(session.ExecuteScriptSource("\"" + floorRef + "\"->SetScale 2.0\n", &error));
                CHECK(error.empty());
                CHECK_NEAR(session.World().cell.instances[floorIndex].scale, 2.0f, 1.0e-4f);
                CHECK(session.World().cell.instances[floorIndex].body.IsValid());
                CHECK(session.World().cell.instances[floorIndex].body.value != oldFloorBody.value);
                const openck::BodyId oldNpcBody = session.World().cell.instances[npcIndex].body;
                CHECK(session.ExecuteScriptSource("\"" + npcRef + "\"->SetScale 1.5\n", &error));
                CHECK_NEAR(session.World().cell.instances[npcIndex].scale, 1.5f, 1.0e-4f);
                CHECK(session.World().cell.instances[npcIndex].body.IsValid());
                CHECK(session.World().cell.instances[npcIndex].body.value != oldNpcBody.value);
                const int charIdx = session.World().cell.instances[npcIndex].characterIndex;
                if (charIdx >= 0) {
                    CHECK(charIdx < static_cast<int>(session.World().characterInstances.size()));
                    if (charIdx < static_cast<int>(session.World().characterInstances.size()))
                        CHECK(std::fabs(session.World().characterInstances[static_cast<size_t>(charIdx)].scale - 1.5f) <
                              1.0e-4f);
                }
                CHECK(session.ExecuteScriptSource(
                    "\"" + floorRef + "\"->SetScale 1.0\n\"" + npcRef + "\"->SetScale 1.0\n", &error));
                CHECK_NEAR(session.World().cell.instances[floorIndex].scale, 1.0f, 1.0e-4f);
                CHECK_NEAR(session.World().cell.instances[npcIndex].scale, 1.0f, 1.0e-4f);

                // Werewolf transform adjusts attributes/skills and restores them on undo.
                const float humanStrength = session.Character().attributes[RpgAttrStrength];
                const float humanAcrobatics = session.Character().skills[RpgSkillAcrobatics];
                session.Character().skills[RpgSkillAcrobatics] = 17.0f;
                CHECK(session.ExecuteScriptSource("BecomeWerewolf\nSetWerewolfAcrobatics\n", &error));
                if (session.MessageBoxOpen())
                    session.DismissMessageBox();
                CHECK(session.IsWerewolf());
                CHECK_NEAR(session.Character().skills[RpgSkillAcrobatics], 100.0f, 1.0e-3f);
                CHECK(humanStrength >= 0.0f);
                CHECK(session.ExecuteScriptSource("UndoWerewolf\n", &error));
                if (session.MessageBoxOpen())
                    session.DismissMessageBox();
                CHECK(!session.IsWerewolf());
                CHECK_NEAR(session.Character().skills[RpgSkillAcrobatics], 17.0f, 1.0e-3f);
                CHECK_NEAR(session.Character().attributes[RpgAttrStrength], humanStrength, 1.0e-3f);
                session.Character().skills[RpgSkillAcrobatics] = humanAcrobatics;
                CHECK(session.ExecuteScriptSource("TurnMoonRed\n", &error));
                CHECK(session.MoonRed() && session.CurrentEnvironment().moonRed);
                CHECK(session.ExecuteScriptSource("TurnMoonWhite\n", &error));
                CHECK(!session.MoonRed() && !session.CurrentEnvironment().moonRed);
            }
            // HurtCollidingActor uses frame delta and damages a colliding NPC.
            {
                GameSession hurtSession;
                error.clear();
                CHECK(hurtSession.Initialize(esmPath.u8string(), &error, "StartCell"));
                if (hurtSession.IsInitialized()) {
                    NpcSnapshot victim;
                    bool haveVictim = false;
                    for (const NpcSnapshot &snap : hurtSession.Npcs()) {
                        const EsmObject *baseObj = hurtSession.World().esm.FindObjectByEditorId(snap.baseEditorId);
                        if (baseObj != nullptr && baseObj->type == "NPC_" && snap.alive) {
                            victim = snap;
                            haveVictim = true;
                            break;
                        }
                    }
                    CHECK(haveVictim);
                    if (haveVictim) {
                        hurtSession.SetPlayerPosition(victim.position);
                        hurtSession.Update(0.1f);
                        const float before = victim.health;
                        error.clear();
                        CHECK(hurtSession.ExecuteScriptSource("HurtCollidingActor 100\n", &error));
                        float after = before;
                        for (const NpcSnapshot &snap : hurtSession.Npcs()) {
                            if (snap.refEditorId == victim.refEditorId)
                                after = snap.health;
                        }
                        CHECK(after < before);
                    }
                }
            }
        }

        // Player SetScale scales the character capsule/eye height and rebakes navigation.
        {
            GameSession scaleSession;
            error.clear();
            CHECK(scaleSession.Initialize(navEsmPath.u8string(), &error, "StartCell"));
            CHECK(scaleSession.IsNavMeshBaked());
            if (scaleSession.IsInitialized()) {
                const uint64_t bakesBefore = scaleSession.NavMeshBakeCount();
                error.clear();
                CHECK(scaleSession.ExecuteScriptSource("SetScale 1.5\n", &error));
                CHECK(error.empty());
                CHECK_NEAR(scaleSession.PlayerScale(), 1.5f, 1.0e-4f);
                CHECK(scaleSession.NavMeshBakeCount() == bakesBefore + 1);
                scaleSession.Update(0.1f);
                CHECK(scaleSession.ExecuteScriptSource("SetScale 1.0\n", &error));
                CHECK_NEAR(scaleSession.PlayerScale(), 1.0f, 1.0e-4f);
                CHECK(scaleSession.NavMeshBakeCount() == bakesBefore + 2);
            }
        }

        // Werewolf witnesses open the alarm modal, flag PCKnownWerewolf, mark reporters
        // hostile and add iWereWolfBounty; claws use the hand-to-hand werewolf formula.
        {
            GameSession wolfSession;
            error.clear();
            CHECK(wolfSession.Initialize(esmPath.u8string(), &error, "StartCell"));
            NpcSnapshot witness;
            bool haveWitness = false;
            for (const NpcSnapshot &snap : wolfSession.Npcs()) {
                if (snap.baseEditorId == "TestNpc") {
                    witness = snap;
                    haveWitness = true;
                    break;
                }
            }
            CHECK(haveWitness);
            if (haveWitness) {
                wolfSession.SetPlayerPosition({witness.position.x + 1.0f, witness.position.y, witness.position.z});
                error.clear();
                CHECK(wolfSession.ExecuteScriptSource("\"" + witness.refEditorId + "\"->SetAlarm 50\n", &error));
                const int bountyBefore = wolfSession.Bounty();
                error.clear();
                CHECK(wolfSession.ExecuteScriptSource("BecomeWerewolf\n", &error));
                CHECK(error.empty());
                CHECK(wolfSession.MessageBoxOpen());
                CHECK(ContainsCI(wolfSession.MessageBoxText(), "werewolf"));
                wolfSession.DismissMessageBox();
                CHECK(wolfSession.Bounty() == bountyBefore + 1000);
                NpcSnapshot afterWolf;
                for (const NpcSnapshot &snap : wolfSession.Npcs()) {
                    if (snap.refEditorId == witness.refEditorId)
                        afterWolf = snap;
                }
                CHECK(afterWolf.hostile);
                error.clear();
                CHECK(wolfSession.ExecuteScriptSource(
                    "if ( PCKnownWerewolf == 1 )\nJournal \"m16_wolf_known\" 1\nendif\n", &error));
                CHECK(wolfSession.GetJournalStage("m16_wolf_known") == 1);
                error.clear();
                CHECK(wolfSession.ExecuteScriptSource("UndoWerewolf\n", &error));
                if (wolfSession.MessageBoxOpen())
                    wolfSession.DismissMessageBox();
            }
        }
        {
            GameSession clawSession;
            error.clear();
            CHECK(clawSession.Initialize(esmPath.u8string(), &error, "StartCell"));
            NpcSnapshot victim;
            bool haveVictim = false;
            for (const NpcSnapshot &snap : clawSession.Npcs()) {
                if (snap.baseEditorId == "TestNpc") {
                    victim = snap;
                    haveVictim = true;
                    break;
                }
            }
            CHECK(haveVictim);
            if (haveVictim) {
                clawSession.SetPlayerPosition({victim.position.x + 1.0f, victim.position.y, victim.position.z});
                clawSession.SetPlayerAim(-1.5707963f, 0.0f);
                error.clear();
                CHECK(clawSession.ExecuteScriptSource("BecomeWerewolf\n", &error));
                if (clawSession.MessageBoxOpen())
                    clawSession.DismissMessageBox();
                clawSession.Character().skills[RpgSkillHandToHand] = 20.0f;
                clawSession.Update(0.6f);
                float healthBefore = 0.0f;
                for (const NpcSnapshot &snap : clawSession.Npcs()) {
                    if (snap.refEditorId == victim.refEditorId)
                        healthBefore = snap.health;
                }
                CHECK(clawSession.MeleeAttack());
                float healthAfter = healthBefore;
                for (const NpcSnapshot &snap : clawSession.Npcs()) {
                    if (snap.refEditorId == victim.refEditorId)
                        healthAfter = snap.health;
                }
                // 20 Hand-to-Hand * fMaxHandToHandMult(0.5) * WerewolfClawMult(25) * fHandtoHandHealthPer(0.1).
                CHECK_NEAR(healthBefore - healthAfter, 25.0f, 1.0e-3f);
            }
        }

        // Player-on-NPC spells apply full effect lists with per-actor active effects;
        // NPC ModResist* magicka/poison/paralysis fields scale those effects.
        {
            GameSession spellSession;
            error.clear();
            CHECK(spellSession.Initialize(esmPath.u8string(), &error, "StartCell"));
            NpcSnapshot target;
            bool haveTarget = false;
            for (const NpcSnapshot &snap : spellSession.Npcs()) {
                if (snap.baseEditorId == "TestNpc") {
                    target = snap;
                    haveTarget = true;
                    break;
                }
            }
            CHECK(haveTarget);
            if (haveTarget) {
                spellSession.SetPlayerPosition({target.position.x + 0.8f, target.position.y, target.position.z});
                AimPlayerAt(spellSession, target.position);
                error.clear();
                CHECK(spellSession.ExecuteScriptSource("AddSpell \"TestMultiTarget\"\n", &error));
                CHECK(error.empty());
                CHECK(spellSession.SelectSpell("TestMultiTarget"));
                spellSession.Stats().magicka = 5000.0f;
                error.clear();
                CHECK(spellSession.CastActiveSpell(&error));
                CHECK(error.empty());
                auto readTarget = [&]() {
                    NpcSnapshot snap;
                    for (const NpcSnapshot &candidate : spellSession.Npcs())
                        if (candidate.refEditorId == target.refEditorId)
                            snap = candidate;
                    return snap;
                };
                NpcSnapshot afterCast = readTarget();
                CHECK_NEAR(afterCast.health, target.health - 5.0f, 1.0e-3f);
                CHECK(afterCast.paralyzed);
                CHECK(afterCast.activeEffects >= 2);
                spellSession.Update(1.0f);
                CHECK_NEAR(readTarget().health, target.health - 7.0f, 1.0e-3f);
                spellSession.Update(2.5f);
                NpcSnapshot expired = readTarget();
                CHECK_NEAR(expired.health, target.health - 11.0f, 1.0e-3f);
                CHECK(!expired.paralyzed && expired.activeEffects == 0);
            }
        }
        {
            GameSession resistSession;
            error.clear();
            CHECK(resistSession.Initialize(esmPath.u8string(), &error, "StartCell"));
            NpcSnapshot target;
            bool haveTarget = false;
            for (const NpcSnapshot &snap : resistSession.Npcs()) {
                if (snap.baseEditorId == "TestNpc") {
                    target = snap;
                    haveTarget = true;
                    break;
                }
            }
            CHECK(haveTarget);
            if (haveTarget) {
                resistSession.SetPlayerPosition({target.position.x + 0.8f, target.position.y, target.position.z});
                AimPlayerAt(resistSession, target.position);
                error.clear();
                CHECK(resistSession.ExecuteScriptSource(
                    "\"" + target.refEditorId + "\"->ModResistFire 50\n\"" + target.refEditorId +
                    "\"->ModResistMagicka 50\n\"" + target.refEditorId + "\"->ModResistPoison 50\n\"" +
                    target.refEditorId + "\"->ModResistParalysis 50\n",
                    &error));
                CHECK(error.empty());
                CHECK(resistSession.ExecuteScriptSource("AddSpell \"TestResistMultiTarget\"\n", &error));
                CHECK(resistSession.SelectSpell("TestResistMultiTarget"));
                resistSession.Stats().magicka = 5000.0f;
                error.clear();
                CHECK(resistSession.CastActiveSpell(&error));
                auto readTarget = [&]() {
                    NpcSnapshot snap;
                    for (const NpcSnapshot &candidate : resistSession.Npcs())
                        if (candidate.refEditorId == target.refEditorId)
                            snap = candidate;
                    return snap;
                };
                NpcSnapshot afterCast = readTarget();
                CHECK_NEAR(afterCast.health, target.health - 10.0f, 1.0e-3f);
                CHECK(afterCast.paralyzed);
                resistSession.Update(1.0f);
                CHECK_NEAR(readTarget().health, target.health - 15.0f, 1.0e-3f);
                resistSession.Update(1.5f);
                NpcSnapshot expired = readTarget();
                CHECK_NEAR(expired.health, target.health - 20.0f, 1.0e-3f);
                CHECK(!expired.paralyzed && expired.activeEffects == 0);

                // Magicka resistance (100%) cancels other harmful effects such as Silence.
                error.clear();
                CHECK(resistSession.ExecuteScriptSource(
                    "\"" + target.refEditorId + "\"->ModResistMagicka 50\nAddSpell \"TestSilenceTarget\"\n", &error));
                CHECK(resistSession.SelectSpell("TestSilenceTarget"));
                AimPlayerAt(resistSession, readTarget().position);
                error.clear();
                CHECK(resistSession.CastActiveSpell(&error));
                CHECK(readTarget().activeEffects == 0);
                error.clear();
                CHECK(resistSession.ExecuteScriptSource("\"" + target.refEditorId + "\"->ModResistMagicka -100\n",
                                                        &error));
                AimPlayerAt(resistSession, readTarget().position);
                error.clear();
                CHECK(resistSession.CastActiveSpell(&error));
                CHECK(readTarget().activeEffects == 1);
            }
        }

        // Reflected non-damage NPC spells apply their full effects back to the NPC caster.
        {
            GameSession reflectSession;
            error.clear();
            CHECK(reflectSession.Initialize(navEsmPath.u8string(), &error, "StartCell"));
            NpcSnapshot caster;
            bool haveCaster = false;
            for (const NpcSnapshot &snap : reflectSession.Npcs()) {
                if (snap.baseEditorId == "TestCaster") {
                    caster = snap;
                    haveCaster = true;
                    break;
                }
            }
            CHECK(haveCaster);
            if (haveCaster) {
                reflectSession.SetPlayerPosition({caster.position.x + 1.0f, caster.position.y, caster.position.z});
                error.clear();
                CHECK(reflectSession.ExecuteScriptSource("AddSpell \"TestSelfReflect\"\n", &error));
                CHECK(reflectSession.SelectSpell("TestSelfReflect"));
                reflectSession.Stats().magicka = 5000.0f;
                error.clear();
                CHECK(reflectSession.CastActiveSpell(&error));
                CHECK_NEAR(RpgSystem::ReflectChance(reflectSession.Character()), 100.0f, 1.0e-4f);
                error.clear();
                CHECK(reflectSession.ExecuteScriptSource("\"" + caster.refEditorId + "\"->StartCombat\n", &error));
                CHECK(error.empty());
                bool casterParalyzed = false;
                for (int step = 0; step < 20 && !casterParalyzed; ++step) {
                    reflectSession.Update(0.1f);
                    for (const NpcSnapshot &snap : reflectSession.Npcs()) {
                        if (snap.refEditorId == caster.refEditorId && snap.paralyzed)
                            casterParalyzed = true;
                    }
                }
                CHECK(casterParalyzed);
                CHECK(!reflectSession.IsParalyzed());
                CHECK(ContainsCI(reflectSession.LastMessage(), "reflected"));
            }
        }

        // ApplyCharacterMorphs blends precomputed target normal deltas, and falls back to
        // recomputing normals only when target normal deltas are unavailable.
        {
            CharacterModel morphModel;
            morphModel.mesh.vertices.resize(3);
            for (size_t i = 0; i < 3; ++i) {
                morphModel.mesh.vertices[i].nx = 0.0f;
                morphModel.mesh.vertices[i].ny = 0.0f;
                morphModel.mesh.vertices[i].nz = 1.0f;
            }
            morphModel.mesh.vertices[0].px = 0.0f;
            morphModel.mesh.vertices[0].py = 0.0f;
            morphModel.mesh.vertices[1].px = 1.0f;
            morphModel.mesh.vertices[1].py = 0.0f;
            morphModel.mesh.vertices[2].px = 0.0f;
            morphModel.mesh.vertices[2].py = 1.0f;
            morphModel.mesh.indices = {0, 1, 2};
            CharacterMorphSet morphSet;
            morphSet.firstVertex = 0;
            morphSet.vertexCount = 3;
            morphSet.firstIndex = 0;
            morphSet.indexCount = 3;
            CharacterMorphTarget morphTarget;
            morphTarget.keys.push_back({0.0f, 1.0f, 0.0f, 0.0f});
            morphTarget.interpolation = 1;
            morphTarget.deltas.assign(9, 0.0f);
            morphTarget.deltas[2 * 3 + 2] = 1.0f; // move vertex 2 out of plane
            morphTarget.normalDeltas.assign(9, 0.0f);
            morphSet.targets.push_back(morphTarget);
            morphModel.morphSets.push_back(morphSet);
            std::vector<NifVertex> deformed = morphModel.mesh.vertices;
            CHECK(ApplyCharacterMorphs(morphModel, 0.0f, deformed) > 0);
            CHECK_NEAR(deformed[2].pz, 1.0f, 1.0e-5f);
            bool normalsUntouched = true;
            for (const NifVertex &v : deformed) {
                if (std::fabs(v.nx) > 1.0e-6f || std::fabs(v.ny) > 1.0e-6f || std::fabs(v.nz - 1.0f) > 1.0e-6f)
                    normalsUntouched = false;
            }
            CHECK(normalsUntouched);
            // Remove normal deltas: fallback recomputes normals from the deformed triangle.
            morphModel.morphSets[0].targets[0].normalDeltas.clear();
            std::vector<NifVertex> fallback = morphModel.mesh.vertices;
            CHECK(ApplyCharacterMorphs(morphModel, 0.0f, fallback) > 0);
            const float len = std::sqrt(fallback[0].nx * fallback[0].nx + fallback[0].ny * fallback[0].ny +
                                        fallback[0].nz * fallback[0].nz);
            CHECK(std::fabs(len - 1.0f) < 1.0e-2f);
            CHECK(std::fabs(fallback[0].ny) > 1.0e-4f || std::fabs(fallback[0].nz - 1.0f) > 1.0e-4f);
        }

        // Local (non-XTEL) doors swing open/closed around their hinge with animated collision rotation.
        {
            GameInstance *localDoor = nullptr;
            for (GameInstance &inst : session.World().cell.instances) {
                if (inst.baseEditorId == "TestLocalDoor")
                    localDoor = &inst;
            }
            CHECK(localDoor != nullptr);
            if (localDoor != nullptr) {
                const Quat closedRotation = localDoor->rotation;
                session.SetPlayerPosition({0.0f, 0.05f, 0.0f});
                session.SetPlayerAim(1.5707963f, -0.521f);
                CHECK(session.Interact());
                CHECK(session.CellEditorId() == "StartCell");
                CHECK(ContainsCI(session.LastMessage(), "Opened"));
                session.Update(0.4f);
                float dotOpen = std::fabs(localDoor->rotation.x * closedRotation.x +
                                          localDoor->rotation.y * closedRotation.y +
                                          localDoor->rotation.z * closedRotation.z +
                                          localDoor->rotation.w * closedRotation.w);
                CHECK(dotOpen < 0.999f);
                session.SetPlayerAim(1.5707963f, -0.521f);
                CHECK(session.Interact());
                CHECK(ContainsCI(session.LastMessage(), "Closed"));
                session.Update(0.4f);
                float dotClosed = std::fabs(localDoor->rotation.x * closedRotation.x +
                                            localDoor->rotation.y * closedRotation.y +
                                            localDoor->rotation.z * closedRotation.z +
                                            localDoor->rotation.w * closedRotation.w);
                CHECK(dotClosed > 0.999f);
            }
        }

        // Aimed interaction: looking at the door must use it even when an NPC is nearer.
        session.SetPlayerPosition({0.0f, 0.05f, 0.0f});
        {
            CharacterInput idle;
            for (int i = 0; i < 10; ++i) {
                session.World().physics.SetCharacterInput(session.World().player, idle);
                session.World().physics.StepFixed();
            }
        }
        session.SetPlayerAim(0.0f, -0.409f);
        CHECK(!session.Dialogue().active);
        const float trapHealthBefore = session.Stats().health;
        CHECK(!session.Interact()); // trapped + locked (level 25): trap hurts, door stays shut
        CHECK(session.CellEditorId() == "StartCell");
        CHECK(session.Stats().health < trapHealthBefore);
        CHECK(ContainsCI(session.LastMessage(), "Locked"));
        const float trappedHealth = session.Stats().health;
        CHECK(session.AddItem("TestKey", 1, "MISC"));
        CHECK(session.Interact()); // key unlocks; door swings before teleporting
        CHECK(!session.Dialogue().active);
        CHECK(session.CellEditorId() == "StartCell");
        session.Update(0.5f);
        CHECK(session.CellEditorId() == "DestCell");
        CHECK_NEAR(session.Stats().health, trappedHealth, 0.01f);

        // Water level script commands drive world.waterLevel and GetWaterLevel.
        error.clear();
        CHECK(session.ExecuteScriptSource("SetWaterLevel 500\nModWaterLevel 100\n", &error));
        CHECK(error.empty());
        CHECK_NEAR(session.World().waterLevel, 6.0f, 1.0e-4f);
        error.clear();
        CHECK(session.ExecuteScriptSource("if ( GetWaterLevel > 599 )\nMessageBox \"water ok\"\nendif\n", &error));
        CHECK(error.empty());
        CHECK(session.MessageBoxOpen());
        CHECK(ContainsCI(session.MessageBoxText(), "water ok"));
        session.DismissMessageBox();
        CHECK(session.ExecuteScriptSource("SetWaterLevel 0\n", &error));
        CHECK_NEAR(session.World().waterLevel, 0.0f, 1.0e-4f);

        // Expansion werewolf state toggles + IsWerewolf function in the shared script host.
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "BecomeWerewolf\nif ( IsWerewolf == 1 )\nMessageBox \"wolf on\"\nendif\n", &error));
        CHECK(error.empty() && session.MessageBoxOpen() && ContainsCI(session.MessageBoxText(), "wolf on"));
        session.DismissMessageBox();
        CHECK(session.ExecuteScriptSource(
            "UndoWerewolf\nif ( IsWerewolf == 0 )\nMessageBox \"wolf off\"\nendif\n", &error));
        CHECK(error.empty() && session.MessageBoxOpen() && ContainsCI(session.MessageBoxText(), "wolf off"));
        session.DismissMessageBox();
    }

    // Audio music discovery + graceful missing-decoder/SFX fallback.
    {
        const std::filesystem::path musicRoot = tempDir / "m16_music";
        CHECK(WriteBytes(musicRoot / "Music" / "Explore" / "explore01.mp3", std::vector<uint8_t>{1, 2, 3}));
        CHECK(WriteBytes(musicRoot / "Music" / "Battle" / "battle01.mp3", std::vector<uint8_t>{4, 5}));
        AudioEngine audio;
        std::string audioStatus;
        audio.Initialize(&audioStatus);
        audio.ScanMusicLibrary(musicRoot.u8string());
        CHECK(audio.MusicLibraryInfo().exploreTracks.size() == 1);
        CHECK(audio.MusicLibraryInfo().battleTracks.size() == 1);
        CHECK(ContainsCI(audio.MusicStatus(), "explore=1"));
        CHECK(ContainsCI(audio.MusicStatus(), "battle=1"));
        CHECK(ContainsCI(audio.MusicStatus(), "mp3_decoder=minimp3"));
        CHECK(!audio.TriggerSfx((musicRoot / "missing_sfx").u8string()));
        CHECK(audio.SfxTriggerCount() >= 1);
        CHECK(audio.SfxPlayedCount() == 0);
        PcmClip badClip;
        std::string decodeError;
        const uint8_t badMp3[4] = {1, 2, 3, 4};
        CHECK(!DecodeAudioMemory(badMp3, sizeof(badMp3), badClip, decodeError));
        PcmClip loudClip;
        loudClip.sampleRate = 1000;
        loudClip.channels = 1;
        loudClip.samples.assign(100, 0);
        for (int i = 0; i < 50; ++i)
            loudClip.samples[static_cast<size_t>(i)] = 16384;
        CHECK(ComputeClipLoudness(loudClip, 0.01f) > 0.4f);
        CHECK(ComputeClipLoudness(loudClip, 0.06f) == 0.0f);
        CHECK(ComputeClipLoudness(loudClip, 1.0f) == 0.0f);
        CHECK(ComputeClipLoudness(badClip, 0.0f) == 0.0f);
        audio.Shutdown();
    }

    std::printf("Synthetic M16: SCPT id='%s' shorts=%u longs=%u floats=%u source=%zuB scriptTotal=%.1f "
                "REGN WEAT=(10,20,30,10,20,0,10) color=0x%06x clock=%.1f weather=%s lighting(noon>midnight)=ok "
                "audio=discovery-only\n",
                scriptObj ? scriptObj->mwScript.id.c_str() : "", scriptObj ? scriptObj->mwScript.numShorts : 0,
                scriptObj ? scriptObj->mwScript.numLongs : 0, scriptObj ? scriptObj->mwScript.numFloats : 0,
                scriptObj ? scriptObj->mwScript.source.size() : 0, 11.0,
                regionObj ? regionObj->region.mapColor : 0, session.IsInitialized() ? session.GameHour() : 0.0f,
                session.IsInitialized() ? WeatherTypeName(session.CurrentWeather()) : "clear");
}

bool FindRuntimeSnap(const GameSession &session, const std::string &baseLower, NpcSnapshot &out)
{
    for (const NpcSnapshot &snap : session.Npcs()) {
        if (LowerAscii(snap.baseEditorId) == LowerAscii(baseLower)) {
            out = snap;
            return true;
        }
    }
    return false;
}

void DisableOtherRuntimeNpcs(GameSession &session, const std::string &keepRef)
{
    std::string script;
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.refEditorId == keepRef)
            continue;
        script += "\"" + npc.refEditorId + "\"->Disable\n";
    }
    if (!script.empty()) {
        std::string error;
        session.ExecuteScriptSource(script, &error);
    }
}

void SetupRuntimeRpg(GameSession &session)
{
    for (int i = 0; i < kRpgAttributeCount; ++i)
        session.Character().attributes[static_cast<size_t>(i)] = 100.0f;
    for (int i = 0; i < kRpgSkillCount; ++i)
        session.Character().skills[static_cast<size_t>(i)] = 100.0f;
    std::string error;
    session.ExecuteScriptSource("ModStrength 0\n", &error);
    session.Stats().health = session.Stats().maxHealth;
    session.Stats().magicka = session.Stats().maxMagicka;
    session.Stats().stamina = session.Stats().maxStamina;
    session.Stats().dead = false;
}

void TestRuntimeGameplayFixture(const std::filesystem::path &runtimeEsmPath,
                                const std::filesystem::path &runtimeNavEsmPath)
{
    auto initRuntime = [&](GameSession &session, const std::filesystem::path &esmPath) {
        std::string error;
        const bool ok = session.Initialize(esmPath.u8string(), &error, "StartCell");
        if (!ok)
            std::fprintf(stderr, "runtime fixture init failed: %s\n", error.c_str());
        return ok && session.IsInitialized();
    };
    auto learnAndSelect = [&](GameSession &session, const std::string &spellId) {
        std::string error;
        if (!session.ExecuteScriptSource("AddSpell \"" + spellId + "\"\n", &error))
            return false;
        return session.SelectSpell(spellId);
    };
    auto castFixtureSpell = [&](GameSession &session, const std::string &spellId) {
        if (!learnAndSelect(session, spellId))
            return false;
        session.Stats().magicka = std::max(session.Stats().magicka, 1000.0f);
        std::string error;
        return session.CastActiveSpell(&error);
    };

    // ---- Item 3/4/6/7/8: object events, distance, script + NPC persistence, corpse loot ----
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            NpcSnapshot testNpc;
            CHECK(FindRuntimeSnap(session, "testnpc", testNpc));
            // GetDistance, Player measures self->player, not 0; unresolved refs are far.
            session.SetPlayerPosition({testNpc.position.x + 5.0f, testNpc.position.y, testNpc.position.z});
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "if ( \"" + testNpc.refEditorId + "\"->GetDistance Player > 400 )\n"
                "  Journal \"m16_dist\" 10\n"
                "endif\n"
                "if ( \"" + testNpc.refEditorId + "\"->GetDistance Player < 1 )\n"
                "  Journal \"m16_dist\" 20\n"
                "endif\n"
                "if ( \"NoSuchRef\"->GetDistance Player > 500000 )\n"
                "  Journal \"m16_dist_missing\" 1\n"
                "endif\n",
                &error));
            CHECK(error.empty());
            CHECK(session.GetJournalStage("m16_dist") == 10);
            CHECK(session.GetJournalStage("m16_dist_missing") == 1);
            session.SetPlayerPosition({testNpc.position.x + 0.3f, testNpc.position.y, testNpc.position.z});
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "if ( \"" + testNpc.refEditorId + "\"->GetDistance Player < 100 )\n"
                "  Journal \"m16_dist_near\" 1\n"
                "endif\n",
                &error));
            CHECK(session.GetJournalStage("m16_dist_near") == 1);

            // Item events: OnPCAdd + OnPcEquip + OnActivate (declared event locals).
            error.clear();
            CHECK(session.ExecuteScriptSource("AddItem \"EventBlade\" 1\n", &error));
            CHECK(session.GetJournalStage("evt_add") == 1);
            CHECK(session.Equip("EventBlade"));
            CHECK(session.GetJournalStage("evt_equip") == 1);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->Activate\n", &error));
            CHECK(session.GetJournalStage("evt_count") == 1);
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->Activate\n", &error));
            CHECK(session.GetJournalStage("evt_count") == 2);

            // Save/load keeps object-script locals and active global scripts.
            const std::filesystem::path savePath = runtimeEsmPath.parent_path() / "m16_runtime_save.json";
            CHECK(session.ExecuteScriptSource("StartScript \"AutoTickScript\"\n", &error));
            CHECK(session.IsScriptActive("AutoTickScript"));
            error.clear();
            CHECK(session.Save(savePath.u8string(), &error));
            CHECK(error.empty());
            GameSession loaded;
            CHECK(initRuntime(loaded, runtimeEsmPath));
            if (loaded.IsInitialized()) {
                error.clear();
                CHECK(loaded.Load(savePath.u8string(), &error));
                CHECK(error.empty());
                CHECK(loaded.IsScriptActive("AutoTickScript"));
                NpcSnapshot loadedNpc;
                CHECK(FindRuntimeSnap(loaded, "eventnpc", loadedNpc));
                error.clear();
                CHECK(loaded.ExecuteScriptSource("\"" + loadedNpc.refEditorId + "\"->Activate\n", &error));
                CHECK(loaded.GetJournalStage("evt_count") == 3);
                CHECK(loaded.ItemCount("EventBlade") == 1);

                // OnDeath + OnMurder and murder bounty.
                CHECK(loaded.ExecuteScriptSource("\"" + loadedNpc.refEditorId + "\"->AddItem \"TestTrinket\" 1\n",
                                                 &error));
                const int bountyBefore = loaded.Bounty();
                CHECK(loaded.ExecuteScriptSource("\"" + loadedNpc.refEditorId + "\"->SetHealth 0\n", &error));
                CHECK(loaded.GetJournalStage("evt_death") == 1);
                CHECK(loaded.GetJournalStage("evt_murder") == 1);
                CHECK(loaded.Bounty() >= bountyBefore + 1000);
                CHECK(loaded.IsNpcDefeated(loadedNpc.refEditorId));

                // Corpse loot allows taking the NPC's carried item.
                NpcSnapshot deadNpc;
                CHECK(FindRuntimeSnap(loaded, "eventnpc", deadNpc));
                CHECK(!deadNpc.alive);
                DisableOtherRuntimeNpcs(loaded, deadNpc.refEditorId);
                loaded.SetPlayerPosition({deadNpc.position.x + 1.0f, deadNpc.position.y, deadNpc.position.z});
                AimPlayerAt(loaded, deadNpc.position, 1.0f);
                CHECK(loaded.Interact());
                CHECK(loaded.OpenContainer().active);
                CHECK(loaded.OpenContainer().name.find("corpse") != std::string::npos);
                error.clear();
                CHECK(loaded.TakeContainerItem("TestTrinket", 1, &error));
                CHECK(loaded.ItemCount("TestTrinket") == 1);
                loaded.CloseContainer();
            }
        }
    }

    // ---- Item 5: cross-cell PositionCell keeps the destination cell for NPCs ----
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "\"" + eventNpc.refEditorId + "\"->PositionCell 200 300 40 180 \"DestCell\"\n", &error));
            error.clear();
            CHECK(session.ExecuteScriptSource("Player->PositionCell 100 200 50 90 \"DestCell\"\n", &error));
            CHECK(session.CellEditorId() == "DestCell");
            CHECK_NEAR(session.PlayerYaw(), 1.5707963f, 1.0e-3f);
            const Vec3 playerPos = session.PlayerPosition();
            CHECK_NEAR(playerPos.x, 1.0f, 0.03f);
            CHECK_NEAR(playerPos.z, -2.0f, 0.03f);
            error.clear();
            CHECK(session.ExecuteScriptSource("Player->PositionCell 0 0 0 0 \"StartCell\"\n", &error));
            CHECK(session.CellEditorId() == "StartCell");
            // NPC relocation into a cell without its REFR is verified on real ESM below
            // (synthetic fixture has no character skeleton so dynamic NPC assembly is unavailable).
        }
    }

    // ---- Item 7: NPC health/hostility/position survive leaving and returning ----
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            error.clear();
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->SetHealth 25\n" +
                                                  "\"" + eventNpc.refEditorId +
                                                  "\"->PositionCell 400 500 0 90 \"StartCell\"\n",
                                              &error));
            // Move away and back through a real cell load.
            error.clear();
            CHECK(session.ExecuteScriptSource("Player->PositionCell 0 0 0 0 \"DestCell\"\n", &error));
            CHECK(session.CellEditorId() == "DestCell");
            error.clear();
            CHECK(session.ExecuteScriptSource("Player->PositionCell 0 0 0 0 \"StartCell\"\n", &error));
            CHECK(session.CellEditorId() == "StartCell");
            NpcSnapshot persisted;
            CHECK(FindRuntimeSnap(session, "eventnpc", persisted));
            CHECK_NEAR(persisted.health, 25.0f, 0.01f);
            CHECK(persisted.hostile);
            CHECK_NEAR(persisted.position.x, 4.0f, 0.03f);
            CHECK_NEAR(persisted.position.z, -5.0f, 0.03f);

            // Same state survives save/load.
            session.SetPlayerPosition({0.3f, 0.0f, 0.2f});
            const std::filesystem::path savePath = runtimeEsmPath.parent_path() / "m16_persist_save.json";
            CHECK(session.Save(savePath.u8string(), &error));
            GameSession loaded;
            CHECK(initRuntime(loaded, runtimeEsmPath));
            if (loaded.IsInitialized()) {
                error.clear();
                CHECK(loaded.Load(savePath.u8string(), &error));
                NpcSnapshot savedPersisted;
                CHECK(FindRuntimeSnap(loaded, "eventnpc", savedPersisted));
                CHECK_NEAR(savedPersisted.health, 25.0f, 0.01f);
                CHECK(savedPersisted.hostile);
                CHECK_NEAR(savedPersisted.position.x, 4.0f, 0.03f);
                CHECK_NEAR(savedPersisted.position.z, -5.0f, 0.03f);
            }
        }
    }

    // ---- Item 17: weather/region/fade/faction/crime/sound commands ----
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            session.SetPlayerPosition({80.0f, 0.0f, 80.0f});
            error.clear();
            CHECK(session.ExecuteScriptSource("ChangeWeather \"TestRegion\" 4\n", &error));
            CHECK(session.CurrentWeather() == WeatherType::Rain);
            CHECK(session.UnsupportedScriptCommands().count("changeweather") == 0);
            error.clear();
            CHECK(session.ExecuteScriptSource("FadeOut 2\n", &error));
            session.Update(1.0f);
            CHECK_NEAR(session.ScreenFadeAlpha(), 0.5f, 0.08f);
            session.Update(1.0f);
            CHECK_NEAR(session.ScreenFadeAlpha(), 1.0f, 1.0e-3f);
            error.clear();
            CHECK(session.ExecuteScriptSource("FadeIn 2\n", &error));
            session.Update(1.0f);
            CHECK_NEAR(session.ScreenFadeAlpha(), 0.5f, 0.08f);
            session.Update(1.0f);
            CHECK_NEAR(session.ScreenFadeAlpha(), 0.0f, 1.0e-3f);
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "PCExpelled \"Mages Guild\"\n"
                "if ( PCExpelled \"Mages Guild\" == 1 )\n"
                "  Journal \"m16_expelled\" 1\n"
                "endif\n",
                &error));
            CHECK(session.IsExpelledFromFaction("mages guild"));
            CHECK(session.GetJournalStage("m16_expelled") == 1);
            error.clear();
            CHECK(session.ExecuteScriptSource("SetPCCrimeLevel 321\n", &error));
            CHECK(session.Bounty() == 321);
            CHECK(session.UnsupportedScriptCommands().count("setpccrimelevel") == 0);
            error.clear();
            CHECK(session.ExecuteScriptSource("PayFine\n", &error));
            CHECK(session.Bounty() == 0);
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "PlaySound \"lava layer\"\n"
                "if ( GetSoundPlaying \"lava layer\" == 1 )\n"
                "  Journal \"m16_sound\" 10\n"
                "endif\n",
                &error));
            CHECK(session.GetJournalStage("m16_sound") == 10);
            session.Update(3.0f);
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "if ( GetSoundPlaying \"lava layer\" == 0 )\n"
                "  Journal \"m16_sound\" 20\n"
                "endif\n",
                &error));
            CHECK(session.GetJournalStage("m16_sound") == 20);
            CHECK(session.UnsupportedScriptCommands().count("getsoundplaying") == 0);
            error.clear();
            CHECK(session.ExecuteScriptSource("BogusScriptCommand 1\n", &error));
            CHECK(session.UnsupportedScriptCommands().count("bogusscriptcommand") == 1);
            CHECK(!GameSession::IsScriptCommandSupported("BogusScriptCommand"));
        }
    }
    // ModRegion overrides weather probabilities for the region on cell load.
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            error.clear();
            CHECK(session.ExecuteScriptSource(
                "ModRegion \"TestRegion\" 0 0 0 0 100 0 0 0\n"
                "Player->PositionCell 0 0 0 0 \"RegionCell\"\n",
                &error));
            CHECK(session.CellEditorId() == "RegionCell");
            CHECK(session.CurrentWeather() == WeatherType::Rain);
        }
    }
    // Theft confiscation + jail sentence.
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            const Vec3 itemPos{6.0f, 0.0f, -6.0f}; // game (600,600,0)
            session.SetPlayerPosition({itemPos.x, itemPos.y, itemPos.z + 1.0f});
            AimPlayerAt(session, itemPos, 0.5f);
            const int bountyBefore = session.Bounty();
            CHECK(session.Interact());
            CHECK(session.ItemCount("TestTrinket") == 1);
            CHECK(session.Bounty() > bountyBefore);
            error.clear();
            CHECK(session.ExecuteScriptSource("SetPCCrimeLevel 250\n", &error));
            CHECK(session.GoToJail(&error));
            CHECK(session.Bounty() == 0);
            CHECK(session.ItemCount("TestTrinket") == 0);
            CHECK(session.LastMessage().find("Served") != std::string::npos);
            CHECK(session.LastMessage().find("confiscated") != std::string::npos);
            CHECK(session.UnsupportedScriptCommands().count("gotojail") == 0);
        }
    }

    // ---- Item 18: daily powers ----
    {
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            CHECK(learnAndSelect(session, "TestPower"));
            session.Stats().health = 50.0f;
            session.Stats().magicka = 5000.0f;
            error.clear();
            CHECK(session.CastActiveSpell(&error));
            CHECK(error.empty());
            CHECK(session.IsPowerUsed("TestPower"));
            const float healthAfter = session.Stats().health;
            error.clear();
            CHECK(!session.CastActiveSpell(&error));
            CHECK(error.find("already used") != std::string::npos);
            CHECK_NEAR(session.Stats().health, healthAfter, 1.0e-3f);
            session.SetPlayerPosition({40.0f, 0.0f, 40.0f});
            error.clear();
            CHECK(session.ExecuteScriptSource("EnableRest\n", &error));
            CHECK(error.empty());
            error.clear();
            CHECK(session.Rest(&error));
            CHECK(!session.IsPowerUsed("TestPower"));
            session.Stats().health = 50.0f;
            error.clear();
            CHECK(session.CastActiveSpell(&error));
            CHECK(error.empty());
            session.AdvanceGameHours(24.0f);
            CHECK(!session.IsPowerUsed("TestPower"));
        }
    }

    // ---- Item 15: fatigue drains while moving and recovers while idle ----
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            const float maxStamina = session.Stats().maxStamina;
            CHECK(maxStamina > 100.0f);
            const Vec3 base = session.PlayerPosition();
            for (int i = 1; i <= 60; ++i) {
                Vec3 p = base;
                p.x += 0.05f * static_cast<float>(i);
                session.SetPlayerPosition(p);
                session.Update(1.0f / 60.0f);
            }
            const float afterMove = session.Stats().stamina;
            CHECK(afterMove < maxStamina - 0.5f);
            for (int i = 0; i < 60; ++i)
                session.Update(1.0f / 60.0f);
            CHECK(session.Stats().stamina > afterMove + 0.5f);
        }
    }

    // ---- Item 16: weapon reach/speed, unarmed Hand-to-Hand knockout, timed block ----
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            const Vec3 targetPos = eventNpc.position;
            session.SetPlayerPosition({targetPos.x + 2.6f, targetPos.y, targetPos.z});
            AimPlayerAt(session, targetPos);
            CHECK(session.AddItem("EventBlade", 1, "WEAP"));
            CHECK(session.Equip("EventBlade"));
            session.Update(1.0f);
            CHECK(!session.MeleeAttack()); // blade reach 2.15m < 2.6m
            CHECK(session.AddItem("EventSpear", 1, "WEAP"));
            CHECK(session.Equip("EventSpear"));
            session.Update(1.0f);
            CHECK(session.MeleeAttack());
            CHECK_NEAR(session.MeleeCooldown(), 0.5625f, 0.02f);
            NpcSnapshot afterSpear;
            CHECK(FindRuntimeSnap(session, "eventnpc", afterSpear));
            CHECK(afterSpear.health < eventNpc.health);
        }
    }
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            session.SetPlayerPosition({eventNpc.position.x + 1.0f, eventNpc.position.y, eventNpc.position.z});
            AimPlayerAt(session, eventNpc.position);
            const float staminaBefore = session.Stats().stamina;
            CHECK(session.MeleeAttack());
            CHECK(session.Stats().stamina < staminaBefore);
            NpcSnapshot firstHit;
            CHECK(FindRuntimeSnap(session, "eventnpc", firstHit));
            CHECK(firstHit.fatigue < eventNpc.fatigue);
            CHECK_NEAR(firstHit.health, eventNpc.health, 1.0e-3f);
            int guard = 0;
            while (session.GetJournalStage("evt_knockout") == 0 && guard++ < 12) {
                session.Update(0.5f);
                session.MeleeAttack();
            }
            CHECK(session.GetJournalStage("evt_knockout") == 1);
            NpcSnapshot knockedOut;
            CHECK(FindRuntimeSnap(session, "eventnpc", knockedOut));
            CHECK(knockedOut.knockoutTimer > 0.0f);
            CHECK_NEAR(knockedOut.health, eventNpc.health, 1.0e-3f);
        }
    }
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeNavEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            session.Stats().maxHealth = 1000.0f;
            session.Stats().health = 1000.0f;
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            std::string error;
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->StartCombat\n", &error));
            session.SetPlayerPosition({eventNpc.position.x + 1.2f, eventNpc.position.y, eventNpc.position.z});
            AimPlayerAt(session, eventNpc.position);
            float healthBefore = session.Stats().health;
            for (int i = 0; i < 240 && session.Stats().health >= healthBefore; ++i)
                session.Update(0.05f);
            CHECK(session.Stats().health < healthBefore);
            CHECK(session.Block());
            CHECK(session.BlockTimer() > 0.0f);
            int blockedHits = 0;
            for (int cycle = 0; cycle < 12 && blockedHits < 3; ++cycle) {
                for (int i = 0; i < 20; ++i)
                    session.Update(0.05f); // 1.0s: cooldown 0.6s remaining
                session.Block();
                const float hp = session.Stats().health;
                for (int i = 0; i < 12; ++i)
                    session.Update(0.05f); // 0.6s: attack lands inside block window
                if (session.Stats().health >= hp - 1.0e-3f)
                    ++blockedHits;
            }
            CHECK(blockedHits >= 1);
        }
    }

    // ---- Item 9: marksman weapon consumes ammo and damages at range ----
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot testNpc;
            CHECK(FindRuntimeSnap(session, "testnpc", testNpc));
            DisableOtherRuntimeNpcs(session, testNpc.refEditorId);
            session.SetPlayerPosition({testNpc.position.x + 6.0f, testNpc.position.y, testNpc.position.z});
            AimPlayerAt(session, testNpc.position);
            CHECK(session.AddItem("EventBow", 1, "WEAP"));
            CHECK(session.Equip("EventBow"));
            CHECK(session.AddItem("EventArrow", 5, "AMMO"));
            CHECK(session.Equip("EventArrow"));
            CHECK(session.IsMarksmanEquipped());
            CHECK(session.ItemCount("EventArrow") == 5);
            std::string markError;
            CHECK(session.MarksmanAttack(&markError));
            CHECK(markError.empty());
            CHECK(session.ItemCount("EventArrow") == 4);
            NpcSnapshot shot;
            CHECK(FindRuntimeSnap(session, "testnpc", shot));
            CHECK(shot.health < testNpc.health);
            // Without ammo the bow cannot fire.
            session.RemoveItem("EventArrow", session.ItemCount("EventArrow"));
            session.Update(2.0f);
            markError.clear();
            CHECK(!session.MarksmanAttack(&markError));
            CHECK(markError.find("ammunition") != std::string::npos);
        }
    }

    // ---- Item 10: spell aim, walls and area + self heal ----
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot testNpc, soulCritter, caster;
            CHECK(FindRuntimeSnap(session, "testnpc", testNpc));
            CHECK(FindRuntimeSnap(session, "testsoulcreature", soulCritter));
            CHECK(FindRuntimeSnap(session, "testcaster", caster));
            session.SetPlayerPosition({testNpc.position.x - 1.0f, testNpc.position.y, testNpc.position.z});
            AimPlayerAt(session, testNpc.position);
            CHECK(castFixtureSpell(session, "TestFireArea"));
            NpcSnapshot hitPrimary, hitSplash, farCaster;
            CHECK(FindRuntimeSnap(session, "testnpc", hitPrimary));
            CHECK(FindRuntimeSnap(session, "testsoulcreature", hitSplash));
            CHECK(FindRuntimeSnap(session, "testcaster", farCaster));
            CHECK_NEAR(hitPrimary.health, testNpc.health - 5.0f, 0.01f);
            CHECK_NEAR(hitSplash.health, soulCritter.health - 5.0f, 0.01f);
            CHECK_NEAR(farCaster.health, caster.health, 0.01f);
            // Casting at empty air fails before spending magicka.
            session.SetPlayerPosition({testNpc.position.x + 1.0f, testNpc.position.y, testNpc.position.z + 2.0f});
            session.SetPlayerAim(0.0f, 0.3f);
            session.Stats().magicka = 500.0f;
            const float magickaBefore = session.Stats().magicka;
            std::string castError;
            CHECK(learnAndSelect(session, "TestFireTarget"));
            CHECK(!session.CastActiveSpell(&castError));
            CHECK(castError.find("no target") != std::string::npos);
            CHECK_NEAR(session.Stats().magicka, magickaBefore, 0.01f);
            // Self heal still works with no target.
            session.Stats().health = 50.0f;
            session.Stats().magicka = 500.0f;
            CHECK(castFixtureSpell(session, "TestHealSelf"));
            CHECK(session.Stats().health > 50.0f);
        }
    }
    // Wall blocks a targeted spell.
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            std::string error;
            // Move EventNpc behind the rotated wall: wall center (50,1,-50), target (51.5,0,-50).
            CHECK(session.ExecuteScriptSource(
                "\"" + eventNpc.refEditorId + "\"->PositionCell 5150 5000 0 0 \"StartCell\"\n", &error));
            session.SetPlayerPosition({48.5f, 0.0f, -50.0f});
            Vec3 targetPos;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            targetPos = eventNpc.position;
            AimPlayerAt(session, targetPos);
            CHECK(learnAndSelect(session, "TestFireTarget"));
            session.Stats().magicka = 500.0f;
            const float magickaBefore = session.Stats().magicka;
            std::string castError;
            CHECK(!session.CastActiveSpell(&castError));
            CHECK(castError.find("no target") != std::string::npos);
            CHECK_NEAR(session.Stats().magicka, magickaBefore, 0.01f);
            NpcSnapshot obstructed;
            CHECK(FindRuntimeSnap(session, "eventnpc", obstructed));
            CHECK_NEAR(obstructed.health, eventNpc.health, 0.01f);
        }
    }

    // ---- Item 11: NPC spell effects affect AI/stats and expire ----
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            std::string error;
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->StartCombat\n", &error));
            session.SetPlayerPosition({eventNpc.position.x + 1.0f, eventNpc.position.y, eventNpc.position.z});
            AimPlayerAt(session, eventNpc.position);
            CHECK(castFixtureSpell(session, "TestCalmTarget"));
            NpcSnapshot calmed;
            CHECK(FindRuntimeSnap(session, "eventnpc", calmed));
            CHECK(!calmed.hostile);
            CHECK(calmed.activeEffects >= 1);
            session.Update(11.0f);
            CHECK(FindRuntimeSnap(session, "eventnpc", calmed));
            CHECK(calmed.activeEffects == 0);
            // Frenzy a peaceful NPC.
            AimPlayerAt(session, calmed.position);
            CHECK(castFixtureSpell(session, "TestFrenzyTarget"));
            NpcSnapshot frenzied;
            CHECK(FindRuntimeSnap(session, "eventnpc", frenzied));
            CHECK(frenzied.hostile);
            session.Update(11.0f);
        }
    }
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeNavEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            AimPlayerAt(session, eventNpc.position);
            CHECK(castFixtureSpell(session, "TestBurdenTarget"));
            // Move away and let the hostile NPC try to chase; burden freezes it until expiry.
            std::string error;
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->StartCombat\n", &error));
            session.SetPlayerPosition({eventNpc.position.x + 4.0f, eventNpc.position.y, eventNpc.position.z});
            for (int i = 0; i < 20; ++i)
                session.Update(0.05f);
            NpcSnapshot burdened;
            CHECK(FindRuntimeSnap(session, "eventnpc", burdened));
            const auto dist3 = [](const Vec3 &a, const Vec3 &b) {
                const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            CHECK(dist3(burdened.position, eventNpc.position) < 0.02f);
            for (int i = 0; i < 120; ++i)
                session.Update(0.05f); // effect expires after 5s
            for (int i = 0; i < 80; ++i)
                session.Update(0.05f); // free to move toward the player
            NpcSnapshot freed;
            CHECK(FindRuntimeSnap(session, "eventnpc", freed));
            CHECK(dist3(freed.position, eventNpc.position) > 0.05f);
        }
    }
    {
        GameSession session;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            SetupRuntimeRpg(session);
            NpcSnapshot eventNpc;
            CHECK(FindRuntimeSnap(session, "eventnpc", eventNpc));
            DisableOtherRuntimeNpcs(session, eventNpc.refEditorId);
            AimPlayerAt(session, eventNpc.position);
            const float agilityBefore = session.NpcAttribute(eventNpc.refEditorId, RpgAttrAgility);
            CHECK(agilityBefore > 0.0f);
            CHECK(castFixtureSpell(session, "TestDrainAgility"));
            CHECK_NEAR(session.NpcAttribute(eventNpc.refEditorId, RpgAttrAgility), agilityBefore - 10.0f, 0.01f);
            session.Update(6.0f);
            CHECK_NEAR(session.NpcAttribute(eventNpc.refEditorId, RpgAttrAgility), agilityBefore, 0.01f);
            const float attackBefore = eventNpc.attackDamage;
            CHECK(session.ExecuteScriptSource("\"" + eventNpc.refEditorId + "\"->StartCombat\n",
                                              nullptr));
            AimPlayerAt(session, eventNpc.position);
            // StartCombat does not move the static target; re-aim still holds.
            CHECK(castFixtureSpell(session, "TestDisintegrateWeapon"));
            NpcSnapshot disarmed;
            CHECK(FindRuntimeSnap(session, "eventnpc", disarmed));
            CHECK_NEAR(disarmed.attackDamage, std::max(0.0f, attackBefore - 5.0f), 0.01f);
        }
    }
    // OnKnockout already verified by the unarmed test above.

    // ---- Item 19: save slots live under the save directory, listing + metadata ----
    {
        const std::filesystem::path slotDir = runtimeEsmPath.parent_path() / "m16_slots";
        std::error_code ec;
        std::filesystem::remove_all(slotDir, ec);
#ifdef _WIN32
        _putenv_s("OPENCK_SAVE_DIR", slotDir.u8string().c_str());
#else
        setenv("OPENCK_SAVE_DIR", slotDir.u8string().c_str(), 1);
#endif
        GameSession session;
        std::string error;
        CHECK(initRuntime(session, runtimeEsmPath));
        if (session.IsInitialized()) {
            session.SetPlayerGold(123);
            CHECK(session.QuickSave(&error));
            CHECK(error.empty());
            CHECK(std::filesystem::exists(std::filesystem::u8path(GameSession::SaveSlotPath(0))));
            session.SetPlayerGold(456);
            CHECK(session.QuickSave(&error));
            CHECK(std::filesystem::exists(std::filesystem::u8path(GameSession::SaveSlotPath(0) + ".bak")));
            session.SetPlayerGold(789);
            CHECK(session.SaveToSlot(1, &error));
            CHECK(error.empty());
            const std::vector<GameSession::SaveSlotInfo> slots = GameSession::ListSaveSlots();
            CHECK(slots.size() == 2);
            bool sawQuick = false, sawSlot1 = false;
            for (const GameSession::SaveSlotInfo &slot : slots) {
                if (slot.slot == 0 && slot.quick) {
                    sawQuick = true;
                    CHECK(!slot.character.empty());
                    CHECK(!slot.cell.empty());
                    CHECK(!slot.savedAt.empty());
                    CHECK(slot.modified > 0);
                }
                if (slot.slot == 1) {
                    sawSlot1 = true;
                    CHECK(!slot.character.empty());
                    CHECK(slot.cell == "StartCell");
                }
            }
            CHECK(sawQuick && sawSlot1);
            GameSession loaded;
            CHECK(initRuntime(loaded, runtimeEsmPath));
            if (loaded.IsInitialized()) {
                error.clear();
                CHECK(loaded.LoadFromSlot(1, &error));
                CHECK(error.empty());
                CHECK(loaded.PlayerGold() == 789);
                error.clear();
                CHECK(loaded.LoadFromSlot(0, &error));
                CHECK(error.empty());
                CHECK(loaded.PlayerGold() == 456);
            }
        }
#ifdef _WIN32
        _putenv_s("OPENCK_SAVE_DIR", "");
#else
        unsetenv("OPENCK_SAVE_DIR");
#endif
    }
    // ---- Item 20 (pure): frustum sphere culling rejects behind-camera spheres ----
    {
        // Perspective matrix from GlRenderer: column-major projection looking down -Z.
        const float f = 1.0f / std::tan(1.15f * 0.5f);
        const float aspect = 16.0f / 9.0f;
        const float nearZ = 0.05f, farZ = 200.0f;
        float proj[16] = {};
        proj[0] = f / aspect;
        proj[5] = f;
        proj[10] = (farZ + nearZ) / (nearZ - farZ);
        proj[11] = -1.0f;
        proj[14] = 2.0f * farZ * nearZ / (nearZ - farZ);
        // Identity view: camera at origin looking down -Z.
        const FrustumPlanes frustum = ExtractFrustumPlanes(proj);
        CHECK(FrustumIntersectsSphere(frustum, 0.0f, 0.0f, -5.0f, 0.5f));
        CHECK(!FrustumIntersectsSphere(frustum, 0.0f, 0.0f, 5.0f, 0.5f));  // behind camera
        CHECK(!FrustumIntersectsSphere(frustum, 100.0f, 0.0f, -5.0f, 0.5f)); // far right
        CHECK(FrustumIntersectsSphere(frustum, 0.0f, 0.0f, -300.0f, 0.5f) == false); // beyond far plane
    }
}

void TestRealMorrowindEndToEnd()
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
        std::printf("Morrowind M16 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M16 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    // Real ESM SCPT/REGN record counts.
    {
        EsmPlugin plugin;
        std::string error;
        CHECK(EsmReader::LoadFile(realEsm.u8string(), plugin, error));
        if (!error.empty()) {
            std::fprintf(stderr, "Morrowind M16 ESM error: %s\n", error.c_str());
            return;
        }
        size_t scripts = 0, scriptsWithSource = 0, regions = 0, creatures = 0, signs = 0, globals = 0, gmsts = 0,
               levi = 0, levc = 0, pathgrids = 0;
        for (const EsmObject &obj : plugin.objects) {
            if (obj.type == "SCPT" && obj.mwScript.present) {
                ++scripts;
                if (!obj.mwScript.source.empty())
                    ++scriptsWithSource;
            } else if (obj.type == "REGN" && obj.region.present) {
                ++regions;
            } else if (obj.type == "CREA" && obj.creature.present) {
                ++creatures;
            } else if (obj.type == "BSGN") {
                ++signs;
            } else if (obj.type == "GLOB" && obj.global.present) {
                ++globals;
            } else if (obj.type == "GMST" && obj.gameSetting.present) {
                ++gmsts;
            } else if (obj.type == "LEVI" && obj.leveledList.present) {
                ++levi;
            } else if (obj.type == "LEVC" && obj.leveledList.present) {
                ++levc;
            } else if (obj.type == "PGRD" && obj.pathgrid.present) {
                ++pathgrids;
            }
        }
        CHECK(scripts >= 600);
        CHECK(scriptsWithSource >= 600);
        CHECK(regions >= 8);
        CHECK(creatures >= 200);
        CHECK(signs >= 10);
        CHECK(globals >= 50);
        CHECK(gmsts >= 1000);
        CHECK(levi >= 100);
        CHECK(levc >= 100);
        CHECK(pathgrids >= 100);
        float gmstFloat = 0.0f;
        int gmstInt = 0;
        CHECK(plugin.GetGameSettingFloat("fPCbaseMagickaMult", gmstFloat) && std::fabs(gmstFloat - 1.0f) < 1e-4f);
        CHECK(plugin.GetGameSettingInt("iAutoPCSpellMax", gmstInt) && gmstInt == 100);
        CHECK(plugin.GetGlobalFloat("TimeScale", gmstFloat) && std::fabs(gmstFloat - 30.0f) < 1e-4f);
        CHECK(plugin.GetGlobalFloat("GameHour", gmstFloat) && std::fabs(gmstFloat - 9.0f) < 1e-4f);
        const EsmPathgridData *coastGrid = plugin.FindPathgrid("Azura's Coast Region", 20, 4);
        CHECK(coastGrid != nullptr && coastGrid->present && coastGrid->points.size() == 15 &&
              coastGrid->edges.size() == 32);
        CHECK(plugin.FindPathgrid("Azura's Coast Region", 20, 4) !=
              plugin.FindPathgrid("Azura's Coast Region", 19, 4));
        const EsmObject *sign = plugin.FindObjectByEditorId("Warwyrd");
        CHECK(sign != nullptr && sign->type == "BSGN" && sign->spells.size() == 1);
        const EsmObject *guar = plugin.FindObjectByEditorId("guar");
        CHECK(guar != nullptr && guar->type == "CREA" && guar->creature.present);
        if (guar != nullptr) {
            CHECK(guar->creature.level == 3 && guar->creature.health == 38 && guar->creature.fatigue == 400);
            CHECK(guar->creature.soul == 20 && guar->creature.combat == 30 && guar->creature.magic == 90 &&
                  guar->creature.stealth == 20);
        }
        const EsmObject *bonewalker = plugin.FindObjectByEditorId("bonewalker");
        CHECK(bonewalker != nullptr && bonewalker->type == "CREA" && !bonewalker->spells.empty());
        // Levelled list parsing (LEVI item / LEVC creature) and runtime resolution.
        const EsmObject *impWeapon = plugin.FindObjectByEditorId("random_imp_weapon");
        CHECK(impWeapon != nullptr && impWeapon->type == "LEVI" && impWeapon->leveledList.present);
        if (impWeapon != nullptr) {
            CHECK(impWeapon->leveledList.chanceNone == 0);
            CHECK(impWeapon->leveledList.flags == 1);
            CHECK(impWeapon->leveledList.items.size() == 2);
            if (impWeapon->leveledList.items.size() == 2) {
                CHECK(impWeapon->leveledList.items[0].level == 1 && impWeapon->leveledList.items[1].level == 1);
            }
        }
        const EsmObject *h2oLev = plugin.FindObjectByEditorId("h2o_all_lev+0");
        CHECK(h2oLev != nullptr && h2oLev->type == "LEVC" && h2oLev->leveledList.present);
        if (h2oLev != nullptr) {
            CHECK(h2oLev->leveledList.chanceNone == 25);
            CHECK(h2oLev->leveledList.items.size() == 3);
            if (h2oLev->leveledList.items.size() == 3) {
                CHECK(h2oLev->leveledList.items[2].editorId == "dreugh" &&
                      h2oLev->leveledList.items[2].level == 5);
            }
        }
        {
            uint32_t rng = 0x1234567u;
            const std::string pick = ResolveLeveledItemId(plugin, "random_imp_weapon", false, 1, rng);
            CHECK(LowerAscii(pick) == "imperial shortsword" || LowerAscii(pick) == "imperial broadsword");
            std::string levcPick;
            for (int attempt = 0; attempt < 50 && levcPick.empty(); ++attempt)
                levcPick = ResolveLeveledItemId(plugin, "h2o_all_lev+0", true, 1, rng);
            CHECK(LowerAscii(levcPick) == "slaughterfish" || LowerAscii(levcPick) == "slaughterfish_small");
            EsmObject fakeContainer;
            fakeContainer.type = "CONT";
            fakeContainer.inventory.push_back(EsmNpcItem{2, "random_imp_weapon"});
            const auto resolvedInv = ResolveInitialInventory(plugin, fakeContainer, 1, rng);
            int resolvedTotal = 0;
            bool allRealItems = !resolvedInv.empty();
            for (const auto &entry : resolvedInv) {
                resolvedTotal += entry.second;
                const std::string lower = LowerAscii(entry.first);
                if (lower != "imperial shortsword" && lower != "imperial broadsword")
                    allRealItems = false;
            }
            // random_imp_weapon has Each (0x1), so count 2 rolls twice and merges equal picks.
            CHECK(allRealItems && resolvedTotal == 2);
        }
        // TES3 SoundGen + Sound records: creature sound events resolve to real loose WAVs.
        {
            size_t sndgCount = 0, sounCount = 0;
            const EsmObject *guarMoanSndg = nullptr;
            for (const EsmObject &obj : plugin.objects) {
                if (obj.type == "SNDG" && obj.soundGen.present) {
                    ++sndgCount;
                    if (obj.soundGen.type == 4 && LowerAscii(obj.soundGen.creatureEditorId) == "guar")
                        guarMoanSndg = &obj;
                } else if (obj.type == "SOUN" && obj.sound.present) {
                    ++sounCount;
                }
            }
            CHECK(sndgCount >= 150);
            CHECK(sounCount >= 400);
            CHECK(guarMoanSndg != nullptr && !guarMoanSndg->soundGen.soundEditorId.empty());
            if (guarMoanSndg != nullptr) {
                const EsmObject *soun = plugin.FindObjectByEditorId(guarMoanSndg->soundGen.soundEditorId);
                CHECK(soun != nullptr && soun->type == "SOUN" && soun->sound.present);
                if (soun != nullptr) {
                    CHECK(ContainsCI(soun->sound.file, ".wav"));
                    CHECK(soun->sound.volume == 255);
                    std::string soundPath = dataDir.u8string() + "/Sound/" + soun->sound.file;
                    for (char &ch : soundPath) {
                        if (ch == '\\')
                            ch = '/';
                    }
                    CHECK(std::filesystem::exists(std::filesystem::u8path(soundPath)));
                }
            }
        }
        const EsmObject *script = plugin.FindObjectByEditorId("AbebaalAttack");
        CHECK(script != nullptr && script->type == "SCPT" && script->mwScript.present);
        if (script != nullptr)
            CHECK(ContainsCI(script->mwScript.source, "Begin AbebaalAttack"));
        const EsmObject *bitterCoast = plugin.FindObjectByEditorId("Bitter Coast Region");
        CHECK(bitterCoast != nullptr && bitterCoast->type == "REGN" && bitterCoast->region.present);
        if (bitterCoast != nullptr) {
            CHECK(bitterCoast->region.weatherProbabilities[0] == 10);
            CHECK(bitterCoast->region.weatherProbabilities[1] == 60);
            CHECK(bitterCoast->region.weatherProbabilities[2] == 10);
            CHECK(bitterCoast->region.weatherProbabilities[4] == 10);
        }
        // Real Data Files/Music discovery (decoder is not bundled; graceful fallback).
        {
            AudioEngine audio;
            std::string audioStatus;
            audio.Initialize(&audioStatus);
            audio.ScanMusicLibrary(dataDir.u8string());
            const AudioEngine::MusicLibrary &music = audio.MusicLibraryInfo();
            CHECK(!music.exploreTracks.empty());
            CHECK(!music.battleTracks.empty());
            PcmClip musicClip;
            std::string musicError;
            CHECK(LoadAudioFile(music.exploreTracks.front(), musicClip, musicError));
            CHECK(musicClip.sampleRate > 0 && musicClip.FrameCount() > 0);
            std::printf("Morrowind M16 music: explore=%zu battle=%zu mp3=minimp3 decoded_frames=%zu rate=%d\n",
                        music.exploreTracks.size(), music.battleTracks.size(), musicClip.FrameCount(),
                        musicClip.sampleRate);
            audio.Shutdown();
        }

        {
            MwScriptHost probeHost;
            probeHost.messageBox = [](const std::string &) {};
            probeHost.journal = [](const std::string &, int) { return true; };
            probeHost.addTopic = [](const std::string &) { return true; };
            probeHost.addItem = [](const std::string &, int) { return true; };
            probeHost.removeItem = [](const std::string &, int) { return true; };
            probeHost.getItemCount = [](const std::string &) { return 0; };
            probeHost.getJournalIndex = [](const std::string &) { return 0; };
            probeHost.getPlayerLevel = []() { return 1; };
            probeHost.getPlayerHealthPercent = []() { return 100; };
            probeHost.getPlayerCrimeLevel = []() { return 0; };
            probeHost.getRandom100 = []() { return 50; };
            probeHost.getGlobalInt = [](const std::string &) { return 0; };
            probeHost.getDistance = [](const std::string &) { return 0.0; };
            probeHost.getSecondsPassed = []() { return 0.016; };
            probeHost.startScript = [](const std::string &) { return true; };
            probeHost.stopScript = [](const std::string &) { return true; };
            probeHost.playSound = [](const std::string &) {};
            probeHost.addSpell = [](const std::string &) { return true; };
            probeHost.removeSpell = [](const std::string &) { return true; };
            probeHost.setRefEnabled = [](const std::string &, bool) { return true; };
            probeHost.unlockRef = [](const std::string &) { return true; };
            probeHost.setRefLocal = [](const std::string &, const std::string &, double) { return true; };
            probeHost.getRefLocalIndexed = [](const std::string &, int, bool, double &out) {
                out = 0.0;
                return true;
            };
            probeHost.setRefLocalIndexed = [](const std::string &, int, bool, double) { return true; };
            probeHost.menuMode = []() { return 0; };
            std::set<std::string> usedScriptCommands;
            probeHost.executeCommand = [&](const std::string &, const std::string &command,
                                           const std::vector<std::string> &) {
                usedScriptCommands.insert(LowerAscii(command));
                return true;
            };
            probeHost.evaluateFunction = [](const std::string &, const std::vector<std::string> &, double &out) {
                out = 0.0;
                return true;
            };
            probeHost.evaluateStringFunction = [](const std::string &, const std::vector<std::string> &,
                                                  std::string &out) {
                out = "x";
                return true;
            };
            int totalScripts = 0, okScripts = 0, totalUnsupported = 0;
            std::vector<std::pair<std::string, std::string>> errors;
            for (const EsmObject &obj : plugin.objects) {
                if (obj.type != "SCPT" || !obj.mwScript.present || obj.mwScript.source.empty())
                    continue;
                ++totalScripts;
                MwScriptResult r = MwScript::Execute(obj.mwScript.source, probeHost);
                totalUnsupported += r.unsupported;
                if (r.ok)
                    ++okScripts;
                else if (errors.size() < 20)
                    errors.emplace_back(obj.editorId, r.error);
            }
            std::printf("Morrowind M16 script probe: ok=%d/%d unsupported=%d\n", okScripts, totalScripts,
                        totalUnsupported);
            for (const auto &error : errors)
                std::printf("  script error %s: %s\n", error.first.c_str(), error.second.c_str());
            CHECK(totalScripts >= 600);
            CHECK(okScripts == totalScripts);
            {
                static const std::set<std::string> kDocumentedUnsupported = {"onactivate"};
                std::vector<std::string> coverageGaps;
                std::vector<std::string> undocumented;
                for (const std::string &cmd : usedScriptCommands) {
                    if (!GameSession::IsScriptCommandSupported(cmd)) {
                        coverageGaps.push_back(cmd);
                        if (kDocumentedUnsupported.count(cmd) == 0)
                            undocumented.push_back(cmd);
                    }
                }
                for (const std::string &entry : kDocumentedUnsupported)
                    CHECK(!GameSession::IsScriptCommandSupported(entry));
                CHECK(undocumented.empty());
                CHECK(coverageGaps.size() <= kDocumentedUnsupported.size());
                std::printf("M16 script command coverage: used=%zu unsupported-listed=%zu documented-max=%zu gaps:",
                            usedScriptCommands.size(), coverageGaps.size(), kDocumentedUnsupported.size());
                for (const std::string &gap : coverageGaps)
                    std::printf(" %s", gap.c_str());
                std::printf("\n");
            }

            int compiledTotal = 0, compiledOk = 0, compiledUnsupported = 0;
            std::vector<std::pair<std::string, std::string>> compiledErrors;
            for (const EsmObject &obj : plugin.objects) {
                if (obj.type != "SCPT" || !obj.mwScript.present || obj.mwScript.compiled.empty())
                    continue;
                ++compiledTotal;
                MwScriptRecord record = obj.mwScript;
                record.source.clear();
                MwScriptResult r = MwScript::ExecuteCompiled(record, probeHost);
                compiledUnsupported += r.unsupported;
                if (r.ok && r.unsupported == 0)
                    ++compiledOk;
                else if (compiledErrors.size() < 20)
                    compiledErrors.emplace_back(obj.editorId,
                                                r.error.empty() ? ("unsupported=" + std::to_string(r.unsupported))
                                                                : r.error);
            }
            std::printf("Morrowind M16 compiled SCDT probe: ok=%d/%d unsupported=%d\n", compiledOk, compiledTotal,
                        compiledUnsupported);
            for (const auto &error : compiledErrors)
                std::printf("  compiled script error %s: %s\n", error.first.c_str(), error.second.c_str());
            CHECK(compiledTotal == totalScripts);
            CHECK(compiledOk == compiledTotal);

            // Expansion plugin probes (Tribunal / Bloodmoon): compile/execute source and compiled SCDT.
            for (const char *expansionName : {"Tribunal.esm", "Bloodmoon.esm"}) {
                const std::filesystem::path expansionPath = dataDir / expansionName;
                if (!std::filesystem::is_regular_file(expansionPath, ec))
                    continue;
                EsmPlugin expansionPlugin;
                std::string expansionError;
                CHECK(EsmReader::LoadFile(expansionPath.u8string(), expansionPlugin, expansionError));
                int expSourceTotal = 0, expSourceOk = 0, expCompiledTotal = 0, expCompiledOk = 0,
                    expUnsupported = 0;
                std::map<int, std::vector<std::string>> missingOpcodes;
                std::vector<std::string> missingDiagnostics;
                const bool dumpBcErrors = std::getenv("OPENCK_DUMP_BC_ERRORS") != nullptr;
                for (const EsmObject &obj : expansionPlugin.objects) {
                    if (obj.type != "SCPT" || !obj.mwScript.present)
                        continue;
                    if (!obj.mwScript.source.empty()) {
                        ++expSourceTotal;
                        const MwScriptResult r = MwScript::Execute(obj.mwScript.source, probeHost);
                        if (r.ok)
                            ++expSourceOk;
                    }
                    if (!obj.mwScript.compiled.empty()) {
                        ++expCompiledTotal;
                        MwScriptRecord record = obj.mwScript;
                        record.source.clear();
                        const MwScriptResult r = MwScript::ExecuteCompiled(record, probeHost);
                        expUnsupported += r.unsupported;
                        if (r.ok && r.unsupported == 0) {
                            ++expCompiledOk;
                        } else if (r.error.rfind("unsupported SCDT opcode ", 0) == 0) {
                            const int op = std::atoi(r.error.c_str() + 24);
                            if (missingOpcodes[op].size() < 3)
                                missingOpcodes[op].push_back(obj.editorId);
                        }
                        if (dumpBcErrors && !(r.ok && r.unsupported == 0))
                            missingDiagnostics.push_back(obj.editorId + ": " + r.error);
                    }
                }
                std::printf("Morrowind M16 expansion probe %s: source_ok=%d/%d compiled_ok=%d/%d "
                            "unsupported=%d\n",
                            expansionName, expSourceOk, expSourceTotal, expCompiledOk, expCompiledTotal,
                            expUnsupported);
                for (const auto &entry : missingOpcodes) {
                    std::printf("  missing opcode %d (0x%04x):", entry.first, entry.first);
                    for (const std::string &name : entry.second)
                        std::printf(" %s", name.c_str());
                    std::printf("\n");
                }
                if (dumpBcErrors) {
                    for (const std::string &diag : missingDiagnostics)
                        std::printf("  bc diag: %s\n", diag.c_str());
                }
            }

        }
        std::printf("Morrowind M16 records: SCPT=%zu (source=%zu) REGN=%zu CREA=%zu BSGN=%zu GLOB=%zu GMST=%zu "
                    "LEVI=%zu LEVC=%zu PGRD=%zu bitterCoastWeather=(10,60,10,0,10,10) ws=%.1fMB fatal_errors=0\n",
                    scripts, scriptsWithSource, regions, creatures, signs, globals, gmsts, levi, levc, pathgrids,
                    WorkingSetMb());
        CHECK(WorkingSetMb() < 1024.0);
    }

    const std::filesystem::path savePath = tempDirM16() / "m16_e2e_save.json";
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (!session.IsInitialized()) {
            std::fprintf(stderr, "Morrowind M16 Census init error: %s\n", error.c_str());
            return;
        }
        CHECK(session.Npcs().size() >= 3);
        CHECK(session.IsNavMeshBaked());
        for (const NpcSnapshot &npc : session.Npcs())
            CHECK(npc.state == NpcAgentState::Patrol);
        {
            // Vanilla CharGen scripts drive class/birthsign/stat menus through script commands.
            const RpgCharacter original = session.Character();
            const std::string originalRace = original.raceId;
            const std::string originalClass = original.classId;
            const std::string originalSign = original.birthSignId;
            const std::string originalFaction = original.factionId;
            const int originalRank = original.factionRank;
            const bool originalFemale = original.female;
            std::string scriptError;
            CHECK(session.ActiveChargenMenu() == ChargenMenu::None);

            CHECK(session.ExecuteScriptSource("EnableClassMenu\n", &scriptError));
            CHECK(scriptError.empty());
            CHECK(session.ActiveChargenMenu() == ChargenMenu::Class);
            const std::vector<std::string> classChoices = session.ChargenMenuChoices();
            CHECK(classChoices.size() >= 20);
            std::string pickedClass;
            for (const std::string &id : classChoices) {
                if (id != originalClass) {
                    pickedClass = id;
                    break;
                }
            }
            CHECK(!pickedClass.empty());
            session.ConfirmChargenMenu(pickedClass);
            CHECK(session.ActiveChargenMenu() == ChargenMenu::None);
            CHECK(session.Character().classId == pickedClass);

            CHECK(session.ExecuteScriptSource("EnableBirthMenu\n", &scriptError));
            CHECK(scriptError.empty());
            CHECK(session.ActiveChargenMenu() == ChargenMenu::Birthsign);
            const std::vector<std::string> signChoices = session.ChargenMenuChoices();
            CHECK(signChoices.size() >= 10);
            if (!signChoices.empty()) {
                session.ConfirmChargenMenu(signChoices.front());
                CHECK(session.ActiveChargenMenu() == ChargenMenu::None);
                CHECK(session.Character().birthSignId == signChoices.front());
            }

            CHECK(session.ExecuteScriptSource("EnableStatReviewMenu\nEnableStatsMenu\n", &scriptError));
            CHECK(session.ActiveChargenMenu() == ChargenMenu::Stats);
            session.ConfirmChargenMenu();
            CHECK(session.ActiveChargenMenu() == ChargenMenu::None);

            session.SetPlayerIdentity(originalRace, originalClass, originalFemale, originalFaction, originalRank,
                                      originalSign);
            CHECK(session.Character().classId == originalClass);
        }
        {
            // Unified RPG rules: kill XP is bookkeeping only; levels come from skill-ups + Rest.
            const int levelBefore = session.Stats().level;
            const int xpBefore = session.Stats().xp;
            session.AddXp(1000);
            CHECK(session.Stats().level == levelBefore);
            CHECK(session.Stats().xp == xpBefore + 1000);
        }
        {
            // Interior lighting stays readable at midnight and varies little with time of day.
            const float keepHour = session.GameHour();
            session.SetGameHour(0.0f);
            const RenderEnvironment interiorNight = session.CurrentEnvironment();
            CHECK(Brightness(interiorNight) > 0.15f);
            CHECK(interiorNight.fogEnd > 20.0f);
            session.SetGameHour(12.0f);
            const RenderEnvironment interiorNoon = session.CurrentEnvironment();
            CHECK(Brightness(interiorNoon) > 0.15f);
            CHECK(Brightness(interiorNoon) < 2.0f * Brightness(interiorNight) + 0.2f);
            session.SetGameHour(keepHour);
        }
        // Real spellbook sourcing: race powers only (plus birthsign/learned), not all 905 SPEL records.
        CHECK(session.Spellbook().size() >= 2 && session.Spellbook().size() < 50);
        CHECK(session.GameTimeScale() > 20.0f && session.GameTimeScale() < 40.0f);
        {
            bool hasStar = false;
            for (const std::string &spell : session.Spellbook()) {
                if (LowerAscii(spell) == "star of the west")
                    hasStar = true;
            }
            CHECK(hasStar);
            CHECK(session.SetBirthSign("Beggar's Nose"));
            CHECK(session.Character().birthSignId == "Beggar's Nose");
            bool hasSignPower = false;
            for (const std::string &spell : session.Spellbook()) {
                if (LowerAscii(spell) == "tower key")
                    hasSignPower = true;
            }
            CHECK(hasSignPower);
            CHECK(!session.SetBirthSign("NoSuchSign"));
            CHECK(session.LearnSpell("hearth heal"));
            bool hasLearned = false;
            for (const std::string &spell : session.Spellbook()) {
                if (LowerAscii(spell) == "hearth heal")
                    hasLearned = true;
            }
            CHECK(hasLearned);
        }

        // Spawn must be at the door arrival point in Socucius's room, with the papers table
        // and Socucius reachable (not behind the locked hall door or isolated in the corridor).
        // Regressions: tabletop spawn trapped the player; corridor spawn locked out the interview.
        {
            CharacterInput idle;
            for (int i = 0; i < 20; ++i) {
                session.World().physics.SetCharacterInput(session.World().player, idle);
                session.World().physics.StepFixed();
            }
            const Vec3 spawn = session.PlayerPosition();
            const CharacterState spawnState =
                session.World().physics.GetCharacterState(session.World().player);
            CHECK(spawnState.onGround);
            CHECK(spawn.x > -1.0f && spawn.x < 0.2f);
            CHECK(spawn.z > 0.8f && spawn.z < 2.0f);
            CHECK(spawn.y > 1.5f && spawn.y < 2.4f);
            bool paperInRoom = false;
            for (const GameInstance &inst : session.World().cell.instances) {
                if (inst.baseEditorId == "chargen statssheet") {
                    const float dx = inst.position.x - spawn.x, dz = inst.position.z - spawn.z;
                    paperInRoom = dx * dx + dz * dz < 9.0f && inst.position.y > 2.0f;
                }
            }
            CHECK(paperInRoom);
            // Walk from the arrival point toward Socucius's desk without hitting any wall.
            CharacterInput walk;
            walk.velocity = {2.47f, 0.0f, -0.42f};
            for (int i = 0; i < 90; ++i) {
                session.World().physics.SetCharacterInput(session.World().player, walk);
                session.World().physics.StepFixed();
            }
            const Vec3 end = session.PlayerPosition();
            CHECK(end.x > 1.8f && end.z < 1.2f);
            CHECK(end.y > 1.5f && end.y < 2.4f);
            session.SetPlayerPosition(spawn);
        }

        // Talk to Socucius Ergalla.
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
        if (haveSocucius) {
            session.SetPlayerPosition({socuciusPos.x + 0.4f, socuciusPos.y, socuciusPos.z});
            CHECK(session.Interact());
            CHECK(session.Dialogue().active);
            CHECK(ContainsCI(session.Dialogue().npcName, "Socucius"));
            CHECK(ContainsCI(session.Dialogue().text, "Seyda Neen") ||
                  ContainsCI(session.Dialogue().text, "Swamp Fever"));
            // Topics start hidden until the player knows them (AddTopic); adding one refreshes the list live.
            CHECK(session.Dialogue().topics.empty());
            error.clear();
            CHECK(session.ExecuteScriptSource("AddTopic \"Morrowind\"\nAddTopic \"law in Morrowind\"\n", &error));
            CHECK(error.empty());
            auto hasDialogueTopic = [&](const std::string &name) {
                for (const std::string &topic : session.Dialogue().topics) {
                    if (LowerAscii(topic) == LowerAscii(name))
                        return true;
                }
                return false;
            };
            CHECK(hasDialogueTopic("Morrowind") && hasDialogueTopic("law in Morrowind"));
            // Selecting a topic without a matching INFO falls back to the generic refusal dialogue.
            error.clear();
            CHECK(session.SelectDialogueTopic("parity_unknown_topic", &error));
            CHECK(error.empty());
            CHECK(!session.Dialogue().text.empty());
            // Persuasion / disposition + pickpocket against real NPC inventory (steel shardblade).
            session.SetPlayerGold(100);
            const int dispositionBefore = session.DialogueDisposition();
            error.clear();
            CHECK(session.Bribe(10, &error));
            CHECK(error.empty());
            CHECK(session.PlayerGold() == 90);
            CHECK(session.DialogueDisposition() >= 0 && session.DialogueDisposition() <= 100);
            CHECK(session.DialogueDisposition() != dispositionBefore);
            session.Character().skills[RpgSkillSneak] = 100.0f;
            session.Character().skills[RpgSkillSecurity] = 100.0f;
            session.SetSneaking(true);
            bool pickpocketed = false;
            for (int attempt = 0; attempt < 30 && !pickpocketed; ++attempt) {
                error.clear();
                pickpocketed = session.Pickpocket(&error);
                if (!pickpocketed) {
                    CHECK(session.Dialogue().active);
                    error.clear();
                }
            }
            CHECK(pickpocketed);
            CHECK(error.empty());
            CHECK(session.ItemCount("steel shardblade") > 0);
            session.SetSneaking(false);
            CHECK(session.Unequip("WEAP"));
            CHECK(session.EndDialogue());
        }

        // Door teleport out of the Census office into the Seyda Neen exterior 3x3 window.
        const EsmCell *census = session.World().esm.FindCell("Seyda Neen, Census and Excise Office");
        std::string exitDoor;
        if (census != nullptr) {
            for (const EsmRef &ref : census->refs) {
                if (ref.hasXtel && ref.xtelCellEditorId.empty() && ref.xtelDoorRef == 0) {
                    exitDoor = ref.editorId;
                    break;
                }
            }
        }
        CHECK(!exitDoor.empty());
        error.clear();
        CHECK(session.TeleportThroughDoor(exitDoor, &error));
        CHECK(error.empty());
        CHECK(session.CellEditorId() == "Seyda Neen");
        CHECK(session.World().cell.exterior);
        CHECK(session.World().streamedCells.size() == 9);
        CHECK(session.World().terrainCells >= 1);
        {
            size_t seydaCreatures = 0, seydaActors = 0;
            for (const NpcSnapshot &npc : session.Npcs()) {
                ++seydaActors;
                const EsmObject *baseObj = session.World().esm.FindObjectByEditorId(npc.baseEditorId);
                if (baseObj != nullptr && baseObj->type == "CREA")
                    ++seydaCreatures;
            }
            CHECK(seydaActors >= 2);
            CHECK(seydaCreatures >= 1);
            size_t assembledCreatures = 0;
            for (const GameInstance &inst : session.World().cell.instances) {
                if (inst.baseType != "CREA" || !inst.assembledCharacter)
                    continue;
                const CharacterInstance *ci = session.World().FindCharacterForInstance(inst);
                if (ci != nullptr && ci->anim != nullptr)
                    ++assembledCreatures;
            }
            CHECK(assembledCreatures >= 1);
        }
        // Werewolf player model assembles from Bloodmoon BSA wolf skin + xskin skeleton/KF.
        {
            std::string wolfError;
            const long long wolf1st = EnsureWerewolfModel(session.World(), true, &wolfError);
            CHECK(wolf1st >= 0);
            if (wolf1st < 0)
                std::fprintf(stderr, "werewolf model error: %s\n", wolfError.c_str());
            if (wolf1st >= 0) {
                CHECK(EnsureWerewolfModel(session.World(), true, nullptr) == wolf1st);
                const CharacterModel &wolfModel = session.World().characterModels[static_cast<size_t>(wolf1st)];
                CHECK(wolfModel.skeletonKind == "creature:meshes/wolf/xskin.1st");
                CHECK(!wolfModel.mesh.vertices.empty());
                CHECK(!wolfModel.mesh.indices.empty());
                CHECK(!wolfModel.mesh.shapes.empty());
                CHECK(wolfModel.mesh.vertexSkin.size() == wolfModel.mesh.vertices.size());
                const long long wolf3rd = EnsureWerewolfModel(session.World(), false, &wolfError);
                CHECK(wolf3rd >= 0);
                if (wolf3rd < 0)
                    std::fprintf(stderr, "werewolf 3rd model error: %s\n", wolfError.c_str());
                else
                    CHECK(!session.World().characterModels[static_cast<size_t>(wolf3rd)].mesh.shapes.empty());
            }
        }
        // Head morph targets (NiGeomMorpherController/NiMorphData) parsed for assembled heads.
        {
            const CharacterModel *morphModel = nullptr;
            for (const CharacterModel &cm : session.World().characterModels) {
                if (!cm.morphSets.empty()) {
                    morphModel = &cm;
                    break;
                }
            }
            CHECK(morphModel != nullptr);
            if (morphModel != nullptr) {
                float talkStart = 0.0f, talkStop = 0.0f, blinkStart = 0.0f, blinkStop = 0.0f;
                CHECK(HeadMorphTimings(*morphModel, talkStart, talkStop, blinkStart, blinkStop));
                CHECK(talkStop > talkStart);
                CHECK(blinkStop > blinkStart);
                const CharacterMorphSet &set = morphModel->morphSets.front();
                CHECK(set.vertexCount > 0);
                CHECK(set.targets.size() >= 2);
                size_t keyedTargets = 0;
                size_t movingTargets = 0;
                float talkWeight = 0.0f;
                float blinkWeight = 0.0f;
                const float blinkMid = 0.5f * (blinkStart + blinkStop);
                for (const CharacterMorphTarget &target : set.targets) {
                    if (!target.keys.empty())
                        ++keyedTargets;
                    float maxDelta = 0.0f;
                    for (float d : target.deltas)
                        maxDelta = std::max(maxDelta, std::fabs(d));
                    if (maxDelta > 1.0e-4f)
                        ++movingTargets;
                    talkWeight =
                        std::max(talkWeight, EvaluateMorphWeight(target.keys, target.interpolation, talkStop));
                    blinkWeight =
                        std::max(blinkWeight, EvaluateMorphWeight(target.keys, target.interpolation, blinkMid));
                }
                CHECK(keyedTargets >= 2);
                CHECK(movingTargets >= 2);
                CHECK(talkWeight > 0.5f);
                CHECK(blinkWeight > 0.5f);
                std::vector<NifVertex> deformed = morphModel->mesh.vertices;
                const float talkMid = 0.5f * (talkStart + talkStop);
                CHECK(ApplyCharacterMorphs(*morphModel, talkMid, deformed) > 0);
                float maxShift = 0.0f;
                for (size_t vi = 0; vi < deformed.size(); ++vi) {
                    const float dx = deformed[vi].px - morphModel->mesh.vertices[vi].px;
                    const float dy = deformed[vi].py - morphModel->mesh.vertices[vi].py;
                    const float dz = deformed[vi].pz - morphModel->mesh.vertices[vi].pz;
                    maxShift = std::max(maxShift, std::sqrt(dx * dx + dy * dy + dz * dz));
                }
                CHECK(maxShift > 1.0e-4f);
                size_t changedNormals = 0;
                bool normalsUnit = true;
                for (uint32_t vi = 0; vi < set.vertexCount && set.firstVertex + vi < deformed.size(); ++vi) {
                    const NifVertex &before = morphModel->mesh.vertices[set.firstVertex + vi];
                    const NifVertex &after = deformed[set.firstVertex + vi];
                    const float len = std::sqrt(after.nx * after.nx + after.ny * after.ny + after.nz * after.nz);
                    if (std::fabs(len - 1.0f) > 1.0e-2f)
                        normalsUnit = false;
                    if (std::fabs(before.nx - after.nx) > 1.0e-5f || std::fabs(before.ny - after.ny) > 1.0e-5f ||
                        std::fabs(before.nz - after.nz) > 1.0e-5f)
                        ++changedNormals;
                }
                CHECK(normalsUnit);
                CHECK(changedNormals > 0);
            }
        }
        // CREA actors: creature health comes from NPDT, hostile creature chases and hurts the
        // player, and melee attacks kill it.
        {
            NpcSnapshot creature;
            const EsmObject *creatureBase = nullptr;
            bool haveCreature = false;
            for (const NpcSnapshot &npc : session.Npcs()) {
                const EsmObject *baseObj = session.World().esm.FindObjectByEditorId(npc.baseEditorId);
                if (baseObj != nullptr && baseObj->type == "CREA") {
                    creature = npc;
                    creatureBase = baseObj;
                    haveCreature = true;
                    break;
                }
            }
            CHECK(haveCreature);
            if (haveCreature) {
                CHECK_NEAR(creature.health, float(creatureBase->creature.health), 0.01f);
                const Vec3 keepPos = session.PlayerPosition();
                const float keepYaw = session.PlayerYaw();
                const float keepPitch = session.PlayerPitch();
                const float healthBefore = session.Stats().health;
                session.SetPlayerPosition({creature.position.x + 1.0f, creature.position.y, creature.position.z});
                for (int i = 0; i < 8 && session.Stats().health >= healthBefore; ++i)
                    session.Update(0.25f);
                CHECK(session.Stats().health < healthBefore);
                const float aimYaw = std::atan2(creature.position.x - session.PlayerPosition().x,
                                                -(creature.position.z - session.PlayerPosition().z));
                session.SetPlayerAim(aimYaw, 0.0f);
                // Equip a real melee weapon so attacks deal health damage instead of hand-to-hand fatigue.
                std::string bestWeaponId;
                int bestWeaponDamage = -1;
                for (const EsmObject &obj : session.World().esm.objects) {
                    if (obj.type != "WEAP" || !obj.weapon.present || obj.weapon.type < 0 || obj.weapon.type > 8 ||
                        obj.editorId.empty())
                        continue;
                    const int damage = std::max({int(obj.weapon.chopMax), int(obj.weapon.slashMax),
                                                 int(obj.weapon.thrustMax)});
                    if (damage > bestWeaponDamage) {
                        bestWeaponDamage = damage;
                        bestWeaponId = obj.editorId;
                    }
                }
                if (!bestWeaponId.empty()) {
                    session.AddItem(bestWeaponId, 1, "WEAP");
                    session.Equip(bestWeaponId);
                }
                for (int skill : {RpgSkillShortBlade, RpgSkillLongBlade, RpgSkillBluntWeapon, RpgSkillAxe,
                                  RpgSkillSpear})
                    session.Character().skills[static_cast<size_t>(skill)] = 100.0f;
                bool killed = false;
                for (int i = 0; i < 8 && !killed; ++i) {
                    session.Update(0.5f);
                    session.MeleeAttack();
                    for (const NpcSnapshot &npc : session.Npcs()) {
                        if (npc.refEditorId == creature.refEditorId && !npc.alive)
                            killed = true;
                    }
                }
                CHECK(killed);
                session.SetPlayerPosition(keepPos);
                session.Update(0.05f); // re-center the 3x3 window if the creature lived in a neighbor cell
                session.SetPlayerAim(keepYaw, keepPitch);
                session.ModifyHealth(session.Stats().maxHealth);
                session.Stats().dead = false;
                openck::SoundEvent soundEvent;
                bool sawCreatureSound = false;
                while (session.TakePendingSoundEvent(soundEvent)) {
                    if (soundEvent.path.empty())
                        continue;
                    std::string soundPath = dataDir.u8string() + "/Sound/" + soundEvent.path;
                    for (char &ch : soundPath) {
                        if (ch == '\\')
                            ch = '/';
                    }
                    if (std::filesystem::exists(std::filesystem::u8path(soundPath)))
                        sawCreatureSound = true;
                }
                CHECK(sawCreatureSound);
            }
        }
        {
            CharacterInput idle;
            for (int i = 0; i < 30; ++i) {
                session.World().physics.SetCharacterInput(session.World().player, idle);
                session.World().physics.StepFixed();
            }
            const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
            CHECK(st.onGround);
            CHECK(std::isfinite(st.position.x) && std::isfinite(st.position.y) && std::isfinite(st.position.z));
        }
        const int32_t extGridX = session.World().cell.gridX;
        const int32_t extGridY = session.World().cell.gridY;
        CHECK(extGridX == -2 && extGridY == -9);
        const WeatherType extWeather = session.CurrentWeather();
        const char *weatherName = WeatherTypeName(extWeather);
        CHECK(std::string(weatherName).size() > 0);
        const RenderEnvironment exteriorEnv = session.CurrentEnvironment();
        CHECK(std::isfinite(exteriorEnv.fogEnd) && exteriorEnv.fogEnd > 0.0f);

        // Talk to Fargoth in Seyda Neen.
        Vec3 fargothPos{};
        bool haveFargoth = false;
        for (const NpcSnapshot &npc : session.Npcs()) {
            if (LowerAscii(npc.baseEditorId) == "fargoth") {
                fargothPos = npc.position;
                haveFargoth = true;
                // Wood Elf commoner autocalc: level-2 attributes Strength 31 / Endurance 41 give
                // floor(0.5*(31 + 41)) + 5*(level 2 - 1) = 41 initial health.
                CHECK_NEAR(npc.maxHealth, 41.0f, 0.01f);
                CHECK(npc.attackDamage > 0.0f);
                break;
            }
        }
        CHECK(haveFargoth);
        bool guardStatsChecked = false;
        for (const NpcSnapshot &npc : session.Npcs()) {
            if (npc.alive && LowerAscii(npc.baseEditorId).find("guard") != std::string::npos) {
                // Guards use autocalc race/class/level health, real weapon damage and armor rating.
                CHECK(npc.maxHealth > 100.0f);
                CHECK(npc.attackDamage > 5.0f);
                CHECK(npc.armorRating > 0.0f);
                guardStatsChecked = true;
                break;
            }
        }
        CHECK(guardStatsChecked);
        std::string fargothGreeting;
        size_t fargothTopicCount = 0;
        if (haveFargoth) {
            session.SetPlayerPosition(fargothPos);
            CHECK(session.Interact());
            if (session.Dialogue().active) {
                fargothGreeting = session.Dialogue().text;
                fargothTopicCount = session.Dialogue().topics.size();
                CHECK(ContainsCI(fargothGreeting, "ring"));
                CHECK(fargothTopicCount == session.KnownTopics().size());
                error.clear();
                CHECK(session.ExecuteScriptSource("AddTopic \"ring\"\n", &error));
                CHECK(error.empty());
                std::string chosenTopic = "ring";
                CHECK(!session.Dialogue().topics.empty());
                for (const std::string &topic : session.Dialogue().topics) {
                    if (LowerAscii(topic) == "ring") {
                        chosenTopic = topic;
                        break;
                    }
                }
                if (chosenTopic.empty() && !session.Dialogue().topics.empty())
                    chosenTopic = session.Dialogue().topics.front();
                if (!chosenTopic.empty()) {
                    error.clear();
                    CHECK(session.SelectDialogueTopic(chosenTopic, &error));
                    CHECK(!session.Dialogue().text.empty());
                }
                CHECK(session.EndDialogue());
            }
        }

        // Damage a tougher NPC once so save state carries live NPC health/hostility (Fargoth's
        // level-2 autocalc health is 41 and he dies to one hit), and add an active effect so
        // effect expiration state is persisted too.
        std::string woundedBaseId;
        std::string woundedRefId;
        float woundedHealth = 0.0f;
        {
            // Let agents settle, then pick a tough live target that survives one hit.
            session.Update(0.5f);
            session.SetSneaking(false);
            const RpgCharacter beforeHit = session.Character();
            for (int skill = 0; skill < kRpgSkillCount; ++skill)
                session.Character().skills[skill] = 100.0f;
            session.Character().attributes[RpgAttrAgility] = 100.0f;
            session.Character().attributes[RpgAttrLuck] = 100.0f;
            session.Character().attributes[RpgAttrStrength] = 100.0f;
            float fallbackHealth = 0.0f;
            std::string fallbackBaseId;
            for (int pass = 0; pass < 2 && woundedBaseId.empty(); ++pass) {
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (!npc.alive || npc.health <= (pass == 0 ? 100.0f : 60.0f))
                        continue;
                    if (pass == 0 && LowerAscii(npc.baseEditorId).find("guard") == std::string::npos)
                        continue;
                    if (fallbackBaseId.empty()) {
                        fallbackBaseId = npc.baseEditorId;
                        fallbackHealth = npc.health;
                    }
                }
                if (!fallbackBaseId.empty()) {
                    woundedBaseId = fallbackBaseId;
                    woundedHealth = fallbackHealth;
                }
            }
            CHECK(!woundedBaseId.empty());
            if (!woundedBaseId.empty()) {
                Vec3 targetPos{};
                bool haveTargetNow = false;
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (LowerAscii(npc.baseEditorId) == LowerAscii(woundedBaseId) && npc.alive) {
                        targetPos = npc.position;
                        woundedHealth = npc.health;
                        woundedRefId = npc.refEditorId;
                        haveTargetNow = true;
                        break;
                    }
                }
                CHECK(haveTargetNow);
                session.SetPlayerPosition({targetPos.x - 1.0f, targetPos.y, targetPos.z});
                session.SetPlayerAim(1.5707963f, 0.0f);
                CHECK(session.MeleeAttack());
                bool targetWounded = false;
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (npc.refEditorId == woundedRefId && npc.alive) {
                        targetWounded = true;
                        CHECK(npc.health < woundedHealth);
                        woundedHealth = npc.health;
                    }
                }
                CHECK(targetWounded);
            }
            session.Character() = beforeHit;
        }
        {
            RpgActiveEffect fx;
            fx.effectIndex = RpgEffect::Shield;
            fx.effectName = RpgSystem::EffectName(fx.effectIndex);
            fx.magnitude = 15.0f;
            fx.remaining = 30.0f;
            fx.duration = 60.0f;
            session.Character().activeEffects.push_back(fx);
        }

        // Journal/gold/bounty/RPG/clock state + exact-grid save/load round-trip.
        session.SetJournalStage("m16_e2e", 20);
        session.SetPlayerGold(777);
        session.AddBounty(25, "m16save");
        session.AddSkillUse(RpgSkillLongBlade, 2.0f);
        session.SetGameHour(14.5f);
        error.clear();
        CHECK(session.ExecuteScriptSource("\"m16_chest\"->Disable\n\"m16_chest\"->Unlock\nAddTopic \"m16_topic\"\n",
                                          &error));
        CHECK(error.empty());
        const int savedBounty = session.Bounty();
        const RpgCharacter savedCharacter = session.Character();
        const PlayerStats savedStats = session.Stats();
        const float savedHour = session.GameHour();
        const WeatherType savedWeather = session.CurrentWeather();
        const std::string savedCell = session.CellEditorId();
        error.clear();
        CHECK(session.Save(savePath.u8string(), &error));
        CHECK(error.empty());

        GameSession reloaded;
        error.clear();
        CHECK(reloaded.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        error.clear();
        CHECK(reloaded.Load(savePath.u8string(), &error));
        if (!error.empty())
            std::fprintf(stderr, "Morrowind M16 reload error: %s\n", error.c_str());
        CHECK(error.empty());
        CHECK(reloaded.CellEditorId() == savedCell);
        CHECK(reloaded.World().cell.exterior);
        CHECK(reloaded.World().cell.gridX == extGridX && reloaded.World().cell.gridY == extGridY);
        CHECK(reloaded.World().streamedCells.size() == 9);
        CHECK(reloaded.GetJournalStage("m16_e2e") == 20);
        bool journalFound = false;
        for (const JournalEntry &entry : reloaded.JournalEntries()) {
            if (entry.questId == "m16_e2e" && entry.stage == 20)
                journalFound = true;
        }
        CHECK(journalFound);
        CHECK(reloaded.PlayerGold() == 777);
        CHECK(reloaded.Bounty() == savedBounty);
        CHECK(reloaded.IsRefDisabled("m16_chest"));
        CHECK(reloaded.IsRefUnlocked("m16_chest"));
        bool topicFound = false;
        for (const std::string &topic : reloaded.KnownTopics()) {
            if (topic == "m16_topic")
                topicFound = true;
        }
        CHECK(topicFound);
        CHECK(reloaded.Character().raceId == savedCharacter.raceId);
        CHECK(reloaded.Character().classId == savedCharacter.classId);
        CHECK(reloaded.Character().female == savedCharacter.female);
        CHECK(reloaded.Character().birthSignId == "Beggar's Nose");
        {
            bool hasSignPower = false, hasLearned = false;
            for (const std::string &spell : reloaded.Spellbook()) {
                if (LowerAscii(spell) == "tower key")
                    hasSignPower = true;
                if (LowerAscii(spell) == "hearth heal")
                    hasLearned = true;
            }
            CHECK(hasSignPower && hasLearned);
        }
        CHECK_NEAR(reloaded.Character().skills[RpgSkillLongBlade], savedCharacter.skills[RpgSkillLongBlade], 1e-4);
        CHECK(reloaded.Stats().level == savedStats.level);
        CHECK_NEAR(reloaded.Stats().health, savedStats.health, 1e-3);
        CHECK_NEAR(reloaded.Stats().maxHealth, savedStats.maxHealth, 1e-3);
        CHECK_NEAR(reloaded.GameHour(), savedHour, 1e-3);
        CHECK(reloaded.CurrentWeather() == savedWeather);
        CHECK(reloaded.World().streamedCells.size() == session.World().streamedCells.size());
        const int reloadedBounty = reloaded.Bounty();
        // Saved live NPC state and active effects survive reload.
        bool targetRestored = false;
        for (const NpcSnapshot &npc : reloaded.Npcs()) {
            if (npc.refEditorId == woundedRefId) {
                targetRestored = true;
                CHECK(npc.alive);
                CHECK_NEAR(npc.health, woundedHealth, 0.01f);
            }
        }
        CHECK(targetRestored);
        CHECK(reloaded.Character().activeEffects.size() == 1);
        if (!reloaded.Character().activeEffects.empty()) {
            CHECK(reloaded.Character().activeEffects[0].effectIndex == RpgEffect::Shield);
            CHECK_NEAR(reloaded.Character().activeEffects[0].remaining, 30.0f, 0.01f);
            CHECK_NEAR(reloaded.Character().activeEffects[0].magnitude, 15.0f, 0.01f);
        }

        // Persisted hostility drives chase/attacks on reload; rest is blocked near enemies and when dead.
        {
            Vec3 targetNow{};
            bool haveNow = false;
            for (const NpcSnapshot &npc : reloaded.Npcs()) {
                if (npc.refEditorId == woundedRefId && npc.alive) {
                    targetNow = npc.position;
                    haveNow = true;
                    break;
                }
            }
            CHECK(haveNow);
            if (haveNow) {
                const float healthBefore = reloaded.Stats().health;
                reloaded.SetPlayerPosition({targetNow.x - 1.0f, targetNow.y, targetNow.z});
                reloaded.SetPlayerAim(1.5707963f, 0.0f);
                bool hostile = false;
                for (int i = 0; i < 12 && !hostile; ++i) {
                    reloaded.Update(0.5f);
                    for (const NpcSnapshot &npc : reloaded.Npcs()) {
                        if (npc.refEditorId == woundedRefId && npc.alive &&
                            (npc.state == NpcAgentState::Chase || npc.state == NpcAgentState::Strafe))
                            hostile = true;
                    }
                }
                CHECK(hostile);
                CHECK(reloaded.InCombat());
                for (int i = 0; i < 8 && reloaded.Stats().health >= healthBefore; ++i)
                    reloaded.Update(0.25f);
                CHECK(reloaded.Stats().health < healthBefore);
                std::string restError;
                CHECK(!reloaded.Rest(&restError));
                CHECK(restError.find("enemies") != std::string::npos);
                for (int i = 0; i < 160 && !reloaded.Stats().dead; ++i)
                    reloaded.Update(0.25f);
                CHECK(reloaded.Stats().dead);
                CHECK(reloaded.Stats().health <= 0.0f);
                restError.clear();
                CHECK(!reloaded.Rest(&restError));
                CHECK(restError.find("dead") != std::string::npos);
            }
        }

        // Deeper RPG systems on real data: spellmaking, alchemy, enchanting, factions,
        // encumbrance, dropped pickups and custom-state persistence.
        {
            reloaded.ModifyHealth(reloaded.Stats().maxHealth + 100.0f);
            CHECK(!reloaded.Stats().dead);
            const int aliveLevel = reloaded.Stats().level;
            reloaded.AddXp(500);
            CHECK(reloaded.Stats().level == aliveLevel);

            reloaded.Character().skills[RpgSkillDestruction] = 100.0f;
            for (float &skill : reloaded.Character().skills)
                skill = 100.0f;
            error.clear();
            CHECK(reloaded.CreateSpell("Test Firebolt", RpgEffect::FireDamage, -1, &error));
            CHECK(error.empty());
            bool customSpellFound = false;
            for (const std::string &spell : reloaded.Spellbook()) {
                if (spell.rfind("__custom_spell_", 0) == 0)
                    customSpellFound = true;
            }
            CHECK(customSpellFound);
            CHECK(reloaded.SelectSpell("__custom_spell_1"));
            reloaded.Stats().magicka = 5000.0f;
            {
                Vec3 nearestPos{};
                float bestSq = 25.0f * 25.0f;
                bool haveAimTarget = false;
                const Vec3 pp = reloaded.PlayerPosition();
                for (const NpcSnapshot &npc : reloaded.Npcs()) {
                    if (!npc.alive)
                        continue;
                    const float dx = npc.position.x - pp.x;
                    const float dy = npc.position.y - pp.y;
                    const float dz = npc.position.z - pp.z;
                    const float sq = dx * dx + dy * dy + dz * dz;
                    if (sq < bestSq) {
                        bestSq = sq;
                        nearestPos = npc.position;
                        haveAimTarget = true;
                    }
                }
                if (haveAimTarget)
                    AimPlayerAt(reloaded, nearestPos);
            }
            const float magickaBeforeCast = reloaded.Stats().magicka;
            error.clear();
            CHECK(reloaded.CastActiveSpell(&error));
            CHECK(error.empty());
            CHECK(reloaded.Stats().magicka < magickaBeforeCast);
            {
                bool sawSpellCastVfx = false;
                VfxEvent vfx;
                while (reloaded.TakePendingVfxEvent(vfx)) {
                    if (vfx.kind == VfxEvent::Kind::SpellBurst || vfx.kind == VfxEvent::Kind::SpellCast)
                        sawSpellCastVfx = true;
                }
                CHECK(sawSpellCastVfx);
            }

            {
                auto findSpellWithEffect = [&](int effectIndex, int requiredType) -> std::string {
                    std::string fallback;
                    for (const EsmObject &obj : reloaded.World().esm.objects) {
                        if (obj.type != "SPEL" || !obj.spell.present || obj.editorId.empty() ||
                            obj.spell.effects.empty() || (requiredType >= 0 && obj.spell.type != requiredType))
                            continue;
                        for (const EsmSpellEffect &fx : obj.spell.effects) {
                            if (fx.effectIndex != effectIndex)
                                continue;
                            if (fx.range == 0)
                                return obj.editorId;
                            if (fallback.empty())
                                fallback = obj.editorId;
                        }
                    }
                    return fallback;
                };
                auto latestCustomSpell = [&]() -> std::string {
                    std::string best;
                    long bestSerial = -1;
                    for (const std::string &id : reloaded.Spellbook()) {
                        if (id.rfind("__custom_spell_", 0) != 0)
                            continue;
                        long serial = std::strtol(id.c_str() + 15, nullptr, 10);
                        if (serial > bestSerial) {
                            bestSerial = serial;
                            best = id;
                        }
                    }
                    return best;
                };
                auto learnAndCast = [&](const std::string &id) -> bool {
                    if (id.empty())
                        return false;
                    error.clear();
                    if (!reloaded.ExecuteScriptSource("AddSpell \"" + id + "\"\n", &error) || !error.empty())
                        return false;
                    reloaded.Stats().magicka = 5000.0f;
                    if (!reloaded.SelectSpell(id))
                        return false;
                    error.clear();
                    return reloaded.CastActiveSpell(&error) && error.empty();
                };
                error.clear();
                reloaded.Character().skills[RpgSkillIllusion] = 100.0f;
                CHECK(reloaded.CreateSpell("Test Self Paralysis", RpgEffect::Paralyze, -1, &error, 1, 4));
                CHECK(error.empty());
                const std::string paralyzeSpell = latestCustomSpell();
                CHECK(!paralyzeSpell.empty());
                CHECK(learnAndCast(paralyzeSpell));
                CHECK(reloaded.IsParalyzed());
                const std::string cureParalyzeSpell = findSpellWithEffect(RpgEffect::CureParalyzation, 0);
                CHECK(!cureParalyzeSpell.empty());
                CHECK(learnAndCast(cureParalyzeSpell));
                CHECK(!reloaded.IsParalyzed());

                const std::string levitateSpell = findSpellWithEffect(RpgEffect::Levitate, 0);
                CHECK(!levitateSpell.empty());
                CHECK(learnAndCast(levitateSpell));
                CHECK(reloaded.IsLevitating() && reloaded.LevitateMagnitude() > 0.0f);
                const std::string dispelSpell = findSpellWithEffect(RpgEffect::Dispel, 0);
                CHECK(!dispelSpell.empty());
                CHECK(learnAndCast(dispelSpell));
                CHECK(!reloaded.IsLevitating());

                std::string summonSpell;
                for (const EsmObject &obj : reloaded.World().esm.objects) {
                    if (obj.type != "SPEL" || !obj.spell.present || obj.spell.type != 0 || obj.editorId.empty())
                        continue;
                    for (const EsmSpellEffect &fx : obj.spell.effects) {
                        if (fx.effectIndex >= RpgEffect::SummonScamp && fx.effectIndex <= 116) {
                            summonSpell = obj.editorId;
                            break;
                        }
                    }
                    if (!summonSpell.empty())
                        break;
                }
                CHECK(!summonSpell.empty());
                const size_t npcCountBeforeSummon = reloaded.Npcs().size();
                CHECK(learnAndCast(summonSpell));
                CHECK(!reloaded.SummonedCreatures().empty());
                CHECK(reloaded.Npcs().size() > npcCountBeforeSummon);
                int aliveSummons = 0;
                for (const NpcSnapshot &npc : reloaded.Npcs())
                    aliveSummons += (npc.summoned && npc.alive) ? 1 : 0;
                CHECK(aliveSummons >= 1);
                // Dispel dismisses summoned actors immediately along with their active effects.
                CHECK(learnAndCast(dispelSpell));
                CHECK(reloaded.SummonedCreatures().empty());
                aliveSummons = 0;
                for (const NpcSnapshot &npc : reloaded.Npcs())
                    aliveSummons += (npc.summoned && npc.alive) ? 1 : 0;
                CHECK(aliveSummons == 0);

                const size_t npcCountBeforePlace = reloaded.Npcs().size();
                error.clear();
                CHECK(reloaded.ExecuteScriptSource("PlaceAtPC \"scamp\" 1 200 0\n", &error));
                CHECK(error.empty());
                CHECK(reloaded.Npcs().size() == npcCountBeforePlace + 1);
                bool spawnedScamp = false;
                for (const NpcSnapshot &npc : reloaded.Npcs()) {
                    if (LowerAscii(npc.baseEditorId) == "scamp" && npc.alive)
                        spawnedScamp = true;
                }
                CHECK(spawnedScamp);

                std::string diseaseSpell;
                for (const EsmObject &obj : reloaded.World().esm.objects) {
                    if (obj.type == "SPEL" && obj.spell.present && obj.spell.type == 3 && !obj.editorId.empty()) {
                        diseaseSpell = obj.editorId;
                        break;
                    }
                }
                CHECK(!diseaseSpell.empty());
                error.clear();
                CHECK(reloaded.ExecuteScriptSource("AddSpell \"" + diseaseSpell + "\"\n", &error));
                CHECK(error.empty());
                CHECK(reloaded.CommonDiseaseCount() > 0);
                CHECK(reloaded.CommonDiseaseCount() == 1);
                const std::string cureDiseaseSpell = findSpellWithEffect(RpgEffect::CureCommonDisease, 0);
                CHECK(!cureDiseaseSpell.empty());
                CHECK(learnAndCast(cureDiseaseSpell));
                CHECK(reloaded.CommonDiseaseCount() == 0);

                // Random disease transmission from a disease-carrying actor (fDiseaseXferChance roll).
                std::string diseaseCarrier;
                for (const EsmObject &obj : reloaded.World().esm.objects) {
                    if ((obj.type != "CREA" && obj.type != "NPC_") || obj.spells.empty())
                        continue;
                    bool carriesNonCorprusDisease = false;
                    for (const std::string &sid : obj.spells) {
                        const EsmObject *sp = reloaded.World().esm.FindObjectByEditorId(sid);
                        if (sp == nullptr || sp->type != "SPEL" || !sp->spell.present || sp->spell.type != 3 ||
                            sp->spell.effects.empty() || obj.type == "NPC_")
                            continue;
                        bool hasCorprus = false;
                        for (const EsmSpellEffect &fx : sp->spell.effects)
                            hasCorprus = hasCorprus || fx.effectIndex == RpgEffect::Corprus;
                        if (!hasCorprus)
                            carriesNonCorprusDisease = true;
                    }
                    if (carriesNonCorprusDisease) {
                        diseaseCarrier = obj.editorId;
                        break;
                    }
                }
                CHECK(!diseaseCarrier.empty());
                if (!diseaseCarrier.empty()) {
                    bool infected = false;
                    for (int attempt = 0; attempt < 4000 && !infected; ++attempt)
                        infected = reloaded.TryInfectFromNpcBase(diseaseCarrier);
                    CHECK(infected);
                    CHECK(reloaded.CommonDiseaseCount() == 1);
                    CHECK(learnAndCast(cureDiseaseSpell));
                    CHECK(reloaded.CommonDiseaseCount() == 0);
                }

                // Resist/weakness/reflect helpers use active-effect magnitudes.
                {
                    RpgCharacter profile;
                    RpgActiveEffect resistFx;
                    resistFx.effectIndex = RpgEffect::ResistFire;
                    resistFx.magnitude = 60.0f;
                    resistFx.remaining = 10.0f;
                    profile.activeEffects.push_back(resistFx);
                    CHECK_NEAR(RpgSystem::ElementalMultiplier(profile, RpgEffect::FireDamage), 0.4f, 1e-4);
                    RpgActiveEffect weakFx;
                    weakFx.effectIndex = RpgEffect::WeaknessToFire;
                    weakFx.magnitude = 20.0f;
                    weakFx.remaining = 10.0f;
                    profile.activeEffects.push_back(weakFx);
                    CHECK_NEAR(RpgSystem::ElementalMultiplier(profile, RpgEffect::FireDamage), 0.6f, 1e-4);
                    RpgCharacter diseased;
                    RpgActiveEffect diseaseResist;
                    diseaseResist.effectIndex = RpgEffect::ResistCommonDisease;
                    diseaseResist.magnitude = 100.0f;
                    diseaseResist.remaining = 10.0f;
                    diseased.activeEffects.push_back(diseaseResist);
                    CHECK_NEAR(RpgSystem::DiseaseResistanceChance(diseased, 3, false), 0.0f, 1e-4);
                    CHECK_NEAR(RpgSystem::DiseaseResistanceChance(diseased, 2, false), 1.0f, 1e-4);
                    RpgCharacter reflector;
                    RpgActiveEffect reflectFx;
                    reflectFx.effectIndex = RpgEffect::Reflect;
                    reflectFx.magnitude = 35.0f;
                    reflectFx.remaining = 10.0f;
                    reflector.activeEffects.push_back(reflectFx);
                    CHECK_NEAR(RpgSystem::ReflectChance(reflector), 35.0f, 1e-4);
                    RpgActiveEffect absorbFx;
                    absorbFx.effectIndex = RpgEffect::SpellAbsorption;
                    absorbFx.magnitude = 25.0f;
                    absorbFx.remaining = 10.0f;
                    reflector.activeEffects.push_back(absorbFx);
                    CHECK_NEAR(RpgSystem::SpellAbsorptionChance(reflector), 25.0f, 1e-4);
                }

                // Corprus ignores ordinary disease cures until CureCorprusDisease, and drains
                // attributes over game days.
                std::string corprusSpell;
                for (const EsmObject &obj : reloaded.World().esm.objects) {
                    if (obj.type != "SPEL" || !obj.spell.present || obj.editorId.empty())
                        continue;
                    for (const EsmSpellEffect &fx : obj.spell.effects) {
                        if (fx.effectIndex == RpgEffect::Corprus) {
                            corprusSpell = obj.editorId;
                            break;
                        }
                    }
                    if (!corprusSpell.empty())
                        break;
                }
                CHECK(!corprusSpell.empty());
                if (!corprusSpell.empty()) {
                    error.clear();
                    CHECK(reloaded.ExecuteScriptSource("AddSpell \"" + corprusSpell + "\"\n", &error));
                    CHECK(error.empty());
                    CHECK(reloaded.HasCorprus());
                    CHECK(learnAndCast(cureDiseaseSpell));
                    CHECK(reloaded.HasCorprus());
                    const float strengthBeforeCorprus = reloaded.Character().attributes[RpgAttrStrength];
                    reloaded.Update(3600.0f); // one long game-time step at 30x/60x time scale
                    CHECK(reloaded.Character().attributes[RpgAttrStrength] < strengthBeforeCorprus);
                    const std::string cureCorprusSpell = findSpellWithEffect(RpgEffect::CureCorprusDisease, 0);
                    CHECK(!cureCorprusSpell.empty());
                    CHECK(learnAndCast(cureCorprusSpell));
                    CHECK(!reloaded.HasCorprus());
                }
            }

            std::string ingA, ingB;
            for (const EsmObject &a : reloaded.World().esm.objects) {
                if (a.type != "INGR" || a.editorId.empty())
                    continue;
                for (int i = 0; i < 4 && ingA.empty(); ++i) {
                    if (a.ingredientEffects[static_cast<size_t>(i)] < 0)
                        continue;
                    for (const EsmObject &b : reloaded.World().esm.objects) {
                        if (b.type != "INGR" || b.editorId.empty() || b.editorId == a.editorId)
                            continue;
                        bool sharedKey = false;
                        for (int j = 0; j < 4; ++j) {
                            if (b.ingredientEffects[static_cast<size_t>(j)] ==
                                    a.ingredientEffects[static_cast<size_t>(i)] &&
                                b.ingredientEffectSkill[static_cast<size_t>(j)] ==
                                    a.ingredientEffectSkill[static_cast<size_t>(i)] &&
                                b.ingredientEffectAttribute[static_cast<size_t>(j)] ==
                                    a.ingredientEffectAttribute[static_cast<size_t>(i)])
                                sharedKey = true;
                        }
                        if (sharedKey) {
                            ingA = a.editorId;
                            ingB = b.editorId;
                            break;
                        }
                    }
                }
                if (!ingA.empty())
                    break;
            }
            CHECK(!ingA.empty() && !ingB.empty());
            std::string mortarId;
            float mortarQuality = 0.0f;
            for (const EsmObject &obj : reloaded.World().esm.objects) {
                if (obj.type == "APPA" && obj.item.present && obj.item.type == 0 && obj.editorId == "apparatus_a_mortar_01") {
                    mortarId = obj.editorId;
                    mortarQuality = obj.item.quality;
                }
            }
            CHECK(!mortarId.empty());
            CHECK_NEAR(mortarQuality, 0.5f, 1e-4f);
            // Alchemy requires a mortar and pestle (real APPA AADT data).
            reloaded.AddItem(ingA, 1, "INGR");
            reloaded.AddItem(ingB, 1, "INGR");
            error.clear();
            CHECK(!reloaded.BrewPotion(&error));
            CHECK(error.find("mortar") != std::string::npos);
            reloaded.AddItem(mortarId, 1, "APPA");
            reloaded.Character().skills[RpgSkillAlchemy] = 100.0f;
            for (int attempt = 0; attempt < 6; ++attempt) {
                reloaded.AddItem(ingA, 1, "INGR");
                reloaded.AddItem(ingB, 1, "INGR");
                error.clear();
                if (reloaded.BrewPotion(&error))
                    break;
            }
            std::string brewedPotionId;
            for (const auto &item : reloaded.Items("ALCH")) {
                if (item.first.rfind("__brewed_potion_", 0) == 0 && item.second > 0)
                    brewedPotionId = item.first;
            }
            CHECK(!brewedPotionId.empty());
            if (!brewedPotionId.empty()) {
                error.clear();
                CHECK(reloaded.UsePotion(brewedPotionId, &error));
                CHECK(reloaded.ItemCount(brewedPotionId) == 0);
            }

            std::string enchantWeapon = "steel shardblade";
            std::string soulGem;
            for (const EsmObject &obj : reloaded.World().esm.objects) {
                if (obj.type != "MISC" || obj.editorId.empty())
                    continue;
                const std::string lower = LowerAscii(obj.editorId);
                if (lower.find("soulgem") != std::string::npos ||
                    LowerAscii(obj.fullName).find("soul gem") != std::string::npos) {
                    soulGem = obj.editorId;
                    break;
                }
            }
            CHECK(!soulGem.empty());
            reloaded.Character().skills[RpgSkillEnchant] = 100.0f;
            reloaded.AddItem(enchantWeapon, 1, "WEAP");
            reloaded.AddItem(soulGem, 1, "MISC");
            error.clear();
            CHECK(!reloaded.EnchantItem(enchantWeapon, RpgEffect::FireDamage, &error));
            CHECK(error.find("filled soul gem") != std::string::npos);
            CHECK(reloaded.FilledSoulGemCount() == 0);
            bool enchanted = false;
            for (int attempt = 0; attempt < 6 && !enchanted; ++attempt) {
                if (reloaded.FilledSoulGemCount(soulGem) == 0) {
                    if (reloaded.ItemCount(soulGem) <= 0)
                        reloaded.AddItem(soulGem, 1, "MISC");
                    error.clear();
                    CHECK(reloaded.FillSoulGemWithSoul(soulGem, 10, &error));
                    CHECK(error.empty());
                }
                CHECK(reloaded.FilledSoulGemCount(soulGem) == 1);
                error.clear();
                if (reloaded.EnchantItem(enchantWeapon, RpgEffect::FireDamage, &error))
                    enchanted = true;
            }
            CHECK(enchanted);
            const int enchantChargeBeforeSave = reloaded.EnchantedItemCharge(enchantWeapon);
            CHECK(enchantChargeBeforeSave > 0);
            CHECK(reloaded.EnchantedItemMaxCharge(enchantWeapon) == enchantChargeBeforeSave);
            error.clear();
            CHECK(!reloaded.RechargeEnchantedItem(enchantWeapon, soulGem, &error));
            CHECK(error.find("fully charged") != std::string::npos);
            // Keep a spare filled gem to verify save/load persistence.
            reloaded.AddItem(soulGem, 1, "MISC");
            error.clear();
            CHECK(reloaded.FillSoulGemWithSoul(soulGem, 10, &error));
            CHECK(reloaded.FilledSoulGemCount(soulGem) >= 1);
            const std::vector<GameSession::FilledSoulGemInfo> filledList = reloaded.FilledSoulGems();
            CHECK(!filledList.empty());
            if (!filledList.empty()) {
                CHECK(LowerAscii(filledList[0].itemId) == LowerAscii(soulGem));
                CHECK(filledList[0].soul > 0);
            }

            error.clear();
            CHECK(reloaded.JoinFaction("Thieves Guild", &error));
            CHECK(error.empty());
            CHECK(reloaded.Character().factionId == "Thieves Guild");
            reloaded.Character().attributes[RpgAttrAgility] = 100.0f;
            reloaded.Character().attributes[RpgAttrPersonality] = 100.0f;
            for (int skillIndex : {RpgSkillMarksman, RpgSkillShortBlade, RpgSkillLightArmor, RpgSkillAcrobatics,
                                   RpgSkillSneak, RpgSkillSecurity}) {
                reloaded.Character().skills[skillIndex] = 100.0f;
            }
            error.clear();
            CHECK(reloaded.AdvanceFaction(&error));
            CHECK(error.empty());
            CHECK(reloaded.Character().factionRank == 1);

            const size_t beforeDrop = reloaded.World().cell.instances.size();
            reloaded.AddItem(enchantWeapon, 1, "WEAP");
            const int weaponCountBeforeDrop = reloaded.ItemCount(enchantWeapon);
            error.clear();
            CHECK(reloaded.DropItem(enchantWeapon, 1, &error));
            CHECK(error.empty());
            CHECK(reloaded.World().cell.instances.size() == beforeDrop + 1);
            CHECK(reloaded.ItemCount(enchantWeapon) == weaponCountBeforeDrop - 1);

            reloaded.AddItem(enchantWeapon, 2000, "WEAP");
            CHECK(reloaded.IsOverEncumbered());
            reloaded.RemoveItem(enchantWeapon, 2000);
            CHECK(!reloaded.IsOverEncumbered());

            const std::filesystem::path craftSavePath = tempDirM16() / "m16_craft_save.json";
            error.clear();
            CHECK(reloaded.Save(craftSavePath.u8string(), &error));
            CHECK(error.empty());
            CHECK(reloaded.CreateSpell("Temporary Spell", RpgEffect::FireDamage, -1, &error));
            reloaded.RemoveItem(enchantWeapon, reloaded.ItemCount(enchantWeapon));
            error.clear();
            CHECK(reloaded.Load(craftSavePath.u8string(), &error));
            CHECK(error.empty());
            bool customSpellAfterLoad = false;
            for (const std::string &spell : reloaded.Spellbook()) {
                if (spell.rfind("__custom_spell_", 0) == 0)
                    customSpellAfterLoad = true;
            }
            CHECK(customSpellAfterLoad);
            CHECK(reloaded.Character().factionId == "Thieves Guild");
            CHECK(reloaded.Character().factionRank == 1);
            CHECK(reloaded.ItemCount(enchantWeapon) > 0);
            CHECK(reloaded.EnchantedItemCharge(enchantWeapon) == enchantChargeBeforeSave);
            CHECK(reloaded.FilledSoulGemCount(soulGem) >= 1);
            CHECK(!reloaded.Stats().dead);
            bool droppedRestored = false;
            for (const GameInstance &inst : reloaded.World().cell.instances) {
                if (inst.baseEditorId == enchantWeapon && inst.dynamic && inst.refEditorId.rfind("__dropped_", 0) == 0)
                    droppedRestored = true;
            }
            CHECK(droppedRestored);
        }

        std::printf("Morrowind M16 end-to-end: Socucius=ok topics | door='%s' -> Seyda Neen grid=(%d,%d) "
                    "streamed=9 weather=%s | Fargoth=ok topics=%zu | save/reload gold=%d bounty=%d "
                    "journal=ok rpgSkill=%.1f exactGrid=ok ws=%.1fMB fatal_errors=0\n",
                    exitDoor.c_str(), extGridX, extGridY, weatherName, fargothTopicCount, reloaded.PlayerGold(),
                    reloadedBounty, reloaded.Character().skills[RpgSkillLongBlade], WorkingSetMb());
    }

    // Script AI packages (AiActivate), voice timing, and modal message boxes on real data.
    {
        GameSession aiSession;
        std::string error;
        CHECK(aiSession.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (aiSession.IsInitialized()) {
            error.clear();
            CHECK(aiSession.ExecuteScriptSource("Say \"Vo\\\\Misc\\\\CharGen Class1.wav\", \"Speech probe\"\n",
                                                &error));
            CHECK(error.empty());
            CHECK(aiSession.SayTimeRemaining() > 1.0f && aiSession.SayTimeRemaining() < 15.0f);
            error.clear();
            CHECK(aiSession.ExecuteScriptSource("MessageBox \"Modal probe\"\n", &error));
            CHECK(error.empty());
            CHECK(aiSession.MessageBoxOpen());
            CHECK(aiSession.MessageBoxText() == "Modal probe");
            aiSession.DismissMessageBox();
            CHECK(!aiSession.MessageBoxOpen());

            size_t bestNpc = aiSession.Npcs().size();
            size_t bestDoor = aiSession.World().cell.instances.size();
            float bestPair = 1.0e9f;
            for (size_t n = 0; n < aiSession.Npcs().size(); ++n) {
                const NpcSnapshot &npc = aiSession.Npcs()[n];
                if (!npc.alive)
                    continue;
                for (size_t d = 0; d < aiSession.World().cell.instances.size(); ++d) {
                    const GameInstance &inst = aiSession.World().cell.instances[d];
                    if (inst.baseType != "DOOR" || inst.disabled)
                        continue;
                    const float dx = inst.position.x - npc.position.x;
                    const float dy = inst.position.y - npc.position.y;
                    const float dz = inst.position.z - npc.position.z;
                    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dist < bestPair) {
                        bestPair = dist;
                        bestNpc = n;
                        bestDoor = d;
                    }
                }
            }
            CHECK(bestNpc < aiSession.Npcs().size());
            if (bestNpc < aiSession.Npcs().size()) {
                const std::string npcRef = aiSession.Npcs()[bestNpc].refEditorId;
                const std::string doorRef = aiSession.World().cell.instances[bestDoor].refEditorId;
                error.clear();
                CHECK(aiSession.ExecuteScriptSource("\"" + npcRef + "\"->AiActivate \"" + doorRef + "\"\n", &error));
                CHECK(error.empty());
                bool sawActivatePackage = false;
                for (const NpcSnapshot &npc : aiSession.Npcs()) {
                    if (npc.refEditorId == npcRef && npc.aiPackage == "Activate")
                        sawActivatePackage = true;
                }
                CHECK(sawActivatePackage);
                bool packageDone = false;
                for (int step = 0; step < 1500 && !packageDone; ++step) {
                    aiSession.Update(1.0f / 60.0f);
                    for (const NpcSnapshot &npc : aiSession.Npcs()) {
                        if (npc.refEditorId == npcRef && npc.aiPackageDone)
                            packageDone = true;
                    }
                }
                CHECK(packageDone);
            }
        }
    }

    // Per-slot armor skill classification against real ARMO weights and GMST thresholds.
    {
        EsmPlugin plugin;
        std::string error;
        CHECK(EsmReader::LoadFile(realEsm.u8string(), plugin, error));
        int light = 0, medium = 0, heavy = 0;
        for (const EsmObject &obj : plugin.objects) {
            if (obj.type != "ARMO" || !obj.armor.present)
                continue;
            const int skill = RpgSystem::ArmorSkillForItem(plugin, obj.armor);
            light += skill == RpgSkillLightArmor ? 1 : 0;
            medium += skill == RpgSkillMediumArmor ? 1 : 0;
            heavy += skill == RpgSkillHeavyArmor ? 1 : 0;
        }
        CHECK(light > 0 && medium > 0 && heavy > 0);
    }

    // Levitation holds the player at the water surface instead of swimming.
    {
        GameSession waterSession;
        std::string error;
        CHECK(waterSession.Initialize(realEsm.u8string(), &error, "Seyda Neen"));
        if (waterSession.IsInitialized() && waterSession.World().hasWater) {
            waterSession.SetPlayerGold(1000);
            for (float &skill : waterSession.Character().skills)
                skill = 100.0f;
            const Vec3 base = waterSession.PlayerPosition();
            waterSession.SetPlayerPosition({base.x, -0.7f, base.z});
            waterSession.Update(0.05f);
            CHECK(waterSession.IsSwimming());
            error.clear();
            CHECK(waterSession.CreateSpell("M16 Levitation Probe", RpgEffect::Levitate, -1, &error, 10, 30));
            waterSession.Stats().magicka = 5000.0f;
            CHECK(waterSession.SelectSpell("__custom_spell_1"));
            error.clear();
            CHECK(waterSession.CastActiveSpell(&error));
            CHECK(waterSession.IsLevitating());
            waterSession.Update(0.05f);
            CHECK(!waterSession.IsSwimming());
            CHECK(waterSession.PlayerPosition().y >= 0.0f);
        }
    }

        // Drowning: head underwater depletes breath and damages the player.
        {
            GameSession diveSession;
            std::string error;
            CHECK(diveSession.Initialize(realEsm.u8string(), &error, "Seyda Neen"));
            if (diveSession.IsInitialized() && diveSession.World().hasWater) {
                const Vec3 base = diveSession.PlayerPosition();
                diveSession.SetPlayerPosition({base.x, -2.0f, base.z});
                diveSession.Stats().health = 100.0f;
                const float before = diveSession.Stats().health;
                for (int i = 0; i < 18; ++i)
                    diveSession.Update(1.0f);
                CHECK(diveSession.BreathRemaining() <= 0.01f);
                CHECK(diveSession.Stats().health < before - 5.0f);
            }
        }

    // Summoned creatures retaliate against hostile NPCs placed nearby.
    {
        GameSession summonSession;
        std::string error;
        CHECK(summonSession.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (summonSession.IsInitialized()) {
            summonSession.SetPlayerGold(1000);
            for (float &skill : summonSession.Character().skills)
                skill = 100.0f;
            std::string summonSpell;
            for (const EsmObject &obj : summonSession.World().esm.objects) {
                if (obj.type != "SPEL" || !obj.spell.present || obj.spell.type != 0 || obj.spell.effects.empty())
                    continue;
                for (const EsmSpellEffect &fx : obj.spell.effects) {
                    if (fx.effectIndex >= RpgEffect::SummonScamp && fx.effectIndex <= 116) {
                        summonSpell = obj.editorId;
                        break;
                    }
                }
                if (!summonSpell.empty())
                    break;
            }
            CHECK(!summonSpell.empty());
            error.clear();
            CHECK(summonSession.ExecuteScriptSource("AddSpell \"" + summonSpell + "\"\n", &error));
            summonSession.Stats().magicka = 5000.0f;
            CHECK(summonSession.SelectSpell(summonSpell));
            error.clear();
            CHECK(summonSession.CastActiveSpell(&error));
            CHECK(summonSession.ExecuteScriptSource("PlaceAtPC \"scamp\" 1 250 0\n", &error));
            std::string hostileRef;
            float hostileHealthBefore = 0.0f;
            for (const NpcSnapshot &npc : summonSession.Npcs()) {
                if (!npc.summoned && LowerAscii(npc.baseEditorId) == "scamp" && npc.alive) {
                    hostileRef = npc.refEditorId;
                    hostileHealthBefore = npc.health;
                    break;
                }
            }
            CHECK(!hostileRef.empty());
            if (!hostileRef.empty()) {
                bool damaged = false;
                for (int step = 0; step < 900 && !damaged; ++step) {
                    summonSession.Update(1.0f / 60.0f);
                    for (const NpcSnapshot &npc : summonSession.Npcs()) {
                        if (npc.refEditorId == hostileRef && (!npc.alive || npc.health < hostileHealthBefore))
                            damaged = true;
                    }
                }
                CHECK(damaged);
            }
        }
    }

    // Hostile spellcasters cast damage spells, with player resistance/reflection/absorption.
    {
        GameSession casterSession;
        std::string error;
        CHECK(casterSession.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (casterSession.IsInitialized()) {
            std::string casterBase;
            for (const EsmObject &obj : casterSession.World().esm.objects) {
                if (obj.type != "CREA" || obj.spells.empty())
                    continue;
                for (const std::string &sid : obj.spells) {
                    const EsmObject *spell = casterSession.World().esm.FindObjectByEditorId(sid);
                    if (spell == nullptr || spell->type != "SPEL" || !spell->spell.present || spell->spell.type != 0)
                        continue;
                    bool harmful = false;
                    for (const EsmSpellEffect &fx : spell->spell.effects) {
                        if (fx.effectIndex == RpgEffect::FireDamage || fx.effectIndex == RpgEffect::FrostDamage ||
                            fx.effectIndex == RpgEffect::ShockDamage || fx.effectIndex == RpgEffect::DamageHealth)
                            harmful = true;
                    }
                    if (harmful) {
                        casterBase = obj.editorId;
                        break;
                    }
                }
                if (!casterBase.empty())
                    break;
            }
            CHECK(!casterBase.empty());
            if (!casterBase.empty()) {
                error.clear();
                CHECK(casterSession.ExecuteScriptSource("PlaceAtPC \"" + casterBase + "\" 1 350 0\n", &error));
                CHECK(error.empty());
                NpcSnapshot casterSnap;
                bool haveCaster = false;
                for (const NpcSnapshot &npc : casterSession.Npcs()) {
                    if (LowerAscii(npc.baseEditorId) == LowerAscii(casterBase) && npc.alive) {
                        casterSnap = npc;
                        haveCaster = true;
                    }
                }
                CHECK(haveCaster);
                CHECK(casterSnap.maxMagicka > 0.0f);
                CHECK_NEAR(casterSnap.magicka, casterSnap.maxMagicka, 1.0e-3f);
                const float healthBefore = casterSession.Stats().health;
                const size_t effectsBefore = casterSession.ActiveEffects().size();
                bool castSeen = false;
                bool castVfx = false;
                bool castSound = false;
                bool castPulse = false;
                for (int step = 0; step < 900 && !castSeen; ++step) {
                    casterSession.Update(1.0f / 60.0f);
                    for (const std::string &note : casterSession.Notifications()) {
                        if (note.find(" casts ") != std::string::npos)
                            castSeen = true;
                    }
                    VfxEvent vfx;
                    while (casterSession.TakePendingVfxEvent(vfx)) {
                        if (vfx.kind == VfxEvent::Kind::SpellBurst)
                            castVfx = true;
                    }
                    SoundEvent sound;
                    while (casterSession.TakePendingSoundEvent(sound)) {
                        if (ContainsCI(sound.path, "sggnmagic"))
                            castSound = true;
                    }
                    for (const CharacterInstance &ci : casterSession.World().characterInstances) {
                        if (ci.attackPulse > 0.1f)
                            castPulse = true;
                    }
                }
                CHECK(castSeen);
                CHECK(castVfx);
                CHECK(castSound);
                CHECK(castPulse);
                CHECK(casterSession.Stats().health < healthBefore || casterSession.Stats().dead ||
                      casterSession.ActiveEffects().size() > effectsBefore);
                float magickaAfterCast = casterSnap.maxMagicka;
                for (const NpcSnapshot &npc : casterSession.Npcs()) {
                    if (npc.refEditorId == casterSnap.refEditorId)
                        magickaAfterCast = npc.magicka;
                }
                CHECK(magickaAfterCast < casterSnap.maxMagicka - 0.01f);
                for (int step = 0; step < 60; ++step)
                    casterSession.Update(1.0f / 60.0f);
                float magickaAfterRegen = magickaAfterCast;
                for (const NpcSnapshot &npc : casterSession.Npcs()) {
                    if (npc.refEditorId == casterSnap.refEditorId)
                        magickaAfterRegen = npc.magicka;
                }
                CHECK(magickaAfterRegen > magickaAfterCast);
            }
        }
    }

    // Real ESM: cross-cell PositionCell relocates an NPC into a cell with no REFR for it.
    {
        GameSession relocation;
        std::string error;
        CHECK(relocation.Initialize(realEsm.u8string(), &error, "Seyda Neen"));
        if (relocation.IsInitialized()) {
            NpcSnapshot fargoth;
            CHECK(FindRuntimeSnap(relocation, "fargoth", fargoth));
            error.clear();
            CHECK(relocation.ExecuteScriptSource(
                "\"" + fargoth.refEditorId + "\"->PositionCell 1200 800 100 90 \"Balmora\"\n", &error));
            CHECK(error.empty());
            error.clear();
            CHECK(relocation.ExecuteScriptSource("Player->PositionCell 1500 800 100 0 \"Balmora\"\n", &error));
            CHECK(error.empty());
            CHECK(relocation.CellEditorId() == "Balmora");
            bool foundMoved = false;
            Vec3 movedPos{};
            for (const NpcSnapshot &npc : relocation.Npcs()) {
                if (npc.refEditorId == fargoth.refEditorId && npc.alive) {
                    foundMoved = true;
                    movedPos = npc.position;
                    break;
                }
            }
            CHECK(foundMoved);
            if (foundMoved) {
                CHECK_NEAR(movedPos.x, 12.0f, 0.25f);
                CHECK_NEAR(movedPos.z, -8.0f, 0.25f);
            }
        }
    }
    // Real ESM: barter prices follow live disposition and merchant stats/fatigue.
    {
        GameSession trade;
        std::string error;
        CHECK(trade.Initialize(realEsm.u8string(), &error, "Seyda Neen, Arrille's Tradehouse"));
        if (trade.IsInitialized()) {
            NpcSnapshot merchant;
            bool haveMerchant = false;
            for (const NpcSnapshot &npc : trade.Npcs()) {
                if (LowerAscii(npc.baseEditorId) == "arrille" || ContainsCI(npc.name, "Arrille")) {
                    merchant = npc;
                    haveMerchant = true;
                    break;
                }
            }
            CHECK(haveMerchant);
            if (haveMerchant) {
                DisableOtherRuntimeNpcs(trade, merchant.refEditorId);
                trade.SetPlayerPosition({merchant.position.x + 0.8f, merchant.position.y, merchant.position.z});
                AimPlayerAt(trade, merchant.position, 1.0f);
                CHECK(trade.Interact());
                CHECK(trade.Dialogue().active);
                CHECK(trade.DialogueCanBarter());
                std::string stockItem;
                for (const auto &entry : trade.MerchantStock()) {
                    if (entry.second > 0) {
                        stockItem = entry.first;
                        break;
                    }
                }
                CHECK(!stockItem.empty());
                if (!stockItem.empty()) {
                    const int basePrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(basePrice > 0);
                    error.clear();
                    CHECK(trade.ExecuteScriptSource("\"" + merchant.refEditorId + "\"->SetDisposition 10\n",
                                                    &error));
                    CHECK(error.empty());
                    CHECK(trade.DialogueDisposition() == 10);
                    const int lowDispositionPrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(lowDispositionPrice > basePrice);
                    error.clear();
                    CHECK(trade.ExecuteScriptSource("\"" + merchant.refEditorId + "\"->SetDisposition 90\n",
                                                    &error));
                    const int highDispositionPrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(highDispositionPrice < lowDispositionPrice);
                    error.clear();
                    CHECK(trade.ExecuteScriptSource(
                        "\"" + merchant.refEditorId + "\"->SetMercantile 0\n" +
                        "\"" + merchant.refEditorId + "\"->SetPersonality 0\n" +
                        "\"" + merchant.refEditorId + "\"->SetLuck 0\n" +
                        "\"" + merchant.refEditorId + "\"->SetFatigue 100\n",
                        &error));
                    const int lowMerchantPrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(lowMerchantPrice < highDispositionPrice);
                    error.clear();
                    CHECK(trade.ExecuteScriptSource("\"" + merchant.refEditorId + "\"->SetMercantile 100\n",
                                                    &error));
                    const int highMercantilePrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(highMercantilePrice > lowMerchantPrice);
                    error.clear();
                    CHECK(trade.ExecuteScriptSource(
                        "\"" + merchant.refEditorId + "\"->SetMercantile 0\n" +
                        "\"" + merchant.refEditorId + "\"->SetPersonality 100\n" +
                        "\"" + merchant.refEditorId + "\"->SetLuck 100\n",
                        &error));
                    const int socialMerchantPrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(socialMerchantPrice > lowMerchantPrice);
                    error.clear();
                    CHECK(trade.ExecuteScriptSource("\"" + merchant.refEditorId + "\"->SetFatigue 10\n", &error));
                    const int tiredMerchantPrice = trade.DialogueBuyPrice(stockItem);
                    CHECK(tiredMerchantPrice < socialMerchantPrice);
                }
            }
        }
    }

    // Balmora teleport/cell-load validation: grounded spawn, assembled NPCs, memory.
    {
        GameSession balmora;
        std::string error;
        CHECK(balmora.Initialize(realEsm.u8string(), &error, "Balmora"));
        if (!balmora.IsInitialized()) {
            std::fprintf(stderr, "Morrowind M16 Balmora init error: %s\n", error.c_str());
            return;
        }
        CHECK(balmora.World().cell.exterior);
        CHECK(balmora.World().assembledNpcs > 0);
        CHECK(!balmora.Npcs().empty());
        CHECK(balmora.Npcs().size() > 1);
        CharacterInput idle;
        for (int i = 0; i < 30; ++i) {
            balmora.World().physics.SetCharacterInput(balmora.World().player, idle);
            balmora.World().physics.StepFixed();
        }
        const CharacterState st = balmora.World().physics.GetCharacterState(balmora.World().player);
        CHECK(st.onGround);
        CHECK(std::isfinite(st.position.x) && std::isfinite(st.position.y) && std::isfinite(st.position.z));
        error.clear();
        CHECK(balmora.ExecuteScriptSource("ShowMap \"Balmora\"\n", &error));
        CHECK(error.empty());
        CHECK(!balmora.VisitedLocations().empty());
        for (const auto &entry : balmora.VisitedLocations())
            CHECK(LowerAscii(entry.second).rfind("balmora", 0) == 0);
        CHECK(WorkingSetMb() < 1024.0);
        std::printf("Morrowind M16 Balmora: cell='%s' exterior=1 assembledNpcs=%zu npcs=%zu grounded=1 "
                    "spawn=(%.2f,%.2f,%.2f) weather=%s ws=%.1fMB fatal_errors=0\n",
                    balmora.CellEditorId().c_str(), balmora.World().assembledNpcs, balmora.Npcs().size(),
                    st.position.x, st.position.y, st.position.z, WeatherTypeName(balmora.CurrentWeather()),
                    WorkingSetMb());
    }
    CHECK(WorkingSetMb() < 1024.0);
}

// ---- Parity fix pack fixture ------------------------------------------------

Bytes BuildParityEsm()
{
    Bytes esm;
    AppendTes3Header(esm);
    auto addStat = [&](const char *id, const char *name) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", name);
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "STAT", payload);
    };
    addStat("ParityFloor", "Parity Floor");
    addStat("ParityShrine", "Imperial Shrine");
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "NavFloor");
        AddZStringSub(payload, "FNAM", "Nav Floor");
        AddZStringSub(payload, "MODL", "meshes\\test\\navfloor.nif");
        AddTes3Record(esm, "STAT", payload);
    }
    for (int index : {0, 1, 7, 8, 9, 11, 14, 27, 28, 39, 40, 42, 46, 47, 60, 61, 62, 63, 64, 65, 66, 75, 76, 79, 80,
                      86, 90, 117, 120, 133, 135, 136})
        AddTestMgef(esm, index);
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParitySkill");
        Bytes indx;
        indx.I32(0);
        AddTes3Sub(payload, "INDX", indx);
        Bytes skdt;
        skdt.I32(0);
        skdt.I32(0);
        for (int i = 0; i < 4; ++i)
            skdt.F32(1.0f);
        AddTes3Sub(payload, "SKDT", skdt);
        AddTes3Record(esm, "SKIL", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityRace");
        AddZStringSub(payload, "FNAM", "Parity Race");
        Bytes radt;
        for (int i = 0; i < 7; ++i) {
            radt.I32(i);
            radt.I32(0);
        }
        for (int i = 0; i < 16; ++i)
            radt.I32(40);
        radt.F32(1.0f);
        radt.F32(1.0f);
        radt.F32(1.0f);
        radt.F32(1.0f);
        radt.I32(1);
        AddTes3Sub(payload, "RADT", radt);
        AddZStringSub(payload, "NPCS", "ParityAbility");
        AddTes3Record(esm, "RACE", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParitySign");
        AddZStringSub(payload, "FNAM", "Parity Sign");
        AddZStringSub(payload, "NPCS", "ParitySignAbility");
        AddTes3Record(esm, "BSGN", payload);
    }
    AddTestSpell(esm, "ParityAbility", 0,
                 {MakeTestEffect(RpgEffect::FortifyAttribute, 0, 0, 10, -1, -1, RpgAttrStrength)}, 1);
    AddTestSpell(esm, "ParitySignAbility", 0, {MakeTestEffect(RpgEffect::FortifyHealth, 0, 0, 20)}, 1);
    AddTestSpell(esm, "ParitySelfHeal", 1, {MakeTestEffect(RpgEffect::RestoreHealth, 0, 0, 10)});
    AddTestSpell(esm, "ParityAbsorb", 1, {MakeTestEffect(RpgEffect::AbsorbHealth, 2, 2, 5)});
    AddTestSpell(esm, "ParityPoison", 1, {MakeTestEffect(RpgEffect::Poison, 0, 2, 5)});
    AddTestSpell(esm, "ParityFortifyHealth", 1, {MakeTestEffect(RpgEffect::FortifyHealth, 0, 5, 20)});
    AddTestSpell(esm, "ParityFeather", 1, {MakeTestEffect(RpgEffect::Feather, 0, 10, 50)});
    AddTestSpell(esm, "ParityDetectKey", 1, {MakeTestEffect(RpgEffect::DetectKey, 0, 10, 50)});
    AddTestSpell(esm, "ParityMark", 1, {MakeTestEffect(RpgEffect::Mark, 0, 1, 1)});
    AddTestSpell(esm, "ParityRecall", 1, {MakeTestEffect(RpgEffect::Recall, 0, 1, 1)});
    AddTestSpell(esm, "ParityDivine", 1, {MakeTestEffect(RpgEffect::DivineIntervention, 0, 1, 1)});
    AddTestSpell(esm, "ParityBound", 1, {MakeTestEffect(RpgEffect::BoundDagger, 0, 5, 1)});
    AddTestSpell(esm, "ParitySilence", 1, {MakeTestEffect(RpgEffect::Silence, 0, 5, 1)});
    AddTestSpell(esm, "ParityStunted", 1, {MakeTestEffect(RpgEffect::StuntedMagicka, 0, 5, 1)});
    AddTestSpell(esm, "ParitySwift", 1, {MakeTestEffect(RpgEffect::SwiftSwim, 0, 5, 100)});
    AddTestSpell(esm, "ParityJump", 1, {MakeTestEffect(RpgEffect::Jump, 0, 5, 100)});
    AddTestSpell(esm, "ParityHugeFire", 10, {MakeTestEffect(RpgEffect::FireDamage, 2, 10, 1000)});
    AddTestSpell(esm, "ParityFireTrap", 5, {MakeTestEffect(RpgEffect::FireDamage, 2, 1, 25)});
    AddTestSpell(esm, "vampire blood parity", 0, {MakeTestEffect(RpgEffect::RestoreFatigue, 0, 1, 1)}, 3);
    // Ingredients: A+B share RestoreHealth, A+C share RestoreMagicka.
    auto addIngredient = [&](const char *id, int e0, int e1) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", id);
        Bytes irdt;
        irdt.F32(0.1f);
        irdt.I32(5);
        for (int slot = 0; slot < 4; ++slot) {
            const int effect = slot == 0 ? e0 : (slot == 1 ? e1 : -1);
            irdt.U16(static_cast<uint16_t>(effect & 0xffff));
            irdt.U8(0xff);
            irdt.U8(0xff);
        }
        AddTes3Sub(payload, "IRDT", irdt);
        AddTes3Record(esm, "INGR", payload);
    };
    addIngredient("ParityIngA", RpgEffect::RestoreHealth, RpgEffect::RestoreMagicka);
    addIngredient("ParityIngB", RpgEffect::RestoreHealth, -1);
    addIngredient("ParityIngC", RpgEffect::RestoreMagicka, -1);
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityMortar");
        AddZStringSub(payload, "FNAM", "Parity Mortar");
        Bytes aadt;
        aadt.I32(0);
        aadt.F32(1.0f);
        aadt.F32(1.0f);
        aadt.I32(5);
        AddTes3Sub(payload, "AADT", aadt);
        AddTes3Record(esm, "APPA", payload);
    }
    auto addEnch = [&](const char *id, int type, int cost, int charge, const std::vector<EsmSpellEffect> &effects) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", id);
        Bytes endt;
        endt.I32(type);
        endt.I32(cost);
        endt.I32(charge);
        endt.I32(0);
        AddTes3Sub(payload, "ENDT", endt);
        for (const EsmSpellEffect &fx : effects) {
            Bytes enam;
            enam.U16(static_cast<uint16_t>(fx.effectIndex));
            enam.U8(static_cast<uint8_t>(fx.skill));
            enam.U8(static_cast<uint8_t>(fx.attribute));
            enam.I32(fx.range);
            enam.I32(fx.area);
            enam.I32(fx.duration);
            enam.I32(fx.magnitudeMin);
            enam.I32(fx.magnitudeMax);
            AddTes3Sub(payload, "ENAM", enam);
        }
        AddTes3Record(esm, "ENCH", payload);
    };
    addEnch("ParityConstEnch", 3, 1, 100,
            {MakeTestEffect(RpgEffect::FortifyAttribute, 0, 1, 10, -1, -1, RpgAttrStrength)});
    addEnch("ParityUseEnch", 2, 5, 20, {MakeTestEffect(RpgEffect::RestoreHealth, 0, 0, 25)});
    addEnch("ParityStrikeEnch", 1, 2, 20, {MakeTestEffect(RpgEffect::FireDamage, 0, 1, 7)});
    addEnch("ParityScrollEnch", 0, 50, 50, {MakeTestEffect(RpgEffect::RestoreHealth, 0, 0, 30)});
    auto addWeapon = [&](const char *id, const char *name, int16_t type, float speed, float reach, uint8_t minDamage,
                         uint8_t maxDamage, uint16_t enchantPoints, const char *enam) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", name);
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes wpdt;
        wpdt.F32(2.0f);
        wpdt.I32(10);
        wpdt.U16(static_cast<uint16_t>(type));
        wpdt.U16(100);
        wpdt.F32(speed);
        wpdt.F32(reach);
        wpdt.U16(enchantPoints);
        wpdt.U8(minDamage);
        wpdt.U8(maxDamage);
        wpdt.U8(minDamage);
        wpdt.U8(maxDamage);
        wpdt.U8(minDamage);
        wpdt.U8(maxDamage);
        wpdt.I32(0);
        AddTes3Sub(payload, "WPDT", wpdt);
        if (enam != nullptr && *enam != '\0')
            AddZStringSub(payload, "ENAM", enam);
        AddTes3Record(esm, "WEAP", payload);
    };
    addWeapon("ParityStrikeBlade", "Parity Strike Blade", 0, 1.5f, 1.0f, 5, 8, 100, "ParityStrikeEnch");
    addWeapon("ParityCraftBlade", "Parity Craft Blade", 0, 1.5f, 1.0f, 5, 8, 100, nullptr);
    addWeapon("ParityPlainBlade", "Parity Plain Blade", 0, 1.5f, 1.0f, 5, 8, 100, nullptr);
    addWeapon("bound_dagger", "Bound Dagger", 0, 1.5f, 1.0f, 5, 8, 0, nullptr);
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityConstCuirass");
        AddZStringSub(payload, "FNAM", "Parity Const Cuirass");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes aodt;
        aodt.I32(1);
        aodt.F32(30.0f);
        aodt.I32(100);
        aodt.I32(100);
        aodt.I32(100);
        aodt.I32(20);
        AddTes3Sub(payload, "AODT", aodt);
        AddZStringSub(payload, "ENAM", "ParityConstEnch");
        AddTes3Record(esm, "ARMO", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityCraftCloth");
        AddZStringSub(payload, "FNAM", "Parity Craft Cloth");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes ctdt;
        ctdt.I32(9); // amulet slot
        ctdt.F32(0.1f);
        ctdt.U16(20);
        ctdt.U16(0);
        AddTes3Sub(payload, "CTDT", ctdt);
        AddTes3Record(esm, "CLOT", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityUseAmulet");
        AddZStringSub(payload, "FNAM", "Parity Use Amulet");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes ctdt;
        ctdt.I32(9);
        ctdt.F32(0.1f);
        ctdt.U16(20);
        ctdt.U16(0);
        AddTes3Sub(payload, "CTDT", ctdt);
        AddZStringSub(payload, "ENAM", "ParityUseEnch");
        AddTes3Record(esm, "CLOT", payload);
    }
    auto addBook = [&](const char *id, const char *name, int type, int skill, const char *enam, const char *text) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", name);
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes bkdt;
        bkdt.F32(0.1f);
        bkdt.I32(25);
        bkdt.I32(type);
        bkdt.I32(skill);
        bkdt.I32(100);
        AddTes3Sub(payload, "BKDT", bkdt);
        if (enam != nullptr)
            AddZStringSub(payload, "ENAM", enam);
        if (text != nullptr)
            AddZStringSub(payload, "TEXT", text);
        AddTes3Record(esm, "BOOK", payload);
    };
    addBook("ParityScrollBook", "Parity Scroll Book", 1, -1, "ParityScrollEnch", "Scroll text");
    addBook("ParitySkillBook", "Parity Skill Book", 0, RpgSkillLongBlade, nullptr,
            "This skill book trains Long Blade.");
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityKey");
        AddZStringSub(payload, "FNAM", "Parity Key");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes mcdt;
        mcdt.F32(0.1f);
        mcdt.I32(5);
        mcdt.I32(0);
        AddTes3Sub(payload, "MCDT", mcdt);
        AddTes3Record(esm, "MISC", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParitySoulGem");
        AddZStringSub(payload, "FNAM", "Parity Soul Gem");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes mcdt;
        mcdt.F32(0.1f);
        mcdt.I32(100);
        mcdt.I32(0);
        AddTes3Sub(payload, "MCDT", mcdt);
        AddTes3Record(esm, "MISC", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityProbe");
        AddZStringSub(payload, "FNAM", "Parity Probe");
        Bytes pbdt;
        pbdt.F32(0.1f);
        pbdt.I32(5);
        pbdt.F32(20.0f);
        pbdt.I32(10);
        AddTes3Sub(payload, "PBDT", pbdt);
        AddTes3Record(esm, "PROB", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "ParityHammer");
        AddZStringSub(payload, "FNAM", "Parity Hammer");
        Bytes ridt;
        ridt.F32(1.0f);
        ridt.I32(10);
        ridt.I32(10);
        ridt.F32(25.0f);
        AddTes3Sub(payload, "RIDT", ridt);
        AddTes3Record(esm, "REPA", payload);
    }
    auto addDoor = [&](const char *id, const char *name) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", name);
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "DOOR", payload);
    };
    addDoor("ParityTrapDoor", "Parity Trap Door");
    addDoor("ParityTrapDoor2", "Parity Trap Door 2");
    addDoor("ParityExitDoor", "Parity Exit Door");
    auto addNpc = [&](const char *id, const char *name, const std::vector<std::string> &spells,
                      const std::vector<std::pair<std::string, Bytes>> &packages) {
        Bytes payload;
        AddZStringSub(payload, "NAME", id);
        AddZStringSub(payload, "FNAM", name);
        Bytes npdt;
        npdt.U16(5);
        npdt.Zeros(42);
        npdt.U8(50);
        npdt.U8(0);
        npdt.U8(0);
        npdt.U8(0);
        npdt.I32(0);
        AddTes3Sub(payload, "NPDT", npdt);
        for (const std::string &spell : spells)
            AddZStringSub(payload, "NPCS", spell);
        for (const auto &pkg : packages)
            AddTes3Sub(payload, pkg.first.c_str(), pkg.second);
        AddTes3Record(esm, "NPC_", payload);
    };
    addNpc("ParityNpc", "Parity NPC", {}, {});
    addNpc("ParityFollower", "Parity Follower", {}, {});
    addNpc("ParityCaster", "Parity Caster", {"ParityFireTrap"}, {});
    addNpc("ParityVampireCarrier", "Parity Vampire Carrier", {"vampire blood parity"}, {});
    {
        Bytes aiTravel;
        aiTravel.F32(100.0f);
        aiTravel.F32(100.0f);
        aiTravel.F32(0.0f);
        aiTravel.U8(0);
        aiTravel.Zeros(3);
        Bytes aiWander;
        aiWander.U16(200);
        aiWander.U16(4);
        aiWander.U8(8);
        for (int i = 0; i < 8; ++i)
            aiWander.U8(0);
        aiWander.U8(1);
        addNpc("ParityScheduler", "Parity Scheduler", {},
               {{"AI_T", aiTravel}, {"AI_W", aiWander}});
    }
    {
        std::vector<Bytes> refs;
        refs.push_back(MakeTes3Ref(1, "ParityFloor", 0, 0, 0));
        refs.push_back(MakeTes3Ref(2, "ParityNpc", 400, 0, 0));
        refs.push_back(MakeTes3Ref(3, "ParityScheduler", 700, 0, 0));
        refs.push_back(MakeTes3Ref(4, "ParityFollower", 250, 150, 0));
        refs.push_back(MakeTes3Ref(5, "ParityCaster", 5150, 5000, 0));
        refs.push_back(MakeTes3Ref(6, "ParityKey", 1000, 0, 0));
        refs.push_back(MakeTes3RefRot(7, "ParityFloor", 5000, 5000, 100, 0.0f, 1.5707963f, 0.0f));
        refs.push_back(MakeTes3Ref(9, "NavFloor", 0, 0, -5));
        {
            Bytes ref = MakeTes3Ref(8, "ParityTrapDoor", 100, 0, 0);
            AddZStringSub(ref, "TNAM", "ParityFireTrap");
            refs.push_back(std::move(ref));
        }
        {
            Bytes ref = MakeTes3Ref(10, "ParityTrapDoor2", 800, 0, 0);
            AddZStringSub(ref, "TNAM", "ParityFireTrap");
            refs.push_back(std::move(ref));
        }
        {
            Bytes ref = MakeTes3Ref(11, "ParityExitDoor", 600, 0, 0);
            Bytes dodt;
            for (int i = 0; i < 6; ++i)
                dodt.F32(0.0f);
            AddTes3Sub(ref, "DODT", dodt);
            AddZStringSub(ref, "DNAM", "ParityDest");
            refs.push_back(std::move(ref));
        }
        AddTes3CellRecord(esm, "ParityCell", 0x1, 0, 0, refs);
    }
    {
        std::vector<Bytes> refs;
        refs.push_back(MakeTes3Ref(1, "ParityFloor", 0, 0, 0));
        refs.push_back(MakeTes3Ref(2, "ParityShrine", 100, 100, 0));
        refs.push_back(MakeTes3Ref(4, "ParityFollower", 200, 0, 0));
        AddTes3CellRecord(esm, "ParityDest", 0x1, 0, 0, refs);
    }
    AddTes3CellRecord(esm, "ParityVillage", 0, 5, 5, {});
    AddTes3CellRecord(esm, "ParityVillage, Smith", 0, 5, 6, {});
    AddTes3CellRecord(esm, "ParityOther", 0, 6, 5, {});
    return esm;
}

void TestParityFixPack(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "m16_parity";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "navfloor.nif", BuildQuadNif4(10000.0f)));
    const Bytes esmBytes = BuildParityEsm();
    const std::filesystem::path esmPath = dataDir / "parity.esm";
    CHECK(WriteBytes(esmPath, esmBytes.b));

    auto initParity = [&](GameSession &session) {
        std::string error;
        const bool ok = session.Initialize(esmPath.u8string(), &error, "ParityCell");
        if (!ok)
            std::fprintf(stderr, "parity fixture init failed: %s\n", error.c_str());
        return ok && session.IsInitialized();
    };
    auto setupHero = [&](GameSession &session) {
        SetupRuntimeRpg(session);
        session.SetPlayerGold(5000);
    };
    auto snapshotByBase = [&](const GameSession &session, const std::string &base, NpcSnapshot &out) {
        for (const NpcSnapshot &snap : session.Npcs()) {
            if (LowerAscii(snap.baseEditorId) == LowerAscii(base)) {
                out = snap;
                return true;
            }
        }
        return false;
    };

    // 1-2-5-6-19: script cell query, vampirism, abilities, dialogue text tokens.
    {
        GameSession session;
        std::string error;
        CHECK(initParity(session));
        setupHero(session);
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( GetPCCell \"ParityCell\" == 1 )\n  Journal \"pccell_ok\" 1\nendif\n"
            "if ( GetPCCell \"WrongCell\" == 0 )\n  Journal \"pccell_no\" 1\nendif\n",
            &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("pccell_ok") == 1);
        CHECK(session.GetJournalStage("pccell_no") == 1);

        CHECK(!session.IsVampire());
        error.clear();
        CHECK(session.ExecuteScriptSource("set pcvampire to 3\n", &error));
        CHECK(error.empty());
        CHECK(session.IsVampire());
        CHECK(session.VampireStage() == 3);
        CHECK(session.ExecuteScriptSource("if ( pcvampire > 0 )\n  Journal \"vamp_global\" 1\nendif\n", &error));
        CHECK(session.GetJournalStage("vamp_global") == 1);
        NpcSnapshot npc;
        CHECK(snapshotByBase(session, "ParityNpc", npc));
        session.SetPlayerPosition(npc.position);
        error.clear();
        CHECK(session.FeedVampire(&error));
        CHECK(error.empty());
        CHECK(session.VampireStage() == 2);
        error.clear();
        CHECK(session.ExecuteScriptSource("set pcvampire to 0\n", &error));
        CHECK(error.empty());
        CHECK(!session.IsVampire());
        bool infected = false;
        for (int attempt = 0; attempt < 2000 && !infected; ++attempt)
            infected = session.TryInfectFromNpcBase("ParityVampireCarrier");
        CHECK(infected);
        CHECK(!session.IsVampire());
        session.AdvanceGameHours(73.0f);
        CHECK(session.IsVampire());

        GameSession abilitySession;
        CHECK(initParity(abilitySession));
        abilitySession.SetPlayerIdentity("ParityRace", "ParityClass", false, "", 0, "ParitySign");
        CHECK(RpgSystem::EffectiveAttribute(abilitySession.Character(), RpgAttrStrength) >= 50.0f);
        CHECK(abilitySession.Stats().maxHealth >= 60.0f);
        bool permanentAbility = false;
        for (const RpgActiveEffect &fx : abilitySession.ActiveEffects()) {
            if (fx.permanent && LowerAscii(fx.sourceSpell).rfind("ability:", 0) == 0)
                permanentAbility = true;
        }
        CHECK(permanentAbility);

        DialogueActor actor;
        actor.name = "Speaker";
        DialogueWorldState world;
        world.playerFactionRank = 2;
        world.playerFactionRankName = "Journeyman";
        world.playerNextRankName = "Expert";
        world.playerRace = "Breton";
        world.playerCrimeLevel = 40;
        const std::string formatted = DialogueSystem::FormatText(
            "%nextpcrank %pcnextrank %pcranks %pcraces %crimegolddiscount %crimegoldturnin %pcname", actor,
            world);
        CHECK(formatted.find('%') == std::string::npos);
        CHECK(formatted.find("Expert") != std::string::npos);
        CHECK(formatted.find("Journeyman") != std::string::npos);
        CHECK(formatted.find("Breton") != std::string::npos);
    }

    // 4: player spell effects are consumed and cast failure rolls exist.
    {
        GameSession session;
        std::string error;
        CHECK(initParity(session));
        setupHero(session);
        auto learn = [&](const std::string &id) {
            error.clear();
            return session.ExecuteScriptSource("AddSpell \"" + id + "\"\n", &error) && error.empty();
        };
        auto tryCast = [&](const std::string &id) {
            if (!session.SelectSpell(id))
                return false;
            session.Stats().magicka = 5000.0f;
            error.clear();
            return session.CastActiveSpell(&error);
        };
        CHECK(learn("ParityPoison"));
        session.Stats().health = 80.0f;
        CHECK(tryCast("ParityPoison"));
        const float poisonBefore = session.Stats().health;
        session.Update(2.5f);
        CHECK(session.Stats().health < poisonBefore - 5.0f);

        CHECK(learn("ParityFortifyHealth"));
        const float maxHealthBefore = session.Stats().maxHealth;
        CHECK(tryCast("ParityFortifyHealth"));
        CHECK(session.Stats().maxHealth > maxHealthBefore + 10.0f);
        session.Update(5.5f);
        CHECK_NEAR(session.Stats().maxHealth, maxHealthBefore, 1.0f);

        CHECK(learn("ParityAbsorb"));
        NpcSnapshot target;
        CHECK(snapshotByBase(session, "ParityNpc", target));
        session.SetPlayerPosition({target.position.x - 1.0f, target.position.y, target.position.z});
        AimPlayerAt(session, target.position);
        session.Stats().health = 40.0f;
        CHECK(tryCast("ParityAbsorb"));
        CHECK(session.Stats().health > 45.0f);
        NpcSnapshot afterAbsorb;
        CHECK(snapshotByBase(session, "ParityNpc", afterAbsorb));
        CHECK(afterAbsorb.health < target.health - 5.0f);

        CHECK(learn("ParityFeather"));
        CHECK(session.AddItem("ParitySoulGem", 1, "MISC"));
        CHECK(tryCast("ParityFeather"));
        CHECK(session.EffectiveWeight() < session.CurrentWeight() - 0.05f);
        session.Update(10.5f);
        CHECK_NEAR(session.EffectiveWeight(), session.CurrentWeight(), 0.05f);

        CHECK(learn("ParityDetectKey"));
        session.SetPlayerPosition({9.5f, 0.0f, 0.0f});
        CHECK(tryCast("ParityDetectKey"));
        bool detectedKey = false;
        for (const std::string &name : session.DetectedTargets()) {
            if (ContainsCI(name, "key"))
                detectedKey = true;
        }
        CHECK(detectedKey);
        session.Update(10.5f);

        CHECK(learn("ParityBound"));
        CHECK(tryCast("ParityBound"));
        CHECK(session.ItemCount("bound_dagger") == 1);
        session.Update(6.0f);
        CHECK(session.ItemCount("bound_dagger") == 0);

        CHECK(learn("ParitySilence"));
        CHECK(tryCast("ParitySilence"));
        CHECK(learn("ParitySelfHeal"));
        CHECK(session.SelectSpell("ParitySelfHeal"));
        session.Stats().magicka = 5000.0f;
        error.clear();
        CHECK(!session.CastActiveSpell(&error));
        CHECK(error.find("silenced") != std::string::npos);
        session.Update(5.5f);
        CHECK(tryCast("ParitySelfHeal"));

        CHECK(learn("ParityHugeFire"));
        CHECK(session.SelectSpell("ParityHugeFire"));
        session.Stats().magicka = 5000.0f;
        error.clear();
        CHECK(!session.CastActiveSpell(&error));
        CHECK(error.find("failed") != std::string::npos);
        CHECK(session.Stats().magicka < 4999.0f);
    }
    {
        GameSession session;
        std::string error;
        CHECK(initParity(session));
        setupHero(session);
        auto learnCast = [&](const std::string &id) {
            error.clear();
            if (!session.ExecuteScriptSource("AddSpell \"" + id + "\"\n", &error) || !error.empty())
                return false;
            if (!session.SelectSpell(id))
                return false;
            session.Stats().magicka = 5000.0f;
            return session.CastActiveSpell(&error);
        };
        CHECK(learnCast("ParitySwift"));
        CHECK(session.SwimSpeedMultiplier() > 1.5f);
        CHECK(learnCast("ParityJump"));
        CHECK(session.JumpMultiplier() > 1.5f);
        session.Update(6.0f);
        CHECK_NEAR(session.SwimSpeedMultiplier(), 1.0f, 1.0e-4f);
        CHECK_NEAR(session.JumpMultiplier(), 1.0f, 1.0e-4f);
        CHECK(learnCast("ParityStunted"));
        session.Stats().magicka = 10.0f;
        session.Update(1.0f);
        CHECK_NEAR(session.Stats().magicka, 10.0f, 0.5f);
        session.Update(5.0f);
        session.Stats().magicka = 10.0f;
        session.Update(1.0f);
        CHECK(session.Stats().magicka > 10.5f);
    }
    // Mark / Recall / Divine Intervention teleport.
    {
        GameSession session;
        std::string error;
        CHECK(initParity(session));
        setupHero(session);
        auto learnCast = [&](const std::string &id) {
            error.clear();
            if (!session.ExecuteScriptSource("AddSpell \"" + id + "\"\n", &error) || !error.empty())
                return false;
            if (!session.SelectSpell(id))
                return false;
            session.Stats().magicka = 5000.0f;
            return session.CastActiveSpell(&error);
        };
        session.SetPlayerPosition({0.5f, 0.0f, 0.0f});
        CHECK(learnCast("ParityMark"));
        CHECK(session.HasMarkedLocation());
        error.clear();
        CHECK(session.TeleportThroughDoor("ParityExitDoor#11", &error));
        CHECK(error.empty());
        CHECK(session.CellEditorId() == "ParityDest");
        CHECK(learnCast("ParityRecall"));
        session.Update(0.05f);
        CHECK(session.CellEditorId() == "ParityCell");
        CHECK_NEAR(session.PlayerPosition().x, 0.5f, 0.25f);
        CHECK(learnCast("ParityDivine"));
        session.Update(0.05f);
        CHECK(session.CellEditorId() == "ParityDest");
    }

    // 3-7-8-13-14-18: enchanted items, books/scrolls, repair, alchemy selection, crafting.
    {
        GameSession session;
        std::string error;
        CHECK(initParity(session));
        setupHero(session);
        const float baseStrength = RpgSystem::EffectiveAttribute(session.Character(), RpgAttrStrength);
        CHECK(session.AddItem("ParityConstCuirass", 1, "ARMO")); // auto-equips into the empty cuirass slot
        CHECK(RpgSystem::EffectiveAttribute(session.Character(), RpgAttrStrength) >= baseStrength + 9.0f);
        CHECK(session.Unequip("cuirass"));
        CHECK_NEAR(RpgSystem::EffectiveAttribute(session.Character(), RpgAttrStrength), baseStrength, 0.01f);
        CHECK(session.Equip("ParityConstCuirass"));
        CHECK(RpgSystem::EffectiveAttribute(session.Character(), RpgAttrStrength) >= baseStrength + 9.0f);
        CHECK(session.Unequip("cuirass"));

        CHECK(session.AddItem("ParityUseAmulet", 1, "CLOT"));
        CHECK(session.ItemEnchantmentId("ParityUseAmulet") == "ParityUseEnch");
        CHECK(session.ItemEnchantmentType("ParityUseAmulet") == 2);
        const int chargeBefore = session.EnchantedItemCharge("ParityUseAmulet");
        CHECK(chargeBefore > 0);
        session.Stats().health = 50.0f;
        error.clear();
        CHECK(session.UseItem("ParityUseAmulet", &error));
        CHECK(error.empty());
        CHECK(session.Stats().health >= 74.0f);
        CHECK(session.EnchantedItemCharge("ParityUseAmulet") < chargeBefore);
        CHECK(session.ItemCount("ParityUseAmulet") == 1);

        CHECK(session.AddItem("ParityScrollBook", 1, "BOOK"));
        CHECK(session.ItemEnchantmentType("ParityScrollBook") == 0);
        session.Stats().health = 50.0f;
        error.clear();
        CHECK(session.UseItem("ParityScrollBook", &error));
        CHECK(error.empty());
        CHECK(session.Stats().health >= 79.0f);
        CHECK(session.ItemCount("ParityScrollBook") == 0);

        session.Character().skills[RpgSkillLongBlade] = 60.0f;
        CHECK(session.AddItem("ParitySkillBook", 1, "BOOK"));
        error.clear();
        CHECK(session.ReadBook("ParitySkillBook", &error));
        CHECK(session.LastBookText().find("skill book") != std::string::npos);
        CHECK(session.IsBookRead("ParitySkillBook"));
        CHECK(session.Character().skills[RpgSkillLongBlade] >= 61.0f);
        CHECK(session.ReadBook("ParitySkillBook", &error));
        CHECK_NEAR(session.Character().skills[RpgSkillLongBlade], 61.0f, 0.01f);

        CHECK(session.AddItem("ParityStrikeBlade", 1, "WEAP"));
        CHECK(session.Equip("ParityStrikeBlade"));
        CHECK(session.ItemEnchantmentType("ParityStrikeBlade") == 1);
        NpcSnapshot target;
        CHECK(snapshotByBase(session, "ParityNpc", target));
        session.SetPlayerPosition({target.position.x - 0.8f, target.position.y, target.position.z});
        AimPlayerAt(session, target.position);
        const int strikeChargeBefore = session.EnchantedItemCharge("ParityStrikeBlade");
        CHECK(session.MeleeAttack());
        CHECK(session.EnchantedItemCharge("ParityStrikeBlade") < strikeChargeBefore);
        NpcSnapshot hitTarget;
        CHECK(snapshotByBase(session, "ParityNpc", hitTarget));
        CHECK(hitTarget.health < target.health - 7.0f);

        CHECK(session.AddItem("ParitySoulGem", 2, "MISC"));
        CHECK(session.FillSoulGemWithSoul("ParitySoulGem", 100, &error));
        CHECK(session.AddItem("ParityCraftBlade", 1, "WEAP"));
        const int goldBeforeCraft = session.PlayerGold();
        error.clear();
        CHECK(session.EnchantItem("ParityCraftBlade", RpgEffect::FireDamage, &error, 1, 1, "ParitySoulGem", 1));
        CHECK(error.empty());
        CHECK(session.PlayerGold() < goldBeforeCraft);
        CHECK(session.ItemEnchantmentType("ParityCraftBlade") == 1);
        CHECK(session.FillSoulGemWithSoul("ParitySoulGem", 100, &error));
        CHECK(session.AddItem("ParityCraftCloth", 1, "CLOT"));
        const float maxHealthBeforeCloth = session.Stats().maxHealth;
        error.clear();
        CHECK(session.EnchantItem("ParityCraftCloth", RpgEffect::FortifyHealth, &error, 5, 1, "", 3));
        CHECK(error.empty());
        CHECK(session.ItemEnchantmentType("ParityCraftCloth") == 3);
        CHECK(session.Equip("ParityCraftCloth"));
        CHECK(session.Stats().maxHealth > maxHealthBeforeCloth + 3.0f);
        CHECK(session.Unequip("amulet"));

        CHECK(session.AddItem("ParityPlainBlade", 1, "WEAP"));
        CHECK(session.Equip("ParityPlainBlade"));
        NpcSnapshot repairTarget;
        CHECK(snapshotByBase(session, "ParityNpc", repairTarget));
        session.SetPlayerPosition({repairTarget.position.x - 0.8f, repairTarget.position.y, repairTarget.position.z});
        AimPlayerAt(session, repairTarget.position);
        session.Update(1.0f);
        CHECK(session.MeleeAttack());
        CHECK(session.ItemCondition("ParityPlainBlade") < session.ItemMaxCondition("ParityPlainBlade"));
        error.clear();
        CHECK(!session.RepairItem("ParityPlainBlade", &error));
        CHECK(error.find("repair") != std::string::npos);
        CHECK(session.AddItem("ParityHammer", 1, "REPA"));
        error.clear();
        CHECK(session.RepairItem("ParityPlainBlade", &error));
        CHECK(error.empty());
        CHECK(session.ItemCondition("ParityPlainBlade") == session.ItemMaxCondition("ParityPlainBlade"));

        CHECK(session.AddItem("ParityIngA", 1, "INGR"));
        CHECK(session.AddItem("ParityIngB", 1, "INGR"));
        CHECK(session.AddItem("ParityIngC", 1, "INGR"));
        CHECK(session.AddItem("ParityMortar", 1, "APPA"));
        error.clear();
        CHECK(!session.BrewPotionFromIngredients({"ParityIngA"}, &error));
        CHECK(error.find("2 to 4") != std::string::npos);
        session.Stats().magicka = 10.0f;
        error.clear();
        CHECK(session.BrewPotionFromIngredients({"ParityIngA", "ParityIngC"}, &error));
        CHECK(error.empty());
        std::string brewedId;
        for (const auto &item : session.Items("ALCH")) {
            if (item.first.rfind("__brewed_potion_", 0) == 0 && item.second > 0)
                brewedId = item.first;
        }
        CHECK(!brewedId.empty());
        const float magickaBeforePotion = session.Stats().magicka;
        if (!brewedId.empty()) {
            error.clear();
            CHECK(session.UsePotion(brewedId, &error));
            session.Update(2.0f);
            CHECK(session.Stats().magicka > magickaBeforePotion);
        }
        CHECK(session.ItemCount("ParityIngA") == 0);
        CHECK(session.ItemCount("ParityIngC") == 0);
        CHECK(session.ItemCount("ParityIngB") == 1);

        // Save/load parity state: read books, enchanted types, conditions, mark and visited map cells.
        const std::filesystem::path savePath = tempDir / "m16_parity_save.json";
        error.clear();
        CHECK(session.ExecuteScriptSource("ShowMap \"ParityVillage\"\n", &error));
        CHECK(error.empty());
        session.SetGameHour(12.0f);
        session.Update(0.05f);
        error.clear();
        CHECK(session.Save(savePath.u8string(), &error));
        CHECK(error.empty());
        GameSession loader;
        CHECK(initParity(loader));
        error.clear();
        CHECK(loader.Load(savePath.u8string(), &error));
        CHECK(error.empty());
        CHECK(loader.IsBookRead("ParitySkillBook"));
        CHECK(loader.ItemEnchantmentType("ParityUseAmulet") == 2);
        CHECK(loader.ItemCondition("ParityPlainBlade") == loader.ItemMaxCondition("ParityPlainBlade"));
        CHECK(loader.VisitedLocations().size() == 2);
        CHECK(loader.VisitedLocations().count({5, 5}) == 1);
    }

    // 7-9-10-11-12-16-17-20: traps, AI schedules, followers, NPC LOS, level up, rest, hazards.
    {
        GameSession session;
        std::string error;
        CHECK(initParity(session));
        setupHero(session);
        session.SetPlayerPosition({0.4f, 0.0f, 0.0f});
        session.SetPlayerAim(1.5707963f, -0.7f);
        session.Stats().health = 100.0f;
        CHECK(session.Interact());
        CHECK(session.Stats().health <= 75.5f);
        const float healthAfterTrap = session.Stats().health;
        session.Interact();
        CHECK(session.Stats().health >= healthAfterTrap - 0.1f);

        CHECK(session.AddItem("ParityProbe", 6, "PROB"));
        bool disarmed = false;
        for (int attempt = 0; attempt < 6 && !disarmed; ++attempt) {
            error.clear();
            disarmed = session.DisarmTrap("ParityTrapDoor2#10", &error);
        }
        CHECK(disarmed);
        session.SetPlayerPosition({7.4f, 0.0f, 0.0f});
        session.SetPlayerAim(1.5707963f, -0.7f);
        session.Stats().health = 100.0f;
        session.Interact();
        CHECK(session.Stats().health >= 99.9f);

        NpcSnapshot scheduler;
        CHECK(snapshotByBase(session, "ParityScheduler", scheduler));
        CHECK(scheduler.aiPackage == "Wander");
        session.SetGameHour(21.0f);
        session.Update(0.05f);
        CHECK(snapshotByBase(session, "ParityScheduler", scheduler));
        CHECK(scheduler.aiPackage == "Travel");
        session.SetGameHour(9.0f);
        session.Update(0.05f);
        CHECK(snapshotByBase(session, "ParityScheduler", scheduler));
        CHECK(scheduler.aiPackage == "Wander");

        NpcSnapshot follower;
        CHECK(snapshotByBase(session, "ParityFollower", follower));
        session.SetPlayerPosition(follower.position);
        error.clear();
        CHECK(session.ExecuteScriptSource("\"ParityFollower\"->AIFollow \"player\"\n", &error));
        CHECK(error.empty());
        error.clear();
        CHECK(session.TeleportThroughDoor("ParityExitDoor#11", &error));
        CHECK(error.empty());
        CHECK(session.CellEditorId() == "ParityDest");
        bool followerArrived = false;
        for (const NpcSnapshot &snap : session.Npcs()) {
            if (snap.baseEditorId == "ParityFollower" && snap.alive)
                followerArrived = true;
        }
        CHECK(followerArrived);

        // Return to ParityCell for level-up/rest/NPC LOS tests.
        error.clear();
        CHECK(session.ExecuteScriptSource("Player->PositionCell 0 0 0 0 \"ParityCell\"\n", &error));
        CHECK(error.empty());
        session.Update(0.05f);
        CHECK(session.CellEditorId() == "ParityCell");
        NpcSnapshot caster;
        CHECK(snapshotByBase(session, "ParityCaster", caster));
        session.Stats().health = 100.0f;
        error.clear();
        CHECK(session.ExecuteScriptSource("\"" + caster.refEditorId + "\"->StartCombat\n", &error));
        CHECK(error.empty());
        session.SetPlayerPosition({48.5f, 0.0f, -50.0f});
        session.Stats().health = 100.0f;
        for (int step = 0; step < 25; ++step)
            session.Update(0.2f);
        CHECK(session.Stats().health >= 99.5f);
        session.SetPlayerPosition({52.0f, 0.0f, -50.0f});
        session.Stats().health = 100.0f;
        for (int step = 0; step < 40 && session.Stats().health >= 100.0f; ++step)
            session.Update(0.2f);
        CHECK(session.Stats().health < 100.0f);

        // Level-up selection: only the three chosen attributes gain their multipliers.
        session.Character().skillTiers[RpgSkillLongBlade] = 2;
        session.Character().skills[RpgSkillLongBlade] = 50.0f;
        session.Character().skillProgress[RpgSkillLongBlade] = 0.0f;
        session.Character().levelProgress = 0;
        for (int i = 0; i < 10; ++i)
            session.AddSkillUse(RpgSkillLongBlade, 1.0f);
        CHECK(session.LevelUpReady());
        session.Character().attributeProgress = {8, 4, 0, 2, 0, 0, 0, 0};
        const std::array<float, 8> attrsBefore = session.Character().attributes;
        const int levelBefore = session.Stats().level;
        error.clear();
        CHECK(!session.ConfirmLevelUp({RpgAttrStrength, RpgAttrAgility}, &error));
        CHECK(!error.empty());
        error.clear();
        CHECK(session.ConfirmLevelUp({RpgAttrStrength, RpgAttrIntelligence, RpgAttrAgility}, &error));
        CHECK(error.empty());
        CHECK(session.Stats().level == levelBefore + 1);
        CHECK(session.Character().level == levelBefore + 1);
        CHECK(!session.LevelUpReady());
        CHECK(session.Character().attributes[0] >= attrsBefore[0] + 4.99f);
        CHECK(session.Character().attributes[1] >= attrsBefore[1] + 2.99f);
        CHECK(session.Character().attributes[3] >= attrsBefore[3] + 1.99f);
        CHECK_NEAR(session.Character().attributes[5], attrsBefore[5], 0.01f);

        // Rest requires EnableRest and a bed in town; interior sleep restores vitals.
        session.SetPlayerPosition({0.5f, 0.0f, 0.0f});
        session.Stats().health = 50.0f;
        error.clear();
        CHECK(!session.Rest(&error));
        CHECK(error.find("cannot rest") != std::string::npos);
        error.clear();
        CHECK(session.ExecuteScriptSource("EnableRest\n", &error));
        CHECK(error.empty());
        error.clear();
        CHECK(session.Rest(&error));
        CHECK(error.empty());

        // Fall damage: dropped from height onto the cell floor.
        session.SetPlayerPosition({0.5f, 6.0f, 0.0f});
        session.Stats().health = 100.0f;
        CharacterInput idleInput;
        for (int i = 0; i < 300; ++i) {
            session.World().physics.SetCharacterInput(session.World().player, idleInput);
            session.World().physics.StepFixed();
            session.Update(1.0f / 60.0f);
        }
        CHECK(session.Stats().health < 99.0f);
        // Rest still cleans up pending effect timers.
        session.Update(0.05f);
    }

    // Enable*Menu commands allow access to menus; they do not open them or set MenuMode.
    {
        GameSession session;
        CHECK(initParity(session));
        std::string error;
        CHECK(GameSession::IsScriptCommandSupported("EnableInventoryMenu"));
        CHECK(GameSession::IsScriptCommandSupported("EnableMapMenu"));
        CHECK(GameSession::IsScriptCommandSupported("EnableMagicMenu"));
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "EnableInventoryMenu\n"
            "EnableMapMenu\n"
            "EnableMagicMenu\n"
            "if ( MenuMode == 1 )\n  Journal \"menu_mode_enabled_only\" 1\nendif\n",
            &error));
        CHECK(error.empty());
        CHECK(session.InventoryMenuEnabled());
        CHECK(session.MapMenuEnabled());
        CHECK(session.MagicMenuEnabled());
        CHECK(session.GetJournalStage("menu_mode_enabled_only") == 0);
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( MenuMode == 0 )\n  Journal \"menu_mode_closed\" 1\nendif\n", &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("menu_mode_closed") == 1);
        // A genuinely open UI menu still reports MenuMode == 1.
        session.SetUiMenuOpen(true);
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( MenuMode == 1 )\n  Journal \"menu_mode_ui_open\" 1\nendif\n", &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("menu_mode_ui_open") == 1);
        session.SetUiMenuOpen(false);
        error.clear();
        CHECK(session.ExecuteScriptSource("EnableClassMenu\n", &error));
        CHECK(error.empty());
        CHECK(session.ActiveChargenMenu() == ChargenMenu::Class);
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( MenuMode == 1 )\n  Journal \"menu_mode_chargen\" 1\nendif\n", &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("menu_mode_chargen") == 1);
        session.ConfirmChargenMenu();
        CHECK(session.ActiveChargenMenu() == ChargenMenu::None);
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( MenuMode == 0 )\n  Journal \"menu_mode_chargen_closed\" 1\nendif\n", &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("menu_mode_chargen_closed") == 1);

        // ShowMap marks prefix-matched exterior cells as visited; interiors are not map markers.
        CHECK(GameSession::IsScriptCommandSupported("ShowMap"));
        error.clear();
        CHECK(session.ExecuteScriptSource("ShowMap \"ParityVillage\"\n", &error));
        CHECK(error.empty());
        const auto &visited = session.VisitedLocations();
        CHECK(visited.size() == 2);
        CHECK(visited.count({5, 5}) == 1 && visited.at({5, 5}) == "ParityVillage");
        CHECK(visited.count({5, 6}) == 1 && visited.at({5, 6}) == "ParityVillage, Smith");
        CHECK(visited.count({6, 5}) == 0);
        error.clear();
        CHECK(session.ExecuteScriptSource("ShowMap \"parityvillage, s\"\nShowMap \"\"\n", &error));
        CHECK(error.empty());
        CHECK(session.VisitedLocations().size() == 2);
        error.clear();
        CHECK(session.ExecuteScriptSource("ShowMap \"Parity\"\n", &error));
        CHECK(error.empty());
        CHECK(session.VisitedLocations().size() == 3);
        CHECK(session.VisitedLocations().count({6, 5}) == 1);
        CHECK(session.VisitedLocations().count({0, 0}) == 0);
    }
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path tempDir = tempDirM16();
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PhysicsWorld::InitializeJolt();
    TestSyntheticScriptAndRegion(tempDir);
    TestRuntimeGameplayFixture(tempDir / "m16_synth" / "m16_runtime.esm",
                               tempDir / "m16_synth" / "m16_runtime_nav.esm");
    TestParityFixPack(tempDir);
    TestRealMorrowindEndToEnd();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
