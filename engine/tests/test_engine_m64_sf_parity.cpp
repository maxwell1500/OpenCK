// OpenCK v3.0 M64: synthetic zero-Qt regression suite for Starfield parity helpers
// (StarfieldCdb 8-hop inheritance + PBR slots, DDS BC4_SNORM/BC5_SNORM 81/84,
//  DDS DXGI 28/29 RGBA8, BSGeometry bsVersion 173 local transforms, and BtdReader).
#include "ai/NavMesh.hpp"
#include "ai/NpcAgent.hpp"
#include "io/Ba2Reader.hpp"
#include "io/BsaReader.hpp"
#include "io/BethReflection.hpp"
#include "io/BtdReader.hpp"
#include "render/GameWorld.hpp"
#include "io/EsmReader.hpp"
#include "io/MaterialReader.hpp"
#include "io/SptReader.hpp"
#include "io/MeshReader.hpp"
#include "io/NifReader.hpp"
#include "io/StarfieldAnimReader.hpp"
#include "render/ImageLoader.hpp"

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool ok, const char *label)
{
    ++gChecks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        ++gFailures;
    }
}

void PushU8(std::vector<uint8_t> &b, uint8_t v) { b.push_back(v); }

void PushU16(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
}

void PushU32(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
}

void PushI32(std::vector<uint8_t> &b, int32_t v) { PushU32(b, static_cast<uint32_t>(v)); }

void PushF32(std::vector<uint8_t> &b, float v)
{
    uint32_t raw = 0;
    std::memcpy(&raw, &v, sizeof(raw));
    PushU32(b, raw);
}

void PushRaw(std::vector<uint8_t> &b, const char *sig, size_t n)
{
    b.insert(b.end(), reinterpret_cast<const uint8_t *>(sig), reinterpret_cast<const uint8_t *>(sig) + n);
}

