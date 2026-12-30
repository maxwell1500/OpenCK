// Standalone M17 test (no QtTest): streaming zlib-compressed TES4/TES5 ESM records and
// lazy file-backed BSA v104 (zlib) / v105 (LZ4 frame) archives.
#include "io/BsaReader.hpp"
#include "io/EsmReader.hpp"

#include <lz4frame.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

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
    void U64(uint64_t v)
    {
        U32(static_cast<uint32_t>(v & 0xffffffffu));
        U32(static_cast<uint32_t>(v >> 32));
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

void PutU32(std::vector<uint8_t> &bytes, size_t offset, uint32_t v)
{
    if (offset + 4 > bytes.size())
        return;
    bytes[offset] = static_cast<uint8_t>(v & 0xff);
    bytes[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xff);
    bytes[offset + 2] = static_cast<uint8_t>((v >> 16) & 0xff);
    bytes[offset + 3] = static_cast<uint8_t>((v >> 24) & 0xff);
}

uint32_t GetU32(const std::vector<uint8_t> &bytes, size_t offset)
{
    if (offset + 4 > bytes.size())
        return 0;
    return uint32_t(bytes[offset]) | (uint32_t(bytes[offset + 1]) << 8) | (uint32_t(bytes[offset + 2]) << 16) |
           (uint32_t(bytes[offset + 3]) << 24);
}

// ---- TES4/TES5 ESM builder helpers -------------------------------------------

Bytes MakeSub(const std::string &tag, const std::vector<uint8_t> &body)
{
    Bytes out;
    out.Str(tag);
    out.U16(static_cast<uint16_t>(body.size()));
    out.Raw(body.data(), body.size());
    return out;
}

Bytes MakeSubBytes(const std::string &tag, const Bytes &body) { return MakeSub(tag, body.b); }
Bytes MakeSubStr(const std::string &tag, const std::string &text)
{
    Bytes body;
    body.ZStr(text);
    return MakeSub(tag, body.b);
}
Bytes MakeSubU8(const std::string &tag, uint8_t v)
{
    Bytes body;
    body.U8(v);
    return MakeSub(tag, body.b);
}
Bytes MakeSubU32(const std::string &tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeSub(tag, body.b);
}
Bytes MakeSubF32(const std::string &tag, float v)
{
    Bytes body;
    body.F32(v);
    return MakeSub(tag, body.b);
}
Bytes MakeExtendedSub(const std::string &tag, const Bytes &body)
{
    Bytes out;
    out.Str("XXXX");
    out.U16(4);
    out.U32(static_cast<uint32_t>(body.b.size()));
    out.Str(tag);
    out.U16(0);
    out.Append(body);
    return out;
}

Bytes MakeRecord(const std::string &type, uint32_t formId, uint32_t flags, const Bytes &payload,
                 uint16_t version = 44)
{
    Bytes out;
    out.Str(type);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0);
    out.U16(version);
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

std::array<uint8_t, 4> LabelXY(int16_t x, int16_t y)
{
    const uint16_t ux = static_cast<uint16_t>(x);
    const uint16_t uy = static_cast<uint16_t>(y);
    return {uint8_t(ux & 0xff), uint8_t(ux >> 8), uint8_t(uy & 0xff), uint8_t(uy >> 8)};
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

Bytes ZlibCompress(const Bytes &input)
{
    uLongf bound = compressBound(static_cast<uLong>(input.b.size()));
    Bytes out;
    out.b.resize(static_cast<size_t>(bound));
    uLongf destLen = bound;
    const int rc = compress(out.b.data(), &destLen, input.b.data(), static_cast<uLong>(input.b.size()));
    if (rc != Z_OK) {
        out.b.clear();
        return out;
    }
    out.b.resize(static_cast<size_t>(destLen));
    return out;
}

Bytes Lz4Frame(const Bytes &input)
{
    const size_t bound = LZ4F_compressFrameBound(input.b.size(), nullptr);
    Bytes out;
    out.b.resize(bound);
    const size_t written = LZ4F_compressFrame(out.b.data(), bound, input.b.data(), input.b.size(), nullptr);
    if (LZ4F_isError(written)) {
        out.b.clear();
        return out;
    }
    out.b.resize(written);
    return out;
}

Bytes CompressEsmPayload(const Bytes &plain)
{
    Bytes out;
    out.U32(static_cast<uint32_t>(plain.b.size()));
    out.Append(ZlibCompress(plain));
    return out;
}

void AddFull(Bytes &payload, const std::string &text, bool localized)
{
    if (localized) {
        Bytes id;
        id.U32(0x11223344u);
        payload.Append(MakeSub("FULL", id.b));
    } else {
        payload.Append(MakeSubStr("FULL", text));
    }
}

Bytes MakeCellPayload(const std::string &edid, const std::string &full, uint8_t flags, bool exterior, int32_t gx,
                      int32_t gy, bool localized)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", edid));
    AddFull(payload, full, localized);
    payload.Append(MakeSubU8("DATA", flags));
    if (exterior) {
        Bytes xclc;
        xclc.I32(gx);
        xclc.I32(gy);
        xclc.U32(0);
        payload.Append(MakeSub("XCLC", xclc.b));
    }
    return payload;
}

Bytes MakeRefPayload(const std::string &edid, uint32_t baseFormId, Vec3 pos, Vec3 rot, bool hasScale = false,
                     float scale = 1.0f, bool hasXtel = false, uint32_t xtelDoor = 0, Vec3 xtelPos = {},
                     Vec3 xtelRot = {})
{
    Bytes payload;
    if (!edid.empty())
        payload.Append(MakeSubStr("EDID", edid));
    payload.Append(MakeSubU32("NAME", baseFormId));
    Bytes data;
    data.F32(pos.x);
    data.F32(pos.y);
    data.F32(pos.z);
    data.F32(rot.x);
    data.F32(rot.y);
    data.F32(rot.z);
    payload.Append(MakeSub("DATA", data.b));
    if (hasScale)
        payload.Append(MakeSubF32("XSCL", scale));
    if (hasXtel) {
        Bytes xtel;
        xtel.U32(xtelDoor);
        xtel.F32(xtelPos.x);
        xtel.F32(xtelPos.y);
        xtel.F32(xtelPos.z);
        xtel.F32(xtelRot.x);
        xtel.F32(xtelRot.y);
        xtel.F32(xtelRot.z);
        payload.Append(MakeSub("XTEL", xtel.b));
    }
    return payload;
}

Bytes MakeTes4HeaderPayload()
{
    Bytes hedr;
    hedr.F32(1.7f);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes payload;
    payload.Append(MakeSub("HEDR", hedr.b));
    return payload;
}

Bytes BuildMainTes4Plugin(uint32_t headerFlags = 0)
{
    const bool localized = (headerFlags & 0x80u) != 0;

    Bytes statChildren;
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "CompressedStat"));
        AddFull(payload, "Compressed Stat", localized);
        payload.Append(MakeSubStr("MODL", "meshes/test/stat.nif"));
        Bytes big;
        big.Zeros(70000);
        payload.Append(MakeExtendedSub("BIGB", big));
        statChildren.Append(MakeRecord("STAT", 0x00001001, 0x00040000u, CompressEsmPayload(payload)));
    }
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "TestWeapon"));
        AddFull(payload, "Test Weapon", localized);
        payload.Append(MakeSubStr("MODL", "weapons/test.nif"));
        statChildren.Append(MakeRecord("WEAP", 0x00001002, 0, payload));
    }
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "TestArmor"));
        AddFull(payload, "Test Armor", localized);
        Bytes armaIds;
        armaIds.U32(0x00001007);
        armaIds.U32(0x00001008);
        payload.Append(MakeSub("MODL", armaIds.b));
        payload.Append(MakeSubStr("MOD2", "armor/test/gnd.nif"));
        statChildren.Append(MakeRecord("ARMO", 0x00001004, 0, payload));
    }
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "GarbageModel"));
        Bytes garbage;
        garbage.U8('i');
        garbage.U8(0xe4);
        garbage.U8(0x0b);
        garbage.U8(0x00);
        payload.Append(MakeSub("MODL", garbage.b));
        statChildren.Append(MakeRecord("STAT", 0x00001006, 0, payload));
    }
    {
        Bytes garbage;
        garbage.U8(0xff);
        garbage.U32(0);
        garbage.U8(0xff);
        statChildren.Append(MakeRecord("ZZZZ", 0x00001003, 0, garbage));
    }
    const Bytes statTop = MakeGrup(LabelTag("STAT"), 0, statChildren);

    Bytes interiorSubblockChildren;
    {
        const Bytes cellPayload = MakeCellPayload("TestInterior", "Test Interior", 1, false, 0, 0, localized);
        interiorSubblockChildren.Append(MakeRecord("CELL", 0x00002001, 0x00040000u, CompressEsmPayload(cellPayload)));
    }
    {
        Bytes ref1Payload = MakeRefPayload("TestRef1", 0x00001001, {100.0f, 200.0f, 300.0f}, {0.1f, 0.2f, 0.3f},
                                           true, 1.5f);
        Bytes ref2Payload = MakeRefPayload("TestActor", 0x00001002, {-10.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 0.0f});
        Bytes ref3Payload = MakeRefPayload("TestDoorRef", 0x00001001, {1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, 0.0f},
                                           false, 1.0f, true, 0x00003004, {4.0f, 5.0f, 6.0f}, {0.5f, 0.6f, 0.7f});
        Bytes tempChildren;
        tempChildren.Append(MakeRecord("REFR", 0x00003001, 0x00040000u, CompressEsmPayload(ref1Payload)));
        tempChildren.Append(MakeRecord("ACHR", 0x00003002, 0, ref2Payload));
        Bytes navmPayload;
        navmPayload.U8(0xff);
        navmPayload.U32(0);
        tempChildren.Append(MakeRecord("NAVM", 0x00004001, 0, navmPayload));
        const Bytes group9 = MakeGrup(LabelId(0x00002001), 9, tempChildren);
        const Bytes group8 = MakeGrup(LabelId(0x00002001), 8, MakeRecord("REFR", 0x00003003, 0, ref3Payload));
        Bytes cellChildren;
        cellChildren.Append(group9);
        cellChildren.Append(group8);
        interiorSubblockChildren.Append(MakeGrup(LabelId(0x00002001), 6, cellChildren));
    }
    const Bytes interiorSubblock = MakeGrup(LabelId(0), 3, interiorSubblockChildren);
    const Bytes interiorBlock = MakeGrup(LabelId(0), 2, interiorSubblock);
    const Bytes cellTop = MakeGrup(LabelTag("CELL"), 0, interiorBlock);

    Bytes worldChildren;
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "TestWorld"));
        AddFull(payload, "Test World", localized);
        worldChildren.Append(MakeRecord("WRLD", 0x0000003C, 0, payload));
    }
    {
        const Bytes extCellPayload = MakeCellPayload("TestExterior", "Test Exterior", 0, true, -3, 7, localized);
        Bytes extSubblockChildren;
        extSubblockChildren.Append(MakeRecord("CELL", 0x00002002, 0x00040000u, CompressEsmPayload(extCellPayload)));
        Bytes extRefPayload = MakeRefPayload("ExtRef", 0x00001001, {8000.0f, 0.0f, -9000.0f}, {0.0f, 0.0f, 0.0f});
        const Bytes extGroup9 =
            MakeGrup(LabelId(0x00002002), 9, MakeRecord("REFR", 0x00003004, 0, extRefPayload));
        extSubblockChildren.Append(MakeGrup(LabelId(0x00002002), 6, extGroup9));
        const Bytes extSubblock = MakeGrup(LabelXY(5, -2), 5, extSubblockChildren);
        const Bytes extBlock = MakeGrup(LabelXY(-2, 5), 4, extSubblock);
        worldChildren.Append(MakeGrup(LabelId(0x0000003C), 1, extBlock));
    }
    const Bytes worldTop = MakeGrup(LabelTag("WRLD"), 0, worldChildren);

    Bytes out;
    out.Append(MakeRecord("TES4", 0, headerFlags, MakeTes4HeaderPayload()));
    out.Append(statTop);
    out.Append(cellTop);
    out.Append(worldTop);
    return out;
}

