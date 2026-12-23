// Standalone M22 test (no QtTest): .esp overlay merging for TES3/TES4/TES5,
// PIE CLI validation, --data-dir master resolution and exit pose JSON round-trip.
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"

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
    void I16(int16_t v) { U16(static_cast<uint16_t>(v)); }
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

bool WriteBytes(const std::filesystem::path &path, const Bytes &bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(bytes.b.data()), static_cast<std::streamsize>(bytes.b.size()));
    return static_cast<bool>(out);
}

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
               ("openck_m22_" + tag + "_" + std::to_string(GetCurrentProcessId()));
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

// ---- TES3 fixtures -----------------------------------------------------------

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

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *modelPath, const char *fullName)
{
    Bytes payload;
    Bytes name;
    name.ZStr(editorId);
    AddTes3Sub(payload, "NAME", name);
    Bytes full;
    full.ZStr(fullName);
    AddTes3Sub(payload, "FNAM", full);
    Bytes modl;
    modl.ZStr(modelPath);
    AddTes3Sub(payload, "MODL", modl);
    AddTes3Record(out, type, payload);
}

void AddTes3Ref(Bytes &cell, uint32_t refNum, const char *base, float x, float y, float z, float rz,
                float scale = 1.0f)
{
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(cell, "FRMR", frmr);
    Bytes name;
    name.ZStr(base);
    AddTes3Sub(cell, "NAME", name);
    if (scale != 1.0f) {
        Bytes xscl;
        xscl.F32(scale);
        AddTes3Sub(cell, "XSCL", xscl);
    }
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(rz);
    AddTes3Sub(cell, "DATA", data);
}

Bytes BuildTes3Base()
{
    Bytes out;
    AppendTes3Header(out);
    AddTes3Object(out, "STAT", "base_stat", "meshes/base.nif", "Base Stat");
    AddTes3Object(out, "STAT", "keep_stat", "meshes/keep.nif", "Keep Stat");

    Bytes interiorRefs;
    AddTes3Ref(interiorRefs, 1, "base_stat", 10.0f, 20.0f, 30.0f, 0.0f, 1.0f);
    AddTes3Ref(interiorRefs, 2, "keep_stat", 40.0f, 50.0f, 60.0f, 0.0f, 1.0f);
    // Wrap the subrecord stream as one CELL payload via AddTes3Record directly.
    Bytes cell;
    Bytes name;
    name.ZStr("TestInterior");
    AddTes3Sub(cell, "NAME", name);
    Bytes data;
    data.U32(1);
    data.I32(0);
    data.I32(0);
    AddTes3Sub(cell, "DATA", data);
    cell.Append(interiorRefs);
    AddTes3Record(out, "CELL", cell);
    return out;
}

Bytes BuildTes3Patch()
{
    Bytes out;
    AppendTes3Header(out, "base.esm");
    AddTes3Object(out, "STAT", "base_stat", "meshes/patched.nif", "Patched Stat");
    AddTes3Object(out, "STAT", "new_stat", "meshes/new.nif", "New Stat");

    Bytes cell;
    Bytes name;
    name.ZStr("TestInterior");
    AddTes3Sub(cell, "NAME", name);
    Bytes data;
    data.U32(1);
    data.I32(0);
    data.I32(0);
    AddTes3Sub(cell, "DATA", data);
    AddTes3Ref(cell, 1, "base_stat", 100.0f, 200.0f, 300.0f, 0.5f, 2.0f);
    AddTes3Ref(cell, 3, "new_stat", -40.0f, 50.0f, 60.0f, 0.0f, 1.5f);
    AddTes3Record(out, "CELL", cell);

    Bytes newCell;
    Bytes newName;
    newName.ZStr("PatchCell");
    AddTes3Sub(newCell, "NAME", newName);
    Bytes newData;
    newData.U32(1);
    newData.I32(0);
    newData.I32(0);
    AddTes3Sub(newCell, "DATA", newData);
    AddTes3Ref(newCell, 1, "new_stat", 1.0f, 2.0f, 3.0f, 0.0f, 1.0f);
    AddTes3Record(out, "CELL", newCell);
    return out;
}

const EsmRef *FindRefByEditorId(const EsmCell &cell, const std::string &editorId)
{
    const std::string key = LowerAscii(editorId);
    for (const EsmRef &ref : cell.refs) {
        if (LowerAscii(ref.editorId) == key)
            return &ref;
    }
    return nullptr;
}

