// Standalone bhk*/hknp -> Jolt translator test (no QtTest).
// Exits 0 on pass, non-zero on failure.
#include "BhkToJolt.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

const Vec3 kZero{0.0f, 0.0f, 0.0f};
const Quat kIdentity{0.0f, 0.0f, 0.0f, 1.0f};
const float kPi = 3.14159265358979323846f;

void U8(std::vector<uint8_t> &b, uint8_t v) { b.push_back(v); }

void U16(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
}

void U32(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
}

void F32(std::vector<uint8_t> &b, float v)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    U32(b, bits);
}

void Zeros(std::vector<uint8_t> &b, size_t count) { b.insert(b.end(), count, uint8_t{0}); }

void V4(std::vector<uint8_t> &b, Vec3 v, float w = 0.0f)
{
    F32(b, v.x);
    F32(b, v.y);
    F32(b, v.z);
    F32(b, w);
}

void PutQuat(std::vector<uint8_t> &b, Quat q)
{
    F32(b, q.x);
    F32(b, q.y);
    F32(b, q.z);
    F32(b, q.w);
}

void BeU32(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    b.push_back(static_cast<uint8_t>(v & 0xffu));
}

void PutLeU32(std::vector<uint8_t> &b, size_t offset, uint32_t v)
{
    b[offset] = static_cast<uint8_t>(v & 0xffu);
    b[offset + 1] = static_cast<uint8_t>((v >> 8) & 0xffu);
    b[offset + 2] = static_cast<uint8_t>((v >> 16) & 0xffu);
    b[offset + 3] = static_cast<uint8_t>((v >> 24) & 0xffu);
}

struct TestBlock {
    const char *type = nullptr;
    std::vector<uint8_t> data;
};

std::vector<BhkBlockView> MakeViews(const std::vector<TestBlock> &blocks)
{
    std::vector<BhkBlockView> views;
    views.reserve(blocks.size());
    for (const TestBlock &b : blocks)
        views.push_back(BhkBlockView{b.type, b.data.data(), b.data.size()});
    return views;
}

std::vector<uint8_t> MakeCollisionObject(uint32_t target, uint16_t flags, uint32_t bodyRef)
{
    std::vector<uint8_t> b;
    U32(b, target);
    U16(b, flags);
    U32(b, bodyRef);
    return b;
}

// Builds a bhkRigidBody/bhkRigidBodyT payload for the 550660 (bsVersion <= 34)
// or 2010 (bsVersion >= 83, != 130) info layout, with zero constraints.
std::vector<uint8_t> MakeRigidBody(uint32_t bsVersion, uint32_t shapeRef, uint8_t motionSystem, Vec3 translation,
                                   Quat rotation, uint8_t layer = 1, uint8_t response = 1, uint8_t flags = 0)
{
    std::vector<uint8_t> b;
    // BhkWorldObject prefix + BhkEntity info.
    U32(b, shapeRef);
    U32(b, uint32_t(layer) | (uint32_t(flags) << 8));
    Zeros(b, 4);
    U8(b, 1); // broad_phase_type = entity
    Zeros(b, 3);
    U32(b, 0);
    U32(b, 0);
    U32(b, 0x80000000u);
    U8(b, response);
    U8(b, 0);
    U16(b, 0xffffu);

    if (bsVersion <= 34u) {
        // bhkRigidBodyCInfo550660 (196 bytes).
        Zeros(b, 4);
        U32(b, uint32_t(layer) | (uint32_t(flags) << 8));
        Zeros(b, 4);
        U8(b, response);
        U8(b, 0);
        U16(b, 0xffffu);
        Zeros(b, 4);
        V4(b, translation, 0.0f);
        PutQuat(b, rotation);
        V4(b, kZero);
        V4(b, kZero);
        for (int i = 0; i < 12; ++i)
            F32(b, (i % 4) == 0 ? 1.0f : 0.0f); // inertia tensor
        V4(b, kZero); // center
        F32(b, 0.0f); // mass
        F32(b, 0.1f); // linear damping
        F32(b, 0.05f); // angular damping
        F32(b, 0.5f); // friction
        F32(b, 0.4f); // restitution
        F32(b, 104.4f);
        F32(b, 31.57f);
        F32(b, 0.15f);
        U8(b, motionSystem);
        U8(b, 1);
        U8(b, 1);
        U8(b, 1);
        Zeros(b, 12);
        U32(b, 0); // num_constraints
        U32(b, 0); // body_flags (u32 below bsVersion 76)
        return b;
    }

    // bhkRigidBodyCInfo2010 (212 bytes).
    Zeros(b, 4);
    U32(b, uint32_t(layer) | (uint32_t(flags) << 8));
    Zeros(b, 4);
    U32(b, 0); // unknown_int_1
    U8(b, response);
    U8(b, 0);
    U16(b, 0xffffu);
    V4(b, translation, 0.0f);
    PutQuat(b, rotation);
    V4(b, kZero);
    V4(b, kZero);
    for (int i = 0; i < 12; ++i)
        F32(b, (i % 4) == 0 ? 1.0f : 0.0f); // inertia tensor
    V4(b, kZero); // center
    F32(b, 0.0f); // mass
    F32(b, 0.1f); // linear damping
    F32(b, 0.05f); // angular damping
    F32(b, 1.0f); // time factor
    F32(b, 1.0f); // gravity factor
    F32(b, 0.5f); // friction
    F32(b, 0.0f); // rolling friction multiplier
    F32(b, 0.4f); // restitution
    F32(b, 104.4f);
    F32(b, 31.57f);
    F32(b, 0.15f);
    U8(b, motionSystem);
    U8(b, 1);
    U8(b, 1);
    U8(b, 1);
    U8(b, 0);
    U8(b, 0);
    U8(b, 3);
    U8(b, 0);
    Zeros(b, 12);
    U32(b, 0); // num_constraints
    U16(b, 0); // body_flags
    return b;
}

std::vector<uint8_t> MakeBoxShape(Vec3 halfExtents)
{
    std::vector<uint8_t> b;
    U32(b, 0);          // material
    F32(b, 0.05f);      // radius
    Zeros(b, 8);        // unused_01
    F32(b, halfExtents.x);
    F32(b, halfExtents.y);
    F32(b, halfExtents.z);
    F32(b, 0.0f);       // unused_float
    return b;
}

std::vector<uint8_t> MakeSphereShape(float radius)
{
    std::vector<uint8_t> b;
    U32(b, 0);
    F32(b, radius);
    return b;
}

std::vector<uint8_t> MakeCapsuleShape(float radius, Vec3 pointA, float radius1, Vec3 pointB, float radius2)
{
    std::vector<uint8_t> b;
    U32(b, 0);
    F32(b, radius);
    Zeros(b, 8);
    F32(b, pointA.x);
    F32(b, pointA.y);
    F32(b, pointA.z);
    F32(b, radius1);
    F32(b, pointB.x);
    F32(b, pointB.y);
    F32(b, pointB.z);
    F32(b, radius2);
    return b;
}

std::vector<uint8_t> MakeConvexVerticesShape(const std::vector<Vec3> &points)
{
    std::vector<uint8_t> b;
    U32(b, 0);          // material
    F32(b, 0.05f);      // radius
    Zeros(b, 12);       // vertices_property
    Zeros(b, 12);       // normals_property
    U32(b, static_cast<uint32_t>(points.size()));
    for (const Vec3 &p : points)
        V4(b, p, 0.0f);
    U32(b, 0); // num_normals
    return b;
}

std::vector<uint8_t> MakeMoppShape(uint32_t shapeRef, bool hasBuildType, uint32_t dataSize = 0)
{
    std::vector<uint8_t> b;
    U32(b, shapeRef);
    Zeros(b, 12);
    F32(b, 1.0f);
    U32(b, dataSize);
    Zeros(b, 16); // mopp_code.offset
    if (hasBuildType)
        U8(b, 1);
    Zeros(b, dataSize);
    return b;
}

std::vector<uint8_t> MakeCompressedMeshShape(Vec3 scale, uint32_t dataRef)
{
    std::vector<uint8_t> b;
    U32(b, 0xffffffffu); // target
    U32(b, 0);           // user_data
    F32(b, 0.005f);      // radius
    F32(b, 0.0f);        // unknown_float_1
    V4(b, scale, 0.0f);
    F32(b, 0.005f);      // radius_copy
    V4(b, scale, 0.0f);
    U32(b, dataRef);
    return b;
}

std::vector<uint8_t> MakeCompressedMeshData(const std::vector<Vec3> &vertices, const std::vector<uint16_t> &indices,
                                            float quantizationError, uint8_t layer, uint32_t bitsPerIndex = 17)
{
    std::vector<uint8_t> b;
    U32(b, bitsPerIndex);
    U32(b, 18); // bits_per_w_index
    U32(b, 0xffffu); // mask_w_index
    U32(b, 0x1ffffu); // mask_index
    F32(b, quantizationError);
    Zeros(b, 32); // HkAabb
    U8(b, 1);     // welding_type
    U8(b, 0);     // material_type
    U32(b, 0);    // num_materials_32
    U32(b, 0);    // num_materials_16
    U32(b, 0);    // num_materials_8
    U32(b, 1);    // num_materials
    U32(b, 0);    // material
    U8(b, layer);
    U8(b, 0);
    U16(b, 0);    // filter group
    U32(b, 0);    // num_named_materials
    U32(b, 1);    // num_transforms
    V4(b, kZero); // transform translation
    PutQuat(b, kIdentity);
    U32(b, 0); // num_big_verts
    U32(b, 0); // num_big_tris
    U32(b, 1); // num_chunks

    V4(b, kZero);               // chunk translation
    U32(b, 0);                  // material_index
    U16(b, 0xffffu);            // reference (not a linked chunk)
    U16(b, 0);                  // transform_index
    U32(b, static_cast<uint32_t>(vertices.size() * 3u)); // num_vertices = 3 * count
    for (const Vec3 &v : vertices) {
        U16(b, static_cast<uint16_t>(std::lround(v.x / quantizationError)));
        U16(b, static_cast<uint16_t>(std::lround(v.y / quantizationError)));
        U16(b, static_cast<uint16_t>(std::lround(v.z / quantizationError)));
    }
    U32(b, static_cast<uint32_t>(indices.size()));
    for (uint16_t index : indices)
        U16(b, index);
    U32(b, 0); // num_strips
    U32(b, 0); // num_welding_info
    U32(b, 0); // num_convex_piece_a
    return b;
}

