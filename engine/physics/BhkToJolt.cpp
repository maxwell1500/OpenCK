#include "BhkToJolt.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openck {
namespace {

constexpr uint32_t kMaxVertices = 1000000u;
constexpr uint32_t kMaxShapes = 1000000u;
constexpr uint32_t kMaxConstraints = 100000u;
constexpr uint32_t kMaxMoppBytes = 64u * 1024u * 1024u;
constexpr int kMaxShapeDepth = 16;
constexpr uint8_t kLayerTrigger = 12;
constexpr uint8_t kLayerNonCollidable = 15;
constexpr uint8_t kFilterNoCollision = 0x40;
constexpr uint8_t kResponseReporting = 2;
constexpr uint8_t kResponseNone = 3;

bool Fail(std::string &error, const std::string &message) {
    error = message;
    return false;
}

bool IsFinite(float value) { return std::isfinite(value); }
bool IsFinite(Vec3 value) { return IsFinite(value.x) && IsFinite(value.y) && IsFinite(value.z); }
bool IsFinite(Quat value) {
    return IsFinite(value.x) && IsFinite(value.y) && IsFinite(value.z) && IsFinite(value.w);
}

float Length(Quat q) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); }

Quat NormalizeOrIdentity(Quat q) {
    const float length = Length(q);
    if (length <= 1.0e-8f) {
        return {};
    }
    const float inv = 1.0f / length;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

Vec3 Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 uv = Cross(u, v);
    const Vec3 uuv = Cross(u, uv);
    return {v.x + 2.0f * (q.w * uv.x + uuv.x), v.y + 2.0f * (q.w * uv.y + uuv.y),
            v.z + 2.0f * (q.w * uv.z + uuv.z)};
}

Quat Multiply(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// Rotation taking unit vector 'from' to unit vector 'to'.
Quat FromTo(Vec3 from, Vec3 to) {
    const float dot = from.x * to.x + from.y * to.y + from.z * to.z;
    if (dot < -0.999999f) {
        Vec3 axis = std::fabs(from.x) < 0.9f ? Cross(from, {1.0f, 0.0f, 0.0f})
                                             : Cross(from, {0.0f, 1.0f, 0.0f});
        const float axisLength = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
        if (axisLength <= 1.0e-8f) {
            return {};
        }
        return {axis.x / axisLength, axis.y / axisLength, axis.z / axisLength, 0.0f};
    }
    const Vec3 axis = Cross(from, to);
    return NormalizeOrIdentity({axis.x, axis.y, axis.z, 1.0f + dot});
}

bool IsNonZero(Vec3 v) { return v.x * v.x + v.y * v.y + v.z * v.z > 1.0e-8f; }

float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void ScaleShape(BhkShapeDesc &shape, float scale) {
    shape.halfExtents = {shape.halfExtents.x * scale, shape.halfExtents.y * scale, shape.halfExtents.z * scale};
    shape.radius *= scale;
    shape.radius1 *= scale;
    shape.radius2 *= scale;
    shape.pointA = {shape.pointA.x * scale, shape.pointA.y * scale, shape.pointA.z * scale};
    shape.pointB = {shape.pointB.x * scale, shape.pointB.y * scale, shape.pointB.z * scale};
    for (Vec3 &p : shape.points)
        p = {p.x * scale, p.y * scale, p.z * scale};
}

struct Reader {
    const uint8_t *data;
    size_t size;
    size_t pos = 0;
    bool ok = true;

    Reader(const uint8_t *d, size_t s) : data(d), size(s) {}

    bool Has(size_t count) const { return pos <= size && count <= size - pos; }
    bool Skip(size_t count) {
        if (!Has(count)) {
            ok = false;
            return false;
        }
        pos += count;
        return true;
    }
    uint8_t U8() {
        if (!Has(1)) {
            ok = false;
            return 0;
        }
        return data[pos++];
    }
    uint16_t U16() {
        if (!Has(2)) {
            ok = false;
            return 0;
        }
        const uint16_t value = uint16_t(data[pos]) | (uint16_t(data[pos + 1]) << 8);
        pos += 2;
        return value;
    }
    uint32_t U32() {
        if (!Has(4)) {
            ok = false;
            return 0;
        }
        const uint32_t value = uint32_t(data[pos]) | (uint32_t(data[pos + 1]) << 8) |
                               (uint32_t(data[pos + 2]) << 16) | (uint32_t(data[pos + 3]) << 24);
        pos += 4;
        return value;
    }
    float F32() {
        const uint32_t raw = U32();
        float value = 0.0f;
        std::memcpy(&value, &raw, sizeof(value));
        return value;
    }
    Vec3 V3() {
        const float x = F32();
        const float y = F32();
        const float z = F32();
        return {x, y, z};
    }
    Vec3 V3SkipW() {
        const Vec3 value = V3();
        F32();
        return value;
    }
    Quat Q() {
        const float x = F32();
        const float y = F32();
        const float z = F32();
        const float w = F32();
        return {x, y, z, w};
    }
};

uint16_t LeU16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8u); }

uint32_t LeU32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

float LeF32(const uint8_t *p) {
    const uint32_t raw = LeU32(p);
    float value = 0.0f;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

uint32_t BeU32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

const BhkBlockView *BlockAt(const BhkBlockView *blocks, size_t blockCount, uint32_t index, const char *role,
                            std::string &error) {
    if (index >= blockCount) {
        error = std::string(role) + " block reference " + std::to_string(index) + " out of range (" +
                std::to_string(blockCount) + " blocks)";
        return nullptr;
    }
    const BhkBlockView &block = blocks[index];
    if (block.type == nullptr) {
        error = std::string(role) + " block " + std::to_string(index) + " has no type";
        return nullptr;
    }
    if (block.data == nullptr && block.size != 0) {
        error = std::string(role) + " block " + std::to_string(index) + " has null data";
        return nullptr;
    }
    return &block;
}

bool TranslateShape(const BhkBlockView *blocks, size_t blockCount, uint32_t shapeIndex, uint32_t bsVersion,
                    BhkShapeDesc &out, std::string &error, int depth);

bool TranslateBoxShape(const BhkBlockView &block, BhkShapeDesc &out, std::string &error) {
    if (block.size < 32) {
        return Fail(error, "truncated bhkBoxShape");
    }
    Reader r(block.data, block.size);
    r.Skip(16); // material, radius, unused_01
    const Vec3 dimensions = r.V3();
    if (!r.ok) {
        return Fail(error, "truncated bhkBoxShape");
    }
    if (!IsFinite(dimensions) || dimensions.x <= 0.0f || dimensions.y <= 0.0f || dimensions.z <= 0.0f) {
        return Fail(error, "bhkBoxShape dimensions must be finite and positive");
    }
    out = BhkShapeDesc{};
    out.kind = BhkShapeKind::Box;
    out.halfExtents = dimensions;
    return true;
}

bool TranslateSphereShape(const BhkBlockView &block, BhkShapeDesc &out, std::string &error) {
    if (block.size < 8) {
        return Fail(error, "truncated bhkSphereShape");
    }
    Reader r(block.data, block.size);
    r.Skip(4); // material
    const float radius = r.F32();
    if (!r.ok) {
        return Fail(error, "truncated bhkSphereShape");
    }
    if (!IsFinite(radius) || radius <= 0.0f) {
        return Fail(error, "bhkSphereShape radius must be finite and positive");
    }
    out = BhkShapeDesc{};
    out.kind = BhkShapeKind::Sphere;
    out.radius = radius;
    return true;
}

bool TranslateCapsuleShape(const BhkBlockView &block, BhkShapeDesc &out, std::string &error) {
    if (block.size < 48) {
        return Fail(error, "truncated bhkCapsuleShape");
    }
    Reader r(block.data, block.size);
    r.Skip(4); // material
    const float radius = r.F32();
    r.Skip(8); // unused_01
    const Vec3 firstPoint = r.V3();
    const float radius1 = r.F32();
    const Vec3 secondPoint = r.V3();
    const float radius2 = r.F32();
    if (!r.ok) {
        return Fail(error, "truncated bhkCapsuleShape");
    }
    if (!IsFinite(radius) || radius <= 0.0f || !IsFinite(radius1) || !IsFinite(radius2)) {
        return Fail(error, "bhkCapsuleShape radius must be finite and positive");
    }
    if (!IsFinite(firstPoint) || !IsFinite(secondPoint)) {
        return Fail(error, "bhkCapsuleShape points must be finite");
    }
    if (radius1 < 0.0f || radius2 < 0.0f) {
        return Fail(error, "bhkCapsuleShape per-end radius must be non-negative");
    }
    out = BhkShapeDesc{};
    out.kind = BhkShapeKind::Capsule;
    out.radius = radius;
    out.radius1 = radius1 > 0.0f ? radius1 : radius;
    out.radius2 = radius2 > 0.0f ? radius2 : radius;
    out.pointA = firstPoint;
    out.pointB = secondPoint;
    return true;
}

bool TranslateConvexVerticesShape(const BhkBlockView &block, BhkShapeDesc &out, std::string &error) {
    if (block.size < 36) {
        return Fail(error, "truncated bhkConvexVerticesShape");
    }
    Reader r(block.data, block.size);
    r.Skip(32); // material, radius, vertices_property, normals_property
    const uint32_t numVertices = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated bhkConvexVerticesShape");
    }
    if (numVertices > kMaxVertices) {
        return Fail(error, "bhkConvexVerticesShape vertex count out of range");
    }
    if (numVertices < 4) {
        return Fail(error, "bhkConvexVerticesShape needs at least 4 vertices");
    }
    if (!r.Has(size_t(numVertices) * 16u)) {
        return Fail(error, "truncated bhkConvexVerticesShape vertices");
    }
    BhkShapeDesc shape;
    shape.kind = BhkShapeKind::ConvexHull;
    shape.points.reserve(numVertices);
    for (uint32_t i = 0; i < numVertices; ++i) {
        const Vec3 point = r.V3();
        r.Skip(4); // w
        if (!r.ok) {
            return Fail(error, "truncated bhkConvexVerticesShape vertices");
        }
        if (!IsFinite(point)) {
            return Fail(error, "bhkConvexVerticesShape has a non-finite vertex");
        }
        shape.points.push_back(point);
    }
    const uint32_t numNormals = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated bhkConvexVerticesShape normals");
    }
    if (numNormals > kMaxVertices) {
        return Fail(error, "bhkConvexVerticesShape normal count out of range");
    }
    if (!r.Has(size_t(numNormals) * 16u)) {
        return Fail(error, "truncated bhkConvexVerticesShape normals");
    }
    out = std::move(shape);
    return true;
}

bool DecodeCompressedMeshData(const BhkBlockView &block, Vec3 scale, BhkShapeDesc &out, std::string &error) {
    struct ChunkTransform {
        Quat rotation;
        Vec3 translation;
    };
    Reader r(block.data, block.size);
    const uint32_t bitsPerIndex = r.U32();
    const uint32_t bitsPerWIndex = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated bhkCompressedMeshShapeData");
    }
    if (bitsPerIndex != 17u || bitsPerWIndex != 18u) {
        return Fail(error, "unsupported compressed mesh index format");
    }
    r.Skip(8); // mask_w_index, mask_index
    const float quantizationError = r.F32();
    if (!r.ok) {
        return Fail(error, "truncated bhkCompressedMeshShapeData");
    }
    if (!IsFinite(quantizationError) || quantizationError <= 0.0f) {
        return Fail(error, "invalid compressed mesh quantization error");
    }
    if (!r.Skip(32u + 2u)) { // HkAabb, welding_type, material_type
        return Fail(error, "truncated bhkCompressedMeshShapeData");
    }
    for (int width : {4, 2, 1}) {
        const uint32_t count = r.U32();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh material table");
        }
        if (count > kMaxVertices) {
            return Fail(error, "compressed mesh material table too large");
        }
        if (!r.Has(size_t(count) * size_t(width))) {
            return Fail(error, "truncated compressed mesh material table");
        }
        r.Skip(size_t(count) * size_t(width));
    }
    const uint32_t materialCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh materials");
    }
    if (materialCount > kMaxShapes) {
        return Fail(error, "compressed mesh material count out of range");
    }
    if (!r.Has(size_t(materialCount) * 8u)) {
        return Fail(error, "truncated compressed mesh materials");
    }
    std::vector<uint8_t> layers;
    layers.reserve(materialCount);
    for (uint32_t i = 0; i < materialCount; ++i) {
        r.Skip(4); // material
        layers.push_back(r.U8());
        r.Skip(3); // filter flags + group
    }
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh materials");
    }
    const uint32_t namedCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh named material count");
    }
    if (namedCount != 0) {
        return Fail(error, "named compressed mesh materials are unsupported");
    }
    const uint32_t transformCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh transform count");
    }
    if (transformCount > kMaxShapes) {
        return Fail(error, "compressed mesh transform count out of range");
    }
    if (!r.Has(size_t(transformCount) * 32u)) {
        return Fail(error, "truncated compressed mesh transforms");
    }
    std::vector<ChunkTransform> transforms;
    transforms.reserve(transformCount);
    for (uint32_t i = 0; i < transformCount; ++i) {
        const Vec3 translation = r.V3SkipW();
        const Quat rotation = r.Q();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh transforms");
        }
        if (!IsFinite(translation) || !IsFinite(rotation)) {
            return Fail(error, "non-finite compressed mesh transform");
        }
        transforms.push_back({NormalizeOrIdentity(rotation), translation});
    }
    const uint32_t bigVertexCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh big vertex count");
    }
    if (bigVertexCount > kMaxVertices) {
        return Fail(error, "compressed mesh big vertex count out of range");
    }
    if (!r.Has(size_t(bigVertexCount) * 16u)) {
        return Fail(error, "truncated compressed mesh big vertices");
    }
    BhkShapeDesc shape;
    shape.kind = BhkShapeKind::Mesh;
    shape.points.reserve(bigVertexCount);
    for (uint32_t i = 0; i < bigVertexCount; ++i) {
        Vec3 point = r.V3SkipW();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh big vertices");
        }
        if (!IsFinite(point)) {
            return Fail(error, "non-finite compressed mesh big vertex");
        }
        point.x *= scale.x;
        point.y *= scale.y;
        point.z *= scale.z;
        shape.points.push_back(point);
    }
    const uint32_t bigTriangleCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh big triangle count");
    }
    if (bigTriangleCount > kMaxVertices) {
        return Fail(error, "compressed mesh big triangle count out of range");
    }
    // Each big triangle is 3x u16 indices (6B) + u32 material (4B) + u16 welding (2B) = 12B.
    if (!r.Has(size_t(bigTriangleCount) * 12u)) {
        return Fail(error, "truncated compressed mesh big triangles");
    }
    for (uint32_t i = 0; i < bigTriangleCount; ++i) {
        const uint32_t a = r.U16();
        const uint32_t b = r.U16();
        const uint32_t c = r.U16();
        const uint32_t material = r.U32();
        r.Skip(2); // welding_info
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh big triangles");
        }
        if (material >= layers.size()) {
            return Fail(error, "big compressed triangle material out of range");
        }
        if (a >= bigVertexCount || b >= bigVertexCount || c >= bigVertexCount) {
            return Fail(error, "big compressed triangle index out of range");
        }
        if (layers[material] != kLayerNonCollidable && a != b && b != c && a != c) {
            shape.indices.push_back(a);
            shape.indices.push_back(b);
            shape.indices.push_back(c);
        }
    }
    const uint32_t chunkCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh chunk count");
    }
    if (chunkCount > kMaxShapes) {
        return Fail(error, "compressed mesh chunk count out of range");
    }
    for (uint32_t chunk = 0; chunk < chunkCount; ++chunk) {
        const Vec3 chunkTranslation = r.V3SkipW();
        const uint32_t material = r.U32();
        const uint16_t reference = r.U16();
        const uint16_t transformIndex = r.U16();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh chunk");
        }
        if (!IsFinite(chunkTranslation)) {
            return Fail(error, "non-finite compressed mesh chunk translation");
        }
        if (reference != 0xffffu) {
            return Fail(error, "referenced compressed chunk is unsupported");
        }
        if (material >= layers.size()) {
            return Fail(error, "compressed chunk material out of range");
        }
        if (transformIndex >= transforms.size()) {
            return Fail(error, "compressed chunk transform out of range");
        }
        const ChunkTransform &chunkTransform = transforms[transformIndex];
        const uint32_t coordinateCount = r.U32();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh chunk");
        }
        if (coordinateCount > kMaxVertices * 3u) {
            return Fail(error, "compressed mesh vertex limit exceeded");
        }
        if (coordinateCount % 3u != 0) {
            return Fail(error, "incomplete compressed mesh vertices");
        }
        const uint32_t vertexCount = coordinateCount / 3u;
        if (shape.points.size() + vertexCount > kMaxVertices) {
            return Fail(error, "compressed mesh vertex limit exceeded");
        }
        if (!r.Has(size_t(vertexCount) * 6u)) {
            return Fail(error, "truncated compressed mesh vertices");
        }
        const uint32_t baseVertex = static_cast<uint32_t>(shape.points.size());
        for (uint32_t i = 0; i < vertexCount; ++i) {
            const Vec3 quantized{float(r.U16()) * quantizationError, float(r.U16()) * quantizationError,
                                 float(r.U16()) * quantizationError};
            if (!r.ok) {
                return Fail(error, "truncated compressed mesh vertices");
            }
            const Vec3 local{chunkTranslation.x + quantized.x, chunkTranslation.y + quantized.y,
                             chunkTranslation.z + quantized.z};
            const Vec3 rotated = Rotate(chunkTransform.rotation, local);
            const Vec3 point{(rotated.x + chunkTransform.translation.x) * scale.x,
                             (rotated.y + chunkTransform.translation.y) * scale.y,
                             (rotated.z + chunkTransform.translation.z) * scale.z};
            if (!IsFinite(point)) {
                return Fail(error, "non-finite compressed mesh vertex");
            }
            shape.points.push_back(point);
        }
        const uint32_t indexCount = r.U32();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh chunk");
        }
        if (indexCount > kMaxVertices * 3u) {
            return Fail(error, "compressed mesh index limit exceeded");
        }
        if (!r.Has(size_t(indexCount) * 2u)) {
            return Fail(error, "truncated compressed mesh indices");
        }
        std::vector<uint32_t> indices;
        indices.reserve(indexCount);
        for (uint32_t i = 0; i < indexCount; ++i) {
            const uint16_t index = r.U16();
            if (index >= vertexCount) {
                return Fail(error, "compressed mesh index out of range");
            }
            indices.push_back(baseVertex + index);
        }
        const uint32_t stripCount = r.U32();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh strip count");
        }
        if (stripCount > kMaxVertices) {
            return Fail(error, "compressed mesh strip count out of range");
        }
        if (!r.Has(size_t(stripCount) * 2u)) {
            return Fail(error, "truncated compressed mesh strips");
        }
        std::vector<uint16_t> strips;
        strips.reserve(stripCount);
        for (uint32_t i = 0; i < stripCount; ++i) {
            strips.push_back(r.U16());
        }
        const uint32_t weldCount = r.U32();
        if (!r.ok) {
            return Fail(error, "truncated compressed mesh welding count");
        }
        if (weldCount > kMaxVertices * 3u) {
            return Fail(error, "compressed mesh welding count out of range");
        }
        if (!r.Has(size_t(weldCount) * 2u)) {
            return Fail(error, "truncated compressed mesh welding info");
        }
        r.Skip(size_t(weldCount) * 2u);
        const bool collidable = layers[material] != kLayerNonCollidable;
        size_t used = 0;
        for (uint16_t length : strips) {
            if (length < 3 || used + length > indices.size()) {
                return Fail(error, "invalid compressed strip length");
            }
            if (collidable) {
                for (size_t i = 0; i + 2 < length; ++i) {
                    const bool odd = (i % 2u) != 0;
                    const uint32_t a = indices[used + i + (odd ? 1u : 0u)];
                    const uint32_t b = indices[used + i + (odd ? 0u : 1u)];
                    const uint32_t c = indices[used + i + 2];
                    if (a != b && b != c && a != c) {
                        shape.indices.push_back(a);
                        shape.indices.push_back(b);
                        shape.indices.push_back(c);
                    }
                }
            }
            used += length;
        }
        if ((indices.size() - used) % 3u != 0) {
            return Fail(error, "incomplete compressed triangle tail");
        }
        if (collidable) {
            for (size_t tail = used; tail + 2 < indices.size(); tail += 3) {
                const uint32_t a = indices[tail];
                const uint32_t b = indices[tail + 1];
                const uint32_t c = indices[tail + 2];
                if (a != b && b != c && a != c) {
                    shape.indices.push_back(a);
                    shape.indices.push_back(b);
                    shape.indices.push_back(c);
                }
            }
        }
    }
    const uint32_t convexPieceCount = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated compressed mesh convex piece count");
    }
    if (convexPieceCount != 0) {
        return Fail(error, "compressed mesh convex pieces are unsupported");
    }
    if (r.pos != block.size) {
        return Fail(error, "unsupported trailing data in compressed mesh");
    }
    if (shape.indices.empty()) {
        return Fail(error, "compressed mesh has no physical triangles");
    }
    out = std::move(shape);
    return true;
}