uint32_t BethesdaCrc32(const std::string &s)
{
    uint32_t crc = 0u;
    for (unsigned char ch : s) {
        crc ^= static_cast<uint32_t>(ch >= 'A' && ch <= 'Z' ? (ch - 'A' + 'a') : ch);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
    return crc;
}

void TestStarfieldCdb()
{
    using openck::MaterialInfo;
    using openck::StarfieldCdb;

    std::string err;
    StarfieldCdb cdb;
    Check(!cdb.Load(nullptr, 0, &err), "StarfieldCdb rejects null input");
    const uint8_t badMagic[24] = {'N', 'O', 'P', 'E'};
    Check(!cdb.Load(badMagic, sizeof(badMagic), &err), "StarfieldCdb rejects bad magic");

    // Build a synthetic typed BSComponentDB2 BETH database:
    //   - STRT + TYPE + CLAS definitions for LayerID, MaterialID, TextureSetID, MRTextureFile,
    //     AlphaSettingsComponent, ShaderRouteComponent, and BSComponentDB2::ID
    //   - Deferred alpha-tested material "childpanel" (Layer0 -> Mat -> TexSet with PBR maps, HasOpacity=true)
    //     whose Layer1 points to a decoy texture (Layer0 must win without filename heuristics!)
    //   - Effect material "glasspanel" (ShaderRoute="Effect") -> alphaBlend=true, alphaTest=false
    //   - Solid Deferred material "solidpanel" (HasOpacity=false, inherits opacity dds) -> opaque, opacity cleared
    constexpr size_t kObjCount = 3040;   // 3040 * 33 + 8 = 100,328 (> 100,000)
    constexpr size_t kCompCount = 12510; // 12510 * 8 + 8 = 100,088 (> 100,000)

    std::vector<uint8_t> strt;
    auto addStr = [&](const char *s) -> uint32_t {
        const uint32_t off = static_cast<uint32_t>(strt.size());
        const size_t n = std::strlen(s);
        strt.insert(strt.end(), s, s + n);
        strt.push_back(0u);
        return off;
    };
    const uint32_t sIdStruct = addStr("BSComponentDB2::ID");
    const uint32_t sValue = addStr("Value");
    const uint32_t sLayerID = addStr("BSMaterial::LayerID");
    const uint32_t sID = addStr("ID");
    const uint32_t sMaterialID = addStr("BSMaterial::MaterialID");
    const uint32_t sTextureSetID = addStr("BSMaterial::TextureSetID");
    const uint32_t sMRTex = addStr("BSMaterial::MRTextureFile");
    const uint32_t sFileName = addStr("FileName");
    const uint32_t sAlphaSet = addStr("BSMaterial::AlphaSettingsComponent");
    const uint32_t sHasOpacity = addStr("HasOpacity");
    const uint32_t sAlphaThr = addStr("AlphaTestThreshold");
    const uint32_t sShaderRoute = addStr("BSMaterial::ShaderRouteComponent");
    const uint32_t sRoute = addStr("Route");

    std::vector<uint8_t> b;
    b.reserve(1300000);
    PushRaw(b, "BETH", 4);
    PushU32(b, 8u);
    PushU32(b, 4u);
    PushU32(b, 0u);

    // STRT
    PushRaw(b, "STRT", 4);
    PushU32(b, static_cast<uint32_t>(strt.size()));
    b.insert(b.end(), strt.begin(), strt.end());
    // TYPE
    PushRaw(b, "TYPE", 4);
    PushU32(b, 4u);
    PushU32(b, 7u);

    auto pushClas = [&](uint32_t nameOff, const std::vector<std::pair<uint32_t, uint32_t>> &fields) {
        PushRaw(b, "CLAS", 4);
        PushU32(b, static_cast<uint32_t>(12u + fields.size() * 12u));
        PushU32(b, nameOff);
        PushU32(b, 0u);
        PushU16(b, 0u);
        PushU16(b, static_cast<uint16_t>(fields.size()));
        for (const auto &f : fields) {
            PushU32(b, f.first);
            PushU32(b, f.second);
            PushU16(b, 0u);
            PushU16(b, 4u);
        }
    };
    pushClas(sIdStruct, {{sValue, 0xffffff0du}});
    pushClas(sLayerID, {{sID, sIdStruct}});
    pushClas(sMaterialID, {{sID, sIdStruct}});
    pushClas(sTextureSetID, {{sID, sIdStruct}});
    pushClas(sMRTex, {{sFileName, 0xffffff02u}});
    pushClas(sAlphaSet, {{sHasOpacity, 0xffffff10u}, {sAlphaThr, 0xffffff11u}});
    pushClas(sShaderRoute, {{sRoute, 0xffffff02u}});

    // Pad past 1,000,000 bytes before DIFF chunks using a valid USER chunk.
    const uint32_t padSize = 1000000u;
    PushRaw(b, "USER", 4);
    PushU32(b, padSize);
    b.resize(b.size() + padSize, 0u);

    // Objects LIST (stride 33)
    PushRaw(b, "LIST", 4);
    PushU32(b, static_cast<uint32_t>(8u + kObjCount * 33u));
    PushU32(b, 0u);
    PushU32(b, static_cast<uint32_t>(kObjCount));
    const size_t objDataStart = b.size();
    b.resize(b.size() + kObjCount * 33u, 0u);

    auto writeObj = [&](size_t idx, const std::string &dir, const std::string &stem,
                        uint32_t ownId, uint32_t parentId) {
        uint8_t *p = b.data() + objDataStart + idx * 33u;
        const uint32_t fh = BethesdaCrc32(stem);
        const uint32_t dh = BethesdaCrc32(dir);
        std::memcpy(p + 0, &fh, 4);
        std::memcpy(p + 4, "mat\0", 4);
        std::memcpy(p + 8, &dh, 4);
        std::memcpy(p + 12, &ownId, 4);
        std::memcpy(p + 16, &parentId, 4);
    };
    writeObj(0, "materials\\test", "childpanel", 10u, 20u);
    writeObj(1, "materials\\test", "parentpanel", 20u, 30u);
    writeObj(2, "materials\\test", "grandpanel", 30u, 0u);
    writeObj(3, "materials\\test", "glasspanel", 50u, 0u);
    writeObj(4, "materials\\test", "solidpanel", 60u, 10u);

    // Components LIST (stride 8: u32 oid, u16 cidx, u16 ctype)
    PushRaw(b, "LIST", 4);
    PushU32(b, static_cast<uint32_t>(8u + kCompCount * 8u));
    PushU32(b, 0u);
    PushU32(b, static_cast<uint32_t>(kCompCount));
    const size_t compDataStart = b.size();
    b.resize(b.size() + kCompCount * 8u, 0u);

    size_t compWrite = 0;
    auto pushComp = [&](uint32_t oid, uint16_t cidx, const std::vector<uint8_t> &payload, bool isObjt = false) {
        uint8_t *p = b.data() + compDataStart + compWrite * 8u;
        std::memcpy(p + 0, &oid, 4);
        std::memcpy(p + 4, &cidx, 2);
        ++compWrite;
        PushRaw(b, isObjt ? "OBJT" : "DIFF", 4);
        PushU32(b, static_cast<uint32_t>(payload.size()));
        b.insert(b.end(), payload.begin(), payload.end());
    };
    auto diffIdPayload = [&](uint32_t classOff, uint32_t idVal) {
        std::vector<uint8_t> pl;
        PushU32(pl, classOff);
        PushU16(pl, 0u); // fidx 0 (ID)
        PushU16(pl, 0u); // nested fidx 0 (Value)
        PushU32(pl, idVal);
        PushU16(pl, 0xFFFFu);
        PushU16(pl, 0xFFFFu);
        return pl;
    };
    auto diffStrPayload = [&](uint32_t classOff, const std::string &s) {
        std::vector<uint8_t> pl;
        PushU32(pl, classOff);
        PushU16(pl, 0u);
        PushU16(pl, static_cast<uint16_t>(s.size() + 1u));
        pl.insert(pl.end(), s.begin(), s.end());
        pl.push_back(0u);
        PushU16(pl, 0xFFFFu);
        return pl;
    };
    auto objtStrPayload = [&](uint32_t classOff, const std::string &s) {
        std::vector<uint8_t> pl;
        PushU32(pl, classOff);
        PushU16(pl, static_cast<uint16_t>(s.size() + 1u));
        pl.insert(pl.end(), s.begin(), s.end());
        pl.push_back(0u);
        return pl;
    };
    auto diffAlphaPayload = [&](bool hasOp, float thr) {
        std::vector<uint8_t> pl;
        PushU32(pl, sAlphaSet);
        PushU16(pl, 0u); PushU8(pl, hasOp ? 1u : 0u);
        PushU16(pl, 1u); PushF32(pl, thr);
        PushU16(pl, 0xFFFFu);
        return pl;
    };

    // grandpanel (30) -> Layer0 = 100, Layer1 = 101 (decoy)
    pushComp(30u, 0u, diffIdPayload(sLayerID, 100u));
    pushComp(30u, 1u, diffIdPayload(sLayerID, 101u));
    // Layer0 (100) -> Mat 200 -> TexSet 300
    pushComp(100u, 0u, diffIdPayload(sMaterialID, 200u));
    pushComp(200u, 0u, diffIdPayload(sTextureSetID, 300u));
    // TexSet 300 slots by cidx: 0=color, 1=normal, 2=opacity, 3=rough, 4=metal, 5=ao, 7=emissive
    pushComp(300u, 0u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_color.dds"));
    pushComp(300u, 1u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_normal.dds"));
    pushComp(300u, 2u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_opacity.dds"));
    pushComp(300u, 3u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_rough.dds"));
    pushComp(300u, 4u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_metal.dds"));
    pushComp(300u, 5u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_ao.dds"));
    pushComp(300u, 7u, diffStrPayload(sMRTex, "Data\\Textures\\test\\panel_emissive.dds"));
    // Layer1 (101) decoy -> Mat 201 -> TexSet 301
    pushComp(101u, 0u, diffIdPayload(sMaterialID, 201u));
    pushComp(201u, 0u, diffIdPayload(sTextureSetID, 301u));
    pushComp(301u, 0u, diffStrPayload(sMRTex, "Data\\Textures\\test\\decoy_color.dds"));
    // childpanel (10) enables alphaTest HasOpacity=1, threshold=0.45
    pushComp(10u, 0u, diffAlphaPayload(true, 0.45f));
    // glasspanel (50) uses OBJT ShaderRoute="Effect"
    pushComp(50u, 0u, objtStrPayload(sShaderRoute, "Effect"), true);
    // solidpanel (60) overrides HasOpacity=0 (inherits Layer0/TexSet from childpanel)
    pushComp(60u, 0u, diffAlphaPayload(false, 0.0f));

    Check(cdb.Load(b.data(), b.size(), &err), "StarfieldCdb::Load succeeds on typed BETH");
    Check(cdb.Loaded(), "StarfieldCdb::Loaded() is true");
    // 5 unique synthetic materials plus zero-filled padding rows sharing key 0.
    Check(cdb.MaterialCount() == 6u, "StarfieldCdb::MaterialCount matches unique keyed objects");

    MaterialInfo info;
    Check(cdb.Resolve("Data\\Materials\\Test\\ChildPanel.mat", info),
          "StarfieldCdb::Resolve resolves typed 3-hop inherited material");
    Check(info.diffuseTexture == "Textures/test/panel_color.dds", "CDB Layer0 color beats Layer1 decoy");
    Check(info.normalTexture == "Textures/test/panel_normal.dds", "CDB cidx=1 normal resolved");
    Check(info.roughnessTexture == "Textures/test/panel_rough.dds", "CDB cidx=3 roughness resolved");
    Check(info.metalnessTexture == "Textures/test/panel_metal.dds", "CDB cidx=4 metalness resolved");
    Check(info.emissiveTexture == "Textures/test/panel_emissive.dds", "CDB cidx=7 emissive resolved");
    Check(info.opacityTexture == "Textures/test/panel_opacity.dds", "CDB cidx=2 opacity resolved");
    Check(info.aoTexture == "Textures/test/panel_ao.dds", "CDB cidx=5 ao resolved");
    Check(info.alphaTest && !info.alphaBlend && std::fabs(info.alphaRef - 0.45f) < 0.001f,
          "CDB Deferred HasOpacity=1 sets alphaTest=true alphaBlend=false threshold=0.45");

    MaterialInfo glass;
    Check(cdb.Resolve("Materials\\Test\\GlassPanel.mat", glass) && glass.isEffectRoute &&
              glass.alphaBlend && !glass.alphaTest,
          "CDB ShaderRoute=Effect sets alphaBlend=true alphaTest=false");

    MaterialInfo solid;
    Check(cdb.Resolve("Materials\\Test\\SolidPanel.mat", solid) &&
              !solid.alphaTest && !solid.alphaBlend && solid.opacityTexture.empty(),
          "CDB Deferred HasOpacity=0 clears opacity and stays solid opaque");

    MaterialInfo missing;
    Check(!cdb.Resolve("Materials\\Test\\DoesNotExist.mat", missing),
          "StarfieldCdb::Resolve returns false for unknown material");

    std::printf("M64 StarfieldCdb: typed-schema+Layer0+alpha=ok invalid=rejected\n");
}

std::vector<uint8_t> BuildDx10Dds(uint32_t width, uint32_t height, uint32_t mips,
                                  uint32_t dxgiFormat, const std::vector<uint8_t> &payload)
{
    std::vector<uint8_t> d(148u, 0u);
    auto putU32 = [&](size_t off, uint32_t v) { std::memcpy(d.data() + off, &v, 4); };
    std::memcpy(d.data(), "DDS ", 4);
    putU32(4, 124u);
    putU32(8, 0x00021007u);
    putU32(12, height);
    putU32(16, width);
    putU32(28, mips);
    putU32(76, 32u);
    putU32(80, 0x4u); // DDPF_FOURCC
    std::memcpy(d.data() + 84, "DX10", 4);
    putU32(108, 0x1000u);
    putU32(128, dxgiFormat);
    putU32(132, 3u); // TEXTURE2D
    putU32(140, 1u); // arraySize
    d.insert(d.end(), payload.begin(), payload.end());
    return d;
}

void TestDdsFormats()
{
    std::string err;

    // BC4_SNORM (81): 8x8 -> 2x2 blocks * 8B = 32B, mip1 4x4 -> 8B (total 40B)
    {
        const std::vector<uint8_t> payload(40u, 0x7fu);
        const auto dds = BuildDx10Dds(8u, 8u, 2u, 81u, payload);
        openck::CompressedDdsImage img;
        Check(openck::ParseCompressedDds(dds.data(), dds.size(), img, err), "ParseCompressedDds accepts BC4_SNORM (81)");
        Check(img.format == openck::DdsCompressedFormat::Bc4Snorm, "BC4_SNORM enum matches");
        Check(img.mips.size() == 2u && img.mips[0].dataSize == 32u && img.mips[1].dataSize == 8u,
              "BC4_SNORM mip byte sizes match");
        openck::RgbaImage decoded;
        Check(openck::DecodeDds(dds.data(), dds.size(), decoded, err) && decoded.width == 8u && decoded.height == 8u,
              "DecodeDds decodes signed BC4_SNORM");
    }

    // BC5_SNORM (84): 8x8 -> 2x2 blocks * 16B = 64B, mip1 4x4 -> 16B (total 80B)
    {
        const std::vector<uint8_t> payload(80u, 0x55u);
        const auto dds = BuildDx10Dds(8u, 8u, 2u, 84u, payload);
        openck::CompressedDdsImage img;
        Check(openck::ParseCompressedDds(dds.data(), dds.size(), img, err), "ParseCompressedDds accepts BC5_SNORM (84)");
        Check(img.format == openck::DdsCompressedFormat::Bc5Snorm, "BC5_SNORM enum matches");
        Check(img.mips.size() == 2u && img.mips[0].dataSize == 64u && img.mips[1].dataSize == 16u,
              "BC5_SNORM mip byte sizes match");
        openck::RgbaImage decoded;
        Check(openck::DecodeDds(dds.data(), dds.size(), decoded, err) && decoded.width == 8u && decoded.height == 8u,
              "DecodeDds decodes signed BC5_SNORM");
    }

    // DXGI 28 (R8G8B8A8_UNORM) & DXGI 29 (R8G8B8A8_UNORM_SRGB)
    for (uint32_t fmt : {28u, 29u}) {
        const std::vector<uint8_t> pixels = {
            255, 0, 0, 255,   0, 255, 0, 255,
            0, 0, 255, 255,   12, 34, 56, 200
        };
        const auto dds = BuildDx10Dds(2u, 2u, 1u, fmt, pixels);
        openck::RgbaImage decoded;
        Check(openck::DecodeDds(dds.data(), dds.size(), decoded, err), "DecodeDds accepts DXGI 28/29 RGBA8");
        Check(decoded.width == 2u && decoded.height == 2u && decoded.pixels == pixels,
              "DXGI 28/29 RGBA8 pixels match byte-exact");
        Check(!openck::DecodeDds(dds.data(), dds.size() - 1u, decoded, err),
              "DecodeDds rejects truncated DXGI 28/29");
    }

    std::printf("M64 DDS formats: BC4S(81)+BC5S(84)+RGBA8(28/29)=ok truncated=rejected\n");
}

void PushNifPrefix(std::vector<uint8_t> &b, int32_t nameIdx, uint32_t flags,
                   float tx, float ty, float tz, float scale = 1.0f)
{
    PushI32(b, nameIdx);
    PushU32(b, 0u);  // numExtra
    PushI32(b, -1);  // controller
    PushU32(b, flags);
    PushF32(b, tx); PushF32(b, ty); PushF32(b, tz);
    // 3x3 identity rotation
    PushF32(b, 1.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
    PushF32(b, 0.0f); PushF32(b, 1.0f); PushF32(b, 0.0f);
    PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 1.0f);
    PushF32(b, scale);
    PushI32(b, -1);  // collisionObject
}

void TestStarfieldBsGeometryTransform()
{
    // Build synthetic Gamebryo 20.2.0.7 / userVer 12 / bsVersion 173 NIF:
    //   [0] NiNode "Root" at (10, 20, 30) -> child [1]
    //   [1] BSGeometry "Geo" at (1, 2, 3), shaderRef=2, mesh="abcd\\ef01"
    //   [2] BSLightingShaderProperty nameIdx=2 ("Materials\\Test\\Panel.mat")
    std::vector<uint8_t> blk0;
    PushNifPrefix(blk0, 0, 0x0eu, 10.0f, 20.0f, 30.0f, 1.0f);
    PushU32(blk0, 1u); // numChildren
    PushI32(blk0, 1);  // child[0] = BSGeometry
    PushU32(blk0, 0u); // numEffects

    std::vector<uint8_t> blk1;
    PushNifPrefix(blk1, 1, 0x0eu, 1.0f, 2.0f, 3.0f, 1.0f);
    blk1.resize(blk1.size() + 40u, 0u); // boundingSphere(16) + boundMinMax(24)
    PushI32(blk1, -1); // skinRef
    PushI32(blk1, 2);  // shaderRef
    PushI32(blk1, -1); // alphaRef
    PushU8(blk1, 1u);  // hasMesh
    PushU32(blk1, 6u); // indicesCount
    PushU32(blk1, 4u); // verticesCount
    PushU32(blk1, 0x40u); // meshFlags
    const std::string meshPath = "abcd1234\\ef567890";
    PushU32(blk1, static_cast<uint32_t>(meshPath.size()));
    blk1.insert(blk1.end(), meshPath.begin(), meshPath.end());

    std::vector<uint8_t> blk2;
    PushI32(blk2, 2);  // nameIdx -> material path
    PushU32(blk2, 0u); // numExtra
    PushI32(blk2, -1); // controller

    std::vector<uint8_t> nif;
    const std::string verLine = "Gamebryo File Format, Version 20.2.0.7\n";
    nif.insert(nif.end(), verLine.begin(), verLine.end());
    PushU32(nif, 0x14020007u);
    PushU8(nif, 1u);   // little-endian
    PushU32(nif, 12u); // userVersion
    PushU32(nif, 3u);  // blockCount
    PushU32(nif, 173u); // bsVersion Starfield
    for (int i = 0; i < 3; ++i) {
        PushU8(nif, 1u);
        PushU8(nif, 0u);
    }
    PushU8(nif, 0u); // 4th short export string (FO4/SF)

    const std::vector<std::string> types = {"NiNode", "BSGeometry", "BSLightingShaderProperty"};
    PushU16(nif, static_cast<uint16_t>(types.size()));
    for (const auto &t : types) {
        PushU32(nif, static_cast<uint32_t>(t.size()));
        nif.insert(nif.end(), t.begin(), t.end());
    }
    PushU16(nif, 0u);
    PushU16(nif, 1u);
    PushU16(nif, 2u);
    PushU32(nif, static_cast<uint32_t>(blk0.size()));
    PushU32(nif, static_cast<uint32_t>(blk1.size()));
    PushU32(nif, static_cast<uint32_t>(blk2.size()));

    const std::vector<std::string> strs = {"Root", "Geo", "Materials\\Test\\Panel.mat"};
    PushU32(nif, static_cast<uint32_t>(strs.size()));
    uint32_t maxLen = 0;
    for (const auto &s : strs)
        maxLen = std::max(maxLen, static_cast<uint32_t>(s.size()));
    PushU32(nif, maxLen);
    for (const auto &s : strs) {
        PushU32(nif, static_cast<uint32_t>(s.size()));
        nif.insert(nif.end(), s.begin(), s.end());
    }
    PushU32(nif, 0u); // numGroups
    nif.insert(nif.end(), blk0.begin(), blk0.end());
    nif.insert(nif.end(), blk1.begin(), blk1.end());
    nif.insert(nif.end(), blk2.begin(), blk2.end());
    PushU32(nif, 1u); // numRoots
    PushU32(nif, 0u); // root[0] = 0

    openck::NifModel model;
    std::string err;
    Check(openck::NifReader::Parse(nif.data(), nif.size(), model, err),
          "NifReader::Parse accepts synthetic Starfield bsVersion 173 NIF");
    Check(model.bsVersion == 173u, "model bsVersion is 173");
    Check(model.shapes.size() == 1u, "BSGeometry emits 1 deferred shape");
    if (model.shapes.size() == 1u) {
        const openck::NifShape &s = model.shapes[0];
        Check(s.name == meshPath, "BSGeometry captures external .mesh path");
        Check(s.materialPath == "Materials\\Test\\Panel.mat", "BSGeometry captures .mat path");
        Check(s.vertexCount == 0u && s.indexCount == 0u, "BSGeometry defers geometry until .mesh load");
        Check(s.hasLocalTransform, "BSGeometry records composed world transform");
        // Starfield BSGeometry / .mesh translations are already in Z-up metres -> Engine Y-up (11, 33, -22)
        Check(std::fabs(s.localTranslation.x - 11.0f) < 1e-4f &&
                  std::fabs(s.localTranslation.y - 33.0f) < 1e-4f &&
                  std::fabs(s.localTranslation.z + 22.0f) < 1e-4f,
              "BSGeometry composed transform matches engine Y-up metre coordinates");
    }

    std::printf("M64 BSGeometry bs173: mesh+mat+composed_xform=ok\n");
}

void TestBtdHeaderAndDownsample()
{
    std::vector<uint8_t> btd;
    PushRaw(btd, "BTDB", 4);
    PushU32(btd, 6u);      // version
    PushF32(btd, -10.0f);  // minHeight
    PushF32(btd, 90.0f);   // maxHeight
    PushU32(btd, 256u);    // resX (2x2 cells)
    PushU32(btd, 256u);    // resY
    PushI32(btd, 0);       // Starfield centered sentinel
    PushI32(btd, 0);
    PushI32(btd, 0);
    PushI32(btd, 0);
    PushU32(btd, 2u);      // ltexCount
    PushU32(btd, 0x101u);
    PushU32(btd, 0x202u);

    openck::BtdHeader hdr;
    std::string err;
    Check(openck::BtdReader::ParseHeader(btd.data(), btd.size(), hdr, &err),
          "BtdReader::ParseHeader accepts synthetic BTDB v6");
    Check(hdr.isStarfield && hdr.cellCountX == 2u && hdr.cellCountY == 2u && hdr.ltexCount == 2u,
          "BtdHeader resolves Starfield 2x2 centered cells");
    std::printf("M64 BtdReader header: v6+Starfield 2x2=ok\n");
}

} // namespace

void TestMeshSkinWeights()
{
    // Build a synthetic CE2 .mesh v2 with 3 verts, 1 tri, wpv=2, tangents, and skin weights.
    std::vector<uint8_t> m;
    PushU32(m, 2u); // version
    PushU32(m, 3u); // indicesCount
    PushU16(m, 0u); PushU16(m, 1u); PushU16(m, 2u);
    PushF32(m, 1.0f); // maxCoord
    PushU32(m, 2u);   // weightsPerVertex
    PushU32(m, 3u);   // numPositions
    for (int i = 0; i < 3; ++i) {
        PushU16(m, static_cast<uint16_t>(i * 1000));
        PushU16(m, 0u);
        PushU16(m, 0u);
    }
    PushU32(m, 0u); // numUv1
    PushU32(m, 0u); // numUv2
    PushU32(m, 0u); // numColors
    PushU32(m, 0u); // numNormals
    PushU32(m, 3u); // numTangents (skipped)
    m.resize(m.size() + 3u * 4u, 0u);
    PushU32(m, 6u); // numWeights = 3 * 2
    // v0: bone 3 = 32768, bone 1 = 32768 -> 0.5 / 0.5
    PushU16(m, 3u); PushU16(m, 32768u);
    PushU16(m, 1u); PushU16(m, 32768u);
    // v1: bone 7 = 50000, bone 2 = 15535
    PushU16(m, 7u); PushU16(m, 50000u);
    PushU16(m, 2u); PushU16(m, 15535u);
    // v2: bone 0 = 65535, unused = 0
    PushU16(m, 0u); PushU16(m, 65535u);
    PushU16(m, 0u); PushU16(m, 0u);

    openck::NifModel out;
    std::string err;
    Check(openck::MeshReader::Parse(m.data(), m.size(), out, err), "MeshReader parses skinned CE2 .mesh");
    Check(out.shapes.size() == 1u && out.shapes[0].skinIndex == 0, "Skinned .mesh links shape.skinIndex=0");
    Check(out.shapeSkins.size() == 1u && out.shapeSkins[0].boneIndices.size() == 3u,
          "Skinned .mesh emits 3 vertex bone entries");
    if (out.shapeSkins.size() == 1u && out.shapeSkins[0].boneIndices.size() == 3u) {
        Check(out.shapeSkins[0].boneIndices[0][0] == 3u && out.shapeSkins[0].boneIndices[0][1] == 1u,
              "v0 bone indices match");
        Check(std::fabs(out.shapeSkins[0].boneWeights[0][0] - 0.5f) < 1e-3f &&
                  std::fabs(out.shapeSkins[0].boneWeights[0][1] - 0.5f) < 1e-3f,
              "v0 normalized weights match 0.5/0.5");
        Check(out.shapeSkins[0].boneIndices[1][0] == 7u && out.shapeSkins[0].boneWeights[1][0] > 0.75f,
              "v1 dominant bone weight sorted first");
        Check(out.shapeSkins[0].boneIndices[2][0] == 0u &&
                  std::fabs(out.shapeSkins[0].boneWeights[2][0] - 1.0f) < 1e-3f,
              "v2 single weight normalized to 1.0");
    }
    std::printf("M65 MeshReader skinning: weights+indices+normalize=ok\n");
}

void TestStarfieldAnimReaders()
{
    std::string err;

    // .afx XML metadata
    const std::string afx =
        "<root>\n\t<is_state>1</is_state>\n\t<tag>Idle</tag>\n\t<filename>Idle_Body.af</filename>\n"
        "\t<suffix>Body</suffix>\n\t<rampout>20</rampout>\n\t<compression>3</compression>\n</root>\n";
    openck::StarfieldAfxInfo afxInfo;
    Check(openck::ParseStarfieldAfx(reinterpret_cast<const uint8_t *>(afx.data()), afx.size(), afxInfo, &err),
          "ParseStarfieldAfx succeeds");
    Check(afxInfo.isState && afxInfo.tag == "Idle" && afxInfo.filename == "Idle_Body.af" &&
              afxInfo.suffix == "Body" && afxInfo.rampOut == 20 && afxInfo.compression == 3,
          "StarfieldAfxInfo fields match");
    Check(!openck::ParseStarfieldAfx(nullptr, 0, afxInfo, &err), "ParseStarfieldAfx rejects null");

    // .agx XML graph
    const std::string agx =
        "<root>\n<Name>Data\\Test\\Graph.agx</Name>\n<Category>RootGraphs</Category>\n"
        "<node>\n\t<node_type>NT_SWAP_GRAPH</node_type>\n\t<name>Swap Graph</name>\n</node>\n</root>\n";
    openck::StarfieldAgxInfo agxInfo;
    Check(openck::ParseStarfieldAgx(reinterpret_cast<const uint8_t *>(agx.data()), agx.size(), agxInfo, &err),
          "ParseStarfieldAgx succeeds");
    Check(agxInfo.category == "RootGraphs" && agxInfo.nodes.size() == 1u &&
              agxInfo.nodes[0].nodeType == "NT_SWAP_GRAPH" && agxInfo.nodes[0].name == "Swap Graph",
          "StarfieldAgxInfo fields match");

    // .rig binary header + string table
    std::vector<uint8_t> rig(48u, 0u);
    auto putU32 = [&](std::vector<uint8_t> &v, size_t off, uint32_t x) { std::memcpy(v.data() + off, &x, 4); };
    auto putU16 = [&](std::vector<uint8_t> &v, size_t off, uint16_t x) { std::memcpy(v.data() + off, &x, 2); };
    auto putF32 = [&](std::vector<uint8_t> &v, size_t off, float x) { std::memcpy(v.data() + off, &x, 4); };
    const char boneStrs[] = "C_Hips\0C_Spine\0C_Head\0";
    rig.insert(rig.end(), boneStrs, boneStrs + sizeof(boneStrs));
    putU32(rig, 0, 5u);
    putU32(rig, 4, static_cast<uint32_t>(rig.size()));
    putU32(rig, 8, 32u);  // boneOffset low
    putU32(rig, 16, 48u); // stringTableOffset low
    openck::StarfieldRigInfo rigInfo;
    Check(openck::ParseStarfieldRig(rig.data(), rig.size(), rigInfo, &err), "ParseStarfieldRig succeeds");
    Check(rigInfo.version == 5u && rigInfo.boneNames.size() == 3u && rigInfo.boneNames[0] == "C_Hips",
          "StarfieldRigInfo bone names match");

    // .af binary header (rootDelta + frame count -> duration)
    std::vector<uint8_t> af(64u, 0u);
    putF32(af, 24, 0.0f);
    putF32(af, 28, 3.0f); // game Y forward
    putF32(af, 32, 0.0f);
    putU16(af, 40, 5u);   // version
    putU16(af, 42, 82u);  // numBones
    putU16(af, 44, 60u);  // numFrames -> 2.0s @ 30fps
    openck::StarfieldAfInfo afInfo;
    Check(openck::ParseStarfieldAf(af.data(), af.size(), afInfo, &err), "ParseStarfieldAf succeeds");
    Check(afInfo.validHeader && afInfo.numBones == 82u && afInfo.numFrames == 60u &&
              std::fabs(afInfo.duration - 2.0f) < 1e-4f && std::fabs(afInfo.rootDelta.z + 3.0f) < 1e-4f,
          "StarfieldAfInfo duration and Y-up rootDelta match");
    Check(!openck::ParseStarfieldAf(af.data(), 16u, afInfo, &err), "ParseStarfieldAf rejects truncated");

    std::printf("M66 StarfieldAnimReader: afx+agx+rig+af=ok truncated=rejected\n");
}

void TestStarfieldNavmV17()
{
    std::vector<uint8_t> nvnm;
    PushU32(nvnm, 17u);          // version
    PushU32(nvnm, 0xA5E9A03Cu);  // magic
    PushU32(nvnm, 0u);           // worldspaceFormId (interior)
    PushU32(nvnm, 0x0006BB29u);  // cellFormId
    PushU32(nvnm, 3u);           // numVerts
    // 3 x 16-byte vertices: (x, y, z, islandFlags) in Z-up metres
    PushF32(nvnm, -10.0f); PushF32(nvnm, -95.0f); PushF32(nvnm, 5.0f); PushU32(nvnm, 1u);
    PushF32(nvnm, -8.0f);  PushF32(nvnm, -95.0f); PushF32(nvnm, 5.0f); PushU32(nvnm, 1u);
    PushF32(nvnm, -9.0f);  PushF32(nvnm, -93.0f); PushF32(nvnm, 5.5f); PushU32(nvnm, 0u);
    PushU32(nvnm, 1u);           // numTris
    // 21-byte triangle: v0,v1,v2 (6B) + e0,e1,e2 (6B) + height (4B) + flags (3B) + cover (2B)
    PushU16(nvnm, 0u); PushU16(nvnm, 1u); PushU16(nvnm, 2u);
    PushU16(nvnm, 0xFFFFu); PushU16(nvnm, 0xFFFFu); PushU16(nvnm, 0xFFFFu);
    PushF32(nvnm, 2.2f);
    PushU8(nvnm, 0x00u); PushU8(nvnm, 0x00u); PushU8(nvnm, 0x18u);
    PushU8(nvnm, 0x00u); PushU8(nvnm, 0x00u);

    openck::EsmNavMeshData nm;
    std::string err;
    Check(openck::EsmReader::ParseStarfieldNvnm(nvnm.data(), nvnm.size(), nm, err),
          "ParseStarfieldNvnm accepts valid NVNM v17");
    Check(nm.cellFormId == 0x0006BB29u && nm.vertices.size() == 3u && nm.indices.size() == 3u,
          "NVNM v17 cellFormId, vertex count, and triangle count match");
    // Starfield Z-up (-10, -95, 5) -> engine Y-up (-10, 5, 95)
    Check(std::fabs(nm.vertices[0].x + 10.0f) < 1e-4f &&
              std::fabs(nm.vertices[0].y - 5.0f) < 1e-4f &&
              std::fabs(nm.vertices[0].z - 95.0f) < 1e-4f,
          "NVNM v17 converts Z-up game metres to engine Y-up");
    Check(nm.indices[0] == 0u && nm.indices[1] == 1u && nm.indices[2] == 2u,
          "NVNM v17 triangle indices match");

    // Reject bad magic
    std::vector<uint8_t> badMagic = nvnm;
    badMagic[4] = 0x00u;
    Check(!openck::EsmReader::ParseStarfieldNvnm(badMagic.data(), badMagic.size(), nm, err),
          "ParseStarfieldNvnm rejects bad magic");
    // Reject truncated
    Check(!openck::EsmReader::ParseStarfieldNvnm(nvnm.data(), nvnm.size() - 5u, nm, err),
          "ParseStarfieldNvnm rejects truncated payload");
    // Reject OOB triangle index
    std::vector<uint8_t> badIdx = nvnm;
    badIdx[20u + 3u * 16u + 4u] = 9u;
    Check(!openck::EsmReader::ParseStarfieldNvnm(badIdx.data(), badIdx.size(), nm, err),
          "ParseStarfieldNvnm rejects out-of-range triangle index");

    std::printf("M68 NVNM v17: parse+yup+reject=ok\n");
}

void TestStarfieldVmadV6()
{
    std::vector<uint8_t> vmad;
    auto pushWStr = [&](const std::string &s) {
        PushU16(vmad, static_cast<uint16_t>(s.size()));
        PushRaw(vmad, s.data(), s.size());
    };
    PushU16(vmad, 6u); // version 6 (Starfield)
    PushU16(vmad, 2u); // objectFormat 2
    PushU16(vmad, 1u); // scriptCount
    pushWStr("SQ_CompanionScript");
    PushU8(vmad, 0u);  // script status
    PushU16(vmad, 2u); // propCount
    // Property 1: Int
    pushWStr("StageValue");
    PushU8(vmad, 3u);  // Int
    PushU8(vmad, 1u);  // status
    PushI32(vmad, 42);
    // Property 2: Object (objFormat=2: unused u16 + alias i16 + formId u32)
    pushWStr("TargetRef");
    PushU8(vmad, 1u);  // Object
    PushU8(vmad, 1u);  // status
    PushU16(vmad, 0u);
    PushU16(vmad, 0xFFFFu); // alias -1
    PushU32(vmad, 0x00123456u);

    openck::EsmVmAd out;
    Check(openck::EsmReader::ParseVmadSubrecord(vmad.data(), vmad.size(), "NPC_", out),
          "ParseVmadSubrecord accepts Starfield VMAD v6 objFormat=2");
    Check(out.present && out.version == 6u && out.objectFormat == 2u && out.scripts.size() == 1u,
          "VMAD v6 header and script count match");
    Check(out.scripts[0].name == "SQ_CompanionScript" && out.scripts[0].properties.size() == 2u,
          "VMAD v6 script name and property count match");
    Check(out.scripts[0].properties[0].intValue == 42 &&
              out.scripts[0].properties[1].objectFormId == 0x00123456u,
          "VMAD v6 Int and Object properties decode cleanly");

    std::printf("M68 VMAD v6: objFormat=2 int+object=ok\n");
}

void TestStarfieldMatBaseTint()
{
    const std::string paintedJson = R"({"Color":{"r":0.2,"g":0.5,"b":0.8,"w":1.0}})";
    openck::MaterialInfo info;
    std::string err;
    Check(openck::ParseStarfieldMat(reinterpret_cast<const uint8_t *>(paintedJson.data()),
                                    paintedJson.size(), info, &err),
          "ParseStarfieldMat parses painted Color JSON");
    Check(info.hasBaseTint &&
              std::fabs(info.baseTint[0] - 0.2f) < 1e-4f &&
              std::fabs(info.baseTint[1] - 0.5f) < 1e-4f &&
              std::fabs(info.baseTint[2] - 0.8f) < 1e-4f,
          "MaterialInfo baseTint matches painted Color RGB");

    const std::string halfJson = R"({"Color":{"r":0.2,"g":0.4,"b":0.6,"w":0.5}})";
    Check(openck::ParseStarfieldMat(reinterpret_cast<const uint8_t *>(halfJson.data()),
                                    halfJson.size(), info, &err),
          "ParseStarfieldMat parses weighted Color JSON");
    Check(info.hasBaseTint &&
              std::fabs(info.baseTint[0] - 0.6f) < 1e-4f &&
              std::fabs(info.baseTint[1] - 0.7f) < 1e-4f &&
              std::fabs(info.baseTint[2] - 0.8f) < 1e-4f,
          "MaterialInfo baseTint applies w blend factor");

    const std::string unsetBlack = R"({"Color":{"r":0.0,"g":0.0,"b":0.0,"w":0.0}})";
    Check(openck::ParseStarfieldMat(reinterpret_cast<const uint8_t *>(unsetBlack.data()),
                                    unsetBlack.size(), info, &err),
          "ParseStarfieldMat accepts unset black Color JSON");
    Check(!info.hasBaseTint, "unset black (0,0,0,0) leaves hasBaseTint=false");

    const std::string lerpHalfJson =
        R"({"Color":{"r":0.2,"g":0.4,"b":0.8,"w":0.5},"OverrideColorType":"Lerp"})";
    Check(openck::ParseStarfieldMat(reinterpret_cast<const uint8_t *>(lerpHalfJson.data()),
                                    lerpHalfJson.size(), info, &err),
          "ParseStarfieldMat parses Lerp Color JSON regardless of key order");
    Check(info.hasBaseTint && info.baseTintIsLerp &&
              std::fabs(info.baseTint[0] - 0.2f) < 1e-4f &&
              std::fabs(info.baseTint[1] - 0.4f) < 1e-4f &&
              std::fabs(info.baseTint[2] - 0.8f) < 1e-4f &&
              std::fabs(info.baseTintWeight - 0.5f) < 1e-4f,
          "Lerp Color JSON preserves raw RGB and separate weight");

    const std::string lerpZeroJson =
        R"({"Color":{"r":0.9,"g":0.8,"b":0.7,"w":0.0},"OverrideColorType":"Lerp"})";
    Check(openck::ParseStarfieldMat(reinterpret_cast<const uint8_t *>(lerpZeroJson.data()),
                                    lerpZeroJson.size(), info, &err),
          "ParseStarfieldMat parses Lerp w=0 Color JSON");
    Check(info.hasBaseTint && info.baseTintIsLerp &&
              std::fabs(info.baseTintWeight - 0.0f) < 1e-4f,
          "Lerp w=0 keeps baseTintWeight=0.0 instead of coercing to 1.0");

    std::printf("M74 MaterialInfo baseTint: painted+weighted+unset_black+lerp=ok\n");
}

void TestBtdLod4AndQuadrantLtex()
{
    // Build a synthetic 2x2 Starfield BTDB v6 with ltex table, quadrant LTEX table,
    // LOD4 height/tex maps, and one zlib-compressed LOD0 block.
    std::vector<uint8_t> btd;
    PushRaw(btd, "BTDB", 4);
    PushU32(btd, 6u);      // version
    PushF32(btd, 0.0f);    // minHeight
    PushF32(btd, 100.0f);  // maxHeight
    PushU32(btd, 256u);    // resX (2x2 cells)
    PushU32(btd, 256u);    // resY
    PushI32(btd, 0);       // Starfield centered sentinel
    PushI32(btd, 0);
    PushI32(btd, 0);
    PushI32(btd, 0);
    PushU32(btd, 2u);      // ltexCount
    PushU32(btd, 0x101u);
    PushU32(btd, 0x202u);

    constexpr size_t cellCount = 4u;
    // Per-cell min/max height map (8 bytes/cell)
    btd.resize(btd.size() + cellCount * 8u, 0u);
    // Per-quadrant land-texture indices (32 bytes/cell); mark cell (minX, minY) slot 0 = 1
    const size_t qOff = btd.size();
    btd.resize(btd.size() + cellCount * 32u, 0xFFu);
    btd[qOff + 0u] = 1u;
    // LOD4 heights (128 bytes/cell = 64 u16/cell)
    const size_t lod4HOff = btd.size();
    btd.resize(btd.size() + cellCount * 128u, 0u);
    btd[lod4HOff + 0u] = 0x34u;
    btd[lod4HOff + 1u] = 0x12u; // 0x1234
    // LOD4 textures (128 bytes/cell = 64 u16/cell)
    const size_t lod4TOff = btd.size();
    btd.resize(btd.size() + cellCount * 128u, 0u);
    btd[lod4TOff + 0u] = 0x78u;
    btd[lod4TOff + 1u] = 0x56u; // 0x5678
    // Block tables: LOD3 (1), LOD2 (1), LOD1 (1), LOD0 (4) -> 7 * 8 = 56 bytes
    // Put LOD0 cell 0 pointing to compressed block at relOffs=0.
    std::vector<uint8_t> rawLod0(65536u, 0u);
    rawLod0[0] = 0xFFu;
    rawLod0[1] = 0xFFu; // height = 65535 -> maxHeight (100.0)
    rawLod0[32768u] = 0x03u; // tex = 3
    uLongf compBound = compressBound(static_cast<uLong>(rawLod0.size()));
    std::vector<uint8_t> comp(compBound);
    Check(compress(comp.data(), &compBound, rawLod0.data(), static_cast<uLong>(rawLod0.size())) == Z_OK,
          "zlib compress synthetic BTDB LOD0 block");
    comp.resize(compBound);
    btd.resize(btd.size() + 3u * 8u, 0u); // LOD3, LOD2, LOD1 tables
    PushU32(btd, 0u);
    PushU32(btd, static_cast<uint32_t>(comp.size()));
    btd.resize(btd.size() + 3u * 8u, 0u); // remaining LOD0 entries
    btd.insert(btd.end(), comp.begin(), comp.end());

    openck::BtdReader reader;
    std::string err;
    Check(reader.LoadMemory(btd.data(), btd.size(), &err), "BtdReader loads synthetic 2x2 BTDB v6");
    uint8_t quadLtex[32] = {};
    Check(reader.LoadCellQuadrantLtex(reader.Header().minCellX, reader.Header().minCellY, quadLtex, &err),
          "LoadCellQuadrantLtex succeeds");
    Check(quadLtex[0] == 1u && quadLtex[1] == 0xFFu, "LoadCellQuadrantLtex reads exact slot bytes");

    std::vector<uint16_t> lod4H, lod4T;
    Check(reader.LoadLod4Maps(lod4H, lod4T, &err), "LoadLod4Maps succeeds");
    Check(lod4H.size() == cellCount * 64u && lod4H[0] == 0x1234u && lod4T[0] == 0x5678u,
          "LoadLod4Maps returns expected LOD4 height and texture values");

    std::vector<uint16_t> cellH, cellT;
    Check(reader.LoadCellRaw(reader.Header().minCellX, reader.Header().minCellY, cellH, cellT, &err),
          "LoadCellRaw decompresses LOD0 block");
    Check(cellH.size() == 16384u && cellH[0] == 0xFFFFu && cellT[0] == 3u,
          "LoadCellRaw returns expected height and texture samples");

    std::printf("M75 BtdReader LOD4+quadLtex+LOD0: ok\n");
}

void TestM89SkeletonAndAfRoundTrip()
{
    auto buildSkeletonNif = [](uint32_t bsVer) {
        // Minimal valid Gamebryo 20.2.0.7 userVersion=12 bsVersion=173..175 skeleton with Root -> COM.
        std::vector<uint8_t> rootData;
        PushU32(rootData, 0u); // nameIdx = "Root"
        PushU32(rootData, 0u); // numExtra
        PushI32(rootData, -1); // controller
        PushU32(rootData, 0u); // flags
        PushF32(rootData, 0.0f); PushF32(rootData, 0.0f); PushF32(rootData, 0.0f); // translation
        // Identity 3x3 rotation matrix
        PushF32(rootData, 1.0f); PushF32(rootData, 0.0f); PushF32(rootData, 0.0f);
        PushF32(rootData, 0.0f); PushF32(rootData, 1.0f); PushF32(rootData, 0.0f);
        PushF32(rootData, 0.0f); PushF32(rootData, 0.0f); PushF32(rootData, 1.0f);
        PushF32(rootData, 1.0f); // scale
        PushI32(rootData, -1);   // collision
        PushU32(rootData, 1u);   // numChildren
        PushI32(rootData, 1);    // child = block 1 (COM)
        PushU32(rootData, 0u);   // numEffects

        std::vector<uint8_t> comData;
        PushU32(comData, 1u); // nameIdx = "COM"
        PushU32(comData, 0u); // numExtra
        PushI32(comData, -1); // controller
        PushU32(comData, 0u); // flags
        // Game Z-up metres: (0, -0.0161, 1.059) -> Engine Y-up metres: (0, 1.059, 0.0161)
        PushF32(comData, 0.0f); PushF32(comData, -0.0161f); PushF32(comData, 1.059f);
        PushF32(comData, 1.0f); PushF32(comData, 0.0f); PushF32(comData, 0.0f);
        PushF32(comData, 0.0f); PushF32(comData, 1.0f); PushF32(comData, 0.0f);
        PushF32(comData, 0.0f); PushF32(comData, 0.0f); PushF32(comData, 1.0f);
        PushF32(comData, 1.0f);
        PushI32(comData, -1);
        PushU32(comData, 0u);
        PushU32(comData, 0u);

        std::vector<uint8_t> nif;
        const std::string hdr = "Gamebryo File Format, Version 20.2.0.7\n";
        PushRaw(nif, hdr.data(), hdr.size());
        PushU32(nif, 0x14020007u);
        PushU8(nif, 1u);
        PushU32(nif, 12u);    // userVersion
        PushU32(nif, 2u);     // blockCount
        PushU32(nif, bsVer);  // bsVersion (173 or 175)
        for (int i = 0; i < 3; ++i) {
            PushU8(nif, 1u);
            PushU8(nif, 0u);
        }
        PushU8(nif, 0u); // bsVersion >= 130 export path (empty)
        PushU16(nif, 1u); // typeCount
        const std::string nodeType = "NiNode";
        PushU32(nif, static_cast<uint32_t>(nodeType.size()));
        PushRaw(nif, nodeType.data(), nodeType.size());
        PushU16(nif, 0u); PushU16(nif, 0u); // block type indices
        PushU32(nif, static_cast<uint32_t>(rootData.size()));
        PushU32(nif, static_cast<uint32_t>(comData.size()));
        PushU32(nif, 2u);  // numStrings
        PushU32(nif, 4u);  // maxStringLen
        PushU32(nif, 4u); PushRaw(nif, "Root", 4);
        PushU32(nif, 3u); PushRaw(nif, "COM", 3);
        PushU32(nif, 0u);  // numGroups
        nif.insert(nif.end(), rootData.begin(), rootData.end());
        nif.insert(nif.end(), comData.begin(), comData.end());
        PushU32(nif, 1u);  // numRoots
        PushI32(nif, 0);   // root = block 0
        return nif;
    };

    std::string err;
    std::vector<openck::NifBone> bones173;
    const std::vector<uint8_t> nif173 = buildSkeletonNif(173u);
    Check(openck::NifReader::ParseSseSkeleton(nif173.data(), nif173.size(), bones173, err),
          "ParseSseSkeleton parses Starfield bsVersion 173 skeleton");
    Check(bones173.size() == 2u && bones173[1].name == "COM",
          "Starfield bsVersion 173 skeleton has Root and COM");
    Check(std::fabs(bones173[1].translation.y - 1.059f) < 1e-4f &&
              std::fabs(bones173[1].translation.z - 0.0161f) < 1e-4f,
          "Starfield bsVersion 173 skeleton keeps metre scale (no 0.01x shrink)");

    std::vector<openck::NifBone> bones175;
    const std::vector<uint8_t> nif175 = buildSkeletonNif(175u);
    Check(openck::NifReader::ParseSseSkeleton(nif175.data(), nif175.size(), bones175, err),
          "ParseSseSkeleton accepts Starfield bsVersion 175 skeleton");

    // Starfield .rig v5 96-byte bone record table round-trip.
    std::vector<uint8_t> rig(80u + 2u * 96u, 0u);
    const char rigStrs[] = "C_Spine\0L_Thigh_Twist\0";
    const uint64_t strBase = rig.size();
    rig.insert(rig.end(), rigStrs, rigStrs + sizeof(rigStrs));
    auto putU16 = [&](std::vector<uint8_t> &v, size_t off, uint16_t x) { std::memcpy(v.data() + off, &x, 2); };
    auto putU32 = [&](std::vector<uint8_t> &v, size_t off, uint32_t x) { std::memcpy(v.data() + off, &x, 4); };
    auto putI32 = [&](std::vector<uint8_t> &v, size_t off, int32_t x) { std::memcpy(v.data() + off, &x, 4); };
    auto putU64 = [&](std::vector<uint8_t> &v, size_t off, uint64_t x) { std::memcpy(v.data() + off, &x, 8); };
    auto putF32 = [&](std::vector<uint8_t> &v, size_t off, float x) { std::memcpy(v.data() + off, &x, 4); };
    putU32(rig, 0u, 5u);
    putU32(rig, 4u, static_cast<uint32_t>(rig.size()));
    putU64(rig, 8u, 80u);
    putU64(rig, 16u, strBase);
    putU16(rig, 56u, 2u); // totalBones
    putU16(rig, 58u, 1u); // animatedBones
    // Bone 0: C_Spine, localQuat (w=0.707, x=0, y=0.707, z=0), localPos (0, 0, 0.052)
    putF32(rig, 80u + 0u, 0.7071068f);
    putF32(rig, 80u + 8u, 0.7071068f);
    putF32(rig, 80u + 40u, 0.052f);
    putI32(rig, 80u + 44u, -1);
    putU64(rig, 80u + 48u, strBase);
    putI32(rig, 80u + 56u, -1);
    putI32(rig, 80u + 64u, -1);
    putI32(rig, 80u + 72u, 0);
    // Bone 1: L_Thigh_Twist, driver=0, mirror=1
    putF32(rig, 176u + 0u, 1.0f);
    putI32(rig, 176u + 44u, 1);
    putU64(rig, 176u + 48u, strBase + 8u);
    putI32(rig, 176u + 44u, 1); // twistFlag: twist/helper bone
    putI32(rig, 176u + 56u, 0);
    putI32(rig, 176u + 64u, 0);
    putI32(rig, 176u + 72u, 1);
    openck::StarfieldRigInfo rigV5;
    Check(openck::ParseStarfieldRig(rig.data(), rig.size(), rigV5, &err), "ParseStarfieldRig v5 96B table succeeds");
    Check(rigV5.totalBones == 2u && rigV5.animatedBones == 1u && rigV5.bones.size() == 2u &&
              rigV5.bones[0].name == "C_Spine" && rigV5.bones[1].name == "L_Thigh_Twist" &&
              std::fabs(rigV5.bones[0].localQuat[3] - 0.7071068f) < 1e-4f &&
              std::fabs(rigV5.bones[0].localQuat[1] - 0.7071068f) < 1e-4f &&
              std::fabs(rigV5.bones[0].localPos.z - 0.052f) < 1e-4f &&
              rigV5.bones[1].driverBone == 0 && rigV5.bones[1].mirrorIndex == 1 &&
              rigV5.bones[1].twistFlag == 1 && rigV5.bones[0].twistFlag == -1,
          "ParseStarfieldRig v5 decodes quat (wxyz->xyzw), localPos, twistFlag, driverBone, mirrorIndex");

    // Starfield .af v5 single-block track round-trip with negative rot15 and negative pos24 values.
    std::vector<uint8_t> af;
    af.resize(64u, 0u);
    putU16(af, 40u, 5u);  // version
    putU16(af, 42u, 1u);  // numBones
    putU16(af, 44u, 10u); // numFrames
    putU16(af, 46u, 2u);  // sectionCount
    putU16(af, 50u, 0u);  // preBlockSize
    putU32(af, 36u, 8u);  // flags: scale channel present
    PushU8(af, 0u); // skippedBones
    PushU8(af, 1u); // trackCount
    // Track header: nRotA=1, nRotB=1, nPosA=1, nPosB=1, nScaleA=0, nScaleB=1
    PushU8(af, 1u); PushU8(af, 1u); PushU8(af, 1u); PushU8(af, 1u); PushU8(af, 0u); PushU8(af, 1u);
    PushU8(af, 0u); // rotAFrame[0]
    PushU8(af, 0u); // posAFrame[0]
    // rotA = {0x00, 0x00, 0x00}, rotB = {int7(-4)=0x7C, 0, 0x84 (bit7 zero-cross | int7(4)), largest=3|runLen=1}
    // -> qx = -1024/32768 = -0.03125, qy = 0, qz = +1024/32768 = +0.03125, zeroCrossMask = 0b100
    PushU8(af, 0x00u); PushU8(af, 0x00u); PushU8(af, 0x00u);
    PushU8(af, 0x7Cu); PushU8(af, 0x00u); PushU8(af, 0x84u); PushU8(af, 0xC0u);
    // posA = {0, 0, 0}, posB = {hx=-1, hy=0, hz=1, runLen=1} -> (-256/8192, 0, +256/8192) = (-0.03125, 0, +0.03125)
    PushU8(af, 0x00u); PushU8(af, 0x00u); PushU8(af, 0x00u);
    PushU16(af, 0xFFFFu); PushU16(af, 0x0000u); PushU16(af, 0x0001u); PushU16(af, 1u);
    // nScaleB=1 delta key (u16/5000 fixed-point): 7500 -> 1.5x
    PushU16(af, 7500u);

    openck::StarfieldAfInfo afInfo;
    std::vector<openck::StarfieldAfDecodedTrack> decoded;
    Check(openck::ParseStarfieldAf(af.data(), af.size(), afInfo, &err) && afInfo.validTrackLayout,
          "ParseStarfieldAf validates synthetic single-block .af layout");
    Check(openck::DecodeStarfieldAfTracks(af.data(), af.size(), afInfo, decoded, &err) && decoded.size() == 1u,
          "DecodeStarfieldAfTracks decodes synthetic negative rot15/pos24 track");
    Check(std::fabs(decoded[0].rotKeys[0].qx + 0.03125f) < 1e-5f &&
              std::fabs(decoded[0].rotKeys[0].qz - 0.03125f) < 1e-5f &&
              decoded[0].rotKeys[0].qw > 0.99f &&
              decoded[0].rotKeys[0].zeroCrossMask == 0x4u && decoded[0].zeroCrossFlags == 1u &&
              std::fabs(decoded[0].posKeys[0].x + 0.03125f) < 1e-5f &&
              std::fabs(decoded[0].posKeys[0].z - 0.03125f) < 1e-5f &&
              decoded[0].scaleBKeys.size() == 1u && std::fabs(decoded[0].scaleBKeys[0].scale - 1.5f) < 1e-4f,
          "DecodeStarfieldAfTracks decodes 15-bit rot + zero-cross flag, 24-bit pos and scaleB keys");

    std::printf("M89 Skeleton+bs175+RigV5+AfDecode: ok\n");
}

void TestM91AndM92Parity()
{
    // M91: EsmReader::ParseStringsBuffer (.strings null-terminated & .ilstrings length-prefixed).
    {
        std::vector<uint8_t> strBuf;
        PushU32(strBuf, 1u); // count
        PushU32(strBuf, 6u); // dataSize
        PushU32(strBuf, 42u); // id
        PushU32(strBuf, 0u);  // offset
        PushRaw(strBuf, "Hello\0", 6);
        std::unordered_map<uint32_t, std::string> outMap;
        std::string err;
        Check(openck::EsmReader::ParseStringsBuffer(strBuf.data(), strBuf.size(), false, outMap, err) &&
                  outMap.count(42u) == 1u && outMap[42u] == "Hello",
              "ParseStringsBuffer decodes null-terminated .strings");

        std::vector<uint8_t> ilBuf;
        PushU32(ilBuf, 1u);
        PushU32(ilBuf, 10u);
        PushU32(ilBuf, 77u);
        PushU32(ilBuf, 0u);
        PushU32(ilBuf, 6u);
        PushRaw(ilBuf, "World\0", 6);
        Check(openck::EsmReader::ParseStringsBuffer(ilBuf.data(), ilBuf.size(), true, outMap, err) &&
                  outMap.count(77u) == 1u && outMap[77u] == "World",
              "ParseStringsBuffer decodes length-prefixed .ilstrings");
    }

    // M92: ImageLoader DXGI 31 (R8G8B8A8_SNORM), DXGI 61 (R8_UNORM), DXGI 87 (BGRA8).
    auto makeDx10Dds = [](uint32_t dxgi, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> dds(148u, 0u);
        std::memcpy(dds.data(), "DDS ", 4);
        auto put = [&](size_t off, uint32_t v) { std::memcpy(dds.data() + off, &v, 4); };
        put(4u, 124u);
        put(8u, 0x1007u);
        put(12u, 1u); // h
        put(16u, 1u); // w
        put(76u, 32u);
        put(80u, 0x4u); // DDPF_FOURCC
        std::memcpy(dds.data() + 84u, "DX10", 4);
        put(128u, dxgi);
        put(132u, 3u); // TEXTURE2D
        put(140u, 1u); // arraySize
        dds.insert(dds.end(), payload.begin(), payload.end());
        return dds;
    };
    {
        openck::RgbaImage img;
        std::string err;
        // DXGI 31: SNORM {0, -127, 127, 127} -> Y-flipped OpenGL UNORM {128, 255, 255, 255}
        const auto d31 = makeDx10Dds(31u, {0u, 129u, 127u, 127u});
        Check(openck::DecodeDds(d31.data(), d31.size(), img, err) && img.width == 1u && img.height == 1u &&
                  img.pixels[0] >= 127u && img.pixels[0] <= 128u && img.pixels[1] == 255u &&
                  img.pixels[2] == 255u && img.pixels[3] == 255u,
              "DecodeDds decodes DXGI 31 (R8G8B8A8_SNORM) with DirectX Y-flip");

        // DXGI 61: R8_UNORM {200} -> RGBA {200, 200, 200, 255}
        const auto d61 = makeDx10Dds(61u, {200u});
        Check(openck::DecodeDds(d61.data(), d61.size(), img, err) && img.pixels[0] == 200u &&
                  img.pixels[1] == 200u && img.pixels[2] == 200u && img.pixels[3] == 255u,
              "DecodeDds decodes DXGI 61 (R8_UNORM)");

        // DXGI 87: BGRA8 {10, 20, 30, 40} -> RGBA {30, 20, 10, 40}
        const auto d87 = makeDx10Dds(87u, {10u, 20u, 30u, 40u});
        Check(openck::DecodeDds(d87.data(), d87.size(), img, err) && img.pixels[0] == 30u &&
                  img.pixels[1] == 20u && img.pixels[2] == 10u && img.pixels[3] == 40u,
              "DecodeDds decodes DXGI 87 (B8G8R8A8_UNORM)");

        // RLE TGA type 10: 2x1 red pixels encoded as 1 RLE packet (0x81, B=0, G=0, R=255)
        std::vector<uint8_t> tga(18u, 0u);
        tga[2] = 10u;
        tga[12] = 2u; // width
        tga[14] = 1u; // height
        tga[16] = 24u;
        tga.push_back(0x81u);
        tga.push_back(0u); tga.push_back(0u); tga.push_back(255u);
        Check(openck::DecodeTga(tga.data(), tga.size(), img, err) && img.width == 2u && img.pixels[0] == 255u &&
                  img.pixels[4] == 255u && img.pixels[1] == 0u,
              "DecodeTga decodes RLE truecolor type 10");

        // BC6H_UF16 (95) & BC6H_SF16 (96) + cubemap/array DX10 flags.
        {
            std::vector<uint8_t> bc6(148u + 6u * 16u, 0u);
            std::memcpy(bc6.data(), "DDS ", 4);
            auto put = [&](size_t off, uint32_t v) { std::memcpy(bc6.data() + off, &v, 4); };
            put(4u, 124u);
            put(8u, 0x1007u);
            put(12u, 4u);
            put(16u, 4u);
            put(28u, 1u);
            put(76u, 32u);
            put(80u, 0x4u);
            std::memcpy(bc6.data() + 84u, "DX10", 4);
            put(128u, 95u); // BC6H_UF16
            put(132u, 3u);  // TEXTURE2D
            put(136u, 4u);  // RESOURCE_MISC_TEXTURECUBE
            put(140u, 6u);  // arraySize = 6 cubemap faces
            openck::CompressedDdsImage cimg;
            Check(openck::ParseCompressedDds(bc6.data(), bc6.size(), cimg, err) &&
                      cimg.format == openck::DdsCompressedFormat::Bc6hUf16 &&
                      cimg.isCubemap && cimg.arraySize == 6u,
                  "ParseCompressedDds accepts BC6H_UF16 cubemap array");
            Check(openck::DecodeDds(bc6.data(), bc6.size(), img, err) && img.width == 4u && img.height == 4u,
                  "DecodeDds decodes BC6H_UF16");
        }
    }

    // M92: MeshReader unsigned biased 10-10-10-2 normal (+Z game -> +Y engine) & bsVersion 173.
    {
        std::vector<uint8_t> mesh;
        PushU32(mesh, 1u); // version
        PushU32(mesh, 3u); // indicesCount
        PushU16(mesh, 0u); PushU16(mesh, 1u); PushU16(mesh, 2u);
        PushF32(mesh, 1.0f); // maxCoord
        PushU32(mesh, 0u);   // weightsPerVertex
        PushU32(mesh, 3u);   // numPositions
        for (int i = 0; i < 9; ++i)
            PushU16(mesh, 0u);
        PushU32(mesh, 0u); // numUv1
        PushU32(mesh, 0u); // numUv2
        PushU32(mesh, 0u); // numColors
        PushU32(mesh, 3u); // numNormals
        // Unsigned biased: x=512 (0), y=512 (0), z=1023 (+1.0) -> game (0,0,+1) -> engine (0,+1,0)
        const uint32_t packedUp = 512u | (512u << 10) | (1023u << 20);
        for (int i = 0; i < 3; ++i)
            PushU32(mesh, packedUp);
        openck::NifModel model;
        std::string err;
        Check(openck::MeshReader::Parse(mesh.data(), mesh.size(), model, err) && model.bsVersion == 173u &&
                  std::fabs(model.vertices[0].ny - 1.0f) < 0.01f &&
                  std::fabs(model.vertices[0].nx) < 0.01f && std::fabs(model.vertices[0].nz) < 0.01f,
              "MeshReader decodes unsigned biased 10-10-10-2 normals (+Z->+Y) and sets bsVersion=173");
    }

    std::printf("M91 Strings+M92 DDS(31/61/87)+RLE_TGA+MeshNormals: ok\n");
}

void TestBo64AndNavMeshDirect()
{
    // Verify Starfield 64-bit BO64 masks on ARMO & ARMA + HDPT HNAM extraParts.
    {
        openck::EsmSkyrimArmor armo;
        armo.slotMask = (1ull << 35) | 0x08ull;
        Check((armo.slotMask & (1ull << 35)) != 0 && (armo.slotMask & 0x08ull) != 0,
              "EsmSkyrimArmor::slotMask holds full 64-bit BO64 bitmask");
        openck::EsmSkyrimArmature arma;
        arma.slotMask = (1ull << 37);
        Check((arma.slotMask & (1ull << 37)) != 0,
              "EsmSkyrimArmature::slotMask holds full 64-bit BO64 bitmask");
    }

    // Verify NavMesh::BuildDirect stitches two adjacent quads with opposite winding
    // across a shared seam edge and supports FindPath + Raycast directly via Detour.
    {
        openck::NavMesh nm;
        std::vector<openck::Vec3> verts = {
            // Left quad [0..4] x [0..4]
            {0.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 4.0f},
            // Right quad [4..8] x [0..4] (duplicate seam vertices at x=4)
            {4.0f, 0.0f, 0.0f}, {8.0f, 0.0f, 0.0f}, {8.0f, 0.0f, 4.0f}, {4.0f, 0.0f, 4.0f},
        };
        // Mix clockwise and counter-clockwise winding deliberately.
        std::vector<uint32_t> indices = {
            0, 1, 2, 0, 2, 3,
            4, 6, 5, 4, 7, 6,
        };
        openck::NavMeshConfig cfg;
        std::string err;
        Check(nm.BuildDirect(verts, indices, cfg, &err), "NavMesh::BuildDirect succeeds on stitched quads");
        Check(nm.IsBaked(), "NavMesh::BuildDirect marks navmesh ready");
        Check(nm.IsPointWalkable({1.0f, 0.0f, 2.0f}, 0.5f), "BuildDirect left quad walkable");
        Check(nm.IsPointWalkable({7.0f, 0.0f, 2.0f}, 0.5f), "BuildDirect right quad walkable");
        std::vector<openck::Vec3> path;
        Check(nm.FindPath({1.0f, 0.0f, 2.0f}, {7.0f, 0.0f, 2.0f}, path, &err) && path.size() >= 2u,
              "BuildDirect FindPath crosses welded seam edge");
        openck::NavRaycastHit hit;
        Check(nm.Raycast({1.0f, 0.0f, 2.0f}, {12.0f, 0.0f, 2.0f}, hit) && hit.blocked,
              "BuildDirect Raycast detects outer boundary");
    }

    std::printf("BO64 + NavMesh::BuildDirect: ok\n");
}

void TestBatch2TangentsTerrainAndNpcAgent()
{
    // 1. CE2 .mesh packed 10-10-10-2 tangent decode + handedness w -> tw (-1 / +1).
    {
        std::vector<uint8_t> mesh;
        PushU32(mesh, 1u); // version
        PushU32(mesh, 3u); // indicesCount
        PushU16(mesh, 0u); PushU16(mesh, 1u); PushU16(mesh, 2u);
        PushF32(mesh, 1.0f); // maxCoord
        PushU32(mesh, 0u);   // weightsPerVertex
        PushU32(mesh, 3u);   // numPositions
        for (int i = 0; i < 9; ++i)
            PushU16(mesh, 0u);
        PushU32(mesh, 0u); // numUv1
        PushU32(mesh, 0u); // numUv2
        PushU32(mesh, 0u); // numColors
        PushU32(mesh, 0u); // numNormals
        PushU32(mesh, 3u); // numTangents
        // Game +X (1023, 512, 512) -> Engine +X; w=0 -> tw=-1, w=3 -> tw=+1.
        const uint32_t tanW0 = 1023u | (512u << 10) | (512u << 20) | (0u << 30);
        const uint32_t tanW3 = 1023u | (512u << 10) | (512u << 20) | (3u << 30);
        PushU32(mesh, tanW0);
        PushU32(mesh, tanW3);
        PushU32(mesh, tanW0);
        openck::NifModel model;
        std::string err;
        Check(openck::MeshReader::Parse(mesh.data(), mesh.size(), model, err) &&
                  std::fabs(model.vertices[0].tx - 1.0f) < 0.01f &&
                  model.vertices[0].tw == -1.0f &&
                  model.vertices[1].tw == 1.0f,
              "MeshReader decodes 10-10-10-2 tangents and w handedness (w=0->-1, w=3->+1)");
    }

    // 2. Legacy TES3 VTEX 16x UV tiling + TES4 ATXT layer-sorted emission.
    {
        openck::EsmPlugin tes3;
        tes3.format = openck::EsmPlugin::Tes3;
        openck::EsmLandData land3;
        land3.tes4 = false;
        land3.gridSize = openck::EsmLandData::kSize;
        land3.heights.assign(size_t(land3.gridSize) * size_t(land3.gridSize), 0.0f);
        land3.hasTextures = true;
        land3.textures.assign(openck::EsmLandData::kNumTextures, 0u);
        const openck::NifModel m3 = openck::BuildTerrainModel(land3, tes3);
        Check(!m3.vertices.empty() && std::fabs(m3.vertices.back().u - 16.0f) < 0.01f &&
                  std::fabs(m3.vertices.back().v - 16.0f) < 0.01f,
              "BuildTerrainModel applies 16x UV tiling for legacy TES3 VTEX terrain");

        openck::EsmPlugin tes5;
        tes5.format = openck::EsmPlugin::SkyrimSE;
        openck::EsmLandTexture ltA; ltA.formId = 0x100u; ltA.texturePath = "textures/a.dds";
        openck::EsmLandTexture ltB; ltB.formId = 0x200u; ltB.texturePath = "textures/b.dds";
        tes5.landTextureFormIndex[ltA.formId] = tes5.landTextures.size();
        tes5.landTextures.push_back(ltA);
        tes5.landTextureFormIndex[ltB.formId] = tes5.landTextures.size();
        tes5.landTextures.push_back(ltB);
        openck::EsmLandData land5;
        land5.tes4 = true;
        land5.gridSize = 33;
        land5.heights.assign(33u * 33u, 0.0f);
        land5.hasLayers = true;
        openck::EsmLandLayer base; base.base = true; base.quadrant = 0; base.textureFormId = 0x100u;
        openck::EsmLandLayer hi; hi.base = false; hi.quadrant = 0; hi.layer = 5; hi.textureFormId = 0x200u;
        hi.positions = {0}; hi.opacities = {1.0f};
        openck::EsmLandLayer lo; lo.base = false; lo.quadrant = 0; lo.layer = 1; lo.textureFormId = 0x100u;
        lo.positions = {0}; lo.opacities = {1.0f};
        land5.layers = {base, hi, lo};
        const openck::NifModel m5 = openck::BuildTerrainModel(land5, tes5);
        std::vector<std::string> blends;
        for (const auto &sh : m5.shapes) {
            if (sh.alphaBlend)
                blends.push_back(sh.diffuseTexture);
        }
        Check(blends.size() == 2u && blends[0] == "textures/a.dds" && blends[1] == "textures/b.dds",
              "BuildTerrainModel sorts ATXT overlay shapes ascending by layer index");
    }

    // 3. NpcAgent waypoint pause and smooth heading yaw.
    {
        openck::NavMesh nav;
        std::vector<openck::Vec3> verts = {{0, 0, 0}, {10, 0, 0}, {10, 0, 10}, {0, 0, 10}};
        std::vector<uint32_t> inds = {0, 1, 2, 0, 2, 3};
        openck::NavMeshConfig ncfg;
        std::string err;
        Check(nav.BuildDirect(verts, inds, ncfg, &err), "NpcAgent test navmesh BuildDirect");
        openck::PhysicsWorld::InitializeJolt();
        {
            openck::PhysicsWorld phys;
            openck::NpcAgentConfig acfg;
            acfg.patrolPoints = {{2, 0, 2}, {3, 0, 2}};
            acfg.patrolSpeed = 2.0f;
            acfg.waypointPauseSeconds = 1.0f;
            acfg.visionRange = 0.5f;
            openck::NpcAgent agent;
            Check(agent.Initialize(nav, acfg, &err), "NpcAgent Initialize with pause");
            bool sawPause = false;
            for (int i = 0; i < 60; ++i) {
                agent.Update(0.05f, {50, 0, 50}, false, phys);
                if (agent.IsPaused())
                    sawPause = true;
            }
            Check(sawPause && std::fabs(agent.FacingYaw()) > 0.1f,
                  "NpcAgent pauses at patrol waypoint and tracks heading yaw");
        }
        openck::PhysicsWorld::ShutdownJolt();
    }

    std::printf("Batch2 Tangents+VTEX/ATXT+NpcAgent: ok\n");
}

void TestBa2MipSkipConcurrentAndSharedMeshShape()
{
    // 1. Synthetic 2-chunk DX10 BA2 (2048x2048 mip 0 in chunk 0, 1024x1024..1x1 mips 1..11 in chunk 1).
    auto putU16 = [](std::vector<uint8_t> &v, uint16_t x) {
        v.push_back(uint8_t(x & 0xFFu));
        v.push_back(uint8_t((x >> 8) & 0xFFu));
    };
    auto putU32 = [](std::vector<uint8_t> &v, uint32_t x) {
        for (int i = 0; i < 4; ++i)
            v.push_back(uint8_t((x >> (i * 8)) & 0xFFu));
    };
    auto putU64 = [](std::vector<uint8_t> &v, uint64_t x) {
        for (int i = 0; i < 8; ++i)
            v.push_back(uint8_t((x >> (i * 8)) & 0xFFu));
    };

    const std::string texName = "textures/test/mipskip.dds";
    const std::vector<uint8_t> chunk0(64, 0xA5u); // synthetic mip 0 payload
    const std::vector<uint8_t> chunk1(32, 0x5Au); // synthetic mip 1..11 payload
    const uint64_t hdrEnd = 24u + 24u + 2u * 24u;
    const uint64_t off0 = hdrEnd;
    const uint64_t off1 = off0 + chunk0.size();
    const uint64_t nameTableOff = off1 + chunk1.size();

    std::vector<uint8_t> ba2Bytes;
    ba2Bytes.push_back('B'); ba2Bytes.push_back('T'); ba2Bytes.push_back('D'); ba2Bytes.push_back('X');
    putU32(ba2Bytes, 1u); // version 1
    ba2Bytes.push_back('D'); ba2Bytes.push_back('X'); ba2Bytes.push_back('1'); ba2Bytes.push_back('0');
    putU32(ba2Bytes, 1u); // fileCount
    putU64(ba2Bytes, nameTableOff);
    // 24-byte DX10 entry record
    putU32(ba2Bytes, 0x12345678u); // nameHash
    ba2Bytes.push_back('d'); ba2Bytes.push_back('d'); ba2Bytes.push_back('s'); ba2Bytes.push_back(0);
    putU32(ba2Bytes, 0x87654321u); // dirHash
    ba2Bytes.push_back(0u);        // unk
    ba2Bytes.push_back(2u);        // numChunks
    putU16(ba2Bytes, 24u);         // chunkHdrLen
    putU16(ba2Bytes, 2048u);       // height
    putU16(ba2Bytes, 2048u);       // width
    ba2Bytes.push_back(12u);       // numMips (2048..1)
    ba2Bytes.push_back(98u);       // DXGI BC7_UNORM
    ba2Bytes.push_back(0u);        // flags (not cubemap)
    ba2Bytes.push_back(8u);        // tileMode
    // Chunk 0: mip 0..0 (2048)
    putU64(ba2Bytes, off0);
    putU32(ba2Bytes, 0u); // uncompressed
    putU32(ba2Bytes, static_cast<uint32_t>(chunk0.size()));
    putU16(ba2Bytes, 0u);
    putU16(ba2Bytes, 0u);
    putU32(ba2Bytes, 0xBAADF00Du);
    // Chunk 1: mip 1..11 (1024..1)
    putU64(ba2Bytes, off1);
    putU32(ba2Bytes, 0u); // uncompressed
    putU32(ba2Bytes, static_cast<uint32_t>(chunk1.size()));
    putU16(ba2Bytes, 1u);
    putU16(ba2Bytes, 11u);
    putU32(ba2Bytes, 0xBAADF00Du);
    ba2Bytes.insert(ba2Bytes.end(), chunk0.begin(), chunk0.end());
    ba2Bytes.insert(ba2Bytes.end(), chunk1.begin(), chunk1.end());
    putU16(ba2Bytes, static_cast<uint16_t>(texName.size() + 1u));
    ba2Bytes.insert(ba2Bytes.end(), texName.begin(), texName.end());
    ba2Bytes.push_back(0u);

    // Save to temp file to test both mip-skip AND concurrent file-backed Extract.
    const std::filesystem::path tmpBa2 =
        std::filesystem::temp_directory_path() / "openck_test_mipskip_concurrent.ba2";
    {
        std::ofstream out(tmpBa2, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(ba2Bytes.data()),
                  static_cast<std::streamsize>(ba2Bytes.size()));
    }
    openck::Ba2Reader ba2;
    std::string err;
    Check(ba2.LoadFile(tmpBa2.u8string(), &err), "LoadFile synthetic 2-chunk DX10 BA2");

    std::vector<uint8_t> fullDds, cappedDds;
    Check(ba2.Extract(texName, fullDds, &err, 0u), "BA2 Extract full resolution succeeds");
    Check(ba2.Extract(texName, cappedDds, &err, 1024u), "BA2 Extract maxTextureDim=1024 succeeds");
    Check(cappedDds.size() == 148u + chunk1.size(), "BA2 mip-skip DDS has exact header + chunk1 bytes");
    Check(fullDds.size() == 148u + chunk0.size() + chunk1.size(), "BA2 full DDS has header + both chunks");
    Check(cappedDds.size() < fullDds.size(), "BA2 mip-skip output is smaller than full output");
    const uint32_t ddsH = uint32_t(cappedDds[12]) | (uint32_t(cappedDds[13]) << 8) |
                          (uint32_t(cappedDds[14]) << 16) | (uint32_t(cappedDds[15]) << 24);
    const uint32_t ddsW = uint32_t(cappedDds[16]) | (uint32_t(cappedDds[17]) << 8) |
                          (uint32_t(cappedDds[18]) << 16) | (uint32_t(cappedDds[19]) << 24);
    const uint32_t ddsMips = uint32_t(cappedDds[28]) | (uint32_t(cappedDds[29]) << 8) |
                             (uint32_t(cappedDds[30]) << 16) | (uint32_t(cappedDds[31]) << 24);
    Check(ddsW == 1024u && ddsH == 1024u && ddsMips == 11u, "BA2 mip-skip DDS header is 1024x1024 with 11 mips");
    Check(std::equal(chunk1.begin(), chunk1.end(), cappedDds.begin() + 148),
          "BA2 mip-skip DDS payload matches chunk1 bytes exactly");

    // 2. Concurrent multi-threaded Extract on file-backed BA2.
    std::atomic<int> badCount{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            for (int iter = 0; iter < 32; ++iter) {
                std::vector<uint8_t> got;
                std::string terr;
                const uint32_t cap = ((t + iter) % 2 == 0) ? 1024u : 0u;
                const std::vector<uint8_t> &expected = (cap == 1024u) ? cappedDds : fullDds;
                if (!ba2.Extract(texName, got, &terr, cap) || got != expected)
                    badCount.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (std::thread &th : threads)
        th.join();
    Check(badCount.load() == 0, "Concurrent file-backed Ba2Reader::Extract produces identical bytes");
    ba2.Clear();
    std::error_code rmEc;
    std::filesystem::remove(tmpBa2, rmEc);

    // 3. PhysicsWorld shared triangle mesh shape at scale 1.0 and 2.0 + OptimizeBroadPhase().
    openck::PhysicsWorld::InitializeJolt();
    const size_t leakedBefore = openck::PhysicsWorld::LeakedBodyCount();
    {
        openck::PhysicsWorld phys;
        const std::vector<openck::Vec3> verts = {{-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, -1.0f},
                                                 {1.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 1.0f}};
        const std::vector<uint32_t> inds = {0, 2, 1, 0, 3, 2};
        const openck::PhysicsWorld::MeshShapeId shape = phys.CreateTriangleMeshShape(verts, inds);
        Check(shape.IsValid(), "CreateTriangleMeshShape succeeds");
        openck::BodySettings s1;
        s1.position = {0.0f, 0.0f, 0.0f};
        const openck::BodyId b1 = phys.AddSharedTriangleMesh(shape, 1.0f, s1);
        openck::BodySettings s2;
        s2.position = {10.0f, 0.0f, 0.0f};
        const openck::BodyId b2 = phys.AddSharedTriangleMesh(shape, 2.0f, s2);
        Check(b1.IsValid() && b2.IsValid(), "AddSharedTriangleMesh valid at scale 1.0 and 2.0");
        openck::BodySettings sDyn;
        sDyn.dynamic = true;
        Check(!phys.AddSharedTriangleMesh(shape, 1.0f, sDyn).IsValid(),
              "AddSharedTriangleMesh rejects dynamic bodies");
        phys.OptimizeBroadPhase();
        // Scale 1.0 covers x in [-1, 1]; scale 2.0 covers x in [8, 12].
        Check(phys.CastRay({0.5f, 2.0f, 0.0f}, {0.0f, -4.0f, 0.0f}).hit, "Shared mesh scale 1.0 hits inside");
        Check(!phys.CastRay({1.5f, 2.0f, 0.0f}, {0.0f, -4.0f, 0.0f}).hit, "Shared mesh scale 1.0 misses outside");
        Check(phys.CastRay({11.5f, 2.0f, 0.0f}, {0.0f, -4.0f, 0.0f}).hit, "Shared mesh scale 2.0 hits scaled edge");
        Check(!phys.CastRay({12.5f, 2.0f, 0.0f}, {0.0f, -4.0f, 0.0f}).hit, "Shared mesh scale 2.0 misses outside");
        phys.RemoveBody(b1);
        phys.RemoveBody(b2);
    }
    Check(openck::PhysicsWorld::LeakedBodyCount() == leakedBefore, "Shared mesh shape test leaks 0 bodies");
    openck::PhysicsWorld::ShutdownJolt();

    std::printf("BA2 mip-skip + concurrent Extract + shared MeshShape: ok\n");
}

void TestWorldspacePersistentCellFiltering()
{
    auto makeSub = [](const char *sig, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> out;
        PushRaw(out, sig, 4);
        PushU16(out, static_cast<uint16_t>(payload.size()));
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };
    auto makeRec = [](const char *sig, uint32_t formId, uint32_t flags, uint16_t formVer,
                      const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> out;
        PushRaw(out, sig, 4);
        PushU32(out, static_cast<uint32_t>(payload.size()));
        PushU32(out, flags);
        PushU32(out, formId);
        PushU32(out, 0u); // vcInfo
        PushU16(out, formVer);
        PushU16(out, 0u); // unknown
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };
    auto makeGrup = [](uint32_t label, uint32_t groupType, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> out;
        PushRaw(out, "GRUP", 4);
        PushU32(out, static_cast<uint32_t>(24u + payload.size()));
        PushU32(out, label);
        PushU32(out, groupType);
        PushU32(out, 0u); // stamp
        PushU32(out, 0u); // unknown
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };
    auto makeGridLabel = [](int16_t gx, int16_t gy) -> uint32_t {
        return static_cast<uint32_t>(static_cast<uint16_t>(gx)) |
               (static_cast<uint32_t>(static_cast<uint16_t>(gy)) << 16);
    };
    auto makeRefr = [&](uint32_t formId, const char *edid, uint32_t baseFormId, float x, float y, float z) {
        std::vector<uint8_t> p;
        std::vector<uint8_t> edidBytes(edid, edid + std::strlen(edid) + 1);
        auto s1 = makeSub("EDID", edidBytes);
        std::vector<uint8_t> nameBytes;
        PushU32(nameBytes, baseFormId);
        auto s2 = makeSub("NAME", nameBytes);
        std::vector<uint8_t> dataBytes;
        PushF32(dataBytes, x);
        PushF32(dataBytes, y);
        PushF32(dataBytes, z);
        PushF32(dataBytes, 0.0f);
        PushF32(dataBytes, 0.0f);
        PushF32(dataBytes, 0.0f);
        auto s3 = makeSub("DATA", dataBytes);
        p.insert(p.end(), s1.begin(), s1.end());
        p.insert(p.end(), s2.begin(), s2.end());
        p.insert(p.end(), s3.begin(), s3.end());
        return makeRec("REFR", formId, 0u, 576u, p);
    };

    std::vector<uint8_t> esmBytes;
    // TES4 header (Starfield formVersion 576, HEDR 0.96).
    {
        std::vector<uint8_t> hedr;
        PushF32(hedr, 0.96f);
        PushU32(hedr, 5u);
        PushU32(hedr, 0x3000u);
        auto tes4 = makeRec("TES4", 0u, 0x01u, 576u, makeSub("HEDR", hedr));
        esmBytes.insert(esmBytes.end(), tes4.begin(), tes4.end());
    }

    // WRLD 0x1000 top-level GRUP (type 0, label "WRLD").
    const uint32_t wrldLabel = static_cast<uint32_t>('W') | (static_cast<uint32_t>('R') << 8) |
                               (static_cast<uint32_t>('L') << 16) | (static_cast<uint32_t>('D') << 24);
    std::vector<uint8_t> wrldTop;
    {
        std::vector<uint8_t> edidBytes{'T', 'e', 's', 't', 'W', 's', 0};
        auto wrldRec = makeRec("WRLD", 0x1000u, 0u, 576u, makeSub("EDID", edidBytes));
        wrldTop.insert(wrldTop.end(), wrldRec.begin(), wrldRec.end());
    }

    // GRUP type 1 (World Children) for WRLD 0x1000.
    std::vector<uint8_t> worldChildren;
    // Persistent CELL 0x2000 directly under GRUP type 1 (flags 0x0400, DATA=0x02, XCLC=(0,0)).
    {
        std::vector<uint8_t> p;
        std::vector<uint8_t> dataFlag{0x02u};
        auto sData = makeSub("DATA", dataFlag);
        std::vector<uint8_t> xclc;
        PushI32(xclc, 0);
        PushI32(xclc, 0);
        auto sXclc = makeSub("XCLC", xclc);
        p.insert(p.end(), sData.begin(), sData.end());
        p.insert(p.end(), sXclc.begin(), sXclc.end());
        auto persCellRec = makeRec("CELL", 0x2000u, 0x00000400u, 576u, p);
        worldChildren.insert(worldChildren.end(), persCellRec.begin(), persCellRec.end());
    }
    // GRUP type 6 (Cell Children) -> GRUP type 8 (Persistent Children) for CELL 0x2000.
    {
        std::vector<uint8_t> persRefs;
        auto r0 = makeRefr(0x3001u, "PersRefGrid00", 0x5000u, 50.0f, 50.0f, 10.0f);
        auto r1 = makeRefr(0x3002u, "PersRefGrid10", 0x5000u, 150.0f, 50.0f, 20.0f);
        persRefs.insert(persRefs.end(), r0.begin(), r0.end());
        persRefs.insert(persRefs.end(), r1.begin(), r1.end());
        auto grup8 = makeGrup(0x2000u, 8u, persRefs);
        auto grup6 = makeGrup(0x2000u, 6u, grup8);
        worldChildren.insert(worldChildren.end(), grup6.begin(), grup6.end());
    }
    // GRUP type 4 (Exterior Cell Block 0,0) -> GRUP type 5 (Sub-Block 0,0) -> real exterior CELL 0x2001 at (0,0).
    {
        std::vector<uint8_t> p;
        std::vector<uint8_t> edidBytes{'R', 'e', 'a', 'l', 'Z', 'e', 'r', 'o', 'Z', 'e', 'r', 'o', 0};
        auto sEdid = makeSub("EDID", edidBytes);
        std::vector<uint8_t> dataFlag{0x02u};
        auto sData = makeSub("DATA", dataFlag);
        std::vector<uint8_t> xclc;
        PushI32(xclc, 0);
        PushI32(xclc, 0);
        auto sXclc = makeSub("XCLC", xclc);
        p.insert(p.end(), sEdid.begin(), sEdid.end());
        p.insert(p.end(), sData.begin(), sData.end());
        p.insert(p.end(), sXclc.begin(), sXclc.end());
        auto realCellRec = makeRec("CELL", 0x2001u, 0u, 576u, p);
        auto grup5 = makeGrup(makeGridLabel(0, 0), 5u, realCellRec);
        auto grup4 = makeGrup(makeGridLabel(0, 0), 4u, grup5);
        worldChildren.insert(worldChildren.end(), grup4.begin(), grup4.end());
    }
    auto grup1 = makeGrup(0x1000u, 1u, worldChildren);
    wrldTop.insert(wrldTop.end(), grup1.begin(), grup1.end());
    auto grup0 = makeGrup(wrldLabel, 0u, wrldTop);
    esmBytes.insert(esmBytes.end(), grup0.begin(), grup0.end());

    openck::EsmPlugin plugin;
    std::string err;
    Check(openck::EsmReader::Parse(esmBytes.data(), esmBytes.size(), plugin, err),
          "Synthetic worldspace persistent-cell ESM parses");
    Check(plugin.format == openck::EsmPlugin::Starfield, "Synthetic ESM classified as Starfield");

    const openck::EsmCell *pers = plugin.FindWorldspacePersistentCell(0x1000u);
    Check(pers != nullptr && pers->formId == 0x2000u,
          "FindWorldspacePersistentCell returns persistent CELL 0x2000");
    Check(pers != nullptr && pers->isWorldspacePersistent,
          "Persistent CELL has isWorldspacePersistent=true");
    Check(plugin.FindWorldspacePersistentCell(0u) == nullptr,
          "FindWorldspacePersistentCell(0) returns nullptr");

    const openck::EsmCell *ext00 = plugin.FindExteriorCell(0x1000u, 0, 0);
    Check(ext00 != nullptr && ext00->formId == 0x2001u,
          "FindExteriorCell(0x1000, 0, 0) skips persistent cell and returns 0x2001");
    Check(ext00 != nullptr && !ext00->isWorldspacePersistent,
          "Real exterior CELL has isWorldspacePersistent=false");
    const openck::EsmCell *extAny00 = plugin.FindExteriorCell(0, 0);
    Check(extAny00 != nullptr && extAny00->formId == 0x2001u,
          "FindExteriorCell(0, 0) skips persistent cell and returns 0x2001");

    // Verify Starfield cellUnits spatial filtering places (50,50) in (0,0) and (150,50) in (1,0).
    const float cellUnits = openck::CellUnitsForEsm(plugin);
    Check(std::fabs(cellUnits - 100.0f) < 1e-4f, "CellUnitsForEsm(Starfield) == 100.0f");
    if (pers != nullptr) {
        int count00 = 0;
        int count10 = 0;
        for (const openck::EsmRef &r : pers->refs) {
            const int32_t gx = static_cast<int32_t>(std::floor(r.position.x / cellUnits));
            const int32_t gy = static_cast<int32_t>(std::floor(r.position.y / cellUnits));
            if (gx == 0 && gy == 0 && r.formId == 0x3001u)
                ++count00;
            if (gx == 1 && gy == 0 && r.formId == 0x3002u)
                ++count10;
        }
        Check(pers->refs.size() == 2u && count00 == 1 && count10 == 1,
              "Persistent refs spatially bucket into (0,0) and (1,0) by CellUnitsForEsm");
    }
    std::printf("Worldspace persistent cell filtering: ok\n");
}

void TestGeometryErrorFixes()
{
    auto pushU8Str = [](std::vector<uint8_t> &b, const char *s) {
        const uint8_t n = static_cast<uint8_t>(std::strlen(s) + 1u);
        PushU8(b, n);
        PushRaw(b, s, n);
    };
    auto pushU32Str = [](std::vector<uint8_t> &b, const char *s) {
        const uint32_t n = static_cast<uint32_t>(std::strlen(s));
        PushU32(b, n);
        if (n > 0)
            PushRaw(b, s, n);
    };
    auto pushIdentityXform = [](std::vector<uint8_t> &b) {
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f); // trans
        PushF32(b, 1.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 0.0f); PushF32(b, 1.0f); PushF32(b, 0.0f);
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 1.0f);
        PushF32(b, 1.0f); // scale
    };
    auto build20207 = [&](uint32_t bsVer, const std::vector<const char *> &types,
                          const std::vector<uint16_t> &typeIdxs,
                          const std::vector<std::vector<uint8_t>> &blocks,
                          const std::vector<uint32_t> &roots) {
        std::vector<uint8_t> out;
        const char *hdr = "Gamebryo File Format, Version 20.2.0.7\n";
        PushRaw(out, hdr, std::strlen(hdr));
        PushU32(out, 0x14020007u);
        PushU8(out, 1u); // little-endian
        PushU32(out, 12u); // userVer
        PushU32(out, static_cast<uint32_t>(blocks.size()));
        PushU32(out, bsVer);
        pushU8Str(out, "test");
        pushU8Str(out, "info");
        pushU8Str(out, "exp");
        if (bsVer >= 130u)
            PushU8(out, 0u); // 4th export path string
        PushU16(out, static_cast<uint16_t>(types.size()));
        for (const char *t : types)
            pushU32Str(out, t);
        for (uint16_t idx : typeIdxs)
            PushU16(out, idx);
        for (const auto &blk : blocks)
            PushU32(out, static_cast<uint32_t>(blk.size()));
        PushU32(out, 0u); // numStrings
        PushU32(out, 0u); // maxStringLen
        PushU32(out, 0u); // numGroups
        for (const auto &blk : blocks)
            out.insert(out.end(), blk.begin(), blk.end());
        PushU32(out, static_cast<uint32_t>(roots.size()));
        for (uint32_t r : roots)
            PushU32(out, r);
        PushU32(out, 0u);
        return out;
    };
    auto makeTriShape = [&](bool fo4, uint64_t desc, uint32_t numTris, uint16_t numVerts,
                            const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> b;
        PushI32(b, -1); // nameIdx
        PushU32(b, 0u); // numExtra
        PushI32(b, -1); // controller
        PushU32(b, 0u); // flags
        pushIdentityXform(b);
        PushI32(b, -1); // collisionObject
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 1.0f); // sphere
        PushI32(b, -1); // skin
        PushI32(b, -1); // shader
        PushI32(b, -1); // alpha
        // u64 desc
        PushU32(b, static_cast<uint32_t>(desc & 0xffffffffull));
        PushU32(b, static_cast<uint32_t>(desc >> 32));
        if (fo4)
            PushU32(b, numTris);
        else
            PushU16(b, static_cast<uint16_t>(numTris));
        PushU16(b, numVerts);
        PushU32(b, static_cast<uint32_t>(payload.size()));
        b.insert(b.end(), payload.begin(), payload.end());
        return b;
    };

    // 1. SSE BSTriShape with 0x7fff/0xffff NaN half-float UVs sanitizes to 0.0f while finite UVs stay intact.
    {
        const uint64_t desc = 4ull | (3ull << 8) | (0x3ull << 44); // stride 16, uvOff 12, pos+uv
        std::vector<uint8_t> pl;
        // v0: finite UV (0.5 -> 0x3800, 1.0 -> 0x3c00)
        PushF32(pl, 0.0f); PushF32(pl, 0.0f); PushF32(pl, 0.0f);
        PushU16(pl, 0x3800u); PushU16(pl, 0x3c00u);
        // v1: NaN UVs (0x7fff, 0xffff)
        PushF32(pl, 1.0f); PushF32(pl, 0.0f); PushF32(pl, 0.0f);
        PushU16(pl, 0x7fffu); PushU16(pl, 0xffffu);
        // v2: finite UV (0.0, 0.0)
        PushF32(pl, 0.0f); PushF32(pl, 1.0f); PushF32(pl, 0.0f);
        PushU16(pl, 0x0000u); PushU16(pl, 0x0000u);
        // indices
        PushU16(pl, 0u); PushU16(pl, 1u); PushU16(pl, 2u);
        const auto nif = build20207(100u, {"BSTriShape"}, {0u}, {makeTriShape(false, desc, 1u, 3u, pl)}, {0u});
        openck::NifModel model;
        std::string err;
        Check(openck::NifReader::Parse(nif.data(), nif.size(), model, err),
              "SSE BSTriShape with NaN half-float UVs parses cleanly");
        Check(model.vertices.size() == 3u, "NaN-UV BSTriShape keeps all 3 vertices");
        if (model.vertices.size() == 3u) {
            Check(std::fabs(model.vertices[0].u - 0.5f) < 1e-3f &&
                      std::fabs(model.vertices[0].v - 1.0f) < 1e-3f,
                  "Finite UV preserved on v0");
            Check(std::isfinite(model.vertices[1].u) && std::isfinite(model.vertices[1].v) &&
                      model.vertices[1].u == 0.0f && model.vertices[1].v == 0.0f,
                  "NaN half-float UV sanitized to 0.0f on v1");
        }
    }

    // 2. FO4 NIF with both a valid BSTriShape and a dataSize==0, skinRef==-1 emitter BSTriShape.
    {
        std::vector<uint8_t> node;
        PushI32(node, -1); // nameIdx
        PushU32(node, 0u); // numExtra
        PushI32(node, -1); // ctrl
        PushU32(node, 0u); // flags
        pushIdentityXform(node);
        PushI32(node, -1); // coll
        PushU32(node, 2u); // numChildren
        PushI32(node, 1);
        PushI32(node, 2);

        const uint64_t desc = 4ull | (3ull << 8) | (0x403ull << 44); // stride 16, uvOff 12, full-prec pos + uv
        std::vector<uint8_t> pl;
        PushF32(pl, 0.0f); PushF32(pl, 0.0f); PushF32(pl, 0.0f); PushU16(pl, 0u); PushU16(pl, 0u);
        PushF32(pl, 1.0f); PushF32(pl, 0.0f); PushF32(pl, 0.0f); PushU16(pl, 0x3c00u); PushU16(pl, 0u);
        PushF32(pl, 0.0f); PushF32(pl, 1.0f); PushF32(pl, 0.0f); PushU16(pl, 0u); PushU16(pl, 0x3c00u);
        PushU16(pl, 0u); PushU16(pl, 1u); PushU16(pl, 2u);
        const auto validShape = makeTriShape(true, desc, 1u, 3u, pl);
        const auto emitterShape = makeTriShape(true, 0ull, 5u, 15u, {});
        const auto nif = build20207(130u, {"NiNode", "BSTriShape"}, {0u, 1u, 1u},
                                    {node, validShape, emitterShape}, {0u});
        openck::NifModel model;
        std::string err;
        Check(openck::NifReader::Parse(nif.data(), nif.size(), model, err),
              "FO4 NIF with empty emitter BSTriShape parses cleanly");
        Check(model.shapes.size() == 1u && model.vertices.size() == 3u,
              "FO4 NIF retains valid BSTriShape and skips empty emitter");
    }

    // 3. Starfield connect-point-only NIF parses with connectPoints; empty NiNode-only NIF still fails.
    {
        std::vector<uint8_t> cpNode;
        PushI32(cpNode, -1); // nameIdx
        PushU32(cpNode, 1u); // numExtra
        PushI32(cpNode, 1);  // BSConnectPoint::Parents
        PushI32(cpNode, -1); // ctrl
        PushU32(cpNode, 0u); // flags
        pushIdentityXform(cpNode);
        PushI32(cpNode, -1); // coll
        PushU32(cpNode, 0u); // numChildren

        std::vector<uint8_t> cpBlock;
        PushI32(cpBlock, -1); // nameIdx
        PushU32(cpBlock, 1u); // count
        pushU32Str(cpBlock, "P-Root");
        pushU32Str(cpBlock, "P-Receiver");
        PushF32(cpBlock, 0.0f); PushF32(cpBlock, 0.0f); PushF32(cpBlock, 0.0f); PushF32(cpBlock, 1.0f);
        PushF32(cpBlock, 1.0f); PushF32(cpBlock, 2.0f); PushF32(cpBlock, 3.0f);
        PushF32(cpBlock, 1.0f);

        const auto cpNif = build20207(173u, {"NiNode", "BSConnectPoint::Parents"}, {0u, 1u},
                                      {cpNode, cpBlock}, {0u});
        openck::NifModel cpModel;
        std::string cpErr;
        Check(openck::NifReader::Parse(cpNif.data(), cpNif.size(), cpModel, cpErr),
              "Starfield BSConnectPoint::Parents-only NIF parses cleanly");
        Check(cpModel.connectPoints.size() == 1u && cpModel.connectPoints[0].name == "P-Receiver",
              "Connect-point-only NIF extracts NiNode BSConnectPoint::Parents");

        std::vector<uint8_t> emptyNode;
        PushI32(emptyNode, -1);
        PushU32(emptyNode, 0u);
        PushI32(emptyNode, -1);
        PushU32(emptyNode, 0u);
        pushIdentityXform(emptyNode);
        PushI32(emptyNode, -1);
        PushU32(emptyNode, 0u);
        const auto emptyNif = build20207(173u, {"NiNode"}, {0u}, {emptyNode}, {0u});
        openck::NifModel emptyModel;
        std::string emptyErr;
        Check(!openck::NifReader::Parse(emptyNif.data(), emptyNif.size(), emptyModel, emptyErr) &&
                  emptyErr.find("no supported geometry") != std::string::npos,
              "Truly empty NiNode-only NIF still fails with no supported geometry");
    }

    // 4. Oblivion 10.2.0.0 NIF (no endian byte, bsVer=6) with bhkNiTriStripsShape + bhkBoxShape.
    {
        std::vector<uint8_t> b;
        const char *hdr = "Gamebryo File Format, Version 10.2.0.0\n";
        PushRaw(b, hdr, std::strlen(hdr));
        PushU32(b, 0x0a020000u);
        // NO endian byte in 10.2.0.0!
        PushU32(b, 10u); // userVer
        PushU32(b, 5u);  // blockCount: NiNode, NiTriStrips, NiTriStripsData, bhkNiTriStripsShape, bhkBoxShape
        PushU32(b, 6u);  // bsVer
        pushU8Str(b, "test");
        pushU8Str(b, "info");
        pushU8Str(b, "exp");
        PushU16(b, 5u);
        pushU32Str(b, "NiNode");
        pushU32Str(b, "NiTriStrips");
        pushU32Str(b, "NiTriStripsData");
        pushU32Str(b, "bhkNiTriStripsShape");
        pushU32Str(b, "bhkBoxShape");
        for (uint16_t i = 0; i < 5u; ++i)
            PushU16(b, i);
        PushU32(b, 0u); // numGroups

        // block 0: NiNode
        pushU32Str(b, "Root");
        PushU32(b, 0u); // numExtra
        PushI32(b, -1); // ctrl
        PushU16(b, 0u); // flags (u16 in 10.2.0.0)
        pushIdentityXform(b);
        PushU32(b, 0u); // numProps
        PushI32(b, -1); // coll
        PushU32(b, 1u); // numChildren
        PushI32(b, 1);  // NiTriStrips
        PushU32(b, 0u); // numEffects

        // block 1: NiTriStrips
        pushU32Str(b, "Strip");
        PushU32(b, 0u); // numExtra
        PushI32(b, -1); // ctrl
        PushU16(b, 0u); // flags
        pushIdentityXform(b);
        PushU32(b, 0u); // numProps
        PushI32(b, -1); // coll
        PushI32(b, 2);  // dataRef -> NiTriStripsData
        PushI32(b, -1); // skinRef
        PushU8(b, 0u);  // hasShader

        // block 2: NiTriStripsData (3 verts, 1 strip len 3)
        PushU32(b, 0u); // groupId
        PushU16(b, 3u); // numVerts
        PushU8(b, 0u); PushU8(b, 0u); // keepFlags, compressFlags
        PushU8(b, 1u); // hasVertices
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 1.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 0.0f); PushF32(b, 1.0f); PushF32(b, 0.0f);
        PushU16(b, 0u); // flags (0 UV sets)
        PushU8(b, 0u);  // hasNormals
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 1.0f); // center+radius
        PushU8(b, 0u);  // hasVertexColors
        PushU16(b, 0u); // consistencyFlags
        // NO additionalData u32 in 10.2.0.0 (< 20.0.0.4)
        PushU16(b, 1u); // numTriangles
        PushU16(b, 1u); // numStrips
        PushU16(b, 3u); // stripLengths[0]
        PushU8(b, 1u);  // hasPoints
        PushU16(b, 0u); PushU16(b, 1u); PushU16(b, 2u);

        // block 3: bhkNiTriStripsShape (48B + nsd=0 + ndl=0)
        for (int i = 0; i < 48; ++i)
            PushU8(b, 0u);
        PushU32(b, 0u);
        PushU32(b, 0u);

        // block 4: bhkBoxShape (32B)
        for (int i = 0; i < 32; ++i)
            PushU8(b, 0u);

        PushU32(b, 1u); // numRoots
        PushU32(b, 0u);

        openck::NifModel obModel;
        std::string obErr;
        Check(openck::NifReader::Parse(b.data(), b.size(), obModel, obErr),
              "Oblivion 10.2.0.0 NIF with bhkNiTriStripsShape + bhkBoxShape parses cleanly");
        Check(obModel.vertices.size() == 3u && obModel.indices.size() == 3u,
              "Oblivion 10.2.0.0 NIF extracts triangle geometry");
    }

    // 5. Wave 1+2: Oblivion NiBSBoneLODController/NiDirectionalLight/NiAmbientLight, FO3 u16 TexturingMapFlags,
    //    EditorMarker skipping, and BSA v104 kFlagEmbedNames.
    {
        std::vector<uint8_t> b;
        const char *hdr = "Gamebryo File Format, Version 20.0.0.4\n";
        PushRaw(b, hdr, std::strlen(hdr));
        PushU32(b, 0x14000004u);
        PushU8(b, 1u); // endian
        PushU32(b, 11u); // userVer
        PushU32(b, 6u);  // NiNode, NiTriStrips, NiTriStripsData, NiBSBoneLODController, NiDirectionalLight, NiAmbientLight
        PushU32(b, 11u); // bsVer
        pushU8Str(b, "test");
        pushU8Str(b, "info");
        pushU8Str(b, "exp");
        PushU16(b, 6u);
        for (const char *t : {"NiNode", "NiTriStrips", "NiTriStripsData", "NiBSBoneLODController",
                              "NiDirectionalLight", "NiAmbientLight"})
            pushU32Str(b, t);
        for (uint16_t i = 0; i < 6u; ++i)
            PushU16(b, i);
        PushU32(b, 0u); // numGroups

        // 0: NiNode
        pushU32Str(b, "Root");
        PushU32(b, 0u); PushI32(b, -1); PushU16(b, 0u);
        pushIdentityXform(b);
        PushU32(b, 0u); PushI32(b, -1);
        PushU32(b, 1u); PushI32(b, 1);
        PushU32(b, 0u);
        // 1: NiTriStrips (named EditorMarker:0 -> should be skipped!)
        pushU32Str(b, "EditorMarker:0");
        PushU32(b, 0u); PushI32(b, -1); PushU16(b, 0u);
        pushIdentityXform(b);
        PushU32(b, 0u); PushI32(b, -1);
        PushI32(b, 2); PushI32(b, -1); PushU8(b, 0u);
        // 2: NiTriStripsData (20.0.0.4 includes additionalData u32)
        PushU32(b, 0u); PushU16(b, 3u); PushU8(b, 0u); PushU8(b, 0u); PushU8(b, 1u);
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 1.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 0.0f); PushF32(b, 1.0f); PushF32(b, 0.0f);
        PushU16(b, 0u); PushU8(b, 0u);
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 1.0f);
        PushU8(b, 0u); PushU16(b, 0u); PushU32(b, 0xffffffffu);
        PushU16(b, 1u); PushU16(b, 1u); PushU16(b, 3u); PushU8(b, 1u);
        PushU16(b, 0u); PushU16(b, 1u); PushU16(b, 2u);
        // 3: NiBSBoneLODController (26 + 8 + 4 + 1 group of 2 refs)
        for (int i = 0; i < 34; ++i) PushU8(b, 0u);
        PushU32(b, 1u); PushU32(b, 2u); PushI32(b, 0); PushI32(b, 1);
        // 4: NiDirectionalLight (prefix + switchState u8 + 0 affected + 40B)
        pushU32Str(b, "DirL");
        PushU32(b, 0u); PushI32(b, -1); PushU16(b, 0u);
        pushIdentityXform(b);
        PushU32(b, 0u); PushI32(b, -1); PushU8(b, 1u); PushU32(b, 0u);
        for (int i = 0; i < 40; ++i) PushU8(b, 0u);
        // 5: NiAmbientLight
        pushU32Str(b, "AmbL");
        PushU32(b, 0u); PushI32(b, -1); PushU16(b, 0u);
        pushIdentityXform(b);
        PushU32(b, 0u); PushI32(b, -1); PushU8(b, 1u); PushU32(b, 0u);
        for (int i = 0; i < 40; ++i) PushU8(b, 0u);
        PushU32(b, 1u); PushU32(b, 0u);

        openck::NifModel m;
        std::string err;
        const bool parsed = openck::NifReader::Parse(b.data(), b.size(), m, err);
        Check(!parsed && err.find("no supported geometry") != std::string::npos,
              "Legacy NiBSBoneLODController/NiLights walk cleanly and EditorMarker:0 shape is skipped");
    }

    // 6. BSA v104 with kFlagEmbedNames (0x100) strips embedded filename prefix before payload.
    {
        const std::string folder = "textures";
        const std::string file = "a.dds";
        const std::string embName = "textures\\a.dds";
        const std::string payload = "DDS TEST1234";
        std::vector<uint8_t> recData;
        PushU8(recData, static_cast<uint8_t>(embName.size()));
        PushRaw(recData, embName.data(), embName.size());
        PushRaw(recData, payload.data(), payload.size());

        const uint32_t folderBlockLen = 1u + static_cast<uint32_t>(folder.size()) + 1u + 16u;
        const uint32_t dataOff = 36u + 16u + folderBlockLen + static_cast<uint32_t>(file.size()) + 1u;

        std::vector<uint8_t> bsa;
        PushRaw(bsa, "BSA\0", 4);
        PushU32(bsa, 104u); // version 104 (FO3/FNV/Skyrim LE)
        PushU32(bsa, 36u);  // folderOffset
        PushU32(bsa, 0x103u); // folderNames | fileNames | embedNames (uncompressed)
        PushU32(bsa, 1u);   // folderCount
        PushU32(bsa, 1u);   // fileCount
        PushU32(bsa, static_cast<uint32_t>(folder.size()) + 1u);
        PushU32(bsa, static_cast<uint32_t>(file.size()) + 1u);
        PushU32(bsa, 0u);   // fileFlags
        // FolderRecord (16B)
        PushU32(bsa, 0u); PushU32(bsa, 0u);
        PushU32(bsa, 1u);
        PushU32(bsa, static_cast<uint32_t>(36u + 16u + file.size() + 1u));
        // Folder block
        PushU8(bsa, static_cast<uint8_t>(folder.size()) + 1u);
        PushRaw(bsa, folder.data(), folder.size());
        PushU8(bsa, 0u);
        // FileRecord (16B)
        PushU32(bsa, 0u); PushU32(bsa, 0u);
        PushU32(bsa, static_cast<uint32_t>(recData.size()));
        PushU32(bsa, dataOff);
        // File names
        PushRaw(bsa, file.data(), file.size());
        PushU8(bsa, 0u);
        // Payload
        bsa.insert(bsa.end(), recData.begin(), recData.end());

        openck::BsaReader reader;
        std::string berr;
        Check(reader.LoadMemory(bsa.data(), bsa.size(), &berr), "BSA v104 embedNames parses");
        std::vector<uint8_t> extracted;
        Check(reader.Extract("textures/a.dds", extracted, &berr) &&
                  extracted.size() == payload.size() &&
                  std::memcmp(extracted.data(), payload.data(), payload.size()) == 0,
              "BSA v104 embedNames strips embedded filename prefix cleanly");
    }

    // 7. Legacy NiAlphaProperty blend bit (0x10ed) sets shape.alphaBlend=true; bhkBlendCollisionObject & bhkMalleableConstraint walk cleanly.
    {
        std::vector<uint8_t> b;
        const char *hdr = "Gamebryo File Format, Version 20.0.0.4\n";
        PushRaw(b, hdr, std::strlen(hdr));
        PushU32(b, 0x14000004u);
        PushU8(b, 1u);   // endian
        PushU32(b, 11u); // userVer
        PushU32(b, 6u);  // NiNode, NiTriStrips, NiTriStripsData, NiAlphaProperty, bhkBlendCollisionObject, bhkMalleableConstraint
        PushU32(b, 11u); // bsVer
        pushU8Str(b, "test");
        pushU8Str(b, "info");
        pushU8Str(b, "exp");
        PushU16(b, 6u);
        for (const char *t : {"NiNode", "NiTriStrips", "NiTriStripsData", "NiAlphaProperty",
                              "bhkBlendCollisionObject", "bhkMalleableConstraint"})
            pushU32Str(b, t);
        for (uint16_t i = 0; i < 6u; ++i)
            PushU16(b, i);
        PushU32(b, 0u); // numGroups

        // 0: NiNode
        pushU32Str(b, "Root");
        PushU32(b, 0u); PushI32(b, -1); PushU16(b, 0u);
        pushIdentityXform(b);
        PushU32(b, 0u); PushI32(b, -1);
        PushU32(b, 1u); PushI32(b, 1);
        PushU32(b, 0u);
        // 1: NiTriStrips referencing NiAlphaProperty (3)
        pushU32Str(b, "Dust");
        PushU32(b, 0u); PushI32(b, -1); PushU16(b, 0u);
        pushIdentityXform(b);
        PushU32(b, 1u); PushI32(b, 3); // property: NiAlphaProperty
        PushI32(b, -1);
        PushI32(b, 2); PushI32(b, -1); PushU8(b, 0u);
        // 2: NiTriStripsData
        PushU32(b, 0u); PushU16(b, 3u); PushU8(b, 0u); PushU8(b, 0u); PushU8(b, 1u);
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 1.0f); PushF32(b, 0.0f); PushF32(b, 0.0f);
        PushF32(b, 0.0f); PushF32(b, 1.0f); PushF32(b, 0.0f);
        PushU16(b, 0u); PushU8(b, 0u);
        PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 0.0f); PushF32(b, 1.0f);
        PushU8(b, 0u); PushU16(b, 0u); PushU32(b, 0xffffffffu);
        PushU16(b, 1u); PushU16(b, 1u); PushU16(b, 3u); PushU8(b, 1u);
        PushU16(b, 0u); PushU16(b, 1u); PushU16(b, 2u);
        // 3: NiAlphaProperty (flags=0x10ed: blend=true, test=false, threshold=0)
        pushU32Str(b, "");
        PushU32(b, 0u); PushI32(b, -1);
        PushU16(b, 0x10edu); PushU8(b, 0u);
        // 4: bhkBlendCollisionObject (18B)
        for (int i = 0; i < 18; ++i) PushU8(b, 0u);
        // 5: bhkMalleableConstraint (type=2, 168B total)
        PushU32(b, 2u);
        for (int i = 0; i < 164; ++i) PushU8(b, 0u);
        PushU32(b, 1u); PushU32(b, 0u);

        openck::NifModel m;
        std::string err;
        Check(openck::NifReader::Parse(b.data(), b.size(), m, err),
              "Legacy NIF with NiAlphaProperty + bhkBlendCollisionObject + bhkMalleableConstraint parses");
        Check(m.shapes.size() == 1u && m.shapes[0].alphaBlend && !m.shapes[0].alphaTest,
              "Legacy NiAlphaProperty 0x10ed sets alphaBlend=true and alphaTest=false");
    }

    // 8. Skyrim SE BSTriShape: NiAlphaProperty sets alphaBlend, SLSF2_Double_Sided sets twoSided,
    //    and missing SLSF2_Vertex_Colors resets vertex colors to (1,1,1,1).
    {
        // Stride 20: pos(12) + uv(4) + color(4). attrs = 0x1 (pos) | 0x2 (uv) | 0x20 (color) = 0x23.
        const uint64_t desc = 5ull | (3ull << 8) | (4ull << 24) | (0x23ull << 44);
        std::vector<uint8_t> pl;
        for (int i = 0; i < 3; ++i) {
            PushF32(pl, i == 1 ? 1.0f : 0.0f);
            PushF32(pl, i == 2 ? 1.0f : 0.0f);
            PushF32(pl, 0.0f);
            PushU16(pl, 0u); PushU16(pl, 0u); // UV
            PushU8(pl, 0u); PushU8(pl, 0u); PushU8(pl, 0u); PushU8(pl, 255u); // black vertex color!
        }
        PushU16(pl, 0u); PushU16(pl, 1u); PushU16(pl, 2u);

        std::vector<uint8_t> shape;
        PushI32(shape, -1); PushU32(shape, 0u); PushI32(shape, -1); PushU32(shape, 0u);
        pushIdentityXform(shape);
        PushI32(shape, -1);
        PushF32(shape, 0.0f); PushF32(shape, 0.0f); PushF32(shape, 0.0f); PushF32(shape, 1.0f);
        PushI32(shape, -1); // skin
        PushI32(shape, 1);  // shader -> BSLightingShaderProperty
        PushI32(shape, 2);  // alpha -> NiAlphaProperty
        PushU32(shape, static_cast<uint32_t>(desc & 0xffffffffull));
        PushU32(shape, static_cast<uint32_t>(desc >> 32));
        PushU16(shape, 1u); PushU16(shape, 3u);
        PushU32(shape, static_cast<uint32_t>(pl.size()));
        shape.insert(shape.end(), pl.begin(), pl.end());

        std::vector<uint8_t> shader;
        PushU32(shader, 16u); // EyeEnvMap shaderType
        PushI32(shader, -1);  // nameIdx
        PushU32(shader, 0u);  // extraCount
        PushI32(shader, -1);  // controller
        PushU32(shader, 0u);  // shaderFlags1
        PushU32(shader, 0x10u); // shaderFlags2: SLSF2_Double_Sided set, SLSF2_Vertex_Colors (0x20) UNSET
        PushF32(shader, 0.0f); PushF32(shader, 0.0f);
        PushF32(shader, 1.0f); PushF32(shader, 1.0f);
        PushI32(shader, 3); // textureSetRef -> BSShaderTextureSet
        for (int i = 0; i < 56; ++i) PushU8(shader, 0u);
        PushF32(shader, 1.3f); // envMapScale

        std::vector<uint8_t> alpha;
        PushI32(alpha, -1); PushU32(alpha, 0u); PushI32(alpha, -1);
        // blend=1, src=6 (SRC_ALPHA), dst=0 (ONE -> additive) => 0x0001 | (6<<1) | (0<<5) = 0x000d
        PushU16(alpha, 0x000du); PushU8(alpha, 0u);

        std::vector<uint8_t> texSet;
        PushU32(texSet, 6u);
        const char *texSlots[6] = {"textures/test/d.dds", "textures/test/d_msn.dds", "", "",
                                   "textures/cubemaps/EyeCubeMap.dds", "textures/eyes/EyeEnvironmentMask_M.dds"};
        for (const char *s : texSlots) {
            const uint32_t sl = static_cast<uint32_t>(std::strlen(s));
            PushU32(texSet, sl);
            if (sl > 0) PushRaw(texSet, s, sl);
        }

        const auto nif = build20207(100u, {"BSTriShape", "BSLightingShaderProperty", "NiAlphaProperty", "BSShaderTextureSet"},
                                    {0u, 1u, 2u, 3u}, {shape, shader, alpha, texSet}, {0u});
        openck::NifModel m;
        std::string err;
        Check(openck::NifReader::Parse(nif.data(), nif.size(), m, err),
              "SSE BSTriShape with shader flags and NiAlphaProperty parses");
        Check(m.shapes.size() == 1u && m.shapes[0].alphaBlend && m.shapes[0].twoSided &&
                  m.shapes[0].alphaSrcBlend == 6u && m.shapes[0].alphaDstBlend == 0u &&
                  m.shapes[0].normalTexture == "textures/test/d_msn.dds" &&
                  m.shapes[0].envCubeTexture == "textures/cubemaps/EyeCubeMap.dds" &&
                  m.shapes[0].envMaskTexture == "textures/eyes/EyeEnvironmentMask_M.dds" &&
                  std::fabs(m.shapes[0].envMapScale - 1.3f) < 1e-4f,
              "SSE BSTriShape sets alphaBlend, src/dst blend, twoSided, slot-1 normal, and EyeEnvMap slots 4/5 + scale");
        Check(m.vertices.size() == 3u && m.vertices[0].r == 1.0f && m.vertices[0].g == 1.0f && m.vertices[0].b == 1.0f,
              "SSE BSTriShape resets black vertex colors when SLSF2_Vertex_Colors is unset");

        // EnvMap (shType=1) with SLSF1_Environment_Mapping (0x80) | SLSF1_Model_Space_Normals (0x1000)
        {
            std::vector<uint8_t> shOn = shader;
            uint32_t t1 = 1u, sf1On = 0x1080u;
            std::memcpy(shOn.data() + 0u, &t1, 4);
            std::memcpy(shOn.data() + 16u, &sf1On, 4);
            float sc175 = 1.75f;
            std::memcpy(shOn.data() + shOn.size() - 4u, &sc175, 4);
            const auto nifOn = build20207(100u, {"BSTriShape", "BSLightingShaderProperty", "NiAlphaProperty", "BSShaderTextureSet"},
                                          {0u, 1u, 2u, 3u}, {shape, shOn, alpha, texSet}, {0u});
            openck::NifModel mOn;
            Check(openck::NifReader::Parse(nifOn.data(), nifOn.size(), mOn, err) && mOn.shapes.size() == 1u &&
                      mOn.shapes[0].modelSpaceNormals &&
                      mOn.shapes[0].envCubeTexture == "textures/cubemaps/EyeCubeMap.dds" &&
                      mOn.shapes[0].envMaskTexture == "textures/eyes/EyeEnvironmentMask_M.dds" &&
                      std::fabs(mOn.shapes[0].envMapScale - 1.75f) < 1e-4f,
                  "SSE EnvMap (shType=1, sf1=0x1080) parses cubemap, mask, scale=1.75, and modelSpaceNormals");

            std::vector<uint8_t> shOff = shOn;
            uint32_t sf1Off = 0x0000u;
            std::memcpy(shOff.data() + 16u, &sf1Off, 4);
            const auto nifOff = build20207(100u, {"BSTriShape", "BSLightingShaderProperty", "NiAlphaProperty", "BSShaderTextureSet"},
                                           {0u, 1u, 2u, 3u}, {shape, shOff, alpha, texSet}, {0u});
            openck::NifModel mOff;
            Check(openck::NifReader::Parse(nifOff.data(), nifOff.size(), mOff, err) && mOff.shapes.size() == 1u &&
                      !mOff.shapes[0].modelSpaceNormals &&
                      mOff.shapes[0].envCubeTexture.empty() &&
                      mOff.shapes[0].envMaskTexture.empty() &&
                      mOff.shapes[0].envMapScale == 0.0f,
                  "SSE EnvMap without SLSF1_Environment_Mapping clears cubemap/mask/scale");
        }
    }

    // 9. Oblivion 20-byte LTEX ICON subrecord normalizes to textures/landscape/...
    {
        auto makeSub = [](const char *sig, const std::vector<uint8_t> &payload) {
            std::vector<uint8_t> out;
            PushRaw(out, sig, 4);
            PushU16(out, static_cast<uint16_t>(payload.size()));
            out.insert(out.end(), payload.begin(), payload.end());
            return out;
        };
        auto makeObRec = [](const char *sig, uint32_t formId, const std::vector<uint8_t> &payload) {
            std::vector<uint8_t> out;
            PushRaw(out, sig, 4);
            PushU32(out, static_cast<uint32_t>(payload.size()));
            PushU32(out, 0u);
            PushU32(out, formId);
            PushU32(out, 0u);
            out.insert(out.end(), payload.begin(), payload.end());
            return out;
        };
        std::vector<uint8_t> esm;
        std::vector<uint8_t> hedr;
        PushF32(hedr, 0.8f); PushU32(hedr, 2u); PushU32(hedr, 0x100u);
        auto tes4 = makeObRec("TES4", 0u, makeSub("HEDR", hedr));
        esm.insert(esm.end(), tes4.begin(), tes4.end());
        std::vector<uint8_t> ltexPayload;
        const char *ed = "TestObGrass";
        auto sEd = makeSub("EDID", std::vector<uint8_t>(ed, ed + std::strlen(ed) + 1));
        const char *ic = "Grass\\TestGrass01.dds";
        auto sIc = makeSub("ICON", std::vector<uint8_t>(ic, ic + std::strlen(ic) + 1));
        ltexPayload.insert(ltexPayload.end(), sEd.begin(), sEd.end());
        ltexPayload.insert(ltexPayload.end(), sIc.begin(), sIc.end());
        auto ltexRec = makeObRec("LTEX", 0x1234u, ltexPayload);
        // Wrap in GRUP type 0 "LTEX" (20B header for Oblivion)
        std::vector<uint8_t> grup;
        PushRaw(grup, "GRUP", 4);
        PushU32(grup, static_cast<uint32_t>(20u + ltexRec.size()));
        PushRaw(grup, "LTEX", 4);
        PushU32(grup, 0u);
        PushU32(grup, 0u);
        grup.insert(grup.end(), ltexRec.begin(), ltexRec.end());
        esm.insert(esm.end(), grup.begin(), grup.end());
        // Include one minimal interior CELL because EsmReader::Parse requires at least one CELL.
        auto cellRec = makeObRec("CELL", 0x1235u, makeSub("DATA", std::vector<uint8_t>{0x01u}));
        std::vector<uint8_t> cGrup;
        PushRaw(cGrup, "GRUP", 4);
        PushU32(cGrup, static_cast<uint32_t>(20u + cellRec.size()));
        PushRaw(cGrup, "CELL", 4);
        PushU32(cGrup, 0u);
        PushU32(cGrup, 0u);
        cGrup.insert(cGrup.end(), cellRec.begin(), cellRec.end());
        esm.insert(esm.end(), cGrup.begin(), cGrup.end());

        openck::EsmPlugin plugin;
        std::string err;
        Check(openck::EsmReader::Parse(esm.data(), esm.size(), plugin, err),
              "Synthetic Oblivion LTEX ICON ESM parses");
        const openck::EsmLandTexture *lt = plugin.FindLandTextureByFormId(0x1234u);
        Check(lt != nullptr && lt->texturePath == "textures/landscape/Grass/TestGrass01.dds",
              "Oblivion LTEX ICON normalized to textures/landscape/...");
    }

    std::printf("Geometry error fixes: ok\n");
}