Bytes MakeMinimalCellGroup()
{
    const Bytes cell = MakeRecord("CELL", 0x00002001, 0, MakeCellPayload("MinCell", "Min Cell", 1, false, 0, 0, false));
    const Bytes subblock = MakeGrup(LabelId(0), 3, cell);
    const Bytes block = MakeGrup(LabelId(0), 2, subblock);
    return MakeGrup(LabelTag("CELL"), 0, block);
}

Bytes WrapStatPayload(const Bytes &statPayload, uint32_t recordFlags)
{
    const Bytes statTop =
        MakeGrup(LabelTag("STAT"), 0, MakeRecord("STAT", 0x00001001, recordFlags, statPayload));
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));
    out.Append(statTop);
    out.Append(MakeMinimalCellGroup());
    return out;
}

Bytes WrapRefPlugin(const Bytes &refPayload)
{
    const Bytes cell = MakeRecord("CELL", 0x00002001, 0, MakeCellPayload("RefCell", "Ref Cell", 1, false, 0, 0, false));
    const Bytes group9 = MakeGrup(LabelId(0x00002001), 9, MakeRecord("REFR", 0x00003001, 0, refPayload));
    const Bytes group6 = MakeGrup(LabelId(0x00002001), 6, group9);
    Bytes subChildren;
    subChildren.Append(cell);
    subChildren.Append(group6);
    const Bytes subblock = MakeGrup(LabelId(0), 3, subChildren);
    const Bytes block = MakeGrup(LabelId(0), 2, subblock);
    const Bytes cellTop = MakeGrup(LabelTag("CELL"), 0, block);
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));
    out.Append(cellTop);
    return out;
}

