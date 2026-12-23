// Standalone M24 test (no QtTest): live Jolt ragdoll on assembled humanoid NPC death,
// ragdoll cleanup across cell reload/save-load and PIE smoke tests (Sunforge temp
// overlay, conditional Morrowind and Skyrim cells). Exits 0 on pass, non-zero on failure.
#include "anim/Skeleton.hpp"
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"
#include "physics/Ragdoll.hpp"
#include "render/GameWorld.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace openck;

namespace {

int g_checks = 0;
int g_failures = 0;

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
    void ZStr(const std::string &s)
    {
        Str(s);
        U8(0);
    }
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

bool WriteBytes(const std::filesystem::path &path, const Bytes &bytes) { return WriteBytes(path, bytes.b); }

std::string ReadText(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string &tag)
    {
        path = std::filesystem::temp_directory_path() /
               ("openck_m24_" + tag + "_" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct TempFileGuard {
    std::filesystem::path path;
    ~TempFileGuard()
    {
        if (path.empty())
            return;
#ifdef _WIN32
        SetFileAttributesW(path.wstring().c_str(), FILE_ATTRIBUTE_NORMAL);
#endif
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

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

void AppendTes3Header(Bytes &out, const char *masterName = nullptr)
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(1.2f);
    hedr.U32(1);
    hedr.U32(0);
    AddTes3Sub(payload, "HEDR", hedr);
    if (masterName != nullptr) {
        Bytes mast;
        mast.ZStr(masterName);
        AddTes3Sub(payload, "MAST", mast);
    }
    AddTes3Record(out, "TES3", payload);
}

void AddTes3ZStringSub(Bytes &payload, const char *tag, const std::string &value)
{
    Bytes sub;
    sub.Str(value);
    sub.U8(0);
    AddTes3Sub(payload, tag, sub);
}

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    AddTes3ZStringSub(payload, "NAME", editorId);
    if (fullName != nullptr && fullName[0] != '\0')
        AddTes3ZStringSub(payload, "FNAM", fullName);
    if (modelPath != nullptr && modelPath[0] != '\0')
        AddTes3ZStringSub(payload, "MODL", modelPath);
    AddTes3Record(out, type, payload);
}

void AddTes3Body(Bytes &out, const char *editorId, const char *modelPath, const char *race, uint8_t part,
                 uint8_t vampire, uint8_t flags, uint8_t type)
{
    Bytes payload;
    AddTes3ZStringSub(payload, "NAME", editorId);
    AddTes3ZStringSub(payload, "MODL", modelPath);
    AddTes3ZStringSub(payload, "FNAM", race);
    Bytes bydt;
    bydt.U8(part);
    bydt.U8(vampire);
    bydt.U8(flags);
    bydt.U8(type);
    AddTes3Sub(payload, "BYDT", bydt);
    AddTes3Record(out, "BODY", payload);
}

void AddTes3Npc(Bytes &out, const char *editorId, const char *fullName, const char *race, bool female,
                const char *head, const char *hair, const std::vector<std::pair<int32_t, std::string>> &inventory)
{
    Bytes payload;
    AddTes3ZStringSub(payload, "NAME", editorId);
    AddTes3ZStringSub(payload, "FNAM", fullName);
    AddTes3ZStringSub(payload, "RNAM", race);
    if (head != nullptr && head[0] != '\0')
        AddTes3ZStringSub(payload, "BNAM", head);
    if (hair != nullptr && hair[0] != '\0')
        AddTes3ZStringSub(payload, "KNAM", hair);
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

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z)
{
    Bytes ref;
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(ref, "FRMR", frmr);
    AddTes3ZStringSub(ref, "NAME", base);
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

void AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
                       const std::vector<Bytes> &refs)
{
    Bytes cell;
    AddTes3ZStringSub(cell, "NAME", editorId);
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    for (const Bytes &ref : refs)
        cell.Append(ref);
    AddTes3Record(out, "CELL", cell);
}

// ---- NetImmerse 4.0.0.2 fixture helpers ---------------------------------------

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
    b.U32(0);
    b.I32(0);
}

// Horizontal NetImmerse 4.0.0.2 quad (game XY plane, z=0 -> engine y=0) spanning +/- halfCm.
std::vector<uint8_t> BuildHorizontalQuadNif4(float halfCm, const char *name = "M24Floor")
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float h = halfCm;
        const float verts[12] = {-h, -h, 0, h, -h, 0, h, h, 0, -h, h, 0};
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
        node.I32(2);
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

// ---- TES4 overlay fixture helpers --------------------------------------------

Bytes MakeSub(const std::string &tag, const Bytes &body)
{
    Bytes out;
    out.Str(tag);
    out.U16(static_cast<uint16_t>(body.b.size()));
    out.Append(body);
    return out;
}

Bytes MakeSubStr(const std::string &tag, const std::string &text)
{
    Bytes body;
    body.ZStr(text);
    return MakeSub(tag, body);
}

Bytes MakeSubU8(const std::string &tag, uint8_t v)
{
    Bytes body;
    body.U8(v);
    return MakeSub(tag, body);
}

Bytes MakeSubU32(const std::string &tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeSub(tag, body);
}

Bytes MakeRecord(const std::string &type, uint32_t formId, uint32_t flags, const Bytes &payload)
{
    Bytes out;
    out.Str(type);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0);
    out.U16(44);
    out.U16(0);
    out.Append(payload);
    return out;
}

std::array<uint8_t, 4> LabelTag(const char *tag)
{
    return {uint8_t(tag[0]), uint8_t(tag[1]), uint8_t(tag[2]), uint8_t(tag[3])};
}

std::array<uint8_t, 4> LabelId(uint32_t id)
{
    return {uint8_t(id & 0xff), uint8_t((id >> 8) & 0xff), uint8_t((id >> 16) & 0xff), uint8_t((id >> 24) & 0xff)};
}

Bytes MakeGrup(const std::array<uint8_t, 4> &label, uint32_t groupType, const Bytes &children)
{
    Bytes out;
    out.Str("GRUP");
    out.U32(static_cast<uint32_t>(24 + children.b.size()));
    out.Raw(label.data(), 4);
    out.U32(groupType);
    out.Zeros(8);
    out.Append(children);
    return out;
}

Bytes MakeTes4HeaderPayload(const char *masterName = nullptr)
{
    Bytes hedr;
    hedr.F32(1.7f);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes payload;
    payload.Append(MakeSub("HEDR", hedr));
    if (masterName != nullptr) {
        payload.Append(MakeSubStr("MAST", masterName));
        Bytes data;
        data.Zeros(8);
        payload.Append(MakeSub("DATA", data));
    }
    return payload;
}

Bytes MakeRefPayload(const char *editorId, uint32_t baseFormId, float x, float y, float z, float scale = 1.0f)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubU32("NAME", baseFormId));
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(0.0f);
    payload.Append(MakeSub("DATA", data));
    if (scale != 1.0f) {
        Bytes xscl;
        xscl.F32(scale);
        payload.Append(MakeSub("XSCL", xscl));
    }
    return payload;
}