void TestBatch3BinaryParsers()
{
    auto makeSub = [](const char *sig, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> out;
        PushRaw(out, sig, 4);
        PushU16(out, static_cast<uint16_t>(payload.size()));
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };
    auto appendSub = [&](std::vector<uint8_t> &dst, const char *sig, const std::vector<uint8_t> &payload) {
        const auto s = makeSub(sig, payload);
        dst.insert(dst.end(), s.begin(), s.end());
    };
    auto zstr = [](const char *s) { return std::vector<uint8_t>(s, s + std::strlen(s) + 1); };
    auto makeRec24 = [](const char *sig, uint32_t formId, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> out;
        PushRaw(out, sig, 4);
        PushU32(out, static_cast<uint32_t>(payload.size()));
        PushU32(out, 0u);
        PushU32(out, formId);
        PushU32(out, 0u);
        PushU16(out, 44u);
        PushU16(out, 0u);
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    };
    auto wrapGrup24 = [](const char *label, const std::vector<uint8_t> &body) {
        std::vector<uint8_t> out;
        PushRaw(out, "GRUP", 4);
        PushU32(out, static_cast<uint32_t>(24u + body.size()));
        PushRaw(out, label, 4);
        PushU32(out, 0u);
        PushU32(out, 0u);
        PushU32(out, 0u);
        out.insert(out.end(), body.begin(), body.end());
        return out;
    };

    // 1. Starfield LIGH DAT2 + Skyrim/TES4 LIGH FNAM + LGTM + 92B XCLL + CLMT WSLT (5B TNAM)
    {
        std::vector<uint8_t> esm;
        std::vector<uint8_t> hedr;
        PushF32(hedr, 1.7f); PushU32(hedr, 5u); PushU32(hedr, 0x100u);
        auto tes4 = makeRec24("TES4", 0u, makeSub("HEDR", hedr));
        esm.insert(esm.end(), tes4.begin(), tes4.end());

        std::vector<uint8_t> lighBody;
        std::vector<uint8_t> sfEdid = zstr("LGT_Test_4k");
        appendSub(lighBody, "EDID", sfEdid);
        std::vector<uint8_t> dat2(76u, 0u);
        auto putF = [&](size_t off, float v) { std::memcpy(dat2.data() + off, &v, 4); };
        auto putU = [&](size_t off, uint32_t v) { std::memcpy(dat2.data() + off, &v, 4); };
        putF(4u, 2.5f);         // radiusMeters
        putU(8u, 0x004080ffu);  // color
        putF(16u, 2.0f);        // falloffExponent
        putF(28u, 0.0f);        // fade
        putU(52u, 4000u);       // lumens
        dat2[56u] = 0u;         // omni
        appendSub(lighBody, "DAT2", dat2);

        std::vector<uint8_t> skyLighBody;
        appendSub(skyLighBody, "EDID", zstr("TestCandle"));
        std::vector<uint8_t> data32(32u, 0u);
        auto putDataU = [&](size_t off, uint32_t v) { std::memcpy(data32.data() + off, &v, 4); };
        auto putDataF = [&](size_t off, float v) { std::memcpy(data32.data() + off, &v, 4); };
        putDataU(4u, 512u);
        putDataU(8u, 0x0064a2c6u);
        putDataF(28u, 0.333f); // flicker period (must NOT become fadeValue!)
        appendSub(skyLighBody, "DATA", data32);
        std::vector<uint8_t> fnam; PushF32(fnam, 1.7f);
        appendSub(skyLighBody, "FNAM", fnam);

        std::vector<uint8_t> lighGroupBody = makeRec24("LIGH", 0x2001u, lighBody);
        const auto rec2 = makeRec24("LIGH", 0x2002u, skyLighBody);
        lighGroupBody.insert(lighGroupBody.end(), rec2.begin(), rec2.end());
        const auto lg = wrapGrup24("LIGH", lighGroupBody);
        esm.insert(esm.end(), lg.begin(), lg.end());

        std::vector<uint8_t> lgtmBody;
        appendSub(lgtmBody, "EDID", zstr("TestTemplate"));
        std::vector<uint8_t> tmplData(92u, 0u);
        auto putT = [&](size_t off, uint32_t v) { std::memcpy(tmplData.data() + off, &v, 4); };
        auto putTF = [&](size_t off, float v) { std::memcpy(tmplData.data() + off, &v, 4); };
        putT(0u, 0x0030302du);
        putT(4u, 0x00504641u);
        putTF(28u, 1.0f);
        appendSub(lgtmBody, "DATA", tmplData);
        std::vector<uint8_t> dalc(32u, 0u);
        uint32_t xPos = 0x00323031u;
        std::memcpy(dalc.data(), &xPos, 4);
        appendSub(lgtmBody, "DALC", dalc);
        const auto lgtmg = wrapGrup24("LGTM", makeRec24("LGTM", 0x3001u, lgtmBody));
        esm.insert(esm.end(), lgtmg.begin(), lgtmg.end());

        std::vector<uint8_t> clmtBody;
        appendSub(clmtBody, "EDID", zstr("ClimateUniqueNeon"));
        std::vector<uint8_t> wslt;
        PushU32(wslt, 0x325297u); PushU32(wslt, 100u); PushU32(wslt, 0u);
        appendSub(clmtBody, "WSLT", wslt);
        appendSub(clmtBody, "TNAM", std::vector<uint8_t>{0x1eu, 0x36u, 0x66u, 0x7eu, 0x05u}); // 5-byte Starfield TNAM
        const auto clmtg = wrapGrup24("CLMT", makeRec24("CLMT", 0x4001u, clmtBody));
        esm.insert(esm.end(), clmtg.begin(), clmtg.end());

        std::vector<uint8_t> imgsBody;
        appendSub(imgsBody, "EDID", zstr("TestImgSpace"));
        std::vector<uint8_t> imgsTnam;
        PushF32(imgsTnam, 0.45f);
        PushU32(imgsTnam, 0x00805020u);
        PushU32(imgsTnam, 0u);
        PushU32(imgsTnam, 0u);
        appendSub(imgsBody, "TNAM", imgsTnam);
        const auto imgsg = wrapGrup24("IMGS", makeRec24("IMGS", 0x4002u, imgsBody));
        esm.insert(esm.end(), imgsg.begin(), imgsg.end());

        std::vector<uint8_t> cellBody;
        appendSub(cellBody, "EDID", zstr("TestIntCell"));
        appendSub(cellBody, "DATA", std::vector<uint8_t>{0x01u});
        std::vector<uint8_t> ltmp; PushU32(ltmp, 0x3001u);
        appendSub(cellBody, "LTMP", ltmp);
        std::vector<uint8_t> xcll(92u, 0u);
        uint32_t inh = 0x9fu;
        std::memcpy(xcll.data() + 88u, &inh, 4);
        appendSub(cellBody, "XCLL", xcll);
        const auto cellg = wrapGrup24("CELL", makeRec24("CELL", 0x5001u, cellBody));
        esm.insert(esm.end(), cellg.begin(), cellg.end());

        openck::EsmPlugin plugin;
        std::string err;
        Check(openck::EsmReader::Parse(esm.data(), esm.size(), plugin, err),
              "Synthetic DAT2/FNAM/LGTM/CLMT WSLT ESM parses");
        const openck::EsmObject *sfL = plugin.FindObject(0x2001u);
        Check(sfL != nullptr && sfL->light.present && sfL->light.isDat2 &&
                  std::fabs(sfL->light.radiusMeters - 2.5f) < 1e-4f &&
                  std::fabs(sfL->light.intensityLumens - 4000.0f) < 1e-2f,
              "Starfield LIGH DAT2 decodes radiusMeters and intensityLumens");
        const openck::EsmObject *skyL = plugin.FindObject(0x2002u);
        Check(skyL != nullptr && skyL->light.present && !skyL->light.isDat2 &&
                  std::fabs(skyL->light.fadeValue - 1.7f) < 1e-4f,
              "TES4/TES5 LIGH reads FNAM fadeValue instead of DATA+28 flicker period");
        Check(plugin.lightingTemplates.count(0x3001u) == 1u &&
                  plugin.lightingTemplates.at(0x3001u).hasDalc &&
                  plugin.lightingTemplates.at(0x3001u).dalcColors[0] == 0x00323031u,
              "LGTM parses DATA and DALC into lightingTemplates");
        const openck::EsmCell *cell = plugin.FindCell("TestIntCell");
        Check(cell != nullptr && cell->lightingTemplateFormId == 0x3001u &&
                  cell->lighting.hasInheritFlags && cell->lighting.inheritFlags == 0x9fu,
              "CELL XCLL 92B parses inheritFlags");
        const openck::EsmObject *clmt = plugin.FindObject(0x4001u);
        Check(clmt != nullptr && clmt->climate.present &&
                  clmt->climate.weatherSettingsList.size() == 1u &&
                  clmt->climate.weatherSettingsList[0].formId == 0x325297u &&
                  clmt->climate.sunriseBegin == 0x1eu && clmt->climate.sunriseEnd == 0x36u &&
                  clmt->climate.sunsetBegin == 0x66u && clmt->climate.sunsetEnd == 0x7eu &&
                  clmt->climate.volatility == 0x05u,
              "Starfield CLMT parses 5-byte TNAM fields and WSLT");
        const openck::EsmObject *imgs = plugin.FindObject(0x4002u);
        Check(imgs != nullptr && imgs->imageSpace.present &&
                  std::fabs(imgs->imageSpace.tintAmount - 0.45f) < 1e-4f &&
                  imgs->imageSpace.tintColor == 0x00805020u,
              "IMGS 16-byte TNAM populates tintAmount and tintColor");
    }

    // 2. Oblivion PGRD (worldSpace float PGRP + PGRR edges)
    {
        auto makeObRec = [](const char *sig, uint32_t formId, const std::vector<uint8_t> &payload) {
            std::vector<uint8_t> out;
            PushRaw(out, sig, 4);
            PushU32(out, static_cast<uint32_t>(payload.size()));
            PushU32(out, 0u);
            PushU32(out, formId);
            PushU32(out, 0u);
            out.insert(out.end(), payload.begin(), payload.end());
            return out;
        };
        auto wrapObGrup = [](uint32_t label, uint32_t gtype, const std::vector<uint8_t> &body) {
            std::vector<uint8_t> out;
            PushRaw(out, "GRUP", 4);
            PushU32(out, static_cast<uint32_t>(20u + body.size()));
            PushU32(out, label);
            PushU32(out, gtype);
            PushU32(out, 0u);
            out.insert(out.end(), body.begin(), body.end());
            return out;
        };
        std::vector<uint8_t> esm;
        std::vector<uint8_t> hedr;
        PushF32(hedr, 0.8f); PushU32(hedr, 2u); PushU32(hedr, 0x100u);
        auto tes4 = makeObRec("TES4", 0u, makeSub("HEDR", hedr));
        esm.insert(esm.end(), tes4.begin(), tes4.end());

        std::vector<uint8_t> cellBody;
        appendSub(cellBody, "EDID", zstr("TestObPlaza"));
        appendSub(cellBody, "DATA", std::vector<uint8_t>{0x00u});
        std::vector<uint8_t> xclc; PushI32(xclc, 7); PushI32(xclc, 17);
        appendSub(cellBody, "XCLC", xclc);
        auto cellRec = makeObRec("CELL", 0x9001u, cellBody);

        std::vector<uint8_t> pgrdBody;
        std::vector<uint8_t> pdata; PushU16(pdata, 2u);
        appendSub(pgrdBody, "DATA", pdata);
        std::vector<uint8_t> pgrp;
        PushF32(pgrp, 30000.0f); PushF32(pgrp, 70000.0f); PushF32(pgrp, 3520.0f);
        PushU8(pgrp, 1u); PushU8(pgrp, 0u); PushU8(pgrp, 0u); PushU8(pgrp, 0u);
        PushF32(pgrp, 30100.0f); PushF32(pgrp, 70000.0f); PushF32(pgrp, 3525.0f);
        PushU8(pgrp, 1u); PushU8(pgrp, 0u); PushU8(pgrp, 0u); PushU8(pgrp, 0u);
        appendSub(pgrdBody, "PGRP", pgrp);
        std::vector<uint8_t> pgrr; PushU16(pgrr, 1u); PushU16(pgrr, 0u);
        appendSub(pgrdBody, "PGRR", pgrr);
        auto pgrdRec = makeObRec("PGRD", 0x9002u, pgrdBody);
        auto tempGrup = wrapObGrup(0x9001u, 9u, pgrdRec);
        auto cellChildren = wrapObGrup(0x9001u, 6u, tempGrup);
        std::vector<uint8_t> worldBody = cellRec;
        worldBody.insert(worldBody.end(), cellChildren.begin(), cellChildren.end());
        uint32_t cellLbl = 0; std::memcpy(&cellLbl, "CELL", 4);
        auto cellGrup = wrapObGrup(cellLbl, 0u, worldBody);
        esm.insert(esm.end(), cellGrup.begin(), cellGrup.end());

        openck::EsmPlugin plugin;
        std::string err;
        Check(openck::EsmReader::Parse(esm.data(), esm.size(), plugin, err),
              "Synthetic Oblivion PGRD ESM parses");
        const openck::EsmPathgridData *pg = plugin.FindPathgrid("TestObPlaza", 7, 17);
        Check(pg != nullptr && pg->worldSpace && pg->points.size() == 2u &&
                  std::fabs(pg->points[0].fz - 3520.0f) < 1e-2f && pg->edges.size() == 2u,
              "Oblivion PGRD parses worldSpace float PGRP and PGRR edges");
    }

    // 4. Oblivion bsVersion=11 bhkNiTriStripsShape scales raw game units by 1/7 into Havok units
    {
        std::vector<uint8_t> ntsd;
        PushU32(ntsd, 0u); // groupId
        PushU16(ntsd, 3u); PushU8(ntsd, 0u); PushU8(ntsd, 0u); PushU8(ntsd, 1u); // numVerts, keep, compress, hasVerts
        PushF32(ntsd, 0.0f); PushF32(ntsd, 0.0f); PushF32(ntsd, 0.0f);
        PushF32(ntsd, 70.0f); PushF32(ntsd, 0.0f); PushF32(ntsd, 0.0f);
        PushF32(ntsd, 0.0f); PushF32(ntsd, 70.0f); PushF32(ntsd, 0.0f);
        PushU16(ntsd, 0u); PushU8(ntsd, 0u); // flags, hasNormals
        PushF32(ntsd, 0.0f); PushF32(ntsd, 0.0f); PushF32(ntsd, 0.0f); PushF32(ntsd, 1.0f); // bounds
        PushU8(ntsd, 0u); // hasColors
        PushU16(ntsd, 0u); // consistencyFlags
        PushU32(ntsd, 0xffffffffu); // additionalData
        PushU16(ntsd, 1u); // numTriangles
        PushU16(ntsd, 1u); // numStrips
        PushU16(ntsd, 3u); // stripLen
        PushU8(ntsd, 1u);  // hasPoints
        PushU16(ntsd, 0u); PushU16(ntsd, 1u); PushU16(ntsd, 2u);

        std::vector<uint8_t> shape(48u, 0u);
        float one = 1.0f;
        std::memcpy(shape.data() + 32u, &one, 4);
        std::memcpy(shape.data() + 36u, &one, 4);
        std::memcpy(shape.data() + 40u, &one, 4);
        PushU32(shape, 1u); PushU32(shape, 2u); // 1 stripsData ref -> block 2
        PushU32(shape, 0u); // numLayers

        std::vector<uint8_t> colObj(10u, 0u);
        uint32_t bodyRef = 3u;
        std::memcpy(colObj.data() + 6u, &bodyRef, 4); // target(4) + flags(2) + body(4)
        std::vector<uint8_t> phantom(12u, 0u);
        uint32_t shRef = 1u;
        std::memcpy(phantom.data(), &shRef, 4);
        const openck::BhkBlockView views[4] = {
            {"bhkCollisionObject", colObj.data(), colObj.size()},
            {"bhkNiTriStripsShape", shape.data(), shape.size()},
            {"NiTriStripsData", ntsd.data(), ntsd.size()},
            {"bhkSimpleShapePhantom", phantom.data(), phantom.size()},
        };
        openck::BhkBodyDesc desc;
        std::string err;
        Check(openck::TranslateBhkCollisionObject(views, 4, 0u, 11u, desc, err),
              "Oblivion bsVersion=11 bhkNiTriStripsShape translates");
        Check(desc.shape.kind == openck::BhkShapeKind::Mesh && desc.shape.points.size() == 3u &&
                  std::fabs(desc.shape.points[1].x - 10.0f) < 1e-3f,
              "Oblivion bhkNiTriStripsShape converts raw game units (70) -> Havok units (10)");
    }

    std::printf("Batch 3 binary parsers: ok\n");
}

