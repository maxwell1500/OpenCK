// Standalone M19 test (no QtTest): TES4/TES5 WRLD/CELL/LAND lazy 33x33 parsing,
// terrain mesh + Jolt raycast, 3x3 exterior streaming at 4096-unit cells, and
// conditional live Skyrim Riverwood exterior smoke.
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "PhysicsWorld.hpp"

#include <zlib.h>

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
#include <limits>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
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

// ---- TES4/TES5 ESM builder helpers -------------------------------------------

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

Bytes MakeSubF32(const std::string &tag, float v)
{
    Bytes body;
    body.F32(v);
    return MakeSub(tag, body);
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

Bytes CompressEsmPayload(const Bytes &plain)
{
    Bytes out;
    out.U32(static_cast<uint32_t>(plain.b.size()));
    out.Append(ZlibCompress(plain));
    return out;
}

Bytes MakeTes4HeaderPayload()
{
    Bytes hedr;
    hedr.F32(1.7f);
    hedr.U32(0);
    hedr.U32(0x800);
    Bytes payload;
    payload.Append(MakeSub("HEDR", hedr));
    return payload;
}

// ---- Synthetic 33x33 LAND payload (Skyrim subrecord layout) ------------------

constexpr int kTes4Grid = 33;
constexpr uint32_t kLtexFormId = 0x200;
constexpr uint32_t kTxstFormId = 0x100;
constexpr uint32_t kWorldspaceFormId = 0x3c;

Bytes MakeVnmlBody()
{
    Bytes body;
    for (int i = 0; i < kTes4Grid * kTes4Grid; ++i) {
        body.U8(0);
        body.U8(0);
        body.U8(127);
    }
    return body;
}

// Height at vertex (x, y) = (offset + y + x) * 8 game units.
Bytes MakeVhgtBody(float offset)
{
    Bytes body;
    body.F32(offset);
    for (int y = 0; y < kTes4Grid; ++y) {
        for (int x = 0; x < kTes4Grid; ++x)
            body.U8(static_cast<uint8_t>(int8_t((y == 0 && x == 0) ? 0 : 1)));
    }
    body.Zeros(3);
    return body;
}

Bytes MakeVclrBody()
{
    Bytes body;
    for (int i = 0; i < kTes4Grid * kTes4Grid; ++i) {
        body.U8(64);
        body.U8(128);
        body.U8(32);
    }
    return body;
}

Bytes MakeDataBody(uint32_t flags)
{
    Bytes body;
    body.U32(flags);
    return body;
}

Bytes MakeBtxtBody(uint8_t quadrant, uint32_t formId)
{
    Bytes body;
    body.U32(formId);
    body.U8(quadrant);
    body.U8(0xff);
    body.U8(0xff);
    body.U8(0xff);
    return body;
}

Bytes MakeAtxtBody(uint8_t quadrant, uint8_t layer, uint32_t formId)
{
    Bytes body;
    body.U32(formId);
    body.U8(quadrant);
    body.U8(0x86);
    body.U8(layer);
    body.U8(0);
    return body;
}

Bytes MakeVtxtBody(const std::vector<uint16_t> &positions, const std::vector<float> &opacities)
{
    Bytes body;
    for (size_t i = 0; i < positions.size(); ++i) {
        body.U16(positions[i]);
        body.U16(0);
        body.F32(opacities[i]);
    }
    return body;
}

Bytes BuildTes4LandPayload(float offset)
{
    Bytes payload;
    payload.Append(MakeSub("DATA", MakeDataBody(4)));
    payload.Append(MakeSub("VNML", MakeVnmlBody()));
    payload.Append(MakeSub("VHGT", MakeVhgtBody(offset)));
    payload.Append(MakeSub("VCLR", MakeVclrBody()));
    for (uint8_t q = 0; q < 4; ++q)
        payload.Append(MakeSub("BTXT", MakeBtxtBody(q, kLtexFormId)));
    payload.Append(MakeSub("ATXT", MakeAtxtBody(0, 1, kLtexFormId)));
    payload.Append(MakeSub("VTXT", MakeVtxtBody({0, 17, 288}, {0.25f, 0.5f, 0.75f})));
    return payload;
}

Bytes BuildSyntheticTes4Plugin()
{
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));

    // LTEX precedes TXST on purpose: path resolution must be order-independent.
    Bytes ltexPayload;
    ltexPayload.Append(MakeSubStr("EDID", "TestLtex"));
    ltexPayload.Append(MakeSubU32("TNAM", kTxstFormId));
    out.Append(MakeGrup(LabelTag("LTEX"), 0, MakeRecord("LTEX", kLtexFormId, 0, ltexPayload)));

    Bytes txstPayload;
    txstPayload.Append(MakeSubStr("EDID", "TestTxst"));
    txstPayload.Append(MakeSubStr("TX00", "test\\ground.dds"));
    out.Append(MakeGrup(LabelTag("TXST"), 0, MakeRecord("TXST", kTxstFormId, 0, txstPayload)));

    Bytes wrldPayload;
    wrldPayload.Append(MakeSubStr("EDID", "Tamriel"));
    Bytes dnam;
    dnam.F32(-27000.0f);
    dnam.F32(-14000.0f);
    wrldPayload.Append(MakeSub("DNAM", dnam));
    wrldPayload.Append(MakeSubF32("NAM4", -14000.0f));

    Bytes subblockChildren;
    for (int32_t gy = -1; gy <= 1; ++gy) {
        for (int32_t gx = -1; gx <= 2; ++gx) {
            const int idx = (gy + 1) * 4 + (gx + 1);
            const uint32_t cellFormId = 0x1000u + static_cast<uint32_t>(idx);
            const std::string edid = "TestCell_" + std::to_string(gx) + "_" + std::to_string(gy);
            Bytes cellPayload;
            cellPayload.Append(MakeSubStr("EDID", edid));
            cellPayload.Append(MakeSubU8("DATA", 0));
            Bytes xclc;
            xclc.I32(gx);
            xclc.I32(gy);
            xclc.U32(0);
            cellPayload.Append(MakeSub("XCLC", xclc));
            if (gx == 0 && gy == 0) {
                cellPayload.Append(MakeSubF32("XCLW", -250.0f));
            } else if (gx == 0 && gy == -1) {
                cellPayload.Append(MakeSubF32("XCLW", std::numeric_limits<float>::max()));
            }
            const Bytes cellRecord = MakeRecord("CELL", cellFormId, 0, cellPayload);
            const Bytes landPayload = CompressEsmPayload(BuildTes4LandPayload(10.0f));
            const Bytes landRecord = MakeRecord("LAND", 0x2000u + static_cast<uint32_t>(idx), 0x00040000u, landPayload);
            const Bytes group9 = MakeGrup(LabelId(cellFormId), 9, landRecord);
            const Bytes group6 = MakeGrup(LabelId(cellFormId), 6, group9);
            subblockChildren.Append(cellRecord);
            subblockChildren.Append(group6);
        }
    }
    const Bytes extSubblock = MakeGrup(LabelXY(0, 0), 5, subblockChildren);
    const Bytes extBlock = MakeGrup(LabelXY(0, 0), 4, extSubblock);
    Bytes worldChildren;
    worldChildren.Append(MakeRecord("WRLD", kWorldspaceFormId, 0, wrldPayload));
    worldChildren.Append(MakeGrup(LabelId(kWorldspaceFormId), 1, extBlock));
    out.Append(MakeGrup(LabelTag("WRLD"), 0, worldChildren));
    return out;
}

