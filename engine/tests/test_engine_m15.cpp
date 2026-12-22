// Standalone M15 test (no QtTest): TES3 item weight/value, CONT NPCO/CNDT, equipped slots,
// encumbrance, container loot state, barter pricing/gold transfer, fast travel, crime/bounty,
// save/load round-trip with legacy fallback, and conditional licensed Morrowind smoke coverage.
#include "game/EconomySystem.hpp"
#include "game/GameSession.hpp"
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

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z, const std::string &owner = {})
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
    if (!owner.empty())
        AddZStringSub(ref, "ANAM", owner);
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

constexpr int kAllItemsServices = 0x27ff; // all NPC_ merchant trade flags

void AddSimpleObject(Bytes &esm, const char *type, const std::string &id, const std::string &name,
                     const std::string &model, const Bytes *dataTag = nullptr, const char *dataName = nullptr)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", id);
    AddZStringSub(payload, "FNAM", name);
    if (!model.empty())
        AddZStringSub(payload, "MODL", model);
    if (dataTag != nullptr && dataName != nullptr)
        AddTes3Sub(payload, dataName, *dataTag);
    AddTes3Record(esm, type, payload);
}

void AddNpcRecord(Bytes &esm, const std::string &id, const std::string &name, int disposition, int gold,
                  int services, const std::vector<std::pair<int, std::string>> &items = {},
                  const std::vector<std::pair<std::string, std::string>> &dests = {},
                  const std::string &faction = {})
{
    Bytes payload;
    AddZStringSub(payload, "NAME", id);
    AddZStringSub(payload, "FNAM", name);
    if (!faction.empty())
        AddZStringSub(payload, "ANAM", faction);
    Bytes npdt;
    npdt.U16(5);
    npdt.Zeros(42);
    npdt.U8(static_cast<uint8_t>(disposition));
    npdt.U8(0);
    npdt.U8(0);
    npdt.U8(0);
    npdt.I32(gold);
    AddTes3Sub(payload, "NPDT", npdt);
    Bytes flag;
    flag.U32(0);
    AddTes3Sub(payload, "FLAG", flag);
    Bytes aidt;
    aidt.U16(30);
    aidt.U8(30);
    aidt.U8(30);
    aidt.U8(30);
    aidt.Zeros(3);
    aidt.I32(services);
    AddTes3Sub(payload, "AIDT", aidt);
    for (const auto &item : items) {
        Bytes npco;
        npco.I32(item.first);
        Bytes idBytes(32, 0);
        const size_t len = std::min<size_t>(item.second.size(), 31);
        std::memcpy(idBytes.b.data(), item.second.data(), len);
        npco.Append(idBytes);
        AddTes3Sub(payload, "NPCO", npco);
    }
    for (const auto &dest : dests) {
        Bytes dodt;
        for (int i = 0; i < 6; ++i)
            dodt.F32(0.0f);
        AddTes3Sub(payload, "DODT", dodt);
        if (!dest.second.empty())
            AddZStringSub(payload, "DNAM", dest.second);
    }
    AddTes3Record(esm, "NPC_", payload);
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

Bytes BuildM15Esm()
{
    Bytes esm;
    AppendTes3Header(esm);

    AddSimpleObject(esm, "STAT", "FloorStat", "Floor", "meshes\\test\\floor.nif");

    {
        Bytes wpdt;
        wpdt.F32(8.0f);  // weight
        wpdt.I32(120);   // value
        wpdt.U16(1);     // long blade one hand
        wpdt.U16(600);   // health
        wpdt.F32(1.5f);  // speed
        wpdt.F32(1.0f);  // reach
        wpdt.U16(0);     // enchant
        wpdt.U8(5);
        wpdt.U8(20);     // chop
        wpdt.U8(4);
        wpdt.U8(18);     // slash
        wpdt.U8(2);
        wpdt.U8(10);     // thrust
        wpdt.I32(0);
        AddSimpleObject(esm, "WEAP", "TestSword", "Test Sword", "meshes\\test\\floor.nif", &wpdt, "WPDT");
    }
    auto addArmor = [&](const std::string &id, const std::string &name, int type, float weight, int value,
                        int health, int rating) {
        Bytes aodt;
        aodt.I32(type);
        aodt.F32(weight);
        aodt.I32(value);
        aodt.I32(health);
        aodt.I32(0);
        aodt.I32(rating);
        AddSimpleObject(esm, "ARMO", id, name, "meshes\\test\\floor.nif", &aodt, "AODT");
    };
    addArmor("TestCuirass", "Test Cuirass", 1, 25.0f, 200, 400, 50);
    addArmor("TestHelmet", "Test Helmet", 0, 5.0f, 80, 150, 20);
    addArmor("TestHelmetB", "Test Helmet B", 0, 4.0f, 90, 160, 22);
    addArmor("TestShield", "Test Shield", 8, 8.0f, 50, 200, 15);

    auto addCloth = [&](const std::string &id, const std::string &name, int type, float weight, int value) {
        Bytes ctdt;
        ctdt.I32(type);
        ctdt.F32(weight);
        ctdt.U16(static_cast<uint16_t>(value));
        ctdt.U16(0);
        AddSimpleObject(esm, "CLOT", id, name, "meshes\\test\\floor.nif", &ctdt, "CTDT");
    };
    addCloth("TestRobe", "Test Robe", 4, 2.0f, 30);
    addCloth("TestRing", "Test Ring", 8, 0.1f, 100);

    {
        Bytes mcdt;
        mcdt.F32(1.5f);
        mcdt.I32(5);
        mcdt.I32(0);
        AddSimpleObject(esm, "MISC", "TestMug", "Test Mug", "meshes\\test\\floor.nif", &mcdt, "MCDT");
    }
    {
        Bytes mcdt;
        mcdt.F32(1.0f);
        mcdt.I32(10000);
        mcdt.I32(0);
        AddSimpleObject(esm, "MISC", "TestGoldBar", "Gold Bar", "meshes\\test\\floor.nif", &mcdt, "MCDT");
    }
    {
        Bytes bkdt;
        bkdt.F32(2.0f);
        bkdt.I32(25);
        bkdt.I32(0);
        bkdt.I32(-1);
        bkdt.I32(0);
        AddSimpleObject(esm, "BOOK", "TestBook", "Test Book", "meshes\\test\\floor.nif", &bkdt, "BKDT");
    }
    {
        Bytes irdt;
        irdt.F32(0.2f);
        irdt.I32(10);
        irdt.Zeros(48);
        AddSimpleObject(esm, "INGR", "TestHerb", "Test Herb", "meshes\\test\\floor.nif", &irdt, "IRDT");
    }
    {
        Bytes aldt;
        aldt.F32(0.5f);
        aldt.I32(20);
        aldt.I32(0);
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestPotion");
        AddZStringSub(payload, "FNAM", "Test Potion");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Sub(payload, "ALDT", aldt);
        AddEnam(payload, 75, -1, -1, 0, 0, 0, 10, 10);
        AddTes3Record(esm, "ALCH", payload);
    }
    {
        Bytes lkdt;
        lkdt.F32(0.1f);
        lkdt.I32(5);
        lkdt.F32(1.5f);
        lkdt.I32(10);
        AddSimpleObject(esm, "LOCK", "TestLockpick", "Test Lockpick", "meshes\\test\\floor.nif", &lkdt, "LKDT");
    }
    {
        Bytes pbdt;
        pbdt.F32(0.1f);
        pbdt.I32(5);
        pbdt.F32(1.5f);
        pbdt.I32(10);
        AddSimpleObject(esm, "PROB", "TestProbe", "Test Probe", "meshes\\test\\floor.nif", &pbdt, "PBDT");
    }
    {
        Bytes ridt;
        ridt.F32(1.0f);
        ridt.I32(10);
        ridt.I32(20);
        ridt.F32(1.0f);
        AddSimpleObject(esm, "REPA", "TestRepair", "Test Repair", "meshes\\test\\floor.nif", &ridt, "RIDT");
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestChest");
        AddZStringSub(payload, "FNAM", "Test Chest");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes cndt;
        cndt.F32(50.0f);
        AddTes3Sub(payload, "CNDT", cndt);
        Bytes flag;
        flag.I32(8);
        AddTes3Sub(payload, "FLAG", flag);
        auto addNpco = [&](int count, const std::string &item) {
            Bytes npco;
            npco.I32(count);
            Bytes idBytes(32, 0);
            std::memcpy(idBytes.b.data(), item.data(), std::min<size_t>(31, item.size()));
            npco.Append(idBytes);
            AddTes3Sub(payload, "NPCO", npco);
        };
        addNpco(2, "TestPotion");
        addNpco(1, "TestBook");
        addNpco(1, "TestMug");
        AddTes3Record(esm, "CONT", payload);
    }

    AddNpcRecord(esm, "TestMerchant", "Test Merchant", 60, 500, kAllItemsServices,
                 {{1, "TestHelmet"}, {2, "TestPotion"}});
    AddNpcRecord(esm, "TestTravel", "Test Traveler", 50, 0, 0, {}, {{"DODT", "DestCell"}});
    AddNpcRecord(esm, "TestGuard", "Guard", 50, 0, 0, {}, {}, "Imperial Guard");
    AddNpcRecord(esm, "DestNpc", "Destination NPC", 50, 0, 0);

    // Greeting shared by all NPCs.
    {
        Bytes dpayload;
        AddZStringSub(dpayload, "NAME", "Greeting");
        Bytes data;
        data.U8(2);
        AddTes3Sub(dpayload, "DATA", data);
        AddTes3Record(esm, "DIAL", dpayload);

        Bytes payload;
        AddZStringSub(payload, "INAM", "greet_any");
        AddZStringSub(payload, "PNAM", "");
        AddZStringSub(payload, "NNAM", "");
        Bytes infoData;
        infoData.I32(0);
        infoData.I32(0);
        infoData.U8(static_cast<uint8_t>(-1));
        infoData.U8(static_cast<uint8_t>(-1));
        infoData.U8(static_cast<uint8_t>(-1));
        infoData.U8(0);
        AddTes3Sub(payload, "DATA", infoData);
        AddZStringSub(payload, "NAME", "Greetings, %PCName.");
        AddTes3Record(esm, "INFO", payload);
    }

    AddTes3CellRecord(esm, "StartCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3Ref(2, "TestMerchant", 100, 0, 0),
                       MakeTes3Ref(3, "TestTravel", 600, 0, 0), MakeTes3Ref(4, "TestGuard", 1100, 0, 0),
                       MakeTes3Ref(5, "TestChest", 1600, 0, 0),
                       MakeTes3Ref(6, "TestPotion", 2100, 0, 0, "owner_npc")});
    AddTes3CellRecord(esm, "DestCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "FloorStat", 0, 0, 0), MakeTes3Ref(2, "DestNpc", 100, 0, 0)});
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

Vec3 FindInstancePosition(const GameSession &session, const std::string &baseEditorId)
{
    for (const GameInstance &inst : session.World().cell.instances) {
        if (session.World().IsInActiveCell(inst) && inst.baseEditorId == baseEditorId)
            return inst.position;
    }
    return {};
}

// ---- Tests --------------------------------------------------------------------

void TestSyntheticParsing(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "m15_synth";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));
    const Bytes esm = BuildM15Esm();
    const std::filesystem::path esmPath = dataDir / "m15.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::Parse(esm.b.data(), esm.b.size(), plugin, error));
    if (!error.empty())
        std::fprintf(stderr, "synthetic M15 parse error: %s\n", error.c_str());

    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    CHECK(error.empty());

    const EsmObject *sword = plugin.FindObjectByEditorId("TestSword");
    CHECK(sword != nullptr && sword->type == "WEAP");
    if (sword != nullptr) {
        CHECK_NEAR(EconomySystem::ObjectWeight(*sword), 8.0f, 1e-5);
        CHECK(EconomySystem::ObjectValue(*sword) == 120);
    }
    const EsmObject *cuirass = plugin.FindObjectByEditorId("TestCuirass");
    CHECK(cuirass != nullptr && cuirass->type == "ARMO");
    if (cuirass != nullptr) {
        CHECK_NEAR(EconomySystem::ObjectWeight(*cuirass), 25.0f, 1e-5);
        CHECK(EconomySystem::ObjectValue(*cuirass) == 200);
        CHECK(EconomySystem::SlotForObject(cuirass, "ARMO") == "cuirass");
    }
    const EsmObject *helmet = plugin.FindObjectByEditorId("TestHelmet");
    CHECK(helmet != nullptr && EconomySystem::SlotForObject(helmet, "ARMO") == "helm");
    const EsmObject *shield = plugin.FindObjectByEditorId("TestShield");
    CHECK(shield != nullptr && EconomySystem::SlotForObject(shield, "ARMO") == "shield");
    const EsmObject *robe = plugin.FindObjectByEditorId("TestRobe");
    CHECK(robe != nullptr && robe->type == "CLOT" && robe->item.present);
    if (robe != nullptr) {
        CHECK(robe->item.type == 4 && EconomySystem::SlotForObject(robe, "CLOT") == "robe");
        CHECK_NEAR(robe->item.weight, 2.0f, 1e-5);
        CHECK(robe->item.value == 30);
    }
    const EsmObject *ring = plugin.FindObjectByEditorId("TestRing");
    CHECK(ring != nullptr && ring->type == "CLOT" && EconomySystem::SlotForObject(ring, "CLOT") == "ring");
    CHECK(ring != nullptr && ring->item.value == 100);
    const EsmObject *mug = plugin.FindObjectByEditorId("TestMug");
    CHECK(mug != nullptr && mug->type == "MISC" && mug->item.present);
    if (mug != nullptr) {
        CHECK_NEAR(mug->item.weight, 1.5f, 1e-5);
        CHECK(mug->item.value == 5);
    }
    const EsmObject *book = plugin.FindObjectByEditorId("TestBook");
    CHECK(book != nullptr && book->type == "BOOK" && book->item.present);
    if (book != nullptr) {
        CHECK_NEAR(book->item.weight, 2.0f, 1e-5);
        CHECK(book->item.value == 25);
    }
    const EsmObject *herb = plugin.FindObjectByEditorId("TestHerb");
    CHECK(herb != nullptr && herb->type == "INGR" && herb->item.present);
    if (herb != nullptr) {
        CHECK_NEAR(herb->item.weight, 0.2f, 1e-5);
        CHECK(herb->item.value == 10);
    }
    const EsmObject *potion = plugin.FindObjectByEditorId("TestPotion");
    CHECK(potion != nullptr && potion->type == "ALCH" && potion->item.present);
    if (potion != nullptr) {
        CHECK_NEAR(potion->item.weight, 0.5f, 1e-5);
        CHECK(potion->item.value == 20);
        CHECK(potion->potion.effects.size() == 1);
    }
    const EsmObject *lockpick = plugin.FindObjectByEditorId("TestLockpick");
    CHECK(lockpick != nullptr && lockpick->type == "LOCK");
    if (lockpick != nullptr) {
        CHECK_NEAR(lockpick->item.weight, 0.1f, 1e-5);
        CHECK(lockpick->item.value == 5);
        CHECK_NEAR(lockpick->item.quality, 1.5f, 1e-5);
        CHECK(lockpick->item.uses == 10);
    }
    const EsmObject *probe = plugin.FindObjectByEditorId("TestProbe");
    CHECK(probe != nullptr && probe->type == "PROB");
    if (probe != nullptr) {
        CHECK_NEAR(probe->item.weight, 0.1f, 1e-5);
        CHECK(probe->item.value == 5);
    }
    const EsmObject *repair = plugin.FindObjectByEditorId("TestRepair");
    CHECK(repair != nullptr && repair->type == "REPA");
    if (repair != nullptr) {
        CHECK_NEAR(repair->item.weight, 1.0f, 1e-5);
        CHECK(repair->item.value == 10);
        CHECK(repair->item.uses == 20);
    }

    const EsmObject *chest = plugin.FindObjectByEditorId("TestChest");
    CHECK(chest != nullptr && chest->type == "CONT" && chest->container.present);
    if (chest != nullptr) {
        CHECK(chest->fullName == "Test Chest");
        CHECK_NEAR(chest->container.maxWeight, 50.0f, 1e-5);
        CHECK(chest->container.flags == 8);
        CHECK(chest->inventory.size() == 3);
        if (chest->inventory.size() == 3) {
            CHECK(chest->inventory[0].count == 2 && chest->inventory[0].itemEditorId == "TestPotion");
            CHECK(chest->inventory[1].count == 1 && chest->inventory[1].itemEditorId == "TestBook");
            CHECK(chest->inventory[2].count == 1 && chest->inventory[2].itemEditorId == "TestMug");
        }
    }

    const EsmObject *merchant = plugin.FindObjectByEditorId("TestMerchant");
    CHECK(merchant != nullptr && merchant->type == "NPC_");
    if (merchant != nullptr) {
        CHECK(merchant->aiData.present);
        CHECK(merchant->aiData.services == kAllItemsServices);
        CHECK(EconomySystem::IsMerchant(merchant->aiData.services));
        CHECK(merchant->npcGold == 500);
        CHECK(merchant->npcDisposition == 60);
        CHECK(merchant->aiData.hello == 30 && merchant->aiData.fight == 30 && merchant->aiData.flee == 30 &&
              merchant->aiData.alarm == 30);
    }
    const EsmObject *travel = plugin.FindObjectByEditorId("TestTravel");
    CHECK(travel != nullptr && travel->type == "NPC_");
    if (travel != nullptr) {
        CHECK(travel->transport.size() == 1);
        if (travel->transport.size() == 1) {
            CHECK(travel->transport[0].cellName == "DestCell");
            CHECK_NEAR(travel->transport[0].position.x, 0.0f, 1e-5);
        }
        CHECK(EconomySystem::HasTravelService(*travel));
    }
    const EsmObject *guard = plugin.FindObjectByEditorId("TestGuard");
    CHECK(guard != nullptr && guard->factionEditorId == "Imperial Guard");
    const EsmCell *startCell = plugin.FindCell("StartCell");
    CHECK(startCell != nullptr && startCell->refs.size() == 6);
    if (startCell != nullptr && startCell->refs.size() == 6) {
        CHECK(startCell->refs[5].baseEditorId == "TestPotion");
        CHECK(startCell->refs[5].ownerEditorId == "owner_npc");
    }

    // Truncated item/service/container subrecords are rejected cleanly.
    {
        Bytes shortData;
        AddZStringSub(shortData, "NAME", "Bad");
        Bytes bad8(8, 0);
        AddTes3Sub(shortData, "MCDT", bad8);
        CHECK(!ParseSingleObject("MISC", shortData));
        Bytes badBk;
        AddZStringSub(badBk, "NAME", "Bad");
        AddTes3Sub(badBk, "BKDT", bad8);
        CHECK(!ParseSingleObject("BOOK", badBk));
        Bytes badIng;
        AddZStringSub(badIng, "NAME", "Bad");
        AddTes3Sub(badIng, "IRDT", Bytes(4, 0));
        CHECK(!ParseSingleObject("INGR", badIng));
        Bytes badAlch;
        AddZStringSub(badAlch, "NAME", "Bad");
        AddTes3Sub(badAlch, "ALDT", bad8);
        CHECK(!ParseSingleObject("ALCH", badAlch));
        Bytes badClot;
        AddZStringSub(badClot, "NAME", "Bad");
        AddTes3Sub(badClot, "CTDT", bad8);
        CHECK(!ParseSingleObject("CLOT", badClot));
        Bytes badLock;
        AddZStringSub(badLock, "NAME", "Bad");
        AddTes3Sub(badLock, "LKDT", bad8);
        CHECK(!ParseSingleObject("LOCK", badLock));
        Bytes badProb;
        AddZStringSub(badProb, "NAME", "Bad");
        AddTes3Sub(badProb, "PBDT", bad8);
        CHECK(!ParseSingleObject("PROB", badProb));
        Bytes badRepa;
        AddZStringSub(badRepa, "NAME", "Bad");
        AddTes3Sub(badRepa, "RIDT", bad8);
        CHECK(!ParseSingleObject("REPA", badRepa));
        Bytes badCont;
        AddZStringSub(badCont, "NAME", "Bad");
        AddTes3Sub(badCont, "CNDT", Bytes(2, 0));
        CHECK(!ParseSingleObject("CONT", badCont));
        Bytes badAidt;
        AddZStringSub(badAidt, "NAME", "Bad");
        AddTes3Sub(badAidt, "AIDT", Bytes(6, 0));
        CHECK(!ParseSingleObject("NPC_", badAidt));
        Bytes badNpdt;
        AddZStringSub(badNpdt, "NAME", "Bad");
        AddTes3Sub(badNpdt, "NPDT", Bytes(20, 0));
        CHECK(!ParseSingleObject("NPC_", badNpdt));
        Bytes badDodt;
        AddZStringSub(badDodt, "NAME", "Bad");
        AddTes3Sub(badDodt, "DODT", Bytes(12, 0));
        CHECK(!ParseSingleObject("NPC_", badDodt));
    }

    // Pure barter pricing checks.
    BarterContext ctx;
    CHECK(EconomySystem::BuyPrice(100, ctx) == 100);
    CHECK(EconomySystem::SellPrice(100, ctx) == 50);
    ctx.disposition = 80;
    CHECK(EconomySystem::BuyPrice(100, ctx) == 85);
    CHECK(EconomySystem::SellPrice(100, ctx) == 65);
    ctx = BarterContext{};
    ctx.mercantile = 20;
    CHECK(EconomySystem::BuyPrice(100, ctx) == 90);
    CHECK(EconomySystem::SellPrice(100, ctx) == 60);
    CHECK(EconomySystem::BuyPrice(0, ctx) == 0);
    CHECK(EconomySystem::SellPrice(0, ctx) == 0);
    CHECK(EconomySystem::IsMerchant(kAllItemsServices));
    CHECK(EconomySystem::MerchantTradesType(kAllItemsServices, "ALCH"));
    CHECK(!EconomySystem::MerchantTradesType(EconomyService::kPotions, "WEAP"));
    CHECK(EconomySystem::HasRepairService(EconomyService::kRepair));

    std::printf("Synthetic M15 records: items(MISC/BOOK/INGR/ALCH/LOCK/PROB/REPA/CLOT/WEAP/ARMO)=ok CONT(inv=%zu maxW=%.0f) "
                "NPC(services=0x%x gold=%d transport=%zu) truncation=rejected barterPrice=ok\n",
                chest ? chest->inventory.size() : 0, chest ? chest->container.maxWeight : 0.0f,
                merchant ? merchant->aiData.services : 0, merchant ? merchant->npcGold : 0,
                travel ? travel->transport.size() : 0);
}