void CheckTes3Overlay(const EsmPlugin &esm, const char *label)
{
    CHECK(esm.format == EsmPlugin::Tes3);
    CHECK(esm.masterNames.size() == 1u);
    CHECK(!esm.masterNames.empty() && esm.masterNames[0] == "base.esm");
    CHECK(esm.objects.size() == 3u);
    CHECK(esm.cells.size() == 2u);
    CHECK(esm.overlayObjectsOverridden == 1u);
    CHECK(esm.overlayRefsOverridden == 1u);
    CHECK(esm.overlayRefsAdded == 1u);
    CHECK(esm.overlayCellsAdded == 1u);

    const EsmObject *baseStat = esm.FindObjectByEditorId("BASE_STAT");
    CHECK(baseStat != nullptr);
    if (baseStat != nullptr) {
        CHECK(baseStat->modelPath == "meshes/patched.nif");
        CHECK(baseStat->fullName == "Patched Stat");
        CHECK(esm.FindObject(baseStat->formId) == baseStat);
    }
    const EsmObject *keepStat = esm.FindObjectByEditorId("keep_stat");
    CHECK(keepStat != nullptr);
    if (keepStat != nullptr) {
        CHECK(keepStat->modelPath == "meshes/keep.nif");
        CHECK(keepStat->fullName == "Keep Stat");
    }
    const EsmObject *newStat = esm.FindObjectByEditorId("new_stat");
    CHECK(newStat != nullptr);
    if (newStat != nullptr) {
        CHECK(newStat->modelPath == "meshes/new.nif");
        CHECK(newStat->fullName == "New Stat");
        CHECK(esm.FindObject(newStat->formId) == newStat);
    }

    const EsmCell *cell = esm.FindCell("TestInterior");
    CHECK(cell != nullptr);
    if (cell != nullptr) {
        CHECK(cell->refs.size() == 3u);
        const EsmRef *moved = FindRefByEditorId(*cell, "base_stat#1");
        CHECK(moved != nullptr);
        if (moved != nullptr) {
            CHECK_NEAR(moved->position.x, 100.0f, 1e-3f);
            CHECK_NEAR(moved->position.y, 200.0f, 1e-3f);
            CHECK_NEAR(moved->position.z, 300.0f, 1e-3f);
            CHECK_NEAR(moved->rotation.z, 0.5f, 1e-5f);
            CHECK_NEAR(moved->scale, 2.0f, 1e-5f);
            CHECK(moved->baseFormId != 0 && esm.FindObject(moved->baseFormId) == baseStat);
            const EsmCell *ownerCell = nullptr;
            CHECK(esm.FindRef(moved->formId, &ownerCell) == moved);
            CHECK(ownerCell == cell);
        }
        const EsmRef *kept = FindRefByEditorId(*cell, "keep_stat#2");
        CHECK(kept != nullptr);
        if (kept != nullptr) {
            CHECK_NEAR(kept->position.x, 40.0f, 1e-3f);
            CHECK_NEAR(kept->position.y, 50.0f, 1e-3f);
            CHECK_NEAR(kept->position.z, 60.0f, 1e-3f);
        }
        const EsmRef *added = FindRefByEditorId(*cell, "new_stat#3");
        CHECK(added != nullptr);
        if (added != nullptr) {
            CHECK_NEAR(added->position.x, -40.0f, 1e-3f);
            CHECK_NEAR(added->position.y, 50.0f, 1e-3f);
            CHECK_NEAR(added->position.z, 60.0f, 1e-3f);
            CHECK(added->baseFormId != 0 && esm.FindObject(added->baseFormId) == newStat);
        }
    }
    const EsmCell *patchCell = esm.FindCell("PatchCell");
    CHECK(patchCell != nullptr);
    if (patchCell != nullptr) {
        CHECK(patchCell->IsInterior());
        CHECK(patchCell->refs.size() == 1u);
        const EsmRef *added = FindRefByEditorId(*patchCell, "new_stat#1");
        CHECK(added != nullptr);
        if (added != nullptr) {
            CHECK_NEAR(added->position.x, 1.0f, 1e-3f);
            CHECK_NEAR(added->position.y, 2.0f, 1e-3f);
            CHECK_NEAR(added->position.z, 3.0f, 1e-3f);
        }
    }
    if (g_failures != 0)
        std::fprintf(stderr, "M22 TES3 overlay (%s) had failures\n", label);
}