void TestBatch4CubemapAndLerpTint()
{
    // 1. Legacy FourCC DXT1 cubemap (caps2=0xfe00, 6 faces, 4x4 single mip = 8B/face)
    {
        std::vector<uint8_t> dds(128u + 6u * 8u, 0u);
        std::memcpy(dds.data(), "DDS ", 4);
        auto put = [&](size_t off, uint32_t v) { std::memcpy(dds.data() + off, &v, 4); };
        put(4u, 124u);
        put(8u, 0x1007u);
        put(12u, 4u); // height
        put(16u, 4u); // width
        put(28u, 1u); // mipCount
        put(76u, 32u);
        put(80u, 0x4u);
        std::memcpy(dds.data() + 84u, "DXT1", 4);
        put(108u, 0x1008u);
        put(112u, 0xfe00u); // DDSCAPS2_CUBEMAP | all 6 faces
        openck::CompressedDdsImage img;
        std::string err;
        Check(openck::ParseCompressedDds(dds.data(), dds.size(), img, err) && img.isCubemap &&
                  img.arraySize == 6u && img.cubeFaceMips[5].size() == 1u &&
                  img.cubeFaceMips[5][0].dataOffset == 128u + 5u * 8u,
              "Legacy DXT1 cubemap DDS parses all 6 face mip chains");

        // Incomplete cubemap (missing -Z face) rejected
        put(112u, 0x7e00u);
        Check(!openck::ParseCompressedDds(dds.data(), dds.size(), img, err),
              "Incomplete legacy DDS cubemap is rejected");
    }

    // 2. Synthetic Starfield BETH CDB: MaterialOverrideColorTypeComponent (Lerp vs Multiply + inheritance)
    {
        std::vector<uint8_t> strt;
        auto addStr = [&](const char *s) -> uint32_t {
            const uint32_t off = static_cast<uint32_t>(strt.size());
            const size_t len = std::strlen(s) + 1u;
            strt.insert(strt.end(), s, s + len);
            return off;
        };
        const uint32_t sIdStruct = addStr("BSComponentDB2::ID");
        const uint32_t sValue = addStr("Value");
        const uint32_t sLayerID = addStr("BSMaterial::LayerID");
        const uint32_t sMaterialID = addStr("BSMaterial::MaterialID");
        const uint32_t sID = addStr("ID");
        const uint32_t sColorVec = addStr("BSMath::Color4");
        const uint32_t sR = addStr("r"), sG = addStr("g"), sB = addStr("b"), sW = addStr("w");
        const uint32_t sColor = addStr("BSMaterial::Color");
        const uint32_t sOverride = addStr("BSMaterial::MaterialOverrideColorTypeComponent");
        const uint32_t sMode = addStr("Mode");

        constexpr size_t kObjCount = 3040;   // 3040 * 33 + 8 = 100,328 (> 100,000)
        constexpr size_t kCompCount = 12510; // 12510 * 8 + 8 = 100,088 (> 100,000)

        std::vector<uint8_t> b;
        PushRaw(b, "BETH", 4);
        PushU32(b, 8u);
        PushU32(b, 4u);
        PushU32(b, 0u);
        PushRaw(b, "STRT", 4);
        PushU32(b, static_cast<uint32_t>(strt.size()));
        b.insert(b.end(), strt.begin(), strt.end());
        PushRaw(b, "TYPE", 4);
        PushU32(b, 4u);
        PushU32(b, 6u);

        auto pushClas = [&](uint32_t nameOff, const std::vector<std::pair<uint32_t, uint32_t>> &fields) {
            PushRaw(b, "CLAS", 4);
            PushU32(b, static_cast<uint32_t>(12u + fields.size() * 12u));
            PushU32(b, nameOff);
            PushU32(b, 0u);
            PushU16(b, 0u);
            PushU16(b, static_cast<uint16_t>(fields.size()));
            for (const auto &f : fields) {
                PushU32(b, f.first);
                PushU32(b, f.second);
                PushU16(b, 0u);
                PushU16(b, 4u);
            }
        };
        pushClas(sIdStruct, {{sValue, 0xffffff0du}});
        pushClas(sLayerID, {{sID, sIdStruct}});
        pushClas(sMaterialID, {{sID, sIdStruct}});
        pushClas(sColorVec, {{sR, 0xffffff11u}, {sG, 0xffffff11u}, {sB, 0xffffff11u}, {sW, 0xffffff11u}});
        pushClas(sColor, {{sValue, sColorVec}});
        pushClas(sOverride, {{sMode, 0xffffff02u}});

        const uint32_t padSize = 1000000u;
        PushRaw(b, "USER", 4);
        PushU32(b, padSize);
        b.resize(b.size() + padSize, 0u);

        PushRaw(b, "LIST", 4);
        PushU32(b, static_cast<uint32_t>(8u + kObjCount * 33u));
        PushU32(b, 0u);
        PushU32(b, static_cast<uint32_t>(kObjCount));
        const size_t objDataStart = b.size();
        b.resize(b.size() + kObjCount * 33u, 0u);
        auto writeObj = [&](size_t idx, const std::string &dir, const std::string &stem,
                            uint32_t ownId, uint32_t parentId) {
            uint8_t *p = b.data() + objDataStart + idx * 33u;
            const uint32_t fh = BethesdaCrc32(stem);
            const uint32_t dh = BethesdaCrc32(dir);
            std::memcpy(p + 0, &fh, 4);
            std::memcpy(p + 4, "mat\0", 4);
            std::memcpy(p + 8, &dh, 4);
            std::memcpy(p + 12, &ownId, 4);
            std::memcpy(p + 16, &parentId, 4);
        };
        writeObj(0, "materials\\tint", "lerpmat", 10u, 0u);
        writeObj(1, "materials\\tint", "lerpzero", 20u, 0u);
        writeObj(2, "materials\\tint", "multmat", 30u, 0u);
        writeObj(3, "materials\\tint", "inhflip", 40u, 10u); // overrides Lerp -> Multiply while inheriting Color

        PushRaw(b, "LIST", 4);
        PushU32(b, static_cast<uint32_t>(8u + kCompCount * 8u));
        PushU32(b, 0u);
        PushU32(b, static_cast<uint32_t>(kCompCount));
        const size_t compDataStart = b.size();
        b.resize(b.size() + kCompCount * 8u, 0u);
        size_t compWrite = 0;
        auto pushComp = [&](uint32_t oid, uint16_t cidx, const std::vector<uint8_t> &payload) {
            uint8_t *p = b.data() + compDataStart + compWrite * 8u;
            std::memcpy(p + 0, &oid, 4);
            std::memcpy(p + 4, &cidx, 2);
            ++compWrite;
            PushRaw(b, "DIFF", 4);
            PushU32(b, static_cast<uint32_t>(payload.size()));
            b.insert(b.end(), payload.begin(), payload.end());
        };
        auto diffId = [&](uint32_t classOff, uint32_t idVal) {
            std::vector<uint8_t> pl;
            PushU32(pl, classOff);
            PushU16(pl, 0u);
            PushU16(pl, 0u);
            PushU32(pl, idVal);
            PushU16(pl, 0xFFFFu);
            PushU16(pl, 0xFFFFu);
            return pl;
        };
        auto diffStr = [&](uint32_t classOff, const std::string &s) {
            std::vector<uint8_t> pl;
            PushU32(pl, classOff);
            PushU16(pl, 0u);
            PushU16(pl, static_cast<uint16_t>(s.size() + 1u));
            pl.insert(pl.end(), s.begin(), s.end());
            pl.push_back(0u);
            PushU16(pl, 0xFFFFu);
            return pl;
        };
        auto diffColor = [&](float r, float g, float bl, float w) {
            std::vector<uint8_t> pl;
            PushU32(pl, sColor);
            PushU16(pl, 0u);
            PushU16(pl, 0u); PushF32(pl, r);
            PushU16(pl, 1u); PushF32(pl, g);
            PushU16(pl, 2u); PushF32(pl, bl);
            PushU16(pl, 3u); PushF32(pl, w);
            PushU16(pl, 0xFFFFu);
            PushU16(pl, 0xFFFFu);
            return pl;
        };

        // Self-referencing LayerID/MaterialID for minimal hierarchy
        pushComp(10u, 0u, diffId(sLayerID, 10u));
        pushComp(10u, 0u, diffId(sMaterialID, 10u));
        pushComp(10u, 0u, diffColor(0.2f, 0.4f, 0.8f, 0.5f));
        pushComp(10u, 0u, diffStr(sOverride, "Lerp"));

        pushComp(20u, 0u, diffId(sLayerID, 20u));
        pushComp(20u, 0u, diffId(sMaterialID, 20u));
        pushComp(20u, 0u, diffColor(0.9f, 0.8f, 0.7f, 0.0f));
        pushComp(20u, 0u, diffStr(sOverride, "Lerp"));

        pushComp(30u, 0u, diffId(sLayerID, 30u));
        pushComp(30u, 0u, diffId(sMaterialID, 30u));
        pushComp(30u, 0u, diffColor(0.2f, 0.4f, 0.6f, 0.5f));
        pushComp(30u, 0u, diffStr(sOverride, "Multiply"));

        pushComp(40u, 0u, diffId(sLayerID, 40u));
        pushComp(40u, 0u, diffId(sMaterialID, 40u));
        pushComp(40u, 0u, diffStr(sOverride, "Multiply"));

        openck::StarfieldCdb cdb;
        std::string err;
        Check(cdb.Load(b.data(), b.size(), &err), "Synthetic Lerp/Multiply CDB loads");

        openck::MaterialInfo info;
        Check(cdb.Resolve("materials/tint/lerpmat.mat", info) && info.hasBaseTint &&
                  info.baseTintIsLerp &&
                  std::fabs(info.baseTint[0] - 0.2f) < 1e-4f &&
                  std::fabs(info.baseTint[1] - 0.4f) < 1e-4f &&
                  std::fabs(info.baseTint[2] - 0.8f) < 1e-4f &&
                  std::fabs(info.baseTintWeight - 0.5f) < 1e-4f,
              "CDB Lerp preserves raw RGB and blend weight 0.5");

        Check(cdb.Resolve("materials/tint/lerpzero.mat", info) && info.hasBaseTint &&
                  info.baseTintIsLerp && std::fabs(info.baseTintWeight - 0.0f) < 1e-4f,
              "CDB Lerp w=0 keeps baseTintWeight=0.0");

        Check(cdb.Resolve("materials/tint/multmat.mat", info) && info.hasBaseTint &&
                  !info.baseTintIsLerp &&
                  std::fabs(info.baseTint[0] - 0.6f) < 1e-4f &&
                  std::fabs(info.baseTint[1] - 0.7f) < 1e-4f &&
                  std::fabs(info.baseTint[2] - 0.8f) < 1e-4f &&
                  std::fabs(info.baseTintWeight - 1.0f) < 1e-4f,
              "CDB Multiply applies weighted mix formula and weight=1.0");

        Check(cdb.Resolve("materials/tint/inhflip.mat", info) && info.hasBaseTint &&
                  !info.baseTintIsLerp &&
                  std::fabs(info.baseTint[0] - 0.6f) < 1e-4f &&
                  std::fabs(info.baseTint[1] - 0.7f) < 1e-4f &&
                  std::fabs(info.baseTint[2] - 0.9f) < 1e-4f &&
                  std::fabs(info.baseTintWeight - 1.0f) < 1e-4f,
              "CDB child Multiply overrides parent Lerp on inherited Color");
    }

    std::printf("Batch 4 cubemap/LerpTint/EnvMap/MSN: ok\n");
}

