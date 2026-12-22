// Standalone M14 test (no QtTest): TES3 RACE/CLAS/SKIL/FACT/SPEL/ENCH/MGEF/WEAP/ARMO/ALCH
// parsing and truncation rejection, RPG derived stats, skill progression/level-up, combat math,
// spell/potion/active-effect runtime, save/load round-trip, legacy fallback, and conditional
// licensed Morrowind data smoke coverage.
#include "game/GameSession.hpp"
#include "game/RpgSystem.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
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

// ---- Synthetic TES3 RPG fixture ----------------------------------------------

const std::array<int, kRpgSkillCount> kSkillAttr = {
    RpgAttrAgility,   RpgAttrStrength, RpgAttrEndurance, RpgAttrEndurance, RpgAttrStrength, RpgAttrStrength,
    RpgAttrStrength,  RpgAttrEndurance, RpgAttrSpeed,    RpgAttrIntelligence, RpgAttrWillpower, RpgAttrWillpower,
    RpgAttrPersonality, RpgAttrIntelligence, RpgAttrWillpower, RpgAttrWillpower, RpgAttrIntelligence, RpgAttrSpeed,
    RpgAttrIntelligence, RpgAttrAgility, RpgAttrStrength, RpgAttrAgility, RpgAttrSpeed, RpgAttrAgility,
    RpgAttrPersonality, RpgAttrPersonality, RpgAttrSpeed,
};
const std::array<int, kRpgSkillCount> kSkillSpec = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
};

void AddMgef(Bytes &esm, int index, int school, float baseCost, int flags)
{
    Bytes payload;
    Bytes indx;
    indx.I32(index);
    AddTes3Sub(payload, "INDX", indx);
    Bytes medt;
    medt.I32(school);
    medt.F32(baseCost);
    medt.I32(flags);
    medt.I32(128);
    medt.I32(64);
    medt.I32(32);
    medt.F32(0.0f);
    medt.F32(1.0f);
    medt.F32(0.0f);
    AddTes3Sub(payload, "MEDT", medt);
    AddTes3Record(esm, "MGEF", payload);
}

void AddEnam(Bytes &record, int effectIndex, int skill, int attribute, int range, int area, int duration, int magMin,
             int magMax)
{
    Bytes enam;
    enam.U16(static_cast<uint16_t>(static_cast<int16_t>(effectIndex)));
    enam.U8(static_cast<uint8_t>(static_cast<int8_t>(skill)));
    enam.U8(static_cast<uint8_t>(static_cast<int8_t>(attribute)));
    enam.I32(range);
    enam.I32(area);
    enam.I32(duration);
    enam.I32(magMin);
    enam.I32(magMax);
    AddTes3Sub(record, "ENAM", enam);
}

void AddSpell(Bytes &esm, const std::string &id, const std::string &name, int type, int cost, int flags,
              const std::vector<std::array<int, 8>> &effects)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", id);
    AddZStringSub(payload, "FNAM", name);
    Bytes spdt;
    spdt.I32(type);
    spdt.I32(cost);
    spdt.I32(flags);
    AddTes3Sub(payload, "SPDT", spdt);
    for (const auto &e : effects)
        AddEnam(payload, e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7]);
    AddTes3Record(esm, "SPEL", payload);
}

