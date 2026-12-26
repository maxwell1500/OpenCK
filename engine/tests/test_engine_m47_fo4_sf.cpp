// OpenCK v3.0 M47 tests: FO4 binary BGSM/BGEM & Starfield .mat MaterialReader,
// Starfield BTDB BtdReader, Fallout4/Starfield ESM format detection, 3-mod stacked
// EsmReader::LoadWithOverlays, Starfield 1.0m unit scale, and external .mesh/.mat bridge.
#include "PhysicsWorld.hpp"
#include "io/BtdReader.hpp"
#include "io/EsmReader.hpp"
#include "io/MaterialReader.hpp"
#include "io/MeshReader.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"

#include <zlib.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace openck;

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
    ++gChecks;
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++gFailures;
    }
}

void CheckNear(double actual, double expected, double tol, const char *expr, int line)
{
    ++gChecks;
    if (!(std::fabs(actual - expected) <= tol)) {
        std::fprintf(stderr, "FAIL line %d: %s = %.5f, expected %.5f +/- %.5f\n", line, expr, actual,
                     expected, tol);
        ++gFailures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)
#define CHECK_NEAR(actual, expected, tol) CheckNear(double(actual), double(expected), double(tol), #actual, __LINE__)

struct Bytes {
    std::vector<uint8_t> b;

    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    }
    void I16(int16_t v) { U16(static_cast<uint16_t>(v)); }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
    }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t raw = 0;
        std::memcpy(&raw, &v, sizeof(raw));
        U32(raw);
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
    void MatStr(const std::string &s)
    {
        // FO4 BGSM/BGEM strings are uint32 length (including NUL terminator) + bytes.
        U32(static_cast<uint32_t>(s.size() + 1u));
        ZStr(s);
    }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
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

std::vector<uint8_t> ZlibCompress(const std::vector<uint8_t> &src)
{
    uLongf cap = compressBound(static_cast<uLong>(src.size()));
    std::vector<uint8_t> out(static_cast<size_t>(cap));
    const int rc = compress(out.data(), &cap, src.data(), static_cast<uLong>(src.size()));
    CHECK(rc == Z_OK);
    out.resize(static_cast<size_t>(cap));
    return out;
}

void AppendBaseMaterialHeader(Bytes &out, uint32_t magic, uint32_t version, uint8_t alphaTestRef,
                              bool alphaTest, bool twoSided)
{
    out.U32(magic);
    out.U32(version);
    out.U32(3u);      // tileFlags (tileU | tileV)
    out.F32(0.0f);    // uOffset
    out.F32(0.0f);    // vOffset
    out.F32(1.0f);    // uScale
    out.F32(1.0f);    // vScale
    out.F32(1.0f);    // alpha
    out.U8(1u);       // alphaBlendMode
    out.U32(0u);      // alphaBlendSrc
    out.U32(0u);      // alphaBlendDst
    out.U8(alphaTestRef);
    out.U8(alphaTest ? 1u : 0u);
    out.U8(1u);       // zBufferWrite
    out.U8(1u);       // zBufferTest
    out.U8(0u);       // screenSpaceReflections
    out.U8(0u);       // wetnessControlScreenSpaceReflections
    out.U8(0u);       // decal
    out.U8(twoSided ? 1u : 0u);
    out.U8(0u);       // decalNoFade
    out.U8(0u);       // nonOccluder
    out.U8(0u);       // refraction
    out.U8(0u);       // refractionFalloff
    out.F32(0.0f);    // refractionPower
    if (version < 10u) {
        out.U8(1u);   // environmentMapping
        out.F32(1.0f);// environmentMappingMaskScale
    } else {
        out.U8(0u);   // depthBias
    }
    out.U8(0u);       // grayscaleToPaletteColor
    if (version >= 6u)
        out.U8(0xffu);// maskWrites
}