void TestInventoryContainersBarterTravel(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "m15_synth";
    const std::filesystem::path esmPath = dataDir / "m15.esm";

    GameSession session;
    std::string error;
    CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
    if (!session.IsInitialized()) {
        std::fprintf(stderr, "M15 session init error: %s\n", error.c_str());
        return;
    }
    CHECK(session.Npcs().size() == 3);
    CHECK_NEAR(session.ItemWeight("TestSword"), 8.0f, 1e-4);
    CHECK(session.ItemValue("TestSword") == 120);
    CHECK_NEAR(session.ItemWeight("TestPotion"), 0.5f, 1e-4);
    CHECK(session.ItemValue("TestPotion") == 20);
    CHECK_NEAR(session.CurrentWeight(), 0.0f, 1e-4);
    CHECK_NEAR(session.MaxEncumbrance(), 200.0f, 1e-4); // default Strength 40 * 5

    // Equip slots, swap, unequip and encumbrance.
    CHECK(session.AddItem("TestSword", 1, "WEAP"));
    CHECK(session.Equipped("weapon") == "TestSword");
    CHECK(session.Equipped("WEAP") == "TestSword");
    CHECK(session.AddItem("TestHelmet", 1, "ARMO"));
    CHECK(session.Equipped("helm") == "TestHelmet");
    CHECK(session.Equipped("ARMO") == "TestHelmet");
    CHECK(session.AddItem("TestHelmetB", 1, "ARMO"));
    CHECK(session.Equipped("helm") == "TestHelmet"); // occupied slot is not auto-swapped
    CHECK(session.Equip("TestHelmetB"));
    CHECK(session.Equipped("helm") == "TestHelmetB");
    CHECK(session.Unequip("helm"));
    CHECK(session.Equipped("helm").empty());
    CHECK(session.Equip("TestHelmet"));
    CHECK(!session.Equip("TestMug"));
    CHECK(session.AddItem("TestRing", 1, "CLOT"));
    CHECK(session.Equipped("ring") == "TestRing");
    CHECK(session.AddItem("TestRobe", 1, "CLOT"));
    CHECK(session.Equipped("robe") == "TestRobe");
    CHECK(session.AddItem("TestShield", 1, "ARMO"));
    CHECK(session.Equip("TestShield"));
    CHECK(session.Equipped("shield") == "TestShield");
    // Weight is carried weight (equipped items still count).
    CHECK_NEAR(session.CurrentWeight(), 8.0f + 5.0f + 4.0f + 0.1f + 2.0f + 8.0f, 1e-4);
    CHECK(session.Unequip("ring"));
    CHECK(session.Equipped("ring").empty());
    CHECK(session.ItemCount("TestRing") == 1);
    CHECK(session.Equip("TestRing"));
    CHECK(session.RemoveItem("TestHelmetB", 1));
    CHECK_NEAR(session.CurrentWeight(), 8.0f + 5.0f + 0.1f + 2.0f + 8.0f, 1e-4);
    CHECK(session.Equipped("helm") == "TestHelmet");

    // Container loot: open, partial take, leave one item, close/reopen.
    const Vec3 chestPos = FindInstancePosition(session, "TestChest");
    session.SetPlayerPosition(chestPos);
    CHECK(session.Interact());
    CHECK(session.OpenContainer().active);
    CHECK(session.OpenContainer().name == "Test Chest");
    CHECK_NEAR(session.OpenContainer().maxWeight, 50.0f, 1e-4);
    const std::string chestRef = session.OpenContainer().refEditorId;
    CHECK(!chestRef.empty());
    CHECK(session.IsContainerOpened(chestRef));
    CHECK(session.OpenContainer().items.size() == 3);
    CHECK(session.OpenContainer().items.at("TestPotion") == 2);
    CHECK(session.OpenContainer().items.at("TestBook") == 1);
    CHECK(session.OpenContainer().items.at("TestMug") == 1);
    CHECK(session.ItemCount("TestPotion") == 0);
    CHECK(session.TakeContainerItem("TestPotion", 1));
    CHECK(session.ItemCount("TestPotion") == 1);
    CHECK(session.OpenContainer().items.at("TestPotion") == 1);
    CHECK(session.TakeContainerItem("TestPotion", 1));
    CHECK(session.ItemCount("TestPotion") == 2);
    CHECK(session.OpenContainer().items.count("TestPotion") == 0);
    CHECK(!session.TakeContainerItem("TestBook", 2, &error));
    CHECK(!error.empty());
    CHECK(session.TakeContainerItem("TestBook", 1));
    CHECK(session.ItemCount("TestBook") == 1);
    CHECK(session.OpenContainer().items.size() == 1);
    CHECK(session.OpenContainer().items.at("TestMug") == 1);
    CHECK(session.CloseContainer());
    CHECK(!session.OpenContainer().active);
    CHECK(session.Interact()); // reopen
    CHECK(session.OpenContainer().active);
    CHECK(session.OpenContainer().refEditorId == chestRef);
    CHECK(session.OpenContainer().items.size() == 1);
    CHECK(session.OpenContainer().items.at("TestMug") == 1);
    CHECK(session.Interact()); // E closes loot panel
    CHECK(!session.OpenContainer().active);

    // Merchant dialogue / barter pricing and transfers.
    const Vec3 merchantPos = FindInstancePosition(session, "TestMerchant");
    session.SetPlayerPosition(merchantPos);
    CHECK(session.Interact());
    CHECK(session.Dialogue().active);
    CHECK(session.Dialogue().npcName == "Test Merchant");
    CHECK(session.DialogueCanBarter());
    CHECK(!session.DialogueHasTravel());
    CHECK(!session.DialogueIsGuard());
    CHECK(session.MerchantGold() == 500);
    CHECK(session.MerchantStock().size() == 2);
    CHECK(session.MerchantStock().at("TestHelmet") == 1);
    CHECK(session.MerchantStock().at("TestPotion") == 2);
    session.SetPlayerGold(1000);
    session.Character().skills[RpgSkillMercantile] = 20.0f;
    session.Character().attributes[RpgAttrLuck] = 40.0f;
    session.Character().attributes[RpgAttrPersonality] = 40.0f;
    // Pin live merchant stats so the expected EconomySystem price is deterministic.
    {
        const std::string merchantRef = session.Dialogue().npcRefEditorId;
        CHECK(session.ExecuteScriptSource("\"" + merchantRef + "\"->SetDisposition 60\n\"" + merchantRef +
                                              "\"->SetMercantile 0\n\"" + merchantRef + "\"->SetPersonality 40\n\"" +
                                              merchantRef + "\"->SetLuck 40\n\"" + merchantRef +
                                              "\"->SetFatigue 100\n"));
    }
    BarterContext ctx;
    ctx.disposition = 60;
    ctx.mercantile = 20;
    ctx.luck = 40;
    ctx.personality = 40;
    ctx.fatigueTerm = RpgSystem::FatigueTerm(session.Stats().stamina, session.Stats().maxStamina);
    ctx.merchantMercantile = 0;
    ctx.merchantLuck = 40;
    ctx.merchantPersonality = 40;
    ctx.merchantFatigueTerm = RpgSystem::FatigueTerm(100.0f, 100.0f);
    const int potionBuyPrice = EconomySystem::BuyPrice(20, ctx);
    CHECK(potionBuyPrice > 0);
    CHECK(session.DialogueBuyPrice("TestPotion") == potionBuyPrice);
    CHECK(session.DialogueBuyPrice("TestSword") == -1); // not in merchant stock
    const int potionsBeforeBuy = session.ItemCount("TestPotion");
    CHECK(session.BuyFromMerchant("TestPotion", 1));
    CHECK(session.PlayerGold() == 1000 - potionBuyPrice);
    CHECK(session.MerchantGold() == 500 + potionBuyPrice);
    CHECK(session.MerchantStock().at("TestPotion") == 1);
    CHECK(session.ItemCount("TestPotion") == potionsBeforeBuy + 1);

    const int goldBeforeFail = session.PlayerGold();
    const int potionsBeforeFail = session.ItemCount("TestPotion");
    session.SetPlayerGold(potionBuyPrice - 1);
    error.clear();
    CHECK(!session.BuyFromMerchant("TestPotion", 1, &error));
    CHECK(!error.empty());
    CHECK(session.ItemCount("TestPotion") == potionsBeforeFail);
    CHECK(session.MerchantStock().at("TestPotion") == 1);
    CHECK(session.PlayerGold() == potionBuyPrice - 1);
    session.SetPlayerGold(goldBeforeFail);

    CHECK(session.AddItem("TestRing", 1, "CLOT"));
    const int ringSellPrice = EconomySystem::SellPrice(100, ctx);
    CHECK(ringSellPrice > 0);
    CHECK(session.DialogueSellPrice("TestRing") == ringSellPrice);
    const int playerGoldBeforeSell = session.PlayerGold();
    const int merchantGoldBeforeSell = session.MerchantGold();
    const int ringsBefore = session.ItemCount("TestRing");
    CHECK(session.SellToMerchant("TestRing", 1));
    CHECK(session.ItemCount("TestRing") == ringsBefore - 1);
    CHECK(session.PlayerGold() == playerGoldBeforeSell + ringSellPrice);
    CHECK(session.MerchantGold() == merchantGoldBeforeSell - ringSellPrice);
    CHECK(session.MerchantStock().at("TestRing") == 1);

    CHECK(session.AddItem("TestGoldBar", 1, "MISC"));
    const int playerGoldBeforeAffordFail = session.PlayerGold();
    const int merchantGoldBeforeAffordFail = session.MerchantGold();
    error.clear();
    CHECK(!session.SellToMerchant("TestGoldBar", 1, &error));
    CHECK(!error.empty());
    CHECK(session.ItemCount("TestGoldBar") == 1);
    CHECK(session.PlayerGold() == playerGoldBeforeAffordFail);
    CHECK(session.MerchantGold() == merchantGoldBeforeAffordFail);
    CHECK(session.EndDialogue());

    // Fast travel unloads the old cell and loads the destination cleanly.
    const Vec3 travelPos = FindInstancePosition(session, "TestTravel");
    session.SetPlayerPosition(travelPos);
    CHECK(session.Interact());
    CHECK(session.Dialogue().active);
    CHECK(session.Dialogue().npcName == "Test Traveler");
    CHECK(session.DialogueHasTravel());
    CHECK(!session.DialogueCanBarter());
    CHECK(session.TravelDestinations().size() == 1);
    CHECK(session.TravelDestinations()[0] == "DestCell");
    const uint64_t revBefore = session.WorldRevision();
    error.clear();
    CHECK(!session.TravelToDestination("NoSuchPlace", &error));
    CHECK(!error.empty());
    CHECK(session.CellEditorId() == "StartCell");
    session.SetPlayerGold(0);
    error.clear();
    CHECK(!session.TravelToDestination("DestCell", &error));
    CHECK(error.find("gold") != std::string::npos);
    session.SetPlayerGold(5000);
    const int travelFare = session.TravelCost("DestCell");
    const float travelHours = session.TravelHours("DestCell");
    CHECK(travelFare > 0);
    CHECK(travelHours > 0.0f);
    const float hourBeforeTravel = session.GameHour();
    error.clear();
    CHECK(session.TravelToDestination("DestCell", &error));
    CHECK(error.empty());
    CHECK(session.PlayerGold() == 5000 - travelFare);
    CHECK_NEAR(session.GameHour(), hourBeforeTravel + travelHours, 0.05f);
    CHECK(session.CellEditorId() == "DestCell");
    CHECK(session.World().cell.editorId == "DestCell");
    CHECK(session.WorldRevision() > revBefore);
    CHECK(session.Npcs().size() == 1);
    if (!session.Npcs().empty())
        CHECK(session.Npcs()[0].baseEditorId == "DestNpc");
    CHECK(!session.Dialogue().active);
    CHECK(!session.OpenContainer().active);
    const Vec3 landed = session.PlayerPosition();
    CHECK(std::isfinite(landed.x) && std::isfinite(landed.y) && std::isfinite(landed.z));

    std::printf("M15 inventory/containers: weight=%.1f/%.0f slots=ok swap=ok container=%s remaining=1 "
                "barter(buy=%d sell=%d) gold=%d travel=DestCell npcs=%zu\n",
                session.CurrentWeight(), session.MaxEncumbrance(), chestRef.c_str(), potionBuyPrice,
                ringSellPrice, session.PlayerGold(), session.Npcs().size());
}

