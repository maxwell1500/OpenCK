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
                       uint16_t numVertices, const Bytes &vertexBytes, const Bytes &indexBytes, const Bytes &trailing,
                       int32_t skinRef = -1)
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
    p.I32(skinRef);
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

Bytes MakeBhkBoxShape(float hx, float hy, float hz)
{
    Bytes b;
    b.U32(0);      // material
    b.F32(0.05f);  // radius
    b.Zeros(8);    // unused_01
    b.F32(hx);
    b.F32(hy);
    b.F32(hz);
    b.F32(0.0f);   // unused_float
    return b;
}

Bytes MakeBhkRigidBodyT2010(uint32_t shapeRef, uint8_t layer)
{
    Bytes b;
    b.U32(shapeRef);
    b.U32(uint32_t(layer));
    b.Zeros(4);
    b.U8(1); // broad_phase_type = entity
    b.Zeros(3);
    b.U32(0);
    b.U32(0);
    b.U32(0x80000000u);
    b.U8(1); // response
    b.U8(0);
    b.U16(0xffffu);
    b.Zeros(4);
    b.U32(uint32_t(layer));
    b.Zeros(4);
    b.U32(0);
    b.U8(1);
    b.U8(0);
    b.U16(0xffffu);
    for (int i = 0; i < 4; ++i)
        b.F32(0.0f); // translation
    b.F32(0.0f);
    b.F32(0.0f);
    b.F32(0.0f);
    b.F32(1.0f); // identity rotation
    for (int i = 0; i < 4; ++i)
        b.F32(0.0f); // linear velocity
    for (int i = 0; i < 4; ++i)
        b.F32(0.0f); // angular velocity
    for (int i = 0; i < 12; ++i)
        b.F32((i % 4) == 0 ? 1.0f : 0.0f); // inertia tensor
    for (int i = 0; i < 4; ++i)
        b.F32(0.0f); // center
    b.F32(0.0f);   // mass
    b.F32(0.1f);   // linear damping
    b.F32(0.05f);  // angular damping
    b.F32(1.0f);   // time factor
    b.F32(1.0f);   // gravity factor
    b.F32(0.5f);   // friction
    b.F32(0.0f);   // rolling friction multiplier
    b.F32(0.4f);   // restitution
    b.F32(104.4f);
    b.F32(31.57f);
    b.F32(0.15f);
    b.U8(7);       // static motion
    b.U8(1);
    b.U8(1);
    b.U8(1);
    b.U8(0);
    b.U8(0);
    b.U8(3);
    b.U8(0);
    b.Zeros(12);
    b.U32(0);      // num_constraints
    b.U16(0);      // body_flags
    return b;
}