void TestMaterialReader()
{
    // 1. FO4 binary BGSM
    Bytes bgsm;
    AppendBaseMaterialHeader(bgsm, 0x4D534742u, 2u, 128u, true, true);
    bgsm.MatStr("textures/fo4/metal_d.dds");
    bgsm.MatStr("textures/fo4/metal_n.dds");
    bgsm.MatStr("textures/fo4/metal_s.dds");
    bgsm.MatStr("textures/fo4/metal_g.dds");
    bgsm.MatStr("textures/fo4/env.dds");
    bgsm.MatStr("textures/fo4/metal_glow.dds");

    MaterialInfo info;
    std::string err;
    CHECK(ParseBgsm(bgsm.b.data(), bgsm.b.size(), info, &err));
    CHECK(info.diffuseTexture == "textures/fo4/metal_d.dds");
    CHECK(info.normalTexture == "textures/fo4/metal_n.dds");
    CHECK(info.specularTexture == "textures/fo4/metal_s.dds");
    CHECK(info.alphaTest);
    CHECK_NEAR(info.alphaRef, 128.0 / 255.0, 1e-4);
    CHECK(info.twoSided);
    CHECK(info.isGlow);

    // Dispatch by magic even without extension
    CHECK(ParseMaterial("materials/opaque.bin", bgsm.b.data(), bgsm.b.size(), info, &err));
    CHECK(info.diffuseTexture == "textures/fo4/metal_d.dds");

    // Truncated BGSM rejected
    CHECK(!ParseBgsm(bgsm.b.data(), 32u, info, &err));
    CHECK(!ParseBgsm(bgsm.b.data(), 65u, info, &err));

    // Bad magic rejected
    Bytes badBgsm = bgsm;
    badBgsm.b[0] = 'X';
    CHECK(!ParseBgsm(badBgsm.b.data(), badBgsm.b.size(), info, &err));

    // 2. FO4 binary BGEM
    Bytes bgem;
    AppendBaseMaterialHeader(bgem, 0x4D454742u, 2u, 64u, true, false);
    bgem.MatStr("textures/fo4/fx_base.dds");
    bgem.MatStr("textures/fo4/fx_gray.dds");
    bgem.MatStr("textures/fo4/fx_env.dds");
    bgem.MatStr("textures/fo4/fx_normal.dds");
    bgem.MatStr("textures/fo4/fx_mask.dds");

    CHECK(ParseBgem(bgem.b.data(), bgem.b.size(), info, &err));
    CHECK(info.diffuseTexture == "textures/fo4/fx_base.dds");
    CHECK(info.normalTexture == "textures/fo4/fx_normal.dds");
    CHECK(info.specularTexture == "textures/fo4/fx_mask.dds");
    CHECK(info.alphaTest);
    CHECK_NEAR(info.alphaRef, 64.0 / 255.0, 1e-4);
    CHECK(!info.twoSided);

    CHECK(ParseMaterial("materials/fx/laser.bgem", bgem.b.data(), bgem.b.size(), info, &err));
    CHECK(info.diffuseTexture == "textures/fo4/fx_base.dds");
    CHECK(!ParseBgem(bgem.b.data(), 50u, info, &err));

    // 3. Starfield .mat JSON (compact form)
    const std::string compactMat = R"({
        "UnknownSection": { "Flag": 123, "Array": [1, 2, true, null] },
        "Color": "textures/sf/panel_color.dds",
        "Normal": "textures/sf/panel_normal.dds",
        "Rough": "textures/sf/panel_rough.dds",
        "Metal": "textures/sf/panel_metal.dds",
        "TwoSided": true,
        "AlphaTest": true,
        "AlphaThreshold": 0.45
    })";
    CHECK(ParseMaterial("materials/sf/panel.mat",
                        reinterpret_cast<const uint8_t *>(compactMat.data()), compactMat.size(),
                        info, &err));
    CHECK(info.diffuseTexture == "textures/sf/panel_color.dds");
    CHECK(info.normalTexture == "textures/sf/panel_normal.dds");
    CHECK(info.roughnessTexture == "textures/sf/panel_rough.dds");
    CHECK(info.specularTexture == "textures/sf/panel_metal.dds");
    CHECK(info.twoSided);
    CHECK(info.alphaTest);
    CHECK_NEAR(info.alphaRef, 0.45, 1e-4);

    // 4. Starfield .mat JSON (nested CE2 TextureSlots + FileName form)
    const std::string nestedMat = R"({
        "Data": {
            "TextureSlots": [
                {
                    "Type": "BSMaterial::ColorTextureSlot",
                    "Data": { "FileName": "textures/sf/hull_albedo.dds" }
                },
                {
                    "Type": "BSMaterial::NormalTextureSlot",
                    "Data": { "FileName": "textures/sf/hull_n.dds" }
                },
                {
                    "Type": "BSMaterial::RoughTextureSlot",
                    "Data": { "FileName": "textures/sf/hull_r.dds" }
                },
                {
                    "Type": "BSMaterial::MetalTextureSlot",
                    "Data": { "FileName": "textures/sf/hull_m.dds" }
                }
            ]
        },
        "IgnoredObject": { "Nested": "value" }
    })";
    CHECK(ParseStarfieldMat(reinterpret_cast<const uint8_t *>(nestedMat.data()), nestedMat.size(),
                            info, &err));
    CHECK(info.diffuseTexture == "textures/sf/hull_albedo.dds");
    CHECK(info.normalTexture == "textures/sf/hull_n.dds");
    CHECK(info.roughnessTexture == "textures/sf/hull_r.dds");
    CHECK(info.specularTexture == "textures/sf/hull_m.dds");

    // Malformed JSON rejected
    const std::string badJson = "{ \"Color\": \"unterminated";
    CHECK(!ParseStarfieldMat(reinterpret_cast<const uint8_t *>(badJson.data()), badJson.size(),
                             info, &err));

    std::printf("M47 MaterialReader: bgsm=ok bgem=ok sf_mat_compact+nested=ok truncated=rejected\n");
}

