// Standalone M18 test (no QtTest): Skyrim SE NIF bsVersion 100 (BSFadeNode/BSTriShape),
// DX10 BC5/BC7 DDS handling, and conditional live RiverwoodSleepingGiantInn smoke.
#include "io/BsaReader.hpp"
#include "io/EsmReader.hpp"
#include "io/NifReader.hpp"
#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <array>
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
    void ExportString(const std::string &s)
    {
        U8(static_cast<uint8_t>(s.size() + 1));
        Str(s);
        U8(0);
    }
    void SizedString(const std::string &s)
    {
        U32(static_cast<uint32_t>(s.size()));
        Str(s);
    }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

uint16_t HalfBits(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xffu) - 127 + 15;
    uint32_t mantissa = bits & 0x7fffffu;
    if (((bits >> 23) & 0xffu) == 0)
        return static_cast<uint16_t>(sign);
    if (exponent <= 0)
        return static_cast<uint16_t>(sign);
    if (exponent >= 31)
        return static_cast<uint16_t>(sign | 0x7c00u);
    return static_cast<uint16_t>(sign | (uint32_t(exponent) << 10) | (mantissa >> 13));
}

struct VertexDesc {
    uint32_t stride = 0;
    uint64_t desc = 0;
};

VertexDesc MakeVertexDesc(uint32_t attrs, bool tangent)
{
    VertexDesc vd;
    uint32_t offsetDwords = 4u; // position + tangent-x/unused-w occupy the first 16 bytes
    uint32_t uvOff = 0, normOff = 0, tangentOff = 0, colorOff = 0;
    if ((attrs & 0x2u) != 0)
        uvOff = offsetDwords++;
    if ((attrs & 0x8u) != 0)
        normOff = offsetDwords++;
    if (tangent) {
        tangentOff = offsetDwords++;
    }
    if ((attrs & 0x20u) != 0)
        colorOff = offsetDwords++;
    vd.stride = offsetDwords * 4u;
    uint64_t desc = offsetDwords & 0xfu;
    desc |= uint64_t(uvOff) << 8;
    desc |= uint64_t(normOff) << 16;
    desc |= uint64_t(tangentOff) << 20;
    desc |= uint64_t(colorOff) << 24;
    desc |= uint64_t(attrs) << 44;
    vd.desc = desc;
    return vd;
}

void AppendVec3(Bytes &out, float x, float y, float z)
{
    out.F32(x);
    out.F32(y);
    out.F32(z);
}

void AppendHalf2(Bytes &out, float u, float v)
{
    out.U16(HalfBits(u));
    out.U16(HalfBits(v));
}

Bytes MakeShapePayload(uint32_t nameIndex, int32_t shaderRef, const VertexDesc &vd, uint16_t numTriangles,
                       uint16_t numVertices, const Bytes &vertexBytes, const Bytes &indexBytes, const Bytes &trailing)
{
    Bytes p;
    p.U32(nameIndex);
    p.U32(0); // extra data list count
    p.I32(-1); // controller
    p.U32(0x0008000eu);
    AppendVec3(p, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 9; ++i)
        p.F32((i % 4) == 0 ? 1.0f : 0.0f);
    p.F32(1.0f);
    p.I32(-1); // collision object
    p.Zeros(16); // bounding sphere
    p.I32(-1); // skin
    p.I32(shaderRef);
    p.I32(-1); // alpha property
    p.U64(vd.desc);
    p.U16(numTriangles);
    p.U16(numVertices);
    p.U32(static_cast<uint32_t>(vertexBytes.b.size() + indexBytes.b.size()));
    p.Append(vertexBytes);
    p.Append(indexBytes);
    p.Append(trailing);
    return p;
}