Bytes BuildSyntheticSkyrimNif()
{
    const std::string strings[] = {"M18Root", "ShapeOne", "ShapeTwo", "ShapeThree", "ColliderNode", "ShapeLod"};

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
    node.U32(5);  // children
    node.I32(1);
    node.I32(2);
    node.I32(3);
    node.I32(7);
    node.I32(11);
    node.U32(0); // effects

    // Child collider node: 90-degree rotation about game Z; its collision object must follow it.
    Bytes colliderNode;
    colliderNode.U32(4); // name index "ColliderNode"
    colliderNode.U32(0); // extra data list count
    colliderNode.I32(-1); // controller
    colliderNode.U32(0x0008000eu);
    AppendVec3(colliderNode, 0.0f, 0.0f, 0.0f);
    const float colliderRot[9] = {0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    for (float v : colliderRot)
        colliderNode.F32(v);
    colliderNode.F32(1.0f); // scale
    colliderNode.I32(10);   // bhkCollisionObject block
    colliderNode.U32(0); // children
    colliderNode.U32(0); // effects

    const Bytes boxShape = MakeBhkBoxShape(10.0f, 20.0f, 30.0f);
    const Bytes rigidBody = MakeBhkRigidBodyT2010(8, 1);
    Bytes collisionObject;
    collisionObject.U32(0); // target
    collisionObject.U16(1); // flags
    collisionObject.U32(9); // bhkRigidBodyT block

    // Legacy NiTriShapeData + BSLODTriShape (the shape type used by Skyrim flora LOD).
    Bytes lodData;
    lodData.I32(0); // group id
    lodData.U16(3); // vertices
    lodData.U8(0);  // keep flags
    lodData.U8(0);  // compress flags
    lodData.U8(1);  // has vertices
    AppendVec3(lodData, 0.0f, 0.0f, 0.0f);
    AppendVec3(lodData, 10.0f, 0.0f, 0.0f);
    AppendVec3(lodData, 0.0f, 0.0f, 10.0f);
    lodData.U16(0); // BSData flags (no tangents, no UV set)
    lodData.U32(0); // material CRC
    lodData.U8(0);  // has normals (derived from triangles)
    for (int i = 0; i < 4; ++i)
        lodData.F32(0.0f); // bounding sphere
    lodData.U8(0); // has colors
    lodData.U16(0); // consistency flags
    lodData.I32(-1); // additional data
    lodData.U16(1); // triangles
    lodData.U32(3); // triangle points
    lodData.U8(1);  // has triangles
    lodData.U16(0);
    lodData.U16(1);
    lodData.U16(2);
    lodData.U16(0); // match groups

    Bytes lodShape;
    lodShape.U32(5); // name index "ShapeLod"
    lodShape.U32(0);
    lodShape.I32(-1);
    lodShape.U32(0x0008000eu);
    AppendVec3(lodShape, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 9; ++i)
        lodShape.F32((i % 4) == 0 ? 1.0f : 0.0f);
    lodShape.F32(1.0f); // scale
    lodShape.I32(-1);   // collision object
    lodShape.I32(12);   // NiTriShapeData block
    lodShape.I32(-1);   // skin
    lodShape.U32(0);    // materials
    lodShape.I32(-1);   // active material
    lodShape.U8(0);     // material needs update
    lodShape.I32(-1);   // shader
    lodShape.I32(-1);   // alpha property
    lodShape.U32(0);    // BSLODTriShape Level 0..2 sizes
    lodShape.U32(0);
    lodShape.U32(0);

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
                                "BSEffectShaderProperty", "NiNode", "bhkBoxShape", "bhkRigidBodyT",
                                "bhkCollisionObject", "BSLODTriShape", "NiTriShapeData"};
    const Bytes payloads[] = {node, shape1, shape2, shape3, lighting, texSet, effect,
                              colliderNode, boxShape, rigidBody, collisionObject, lodShape, lodData};
    const uint16_t typeIndices[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

    Bytes out;
    out.Str("Gamebryo File Format, Version 20.2.0.7\n");
    out.U32(0x14020007u);
    out.U8(1);
    out.U32(12);
    out.U32(13);
    out.U32(100);
    out.ExportString("OpenCK");
    out.ExportString("");
    out.ExportString("");
    out.U16(13);
    for (const char *type : blockTypes)
        out.SizedString(type);
    for (uint16_t index : typeIndices)
        out.U16(index);
    for (const Bytes &payload : payloads)
        out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(6);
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
    CHECK(model.blockCount == 13);
    CHECK(model.rootName == "M18Root");
    CHECK(model.shapeCount == 4);
    CHECK(model.vertexCount == 12);
    CHECK(model.triangleCount == 4);
    CHECK(model.vertices.size() == 12);
    CHECK(model.indices.size() == 12);
    CHECK(model.shapes.size() == 4);
    if (model.shapes.size() == 4) {
        CHECK(model.shapes[0].name == "ShapeOne");
        CHECK(model.shapes[0].diffuseTexture == "textures\\test\\synthetic.dds");
        CHECK(model.shapes[0].indexCount == 3);
        CHECK(model.shapes[1].name == "ShapeTwo");
        CHECK(model.shapes[1].diffuseTexture == "textures\\test\\effect.dds");
        CHECK(model.shapes[1].indexCount == 3);
        CHECK(model.shapes[2].name == "ShapeThree");
        CHECK(model.shapes[2].diffuseTexture.empty());
        CHECK(model.shapes[2].indexCount == 3);
        CHECK(model.shapes[3].name == "ShapeLod");
        CHECK(model.shapes[3].indexCount == 3);
        CHECK_NEAR(model.vertices[10].px, 1.2, 1e-4); // root translation 100 cm + scale 2 x 10 cm
        CHECK_NEAR(model.vertices[10].py, 3.0, 1e-4);
        CHECK_NEAR(model.vertices[10].pz, -2.0, 1e-4);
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

    // Collision object owned by a rotated child node inherits the node's world transform
    // (root scale 2 x 90-degree game-Z rotation) and converts Havok Z-up/units to engine space.
    const float kHavok = kNifHavokToMeters;
    CHECK(model.hasCollision);
    CHECK(model.collision.shape.kind == BhkShapeKind::Box);
    CHECK_NEAR(model.collision.position.x, 1.0, 1e-4);
    CHECK_NEAR(model.collision.position.y, 3.0, 1e-4);
    CHECK_NEAR(model.collision.position.z, -2.0, 1e-4);
    CHECK_NEAR(model.collision.rotation.x, 0.0, 1e-4);
    CHECK_NEAR(model.collision.rotation.y, std::sqrt(0.5), 1e-4);
    CHECK_NEAR(model.collision.rotation.z, 0.0, 1e-4);
    CHECK_NEAR(model.collision.rotation.w, std::sqrt(0.5), 1e-4);
    CHECK_NEAR(model.collision.shape.halfExtents.x, 20.0f * kHavok, 1e-3);
    CHECK_NEAR(model.collision.shape.halfExtents.y, 60.0f * kHavok, 1e-3);
    CHECK_NEAR(model.collision.shape.halfExtents.z, 40.0f * kHavok, 1e-3);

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

    std::printf("M18 synthetic NIF: bsVersion=100 blocks=13 shapes=4 verts=12 tris=4 "
                "halfUV/fullPos/color/normal=ok lighting+textureSet=ok effectFallback=ok trailingIgnored=ok "
                "nodeOwnedCollisionXform=ok bslodTriShape=ok\n");
}

Bytes BuildSyntheticSkinnedNif()
{
    const std::string strings[] = {"Root", "BoneA", "BoneB", "SkinnedShape"};
    auto appendIdentity = [](Bytes &b) {
        for (int i = 0; i < 9; ++i)
            b.F32((i % 4) == 0 ? 1.0f : 0.0f);
        b.F32(0.0f);
        b.F32(0.0f);
        b.F32(0.0f);
        b.F32(1.0f);
    };
    auto makeBoneNode = [&](uint32_t nameIndex, float x, float y, float z) {
        Bytes node;
        node.U32(nameIndex);
        node.U32(0);
        node.I32(-1);
        node.U32(0x0008000eu);
        AppendVec3(node, x, y, z);
        for (int i = 0; i < 9; ++i)
            node.F32((i % 4) == 0 ? 1.0f : 0.0f);
        node.F32(1.0f);
        node.I32(-1);
        node.U32(0); // children
        node.U32(0); // effects
        return node;
    };

    Bytes root = makeBoneNode(0, 0.0f, 0.0f, 0.0f);
    root.b.clear();
    root.U32(0);
    root.U32(0);
    root.I32(-1);
    root.U32(0x0008000eu);
    AppendVec3(root, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 9; ++i)
        root.F32((i % 4) == 0 ? 1.0f : 0.0f);
    root.F32(1.0f);
    root.I32(-1);
    root.U32(3); // children: BoneA, BoneB, SkinnedShape
    root.I32(1);
    root.I32(2);
    root.I32(3);
    root.U32(0);

    const Bytes boneA = makeBoneNode(1, 100.0f, 0.0f, 0.0f);
    const Bytes boneB = makeBoneNode(2, 0.0f, 0.0f, 200.0f);

    const VertexDesc vd = MakeVertexDesc(0x1u, false);
    const Bytes shape = MakeShapePayload(3, -1, vd, 1, 3, Bytes{}, Bytes{}, Bytes{}, 4);

    Bytes skin;
    skin.U32(5); // NiSkinData block
    skin.U32(6); // NiSkinPartition block
    skin.U32(0); // skeleton root
    skin.U32(2); // bones
    skin.I32(1);
    skin.I32(2);
    skin.U32(1); // dismember partitions
    skin.U16(1); // part flag
    skin.U16(32); // body part 32

    Bytes skinData;
    appendIdentity(skinData);
    skinData.U32(2); // num bones
    skinData.U8(1); // has vertex weights
    for (int b = 0; b < 2; ++b) {
        appendIdentity(skinData);
        skinData.Zeros(16); // bounding sphere
        skinData.U16(0);    // no skin-data weights needed for bind pose
    }

    Bytes partition;
    partition.U32(1);  // partitions
    partition.U32(48); // vertex bytes = 3 * 16
    partition.U32(16); // vertex size
    partition.U64(vd.desc);
    for (int i = 0; i < 3; ++i) {
        AppendVec3(partition, 0.0f, 0.0f, 0.0f);
        partition.F32(0.0f);
    }
    partition.U16(3); // partVertices
    partition.U16(1); // partTriangles
    partition.U16(2); // partBones
    partition.U16(0); // partStrips
    partition.U16(2); // weightsPerVertex
    partition.U16(0); // part bone list -> skin bone 0
    partition.U16(1); // part bone list -> skin bone 1
    partition.U8(1);  // has vertex map
    partition.U16(0);
    partition.U16(1);
    partition.U16(2);
    partition.U8(1); // has vertex weights (float)
    // v0 -> boneA, v1 -> boneB, v2 -> 50/50 blend
    partition.F32(1.0f); partition.F32(0.0f);
    partition.F32(0.0f); partition.F32(1.0f);
    partition.F32(0.5f); partition.F32(0.5f);
    partition.U8(1); // has faces
    partition.U16(0);
    partition.U16(1);
    partition.U16(2);
    partition.U8(1); // has bone indices (bytes into part bone list)
    partition.U8(0); partition.U8(0);
    partition.U8(0); partition.U8(1);
    partition.U8(0); partition.U8(1);
    partition.U8(0); // LOD
    partition.U8(0); // global vertex buffer
    partition.U64(vd.desc);
    partition.U16(0);
    partition.U16(1);
    partition.U16(2);

    const char *blockTypes[] = {"BSFadeNode", "NiNode", "BSTriShape", "BSDismemberSkinInstance",
                                "NiSkinData", "NiSkinPartition"};
    const Bytes payloads[] = {root, boneA, boneB, shape, skin, skinData, partition};
    const uint16_t typeIndices[] = {0, 1, 1, 2, 3, 4, 5};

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
    out.U16(6);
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
    out.U32(0);
    for (const Bytes &payload : payloads)
        out.Append(payload);
    out.U32(1);
    out.I32(0);
    return out;
}

void TestSyntheticSkyrimSkinning()
{
    const Bytes nif = BuildSyntheticSkinnedNif();
    NifModel model;
    std::string error;
    const bool parsed = NifReader::Parse(nif.b.data(), nif.b.size(), model, error);
    CHECK(parsed);
    if (!parsed)
        std::fprintf(stderr, "M18 synthetic skinned NIF error: %s\n", error.c_str());
    CHECK(model.blockCount == 7);
    CHECK(model.shapeCount == 1);
    CHECK(model.vertexCount == 3);
    CHECK(model.triangleCount == 1);
    CHECK(model.vertices.size() == 3);
    CHECK(model.shapes.size() == 1);
    if (model.vertices.size() == 3) {
        CHECK_NEAR(model.vertices[0].px, 1.0f, 1e-4);
        CHECK_NEAR(model.vertices[0].py, 0.0f, 1e-4);
        CHECK_NEAR(model.vertices[0].pz, 0.0f, 1e-4);
        CHECK_NEAR(model.vertices[1].px, 0.0f, 1e-4);
        CHECK_NEAR(model.vertices[1].py, 2.0f, 1e-4);
        CHECK_NEAR(model.vertices[1].pz, 0.0f, 1e-4);
        CHECK_NEAR(model.vertices[2].px, 0.5f, 1e-4);
        CHECK_NEAR(model.vertices[2].py, 1.0f, 1e-4);
        CHECK_NEAR(model.vertices[2].pz, 0.0f, 1e-4);
        const float nlen = std::sqrt(model.vertices[0].nx * model.vertices[0].nx +
                                     model.vertices[0].ny * model.vertices[0].ny +
                                     model.vertices[0].nz * model.vertices[0].nz);
        CHECK(nlen > 0.9f && nlen < 1.1f);
    }
    if (!model.shapes.empty()) {
        CHECK(model.shapes[0].dismemberParts.size() == 1);
        if (model.shapes[0].dismemberParts.size() == 1) {
            CHECK(model.shapes[0].dismemberParts[0].bodyPart == 32);
            CHECK(model.shapes[0].dismemberParts[0].firstIndex == 0);
            CHECK(model.shapes[0].dismemberParts[0].indexCount == 3);
        }
    }
    std::printf("M18 synthetic skinning: lbs=3verts/2bones dismemberParts=1 vertexWeights=ok\n");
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
    bc7Payload.b[0] = 0x40; // BC7 mode 6, endpoint/index bits zero
    const Bytes bc7Dds = BuildDx10Dds(98u, bc7Payload);
    error.clear();
    CHECK(DecodeDds(bc7Dds.b.data(), bc7Dds.b.size(), image, error));
    CHECK(image.width == 4 && image.height == 4 && image.pixels.size() == 64);
    if (image.pixels.size() == 64) {
        CHECK(image.pixels[0] == 0 && image.pixels[1] == 0 && image.pixels[2] == 0 && image.pixels[3] == 0);
    }

    Bytes badBc7Payload;
    badBc7Payload.Zeros(16); // all mode bits zero: malformed BC7 block
    const Bytes badBc7Dds = BuildDx10Dds(99u, badBc7Payload);
    error.clear();
    CHECK(!DecodeDds(badBc7Dds.b.data(), badBc7Dds.b.size(), image, error));
    CHECK(error.find("BC7") != std::string::npos);

    std::printf("M18 DDS: BC5 decode=(0,255,0,255) BC7 mode6=decoded malformed=rejected\n");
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
    TestSyntheticSkyrimSkinning();
    TestDdsDx10Formats();
    TestLiveSkyrimCell();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