std::vector<uint8_t> BuildSyntheticStarfieldBtdb()
{
    // 2x2 cells (resX = resY = 256 -> cellMin = -1, cellMax = 0)
    const uint32_t resX = 256u;
    const uint32_t resY = 256u;
    const uint32_t nCells = 4u;

    Bytes out;
    out.Str("BTDB");
    out.U32(6u);         // version
    out.F32(-50.0f);     // worldHeightMin
    out.F32(150.0f);     // worldHeightMax (span = 200.0f)
    out.U32(resX);
    out.U32(resY);
    out.I32(0);          // cellMinX (all zero -> Starfield)
    out.I32(0);          // cellMinY
    out.I32(0);          // cellMaxX
    out.I32(0);          // cellMaxY
    out.U32(2u);         // ltexCount
    out.U32(0x100u);     // ltexFormId[0]
    out.U32(0x200u);     // ltexFormId[1]

    // Per-cell min/max height map (8 bytes/cell)
    out.Zeros(nCells * 8u);
    // Per-quadrant land-texture indices (32 bytes/cell)
    out.Zeros(nCells * 32u);
    // LOD4 height map + land textures (128 bytes/cell each)
    out.Zeros(nCells * 128u);
    out.Zeros(nCells * 128u);
    // LOD3, LOD2, LOD1 tables (1x1 entry = 8 bytes each for 2x2 grid)
    out.Zeros(8u);
    out.Zeros(8u);
    out.Zeros(8u);

    // Prepare LOD0 blocks for cell index 0 (-1,-1) and cell index 3 (0,0)
    std::vector<uint8_t> tile0(65536u, 0);
    auto setU16 = [](std::vector<uint8_t> &buf, size_t off, uint16_t v) {
        buf[off] = static_cast<uint8_t>(v & 0xffu);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xffu);
    };
    setU16(tile0, 0u, 0u);             // -> -50.0m
    setU16(tile0, 2u, 32768u);         // -> ~50.0m
    setU16(tile0, 16383u * 2u, 65535u);// -> 150.0m
    setU16(tile0, 32768u, 1u);         // texture index 1 at sample 0
    const std::vector<uint8_t> comp0 = ZlibCompress(tile0);

    std::vector<uint8_t> tile3(65536u, 0);
    for (size_t i = 0; i < 16384u; ++i)
        setU16(tile3, i * 2u, 16384u); // -> ~0.0m
    const std::vector<uint8_t> comp3 = ZlibCompress(tile3);

    // LOD0 table (4 entries * 8 bytes = 32 bytes)
    out.U32(0u);
    out.U32(static_cast<uint32_t>(comp0.size()));
    out.U32(0u);
    out.U32(0u);
    out.U32(0u);
    out.U32(0u);
    out.U32(static_cast<uint32_t>(comp0.size()));
    out.U32(static_cast<uint32_t>(comp3.size()));

    out.Raw(comp0.data(), comp0.size());
    out.Raw(comp3.data(), comp3.size());
    return out.b;
}