Bytes MakeCellRecord(uint32_t formId, const char *editorId, const char *fullName)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubStr("FULL", fullName));
    payload.Append(MakeSubU8("DATA", 1));
    return MakeRecord("CELL", formId, 0, payload);
}

Bytes MakeInteriorCellGroup(uint32_t cellFormId, const Bytes &cellRecord, const Bytes &refRecords)
{
    Bytes cellChildren = MakeGrup(LabelId(cellFormId), 9, refRecords);
    Bytes subblock;
    subblock.Append(cellRecord);
    subblock.Append(MakeGrup(LabelId(cellFormId), 6, cellChildren));
    Bytes interiorSubblock = MakeGrup(LabelId(0), 3, subblock);
    Bytes interiorBlock = MakeGrup(LabelId(0), 2, interiorSubblock);
    return MakeGrup(LabelTag("CELL"), 0, interiorBlock);
}

// ---- Live ragdoll test -------------------------------------------------------

Bytes BuildM24Esm()
{
    Bytes esm;
    AppendTes3Header(esm);
    for (int part = 0; part <= 12; ++part) {
        const std::string id = "b_n_testrace_m_" + std::to_string(part);
        AddTes3Body(esm, id.c_str(), "test\\skin.nif", "TestRace", static_cast<uint8_t>(part), 0, 0, 0);
    }
    AddTes3Object(esm, "STAT", "M24Floor", "M24 Floor", "test\\floor.nif");
    AddTes3Npc(esm, "NpcBase", "M24 Victim", "TestRace", false, "", "", {});
    AddTes3CellRecord(esm, "M24Cell", 0x1, 0, 0,
                      {MakeTes3Ref(1, "M24Floor", 0, 0, 0), MakeTes3Ref(2, "NpcBase", 0, 0, 0)});
    return esm;
}