Bytes BuildSyntheticSkyrimNif()
{
    const std::string strings[] = {"M18Root", "ShapeOne", "ShapeTwo", "ShapeThree"};

    // Shape 1: full layout with tangents, half-float UVs, packed normals and byte colors.
    const VertexDesc vd1 = MakeVertexDesc(0x3bu, true);
    Bytes v1;
    {
        const float pos[3][3] = {{10, 20, 30}, {40, 20, 30}, {10, 50, 30}};
        const float uv[3][2] = {{0.5f, 0.25f}, {1.0f, 0.25f}, {0.5f, 1.0f}};
        for (int i = 0; i < 3; ++i) {
            AppendVec3(v1, pos[i][0], pos[i][1], pos[i][2]);
            v1.F32(0.0f); // bitangent X
            AppendHalf2(v1, uv[i][0], uv[i][1]);
            v1.U8(127);
            v1.U8(0);
            v1.U8(0);
            v1.U8(0); // bitangent Y
            v1.U8(0);
            v1.U8(0);
            v1.U8(0);
            v1.U8(0); // tangent + bitangent Z
            v1.U8(i == 0 ? 255 : 0);
            v1.U8(i == 0 ? 128 : 255);
            v1.U8(0);
            v1.U8(255);
        }
    }
    Bytes i1;
    i1.U16(0);
    i1.U16(1);
    i1.U16(2);
    Bytes trail1;
    trail1.U32(0); // particle data size
    const Bytes shape1 = MakeShapePayload(1, 4, vd1, 1, 3, v1, i1, trail1);

    // Shape 2: BSSubIndexTriShape base layout without tangents + trailing segment bytes.
    const VertexDesc vd2 = MakeVertexDesc(0x2bu, false);
    Bytes v2;
    {
        const float pos[3][3] = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}};
        for (int i = 0; i < 3; ++i) {
            AppendVec3(v2, pos[i][0], pos[i][1], pos[i][2]);
            v2.F32(0.0f); // unused W
            AppendHalf2(v2, 0.5f, 0.5f);
            v2.U8(0);
            v2.U8(0);
            v2.U8(127);
            v2.U8(0); // bitangent Y
            v2.U8(0);
            v2.U8(255);
            v2.U8(0);
            v2.U8(255);
        }
    }
    Bytes i2 = i1;
    Bytes trail2;
    trail2.U32(1); // BSSubIndexTriShape segment count (ignored)
    trail2.Zeros(12);
    const Bytes shape2 = MakeShapePayload(2, 6, vd2, 1, 3, v2, i2, trail2);

    // Shape 3: position-only vertexDesc, no shader; normals derive from triangles.
    const VertexDesc vd3 = MakeVertexDesc(0x1u, false);
    Bytes v3;
    {
        const float pos[3][3] = {{0, 0, 0}, {10, 0, 0}, {0, 0, 10}};
        for (int i = 0; i < 3; ++i) {
            AppendVec3(v3, pos[i][0], pos[i][1], pos[i][2]);
            v3.F32(0.0f); // unused W
        }
    }
    Bytes i3;
    i3.U16(0);
    i3.U16(1);
    i3.U16(2);
    Bytes trail3;
    trail3.U32(0);
    const Bytes shape3 = MakeShapePayload(3, -1, vd3, 1, 3, v3, i3, trail3);

    Bytes node;
    node.U32(0); // root name index
    node.U32(0); // extra data list count
    node.I32(-1); // controller
    node.U32(0x0008000eu);
    AppendVec3(node, 100.0f, 200.0f, 300.0f);
    for (int i = 0; i < 9; ++i)
        node.F32((i % 4) == 0 ? 1.0f : 0.0f);
    node.F32(2.0f); // uniform scale
    node.I32(-1); // collision object
    node.U32(3);  // children
    node.I32(1);
    node.I32(2);
    node.I32(3);
    node.U32(0); // effects

    Bytes lighting;
    lighting.U32(0); // shader type
    lighting.I32(-1); // name
    lighting.U32(0); // extra data list
    lighting.I32(-1); // controller
    lighting.U32(0x80400003u);
    lighting.U32(0x00000021u);
    lighting.F32(0.0f);
    lighting.F32(0.0f);
    lighting.F32(1.0f);
    lighting.F32(1.0f);
    lighting.I32(5); // BSShaderTextureSet block
    lighting.Zeros(56);

    Bytes texSet;
    texSet.U32(2);
    texSet.SizedString(std::string("textures\\test\\synthetic.dds") + '\0');
    texSet.SizedString(std::string("textures\\test\\synthetic_n.dds") + '\0');

    Bytes effect;
    effect.I32(-1); // name
    effect.U32(0); // extra data list
    effect.I32(-1); // controller
    effect.U32(0x80000008u);
    effect.U32(0x21u);
    effect.F32(0.0f);
    effect.F32(0.0f);
    effect.F32(1.0f);
    effect.F32(1.0f);
    effect.SizedString(std::string("textures\\test\\effect.dds") + '\0');
    effect.Zeros(40);

    const char *blockTypes[] = {"BSFadeNode",       "BSTriShape",          "BSSubIndexTriShape",
                                "BSMeshLODTriShape", "BSLightingShaderProperty", "BSShaderTextureSet",
                                "BSEffectShaderProperty"};
    const Bytes payloads[] = {node, shape1, shape2, shape3, lighting, texSet, effect};
    const uint16_t typeIndices[] = {0, 1, 2, 3, 4, 5, 6};

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.2.0.7\n");
    out.U32(0x14020007u);
    out.U8(1);
    out.U32(12);
    out.U32(7);
    out.U32(100);
    out.ExportString("OpenCK");
    out.ExportString("");
    out.ExportString("");
    out.U16(7);
    for (const char *type : blockTypes)
        out.SizedString(type);
    for (uint16_t index : typeIndices)
        out.U16(index);
    for (const Bytes &payload : payloads)
        out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(4);
    out.U32(16);
    for (const std::string &s : strings)
        out.SizedString(s);
    out.U32(0); // groups
    for (const Bytes &payload : payloads)
        out.Append(payload);
    out.U32(1);
    out.I32(0);
    return out;
}