bool TranslateCompressedMeshShape(const BhkBlockView *blocks, size_t blockCount, const BhkBlockView &block,
                                  BhkShapeDesc &out, std::string &error) {
    if (block.size < 56) {
        return Fail(error, "truncated bhkCompressedMeshShape");
    }
    Reader r(block.data, block.size);
    r.Skip(16); // target, user_data, radius, unknown_float_1
    const Vec3 scale = r.V3();
    r.F32();    // scale.w
    r.Skip(20); // radius_copy, scale_copy (Vector4)
    const uint32_t dataRef = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated bhkCompressedMeshShape");
    }
    if (!IsFinite(scale) || scale.x <= 0.0f || scale.y <= 0.0f || scale.z <= 0.0f) {
        return Fail(error, "invalid compressed mesh scale");
    }
    const BhkBlockView *dataBlock = BlockAt(blocks, blockCount, dataRef, "compressed mesh data", error);
    if (dataBlock == nullptr) {
        return false;
    }
    if (std::strcmp(dataBlock->type, "bhkCompressedMeshShapeData") != 0) {
        return Fail(error, std::string("bhkCompressedMeshShape references ") + dataBlock->type +
                               " instead of bhkCompressedMeshShapeData");
    }
    return DecodeCompressedMeshData(*dataBlock, scale, out, error);
}

bool TranslateMoppShape(const BhkBlockView *blocks, size_t blockCount, const BhkBlockView &block, uint32_t bsVersion,
                        BhkShapeDesc &out, std::string &error, int depth) {
    const size_t headerSize = (bsVersion > 34u) ? 41u : 40u;
    if (block.size < headerSize) {
        return Fail(error, "truncated bhkMoppBvTreeShape");
    }
    Reader r(block.data, block.size);
    const uint32_t childRef = r.U32();
    r.Skip(12); // unused_01
    const float scale = r.F32();
    const uint32_t dataSize = r.U32();
    r.Skip(16); // mopp_code.offset
    if (bsVersion > 34u) {
        r.U8(); // mopp_code.build_type
    }
    if (!r.ok) {
        return Fail(error, "truncated bhkMoppBvTreeShape");
    }
    if (!IsFinite(scale) || scale <= 0.0f) {
        return Fail(error, "bhkMoppBvTreeShape scale must be finite and positive");
    }
    if (dataSize > kMaxMoppBytes) {
        return Fail(error, "bhkMoppBvTreeShape MOPP data too large");
    }
    if (!r.Has(dataSize)) {
        return Fail(error, "truncated bhkMoppBvTreeShape MOPP data");
    }
    if (!TranslateShape(blocks, blockCount, childRef, bsVersion, out, error, depth + 1)) {
        return false;
    }
    if (scale != 1.0f) {
        ScaleShape(out, scale);
    }
    return true;
}

bool TranslateListShape(const BhkBlockView *blocks, size_t blockCount, const BhkBlockView &block, uint32_t bsVersion,
                        BhkShapeDesc &out, std::string &error, int depth) {
    // bhkListShape: numSubShapes(u32) + subShapeRefs[n](u32) + material(u32) ...
    if (block.size < 4u)
        return Fail(error, "truncated bhkListShape");
    Reader r(block.data, block.size);
    const uint32_t numSub = r.U32();
    if (!r.ok || numSub == 0u || numSub > 512u || !r.Has(size_t(numSub) * 4u))
        return Fail(error, "invalid bhkListShape subshape table");
    std::vector<uint32_t> refs(numSub);
    for (uint32_t i = 0; i < numSub; ++i)
        refs[i] = r.U32();

    BhkShapeDesc mergedMesh;
    mergedMesh.kind = BhkShapeKind::Mesh;
    bool haveFirst = false;
    BhkShapeDesc firstValid;
    for (uint32_t ref : refs) {
        BhkShapeDesc child;
        std::string childErr;
        if (!TranslateShape(blocks, blockCount, ref, bsVersion, child, childErr, depth + 1))
            continue;
        if (!haveFirst) {
            firstValid = child;
            haveFirst = true;
        }
        if (child.kind == BhkShapeKind::Mesh && !child.points.empty() && !child.indices.empty()) {
            const uint32_t base = static_cast<uint32_t>(mergedMesh.points.size());
            mergedMesh.points.insert(mergedMesh.points.end(), child.points.begin(), child.points.end());
            for (uint32_t idx : child.indices)
                mergedMesh.indices.push_back(base + idx);
        }
    }
    if (!mergedMesh.points.empty() && !mergedMesh.indices.empty()) {
        out = std::move(mergedMesh);
        return true;
    }
    if (haveFirst) {
        out = std::move(firstValid);
        return true;
    }
    return Fail(error, "bhkListShape contains no supported subshapes");
}

bool TranslateTransformShape(const BhkBlockView *blocks, size_t blockCount, const BhkBlockView &block,
                             uint32_t bsVersion, BhkShapeDesc &out, std::string &error, int depth) {
    // bhkTransformShape / bhkConvexTransformShape: shapeRef(u32) + material(u32) +
    // unknown(8B) + hkTransform 4x4 row-major floats (64B).
    if (block.size < 80u)
        return Fail(error, "truncated bhkTransformShape");
    Reader r(block.data, block.size);
    const uint32_t childRef = r.U32();
    r.Skip(12u); // material + radius/unused
    float m[16]{};
    for (int i = 0; i < 16; ++i)
        m[i] = r.F32();
    if (!r.ok)
        return Fail(error, "truncated bhkTransformShape matrix");
    if (!TranslateShape(blocks, blockCount, childRef, bsVersion, out, error, depth + 1))
        return false;
    auto xformPt = [&](const Vec3 &p) -> Vec3 {
        return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
                m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
    };
    if (out.kind == BhkShapeKind::Mesh || out.kind == BhkShapeKind::ConvexHull) {
        for (Vec3 &p : out.points)
            p = xformPt(p);
    } else if (out.kind == BhkShapeKind::Capsule) {
        out.pointA = xformPt(out.pointA);
        out.pointB = xformPt(out.pointB);
    } else if (out.kind == BhkShapeKind::Box) {
        const Vec3 axisX{m[0], m[1], m[2]};
        const Vec3 axisY{m[4], m[5], m[6]};
        const Vec3 axisZ{m[8], m[9], m[10]};
        out.halfExtents = {std::fabs(out.halfExtents.x) * std::sqrt(Dot(axisX, axisX)),
                           std::fabs(out.halfExtents.y) * std::sqrt(Dot(axisY, axisY)),
                           std::fabs(out.halfExtents.z) * std::sqrt(Dot(axisZ, axisZ))};
    }
    return true;
}

bool TranslatePackedNiTriStripsShape(const BhkBlockView *blocks, size_t blockCount, const BhkBlockView &block,
                                     uint32_t bsVersion, BhkShapeDesc &out, std::string &error) {
    // bhkPackedNiTriStripsShape: numSubShapes(u16) + subShapes(num*8B or 12B) +
    // unused(20B) + scale(3f32) + ... + dataRef(u32).
    // hkPackedNiTriStripsData TriangleData layout differs by bsVersion:
    //   bsVersion < 34 (Oblivion 11): u16 i0,i1,i2,weld + f32 normal[3] = 20B, no byte before vertices.
    //   bsVersion >= 34 (FO3/FNV/SSE): u16 i0,i1,i2,weld = 8B, then u8 unknownByte1 before vertices.
    if (block.size < 4u)
        return Fail(error, "truncated bhkPackedNiTriStripsShape");
    Reader r(block.data, block.size);
    const uint16_t numSub = r.U16();
    (void)numSub;
    // Locate referenced hkPackedNiTriStripsData block in trailing u32 refs.
    uint32_t dataRef = 0xffffffffu;
    if (block.size >= 4u) {
        Reader tail(block.data + block.size - 4u, 4u);
        const uint32_t candidate = tail.U32();
        if (candidate < blockCount && blocks[candidate].type != nullptr &&
            std::strcmp(blocks[candidate].type, "hkPackedNiTriStripsData") == 0) {
            dataRef = candidate;
        }
    }
    if (dataRef == 0xffffffffu)
        return Fail(error, "bhkPackedNiTriStripsShape has no valid hkPackedNiTriStripsData ref");
    const BhkBlockView &dataBlock = blocks[dataRef];
    if (dataBlock.size < 8u)
        return Fail(error, "truncated hkPackedNiTriStripsData");
    const bool modernLayout = bsVersion >= 34u;
    const size_t triStride = modernLayout ? 8u : 20u;
    Reader dr(dataBlock.data, dataBlock.size);
    const uint32_t numTris = dr.U32();
    if (!dr.ok || numTris == 0u || numTris > kMaxShapes || !dr.Has(size_t(numTris) * triStride))
        return Fail(error, "invalid hkPackedNiTriStripsData triangles");
    BhkShapeDesc shape;
    shape.kind = BhkShapeKind::Mesh;
    shape.indices.reserve(size_t(numTris) * 3u);
    for (uint32_t i = 0; i < numTris; ++i) {
        const uint16_t i0 = dr.U16();
        const uint16_t i1 = dr.U16();
        const uint16_t i2 = dr.U16();
        dr.Skip(modernLayout ? 2u : 14u); // weldInfo (+ Oblivion f32 normal[3])
        shape.indices.push_back(i0);
        shape.indices.push_back(i1);
        shape.indices.push_back(i2);
    }
    const uint32_t numVerts = dr.U32();
    if (modernLayout)
        (void)dr.U8(); // unknownByte1 (FO3/FNV/SSE)
    if (!dr.ok || numVerts == 0u || numVerts > kMaxVertices || !dr.Has(size_t(numVerts) * 12u))
        return Fail(error, "invalid hkPackedNiTriStripsData vertices");
    shape.points.reserve(numVerts);
    for (uint32_t i = 0; i < numVerts; ++i) {
        const Vec3 v = dr.V3();
        if (!dr.ok || !IsFinite(v))
            return Fail(error, "non-finite hkPackedNiTriStripsData vertex");
        shape.points.push_back(v);
    }
    for (uint32_t idx : shape.indices) {
        if (idx >= numVerts)
            return Fail(error, "hkPackedNiTriStripsData triangle index out of range");
    }
    out = std::move(shape);
    return true;
}