void TestLiveRagdoll(const std::filesystem::path &tempRoot)
{
    const std::filesystem::path dataDir = tempRoot / "live";
    const std::filesystem::path esmPath = dataDir / "m24_live.esm";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildHorizontalQuadNif4(300.0f)));
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "skin.nif", BuildHorizontalQuadNif4(50.0f, "M24Skin")));
    CHECK(WriteBytes(esmPath, BuildM24Esm()));

    const std::string esmString = esmPath.u8string();
    GameSession session;
    std::string error;
    const bool initialized = session.Initialize(esmString, &error, "M24Cell");
    CHECK(initialized);
    if (!initialized) {
        std::fprintf(stderr, "M24 live session load error: %s\n", error.c_str());
        return;
    }
    CHECK(session.World().assembledNpcs == 1);
    CHECK(session.World().characterInstances.size() == 1);
    CHECK(session.Npcs().size() == 1);
    if (session.World().characterInstances.size() != 1 || session.Npcs().size() != 1)
        return;

    const size_t baselineBodies = session.World().physics.LiveBodyCount();
    CHECK(baselineBodies >= 2); // triangle-mesh floor + NPC collision body
    CHECK(PhysicsWorld::LeakedBodyCount() == 0);

    CharacterInstance &ci = session.World().characterInstances[0];
    CHECK(ci.anim != nullptr);
    CHECK(ci.ragdoll == nullptr);
    CHECK(!ci.dead);

    auto swingAtNpc = [&]() -> bool {
        const NpcSnapshot &npc = session.Npcs()[0];
        session.SetPlayerPosition({npc.position.x, npc.position.y, npc.position.z + 1.5f});
        session.SetPlayerAim(0.0f, 0.0f);
        return session.MeleeAttack();
    };

    CHECK(swingAtNpc());
    CHECK(session.Npcs()[0].alive);
    CHECK(session.Npcs()[0].health > 0.0f);
    CHECK(ci.ragdoll == nullptr);
    session.Update(0.5f);
    CHECK(swingAtNpc());
    CHECK(!session.Npcs()[0].alive);
    CHECK(ci.dead);
    CHECK(ci.ragdoll != nullptr);
    if (ci.ragdoll == nullptr)
        return;
    Ragdoll &ragdoll = *ci.ragdoll;
    CHECK(ragdoll.IsValid());
    CHECK(ragdoll.Parts().size() == 11);
    CHECK(ragdoll.JointCount() == 10);
    CHECK(session.World().physics.LiveBodyCount() == baselineBodies - 1 + 11);

    const BodyId headBody = ragdoll.BodyForBone("head");
    const BodyId spineBody = ragdoll.BodyForBone("spine");
    CHECK(headBody.IsValid());
    CHECK(spineBody.IsValid());
    if (!headBody.IsValid() || !spineBody.IsValid())
        return;
    const float headY0 = session.World().physics.GetPosition(headBody).y;
    const float spineZ0 = session.World().physics.GetPosition(spineBody).z;
    CHECK(headY0 > 0.8f);

    for (int i = 0; i < 180; ++i) {
        session.World().physics.StepFixed();
        session.Update(1.0f / 60.0f);
    }
    const Vec3 headAfter = session.World().physics.GetPosition(headBody);
    const Vec3 spineAfter = session.World().physics.GetPosition(spineBody);
    CHECK(std::isfinite(headAfter.x) && std::isfinite(headAfter.y) && std::isfinite(headAfter.z));
    CHECK(std::isfinite(spineAfter.x) && std::isfinite(spineAfter.y) && std::isfinite(spineAfter.z));
    CHECK(headAfter.y < headY0 - 0.30f);
    CHECK(headAfter.y > -0.05f);
    // Yaw 0 melee swings along -Z; the death impulse pushes the ragdoll that way.
    CHECK(spineAfter.z < spineZ0 - 0.03f);

    std::vector<anim::Mat4> ragWorlds;
    std::vector<anim::Mat4> palette;
    ragdoll.GetBoneWorldMatrices(ragWorlds);
    ragdoll.GetSkinningMatrices(palette);
    CHECK(!ragWorlds.empty());
    CHECK(palette.size() == ragWorlds.size());
    CHECK(palette.size() == ci.anim->GetSkeleton().bones.size());
    bool finitePalette = true;
    for (const anim::Mat4 &m : palette)
        for (float v : m.m)
            if (!std::isfinite(v))
                finitePalette = false;
    CHECK(finitePalette);
    CHECK(ragdoll.FindPart("head") != nullptr && ragdoll.FindPart("head")->body.value == headBody.value);
    CHECK(session.World().cell.instances.size() >= 2);
    const size_t headBone = static_cast<size_t>(ragdoll.FindPart("head")->boneIndex);
    const anim::Mat4 headMatrix = anim::Mat4::FromTRS(headAfter, session.World().physics.GetRotation(headBody));
    bool headPaletteMatches = ragWorlds.size() > headBone &&
                              std::fabs(ragWorlds[headBone].m[12] - headMatrix.m[12]) < 1e-4f &&
                              std::fabs(ragWorlds[headBone].m[13] - headMatrix.m[13]) < 1e-4f &&
                              std::fabs(ragWorlds[headBone].m[14] - headMatrix.m[14]) < 1e-4f;
    CHECK(headPaletteMatches);

    std::printf("M24 live ragdoll: parts=%zu joints=%zu headY %.3f->%.3f spineDz=%.3f palette=%zu "
                "bodies=%zu leaked=%zu\n",
                ragdoll.Parts().size(), ragdoll.JointCount(), headY0, headAfter.y, spineAfter.z - spineZ0,
                palette.size(), session.World().physics.LiveBodyCount(), PhysicsWorld::LeakedBodyCount());

    // Save with the ragdoll active, then cell-reload through Load(): the old world and
    // its 11 ragdoll bodies must be released with zero leaked Jolt bodies.
    const std::filesystem::path savePath = tempRoot / "m24_save.json";
    CHECK(session.Save(savePath.u8string(), &error));
    if (!error.empty())
        std::fprintf(stderr, "M24 save error: %s\n", error.c_str());
    CHECK(session.Load(savePath.u8string(), &error));
    if (!error.empty())
        std::fprintf(stderr, "M24 load error: %s\n", error.c_str());
    CHECK(session.IsInitialized());
    CHECK(PhysicsWorld::LeakedBodyCount() == 0);
    CHECK(session.World().physics.LiveBodyCount() == baselineBodies - 1); // dead NPC body removed; no ragdoll left
    CHECK(session.World().characterInstances.size() == 1);
    if (session.World().characterInstances.size() == 1) {
        CHECK(session.World().characterInstances[0].ragdoll == nullptr);
        CHECK(session.World().characterInstances[0].dead);
    }

    // Fresh Initialize over an active ragdoll (cell reload without save) also leaves 0 leaked bodies.
    CHECK(session.Initialize(esmString, &error, "M24Cell"));
    CHECK(session.IsInitialized());
    CHECK(PhysicsWorld::LeakedBodyCount() == 0);
    CHECK(session.World().physics.LiveBodyCount() == baselineBodies);
    CHECK(session.World().characterInstances.size() == 1 && session.World().characterInstances[0].ragdoll == nullptr);
}