void TestTes3Overlay()
{
    TempDir tmp("tes3");
    const std::filesystem::path dataDir = tmp.path / "Data";
    const std::filesystem::path staging = tmp.path / "Staging";
    const std::filesystem::path basePath = dataDir / "base.esm";
    const std::filesystem::path patchPath = staging / "patch.esp";
    CHECK(WriteBytes(basePath, BuildTes3Base()));
    CHECK(WriteBytes(patchPath, BuildTes3Patch()));

    EsmPlugin overlay;
    std::string error;
    CHECK(EsmReader::LoadWithOverlay(patchPath.u8string(), {}, dataDir.u8string(), overlay, error));
    if (!error.empty())
        std::fprintf(stderr, "M22 TES3 overlay error: %s\n", error.c_str());
    CheckTes3Overlay(overlay, "auto data-dir");

    EsmPlugin explicitOverlay;
    error.clear();
    CHECK(EsmReader::LoadWithOverlay(patchPath.u8string(), {basePath.u8string()}, "", explicitOverlay, error));
    if (!error.empty())
        std::fprintf(stderr, "M22 TES3 explicit master error: %s\n", error.c_str());
    CheckTes3Overlay(explicitOverlay, "explicit --master");

    const Bytes baseBytes = BuildTes3Base();
    const Bytes patchBytes = BuildTes3Patch();
    EsmPlugin baseMem, patchMem;
    error.clear();
    CHECK(EsmReader::Parse(baseBytes.b.data(), baseBytes.b.size(), baseMem, error));
    CHECK(EsmReader::Parse(patchBytes.b.data(), patchBytes.b.size(), patchMem, error));
    error.clear();
    CHECK(EsmReader::ApplyOverlay(baseMem, patchMem, error));
    CHECK(baseMem.overlayRefsAdded == 1u);
    CHECK(baseMem.FindCell("TestInterior") != nullptr);
    if (baseMem.FindCell("TestInterior") != nullptr)
        CHECK(baseMem.FindCell("TestInterior")->refs.size() == 3u);
}

// ---- TES4/TES5 fixtures ------------------------------------------------------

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

Bytes MakeStatPayload(const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    payload.Append(MakeSubStr("EDID", editorId));
    payload.Append(MakeSubStr("FULL", fullName));
    payload.Append(MakeSubStr("MODL", modelPath));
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

Bytes BuildTes4Base()
{
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));

    Bytes statGroup;
    statGroup.Append(MakeRecord("STAT", 0x5001, 0, MakeStatPayload("BaseStat", "Base Stat", "meshes/base4.nif")));
    statGroup.Append(MakeRecord("STAT", 0x5002, 0, MakeStatPayload("KeepStat", "Keep Stat", "meshes/keep4.nif")));
    out.Append(MakeGrup(LabelTag("STAT"), 0, statGroup));

    Bytes refs;
    refs.Append(MakeRecord("REFR", 0x6001, 0, MakeRefPayload("RefOne", 0x5001, 10.0f, 20.0f, 30.0f, 1.5f)));
    refs.Append(MakeRecord("REFR", 0x6003, 0x800u, MakeRefPayload("RefDisabled", 0x5001, 1.0f, 2.0f, 3.0f)));
    out.Append(MakeInteriorCellGroup(0x2001, MakeCellRecord(0x2001, "TestInterior4", "Test Interior 4"), refs));

    Bytes keepRefs;
    keepRefs.Append(MakeRecord("REFR", 0x6010, 0, MakeRefPayload("KeepRef", 0x5002, 5.0f, 6.0f, 7.0f)));
    out.Append(MakeInteriorCellGroup(0x2002, MakeCellRecord(0x2002, "KeepInterior4", "Keep Interior 4"), keepRefs));
    return out;
}