const EsmRef *FindRef(const EsmCell &cell, uint32_t formId)
{
    for (const EsmRef &ref : cell.refs) {
        if (ref.formId == formId)
            return &ref;
    }
    return nullptr;
}

void VerifyMainPlugin(const EsmPlugin &esm)
{
    CHECK(esm.format == EsmPlugin::Tes4Tes5);
    CHECK(esm.objects.size() == 4);
    CHECK(esm.cells.size() == 2);
    CHECK(esm.worldspaces.size() == 1);
    CHECK(esm.cellRecordCount == 2);
    CHECK(esm.refRecordCount == 4);
    CHECK(esm.worldspaceRecordCount == 1);
    CHECK(esm.unknownRecordCount == 1);
    CHECK(esm.unknownRecordTypes.size() == 1);
    CHECK(esm.unknownRecordTypes.count("ZZZZ") == 1);
    CHECK(esm.navMeshes.size() == 1);

    const EsmObject *stat = esm.FindObject(0x00001001);
    CHECK(stat != nullptr);
    if (stat != nullptr) {
        CHECK(stat->type == "STAT");
        CHECK(stat->editorId == "CompressedStat");
        CHECK(stat->fullName == "Compressed Stat");
        CHECK(stat->modelPath == "meshes/test/stat.nif");
    }
    const EsmObject *byEd = esm.FindObjectByEditorId("COMPRESSEDSTAT");
    CHECK(byEd != nullptr && byEd->formId == 0x00001001);
    const EsmObject *weapon = esm.FindObject(0x00001002);
    CHECK(weapon != nullptr && weapon->type == "WEAP" && weapon->fullName == "Test Weapon" &&
          weapon->modelPath == "weapons/test.nif");
    const EsmObject *armor = esm.FindObject(0x00001004);
    CHECK(armor != nullptr && armor->type == "ARMO" && armor->editorId == "TestArmor" &&
          armor->modelPath == "armor/test/gnd.nif");
    const EsmObject *garbage = esm.FindObject(0x00001006);
    CHECK(garbage != nullptr && garbage->editorId == "GarbageModel" && garbage->modelPath.empty());
    CHECK(esm.FindObject(0x00001003) == nullptr);

    const EsmCell *interior = esm.FindCell("TestInterior");
    CHECK(interior != nullptr);
    if (interior != nullptr) {
        CHECK(interior->fullName == "Test Interior");
        CHECK(interior->flags == 1);
        CHECK(interior->IsInterior());
        CHECK(interior->gridX == 0 && interior->gridY == 0);
        CHECK(interior->worldspaceFormId == 0);
        CHECK(interior->refs.size() == 3);
        const EsmRef *ref1 = FindRef(*interior, 0x00003001);
        CHECK(ref1 != nullptr);
        if (ref1 != nullptr) {
            CHECK(ref1->editorId == "TestRef1");
            CHECK(ref1->baseFormId == 0x00001001);
            CHECK_NEAR(ref1->position.x, 100.0f, 1e-4);
            CHECK_NEAR(ref1->position.y, 200.0f, 1e-4);
            CHECK_NEAR(ref1->position.z, 300.0f, 1e-4);
            CHECK_NEAR(ref1->rotation.x, 0.1f, 1e-5);
            CHECK_NEAR(ref1->rotation.y, 0.2f, 1e-5);
            CHECK_NEAR(ref1->rotation.z, 0.3f, 1e-5);
            CHECK_NEAR(ref1->scale, 1.5f, 1e-5);
            CHECK(!ref1->hasXtel);
        }
        const EsmRef *ref2 = FindRef(*interior, 0x00003002);
        CHECK(ref2 != nullptr);
        if (ref2 != nullptr) {
            CHECK(ref2->editorId == "TestActor");
            CHECK(ref2->baseFormId == 0x00001002);
            CHECK_NEAR(ref2->position.x, -10.0f, 1e-4);
            CHECK_NEAR(ref2->position.z, 20.0f, 1e-4);
            CHECK_NEAR(ref2->scale, 1.0f, 1e-5);
        }
        const EsmRef *ref3 = FindRef(*interior, 0x00003003);
        CHECK(ref3 != nullptr);
        if (ref3 != nullptr) {
            CHECK(ref3->hasXtel);
            CHECK(ref3->xtelDoorRef == 0x00003004);
            CHECK_NEAR(ref3->xtelPosition.x, 4.0f, 1e-4);
            CHECK_NEAR(ref3->xtelPosition.y, 5.0f, 1e-4);
            CHECK_NEAR(ref3->xtelPosition.z, 6.0f, 1e-4);
            CHECK_NEAR(ref3->xtelRotation.x, 0.5f, 1e-5);
            CHECK_NEAR(ref3->xtelRotation.y, 0.6f, 1e-5);
            CHECK_NEAR(ref3->xtelRotation.z, 0.7f, 1e-5);
        }
    }
    CHECK(esm.FindCell("TESTINTERIOR") == interior);
    const EsmCell *exterior = esm.FindCell("TestExterior");
    CHECK(exterior != nullptr);
    if (exterior != nullptr) {
        CHECK(exterior->fullName == "Test Exterior");
        CHECK(exterior->flags == 0);
        CHECK(!exterior->IsInterior());
        CHECK(exterior->gridX == -3 && exterior->gridY == 7);
        CHECK(exterior->worldspaceFormId == 0x0000003C);
        CHECK(exterior->refs.size() == 1);
        const EsmRef *extRef = FindRef(*exterior, 0x00003004);
        CHECK(extRef != nullptr && extRef->baseFormId == 0x00001001 && extRef->editorId == "ExtRef");
        if (extRef != nullptr) {
            CHECK_NEAR(extRef->position.x, 8000.0f, 1e-3);
            CHECK_NEAR(extRef->position.z, -9000.0f, 1e-3);
        }
    }
    CHECK(esm.FindExteriorCell(-3, 7) == exterior);
    CHECK(esm.FindExteriorCell(5, -2) == nullptr);
    CHECK(esm.worldspaces.size() == 1);
    if (esm.worldspaces.size() == 1) {
        CHECK(esm.worldspaces[0].formId == 0x0000003C);
        CHECK(esm.worldspaces[0].editorId == "TestWorld");
        CHECK(esm.worldspaces[0].fullName == "Test World");
    }
}