// ---- Process helpers ---------------------------------------------------------

struct ProcResult {
    int exitCode = -1;
    std::string output;
};

#ifdef _WIN32
std::wstring QuoteArgW(const std::string &arg)
{
    const std::wstring text = std::filesystem::u8path(arg).wstring();
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t ch : text) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
            continue;
        }
        out.append(backslashes, L'\\');
        backslashes = 0;
        out.push_back(ch);
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}
#endif

ProcResult RunProcess(const std::filesystem::path &exe, const std::vector<std::string> &args)
{
    ProcResult result;
#ifdef _WIN32
    std::wstring commandLine = QuoteArgW(exe.u8string());
    for (const std::string &arg : args)
        commandLine += L" " + QuoteArgW(arg);
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    static unsigned long serial = 0;
    const std::wstring outPath = std::wstring(tempDir) + L"openck_m24_proc_" +
                                 std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(++serial) + L".txt";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE outHandle = CreateFileW(outPath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_TEMPORARY, nullptr);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = outHandle;
    startup.hStdError = outHandle;
    startup.hStdInput = nullptr;
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> commandBuffer(commandLine.begin(), commandLine.end());
    commandBuffer.push_back(L'\0');
    const BOOL created = CreateProcessW(exe.wstring().c_str(), commandBuffer.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    if (created) {
        WaitForSingleObject(process.hProcess, 180000);
        DWORD code = static_cast<DWORD>(-1);
        GetExitCodeProcess(process.hProcess, &code);
        result.exitCode = static_cast<int>(code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    } else {
        result.output = "CreateProcessW failed (" + std::to_string(GetLastError()) + ")";
    }
    if (outHandle != INVALID_HANDLE_VALUE)
        CloseHandle(outHandle);
    result.output += ReadText(std::filesystem::path(outPath));
    DeleteFileW(outPath.c_str());
#else
    (void)exe;
    (void)args;
    result.output = "process execution not implemented on this platform";
#endif
    return result;
}

std::filesystem::path EngineExecutable()
{
#ifdef _WIN32
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return {};
    return std::filesystem::path(std::wstring(buffer, length)).parent_path() / L"openck_engine.exe";
#else
    return {};
#endif
}

bool ExtractJsonString(const std::string &json, const std::string &key, std::string &out)
{
    const std::string needle = "\"" + key + "\"";
    const size_t keyPos = json.find(needle);
    if (keyPos == std::string::npos)
        return false;
    const size_t colon = json.find(':', keyPos + needle.size());
    if (colon == std::string::npos)
        return false;
    size_t pos = colon + 1;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos])))
        ++pos;
    if (pos >= json.size() || json[pos] != '"')
        return false;
    ++pos;
    out.clear();
    while (pos < json.size() && json[pos] != '"')
        out.push_back(json[pos++]);
    return pos < json.size();
}