void TestBtdReader(const std::filesystem::path &tmp)
{
    const std::vector<uint8_t> btdb = BuildSyntheticStarfieldBtdb();

    BtdReader mem;
    std::string err;
    CHECK(mem.LoadMemory(btdb.data(), btdb.size(), &err));
    CHECK(mem.IsLoaded());
    CHECK(!mem.IsFileBacked());
    const BtdHeader &h = mem.Header();
    CHECK(h.version == 6u);
    CHECK(h.isStarfield);
    CHECK_NEAR(h.minHeight, -50.0, 1e-4);
    CHECK_NEAR(h.maxHeight, 150.0, 1e-4);
    CHECK_NEAR(h.cellSize, 100.0, 1e-4);
    CHECK(h.minCellX == -1 && h.maxCellX == 0);
    CHECK(h.minCellY == -1 && h.maxCellY == 0);
    CHECK(h.cellCountX == 2u && h.cellCountY == 2u);
    CHECK(h.ltexCount == 2u && h.ltexFormIds.size() == 2u && h.ltexFormIds[1] == 0x200u);

    std::vector<float> heights;
    CHECK(mem.LoadCellHeights(-1, -1, heights, &err));
    CHECK(heights.size() == BtdReader::kCellSampleCount);
    CHECK_NEAR(heights[0], -50.0, 1e-3);
    CHECK_NEAR(heights[1], 50.0015, 0.05);
    CHECK_NEAR(heights[16383], 150.0, 1e-3);

    CHECK(mem.LoadCellHeights(0, 0, heights, &err));
    CHECK_NEAR(heights[0], 0.0015, 0.05);

    // Empty block and out-of-bounds cell rejected
    CHECK(!mem.LoadCellHeights(0, -1, heights, &err));
    CHECK(!mem.LoadCellHeights(1, 0, heights, &err));

    // File-backed lazy read
    const auto btdPath = tmp / "m47_planet.btd";
    CHECK(WriteBytes(btdPath, btdb));
    BtdReader disk;
    CHECK(disk.LoadFile(btdPath.u8string(), &err));
    CHECK(disk.IsFileBacked());
    CHECK(disk.LoadCellHeights(-1, -1, heights, &err));
    CHECK_NEAR(heights[16383], 150.0, 1e-3);

    // Truncated & bad magic rejected
    BtdReader bad;
    CHECK(!bad.LoadMemory(btdb.data(), 20u, &err));
    std::vector<uint8_t> truncNoLod0 = btdb;
    truncNoLod0.resize(120u);
    CHECK(!bad.LoadMemory(truncNoLod0.data(), truncNoLod0.size(), &err));
    std::vector<uint8_t> badMagic = btdb;
    badMagic[0] = 'X';
    CHECK(!bad.LoadMemory(badMagic.data(), badMagic.size(), &err));

    std::printf("M47 BtdReader: BTDB v6 Starfield 2x2 cells=100m lod0=128x128 lazy=ok truncated=rejected\n");
}

// ---- Synthetic TES4/FO4/Starfield ESM builders --------------------------------

Bytes MakeTes4Sub(const std::string &tag, const Bytes &body)
{
    Bytes out;
    out.Str(tag);
    out.U16(static_cast<uint16_t>(body.b.size()));
    out.Append(body);
    return out;
}

Bytes MakeTes4SubStr(const std::string &tag, const std::string &s)
{
    Bytes body;
    body.ZStr(s);
    return MakeTes4Sub(tag, body);
}

Bytes MakeTes4SubU32(const std::string &tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeTes4Sub(tag, body);
}

Bytes MakeTes4SubU8(const std::string &tag, uint8_t v)
{
    Bytes body;
    body.U8(v);
    return MakeTes4Sub(tag, body);
}

Bytes MakeTes4Record(const std::string &type, uint32_t formId, uint32_t flags, uint16_t formVersion,
                     const Bytes &payload)
{
    Bytes out;
    out.Str(type);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0u);
    out.U16(formVersion);
    out.U16(0u);
    out.Append(payload);
    return out;
}

Bytes MakeTes4Grup(const std::array<uint8_t, 4> &label, uint32_t groupType, const Bytes &children)
{
    Bytes out;
    out.Str("GRUP");
    out.U32(static_cast<uint32_t>(24u + children.b.size()));
    out.Raw(label.data(), 4);
    out.U32(groupType);
    out.Zeros(8u);
    out.Append(children);
    return out;
}

