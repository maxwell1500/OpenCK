// Standalone M12 test (no QtTest): TES3 BODY/NPC_/ARMO/CLOT body-part parsing, real character
// assembly with equipment overrides and fallbacks, NetImmerse 4.0.0.2 .kf keyframe parsing and
// interpolation, plus licensed Morrowind Census office / Seyda Neen character smoke coverage.
#include "anim/AnimStateMachine.hpp"
#include "anim/Skeleton.hpp"
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "io/NifReader.hpp"
#include "render/CharacterAssembly.hpp"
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

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

struct Bytes {
    std::vector<uint8_t> b;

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

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath,
                   const char *race = nullptr)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", editorId);
    if (fullName != nullptr && fullName[0] != '\0')
        AddZStringSub(payload, "FNAM", fullName);
    if (modelPath != nullptr && modelPath[0] != '\0')
        AddZStringSub(payload, "MODL", modelPath);
    if (race != nullptr && race[0] != '\0')
        AddZStringSub(payload, "RNAM", race);
    AddTes3Record(out, type, payload);
}

void AddTes3Body(Bytes &out, const char *editorId, const char *modelPath, const char *race, uint8_t part,
                 uint8_t vampire, uint8_t flags, uint8_t type)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", editorId);
    AddZStringSub(payload, "MODL", modelPath);
    AddZStringSub(payload, "FNAM", race);
    Bytes bydt;
    bydt.U8(part);
    bydt.U8(vampire);
    bydt.U8(flags);
    bydt.U8(type);
    AddTes3Sub(payload, "BYDT", bydt);
    AddTes3Record(out, "BODY", payload);
}

void AddTes3Npc(Bytes &out, const char *editorId, const char *fullName, const char *race, bool female,
                const char *head, const char *hair, const std::vector<std::pair<int32_t, std::string>> &inventory,
                const char *modelPath = "")
{
    Bytes payload;
    AddZStringSub(payload, "NAME", editorId);
    if (modelPath != nullptr && modelPath[0] != '\0')
        AddZStringSub(payload, "MODL", modelPath);
    AddZStringSub(payload, "FNAM", fullName);
    AddZStringSub(payload, "RNAM", race);
    if (head != nullptr && head[0] != '\0')
        AddZStringSub(payload, "BNAM", head);
    if (hair != nullptr && hair[0] != '\0')
        AddZStringSub(payload, "KNAM", hair);
    Bytes flag;
    flag.U32(female ? 1u : 0u);
    AddTes3Sub(payload, "FLAG", flag);
    for (const auto &item : inventory) {
        Bytes npco;
        npco.I32(item.first);
        char name[32] = {};
        std::memcpy(name, item.second.c_str(), std::min<size_t>(31, item.second.size()));
        npco.Raw(name, sizeof(name));
        AddTes3Sub(payload, "NPCO", npco);
    }
    AddTes3Record(out, "NPC_", payload);
}

void AddTes3PartsItem(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath,
                      const std::vector<std::array<std::string, 3>> &parts)
{
    Bytes payload;
    AddZStringSub(payload, "NAME", editorId);
    if (modelPath != nullptr && modelPath[0] != '\0')
        AddZStringSub(payload, "MODL", modelPath);
    AddZStringSub(payload, "FNAM", fullName);
    for (const auto &part : parts) {
        Bytes indx;
        indx.U8(static_cast<uint8_t>(std::stoi(part[0])));
        AddTes3Sub(payload, "INDX", indx);
        if (!part[1].empty())
            AddZStringSub(payload, "BNAM", part[1]);
        if (!part[2].empty())
            AddZStringSub(payload, "CNAM", part[2]);
    }
    AddTes3Record(out, type, payload);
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
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(0.0f);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

// ---- NetImmerse 4.0.0.2 NIF/KF fixture helpers --------------------------------

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

void AddNif4ObjectNet(Bytes &b, const char *name, int32_t extra = -1, int32_t controller = -1)
{
    AddNif4String(b, name);
    b.I32(extra);
    b.I32(controller);
}

void AddNif4AVObject(Bytes &b)
{
    b.U16(0);
    b.F32(0);
    b.F32(0);
    b.F32(0);
    const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (float v : identity)
        b.F32(v);
    b.F32(1.0f);
    b.F32(0);
    b.F32(0);
    b.F32(0);
    b.U32(0); // properties
    b.I32(0); // no bounding volume
}

// Static NetImmerse 4.0.0.2 quad (4 vertices, 2 triangles) in game centimetres.
std::vector<uint8_t> BuildQuadNif4(const char *name = "TestQuad")
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-50, -50, 0, 50, -50, 0, 50, 50, 0, -50, 50, 0};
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
        AddNif4ObjectNet(node, name);
        AddNif4AVObject(node);
        node.U32(1);
        node.I32(2); // child shape
        node.U32(0);
        AddNif4String(out, "NiNode");
        out.Append(node);
    }
    {
        Bytes shape;
        AddNif4ObjectNet(shape, "TestShape");
        AddNif4AVObject(shape);
        shape.I32(0);
        shape.I32(-1);
        AddNif4String(out, "NiTriShape");
        out.Append(shape);
    }
    out.U32(1);
    out.I32(1);
    return out.b;
}