bool TranslateNiTriStripsShape(const BhkBlockView *blocks, size_t blockCount, const BhkBlockView &block,
                               uint32_t bsVersion, BhkShapeDesc &out, std::string &error) {
    // bhkNiTriStripsShape: material(4)+radius(4)+unused(20)+growBy(4)+scale(16)+numStripsData(4)+refs+numLayers(4)+layers
    if (block.size < 52u)
        return Fail(error, "truncated bhkNiTriStripsShape");
    Reader r(block.data, block.size);
    r.Skip(32u);
    float sx = r.F32();
    float sy = r.F32();
    float sz = r.F32();
    r.Skip(4u); // scale.w
    if (!std::isfinite(sx) || sx == 0.0f) sx = 1.0f;
    if (!std::isfinite(sy) || sy == 0.0f) sy = 1.0f;
    if (!std::isfinite(sz) || sz == 0.0f) sz = 1.0f;
    const uint32_t numStripsData = r.U32();
    if (!r.ok || numStripsData == 0u || numStripsData > 512u || !r.Has(size_t(numStripsData) * 4u))
        return Fail(error, "invalid bhkNiTriStripsShape strips data table");

    BhkShapeDesc merged;
    merged.kind = BhkShapeKind::Mesh;
    for (uint32_t si = 0; si < numStripsData; ++si) {
        const uint32_t dataRef = r.U32();
        if (dataRef >= blockCount || blocks[dataRef].type == nullptr ||
            std::strcmp(blocks[dataRef].type, "NiTriStripsData") != 0) {
            return Fail(error, "bhkNiTriStripsShape references invalid NiTriStripsData block");
        }
        const BhkBlockView &db = blocks[dataRef];
        Reader dr(db.data, db.size);
        dr.Skip(4u); // groupId
        const uint16_t numVerts = dr.U16();
        dr.Skip(2u); // keepFlags + compressFlags
        const uint8_t hasVerts = dr.U8();
        if (!dr.ok || numVerts == 0u || numVerts > kMaxVertices || hasVerts == 0u)
            return Fail(error, "invalid NiTriStripsData vertices");
        if (!dr.Has(size_t(numVerts) * 12u))
            return Fail(error, "truncated NiTriStripsData vertices");
        const uint32_t baseVert = static_cast<uint32_t>(merged.points.size());
        merged.points.reserve(merged.points.size() + numVerts);
        // Oblivion (bsVersion <= 11) bhkNiTriStripsShape references NiTriStripsData in raw game units,
        // while Oblivion Havok units are 7 game units (0.07 m). Convert vertices into Havok units so
        // ConvertBhkToEngine scales mixed shapes uniformly.
        const float toHavok = (bsVersion > 0u && bsVersion <= 11u) ? (1.0f / 7.0f) : 1.0f;
        for (uint16_t vi = 0; vi < numVerts; ++vi) {
            const Vec3 v = dr.V3();
            if (!dr.ok || !IsFinite(v))
                return Fail(error, "non-finite NiTriStripsData vertex");
            merged.points.push_back({v.x * sx * toHavok, v.y * sy * toHavok, v.z * sz * toHavok});
        }
        const uint16_t flags = dr.U16();
        const uint8_t hasNormals = dr.U8();
        if (!dr.ok)
            return Fail(error, "truncated NiTriStripsData normals flag");
        if (hasNormals != 0u) {
            const size_t normBytes = size_t(numVerts) * ((flags & 0x1000u) != 0u ? 36u : 12u);
            if (!dr.Skip(normBytes))
                return Fail(error, "truncated NiTriStripsData normals");
        }
        if (!dr.Skip(16u)) // bounding sphere
            return Fail(error, "truncated NiTriStripsData bounds");
        const uint8_t hasColors = dr.U8();
        if (!dr.ok || (hasColors != 0u && !dr.Skip(size_t(numVerts) * 16u)))
            return Fail(error, "truncated NiTriStripsData colors");
        const uint32_t numUvSets = flags & 0x3fu;
        if (numUvSets > 0u && !dr.Skip(size_t(numVerts) * numUvSets * 8u))
            return Fail(error, "truncated NiTriStripsData UVs");
        if (!dr.Skip(2u)) // consistencyFlags
            return Fail(error, "truncated NiTriStripsData consistency flags");

        auto tryParseTail = [&](bool withAdditionalData, std::vector<uint32_t> &outIndices) -> bool {
            Reader tr(db.data + dr.pos, db.size - dr.pos);
            if (withAdditionalData)
                tr.Skip(4u);
            tr.Skip(2u); // numTriangles
            const uint16_t numStrips = tr.U16();
            if (!tr.ok || numStrips == 0u || numStrips > 10000u || !tr.Has(size_t(numStrips) * 2u))
                return false;
            std::vector<uint16_t> lengths(numStrips);
            size_t totalPts = 0u;
            for (uint16_t k = 0; k < numStrips; ++k) {
                lengths[k] = tr.U16();
                totalPts += lengths[k];
            }
            const uint8_t hasPoints = tr.U8();
            if (!tr.ok || hasPoints > 1u)
                return false;
            if (hasPoints == 0u)
                return tr.pos == tr.size;
            if (!tr.Has(totalPts * 2u) || tr.pos + totalPts * 2u != tr.size)
                return false;
            outIndices.clear();
            for (uint16_t len : lengths) {
                if (len < 3u) {
                    tr.Skip(size_t(len) * 2u);
                    continue;
                }
                std::vector<uint16_t> strip(len);
                for (uint16_t k = 0; k < len; ++k) {
                    strip[k] = tr.U16();
                    if (strip[k] >= numVerts)
                        return false;
                }
                for (uint16_t k = 0; k + 2u < len; ++k) {
                    uint16_t i0 = strip[k];
                    uint16_t i1 = (k & 1u) ? strip[k + 2u] : strip[k + 1u];
                    uint16_t i2 = (k & 1u) ? strip[k + 1u] : strip[k + 2u];
                    if (i0 == i1 || i1 == i2 || i0 == i2)
                        continue;
                    outIndices.push_back(baseVert + i0);
                    outIndices.push_back(baseVert + i1);
                    outIndices.push_back(baseVert + i2);
                }
            }
            return true;
        };
        std::vector<uint32_t> triIdx;
        if (!tryParseTail(true, triIdx) && !tryParseTail(false, triIdx))
            return Fail(error, "invalid NiTriStripsData strips payload");
        merged.indices.insert(merged.indices.end(), triIdx.begin(), triIdx.end());
    }
    if (merged.points.empty() || merged.indices.empty())
        return Fail(error, "bhkNiTriStripsShape produced no triangles");
    out = std::move(merged);
    return true;
}

bool TranslateShape(const BhkBlockView *blocks, size_t blockCount, uint32_t shapeIndex, uint32_t bsVersion,
                    BhkShapeDesc &out, std::string &error, int depth) {
    if (depth > kMaxShapeDepth) {
        return Fail(error, "bhk shape reference depth exceeded (cycle?)");
    }
    const BhkBlockView *block = BlockAt(blocks, blockCount, shapeIndex, "shape", error);
    if (block == nullptr) {
        return false;
    }
    const std::string type(block->type);
    if (type == "bhkBoxShape") {
        return TranslateBoxShape(*block, out, error);
    }
    if (type == "bhkSphereShape") {
        return TranslateSphereShape(*block, out, error);
    }
    if (type == "bhkCapsuleShape") {
        return TranslateCapsuleShape(*block, out, error);
    }
    if (type == "bhkConvexVerticesShape") {
        return TranslateConvexVerticesShape(*block, out, error);
    }
    if (type == "bhkMoppBvTreeShape") {
        return TranslateMoppShape(blocks, blockCount, *block, bsVersion, out, error, depth);
    }
    if (type == "bhkCompressedMeshShape") {
        return TranslateCompressedMeshShape(blocks, blockCount, *block, out, error);
    }
    if (type == "bhkListShape" || type == "bhkConvexListShape") {
        return TranslateListShape(blocks, blockCount, *block, bsVersion, out, error, depth);
    }
    if (type == "bhkNiTriStripsShape") {
        return TranslateNiTriStripsShape(blocks, blockCount, *block, bsVersion, out, error);
    }
    if (type == "bhkTransformShape" || type == "bhkConvexTransformShape") {
        return TranslateTransformShape(blocks, blockCount, *block, bsVersion, out, error, depth);
    }
    if (type == "bhkPackedNiTriStripsShape") {
        return TranslatePackedNiTriStripsShape(blocks, blockCount, *block, bsVersion, out, error);
    }
    return Fail(error, "unsupported bhk shape block type '" + type + "'");
}

bool TranslateRigidBody(const BhkBlockView *blocks, size_t blockCount, uint32_t bodyIndex, uint32_t bsVersion,
                        BhkBodyDesc &out, std::string &error) {
    const BhkBlockView *bodyBlock = BlockAt(blocks, blockCount, bodyIndex, "rigid body", error);
    if (bodyBlock == nullptr) {
        return false;
    }
    const std::string bodyType(bodyBlock->type);
    if (bodyType != "bhkRigidBody" && bodyType != "bhkRigidBodyT") {
        return Fail(error, "collision object references " + bodyType + " instead of bhkRigidBody/bhkRigidBodyT");
    }
    Reader r(bodyBlock->data, bodyBlock->size);
    const uint32_t shapeRef = r.U32();     // 0
    const uint32_t worldFilter = r.U32();  // 4
    if (!r.Skip(20)) {                     // world object info (8..27)
        return Fail(error, "truncated " + bodyType);
    }
    const uint8_t entityResponse = r.U8(); // 28
    if (!r.Skip(3)) {                      // unused, process_contact_callback_delay
        return Fail(error, "truncated " + bodyType);
    }
    if (!r.ok) {
        return Fail(error, "truncated " + bodyType);
    }

    uint8_t infoResponse = 0;
    uint32_t infoFilter = 0;
    Vec3 translation{};
    Quat rotation{};
    Vec3 linearVelocity{};
    Vec3 angularVelocity{};
    float mass = 1.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    float friction = 0.5f;
    float restitution = 0.0f;
    float gravityFactor = 1.0f;
    uint8_t motionSystem = 0;

    if (bsVersion <= 34u) {
        // bhkRigidBodyCInfo550660, 20.x file layout (version >= 10.1.0.0).
        if (!r.Skip(4)) {
            return Fail(error, "truncated " + bodyType);
        }
        infoFilter = r.U32();
        if (!r.Skip(4)) {
            return Fail(error, "truncated " + bodyType);
        }
        infoResponse = r.U8();
        if (!r.Skip(1u + 2u + 4u)) { // unused_03, delay, unused_04
            return Fail(error, "truncated " + bodyType);
        }
        translation = r.V3SkipW();
        rotation = r.Q();
        linearVelocity = r.V3SkipW();
        angularVelocity = r.V3SkipW();
        if (!r.Skip(48u + 16u)) { // inertia_tensor, center
            return Fail(error, "truncated " + bodyType);
        }
        mass = r.F32();
        linearDamping = r.F32();
        angularDamping = r.F32();
        friction = r.F32();
        restitution = r.F32();
        if (!r.Skip(12)) { // max_linear_velocity, max_angular_velocity, penetration_depth
            return Fail(error, "truncated " + bodyType);
        }
        motionSystem = r.U8();
        if (!r.Skip(3u + 12u)) { // deactivator, solver, quality, unused_05
            return Fail(error, "truncated " + bodyType);
        }
    } else if (bsVersion >= 83u && bsVersion != 130u) {
        // bhkRigidBodyCInfo2010, 212 bytes.
        if (!r.Skip(4)) {
            return Fail(error, "truncated " + bodyType);
        }
        infoFilter = r.U32();
        if (!r.Skip(4u + 4u)) { // unused_02, unknown_int_1
            return Fail(error, "truncated " + bodyType);
        }
        infoResponse = r.U8();
        if (!r.Skip(1u + 2u)) { // unused_03, process_contact_callback_delay
            return Fail(error, "truncated " + bodyType);
        }
        translation = r.V3SkipW();
        rotation = r.Q();
        linearVelocity = r.V3SkipW();
        angularVelocity = r.V3SkipW();
        if (!r.Skip(48u + 16u)) { // inertia_tensor, center
            return Fail(error, "truncated " + bodyType);
        }
        mass = r.F32();
        linearDamping = r.F32();
        angularDamping = r.F32();
        if (!r.Skip(4)) { // time_factor
            return Fail(error, "truncated " + bodyType);
        }
        gravityFactor = r.F32();
        friction = r.F32();
        if (!r.Skip(4)) { // rolling_friction_multiplier
            return Fail(error, "truncated " + bodyType);
        }
        restitution = r.F32();
        if (!r.Skip(12)) { // max linear/angular velocity, penetration depth
            return Fail(error, "truncated " + bodyType);
        }
        motionSystem = r.U8();
        if (!r.Skip(7u + 12u)) { // remaining bytes of info + unused_04
            return Fail(error, "truncated " + bodyType);
        }
    } else if (bsVersion == 130u) {
        return Fail(error, "bhkRigidBodyCInfo2014 (bsVersion 130) is unsupported");
    } else {
        return Fail(error, "unsupported bhkRigidBody info layout for bsVersion " + std::to_string(bsVersion));
    }
    if (!r.ok) {
        return Fail(error, "truncated " + bodyType);
    }
    const uint32_t numConstraints = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated " + bodyType);
    }
    if (numConstraints > kMaxConstraints) {
        return Fail(error, "too many constraints in " + bodyType);
    }
    if (!r.Skip(size_t(numConstraints) * 4u)) {
        return Fail(error, "truncated " + bodyType + " constraint references");
    }
    if (bsVersion < 76u) {
        r.U32();
    } else {
        r.U16();
    }
    if (!r.ok) {
        return Fail(error, "truncated " + bodyType + " body flags");
    }

    const uint8_t worldLayer = uint8_t(worldFilter & 0xffu);
    const uint8_t worldFlags = uint8_t((worldFilter >> 8) & 0xffu);
    const uint8_t infoFlags = uint8_t((infoFilter >> 8) & 0xffu);
    if (entityResponse > 3u || infoResponse > 3u) {
        return Fail(error, "invalid collision response in " + bodyType);
    }
    if (entityResponse == kResponseReporting || entityResponse == kResponseNone ||
        infoResponse == kResponseReporting || infoResponse == kResponseNone) {
        return Fail(error, "non-colliding rigid body (collision response " +
                               std::to_string(infoResponse != 1u ? infoResponse : entityResponse) + ")");
    }
    if (((worldFlags | infoFlags) & kFilterNoCollision) != 0) {
        return Fail(error, "non-colliding rigid body (No Collision filter flag)");
    }
    if (bsVersion >= 83u) {
        if (worldLayer == kLayerTrigger) {
            return Fail(error, "trigger volume (layer 12) is not physical");
        }
        if (worldLayer == kLayerNonCollidable) {
            return Fail(error, "non-collidable rigid body layer (15)");
        }
    }
    if (!IsFinite(translation) || !IsFinite(rotation) || !IsFinite(linearVelocity) || !IsFinite(angularVelocity)) {
        return Fail(error, "non-finite rigid body transform or velocity");
    }
    if (!IsFinite(mass) || !IsFinite(linearDamping) || !IsFinite(angularDamping) || !IsFinite(friction) ||
        !IsFinite(restitution) || !IsFinite(gravityFactor)) {
        return Fail(error, "non-finite rigid body property");
    }
    if (mass < 0.0f) {
        return Fail(error, "negative rigid body mass");
    }
    if (friction < 0.0f || restitution < 0.0f || linearDamping < 0.0f || angularDamping < 0.0f) {
        return Fail(error, "negative rigid body property");
    }

    bool dynamic = false;
    switch (motionSystem) {
    case 1:
    case 2:
    case 3:
    case 4:
    case 5:
    case 8:
        dynamic = true;
        break;
    case 6:
    case 7:
        dynamic = false;
        break;
    case 0:
        return Fail(error, "invalid rigid body motion type 0");
    case 9:
        return Fail(error, "character motion type is unsupported");
    default:
        return Fail(error, "unsupported rigid body motion type " + std::to_string(motionSystem));
    }

    BhkBodyDesc body;
    body.dynamic = dynamic;
    body.linearVelocity = linearVelocity;
    body.angularVelocity = angularVelocity;
    body.friction = friction;
    body.restitution = restitution;
    body.linearDamping = linearDamping;
    body.angularDamping = angularDamping;
    body.mass = mass;
    body.gravityFactor = gravityFactor;
    if (bodyType == "bhkRigidBodyT") {
        // Plain bhkRigidBody ignores the info translation/rotation, matching Blender's
        // importer; only bhkRigidBodyT contributes a body transform.
        if (Length(rotation) <= 1.0e-6f) {
            return Fail(error, "invalid rigid body rotation (zero length)");
        }
        body.position = translation;
        body.rotation = NormalizeOrIdentity(rotation);
    }
    if (!TranslateShape(blocks, blockCount, shapeRef, bsVersion, body.shape, error, 0)) {
        return false;
    }
    out = std::move(body);
    return true;
}