bool ExtractJsonNumber(const std::string &json, const std::string &key, double &out)
{
    const std::string needle = "\"" + key + "\"";
    const size_t keyPos = json.find(needle);
    if (keyPos == std::string::npos)
        return false;
    const size_t colon = json.find(':', keyPos + needle.size());
    if (colon == std::string::npos)
        return false;
    size_t pos = colon + 1;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos])))
        ++pos;
    if (pos >= json.size())
        return false;
    char *end = nullptr;
    out = std::strtod(json.c_str() + pos, &end);
    return end != json.c_str() + pos && std::isfinite(out);
}

bool OutputShowsCleanExit(const ProcResult &res)
{
    return res.exitCode == 0 && res.output.find("PASS: plugin cell loaded") != std::string::npos &&
           res.output.find("zero fatal errors") != std::string::npos &&
           res.output.find("0 leaked bodies") != std::string::npos;
}

// ---- PIE loop smoke: temp .esp moving a Sunforge ref -------------------------

std::filesystem::path FindSunforgeGameJson()
{
    const char *envGame = std::getenv("OPENCK_TEST_SUNFORGE_GAME");
    std::error_code ec;
    if (envGame != nullptr && *envGame != '\0') {
        const std::filesystem::path overridePath = std::filesystem::u8path(envGame);
        if (std::filesystem::is_regular_file(overridePath, ec))
            return overridePath;
    }
    const std::filesystem::path fixed = std::filesystem::u8path("C:\\Users\\max\\Projects\\SunforgeTestGame\\game.json");
    if (std::filesystem::is_regular_file(fixed, ec))
        return fixed;
    return {};
}