Bytes BuildSyntheticAiPlugin()
{
    Bytes out;
    out.Append(MakeRecord("TES4", 0, 0, MakeTes4HeaderPayload()));

    Bytes statPayload;
    statPayload.Append(MakeSubStr("EDID", "TestMarkerBase"));
    out.Append(MakeGrup(LabelTag("STAT"), 0, MakeRecord("STAT", 0x5001, 0, statPayload)));

    Bytes packPayload;
    packPayload.Append(MakeSubStr("EDID", "TestPack"));
    Bytes pkdt;
    pkdt.U32(0);
    pkdt.U8(18);
    pkdt.U8(0);
    pkdt.U8(1);
    pkdt.U8(0);
    pkdt.U16(3);
    pkdt.Zeros(2);
    packPayload.Append(MakeSub("PKDT", pkdt));
    Bytes pkcu;
    pkcu.U32(0);
    pkcu.U32(0);
    pkcu.U32(1);
    packPayload.Append(MakeSub("PKCU", pkcu));
    Bytes psdt;
    psdt.U8(0xff);
    psdt.U8(0xff);
    psdt.U8(0);
    psdt.U8(9);
    psdt.U8(30);
    psdt.Zeros(3);
    psdt.U32(120);
    packPayload.Append(MakeSub("PSDT", psdt));
    Bytes pldt;
    pldt.U32(0);
    pldt.U32(0x6001);
    pldt.U32(256);
    packPayload.Append(MakeSub("PLDT", pldt));
    Bytes ptda;
    ptda.U32(0);
    ptda.U32(0x6001);
    ptda.U32(0);
    packPayload.Append(MakeSub("PTDA", ptda));
    Bytes ctda;
    ctda.U8(0);
    ctda.U8(0);
    ctda.U16(0);
    ctda.F32(0.0f);
    ctda.U16(248);
    ctda.U16(0);
    ctda.U32(0x7001);
    ctda.U32(0);
    ctda.U32(0);
    ctda.U32(0);
    ctda.I32(-1);
    packPayload.Append(MakeSub("CTDA", ctda));
    out.Append(MakeGrup(LabelTag("PACK"), 0, MakeRecord("PACK", 0x4001, 0, packPayload)));

    auto makeRef = [&](const std::string &edid, float x, bool xesp, uint32_t parent, uint32_t xflags) {
        Bytes p;
        p.Append(MakeSubStr("EDID", edid));
        p.Append(MakeSubU32("NAME", 0x5001));
        Bytes data;
        data.F32(x);
        data.F32(0.0f);
        data.F32(0.0f);
        data.Zeros(12);
        p.Append(MakeSub("DATA", data));
        if (xesp) {
            Bytes x;
            x.U32(parent);
            x.U32(xflags);
            p.Append(MakeSub("XESP", x));
        }
        return p;
    };

    Bytes cellPayload;
    cellPayload.Append(MakeSubStr("EDID", "TestAI"));
    cellPayload.Append(MakeSubStr("FULL", "Test AI"));
    cellPayload.Append(MakeSubU8("DATA", 1));
    Bytes refs;
    refs.Append(MakeRecord("REFR", 0x6001, 0, makeRef("MarkerRef", 10.0f, false, 0, 0)));
    refs.Append(MakeRecord("REFR", 0x6002, 0x800, makeRef("DisabledParent", 20.0f, false, 0, 0)));
    refs.Append(MakeRecord("REFR", 0x6003, 0, makeRef("ChildDisabled", 30.0f, true, 0x6002, 0)));
    refs.Append(MakeRecord("REFR", 0x6004, 0, makeRef("ChildOpposite", 40.0f, true, 0x6002, 1)));
    refs.Append(MakeRecord("REFR", 0x6005, 0, makeRef("ChildEnabledParent", 50.0f, true, 0x6001, 0)));
    Bytes cellChildren;
    cellChildren.Append(MakeGrup(LabelId(0x2001), 9, refs));
    Bytes subblockChildren;
    subblockChildren.Append(MakeRecord("CELL", 0x2001, 0, cellPayload));
    subblockChildren.Append(MakeGrup(LabelId(0x2001), 6, cellChildren));
    const Bytes interiorSubblock = MakeGrup(LabelId(0), 3, subblockChildren);
    const Bytes interiorBlock = MakeGrup(LabelId(0), 2, interiorSubblock);
    out.Append(MakeGrup(LabelTag("CELL"), 0, interiorBlock));
    return out;
}

void TestSyntheticPackAndXesp()
{
    const Bytes plugin = BuildSyntheticAiPlugin();
    EsmPlugin esm;
    std::string error;
    const bool parsed = EsmReader::Parse(plugin.b.data(), plugin.b.size(), esm, error);
    CHECK(parsed);
    if (!parsed) {
        std::fprintf(stderr, "M19 synthetic AI ESM error: %s\n", error.c_str());
        return;
    }
    const EsmObject *pack = esm.FindObjectByEditorId("TestPack");
    CHECK(pack != nullptr);
    if (pack != nullptr) {
        const EsmSkyrimPackage &p = pack->skyrimPackage;
        CHECK(p.present);
        CHECK(p.hasSchedule);
        CHECK(p.scheduleMonth == -1 && p.scheduleDayOfWeek == -1);
        CHECK(p.scheduleHour == 9 && p.scheduleMinute == 30);
        CHECK(p.scheduleDurationMinutes == 120);
        CHECK(p.locations.size() == 1u);
        if (!p.locations.empty()) {
            CHECK(p.locations[0].type == 0 && p.locations[0].formId == 0x6001 && p.locations[0].radius == 256);
        }
        CHECK(p.targetRefFormId == 0x6001);
        CHECK(p.hasConditions);
        CHECK(p.conditions.size() == 1u);
        if (!p.conditions.empty()) {
            CHECK(p.conditions[0].operatorFlags == 0);
            CHECK(p.conditions[0].function == 248);
            CHECK_NEAR(p.conditions[0].comparisonValue, 0.0f, 1e-6f);
            CHECK(p.conditions[0].param1 == 0x7001);
        }
    }
    const EsmCell *cell = nullptr;
    const EsmRef *marker = esm.FindRef(0x6001, &cell);
    const EsmRef *disabledParent = esm.FindRef(0x6002);
    const EsmRef *childDisabled = esm.FindRef(0x6003);
    const EsmRef *childOpposite = esm.FindRef(0x6004);
    const EsmRef *childEnabled = esm.FindRef(0x6005);
    CHECK(cell != nullptr && cell->editorId == "TestAI");
    CHECK(marker != nullptr && disabledParent != nullptr && childDisabled != nullptr && childOpposite != nullptr &&
          childEnabled != nullptr);
    if (marker != nullptr && disabledParent != nullptr && childDisabled != nullptr && childOpposite != nullptr &&
        childEnabled != nullptr) {
        CHECK(esm.IsRefInitiallyEnabled(*marker));
        CHECK(!esm.IsRefInitiallyEnabled(*disabledParent));
        CHECK(!esm.IsRefInitiallyEnabled(*childDisabled));
        CHECK(esm.IsRefInitiallyEnabled(*childOpposite));
        CHECK(esm.IsRefInitiallyEnabled(*childEnabled));
    }
}

void ExpectLandRejected(const Bytes &payload, const char *label)
{
    EsmLandData land;
    std::string error;
    const bool ok = EsmReader::ParseTes4Land(payload.b.data(), payload.b.size(), land, error);
    CHECK(!ok);
    CHECK(!error.empty());
    if (ok)
        std::fprintf(stderr, "M19 expected LAND rejection: %s\n", label);
}