void TestCrimeBountyAndSaveLoad(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "m15_synth";
    const std::filesystem::path esmPath = dataDir / "m15.esm";
    const std::filesystem::path savePath = tempDir / "m15_save.json";
    const std::filesystem::path legacyPath = tempDir / "m15_legacy.json";
    const std::filesystem::path badPath = tempDir / "m15_bad.json";

    // Crime/bounty via witnessed theft + assault, pay bounty and resist arrest in guard dialogue.
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        if (!session.IsInitialized())
            return;
        session.SetPlayerGold(100);

        const Vec3 pickupPos = FindInstancePosition(session, "TestPotion");
        session.SetPlayerPosition(pickupPos);
        CHECK(session.Interact()); // owned TestPotion pickup; Guard within witness range
        CHECK(session.ItemCount("TestPotion") == 1);
        CHECK(session.Bounty() == 20);
        bool sawBountyNote = false;
        for (const std::string &note : session.Notifications()) {
            if (ContainsCI(note, "Bounty +20"))
                sawBountyNote = true;
        }
        CHECK(sawBountyNote);

        const Vec3 merchantPos = FindInstancePosition(session, "TestMerchant");
        session.SetPlayerPosition({merchantPos.x, merchantPos.y, merchantPos.z + 1.5f});
        session.SetPlayerAim(0.0f, 0.0f);
        CHECK(session.MeleeAttack());
        CHECK(session.Bounty() == 60); // +40 assault, witnessed by victim + nearby guard
        session.Update(0.5f);

        const Vec3 guardPos = FindInstancePosition(session, "TestGuard");
        session.SetPlayerPosition({guardPos.x, guardPos.y, guardPos.z + 0.3f});
        CHECK(session.Interact());
        CHECK(session.Dialogue().active);
        CHECK(session.DialogueIsGuard());
        CHECK(session.Bounty() == 60);
        CHECK(session.PayBounty(&error));
        CHECK(error.empty());
        CHECK(session.Bounty() == 0);
        CHECK(session.PlayerGold() == 40);
        CHECK(!session.PayBounty(&error));
        CHECK(!error.empty());
        CHECK(session.EndDialogue());

        // Assault the travel NPC (guard within range) then resist arrest in guard dialogue.
        const Vec3 travelPos = FindInstancePosition(session, "TestTravel");
        session.SetPlayerPosition({travelPos.x, travelPos.y, travelPos.z + 1.5f});
        session.SetPlayerAim(0.0f, 0.0f);
        CHECK(session.MeleeAttack());
        CHECK(session.Bounty() == 40);
        session.SetPlayerPosition({guardPos.x, guardPos.y, guardPos.z + 0.3f});
        CHECK(session.Interact());
        CHECK(session.DialogueIsGuard());
        error.clear();
        CHECK(session.ResistArrest(&error));
        CHECK(error.empty());
        CHECK(session.Dialogue().goodbye);
        CHECK(session.Bounty() == 40);
        CHECK(session.EndDialogue());
    }

    // Save/load round-trip: gold, bounty, equipment slots, inventory and partial container contents.
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
        if (!session.IsInitialized())
            return;
        session.SetPlayerGold(500);
        CHECK(session.AddItem("TestSword", 1, "WEAP"));
        CHECK(session.AddItem("TestHelmet", 1, "ARMO"));
        CHECK(session.AddItem("TestRing", 1, "CLOT"));
        const Vec3 chestPos = FindInstancePosition(session, "TestChest");
        session.SetPlayerPosition(chestPos);
        CHECK(session.Interact());
        const std::string chestRef = session.OpenContainer().refEditorId;
        CHECK(session.TakeContainerItem("TestPotion", 1));
        CHECK(session.CloseContainer());

        const Vec3 pickupPos = FindInstancePosition(session, "TestPotion");
        session.SetPlayerPosition(pickupPos);
        CHECK(session.Interact()); // witnessed theft: +20 bounty
        CHECK(session.Bounty() == 20);
        CHECK(session.PlayerGold() == 500);

        error.clear();
        CHECK(session.Save(savePath.u8string(), &error));
        CHECK(error.empty());
        const std::string savedText = ReadText(savePath);
        CHECK(savedText.find("\"gold\": 500") != std::string::npos);
        CHECK(savedText.find("\"bounty\": 20") != std::string::npos);
        CHECK(savedText.find("\"containerContents\"") != std::string::npos);
        CHECK(savedText.find("\"weapon\": \"TestSword\"") != std::string::npos);
        CHECK(savedText.find("\"helm\": \"TestHelmet\"") != std::string::npos);
        CHECK(savedText.find("\"ring\": \"TestRing\"") != std::string::npos);
        CHECK(savedText.find(chestRef) != std::string::npos);

        GameSession loader;
        CHECK(loader.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(loader.Load(savePath.u8string(), &error));
        if (!error.empty())
            std::fprintf(stderr, "M15 load error: %s\n", error.c_str());
        CHECK(error.empty());
        CHECK(loader.PlayerGold() == 500);
        CHECK(loader.Bounty() == 20);
        CHECK(loader.Equipped("weapon") == "TestSword");
        CHECK(loader.Equipped("helm") == "TestHelmet");
        CHECK(loader.Equipped("ring") == "TestRing");
        CHECK(loader.Equipped("WEAP") == "TestSword");
        CHECK(loader.ItemCount("TestSword") == 1);
        CHECK(loader.ItemCount("TestHelmet") == 1);
        CHECK(loader.ItemCount("TestRing") == 1);
        CHECK(loader.ItemCount("TestPotion") == 2); // 1 from chest + 1 owned pickup
        CHECK(loader.ItemCount("TestBook") == 0);
        CHECK(loader.ItemCount("TestMug") == 0);
        const Vec3 loadedChestPos = FindInstancePosition(loader, "TestChest");
        loader.SetPlayerPosition(loadedChestPos);
        CHECK(loader.Interact());
        CHECK(loader.OpenContainer().active);
        CHECK(loader.OpenContainer().refEditorId == chestRef);
        CHECK(loader.OpenContainer().items.size() == 3);
        CHECK(loader.OpenContainer().items.at("TestPotion") == 1);
        CHECK(loader.OpenContainer().items.at("TestBook") == 1);
        CHECK(loader.OpenContainer().items.at("TestMug") == 1);
        CHECK(loader.TakeAllContainerItems());
        CHECK(loader.OpenContainer().items.empty());
        CHECK(loader.ItemCount("TestPotion") == 3);
        CHECK(loader.ItemCount("TestBook") == 1);
        CHECK(loader.ItemCount("TestMug") == 1);
        CHECK(loader.CloseContainer());

        // Persist emptied container state too.
        error.clear();
        CHECK(loader.Save(savePath.u8string(), &error));
        GameSession emptiedLoader;
        CHECK(emptiedLoader.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(emptiedLoader.Load(savePath.u8string(), &error));
        const Vec3 emptyChestPos = FindInstancePosition(emptiedLoader, "TestChest");
        emptiedLoader.SetPlayerPosition(emptyChestPos);
        CHECK(emptiedLoader.Interact());
        CHECK(emptiedLoader.OpenContainer().active);
        CHECK(emptiedLoader.OpenContainer().items.empty());
        CHECK(emptiedLoader.CloseContainer());

        // Legacy save without gold/bounty/containerContents loads with defaults.
        std::string legacy;
        {
            std::string line;
            std::istringstream input(savedText);
            while (std::getline(input, line)) {
                if (line.rfind("  \"gold\":", 0) == 0 || line.rfind("  \"bounty\":", 0) == 0 ||
                    line.rfind("  \"containerContents\":", 0) == 0)
                    continue;
                legacy += line;
                legacy.push_back('\n');
            }
        }
        CHECK(legacy.find("\"gold\"") == std::string::npos);
        CHECK(legacy.find("\"containerContents\"") == std::string::npos);
        CHECK(WriteBytes(legacyPath, std::vector<uint8_t>(legacy.begin(), legacy.end())));
        GameSession legacyLoader;
        CHECK(legacyLoader.Initialize(esmPath.u8string(), &error, "StartCell"));
        error.clear();
        CHECK(legacyLoader.Load(legacyPath.u8string(), &error));
        CHECK(error.empty());
        CHECK(legacyLoader.PlayerGold() == 0);
        CHECK(legacyLoader.Bounty() == 0);
        CHECK(legacyLoader.Equipped("weapon") == "TestSword");
        CHECK(legacyLoader.Equipped("helm") == "TestHelmet");
        CHECK(legacyLoader.ItemCount("TestSword") == 1);
        const Vec3 legacyChestPos = FindInstancePosition(legacyLoader, "TestChest");
        legacyLoader.SetPlayerPosition(legacyChestPos);
        CHECK(legacyLoader.Interact());
        CHECK(legacyLoader.OpenContainer().active);
        // Legacy save had openedContainers but no containerContents: treated as already looted/empty.
        CHECK(legacyLoader.OpenContainer().items.empty());
        CHECK(legacyLoader.CloseContainer());

        // Malformed gold value is rejected atomically.
        std::string bad = savedText;
        const size_t goldPos = bad.find("\"gold\": 500");
        CHECK(goldPos != std::string::npos);
        if (goldPos != std::string::npos)
            bad.replace(goldPos, std::strlen("\"gold\": 500"), "\"gold\": -1");
        CHECK(WriteBytes(badPath, std::vector<uint8_t>(bad.begin(), bad.end())));
        error.clear();
        CHECK(!loader.Load(badPath.u8string(), &error));
        CHECK(!error.empty());
        CHECK(loader.PlayerGold() == 500);
        CHECK(loader.Bounty() == 20);
    }

    std::printf("M15 crime/save: theftBounty=20 assaultBounty=40 pay=cleared resist=ok save/load=ok "
                "containerContentsPersist=ok legacyFallback=ok\n");
}