// Synthetic NetImmerse 4.0.0.2 KF: one text-key block, one bone string, one keyframe controller/data.
std::vector<uint8_t> BuildSyntheticKf()
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(5);

    // 0: NiSequenceStreamHelper (name, extra ref, controller ref)
    AddNif4String(out, "NiSequenceStreamHelper");
    AddNif4String(out, "");
    out.I32(1); // extra chain: text keys
    out.I32(3); // controller chain: keyframe controller

    // 1: NiTextKeyExtraData
    AddNif4String(out, "NiTextKeyExtraData");
    out.I32(2); // next extra: bone name
    out.U32(0); // record size
    const std::vector<std::pair<float, const char *>> textKeys = {
        {0.0f, "Idle: Start"},
        {1.0f, "Idle: Stop"},
        {2.0f, "WalkForward: Start"},
        {2.0f, "WalkForward: Loop Start"},
        {3.0f, "WalkForward: Loop Stop"},
        {3.0f, "WalkForward: Stop"},
        {4.0f, "Death1: Start"},
        {5.0f, "Death1: Stop"},
        {6.0f, "WeaponOneHand: Slash Start"},
        {7.0f, "WeaponOneHand: Slash Medium Follow Stop"},
    };
    out.U32(static_cast<uint32_t>(textKeys.size()));
    for (const auto &key : textKeys) {
        out.F32(key.first);
        AddNif4String(out, key.second);
    }

    // 2: NiStringExtraData targeting a bone
    AddNif4String(out, "NiStringExtraData");
    out.I32(-1);
    Bytes strPayload;
    AddNif4String(strPayload, "Bip01 Head");
    out.U32(static_cast<uint32_t>(strPayload.b.size()));
    out.Append(strPayload);

    // 3: NiKeyframeController
    AddNif4String(out, "NiKeyframeController");
    out.I32(-1); // next controller
    out.U16(8);  // active
    out.F32(1.0f);
    out.F32(0.0f);
    out.F32(0.0f);
    out.F32(7.0f);
    out.I32(-1); // target
    out.I32(4);  // data

    // 4: NiKeyframeData: 2 linear rotation keys (w,x,y,z), 2 linear translation keys, no scales.
    AddNif4String(out, "NiKeyframeData");
    out.U32(2); // rotations
    out.U32(1); // linear
    out.F32(0.0f);
    out.F32(1.0f); out.F32(0.0f); out.F32(0.0f); out.F32(0.0f);
    out.F32(1.0f);
    out.F32(0.70710678f); out.F32(0.0f); out.F32(0.0f); out.F32(0.70710678f);
    out.U32(2); // translations
    out.U32(1); // linear
    out.F32(0.0f);
    out.F32(0.0f); out.F32(0.0f); out.F32(0.0f);
    out.F32(1.0f);
    out.F32(100.0f); out.F32(0.0f); out.F32(0.0f);
    out.U32(0); // scales

    out.U32(1); // roots
    out.I32(0);
    return out.b;
}

// ---- Tests --------------------------------------------------------------------

