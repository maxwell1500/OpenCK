#include "io/MeshReader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace openck {
namespace {

constexpr uint32_t kMaxMeshIndices = 6000000u;
constexpr uint32_t kMaxMeshVertices = 2000000u;

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

class Reader {
public:
    Reader(const uint8_t *data, size_t size) : mData(data), mSize(size) {}

    size_t Remaining() const { return mPos <= mSize ? mSize - mPos : 0; }

    bool ReadBytes(void *dst, size_t count)
    {
        if (count > Remaining())
            return false;
        if (count > 0)
            std::memcpy(dst, mData + mPos, count);
        mPos += count;
        return true;
    }

    bool ReadU16(uint16_t &v)
    {
        uint8_t b[2];
        if (!ReadBytes(b, 2))
            return false;
        v = static_cast<uint16_t>(b[0] | (uint16_t(b[1]) << 8));
        return true;
    }

    bool ReadI16(int16_t &v)
    {
        uint16_t u = 0;
        if (!ReadU16(u))
            return false;
        v = static_cast<int16_t>(u);
        return true;
    }

    bool ReadU32(uint32_t &v)
    {
        uint8_t b[4];
        if (!ReadBytes(b, 4))
            return false;
        v = uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
        return true;
    }

    bool ReadF32(float &v)
    {
        uint32_t u = 0;
        if (!ReadU32(u))
            return false;
        std::memcpy(&v, &u, sizeof(v));
        return std::isfinite(v);
    }