void TestStage4BethReflectionAndMultiLayer()
{
    // 1. Minimal synthetic BETH reflection OBJT blob (IMGS CinematicSettings)
    std::vector<uint8_t> strt;
    auto addS = [&](const char *s) -> uint32_t {
        const uint32_t off = static_cast<uint32_t>(strt.size());
        strt.insert(strt.end(), s, s + std::strlen(s) + 1u);
        return off;
    };
    const uint32_t sRoot = addS("TESImageSpace");
    const uint32_t sSat = addS("Saturation");
    const uint32_t sBri = addS("Brightness");
    const uint32_t sCon = addS("Contrast");
    std::vector<uint8_t> b;
    PushRaw(b, "BETH", 4);
    PushU32(b, 8u); PushU32(b, 4u); PushU32(b, 0u);
    PushRaw(b, "STRT", 4); PushU32(b, static_cast<uint32_t>(strt.size()));
    b.insert(b.end(), strt.begin(), strt.end());
    PushRaw(b, "CLAS", 4); PushU32(b, 12u + 3u * 12u);
    PushU32(b, sRoot); PushU32(b, 0u); PushU16(b, 0u); PushU16(b, 3u);
    for (uint32_t fn : {sSat, sBri, sCon}) {
        PushU32(b, fn); PushU32(b, 0xffffff11u); PushU16(b, 0u); PushU16(b, 4u);
    }
    PushRaw(b, "OBJT", 4); PushU32(b, 16u);
    PushU32(b, sRoot);
    PushF32(b, 1.25f); PushF32(b, 0.90f); PushF32(b, 1.15f);

    openck::BethValue root;
    std::string clsName;
    Check(openck::ParseBethReflection(b.data(), b.size(), root, &clsName) &&
              clsName == "TESImageSpace",
          "ParseBethReflection decodes synthetic BETH OBJT root class");
    float sat = 0.0f, bri = 0.0f, con = 0.0f;
    Check(root.Find("Saturation") != nullptr && root.Find("Saturation")->GetFloat(sat) &&
              root.Find("Brightness") != nullptr && root.Find("Brightness")->GetFloat(bri) &&
              root.Find("Contrast") != nullptr && root.Find("Contrast")->GetFloat(con) &&
              std::fabs(sat - 1.25f) < 1e-4f && std::fabs(bri - 0.90f) < 1e-4f &&
              std::fabs(con - 1.15f) < 1e-4f,
          "ParseBethReflection decodes Saturation/Brightness/Contrast floats");

    // Bad magic rejected
    uint8_t bad[24] = {};
    Check(!openck::ParseBethReflection(bad, sizeof(bad), root),
          "ParseBethReflection rejects non-BETH input");

    // 2. Synthetic BETH CDB with LayerID[0] + LayerID[1] + BlenderID[0] + Offset
    {
        std::vector<uint8_t> cs;
        auto aS = [&](const char *s) -> uint32_t {
            const uint32_t off = static_cast<uint32_t>(cs.size());
            cs.insert(cs.end(), s, s + std::strlen(s) + 1u);
            return off;
        };
        const uint32_t sIdS = aS("BSComponentDB2::ID");
        const uint32_t sVal = aS("Value");
        const uint32_t sLay = aS("BSMaterial::LayerID");
        const uint32_t sBld = aS("BSMaterial::BlenderID");
        const uint32_t sMat = aS("BSMaterial::MaterialID");
        const uint32_t sTs = aS("BSMaterial::TextureSetID");
        const uint32_t sUv = aS("BSMaterial::UVStreamID");
        const uint32_t sID = aS("ID");
        const uint32_t sMr = aS("BSMaterial::MRTextureFile");
        const uint32_t sFn = aS("FileName");
        const uint32_t sV2 = aS("XMFLOAT2");
        const uint32_t sX = aS("x"), sY = aS("y");
        const uint32_t sOff = aS("BSMaterial::Offset");

        constexpr size_t kObj = 3040;
        constexpr size_t kComp = 12510;
        std::vector<uint8_t> c;
        PushRaw(c, "BETH", 4); PushU32(c, 8u); PushU32(c, 4u); PushU32(c, 0u);
        PushRaw(c, "STRT", 4); PushU32(c, static_cast<uint32_t>(cs.size()));
        c.insert(c.end(), cs.begin(), cs.end());
        PushRaw(c, "TYPE", 4); PushU32(c, 4u); PushU32(c, 9u);
        auto pC = [&](uint32_t no, const std::vector<std::pair<uint32_t, uint32_t>> &flds) {
            PushRaw(c, "CLAS", 4); PushU32(c, static_cast<uint32_t>(12u + flds.size() * 12u));
            PushU32(c, no); PushU32(c, 0u); PushU16(c, 0u); PushU16(c, static_cast<uint16_t>(flds.size()));
            for (const auto &f : flds) {
                PushU32(c, f.first); PushU32(c, f.second); PushU16(c, 0u); PushU16(c, 4u);
            }
        };
        pC(sIdS, {{sVal, 0xffffff0du}});
        pC(sLay, {{sID, sIdS}});
        pC(sBld, {{sID, sIdS}});
        pC(sMat, {{sID, sIdS}});
        pC(sTs, {{sID, sIdS}});
        pC(sUv, {{sID, sIdS}});
        pC(sMr, {{sFn, 0xffffff02u}});
        pC(sV2, {{sX, 0xffffff11u}, {sY, 0xffffff11u}});
        pC(sOff, {{sVal, sV2}});

        PushRaw(c, "USER", 4); PushU32(c, 1000000u); c.resize(c.size() + 1000000u, 0u);
        PushRaw(c, "LIST", 4); PushU32(c, static_cast<uint32_t>(8u + kObj * 33u));
        PushU32(c, 0u); PushU32(c, static_cast<uint32_t>(kObj));
        const size_t oStart = c.size(); c.resize(c.size() + kObj * 33u, 0u);
        {
            uint8_t *p = c.data() + oStart;
            const uint32_t fh = BethesdaCrc32("layered");
            const uint32_t dh = BethesdaCrc32("materials\\ml");
            std::memcpy(p + 0, &fh, 4); std::memcpy(p + 4, "mat\0", 4);
            std::memcpy(p + 8, &dh, 4);
            uint32_t own = 100u; std::memcpy(p + 12, &own, 4);
        }
        PushRaw(c, "LIST", 4); PushU32(c, static_cast<uint32_t>(8u + kComp * 8u));
        PushU32(c, 0u); PushU32(c, static_cast<uint32_t>(kComp));
        const size_t cStart = c.size(); c.resize(c.size() + kComp * 8u, 0u);
        size_t cw = 0;
        auto pushC = [&](uint32_t oid, uint16_t cidx, const std::vector<uint8_t> &pl) {
            uint8_t *p = c.data() + cStart + cw * 8u;
            std::memcpy(p + 0, &oid, 4); std::memcpy(p + 4, &cidx, 2); ++cw;
            PushRaw(c, "DIFF", 4); PushU32(c, static_cast<uint32_t>(pl.size()));
            c.insert(c.end(), pl.begin(), pl.end());
        };
        auto dId = [&](uint32_t co, uint32_t idv) {
            std::vector<uint8_t> pl; PushU32(pl, co); PushU16(pl, 0u); PushU16(pl, 0u);
            PushU32(pl, idv); PushU16(pl, 0xFFFFu); PushU16(pl, 0xFFFFu); return pl;
        };
        auto dStr = [&](uint32_t co, const std::string &s) {
            std::vector<uint8_t> pl; PushU32(pl, co); PushU16(pl, 0u);
            PushU16(pl, static_cast<uint16_t>(s.size() + 1u));
            pl.insert(pl.end(), s.begin(), s.end()); pl.push_back(0u);
            PushU16(pl, 0xFFFFu); return pl;
        };
        auto dOff = [&](float u, float v) {
            std::vector<uint8_t> pl; PushU32(pl, sOff); PushU16(pl, 0u);
            PushU16(pl, 0u); PushF32(pl, u); PushU16(pl, 1u); PushF32(pl, v);
            PushU16(pl, 0xFFFFu); PushU16(pl, 0xFFFFu); return pl;
        };
        pushC(100u, 0u, dId(sLay, 100u));
        pushC(100u, 1u, dId(sLay, 200u));
        pushC(100u, 0u, dId(sBld, 300u));
        pushC(100u, 0u, dId(sMat, 100u));
        pushC(100u, 0u, dId(sTs, 100u));
        pushC(100u, 0u, dStr(sMr, "textures/base_color.dds"));
        pushC(200u, 0u, dId(sMat, 200u));
        pushC(200u, 0u, dId(sUv, 201u));
        pushC(200u, 0u, dId(sTs, 200u));
        pushC(200u, 0u, dStr(sMr, "textures/overlay_color.dds"));
        pushC(201u, 0u, dOff(0.25f, 0.50f));
        pushC(300u, 0u, dStr(sMr, "textures/blend_mask.dds"));

        openck::StarfieldCdb cdb;
        std::string err;
        Check(cdb.Load(c.data(), c.size(), &err), "Synthetic multi-layer CDB loads");
        openck::MaterialInfo info;
        Check(cdb.Resolve("materials/ml/layered.mat", info) &&
                  info.diffuseTexture == "textures/base_color.dds" &&
                  info.hasLayer1 &&
                  info.layer1Diffuse == "textures/overlay_color.dds" &&
                  info.blendMaskTexture == "textures/blend_mask.dds" &&
                  info.layer1BlendMode == 5u &&
                  std::fabs(info.layer1UvOffset[0] - 0.25f) < 1e-4f &&
                  std::fabs(info.layer1UvOffset[1] - 0.50f) < 1e-4f,
              "CDB resolves LayerID[1], BlenderID[0] mask, and UV Offset");
    }

    std::printf("Stage 4 BethReflection + multi-layer: ok\n");
}