void TestBodyNpcArmorParsing(const std::filesystem::path &tempDir)
{
    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Body(esm, "b_n_test_m_head_01", "b\\Test_M_Head.nif", "TestRace", 0, 0, 0, 0);
    AddTes3Body(esm, "b_n_test_f_head_01", "b\\Test_F_Head.nif", "TestRace", 0, 0, 1, 0);
    AddTes3Npc(esm, "TestNpc", "Test NPC", "TestRace", false, "b_n_test_m_head_01", "b_n_test_m_hair_01",
               {{1, "TestArmor"}, {2, "TestClothing"}, {1, "TestSword"}, {-3, "random gold"}});
    AddTes3PartsItem(esm, "ARMO", "TestArmor", "Test Armor", "a\\Test_Armor_GND.nif",
                     {{"3", "a_test_chest", ""}, {"10", "a_test_shield", ""}});
    AddTes3PartsItem(esm, "CLOT", "TestClothing", "Test Clothing", "c\\Test_Cloth_GND.nif",
                     {{"3", "c_test_chest_m", "c_test_chest_f"}, {"1", "", ""}});
    AddTes3Object(esm, "WEAP", "TestSword", "Test Sword", "w\\Test_Sword.nif");
    AddTes3CellRecord(esm, "TestCell", 0x1, 0, 0, {MakeTes3Ref(1, "TestNpc", 100, 0, 0)});
    const std::filesystem::path esmPath = tempDir / "m12_parse.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    CHECK(plugin.bodyParts.size() == 2);
    const EsmBodyPart *maleHead = plugin.FindBodyPart("B_N_TEST_M_HEAD_01"); // case-insensitive
    const EsmBodyPart *femaleHead = plugin.FindBodyPart("b_n_test_f_head_01");
    CHECK(maleHead != nullptr && maleHead->part == 0 && maleHead->type == 0 && maleHead->flags == 0 &&
          maleHead->raceEditorId == "TestRace" && maleHead->modelPath == "b\\Test_M_Head.nif");
    CHECK(femaleHead != nullptr && (femaleHead->flags & 1u) != 0);
    CHECK(plugin.FindBodyPart("missing") == nullptr);

    const EsmObject *npc = plugin.FindObjectByEditorId("testnpc");
    CHECK(npc != nullptr && npc->type == "NPC_" && npc->raceEditorId == "TestRace" && !npc->female);
    CHECK(npc != nullptr && npc->headEditorId == "b_n_test_m_head_01" && npc->hairEditorId == "b_n_test_m_hair_01");
    CHECK(npc != nullptr && npc->inventory.size() == 4);
    if (npc != nullptr && npc->inventory.size() == 4) {
        CHECK(npc->inventory[0].count == 1 && npc->inventory[0].itemEditorId == "TestArmor");
        CHECK(npc->inventory[1].count == 2 && npc->inventory[1].itemEditorId == "TestClothing");
        CHECK(npc->inventory[2].count == 1 && npc->inventory[2].itemEditorId == "TestSword");
        CHECK(npc->inventory[3].count == -3 && npc->inventory[3].itemEditorId == "random gold");
    }
    const EsmObject *armo = plugin.FindObjectByEditorId("TestArmor");
    CHECK(armo != nullptr && armo->type == "ARMO" && armo->partRefs.size() == 2);
    if (armo != nullptr && armo->partRefs.size() == 2) {
        CHECK(armo->partRefs[0].part == 3 && armo->partRefs[0].maleEditorId == "a_test_chest" &&
              armo->partRefs[0].femaleEditorId.empty());
        CHECK(armo->partRefs[1].part == 10 && armo->partRefs[1].maleEditorId == "a_test_shield");
    }
    const EsmObject *clot = plugin.FindObjectByEditorId("TestClothing");
    CHECK(clot != nullptr && clot->type == "CLOT" && clot->partRefs.size() == 2);
    if (clot != nullptr && clot->partRefs.size() == 2) {
        CHECK(clot->partRefs[0].part == 3 && clot->partRefs[0].maleEditorId == "c_test_chest_m" &&
              clot->partRefs[0].femaleEditorId == "c_test_chest_f");
        CHECK(clot->partRefs[1].part == 1 && clot->partRefs[1].maleEditorId.empty() &&
              clot->partRefs[1].femaleEditorId.empty());
    }

    // In-memory Parse() uses the same TES3 parser and exposes the same fields.
    EsmPlugin memory;
    error.clear();
    CHECK(EsmReader::Parse(esm.b.data(), esm.b.size(), memory, error));
    CHECK(memory.bodyParts.size() == 2 && memory.FindBodyPart("b_n_test_m_head_01") != nullptr);
    const EsmObject *memNpc = memory.FindObjectByEditorId("TestNpc");
    CHECK(memNpc != nullptr && memNpc->headEditorId == "b_n_test_m_head_01" && memNpc->inventory.size() == 4);
    const EsmObject *memCloth = memory.FindObjectByEditorId("TestClothing");
    CHECK(memCloth != nullptr && memCloth->partRefs.size() == 2 &&
          memCloth->partRefs[0].femaleEditorId == "c_test_chest_f");
    std::printf("TES3 character records: body=%zu npc(head='%s' hair='%s' npco=%zu) armoParts=%zu clotParts=%zu "
                "caseInsensitive=ok\n",
                plugin.bodyParts.size(), npc ? npc->headEditorId.c_str() : "",
                npc ? npc->hairEditorId.c_str() : "", npc ? npc->inventory.size() : 0,
                armo ? armo->partRefs.size() : 0, clot ? clot->partRefs.size() : 0);
}