void ExpectEsmRejected(const std::filesystem::path &tempDir, const std::vector<uint8_t> &bytes, const char *name,
                       const char *needle = nullptr)
{
    EsmPlugin mem;
    std::string memError;
    CHECK(!EsmReader::Parse(bytes.empty() ? nullptr : bytes.data(), bytes.size(), mem, memError));
    CHECK(!memError.empty());
    if (needle != nullptr)
        CHECK(memError.find(needle) != std::string::npos);

    const std::filesystem::path path = tempDir / (std::string("bad_") + name + ".esm");
    if (WriteBytes(path, bytes)) {
        EsmPlugin disk;
        std::string diskError;
        CHECK(!EsmReader::LoadFile(path.u8string(), disk, diskError));
        CHECK(!diskError.empty());
        if (needle != nullptr)
            CHECK(diskError.find(needle) != std::string::npos);
    } else {
        CHECK(false);
    }
}

void TestTes4Esm(const std::filesystem::path &tempDir)
{
    const Bytes main = BuildMainTes4Plugin();
    EsmPlugin mem;
    std::string error;
    const bool parsed = EsmReader::Parse(main.b.data(), main.b.size(), mem, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M17 ESM memory parse error: %s\n", error.c_str());
    VerifyMainPlugin(mem);

    const std::filesystem::path esmPath = tempDir / "skyrim_m17_test.esm";
    CHECK(WriteBytes(esmPath, main.b));
    EsmPlugin disk;
    error.clear();
    const bool loaded = EsmReader::LoadFile(esmPath.u8string(), disk, error);
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "M17 ESM streaming load error: %s\n", error.c_str());
    VerifyMainPlugin(disk);
    CHECK(disk.sourcePath == esmPath.u8string());

    // Localized plugin: 4-byte FULL string IDs are skipped instead of decoded as text.
    const Bytes localized = BuildMainTes4Plugin(0x80u);
    EsmPlugin loc;
    error.clear();
    CHECK(EsmReader::Parse(localized.b.data(), localized.b.size(), loc, error));
    const EsmCell *locCell = loc.FindCell("TestInterior");
    CHECK(locCell != nullptr && locCell->fullName.empty());
    const EsmObject *locStat = loc.FindObject(0x00001001);
    CHECK(locStat != nullptr && locStat->editorId == "CompressedStat" && locStat->fullName.empty());
    CHECK(loc.worldspaces.size() == 1 && loc.worldspaces[0].fullName.empty());

    // Configurable .strings language: a non-en language is loaded instead of en, with en fallback.
    {
        const std::filesystem::path langPlugin = tempDir / "lang_m17_test.esm";
        CHECK(WriteBytes(langPlugin, localized.b));
        const std::filesystem::path stringsDir = tempDir / "Strings";
        std::error_code ec;
        std::filesystem::create_directories(stringsDir, ec);
        auto writeStrings = [&](const std::string &lang, const std::string &text) {
            std::vector<uint8_t> b;
            auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t((v >> (8 * i)) & 0xffu)); };
            u32(1u);
            u32(static_cast<uint32_t>(text.size() + 1));
            u32(0x11223344u);
            u32(0u);
            for (char c : text) b.push_back(static_cast<uint8_t>(c));
            b.push_back(0u);
            CHECK(WriteBytes(stringsDir / (std::string("lang_m17_test_") + lang + ".strings"), b));
        };
        writeStrings("en", "EnglishName");
        writeStrings("de", "DeutscherName");
        EsmPlugin dePlugin;
        error.clear();
        CHECK(EsmReader::LoadFile(langPlugin.u8string(), dePlugin, error, "de"));
        CHECK(dePlugin.stringsTable.strings.count(0x11223344u) == 1);
        CHECK(dePlugin.stringsTable.strings[0x11223344u] == "DeutscherName");
        EsmPlugin fallbackPlugin;
        error.clear();
        CHECK(EsmReader::LoadFile(langPlugin.u8string(), fallbackPlugin, error, "zz"));
        CHECK(fallbackPlugin.stringsTable.strings.count(0x11223344u) == 1);
        CHECK(fallbackPlugin.stringsTable.strings[0x11223344u] == "EnglishName");
    }

    const Bytes validStatPayload = MakeSubStr("EDID", "Stat");
    const Bytes validCompressed = CompressEsmPayload(validStatPayload);
    const size_t firstGroup = 24u + GetU32(main.b, 4);

    int rejected = 0;
    auto reject = [&](const std::vector<uint8_t> &bytes, const char *name, const char *needle = nullptr) {
        ExpectEsmRejected(tempDir, bytes, name, needle);
        ++rejected;
    };

    {
        std::vector<uint8_t> bad = main.b;
        bad[0] = 'X';
        reject(bad, "magic");
    }
    {
        std::vector<uint8_t> bad = main.b;
        bad.resize(20);
        reject(bad, "short_header");
    }
    {
        std::vector<uint8_t> bad = main.b;
        bad.resize(bad.size() - 5);
        reject(bad, "truncated_file", "GRUP extends past");
    }
    {
        std::vector<uint8_t> bad = main.b;
        bad.insert(bad.end(), 3, 0);
        reject(bad, "trailing_container", "trailing bytes in ESM container");
    }
    {
        std::vector<uint8_t> bad = main.b;
        PutU32(bad, firstGroup + 4, static_cast<uint32_t>(bad.size()));
        reject(bad, "group_too_large", "GRUP extends past");
    }
    {
        std::vector<uint8_t> bad = main.b;
        PutU32(bad, firstGroup + 4, 10);
        reject(bad, "group_too_small", "GRUP extends past");
    }
    {
        std::vector<uint8_t> bad = main.b;
        PutU32(bad, firstGroup + 24 + 4, 0x7fffffffu);
        reject(bad, "record_too_large", "record extends past");
    }
    {
        Bytes nested = MakeMinimalCellGroup();
        for (int i = 0; i < 18; ++i)
            nested = MakeGrup(LabelTag("CELL"), 0, nested);
        Bytes bad;
        bad.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));
        bad.Append(nested);
        reject(bad.b, "depth_limit", "group nesting exceeds depth limit");
    }
    {
        Bytes bad;
        bad.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));
        reject(bad.b, "no_cells", "no CELL records");
    }
    {
        Bytes payload;
        payload.U8(1);
        payload.U8(2);
        reject(WrapStatPayload(payload, 0x00040000u).b, "compress_prefix", "truncated compressed");
    }
    {
        Bytes payload;
        payload.U32(0xffffffffu);
        payload.Append(ZlibCompress(validStatPayload));
        reject(WrapStatPayload(payload, 0x00040000u).b, "compress_implausible", "implausible");
    }
    {
        Bytes payload;
        payload.U32(10);
        payload.U8(0xde);
        payload.U8(0xad);
        payload.U8(0xbe);
        payload.U8(0xef);
        reject(WrapStatPayload(payload, 0x00040000u).b, "compress_zlib", "zlib");
    }
    {
        Bytes payload = validCompressed;
        payload.b.resize(payload.b.size() - 3);
        reject(WrapStatPayload(payload, 0x00040000u).b, "compress_truncated", "zlib");
    }
    {
        Bytes payload;
        payload.U32(static_cast<uint32_t>(validStatPayload.b.size()) + 5);
        payload.Append(ZlibCompress(validStatPayload));
        reject(WrapStatPayload(payload, 0x00040000u).b, "compress_size", "uncompressed size mismatch");
    }
    {
        Bytes payload = validCompressed;
        payload.U8(0);
        reject(WrapStatPayload(payload, 0x00040000u).b, "compress_trailing", "trailing bytes in compressed");
    }
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "BadXxxx"));
        payload.Str("XXXX");
        payload.U16(4);
        payload.U8(1);
        reject(WrapStatPayload(payload, 0).b, "xxxx_truncated", "truncated XXXX");
    }
    {
        Bytes payload;
        payload.Append(MakeSubStr("EDID", "BadXxxx"));
        payload.Str("XXXX");
        payload.U16(4);
        payload.U32(8);
        payload.Str("DATA");
        payload.U16(1);
        payload.U8(0);
        reject(WrapStatPayload(payload, 0).b, "xxxx_zero", "zero-size");
    }
    {
        Bytes payload;
        Bytes data;
        data.Zeros(24);
        payload.Append(MakeSub("DATA", data.b));
        reject(WrapRefPlugin(payload).b, "ref_missing_name", "missing NAME");
    }
    {
        Bytes payload;
        payload.Append(MakeSubU32("NAME", 0x00001001));
        Bytes data;
        data.Zeros(12);
        payload.Append(MakeSub("DATA", data.b));
        reject(WrapRefPlugin(payload).b, "ref_short_data", "DATA must contain");
    }
    {
        Bytes payload = MakeRefPayload("BadRef", 0x00001001,
                                       {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
        reject(WrapRefPlugin(payload).b, "ref_nan", "non-finite");
    }
    {
        Bytes refPayload = MakeRefPayload("OrphanRef", 0x00001001, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
        const Bytes group9 = MakeGrup(LabelId(0x00009999), 9, MakeRecord("REFR", 0x00003001, 0, refPayload));
        const Bytes group6 = MakeGrup(LabelId(0x00009999), 6, group9);
        const Bytes top = MakeGrup(LabelTag("CELL"), 0, group6);
        Bytes bad;
        bad.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));
        bad.Append(top);
        reject(bad.b, "ref_unknown_cell", "unknown parent cell");
    }

    EsmPlugin missing;
    error.clear();
    CHECK(!EsmReader::LoadFile((tempDir / "does_not_exist_m17.esm").u8string(), missing, error));
    CHECK(!error.empty());
    EsmPlugin empty;
    error.clear();
    CHECK(!EsmReader::Parse(nullptr, 0, empty, error));
    CHECK(!error.empty());

    std::printf("M17 ESM: cells=2 objects=4 refs=4 unknown=2 streaming+memory=ok localized=ok corrupt=%d rejected\n",
                rejected);
}