void TestSunforgePieLoop(const std::filesystem::path &exe, const std::filesystem::path &tempRoot)
{
    if (exe.empty() || !std::filesystem::is_regular_file(exe)) {
        std::printf("M24 Sunforge PIE loop: skipped (openck_engine.exe not found)\n");
        return;
    }
    const std::filesystem::path gameJson = FindSunforgeGameJson();
    std::error_code ec;
    if (gameJson.empty()) {
        std::printf("M24 Sunforge PIE loop: skipped (SunforgeTestGame game.json not found)\n");
        return;
    }
    GameManifest manifest;
    std::string error;
    if (!LoadGameManifest(gameJson.u8string(), manifest, error)) {
        std::fprintf(stderr, "M24 Sunforge manifest error: %s\n", error.c_str());
        CHECK(false);
        return;
    }
    const std::filesystem::path baseEsmPath = std::filesystem::u8path(manifest.pluginPath);
    if (!std::filesystem::is_regular_file(baseEsmPath, ec)) {
        std::printf("M24 Sunforge PIE loop: skipped (plugin file not found)\n");
        return;
    }
    EsmPlugin base;
    if (!EsmReader::LoadFile(baseEsmPath.u8string(), base, error)) {
        std::fprintf(stderr, "M24 Sunforge base ESM error: %s\n", error.c_str());
        CHECK(false);
        return;
    }
    const EsmCell *cell = base.FindCell("Starter_SunforgeKeep");
    CHECK(cell != nullptr);
    if (cell == nullptr)
        return;
    const EsmRef *targetRef = nullptr;
    for (const EsmRef &ref : cell->refs) {
        if (LowerAscii(ref.editorId) == "starter_hubbeaconref") {
            targetRef = &ref;
            break;
        }
    }
    if (targetRef == nullptr) {
        for (const EsmRef &ref : cell->refs) {
            if (ref.formId != 0 && ref.baseFormId != 0 && !ref.initiallyDisabled &&
                LowerAscii(ref.editorId).find("floor") == std::string::npos) {
                targetRef = &ref;
                break;
            }
        }
    }
    CHECK(targetRef != nullptr);
    if (targetRef == nullptr)
        return;
    const uint32_t movedFormId = targetRef->formId;
    const float movedX = targetRef->position.x + 128.0f;
    const float movedY = targetRef->position.y;
    const float movedZ = targetRef->position.z + 64.0f;
    const std::string masterName = baseEsmPath.filename().u8string();

    Bytes patch;
    patch.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload(masterName.c_str())));
    Bytes refs;
    refs.Append(MakeRecord("REFR", movedFormId, 0,
                           MakeRefPayload(targetRef->editorId.c_str(), targetRef->baseFormId, movedX, movedY, movedZ,
                                          targetRef->scale)));
    patch.Append(MakeInteriorCellGroup(cell->formId,
                                       MakeCellRecord(cell->formId, cell->editorId.c_str(), cell->fullName.c_str()),
                                       refs));

    TempFileGuard patchFile{tempRoot / ("openck_m24_sunforge_move_" + std::to_string(GetCurrentProcessId()) + ".esp")};
    TempFileGuard poseFile{tempRoot / ("openck_m24_sunforge_pose_" + std::to_string(GetCurrentProcessId()) + ".json")};
    CHECK(WriteBytes(patchFile.path, patch));

    EsmPlugin overlay;
    error.clear();
    CHECK(EsmReader::LoadWithOverlay(patchFile.path.u8string(), {}, manifest.dataDirPath, overlay, error));
    if (!error.empty())
        std::fprintf(stderr, "M24 Sunforge overlay error: %s\n", error.c_str());
    CHECK(overlay.overlayRefsOverridden == 1u);
    const EsmRef *moved = overlay.FindRef(movedFormId);
    CHECK(moved != nullptr);
    if (moved != nullptr) {
        CHECK_NEAR(moved->position.x, movedX, 1e-3);
        CHECK_NEAR(moved->position.y, movedY, 1e-3);
        CHECK_NEAR(moved->position.z, movedZ, 1e-3);
    }

    const ProcResult res = RunProcess(
        exe, {"--headless-load", patchFile.path.u8string(), "--data-dir", manifest.dataDirPath, "--cell",
              "Starter_SunforgeKeep", "--play-in-editor", "--spawn", "0,0.5,2", "--yaw", "0.5", "--pitch", "-0.1",
              "--exit-pose-file", poseFile.path.u8string()});
    CHECK(OutputShowsCleanExit(res));
    if (res.exitCode != 0)
        std::fprintf(stderr, "M24 Sunforge engine output:\n%s\n", res.output.c_str());
    CHECK(res.output.find("overlay: masters=1") != std::string::npos);
    CHECK(res.output.find("refs_overridden=1") != std::string::npos);
    CHECK(res.output.find("skipped=0") != std::string::npos);
    CHECK(res.output.find("leaked=0") != std::string::npos);

    const std::string json = ReadText(poseFile.path);
    std::string poseCell;
    double gridX = 9.0, gridY = 9.0, px = 9.0, py = 99.0, pz = 9.0, yaw = 9.0, pitch = 9.0;
    CHECK(ExtractJsonString(json, "cell", poseCell));
    CHECK(poseCell == "Starter_SunforgeKeep");
    CHECK(ExtractJsonNumber(json, "gridX", gridX));
    CHECK(ExtractJsonNumber(json, "gridY", gridY));
    CHECK(ExtractJsonNumber(json, "x", px));
    CHECK(ExtractJsonNumber(json, "y", py));
    CHECK(ExtractJsonNumber(json, "z", pz));
    CHECK(ExtractJsonNumber(json, "yaw", yaw));
    CHECK(ExtractJsonNumber(json, "pitch", pitch));
    CHECK_NEAR(gridX, 0.0, 1e-6);
    CHECK_NEAR(gridY, 0.0, 1e-6);
    CHECK_NEAR(px, 0.0, 0.2);
    CHECK(py > -0.4 && py < 0.3);
    CHECK_NEAR(pz, 2.0, 0.1);
    CHECK_NEAR(yaw, 0.5, 1e-4);
    CHECK_NEAR(pitch, -0.1, 1e-4);

    std::printf("M24 Sunforge PIE loop: ref='%s' moved=(%.1f,%.1f,%.1f) exit=%d cell='%s' pose=(%.2f,%.2f,%.2f) "
                "yaw=%.2f pitch=%.2f\n",
                targetRef->editorId.c_str(), movedX, movedY, movedZ, res.exitCode, poseCell.c_str(), px, py, pz, yaw,
                pitch);
}