void TestRealMorrowindSmoke()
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
        std::printf("Morrowind M15 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M15 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }
    const double wsBefore = WorkingSetMb();
    {
        EsmPlugin plugin;
        std::string error;
        CHECK(EsmReader::LoadFile(realEsm.u8string(), plugin, error));
        if (!error.empty()) {
            std::fprintf(stderr, "Morrowind M15 ESM error: %s\n", error.c_str());
            return;
        }
        size_t containers = 0, containersWithLoot = 0;
        size_t merchants = 0, serviceNpcs = 0, transportNpcs = 0, npcsWithGold = 0;
        size_t miscItems = 0, bookItems = 0, ingrItems = 0, alchItems = 0, clotItems = 0, lockItems = 0,
               probItems = 0, repaItems = 0;
        for (const EsmObject &obj : plugin.objects) {
            if (obj.type == "CONT" && obj.container.present) {
                ++containers;
                if (!obj.inventory.empty())
                    ++containersWithLoot;
            } else if (obj.type == "NPC_") {
                if (obj.aiData.services != 0)
                    ++serviceNpcs;
                if (EconomySystem::IsMerchant(obj.aiData.services))
                    ++merchants;
                if (!obj.transport.empty())
                    ++transportNpcs;
                if (obj.npcGold > 0)
                    ++npcsWithGold;
            } else if (obj.type == "MISC" && obj.item.present)
                ++miscItems;
            else if (obj.type == "BOOK" && obj.item.present)
                ++bookItems;
            else if (obj.type == "INGR" && obj.item.present)
                ++ingrItems;
            else if (obj.type == "ALCH" && obj.item.present)
                ++alchItems;
            else if (obj.type == "CLOT" && obj.item.present)
                ++clotItems;
            else if (obj.type == "LOCK" && obj.item.present)
                ++lockItems;
            else if (obj.type == "PROB" && obj.item.present)
                ++probItems;
            else if (obj.type == "REPA" && obj.item.present)
                ++repaItems;
        }
        CHECK(containers >= 800);
        CHECK(containersWithLoot >= 700);
        CHECK(serviceNpcs >= 500);
        CHECK(merchants >= 300);
        CHECK(transportNpcs >= 30);
        CHECK(npcsWithGold >= 300);
        CHECK(miscItems >= 400);
        CHECK(bookItems >= 500);
        CHECK(ingrItems >= 80);
        CHECK(alchItems >= 250);
        CHECK(clotItems >= 400);
        CHECK(lockItems >= 3);
        CHECK(probItems >= 3);
        CHECK(repaItems >= 3);

        const EsmObject *arrille = plugin.FindObjectByEditorId("arrille");
        CHECK(arrille != nullptr && arrille->type == "NPC_");
        if (arrille != nullptr) {
            CHECK(EconomySystem::IsMerchant(arrille->aiData.services));
            CHECK(arrille->npcGold == 800);
            CHECK(!arrille->inventory.empty());
        }
        const EsmObject *erranil = plugin.FindObjectByEditorId("erranil");
        CHECK(erranil != nullptr && erranil->transport.size() >= 2);
        if (erranil != nullptr) {
            bool hasCaldera = false;
            for (const EsmTransportDest &dest : erranil->transport) {
                if (ContainsCI(dest.cellName, "Caldera"))
                    hasCaldera = true;
            }
            CHECK(hasCaldera);
        }
        const EsmObject *barrel = plugin.FindObjectByEditorId("barrel_01");
        CHECK(barrel != nullptr && barrel->type == "CONT" && barrel->container.present);
        if (barrel != nullptr)
            CHECK_NEAR(barrel->container.maxWeight, 50.0f, 1e-4);
        const EsmObject *steelMace = plugin.FindObjectByEditorId("steel mace");
        CHECK(steelMace != nullptr && steelMace->type == "WEAP");
        if (steelMace != nullptr) {
            CHECK_NEAR(EconomySystem::ObjectWeight(*steelMace), 15.0f, 1e-4);
            CHECK(EconomySystem::ObjectValue(*steelMace) == 48);
        }

        GameSession session;
        error.clear();
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        CHECK(session.IsInitialized());
        if (session.IsInitialized()) {
            CHECK(!session.Npcs().empty());
            CHECK(session.MaxEncumbrance() > 0.0f);
            CHECK(session.PlayerGold() == 0);
            CHECK(session.Bounty() == 0);
        }
        const double wsEnd = WorkingSetMb();
        CHECK(wsEnd < 1024.0);
        std::printf("Morrowind M15 smoke: CONT=%zu lootable=%zu NPC service=%zu merchant=%zu travel=%zu gold=%zu "
                    "items(MISC=%zu BOOK=%zu INGR=%zu ALCH=%zu CLOT=%zu LOCK=%zu PROB=%zu REPA=%zu) "
                    "arrilleGold=800 ws=%.1fMB (before=%.1fMB) fatal_errors=0\n",
                    containers, containersWithLoot, serviceNpcs, merchants, transportNpcs, npcsWithGold, miscItems,
                    bookItems, ingrItems, alchItems, clotItems, lockItems, probItems, repaItems, wsEnd, wsBefore);
    }
    CHECK(WorkingSetMb() < 1024.0);
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m15_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestSyntheticParsing(tempDir);
    PhysicsWorld::InitializeJolt();
    TestInventoryContainersBarterTravel(tempDir);
    TestCrimeBountyAndSaveLoad(tempDir);
    TestRealMorrowindSmoke();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