std::vector<uint8_t> PackHknpChunk(const char *fourcc, uint8_t decorator, const std::vector<uint8_t> &body)
{
    std::vector<uint8_t> out;
    BeU32(out, (uint32_t(decorator) << 24) | ((8u + static_cast<uint32_t>(body.size())) & 0xffffffu));
    out.insert(out.end(), fourcc, fourcc + 4);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Builds a minimal real-layout Starfield TAG0 hknp system: root -> bodyCinfo -> hknpConvexShape
// -> inline hull vertex item. ITEM type indices follow the TNA1 type table below.
std::vector<uint8_t> MakeHknpPayload(const std::vector<Vec3> &vertices, uint32_t declaredCount)
{
    const uint32_t rootOff = 0u, bodyOff = 104u, shapeOff = 296u, vertOff = 408u;
    std::vector<uint8_t> data(vertOff + vertices.size() * 12u, 0);
    auto putF32 = [&data](size_t off, float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        PutLeU32(data, off, bits);
    };
    PutLeU32(data, rootOff + 56u, 2u); // bodyCinfo array item
    PutLeU32(data, bodyOff + 0u, 3u);  // shape ref item
    putF32(shapeOff + 32u, 0.01f);     // convexRadius at shape+32
    // hknpConvexShape.hull inline rel-array descriptors (item, offset) at shape+60..+107.
    PutLeU32(data, shapeOff + 60u, 4u); // vertices (hkFloat3)
    PutLeU32(data, shapeOff + 76u, 5u); // faces (count 0)
    PutLeU32(data, shapeOff + 84u, 6u); // indices (hkUint8 count 0)
    for (size_t i = 0; i < vertices.size(); ++i) {
        putF32(vertOff + uint32_t(i) * 12u, vertices[i].x);
        putF32(vertOff + uint32_t(i) * 12u + 4u, vertices[i].y);
        putF32(vertOff + uint32_t(i) * 12u + 8u, vertices[i].z);
    }
    const char tst1Raw[] = "hknpPhysicsSystemData\0hknpPhysicsSystemData::bodyCinfoWithAttachment\0"
                           "hknpConvexShape\0hknpConvexHull::Face\0hkFloat3\0hkUint8\0";
    const std::vector<uint8_t> tst1Body(tst1Raw, tst1Raw + sizeof(tst1Raw) - 1u);
    // TNA1: typeCount=7; type 1..6 = (nameIdx, templateCount=0).
    const std::vector<uint8_t> tna1Body = {7, 0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
    std::vector<uint8_t> typeBody;
    auto appendTo = [](std::vector<uint8_t> &dst, const std::vector<uint8_t> &chunk) {
        dst.insert(dst.end(), chunk.begin(), chunk.end());
    };
    appendTo(typeBody, PackHknpChunk("TST1", 0x40, tst1Body));
    appendTo(typeBody, PackHknpChunk("TNA1", 0x40, tna1Body));

    struct ItemSpec { uint32_t type; uint32_t off; uint32_t count; };
    const ItemSpec specs[] = {{0, 0, 0},
                              {1, rootOff, 1},
                              {2, bodyOff, 1},
                              {3, shapeOff, 1},
                              {5, vertOff, declaredCount},
                              {4, 0, 0},
                              {6, 0, 0}};
    std::vector<uint8_t> itemBody;
    for (const ItemSpec &s : specs) {
        U32(itemBody, s.type);
        U32(itemBody, s.off);
        U32(itemBody, s.count);
    }
    std::vector<uint8_t> indxBody;
    appendTo(indxBody, PackHknpChunk("ITEM", 0x40, itemBody));
    appendTo(indxBody, PackHknpChunk("PTCH", 0x40, {}));
    std::vector<uint8_t> tag0Body;
    appendTo(tag0Body, PackHknpChunk("SDKV", 0x40, {'2', '0', '1', '9', '0', '2', '0', '0'}));
    appendTo(tag0Body, PackHknpChunk("DATA", 0x40, data));
    appendTo(tag0Body, PackHknpChunk("TYPE", 0x00, typeBody));
    appendTo(tag0Body, PackHknpChunk("INDX", 0x00, indxBody));
    const std::vector<uint8_t> tag0 = PackHknpChunk("TAG0", 0x00, tag0Body);
    std::vector<uint8_t> block;
    U32(block, static_cast<uint32_t>(tag0.size()));
    block.insert(block.end(), tag0.begin(), tag0.end());
    return block;
}

// TAG0 compound of two transformed tetrahedra: child 0 scale (2,1,1) + translate (1,0,0);
// child 1 rotated +90 deg about Y + translate (-1,0,0). Exercises shape-instance composition.
std::vector<uint8_t> MakeHknpCompoundPayload()
{
    const uint32_t rootOff = 0, bodyOff = 104, compoundOff = 296, instOff = 568;
    const uint32_t child0Off = 696, child1Off = 808;
    const uint32_t v0Off = 920, f0Off = 968, i0Off = 984;
    const uint32_t v1Off = 996, f1Off = 1044, i1Off = 1060;
    std::vector<uint8_t> data(1072u, 0u);
    auto putF32 = [&data](size_t off, float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        PutLeU32(data, off, bits);
    };
    PutLeU32(data, rootOff + 56u, 2u);
    PutLeU32(data, bodyOff + 0u, 3u);
    PutLeU32(data, compoundOff + 64u, 4u);
    PutLeU32(data, compoundOff + 84u, 2u);
    auto writeInstance = [&](uint32_t off, Quat q, Vec3 tr, Vec3 sc, uint32_t shapeItem) {
        putF32(off + 0u, q.x); putF32(off + 4u, q.y); putF32(off + 8u, q.z); putF32(off + 12u, q.w);
        putF32(off + 16u, tr.x); putF32(off + 20u, tr.y); putF32(off + 24u, tr.z);
        putF32(off + 32u, sc.x); putF32(off + 36u, sc.y); putF32(off + 40u, sc.z);
        PutLeU32(data, off + 48u, shapeItem);
    };
    writeInstance(instOff, Quat{0, 0, 0, 1}, {1, 0, 0}, {2, 1, 1}, 5u);
    const float s = 0.70710678f;
    writeInstance(instOff + 64u, Quat{0, s, 0, s}, {-1, 0, 0}, {1, 1, 1}, 6u);
    auto writeChild = [&](uint32_t off, uint32_t vertsItem, uint32_t facesItem, uint32_t idxItem) {
        putF32(off + 32u, 0.01f);
        PutLeU32(data, off + 60u, vertsItem);
        PutLeU32(data, off + 76u, facesItem);
        PutLeU32(data, off + 84u, idxItem);
    };
    writeChild(child0Off, 7u, 8u, 9u);
    writeChild(child1Off, 10u, 11u, 12u);
    const Vec3 tetra[4] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    auto writeHull = [&](uint32_t vOff, uint32_t fOff, uint32_t iOff) {
        for (uint32_t i = 0; i < 4u; ++i) {
            putF32(vOff + i * 12u, tetra[i].x); putF32(vOff + i * 12u + 4u, tetra[i].y); putF32(vOff + i * 12u + 8u, tetra[i].z);
        }
        const uint8_t idx[12] = {0, 1, 2, 0, 1, 3, 0, 2, 3, 1, 2, 3};
        for (uint32_t f = 0; f < 4u; ++f) {
            PutLeU32(data, fOff + f * 4u, uint32_t(f * 3u) | (3u << 16));
        }
        std::memcpy(data.data() + iOff, idx, sizeof(idx));
    };
    writeHull(v0Off, f0Off, i0Off);
    writeHull(v1Off, f1Off, i1Off);
    const char tst1Raw[] = "hknpPhysicsSystemData\0hknpPhysicsSystemData::bodyCinfoWithAttachment\0"
                           "hknpCompoundShape\0hknpShapeInstance\0hknpConvexShape\0hkFloat3\0"
                           "hknpConvexHull::Face\0hkUint8\0";
    const std::vector<uint8_t> tst1Body(tst1Raw, tst1Raw + sizeof(tst1Raw) - 1u);
    const std::vector<uint8_t> tna1Body = {9, 0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0};
    std::vector<uint8_t> typeBody;
    auto appendTo = [](std::vector<uint8_t> &dst, const std::vector<uint8_t> &chunk) {
        dst.insert(dst.end(), chunk.begin(), chunk.end());
    };
    appendTo(typeBody, PackHknpChunk("TST1", 0x40, tst1Body));
    appendTo(typeBody, PackHknpChunk("TNA1", 0x40, tna1Body));
    struct ItemSpec { uint32_t type, off, count; };
    const ItemSpec specs[] = {{0, 0, 0}, {1, rootOff, 1}, {2, bodyOff, 1}, {3, compoundOff, 1},
                              {4, instOff, 2}, {5, child0Off, 1}, {5, child1Off, 1}, {6, v0Off, 4},
                              {7, f0Off, 4}, {8, i0Off, 12}, {6, v1Off, 4}, {7, f1Off, 4}, {8, i1Off, 12}};
    std::vector<uint8_t> itemBody;
    for (const ItemSpec &it : specs) { U32(itemBody, it.type); U32(itemBody, it.off); U32(itemBody, it.count); }
    std::vector<uint8_t> indxBody;
    appendTo(indxBody, PackHknpChunk("ITEM", 0x40, itemBody));
    appendTo(indxBody, PackHknpChunk("PTCH", 0x40, {}));
    std::vector<uint8_t> tag0Body;
    appendTo(tag0Body, PackHknpChunk("SDKV", 0x40, {'2', '0', '1', '9', '0', '2', '0', '0'}));
    appendTo(tag0Body, PackHknpChunk("DATA", 0x40, data));
    appendTo(tag0Body, PackHknpChunk("TYPE", 0x00, typeBody));
    appendTo(tag0Body, PackHknpChunk("INDX", 0x00, indxBody));
    const std::vector<uint8_t> tag0 = PackHknpChunk("TAG0", 0x00, tag0Body);
    std::vector<uint8_t> block;
    U32(block, static_cast<uint32_t>(tag0.size()));
    block.insert(block.end(), tag0.begin(), tag0.end());
    return block;
}

bool TranslateSingle(uint32_t bsVersion, const char *shapeType, const std::vector<uint8_t> &shapeData,
                     uint8_t motionSystem, Vec3 position, Quat rotation, BhkBodyDesc &out, std::string &error)
{
    std::vector<TestBlock> blocks(3);
    blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
    blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(bsVersion, 2, motionSystem, position, rotation)};
    blocks[2] = TestBlock{shapeType, shapeData};
    const std::vector<BhkBlockView> views = MakeViews(blocks);
    return TranslateBhkCollisionObject(views.data(), views.size(), 0, bsVersion, out, error);
}

void TestBoxAndTransform()
{
    BhkBodyDesc desc;
    std::string error;
    CHECK(TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1.0f, 0.5f, 2.0f}), 7, {0.0f, 5.0f, 0.0f}, kIdentity, desc,
                          error));
    CHECK(error.empty());
    CHECK(desc.shape.kind == BhkShapeKind::Box);
    CHECK_NEAR(desc.shape.halfExtents.x, 1.0, 1e-5);
    CHECK_NEAR(desc.shape.halfExtents.y, 0.5, 1e-5);
    CHECK_NEAR(desc.shape.halfExtents.z, 2.0, 1e-5);
    CHECK(!desc.dynamic);
    CHECK_NEAR(desc.position.y, 5.0, 1e-5);

    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, desc, error);
    CHECK(id.IsValid());
    CHECK(error.empty());

    const RayHit hit = world.CastRay({0.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == id.value);
    CHECK_NEAR(hit.point.y, 5.5, 0.01);
    CHECK_NEAR(hit.point.x, 0.0, 0.01);
    CHECK_NEAR(hit.normal.y, 1.0, 0.01);
    CHECK(!world.CastRay({5.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f}).hit);

    // A dynamic box dropped from y=7 settles on the static box (top at y=5.5).
    BhkBodyDesc falling;
    CHECK(TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1.0f, 0.5f, 2.0f}), 1, {0.0f, 7.0f, 0.0f}, kIdentity, falling,
                          error));
    CHECK(falling.dynamic);
    const BodyId fallingId = SpawnBhkBody(world, falling, error);
    CHECK(fallingId.IsValid());
    for (int i = 0; i < 180; ++i)
        world.StepFixed();
    CHECK_NEAR(world.GetPosition(fallingId).y, 6.0, 0.12);
    CHECK(std::fabs(world.GetLinearVelocity(fallingId).y) < 0.1f);

    // bhkRigidBodyT applies translation + rotation: local +X half extent 2
    // becomes world +Y after a 90 degree rotation about Z.
    const Quat rotZ = Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, 0.5f * kPi);
    CHECK(TranslateSingle(83, "bhkBoxShape", MakeBoxShape({2.0f, 0.5f, 1.0f}), 7, {0.0f, 3.0f, 0.0f}, rotZ, desc,
                          error));
    CHECK_NEAR(desc.rotation.w, std::cos(0.25f * kPi), 1e-4);
    PhysicsWorld rotatedWorld;
    const BodyId rotatedId = SpawnBhkBody(rotatedWorld, desc, error);
    CHECK(rotatedId.IsValid());
    const RayHit rotatedHit = rotatedWorld.CastRay({0.25f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(rotatedHit.hit);
    CHECK_NEAR(rotatedHit.point.y, 5.0, 0.02); // 3 + rotated half extent 2
    CHECK(!rotatedWorld.CastRay({1.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f}).hit);

    // Plain bhkRigidBody keeps identity transform regardless of info translation.
    std::vector<TestBlock> blocks(3);
    blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
    blocks[1] = TestBlock{"bhkRigidBody", MakeRigidBody(83, 2, 7, {0.0f, 9.0f, 0.0f}, kIdentity)};
    blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1.0f, 0.5f, 1.0f})};
    const std::vector<BhkBlockView> views = MakeViews(blocks);
    CHECK(TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error));
    CHECK_NEAR(desc.position.x, 0.0, 1e-6);
    CHECK_NEAR(desc.position.y, 0.0, 1e-6);
    CHECK_NEAR(desc.position.z, 0.0, 1e-6);

    std::printf("box: static ray y=%.2f, drop y=%.2f, rotated ray y=%.2f\n", hit.point.y,
                world.GetPosition(fallingId).y, rotatedHit.point.y);
}