// ---- Conditional retail PIE smokes -------------------------------------------

std::filesystem::path FindLicensedEsm(const char *game, const std::vector<std::filesystem::path> &fixedPaths,
                                      const char *envVar)
{
    std::error_code ec;
    const char *env = std::getenv(envVar);
    if (env != nullptr && *env != '\0') {
        const std::filesystem::path envPath = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(envPath, ec))
            return envPath;
    }
    for (const OwnershipInstall &install : OwnershipGuard::ScanLicensedInstalls()) {
        if (install.game != game || install.dataPath.empty())
            continue;
        const std::filesystem::path candidate = std::filesystem::u8path(install.dataPath) / (std::string(game) + ".esm");
        if (std::filesystem::is_regular_file(candidate, ec))
            return candidate;
    }
    for (const std::filesystem::path &fixed : fixedPaths) {
        if (std::filesystem::is_regular_file(fixed, ec))
            return fixed;
    }
    return {};
}

bool RunPieSmoke(const std::filesystem::path &exe, const std::filesystem::path &esmPath, const std::string &cell,
                 const std::string &label, const std::filesystem::path &tempRoot, int &outExit, std::string &outCell)
{
    TempFileGuard poseFile{tempRoot / ("openck_m24_" + LowerAscii(label) + "_pose_" +
                                       std::to_string(GetCurrentProcessId()) + ".json")};
    const ProcResult res = RunProcess(exe, {"--headless-load", esmPath.u8string(), "--cell", cell, "--play-in-editor",
                                            "--exit-pose-file", poseFile.path.u8string()});
    outExit = res.exitCode;
    CHECK(OutputShowsCleanExit(res));
    if (!OutputShowsCleanExit(res)) {
        std::fprintf(stderr, "M24 %s PIE output (exit %d):\n%s\n", label.c_str(), res.exitCode, res.output.c_str());
    }
    CHECK(res.output.find("zero fatal errors") != std::string::npos);
    CHECK(res.output.find("0 leaked bodies") != std::string::npos);
    CHECK(res.output.find("leaked=0") != std::string::npos);
    const std::string json = ReadText(poseFile.path);
    double gridX = 99.0, gridY = 99.0, x = 0.0, y = 0.0, z = 0.0;
    outCell.clear();
    CHECK(ExtractJsonString(json, "cell", outCell));
    CHECK(ExtractJsonNumber(json, "gridX", gridX));
    CHECK(ExtractJsonNumber(json, "gridY", gridY));
    CHECK(ExtractJsonNumber(json, "x", x));
    CHECK(ExtractJsonNumber(json, "y", y));
    CHECK(ExtractJsonNumber(json, "z", z));
    CHECK(std::isfinite(x) && std::isfinite(y) && std::isfinite(z));
    return OutputShowsCleanExit(res);
}