void TestTes4LandParsingAndLaziness(const std::filesystem::path &tempDir)
{
    const Bytes payload = BuildTes4LandPayload(10.0f);
    EsmLandData land;
    std::string error;
    const bool parsed = EsmReader::ParseTes4Land(payload.b.data(), payload.b.size(), land, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M19 synthetic LAND error: %s\n", error.c_str());
    CHECK(land.tes4);
    CHECK(land.gridSize == 33);
    CHECK(land.hasHeights && land.hasNormals && land.hasColors && land.hasLayers);
    CHECK(land.heights.size() == 1089u);
    CHECK(land.normals.size() == 1089u * 3u);
    CHECK(land.colors.size() == 1089u * 3u);
    CHECK_NEAR(land.heights[0], 80.0f, 1e-4f);
    CHECK_NEAR(land.heights[16u + 16u * 33u], 336.0f, 1e-4f);
    CHECK_NEAR(land.heights[32u + 32u * 33u], 592.0f, 1e-4f);
    CHECK(land.normals[2] == 127);
    CHECK(land.colors[0] == 64 && land.colors[1] == 128 && land.colors[2] == 32);
    CHECK(land.layers.size() == 5u);
    if (land.layers.size() == 5u) {
        for (int q = 0; q < 4; ++q) {
            CHECK(land.layers[static_cast<size_t>(q)].base);
            CHECK(land.layers[static_cast<size_t>(q)].quadrant == q);
            CHECK(land.layers[static_cast<size_t>(q)].textureFormId == kLtexFormId);
        }
        const EsmLandLayer &extra = land.layers[4];
        CHECK(!extra.base);
        CHECK(extra.layer == 1);
        CHECK(extra.positions.size() == 3u);
        CHECK(extra.positions[2] == 288);
        CHECK_NEAR(extra.opacities[1], 0.5f, 1e-5f);
    }

    // XXXX extended-size subrecords are accepted for LAND.
    {
        Bytes extended;
        extended.Append(MakeSub("DATA", MakeDataBody(4)));
        extended.Append(MakeExtendedSub("VNML", MakeVnmlBody()));
        extended.Append(MakeSub("VHGT", MakeVhgtBody(10.0f)));
        EsmLandData extLand;
        std::string extError;
        CHECK(EsmReader::ParseTes4Land(extended.b.data(), extended.b.size(), extLand, extError));
        CHECK(extLand.hasNormals && extLand.hasHeights);
    }

    {
        Bytes cut;
        cut.b.assign(payload.b.begin(), payload.b.end() - 1);
        ExpectLandRejected(cut, "cut_tail");
    }
    {
        Bytes bad = payload;
        bad.U8(0);
        ExpectLandRejected(bad, "trailing");
    }
    {
        Bytes body = MakeVhgtBody(10.0f);
        body.b.pop_back();
        Bytes bad;
        bad.Append(MakeSub("VHGT", body));
        ExpectLandRejected(bad, "vhgt_truncated");
    }
    {
        Bytes body = MakeVnmlBody();
        body.b.pop_back();
        Bytes bad;
        bad.Append(MakeSub("VNML", body));
        bad.Append(MakeSub("VHGT", MakeVhgtBody(10.0f)));
        ExpectLandRejected(bad, "vnml_truncated");
    }
    {
        Bytes body = MakeVclrBody();
        body.b.pop_back();
        Bytes bad;
        bad.Append(MakeSub("VHGT", MakeVhgtBody(10.0f)));
        bad.Append(MakeSub("VCLR", body));
        ExpectLandRejected(bad, "vclr_truncated");
    }
    {
        Bytes bad;
        bad.Append(MakeSub("VNML", MakeVnmlBody()));
        bad.Append(MakeSub("VCLR", MakeVclrBody()));
        ExpectLandRejected(bad, "missing_vhgt");
    }
    {
        Bytes bad;
        bad.Append(MakeSub("VHGT", MakeVhgtBody(10.0f)));
        bad.Append(MakeSub("BTXT", MakeBtxtBody(0, kLtexFormId)));
        Bytes odd;
        odd.Zeros(7);
        bad.Append(MakeSub("VTXT", odd));
        ExpectLandRejected(bad, "vtxt_size");
    }
    {
        Bytes bad;
        bad.Append(MakeSub("VHGT", MakeVhgtBody(10.0f)));
        bad.Append(MakeSub("BTXT", MakeBtxtBody(0, kLtexFormId)));
        bad.Append(MakeSub("VTXT", MakeVtxtBody({289}, {0.5f})));
        ExpectLandRejected(bad, "vtxt_position");
    }

    const Bytes pluginBytes = BuildSyntheticTes4Plugin();
    const std::filesystem::path esmPath = tempDir / "synthetic_m19.esm";
    CHECK(WriteBytes(esmPath, pluginBytes.b));

    EsmPlugin disk;
    error.clear();
    const bool loaded = EsmReader::LoadFile(esmPath.u8string(), disk, error);
    CHECK(loaded);
    if (!loaded)
        std::fprintf(stderr, "M19 synthetic plugin load error: %s\n", error.c_str());
    CHECK(disk.format == EsmPlugin::Tes4Tes5);
    CHECK(disk.cells.size() == 12u);
    CHECK(disk.lands.size() == 12u);
    CHECK(disk.tes4LandIndex.size() == 12u);
    CHECK(disk.inlineLands.empty());
    CHECK(disk.worldspaces.size() == 1u);
    if (disk.worldspaces.size() == 1u) {
        const EsmWorldspace &wrld = disk.worldspaces[0];
        CHECK(wrld.formId == kWorldspaceFormId);
        CHECK(wrld.editorId == "Tamriel");
        CHECK(wrld.hasDefaultLandHeight);
        CHECK_NEAR(wrld.defaultLandHeight, -27000.0f, 1e-3f);
        CHECK(wrld.hasWaterHeight);
        CHECK_NEAR(wrld.defaultWaterHeight, -14000.0f, 1e-3f);
        CHECK(wrld.hasLodWaterHeight);
        CHECK_NEAR(wrld.lodWaterHeight, -14000.0f, 1e-3f);
    }
    const EsmCell *activeCell = disk.FindCell("TestCell_0_0");
    CHECK(activeCell != nullptr);
    if (activeCell != nullptr) {
        CHECK(activeCell->gridX == 0 && activeCell->gridY == 0);
        CHECK(activeCell->worldspaceFormId == kWorldspaceFormId);
        CHECK(activeCell->hasWaterHeight);
        CHECK_NEAR(activeCell->waterHeight, -250.0f, 1e-3f);
        CHECK(!activeCell->IsInterior());
    }
    const EsmCell *sentinelCell = disk.FindExteriorCell(kWorldspaceFormId, 0, -1);
    CHECK(sentinelCell != nullptr && !sentinelCell->hasWaterHeight);
    CHECK(disk.FindExteriorCell(kWorldspaceFormId, 1, 0) != nullptr);
    CHECK(disk.FindExteriorCell(kWorldspaceFormId, 5, 5) == nullptr);
    CHECK(disk.FindLandRef(kWorldspaceFormId, 0, 0) != nullptr);
    CHECK(disk.FindLandRef(kWorldspaceFormId, 5, 5) == nullptr);

    const EsmLandTexture *ltex = disk.FindLandTextureByFormId(kLtexFormId);
    CHECK(ltex != nullptr);
    if (ltex != nullptr) {
        CHECK(ltex->editorId == "TestLtex");
        CHECK(ltex->textureSetFormId == kTxstFormId);
        CHECK(ltex->texturePath == "test\\ground.dds");
    }
    auto txIt = disk.textureSetPaths.find(kTxstFormId);
    CHECK(txIt != disk.textureSetPaths.end() && txIt->second == "test\\ground.dds");

    EsmLandData loadedLand;
    error.clear();
    const bool landOk = EsmReader::LoadLand(disk, kWorldspaceFormId, 0, 0, loadedLand, &error);
    CHECK(landOk);
    if (!landOk)
        std::fprintf(stderr, "M19 lazy LAND load error: %s\n", error.c_str());
    CHECK(loadedLand.tes4 && loadedLand.gridSize == 33);
    CHECK(loadedLand.gridX == 0 && loadedLand.gridY == 0);
    CHECK(loadedLand.worldspaceFormId == kWorldspaceFormId);
    CHECK_NEAR(loadedLand.heights[16u + 16u * 33u], 336.0f, 1e-4f);
    CHECK(loadedLand.hasColors && loadedLand.colors.size() == 1089u * 3u);
    CHECK(loadedLand.hasLayers && loadedLand.layers.size() == 5u);
    error.clear();
    CHECK(!EsmReader::LoadLand(disk, kWorldspaceFormId, 5, 5, loadedLand, &error));
    CHECK(!error.empty());
    error.clear();
    CHECK(EsmReader::LoadLand(disk, kWorldspaceFormId, 0, -1, loadedLand, &error));
    CHECK_NEAR(loadedLand.heights[0], 80.0f, 1e-4f);

    // Lazy proof: corrupt only the indexed LAND payload on disk; LoadFile must
    // still succeed and LoadLand must fail on demand.
    {
        const EsmLandRef *ref = disk.FindLandRef(kWorldspaceFormId, 0, 0);
        CHECK(ref != nullptr && ref->payloadSize > 8u);
        if (ref != nullptr && ref->payloadSize > 8u) {
            Bytes corrupt = pluginBytes;
            for (uint32_t i = 0; i < ref->payloadSize; ++i)
                corrupt.b[static_cast<size_t>(ref->fileOffset) + i] = 0xaa;
            const std::filesystem::path corruptPath = tempDir / "corrupt_m19.esm";
            CHECK(WriteBytes(corruptPath, corrupt.b));
            EsmPlugin corruptPlugin;
            error.clear();
            CHECK(EsmReader::LoadFile(corruptPath.u8string(), corruptPlugin, error));
            CHECK(corruptPlugin.lands.size() == 12u);
            EsmLandData corruptLand;
            error.clear();
            CHECK(!EsmReader::LoadLand(corruptPlugin, kWorldspaceFormId, 0, 0, corruptLand, &error));
            CHECK(!error.empty());
            // Other cells still decode from the same file.
            error.clear();
            CHECK(EsmReader::LoadLand(corruptPlugin, kWorldspaceFormId, 1, 0, corruptLand, &error));
        }
    }

    // Truncated outer record is rejected during indexing.
    {
        Bytes truncated = pluginBytes;
        truncated.b.resize(truncated.b.size() - 5);
        const std::filesystem::path truncatedPath = tempDir / "truncated_m19.esm";
        CHECK(WriteBytes(truncatedPath, truncated.b));
        EsmPlugin badPlugin;
        error.clear();
        CHECK(!EsmReader::LoadFile(truncatedPath.u8string(), badPlugin, error));
        CHECK(!error.empty());
    }

    // In-memory Parse() decodes LAND inline for the same fixture.
    {
        EsmPlugin memory;
        error.clear();
        CHECK(EsmReader::Parse(pluginBytes.b.data(), pluginBytes.b.size(), memory, error));
        CHECK(memory.inlineLands.size() == 12u);
        CHECK(memory.FindInlineLand(kWorldspaceFormId, 0, 0) != nullptr);
        const EsmLandTexture *memLtex = memory.FindLandTextureByFormId(kLtexFormId);
        CHECK(memLtex != nullptr && memLtex->texturePath == "test\\ground.dds");
        EsmLandData memLand;
        error.clear();
        CHECK(EsmReader::LoadLand(memory, kWorldspaceFormId, 0, 0, memLand, &error));
        CHECK_NEAR(memLand.heights[16u + 16u * 33u], 336.0f, 1e-4f);
    }

    std::printf("M19 LAND: tes4_grid=33 lazy_refs=%zu/%zu inline=%zu ltex_path=ok layers=%zu corrupt_lazy=rejected "
                "truncation=rejected\n",
                disk.tes4LandIndex.size(), disk.cells.size(), disk.inlineLands.size(), land.layers.size());
}

const GameModel *TerrainModelForCell(const GameWorld &world, int32_t gx, int32_t gy, BodyId *outBody = nullptr)
{
    for (const GameInstance &inst : world.cell.instances) {
        if (inst.isTerrain && inst.cellGridX == gx && inst.cellGridY == gy && inst.modelIndex < world.models.size()) {
            if (outBody != nullptr)
                *outBody = inst.body;
            return &world.models[inst.modelIndex];
        }
    }
    return nullptr;
}

Vec3 CellCenterEngine(int32_t gx, int32_t gy)
{
    const float x = (static_cast<float>(gx) * 4096.0f + 2048.0f) * 0.01f;
    const float y = (static_cast<float>(gy) * 4096.0f + 2048.0f) * 0.01f;
    return Vec3{x, 0.0f, -y};
}

void TestTes4TerrainAndStreaming(const std::filesystem::path &tempDir)
{
    const std::filesystem::path esmPath = tempDir / "synthetic_m19.esm";
    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "TestCell_0_0");
    CHECK(loaded);
    if (!loaded) {
        std::fprintf(stderr, "M19 synthetic terrain load error: %s\n", error.c_str());
        return;
    }
    CHECK(world.esm.format == EsmPlugin::Tes4Tes5);
    CHECK(world.cell.exterior);
    CHECK(world.cell.editorId == "TestCell_0_0");
    CHECK(world.cell.gridX == 0 && world.cell.gridY == 0);
    CHECK(world.exteriorWorldspaceFormId == kWorldspaceFormId);
    CHECK(world.streamedCells.size() == 9u);
    CHECK(world.terrainCells == 9u);
    CHECK(world.models.size() == 9u);
    CHECK(world.staticBodies == 9u);
    CHECK(world.dynamicBodies == 0u);
    CHECK(world.cell.instances.size() == 9u);
    CHECK(world.hasWater);
    CHECK_NEAR(world.waterLevel, -2.5f, 1e-4f);
    const StreamedCell *defaultWaterCell = world.FindStreamedCell(0, -1);
    CHECK(defaultWaterCell != nullptr && defaultWaterCell->hasWater);
    const float defaultWaterLevel = defaultWaterCell != nullptr ? defaultWaterCell->waterLevel : 0.0f;
    if (defaultWaterCell != nullptr)
        CHECK_NEAR(defaultWaterLevel, -140.0f, 1e-3f);
    const StreamedCell *eastCell = world.FindStreamedCell(1, 0);
    CHECK(eastCell != nullptr && eastCell->hasWater);
    if (eastCell != nullptr)
        CHECK_NEAR(eastCell->waterLevel, -140.0f, 1e-3f);

    const GameModel *model00 = TerrainModelForCell(world, 0, 0);
    CHECK(model00 != nullptr);
    if (model00 != nullptr) {
        const NifModel &nif = model00->nif;
        // M21 appends duplicated 17x17 ATXT overlay vertices/shapes after the base 33x33 terrain.
        CHECK(nif.vertexCount == nif.vertices.size());
        CHECK(nif.triangleCount == nif.indices.size() / 3u);
        CHECK(nif.vertexCount >= 1089u);
        CHECK(nif.triangleCount >= 2048u);
        CHECK(nif.vertices.size() >= 1089u);
        CHECK(nif.indices.size() >= 2048u * 3u);
        CHECK(!nif.shapes.empty());
        if (!nif.shapes.empty()) {
            CHECK(!nif.shapes[0].alphaBlend);
            CHECK(nif.shapes[0].diffuseTexture == "test\\ground.dds");
            CHECK(nif.shapes[0].indexCount == 2048u * 3u);
        }
        const NifVertex &v0 = nif.vertices[0];
        CHECK_NEAR(v0.px, 0.0f, 1e-4f);
        CHECK_NEAR(v0.py, 0.80f, 1e-4f);
        CHECK_NEAR(v0.pz, 0.0f, 1e-4f);
        const NifVertex &vc = nif.vertices[16u + 16u * 33u];
        CHECK_NEAR(vc.px, 20.48f, 1e-3f);
        CHECK_NEAR(vc.py, 3.36f, 1e-3f);
        CHECK_NEAR(vc.pz, -20.48f, 1e-3f);
        CHECK_NEAR(vc.nx, 0.0f, 1e-3f);
        CHECK_NEAR(vc.ny, 1.0f, 1e-3f);
        CHECK_NEAR(vc.nz, 0.0f, 1e-3f);
        CHECK_NEAR(vc.r, 64.0f / 255.0f, 1e-3f);
        CHECK_NEAR(vc.g, 128.0f / 255.0f, 1e-3f);
        CHECK_NEAR(vc.b, 32.0f / 255.0f, 1e-3f);
    }
    const GameModel *model11 = TerrainModelForCell(world, 1, 1);
    CHECK(model11 != nullptr);
    if (model11 != nullptr) {
        CHECK_NEAR(model11->nif.vertices[0].px, 40.96f, 1e-3f);
        CHECK_NEAR(model11->nif.vertices[0].pz, -40.96f, 1e-3f);
        CHECK_NEAR(model11->nif.vertices[0].py, 0.80f, 1e-3f);
    }

    for (int32_t gy = -1; gy <= 1; ++gy) {
        for (int32_t gx = -1; gx <= 1; ++gx) {
            const Vec3 c = CellCenterEngine(gx, gy);
            const RayHit hit = world.physics.CastRay({c.x, 20.0f, c.z}, {0.0f, -40.0f, 0.0f});
            CHECK(hit.hit);
            if (hit.hit) {
                CHECK_NEAR(hit.point.y, 3.36f, 0.03f);
                CHECK(hit.normal.y > 0.95f);
            }
        }
    }
    const Vec3 c00 = CellCenterEngine(0, 0);
    const RayHit centerHit = world.physics.CastRay({c00.x, 20.0f, c00.z}, {0.0f, -40.0f, 0.0f});
    CHECK(centerHit.hit);
    if (centerHit.hit)
        CHECK_NEAR(centerHit.point.y, 3.36f, 0.03f);
    const RayHit halfStep = world.physics.CastRay({c00.x + 0.64f, 20.0f, c00.z}, {0.0f, -40.0f, 0.0f});
    CHECK(halfStep.hit);
    if (halfStep.hit)
        CHECK_NEAR(halfStep.point.y, 3.40f, 0.02f);

    error.clear();
    CHECK(VerifyCellPlayer(world, error));
    if (!error.empty())
        std::fprintf(stderr, "M19 terrain verify error: %s\n", error.c_str());
    const CharacterState grounded = world.physics.GetCharacterState(world.player);
    CHECK(grounded.onGround);
    CHECK_NEAR(grounded.position.x, 20.48f, 0.15f);
    CHECK_NEAR(grounded.position.z, -20.48f, 0.15f);
    CHECK_NEAR(grounded.position.y, 3.36f, 0.15f);

    // 3x3 window shift from (0,0) to (1,0): unload gx=-1, load gx=2.
    const Vec3 playerBefore = grounded.position;
    bool changed = false;
    error.clear();
    CHECK(StreamExteriorWindow(world, 1, 0, changed, error));
    CHECK(changed);
    if (!error.empty())
        std::fprintf(stderr, "M19 streaming shift error: %s\n", error.c_str());
    CHECK(world.cell.gridX == 1 && world.cell.gridY == 0);
    CHECK(world.cell.editorId == "TestCell_1_0");
    CHECK(world.streamedCells.size() == 9u);
    CHECK(world.terrainCells == 9u);
    CHECK(world.staticBodies == 9u);
    CHECK(world.FindStreamedCell(-1, 0) == nullptr);
    CHECK(world.FindStreamedCell(-1, -1) == nullptr);
    CHECK(world.FindStreamedCell(-1, 1) == nullptr);
    CHECK(world.FindStreamedCell(0, 0) != nullptr);
    CHECK(world.FindStreamedCell(1, 0) != nullptr);
    CHECK(world.FindStreamedCell(2, 0) != nullptr);
    CHECK(world.FindStreamedCell(2, -1) != nullptr);
    CHECK(world.FindStreamedCell(2, 1) != nullptr);
    CHECK(TerrainModelForCell(world, 2, 0) != nullptr);
    CHECK(TerrainModelForCell(world, 2, 1) != nullptr);
    CHECK(TerrainModelForCell(world, -1, 0) == nullptr);
    CHECK_NEAR(world.waterLevel, -140.0f, 1e-3f); // new active cell has no XCLW -> WRLD default

    const Vec3 unloaded = CellCenterEngine(-1, 0);
    CHECK(!world.physics.CastRay({unloaded.x, 20.0f, unloaded.z}, {0.0f, -40.0f, 0.0f}).hit);
    const Vec3 loadedCenter = CellCenterEngine(2, 0);
    const RayHit newHit = world.physics.CastRay({loadedCenter.x, 20.0f, loadedCenter.z}, {0.0f, -40.0f, 0.0f});
    CHECK(newHit.hit);
    if (newHit.hit)
        CHECK_NEAR(newHit.point.y, 3.36f, 0.03f);
    const Vec3 retained = CellCenterEngine(0, 0);
    CHECK(world.physics.CastRay({retained.x, 20.0f, retained.z}, {0.0f, -40.0f, 0.0f}).hit);
    const Vec3 activeCenter = CellCenterEngine(1, 0);
    CHECK(world.physics.CastRay({activeCenter.x, 20.0f, activeCenter.z}, {0.0f, -40.0f, 0.0f}).hit);
    const CharacterState playerAfter = world.physics.GetCharacterState(world.player);
    CHECK_NEAR(playerAfter.position.x, playerBefore.x, 1e-5f);
    CHECK_NEAR(playerAfter.position.z, playerBefore.z, 1e-5f);

    changed = true;
    error.clear();
    CHECK(StreamExteriorWindow(world, 1, 0, changed, error));
    CHECK(!changed);
    CHECK(world.streamedCells.size() == 9u);

    // GameSession::Update detects the 4096-unit cell boundary and slides the window.
    {
        GameSession session;
        error.clear();
        const bool initialized = session.Initialize(esmPath.u8string(), &error, "TestCell_0_0");
        CHECK(initialized);
        if (!initialized) {
            std::fprintf(stderr, "M19 session init error: %s\n", error.c_str());
        } else {
            CHECK(session.CellEditorId() == "TestCell_0_0");
            const uint64_t rev0 = session.WorldRevision();
            const Vec3 target = CellCenterEngine(1, 0);
            session.SetPlayerPosition({target.x, 3.45f, target.z});
            session.Update(0.016f);
            CHECK(session.CellEditorId() == "TestCell_1_0");
            CHECK(session.WorldRevision() > rev0);
            CHECK(session.World().cell.gridX == 1 && session.World().cell.gridY == 0);
            CHECK(session.World().streamedCells.size() == 9u);
            CHECK(session.World().FindStreamedCell(-1, 0) == nullptr);
            CHECK(session.World().FindStreamedCell(2, 0) != nullptr);
        }
    }

    std::printf("M19 terrain: verts=1089 tris=2048 cell_units=4096 rayY=%.3f halfStepY=%.3f water=%.2f/%.2f "
                "stream_shift=9->9 unloaded_ray=miss session_shift=ok\n",
                centerHit.hit ? centerHit.point.y : 0.0f, halfStep.hit ? halfStep.point.y : 0.0f, -2.5f,
                defaultWaterLevel);
}