// ---- BSA v104/v105 builder helpers -------------------------------------------

struct BsaSpec {
    std::string folder;
    std::string name;
    std::vector<uint8_t> data;
    bool compressed = false;
    bool useOverride = false;
    std::vector<uint8_t> payloadOverride;
};

BsaSpec Spec(const std::string &folder, const std::string &name, const std::vector<uint8_t> &data, bool compressed)
{
    BsaSpec s;
    s.folder = folder;
    s.name = name;
    s.data = data;
    s.compressed = compressed;
    return s;
}

BsaSpec OverrideSpec(const std::string &folder, const std::string &name, const std::vector<uint8_t> &payload)
{
    BsaSpec s;
    s.folder = folder;
    s.name = name;
    s.compressed = true;
    s.useOverride = true;
    s.payloadOverride = payload;
    return s;
}

std::vector<uint8_t> BuildBsa(uint32_t version, uint32_t extraFlags, const std::vector<BsaSpec> &specs,
                              size_t fileNamesPadding = 0)
{
    const uint32_t flags = 0x1u | 0x2u | extraFlags;
    const bool archiveCompress = (extraFlags & 0x4u) != 0;
    const bool embed = version == 105u && (extraFlags & 0x100u) != 0;

    struct FolderBuild {
        std::string name;
        std::vector<size_t> files;
    };
    std::vector<FolderBuild> folders;
    for (size_t i = 0; i < specs.size(); ++i) {
        auto it = std::find_if(folders.begin(), folders.end(),
                               [&](const FolderBuild &f) { return f.name == specs[i].folder; });
        if (it == folders.end()) {
            FolderBuild f;
            f.name = specs[i].folder;
            f.files.push_back(i);
            folders.push_back(std::move(f));
        } else {
            it->files.push_back(i);
        }
    }

    std::vector<std::vector<uint8_t>> payloads(specs.size());
    for (size_t i = 0; i < specs.size(); ++i) {
        if (specs[i].useOverride) {
            payloads[i] = specs[i].payloadOverride;
            continue;
        }
        std::vector<uint8_t> payload;
        if (embed) {
            const std::string full =
                specs[i].folder.empty() ? specs[i].name : specs[i].folder + "\\" + specs[i].name;
            payload.push_back(static_cast<uint8_t>(full.size()));
            payload.insert(payload.end(), full.begin(), full.end());
        }
        if (specs[i].compressed) {
            Bytes raw;
            raw.b = specs[i].data;
            const Bytes frame = version == 105u ? Lz4Frame(raw) : ZlibCompress(raw);
            Bytes prefix;
            prefix.U32(static_cast<uint32_t>(specs[i].data.size()));
            payload.insert(payload.end(), prefix.b.begin(), prefix.b.end());
            payload.insert(payload.end(), frame.b.begin(), frame.b.end());
        } else {
            payload.insert(payload.end(), specs[i].data.begin(), specs[i].data.end());
        }
        payloads[i] = std::move(payload);
    }

    const size_t folderRecordSize = version == 105u ? 24u : 16u;
    const size_t folderCount = folders.size();
    const size_t fileCount = specs.size();
    std::vector<size_t> folderBlockOffsets(folderCount, 0);
    size_t cursor = 36u + folderCount * folderRecordSize;
    for (size_t fi = 0; fi < folderCount; ++fi) {
        folderBlockOffsets[fi] = cursor;
        cursor += 1u + folders[fi].name.size() + 1u + folders[fi].files.size() * 16u;
    }
    const size_t fileNamesOffset = cursor;
    size_t fileNamesLength = fileNamesPadding;
    for (const BsaSpec &s : specs)
        fileNamesLength += s.name.size() + 1u;
    const size_t dataStart = fileNamesOffset + fileNamesLength;
    std::vector<size_t> offsets(specs.size(), 0);
    size_t dataCursor = dataStart;
    for (const FolderBuild &f : folders) {
        for (size_t idx : f.files) {
            offsets[idx] = dataCursor;
            dataCursor += payloads[idx].size();
        }
    }
    uint32_t totalFolderNameLength = 0;
    for (const FolderBuild &f : folders)
        totalFolderNameLength += static_cast<uint32_t>(1u + f.name.size() + 1u);

    Bytes out;
    out.U32(0x00415342u);
    out.U32(version);
    out.U32(36);
    out.U32(flags);
    out.U32(static_cast<uint32_t>(folderCount));
    out.U32(static_cast<uint32_t>(fileCount));
    out.U32(totalFolderNameLength);
    out.U32(static_cast<uint32_t>(fileNamesLength));
    out.U32(0);
    for (size_t fi = 0; fi < folderCount; ++fi) {
        out.U64(BsaReader::HashSSEPath(folders[fi].name, true));
        out.U32(static_cast<uint32_t>(folders[fi].files.size()));
        const uint64_t storedOffset = folderBlockOffsets[fi] + fileNamesLength;
        if (version == 105u) {
            out.U32(0);
            out.U64(storedOffset);
        } else {
            out.U32(static_cast<uint32_t>(storedOffset));
        }
    }
    for (size_t fi = 0; fi < folderCount; ++fi) {
        out.U8(static_cast<uint8_t>(folders[fi].name.size() + 1u));
        out.Str(folders[fi].name);
        out.U8(0);
        for (size_t idx : folders[fi].files) {
            const BsaSpec &s = specs[idx];
            out.U64(BsaReader::HashSSEPath(s.name));
            const bool invert = s.compressed != archiveCompress;
            const uint32_t rawSize =
                static_cast<uint32_t>(payloads[idx].size()) | (invert ? 0x40000000u : 0u);
            out.U32(rawSize);
            out.U32(static_cast<uint32_t>(offsets[idx]));
        }
    }
    for (const BsaSpec &s : specs) {
        out.Str(s.name);
        out.U8(0);
    }
    out.Zeros(fileNamesPadding);
    for (const FolderBuild &f : folders) {
        for (size_t idx : f.files)
            out.Raw(payloads[idx].data(), payloads[idx].size());
    }
    return out.b;
}