Bytes BuildRpgEsm()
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

    for (int i = 0; i < kRpgSkillCount; ++i) {
        Bytes payload;
        Bytes indx;
        indx.I32(i);
        AddTes3Sub(payload, "INDX", indx);
        Bytes skdt;
        skdt.I32(kSkillAttr[static_cast<size_t>(i)]);
        skdt.I32(kSkillSpec[static_cast<size_t>(i)]);
        skdt.F32(1.25f);
        skdt.F32(1.0f);
        skdt.F32(1.0f);
        skdt.F32(1.0f);
        AddTes3Sub(payload, "SKDT", skdt);
        AddTes3Record(esm, "SKIL", payload);
    }

    AddMgef(esm, 0, 5, 3.0f, 1536);
    AddMgef(esm, 2, 0, 3.0f, 1536);
    AddMgef(esm, 3, 0, 2.0f, 1536);
    AddMgef(esm, 14, 2, 5.0f, 1536);
    AddMgef(esm, 15, 2, 7.0f, 1536);
    AddMgef(esm, 16, 2, 5.0f, 1536);
    AddMgef(esm, 17, 2, 1.0f, 1536);
    AddMgef(esm, 75, 5, 5.0f, 1536);
    AddMgef(esm, 76, 5, 5.0f, 0);
    AddMgef(esm, 77, 5, 1.0f, 1536);
    AddMgef(esm, 79, 5, 1.0f, 1536);
    AddMgef(esm, 82, 5, 1.0f, 1536);
    AddMgef(esm, 83, 5, 1.0f, 1536);
    AddMgef(esm, 84, 5, 4.0f, 0);

    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestRace");
        AddZStringSub(payload, "FNAM", "Test Race");
        Bytes radt;
        for (int i = 0; i < 7; ++i) {
            radt.I32(i == 0 ? RpgSkillLongBlade : (i == 1 ? RpgSkillDestruction : -1));
            radt.I32(i == 0 ? 10 : (i == 1 ? 5 : 0));
        }
        const int attrs[16] = {
            50, 45, // Strength male/female
            60, 65, // Intelligence
            35, 35, // Willpower
            30, 40, // Agility
            40, 40, // Speed
            40, 35, // Endurance
            25, 35, // Personality
            25, 25, // Luck
        };
        for (int v : attrs)
            radt.I32(v);
        radt.F32(1.0f);
        radt.F32(0.95f);
        radt.F32(1.0f);
        radt.F32(0.9f);
        radt.I32(1);
        AddTes3Sub(payload, "RADT", radt);
        AddTes3Record(esm, "RACE", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "BeastRace");
        AddZStringSub(payload, "FNAM", "Beast Race");
        Bytes radt;
        for (int i = 0; i < 7; ++i) {
            radt.I32(-1);
            radt.I32(0);
        }
        for (int i = 0; i < 16; ++i)
            radt.I32(40);
        radt.F32(1.1f);
        radt.F32(1.0f);
        radt.F32(1.2f);
        radt.F32(1.05f);
        radt.I32(3);
        AddTes3Sub(payload, "RADT", radt);
        AddTes3Record(esm, "RACE", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestClass");
        AddZStringSub(payload, "FNAM", "Test Class");
        Bytes cldt;
        cldt.I32(RpgAttrStrength);
        cldt.I32(RpgAttrEndurance);
        cldt.I32(0);
        const int pairs[5][2] = {
            {RpgSkillBlock, RpgSkillLongBlade},
            {RpgSkillRestoration, RpgSkillDestruction},
            {RpgSkillHeavyArmor, RpgSkillBluntWeapon},
            {RpgSkillLightArmor, RpgSkillAcrobatics},
            {RpgSkillShortBlade, RpgSkillMarksman},
        };
        for (int i = 0; i < 5; ++i) {
            cldt.I32(pairs[i][0]);
            cldt.I32(pairs[i][1]);
        }
        cldt.I32(1);
        cldt.I32(0);
        AddTes3Sub(payload, "CLDT", cldt);
        AddTes3Record(esm, "CLAS", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestFaction");
        AddZStringSub(payload, "FNAM", "Test Faction");
        for (int r = 0; r < 10; ++r)
            AddZStringSub(payload, "RNAM", "Rank " + std::to_string(r));
        Bytes fadt;
        fadt.I32(RpgAttrStrength);
        fadt.I32(RpgAttrIntelligence);
        for (int r = 0; r < 10; ++r) {
            fadt.I32(r);
            fadt.I32(r + 1);
            fadt.I32(r + 2);
            fadt.I32(r + 3);
            fadt.I32(r * 10);
        }
        const int skills[7] = {RpgSkillLongBlade, RpgSkillDestruction, RpgSkillBlock, -1, -1, -1, -1};
        for (int s : skills)
            fadt.I32(s);
        fadt.I32(0);
        AddTes3Sub(payload, "FADT", fadt);
        AddTes3Record(esm, "FACT", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestSword");
        AddZStringSub(payload, "FNAM", "Test Sword");
        AddZStringSub(payload, "MODL", "meshes\\test\\sword.nif");
        Bytes wpdt;
        wpdt.F32(8.0f);
        wpdt.I32(120);
        wpdt.U16(1);
        wpdt.U16(600);
        wpdt.F32(1.5f);
        wpdt.F32(1.0f);
        wpdt.U16(10);
        wpdt.U8(5);
        wpdt.U8(20);
        wpdt.U8(4);
        wpdt.U8(18);
        wpdt.U8(2);
        wpdt.U8(10);
        wpdt.I32(1);
        AddTes3Sub(payload, "WPDT", wpdt);
        AddTes3Record(esm, "WEAP", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestCuirass");
        AddZStringSub(payload, "FNAM", "Test Cuirass");
        AddZStringSub(payload, "MODL", "meshes\\test\\cuirass.nif");
        Bytes aodt;
        aodt.I32(1);
        aodt.F32(25.0f);
        aodt.I32(200);
        aodt.I32(400);
        aodt.I32(0);
        aodt.I32(50);
        AddTes3Sub(payload, "AODT", aodt);
        AddTes3Record(esm, "ARMO", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestShield");
        AddZStringSub(payload, "FNAM", "Test Shield");
        AddZStringSub(payload, "MODL", "meshes\\test\\shield.nif");
        Bytes aodt;
        aodt.I32(8);
        aodt.F32(8.0f);
        aodt.I32(50);
        aodt.I32(200);
        aodt.I32(0);
        aodt.I32(15);
        AddTes3Sub(payload, "AODT", aodt);
        AddTes3Record(esm, "ARMO", payload);
    }

    AddSpell(esm, "heal_self", "Heal Self", 0, 15, 1, {{75, -1, -1, 0, 0, 0, 10, 20}});
    AddSpell(esm, "fire_bolt", "Fire Bolt", 0, 10, 0, {{14, -1, -1, 2, 0, 0, 15, 25}});
    AddSpell(esm, "shock_bolt", "Shock Bolt", 0, 6, 0, {{15, -1, -1, 2, 0, 0, 12, 12}});
    AddSpell(esm, "frost_bolt", "Frost Bolt", 0, 4, 0, {{16, -1, -1, 2, 0, 0, 8, 8}});
    AddSpell(esm, "restore_mag_self", "Restore Magicka", 0, 3, 0, {{76, -1, -1, 0, 0, 0, 20, 20}});
    AddSpell(esm, "restore_fatigue_self", "Restore Fatigue", 0, 1, 0, {{77, -1, -1, 0, 0, 0, 30, 30}});
    AddSpell(esm, "shield_spell", "Shield Spell", 0, 8, 0, {{3, -1, -1, 0, 0, 30, 15, 15}});
    AddSpell(esm, "fortify_str", "Fortify Strength", 0, 5, 0, {{79, -1, RpgAttrStrength, 0, 0, 10, 10, 10}});
    AddSpell(esm, "drain_agility", "Drain Agility", 0, 5, 0, {{17, -1, RpgAttrAgility, 2, 0, 5, 10, 10}});
    AddSpell(esm, "water_magic", "Water Magic", 0, 5, 0,
             {{2, -1, -1, 0, 0, 20, 1, 1}, {0, -1, -1, 0, 0, 20, 1, 1}});
    AddSpell(esm, "heal_over_time", "Healing Touch", 0, 4, 0, {{75, -1, -1, 0, 0, 5, 4, 4}});
    AddSpell(esm, "test_power", "Test Power", 5, 0, 0, {{75, -1, -1, 0, 0, 0, 5, 5}});

    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestEnchant");
        Bytes endt;
        endt.I32(2);
        endt.I32(20);
        endt.I32(100);
        endt.I32(1);
        AddTes3Sub(payload, "ENDT", endt);
        AddEnam(payload, 75, -1, -1, 0, 0, 0, 5, 15);
        AddTes3Record(esm, "ENCH", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestPotion");
        AddZStringSub(payload, "FNAM", "Healing Draught");
        AddEnam(payload, 75, -1, -1, 0, 0, 0, 25, 25);
        AddEnam(payload, 77, -1, -1, 0, 0, 0, 30, 30);
        AddTes3Record(esm, "ALCH", payload);
    }

    // Greeting filtered by player gender (SCVR numeric function 38 = PcGender).
    {
        Bytes dpayload;
        AddZStringSub(dpayload, "NAME", "Greeting");
        Bytes data;
        data.U8(2);
        AddTes3Sub(dpayload, "DATA", data);
        AddTes3Record(esm, "DIAL", dpayload);

        Bytes payload;
        AddZStringSub(payload, "INAM", "female_greet");
        AddZStringSub(payload, "PNAM", "");
        AddZStringSub(payload, "NNAM", "male_greet");
        Bytes infoData;
        infoData.I32(0);
        infoData.I32(0);
        infoData.U8(static_cast<uint8_t>(-1));
        infoData.U8(static_cast<uint8_t>(-1));
        infoData.U8(static_cast<uint8_t>(-1));
        infoData.U8(0);
        AddTes3Sub(payload, "DATA", infoData);
        AddZStringSub(payload, "NAME", "Greetings, %PCGender %PCRace of the %PCClass, %PCFaction.");
        AddZStringSub(payload, "SCVR", "01380");
        Bytes value;
        value.I32(1);
        AddTes3Sub(payload, "INTV", value);
        AddTes3Record(esm, "INFO", payload);

        Bytes payload2;
        AddZStringSub(payload2, "INAM", "male_greet");
        AddZStringSub(payload2, "PNAM", "female_greet");
        AddZStringSub(payload2, "NNAM", "");
        AddTes3Sub(payload2, "DATA", infoData);
        AddZStringSub(payload2, "NAME", "Greetings, %PCGender %PCRace of the %PCClass, %PCFaction.");
        AddZStringSub(payload2, "SCVR", "01380");
        Bytes value2;
        value2.I32(0);
        AddTes3Sub(payload2, "INTV", value2);
        AddTes3Record(esm, "INFO", payload2);
    }

    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "NpcGuard");
        AddZStringSub(payload, "FNAM", "Guard");
        AddZStringSub(payload, "RNAM", "TestRace");
        AddZStringSub(payload, "CNAM", "TestClass");
        AddZStringSub(payload, "ANAM", "TestFaction");
        Bytes npdt;
        npdt.U16(8);
        npdt.Zeros(42);
        npdt.U8(50);
        npdt.U8(0);
        npdt.U8(0);
        npdt.U8(0);
        npdt.I32(100);
        AddTes3Sub(payload, "NPDT", npdt);
        Bytes flag;
        flag.U32(0);
        AddTes3Sub(payload, "FLAG", flag);
        Bytes npco;
        npco.I32(1);
        npco.Str("TestCuirass");
        npco.U8(0);
        AddTes3Sub(payload, "NPCO", npco);
        AddTes3Record(esm, "NPC_", payload);
    }

    AddTes3CellRecord(esm, "RpgCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3Ref(2, "NpcGuard", 50, 0, 0)});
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

// ---- Tests --------------------------------------------------------------------

void TestSyntheticRpgParsing(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "rpg_synth";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));
    const Bytes esm = BuildRpgEsm();
    const std::filesystem::path esmPath = dataDir / "rpg.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::Parse(esm.b.data(), esm.b.size(), plugin, error));
    if (!error.empty())
        std::fprintf(stderr, "synthetic RPG parse error: %s\n", error.c_str());

    const EsmObject *race = plugin.FindObjectByEditorId("TestRace");
    CHECK(race != nullptr && race->type == "RACE" && race->race.present);
    if (race != nullptr) {
        CHECK(race->fullName == "Test Race");
        CHECK(race->race.skillBonusSkill[0] == RpgSkillLongBlade);
        CHECK(race->race.skillBonusValue[0] == 10);
        CHECK(race->race.skillBonusSkill[1] == RpgSkillDestruction);
        CHECK(race->race.skillBonusValue[1] == 5);
        CHECK(race->race.attributes[0] == 50 && race->race.attributes[1] == 45);
        CHECK(race->race.attributes[2] == 60 && race->race.attributes[3] == 65);
        CHECK_NEAR(race->race.maleHeight, 1.0f, 1e-5);
        CHECK_NEAR(race->race.femaleHeight, 0.95f, 1e-5);
        CHECK_NEAR(race->race.maleWeight, 1.0f, 1e-5);
        CHECK_NEAR(race->race.femaleWeight, 0.9f, 1e-5);
        CHECK(race->race.flags == 1);
    }
    const EsmObject *beast = plugin.FindObjectByEditorId("BeastRace");
    CHECK(beast != nullptr && beast->type == "RACE" && beast->race.present);
    if (beast != nullptr)
        CHECK((beast->race.flags & 0x03) == 0x03);

    const EsmObject *cls = plugin.FindObjectByEditorId("TestClass");
    CHECK(cls != nullptr && cls->type == "CLAS" && cls->cls.present);
    if (cls != nullptr) {
        CHECK(cls->fullName == "Test Class");
        CHECK(cls->cls.attributes[0] == RpgAttrStrength && cls->cls.attributes[1] == RpgAttrEndurance);
        CHECK(cls->cls.specialization == 0);
        CHECK(cls->cls.skills[0][0] == RpgSkillBlock && cls->cls.skills[0][1] == RpgSkillLongBlade);
        CHECK(cls->cls.skills[1][0] == RpgSkillRestoration && cls->cls.skills[1][1] == RpgSkillDestruction);
        CHECK(cls->cls.isPlayable == 1 && cls->cls.services == 0);
    }

    int skillCount = 0;
    const EsmObject *longBlade = nullptr;
    for (const EsmObject &obj : plugin.objects) {
        if (obj.type != "SKIL")
            continue;
        ++skillCount;
        if (obj.skill.index == RpgSkillLongBlade)
            longBlade = &obj;
    }
    CHECK(skillCount == kRpgSkillCount);
    CHECK(longBlade != nullptr && longBlade->skill.present);
    if (longBlade != nullptr) {
        CHECK(longBlade->skill.attribute == RpgAttrStrength);
        CHECK(longBlade->skill.specialization == 0);
        CHECK_NEAR(longBlade->skill.useValue[0], 1.25f, 1e-5);
        CHECK_NEAR(longBlade->skill.useValue[4 - 1], 1.0f, 1e-5);
        CHECK(longBlade->editorId == "SKIL_5");
    }

    const EsmObject *fact = plugin.FindObjectByEditorId("TestFaction");
    CHECK(fact != nullptr && fact->type == "FACT" && fact->faction.present);
    if (fact != nullptr) {
        CHECK(fact->fullName == "Test Faction");
        CHECK(fact->faction.rankNames.size() == 10);
        if (fact->faction.rankNames.size() == 10) {
            CHECK(fact->faction.rankNames[0] == "Rank 0");
            CHECK(fact->faction.rankNames[9] == "Rank 9");
        }
        CHECK(fact->faction.attributes[0] == RpgAttrStrength && fact->faction.attributes[1] == RpgAttrIntelligence);
        CHECK(fact->faction.ranks[2].attribute1 == 2 && fact->faction.ranks[2].attribute2 == 3);
        CHECK(fact->faction.ranks[2].primarySkill == 4 && fact->faction.ranks[2].favouredSkill == 5);
        CHECK(fact->faction.ranks[2].factReputation == 20);
        CHECK(fact->faction.skills[0] == RpgSkillLongBlade && fact->faction.skills[3] == -1);
        CHECK(fact->faction.isHidden == 0);
    }

    int mgefCount = 0;
    const EsmObject *restoreHealthMgef = nullptr;
    for (const EsmObject &obj : plugin.objects) {
        if (obj.type != "MGEF")
            continue;
        ++mgefCount;
        if (obj.magicEffect.index == 75)
            restoreHealthMgef = &obj;
    }
    CHECK(mgefCount == 14);
    CHECK(restoreHealthMgef != nullptr && restoreHealthMgef->magicEffect.present);
    if (restoreHealthMgef != nullptr) {
        CHECK(restoreHealthMgef->magicEffect.school == 5);
        CHECK_NEAR(restoreHealthMgef->magicEffect.baseCost, 5.0f, 1e-5);
        CHECK(restoreHealthMgef->magicEffect.flags == 0x7c0); // hardcoded fixed flags 0x1c0 | mod 0x600
        CHECK(restoreHealthMgef->editorId == "MGEF_75");
    }

    const EsmObject *heal = plugin.FindObjectByEditorId("heal_self");
    CHECK(heal != nullptr && heal->type == "SPEL" && heal->spell.present);
    if (heal != nullptr) {
        CHECK(heal->fullName == "Heal Self");
        CHECK(heal->spell.type == 0 && heal->spell.cost == 15 && heal->spell.flags == 1);
        CHECK(heal->spell.effects.size() == 1);
        if (!heal->spell.effects.empty()) {
            const EsmSpellEffect &e = heal->spell.effects[0];
            CHECK(e.effectIndex == 75 && e.skill == -1 && e.attribute == -1);
            CHECK(e.range == 0 && e.area == 0 && e.duration == 0);
            CHECK(e.magnitudeMin == 10 && e.magnitudeMax == 20);
        }
    }
    const EsmObject *water = plugin.FindObjectByEditorId("water_magic");
    CHECK(water != nullptr && water->spell.effects.size() == 2);
    if (water != nullptr && water->spell.effects.size() == 2) {
        CHECK(water->spell.effects[0].effectIndex == 2 && water->spell.effects[0].duration == 20);
        CHECK(water->spell.effects[1].effectIndex == 0 && water->spell.effects[1].duration == 20);
    }
    const EsmObject *power = plugin.FindObjectByEditorId("test_power");
    CHECK(power != nullptr && power->spell.type == 5 && power->spell.cost == 0);

    const EsmObject *ench = plugin.FindObjectByEditorId("TestEnchant");
    CHECK(ench != nullptr && ench->type == "ENCH" && ench->enchant.present);
    if (ench != nullptr) {
        CHECK(ench->enchant.type == 2 && ench->enchant.cost == 20 && ench->enchant.charge == 100 &&
              ench->enchant.flags == 1);
        CHECK(ench->enchant.effects.size() == 1);
        if (!ench->enchant.effects.empty()) {
            CHECK(ench->enchant.effects[0].effectIndex == 75);
            CHECK(ench->enchant.effects[0].magnitudeMin == 5 && ench->enchant.effects[0].magnitudeMax == 15);
        }
    }

    const EsmObject *potion = plugin.FindObjectByEditorId("TestPotion");
    CHECK(potion != nullptr && potion->type == "ALCH");
    if (potion != nullptr) {
        CHECK(potion->fullName == "Healing Draught");
        CHECK(potion->potion.effects.size() == 2);
        if (potion->potion.effects.size() == 2) {
            CHECK(potion->potion.effects[0].effectIndex == 75 && potion->potion.effects[0].magnitudeMin == 25);
            CHECK(potion->potion.effects[1].effectIndex == 77 && potion->potion.effects[1].magnitudeMax == 30);
        }
    }

    const EsmObject *sword = plugin.FindObjectByEditorId("TestSword");
    CHECK(sword != nullptr && sword->type == "WEAP" && sword->weapon.present);
    if (sword != nullptr) {
        CHECK_NEAR(sword->weapon.weight, 8.0f, 1e-5);
        CHECK(sword->weapon.value == 120 && sword->weapon.type == 1 && sword->weapon.health == 600);
        CHECK_NEAR(sword->weapon.speed, 1.5f, 1e-5);
        CHECK_NEAR(sword->weapon.reach, 1.0f, 1e-5);
        CHECK(sword->weapon.enchant == 10);
        CHECK(sword->weapon.chopMin == 5 && sword->weapon.chopMax == 20);
        CHECK(sword->weapon.slashMin == 4 && sword->weapon.slashMax == 18);
        CHECK(sword->weapon.thrustMin == 2 && sword->weapon.thrustMax == 10);
        CHECK(sword->weapon.flags == 1);
    }
    const EsmObject *cuirass = plugin.FindObjectByEditorId("TestCuirass");
    CHECK(cuirass != nullptr && cuirass->type == "ARMO" && cuirass->armor.present);
    if (cuirass != nullptr) {
        CHECK(cuirass->armor.type == 1);
        CHECK_NEAR(cuirass->armor.weight, 25.0f, 1e-5);
        CHECK(cuirass->armor.value == 200 && cuirass->armor.health == 400 && cuirass->armor.enchant == 0);
        CHECK(cuirass->armor.armorRating == 50);
    }

    // File-backed LoadFile() yields the same RPG objects.
    EsmPlugin filePlugin;
    error.clear();
    CHECK(EsmReader::LoadFile(esmPath.u8string(), filePlugin, error));
    CHECK(filePlugin.FindObjectByEditorId("TestRace") != nullptr);
    CHECK(filePlugin.FindObjectByEditorId("heal_self") != nullptr);

    // Truncation rejection for every RPG record family.
    {
        Bytes radtShort(100, 0);
        Bytes racePayload;
        AddZStringSub(racePayload, "NAME", "BadRace");
        AddTes3Sub(racePayload, "RADT", radtShort);
        CHECK(!ParseSingleObject("RACE", racePayload));

        Bytes cldtShort(30, 0);
        Bytes clasPayload;
        AddZStringSub(clasPayload, "NAME", "BadClass");
        AddTes3Sub(clasPayload, "CLDT", cldtShort);
        CHECK(!ParseSingleObject("CLAS", clasPayload));

        Bytes skilPayload;
        Bytes indx;
        indx.I32(0);
        AddTes3Sub(skilPayload, "INDX", indx);
        Bytes skdtShort(12, 0);
        AddTes3Sub(skilPayload, "SKDT", skdtShort);
        CHECK(!ParseSingleObject("SKIL", skilPayload));
        Bytes skilNoIndex;
        Bytes skdtGood(24, 0);
        AddTes3Sub(skilNoIndex, "SKDT", skdtGood);
        CHECK(!ParseSingleObject("SKIL", skilNoIndex));

        Bytes factShort(100, 0);
        Bytes factPayload;
        AddZStringSub(factPayload, "NAME", "BadFaction");
        AddTes3Sub(factPayload, "FADT", factShort);
        CHECK(!ParseSingleObject("FACT", factPayload));

        Bytes spdtShort(8, 0);
        Bytes spelPayload;
        AddZStringSub(spelPayload, "NAME", "BadSpell");
        AddTes3Sub(spelPayload, "SPDT", spdtShort);
        CHECK(!ParseSingleObject("SPEL", spelPayload));
        Bytes spelNoSpdt;
        AddZStringSub(spelNoSpdt, "NAME", "BadSpell2");
        CHECK(!ParseSingleObject("SPEL", spelNoSpdt));
        Bytes spelShortEnam;
        AddZStringSub(spelShortEnam, "NAME", "BadSpell3");
        Bytes spdtGood(12, 0);
        AddTes3Sub(spelShortEnam, "SPDT", spdtGood);
        Bytes enamShort(10, 0);
        AddTes3Sub(spelShortEnam, "ENAM", enamShort);
        CHECK(!ParseSingleObject("SPEL", spelShortEnam));

        Bytes endtShort(8, 0);
        Bytes enchPayload;
        AddZStringSub(enchPayload, "NAME", "BadEnchant");
        AddTes3Sub(enchPayload, "ENDT", endtShort);
        CHECK(!ParseSingleObject("ENCH", enchPayload));
        Bytes enchShortEnam;
        AddZStringSub(enchShortEnam, "NAME", "BadEnchant2");
        Bytes endtGood(16, 0);
        AddTes3Sub(enchShortEnam, "ENDT", endtGood);
        AddTes3Sub(enchShortEnam, "ENAM", enamShort);
        CHECK(!ParseSingleObject("ENCH", enchShortEnam));

        Bytes medtShort(20, 0);
        Bytes mgefPayload;
        AddTes3Sub(mgefPayload, "INDX", indx);
        AddTes3Sub(mgefPayload, "MEDT", medtShort);
        CHECK(!ParseSingleObject("MGEF", mgefPayload));
        Bytes mgefNoIndex;
        Bytes medtGood(36, 0);
        AddTes3Sub(mgefNoIndex, "MEDT", medtGood);
        CHECK(!ParseSingleObject("MGEF", mgefNoIndex));

        Bytes wpdtShort(16, 0);
        Bytes weapPayload;
        AddZStringSub(weapPayload, "NAME", "BadWeapon");
        AddTes3Sub(weapPayload, "WPDT", wpdtShort);
        CHECK(!ParseSingleObject("WEAP", weapPayload));

        Bytes aodtShort(12, 0);
        Bytes armoPayload;
        AddZStringSub(armoPayload, "NAME", "BadArmor");
        AddTes3Sub(armoPayload, "AODT", aodtShort);
        CHECK(!ParseSingleObject("ARMO", armoPayload));
    }

    std::printf("Synthetic RPG records: RACE=2 CLAS=1 SKIL=27 FACT=1 SPEL=12 ENCH=1 MGEF=14 WEAP=1 ARMO=2 ALCH=1 "
                "truncation=rejected\n");
}

void TestRpgFormulasAndMagic(const std::filesystem::path &tempDir)
{
    const std::filesystem::path esmPath = tempDir / "rpg_synth" / "rpg.esm";
    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    if (!error.empty()) {
        std::fprintf(stderr, "RPG formula load error: %s\n", error.c_str());
        return;
    }

    RpgCharacter male;
    RpgSystem::InitCharacter(male, plugin, "TestRace", "TestClass", false);
    CHECK(male.raceId == "TestRace" && male.classId == "TestClass" && !male.female);
    CHECK_NEAR(male.attributes[RpgAttrStrength], 55.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrIntelligence], 60.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrWillpower], 35.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrAgility], 30.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrSpeed], 40.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrEndurance], 45.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrPersonality], 25.0f, 1e-4);
    CHECK_NEAR(male.attributes[RpgAttrLuck], 25.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillLongBlade], 45.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillDestruction], 35.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillBluntWeapon], 35.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillBlock], 20.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillRestoration], 15.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillHeavyArmor], 20.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillAcrobatics], 30.0f, 1e-4);
    CHECK_NEAR(male.skills[RpgSkillAthletics], 5.0f, 1e-4);
    CHECK(male.skillTiers[RpgSkillLongBlade] == 2 && male.skillTiers[RpgSkillBlock] == 1 &&
          male.skillTiers[RpgSkillAthletics] == 0);

    const RpgDerivedStats maleDerived = RpgSystem::Derive(male);
    CHECK_NEAR(maleDerived.maxHealth, 50.0f, 1e-4);
    CHECK_NEAR(maleDerived.maxMagicka, 60.0f, 1e-4);
    CHECK_NEAR(maleDerived.maxFatigue, 165.0f, 1e-4);

    RpgCharacter female = male;
    RpgSystem::InitCharacter(female, plugin, "TestRace", "TestClass", true);
    CHECK(female.female);
    CHECK_NEAR(female.attributes[RpgAttrStrength], 50.0f, 1e-4);
    CHECK_NEAR(female.attributes[RpgAttrIntelligence], 65.0f, 1e-4);
    CHECK_NEAR(female.attributes[RpgAttrEndurance], 40.0f, 1e-4);
    CHECK_NEAR(female.attributes[RpgAttrAgility], 40.0f, 1e-4);
    const RpgDerivedStats femaleDerived = RpgSystem::Derive(female);
    CHECK_NEAR(femaleDerived.maxHealth, 45.0f, 1e-4);
    CHECK_NEAR(femaleDerived.maxMagicka, 65.0f, 1e-4);
    CHECK_NEAR(femaleDerived.maxFatigue, 165.0f, 1e-4);
    CHECK(RpgSystem::RaceDisplayName(plugin, "TestRace") == "Test Race");
    CHECK(RpgSystem::ClassDisplayName(plugin, "TestClass") == "Test Class");
    CHECK(RpgSystem::AttributeName(RpgAttrStrength) == std::string("Strength"));
    CHECK(RpgSystem::SkillName(RpgSkillLongBlade) == std::string("Long Blade"));
    CHECK(std::string(RpgSystem::EffectName(RpgEffect::RestoreHealth)) == "RestoreHealth");
    CHECK(std::string(RpgSystem::EffectName(RpgEffect::FortifyAttribute)) == "FortifyAttribute");

    // Hit chance, fatigue multiplier, weapon damage and armor mitigation.
    CHECK_NEAR(RpgSystem::FatigueTerm(165.0f, 165.0f), 1.25f, 1e-5);
    CHECK_NEAR(RpgSystem::FatigueTerm(0.0f, 165.0f), 0.75f, 1e-5);
    CHECK_NEAR(RpgSystem::FatigueTerm(82.5f, 165.0f), 1.0f, 1e-5);
    CHECK_NEAR(RpgSystem::TargetEvasion(45.0f, 30.0f, 100.0f, 100.0f), 15.0f, 1e-4);
    CHECK_NEAR(RpgSystem::TargetEvasion(45.0f, 30.0f, 100.0f, 100.0f, 20.0f), 35.0f, 1e-4);
    CHECK_NEAR(RpgSystem::HitChance(45.0f, 30.0f, 25.0f, 165.0f, 165.0f, 0.0f), 67.0f, 1e-4);
    CHECK_NEAR(RpgSystem::HitChance(45.0f, 30.0f, 25.0f, 165.0f, 165.0f, 15.0f), 52.0f, 1e-4);

    const EsmObject *sword = plugin.FindObjectByEditorId("TestSword");
    const EsmObject *cuirass = plugin.FindObjectByEditorId("TestCuirass");
    const EsmObject *shield = plugin.FindObjectByEditorId("TestShield");
    CHECK(sword != nullptr && cuirass != nullptr && shield != nullptr);
    if (sword != nullptr && cuirass != nullptr && shield != nullptr) {
        CHECK_NEAR(RpgSystem::WeaponDamage(sword->weapon, 0, 1.0f, 55.0f), 21.0f, 1e-4);
        CHECK_NEAR(RpgSystem::WeaponDamage(sword->weapon, 0, 0.5f, 55.0f), 13.125f, 1e-4);
        CHECK_NEAR(RpgSystem::WeaponDamage(sword->weapon, 1, 0.0f, 55.0f), 4.2f, 1e-4);
        CHECK_NEAR(RpgSystem::WeaponDamage(sword->weapon, 2, 1.0f, 55.0f), 10.5f, 1e-4);
        CHECK_NEAR(RpgSystem::ArmorRatingFromItem(cuirass->armor, 30.0f), 50.0f, 1e-4);
        CHECK_NEAR(RpgSystem::ArmorRatingFromItem(cuirass->armor, 60.0f), 100.0f, 1e-4);
        CHECK_NEAR(RpgSystem::ArmorRatingWeightForSlot(1), 0.30f, 1e-6);
        CHECK_NEAR(RpgSystem::ArmorRatingWeightForSlot(8), 0.10f, 1e-6);
        const std::vector<EsmNpcItem> kit = {{1, "TestCuirass"}, {1, "TestShield"}};
        CHECK_NEAR(RpgSystem::ArmorRatingFromInventory(plugin, kit, 30.0f), 16.5f, 1e-4);
        CHECK_NEAR(RpgSystem::MitigateDamage(21.0f, 0.0f), 21.0f, 1e-5);
        CHECK_NEAR(RpgSystem::MitigateDamage(21.0f, 15.0f), 21.0f * 21.0f / 36.0f, 1e-4);
        CHECK_NEAR(RpgSystem::MitigateDamage(21.0f, 100000.0f), 21.0f * 0.25f, 1e-4);
        CHECK_NEAR(RpgSystem::ArmorRatingFromInventory(plugin, {}, 30.0f), 0.0f, 1e-5);
    }

    // Skill-up progress and level-up math.
    RpgCharacter progress = male;
    const RpgDerivedStats beforeLevel = RpgSystem::Derive(progress);
    for (int i = 0; i < 9; ++i)
        CHECK(RpgSystem::AddSkillUse(progress, RpgSkillLongBlade, 1.0f) == 1);
    CHECK_NEAR(progress.skills[RpgSkillLongBlade], 54.0f, 1e-4);
    CHECK(progress.levelProgress == 9);
    CHECK(!RpgSystem::LevelUpReady(progress));
    CHECK(RpgSystem::AddSkillUse(progress, RpgSkillBlock, 1.0f) == 1);
    CHECK_NEAR(progress.skills[RpgSkillBlock], 21.0f, 1e-4);
    CHECK(progress.levelProgress == 10);
    CHECK(RpgSystem::LevelUpReady(progress));
    CHECK(RpgSystem::AddSkillUse(progress, RpgSkillAthletics, 2.0f) == 2);
    CHECK_NEAR(progress.skills[RpgSkillAthletics], 7.0f, 1e-4);
    CHECK(progress.levelProgress == 10); // misc skills do not advance level progress
    CHECK(progress.attributeProgress[RpgAttrStrength] == 9);
    CHECK(progress.attributeProgress[RpgAttrAgility] == 1);
    CHECK(RpgSystem::AddSkillUse(progress, RpgSkillLongBlade, 0.5f) == 0);
    CHECK_NEAR(progress.skillProgress[RpgSkillLongBlade], 0.5f, 1e-5);

    CHECK(RpgSystem::ApplyLevelUp(progress, {RpgAttrStrength, RpgAttrAgility, RpgAttrEndurance}));
    CHECK(progress.level == 2);
    CHECK(progress.levelProgress == 0);
    CHECK(progress.attributeProgress[RpgAttrStrength] == 0);
    CHECK_NEAR(progress.attributes[RpgAttrStrength], 60.0f, 1e-4); // 55 + (1 + 9/2)
    CHECK_NEAR(progress.attributes[RpgAttrAgility], 31.0f, 1e-4);  // 30 + (1 + 1/2)
    CHECK_NEAR(progress.attributes[RpgAttrEndurance], 46.0f, 1e-4);
    CHECK_NEAR(progress.levelHealthBonus, 4.6f, 1e-4);
    const RpgDerivedStats afterLevel = RpgSystem::Derive(progress);
    CHECK_NEAR(afterLevel.maxHealth, 57.6f, 1e-4);
    CHECK(afterLevel.maxHealth > beforeLevel.maxHealth);
    CHECK_NEAR(afterLevel.maxMagicka, 60.0f, 1e-4);
    CHECK_NEAR(afterLevel.maxFatigue, 60.0f + 46.0f + 31.0f + 35.0f, 1e-4);
    CHECK(!RpgSystem::ApplyLevelUp(progress, {RpgAttrStrength, RpgAttrAgility, RpgAttrEndurance}));

    // Spell effects, potions and timed active effects.
    const EsmObject *heal = plugin.FindObjectByEditorId("heal_self");
    const EsmObject *fire = plugin.FindObjectByEditorId("fire_bolt");
    const EsmObject *shock = plugin.FindObjectByEditorId("shock_bolt");
    const EsmObject *frost = plugin.FindObjectByEditorId("frost_bolt");
    const EsmObject *restoreMag = plugin.FindObjectByEditorId("restore_mag_self");
    const EsmObject *restoreFatigue = plugin.FindObjectByEditorId("restore_fatigue_self");
    const EsmObject *shieldSpell = plugin.FindObjectByEditorId("shield_spell");
    const EsmObject *fortify = plugin.FindObjectByEditorId("fortify_str");
    const EsmObject *drain = plugin.FindObjectByEditorId("drain_agility");
    const EsmObject *waterSpell = plugin.FindObjectByEditorId("water_magic");
    const EsmObject *healOverTime = plugin.FindObjectByEditorId("heal_over_time");
    const EsmObject *potion = plugin.FindObjectByEditorId("TestPotion");
    CHECK(heal && fire && shock && frost && restoreMag && restoreFatigue && shieldSpell && fortify && drain &&
          waterSpell && healOverTime && potion);

    RpgCharacter magic = male;
    RpgVitals vitals{40.0f, 100.0f, 20.0f, 60.0f, 10.0f, 100.0f};
    float targetDamage = 0.0f;
    CHECK(RpgSystem::SpellCost(*heal) == 15.0f && RpgSystem::SpellCost(*fire) == 10.0f);
    CHECK(RpgSystem::CastEffects(magic, vitals, heal->spell.effects, targetDamage));
    CHECK_NEAR(vitals.health, 55.0f, 1e-4);
    CHECK_NEAR(targetDamage, 0.0f, 1e-5);
    targetDamage = 0.0f;
    CHECK(RpgSystem::CastEffects(magic, vitals, fire->spell.effects, targetDamage));
    CHECK_NEAR(targetDamage, 20.0f, 1e-4);
    targetDamage = 0.0f;
    CHECK(RpgSystem::CastEffects(magic, vitals, shock->spell.effects, targetDamage));
    CHECK_NEAR(targetDamage, 12.0f, 1e-4);
    targetDamage = 0.0f;
    CHECK(RpgSystem::CastEffects(magic, vitals, frost->spell.effects, targetDamage));
    CHECK_NEAR(targetDamage, 8.0f, 1e-4);
    targetDamage = 0.0f;
    CHECK(RpgSystem::CastEffects(magic, vitals, restoreMag->spell.effects, targetDamage));
    CHECK_NEAR(vitals.magicka, 40.0f, 1e-4);
    CHECK(RpgSystem::CastEffects(magic, vitals, restoreFatigue->spell.effects, targetDamage));
    CHECK_NEAR(vitals.fatigue, 40.0f, 1e-4);

    CHECK(RpgSystem::ApplyPotion(magic, vitals, *potion));
    CHECK_NEAR(vitals.health, 80.0f, 1e-4);
    CHECK_NEAR(vitals.fatigue, 70.0f, 1e-4);

    targetDamage = 0.0f;
    CHECK(RpgSystem::CastEffects(magic, vitals, shieldSpell->spell.effects, targetDamage));
    CHECK_NEAR(RpgSystem::ShieldMagnitude(magic), 15.0f, 1e-4);
    CHECK(RpgSystem::HasEffect(magic, RpgEffect::Shield));
    RpgSystem::UpdateEffects(magic, vitals, 29.0f);
    CHECK_NEAR(RpgSystem::ShieldMagnitude(magic), 15.0f, 1e-4);
    RpgSystem::UpdateEffects(magic, vitals, 2.0f);
    CHECK_NEAR(RpgSystem::ShieldMagnitude(magic), 0.0f, 1e-4);
    CHECK(!RpgSystem::HasEffect(magic, RpgEffect::Shield));

    RpgCharacter timed = male;
    timed.activeEffects.clear();
    vitals = {50.0f, 100.0f, 20.0f, 60.0f, 50.0f, 100.0f};
    targetDamage = 0.0f;
    CHECK(RpgSystem::CastEffects(timed, vitals, fortify->spell.effects, targetDamage));
    CHECK_NEAR(RpgSystem::EffectiveAttribute(timed, RpgAttrStrength), 65.0f, 1e-4);
    RpgSystem::UpdateEffects(timed, vitals, 10.0f);
    CHECK_NEAR(RpgSystem::EffectiveAttribute(timed, RpgAttrStrength), 55.0f, 1e-4);

    CHECK(RpgSystem::CastEffects(timed, vitals, drain->spell.effects, targetDamage));
    CHECK_NEAR(RpgSystem::EffectiveAttribute(timed, RpgAttrAgility), 20.0f, 1e-4);
    RpgSystem::UpdateEffects(timed, vitals, 5.0f);
    CHECK_NEAR(RpgSystem::EffectiveAttribute(timed, RpgAttrAgility), 30.0f, 1e-4);

    CHECK(RpgSystem::CastEffects(timed, vitals, waterSpell->spell.effects, targetDamage));
    CHECK(RpgSystem::WaterWalking(timed));
    CHECK(RpgSystem::WaterBreathing(timed));
    RpgSystem::UpdateEffects(timed, vitals, 21.0f);
    CHECK(!RpgSystem::WaterWalking(timed));
    CHECK(!RpgSystem::WaterBreathing(timed));

    vitals.health = 50.0f;
    CHECK(RpgSystem::CastEffects(timed, vitals, healOverTime->spell.effects, targetDamage));
    CHECK_NEAR(vitals.health, 50.0f, 1e-4);
    RpgSystem::UpdateEffects(timed, vitals, 2.0f);
    CHECK_NEAR(vitals.health, 58.0f, 1e-4);
    RpgSystem::UpdateEffects(timed, vitals, 2.0f);
    CHECK_NEAR(vitals.health, 66.0f, 1e-4);
    RpgSystem::UpdateEffects(timed, vitals, 1.0f);
    CHECK_NEAR(vitals.health, 70.0f, 1e-4);
    RpgSystem::UpdateEffects(timed, vitals, 1.0f);
    CHECK(timed.activeEffects.empty());

    std::printf("RPG math/magic: derived(m/f)=(%.0f,%.0f/%.0f,%.0f) hit=%.0f/%.0f dmg=%.2f armor=%.2f "
                "level=%d maxHP=%.1f magic/effects=ok\n",
                maleDerived.maxHealth, maleDerived.maxMagicka, maleDerived.maxFatigue, femaleDerived.maxHealth,
                RpgSystem::HitChance(45.0f, 30.0f, 25.0f, 165.0f, 165.0f, 0.0f),
                RpgSystem::HitChance(45.0f, 30.0f, 25.0f, 165.0f, 165.0f, 15.0f),
                sword ? RpgSystem::WeaponDamage(sword->weapon, 0, 1.0f, 55.0f) : 0.0f,
                RpgSystem::MitigateDamage(21.0f, 15.0f), progress.level, afterLevel.maxHealth);
}