void TestSphere()
{
    BhkBodyDesc desc;
    std::string error;
    CHECK(TranslateSingle(83, "bhkSphereShape", MakeSphereShape(0.75f), 7, {1.0f, 2.0f, 0.0f}, kIdentity, desc, error));
    CHECK(desc.shape.kind == BhkShapeKind::Sphere);
    CHECK_NEAR(desc.shape.radius, 0.75, 1e-5);

    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, desc, error);
    CHECK(id.IsValid());
    const RayHit hit = world.CastRay({1.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == id.value);
    CHECK_NEAR(hit.point.y, 2.75, 0.01);
    CHECK_NEAR(hit.normal.y, 1.0, 0.01);
    CHECK(!world.CastRay({3.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f}).hit);

    // Sphere sweep of radius 0.25 touches the top when its center reaches y=3.0.
    const ShapeCastHit cast = world.CastShape(0.25f, {1.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(cast.hit);
    CHECK(cast.body.value == id.value);
    CHECK_NEAR(cast.point.y, 2.75, 0.02);
    CHECK_NEAR(cast.fraction, 0.35, 0.01);
    std::printf("sphere: ray y=%.2f, shape cast y=%.2f fraction=%.3f\n", hit.point.y, cast.point.y, cast.fraction);
}

void TestCapsule()
{
    BhkBodyDesc desc;
    std::string error;
    // Horizontal capsule: endpoints -1..1 on local X, radius 0.3, body at (0,2,0).
    CHECK(TranslateSingle(83, "bhkCapsuleShape", MakeCapsuleShape(0.3f, {-1.0f, 0.0f, 0.0f}, 0.3f, {1.0f, 0.0f, 0.0f}, 0.3f),
                          7, {0.0f, 2.0f, 0.0f}, kIdentity, desc, error));
    CHECK(desc.shape.kind == BhkShapeKind::Capsule);
    CHECK_NEAR(desc.shape.radius, 0.3, 1e-5);
    CHECK_NEAR(desc.shape.pointA.x, -1.0, 1e-5);
    CHECK_NEAR(desc.shape.pointB.x, 1.0, 1e-5);

    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, desc, error);
    CHECK(id.IsValid());
    const Vec3 pos = world.GetPosition(id);
    CHECK_NEAR(pos.x, 0.0, 0.01);
    CHECK_NEAR(pos.y, 2.0, 0.01);
    CHECK_NEAR(pos.z, 0.0, 0.01);

    const RayHit hit = world.CastRay({0.8f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == id.value);
    CHECK_NEAR(hit.point.y, 2.3, 0.01); // cylinder top = center y + radius
    CHECK_NEAR(hit.normal.y, 1.0, 0.01);
    CHECK(!world.CastRay({0.0f, 10.0f, 0.5f}, {0.0f, -20.0f, 0.0f}).hit);

    // Vertical capsule with non-zero local center: A=(0,1,0), B=(0,3,0) -> center
    // (0,2,0) offset by body position (5,0,0) => world center (5,2,0).
    BhkBodyDesc vertical;
    CHECK(TranslateSingle(83, "bhkCapsuleShape", MakeCapsuleShape(0.3f, {0.0f, 1.0f, 0.0f}, 0.3f, {0.0f, 3.0f, 0.0f}, 0.3f),
                          7, {5.0f, 0.0f, 0.0f}, kIdentity, vertical, error));
    const BodyId verticalId = SpawnBhkBody(world, vertical, error);
    CHECK(verticalId.IsValid());
    const Vec3 verticalPos = world.GetPosition(verticalId);
    CHECK_NEAR(verticalPos.x, 5.0, 0.01);
    CHECK_NEAR(verticalPos.y, 2.0, 0.01);
    CHECK_NEAR(verticalPos.z, 0.0, 0.01);
    const RayHit verticalHit = world.CastRay({5.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(verticalHit.hit);
    CHECK_NEAR(verticalHit.point.y, 3.3, 0.01); // center 2 + half height 1 + radius 0.3
    CHECK(!world.CastRay({6.5f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f}).hit);
    std::printf("capsule: horizontal ray y=%.2f, vertical ray y=%.2f\n", hit.point.y, verticalHit.point.y);
}

void TestConvexVertices()
{
    const std::vector<Vec3> points = {{0.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 1.0f}};
    BhkBodyDesc desc;
    std::string error;
    CHECK(TranslateSingle(83, "bhkConvexVerticesShape", MakeConvexVerticesShape(points), 7, kZero, kIdentity, desc,
                          error));
    CHECK(desc.shape.kind == BhkShapeKind::ConvexHull);
    CHECK(desc.shape.points.size() == 4);
    for (size_t i = 0; i < points.size(); ++i) {
        CHECK_NEAR(desc.shape.points[i].x, points[i].x, 1e-5);
        CHECK_NEAR(desc.shape.points[i].y, points[i].y, 1e-5);
        CHECK_NEAR(desc.shape.points[i].z, points[i].z, 1e-5);
    }

    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, desc, error);
    CHECK(id.IsValid());
    const RayHit hit = world.CastRay({0.0f, 10.0f, -0.5f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == id.value);
    CHECK_NEAR(hit.point.y, 0.5, 0.02); // apex->base-midpoint edge at z=-0.5
    CHECK(!world.CastRay({5.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f}).hit);
    std::printf("convex vertices: ray y=%.2f, hull points=%zu\n", hit.point.y, desc.shape.points.size());
}

void TestCompressedMesh()
{
    // Two triangles forming a quad over x,z in [0,4], scaled x2 to [0,8].
    const std::vector<Vec3> vertices = {{0.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 4.0f}};
    const std::vector<uint16_t> indices = {0, 3, 2, 0, 2, 1};

    std::vector<TestBlock> blocks(3);
    blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
    blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
    blocks[2] = TestBlock{"bhkCompressedMeshShape", MakeCompressedMeshShape({2.0f, 2.0f, 2.0f}, 3)};
    blocks.emplace_back();
    blocks[3] = TestBlock{"bhkCompressedMeshShapeData", MakeCompressedMeshData(vertices, indices, 0.01f, 1)};
    const std::vector<BhkBlockView> views = MakeViews(blocks);

    BhkBodyDesc desc;
    std::string error;
    CHECK(TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error));
    CHECK(error.empty());
    CHECK(desc.shape.kind == BhkShapeKind::Mesh);
    CHECK(desc.shape.points.size() == 4);
    CHECK(desc.shape.indices.size() == 6);
    CHECK(!desc.dynamic);
    if (desc.shape.points.size() == 4) {
        CHECK_NEAR(desc.shape.points[1].x, 8.0, 0.01);
        CHECK_NEAR(desc.shape.points[2].x, 8.0, 0.01);
        CHECK_NEAR(desc.shape.points[2].z, 8.0, 0.01);
    }

    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, desc, error);
    CHECK(id.IsValid());
    const RayHit hit = world.CastRay({1.0f, 5.0f, 1.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == id.value);
    CHECK_NEAR(hit.point.y, 0.0, 0.01);
    CHECK_NEAR(hit.point.x, 1.0, 0.01);
    CHECK_NEAR(hit.point.z, 1.0, 0.01);
    CHECK_NEAR(hit.normal.y, 1.0, 0.01);
    CHECK(!world.CastRay({10.0f, 5.0f, 10.0f}, {0.0f, -20.0f, 0.0f}).hit);

    // Triangle meshes are static-only in Jolt: a dynamic request fails cleanly.
    BhkBodyDesc dynamicDesc = desc;
    dynamicDesc.dynamic = true;
    const BodyId dynamicId = SpawnBhkBody(world, dynamicDesc, error);
    CHECK(!dynamicId.IsValid());
    CHECK(!error.empty());

    // Layer 15 (non-collidable) triangles are dropped, leaving no physical mesh.
    std::vector<TestBlock> inactive(3);
    inactive[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
    inactive[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
    inactive[2] = TestBlock{"bhkCompressedMeshShape", MakeCompressedMeshShape({1.0f, 1.0f, 1.0f}, 3)};
    inactive.emplace_back();
    inactive[3] = TestBlock{"bhkCompressedMeshShapeData", MakeCompressedMeshData(vertices, indices, 0.01f, 15)};
    const std::vector<BhkBlockView> inactiveViews = MakeViews(inactive);
    BhkBodyDesc inactiveDesc;
    std::string inactiveError;
    CHECK(!TranslateBhkCollisionObject(inactiveViews.data(), inactiveViews.size(), 0, 83, inactiveDesc, inactiveError));
    CHECK(!inactiveError.empty());

    std::printf("compressed mesh: ray y=%.2f, points=%zu, triangles=%zu\n", hit.point.y, desc.shape.points.size(),
                desc.shape.indices.size() / 3);
}

void TestHknpConvex()
{
    const std::vector<Vec3> vertices = {{0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}, {0.0f, 0.0f, 2.0f}};
    const std::vector<uint8_t> payload = MakeHknpPayload(vertices, 4);

    BhkShapeDesc shape;
    std::string error;
    CHECK(TranslateHknpPhysicsSystem(payload.data(), payload.size(), shape, error));
    CHECK(error.empty());
    CHECK(shape.kind == BhkShapeKind::ConvexHull);
    CHECK(shape.points.size() == 4);
    for (size_t i = 0; i < shape.points.size() && i < vertices.size(); ++i) {
        CHECK_NEAR(shape.points[i].x, vertices[i].x, 1e-5);
        CHECK_NEAR(shape.points[i].z, vertices[i].z, 1e-5);
    }

    BhkBodyDesc body;
    body.shape = shape;
    body.dynamic = false;
    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, body, error);
    CHECK(id.IsValid());
    const RayHit hit = world.CastRay({0.4f, 5.0f, 0.4f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == id.value);
    CHECK_NEAR(hit.point.y, 1.2, 0.02); // plane x+y+z=2 at x=z=0.4
    CHECK(!world.CastRay({3.0f, 5.0f, 3.0f}, {0.0f, -20.0f, 0.0f}).hit);

    // Mis-decoded/out-of-range or degenerate TAG0 hulls are rejected (caller falls back to mesh).
    const std::vector<Vec3> huge = {{0.0f, 0.0f, 0.0f}, {1.0e30f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}, {0.0f, 0.0f, 2.0f}};
    const std::vector<uint8_t> hugePayload = MakeHknpPayload(huge, 4);
    BhkShapeDesc rejected;
    error.clear();
    CHECK(!TranslateHknpPhysicsSystem(hugePayload.data(), hugePayload.size(), rejected, error));
    CHECK(error.find("out of range") != std::string::npos);
    const std::vector<Vec3> degenerate = {{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    const std::vector<uint8_t> degeneratePayload = MakeHknpPayload(degenerate, 4);
    error.clear();
    CHECK(!TranslateHknpPhysicsSystem(degeneratePayload.data(), degeneratePayload.size(), rejected, error));
    // TAG0 compound: instance rotation/scale/translation composed into merged child geometry.
    {
        const std::vector<uint8_t> compoundPayload = MakeHknpCompoundPayload();
        BhkShapeDesc compound;
        error.clear();
        CHECK(TranslateHknpPhysicsSystem(compoundPayload.data(), compoundPayload.size(), compound, error));
        CHECK(error.empty());
        CHECK(compound.kind == BhkShapeKind::Mesh);
        CHECK(compound.points.size() == 8u);
        if (compound.points.size() == 8u) {
            CHECK_NEAR(compound.points[0].x, 1.0, 1e-4); CHECK_NEAR(compound.points[1].x, 3.0, 1e-4);
            CHECK_NEAR(compound.points[2].y, 1.0, 1e-4); CHECK_NEAR(compound.points[3].z, 1.0, 1e-4);
            CHECK_NEAR(compound.points[4].x, -1.0, 1e-4);
            CHECK_NEAR(compound.points[5].x, -1.0, 1e-4); CHECK_NEAR(compound.points[5].z, -1.0, 1e-4);
            CHECK_NEAR(compound.points[6].y, 1.0, 1e-4);
            CHECK_NEAR(compound.points[7].x, 0.0, 1e-4); CHECK_NEAR(compound.points[7].z, 0.0, 1e-4);
        }
        CHECK(compound.indices.size() == 24u);
        std::printf("hknp: compound transform composition points=%zu indices=%zu ok\n", compound.points.size(),
                    compound.indices.size());
    }
    std::printf("hknp: convex hull ray y=%.2f, payload=%zu bytes\n", hit.point.y, payload.size());
}

void TestMoppAndLegacyLayouts()
{
    // bhkMoppBvTreeShape unwraps its child shape (bsVersion 83 has build_type).
    std::vector<TestBlock> blocks(4);
    blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
    blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, {0.0f, 4.0f, 0.0f}, kIdentity)};
    blocks[2] = TestBlock{"bhkMoppBvTreeShape", MakeMoppShape(3, true)};
    blocks[3] = TestBlock{"bhkBoxShape", MakeBoxShape({1.0f, 0.5f, 1.0f})};
    const std::vector<BhkBlockView> views = MakeViews(blocks);
    BhkBodyDesc desc;
    std::string error;
    CHECK(TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error));
    CHECK(error.empty());
    CHECK(desc.shape.kind == BhkShapeKind::Box);
    PhysicsWorld world;
    const BodyId id = SpawnBhkBody(world, desc, error);
    CHECK(id.IsValid());
    const RayHit hit = world.CastRay({0.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(hit.hit);
    CHECK_NEAR(hit.point.y, 4.5, 0.01);

    // bsVersion 34 uses the 550660 rigid body info and a mopp without build_type.
    std::vector<TestBlock> legacy(4);
    legacy[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
    legacy[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(34, 2, 7, {0.0f, 1.0f, 0.0f}, kIdentity)};
    legacy[2] = TestBlock{"bhkMoppBvTreeShape", MakeMoppShape(3, false)};
    legacy[3] = TestBlock{"bhkBoxShape", MakeBoxShape({1.0f, 0.5f, 1.0f})};
    const std::vector<BhkBlockView> legacyViews = MakeViews(legacy);
    BhkBodyDesc legacyDesc;
    CHECK(TranslateBhkCollisionObject(legacyViews.data(), legacyViews.size(), 0, 34, legacyDesc, error));
    CHECK(error.empty());
    CHECK(legacyDesc.shape.kind == BhkShapeKind::Box);
    CHECK_NEAR(legacyDesc.position.y, 1.0, 1e-5);
    PhysicsWorld legacyWorld;
    const BodyId legacyId = SpawnBhkBody(legacyWorld, legacyDesc, error);
    CHECK(legacyId.IsValid());
    const RayHit legacyHit = legacyWorld.CastRay({0.0f, 10.0f, 0.0f}, {0.0f, -20.0f, 0.0f});
    CHECK(legacyHit.hit);
    CHECK_NEAR(legacyHit.point.y, 1.5, 0.01);

    // bhkBlendCollisionObject carries two gain floats after the base 10 bytes.
    std::vector<uint8_t> blend = MakeCollisionObject(0, 1, 1);
    F32(blend, 1.0f);
    F32(blend, 1.0f);
    CHECK(blend.size() == 18);
    std::vector<TestBlock> blendBlocks(3);
    blendBlocks[0] = TestBlock{"bhkBlendCollisionObject", blend};
    blendBlocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
    blendBlocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1.0f, 1.0f, 1.0f})};
    const std::vector<BhkBlockView> blendViews = MakeViews(blendBlocks);
    BhkBodyDesc blendDesc;
    CHECK(TranslateBhkCollisionObject(blendViews.data(), blendViews.size(), 0, 83, blendDesc, error));
    CHECK(error.empty());
    CHECK(blendDesc.shape.kind == BhkShapeKind::Box);
    std::printf("mopp/legacy: ray y=%.2f, legacy ray y=%.2f\n", hit.point.y, legacyHit.point.y);
}

void TestMalformedAndUnsupported()
{
    auto expectReject = [](bool ok, const std::string &error, const char *label) {
        ++g_checks;
        if (ok || error.empty()) {
            std::fprintf(stderr, "FAIL: expected clean rejection for %s (ok=%d, error='%s')\n", label, int(ok),
                         error.c_str());
            ++g_failures;
        }
    };

    BhkBodyDesc desc;
    std::string error;

    // Null table, out-of-range index, missing/mistyped blocks.
    CHECK(!TranslateBhkCollisionObject(nullptr, 0, 0, 83, desc, error));
    CHECK(!error.empty());
    {
        std::vector<TestBlock> blocks(1);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 4, 83, desc, error);
        expectReject(ok, error, "collision object index out of range");
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error); // body ref 1 missing
        expectReject(ok, error, "missing body block");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", std::vector<uint8_t>(5, 0)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "truncated collision object");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"NiNode", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "unsupported collision object type");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"NiNode", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "body reference is not a rigid body");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", std::vector<uint8_t>(40, 0)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "truncated rigid body");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkNiTriStripsShape", std::vector<uint8_t>(64, 0)};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "unsupported shape type");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{nullptr, MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        bool ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "shape block without type");
    }

    // Shape-specific malformed payloads.
    error.clear();
    bool ok = TranslateSingle(83, "bhkBoxShape", std::vector<uint8_t>(16, 0), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "truncated bhkBoxShape");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1.0f, 0.0f, 1.0f}), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "zero box half extent");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1.0f, NAN, 1.0f}), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "NaN box half extent");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({-1.0f, 1.0f, 1.0f}), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "negative box half extent");

    error.clear();
    ok = TranslateSingle(83, "bhkSphereShape", MakeSphereShape(0.0f), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "zero sphere radius");
    error.clear();
    ok = TranslateSingle(83, "bhkSphereShape", MakeSphereShape(NAN), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "NaN sphere radius");
    error.clear();
    ok = TranslateSingle(83, "bhkSphereShape", std::vector<uint8_t>(4, 0), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "truncated bhkSphereShape");

    error.clear();
    ok = TranslateSingle(83, "bhkCapsuleShape", MakeCapsuleShape(0.0f, kZero, 0.0f, {0, 1, 0}, 0.0f), 7, kZero, kIdentity,
                         desc, error);
    expectReject(ok, error, "zero capsule radius");
    error.clear();
    ok = TranslateSingle(83, "bhkCapsuleShape", std::vector<uint8_t>(20, 0), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "truncated bhkCapsuleShape");

    error.clear();
    ok = TranslateSingle(83, "bhkConvexVerticesShape", MakeConvexVerticesShape({{0, 0, 0}, {1, 0, 0}}), 7, kZero,
                         kIdentity, desc, error);
    expectReject(ok, error, "convex hull with fewer than 4 vertices");
    error.clear();
    ok = TranslateSingle(83, "bhkConvexVerticesShape",
                         MakeConvexVerticesShape({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {NAN, 0, 1}}), 7, kZero, kIdentity,
                         desc, error);
    expectReject(ok, error, "non-finite convex hull vertex");
    error.clear();
    ok = TranslateSingle(83, "bhkConvexVerticesShape", std::vector<uint8_t>(20, 0), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "truncated bhkConvexVerticesShape");

    // MOPP wrapper errors: self-cycle, truncated payload, bad scale.
    {
        std::vector<TestBlock> cycle(3);
        cycle[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        cycle[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        cycle[2] = TestBlock{"bhkMoppBvTreeShape", MakeMoppShape(2, true)};
        const std::vector<BhkBlockView> views = MakeViews(cycle);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "self-referencing bhkMoppBvTreeShape");
    }
    {
        std::vector<TestBlock> truncated(3);
        truncated[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        truncated[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        std::vector<uint8_t> mopp = MakeMoppShape(3, true, 0);
        PutLeU32(mopp, 20, 32); // claims 32 bytes of MOPP data that are not present
        truncated[2] = TestBlock{"bhkMoppBvTreeShape", mopp};
        const std::vector<BhkBlockView> views = MakeViews(truncated);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "truncated bhkMoppBvTreeShape data");
    }
    {
        std::vector<TestBlock> blocks(4);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkMoppBvTreeShape", MakeMoppShape(3, true)};
        blocks[3] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        PutLeU32(blocks[2].data, 16, 0); // mopp scale = 0
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "zero mopp scale");
    }

    // Unsupported body generations and properties.
    error.clear();
    ok = TranslateSingle(130, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "bhkRigidBodyCInfo2014 (bsVersion 130)");
    error.clear();
    ok = TranslateSingle(55, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 7, kZero, kIdentity, desc, error);
    expectReject(ok, error, "unknown rigid body info layout");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 9, kZero, kIdentity, desc, error);
    expectReject(ok, error, "character motion type");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 0, kZero, kIdentity, desc, error);
    expectReject(ok, error, "invalid motion type 0");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 42, kZero, kIdentity, desc, error);
    expectReject(ok, error, "unknown motion type");
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity, 1, 3, 0)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "non-colliding response RESPONSE_NONE");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity, 1, 2, 0)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "non-colliding response RESPONSE_REPORTING");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity, 1, 1, 0x40)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "No Collision filter flag");
    }
    // Layer 15 and trigger layer 12 are not physical colliders.
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity, 15)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "non-collidable layer 15");
    }
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity, 12)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1, 1, 1})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "trigger layer 12");
    }
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 7, {NAN, 0.0f, 0.0f}, kIdentity, desc, error);
    expectReject(ok, error, "non-finite body translation");
    error.clear();
    ok = TranslateSingle(83, "bhkBoxShape", MakeBoxShape({1, 1, 1}), 7, kZero, {0.0f, 0.0f, 0.0f, 0.0f}, desc, error);
    expectReject(ok, error, "zero rigid body rotation");

    // Malformed compressed mesh data.
    const std::vector<Vec3> quad = {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}};
    const std::vector<uint16_t> quadIndices = {0, 2, 1, 0, 3, 2};
    auto meshBlocks = [](const std::vector<uint8_t> &data) {
        std::vector<TestBlock> b(4);
        b[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        b[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        b[2] = TestBlock{"bhkCompressedMeshShape", MakeCompressedMeshShape({1.0f, 1.0f, 1.0f}, 3)};
        b[3] = TestBlock{"bhkCompressedMeshShapeData", data};
        return b;
    };
    {
        auto blocks = meshBlocks(MakeCompressedMeshData(quad, quadIndices, 0.01f, 1, 16));
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "compressed mesh bad bits_per_index");
    }
    {
        auto blocks = meshBlocks(MakeCompressedMeshData(quad, quadIndices, 0.0f, 1));
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "compressed mesh zero quantization error");
    }
    {
        std::vector<uint8_t> data = MakeCompressedMeshData(quad, quadIndices, 0.01f, 1);
        PutLeU32(data, data.size() - 4u, 1u); // num_convex_piece_a != 0
        auto blocks = meshBlocks(data);
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "compressed mesh convex pieces unsupported");
    }
    {
        std::vector<uint8_t> data = MakeCompressedMeshData(quad, quadIndices, 0.01f, 1);
        data.resize(data.size() / 2u);
        auto blocks = meshBlocks(data);
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "truncated compressed mesh data");
    }
    {
        std::vector<uint8_t> data = MakeCompressedMeshData(quad, {0, 2, 9}, 0.01f, 1);
        auto blocks = meshBlocks(data);
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "compressed mesh index out of range");
    }
    {
        // Chunk references a missing data block.
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkCompressedMeshShape", MakeCompressedMeshShape({1, 1, 1}, 7)};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        error.clear();
        ok = TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error);
        expectReject(ok, error, "compressed mesh missing data block");
    }

    // Malformed hknp payloads.
    BhkShapeDesc shape;
    error.clear();
    CHECK(!TranslateHknpPhysicsSystem(nullptr, 0, shape, error));
    CHECK(!error.empty());
    const std::vector<uint8_t> validHknp =
        MakeHknpPayload({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 4);
    {
        std::vector<uint8_t> shortPayload(validHknp.begin(), validHknp.begin() + 20);
        error.clear();
        ok = TranslateHknpPhysicsSystem(shortPayload.data(), shortPayload.size(), shape, error);
        expectReject(ok, error, "truncated bhkPhysicsSystem");
    }
    {
        std::vector<uint8_t> badMagic = validHknp;
        badMagic[8] = 'X';
        error.clear();
        ok = TranslateHknpPhysicsSystem(badMagic.data(), badMagic.size(), shape, error);
        expectReject(ok, error, "bhkPhysicsSystem bad TAG0 magic");
    }
    {
        const std::vector<uint8_t> tooFew = MakeHknpPayload({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 3);
        error.clear();
        ok = TranslateHknpPhysicsSystem(tooFew.data(), tooFew.size(), shape, error);
        expectReject(ok, error, "hknp convex shape with fewer than 4 vertices");
    }
    {
        const std::vector<uint8_t> nonFinite = MakeHknpPayload({{0, 0, 0}, {NAN, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 4);
        error.clear();
        ok = TranslateHknpPhysicsSystem(nonFinite.data(), nonFinite.size(), shape, error);
        expectReject(ok, error, "hknp non-finite vertex");
    }

    // Truncation sweeps: no cut inside a valid block may crash or be accepted.
    {
        std::vector<TestBlock> blocks(3);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        blocks[2] = TestBlock{"bhkBoxShape", MakeBoxShape({1.0f, 1.0f, 1.0f})};
        const std::vector<uint8_t> fullBody = blocks[1].data;
        for (size_t len = 0; len < fullBody.size(); ++len) {
            blocks[1].data.assign(fullBody.begin(), fullBody.begin() + static_cast<ptrdiff_t>(len));
            const std::vector<BhkBlockView> views = MakeViews(blocks);
            error.clear();
            if (TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error) || error.empty()) {
                std::fprintf(stderr, "FAIL: truncated rigid body at %zu/%zu bytes was accepted\n", len, fullBody.size());
                ++g_failures;
                break;
            }
            ++g_checks;
        }
        blocks[1].data = fullBody;
        const std::vector<uint8_t> fullCollisionObject = blocks[0].data;
        for (size_t len = 0; len < fullCollisionObject.size(); ++len) {
            blocks[0].data.assign(fullCollisionObject.begin(),
                                  fullCollisionObject.begin() + static_cast<ptrdiff_t>(len));
            const std::vector<BhkBlockView> views = MakeViews(blocks);
            error.clear();
            if (TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error) || error.empty()) {
                std::fprintf(stderr, "FAIL: truncated collision object at %zu/%zu bytes was accepted\n", len,
                             fullCollisionObject.size());
                ++g_failures;
                break;
            }
            ++g_checks;
        }
    }
    {
        const std::vector<uint8_t> fullHknp =
            MakeHknpPayload({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 4);
        for (size_t len = 0; len < fullHknp.size(); ++len) {
            error.clear();
            if (TranslateHknpPhysicsSystem(fullHknp.data(), len, shape, error) || error.empty()) {
                std::fprintf(stderr, "FAIL: truncated bhkPhysicsSystem at %zu/%zu bytes was accepted\n", len,
                             fullHknp.size());
                ++g_failures;
                break;
            }
            ++g_checks;
        }
    }
    {
        const std::vector<uint8_t> fullMeshData = MakeCompressedMeshData(quad, quadIndices, 0.01f, 1);
        for (size_t len = 0; len < fullMeshData.size(); ++len) {
            auto blocks = meshBlocks(std::vector<uint8_t>(fullMeshData.begin(),
                                                         fullMeshData.begin() + static_cast<ptrdiff_t>(len)));
            const std::vector<BhkBlockView> views = MakeViews(blocks);
            error.clear();
            if (TranslateBhkCollisionObject(views.data(), views.size(), 0, 83, desc, error) || error.empty()) {
                std::fprintf(stderr, "FAIL: truncated bhkCompressedMeshShapeData at %zu/%zu bytes was accepted\n", len,
                             fullMeshData.size());
                ++g_failures;
                break;
            }
            ++g_checks;
        }
    }

    // Spawn rejections propagate errors instead of crashing.
    PhysicsWorld world;
    {
        BhkBodyDesc bad;
        bad.shape.kind = BhkShapeKind::Box;
        bad.shape.halfExtents = {1.0f, 0.0f, 1.0f};
        error.clear();
        CHECK(!SpawnBhkBody(world, bad, error).IsValid());
        CHECK(!error.empty());
    }
    {
        BhkBodyDesc bad;
        bad.shape.kind = BhkShapeKind::Sphere;
        bad.shape.radius = 1.0f;
        bad.position = {NAN, 0.0f, 0.0f};
        error.clear();
        CHECK(!SpawnBhkBody(world, bad, error).IsValid());
        CHECK(!error.empty());
    }
    std::printf("malformed/unsupported: %d checks so far\n", g_checks);
}

void TestM94ShapesAndDynamics()
{
    auto pushU16 = [](std::vector<uint8_t> &v, uint16_t x) {
        v.push_back(static_cast<uint8_t>(x & 0xffu));
        v.push_back(static_cast<uint8_t>((x >> 8) & 0xffu));
    };
    auto pushU32 = [](std::vector<uint8_t> &v, uint32_t x) {
        for (int i = 0; i < 4; ++i)
            v.push_back(static_cast<uint8_t>((x >> (i * 8)) & 0xffu));
    };
    auto pushF32 = [&](std::vector<uint8_t> &v, float f) {
        uint32_t u = 0;
        std::memcpy(&u, &f, 4);
        pushU32(v, u);
    };

    // 1. bhkListShape wrapping a bhkBoxShape via bhkSimpleShapePhantom
    std::vector<uint8_t> boxData;
    pushU32(boxData, 0u); // material
    pushF32(boxData, 0.01f); // radius
    pushU32(boxData, 0u); pushU32(boxData, 0u); // unused
    pushF32(boxData, 1.0f); pushF32(boxData, 2.0f); pushF32(boxData, 3.0f);
    pushF32(boxData, 0.0f);

    std::vector<uint8_t> listData;
    pushU32(listData, 1u); // numSubShapes
    pushU32(listData, 2u); // subShape[0] = box

    std::vector<uint8_t> phantomData;
    pushU32(phantomData, 1u); // shapeRef = list

    std::vector<uint8_t> colObj;
    pushU32(colObj, 0u); // target
    pushU16(colObj, 0u); // flags
    pushU32(colObj, 3u); // bodyRef = phantom

    const BhkBlockView listBlocks[] = {
        {"bhkCollisionObject", colObj.data(), colObj.size()},
        {"bhkListShape", listData.data(), listData.size()},
        {"bhkBoxShape", boxData.data(), boxData.size()},
        {"bhkSimpleShapePhantom", phantomData.data(), phantomData.size()},
    };
    BhkBodyDesc desc;
    std::string err;
    CHECK(TranslateBhkCollisionObject(listBlocks, 4, 0, 83u, desc, err));
    CHECK(desc.shape.kind == BhkShapeKind::Box && std::fabs(desc.shape.halfExtents.y - 2.0f) < 1e-4f);

    // 2a. bhkPackedNiTriStripsShape -> hkPackedNiTriStripsData (bsVersion=83: 8B tri + 1B unknownByte1)
    std::vector<uint8_t> stripsData;
    pushU32(stripsData, 1u); // 1 tri
    pushU16(stripsData, 0u); pushU16(stripsData, 1u); pushU16(stripsData, 2u);
    pushU16(stripsData, 0u); // weldInfo (no normal in bsVersion >= 34)
    pushU32(stripsData, 3u); // 3 verts
    stripsData.push_back(0u); // unknownByte1 before vertices (FO3/FNV/SSE)
    pushF32(stripsData, 0.0f); pushF32(stripsData, 0.0f); pushF32(stripsData, 0.0f);
    pushF32(stripsData, 1.0f); pushF32(stripsData, 0.0f); pushF32(stripsData, 0.0f);
    pushF32(stripsData, 0.0f); pushF32(stripsData, 1.0f); pushF32(stripsData, 0.0f);

    std::vector<uint8_t> packedShape;
    pushU16(packedShape, 0u); // numSubShapes
    pushU32(packedShape, 2u); // trailing dataRef = hkPackedNiTriStripsData

    std::vector<uint8_t> phantom2;
    pushU32(phantom2, 1u);
    const BhkBlockView packedBlocks[] = {
        {"bhkCollisionObject", colObj.data(), colObj.size()},
        {"bhkPackedNiTriStripsShape", packedShape.data(), packedShape.size()},
        {"hkPackedNiTriStripsData", stripsData.data(), stripsData.size()},
        {"bhkSimpleShapePhantom", phantom2.data(), phantom2.size()},
    };
    CHECK(TranslateBhkCollisionObject(packedBlocks, 4, 0, 83u, desc, err));
    CHECK(desc.shape.kind == BhkShapeKind::Mesh && desc.shape.points.size() == 3u && desc.shape.indices.size() == 3u);

    // 2b. Oblivion bsVersion=11: 20B tri (indices + weld + f32 normal[3]), no unknownByte1 before vertices
    std::vector<uint8_t> obStripsData;
    pushU32(obStripsData, 1u);
    pushU16(obStripsData, 0u); pushU16(obStripsData, 1u); pushU16(obStripsData, 2u);
    pushU16(obStripsData, 0u);
    pushF32(obStripsData, 0.0f); pushF32(obStripsData, 0.0f); pushF32(obStripsData, 1.0f);
    pushU32(obStripsData, 3u);
    pushF32(obStripsData, 0.0f); pushF32(obStripsData, 0.0f); pushF32(obStripsData, 0.0f);
    pushF32(obStripsData, 2.0f); pushF32(obStripsData, 0.0f); pushF32(obStripsData, 0.0f);
    pushF32(obStripsData, 0.0f); pushF32(obStripsData, 2.0f); pushF32(obStripsData, 0.0f);
    const BhkBlockView obPackedBlocks[] = {
        {"bhkCollisionObject", colObj.data(), colObj.size()},
        {"bhkPackedNiTriStripsShape", packedShape.data(), packedShape.size()},
        {"hkPackedNiTriStripsData", obStripsData.data(), obStripsData.size()},
        {"bhkSimpleShapePhantom", phantom2.data(), phantom2.size()},
    };
    CHECK(TranslateBhkCollisionObject(obPackedBlocks, 4, 0, 11u, desc, err));
    CHECK(desc.shape.kind == BhkShapeKind::Mesh && desc.shape.points.size() == 3u && desc.shape.indices.size() == 3u);
    CHECK(std::fabs(desc.shape.points[1].x - 2.0f) < 1e-4f);

    // 2c. bhkConvexListShape -> merges subshapes like bhkListShape
    std::vector<uint8_t> boxSub(32u, 0u);
    const auto putF32At = [](std::vector<uint8_t> &v, size_t off, float val) {
        std::memcpy(v.data() + off, &val, 4u);
    };
    putF32At(boxSub, 16u, 1.5f);
    putF32At(boxSub, 20u, 2.5f);
    putF32At(boxSub, 24u, 3.5f);
    std::vector<uint8_t> convexList;
    pushU32(convexList, 1u); // numSubShapes
    pushU32(convexList, 2u); // subShapeRef -> boxSub
    const BhkBlockView convexListBlocks[] = {
        {"bhkCollisionObject", colObj.data(), colObj.size()},
        {"bhkConvexListShape", convexList.data(), convexList.size()},
        {"bhkBoxShape", boxSub.data(), boxSub.size()},
        {"bhkSimpleShapePhantom", phantom2.data(), phantom2.size()},
    };
    CHECK(TranslateBhkCollisionObject(convexListBlocks, 4, 0, 34u, desc, err));
    CHECK(desc.shape.kind == BhkShapeKind::Box && std::fabs(desc.shape.halfExtents.x - 1.5f) < 1e-4f);

    // 2d. bhkNiTriStripsShape -> NiTriStripsData (4 verts, 1 strip len 4 -> 2 tris)
    std::vector<uint8_t> ntsd;
    pushU32(ntsd, 0u); // groupId
    pushU16(ntsd, 4u); // numVerts
    ntsd.push_back(0u); ntsd.push_back(0u); // keep, compress
    ntsd.push_back(1u); // hasVerts
    pushF32(ntsd, 0.0f); pushF32(ntsd, 0.0f); pushF32(ntsd, 0.0f);
    pushF32(ntsd, 1.0f); pushF32(ntsd, 0.0f); pushF32(ntsd, 0.0f);
    pushF32(ntsd, 0.0f); pushF32(ntsd, 1.0f); pushF32(ntsd, 0.0f);
    pushF32(ntsd, 1.0f); pushF32(ntsd, 1.0f); pushF32(ntsd, 0.0f);
    pushU16(ntsd, 0u); // flags (0 UV sets, no tangents)
    ntsd.push_back(0u); // hasNormals
    pushF32(ntsd, 0.0f); pushF32(ntsd, 0.0f); pushF32(ntsd, 0.0f); pushF32(ntsd, 1.0f); // bounds
    ntsd.push_back(0u); // hasColors
    pushU16(ntsd, 0u); // consistencyFlags
    pushU32(ntsd, 0xffffffffu); // additionalData (20.0.0.4+ / 20.2.0.7)
    pushU16(ntsd, 2u); // numTriangles
    pushU16(ntsd, 1u); // numStrips
    pushU16(ntsd, 4u); // stripLen
    ntsd.push_back(1u); // hasPoints
    pushU16(ntsd, 0u); pushU16(ntsd, 1u); pushU16(ntsd, 2u); pushU16(ntsd, 3u);

    std::vector<uint8_t> niStripsShape(48u, 0u);
    putF32At(niStripsShape, 32u, 2.0f);
    putF32At(niStripsShape, 36u, 2.0f);
    putF32At(niStripsShape, 40u, 2.0f);
    pushU32(niStripsShape, 1u); // numStripsData
    pushU32(niStripsShape, 2u); // stripsDataRef -> ntsd
    pushU32(niStripsShape, 0u); // numLayers
    const BhkBlockView niStripsBlocks[] = {
        {"bhkCollisionObject", colObj.data(), colObj.size()},
        {"bhkNiTriStripsShape", niStripsShape.data(), niStripsShape.size()},
        {"NiTriStripsData", ntsd.data(), ntsd.size()},
        {"bhkSimpleShapePhantom", phantom2.data(), phantom2.size()},
    };
    CHECK(TranslateBhkCollisionObject(niStripsBlocks, 4, 0, 34u, desc, err));
    CHECK(desc.shape.kind == BhkShapeKind::Mesh && desc.shape.points.size() == 4u && desc.shape.indices.size() == 6u);
    CHECK(std::fabs(desc.shape.points[1].x - 2.0f) < 1e-4f);

    // 3. gravityFactor == 0 keeps dynamic body floating
    PhysicsWorld world;
    BodySettings s;
    s.dynamic = true;
    s.position = {0.0f, 5.0f, 0.0f};
    s.mass = 10.0f;
    s.gravityFactor = 0.0f;
    const BodyId floating = world.AddSphere(0.5f, s);
    CHECK(floating.IsValid());
    for (int i = 0; i < 10; ++i)
        world.StepFixed();
    const Vec3 pos = world.GetPosition(floating);
    CHECK(std::fabs(pos.y - 5.0f) < 1e-3f);
    std::printf("M94 list/packed/phantom/gravity: ok\n");
}

void TestPhase4ShapesAndConstraints()
{
    auto putLeF32 = [](std::vector<uint8_t> &v, size_t off, float f) {
        uint32_t u = 0;
        std::memcpy(&u, &f, 4);
        v[off + 0] = static_cast<uint8_t>(u & 0xffu);
        v[off + 1] = static_cast<uint8_t>((u >> 8) & 0xffu);
        v[off + 2] = static_cast<uint8_t>((u >> 16) & 0xffu);
        v[off + 3] = static_cast<uint8_t>((u >> 24) & 0xffu);
    };
    auto pushVec4 = [](std::vector<uint8_t> &b, Vec3 v, float w) {
        F32(b, v.x); F32(b, v.y); F32(b, v.z); F32(b, w);
    };
    auto pushConstraintHeader = [&](std::vector<uint8_t> &b, uint32_t a, uint32_t c, uint32_t prio) {
        U32(b, 2u); U32(b, a); U32(b, c); U32(b, prio);
    };

    // bhkMoppBvTreeShape.scale is applied to the unwrapped child shape (non-unit scale = 2).
    {
        std::vector<TestBlock> blocks(4);
        blocks[0] = TestBlock{"bhkCollisionObject", MakeCollisionObject(0, 1, 1)};
        blocks[1] = TestBlock{"bhkRigidBodyT", MakeRigidBody(83, 2, 7, kZero, kIdentity)};
        std::vector<uint8_t> mopp = MakeMoppShape(3, true);
        putLeF32(mopp, 16u, 2.0f); // mopp scale
        blocks[2] = TestBlock{"bhkMoppBvTreeShape", mopp};
        blocks[3] = TestBlock{"bhkBoxShape", MakeBoxShape({1.0f, 0.5f, 2.0f})};
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        BhkBodyDesc desc;
        std::string error;
        CHECK(TranslateBhkCollisionObject(views.data(), views.size(), 0, 83u, desc, error));
        CHECK_NEAR(desc.shape.halfExtents.x, 2.0, 1e-4);
        CHECK_NEAR(desc.shape.halfExtents.y, 1.0, 1e-4);
        CHECK_NEAR(desc.shape.halfExtents.z, 4.0, 1e-4);
    }

    // bhkCapsuleShape per-end radii are decoded and spawn as a tapered capsule hull.
    {
        BhkBodyDesc desc;
        std::string error;
        CHECK(TranslateSingle(83u, "bhkCapsuleShape",
                              MakeCapsuleShape(0.3f, {-1.0f, 0.0f, 0.0f}, 0.5f, {1.0f, 0.0f, 0.0f}, 0.2f), 7,
                              kZero, kIdentity, desc, error));
        CHECK(desc.shape.kind == BhkShapeKind::Capsule);
        CHECK_NEAR(desc.shape.radius1, 0.5, 1e-5);
        CHECK_NEAR(desc.shape.radius2, 0.2, 1e-5);
        PhysicsWorld world;
        const BodyId body = SpawnBhkBody(world, desc, error);
        CHECK(body.IsValid());
        if (body.IsValid()) {
            const RayHit left = world.CastRay({-1.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f});
            const RayHit right = world.CastRay({1.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f});
            CHECK(left.hit && right.hit);
            CHECK_NEAR(left.point.y, 0.5, 0.03);
            CHECK_NEAR(right.point.y, 0.2, 0.03);
        }
    }

    // Constraint block translation: hinge, limited hinge, ragdoll, fixed, prismatic, malleable.
    {
        std::vector<TestBlock> blocks;
        // 0: hinge (modern 8-vector layout: axisA, perp1A, perp2A, pivotA, axisB, perp1B, perp2B, pivotB)
        {
            std::vector<uint8_t> b;
            pushConstraintHeader(b, 10, 11, 1);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0.5f, 0, 0}, 0);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0.5f, 0, 0}, 0);
            blocks.push_back(TestBlock{"bhkHingeConstraint", b});
        }
        // 1: limited hinge
        {
            std::vector<uint8_t> b;
            pushConstraintHeader(b, 10, 11, 1);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0, 1, 0}, 0);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0, 1, 0}, 0);
            F32(b, -0.5f); F32(b, 0.75f); F32(b, 2.0f); U8(b, 0u);
            blocks.push_back(TestBlock{"bhkLimitedHingeConstraint", b});
        }
        // 2: ragdoll
        {
            std::vector<uint8_t> b;
            pushConstraintHeader(b, 10, 11, 1);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, kZero, 0);
            pushVec4(b, {0, 0.5f, 0}, 0);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, kZero, 0);
            pushVec4(b, {0, 0.5f, 0}, 0);
            F32(b, 0.6f); F32(b, -0.2f); F32(b, 0.2f); F32(b, -0.4f); F32(b, 0.4f); F32(b, 10.0f); U8(b, 0u);
            blocks.push_back(TestBlock{"bhkRagdollConstraint", b});
        }
        // 3: fixed
        {
            std::vector<uint8_t> b;
            pushConstraintHeader(b, 10, 11, 1);
            blocks.push_back(TestBlock{"bhkFixedConstraint", b});
        }
        // 4: prismatic
        {
            std::vector<uint8_t> b;
            pushConstraintHeader(b, 10, 11, 1);
            pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0, 0, 0}, 0);
            pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0, 0, 0}, 0);
            F32(b, -1.0f); F32(b, 2.0f); F32(b, 0.5f); U8(b, 0u);
            blocks.push_back(TestBlock{"bhkPrismaticConstraint", b});
        }
        // 5: malleable wrapping a limited hinge (modern wrapper layout)
        {
            std::vector<uint8_t> b;
            pushConstraintHeader(b, 10, 11, 1); // outer bhkConstraint
            U32(b, 2u);                         // inner type: limited hinge
            pushConstraintHeader(b, 20, 21, 1); // inner BhkConstraintCInfo
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0, 0, 0}, 0);
            pushVec4(b, {0, 1, 0}, 0); pushVec4(b, {1, 0, 0}, 0); pushVec4(b, {0, 0, 1}, 0);
            pushVec4(b, {0, 0, 0}, 0);
            F32(b, -1.0f); F32(b, 1.25f); F32(b, 0.0f);
            blocks.push_back(TestBlock{"bhkMalleableConstraint", b});
        }
        const std::vector<BhkBlockView> views = MakeViews(blocks);
        std::vector<BhkConstraintDesc> out;
        std::string error;
        CHECK(TranslateBhkConstraints(views.data(), views.size(), 100u, out, error));
        CHECK(error.empty());
        CHECK(out.size() == 6u);
        if (out.size() == 6u) {
            CHECK(out[0].kind == BhkConstraintKind::Hinge);
            CHECK(out[0].entityBlockA == 10u && out[0].entityBlockB == 11u);
            CHECK_NEAR(out[0].axisA.y, 1.0, 1e-5);
            CHECK_NEAR(out[0].planeAxisA.x, 1.0, 1e-5);
            CHECK_NEAR(out[0].pivotA.x, 0.5, 1e-5);
            CHECK(out[1].kind == BhkConstraintKind::LimitedHinge);
            CHECK_NEAR(out[1].minAngle, -0.5, 1e-5);
            CHECK_NEAR(out[1].maxAngle, 0.75, 1e-5);
            CHECK_NEAR(out[1].maxFriction, 2.0, 1e-5);
            CHECK(out[2].kind == BhkConstraintKind::Ragdoll);
            CHECK_NEAR(out[2].coneMaxAngle, 0.6, 1e-5);
            CHECK_NEAR(out[2].twistMinAngle, -0.4, 1e-5);
            CHECK_NEAR(out[2].maxFriction, 10.0, 1e-5);
            CHECK(out[3].kind == BhkConstraintKind::Fixed);
            CHECK(out[4].kind == BhkConstraintKind::Prismatic);
            CHECK_NEAR(out[4].minDistance, -1.0, 1e-5);
            CHECK_NEAR(out[4].maxDistance, 2.0, 1e-5);
            CHECK(out[5].kind == BhkConstraintKind::LimitedHinge);
            CHECK(out[5].entityBlockA == 20u && out[5].entityBlockB == 21u);
            CHECK_NEAR(out[5].maxAngle, 1.25, 1e-5);
        }
    }

    // Instantiate translated constraint descriptors into Jolt and verify anchor/limits.
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {-2.0f, 1.0f, 0.0f}; // clear of the door's swing radius
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings doorSettings;
        doorSettings.dynamic = true;
        doorSettings.position = {0.5f, 1.0f, 0.0f};
        doorSettings.linearDamping = 0.0f;
        doorSettings.angularDamping = 0.0f;
        const BodyId door = world.AddBox({0.5f, 1.0f, 0.1f}, doorSettings);
        BhkConstraintDesc hinge;
        hinge.kind = BhkConstraintKind::LimitedHinge;
        hinge.pivotA = {2.0f, 0.0f, 0.0f}; // anchor world = (-2,1,0) + (2,0,0) = hinge at (0,1,0)
        hinge.axisA = {0.0f, 1.0f, 0.0f};
        hinge.planeAxisA = {1.0f, 0.0f, 0.0f};
        hinge.minAngle = 0.0f;
        hinge.maxAngle = 0.5f;
        std::string error;
        CHECK(InstantiateBhkConstraint(world, hinge, anchor, door, error));
        world.SetAngularVelocity(door, {0.0f, 4.0f, 0.0f});
        for (int i = 0; i < 120; ++i)
            world.StepFixed();
        const Quat rot = world.GetRotation(door);
        const float angle = 2.0f * std::atan2(rot.y, rot.w);
        CHECK(angle > 0.4f && angle < 0.62f);
        const Vec3 pos = world.GetPosition(door);
        CHECK_NEAR(pos.y, 1.0, 0.05);
        CHECK_NEAR(std::sqrt(pos.x * pos.x + pos.z * pos.z), 0.5, 0.06);

        // Ragdoll descriptor maps to SwingTwist; fixed descriptor anchors two bodies.
        BhkConstraintDesc rag;
        rag.kind = BhkConstraintKind::Ragdoll;
        rag.axisA = {0.0f, 1.0f, 0.0f};
        rag.planeAxisA = {1.0f, 0.0f, 0.0f};
        rag.coneMaxAngle = 0.4f;
        rag.twistMinAngle = -0.5f;
        rag.twistMaxAngle = 0.5f;
        CHECK(InstantiateBhkConstraint(world, rag, anchor, door, error));
        BhkConstraintDesc fixedC;
        fixedC.kind = BhkConstraintKind::Fixed;
        CHECK(InstantiateBhkConstraint(world, fixedC, anchor, door, error));
        CHECK(!InstantiateBhkConstraint(world, fixedC, anchor, anchor, error));
        CHECK(!error.empty());
    }
    std::printf("Phase4 shapes/constraints: mopp scale, tapered capsule, 6 constraint kinds, Jolt wiring ok\n");
}