std::vector<uint8_t> PatternBytes(size_t count, uint8_t seed)
{
    std::vector<uint8_t> out(count);
    for (size_t i = 0; i < count; ++i)
        out[i] = static_cast<uint8_t>((i * 37u + seed) % 251u);
    return out;
}

const BsaReader::Entry *FindEntry(const BsaReader &bsa, const std::string &normalized)
{
    for (const BsaReader::Entry &entry : bsa.Entries()) {
        if (entry.normalized == normalized)
            return &entry;
    }
    return nullptr;
}

void TestBsaV104(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> statData = PatternBytes(4096, 1);
    const std::vector<uint8_t> otherData = PatternBytes(777, 9);
    const std::vector<uint8_t> texData = PatternBytes(5000, 5);
    const std::vector<BsaSpec> specs = {
        Spec("meshes\\test", "stat.nif", statData, true),
        Spec("meshes\\test", "other.nif", otherData, false),
        Spec("textures\\test", "tex.dds", texData, true),
    };
    const std::vector<uint8_t> archive = BuildBsa(104, 0x4u, specs, 4);
    CHECK(GetU32(archive, 0) == 0x00415342u);
    CHECK(GetU32(archive, 4) == 104u);

    BsaReader mem;
    std::string error;
    CHECK(mem.LoadMemory(archive.data(), archive.size(), &error));
    CHECK(error.empty());
    CHECK(mem.IsLoaded());
    CHECK(!mem.IsFileBacked());
    CHECK(mem.EntryCount() == 3);
    CHECK(mem.Contains("meshes/test/stat.nif"));
    CHECK(mem.Contains("MESHES\\TEST\\OTHER.NIF"));
    CHECK(mem.Contains("textures/test/tex.dds"));
    CHECK(!mem.Contains("meshes/test/missing.nif"));

    const BsaReader::Entry *statEntry = FindEntry(mem, "meshes/test/stat.nif");
    const BsaReader::Entry *otherEntry = FindEntry(mem, "meshes/test/other.nif");
    CHECK(statEntry != nullptr && statEntry->compressed && !statEntry->embedFileName);
    CHECK(otherEntry != nullptr && !otherEntry->compressed && otherEntry->size == otherData.size());
    CHECK(!mem.EntryNames().empty() && mem.EntryNames().size() == 3);

    std::vector<uint8_t> extracted;
    error.clear();
    CHECK(mem.Extract("meshes\\test\\stat.nif", extracted, &error));
    CHECK(extracted == statData);
    error.clear();
    CHECK(mem.Extract("TEXTURES/TEST/TEX.DDS", extracted, &error));
    CHECK(extracted == texData);
    error.clear();
    CHECK(mem.Extract("meshes/test/other.nif", extracted, &error));
    CHECK(extracted == otherData);
    error.clear();
    CHECK(!mem.Extract("meshes/test/missing.nif", extracted, &error));
    CHECK(!error.empty());

    const std::filesystem::path archivePath = tempDir / "m17_v104.bsa";
    CHECK(WriteBytes(archivePath, archive));
    BsaReader disk;
    error.clear();
    CHECK(disk.LoadFile(archivePath.u8string(), &error));
    CHECK(error.empty());
    CHECK(disk.IsLoaded());
    CHECK(disk.IsFileBacked());
    CHECK(disk.Path() == archivePath.u8string());
    CHECK(disk.EntryCount() == 3);
    CHECK(disk.Extract("meshes/test/stat.nif", extracted, &error));
    CHECK(extracted == statData);
    error.clear();
    CHECK(disk.Extract("meshes/test/other.nif", extracted, &error));
    CHECK(extracted == otherData);

    // Lazy check: corrupt the compressed entry on disk after indexing; the untouched
    // stored entry must still extract, while the corrupted entry fails on demand.
    const BsaReader::Entry *diskStat = FindEntry(disk, "meshes/test/stat.nif");
    CHECK(diskStat != nullptr);
    if (diskStat != nullptr) {
        {
            std::fstream file(archivePath, std::ios::binary | std::ios::in | std::ios::out);
            CHECK(static_cast<bool>(file));
            file.seekp(static_cast<std::streamoff>(diskStat->offset + 4u), std::ios::beg);
            const char zero = 0;
            file.write(&zero, 1);
            CHECK(static_cast<bool>(file));
        }
        error.clear();
        CHECK(!disk.Extract("meshes/test/stat.nif", extracted, &error));
        CHECK(!error.empty());
        error.clear();
        CHECK(disk.Extract("meshes/test/other.nif", extracted, &error));
        CHECK(extracted == otherData);
    }

    int rejected = 0;

    // An archive without the archive-compress flag uses the per-file bit inverted.
    {
        const std::vector<BsaSpec> inverted = {
            Spec("meshes\\plain", "packed.nif", statData, true),
            Spec("meshes\\plain", "stored.nif", otherData, false),
        };
        const std::vector<uint8_t> bytes = BuildBsa(104, 0x0u, inverted);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        const BsaReader::Entry *packedEntry = FindEntry(rd, "meshes/plain/packed.nif");
        const BsaReader::Entry *storedEntry = FindEntry(rd, "meshes/plain/stored.nif");
        CHECK(packedEntry != nullptr && packedEntry->compressed);
        CHECK(storedEntry != nullptr && !storedEntry->compressed);
        CHECK(rd.Extract("meshes/plain/packed.nif", extracted, &error) && extracted == statData);
        error.clear();
        CHECK(rd.Extract("meshes/plain/stored.nif", extracted, &error) && extracted == otherData);
    }

    {
        BsaReader bad;
        error.clear();
        CHECK(!bad.LoadMemory(nullptr, 0, &error));
        CHECK(!error.empty());
        error.clear();
        CHECK(!bad.LoadMemory(archive.data(), 16, &error));
        error.clear();
        std::vector<uint8_t> garbage = archive;
        garbage[0] = 'N';
        CHECK(!bad.LoadMemory(garbage.data(), garbage.size(), &error));
        CHECK(error.find("unknown BSA magic") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> bad = archive;
        PutU32(bad, 4, 106);
        BsaReader rd;
        error.clear();
        CHECK(!rd.LoadMemory(bad.data(), bad.size(), &error));
        CHECK(error.find("unsupported BSA version") != std::string::npos);
        ++rejected;
    }
    {
        const std::vector<uint8_t> bytes = BuildBsa(104, 0x4u | 0x40u, specs);
        BsaReader rd;
        error.clear();
        CHECK(!rd.LoadMemory(bytes.data(), bytes.size(), &error));
        CHECK(error.find("Xbox") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> bad = archive;
        PutU32(bad, 20, GetU32(bad, 20) + 1);
        BsaReader rd;
        error.clear();
        CHECK(!rd.LoadMemory(bad.data(), bad.size(), &error));
        CHECK(error.find("folder file counts") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> bad = archive;
        bad.resize(bad.size() - 1);
        BsaReader rd;
        error.clear();
        CHECK(!rd.LoadMemory(bad.data(), bad.size(), &error));
        CHECK(!error.empty());
        ++rejected;
    }
    {
        std::vector<uint8_t> bad = archive;
        const BsaReader::Entry *entry = statEntry;
        if (entry != nullptr)
            bad[static_cast<size_t>(entry->offset) + 4u] = 0;
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bad.data(), bad.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/stat.nif", extracted, &error));
        CHECK(!error.empty());
        ++rejected;
    }
    {
        Bytes raw;
        raw.b = statData;
        Bytes payload;
        payload.U32(static_cast<uint32_t>(statData.size()) + 3u);
        payload.Append(ZlibCompress(raw));
        const std::vector<BsaSpec> overrideSpecs = {
            OverrideSpec("meshes\\test", "bad.nif", payload.b),
        };
        const std::vector<uint8_t> bytes = BuildBsa(104, 0x4u, overrideSpecs);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/bad.nif", extracted, &error));
        CHECK(!error.empty());
        ++rejected;
    }

    BsaReader unloaded;
    error.clear();
    CHECK(!unloaded.Extract("meshes/test/stat.nif", extracted, &error));
    CHECK(error.find("not loaded") != std::string::npos);

    std::printf("M17 BSA v104: entries=3 zlib+stored memory+file lazy=ok corrupt=%d rejected\n", rejected);
}

void TestBsaV105(const std::filesystem::path &tempDir)
{
    const std::vector<uint8_t> meshData = PatternBytes(6000, 3);
    const std::vector<uint8_t> texData = PatternBytes(2048, 11);
    const std::vector<BsaSpec> specs = {
        Spec("meshes\\test", "compressed.nif", meshData, true),
        Spec("textures\\test", "tex.dds", texData, true),
    };
    const std::vector<uint8_t> archive = BuildBsa(105, 0x4u | 0x100u, specs, 8);
    CHECK(GetU32(archive, 4) == 105u);

    BsaReader mem;
    std::string error;
    CHECK(mem.LoadMemory(archive.data(), archive.size(), &error));
    CHECK(error.empty());
    CHECK(mem.EntryCount() == 2);
    CHECK(mem.Contains("meshes/test/compressed.nif"));
    CHECK(mem.Contains("textures/test/tex.dds"));
    const BsaReader::Entry *meshEntry = FindEntry(mem, "meshes/test/compressed.nif");
    const BsaReader::Entry *texEntry = FindEntry(mem, "textures/test/tex.dds");
    CHECK(meshEntry != nullptr && meshEntry->compressed && meshEntry->embedFileName);
    CHECK(texEntry != nullptr && texEntry->compressed && texEntry->embedFileName);

    std::vector<uint8_t> extracted;
    error.clear();
    CHECK(mem.Extract("meshes/test/compressed.nif", extracted, &error));
    CHECK(extracted == meshData);
    error.clear();
    CHECK(mem.Extract("textures/test/tex.dds", extracted, &error));
    CHECK(extracted == texData);

    const std::filesystem::path archivePath = tempDir / "m17_v105.bsa";
    CHECK(WriteBytes(archivePath, archive));
    BsaReader disk;
    error.clear();
    CHECK(disk.LoadFile(archivePath.u8string(), &error));
    CHECK(error.empty());
    CHECK(disk.IsFileBacked());
    CHECK(disk.EntryCount() == 2);
    error.clear();
    CHECK(disk.Extract("meshes/test/compressed.nif", extracted, &error));
    CHECK(extracted == meshData);

    int rejected = 0;

    // No archive-compress flag, per-file bit set => LZ4 compressed entry.
    {
        const std::vector<BsaSpec> inverted = {
            Spec("meshes\\plain", "stored.nif", meshData, false),
            Spec("meshes\\plain", "packed.nif", texData, true),
        };
        const std::vector<uint8_t> bytes = BuildBsa(105, 0x0u, inverted);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        CHECK(rd.Contains("meshes/plain/stored.nif"));
        const BsaReader::Entry *stored = FindEntry(rd, "meshes/plain/stored.nif");
        const BsaReader::Entry *packed = FindEntry(rd, "meshes/plain/packed.nif");
        CHECK(stored != nullptr && !stored->compressed && !stored->embedFileName);
        CHECK(packed != nullptr && packed->compressed && !packed->embedFileName);
        error.clear();
        CHECK(rd.Extract("meshes/plain/stored.nif", extracted, &error) && extracted == meshData);
        error.clear();
        CHECK(rd.Extract("meshes/plain/packed.nif", extracted, &error) && extracted == texData);
    }

    Bytes meshRaw;
    meshRaw.b = meshData;
    const Bytes frame = Lz4Frame(meshRaw);
    CHECK(!frame.b.empty());

    auto buildOverride = [&](const std::vector<uint8_t> &payload, uint32_t flags) {
        const std::vector<BsaSpec> overrideSpecs = {OverrideSpec("meshes\\test", "bad.nif", payload)};
        return BuildBsa(105, flags, overrideSpecs);
    };

    {
        Bytes payload;
        payload.U32(static_cast<uint32_t>(meshData.size()));
        Bytes truncated = frame;
        truncated.b.resize(truncated.b.size() - 2);
        payload.Append(truncated);
        const std::vector<uint8_t> bytes = buildOverride(payload.b, 0x4u);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/bad.nif", extracted, &error));
        CHECK(error.find("LZ4") != std::string::npos);
        ++rejected;
    }
    {
        Bytes payload;
        payload.U32(static_cast<uint32_t>(meshData.size()));
        payload.Append(frame);
        payload.U8(0xaa);
        const std::vector<uint8_t> bytes = buildOverride(payload.b, 0x4u);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/bad.nif", extracted, &error));
        CHECK(error.find("trailing bytes after LZ4") != std::string::npos);
        ++rejected;
    }
    {
        Bytes payload;
        payload.U32(static_cast<uint32_t>(meshData.size()) + 2u);
        payload.Append(frame);
        const std::vector<uint8_t> bytes = buildOverride(payload.b, 0x4u);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/bad.nif", extracted, &error));
        CHECK(error.find("LZ4 uncompressed size mismatch") != std::string::npos);
        ++rejected;
    }
    {
        Bytes payload;
        payload.U32(static_cast<uint32_t>(meshData.size()));
        payload.Zeros(8);
        const std::vector<uint8_t> bytes = buildOverride(payload.b, 0x4u);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/bad.nif", extracted, &error));
        CHECK(error.find("LZ4") != std::string::npos);
        ++rejected;
    }
    {
        std::vector<uint8_t> payload = {0x7f};
        const std::vector<uint8_t> bytes = buildOverride(payload, 0x4u | 0x100u);
        BsaReader rd;
        error.clear();
        CHECK(rd.LoadMemory(bytes.data(), bytes.size(), &error));
        error.clear();
        CHECK(!rd.Extract("meshes/test/bad.nif", extracted, &error));
        CHECK(error.find("embedded filename") != std::string::npos);
        ++rejected;
    }

    std::printf("M17 BSA v105: entries=2 LZ4+embedded memory+file corrupt=%d rejected\n", rejected);
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m17_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestTes4Esm(tempDir);
    TestBsaV104(tempDir);
    TestBsaV105(tempDir);

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