Bytes BuildTes4Patch()
{
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload("base4.esm")));

    Bytes statGroup;
    statGroup.Append(
        MakeRecord("STAT", 0x5001, 0, MakeStatPayload("BaseStat", "Patched Stat", "meshes/patched4.nif")));
    out.Append(MakeGrup(LabelTag("STAT"), 0, statGroup));

    Bytes refs;
    refs.Append(MakeRecord("REFR", 0x6001, 0, MakeRefPayload("RefOne", 0x5001, 400.0f, 500.0f, 600.0f, 2.0f)));
    refs.Append(MakeRecord("REFR", 0x6003, 0, MakeRefPayload("RefDisabled", 0x5001, 11.0f, 12.0f, 13.0f)));
    refs.Append(MakeRecord("REFR", 0x6002, 0, MakeRefPayload("RefTwo", 0x5001, 70.0f, 80.0f, 90.0f)));
    out.Append(MakeInteriorCellGroup(0x2001, MakeCellRecord(0x2001, "TestInterior4", "Test Interior 4"), refs));

    Bytes newRefs;
    newRefs.Append(MakeRecord("REFR", 0x6004, 0, MakeRefPayload("NewCellRef", 0x5001, 2.0f, 4.0f, 6.0f)));
    out.Append(MakeInteriorCellGroup(0x2003, MakeCellRecord(0x2003, "NewInterior4", "New Interior 4"), newRefs));
    return out;
}

void CheckTes4Overlay(const EsmPlugin &esm, const char *label)
{
    CHECK(esm.format == EsmPlugin::Tes4Tes5);
    CHECK(esm.masterNames.size() == 1u);
    CHECK(!esm.masterNames.empty() && esm.masterNames[0] == "base4.esm");
    CHECK(esm.objects.size() == 2u);
    CHECK(esm.cells.size() == 3u);
    CHECK(esm.overlayObjectsOverridden == 1u);
    CHECK(esm.overlayRefsOverridden == 2u);
    CHECK(esm.overlayRefsAdded == 2u);
    CHECK(esm.overlayCellsAdded == 1u);

    const EsmObject *baseStat = esm.FindObject(0x5001);
    CHECK(baseStat != nullptr);
    if (baseStat != nullptr) {
        CHECK(baseStat->modelPath == "meshes/patched4.nif");
        CHECK(baseStat->fullName == "Patched Stat");
        CHECK(esm.FindObjectByEditorId("basestat") == baseStat);
    }
    const EsmObject *keepStat = esm.FindObject(0x5002);
    CHECK(keepStat != nullptr);
    if (keepStat != nullptr) {
        CHECK(keepStat->modelPath == "meshes/keep4.nif");
        CHECK(keepStat->fullName == "Keep Stat");
    }

    const EsmRef *refOne = esm.FindRef(0x6001);
    CHECK(refOne != nullptr);
    if (refOne != nullptr) {
        CHECK_NEAR(refOne->position.x, 400.0f, 1e-3f);
        CHECK_NEAR(refOne->position.y, 500.0f, 1e-3f);
        CHECK_NEAR(refOne->position.z, 600.0f, 1e-3f);
        CHECK_NEAR(refOne->scale, 2.0f, 1e-5f);
        CHECK(refOne->cellFormId == 0x2001u);
    }
    const EsmRef *refDisabled = esm.FindRef(0x6003);
    CHECK(refDisabled != nullptr);
    if (refDisabled != nullptr) {
        CHECK(!refDisabled->initiallyDisabled);
        CHECK(esm.IsRefInitiallyEnabled(*refDisabled));
        CHECK_NEAR(refDisabled->position.x, 11.0f, 1e-3f);
    }
    const EsmRef *refTwo = esm.FindRef(0x6002);
    CHECK(refTwo != nullptr);
    if (refTwo != nullptr) {
        CHECK_NEAR(refTwo->position.x, 70.0f, 1e-3f);
        CHECK_NEAR(refTwo->position.y, 80.0f, 1e-3f);
        CHECK_NEAR(refTwo->position.z, 90.0f, 1e-3f);
        CHECK(refTwo->cellFormId == 0x2001u);
    }
    const EsmCell *testCell = esm.FindCell("TestInterior4");
    CHECK(testCell != nullptr);
    if (testCell != nullptr)
        CHECK(testCell->refs.size() == 3u);

    const EsmCell *newCell = esm.FindCell("NewInterior4");
    CHECK(newCell != nullptr);
    if (newCell != nullptr) {
        CHECK(newCell->formId == 0x2003u);
        CHECK(newCell->refs.size() == 1u);
        const EsmRef *newRef = esm.FindRef(0x6004);
        CHECK(newRef != nullptr);
        if (newRef != nullptr && newRef == &newCell->refs.front()) {
            CHECK_NEAR(newRef->position.x, 2.0f, 1e-3f);
            CHECK(newRef->cellFormId == 0x2003u);
        }
    }
    if (g_failures != 0)
        std::fprintf(stderr, "M22 TES4 overlay (%s) had failures\n", label);
}