    bool Skip(size_t count)
    {
        if (count > Remaining())
            return false;
        mPos += count;
        return true;
    }

private:
    const uint8_t *mData = nullptr;
    size_t mSize = 0;
    size_t mPos = 0;
};

float HalfToFloat(uint16_t h)
{
    const uint32_t sign = uint32_t(h >> 15) << 31;
    uint32_t exp = (h >> 10) & 0x1fu;
    uint32_t mant = h & 0x3ffu;
    uint32_t out = 0;
    if (exp == 0) {
        if (mant == 0) {
            out = sign;
        } else {
            exp = 1;
            while ((mant & 0x400u) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3ffu;
            out = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    } else if (exp == 31u) {
        out = sign | 0x7f800000u | (mant << 13);
    } else {
        out = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &out, sizeof(f));
    return std::isfinite(f) ? f : 0.0f;
}

void UnpackNormal10_10_10_2(uint32_t packed, float &nx, float &ny, float &nz)
{
    // Verified empirically against retail Starfield .mesh assets (avg dot with face normals:
    // unsigned biased = +0.92, signed = -0.36): UDecVector4 10-bit unsigned biased to [-1, 1].
    auto dec = [](uint32_t raw) -> float {
        return std::clamp(static_cast<float>(raw & 0x3ffu) / 1023.0f * 2.0f - 1.0f, -1.0f, 1.0f);
    };
    const float x = dec(packed);
    const float y = dec(packed >> 10);
    const float z = dec(packed >> 20);
    // Game Z-up -> Engine Y-up (matching NifReader).
    nx = x;
    ny = z;
    nz = -y;
    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (len > 1.0e-6f) {
        nx /= len;
        ny /= len;
        nz /= len;
    } else {
        nx = 0.0f;
        ny = 1.0f;
        nz = 0.0f;
    }
}

void DeriveNormals(std::vector<NifVertex> &verts, const std::vector<uint32_t> &indices)
{
    for (NifVertex &v : verts) {
        v.nx = 0.0f;
        v.ny = 0.0f;
        v.nz = 0.0f;
    }
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t i0 = indices[i], i1 = indices[i + 1], i2 = indices[i + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size())
            continue;
        const float ax = verts[i1].px - verts[i0].px;
        const float ay = verts[i1].py - verts[i0].py;
        const float az = verts[i1].pz - verts[i0].pz;
        const float bx = verts[i2].px - verts[i0].px;
        const float by = verts[i2].py - verts[i0].py;
        const float bz = verts[i2].pz - verts[i0].pz;
        const float nx = ay * bz - az * by;
        const float ny = az * bx - ax * bz;
        const float nz = ax * by - ay * bx;
        for (uint32_t idx : {i0, i1, i2}) {
            verts[idx].nx += nx;
            verts[idx].ny += ny;
            verts[idx].nz += nz;
        }
    }
    for (NifVertex &v : verts) {
        const float len = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
        if (len > 1.0e-6f) {
            v.nx /= len;
            v.ny /= len;
            v.nz /= len;
        } else {
            v.ny = 1.0f;
        }
    }
}

} // namespace

bool MeshReader::Parse(const uint8_t *data, size_t size, NifModel &out, std::string &error)
{
    out = NifModel{};
    error.clear();
    if (data == nullptr || size < 16)
        return Fail(error, "CE2 .mesh input is empty or truncated");

    Reader r(data, size);
    uint32_t version = 0;
    if (!r.ReadU32(version))
        return Fail(error, "CE2 .mesh header is truncated");
    if (version == 0u || version > 16u)
        return Fail(error, "unsupported CE2 .mesh version " + std::to_string(version));

    uint32_t indicesCount = 0;
    if (!r.ReadU32(indicesCount))
        return Fail(error, "CE2 .mesh missing index count");
    if (indicesCount == 0 || indicesCount > kMaxMeshIndices || (indicesCount % 3u) != 0u)
        return Fail(error, "invalid CE2 .mesh index count");
    std::vector<uint32_t> indices(indicesCount);
    for (uint32_t i = 0; i < indicesCount; ++i) {
        uint16_t idx = 0;
        if (!r.ReadU16(idx))
            return Fail(error, "CE2 .mesh index buffer is truncated");
        indices[i] = idx;
    }

    float maxCoord = 0.0f;
    uint32_t weightsPerVertex = 0;
    uint32_t numPositions = 0;
    if (!r.ReadF32(maxCoord) || maxCoord <= 0.0f)
        return Fail(error, "invalid CE2 .mesh position scale");
    if (!r.ReadU32(weightsPerVertex) || weightsPerVertex > 16u)
        return Fail(error, "invalid CE2 .mesh weightsPerVertex");
    if (!r.ReadU32(numPositions) || numPositions == 0 || numPositions > kMaxMeshVertices)
        return Fail(error, "invalid CE2 .mesh vertex count");

    std::vector<NifVertex> vertices(numPositions);
    const float scale = maxCoord / 32767.0f;
    for (uint32_t i = 0; i < numPositions; ++i) {
        int16_t qx = 0, qy = 0, qz = 0;
        if (!r.ReadI16(qx) || !r.ReadI16(qy) || !r.ReadI16(qz))
            return Fail(error, "CE2 .mesh position buffer is truncated");
        // Starfield .mesh stores positions in metres (Z-up) -> engine Y-up metres.
        const float gx = static_cast<float>(qx) * scale;
        const float gy = static_cast<float>(qy) * scale;
        const float gz = static_cast<float>(qz) * scale;
        vertices[i].px = gx;
        vertices[i].py = gz;
        vertices[i].pz = -gy;
    }

    for (uint32_t idx : indices) {
        if (idx >= numPositions)
            return Fail(error, "CE2 .mesh triangle index out of range");
    }

    // Optional UV1 channel.
    uint32_t numUv1 = 0;
    if (r.Remaining() >= 4 && r.ReadU32(numUv1)) {
        if (numUv1 != 0 && numUv1 != numPositions)
            return Fail(error, "CE2 .mesh UV1 count does not match vertex count");
        for (uint32_t i = 0; i < numUv1; ++i) {
            uint16_t hu = 0, hv = 0;
            if (!r.ReadU16(hu) || !r.ReadU16(hv))
                return Fail(error, "CE2 .mesh UV1 buffer is truncated");
            vertices[i].u = HalfToFloat(hu);
            vertices[i].v = HalfToFloat(hv);
        }
    }

    // Optional UV2 channel (skip).
    uint32_t numUv2 = 0;
    if (r.Remaining() >= 4 && r.ReadU32(numUv2)) {
        if (numUv2 != 0 && numUv2 != numPositions)
            return Fail(error, "CE2 .mesh UV2 count does not match vertex count");
        if (!r.Skip(static_cast<size_t>(numUv2) * 4u))
            return Fail(error, "CE2 .mesh UV2 buffer is truncated");
    }

    // Optional vertex color channel (BGRA8 or RGBA8 -> float).
    uint32_t numColors = 0;
    if (r.Remaining() >= 4 && r.ReadU32(numColors)) {
        if (numColors != 0 && numColors != numPositions)
            return Fail(error, "CE2 .mesh color count does not match vertex count");
        for (uint32_t i = 0; i < numColors; ++i) {
            uint8_t c[4];
            if (!r.ReadBytes(c, 4))
                return Fail(error, "CE2 .mesh color buffer is truncated");
            // Starfield CE2 .mesh vertex colors encode layered-material blend masks (e.g. (0,0,0),
            // (0,0,1), (0,1,0)), NOT albedo tint. Keep RGB neutral white so PBR diffuse textures
            // aren't crushed to black or dyed neon blue/green.
            vertices[i].r = 1.0f;
            vertices[i].g = 1.0f;
            vertices[i].b = 1.0f;
            vertices[i].a = 1.0f;
        }
    }

    // Optional normal channel (packed 10-10-10-2).
    bool hasNormals = false;
    uint32_t numNormals = 0;
    if (r.Remaining() >= 4 && r.ReadU32(numNormals)) {
        if (numNormals != 0 && numNormals != numPositions)
            return Fail(error, "CE2 .mesh normal count does not match vertex count");
        if (numNormals > 0) {
            hasNormals = true;
            for (uint32_t i = 0; i < numNormals; ++i) {
                uint32_t packed = 0;
                if (!r.ReadU32(packed))
                    return Fail(error, "CE2 .mesh normal buffer is truncated");
                UnpackNormal10_10_10_2(packed, vertices[i].nx, vertices[i].ny, vertices[i].nz);
            }
        }
    }

    if (!hasNormals)
        DeriveNormals(vertices, indices);

    // Optional tangent channel (packed 10-10-10-2; w bits >= 2 select positive bitangent handedness).
    // Empirically verified on retail Starfield .mesh assets: w=0 aligns cross(N, T) * -1 with +dP/dv (103/106 tris).
    if (r.Remaining() >= 4) {
        uint32_t numTangents = 0;
        if (r.ReadU32(numTangents)) {
            if (numTangents == numPositions) {
                for (uint32_t i = 0; i < numTangents; ++i) {
                    uint32_t packed = 0;
                    if (!r.ReadU32(packed)) {
                        weightsPerVertex = 0u;
                        break;
                    }
                    float tx = 0.0f, ty = 0.0f, tz = 0.0f;
                    UnpackNormal10_10_10_2(packed, tx, ty, tz);
                    vertices[i].tx = tx;
                    vertices[i].ty = ty;
                    vertices[i].tz = tz;
                    vertices[i].tw = (((packed >> 30) & 3u) >= 2u) ? 1.0f : -1.0f;
                }
            } else if (numTangents != 0) {
                // Unexpected tangent count: skip only if it fits cleanly so trailing skin weights survive.
                const size_t skipBytes = static_cast<size_t>(numTangents) * 4u;
                if (skipBytes <= r.Remaining())
                    r.Skip(skipBytes);
                else
                    weightsPerVertex = 0u;
            }
        }
    }

    // Optional CE2 skin weights stream: numWeights == numPositions * weightsPerVertex,
    // each entry is (uint16 boneIndex, uint16 weight / 65535.0f).
    int32_t skinIndex = -1;
    if (weightsPerVertex > 0 && r.Remaining() >= 4) {
        uint32_t numWeights = 0;
        const uint64_t expectedWeights = uint64_t(numPositions) * uint64_t(weightsPerVertex);
        if (r.ReadU32(numWeights) && uint64_t(numWeights) == expectedWeights &&
            expectedWeights <= uint64_t(r.Remaining()) / 4u) {
            NifShapeSkin skin;
            skin.boneIndices.resize(numPositions, {0u, 0u, 0u, 0u});
            skin.boneWeights.resize(numPositions, {0.0f, 0.0f, 0.0f, 0.0f});
            for (uint32_t v = 0; v < numPositions; ++v) {
                std::vector<std::pair<float, uint32_t>> influences;
                influences.reserve(weightsPerVertex);
                for (uint32_t w = 0; w < weightsPerVertex; ++w) {
                    uint16_t bone = 0, rawWeight = 0;
                    if (!r.ReadU16(bone) || !r.ReadU16(rawWeight)) {
                        influences.clear();
                        break;
                    }
                    if (rawWeight > 0u)
                        influences.push_back({static_cast<float>(rawWeight) / 65535.0f, static_cast<uint32_t>(bone)});
                }
                if (influences.empty())
                    continue;
                std::sort(influences.begin(), influences.end(),
                          [](const auto &a, const auto &b) { return a.first > b.first; });
                const size_t keep = std::min<size_t>(4u, influences.size());
                float sum = 0.0f;
                for (size_t k = 0; k < keep; ++k)
                    sum += influences[k].first;
                if (sum > 1.0e-8f) {
                    for (size_t k = 0; k < keep; ++k) {
                        skin.boneIndices[v][k] = influences[k].second;
                        skin.boneWeights[v][k] = influences[k].first / sum;
                    }
                }
            }
            skinIndex = static_cast<int32_t>(out.shapeSkins.size());
            out.shapeSkins.push_back(std::move(skin));
        }
    }

    NifShape shape;
    shape.name = "CE2Mesh";
    shape.firstVertex = 0;
    shape.vertexCount = numPositions;
    shape.firstIndex = 0;
    shape.indexCount = indicesCount;
    shape.skinIndex = skinIndex;

    out.rootName = "CE2Mesh";
    out.nifVersion = version;
    out.bsVersion = 173u;
    out.blockCount = 1u;
    out.shapeCount = 1u;
    out.vertexCount = numPositions;
    out.triangleCount = indicesCount / 3u;
    out.vertices = std::move(vertices);
    out.indices = std::move(indices);
    out.shapes.push_back(std::move(shape));
    return true;
}

bool MeshReader::LoadFile(const std::string &path, NifModel &out, std::string &error)
{
    out = NifModel{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open CE2 .mesh '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff len = file.tellg();
    if (len <= 0)
        return Fail(error, "CE2 .mesh file is empty");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(len));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), len))
        return Fail(error, "failed to read CE2 .mesh '" + path + "'");
    return Parse(bytes.data(), bytes.size(), out, error);
}

} // namespace openck