std::array<uint8_t, 4> LabelTag(const char *tag)
{
    return {uint8_t(tag[0]), uint8_t(tag[1]), uint8_t(tag[2]), uint8_t(tag[3])};
}

std::array<uint8_t, 4> LabelId(uint32_t id)
{
    return {uint8_t(id & 0xffu), uint8_t((id >> 8) & 0xffu), uint8_t((id >> 16) & 0xffu),
            uint8_t((id >> 24) & 0xffu)};
}

Bytes MakeTes4Header(float hedrVersion, uint16_t formVersion, const std::vector<std::string> &masters)
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(hedrVersion);
    hedr.U32(0u);
    hedr.U32(0x800u);
    payload.Append(MakeTes4Sub("HEDR", hedr));
    for (const std::string &m : masters) {
        payload.Append(MakeTes4SubStr("MAST", m));
        Bytes data8;
        data8.Zeros(8u);
        payload.Append(MakeTes4Sub("DATA", data8));
    }
    return MakeTes4Record("TES4", 0u, 0u, formVersion, payload);
}

Bytes MakeStat(uint32_t formId, uint16_t formVersion, const std::string &edid,
               const std::string &fullName, const std::string &model)
{
    Bytes p;
    p.Append(MakeTes4SubStr("EDID", edid));
    p.Append(MakeTes4SubStr("FULL", fullName));
    p.Append(MakeTes4SubStr("MODL", model));
    return MakeTes4Record("STAT", formId, 0u, formVersion, p);
}

Bytes MakeRef(uint32_t formId, uint16_t formVersion, const std::string &edid,
              uint32_t baseFormId, float x, float y, float z)
{
    Bytes p;
    p.Append(MakeTes4SubStr("EDID", edid));
    p.Append(MakeTes4SubU32("NAME", baseFormId));
    Bytes d;
    d.F32(x); d.F32(y); d.F32(z);
    d.F32(0.0f); d.F32(0.0f); d.F32(0.0f);
    p.Append(MakeTes4Sub("DATA", d));
    return MakeTes4Record("REFR", formId, 0u, formVersion, p);
}

Bytes MakeInteriorCellBlock(uint32_t cellFormId, uint16_t formVersion, const std::string &edid,
                            const Bytes &refs)
{
    Bytes cp;
    cp.Append(MakeTes4SubStr("EDID", edid));
    cp.Append(MakeTes4SubU8("DATA", 1u)); // interior
    Bytes cellBlock;
    cellBlock.Append(MakeTes4Record("CELL", cellFormId, 0u, formVersion, cp));
    if (!refs.b.empty()) {
        const Bytes g9 = MakeTes4Grup(LabelId(cellFormId), 9u, refs);
        const Bytes g6 = MakeTes4Grup(LabelId(cellFormId), 6u, g9);
        cellBlock.Append(g6);
    }
    return MakeTes4Grup(LabelTag("CELL"), 0u, cellBlock);
}