void TestGameSessionRpgAndDialogue(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "rpg_synth";
    const std::filesystem::path esmPath = dataDir / "rpg.esm";
    const std::filesystem::path savePath = tempDir / "m14_save.json";
    const std::filesystem::path legacyPath = tempDir / "m14_legacy.json";
    const std::filesystem::path badPath = tempDir / "m14_bad_rpg.json";

    GameSession session;
    std::string error;
    CHECK(session.Initialize(esmPath.u8string(), &error, "RpgCell"));
    if (!session.IsInitialized()) {
        std::fprintf(stderr, "RPG session init error: %s\n", error.c_str());
        return;
    }
    CHECK(session.IsRpgRulesEnabled());
    CHECK(session.Npcs().size() == 1);

    session.SetPlayerIdentity("TestRace", "TestClass", true, "TestFaction", 2);
    const RpgDerivedStats derived = session.DerivedStats();
    CHECK_NEAR(derived.maxHealth, 45.0f, 1e-4);
    CHECK_NEAR(derived.maxMagicka, 65.0f, 1e-4);
    CHECK_NEAR(derived.maxFatigue, 165.0f, 1e-4);
    CHECK_NEAR(session.Stats().maxHealth, 45.0f, 1e-4);
    CHECK_NEAR(session.Stats().health, 45.0f, 1e-4);
    CHECK_NEAR(session.Stats().maxMagicka, 65.0f, 1e-4);
    CHECK_NEAR(session.Stats().maxStamina, 165.0f, 1e-4);
    CHECK(session.Character().raceId == "TestRace" && session.Character().classId == "TestClass");
    CHECK(session.Character().female && session.Character().factionId == "TestFaction");
    CHECK(session.Character().factionRank == 2);

    // Spellbook selection and dialogue identity context.
    CHECK(session.Spellbook().size() == 12);
    CHECK(session.SelectSpell("heal_self"));
    CHECK(session.ActiveSpellId() == "heal_self");
    CHECK(session.SelectSpell("does_not_exist") == false);
    CHECK(session.ActiveSpellId() == "heal_self");
    CHECK(session.CycleSpell(1));
    CHECK(session.ActiveSpellId() != "heal_self");
    CHECK(session.SelectSpell("heal_self"));

    Vec3 guardPos{};
    bool haveGuard = false;
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "NpcGuard") {
            guardPos = npc.position;
            haveGuard = true;
            break;
        }
    }
    CHECK(haveGuard);
    session.SetPlayerPosition({guardPos.x + 0.3f, guardPos.y, guardPos.z});
    CHECK(session.Interact());
    CHECK(session.Dialogue().active);
    CHECK(session.Dialogue().npcName == "Guard");
    CHECK(session.Dialogue().text == "Greetings, female Test Race of the Test Class, TestFaction.");
    CHECK(session.EndDialogue());

    // Spellcasting: magicka cost, healing, insufficient magicka, target damage.
    for (int schoolSkill : {RpgSkillRestoration, RpgSkillDestruction, RpgSkillAlteration, RpgSkillIllusion,
                            RpgSkillMysticism, RpgSkillConjuration})
        session.Character().skills[schoolSkill] = 100.0f;
    session.Stats().health = 20.0f;
    session.Stats().magicka = 60.0f;
    error.clear();
    CHECK(session.CastActiveSpell(&error));
    CHECK(error.empty());
    CHECK_NEAR(session.Stats().magicka, 45.0f, 1e-4);
    CHECK_NEAR(session.Stats().health, 35.0f, 1e-4);
    session.Stats().health = 10.0f;
    session.Stats().magicka = 10.0f;
    error.clear();
    CHECK(!session.CastActiveSpell(&error));
    CHECK(!error.empty());
    CHECK_NEAR(session.Stats().magicka, 10.0f, 1e-4);
    CHECK_NEAR(session.Stats().health, 10.0f, 1e-4);

    const NpcSnapshot *guardBefore = nullptr;
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "NpcGuard")
            guardBefore = &npc;
    }
    const float guardHealthBeforeMagic = guardBefore ? guardBefore->health : 0.0f;
    {
        // Target spells need the crosshair on the guard.
        const Vec3 p = session.PlayerPosition();
        const float dx = guardPos.x - p.x;
        const float dy = (guardPos.y + 1.05f) - (p.y + 1.5f * session.PlayerScale());
        const float dz = guardPos.z - p.z;
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        session.SetPlayerAim(std::atan2(dx / len, -dz / len), std::asin(dy / len));
    }
    CHECK(session.SelectSpell("fire_bolt"));
    session.Stats().magicka = 50.0f;
    error.clear();
    CHECK(session.CastActiveSpell(&error));
    CHECK_NEAR(session.Stats().magicka, 40.0f, 1e-4);
    float guardHealthAfterMagic = guardHealthBeforeMagic;
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "NpcGuard")
            guardHealthAfterMagic = npc.health;
    }
    CHECK_NEAR(guardHealthBeforeMagic - guardHealthAfterMagic, 20.0f, 1e-4);

    // Timed active effect expiry via Update().
    CHECK(session.SelectSpell("shield_spell"));
    session.Stats().magicka = 50.0f;
    CHECK(session.CastActiveSpell(&error));
    CHECK_NEAR(session.ShieldMagnitude(), 15.0f, 1e-4);
    CHECK(!session.ActiveEffects().empty());
    session.Update(29.0f);
    CHECK_NEAR(session.ShieldMagnitude(), 15.0f, 1e-4);
    session.Update(2.0f);
    CHECK_NEAR(session.ShieldMagnitude(), 0.0f, 1e-4);
    CHECK(session.ActiveEffects().empty());

    CHECK(session.SelectSpell("water_magic"));
    session.Stats().magicka = 50.0f;
    CHECK(session.CastActiveSpell(&error));
    CHECK(session.IsWaterWalking());
    CHECK(session.IsWaterBreathing());
    session.Update(21.0f);
    CHECK(!session.IsWaterWalking());
    CHECK(!session.IsWaterBreathing());

    // Potion consumption (ALCH ENAM).
    CHECK(session.AddItem("TestPotion", 2, "ALCH"));
    session.Stats().health = 10.0f;
    session.Stats().stamina = 10.0f;
    CHECK(session.UsePotion("TestPotion", &error));
    CHECK_NEAR(session.Stats().health, 35.0f, 1e-4);
    CHECK_NEAR(session.Stats().stamina, 40.0f, 1e-4);
    CHECK(session.ItemCount("TestPotion") == 1);
    CHECK(session.UsePotion("TestPotion", &error));
    CHECK(session.ItemCount("TestPotion") == 0);
    CHECK_NEAR(session.Stats().health, 45.0f, 1e-4); // clamped to maxHealth
    CHECK(!session.UsePotion("TestPotion", &error));
    CHECK(!session.UsePotion("Nope", &error));

    // Melee combat uses WPDT + strength + target AODT mitigation.
    CHECK(session.AddItem("TestSword", 1, "WEAP"));
    CHECK(session.Equipped("WEAP") == "TestSword");
    session.Character().skills[RpgSkillLongBlade] = 90.0f;
    session.Character().attributes[RpgAttrAgility] = 100.0f;
    session.Character().attributes[RpgAttrLuck] = 100.0f;
    session.Stats().stamina = session.Stats().maxStamina;
    session.Stats().health = session.Stats().maxHealth;
    guardPos = {};
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "NpcGuard")
            guardPos = npc.position;
    }
    session.SetPlayerPosition({guardPos.x, guardPos.y, guardPos.z + 1.5f});
    session.SetPlayerAim(0.0f, 0.0f);
    float guardHealthBeforeSword = guardHealthAfterMagic;
    float guardArmorRating = 0.0f;
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "NpcGuard") {
            guardHealthBeforeSword = npc.health;
            guardArmorRating = npc.armorRating;
        }
    }
    error.clear();
    CHECK(session.MeleeAttack());
    CHECK(error.empty());
    float guardHealthAfterSword = guardHealthBeforeSword;
    for (const NpcSnapshot &npc : session.Npcs()) {
        if (npc.baseEditorId == "NpcGuard")
            guardHealthAfterSword = npc.health;
    }
    // Female TestRace strength 50 -> chop max 20 * 1.0 = 20; the guard's armor rating comes
    // from its resolved inventory scaled by its autocalc armor skill (cuirass AODT 50).
    CHECK(guardArmorRating > 15.0f);
    const float expectedMitigated = RpgSystem::MitigateDamage(20.0f, guardArmorRating);
    CHECK_NEAR(guardHealthBeforeSword - guardHealthAfterSword, expectedMitigated, 1e-3);
    CHECK_NEAR(session.Character().skillProgress[RpgSkillLongBlade], 0.25f, 1e-4);

    // Skill-up -> level-up on Rest, restoring HP/MP/Fatigue.
    for (int i = 0; i < 10; ++i)
        session.AddSkillUse(RpgSkillLongBlade, 1.0f);
    CHECK(session.LevelUpProgress() >= 10);
    CHECK(session.LevelUpReady());
    const float oldMaxHealth = session.Stats().maxHealth;
    const int oldLevel = session.Stats().level;
    session.Stats().health = 5.0f;
    session.Stats().magicka = 5.0f;
    session.Stats().stamina = 5.0f;
    // The damaged guard is now hostile and within 25 m; resting near enemies is refused until we leave.
    error.clear();
    CHECK(!session.Rest(&error));
    CHECK(error.find("enemies") != std::string::npos);
    session.SetPlayerPosition({guardPos.x + 30.0f, guardPos.y, guardPos.z + 1.5f});
    error.clear();
    CHECK(!session.Rest(&error));
    CHECK(error.find("cannot rest") != std::string::npos);
    error.clear();
    CHECK(session.ExecuteScriptSource("EnableRest\n", &error));
    CHECK(error.empty());
    error.clear();
    CHECK(session.Rest(&error));
    CHECK(error.empty());
    // Level-up now waits for a three-attribute choice instead of boosting all eight.
    CHECK(session.LevelUpReady());
    const int levelBeforeChoice = session.Stats().level;
    error.clear();
    CHECK(session.ConfirmLevelUp({RpgAttrStrength, RpgAttrAgility, RpgAttrEndurance}, &error));
    CHECK(error.empty());
    CHECK(session.Stats().level == levelBeforeChoice + 1);
    CHECK(session.Character().level == oldLevel + 1);
    CHECK(session.LevelUpProgress() == 0);
    CHECK(session.Stats().maxHealth > oldMaxHealth);
    CHECK_NEAR(session.Stats().health, session.Stats().maxHealth, 1e-4);
    CHECK_NEAR(session.Stats().magicka, session.Stats().maxMagicka, 1e-4);
    CHECK_NEAR(session.Stats().stamina, session.Stats().maxStamina, 1e-4);

    // Save/load round-trip of identity, attributes, skills/progress and active spell.
    CHECK(session.SelectSpell("heal_self"));
    error.clear();
    CHECK(session.Save(savePath.u8string(), &error));
    CHECK(error.empty());
    const std::string savedText = ReadText(savePath);
    CHECK(savedText.find("\"rpg\"") != std::string::npos);
    CHECK(savedText.find("\"TestRace\"") != std::string::npos);
    CHECK(savedText.find("\"TestClass\"") != std::string::npos);
    CHECK(savedText.find("\"TestFaction\"") != std::string::npos);

    const RpgCharacter savedCharacter = session.Character();
    const PlayerStats savedStats = session.Stats();
    session.SetPlayerIdentity("BeastRace", "TestClass", false, "OtherFaction", 0);
    error.clear();
    CHECK(session.Load(savePath.u8string(), &error));
    CHECK(error.empty());
    CHECK(session.Character().raceId == savedCharacter.raceId);
    CHECK(session.Character().classId == savedCharacter.classId);
    CHECK(session.Character().female == savedCharacter.female);
    CHECK(session.Character().factionId == savedCharacter.factionId);
    CHECK(session.Character().factionRank == savedCharacter.factionRank);
    CHECK(session.Character().levelProgress == savedCharacter.levelProgress);
    for (size_t i = 0; i < savedCharacter.attributes.size(); ++i)
        CHECK_NEAR(session.Character().attributes[i], savedCharacter.attributes[i], 1e-4);
    for (size_t i = 0; i < savedCharacter.skills.size(); ++i) {
        CHECK_NEAR(session.Character().skills[i], savedCharacter.skills[i], 1e-4);
        CHECK_NEAR(session.Character().skillProgress[i], savedCharacter.skillProgress[i], 1e-4);
    }
    CHECK(session.ActiveSpellId() == "heal_self");
    CHECK(session.Stats().level == savedStats.level);
    CHECK_NEAR(session.Stats().maxHealth, savedStats.maxHealth, 1e-4);
    CHECK_NEAR(session.Stats().health, savedStats.health, 1e-4);

    // Legacy saves without "rpg" still load and retain their saved stats.
    std::string legacy = savedText;
    const size_t rpgLine = legacy.find("  \"rpg\": ");
    const size_t rpgEnd = rpgLine == std::string::npos ? std::string::npos : legacy.find('\n', rpgLine);
    CHECK(rpgLine != std::string::npos && rpgEnd != std::string::npos);
    if (rpgLine != std::string::npos && rpgEnd != std::string::npos)
        legacy.erase(rpgLine, rpgEnd + 1 - rpgLine);
    CHECK(legacy.find("\"rpg\"") == std::string::npos);
    CHECK(WriteBytes(legacyPath, std::vector<uint8_t>(legacy.begin(), legacy.end())));
    GameSession legacySession;
    error.clear();
    CHECK(legacySession.Initialize(esmPath.u8string(), &error, "RpgCell"));
    error.clear();
    CHECK(legacySession.Load(legacyPath.u8string(), &error));
    CHECK(error.empty());
    CHECK(legacySession.Character().raceId == "Imperial");
    CHECK(legacySession.Character().classId == "Acrobat");
    CHECK(!legacySession.Character().female);
    CHECK(legacySession.Stats().level == savedStats.level);
    CHECK_NEAR(legacySession.Stats().maxHealth, savedStats.maxHealth, 1e-4);
    CHECK_NEAR(legacySession.Stats().health, savedStats.health, 1e-4);

    // Malformed rpg data is rejected atomically.
    std::string badRpg = savedText;
    const size_t lp = badRpg.find("\"levelProgress\": 0");
    CHECK(lp != std::string::npos);
    if (lp != std::string::npos)
        badRpg.replace(lp, std::strlen("\"levelProgress\": 0"), "\"levelProgress\": -5");
    CHECK(WriteBytes(badPath, std::vector<uint8_t>(badRpg.begin(), badRpg.end())));
    const RpgCharacter beforeBad = session.Character();
    error.clear();
    CHECK(!session.Load(badPath.u8string(), &error));
    CHECK(!error.empty());
    CHECK(session.Character().raceId == beforeBad.raceId);
    CHECK(session.Character().factionId == beforeBad.factionId);

    std::printf("RPG session: identity=female TestRace/TestClass faction=TestFaction motif=ok cast/potion=ok "
                "shieldExpiry=ok swordDmg=%.2f restLevel=%d save/load=ok legacy=ok\n",
                expectedMitigated, session.Stats().level);
}