void TestTes4Overlay()
{
    TempDir tmp("tes4");
    const std::filesystem::path dataDir = tmp.path / "Data";
    const std::filesystem::path staging = tmp.path / "Staging";
    const std::filesystem::path basePath = dataDir / "base4.esm";
    const std::filesystem::path patchPath = staging / "patch4.esp";
    CHECK(WriteBytes(basePath, BuildTes4Base()));
    CHECK(WriteBytes(patchPath, BuildTes4Patch()));

    EsmPlugin overlay;
    std::string error;
    CHECK(EsmReader::LoadWithOverlay(patchPath.u8string(), {}, dataDir.u8string(), overlay, error));
    if (!error.empty())
        std::fprintf(stderr, "M22 TES4 overlay error: %s\n", error.c_str());
    CheckTes4Overlay(overlay, "auto data-dir");

    EsmPlugin explicitOverlay;
    error.clear();
    CHECK(EsmReader::LoadWithOverlay(patchPath.u8string(), {basePath.u8string()}, "", explicitOverlay, error));
    if (!error.empty())
        std::fprintf(stderr, "M22 TES4 explicit master error: %s\n", error.c_str());
    CheckTes4Overlay(explicitOverlay, "explicit --master");

    const Bytes baseBytes = BuildTes4Base();
    const Bytes patchBytes = BuildTes4Patch();
    EsmPlugin baseMem, patchMem;
    error.clear();
    CHECK(EsmReader::Parse(baseBytes.b.data(), baseBytes.b.size(), baseMem, error));
    CHECK(EsmReader::Parse(patchBytes.b.data(), patchBytes.b.size(), patchMem, error));
    error.clear();
    CHECK(EsmReader::ApplyOverlay(baseMem, patchMem, error));
    CHECK(baseMem.overlayRefsAdded == 2u);
    const EsmRef *refOne = baseMem.FindRef(0x6001);
    CHECK(refOne != nullptr);
    if (refOne != nullptr)
        CHECK_NEAR(refOne->position.x, 400.0f, 1e-3f);
    CHECK(baseMem.FindCell("NewInterior4") != nullptr);
}

// ---- CLI validation and live Sunforge smoke ---------------------------------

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
    const std::wstring outPath = std::wstring(tempDir) + L"openck_m22_proc_" +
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