bool ValidateBodyDesc(const BhkBodyDesc &body, std::string &error) {
    if (!IsFinite(body.position) || !IsFinite(body.linearVelocity) || !IsFinite(body.angularVelocity)) {
        return Fail(error, "non-finite body position or velocity");
    }
    if (!IsFinite(body.rotation)) {
        return Fail(error, "non-finite body rotation");
    }
    if (!IsFinite(body.friction) || !IsFinite(body.restitution) || !IsFinite(body.linearDamping) ||
        !IsFinite(body.angularDamping) || !IsFinite(body.mass) || !IsFinite(body.gravityFactor)) {
        return Fail(error, "non-finite body property");
    }
    if (body.friction < 0.0f || body.restitution < 0.0f || body.linearDamping < 0.0f ||
        body.angularDamping < 0.0f || body.mass < 0.0f) {
        return Fail(error, "negative body property");
    }
    const BhkShapeDesc &shape = body.shape;
    switch (shape.kind) {
    case BhkShapeKind::Box:
        if (!IsFinite(shape.halfExtents) || shape.halfExtents.x <= 0.0f || shape.halfExtents.y <= 0.0f ||
            shape.halfExtents.z <= 0.0f) {
            return Fail(error, "box half extents must be finite and positive");
        }
        break;
    case BhkShapeKind::Sphere:
        if (!IsFinite(shape.radius) || shape.radius <= 0.0f) {
            return Fail(error, "sphere radius must be finite and positive");
        }
        break;
    case BhkShapeKind::Capsule:
        if (!IsFinite(shape.radius) || shape.radius <= 0.0f) {
            return Fail(error, "capsule radius must be finite and positive");
        }
        if (!IsFinite(shape.radius1) || !IsFinite(shape.radius2) || shape.radius1 < 0.0f || shape.radius2 < 0.0f) {
            return Fail(error, "capsule per-end radius must be finite and non-negative");
        }
        if (!IsFinite(shape.pointA) || !IsFinite(shape.pointB)) {
            return Fail(error, "capsule points must be finite");
        }
        break;
    case BhkShapeKind::ConvexHull:
        if (shape.points.size() < 4) {
            return Fail(error, "convex hull needs at least 4 points");
        }
        for (const Vec3 &point : shape.points) {
            if (!IsFinite(point)) {
                return Fail(error, "convex hull point is not finite");
            }
        }
        break;
    case BhkShapeKind::Mesh:
        if (shape.points.empty() || shape.indices.empty() || shape.indices.size() % 3u != 0) {
            return Fail(error, "triangle mesh needs vertices and a non-empty multiple of 3 indices");
        }
        for (const Vec3 &point : shape.points) {
            if (!IsFinite(point)) {
                return Fail(error, "triangle mesh vertex is not finite");
            }
        }
        for (uint32_t index : shape.indices) {
            if (index >= shape.points.size()) {
                return Fail(error, "triangle mesh index out of range");
            }
        }
        break;
    default:
        return Fail(error, "unsupported bhk shape kind");
    }
    return true;
}

struct ConstraintVec {
    Vec3 pivotA{}, pivotB{};
    Vec3 axisA{}, axisB{};
    Vec3 planeA{}, planeB{};
};

bool ReadConstraintVectors(Reader &r, const int order[8], int count, ConstraintVec &v, std::string &error,
                           const char *what) {
    Vec3 vec[8];
    for (int i = 0; i < count; ++i) {
        vec[i] = r.V3SkipW();
        if (!r.ok)
            return Fail(error, std::string("truncated ") + what);
        if (!IsFinite(vec[i]))
            return Fail(error, std::string("non-finite vector in ") + what);
    }
    for (int i = 0; i < count; ++i) {
        switch (order[i]) {
        case 0: v.pivotA = vec[i]; break;
        case 1: v.pivotB = vec[i]; break;
        case 2: v.axisA = vec[i]; break;
        case 3: v.axisB = vec[i]; break;
        case 4: v.planeA = vec[i]; break;
        case 5: v.planeB = vec[i]; break;
        case 6: break; // motor vector / unused
        default: break;
        }
    }
    return true;
}

bool ParseConstraintSubtype(Reader &r, uint32_t typeCode, bool legacy, bool allowMotor, BhkConstraintDesc &out,
                            std::string &error) {
    ConstraintVec v;
    switch (typeCode) {
    case 0: { // ball and socket -> fixed point (pivotA, pivotB)
        const int order[2] = {0, 1};
        if (!ReadConstraintVectors(r, order, 2, v, error, "bhkBallAndSocketConstraint"))
            return false;
        out.kind = BhkConstraintKind::Fixed;
        out.pivotA = v.pivotA;
        out.pivotB = v.pivotB;
        return true;
    }
    case 1: { // hinge
        if (legacy) {
            const int order[5] = {0, 4, 6, 1, 3};
            if (!ReadConstraintVectors(r, order, 5, v, error, "bhkHingeConstraint"))
                return false;
            out.axisA = Cross(v.planeA, {0.0f, 0.0f, 1.0f});
            if (!IsNonZero(out.axisA))
                out.axisA = {1.0f, 0.0f, 0.0f};
            out.planeAxisB = v.planeA;
        } else {
            const int order[8] = {2, 4, 6, 0, 3, 5, 6, 1};
            if (!ReadConstraintVectors(r, order, 8, v, error, "bhkHingeConstraint"))
                return false;
        }
        out.kind = BhkConstraintKind::Hinge;
        out.pivotA = v.pivotA;
        out.pivotB = v.pivotB;
        out.axisA = v.axisA;
        out.axisB = v.axisB;
        out.planeAxisA = v.planeA;
        out.planeAxisB = v.planeB;
        if (allowMotor && r.Has(1u))
            out.motorType = r.U8();
        return true;
    }
    case 2: { // limited hinge
        if (legacy) {
            const int order[7] = {0, 2, 4, 6, 1, 3, 5};
            if (!ReadConstraintVectors(r, order, 7, v, error, "bhkLimitedHingeConstraint"))
                return false;
            out.planeAxisB = v.planeB;
        } else {
            const int order[8] = {2, 4, 6, 0, 3, 5, 6, 1};
            if (!ReadConstraintVectors(r, order, 8, v, error, "bhkLimitedHingeConstraint"))
                return false;
        }
        out.kind = BhkConstraintKind::LimitedHinge;
        out.pivotA = v.pivotA;
        out.pivotB = v.pivotB;
        out.axisA = v.axisA;
        out.axisB = v.axisB;
        out.planeAxisA = v.planeA;
        out.planeAxisB = v.planeB;
        out.minAngle = r.F32();
        out.maxAngle = r.F32();
        out.maxFriction = r.F32();
        if (!r.ok)
            return Fail(error, "truncated bhkLimitedHingeConstraint limits");
        if (!IsFinite(out.minAngle) || !IsFinite(out.maxAngle) || !IsFinite(out.maxFriction))
            return Fail(error, "non-finite bhkLimitedHingeConstraint limits");
        if (allowMotor && r.Has(1u))
            out.motorType = r.U8(); // BhkConstraintMotorCInfo type byte
        return true;
    }
    case 6: { // prismatic
        if (legacy) {
            const int order[8] = {0, 6, 4, 2, 3, 1, 6, 5};
            if (!ReadConstraintVectors(r, order, 8, v, error, "bhkPrismaticConstraint"))
                return false;
        } else {
            const int order[8] = {2, 6, 4, 0, 3, 6, 5, 1};
            if (!ReadConstraintVectors(r, order, 8, v, error, "bhkPrismaticConstraint"))
                return false;
        }
        out.kind = BhkConstraintKind::Prismatic;
        out.pivotA = v.pivotA;
        out.pivotB = v.pivotB;
        out.axisA = v.axisA;
        out.axisB = v.axisB;
        out.planeAxisA = v.planeA;
        out.planeAxisB = v.planeB;
        out.minDistance = r.F32();
        out.maxDistance = r.F32();
        out.maxFriction = r.F32();
        if (!r.ok || !IsFinite(out.minDistance) || !IsFinite(out.maxDistance) || !IsFinite(out.maxFriction))
            return Fail(error, "invalid bhkPrismaticConstraint limits");
        if (allowMotor && r.Has(1u))
            out.motorType = r.U8();
        return true;
    }
    case 7: { // ragdoll
        if (legacy) {
            const int order[6] = {0, 1, 4, 2, 3, 5};
            if (!ReadConstraintVectors(r, order, 6, v, error, "bhkRagdollConstraint"))
                return false;
        } else {
            const int order[8] = {2, 4, 6, 0, 3, 5, 6, 1};
            if (!ReadConstraintVectors(r, order, 8, v, error, "bhkRagdollConstraint"))
                return false;
        }
        out.kind = BhkConstraintKind::Ragdoll;
        out.pivotA = v.pivotA;
        out.pivotB = v.pivotB;
        out.axisA = v.axisA;
        out.axisB = v.axisB;
        out.planeAxisA = v.planeA;
        out.planeAxisB = v.planeB;
        out.coneMaxAngle = r.F32();
        out.planeMinAngle = r.F32();
        out.planeMaxAngle = r.F32();
        out.twistMinAngle = r.F32();
        out.twistMaxAngle = r.F32();
        out.maxFriction = r.F32();
        if (!r.ok || !IsFinite(out.coneMaxAngle) || !IsFinite(out.planeMinAngle) || !IsFinite(out.planeMaxAngle) ||
            !IsFinite(out.twistMinAngle) || !IsFinite(out.twistMaxAngle) || !IsFinite(out.maxFriction))
            return Fail(error, "invalid bhkRagdollConstraint limits");
        if (allowMotor && r.Has(1u))
            out.motorType = r.U8();
        return true;
    }
    case 8: { // stiff spring -> fixed point at pivot A
        const int order[2] = {0, 1};
        if (!ReadConstraintVectors(r, order, 2, v, error, "bhkStiffSpringConstraint"))
            return false;
        const float length = r.F32();
        if (!r.ok || !IsFinite(length))
            return Fail(error, "invalid bhkStiffSpringConstraint length");
        out.kind = BhkConstraintKind::Fixed;
        out.pivotA = v.pivotA;
        out.pivotB = v.pivotB;
        return true;
    }
    default:
        return Fail(error, "unsupported constraint type " + std::to_string(typeCode));
    }
}

bool ParseConstraintBlock(const BhkBlockView &block, uint32_t bsVersion, BhkConstraintDesc &out, std::string &error) {
    const std::string type(block.type);
    Reader r(block.data, block.size);
    if (type == "bhkMalleableConstraint") {
        if (!r.Has(4u))
            return Fail(error, "truncated bhkMalleableConstraint");
        const uint32_t first = r.U32();
        uint32_t innerType = first;
        uint32_t entityA = 0xffffffffu, entityB = 0xffffffffu;
        if (first == 2u) {
            // Modern wrapper: outer BhkConstraintCInfo (num_entities=2, eA, eB, priority),
            // then BhkMalleableConstraintCInfo (type, inner constraint info, subtype payload...).
            if (!r.Has(24u))
                return Fail(error, "truncated bhkMalleableConstraint");
            const uint32_t outerA = r.U32();
            const uint32_t outerB = r.U32();
            r.U32(); // outer priority
            innerType = r.U32();
            r.U32(); // inner num_entities
            entityA = r.U32();
            entityB = r.U32();
            r.U32(); // inner priority
            if (entityA == 0xffffffffu || entityB == 0xffffffffu) {
                entityA = outerA;
                entityB = outerB;
            }
        } else {
            // Legacy layout: innerType, entityA, entityB, priority, subType, inner header.
            entityA = r.U32();
            entityB = r.U32();
            r.U32(); // priority
            if (!r.ok || !r.Has(4u))
                return Fail(error, "truncated bhkMalleableConstraint");
            const uint32_t subType = r.U32();
            if (subType >= 1u && subType <= 13u)
                innerType = subType;
            r.Skip(16u);
        }
        if (!r.ok)
            return Fail(error, "truncated bhkMalleableConstraint");
        out = BhkConstraintDesc{};
        out.entityBlockA = entityA;
        out.entityBlockB = entityB;
        const bool allowMotor = (bsVersion > 16u);
        if (!ParseConstraintSubtype(r, innerType, bsVersion <= 16u, allowMotor, out, error))
            return false;
        return true;
    }
    const uint32_t numEntities = r.U32();
    if (!r.ok)
        return Fail(error, "truncated " + type);
    if (numEntities != 2u)
        return Fail(error, type + " must reference exactly two entities");
    const uint32_t entityA = r.U32();
    const uint32_t entityB = r.U32();
    r.U32(); // priority
    if (!r.ok)
        return Fail(error, "truncated " + type);
    out = BhkConstraintDesc{};
    out.entityBlockA = entityA;
    out.entityBlockB = entityB;
    const bool legacy = bsVersion <= 16u;
    uint32_t typeCode = 0;
    if (type == "bhkHingeConstraint")
        typeCode = 1;
    else if (type == "bhkLimitedHingeConstraint")
        typeCode = 2;
    else if (type == "bhkPrismaticConstraint")
        typeCode = 6;
    else if (type == "bhkRagdollConstraint")
        typeCode = 7;
    else if (type == "bhkStiffSpringConstraint")
        typeCode = 8;
    else if (type == "bhkBallAndSocketConstraint")
        typeCode = 0;
    else if (type == "bhkFixedConstraint") {
        out.kind = BhkConstraintKind::Fixed;
        out.pivotA = {};
        out.pivotB = {};
        return true;
    } else {
        return Fail(error, "unsupported constraint block '" + type + "'");
    }
    if (!ParseConstraintSubtype(r, typeCode, legacy, !legacy, out, error))
        return false;
    if (out.kind == BhkConstraintKind::Fixed && type == "bhkBallAndSocketConstraint")
        return true;
    return true;
}

} // namespace

bool TranslateBhkConstraints(const BhkBlockView *blocks, size_t blockCount, uint32_t bsVersion,
                             std::vector<BhkConstraintDesc> &out, std::string &error) {
    out.clear();
    error.clear();
    if (blocks == nullptr && blockCount != 0u)
        return Fail(error, "no block table provided");
    for (size_t i = 0; i < blockCount; ++i) {
        const BhkBlockView &block = blocks[i];
        if (block.type == nullptr)
            continue;
        const std::string_view type(block.type);
        const bool isConstraint = type == "bhkHingeConstraint" || type == "bhkLimitedHingeConstraint" ||
                                  type == "bhkRagdollConstraint" || type == "bhkFixedConstraint" ||
                                  type == "bhkPrismaticConstraint" || type == "bhkMalleableConstraint" ||
                                  type == "bhkBallAndSocketConstraint" || type == "bhkStiffSpringConstraint";
        if (!isConstraint)
            continue;
        if (block.data == nullptr && block.size != 0)
            return Fail(error, std::string("constraint block ") + std::string(block.type) + " has null data");
        BhkConstraintDesc desc;
        std::string parseError;
        if (!ParseConstraintBlock(block, bsVersion, desc, parseError))
            return Fail(error, std::string(block.type) + " block " + std::to_string(i) + ": " + parseError);
        out.push_back(desc);
    }
    return true;
}