void TestRealMorrowindRpgSmoke()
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
        std::printf("Morrowind M14 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M14 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }
    const double wsBefore = WorkingSetMb();
    {
        EsmPlugin plugin;
        std::string error;
        CHECK(EsmReader::LoadFile(realEsm.u8string(), plugin, error));
        if (!error.empty()) {
            std::fprintf(stderr, "Morrowind M14 ESM error: %s\n", error.c_str());
            return;
        }
        size_t races = 0, classes = 0, skills = 0, factions = 0, spells = 0, enchants = 0, effects = 0;
        size_t weaponsWithWpdt = 0, armorsWithAodt = 0, potionsWithEnam = 0;
        const EsmObject *restoreHealth = nullptr;
        const EsmObject *longBlade = nullptr;
        for (const EsmObject &obj : plugin.objects) {
            if (obj.type == "RACE" && obj.race.present)
                ++races;
            else if (obj.type == "CLAS" && obj.cls.present)
                ++classes;
            else if (obj.type == "SKIL" && obj.skill.present) {
                ++skills;
                if (obj.skill.index == RpgSkillLongBlade)
                    longBlade = &obj;
            } else if (obj.type == "FACT" && obj.faction.present)
                ++factions;
            else if (obj.type == "SPEL" && obj.spell.present)
                ++spells;
            else if (obj.type == "ENCH" && obj.enchant.present)
                ++enchants;
            else if (obj.type == "MGEF" && obj.magicEffect.present) {
                ++effects;
                if (obj.magicEffect.index == RpgEffect::RestoreHealth)
                    restoreHealth = &obj;
            } else if (obj.type == "WEAP" && obj.weapon.present)
                ++weaponsWithWpdt;
            else if (obj.type == "ARMO" && obj.armor.present)
                ++armorsWithAodt;
            else if (obj.type == "ALCH" && !obj.potion.effects.empty())
                ++potionsWithEnam;
        }
        CHECK(races == 10);
        CHECK(classes >= 70);
        CHECK(skills == 27);
        CHECK(factions >= 20);
        CHECK(spells >= 900);
        CHECK(enchants >= 600);
        CHECK(effects >= 130);
        CHECK(weaponsWithWpdt >= 400);
        CHECK(armorsWithAodt >= 200);
        CHECK(potionsWithEnam >= 200);
        CHECK(restoreHealth != nullptr);
        if (restoreHealth != nullptr) {
            CHECK(restoreHealth->magicEffect.school == 5);
            CHECK_NEAR(restoreHealth->magicEffect.baseCost, 5.0f, 1e-3);
            CHECK((restoreHealth->magicEffect.flags & 0x600) == 0x600);
            CHECK((restoreHealth->magicEffect.flags & 0x1c0) == 0x1c0); // legacy fixed flags applied
        }
        CHECK(longBlade != nullptr);
        if (longBlade != nullptr) {
            CHECK(longBlade->skill.attribute == RpgAttrStrength);
            CHECK(longBlade->skill.specialization == 0);
        }
        const double wsParsed = WorkingSetMb();
        CHECK(wsParsed < 1024.0);

        GameSession session;
        error.clear();
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        CHECK(session.IsInitialized());
        if (session.IsInitialized()) {
            CHECK(session.IsRpgRulesEnabled());
            CHECK(session.Character().raceId == "Imperial");
            CHECK(session.Character().classId == "Acrobat");
            CHECK(RpgSystem::RaceDisplayName(plugin, session.Character().raceId) == "Imperial");
            CHECK(RpgSystem::ClassDisplayName(plugin, session.Character().classId) == "Acrobat");
            const RpgDerivedStats derived = session.DerivedStats();
            CHECK(derived.maxHealth >= 1.0f);
            CHECK(derived.maxMagicka > 0.0f);
            CHECK(derived.maxFatigue > 0.0f);
            CHECK_NEAR(session.Stats().maxHealth, derived.maxHealth, 1e-4);
            CHECK_NEAR(session.Stats().maxMagicka, derived.maxMagicka, 1e-4);
            CHECK_NEAR(session.Stats().maxStamina, derived.maxFatigue, 1e-4);
            // Real sourcing: Imperial race powers (Star of the West, Voice of the Emperor), no legacy full-spell fallback.
            CHECK(session.Spellbook().size() >= 2);
            CHECK(!session.ActiveSpellId().empty());
        }
        const double wsEnd = WorkingSetMb();
        CHECK(wsEnd < 1024.0);
        std::printf("Morrowind RPG smoke: RACE=%zu CLAS=%zu SKIL=%zu FACT=%zu SPEL=%zu ENCH=%zu MGEF=%zu "
                    "WEAP_WPDT=%zu ARMO_AODT=%zu ALCH_ENAM=%zu spellbook=%zu ws=%.1fMB (before=%.1fMB) fatal_errors=0\n",
                    races, classes, skills, factions, spells, enchants, effects, weaponsWithWpdt, armorsWithAodt,
                    potionsWithEnam, session.IsInitialized() ? session.Spellbook().size() : size_t(0), wsEnd,
                    wsBefore);
    }
    CHECK(WorkingSetMb() < 1024.0);
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m14_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestSyntheticRpgParsing(tempDir);
    PhysicsWorld::InitializeJolt();
    TestRpgFormulasAndMagic(tempDir);
    TestGameSessionRpgAndDialogue(tempDir);
    TestRealMorrowindRpgSmoke();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