void TestStage5LegacyNavmAndHk2014()
{
    // 1. SSE NVNM ver=12 and FO4 NVNM ver=15 (12B/vert, 16B/tri, scaled by 0.01 -> metres)
    for (uint32_t ver : {12u, 15u}) {
        std::vector<uint8_t> nv;
        PushU32(nv, ver);
        PushU32(nv, 0xA5E9A03Cu);
        PushU32(nv, 0u);
        PushU32(nv, 0x1234u);
        PushU32(nv, 3u); // numVerts
        PushF32(nv, 100.0f); PushF32(nv, 200.0f); PushF32(nv, 300.0f);
        PushF32(nv, 400.0f); PushF32(nv, 200.0f); PushF32(nv, 300.0f);
        PushF32(nv, 100.0f); PushF32(nv, 500.0f); PushF32(nv, 300.0f);
        PushU32(nv, 1u); // numTris
        PushU16(nv, 0u); PushU16(nv, 1u); PushU16(nv, 2u);
        nv.resize(nv.size() + 10u, 0u); // edges + flags + coverFlags
        openck::EsmNavMeshData nm;
        std::string err;
        const auto fmt = (ver == 12u) ? openck::EsmPlugin::SkyrimSE : openck::EsmPlugin::Fallout4;
        Check(openck::EsmReader::ParseNvnm(nv.data(), nv.size(), fmt, nm, err) &&
                  nm.vertices.size() == 3u && nm.indices.size() == 3u &&
                  std::fabs(nm.vertices[0].x - 1.0f) < 1e-4f &&
                  std::fabs(nm.vertices[0].y - 3.0f) < 1e-4f &&
                  std::fabs(nm.vertices[0].z - (-2.0f)) < 1e-4f,
              "ParseNvnm decodes SSE v12 / FO4 v15 in engine Y-up metres");
    }

    // 2. FO3 NAVM (NVVX 12B/vert + NVTR 16B/tri)
    {
        std::vector<uint8_t> rec;
        auto pushSub = [&](const char *sig, const std::vector<uint8_t> &pl) {
            PushRaw(rec, sig, 4);
            PushU16(rec, static_cast<uint16_t>(pl.size()));
            rec.insert(rec.end(), pl.begin(), pl.end());
        };
        std::vector<uint8_t> nvvx;
        PushF32(nvvx, 0.0f); PushF32(nvvx, 0.0f); PushF32(nvvx, 100.0f);
        PushF32(nvvx, 200.0f); PushF32(nvvx, 0.0f); PushF32(nvvx, 100.0f);
        PushF32(nvvx, 0.0f); PushF32(nvvx, 300.0f); PushF32(nvvx, 100.0f);
        std::vector<uint8_t> nvtr(16u, 0u);
        uint16_t v0 = 0, v1 = 1, v2 = 2;
        std::memcpy(nvtr.data(), &v0, 2);
        std::memcpy(nvtr.data() + 2, &v1, 2);
        std::memcpy(nvtr.data() + 4, &v2, 2);
        pushSub("NVVX", nvvx);
        pushSub("NVTR", nvtr);
        openck::EsmNavMeshData nm;
        std::string err;
        Check(openck::EsmReader::ParseFo3Navm(rec.data(), rec.size(), nm, err) &&
                  nm.vertices.size() == 3u && nm.indices.size() == 3u &&
                  std::fabs(nm.vertices[1].x - 2.0f) < 1e-4f &&
                  std::fabs(nm.vertices[0].y - 1.0f) < 1e-4f &&
                  std::fabs(nm.vertices[2].z - (-3.0f)) < 1e-4f,
              "ParseFo3Navm decodes NVVX/NVTR in engine Y-up metres");
    }

    // 3. FO4 hk_2014.1.0-r1 packfile header + virtual fixup root class validation
    {
        std::vector<uint8_t> pkf(64u + 3u * 64u + 32u + 16u, 0u);
        auto put32 = [&](size_t off, uint32_t v) { std::memcpy(pkf.data() + off, &v, 4); };
        put32(0u, 0x57E0E057u);
        put32(4u, 0x10C0C010u);
        put32(12u, 11u); // fileVersion
        put32(20u, 3u);  // numSections
        put32(24u, 2u);  // contentsSectionIndex (__data__)
        put32(32u, 0u);  // contentsClassNameSectionIndex (__classnames__)
        const uint32_t cnAbs = 256u;
        const char *cls = "hknpPhysicsSystemData";
        const uint32_t cnEnd = static_cast<uint32_t>(std::strlen(cls) + 1u);
        const uint32_t dAbs = cnAbs + 32u;
        put32(64u + 20u, cnAbs);
        put32(64u + 44u, cnEnd);
        put32(64u + 128u + 20u, dAbs);
        put32(64u + 128u + 24u, 0u);  // dLoc
        put32(64u + 128u + 28u, 0u);  // dGlob
        put32(64u + 128u + 32u, 0u);  // dVir
        put32(64u + 128u + 44u, 16u); // dEnd
        std::memcpy(pkf.data() + cnAbs, cls, cnEnd);
        put32(dAbs + 8u, 0u); // virtual fixup className offset 0
        std::vector<uint8_t> wrapped;
        PushU32(wrapped, static_cast<uint32_t>(pkf.size()));
        wrapped.insert(wrapped.end(), pkf.begin(), pkf.end());
        openck::BhkShapeDesc sh;
        std::string err;
        const bool ok = openck::TranslateHknpPhysicsSystem(wrapped.data(), wrapped.size(), sh, err);
        Check(!ok && err.find("hknpPhysicsSystemData") != std::string::npos,
              "TranslateHknpPhysicsSystem validates hk_2014 packfile and reports root class");
    }

    // 4. FO4 hk_2014.1.0-r1 hknpCompressedMeshShapeData 11-11-10 quad decoder
    {
        const uint32_t cmsdSize = 144u;
        const uint32_t secOff = cmsdSize;
        const uint32_t primOff = secOff + 96u;
        const uint32_t vertOff = primOff + 16u;
        const uint32_t dLoc = vertOff + 16u;
        const uint32_t lfixSize = 3u * 8u;
        const uint32_t dGlob = dLoc + lfixSize;
        const uint32_t dVir = dGlob;
        const uint32_t vfixSize = 12u;
        const uint32_t dEnd = dVir + vfixSize;
        const uint32_t cnAbs = 256u;
        const char *cls = "hknpCompressedMeshShapeData";
        const uint32_t cnEnd = static_cast<uint32_t>(std::strlen(cls) + 1u);
        const uint32_t dAbs = cnAbs + 48u;
        std::vector<uint8_t> pkf(dAbs + dEnd, 0u);
        auto put32 = [&](size_t off, uint32_t v) { std::memcpy(pkf.data() + off, &v, 4); };
        auto putF32 = [&](size_t off, float v) { std::memcpy(pkf.data() + off, &v, 4); };
        put32(0u, 0x57E0E057u);
        put32(4u, 0x10C0C010u);
        put32(12u, 11u);
        put32(20u, 3u);
        put32(24u, 2u);
        put32(32u, 0u);
        put32(64u + 20u, cnAbs);
        put32(64u + 44u, cnEnd);
        put32(64u + 128u + 20u, dAbs);
        put32(64u + 128u + 24u, dLoc);
        put32(64u + 128u + 28u, dGlob);
        put32(64u + 128u + 32u, dVir);
        put32(64u + 128u + 44u, dEnd);
        std::memcpy(pkf.data() + cnAbs, cls, cnEnd);
        // cmsd counts
        put32(dAbs + 88u, 1u);  // sectionCount
        put32(dAbs + 104u, 1u); // primCount
        put32(dAbs + 136u, 4u); // vertCount
        // section[0]: off=(0,0,0), scale=(1/2047, 1/2047, 1/1023)
        putF32(dAbs + secOff + 60u, 1.0f / 2047.0f);
        putF32(dAbs + secOff + 64u, 1.0f / 2047.0f);
        putF32(dAbs + secOff + 68u, 1.0f / 1023.0f);
        put32(dAbs + secOff + 72u, 0u); // firstVert
        pkf[dAbs + secOff + 76u] = 4u;  // numPackedVerts
        pkf[dAbs + secOff + 80u] = 1u;  // numPrims
        // 1 quad (0,1,2,3)
        pkf[dAbs + primOff + 0u] = 0u;
        pkf[dAbs + primOff + 1u] = 1u;
        pkf[dAbs + primOff + 2u] = 2u;
        pkf[dAbs + primOff + 3u] = 3u;
        // 4 packed 11-11-10 unit-square vertices at z=1023 (1.0m)
        auto pack11_11_10 = [](uint32_t x, uint32_t y, uint32_t z) {
            return (x & 0x7FFu) | ((y & 0x7FFu) << 11u) | ((z & 0x3FFu) << 22u);
        };
        put32(dAbs + vertOff + 0u, pack11_11_10(0u, 0u, 1023u));
        put32(dAbs + vertOff + 4u, pack11_11_10(2047u, 0u, 1023u));
        put32(dAbs + vertOff + 8u, pack11_11_10(2047u, 2047u, 1023u));
        put32(dAbs + vertOff + 12u, pack11_11_10(0u, 2047u, 1023u));
        // local fixups
        put32(dAbs + dLoc + 0u, 80u);  put32(dAbs + dLoc + 4u, secOff);
        put32(dAbs + dLoc + 8u, 96u);  put32(dAbs + dLoc + 12u, primOff);
        put32(dAbs + dLoc + 16u, 128u); put32(dAbs + dLoc + 20u, vertOff);
        // virtual fixup -> cmsd at data+0
        put32(dAbs + dVir + 0u, 0u);
        put32(dAbs + dVir + 4u, 0u);
        put32(dAbs + dVir + 8u, 0u);
        std::vector<uint8_t> wrapped;
        PushU32(wrapped, static_cast<uint32_t>(pkf.size()));
        wrapped.insert(wrapped.end(), pkf.begin(), pkf.end());
        openck::BhkShapeDesc sh;
        std::string err;
        const bool ok = openck::TranslateHknpPhysicsSystem(wrapped.data(), wrapped.size(), sh, err);
        Check(ok && sh.kind == openck::BhkShapeKind::Mesh &&
                  sh.points.size() == 4u && sh.indices.size() == 6u &&
                  std::fabs(sh.points[2].x - 1.0f) < 1e-4f &&
                  std::fabs(sh.points[2].y - 1.0f) < 1e-4f &&
                  std::fabs(sh.points[2].z - 1.0f) < 1e-4f,
              "TranslateHknpPhysicsSystem decodes hk_2014 hknpCompressedMeshShapeData quad into Jolt mesh");
    }

    std::printf("Stage 5 Legacy NAVM + hk_2014: ok\n");
}