bool InstantiateBhkConstraint(PhysicsWorld &world, const BhkConstraintDesc &constraint, BodyId bodyA, BodyId bodyB,
                              std::string &error) {
    error.clear();
    if (!bodyA.IsValid() || !bodyB.IsValid() || bodyA.value == bodyB.value) {
        error = "constraint requires two distinct live bodies";
        return false;
    }
    const Vec3 posA = world.GetPosition(bodyA);
    const Quat rotA = world.GetRotation(bodyA);
    const Vec3 localPivot = Rotate(rotA, constraint.pivotA);
    const Vec3 anchor{posA.x + localPivot.x, posA.y + localPivot.y, posA.z + localPivot.z};
    auto orthonormal = [](Vec3 axis, Vec3 ref) -> Vec3 {
        const float len = std::sqrt(Dot(axis, axis));
        if (len <= 1.0e-8f)
            return {};
        axis = {axis.x / len, axis.y / len, axis.z / len};
        ref = {ref.x - axis.x * Dot(ref, axis), ref.y - axis.y * Dot(ref, axis), ref.z - axis.z * Dot(ref, axis)};
        const float rlen = std::sqrt(Dot(ref, ref));
        if (rlen <= 1.0e-8f)
            return {};
        return {ref.x / rlen, ref.y / rlen, ref.z / rlen};
    };
    auto makeNormal = [&](Vec3 hinge) -> Vec3 {
        Vec3 candidate = Rotate(rotA, constraint.planeAxisA);
        Vec3 n = orthonormal(hinge, candidate);
        if (IsNonZero(n))
            return n;
        candidate = std::fabs(hinge.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
        return orthonormal(hinge, candidate);
    };
    switch (constraint.kind) {
    case BhkConstraintKind::Hinge:
    case BhkConstraintKind::LimitedHinge: {
        const Vec3 hinge = Rotate(rotA, constraint.axisA);
        if (!IsNonZero(hinge)) {
            error = "hinge axis is zero";
            return false;
        }
        const Vec3 normal = makeNormal(hinge);
        if (!IsNonZero(normal)) {
            error = "hinge normal axis is degenerate";
            return false;
        }
        float limMin = -3.14159265f;
        float limMax = 3.14159265f;
        if (constraint.kind == BhkConstraintKind::LimitedHinge) {
            limMin = constraint.minAngle;
            limMax = constraint.maxAngle;
        }
        return world.AddHinge(bodyA, bodyB, anchor, hinge, normal, limMin, limMax, constraint.motorEnabled,
                              constraint.motorTargetVelocity, constraint.motorMaxForce);
    }
    case BhkConstraintKind::Ragdoll: {
        Vec3 twist = Rotate(rotA, constraint.axisA);
        const float tlen = std::sqrt(Dot(twist, twist));
        if (tlen <= 1.0e-8f) {
            error = "ragdoll twist axis is zero";
            return false;
        }
        twist = {twist.x / tlen, twist.y / tlen, twist.z / tlen};
        Vec3 plane = orthonormal(twist, Rotate(rotA, constraint.planeAxisA));
        if (!IsNonZero(plane)) {
            const Vec3 alt = std::fabs(twist.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
            plane = orthonormal(twist, alt);
        }
        if (!IsNonZero(plane)) {
            error = "ragdoll plane axis is degenerate";
            return false;
        }
        return world.AddSwingTwist(bodyA, bodyB, anchor, twist, plane, constraint.coneMaxAngle,
                                   constraint.twistMinAngle, constraint.twistMaxAngle);
    }
    case BhkConstraintKind::Fixed:
        return world.AddFixed(bodyA, bodyB, anchor);
    case BhkConstraintKind::Prismatic: {
        Vec3 axis = Rotate(rotA, constraint.axisA);
        if (!IsNonZero(axis))
            axis = {1.0f, 0.0f, 0.0f};
        const Vec3 normal = makeNormal(axis);
        if (!IsNonZero(normal)) {
            error = "prismatic axis is degenerate";
            return false;
        }
        return world.AddSlider(bodyA, bodyB, anchor, axis, normal, constraint.minDistance, constraint.maxDistance,
                               constraint.motorEnabled, constraint.motorTargetVelocity, constraint.motorMaxForce,
                               constraint.maxFriction);
    }
    default:
        error = "unsupported constraint kind";
        return false;
    }
}

bool TranslateBhkCollisionObject(const BhkBlockView *blocks, size_t blockCount, uint32_t collisionObjectIndex,
                                 uint32_t bsVersion, BhkBodyDesc &out, std::string &error) {
    out = BhkBodyDesc{};
    error.clear();
    if (blocks == nullptr) {
        return Fail(error, "no block table provided");
    }
    if (collisionObjectIndex >= blockCount) {
        return Fail(error, "collision object block index out of range");
    }
    const BhkBlockView &collisionObject = blocks[collisionObjectIndex];
    if (collisionObject.type == nullptr) {
        return Fail(error, "collision object block has no type");
    }
    if (collisionObject.data == nullptr && collisionObject.size != 0) {
        return Fail(error, "collision object block has null data");
    }
    const std::string type(collisionObject.type);
    const bool baseVariant = type == "bhkCollisionObject" || type == "bhkSPCollisionObject" ||
                             type == "bhkPCollisionObject";
    const bool blendVariant = type == "bhkBlendCollisionObject";
    if (!baseVariant && !blendVariant) {
        return Fail(error, "unsupported collision object block type '" + type + "'");
    }
    size_t minimumSize = 10u;
    if (blendVariant) {
        minimumSize += (bsVersion < 9u ? 16u : 8u);
    }
    if (collisionObject.size < minimumSize) {
        return Fail(error, "truncated " + type);
    }
    Reader r(collisionObject.data, collisionObject.size);
    r.U32(); // target node reference (not needed for physics)
    r.U16(); // flags
    const uint32_t bodyRef = r.U32();
    if (!r.ok) {
        return Fail(error, "truncated " + type);
    }
    const BhkBlockView *bodyBlock = BlockAt(blocks, blockCount, bodyRef, "collision body", error);
    if (bodyBlock == nullptr) {
        return false;
    }
    if (bodyBlock->type != nullptr && std::strcmp(bodyBlock->type, "bhkSimpleShapePhantom") == 0) {
        // Oblivion/FO3/FNV phantom trigger/volume: shapeRef is the first u32 field.
        if (bodyBlock->size < 4u)
            return Fail(error, "truncated bhkSimpleShapePhantom");
        Reader pr(bodyBlock->data, bodyBlock->size);
        const uint32_t shapeRef = pr.U32();
        out = BhkBodyDesc{};
        out.dynamic = false;
        out.gravityFactor = 0.0f;
        if (!TranslateShape(blocks, blockCount, shapeRef, bsVersion, out.shape, error, 0)) {
            out = BhkBodyDesc{};
            return false;
        }
        return true;
    }
    if (!TranslateRigidBody(blocks, blockCount, bodyRef, bsVersion, out, error)) {
        out = BhkBodyDesc{};
        return false;
    }
    return true;
}

uint32_t HknpItemStrideForType(const std::string &name) {
    if (name == "hkFloat3") return 12;
    if (name == "hkVector4" || name == "hkVector4f" || name == "hkQuaternion" || name == "hkQuaternionf") return 16;
    if (name == "hkUint8" || name == "unsigned char" || name == "hkInt8" || name == "signed char" || name == "char") return 1;
    if (name == "hkUint16" || name == "unsigned short" || name == "hkInt16" || name == "short") return 2;
    if (name == "hkUint32" || name == "unsigned int" || name == "hkInt32" || name == "int" || name == "hkReal" ||
        name == "float" || name == "hknpConvexHull::Face" || name == "hknpConvexHull::Edge" ||
        name == "hkcdStaticMeshTree::Primitive" || name == "hkcdDefaultStaticMeshTree::PrimitiveDataRun") return 4;
    if (name == "hkUint64" || name == "unsigned long long" || name == "hkUlong") return 8;
    if (name == "hknpPhysicsSystemData") return 104;
    if (name == "hknpPhysicsSystemData::bodyCinfoWithAttachment") return 192;
    if (name == "hknpShapeInstance" || name == "hkFreeListArrayElement") return 64;
    if (name == "hknpConvexShape" || name == "hknpCapsuleShape" || name == "hknpSphereShape" || name == "hknpTriangleShape") return 112;
    if (name == "hknpBoxShape") return 176;
    if (name == "hknpCylinderShape") return 144;
    if (name == "hknpCompressedMeshShape") return 120;
    if (name == "hknpCompressedMeshShapeData") return 272;
    if (name == "hknpCompoundShape") return 272;
    if (name == "hknpLodShape") return 192;
    if (name == "hkcdStaticMeshTree::Section") return 96;
    return 0;
}

// Havok TAG0 packed unsigned integer: 0xxxxxxx, 10xxxxxx+1B, 110xxxxx+2B, 111xx+4B, 11101+4B, 11110+8B.
bool Tag0ReadVarInt(const uint8_t *data, size_t end, size_t &pos, uint32_t &out) {
    if (pos >= end) return false;
    const uint8_t b0 = data[pos++];
    if ((b0 & 0x80u) == 0) { out = b0 & 0x7fu; return true; }
    if (b0 == 0xc3u) {
        if (end - pos < 2u) return false;
        out = (uint32_t(data[pos]) << 8u) | uint32_t(data[pos + 1]);
        pos += 2u;
        return true;
    }
    const uint8_t marker = b0 >> 3u;
    if (marker >= 0x10u && marker < 0x18u) {
        if (end - pos < 1u) return false;
        out = ((uint32_t(b0) << 8u) | uint32_t(data[pos])) & 0x3fffu;
        pos += 1u;
        return true;
    }
    if (marker >= 0x18u && marker < 0x1cu) {
        if (end - pos < 2u) return false;
        out = ((uint32_t(b0) << 16u) | (uint32_t(data[pos]) << 8u) | uint32_t(data[pos + 1])) & 0x1fffffu;
        pos += 2u;
        return true;
    }
    if (marker == 0x1cu) {
        if (end - pos < 4u) return false;
        out = LeU32(data + pos) & 0x7ffffffu;
        pos += 4u;
        return true;
    }
    if (marker == 0x1du) {
        if (end - pos < 4u) return false;
        const uint64_t v = (uint64_t(b0) << 32u) | (uint64_t(data[pos]) << 24u) |
                           (uint64_t(data[pos + 1]) << 16u) | (uint64_t(data[pos + 2]) << 8u) | uint64_t(data[pos + 3]);
        if ((v & 0x7ffffffffull) > 0xffffffffull) return false;
        out = static_cast<uint32_t>(v & 0x7ffffffffull);
        pos += 4u;
        return true;
    }
    if (marker == 0x1eu) {
        if (end - pos < 8u) return false;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(data[pos + i]) << (8u * i);
        if ((v & 0x7fffffffffffffffull) > 0xffffffffull) return false;
        out = static_cast<uint32_t>(v & 0x7fffffffffffffffull);
        pos += 8u;
        return true;
    }
    return false;
}

struct Tag0ParseChunk {
    char tag[5] = {0, 0, 0, 0, 0};
    size_t payload = 0;
    size_t end = 0;
};

bool Tag0ParseChunks(const uint8_t *bytes, size_t start, size_t end, std::vector<Tag0ParseChunk> &out,
                     std::string &error) {
    out.clear();
    size_t pos = start;
    while (pos < end) {
        if (end - pos < 8u) return Fail(error, "truncated hknp TAG0 chunk header");
        const uint32_t size = BeU32(bytes + pos) & 0xffffffu;
        if (size < 8u || size > end - pos) return Fail(error, "truncated hknp TAG0 chunk");
        Tag0ParseChunk c;
        std::memcpy(c.tag, bytes + pos + 4u, 4u);
        c.payload = pos + 8u;
        c.end = pos + size;
        out.push_back(c);
        pos += size;
    }
    return true;
}

struct Tag0Blob {
    struct Item { uint32_t typeAndFlags = 0; uint32_t off = 0; uint32_t count = 0; };
    const uint8_t *bytes = nullptr;
    size_t size = 0;
    uint32_t dataBase = 0;
    uint32_t dataSize = 0;
    std::vector<std::string> typeNames;
    std::vector<Item> items;

    uint32_t TypeIdx(uint32_t itemIdx) const {
        if (itemIdx >= items.size()) return 0xffffffffu;
        return items[itemIdx].typeAndFlags & 0xffffffu;
    }
    std::string Name(uint32_t itemIdx) const {
        const uint32_t ti = TypeIdx(itemIdx);
        if (ti >= typeNames.size()) return {};
        return typeNames[ti];
    }
    bool GetItem(uint32_t idx, uint32_t stride, uint32_t &count, const uint8_t *&ptr) const {
        if (idx == 0u || idx >= items.size() || stride == 0u) return false;
        const Item &it = items[idx];
        if (it.off > dataSize) return false;
        const uint64_t needed = uint64_t(it.count) * uint64_t(stride);
        if (needed > uint64_t(dataSize - it.off)) return false;
        count = it.count;
        ptr = needed == 0u ? nullptr : bytes + dataBase + it.off;
        return true;
    }
};

bool ParseTag0Blob(const uint8_t *data, size_t size, uint32_t dataLength, Tag0Blob &z, std::string &error) {
    z = Tag0Blob{};
    z.bytes = data;
    z.size = size;
    if (size < 12u || 4u + size_t(dataLength) > size) return Fail(error, "invalid bhkPhysicsSystem data length");
    const uint32_t tag0Size = BeU32(data + 4) & 0xffffffu;
    if (tag0Size < 12u || size_t(4u) + tag0Size > size || size_t(4u) + tag0Size > size_t(4u) + dataLength)
        return Fail(error, "truncated bhkPhysicsSystem TAG0 chunk");
    const size_t tag0End = size_t(4u) + tag0Size;
    std::vector<Tag0ParseChunk> top;
    if (!Tag0ParseChunks(data, 12u, tag0End, top, error)) return false;
    const Tag0ParseChunk *dataChunk = nullptr, *typeChunk = nullptr, *indxChunk = nullptr;
    for (const Tag0ParseChunk &c : top) {
        if (std::memcmp(c.tag, "DATA", 4) == 0) dataChunk = &c;
        else if (std::memcmp(c.tag, "TYPE", 4) == 0) typeChunk = &c;
        else if (std::memcmp(c.tag, "INDX", 4) == 0) indxChunk = &c;
    }
    if (dataChunk == nullptr || typeChunk == nullptr || indxChunk == nullptr)
        return Fail(error, "bhkPhysicsSystem TAG0 missing DATA/TYPE/INDX chunk");
    if (dataChunk->end - dataChunk->payload > 0xffffffffu)
        return Fail(error, "bhkPhysicsSystem DATA chunk is too large");
    z.dataBase = static_cast<uint32_t>(dataChunk->payload);
    z.dataSize = static_cast<uint32_t>(dataChunk->end - dataChunk->payload);

    std::vector<Tag0ParseChunk> typeSections;
    if (!Tag0ParseChunks(data, typeChunk->payload, typeChunk->end, typeSections, error)) return false;
    const Tag0ParseChunk *tst1 = nullptr, *tna1 = nullptr;
    for (const Tag0ParseChunk &c : typeSections) {
        if (std::memcmp(c.tag, "TST1", 4) == 0 || std::memcmp(c.tag, "TSTR", 4) == 0) tst1 = &c;
        else if (std::memcmp(c.tag, "TNA1", 4) == 0 || std::memcmp(c.tag, "TNAM", 4) == 0) tna1 = &c;
    }
    if (tst1 == nullptr || tna1 == nullptr) return Fail(error, "hknp TYPE chunk missing TST1/TNA1 type table");
    std::vector<std::string> strings;
    {
        const uint8_t *s = data + tst1->payload;
        const size_t n = tst1->end - tst1->payload;
        size_t pos = 0;
        while (pos < n) {
            size_t len = 0;
            while (pos + len < n && s[pos + len] != 0 && s[pos + len] != 0xffu) ++len;
            if (len > 0) strings.emplace_back(reinterpret_cast<const char *>(s + pos), len);
            pos += len + 1u;
            while (pos < n && s[pos] == 0xffu) ++pos;
        }
    }
    z.typeNames.clear();
    z.typeNames.emplace_back("void");
    {
        size_t pos = tna1->payload;
        uint32_t typeCount = 0;
        if (!Tag0ReadVarInt(data, tna1->end, pos, typeCount) || typeCount == 0u || typeCount > 100000u)
            return Fail(error, "invalid hknp TNA1 type count");
        z.typeNames.reserve(typeCount);
        for (uint32_t i = 1u; i < typeCount; ++i) {
            uint32_t nameIdx = 0, templateCount = 0;
            if (!Tag0ReadVarInt(data, tna1->end, pos, nameIdx) ||
                !Tag0ReadVarInt(data, tna1->end, pos, templateCount) || templateCount > 4096u)
                return Fail(error, "truncated hknp TNA1 type entry");
            if (nameIdx >= strings.size()) return Fail(error, "hknp TNA1 type name index out of range");
            z.typeNames.push_back(strings[nameIdx]);
            for (uint32_t t = 0; t < templateCount; ++t) {
                uint32_t a = 0, b = 0;
                if (!Tag0ReadVarInt(data, tna1->end, pos, a) || !Tag0ReadVarInt(data, tna1->end, pos, b))
                    return Fail(error, "truncated hknp TNA1 template");
            }
        }
    }

    std::vector<Tag0ParseChunk> indxSections;
    if (!Tag0ParseChunks(data, indxChunk->payload, indxChunk->end, indxSections, error)) return false;
    const Tag0ParseChunk *itemChunk = nullptr;
    for (const Tag0ParseChunk &c : indxSections) {
        if (std::memcmp(c.tag, "ITEM", 4) == 0) { itemChunk = &c; break; }
    }
    if (itemChunk == nullptr || (itemChunk->end - itemChunk->payload) % 12u != 0u)
        return Fail(error, "bhkPhysicsSystem missing valid ITEM table");
    z.items.clear();
    for (size_t pos = itemChunk->payload; pos < itemChunk->end; pos += 12u) {
        z.items.push_back({LeU32(data + pos), LeU32(data + pos + 4u), LeU32(data + pos + 8u)});
    }
    if (z.items.size() < 2u) return Fail(error, "bhkPhysicsSystem has no ITEM records");
    for (size_t i = 1; i < z.items.size(); ++i) {
        if (z.TypeIdx(static_cast<uint32_t>(i)) >= z.typeNames.size())
            return Fail(error, "hknp ITEM type index out of range");
    }
    return true;
}

struct HknpPart {
    BhkShapeDesc desc;
    std::vector<Vec3> hullPoints;
    std::vector<uint32_t> hullIndices;
};

bool HknpValidateHullPoints(const std::vector<Vec3> &points, float &extent, std::string &error) {
    if (points.empty()) return Fail(error, "hknp convex hull has no vertices");
    Vec3 mn{1.0e30f, 1.0e30f, 1.0e30f}, mx{-1.0e30f, -1.0e30f, -1.0e30f};
    for (const Vec3 &p : points) {
        if (!IsFinite(p)) return Fail(error, "hknp convex shape has a non-finite vertex");
        if (std::fabs(p.x) > 1.0e6f || std::fabs(p.y) > 1.0e6f || std::fabs(p.z) > 1.0e6f)
            return Fail(error, "hknp convex shape vertex magnitude out of range");
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
    extent = std::max(mx.x - mn.x, std::max(mx.y - mn.y, mx.z - mn.z));
    return true;
}

bool HknpDecodeHull(const Tag0Blob &z, const uint8_t *shape, const char *what, std::vector<Vec3> &points,
                    std::vector<uint32_t> &triangles, std::string &error) {
    points.clear();
    triangles.clear();
    const uint32_t vertIdx = LeU32(shape + 60u);
    const uint32_t faceIdx = LeU32(shape + 76u);
    const uint32_t loopIdx = LeU32(shape + 84u);
    uint32_t vcount = 0;
    const uint8_t *vptr = nullptr;
    if (vertIdx == 0u || z.Name(vertIdx) != "hkFloat3" || !z.GetItem(vertIdx, 12u, vcount, vptr) ||
        vcount < 1u || vcount > kMaxVertices) {
        return Fail(error, std::string("invalid hknp hull vertex array in ") + what);
    }
    points.reserve(vcount);
    for (uint32_t i = 0; i < vcount; ++i) {
        const Vec3 p{LeF32(vptr + size_t(i) * 12u), LeF32(vptr + size_t(i) * 12u + 4u), LeF32(vptr + size_t(i) * 12u + 8u)};
        if (!IsFinite(p)) return Fail(error, std::string("hknp convex shape has a non-finite vertex in ") + what);
        points.push_back(p);
    }
    uint32_t fcount = 0, lcount = 0;
    const uint8_t *fptr = nullptr, *lptr = nullptr;
    if (faceIdx != 0u && loopIdx != 0u && z.GetItem(faceIdx, 4u, fcount, fptr) &&
        z.GetItem(loopIdx, 1u, lcount, lptr) && fptr != nullptr && lptr != nullptr) {
        for (uint32_t f = 0; f < fcount; ++f) {
            const uint8_t *fp = fptr + size_t(f) * 4u;
            const uint32_t first = LeU16(fp), nverts = fp[2];
            if (nverts < 3u || first > lcount || nverts > lcount - first) continue;
            const uint32_t a = lptr[first];
            if (a >= vcount) continue;
            for (uint32_t k = 1u; k + 1u < nverts; ++k) {
                const uint32_t b = lptr[first + k], c = lptr[first + k + 1u];
                if (b >= vcount || c >= vcount || b == c) continue;
                triangles.push_back(a); triangles.push_back(b); triangles.push_back(c);
            }
        }
    }
    return true;
}

bool HknpPartToTriangles(const HknpPart &part, std::vector<Vec3> &points, std::vector<uint32_t> &indices,
                         std::string &error) {
    if (part.desc.kind == BhkShapeKind::Mesh && !part.desc.points.empty() && !part.desc.indices.empty()) {
        points = part.desc.points; indices = part.desc.indices; return true;
    }
    if (!part.hullPoints.empty() && !part.hullIndices.empty()) {
        points = part.hullPoints; indices = part.hullIndices; return true;
    }
    if (part.desc.kind == BhkShapeKind::Sphere) {
        const float r = part.desc.radius;
        points = {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}};
        indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
        return true;
    }
    if (part.desc.kind == BhkShapeKind::Capsule) {
        Vec3 axis{part.desc.pointB.x - part.desc.pointA.x, part.desc.pointB.y - part.desc.pointA.y,
                  part.desc.pointB.z - part.desc.pointA.z};
        const float len = std::sqrt(Dot(axis, axis));
        if (len < 1.0e-5f) {
            HknpPart sphere = part;
            sphere.desc.kind = BhkShapeKind::Sphere;
            sphere.desc.radius = std::max(part.desc.radius1 > 0.0f ? part.desc.radius1 : part.desc.radius,
                                          part.desc.radius2 > 0.0f ? part.desc.radius2 : part.desc.radius);
            return HknpPartToTriangles(sphere, points, indices, error);
        }
        axis = {axis.x / len, axis.y / len, axis.z / len};
        const Vec3 ref = std::fabs(axis.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
        Vec3 u{ref.x - axis.x * Dot(ref, axis), ref.y - axis.y * Dot(ref, axis), ref.z - axis.z * Dot(ref, axis)};
        const float ulen = std::sqrt(Dot(u, u));
        if (!(ulen > 1.0e-6f)) return Fail(error, "degenerate capsule axis for compound mesh conversion");
        u = {u.x / ulen, u.y / ulen, u.z / ulen};
        const Vec3 v = Cross(axis, u);
        const float r = part.desc.radius;
        points.clear(); indices.clear();
        constexpr int kSides = 8;
        for (int k = 0; k < kSides; ++k) {
            const float a = 6.28318530718f * float(k) / float(kSides);
            const Vec3 off{u.x * std::cos(a) * r + v.x * std::sin(a) * r,
                           u.y * std::cos(a) * r + v.y * std::sin(a) * r,
                           u.z * std::cos(a) * r + v.z * std::sin(a) * r};
            points.push_back({part.desc.pointA.x + off.x, part.desc.pointA.y + off.y, part.desc.pointA.z + off.z});
            points.push_back({part.desc.pointB.x + off.x, part.desc.pointB.y + off.y, part.desc.pointB.z + off.z});
        }
        points.push_back(part.desc.pointA); points.push_back(part.desc.pointB);
        const uint32_t capA = uint32_t(points.size() - 2u), capB = uint32_t(points.size() - 1u);
        for (int k = 0; k < kSides; ++k) {
            const uint32_t a0 = uint32_t(k * 2), b0 = uint32_t(k * 2 + 1);
            const uint32_t a1 = uint32_t(((k + 1) % kSides) * 2), b1 = uint32_t(((k + 1) % kSides) * 2 + 1);
            indices.insert(indices.end(), {a0, b0, a1, a1, b0, b1, capA, a1, a0, capB, b0, b1});
        }
        return true;
    }
    return Fail(error, "compound child shape has no triangulable geometry");
}

bool DecodeTag0Shape(const Tag0Blob &z, uint32_t shapeIdx, int depth, HknpPart &out, std::string &error);

bool HknpDecodeCompressedMesh(const Tag0Blob &z, const uint8_t *shape, HknpPart &out, std::string &error) {
    const uint32_t dataIdx = LeU32(shape + 64u);
    if (dataIdx == 0u || z.Name(dataIdx) != "hknpCompressedMeshShapeData")
        return Fail(error, "hknpCompressedMeshShape missing data item");
    uint32_t dataCount = 0;
    const uint8_t *d = nullptr;
    if (!z.GetItem(dataIdx, 272u, dataCount, d) || dataCount == 0u || d == nullptr)
        return Fail(error, "hknpCompressedMeshShapeData out of range");
    const uint32_t sectionsIdx = LeU32(d + 96u), primsIdx = LeU32(d + 112u), sharedIdxIdx = LeU32(d + 128u);
    const uint32_t packedIdx = LeU32(d + 144u), sharedIdx = LeU32(d + 160u);
    if (sectionsIdx == 0u || primsIdx == 0u || (packedIdx == 0u && sharedIdx == 0u))
        return Fail(error, "hknpCompressedMeshShapeData missing arrays");
    const bool haveShared = sharedIdxIdx != 0u || sharedIdx != 0u;
    if ((sharedIdxIdx == 0u) != (sharedIdx == 0u))
        return Fail(error, "hknpCompressedMeshShapeData has partial shared vertex arrays");
    const float domMinX = LeF32(d + 48u), domMinY = LeF32(d + 52u), domMinZ = LeF32(d + 56u);
    const float domMaxX = LeF32(d + 64u), domMaxY = LeF32(d + 68u), domMaxZ = LeF32(d + 72u);
    const float domSpanX = domMaxX - domMinX, domSpanY = domMaxY - domMinY, domSpanZ = domMaxZ - domMinZ;
    if (haveShared) {
        const float domExtent = std::max(domSpanX, std::max(domSpanY, domSpanZ));
        if (!IsFinite(domMinX) || !IsFinite(domMinY) || !IsFinite(domMinZ) || !IsFinite(domMaxX) ||
            !IsFinite(domMaxY) || !IsFinite(domMaxZ) || domMaxX < domMinX || domMaxY < domMinY ||
            domMaxZ < domMinZ || !(domExtent > 1.0e-4f) || domExtent > 1.0e6f)
            return Fail(error, "hknpCompressedMeshShapeData has invalid domain");
    }
    uint32_t sectionCount = 0, primCount = 0, packedCount = 0, sharedVertCount = 0, sharedIdxCount = 0;
    const uint8_t *sections = nullptr, *prims = nullptr, *packed = nullptr, *sharedVerts = nullptr, *sharedIndices = nullptr;
    if (z.Name(sectionsIdx) != "hkcdStaticMeshTree::Section" || !z.GetItem(sectionsIdx, 96u, sectionCount, sections) ||
        sectionCount == 0u || sectionCount > 4096u || sections == nullptr)
        return Fail(error, "hknpCompressedMeshShapeData sections array out of range");
    if (z.Name(primsIdx) != "hkcdStaticMeshTree::Primitive" || !z.GetItem(primsIdx, 4u, primCount, prims) ||
        primCount == 0u || primCount > 2000000u || prims == nullptr)
        return Fail(error, "hknpCompressedMeshShapeData primitives array out of range");
    if (packedIdx != 0u) {
        if (!z.GetItem(packedIdx, 4u, packedCount, packed) || (packedCount > 0u && packed == nullptr))
            return Fail(error, "hknpCompressedMeshShapeData packed vertices out of range");
    }
    if (haveShared) {
        if (!z.GetItem(sharedIdx, 8u, sharedVertCount, sharedVerts) || sharedVerts == nullptr)
            return Fail(error, "hknpCompressedMeshShapeData shared vertices out of range");
        if (!z.GetItem(sharedIdxIdx, 2u, sharedIdxCount, sharedIndices) ||
            (sharedIdxCount > 0u && sharedIndices == nullptr))
            return Fail(error, "hknpCompressedMeshShapeData shared index array out of range");
    }

    BhkShapeDesc desc;
    desc.kind = BhkShapeKind::Mesh;
    desc.points.reserve(size_t(packedCount) + size_t(sharedIdxCount));
    desc.indices.reserve(size_t(primCount) * 6u);
    constexpr float kInv21 = 1.0f / static_cast<float>((1u << 21u) - 1u);
    constexpr float kInv22 = 1.0f / static_cast<float>((1u << 22u) - 1u);
    for (uint32_t si = 0; si < sectionCount; ++si) {
        const uint8_t *sec = sections + size_t(si) * 96u;
        const float ox = LeF32(sec + 48u), oy = LeF32(sec + 52u), oz = LeF32(sec + 56u);
        const float sx = LeF32(sec + 60u), sy = LeF32(sec + 64u), sz = LeF32(sec + 68u);
        const uint32_t firstV = LeU32(sec + 72u), firstShared = LeU32(sec + 76u), firstPrim = LeU32(sec + 80u);
        const uint32_t numPacked = sec[88], numPrim = sec[89];
        // Shared-only sections leave the packed-vertex codec uninitialized (FLT_MAX / -inf).
        if (numPacked > 0u && (!IsFinite(ox) || !IsFinite(oy) || !IsFinite(oz) || !IsFinite(sx) ||
                               !IsFinite(sy) || !IsFinite(sz)))
            return Fail(error, "hknpCompressedMeshShapeData section has non-finite codec");
        if (firstV > packedCount || numPacked > packedCount - firstV || firstPrim > primCount || numPrim > primCount - firstPrim)
            return Fail(error, "hknpCompressedMeshShapeData section counts out of range");
        const uint32_t nextShared = (si + 1u < sectionCount) ? LeU32(sections + size_t(si + 1u) * 96u + 76u) : sharedIdxCount;
        if (nextShared < firstShared || nextShared > sharedIdxCount)
            return Fail(error, "hknpCompressedMeshShapeData section shared range out of range");
        const uint32_t baseVert = static_cast<uint32_t>(desc.points.size());
        if (size_t(baseVert) + size_t(numPacked) + size_t(nextShared - firstShared) > kMaxVertices)
            return Fail(error, "hknpCompressedMeshShapeData vertex budget exceeded");
        for (uint32_t k = 0; k < numPacked; ++k) {
            const uint32_t pv = LeU32(packed + size_t(firstV + k) * 4u);
            const uint32_t qx = pv & 0x7ffu, qy = (pv >> 11u) & 0x7ffu, qz = (pv >> 22u) & 0x3ffu;
            const Vec3 p{ox + float(qx) * sx, oy + float(qy) * sy, oz + float(qz) * sz};
            if (!IsFinite(p) || std::fabs(p.x) > 1.0e6f || std::fabs(p.y) > 1.0e6f || std::fabs(p.z) > 1.0e6f)
                return Fail(error, "hknpCompressedMeshShapeData packed vertex out of range");
            desc.points.push_back(p);
        }
        for (uint32_t k = firstShared; k < nextShared; ++k) {
            const uint32_t sIdx = LeU16(sharedIndices + size_t(k) * 2u);
            if (sIdx >= sharedVertCount)
                return Fail(error, "hknpCompressedMeshShapeData shared vertex index out of range");
            uint64_t pv = 0;
            for (int b = 0; b < 8; ++b) pv |= uint64_t(sharedVerts[size_t(sIdx) * 8u + size_t(b)]) << (8u * b);
            const uint32_t qx = static_cast<uint32_t>(pv & 0x1fffffull);
            const uint32_t qy = static_cast<uint32_t>((pv >> 21u) & 0x1fffffull);
            const uint32_t qz = static_cast<uint32_t>((pv >> 42u) & 0x3fffffull);
            const Vec3 p{domMinX + float(qx) * kInv21 * domSpanX, domMinY + float(qy) * kInv21 * domSpanY,
                         domMinZ + float(qz) * kInv22 * domSpanZ};
            if (!IsFinite(p) || std::fabs(p.x) > 1.0e6f || std::fabs(p.y) > 1.0e6f || std::fabs(p.z) > 1.0e6f)
                return Fail(error, "hknpCompressedMeshShapeData shared vertex out of range");
            desc.points.push_back(p);
        }
        const uint32_t localCount = numPacked + (nextShared - firstShared);
        if (desc.indices.size() + size_t(numPrim) * 6u > size_t(kMaxVertices) * 12u)
            return Fail(error, "hknpCompressedMeshShapeData triangle budget exceeded");
        for (uint32_t p = 0; p < numPrim; ++p) {
            const uint8_t *pr = prims + size_t(firstPrim + p) * 4u;
            const uint32_t i0 = pr[0], i1 = pr[1], i2 = pr[2], i3 = pr[3];
            if (i0 >= localCount || i1 >= localCount || i2 >= localCount || i3 >= localCount) continue;
            desc.indices.push_back(baseVert + i0); desc.indices.push_back(baseVert + i1); desc.indices.push_back(baseVert + i2);
            if (i2 != i3) {
                desc.indices.push_back(baseVert + i0); desc.indices.push_back(baseVert + i2); desc.indices.push_back(baseVert + i3);
            }
        }
    }
    if (desc.points.size() < 3u || desc.indices.size() < 3u)
        return Fail(error, "hknpCompressedMeshShapeData decoded zero valid triangles");
    out = HknpPart{};
    out.hullPoints = desc.points;
    out.hullIndices = desc.indices;
    out.desc = std::move(desc);
    return true;
}

bool DecodeTag0Shape(const Tag0Blob &z, uint32_t shapeIdx, int depth, HknpPart &out, std::string &error) {
    out = HknpPart{};
    if (depth > 12) return Fail(error, "hknp shape nesting is too deep");
    if (shapeIdx == 0u || shapeIdx >= z.items.size()) return Fail(error, "hknp shape item index out of range");
    const std::string cls = z.Name(shapeIdx);
    const uint32_t stride = HknpItemStrideForType(cls);
    if (stride == 0u) return Fail(error, "unsupported hknp shape class '" + cls + "'");
    uint32_t count = 0;
    const uint8_t *shape = nullptr;
    if (!z.GetItem(shapeIdx, stride, count, shape) || count == 0u || shape == nullptr)
        return Fail(error, "hknp shape '" + cls + "' item out of range");

    if (cls == "hknpLodShape") {
        std::string firstErr;
        for (uint32_t k = 0; k < 8u; ++k) {
            const uint32_t variant = LeU32(shape + 64u + size_t(k) * 8u);
            if (variant == 0u || variant >= z.items.size()) continue;
            HknpPart child;
            std::string childErr;
            if (DecodeTag0Shape(z, variant, depth + 1, child, childErr)) { out = std::move(child); return true; }
            if (firstErr.empty()) firstErr = childErr;
        }
        return Fail(error, "hknpLodShape has no decodable variant" + (firstErr.empty() ? std::string() : ": " + firstErr));
    }
    if (cls == "hknpCompoundShape") {
        const uint32_t instIdx = LeU32(shape + 64u);
        if (instIdx == 0u || instIdx >= z.items.size()) return Fail(error, "hknpCompoundShape has no instance array");
        const uint32_t instStride = HknpItemStrideForType(z.Name(instIdx));
        uint32_t instCount = 0;
        const uint8_t *instances = nullptr;
        if (instStride != 64u || !z.GetItem(instIdx, 64u, instCount, instances) || instCount == 0u || instances == nullptr)
            return Fail(error, "hknpCompoundShape instance array out of range");
        BhkShapeDesc merged;
        merged.kind = BhkShapeKind::Mesh;
        for (uint32_t i = 0; i < instCount; ++i) {
            const uint8_t *e = instances + size_t(i) * 64u;
            const Quat q = NormalizeOrIdentity({LeF32(e + 0u), LeF32(e + 4u), LeF32(e + 8u), LeF32(e + 12u)});
            const Vec3 tr{LeF32(e + 16u), LeF32(e + 20u), LeF32(e + 24u)};
            const Vec3 sc{LeF32(e + 32u), LeF32(e + 36u), LeF32(e + 40u)};
            const uint32_t childIdx = LeU32(e + 48u);
            if (!IsFinite(q) || !IsFinite(tr) || !IsFinite(sc) || !(sc.x > 0.0f) || !(sc.y > 0.0f) || !(sc.z > 0.0f))
                return Fail(error, "hknpCompoundShape instance has invalid transform");
            if (childIdx == 0u) continue;
            HknpPart child;
            std::string childErr;
            if (!DecodeTag0Shape(z, childIdx, depth + 1, child, childErr))
                return Fail(error, "hknpCompoundShape child " + std::to_string(i) + ": " + childErr);
            std::vector<Vec3> pts;
            std::vector<uint32_t> idx;
            if (!HknpPartToTriangles(child, pts, idx, childErr))
                return Fail(error, "hknpCompoundShape child " + std::to_string(i) + ": " + childErr);
            const uint32_t baseVert = static_cast<uint32_t>(merged.points.size());
            if (size_t(baseVert) + pts.size() > kMaxVertices) return Fail(error, "hknpCompoundShape vertex budget exceeded");
            for (Vec3 p : pts) {
                const Vec3 s{p.x * sc.x, p.y * sc.y, p.z * sc.z};
                const Vec3 r = Rotate(q, s);
                p = {r.x + tr.x, r.y + tr.y, r.z + tr.z};
                if (!IsFinite(p) || std::fabs(p.x) > 1.0e6f || std::fabs(p.y) > 1.0e6f || std::fabs(p.z) > 1.0e6f)
                    return Fail(error, "hknpCompoundShape child transform produced out-of-range vertex");
                merged.points.push_back(p);
            }
            for (uint32_t vi : idx) merged.indices.push_back(baseVert + vi);
        }
        if (merged.points.size() < 3u || merged.indices.size() < 3u)
            return Fail(error, "hknpCompoundShape decoded zero geometry");
        out.hullPoints = merged.points;
        out.hullIndices = merged.indices;
        out.desc = std::move(merged);
        return true;
    }
    if (cls == "hknpCompressedMeshShape") return HknpDecodeCompressedMesh(z, shape, out, error);

    if (cls == "hknpSphereShape" || cls == "hknpCapsuleShape" || cls == "hknpCylinderShape") {
        std::vector<Vec3> pts;
        std::vector<uint32_t> tris;
        if (!HknpDecodeHull(z, shape, cls.c_str(), pts, tris, error)) return false;
        const float radius = LeF32(shape + 32u);
        if (!IsFinite(radius) || !(radius > 0.0f) || radius > 1.0e6f)
            return Fail(error, "invalid " + cls + " radius");
        if (cls == "hknpSphereShape") {
            if (pts.size() != 1u) return Fail(error, "hknpSphereShape hull must have one vertex");
            out.desc.kind = BhkShapeKind::Sphere;
            out.desc.radius = radius;
            out.hullPoints = std::move(pts);
            return true;
        }
        if (cls == "hknpCapsuleShape") {
            if (pts.size() != 2u) return Fail(error, "hknpCapsuleShape hull must have two vertices");
            float extent = 0.0f;
            if (!HknpValidateHullPoints(pts, extent, error)) return false;
            out.desc.kind = BhkShapeKind::Capsule;
            out.desc.radius = radius;
            out.desc.pointA = pts[0];
            out.desc.pointB = pts[1];
            out.hullPoints = std::move(pts);
            out.hullIndices = std::move(tris);
            return true;
        }
        const Vec3 a{LeF32(shape + 112u), LeF32(shape + 116u), LeF32(shape + 120u)};
        const Vec3 b{LeF32(shape + 128u), LeF32(shape + 132u), LeF32(shape + 136u)};
        if (!IsFinite(a) || !IsFinite(b) || std::fabs(a.x) > 1.0e6f || std::fabs(a.y) > 1.0e6f || std::fabs(a.z) > 1.0e6f ||
            std::fabs(b.x) > 1.0e6f || std::fabs(b.y) > 1.0e6f || std::fabs(b.z) > 1.0e6f)
            return Fail(error, "hknpCylinderShape endpoints out of range");
        out.desc.kind = BhkShapeKind::Capsule;
        out.desc.radius = radius;
        out.desc.pointA = a;
        out.desc.pointB = b;
        out.hullPoints = std::move(pts);
        out.hullIndices = std::move(tris);
        return true;
    }

    if (cls == "hknpConvexShape" || cls == "hknpBoxShape" || cls == "hknpTriangleShape") {
        std::vector<Vec3> pts;
        std::vector<uint32_t> tris;
        if (!HknpDecodeHull(z, shape, cls.c_str(), pts, tris, error)) return false;
        const bool triangle = cls == "hknpTriangleShape";
        if (triangle ? pts.size() != 3u : pts.size() < 4u)
            return Fail(error, "hknp convex shape needs at least 4 vertices");
        float extent = 0.0f;
        if (!HknpValidateHullPoints(pts, extent, error)) return false;
        if (!(extent > 1.0e-4f) || extent > 1.0e6f) return Fail(error, "hknp convex shape is degenerate");
        if (triangle) {
            if (tris.empty()) {
                if (pts.size() == 3u) tris = {0u, 1u, 2u};
                else return Fail(error, "hknpTriangleShape has no triangulated hull");
            }
            out.desc.kind = BhkShapeKind::Mesh;
            out.desc.points = std::move(pts);
            out.desc.indices = std::move(tris);
            out.hullPoints = out.desc.points;
            out.hullIndices = out.desc.indices;
            return true;
        }
        out.desc.kind = BhkShapeKind::ConvexHull;
        out.desc.points = pts;
        out.hullPoints = std::move(pts);
        out.hullIndices = std::move(tris);
        return true;
    }
    return Fail(error, "unsupported hknp shape class '" + cls + "'");
}

bool TranslateHknpTag0(const uint8_t *data, size_t size, uint32_t dataLength, BhkShapeDesc &out,
                       std::string &error) {
    Tag0Blob z;
    if (!ParseTag0Blob(data, size, dataLength, z, error)) return false;
    uint32_t rootIdx = 0;
    for (uint32_t i = 1u; i < z.items.size(); ++i) {
        if (z.Name(i) == "hknpPhysicsSystemData") { rootIdx = i; break; }
    }
    if (rootIdx == 0u) return Fail(error, "hknp TAG0 file has no hknpPhysicsSystemData root");
    uint32_t rootCount = 0;
    const uint8_t *root = nullptr;
    if (!z.GetItem(rootIdx, 104u, rootCount, root) || rootCount == 0u || root == nullptr)
        return Fail(error, "hknpPhysicsSystemData item out of range");
    const uint32_t bodyArrayIdx = LeU32(root + 56u);
    if (bodyArrayIdx == 0u || bodyArrayIdx >= z.items.size() ||
        z.Name(bodyArrayIdx) != "hknpPhysicsSystemData::bodyCinfoWithAttachment")
        return Fail(error, "hknpPhysicsSystemData has no bodyCinfo array");
    uint32_t bodyCount = 0;
    const uint8_t *bodies = nullptr;
    if (!z.GetItem(bodyArrayIdx, 192u, bodyCount, bodies) || bodyCount == 0u || bodies == nullptr)
        return Fail(error, "hknpPhysicsSystemData bodyCinfo array out of range");
    std::string firstError;
    for (uint32_t bi = 0; bi < bodyCount; ++bi) {
        const uint32_t shapeIdx = LeU32(bodies + size_t(bi) * 192u);
        if (shapeIdx == 0u) continue;
        HknpPart part;
        std::string shapeError;
        if (DecodeTag0Shape(z, shapeIdx, 0, part, shapeError)) {
            out = std::move(part.desc);
            return true;
        }
        if (firstError.empty()) firstError = shapeError;
    }
    return Fail(error, "no supported hknp shape found" + (firstError.empty() ? std::string() : ": " + firstError));
}

bool TranslateHknpPhysicsSystem(const uint8_t *data, size_t size, BhkShapeDesc &out, std::string &error) {
    out = BhkShapeDesc{};
    error.clear();
    if (data == nullptr) {
        return Fail(error, "no bhkPhysicsSystem data");
    }
    if (size < 12u) {
        return Fail(error, "truncated bhkPhysicsSystem payload");
    }
    const uint32_t dataLength = LeU32(data);
    if (dataLength < 8u || size_t(4u) + dataLength > size) {
        return Fail(error, "invalid bhkPhysicsSystem data length");
    }
    if (std::memcmp(data + 8, "TAG0", 4) != 0) {
        // Detect FO4 Havok 2014 binary packfile (magic 0x57E0E057 / 0x10C0C010).
        if (dataLength >= 64u && size_t(4u) + 64u <= size &&
            LeU32(data + 4) == 0x57E0E057u && LeU32(data + 8) == 0x10C0C010u) {
            const uint8_t *pkf = data + 4;
            const size_t pkfSize = size_t(dataLength);
            const int32_t fileVer = static_cast<int32_t>(LeU32(pkf + 12));
            const int32_t numSecs = static_cast<int32_t>(LeU32(pkf + 20));
            const int32_t cnSec = static_cast<int32_t>(LeU32(pkf + 32));
            const int32_t dSec = static_cast<int32_t>(LeU32(pkf + 24));
            if (fileVer < 10 || numSecs < 3 || numSecs > 16 || cnSec < 0 || cnSec >= numSecs ||
                dSec < 0 || dSec >= numSecs || size_t(64u) + size_t(numSecs) * 64u > pkfSize) {
                return Fail(error, "invalid hk_2014 packfile header");
            }
            const uint8_t *cnHdr = pkf + 64u + size_t(cnSec) * 64u;
            const uint8_t *dHdr = pkf + 64u + size_t(dSec) * 64u;
            const uint32_t cnAbs = LeU32(cnHdr + 20);
            const uint32_t cnEnd = LeU32(cnHdr + 44);
            const uint32_t dAbs = LeU32(dHdr + 20);
            const uint32_t dLoc = LeU32(dHdr + 24);
            const uint32_t dGlob = LeU32(dHdr + 28);
            const uint32_t dVir = LeU32(dHdr + 32);
            const uint32_t dEnd = LeU32(dHdr + 44);
            if (uint64_t(cnAbs) + cnEnd > pkfSize || uint64_t(dAbs) + dEnd > pkfSize ||
                dLoc > dGlob || dGlob > dVir || dVir > dEnd) {
                return Fail(error, "hk_2014 packfile section bounds out of range");
            }
            const uint8_t *secData = pkf + dAbs;
            auto readClassName = [&](uint32_t cOff) -> std::string {
                if (cOff >= cnEnd)
                    return {};
                const char *s = reinterpret_cast<const char *>(pkf + cnAbs + cOff);
                const size_t maxLen = cnEnd - cOff;
                size_t n = 0;
                while (n < maxLen && s[n] != '\0')
                    ++n;
                return std::string(s, n);
            };
            std::string rootClass;
            uint32_t cmsdOff = UINT32_MAX;
            uint32_t convexOff = UINT32_MAX;
            uint32_t capsuleOff = UINT32_MAX;
            uint32_t sphereOff = UINT32_MAX;
            for (uint32_t vf = dVir; vf + 12u <= dEnd; vf += 12u) {
                const uint32_t src = LeU32(secData + vf);
                if (src == 0xFFFFFFFFu)
                    break;
                const std::string cls = readClassName(LeU32(secData + vf + 8u));
                if (rootClass.empty())
                    rootClass = cls;
                if (cmsdOff == UINT32_MAX && cls == "hknpCompressedMeshShapeData")
                    cmsdOff = src;
                else if (convexOff == UINT32_MAX && cls == "hknpConvexPolytopeShape")
                    convexOff = src;
                else if (capsuleOff == UINT32_MAX && cls == "hknpCapsuleShape")
                    capsuleOff = src;
                else if (sphereOff == UINT32_MAX && cls == "hknpSphereShape")
                    sphereOff = src;
            }
            if (cmsdOff == UINT32_MAX || cmsdOff > dLoc || dLoc - cmsdOff < 144u) {
                // Fallback to hknpConvexPolytopeShape / hknpCapsuleShape / hknpSphereShape
                // (together with compressed mesh these cover ~95% of FO4 hk_2014 packfiles).
                if (convexOff != UINT32_MAX && convexOff <= dLoc && dLoc - convexOff >= 64u) {
                    const float radius = LeF32(secData + convexOff + 20u);
                    const uint16_t vertCount = LeU16(secData + convexOff + 48u);
                    const uint16_t vertRelOff = LeU16(secData + convexOff + 50u);
                    const uint64_t vertStart = uint64_t(convexOff) + 48u + uint64_t(vertRelOff);
                    if (vertCount >= 4u && vertCount <= 255u &&
                        vertStart + uint64_t(vertCount) * 16u <= dLoc &&
                        std::isfinite(radius) && radius >= 0.0f) {
                        BhkShapeDesc shape;
                        shape.kind = BhkShapeKind::ConvexHull;
                        shape.radius = radius;
                        shape.points.reserve(vertCount);
                        bool finiteOk = true;
                        for (uint32_t vi = 0; vi < vertCount; ++vi) {
                            const float x = LeF32(secData + vertStart + size_t(vi) * 16u);
                            const float y = LeF32(secData + vertStart + size_t(vi) * 16u + 4u);
                            const float z = LeF32(secData + vertStart + size_t(vi) * 16u + 8u);
                            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                                finiteOk = false;
                                break;
                            }
                            shape.points.push_back({x, y, z});
                        }
                        if (finiteOk) {
                            out = std::move(shape);
                            return true;
                        }
                    }
                }
                if (capsuleOff != UINT32_MAX && capsuleOff <= dLoc && dLoc - capsuleOff >= 112u) {
                    const float radius = LeF32(secData + capsuleOff + 20u);
                    const Vec3 a{LeF32(secData + capsuleOff + 80u),
                                 LeF32(secData + capsuleOff + 84u),
                                 LeF32(secData + capsuleOff + 88u)};
                    const Vec3 b{LeF32(secData + capsuleOff + 96u),
                                 LeF32(secData + capsuleOff + 100u),
                                 LeF32(secData + capsuleOff + 104u)};
                    if (std::isfinite(radius) && radius > 0.0f &&
                        std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z) &&
                        std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.z)) {
                        BhkShapeDesc shape;
                        shape.kind = BhkShapeKind::Capsule;
                        shape.radius = radius;
                        shape.pointA = a;
                        shape.pointB = b;
                        out = std::move(shape);
                        return true;
                    }
                }
                if (sphereOff != UINT32_MAX && sphereOff <= dLoc && dLoc - sphereOff >= 64u) {
                    const float radius = LeF32(secData + sphereOff + 20u);
                    if (std::isfinite(radius) && radius > 0.0f) {
                        BhkShapeDesc shape;
                        shape.kind = BhkShapeKind::Sphere;
                        shape.radius = radius;
                        out = std::move(shape);
                        return true;
                    }
                }
                return Fail(error, "hk_2014 packfile validated (root=" +
                                       (rootClass.empty() ? std::string("unknown") : rootClass) +
                                       "); no supported hknp shape found");
            }
            auto findLocalFixup = [&](uint32_t srcOff, uint32_t &dstOut) -> bool {
                for (uint32_t lf = dLoc; lf + 8u <= dGlob; lf += 8u) {
                    const uint32_t s = LeU32(secData + lf);
                    if (s == 0xFFFFFFFFu)
                        break;
                    if (s == srcOff) {
                        dstOut = LeU32(secData + lf + 4u);
                        return true;
                    }
                }
                return false;
            };
            uint32_t sectionsOff = 0, primsOff = 0, vertsOff = 0;
            uint32_t sharedIdxOff = 0, sharedVertsOff = 0;
            const uint32_t sectionCount = LeU32(secData + cmsdOff + 88u);
            const uint32_t primCount = LeU32(secData + cmsdOff + 104u);
            const uint32_t sharedIdxCount = LeU32(secData + cmsdOff + 120u);
            const uint32_t vertCount = LeU32(secData + cmsdOff + 136u);
            const uint32_t sharedVertCount = (dLoc - cmsdOff >= 156u) ? LeU32(secData + cmsdOff + 152u) : 0u;
            const bool haveSharedArrays =
                sharedIdxCount > 0u && sharedVertCount > 0u &&
                findLocalFixup(cmsdOff + 112u, sharedIdxOff) &&
                findLocalFixup(cmsdOff + 144u, sharedVertsOff) &&
                uint64_t(sharedIdxOff) + uint64_t(sharedIdxCount) * 2u <= dLoc &&
                uint64_t(sharedVertsOff) + uint64_t(sharedVertCount) * 8u <= dLoc;
            const float domMinX = LeF32(secData + cmsdOff + 32u);
            const float domMinY = LeF32(secData + cmsdOff + 36u);
            const float domMinZ = LeF32(secData + cmsdOff + 40u);
            const float domMaxX = LeF32(secData + cmsdOff + 48u);
            const float domMaxY = LeF32(secData + cmsdOff + 52u);
            const float domMaxZ = LeF32(secData + cmsdOff + 56u);
            const bool haveValidDomain =
                std::isfinite(domMinX) && std::isfinite(domMinY) && std::isfinite(domMinZ) &&
                std::isfinite(domMaxX) && std::isfinite(domMaxY) && std::isfinite(domMaxZ) &&
                domMaxX >= domMinX && domMaxY >= domMinY && domMaxZ >= domMinZ;
            if (!findLocalFixup(cmsdOff + 80u, sectionsOff) ||
                !findLocalFixup(cmsdOff + 96u, primsOff) ||
                !findLocalFixup(cmsdOff + 128u, vertsOff) ||
                sectionCount == 0u || sectionCount > 4096u ||
                primCount == 0u || primCount > 200000u ||
                vertCount == 0u || vertCount > kMaxVertices ||
                uint64_t(sectionsOff) + uint64_t(sectionCount) * 96u > dLoc ||
                uint64_t(primsOff) + uint64_t(primCount) * 4u > dLoc ||
                uint64_t(vertsOff) + uint64_t(vertCount) * 4u > dLoc) {
                return Fail(error, "hk_2014 hknpCompressedMeshShapeData arrays out of range");
            }

            BhkShapeDesc shape;
            shape.kind = BhkShapeKind::Mesh;
            shape.points.reserve(vertCount + (haveSharedArrays ? sharedIdxCount : 0u));
            shape.indices.reserve(primCount * 6u);
            constexpr float kInv21 = 1.0f / static_cast<float>((1u << 21u) - 1u);
            constexpr float kInv22 = 1.0f / static_cast<float>((1u << 22u) - 1u);
            const float domSpanX = domMaxX - domMinX;
            const float domSpanY = domMaxY - domMinY;
            const float domSpanZ = domMaxZ - domMinZ;
            uint32_t primCursor = 0u;
            uint32_t sharedCursor = 0u;
            for (uint32_t si = 0; si < sectionCount; ++si) {
                const uint8_t *sec = secData + sectionsOff + size_t(si) * 96u;
                const float ox = LeF32(sec + 48u);
                const float oy = LeF32(sec + 52u);
                const float oz = LeF32(sec + 56u);
                const float sx = LeF32(sec + 60u);
                const float sy = LeF32(sec + 64u);
                const float sz = LeF32(sec + 68u);
                if (!std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) ||
                    !std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) {
                    return Fail(error, "hk_2014 compressed mesh section has non-finite transform");
                }
                const uint32_t firstVert = LeU32(sec + 72u);
                const uint32_t numPackedVerts = sec[76u];
                const uint32_t numPrims = sec[80u];
                const uint32_t numSharedVerts = sec[89u];
                if (uint64_t(firstVert) + numPackedVerts > vertCount ||
                    uint64_t(primCursor) + numPrims > primCount) {
                    return Fail(error, "hk_2014 compressed mesh section counts out of range");
                }
                const uint32_t baseOutVert = static_cast<uint32_t>(shape.points.size());
                for (uint32_t vi = 0; vi < numPackedVerts; ++vi) {
                    const uint32_t pv = LeU32(secData + vertsOff + size_t(firstVert + vi) * 4u);
                    const uint32_t qx = pv & 0x7FFu;
                    const uint32_t qy = (pv >> 11u) & 0x7FFu;
                    const uint32_t qz = (pv >> 22u) & 0x3FFu;
                    shape.points.push_back({ox + static_cast<float>(qx) * sx,
                                            oy + static_cast<float>(qy) * sy,
                                            oz + static_cast<float>(qz) * sz});
                }
                uint32_t sectionTotalVerts = numPackedVerts;
                if (haveSharedArrays && haveValidDomain &&
                    uint64_t(sharedCursor) + numSharedVerts <= sharedIdxCount) {
                    for (uint32_t svi = 0; svi < numSharedVerts; ++svi) {
                        const uint16_t sIdx = LeU16(secData + sharedIdxOff + size_t(sharedCursor + svi) * 2u);
                        if (sIdx >= sharedVertCount)
                            break;
                        const uint64_t lo = LeU32(secData + sharedVertsOff + size_t(sIdx) * 8u);
                        const uint64_t hi = LeU32(secData + sharedVertsOff + size_t(sIdx) * 8u + 4u);
                        const uint64_t pv = lo | (hi << 32u);
                        const uint32_t qx = static_cast<uint32_t>(pv & 0x1FFFFFu);
                        const uint32_t qy = static_cast<uint32_t>((pv >> 21u) & 0x1FFFFFu);
                        const uint32_t qz = static_cast<uint32_t>((pv >> 42u) & 0x3FFFFFu);
                        shape.points.push_back({domMinX + static_cast<float>(qx) * kInv21 * domSpanX,
                                                domMinY + static_cast<float>(qy) * kInv21 * domSpanY,
                                                domMinZ + static_cast<float>(qz) * kInv22 * domSpanZ});
                        ++sectionTotalVerts;
                    }
                }
                for (uint32_t pi = 0; pi < numPrims; ++pi) {
                    const uint8_t *pr = secData + primsOff + size_t(primCursor + pi) * 4u;
                    const uint32_t i0 = pr[0], i1 = pr[1], i2 = pr[2], i3 = pr[3];
                    if (i0 >= sectionTotalVerts || i1 >= sectionTotalVerts ||
                        i2 >= sectionTotalVerts || i3 >= sectionTotalVerts) {
                        continue;
                    }
                    shape.indices.push_back(baseOutVert + i0);
                    shape.indices.push_back(baseOutVert + i1);
                    shape.indices.push_back(baseOutVert + i2);
                    if (i2 != i3) {
                        shape.indices.push_back(baseOutVert + i0);
                        shape.indices.push_back(baseOutVert + i2);
                        shape.indices.push_back(baseOutVert + i3);
                    }
                }
                primCursor += numPrims;
                sharedCursor += numSharedVerts;
            }
            if (shape.points.size() < 3u || shape.indices.size() < 3u) {
                return Fail(error, "hk_2014 compressed mesh decoded zero valid triangles");
            }
            out = std::move(shape);
            return true;
        }
        return Fail(error, "bhkPhysicsSystem missing TAG0 chunk");
    }
    return TranslateHknpTag0(data, size, dataLength, out, error);
}