void TestCliValidation(const std::filesystem::path &exe)
{
    if (exe.empty() || !std::filesystem::is_regular_file(exe)) {
        CHECK(false);
        return;
    }
    auto expectInvalid = [&](const std::vector<std::string> &args, const char *needle) {
        const ProcResult res = RunProcess(exe, args);
        CHECK(res.exitCode == 2);
        if (res.exitCode != 2)
            std::fprintf(stderr, "M22 CLI expected exit 2, got %d for output: %s\n", res.exitCode,
                         res.output.c_str());
        CHECK(res.output.find(needle) != std::string::npos);
        if (res.output.find(needle) == std::string::npos)
            std::fprintf(stderr, "M22 CLI expected '%s' in output: %s\n", needle, res.output.c_str());
    };
    expectInvalid({"--game", "dummy.esm", "--spawn", "1,2"}, "spawn");
    expectInvalid({"--game", "dummy.esm", "--spawn", "1,2,nan"}, "spawn");
    expectInvalid({"--game", "dummy.esm", "--spawn", "1,2,3,4"}, "spawn");
    expectInvalid({"--game", "dummy.esm", "--spawn"}, "requires");
    expectInvalid({"--game", "dummy.esm", "--yaw", "abc"}, "yaw");
    expectInvalid({"--game", "dummy.esm", "--pitch", "inf"}, "pitch");
    expectInvalid({"--game", "dummy.esm", "--master"}, "master");

    // Valid PIE options must parse and reach ownership/load validation rather than flag errors.
    const ProcResult validParse = RunProcess(
        exe, {"--game", "nonexistent_m22_plugin.esm", "--play-in-editor", "--spawn", "1,2.5,3", "--yaw", "0.5",
              "--pitch", "0.2", "--no-ground-snap", "--data-dir", ".", "--master", "nonexistent_master.esm",
              "--exit-pose-file", "unused_pose.json"});
    CHECK(validParse.exitCode == 2);
    CHECK(validParse.output.find("Ownership verification failed") != std::string::npos);
    CHECK(validParse.output.find("invalid --spawn") == std::string::npos);
    CHECK(validParse.output.find("invalid --yaw") == std::string::npos);
    CHECK(validParse.output.find("invalid --pitch") == std::string::npos);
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
    while (pos < json.size() && json[pos] != '"') {
        out.push_back(json[pos++]);
    }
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

void TestLiveSunforgeOverlay(const std::filesystem::path &exe)
{
    if (exe.empty() || !std::filesystem::is_regular_file(exe)) {
        std::printf("M22 live Sunforge overlay: skipped (openck_engine.exe not found)\n");
        return;
    }
    std::filesystem::path gameJson = std::filesystem::u8path("C:\\Users\\max\\Projects\\SunforgeTestGame\\game.json");
    std::error_code ec;
    const char *envGame = std::getenv("OPENCK_TEST_SUNFORGE_GAME");
    if (envGame != nullptr && *envGame != '\0') {
        const std::filesystem::path overridePath = std::filesystem::u8path(envGame);
        if (std::filesystem::is_regular_file(overridePath, ec))
            gameJson = overridePath;
    }
    if (!std::filesystem::is_regular_file(gameJson, ec)) {
        std::printf("M22 live Sunforge overlay: skipped (game.json not found)\n");
        return;
    }
    GameManifest manifest;
    std::string manifestError;
    if (!LoadGameManifest(gameJson.u8string(), manifest, manifestError)) {
        std::fprintf(stderr, "M22 live Sunforge manifest error: %s\n", manifestError.c_str());
        CHECK(false);
        return;
    }
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(manifest.pluginPath), ec)) {
        std::printf("M22 live Sunforge overlay: skipped (plugin file not found)\n");
        return;
    }
    const std::string masterName = std::filesystem::u8path(manifest.pluginPath).filename().u8string();

    Bytes patch;
    patch.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload(masterName.c_str())));

    Bytes statGroup;
    statGroup.Append(
        MakeRecord("STAT", 0x800u, 0,
                   MakeStatPayload("Starter_KeepFloor", "Sunforge Keep Floor", "meshes/openck_starter/keep_floor.nif")));
    patch.Append(MakeGrup(LabelTag("STAT"), 0, statGroup));

    Bytes refs;
    refs.Append(MakeRecord("REFR", 0x828u, 0, MakeRefPayload("Starter_HubBeaconRef", 0x803u, 0.0f, 360.0f, 0.0f)));
    refs.Append(MakeRecord("REFR", 0x901u, 0, MakeRefPayload("M22_AddedRef", 0x803u, 200.0f, 0.0f, 0.0f)));
    patch.Append(MakeInteriorCellGroup(
        0x81Bu, MakeCellRecord(0x81Bu, "Starter_SunforgeKeep", "Sunforge Keep"), refs));

    TempFileGuard patchFile{std::filesystem::temp_directory_path() /
                            ("openck_m22_sunforge_patch_" + std::to_string(GetCurrentProcessId()) + ".esp")};
    TempFileGuard poseSnap{std::filesystem::temp_directory_path() /
                           ("openck_m22_pose_snap_" + std::to_string(GetCurrentProcessId()) + ".json")};
    TempFileGuard poseExact{std::filesystem::temp_directory_path() /
                            ("openck_m22_pose_exact_" + std::to_string(GetCurrentProcessId()) + ".json")};
    if (!WriteBytes(patchFile.path, patch)) {
        CHECK(false);
        return;
    }
#ifdef _WIN32
    SetFileAttributesW(patchFile.path.wstring().c_str(), FILE_ATTRIBUTE_READONLY);