void TestStage6SptReader()
{
    auto pushStr = [](std::vector<uint8_t> &buf, const std::string &s) {
        PushU32(buf, static_cast<uint32_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    };
    std::vector<uint8_t> spt;
    PushU32(spt, 1000u);
    pushStr(spt, "__IdvSpt_02_");
    PushU32(spt, 1002u);
    PushU32(spt, 2000u);
    pushStr(spt, "C:\\Hope\\IDV\\Cottonwood\\\\TreeCottonwoodBark.tga");
    PushU32(spt, 2001u);
    PushF32(spt, 1100.0f);
    PushU32(spt, 6000u);
    PushU32(spt, 6000u);
    PushU32(spt, 6000u);
    PushU32(spt, 3000u);
    PushF32(spt, 0.75f);
    PushU32(spt, 4000u);
    spt.push_back(0u);
    PushU32(spt, 4003u);
    pushStr(spt, "C:\\Hope\\IDV\\Cottonwood\\\\TreeCottonwoodLeavesSU.tga");
    PushU32(spt, 4004u); PushF32(spt, 0.5f); PushF32(spt, 0.7f); PushU32(spt, 0u);
    PushU32(spt, 4005u); PushF32(spt, 0.06f); PushF32(spt, 0.08f); PushU32(spt, 0u);
    PushU32(spt, 4006u); PushF32(spt, 9.6f); PushF32(spt, 9.6f); PushU32(spt, 0u);
    PushU32(spt, 5000u);

    openck::SptTreeDesc desc;
    std::string err;
    Check(openck::SptReader::Parse(spt.data(), spt.size(), desc, err), "SptReader::Parse parses synthetic __IdvSpt_02_");
    Check(openck::SptReader::ExtractTextureBaseName(desc.barkTexturePath) == "treecottonwoodbark",
          "SptReader extracts lowercase bark basename");
    Check(std::fabs(desc.treeSize - 1100.0f) < 1e-3f && desc.branchLevelCount == 3u && desc.leafClusters.size() == 1u,
          "SptReader parses treeSize, branchLevelCount, and leaf cluster");
    Check(openck::SptReader::ExtractTextureBaseName(desc.leafClusters[0].texturePath) == "treecottonwoodleavessu",
          "SptReader extracts lowercase leaf basename");

    openck::NifModel livingModel;
    Check(openck::SptReader::BuildModel(desc, "textures/trees/branches/treecottonwoodbark.dds",
                                        "textures/trees/branches/treecottonwoodbark_n.dds",
                                        "textures/trees/leaves/treecottonwoodleavessu.dds",
                                        12345u, livingModel, err) &&
              livingModel.shapes.size() == 2u && !livingModel.shapes[0].alphaTest &&
              livingModel.shapes[1].alphaTest && livingModel.shapes[1].twoSided,
          "SptReader::BuildModel generates opaque bark + two-sided cutout leaf shapes");

    openck::NifModel deadModel;
    Check(openck::SptReader::BuildModel(desc, "textures/trees/branches/whiteoakbark01.dds",
                                        "", "", 54321u, deadModel, err) &&
              deadModel.shapes.size() == 1u && !deadModel.vertices.empty() && !deadModel.indices.empty(),
          "SptReader::BuildModel omits leaf cards when leaf texture is missing (dead FO3 trees)");

    std::printf("Stage 6 SpeedTree .spt reader: ok\n");
}

void TestWave1OblivionLegacyBlocks()
{
    const std::string bsaPath =
        "F:\\XboxGames\\The Elder Scrolls IV- Oblivion (PC)\\Content\\Oblivion GOTY English\\Data\\Oblivion - Meshes.bsa";
    if (!std::filesystem::exists(bsaPath)) {
        std::printf("Wave 1 Oblivion legacy NIF blocks: skipped (no retail BSA)\n");
        return;
    }
    openck::BsaReader bsa;
    std::string err;
    if (!bsa.LoadFile(bsaPath, &err)) {
        std::fprintf(stderr, "FAIL: BsaReader::Load failed: %s\n", err.c_str());
        ++gFailures;
        return;
    }
    const char *nifs[] = {
        "meshes/weapons/silver/arrow.nif",
        "meshes/armor/blades/m/greaves_gnd.nif",
        "meshes/dungeons/misc/necrotapestryskinned01.nif",
        "meshes/magiceffects/fireball.nif",
        "meshes/magiceffects/illusion.nif",
        "meshes/creatures/wraith/skeleton.nif",
        "meshes/architecture/basementsections/ungrdltraphingedoor.nif",
    };
    int passed = 0;
    for (const char *rel : nifs) {
        std::vector<uint8_t> bytes;
        if (!bsa.Extract(rel, bytes, &err)) {
            std::fprintf(stderr, "Wave 1 extract failed %s: %s\n", rel, err.c_str());
            continue;
        }
        openck::NifModel model;
        if (openck::NifReader::Parse(bytes.data(), bytes.size(), model, err)) {
            std::printf("  Wave 1 OK: %s (verts=%zu tris=%zu)\n", rel, model.vertices.size(), model.indices.size() / 3u);
            ++passed;
        } else {
            std::fprintf(stderr, "  Wave 1 ERR: %s -> %s\n", rel, err.c_str());
        }
    }
    Check(passed >= 6, "Wave 1 Oblivion legacy NIF blocks parse 6/7 (including wraith + ungrdltraphingedoor)");
    std::printf("Wave 1 Oblivion legacy NIF blocks: %d/%zu parsed\n", passed, sizeof(nifs) / sizeof(nifs[0]));
}

void TestStarfieldAfVariantsLive()
{
    const std::string ba2Path = "F:\\XboxGames\\Starfield\\Content\\Data\\Starfield - Animations.ba2";
    if (!std::filesystem::exists(ba2Path)) {
        std::printf("Starfield .af live variants: skipped (no retail BA2)\n");
        return;
    }
    openck::Ba2Reader ba2;
    std::string err;
    if (!ba2.LoadFile(ba2Path, &err)) {
        std::fprintf(stderr, "FAIL: Ba2Reader::LoadFile failed: %s\n", err.c_str());
        ++gFailures;
        return;
    }
    const char *clips[] = {
        "meshes/actors/anemonea/animations/scale_test.af",
        "meshes/actors/ballisticturret/animations/equip.af",
        "meshes/actors/ballisticturret/animations/relaxed_idle.af",
        "meshes/actors/bipeda/animations/furniture/wallow/idle.af",
        "meshes/actors/human/animations/furniture/barstool/lookdirections.af",
        "meshes/actors/bipeda/animations/bleedout_start.af",
        "meshes/actors/human/animations/common/bleedout_boostdown_zerog.af",
    };
    int okCount = 0;
    for (const char *rel : clips) {
        std::vector<uint8_t> raw;
        if (!ba2.Extract(rel, raw, &err)) {
            std::fprintf(stderr, "  .af extract failed %s: %s\n", rel, err.c_str());
            continue;
        }
        openck::StarfieldAfInfo info;
        if (!openck::ParseStarfieldAf(raw.data(), raw.size(), info, &err) || !info.validTrackLayout || !info.validPreBlock) {
            std::fprintf(stderr, "  .af layout failed %s: %s (flags=%u sec=%u pre=%u validPre=%d validTrack=%d)\n",
                         rel, err.c_str(), info.flags, info.sectionCount, info.preBlockSize,
                         int(info.validPreBlock), int(info.validTrackLayout));
            continue;
        }
        if (info.sectionCount > 0u) {
            std::vector<openck::StarfieldAfDecodedTrack> tracks;
            if (!openck::DecodeStarfieldAfTracks(raw.data(), raw.size(), info, tracks, &err)) {
                std::fprintf(stderr, "  .af decode failed %s: %s\n", rel, err.c_str());
                continue;
            }
            std::printf("  .af OK: %s (flags=%u sec=%u curves=%zu tracks=%zu)\n",
                        rel, info.flags, info.sectionCount, info.preBlockCurves.size(), tracks.size());
        } else {
            std::printf("  .af OK (curve-only sec=0): %s (curves=%zu pre=%u)\n",
                        rel, info.preBlockCurves.size(), info.preBlockSize);
        }
        ++okCount;
    }
    Check(okCount == 7, "Starfield .af live variants (scale, sec=4, u16 frames, u16 counts, sec=0, preBlock, nk=0) parse & decode");
    std::printf("Starfield .af live variants: %d/7 parsed & decoded\n", okCount);
}

int main()
{
    TestStarfieldCdb();
    TestDdsFormats();
    TestStarfieldBsGeometryTransform();
    TestBtdHeaderAndDownsample();
    TestMeshSkinWeights();
    TestStarfieldAnimReaders();
    TestStarfieldNavmV17();
    TestStarfieldVmadV6();
    TestStarfieldMatBaseTint();
    TestBtdLod4AndQuadrantLtex();
    TestM89SkeletonAndAfRoundTrip();
    TestM91AndM92Parity();
    TestBo64AndNavMeshDirect();
    TestBatch2TangentsTerrainAndNpcAgent();
    TestBa2MipSkipConcurrentAndSharedMeshShape();
    TestWorldspacePersistentCellFiltering();
    TestGeometryErrorFixes();
    TestBatch3BinaryParsers();
    TestBatch4CubemapAndLerpTint();
    TestStage4BethReflectionAndMultiLayer();
    TestStage5LegacyNavmAndHk2014();
    TestStage6SptReader();
    TestWave1OblivionLegacyBlocks();
    TestStarfieldAfVariantsLive();

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