BodyId SpawnBhkBody(PhysicsWorld &world, const BhkBodyDesc &body, std::string &error) {
    error.clear();
    if (!ValidateBodyDesc(body, error)) {
        return {};
    }
    BodySettings settings;
    settings.dynamic = body.dynamic;
    settings.position = body.position;
    settings.rotation = body.rotation;
    settings.friction = body.friction;
    settings.restitution = body.restitution;
    settings.linearDamping = body.linearDamping;
    settings.angularDamping = body.angularDamping;
    settings.mass = body.mass;
    settings.gravityFactor = body.gravityFactor;

    BodyId id;
    switch (body.shape.kind) {
    case BhkShapeKind::Box:
        id = world.AddBox(body.shape.halfExtents, settings);
        break;
    case BhkShapeKind::Sphere:
        id = world.AddSphere(body.shape.radius, settings);
        break;
    case BhkShapeKind::Capsule: {
        const Vec3 &a = body.shape.pointA;
        const Vec3 &b = body.shape.pointB;
        const float radiusA = body.shape.radius1 > 0.0f ? body.shape.radius1 : body.shape.radius;
        const float radiusB = body.shape.radius2 > 0.0f ? body.shape.radius2 : body.shape.radius;
        const Vec3 delta{b.x - a.x, b.y - a.y, b.z - a.z};
        const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        const Vec3 center{0.5f * (a.x + b.x), 0.5f * (a.y + b.y), 0.5f * (a.z + b.z)};
        const Quat bodyRotation = NormalizeOrIdentity(body.rotation);
        if (std::fabs(radiusA - radiusB) > 1.0e-4f) {
            // Jolt has no tapered capsule; the convex hull of the two end spheres is the exact
            // Havok tapered-capsule shape and works for both static and dynamic bodies.
            const Vec3 dirs[14] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},  {0, -1, 0}, {0, 0, 1},
                                   {0, 0, -1}, {0.57735f, 0.57735f, 0.57735f},
                                   {-0.57735f, 0.57735f, 0.57735f}, {0.57735f, -0.57735f, 0.57735f},
                                   {-0.57735f, -0.57735f, 0.57735f}, {0.57735f, 0.57735f, -0.57735f},
                                   {-0.57735f, 0.57735f, -0.57735f}, {0.57735f, -0.57735f, -0.57735f},
                                   {-0.57735f, -0.57735f, -0.57735f}};
            std::vector<Vec3> points;
            points.reserve(28u);
            for (const Vec3 &d : dirs) {
                points.push_back({a.x + d.x * radiusA, a.y + d.y * radiusA, a.z + d.z * radiusA});
                points.push_back({b.x + d.x * radiusB, b.y + d.y * radiusB, b.z + d.z * radiusB});
            }
            settings.position = body.position;
            settings.rotation = bodyRotation;
            id = world.AddConvexHull(points, settings);
            break;
        }
        const Vec3 offset = Rotate(bodyRotation, center);
        settings.position = {body.position.x + offset.x, body.position.y + offset.y, body.position.z + offset.z};
        if (length > 1.0e-6f) {
            const Vec3 axis{delta.x / length, delta.y / length, delta.z / length};
            settings.rotation = Multiply(bodyRotation, FromTo({0.0f, 1.0f, 0.0f}, axis));
        } else {
            settings.rotation = bodyRotation;
        }
        id = world.AddCapsule(0.5f * length, std::max(radiusA, radiusB), settings);
        break;
    }
    case BhkShapeKind::ConvexHull:
        id = world.AddConvexHull(body.shape.points, settings);
        break;
    case BhkShapeKind::Mesh:
        id = world.AddTriangleMesh(body.shape.points, body.shape.indices, settings);
        break;
    default:
        error = "unsupported bhk shape kind";
        return {};
    }
    if (!id.IsValid()) {
        error = world.GetLastError();
        if (error.empty()) {
            error = "PhysicsWorld rejected body";
        }
        return {};
    }
    if (body.dynamic) {
        if (IsNonZero(body.linearVelocity)) {
            world.SetLinearVelocity(id, body.linearVelocity);
        }
        if (IsNonZero(body.angularVelocity)) {
            world.SetAngularVelocity(id, body.angularVelocity);
        }
    }
    return id;
}

} // namespace openck