#endif

    const ProcResult snapped =
        RunProcess(exe, {"--headless-load", patchFile.path.u8string(), "--data-dir", manifest.dataDirPath,
                         "--cell", "Starter_SunforgeKeep", "--play-in-editor", "--spawn", "0,0.5,2", "--yaw",
                         "0.5", "--pitch", "-0.1", "--exit-pose-file", poseSnap.path.u8string()});
    CHECK(snapped.exitCode == 0);
    if (snapped.exitCode != 0)
        std::fprintf(stderr, "M22 live Sunforge headless output:\n%s\n", snapped.output.c_str());
    CHECK(snapped.output.find("overlay: masters=1") != std::string::npos);
    CHECK(snapped.output.find("objects_overridden=1") != std::string::npos);
    CHECK(snapped.output.find("refs_overridden=1") != std::string::npos);
    CHECK(snapped.output.find("refs_added=1") != std::string::npos);
    CHECK(snapped.output.find("refs=18 resolved=18 skipped=0 instances=18") != std::string::npos);
    CHECK(snapped.output.find("PASS: plugin cell loaded") != std::string::npos);

    const std::string snapJson = ReadText(poseSnap.path);
    std::string snapCell;
    double snapGx = 9.0, snapGy = 9.0, snapX = 9.0, snapY = 99.0, snapZ = 9.0, snapYaw = 9.0, snapPitch = 9.0;
    CHECK(ExtractJsonString(snapJson, "cell", snapCell));
    CHECK(snapCell == "Starter_SunforgeKeep");
    CHECK(ExtractJsonNumber(snapJson, "gridX", snapGx));
    CHECK(ExtractJsonNumber(snapJson, "gridY", snapGy));
    CHECK(ExtractJsonNumber(snapJson, "x", snapX));
    CHECK(ExtractJsonNumber(snapJson, "y", snapY));
    CHECK(ExtractJsonNumber(snapJson, "z", snapZ));
    CHECK(ExtractJsonNumber(snapJson, "yaw", snapYaw));
    CHECK(ExtractJsonNumber(snapJson, "pitch", snapPitch));
    CHECK_NEAR(snapGx, 0.0, 1e-6);
    CHECK_NEAR(snapGy, 0.0, 1e-6);
    CHECK_NEAR(snapX, 0.0, 0.2);
    CHECK(snapY > -0.4 && snapY < 0.3);
    CHECK_NEAR(snapZ, 2.0, 0.1);
    CHECK_NEAR(snapYaw, 0.5, 1e-4);
    CHECK_NEAR(snapPitch, -0.1, 1e-4);
    CHECK(!std::filesystem::exists(std::filesystem::u8path(poseSnap.path.u8string() + ".tmp"), ec));

    const ProcResult exact =
        RunProcess(exe, {"--headless-load", patchFile.path.u8string(), "--data-dir", manifest.dataDirPath,
                         "--cell", "Starter_SunforgeKeep", "--play-in-editor", "--spawn", "0,0.5,2",
                         "--no-ground-snap", "--yaw", "-0.25", "--pitch", "2.5", "--exit-pose-file",
                         poseExact.path.u8string()});
    CHECK(exact.exitCode == 0);
    if (exact.exitCode != 0)
        std::fprintf(stderr, "M22 live Sunforge exact-pose output:\n%s\n", exact.output.c_str());
    CHECK(exact.output.find("overlay: masters=1") != std::string::npos);
    const std::string exactJson = ReadText(poseExact.path);
    double exactY = 99.0, exactPitch = 99.0, exactYaw = 99.0;
    CHECK(ExtractJsonNumber(exactJson, "y", exactY));
    CHECK(ExtractJsonNumber(exactJson, "pitch", exactPitch));
    CHECK(ExtractJsonNumber(exactJson, "yaw", exactYaw));
    CHECK_NEAR(exactY, 0.5, 0.05);
    CHECK_NEAR(exactPitch, 1.5, 1e-4);
    CHECK_NEAR(exactYaw, -0.25, 1e-4);

    std::printf("M22 live Sunforge overlay: exit=%d refs=18 instances=18 snap_y=%.3f exact_y=%.3f "
                "yaw=%.2f pitch=%.2f\n",
                snapped.exitCode, snapY, exactY, snapYaw, snapPitch);
}

} // namespace

int main()
{
    TestTes3Overlay();
    TestTes4Overlay();
    const std::filesystem::path exe = EngineExecutable();
    TestCliValidation(exe);
    TestLiveSunforgeOverlay(exe);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