void TestLoadWithOverlaysAndFormats(const std::filesystem::path &tmp)
{
    // Format detection for Fallout 4 (0.95 / 131) and Starfield (0.96 / 556)
    {
        Bytes fo4;
        fo4.Append(MakeTes4Header(0.95f, 131u, {}));
        fo4.Append(MakeTes4Grup(LabelTag("STAT"), 0u,
                                MakeStat(0x5001u, 131u, "Fo4Stat", "FO4 Stat", "meshes/a.nif")));
        fo4.Append(MakeInteriorCellBlock(0x2001u, 131u, "Fo4Cell", Bytes{}));
        EsmPlugin p;
        std::string err;
        CHECK(EsmReader::Parse(fo4.b.data(), fo4.b.size(), p, err));
        CHECK(p.format == EsmPlugin::Fallout4);
        CHECK(EsmPlugin::IsTes4Family(p.format));
    }
    {
        Bytes sf;
        sf.Append(MakeTes4Header(0.96f, 556u, {}));
        sf.Append(MakeTes4Grup(LabelTag("STAT"), 0u,
                               MakeStat(0x5001u, 556u, "SfStat", "SF Stat", "meshes/a.nif")));
        sf.Append(MakeInteriorCellBlock(0x2001u, 556u, "SfCell", Bytes{}));
        EsmPlugin p;
        std::string err;
        CHECK(EsmReader::Parse(sf.b.data(), sf.b.size(), p, err));
        CHECK(p.format == EsmPlugin::Starfield);
        CHECK(EsmPlugin::IsTes4Family(p.format));
    }

    // 3-mod stacked LoadWithOverlays: master + overlay1 + overlay2 (last wins)
    const uint16_t fv = 44u;
    const auto masterPath = tmp / "M47_Master.esm";
    const auto overlay1Path = tmp / "M47_Overlay1.esp";
    const auto overlay2Path = tmp / "M47_Overlay2.esp";

    Bytes master;
    master.Append(MakeTes4Header(1.70f, fv, {}));
    Bytes mStats;
    mStats.Append(MakeStat(0x00005001u, fv, "SharedStat", "Master", "meshes/m.nif"));
    mStats.Append(MakeStat(0x00005002u, fv, "KeepStat", "KeepMaster", "meshes/k.nif"));
    master.Append(MakeTes4Grup(LabelTag("STAT"), 0u, mStats));
    master.Append(MakeInteriorCellBlock(0x00002001u, fv, "M47Cell",
                                        MakeRef(0x00006001u, fv, "SharedRef", 0x00005001u, 10.0f, 20.0f, 30.0f)));
    CHECK(WriteBytes(masterPath, master.b));

    Bytes ov1;
    ov1.Append(MakeTes4Header(1.70f, fv, {"M47_Master.esm"}));
    Bytes o1Stats;
    o1Stats.Append(MakeStat(0x00005001u, fv, "SharedStat", "Overlay1", "meshes/o1.nif"));
    o1Stats.Append(MakeStat(0x01005010u, fv, "Overlay1New", "FromOverlay1", "meshes/n1.nif"));
    ov1.Append(MakeTes4Grup(LabelTag("STAT"), 0u, o1Stats));
    ov1.Append(MakeInteriorCellBlock(0x00002001u, fv, "M47Cell",
                                     MakeRef(0x00006001u, fv, "SharedRef", 0x00005001u, 100.0f, 200.0f, 300.0f)));
    CHECK(WriteBytes(overlay1Path, ov1.b));

    Bytes ov2;
    ov2.Append(MakeTes4Header(1.70f, fv, {"M47_Master.esm", "M47_Overlay1.esp"}));
    Bytes o2Stats;
    o2Stats.Append(MakeStat(0x00005001u, fv, "SharedStat", "Overlay2", "meshes/o2.nif"));
    o2Stats.Append(MakeStat(0x01005010u, fv, "Overlay1New", "Overlay2Overrides1", "meshes/n2.nif"));
    ov2.Append(MakeTes4Grup(LabelTag("STAT"), 0u, o2Stats));
    ov2.Append(MakeInteriorCellBlock(0x00002001u, fv, "M47Cell",
                                     MakeRef(0x00006001u, fv, "SharedRef", 0x00005001u, 400.0f, 500.0f, 600.0f)));
    CHECK(WriteBytes(overlay2Path, ov2.b));

    EsmPlugin merged;
    std::string err;
    CHECK(EsmReader::LoadWithOverlays(masterPath.u8string(),
                                      {overlay1Path.u8string(), overlay2Path.u8string()},
                                      merged, &err));
    CHECK(merged.masterNames.size() == 3u);

    const EsmObject *shared = merged.FindObject(0x00005001u);
    CHECK(shared != nullptr && shared->fullName == "Overlay2" && shared->modelPath == "meshes/o2.nif");

    const EsmObject *kept = merged.FindObject(0x00005002u);
    CHECK(kept != nullptr && kept->fullName == "KeepMaster");

    const EsmObject *fromOv1 = merged.FindObject(0x01005010u);
    CHECK(fromOv1 != nullptr && fromOv1->fullName == "Overlay2Overrides1");

    const EsmRef *ref = merged.FindRef(0x00006001u);
    CHECK(ref != nullptr);
    if (ref != nullptr) {
        CHECK_NEAR(ref->position.x, 400.0, 1e-3);
        CHECK_NEAR(ref->position.y, 500.0, 1e-3);
        CHECK_NEAR(ref->position.z, 600.0, 1e-3);
    }

    std::printf("M47 LoadWithOverlays: FO4/SF formats=ok 3-mod last-wins+remap=ok\n");
}