std::string EnvString(const char *name)
{
#ifdef _WIN32
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string out(value);
        std::free(value);
        return out;
    }
    return {};
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

std::filesystem::path FindSkyrimEsm()
{
    std::error_code ec;
    const std::string env = EnvString("OPENCK_TEST_SKYRIM_ESM");
    if (!env.empty()) {
        const std::filesystem::path p = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(p, ec))
            return p;
    }
    std::vector<std::filesystem::path> roots;
    const std::string drive = EnvString("SystemDrive");
    if (!drive.empty()) {
        roots.push_back(std::filesystem::u8path(drive + "\\XboxGames"));
        roots.push_back(std::filesystem::u8path(drive + "\\Program Files (x86)\\Steam\\steamapps\\common"));
    }
    roots.push_back(std::filesystem::u8path("C:\\XboxGames"));
    roots.push_back(std::filesystem::u8path("C:\\Program Files (x86)\\Steam\\steamapps\\common"));
    for (const std::filesystem::path &root : roots) {
        if (!std::filesystem::is_directory(root, ec))
            continue;
        for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec))
                continue;
            const std::filesystem::path candidates[] = {
                it->path() / "Content" / "Data" / "Skyrim.esm",
                it->path() / "Data" / "Skyrim.esm",
            };
            for (const std::filesystem::path &candidate : candidates) {
                if (std::filesystem::is_regular_file(candidate, ec))
                    return candidate;
            }
        }
    }
    return {};
}