void TestSyntheticSkyrimNif()
{
    const Bytes nif = BuildSyntheticSkyrimNif();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(nif.b.data(), nif.b.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M18 synthetic NIF error: %s\n", error.c_str());
    CHECK(model.nifVersion == 0x14020007u);
    CHECK(model.bsVersion == 100u);
    CHECK(model.blockCount == 7);
    CHECK(model.rootName == "M18Root");
    CHECK(model.shapeCount == 3);
    CHECK(model.vertexCount == 9);
    CHECK(model.triangleCount == 3);
    CHECK(model.vertices.size() == 9);
    CHECK(model.indices.size() == 9);
    CHECK(model.shapes.size() == 3);
    if (model.shapes.size() == 3) {
        CHECK(model.shapes[0].name == "ShapeOne");
        CHECK(model.shapes[0].diffuseTexture == "textures\\test\\synthetic.dds");
        CHECK(model.shapes[0].indexCount == 3);
        CHECK(model.shapes[1].name == "ShapeTwo");
        CHECK(model.shapes[1].diffuseTexture == "textures\\test\\effect.dds");
        CHECK(model.shapes[1].indexCount == 3);
        CHECK(model.shapes[2].name == "ShapeThree");
        CHECK(model.shapes[2].diffuseTexture.empty());
        CHECK(model.shapes[2].indexCount == 3);
    }
    if (model.vertices.size() >= 3) {
        const NifVertex &v0 = model.vertices[0];
        CHECK_NEAR(v0.px, 1.2, 1e-4);
        CHECK_NEAR(v0.py, 3.6, 1e-4);
        CHECK_NEAR(v0.pz, -2.4, 1e-4);
        CHECK_NEAR(v0.nx, 1.0, 1e-3);
        CHECK_NEAR(v0.ny, 0.0, 1e-3);
        CHECK_NEAR(v0.nz, 0.0, 1e-3);
        CHECK_NEAR(v0.u, 0.5, 1e-3);
        CHECK_NEAR(v0.v, 0.25, 1e-3);
        CHECK_NEAR(v0.r, 1.0, 1e-3);
        CHECK_NEAR(v0.g, 128.0 / 255.0, 1e-3);
        CHECK_NEAR(v0.b, 0.0, 1e-3);
        CHECK_NEAR(v0.a, 1.0, 1e-3);
    }
    if (model.vertices.size() >= 7) {
        const NifVertex &v2 = model.vertices[6];
        const float nlen = std::sqrt(v2.nx * v2.nx + v2.ny * v2.ny + v2.nz * v2.nz);
        CHECK(nlen > 0.9f && nlen < 1.1f);
    }

    NifModel bad;
    error.clear();
    CHECK(!NifReader::Parse(nif.b.data(), 20, bad, error));
    CHECK(!error.empty());

    Bytes wrongVersion = nif;
    // Header: version line + u32 version + endian + userVersion + blockCount + bsVersion.
    const size_t bsOffset = wrongVersion.b.size() - 0; // locate by parsing the fixed prefix
    (void)bsOffset;
    size_t pos = 0;
    while (pos < wrongVersion.b.size() && wrongVersion.b[pos] != '\n')
        ++pos;
    pos += 1 + 4 + 1 + 4 + 4;
    wrongVersion.b[pos] = 101;
    wrongVersion.b[pos + 1] = 0;
    wrongVersion.b[pos + 2] = 0;
    wrongVersion.b[pos + 3] = 0;
    error.clear();
    CHECK(!NifReader::Parse(wrongVersion.b.data(), wrongVersion.b.size(), bad, error));
    CHECK(error.find("bsVersion") != std::string::npos);

    std::printf("M18 synthetic NIF: bsVersion=100 blocks=7 shapes=3 verts=9 tris=3 "
                "halfUV/fullPos/color/normal=ok lighting+textureSet=ok effectFallback=ok trailingIgnored=ok\n");
}

Bytes BuildDx10Dds(uint32_t dxgiFormat, const Bytes &payload)
{
    Bytes out;
    out.Str("DDS ");
    out.U32(124);
    out.U32(0x00081007u);
    out.U32(4); // height
    out.U32(4); // width
    out.U32(0);
    out.U32(0);
    out.U32(1);
    out.Zeros(44);
    out.U32(32);          // pixel format size
    out.U32(0x4u);        // DDPF_FOURCC
    out.U32(0x30315844u); // "DX10"
    out.Zeros(20);
    out.Zeros(20);
    out.U32(dxgiFormat);
    out.U32(3); // texture2d
    out.U32(0);
    out.U32(1);
    out.U32(0);
    out.Append(payload);
    return out;
}

void TestDdsDx10Formats()
{
    Bytes bc5;
    bc5.U8(0);
    bc5.U8(255);
    bc5.Zeros(6);
    bc5.U8(255);
    bc5.U8(0);
    bc5.Zeros(6);
    RgbaImage image;
    std::string error;
    const Bytes bc5Dds = BuildDx10Dds(83u, bc5);
    CHECK(DecodeDds(bc5Dds.b.data(), bc5Dds.b.size(), image, error));
    CHECK(image.width == 4 && image.height == 4);
    CHECK(image.pixels.size() == 64);
    if (image.pixels.size() == 64) {
        CHECK(image.pixels[0] == 0);
        CHECK(image.pixels[1] == 255);
        CHECK(image.pixels[2] == 0);
        CHECK(image.pixels[3] == 255);
    }

    Bytes bc7Payload;
    bc7Payload.Zeros(16);
    const Bytes bc7Dds = BuildDx10Dds(98u, bc7Payload);
    error.clear();
    CHECK(!DecodeDds(bc7Dds.b.data(), bc7Dds.b.size(), image, error));
    CHECK(error.find("BC7") != std::string::npos);

    std::printf("M18 DDS: BC5 decode=(0,255,0,255) BC7=cleanly rejected\n");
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

void TestLiveSkyrimCell()
{
    const std::filesystem::path esmPath = FindSkyrimEsm();
    if (esmPath.empty()) {
        std::printf("Skyrim M18 smoke: skipped (no local Skyrim.esm found)\n");
        return;
    }
    PhysicsWorld::InitializeJolt();
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "RiverwoodSleepingGiantInn");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "Skyrim M18 load error: %s\n", error.c_str());
        } else {
            CHECK(world.esm.format == EsmPlugin::Tes4Tes5);
            CHECK(world.cell.editorId == "RiverwoodSleepingGiantInn");
            CHECK(!world.cell.exterior);
            CHECK(!world.bsaArchives.empty());
            CHECK(world.models.size() > 50);
            CHECK(world.esmRefCount > 400);
            CHECK(world.resolvedRefCount > 300);
            CHECK(world.resolvedRefCount + world.skippedRefCount == world.esmRefCount);
            CHECK(world.skippedRefCount > 0 && world.skippedRefCount < 100);
            CHECK(world.modelErrors.empty());
            CHECK(world.staticBodies > 100);
            CHECK(world.dynamicBodies > 0);
            size_t vertices = 0, triangles = 0, bhkInstances = 0;
            for (const GameModel &model : world.models) {
                vertices += model.nif.vertices.size();
                triangles += model.nif.indices.size() / 3u;
            }
            for (const GameInstance &inst : world.cell.instances) {
                if (inst.bhkCollision)
                    ++bhkInstances;
            }
            CHECK(vertices > 50000);
            CHECK(triangles > 50000);
            CHECK(bhkInstances > 100);

            error.clear();
            CHECK(VerifyCellPlayer(world, error));
            if (!error.empty())
                std::fprintf(stderr, "Skyrim M18 verify error: %s\n", error.c_str());
            const CharacterState st = world.physics.GetCharacterState(world.player);
            CHECK(st.onGround);

            int decodedTextures = 0;
            int skippedTextures = 0;
            for (const GameModel &model : world.models) {
                for (const NifShape &shape : model.nif.shapes) {
                    if (shape.diffuseTexture.empty())
                        continue;
                    if (decodedTextures >= 3)
                        break;
                    std::vector<uint8_t> bytes;
                    bool found = false;
                    for (const BsaReader &archive : world.bsaArchives) {
                        if (archive.Extract(shape.diffuseTexture, bytes, nullptr)) {
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                        continue;
                    RgbaImage image;
                    std::string texError;
                    if (DecodeTextureMemory(bytes.data(), bytes.size(), image, texError) && !image.pixels.empty())
                        ++decodedTextures;
                    else
                        ++skippedTextures;
                }
                if (decodedTextures >= 3)
                    break;
            }
            CHECK(decodedTextures >= 1);
            const double ws = WorkingSetMb();
            CHECK(ws > 0.0);
            std::printf("Skyrim M18 smoke: cell='%s' models=%zu verts=%zu tris=%zu bhk_instances=%zu static=%zu dynamic=%zu "
                        "refs=%zu resolved=%zu skipped=%zu modelErrors=%zu textures=%d skippedTex=%d grounded=1 "
                        "working_set_mb=%.1f\n",
                        world.cell.editorId.c_str(), world.models.size(), vertices, triangles, bhkInstances,
                        world.staticBodies, world.dynamicBodies, world.esmRefCount, world.resolvedRefCount,
                        world.skippedRefCount, world.modelErrors.size(), decodedTextures, skippedTextures, ws);
        }
    }
    PhysicsWorld::ShutdownJolt();
}

} // namespace

int main()
{
    TestSyntheticSkyrimNif();
    TestDdsDx10Formats();
    TestLiveSkyrimCell();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