void TestUnitScaleAndExternalBridge(const std::filesystem::path &tmp)
{
    EsmPlugin sf;
    sf.format = EsmPlugin::Starfield;
    CHECK_NEAR(GameUnitToMetersForEsm(sf), 1.0, 1e-6);
    CHECK_NEAR(CellUnitsForEsm(sf), 100.0, 1e-6);

    int32_t gx = 0, gy = 0;
    EnginePositionToCellGrid(sf, {250.0f, 0.0f, -150.0f}, gx, gy);
    CHECK(gx == 2 && gy == 1);

    EsmPlugin sse;
    sse.format = EsmPlugin::SkyrimSE;
    CHECK_NEAR(GameUnitToMetersForEsm(sse), kNifGameUnitToMeters, 1e-6);
    CHECK_NEAR(CellUnitsForEsm(sse), 4096.0, 1e-6);

    EsmPlugin fo4;
    fo4.format = EsmPlugin::Fallout4;
    CHECK_NEAR(GameUnitToMetersForEsm(fo4), kNifGameUnitToMeters, 1e-6);
    CHECK_NEAR(CellUnitsForEsm(fo4), 4096.0, 1e-6);

    EsmPlugin tes3;
    tes3.format = EsmPlugin::Tes3;
    CHECK_NEAR(GameUnitToMetersForEsm(tes3), kNifGameUnitToMeters, 1e-6);
    CHECK_NEAR(CellUnitsForEsm(tes3), 8192.0, 1e-6);

    // Bridge external .mesh + .mat via ResolveModelExternalRefs
    const auto dataDir = tmp / "m47_data";
    Bytes mesh;
    mesh.U32(1u);      // version
    mesh.U32(3u);      // 1 triangle
    mesh.U16(0u); mesh.U16(1u); mesh.U16(2u);
    mesh.F32(2.0f);    // maxCoord (m)
    mesh.U32(0u);      // weightsPerVertex
    mesh.U32(3u);      // numPositions
    mesh.I16(0); mesh.I16(0); mesh.I16(0);
    mesh.I16(16383); mesh.I16(0); mesh.I16(0);
    mesh.I16(0); mesh.I16(16383); mesh.I16(0);
    mesh.U32(0u);      // uv1
    mesh.U32(0u);      // uv2
    mesh.U32(0u);      // colors
    mesh.U32(0u);      // normals
    CHECK(WriteBytes(dataDir / "geometries" / "prop_tri.mesh", mesh.b));

    const std::string matText = R"({
        "Color": "textures/sf/prop_color.dds",
        "Normal": "textures/sf/prop_normal.dds"
    })";
    std::vector<uint8_t> matBytes(matText.begin(), matText.end());
    CHECK(WriteBytes(dataDir / "materials" / "sf" / "prop.mat", matBytes));

    PhysicsWorld::InitializeJolt();
    {
        GameWorld world;
        CHECK_NEAR(world.gravity, -9.81, 1e-4);

        NifModel model;
        NifShape shape;
        shape.name = "prop_tri";
        shape.materialPath = "materials/sf/prop.mat";
        shape.vertexCount = 0u;
        shape.indexCount = 0u;
        model.shapes.push_back(shape);

        ResolveModelExternalRefs(world, dataDir.u8string(), model);
        CHECK(model.vertexCount == 3u && model.triangleCount == 1u);
        CHECK(model.shapes[0].vertexCount == 3u && model.shapes[0].indexCount == 3u);
        CHECK(model.shapes[0].diffuseTexture == "textures/sf/prop_color.dds");
        CHECK(model.shapes[0].normalTexture == "textures/sf/prop_normal.dds");
    }
    PhysicsWorld::ShutdownJolt();

    std::printf("M47 UnitScale+Bridge: SF=1.0m(100m cell) SSE=0.01m mesh+mat_bridge=ok gravity=-9.81\n");
}

} // namespace

int main()
{
    std::error_code ec;
    const auto tmp = std::filesystem::temp_directory_path(ec) /
                     ("openck_m47_test_" + std::to_string(
#ifdef _WIN32
                                               static_cast<unsigned long>(GetCurrentProcessId())
#else
                                               0ul
#endif
                                               ));
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    TestMaterialReader();
    TestBtdReader(tmp);
    TestLoadWithOverlaysAndFormats(tmp);
    TestUnitScaleAndExternalBridge(tmp);

    std::filesystem::remove_all(tmp, ec);
    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