void TestConditionalPieSmokes(const std::filesystem::path &exe, const std::filesystem::path &tempRoot)
{
    if (exe.empty() || !std::filesystem::is_regular_file(exe)) {
        std::printf("M24 retail PIE smokes: skipped (openck_engine.exe not found)\n");
        return;
    }
    const std::filesystem::path morrowindEsm =
        FindLicensedEsm("Morrowind",
                        {std::filesystem::u8path(
                            "C:\\XboxGames\\The Elder Scrolls III- Morrowind (PC)\\Content\\Morrowind GOTY "
                            "English\\Data Files\\Morrowind.esm")},
                        "OPENCK_TEST_MORROWIND_ESM");
    if (morrowindEsm.empty()) {
        std::printf("M24 Morrowind PIE smoke: skipped (Morrowind.esm not found)\n");
    } else {
        int exitCode = -1;
        std::string cell;
        const std::string targetCell = "Seyda Neen, Census and Excise Office";
        const bool ok = RunPieSmoke(exe, morrowindEsm, targetCell, "Morrowind", tempRoot, exitCode, cell);
        CHECK(ok);
        CHECK(cell == targetCell);
        std::printf("M24 Morrowind PIE smoke: cell='%s' exit=%d fatal_errors=0 leaked_bodies=0\n", cell.c_str(),
                    exitCode);
    }

    const std::filesystem::path skyrimEsm =
        FindLicensedEsm("Skyrim",
                        {std::filesystem::u8path(
                            "C:\\XboxGames\\The Elder Scrolls V- Skyrim Special Edition (PC)\\Content\\Data\\Skyrim.esm")},
                        "OPENCK_TEST_SKYRIM_ESM");
    if (skyrimEsm.empty()) {
        std::printf("M24 Skyrim PIE smoke: skipped (Skyrim.esm not found)\n");
    } else {
        int exitCode = -1;
        std::string cell;
        const bool ok = RunPieSmoke(exe, skyrimEsm, "Riverwood", "Skyrim", tempRoot, exitCode, cell);
        CHECK(ok);
        CHECK(cell == "Riverwood");
        std::printf("M24 Skyrim PIE smoke: cell='%s' exit=%d fatal_errors=0 leaked_bodies=0\n", cell.c_str(),
                    exitCode);
    }
}

} // namespace

int main()
{
    const TempDir tempDir("run");
    PhysicsWorld::InitializeJolt();
    TestLiveRagdoll(tempDir.path);
    CHECK(PhysicsWorld::LeakedBodyCount() == 0);
    PhysicsWorld::ShutdownJolt();

    const std::filesystem::path exe = EngineExecutable();
    TestSunforgePieLoop(exe, tempDir.path);
    TestConditionalPieSmokes(exe, tempDir.path);

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