void TestLiveSkyrimRiverwood()
{
    const std::filesystem::path esmPath = FindSkyrimEsm();
    if (esmPath.empty()) {
        std::printf("Skyrim M19 Riverwood smoke: skipped (no local Skyrim.esm found)\n");
        return;
    }
    GameWorld world;
    std::string error;
    const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "Riverwood");
    CHECK(loaded);
    if (!loaded) {
        std::fprintf(stderr, "Skyrim M19 load error: %s\n", error.c_str());
        return;
    }
    CHECK(world.esm.format == EsmPlugin::Tes4Tes5);
    CHECK(world.cell.exterior);
    CHECK(world.cell.editorId == "Riverwood");
    CHECK(world.cell.gridX == 4 && world.cell.gridY == -12);
    CHECK(world.exteriorWorldspaceFormId != 0);
    CHECK(world.streamedCells.size() == 9u);
    CHECK(world.terrainCells == 9u);
    CHECK(world.hasWater);
    CHECK_NEAR(world.waterLevel, -2.5f, 0.01f);
    CHECK(world.esm.lands.size() > 15000u);
    CHECK(world.esm.tes4LandIndex.size() == world.esm.lands.size());
    CHECK(world.esm.inlineLands.empty());
    CHECK(world.esm.landTextures.size() >= 50u);
    bool ltexResolved = false;
    for (const EsmLandTexture &texture : world.esm.landTextures) {
        if (!texture.texturePath.empty()) {
            ltexResolved = true;
            break;
        }
    }
    CHECK(ltexResolved);
    CHECK(!world.models.empty());
    CHECK(world.modelErrors.empty());
    CHECK(world.resolvedRefCount + world.skippedRefCount == world.esmRefCount);
    CHECK(world.assembledNpcs > 0);
    CHECK(world.placeholderNpcs == 0);
    CHECK(!world.characterModels.empty());
    auto lowerAscii = [](std::string s) {
        for (char &c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    bool checkedGuard = false;
    for (const CharacterModel &cm : world.characterModels) {
        CHECK(cm.skeletonKind.rfind("skyrim:", 0) == 0);
        CHECK(!cm.mesh.vertices.empty());
        CHECK(!cm.mesh.indices.empty());
        CHECK(!cm.mesh.shapes.empty());
        float maxY = 0.0f;
        bool finiteVertices = true;
        for (const NifVertex &v : cm.mesh.vertices) {
            finiteVertices = finiteVertices && std::isfinite(v.px) && std::isfinite(v.py) && std::isfinite(v.pz);
            maxY = std::max(maxY, v.py);
        }
        CHECK(finiteVertices);
        CHECK(maxY > 0.2f && maxY < 4.0f);
        if (cm.baseEditorId != "GuardRiverwoodImperial02")
            continue;
        checkedGuard = true;
        bool whiterunCuirass = false, whiterunHelmet = false, whiterunSymbol = false, faceTint = false;
        for (const NifShape &shape : cm.mesh.shapes) {
            CHECK(shape.indexCount > 0 && shape.indexCount % 3u == 0);
            CHECK(!shape.diffuseTexture.empty());
            const std::string tex = lowerAscii(shape.diffuseTexture);
            if (tex.find("stormcloakscuirasswhiterun.dds") != std::string::npos)
                whiterunCuirass = true;
            if (tex.find("stormcloakshelmwhiterun.dds") != std::string::npos)
                whiterunHelmet = true;
            if (tex.find("whiterunsymbol.dds") != std::string::npos)
                whiterunSymbol = true;
            if (tex.find("facetint") != std::string::npos && tex.find("000274ac.dds") != std::string::npos)
                faceTint = true;
        }
        CHECK(whiterunCuirass);
        CHECK(whiterunHelmet);
        CHECK(whiterunSymbol);
        CHECK(faceTint);
    }
    CHECK(checkedGuard);

    int texturedTerrainShapes = 0;
    int terrainShapesWithShaders = 0;
    for (const GameModel &model : world.models) {
        if (model.relativePath.rfind("__terrain__:", 0) != 0)
            continue;
        for (const NifShape &shape : model.nif.shapes) {
            if (!shape.diffuseTexture.empty())
                ++texturedTerrainShapes;
            ++terrainShapesWithShaders;
        }
    }
    CHECK(texturedTerrainShapes > 0);

    error.clear();
    CHECK(VerifyCellPlayer(world, error));
    if (!error.empty())
        std::fprintf(stderr, "Skyrim M19 verify error: %s\n", error.c_str());
    const CharacterState st = world.physics.GetCharacterState(world.player);
    CHECK(st.onGround);

    const GameModel *activeTerrain = TerrainModelForCell(world, 4, -12);
    CHECK(activeTerrain != nullptr);
    if (activeTerrain != nullptr) {
        size_t baseIndices = 0;
        size_t baseShapes = 0;
        for (const NifShape &shape : activeTerrain->nif.shapes) {
            if (shape.alphaBlend)
                continue;
            ++baseShapes;
            baseIndices += shape.indexCount;
        }
        CHECK(baseShapes >= 1u);
        CHECK(baseIndices == 2048u * 3u);
        CHECK(activeTerrain->nif.vertexCount == activeTerrain->nif.vertices.size());
        CHECK(activeTerrain->nif.triangleCount == activeTerrain->nif.indices.size() / 3u);
        CHECK(activeTerrain->nif.vertices.size() >= 1089u);
        CHECK(activeTerrain->nif.indices.size() >= 2048u * 3u);
    }
    const Vec3 riverwoodCenter = CellCenterEngine(4, -12);
    const RayHit hit = world.physics.CastRay({riverwoodCenter.x, 100.0f, riverwoodCenter.z}, {0.0f, -300.0f, 0.0f});
    CHECK(hit.hit);
    if (hit.hit) {
        CHECK(hit.point.y > -20.0f && hit.point.y < 40.0f);
        CHECK(hit.normal.y > 0.4f);
    }

    // Real 3x3 boundary shift from Riverwood (4,-12) to (5,-12).
    const std::string startEditorId = world.cell.editorId;
    const int32_t startGridX = world.cell.gridX;
    const int32_t startGridY = world.cell.gridY;
    const size_t startCells = world.streamedCells.size();
    const size_t startRefs = world.esmRefCount;
    const size_t startResolved = world.resolvedRefCount;
    const size_t startSkipped = world.skippedRefCount;
    const size_t modelErrorCount = world.modelErrors.size();
    const size_t indexedLands = world.esm.lands.size();
    const size_t ltexCount = world.esm.landTextures.size();
    const float startWater = world.waterLevel;
    const float startRayY = hit.hit ? hit.point.y : 0.0f;
    bool changed = false;
    error.clear();
    CHECK(StreamExteriorWindow(world, 5, -12, changed, error));
    CHECK(changed);
    CHECK(world.cell.gridX == 5 && world.cell.gridY == -12);
    CHECK(world.FindStreamedCell(3, -12) == nullptr);
    CHECK(world.FindStreamedCell(5, -12) != nullptr);
    CHECK(world.streamedCells.size() <= 9u);
    CHECK(world.terrainCells == world.streamedCells.size());
    const Vec3 shiftedCenter = CellCenterEngine(5, -12);
    const RayHit shiftedHit =
        world.physics.CastRay({shiftedCenter.x, 100.0f, shiftedCenter.z}, {0.0f, -300.0f, 0.0f});
    CHECK(shiftedHit.hit);

    const double ws = WorkingSetMb();
    CHECK(ws > 0.0);
    std::printf("Skyrim M19 Riverwood smoke: cell='%s' grid=(%d,%d) streamed=%zu terrain_cells=9 active_refs=%zu "
                "resolved=%zu skipped=%zu modelErrors=%zu lands_indexed=%zu ltex=%zu terrain_shapes_textured=%d "
                "water=%.2f rayY=%.2f grounded=1 shift_to=(%d,%d) shifted_cells=%zu working_set_mb=%.1f\n",
                startEditorId.c_str(), startGridX, startGridY, startCells, startRefs, startResolved, startSkipped,
                modelErrorCount, indexedLands, ltexCount, texturedTerrainShapes, startWater, startRayY,
                world.cell.gridX, world.cell.gridY, world.streamedCells.size(), ws);
}

void TestLiveSkyrimAi()
{
    const std::filesystem::path esmPath = FindSkyrimEsm();
    if (esmPath.empty()) {
        std::printf("Skyrim M19 AI smoke: skipped (no local Skyrim.esm found)\n");
        return;
    }
    auto findByRef = [](const std::vector<NpcSnapshot> &list, const char *ref) -> const NpcSnapshot * {
        for (const NpcSnapshot &npc : list) {
            if (npc.refEditorId == ref)
                return &npc;
        }
        return nullptr;
    };
    auto distSq = [](const Vec3 &a, const Vec3 &b) {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        const float dz = a.z - b.z;
        return dx * dx + dy * dy + dz * dz;
    };

    {
        GameSession session;
        std::string error;
        const bool ok = session.Initialize(esmPath.u8string(), &error, "Riverwood");
        CHECK(ok);
        if (!ok) {
            std::fprintf(stderr, "Skyrim M19 AI Riverwood error: %s\n", error.c_str());
            return;
        }
        CHECK(session.IsNavMeshBaked());
        for (const char *animKind :
             {"skyrim:actors/character/character assets/skeleton.nif",
              "skyrim:actors/character/character assets female/skeleton_female.nif"}) {
            const CharacterAnimSet *animSet = session.World().FindCharacterAnimSet(animKind);
            CHECK(animSet != nullptr);
            if (animSet != nullptr) {
                CHECK(animSet->hasIdle && animSet->hasWalk && animSet->hasAttack && animSet->hasDead);
                auto countPoseChanges = [&](const anim::AnimationClip &clip, float t0, float t1) {
                    std::vector<anim::Transform> a, b;
                    if (!clip.Sample(animSet->skeleton, t0, a) || !clip.Sample(animSet->skeleton, t1, b))
                        return 0;
                    int changed = 0;
                    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
                        const Quat qa = a[i].rotation, qb = b[i].rotation;
                        const float dot = std::fabs(qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w);
                        const float dt = std::fabs(a[i].translation.x - b[i].translation.x) +
                                         std::fabs(a[i].translation.y - b[i].translation.y) +
                                         std::fabs(a[i].translation.z - b[i].translation.z);
                        if (1.0f - dot > 1.0e-6f || dt > 1.0e-4f)
                            ++changed;
                    }
                    return changed;
                };
                CHECK(countPoseChanges(animSet->idle, 0.0f, animSet->idle.duration * 0.5f) >= 3);
                CHECK(countPoseChanges(animSet->walk, 0.0f, animSet->walk.duration * 0.5f) >= 10);
            }
        }
        session.SetGameHour(9.0f);
        for (int i = 0; i < 3; ++i)
            session.Update(1.0f / 60.0f);

        bool allSkyrimSkinned = true;
        bool checkedGuardSkin = false;
        for (const CharacterModel &cm : session.World().characterModels) {
            if (cm.skeletonKind.rfind("skyrim:", 0) != 0)
                continue;
            if (cm.mesh.vertices.empty() || cm.mesh.vertexSkin.size() != cm.mesh.vertices.size())
                allSkyrimSkinned = false;
            const CharacterAnimSet *modelSet = session.World().FindCharacterAnimSet(cm.skeletonKind);
            if (modelSet == nullptr)
                allSkyrimSkinned = false;
            for (const NifVertexSkin &vs : cm.mesh.vertexSkin) {
                const float weightSum = vs.weight[0] + vs.weight[1] + vs.weight[2] + vs.weight[3];
                if (!(weightSum > 0.99f && weightSum < 1.01f))
                    allSkyrimSkinned = false;
                for (int k = 0; k < 4; ++k) {
                    if (vs.weight[static_cast<size_t>(k)] > 0.0f &&
                        (modelSet == nullptr || vs.bone[static_cast<size_t>(k)] >= modelSet->skeleton.bones.size()))
                        allSkyrimSkinned = false;
                }
            }
            if (cm.baseEditorId != "GuardRiverwoodImperial01")
                continue;
            const CharacterAnimSet *guardSet = session.World().FindCharacterAnimSet(cm.skeletonKind);
            if (guardSet == nullptr || !guardSet->hasWalk)
                continue;
            checkedGuardSkin = true;
            std::vector<anim::Transform> poseA, poseB;
            std::vector<anim::Mat4> worldA, worldB, paletteA, paletteB;
            CHECK(guardSet->walk.Sample(guardSet->skeleton, 0.0f, poseA));
            CHECK(guardSet->walk.Sample(guardSet->skeleton, guardSet->walk.duration * 0.3f, poseB));
            CHECK(guardSet->skeleton.EvaluatePalette(poseA, worldA, paletteA));
            CHECK(guardSet->skeleton.EvaluatePalette(poseB, worldB, paletteB));
            int movedVertices = 0;
            for (size_t vi = 0; vi < cm.mesh.vertices.size(); ++vi) {
                const NifVertex &v = cm.mesh.vertices[vi];
                const NifVertexSkin &skin = cm.mesh.vertexSkin[vi];
                Vec3 a{}, b{};
                for (int k = 0; k < 4; ++k) {
                    const float w = skin.weight[static_cast<size_t>(k)];
                    if (!(w > 0.0f) || skin.bone[static_cast<size_t>(k)] >= paletteA.size())
                        continue;
                    const Vec3 qa = paletteA[skin.bone[static_cast<size_t>(k)]].TransformPoint({v.px, v.py, v.pz});
                    const Vec3 qb = paletteB[skin.bone[static_cast<size_t>(k)]].TransformPoint({v.px, v.py, v.pz});
                    a.x += qa.x * w; a.y += qa.y * w; a.z += qa.z * w;
                    b.x += qb.x * w; b.y += qb.y * w; b.z += qb.z * w;
                }
                const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                if (dx * dx + dy * dy + dz * dz > 0.0001f)
                    ++movedVertices;
            }
            CHECK(movedVertices > 500);
        }
        CHECK(allSkyrimSkinned);
        CHECK(checkedGuardSkin);

        int imperialGuards = 0;
        bool sonsGuard = false;
        for (const NpcSnapshot &npc : session.Npcs()) {
            if (npc.baseEditorId.rfind("GuardRiverwoodImperial", 0) == 0)
                ++imperialGuards;
            if (npc.baseEditorId.rfind("GuardRiverwoodSons", 0) == 0)
                sonsGuard = true;
        }
        CHECK(imperialGuards == 3);
        CHECK(!sonsGuard);

        const char *guardRefs[] = {"GuardRiverwoodImperialRef1", "GuardRiverwoodImperialRef2",
                                   "GuardRiverwoodImperialRef3"};
        for (const char *ref : guardRefs) {
            const NpcSnapshot *guard = findByRef(session.Npcs(), ref);
            CHECK(guard != nullptr);
            if (guard != nullptr) {
                CHECK(!guard->disabled);
                CHECK(guard->aiPackage == "CWPatrolAndGuardContestedHold");
            }
        }

        struct ExpectedVillager {
            const char *ref;
            const char *package;
        };
        const ExpectedVillager villagers[] = {
            {"EmbryRef", "Sandbox"},          {"HodREF", "SandboxWorking"},
            {"FrodnarREF", "Sandbox"},        {"AlvorREF", "SandboxWorking"},
            {"DortheREF", "Sandbox"},         {"SigridREF", "Travel"},
            {"FaendalREF", "SandboxWorkingMultiLocation"}, {"HildeRef", "Sit"},
        };
        for (const ExpectedVillager &expected : villagers) {
            const NpcSnapshot *npc = findByRef(session.Npcs(), expected.ref);
            CHECK(npc != nullptr);
            if (npc != nullptr) {
                CHECK(!npc->disabled);
                CHECK(npc->aiPackage == expected.package);
            }
        }

        struct BeforePos {
            const char *ref;
            Vec3 pos{};
            bool have = false;
        };
        BeforePos moved[] = {{"GuardRiverwoodImperialRef1"}, {"EmbryRef"}, {"HodREF"},
                             {"FrodnarREF"},                  {"DortheREF"}, {"FaendalREF"}};
        for (BeforePos &entry : moved) {
            if (const NpcSnapshot *npc = findByRef(session.Npcs(), entry.ref)) {
                entry.pos = npc->position;
                entry.have = true;
            }
        }
        for (int i = 0; i < 600; ++i)
            session.Update(1.0f / 60.0f);
        for (BeforePos &entry : moved) {
            const NpcSnapshot *npc = findByRef(session.Npcs(), entry.ref);
            CHECK(entry.have && npc != nullptr);
            if (entry.have && npc != nullptr)
                CHECK(distSq(entry.pos, npc->position) > 0.0625f);
        }
        int walkingAnimated = 0, idleAnimated = 0;
        for (const CharacterInstance &ci : session.World().characterInstances) {
            if (!ci.anim || ci.modelIndex >= session.World().characterModels.size())
                continue;
            const std::string &kind = session.World().characterModels[ci.modelIndex].skeletonKind;
            if (kind.find("skyrim:actors/character/") == std::string::npos)
                continue;
            if (ci.anim->CurrentState() == anim::AnimStateMachine::Walk)
                ++walkingAnimated;
            else if (ci.anim->CurrentState() == anim::AnimStateMachine::Idle)
                ++idleAnimated;
        }
        CHECK(walkingAnimated >= 5);
        CHECK(idleAnimated >= 1);

        // Gerdur is on a home break at 09:00 and returns to the sawmill at 09:30.
        const NpcSnapshot *gerdur = findByRef(session.Npcs(), "GerdurREF");
        CHECK(gerdur != nullptr && gerdur->disabled);
        session.SetGameHour(9.6f);
        for (int i = 0; i < 5; ++i)
            session.Update(1.0f / 60.0f);
        gerdur = findByRef(session.Npcs(), "GerdurREF");
        CHECK(gerdur != nullptr && !gerdur->disabled && gerdur->aiPackage == "SandboxWorkingMultiLocation");

        session.SetGameHour(22.5f);
        for (int i = 0; i < 5; ++i)
            session.Update(1.0f / 60.0f);
        for (const ExpectedVillager &expected : villagers) {
            const NpcSnapshot *npc = findByRef(session.Npcs(), expected.ref);
            CHECK(npc != nullptr);
            if (npc != nullptr) {
                // M21 CTDA evaluation selects Hilde's Sit package around the clock.
                if (std::strcmp(expected.ref, "HildeRef") == 0)
                    CHECK(!npc->disabled);
                else
                    CHECK(npc->disabled);
            }
        }
        const NpcSnapshot *nightGuard = findByRef(session.Npcs(), "GuardRiverwoodImperialRef1");
        CHECK(nightGuard != nullptr && !nightGuard->disabled);
    }

    {
        GameSession inn;
        std::string error;
        const bool ok = inn.Initialize(esmPath.u8string(), &error, "RiverwoodSleepingGiantInn");
        CHECK(ok);
        if (!ok) {
            std::fprintf(stderr, "Skyrim M19 AI inn error: %s\n", error.c_str());
            return;
        }
        CHECK(inn.IsNavMeshBaked());
        inn.SetGameHour(9.0f);
        for (int i = 0; i < 3; ++i)
            inn.Update(1.0f / 60.0f);
        const NpcSnapshot *embry = findByRef(inn.Npcs(), "EmbryRef");
        const NpcSnapshot *delphine = findByRef(inn.Npcs(), "DelphineREF");
        const NpcSnapshot *orgnar = findByRef(inn.Npcs(), "OrgnarREF");
        CHECK(embry != nullptr && embry->disabled);
        CHECK(delphine != nullptr && !delphine->disabled && delphine->aiPackage == "Travel");
        CHECK(orgnar != nullptr && !orgnar->disabled && orgnar->aiPackage == "SandboxWorking");
        const Vec3 delphineStart = delphine != nullptr ? delphine->position : Vec3{};
        const Vec3 orgnarStart = orgnar != nullptr ? orgnar->position : Vec3{};
        float orgnarMaxDistSq = 0.0f;
        for (int i = 0; i < 600; ++i) {
            inn.Update(1.0f / 60.0f);
            if (const NpcSnapshot *o = findByRef(inn.Npcs(), "OrgnarREF"))
                orgnarMaxDistSq = std::max(orgnarMaxDistSq, distSq(orgnarStart, o->position));
        }
        delphine = findByRef(inn.Npcs(), "DelphineREF");
        orgnar = findByRef(inn.Npcs(), "OrgnarREF");
        CHECK(delphine != nullptr && distSq(delphineStart, delphine->position) > 0.0625f);
        CHECK(orgnar != nullptr && orgnarMaxDistSq > 0.0625f);
        inn.SetGameHour(22.5f);
        for (int i = 0; i < 5; ++i)
            inn.Update(1.0f / 60.0f);
        embry = findByRef(inn.Npcs(), "EmbryRef");
        CHECK(embry != nullptr && !embry->disabled && embry->aiPackage == "Sandbox");
        std::printf("Skyrim M19 AI smoke: Riverwood guards=3 villagers=8 projected ped_home_night=1 "
                    "inn_embry_hidden_day=1 inn_embry_sleep_night=1\n");
    }
}

} // namespace

int main()
{
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "openck_m19_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    TestTes4LandParsingAndLaziness(tempDir);
    TestSyntheticPackAndXesp();
    PhysicsWorld::InitializeJolt();
    TestTes4TerrainAndStreaming(tempDir);
    TestLiveSkyrimRiverwood();
    TestLiveSkyrimAi();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