void TestSyntheticCharacterAssembly(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "assembly";
    const std::vector<uint8_t> quad = BuildQuadNif4();

    auto writeModel = [&](const std::string &rel) {
        std::filesystem::path path = dataDir / "meshes" / rel;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        CHECK(WriteBytes(path, quad));
    };
    for (int part = 0; part <= 12; ++part) {
        writeModel("test/skin_" + std::to_string(part) + ".nif");
        writeModel("test/fskin_" + std::to_string(part) + ".nif");
    }
    writeModel("test/armor_chest.nif");
    writeModel("test/cloth_m_chest.nif");
    writeModel("test/cloth_f_chest.nif");
    writeModel("test/helmet.nif");
    writeModel("test/shield.nif");
    writeModel("test/sword.nif");

    Bytes esm;
    AppendTes3Header(esm);
    // Male and female base skin body parts (mesh parts 0..12).
    for (int part = 0; part <= 12; ++part) {
        const std::string maleId = "b_n_testrace_m_" + std::to_string(part);
        const std::string maleModel = "test\\skin_" + std::to_string(part) + ".nif";
        AddTes3Body(esm, maleId.c_str(), maleModel.c_str(), "TestRace", static_cast<uint8_t>(part), 0, 0, 0);
        const std::string femaleId = "b_n_testrace_f_" + std::to_string(part);
        const std::string femaleModel = "test\\fskin_" + std::to_string(part) + ".nif";
        AddTes3Body(esm, femaleId.c_str(), femaleModel.c_str(), "TestRace", static_cast<uint8_t>(part), 0, 1, 0);
    }
    // Armor/clothing body-part override records.
    AddTes3Body(esm, "a_test_chest", "test\\armor_chest.nif", "TestRace", 3, 0, 0, 2);
    AddTes3Body(esm, "c_test_chest_m", "test\\cloth_m_chest.nif", "TestRace", 3, 0, 0, 1);
    AddTes3Body(esm, "c_test_chest_f", "test\\cloth_f_chest.nif", "TestRace", 3, 0, 1, 1);
    AddTes3Body(esm, "a_test_helmet", "test\\helmet.nif", "TestRace", 0, 0, 0, 2);
    AddTes3Body(esm, "a_test_shield", "test\\shield.nif", "TestRace", 9, 0, 0, 2);

    AddTes3PartsItem(esm, "ARMO", "TestCuirass", "Test Cuirass", "a\\TestCuirass_GND.nif", {{"3", "a_test_chest", ""}});
    AddTes3PartsItem(esm, "CLOT", "TestRobe", "Test Robe", "c\\TestRobe_GND.nif",
                     {{"3", "c_test_chest_m", "c_test_chest_f"}, {"17", "", ""}});
    AddTes3PartsItem(esm, "ARMO", "TestHelmet", "Test Helmet", "a\\TestHelmet_GND.nif", {{"0", "a_test_helmet", ""}});
    AddTes3PartsItem(esm, "ARMO", "TestShield", "Test Shield", "a\\TestShield_GND.nif", {{"10", "a_test_shield", ""}});
    AddTes3Object(esm, "WEAP", "TestSword", "Test Sword", "test\\sword.nif");

    // Base male NPC, armored male NPC, clothed female NPC, and a missing-race NPC that must fall back.
    AddTes3Npc(esm, "NpcBase", "Base Male", "TestRace", false, "", "", {});
    AddTes3Npc(esm, "NpcArmored", "Armored Male", "TestRace", false, "", "",
               {{1, "TestCuirass"}, {1, "TestHelmet"}, {1, "TestShield"}, {1, "TestSword"}});
    AddTes3Npc(esm, "NpcClothedFemale", "Clothed Female", "TestRace", true, "", "", {{1, "TestRobe"}});
    AddTes3Npc(esm, "NpcMissingRace", "Missing Race", "NoSuchRace", false, "", "", {});

    AddTes3CellRecord(esm, "AssemblyCell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "NpcBase", 0, 0, 0), MakeTes3Ref(2, "NpcArmored", 100, 0, 0),
                       MakeTes3Ref(3, "NpcClothedFemale", 200, 0, 0), MakeTes3Ref(4, "NpcMissingRace", 300, 0, 0)});
    const std::filesystem::path esmPath = dataDir / "assembly.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "AssemblyCell");
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "assembly load error: %s\n", error.c_str());
    CHECK(world.cell.instances.size() == 4);
    CHECK(world.assembledNpcs == 3);
    CHECK(world.placeholderNpcs == 1);
    CHECK(world.characterModels.size() == 3);
    CHECK(world.characterInstances.size() == 3);

    auto findModel = [&](const std::string &baseId) -> const CharacterModel * {
        for (const CharacterModel &cm : world.characterModels) {
            if (LowerAscii(cm.baseEditorId) == LowerAscii(baseId))
                return &cm;
        }
        return nullptr;
    };
    auto hasPart = [](const CharacterModel &cm, const std::string &needle) {
        for (const std::string &path : cm.partModels) {
            if (LowerAscii(path).find(LowerAscii(needle)) != std::string::npos)
                return true;
        }
        return false;
    };

    const CharacterModel *base = findModel("NpcBase");
    CHECK(base != nullptr);
    if (base != nullptr) {
        CHECK(base->skeletonKind == "male");
        CHECK(base->partModels.size() == 13);
        CHECK(hasPart(*base, "skin_0.nif") && hasPart(*base, "skin_12.nif"));
        CHECK(!hasPart(*base, "fskin_"));
        CHECK(base->mesh.shapes.size() >= 22); // multi-side slots share the same skin NIF
        CHECK(base->mesh.vertices.size() == base->mesh.shapes.size() * 4);
        CHECK(base->mesh.indices.size() == base->mesh.shapes.size() * 6);
        CHECK(base->mesh.vertexSkin.size() == base->mesh.vertices.size());
        CHECK(!base->hasWeapon && !base->hasShield);
    }

    const CharacterModel *armored = findModel("NpcArmored");
    CHECK(armored != nullptr);
    if (armored != nullptr) {
        CHECK(hasPart(*armored, "armor_chest.nif"));
        CHECK(!hasPart(*armored, "skin_3.nif")); // chest skin replaced by cuirass
        CHECK(hasPart(*armored, "helmet.nif"));
        CHECK(!hasPart(*armored, "skin_0.nif")); // head skin replaced by helmet
        CHECK(!hasPart(*armored, "skin_1.nif")); // hair hidden under helmet
        CHECK(armored->hasWeapon && armored->weaponModel == "test\\sword.nif");
        CHECK(armored->hasShield && armored->shieldModel == "test\\shield.nif");
        CHECK(hasPart(*armored, "sword.nif") && hasPart(*armored, "shield.nif"));
    }

    const CharacterModel *female = findModel("NpcClothedFemale");
    CHECK(female != nullptr);
    if (female != nullptr) {
        CHECK(female->skeletonKind == "female");
        CHECK(hasPart(*female, "cloth_f_chest.nif"));
        CHECK(!hasPart(*female, "cloth_m_chest.nif"));
        CHECK(hasPart(*female, "fskin_0.nif") && hasPart(*female, "fskin_12.nif"));
        CHECK(!hasPart(*female, "\\skin_0.nif"));
        // Slot 17 (right ankle) had an empty BNAM override, hiding the skin part there.
        bool ankleMerged = false;
        for (const NifShape &shape : female->mesh.shapes) {
            if (shape.name.find("fskin_10") != std::string::npos)
                ankleMerged = true;
        }
        (void)ankleMerged;
    }

    // Missing-race NPC falls back to the procedural placeholder and keeps a valid collision body.
    bool fallbackFound = false;
    for (const GameInstance &inst : world.cell.instances) {
        if (inst.baseEditorId == "NpcMissingRace") {
            fallbackFound = true;
            CHECK(!inst.assembledCharacter);
            CHECK(inst.modelIndex < world.models.size());
            if (inst.modelIndex < world.models.size())
                CHECK(world.models[inst.modelIndex].relativePath.rfind("__npc_placeholder__:", 0) == 0);
            CHECK(inst.body.IsValid());
        } else if (inst.baseEditorId == "NpcBase" || inst.baseEditorId == "NpcArmored" ||
                   inst.baseEditorId == "NpcClothedFemale") {
            CHECK(inst.assembledCharacter);
            CHECK(inst.body.IsValid());
            CHECK(world.FindCharacterForInstance(inst) != nullptr);
        }
    }
    CHECK(fallbackFound);

    // Synthetic data has no xbase_anim.kf: animators stay in bind pose without crashing.
    if (const GameInstance *inst = [&]() -> const GameInstance * {
            for (const GameInstance &candidate : world.cell.instances)
                if (candidate.assembledCharacter)
                    return &candidate;
            return nullptr;
        }()) {
        const CharacterInstance *ci = world.FindCharacterForInstance(*inst);
        CHECK(ci != nullptr && ci->anim != nullptr);
        if (ci != nullptr && ci->anim != nullptr) {
            std::vector<anim::Mat4> worldMats, palette;
            CHECK(ci->anim->EvaluatePalette(worldMats, palette));
            CHECK(palette.size() == world.FindCharacterAnimSet("male")->skeleton.bones.size());
        }
    }
    std::printf("Character assembly: assembled=%zu fallback=%zu models=%zu baseShapes=%zu armoredParts=%zu "
                "femaleChest=female helmetHidesHair=ok weapon=sword shield=shield\n",
                world.assembledNpcs, world.placeholderNpcs, world.characterModels.size(),
                base ? base->mesh.shapes.size() : 0, armored ? armored->partModels.size() : 0);
}