void TestBhkSliderAndMotorBridge()
{
    using namespace openck;
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.5f, 0.0f};
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings moverSettings;
        moverSettings.dynamic = true;
        moverSettings.position = {0.3f, 5.0f, 0.0f};
        moverSettings.linearDamping = 0.0f;
        moverSettings.angularDamping = 0.0f;
        const BodyId mover = world.AddBox({0.1f, 0.1f, 0.1f}, moverSettings);
        BhkConstraintDesc slider;
        slider.kind = BhkConstraintKind::Prismatic;
        slider.pivotA = {0.2f, -0.5f, 0.0f}; // anchor world = (0.2, 5.0, 0)
        slider.axisA = {1.0f, 0.0f, 0.0f};
        slider.planeAxisA = {0.0f, 1.0f, 0.0f};
        slider.minDistance = -0.5f;
        slider.maxDistance = 1.0f;
        std::string error;
        CHECK(InstantiateBhkConstraint(world, slider, anchor, mover, error));
        world.SetLinearVelocity(mover, {3.0f, 0.0f, 0.0f});
        for (int i = 0; i < 180; ++i) world.StepFixed();
        Vec3 pos = world.GetPosition(mover);
        CHECK_NEAR(pos.x, 1.3f, 0.08f);
        CHECK_NEAR(pos.y, 5.0f, 0.05f);
        CHECK_NEAR(world.GetLinearVelocity(mover).x, 0.0f, 0.15f);
        world.SetLinearVelocity(mover, {-3.0f, 0.0f, 0.0f});
        for (int i = 0; i < 240; ++i) world.StepFixed();
        pos = world.GetPosition(mover);
        CHECK_NEAR(pos.x, -0.2f, 0.08f);
    }
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.5f, 0.0f};
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings moverSettings;
        moverSettings.dynamic = true;
        moverSettings.position = {0.3f, 5.0f, 0.0f};
        moverSettings.linearDamping = 0.0f;
        moverSettings.angularDamping = 0.0f;
        const BodyId mover = world.AddBox({0.1f, 0.1f, 0.1f}, moverSettings);
        BhkConstraintDesc slider;
        slider.kind = BhkConstraintKind::Prismatic;
        slider.pivotA = {0.2f, -0.5f, 0.0f};
        slider.axisA = {1.0f, 0.0f, 0.0f};
        slider.planeAxisA = {0.0f, 1.0f, 0.0f};
        slider.minDistance = -0.5f;
        slider.maxDistance = 2.0f;
        slider.motorEnabled = true;
        slider.motorTargetVelocity = 2.0f;
        slider.motorMaxForce = 200.0f;
        std::string error;
        CHECK(InstantiateBhkConstraint(world, slider, anchor, mover, error));
        for (int i = 0; i < 180; ++i) world.StepFixed();
        const Vec3 pos = world.GetPosition(mover);
        CHECK(pos.x > 1.5f);
        CHECK_NEAR(pos.x, 2.3f, 0.1f);
        CHECK_NEAR(pos.y, 5.0f, 0.05f);
        CHECK(std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z));
    }
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {-2.0f, 1.0f, 0.0f};
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings doorSettings;
        doorSettings.dynamic = true;
        doorSettings.position = {0.5f, 1.0f, 0.0f};
        doorSettings.linearDamping = 0.0f;
        doorSettings.angularDamping = 0.0f;
        const BodyId door = world.AddBox({0.5f, 1.0f, 0.1f}, doorSettings);
        BhkConstraintDesc hinge;
        hinge.kind = BhkConstraintKind::LimitedHinge;
        hinge.pivotA = {2.0f, 0.0f, 0.0f};
        hinge.axisA = {0.0f, 1.0f, 0.0f};
        hinge.planeAxisA = {1.0f, 0.0f, 0.0f};
        hinge.minAngle = 0.0f;
        hinge.maxAngle = 0.75f;
        hinge.motorEnabled = true;
        hinge.motorTargetVelocity = 2.0f;
        hinge.motorMaxForce = 40.0f;
        std::string error;
        CHECK(InstantiateBhkConstraint(world, hinge, anchor, door, error));
        for (int i = 0; i < 180; ++i) world.StepFixed();
        const Quat rot = world.GetRotation(door);
        const float angle = 2.0f * std::atan2(rot.y, rot.w);
        CHECK(angle > 0.55f);
        CHECK_NEAR(angle, 0.75f, 0.1f);
        CHECK_NEAR(world.GetPosition(door).y, 1.0f, 0.05f);
        CHECK(std::isfinite(angle));
    }
    std::printf("Phase4c constraint bridge: prismatic slider limits + slider/hinge velocity motors ok\n");
}

} // namespace

int main()
{
    PhysicsWorld::InitializeJolt();
    TestBoxAndTransform();
    TestSphere();
    TestCapsule();
    TestConvexVertices();
    TestCompressedMesh();
    TestHknpConvex();
    TestMoppAndLegacyLayouts();
    TestMalformedAndUnsupported();
    TestM94ShapesAndDynamics();
    TestPhase4ShapesAndConstraints();
    TestBhkSliderAndMotorBridge();
    PhysicsWorld::ShutdownJolt();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