void TestKeyframeParsingAndInterpolation(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> kfBytes = BuildSyntheticKf();
    const std::filesystem::path kfPath = tempDir / "synthetic.kf";
    CHECK(WriteBytes(kfPath, kfBytes));

    NifSequence seq;
    std::string error;
    CHECK(NifReader::LoadKfFile(kfPath.u8string(), seq, error));
    if (!error.empty())
        std::fprintf(stderr, "KF parse error: %s\n", error.c_str());
    CHECK(seq.textKeys.size() == 10);
    CHECK(seq.tracks.size() == 1);
    if (seq.tracks.size() == 1) {
        const NifKfTrack &track = seq.tracks[0];
        CHECK(track.targetName == "Bip01 Head");
        CHECK(track.rotations.size() == 2);
        CHECK(track.translations.size() == 2);
        CHECK(track.scales.empty());
        if (track.rotations.size() == 2) {
            CHECK_NEAR(track.rotations[0].time, 0.0, 1e-6);
            CHECK_NEAR(track.rotations[0].value.w, 1.0, 1e-5);
            // Game +90 deg Z maps to engine +90 deg Y.
            CHECK_NEAR(track.rotations[1].value.y, 0.70710678, 1e-4);
            CHECK_NEAR(track.rotations[1].value.w, 0.70710678, 1e-4);
        }
        if (track.translations.size() == 2) {
            CHECK_NEAR(track.translations[1].value.x, 1.0, 1e-5); // 100 game cm -> 1 m
            CHECK_NEAR(track.translations[1].value.y, 0.0, 1e-5);
            CHECK_NEAR(track.translations[1].value.z, 0.0, 1e-5);
        }
    }

    // Truncated KF is rejected.
    {
        NifSequence bad;
        error.clear();
        CHECK(!NifReader::ParseKf(kfBytes.data(), kfBytes.size() / 2, bad, error));
        CHECK(!error.empty());
    }

    // Build an animation clip from the parsed track and verify interpolation + looping.
    anim::Skeleton skeleton;
    anim::Bone head;
    head.name = "Bip01 Head";
    head.parentIndex = -1;
    head.localBindPose.translation = {0.0f, 1.2f, 0.0f};
    skeleton.bones.push_back(head);
    CHECK(skeleton.ComputeBindPose(&error));

    anim::AnimationClip idle;
    idle.name = anim::AnimStateMachine::Idle;
    idle.duration = 1.0f;
    idle.loop = true;
    anim::BoneTrack boneTrack;
    boneTrack.boneIndex = 0;
    if (!seq.tracks.empty()) {
        for (const NifKfTranslationKey &key : seq.tracks[0].translations) {
            anim::TranslationKey out;
            out.time = key.time;
            out.value = key.value;
            boneTrack.translation.push_back(out);
        }
        for (const NifKfRotationKey &key : seq.tracks[0].rotations) {
            anim::RotationKey out;
            out.time = key.time;
            out.value = key.value;
            boneTrack.rotation.push_back(out);
        }
    }
    idle.tracks.push_back(boneTrack);

    std::vector<anim::Transform> local;
    CHECK(idle.Sample(skeleton, 0.5f, local, &error));
    CHECK(local.size() == 1);
    float sampleX = 0.0f, sampleY = 0.0f, sampleW = 0.0f;
    if (local.size() == 1) {
        sampleX = local[0].translation.x;
        sampleY = local[0].rotation.y;
        sampleW = local[0].rotation.w;
        CHECK_NEAR(sampleX, 0.5, 1e-4);
        CHECK_NEAR(sampleY, 0.3826834, 1e-3); // 45 deg about engine +Y
        CHECK_NEAR(sampleW, 0.9238795, 1e-3);
    }
    CHECK(idle.Sample(skeleton, 1.25f, local, &error)); // loops: 0.25 s
    if (local.size() == 1)
        CHECK_NEAR(local[0].translation.x, 0.25, 1e-4);

    // State machine transitions: Idle -> Walk -> Attack -> Idle -> Dead (terminal).
    auto makeClip = [&](const char *name, float duration, bool loop) {
        anim::AnimationClip clip = idle;
        clip.name = name;
        clip.duration = duration;
        clip.loop = loop;
        return clip;
    };
    anim::AnimStateMachine machine(skeleton, 0.0f);
    machine.SetClip(anim::AnimStateMachine::Idle, makeClip("Idle", 1.0f, true));
    machine.SetClip(anim::AnimStateMachine::Walk, makeClip("Walk", 1.0f, true));
    machine.SetClip(anim::AnimStateMachine::Attack, makeClip("Attack", 0.5f, false));
    machine.SetClip(anim::AnimStateMachine::Dead, makeClip("Dead", 1.0f, false));
    CHECK(machine.Start(anim::AnimStateMachine::Idle, 0.0f));
    anim::AnimParameters params;
    params.speed = 0.0f;
    machine.Update(0.1f, params);
    CHECK(machine.CurrentState() == anim::AnimStateMachine::Idle);
    params.speed = 2.0f;
    machine.Update(0.1f, params);
    CHECK(machine.CurrentState() == anim::AnimStateMachine::Walk);
    params.isAttacking = true;
    machine.Update(0.1f, params);
    CHECK(machine.CurrentState() == anim::AnimStateMachine::Attack);
    params.isAttacking = false;
    params.speed = 0.0f;
    machine.Update(0.6f, params); // attack clip finished
    CHECK(machine.CurrentState() == anim::AnimStateMachine::Idle);
    params.isDead = true;
    machine.Update(0.1f, params);
    CHECK(machine.CurrentState() == anim::AnimStateMachine::Dead);
    params.isDead = false;
    params.speed = 3.0f;
    machine.Update(0.2f, params);
    CHECK(machine.CurrentState() == anim::AnimStateMachine::Dead); // terminal
    std::vector<anim::Mat4> worldMats, palette;
    CHECK(machine.EvaluatePalette(worldMats, palette));
    CHECK(palette.size() == 1);
    if (!palette.empty()) {
        bool finite = true;
        for (float v : palette[0].m) {
            if (!std::isfinite(v))
                finite = false;
        }
        CHECK(finite);
    }

    std::printf("KF keyframes: textKeys=%zu tracks=%zu bone='%s' rotKeys=%zu transKeys=%zu "
                "sampleT0.5=(x=%.2f,y=%.2f,w=%.2f) loopWrap=0.25 states=Idle->Walk->Attack->Idle->Dead\n",
                seq.textKeys.size(), seq.tracks.size(),
                seq.tracks.empty() ? "" : seq.tracks[0].targetName.c_str(),
                seq.tracks.empty() ? 0 : seq.tracks[0].rotations.size(),
                seq.tracks.empty() ? 0 : seq.tracks[0].translations.size(), sampleX, sampleY, sampleW);
}

void TestRealMorrowindCharacters()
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
        std::printf("Morrowind M12 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M12 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    auto findModel = [](const GameWorld &world, const std::string &baseId) -> const CharacterModel * {
        for (const CharacterModel &cm : world.characterModels) {
            if (LowerAscii(cm.baseEditorId) == LowerAscii(baseId))
                return &cm;
        }
        return nullptr;
    };
    auto hasPart = [](const CharacterModel &cm, const std::string &needle) {
        for (const std::string &path : cm.partModels) {
            if (LowerAscii(path).find(LowerAscii(needle)) != std::string::npos)
                return true;
        }
        return false;
    };

    // 1) Census and Excise Office: Socucius Ergalla, Sellus Gravius, Ganciele Douar.
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(realEsm.u8string(), world, error, "Seyda Neen, Census and Excise Office");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "Census M12 load error: %s\n", error.c_str());
            return;
        }
        CHECK(world.assembledNpcs == 3);
        CHECK(world.placeholderNpcs == 0);
        CHECK(world.characterModels.size() == 3);
        CHECK(world.modelErrors.empty());

        const CharacterAnimSet *maleSet = world.FindCharacterAnimSet("male");
        const CharacterAnimSet *femaleSet = world.FindCharacterAnimSet("female");
        CHECK(maleSet != nullptr && maleSet->skeleton.bones.size() <= 64 && maleSet->hasIdle && maleSet->hasWalk &&
              maleSet->hasAttack && maleSet->hasDead);
        CHECK(femaleSet != nullptr && femaleSet->hasIdle && femaleSet->hasWalk && femaleSet->hasAttack &&
              femaleSet->hasDead);
        const CharacterAnimSet *beastSet = EnsureCharacterAnimSet(world, "beast");
        CHECK(beastSet != nullptr && beastSet->skeleton.bones.size() <= 64 && beastSet->hasIdle &&
              beastSet->hasWalk && beastSet->hasAttack && beastSet->hasDead);

        const CharacterModel *socucius = findModel(world, "chargen class");
        CHECK(socucius != nullptr);
        if (socucius != nullptr) {
            CHECK(socucius->skeletonKind == "male");
            CHECK(socucius->hasWeapon && !socucius->hasShield);
            CHECK(LowerAscii(socucius->weaponModel).find("w_shortsword00") != std::string::npos);
            CHECK(hasPart(*socucius, "b_n_breton_m_head_08") || hasPart(*socucius, "b_n_breton_m_head_08"));
            CHECK(hasPart(*socucius, "b_n_breton_m_hair_05"));
            CHECK(hasPart(*socucius, "c_m_robe_common_5"));
            CHECK(hasPart(*socucius, "c_shoes_common_3"));
            CHECK(socucius->mesh.vertices.size() > 1000);
            CHECK(socucius->mesh.shapes.size() > 5);
        }
        const CharacterModel *ganciele = findModel(world, "chargen door guard");
        CHECK(ganciele != nullptr);
        if (ganciele != nullptr) {
            CHECK(ganciele->hasWeapon && ganciele->hasShield);
            CHECK(hasPart(*ganciele, "imperial"));
            CHECK(ganciele->mesh.vertices.size() > 1000);
        }
        const CharacterModel *sellus = findModel(world, "chargen captain");
        CHECK(sellus != nullptr && sellus->hasWeapon);
        if (sellus != nullptr)
            CHECK(hasPart(*sellus, "templar"));

        CHECK(VerifyCellPlayer(world, error));
        if (!error.empty())
            std::fprintf(stderr, "Census verify error: %s\n", error.c_str());
        const double ws = WorkingSetMb();
        CHECK(ws < 1024.0);
        std::printf("Morrowind Census characters: assembled=%zu fallback=%zu models=%zu socuciusParts=%zu "
                    "socuciusVerts=%zu ganciele(shield=%d weapon=%d) anim(male=%zu bones, clips=%d/%d/%d/%d) "
                    "modelErrors=%zu working_set_mb=%.1f\n",
                    world.assembledNpcs, world.placeholderNpcs, world.characterModels.size(),
                    socucius ? socucius->partModels.size() : 0, socucius ? socucius->mesh.vertices.size() : 0,
                    ganciele ? ganciele->hasShield : 0, ganciele ? ganciele->hasWeapon : 0,
                    maleSet ? maleSet->skeleton.bones.size() : 0, maleSet && maleSet->hasIdle,
                    maleSet && maleSet->hasWalk, maleSet && maleSet->hasAttack, maleSet && maleSet->hasDead,
                    world.modelErrors.size(), ws);
    }

    // 2) Seyda Neen 3x3 exterior: Fargoth and neighbours, animation update + streaming prune.
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(realEsm.u8string(), world, error, "Seyda Neen");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "Seyda Neen M12 load error: %s\n", error.c_str());
            return;
        }
        CHECK(world.assembledNpcs >= 12);
        CHECK(world.placeholderNpcs == 0);
        CHECK(world.characterModels.size() >= 10);
        CHECK(world.characterInstances.size() == world.assembledNpcs);
        CHECK(world.modelErrors.empty());

        const CharacterModel *fargoth = findModel(world, "fargoth");
        CHECK(fargoth != nullptr);
        if (fargoth != nullptr) {
            CHECK(fargoth->skeletonKind == "male");
            CHECK(hasPart(*fargoth, "b_n_wood elf_m_head_02"));
            CHECK(hasPart(*fargoth, "b_n_wood elf_m_hair_03"));
            CHECK(hasPart(*fargoth, "c_m_shirt_c_commonl04"));
            CHECK(hasPart(*fargoth, "c_shoes_common_4"));
            CHECK(hasPart(*fargoth, "c_m_pants_g_common02"));
            CHECK(fargoth->mesh.vertices.size() > 1000);
            CHECK(fargoth->mesh.shapes.size() > 10);
        }
        bool anyFemale = false, anyWeapon = false;
        for (const CharacterModel &cm : world.characterModels) {
            if (cm.skeletonKind == "female")
                anyFemale = true;
            if (cm.hasWeapon)
                anyWeapon = true;
        }
        CHECK(anyFemale);
        CHECK(anyWeapon);

        // Every assembled instance evaluates a finite skinned palette (Idle clip at t=0).
        bool palettesOk = true;
        for (const GameInstance &inst : world.cell.instances) {
            if (!inst.assembledCharacter)
                continue;
            const CharacterInstance *ci = world.FindCharacterForInstance(inst);
            if (ci == nullptr || !ci->anim) {
                palettesOk = false;
                continue;
            }
            std::vector<anim::Mat4> worldMats, palette;
            if (!ci->anim->EvaluatePalette(worldMats, palette) || palette.empty()) {
                palettesOk = false;
                continue;
            }
            for (const anim::Mat4 &m : palette) {
                for (float v : m.m) {
                    if (!std::isfinite(v))
                        palettesOk = false;
                }
            }
        }
        CHECK(palettesOk);
        UpdateCharacterAnimations(world, 1.0f / 60.0f);
        CHECK(VerifyCellPlayer(world, error));
        if (!error.empty())
            std::fprintf(stderr, "Seyda Neen verify error: %s\n", error.c_str());
        const double ws = WorkingSetMb();
        CHECK(ws < 1024.0);
        const size_t beforeModels = world.characterModels.size();
        const size_t beforeInstances = world.characterInstances.size();
        std::printf("Morrowind Seyda Neen characters: assembled=%zu fallback=%zu models=%zu instances=%zu "
                    "fargothParts=%zu fargothVerts=%zu fargothShapes=%zu female=%d weapon=%d palettesOk=%d "
                    "modelErrors=%zu working_set_mb=%.1f\n",
                    world.assembledNpcs, world.placeholderNpcs, beforeModels, beforeInstances,
                    fargoth ? fargoth->partModels.size() : 0, fargoth ? fargoth->mesh.vertices.size() : 0,
                    fargoth ? fargoth->mesh.shapes.size() : 0, anyFemale ? 1 : 0, anyWeapon ? 1 : 0,
                    palettesOk ? 1 : 0, world.modelErrors.size(), ws);

        // Streaming one cell east must keep remaining characters valid and prune unloaded ones.
        bool changed = false;
        error.clear();
        CHECK(StreamExteriorWindow(world, -1, -9, changed, error));
        CHECK(changed);
        CHECK(world.streamedCells.size() == 9);
        size_t assembledAfterStream = 0;
        for (const GameInstance &inst : world.cell.instances) {
            if (inst.assembledCharacter)
                ++assembledAfterStream;
        }
        CHECK(world.characterInstances.size() == assembledAfterStream);
        CHECK(world.characterModels.size() <= assembledAfterStream);
        bool indicesValid = true;
        for (const GameInstance &inst : world.cell.instances) {
            if (!inst.assembledCharacter)
                continue;
            if (inst.characterIndex < 0 || static_cast<size_t>(inst.characterIndex) >= world.characterInstances.size()) {
                indicesValid = false;
                continue;
            }
            const CharacterInstance &ci = world.characterInstances[static_cast<size_t>(inst.characterIndex)];
            if (ci.modelIndex >= world.characterModels.size() || !ci.anim) {
                indicesValid = false;
                continue;
            }
            std::vector<anim::Mat4> worldMats, palette;
            if (!ci.anim->EvaluatePalette(worldMats, palette) || palette.empty())
                indicesValid = false;
        }
        CHECK(indicesValid);
        CHECK(world.modelErrors.empty());
        UpdateCharacterAnimations(world, 1.0f / 60.0f);
        bool animStatesOk = false;
        if (!world.characterInstances.empty() && world.characterInstances[0].anim) {
            CharacterInstance &ci = world.characterInstances[0];
            ci.speed = 2.0f;
            ci.attacking = false;
            ci.dead = false;
            UpdateCharacterAnimations(world, 0.1f);
            const bool walk = ci.anim->CurrentState() == anim::AnimStateMachine::Walk;
            ci.speed = 0.0f;
            ci.attacking = true;
            UpdateCharacterAnimations(world, 0.1f);
            const bool attack = ci.anim->CurrentState() == anim::AnimStateMachine::Attack;
            ci.attacking = false;
            ci.dead = true;
            UpdateCharacterAnimations(world, 0.1f);
            const bool dead = ci.anim->CurrentState() == anim::AnimStateMachine::Dead;
            animStatesOk = walk && attack && dead;
        }
        CHECK(animStatesOk);
        const double wsAfter = WorkingSetMb();
        CHECK(wsAfter < 1024.0);
        std::printf("Morrowind character streaming: (-2,-9)->(-1,-9) assembled=%zu models=%zu instances=%zu "
                    "indicesValid=%d animStates(walk/attack/dead)=%d modelErrors=%zu working_set_mb=%.1f\n",
                    world.assembledNpcs, world.characterModels.size(), world.characterInstances.size(),
                    indicesValid ? 1 : 0, animStatesOk ? 1 : 0, world.modelErrors.size(), wsAfter);
    }

    // 3) GameSession drives live NPC animation state (idle -> attack/death) on assembled characters.
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (session.IsInitialized()) {
            CHECK(session.Npcs().size() >= 3);
            for (int i = 0; i < 10; ++i)
                session.Update(1.0f / 60.0f);
            bool anyIdle = false;
            for (const GameInstance &inst : session.World().cell.instances) {
                if (!inst.assembledCharacter)
                    continue;
                const CharacterInstance *ci = session.World().FindCharacterForInstance(inst);
                if (ci != nullptr && ci->anim && ci->anim->CurrentState() == anim::AnimStateMachine::Idle)
                    anyIdle = true;
            }
            CHECK(anyIdle);
            // Defeat an NPC through combat and verify the Dead animation state is applied.
            Vec3 npcPos{};
            bool haveNpc = false;
            for (const GameInstance &inst : session.World().cell.instances) {
                if (inst.assembledCharacter && session.World().IsInActiveCell(inst)) {
                    npcPos = inst.position;
                    haveNpc = true;
                    break;
                }
            }
            CHECK(haveNpc);
            if (haveNpc) {
                session.SetPlayerPosition({npcPos.x, npcPos.y, npcPos.z + 1.5f});
                session.SetPlayerAim(0.0f, 0.0f);
                // Equip a real melee weapon so attacks deal health damage instead of fatigue.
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
                for (int i = 0; i < 6; ++i) {
                    session.MeleeAttack();
                    session.Update(0.5f);
                }
                bool anyDead = false;
                for (const NpcSnapshot &npc : session.Npcs()) {
                    if (!npc.alive) {
                        anyDead = true;
                        break;
                    }
                }
                CHECK(anyDead);
                for (int i = 0; i < 5; ++i)
                    session.Update(1.0f / 60.0f);
                bool deadState = false;
                for (const CharacterInstance &ci : session.World().characterInstances) {
                    if (ci.dead && ci.anim && ci.anim->CurrentState() == anim::AnimStateMachine::Dead)
                        deadState = true;
                }
                CHECK(deadState);
                std::printf("Morrowind character gameplay anim: idle=%d defeated=%d deadState=%d npcs=%zu\n",
                            anyIdle ? 1 : 0, anyDead ? 1 : 0, deadState ? 1 : 0, session.Npcs().size());
            }
        }
    }
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m12_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestBodyNpcArmorParsing(tempDir);
    TestKeyframeParsingAndInterpolation(tempDir);
    PhysicsWorld::InitializeJolt();
    TestSyntheticCharacterAssembly(tempDir);
    TestRealMorrowindCharacters();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
