#include "io/NifReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

namespace openck {
namespace {

constexpr uint32_t kNifVersion20207 = 0x14020007u;
constexpr uint32_t kNifUserVersionSkyrim = 12u;
constexpr uint32_t kNifBsVersionSkyrim = 83u;
constexpr uint32_t kMaxBlocks = 1000000u;
constexpr uint32_t kMaxStrings = 1000000u;
constexpr uint32_t kMaxStringLen = 1024u;
constexpr uint32_t kMaxVertices = 1000000u;
constexpr uint32_t kMaxTriangles = 1000000u;

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

struct Cursor {
    const uint8_t *data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    bool ok = true;

    Cursor(const uint8_t *d, size_t s) : data(d), size(s) {}
    bool Has(size_t n) const { return pos <= size && n <= size - pos; }
    bool Skip(size_t n)
    {
        if (!Has(n)) {
            ok = false;
            return false;
        }
        pos += n;
        return true;
    }
    uint8_t U8()
    {
        if (!Has(1)) {
            ok = false;
            return 0;
        }
        return data[pos++];
    }
    uint16_t U16()
    {
        if (!Has(2)) {
            ok = false;
            return 0;
        }
        const uint16_t v = uint16_t(data[pos]) | (uint16_t(data[pos + 1]) << 8);
        pos += 2;
        return v;
    }
    uint32_t U32()
    {
        if (!Has(4)) {
            ok = false;
            return 0;
        }
        const uint32_t v = uint32_t(data[pos]) | (uint32_t(data[pos + 1]) << 8) | (uint32_t(data[pos + 2]) << 16) |
                           (uint32_t(data[pos + 3]) << 24);
        pos += 4;
        return v;
    }
    int32_t I32() { return static_cast<int32_t>(U32()); }
    float F32()
    {
        const uint32_t raw = U32();
        float v = 0.0f;
        std::memcpy(&v, &raw, sizeof(v));
        return v;
    }
};

bool Finite(float v) { return std::isfinite(v); }

struct Block {
    std::string type;
    const uint8_t *data = nullptr;
    size_t size = 0;
};

struct Header {
    uint32_t version = 0;
    uint32_t userVersion = 0;
    uint32_t bsVersion = 0;
    uint32_t blockCount = 0;
    std::vector<uint32_t> rootIndices; // -1 entries dropped
    std::vector<Block> blocks;
    std::vector<std::string> strings;
};

bool ReadIndexedString(Cursor &c, const Header &h, std::string &out, std::string &error)
{
    const uint32_t index = c.U32();
    if (!c.ok)
        return Fail(error, "truncated string index");
    if (index == 0xffffffffu) {
        out.clear();
        return true;
    }
    if (index >= h.strings.size()) {
        return Fail(error, "string table index " + std::to_string(index) + " out of range (" +
                               std::to_string(h.strings.size()) + ")");
    }
    out = h.strings[index];
    return true;
}

bool ReadSizedString(Cursor &c, std::string &out, uint32_t limit, std::string &error)
{
    const uint32_t len = c.U32();
    if (!c.ok)
        return Fail(error, "truncated string length");
    if (len > limit || !c.Has(len))
        return Fail(error, "string length " + std::to_string(len) + " out of range");
    out.assign(reinterpret_cast<const char *>(c.data + c.pos), len);
    c.pos += len;
    return true;
}

bool ParseHeader(const uint8_t *data, size_t size, Header &h, std::string &error)
{
    if (data == nullptr)
        return Fail(error, "empty or truncated NIF file");
    if (size >= 4 && std::memcmp(data, "NNIF", 4) == 0)
        return Fail(error, "custom NNIF container rejected: only real Gamebryo 20.2.0.7 and NetImmerse 4.0.0.2 NIF files are supported");
    if (size < 16)
        return Fail(error, "empty or truncated NIF file");
    if (std::memcmp(data, "NetImmerse File Format", 22) == 0)
        return Fail(error, "legacy NetImmerse NIF rejected: expected NetImmerse 4.0.0.2");

    size_t lineEnd = 0;
    while (lineEnd < size && lineEnd < 256 && data[lineEnd] != '\n')
        ++lineEnd;
    if (lineEnd >= size || lineEnd >= 256)
        return Fail(error, "missing Gamebryo version line");
    const std::string line(reinterpret_cast<const char *>(data), lineEnd);
    if (line.rfind("Gamebryo File Format, Version ", 0) != 0)
        return Fail(error, "not a Gamebryo NIF (missing 'Gamebryo File Format' header)");
    if (line.rfind("Gamebryo File Format, Version 20.2.0.7", 0) != 0)
        return Fail(error, "unsupported Gamebryo version line '" + line + "' (expected 20.2.0.7)");

    Cursor c(data, size);
    c.pos = lineEnd + 1;
    h.version = c.U32();
    const uint8_t endian = c.U8();
    h.userVersion = c.U32();
    h.blockCount = c.U32();
    h.bsVersion = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NIF header");
    if (h.version != kNifVersion20207)
        return Fail(error, "unsupported NIF file version 0x" + std::to_string(h.version));
    if (endian != 1)
        return Fail(error, "big-endian NIF files are unsupported");
    if (h.userVersion != kNifUserVersionSkyrim)
        return Fail(error, "unsupported NIF user version " + std::to_string(h.userVersion) +
                               " (expected 12)");
    if (h.bsVersion != kNifBsVersionSkyrim)
        return Fail(error, "unsupported NIF bsVersion " + std::to_string(h.bsVersion) + " (expected 83)");
    if (h.blockCount == 0 || h.blockCount > kMaxBlocks)
        return Fail(error, "invalid NIF block count " + std::to_string(h.blockCount));

    // Export info: three length-prefixed NUL-terminated strings.
    for (int i = 0; i < 3; ++i) {
        const uint8_t len = c.U8();
        if (!c.ok || len == 0)
            return Fail(error, "malformed NIF export info");
        if (!c.Skip(len))
            return Fail(error, "truncated NIF export info");
    }

    // Block type table.
    const uint16_t typeCount = c.U16();
    if (!c.ok || typeCount > 1024)
        return Fail(error, "invalid NIF block type count");
    std::vector<std::string> blockTypes;
    blockTypes.reserve(typeCount);
    for (uint16_t i = 0; i < typeCount; ++i) {
        std::string type;
        if (!ReadSizedString(c, type, 256, error))
            return false;
        blockTypes.push_back(std::move(type));
    }

    std::vector<uint16_t> typeIndices(h.blockCount);
    for (uint32_t i = 0; i < h.blockCount; ++i) {
        typeIndices[i] = c.U16();
        if (!c.ok)
            return Fail(error, "truncated NIF block type index table");
        if (typeIndices[i] >= typeCount)
            return Fail(error, "NIF block type index out of range");
    }

    std::vector<uint32_t> blockSizes(h.blockCount);
    for (uint32_t i = 0; i < h.blockCount; ++i) {
        blockSizes[i] = c.U32();
        if (!c.ok)
            return Fail(error, "truncated NIF block size table");
    }

    // String table.
    const uint32_t stringCount = c.U32();
    const uint32_t maxStringLen = c.U32();
    if (!c.ok || stringCount > kMaxStrings || maxStringLen > kMaxStringLen)
        return Fail(error, "invalid NIF string table header");
    h.strings.reserve(stringCount);
    for (uint32_t i = 0; i < stringCount; ++i) {
        std::string s;
        if (!ReadSizedString(c, s, kMaxStringLen, error))
            return false;
        h.strings.push_back(std::move(s));
    }

    const uint32_t numGroups = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NIF groups field");
    if (numGroups != 0)
        return Fail(error, "NIF block groups are unsupported (" + std::to_string(numGroups) + ")");

    // Block payloads.
    h.blocks.reserve(h.blockCount);
    for (uint32_t i = 0; i < h.blockCount; ++i) {
        const uint32_t sz = blockSizes[i];
        if (!c.Has(sz))
            return Fail(error, "truncated NIF block payload " + std::to_string(i));
        h.blocks.push_back(Block{blockTypes[typeIndices[i]], c.data + c.pos, sz});
        c.pos += sz;
    }

    // Footer roots.
    const uint32_t numRoots = c.U32();
    if (!c.ok || numRoots > h.blockCount)
        return Fail(error, "invalid NIF root count");
    for (uint32_t i = 0; i < numRoots; ++i) {
        const int32_t root = c.I32();
        if (!c.ok)
            return Fail(error, "truncated NIF root table");
        if (root < 0)
            continue;
        if (static_cast<uint32_t>(root) >= h.blockCount)
            return Fail(error, "NIF root index out of range");
        h.rootIndices.push_back(static_cast<uint32_t>(root));
    }
    if (h.rootIndices.empty())
        return Fail(error, "NIF has no root blocks");
    return true;
}

struct Xform {
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    float t[3] = {0, 0, 0};
};

Xform MulXform(const Xform &a, const Xform &b)
{
    Xform r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k)
                sum += a.m[i][k] * b.m[k][j];
            r.m[i][j] = sum;
        }
        r.t[i] = a.m[i][0] * b.t[0] + a.m[i][1] * b.t[1] + a.m[i][2] * b.t[2] + a.t[i];
    }
    return r;
}

void TransformPoint(const Xform &x, float px, float py, float pz, float &ox, float &oy, float &oz)
{
    ox = x.m[0][0] * px + x.m[0][1] * py + x.m[0][2] * pz + x.t[0];
    oy = x.m[1][0] * px + x.m[1][1] * py + x.m[1][2] * pz + x.t[1];
    oz = x.m[2][0] * px + x.m[2][1] * py + x.m[2][2] * pz + x.t[2];
}

// Inverse-transpose upper 3x3 (cofactor matrix) for normals.
bool NormalMatrix(const Xform &x, float out[3][3])
{
    const float a = x.m[0][0], b = x.m[0][1], c = x.m[0][2];
    const float d = x.m[1][0], e = x.m[1][1], f = x.m[1][2];
    const float g = x.m[2][0], h = x.m[2][1], i = x.m[2][2];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!std::isfinite(det) || std::fabs(det) < 1.0e-12f)
        return false;
    const float inv = 1.0f / det;
    out[0][0] = (e * i - f * h) * inv;
    out[0][1] = (c * h - b * i) * inv;
    out[0][2] = (b * f - c * e) * inv;
    out[1][0] = (f * g - d * i) * inv;
    out[1][1] = (a * i - c * g) * inv;
    out[1][2] = (c * d - a * f) * inv;
    out[2][0] = (d * h - e * g) * inv;
    out[2][1] = (b * g - a * h) * inv;
    out[2][2] = (a * e - b * d) * inv;
    return true;
}

struct NodeHeader {
    std::string name;
    uint32_t flags = 0;
    float translation[3] = {0, 0, 0};
    float rotation[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float scale = 1.0f;
    int32_t collisionObject = -1;
};

bool ReadObjectPrefix(Cursor &c, const Header &h, NodeHeader &out, std::string &error)
{
    uint32_t nameIndex = c.U32();
    if (!c.ok)
        return Fail(error, "truncated object name");
    if (nameIndex != 0xffffffffu) {
        if (nameIndex >= h.strings.size())
            return Fail(error, "object name string index out of range");
        out.name = h.strings[nameIndex];
    }
    const uint32_t extraCount = c.U32();
    if (!c.ok || extraCount > 100000u)
        return Fail(error, "invalid extra data count");
    if (!c.Skip(static_cast<size_t>(extraCount) * 4u))
        return Fail(error, "truncated extra data list");
    c.I32(); // controller
    out.flags = c.U32();
    for (float &v : out.translation)
        v = c.F32();
    for (float &v : out.rotation)
        v = c.F32();
    out.scale = c.F32();
    out.collisionObject = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NiAVObject base fields");
    for (float v : out.translation)
        if (!Finite(v))
            return Fail(error, "non-finite node translation");
    for (float v : out.rotation)
        if (!Finite(v))
            return Fail(error, "non-finite node rotation");
    if (!Finite(out.scale) || out.scale == 0.0f)
        return Fail(error, "invalid node scale");
    return true;
}

Xform LocalXform(const NodeHeader &n)
{
    Xform x;
    for (int r = 0; r < 3; ++r) {
        x.t[r] = n.translation[r];
        for (int col = 0; col < 3; ++col)
            x.m[r][col] = n.rotation[r * 3 + col] * n.scale;
    }
    return x;
}

struct ParsedShapeData {
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    std::vector<float> positions; // 3 * vertexCount
    std::vector<float> normals;   // 3 * vertexCount
    std::vector<float> colors;    // 4 * vertexCount
    std::vector<float> uvs;       // 2 * vertexCount
    std::vector<uint32_t> indices;
};

bool ParseTriShapeData(const Block &block, ParsedShapeData &out, std::string &error)
{
    Cursor c(block.data, block.size);
    c.I32(); // group id
    const uint16_t numVertices = c.U16();
    c.U8(); // keep flags
    c.U8(); // compress flags
    const uint8_t hasVertices = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiTriShapeData header");
    if (numVertices > kMaxVertices)
        return Fail(error, "NiTriShapeData vertex count out of range");
    if (hasVertices != 1)
        return Fail(error, "NiTriShapeData has no stored vertices (compressed/flags variant unsupported)");

    out.vertexCount = numVertices;
    out.positions.resize(size_t(numVertices) * 3u);
    for (float &v : out.positions) {
        v = c.F32();
        if (!c.ok)
            return Fail(error, "truncated NiTriShapeData vertices");
        if (!Finite(v))
            return Fail(error, "non-finite NiTriShapeData vertex");
    }

    const uint16_t bsDataFlags = c.U16();
    c.U32(); // material crc
    const uint8_t hasNormals = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiTriShapeData normals flag");
    out.normals.assign(size_t(numVertices) * 3u, 0.0f);
    if (hasNormals == 1) {
        for (float &v : out.normals) {
            v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NiTriShapeData normals");
            if (!Finite(v))
                return Fail(error, "non-finite NiTriShapeData normal");
        }
    } else if (hasNormals != 0) {
        return Fail(error, "packed NiTriShapeData normals are unsupported");
    }
    if (hasNormals == 1 && (bsDataFlags & 0x1000u) != 0) {
        // Tangents + bitangents: two Vector3 arrays of numVertices.
        if (!c.Skip(size_t(numVertices) * 24u))
            return Fail(error, "truncated NiTriShapeData tangents");
    }

    // Bounding sphere: center + radius.
    if (!c.Skip(16))
        return Fail(error, "truncated NiTriShapeData bounds");

    const uint8_t hasColors = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiTriShapeData colors flag");
    out.colors.assign(size_t(numVertices) * 4u, 1.0f);
    if (hasColors == 1) {
        for (float &v : out.colors) {
            v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NiTriShapeData colors");
            if (!Finite(v))
                return Fail(error, "non-finite NiTriShapeData color");
        }
    } else if (hasColors == 0) {
        // Default opaque white.
    } else {
        return Fail(error, "packed NiTriShapeData colors are unsupported");
    }

    const uint32_t uvSetCount = bsDataFlags & 1u;
    out.uvs.assign(size_t(numVertices) * 2u, 0.0f);
    for (uint32_t set = 0; set < uvSetCount; ++set) {
        for (uint32_t i = 0; i < numVertices; ++i) {
            const float u = c.F32();
            const float v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NiTriShapeData UVs");
            if (!Finite(u) || !Finite(v))
                return Fail(error, "non-finite NiTriShapeData UV");
            if (set == 0) {
                out.uvs[size_t(i) * 2u] = u;
                out.uvs[size_t(i) * 2u + 1u] = v;
            }
        }
    }

    c.U16(); // consistency flags
    c.I32(); // additional data ref
    const uint16_t numTriangles = c.U16();
    const uint32_t numTrianglePoints = c.U32();
    const uint8_t hasTriangles = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiTriShapeData triangle header");
    if (numTriangles > kMaxTriangles)
        return Fail(error, "NiTriShapeData triangle count out of range");
    if (numTrianglePoints != uint32_t(numTriangles) * 3u)
        return Fail(error, "NiTriShapeData triangle point count mismatch");
    out.triangleCount = numTriangles;
    out.indices.reserve(size_t(numTriangles) * 3u);
    if (hasTriangles == 1) {
        for (uint32_t t = 0; t < numTriangles; ++t) {
            for (int k = 0; k < 3; ++k) {
                const uint16_t index = c.U16();
                if (!c.ok)
                    return Fail(error, "truncated NiTriShapeData triangles");
                if (index >= numVertices)
                    return Fail(error, "NiTriShapeData triangle index out of range");
                out.indices.push_back(index);
            }
        }
    }
    const uint16_t matchGroups = c.U16();
    if (!c.ok)
        return Fail(error, "truncated NiTriShapeData match groups");
    if (matchGroups != 0)
        return Fail(error, "NiTriShapeData match groups are unsupported");
    return true;
}

bool ParseShaderTexturePath(const Header &h, int32_t shaderRef, std::string &outTexture, std::string &error)
{
    outTexture.clear();
    if (shaderRef < 0)
        return true;
    if (static_cast<size_t>(shaderRef) >= h.blocks.size())
        return Fail(error, "shader property reference out of range");
    const Block &shader = h.blocks[static_cast<size_t>(shaderRef)];
    if (shader.type != "BSLightingShaderProperty")
        return Fail(error, "shape references " + shader.type + " instead of BSLightingShaderProperty");
    Cursor c(shader.data, shader.size);
    c.U32(); // shader type
    std::string name;
    if (!ReadIndexedString(c, h, name, error))
        return false;
    const uint32_t extraCount = c.U32();
    if (!c.ok || extraCount > 100000u)
        return Fail(error, "invalid BSLightingShaderProperty extra data count");
    if (!c.Skip(size_t(extraCount) * 4u))
        return Fail(error, "truncated BSLightingShaderProperty extra data");
    c.I32(); // controller
    c.U32(); // shader flags 1
    c.U32(); // shader flags 2
    c.F32(); c.F32(); // uv offset
    c.F32(); c.F32(); // uv scale
    const int32_t textureSetRef = c.I32();
    if (!c.ok)
        return Fail(error, "truncated BSLightingShaderProperty");
    if (textureSetRef < 0)
        return true;
    if (static_cast<size_t>(textureSetRef) >= h.blocks.size())
        return Fail(error, "texture set reference out of range");
    const Block &texSet = h.blocks[static_cast<size_t>(textureSetRef)];
    if (texSet.type != "BSShaderTextureSet")
        return Fail(error, "shader references " + texSet.type + " instead of BSShaderTextureSet");
    Cursor tc(texSet.data, texSet.size);
    const uint32_t numTextures = tc.U32();
    if (!tc.ok || numTextures > 64u)
        return Fail(error, "invalid BSShaderTextureSet texture count");
    std::string first;
    for (uint32_t i = 0; i < numTextures; ++i) {
        std::string slot;
        if (!ReadSizedString(tc, slot, 1024u, error))
            return false;
        const size_t nul = slot.find('\0');
        if (nul != std::string::npos)
            slot.resize(nul);
        if (i == 0)
            first = slot;
    }
    outTexture = first;
    return true;
}

// Converts game (Z-up cm) vector to engine (Y-up m).
Vec3 GameToEnginePoint(float x, float y, float z)
{
    return {x * kNifGameUnitToMeters, z * kNifGameUnitToMeters, -y * kNifGameUnitToMeters};
}

Quat EngineQuatFromGame(Quat q)
{
    // Axis map (x,y,z) -> (x,z,-y) preserves rotation handedness.
    const Quat r{q.x, q.z, -q.y, q.w};
    const float len = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (len <= 1.0e-8f)
        return {};
    return {r.x / len, r.y / len, r.z / len, r.w / len};
}

void ConvertBhkToEngine(BhkBodyDesc &body)
{
    const float k = kNifHavokToMeters;
    auto point = [k](Vec3 v) {
        return Vec3{v.x * k, v.z * k, -v.y * k}; // Havok Z-up -> engine Y-up, scaled to metres
    };
    auto axis = [](Vec3 v) { return Vec3{v.x, v.z, -v.y}; };
    body.position = point(body.position);
    body.rotation = EngineQuatFromGame(body.rotation);
    body.linearVelocity = point(body.linearVelocity);
    body.angularVelocity = axis(body.angularVelocity);
    switch (body.shape.kind) {
    case BhkShapeKind::Box:
        body.shape.halfExtents = {std::fabs(body.shape.halfExtents.x) * k,
                                  std::fabs(body.shape.halfExtents.z) * k,
                                  std::fabs(body.shape.halfExtents.y) * k};
        break;
    case BhkShapeKind::Sphere:
        body.shape.radius *= k;
        break;
    case BhkShapeKind::Capsule:
        body.shape.pointA = point(body.shape.pointA);
        body.shape.pointB = point(body.shape.pointB);
        body.shape.radius *= k;
        break;
    case BhkShapeKind::ConvexHull:
    case BhkShapeKind::Mesh:
        for (Vec3 &pt : body.shape.points)
            pt = point(pt);
        break;
    }
}

struct BuildContext {
    const Header &h;
    NifModel &model;
    std::vector<uint8_t> state;
    int32_t collisionRef = -1;
    Xform identity;
};

bool ParseNodeBlock(BuildContext &ctx, uint32_t blockIndex, const Xform &parent, int depth, std::string &error)
{
    if (depth > 32)
        return Fail(error, "NIF node hierarchy exceeds depth limit");
    if (blockIndex >= ctx.h.blocks.size())
        return Fail(error, "NIF node reference out of range");
    if (ctx.state[blockIndex] == 1)
        return Fail(error, "NIF node hierarchy contains a cycle");
    if (ctx.state[blockIndex] == 2)
        return true;
    ctx.state[blockIndex] = 1;
    const Block &block = ctx.h.blocks[blockIndex];

    if (block.type == "NiNode") {
        Cursor c(block.data, block.size);
        NodeHeader node;
        if (!ReadObjectPrefix(c, ctx.h, node, error))
            return false;
        const uint32_t numChildren = c.U32();
        if (!c.ok || numChildren > 100000u)
            return Fail(error, "invalid NiNode child count");
        std::vector<int32_t> children;
        if (!c.Has(size_t(numChildren) * 4u))
            return Fail(error, "truncated NiNode children");
        children.reserve(numChildren);
        for (uint32_t i = 0; i < numChildren; ++i)
            children.push_back(c.I32());
        const uint32_t numEffects = c.U32();
        if (!c.ok || numEffects > 100000u)
            return Fail(error, "invalid NiNode effect count");
        if (!c.Skip(size_t(numEffects) * 4u))
            return Fail(error, "truncated NiNode effects");
        if (ctx.model.rootName.empty())
            ctx.model.rootName = node.name;
        if (node.collisionObject >= 0 && ctx.collisionRef < 0)
            ctx.collisionRef = node.collisionObject;
        const Xform world = MulXform(parent, LocalXform(node));
        for (int32_t child : children) {
            if (child < 0)
                continue;
            if (static_cast<uint32_t>(child) >= ctx.h.blocks.size())
                return Fail(error, "NiNode child reference out of range");
            const std::string &childType = ctx.h.blocks[static_cast<size_t>(child)].type;
            if (childType != "NiNode" && childType != "NiTriShape")
                return Fail(error, "unsupported child block type '" + childType + "' in NiNode '" + node.name + "'");
            if (!ParseNodeBlock(ctx, static_cast<uint32_t>(child), world, depth + 1, error))
                return false;
        }
        ctx.state[blockIndex] = 2;
        return true;
    }

    if (block.type != "NiTriShape")
        return Fail(error, "unsupported root/node block type '" + block.type + "'");

    Cursor c(block.data, block.size);
    NodeHeader shape;
    if (!ReadObjectPrefix(c, ctx.h, shape, error))
        return false;
    const int32_t dataRef = c.I32();
    c.I32(); // skin instance
    const uint32_t numMaterials = c.U32();
    if (!c.ok || numMaterials > 1024u)
        return Fail(error, "invalid NiTriShape material count");
    if (!c.Skip(size_t(numMaterials) * 4u)) // material name string indices
        return Fail(error, "truncated NiTriShape material names");
    if (!c.Skip(size_t(numMaterials) * 4u)) // material extra data
        return Fail(error, "truncated NiTriShape material extra data");
    c.I32(); // active material
    c.U8();  // material needs update
    const int32_t shaderRef = c.I32();
    c.I32(); // alpha property
    if (!c.ok)
        return Fail(error, "truncated NiTriShape");
    if (shape.collisionObject >= 0 && ctx.collisionRef < 0)
        ctx.collisionRef = shape.collisionObject;
    if (dataRef < 0 || static_cast<size_t>(dataRef) >= ctx.h.blocks.size())
        return Fail(error, "NiTriShape data reference out of range");
    const Block &dataBlock = ctx.h.blocks[static_cast<size_t>(dataRef)];
    if (dataBlock.type != "NiTriShapeData")
        return Fail(error, "NiTriShape references " + dataBlock.type + " instead of NiTriShapeData");

    ParsedShapeData data;
    if (!ParseTriShapeData(dataBlock, data, error))
        return Fail(error, "NiTriShape '" + shape.name + "': " + error);

    std::string diffuse;
    if (!ParseShaderTexturePath(ctx.h, shaderRef, diffuse, error))
        return Fail(error, "NiTriShape '" + shape.name + "': " + error);

    const Xform world = MulXform(parent, LocalXform(shape));
    float normalM[3][3];
    if (!NormalMatrix(world, normalM)) {
        for (int r = 0; r < 3; ++r)
            for (int col = 0; col < 3; ++col)
                normalM[r][col] = world.m[r][col];
    }

    // Fill missing normals from triangle geometry.
    if (data.normals.empty() || std::all_of(data.normals.begin(), data.normals.end(),
                                            [](float v) { return v == 0.0f; })) {
        std::vector<float> accum(size_t(data.vertexCount) * 3u, 0.0f);
        for (size_t t = 0; t + 2 < data.indices.size(); t += 3) {
            const uint32_t i0 = data.indices[t], i1 = data.indices[t + 1], i2 = data.indices[t + 2];
            const float x0 = data.positions[size_t(i0) * 3u], y0 = data.positions[size_t(i0) * 3u + 1u],
                        z0 = data.positions[size_t(i0) * 3u + 2u];
            const float x1 = data.positions[size_t(i1) * 3u], y1 = data.positions[size_t(i1) * 3u + 1u],
                        z1 = data.positions[size_t(i1) * 3u + 2u];
            const float x2 = data.positions[size_t(i2) * 3u], y2 = data.positions[size_t(i2) * 3u + 1u],
                        z2 = data.positions[size_t(i2) * 3u + 2u];
            const float e1x = x1 - x0, e1y = y1 - y0, e1z = z1 - z0;
            const float e2x = x2 - x0, e2y = y2 - y0, e2z = z2 - z0;
            const float nx = e1y * e2z - e1z * e2y;
            const float ny = e1z * e2x - e1x * e2z;
            const float nz = e1x * e2y - e1y * e2x;
            for (uint32_t idx : {i0, i1, i2}) {
                accum[size_t(idx) * 3u] += nx;
                accum[size_t(idx) * 3u + 1u] += ny;
                accum[size_t(idx) * 3u + 2u] += nz;
            }
        }
        data.normals = std::move(accum);
    }

    const uint32_t baseVertex = static_cast<uint32_t>(ctx.model.vertices.size());
    ctx.model.vertices.reserve(ctx.model.vertices.size() + data.vertexCount);
    for (uint32_t i = 0; i < data.vertexCount; ++i) {
        const float px = data.positions[size_t(i) * 3u], py = data.positions[size_t(i) * 3u + 1u],
                    pz = data.positions[size_t(i) * 3u + 2u];
        float wx = 0, wy = 0, wz = 0;
        TransformPoint(world, px, py, pz, wx, wy, wz);
        const float nx = data.normals[size_t(i) * 3u], ny = data.normals[size_t(i) * 3u + 1u],
                    nz = data.normals[size_t(i) * 3u + 2u];
        float tnx = normalM[0][0] * nx + normalM[0][1] * ny + normalM[0][2] * nz;
        float tny = normalM[1][0] * nx + normalM[1][1] * ny + normalM[1][2] * nz;
        float tnz = normalM[2][0] * nx + normalM[2][1] * ny + normalM[2][2] * nz;
        const float nlen = std::sqrt(tnx * tnx + tny * tny + tnz * tnz);
        if (nlen > 1.0e-8f) {
            tnx /= nlen;
            tny /= nlen;
            tnz /= nlen;
        } else {
            tnx = 0.0f;
            tny = 1.0f;
            tnz = 0.0f;
        }
        const Vec3 ep = GameToEnginePoint(wx, wy, wz);
        const Vec3 en = GameToEnginePoint(tnx, tny, tnz);
        NifVertex v;
        v.px = ep.x; v.py = ep.y; v.pz = ep.z;
        const float enLen = std::sqrt(en.x * en.x + en.y * en.y + en.z * en.z);
        v.nx = enLen > 1.0e-8f ? en.x / enLen : 0.0f;
        v.ny = enLen > 1.0e-8f ? en.y / enLen : 1.0f;
        v.nz = enLen > 1.0e-8f ? en.z / enLen : 0.0f;
        v.r = data.colors[size_t(i) * 4u];
        v.g = data.colors[size_t(i) * 4u + 1u];
        v.b = data.colors[size_t(i) * 4u + 2u];
        v.a = data.colors[size_t(i) * 4u + 3u];
        v.u = data.uvs[size_t(i) * 2u];
        v.v = data.uvs[size_t(i) * 2u + 1u];
        if (!Finite(v.px) || !Finite(v.py) || !Finite(v.pz))
            return Fail(error, "NiTriShape '" + shape.name + "' produced a non-finite world vertex");
        ctx.model.vertices.push_back(v);
    }

    NifShape outShape;
    outShape.name = shape.name;
    outShape.diffuseTexture = diffuse;
    outShape.firstIndex = static_cast<uint32_t>(ctx.model.indices.size());
    for (uint32_t idx : data.indices)
        ctx.model.indices.push_back(baseVertex + idx);
    outShape.indexCount = static_cast<uint32_t>(data.indices.size());
    ctx.model.shapes.push_back(std::move(outShape));
    ctx.model.shapeCount += 1;
    ctx.model.vertexCount += data.vertexCount;
    ctx.model.triangleCount += data.triangleCount;
    ctx.state[blockIndex] = 2;
    return true;
}

// ---- NetImmerse 4.0.0.2 (Morrowind) NIF parsing --------------------------------

constexpr uint32_t kNifVersion4002 = 0x04000002u;

bool SkipImmBoundingVolume(Cursor &c, int depth, std::string &error)
{
    if (depth > 8)
        return Fail(error, "NetImmerse bounding volume nesting too deep");
    const uint32_t type = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse bounding volume");
    switch (type) {
    case 0xffffffffu: // base volume: empty
        return true;
    case 0: // sphere: center + radius
        if (!c.Skip(16))
            return Fail(error, "truncated NetImmerse sphere bounding volume");
        return true;
    case 1: // box: center + matrix3 + extents
        if (!c.Skip(60))
            return Fail(error, "truncated NetImmerse box bounding volume");
        return true;
    case 2: // capsule: center + axis + extent + radius
        if (!c.Skip(32))
            return Fail(error, "truncated NetImmerse capsule bounding volume");
        return true;
    case 3: // lozenge (4.0.0.2 has radius + center + two axes; no extents)
        if (!c.Skip(40))
            return Fail(error, "truncated NetImmerse lozenge bounding volume");
        return true;
    case 4: { // union
        const uint32_t count = c.U32();
        if (!c.ok || count > 1024u)
            return Fail(error, "invalid NetImmerse union bounding volume count");
        for (uint32_t i = 0; i < count; ++i) {
            if (!SkipImmBoundingVolume(c, depth + 1, error))
                return false;
        }
        return true;
    }
    case 5: // half-space plane (4.0.0.2 has no origin vector)
        if (!c.Skip(16))
            return Fail(error, "truncated NetImmerse half-space bounding volume");
        return true;
    default:
        return Fail(error, "unsupported NetImmerse bounding volume type " + std::to_string(type));
    }
}

struct ImmObjectNet {
    std::string name;
    int32_t extraRef = -1;
    int32_t controllerRef = -1;
};

bool ReadImmObjectNet(Cursor &c, ImmObjectNet &out, std::string &error)
{
    if (!ReadSizedString(c, out.name, 1024u, error))
        return false;
    out.extraRef = c.I32();
    out.controllerRef = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiObjectNET");
    return true;
}

bool ReadImmAVObject(Cursor &c, Xform &xform, std::vector<int32_t> &properties, std::string &error)
{
    c.U16(); // flags
    float t[3] = {c.F32(), c.F32(), c.F32()};
    float r[9];
    for (float &v : r)
        v = c.F32();
    const float scale = c.F32();
    for (int i = 0; i < 3; ++i)
        c.F32(); // velocity
    const uint32_t propertyCount = c.U32();
    if (!c.ok || propertyCount > 100000u)
        return Fail(error, "invalid NetImmerse NiAVObject property count");
    properties.resize(propertyCount);
    for (int32_t &ref : properties)
        ref = c.I32();
    const int32_t hasBounds = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiAVObject");
    if (hasBounds != 0 && !SkipImmBoundingVolume(c, 0, error))
        return false;
    for (float v : t) {
        if (!Finite(v))
            return Fail(error, "non-finite NetImmerse node translation");
    }
    for (float v : r) {
        if (!Finite(v))
            return Fail(error, "non-finite NetImmerse node rotation");
    }
    if (!Finite(scale) || scale == 0.0f)
        return Fail(error, "invalid NetImmerse node scale");
    xform = Xform{};
    for (int row = 0; row < 3; ++row) {
        xform.t[row] = t[row];
        for (int col = 0; col < 3; ++col)
            xform.m[row][col] = r[row * 3 + col] * scale;
    }
    return true;
}

struct ImmShapeData {
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> colors;
    std::vector<float> uvs;
    std::vector<uint16_t> indices;
};

struct ImmBlock {
    enum class Kind { Ignored, Node, Shape, ShapeData, Texturing, Texture, Material };
    Kind kind = Kind::Ignored;
    std::string name;
    Xform xform;
    std::vector<int32_t> properties;
    std::vector<int32_t> children;
    bool isSwitch = false;
    bool rootCollision = false;
    bool strips = false;
    uint32_t switchIndex = 0;
    int32_t dataRef = -1;
    ImmShapeData data;
    int32_t baseTextureRef = -1;
    std::string fileName;
};

bool SkipImmExact(Cursor &c, size_t bytes, const char *what, std::string &error)
{
    if (!c.Skip(bytes))
        return Fail(error, std::string("truncated NetImmerse ") + what);
    return true;
}

bool ParseImmGeometryData(Cursor &c, ImmShapeData &out, std::string &error)
{
    out = ImmShapeData{};
    const uint16_t numVertices = c.U16();
    const int32_t hasVertices = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiGeometryData header");
    if (numVertices > kMaxVertices)
        return Fail(error, "NetImmerse NiGeometryData vertex count out of range");
    if (hasVertices == 0)
        return Fail(error, "NetImmerse NiGeometryData has no stored vertices");
    out.vertexCount = numVertices;
    out.positions.resize(size_t(numVertices) * 3u);
    for (float &v : out.positions) {
        v = c.F32();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiGeometryData vertices");
        if (!Finite(v))
            return Fail(error, "non-finite NetImmerse NiGeometryData vertex");
    }
    const int32_t hasNormals = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiGeometryData normals flag");
    out.normals.assign(size_t(numVertices) * 3u, 0.0f);
    if (hasNormals != 0) {
        for (float &v : out.normals) {
            v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiGeometryData normals");
            if (!Finite(v))
                v = 0.0f; // retail NIFs occasionally carry NaN normals on unused vertices
        }
    }
    if (!c.Skip(16)) // bounding sphere: center + radius
        return Fail(error, "truncated NetImmerse NiGeometryData bounds");
    const int32_t hasColors = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiGeometryData colors flag");
    out.colors.assign(size_t(numVertices) * 4u, 1.0f);
    if (hasColors != 0) {
        for (float &v : out.colors) {
            v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiGeometryData colors");
            if (!Finite(v))
                v = 1.0f;
        }
    }
    const uint16_t dataFlags = c.U16();
    const int32_t hasUV = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiGeometryData UV flags");
    // In 4.0.0.2 dataFlags holds the UV set count; hasUV gates whether any are stored.
    const uint32_t uvSets = hasUV != 0 ? static_cast<uint32_t>(dataFlags & 0x3fu) : 0u;
    if (uvSets > 8u)
        return Fail(error, "NetImmerse NiGeometryData UV set count out of range");
    out.uvs.assign(size_t(numVertices) * 2u, 0.0f);
    for (uint32_t set = 0; set < uvSets; ++set) {
        for (uint32_t i = 0; i < numVertices; ++i) {
            float u = c.F32();
            float v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiGeometryData UVs");
            if (!Finite(u))
                u = 0.0f;
            if (!Finite(v))
                v = 0.0f;
            if (set == 0) {
                out.uvs[size_t(i) * 2u] = u;
                out.uvs[size_t(i) * 2u + 1u] = v;
            }
        }
    }
    return true;
}

bool ParseImmTriShapeData(Cursor &c, ImmShapeData &out, std::string &error)
{
    if (!ParseImmGeometryData(c, out, error))
        return false;
    const uint16_t numTriangles = c.U16();
    const uint32_t numIndices = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiTriShapeData triangle header");
    if (numTriangles > kMaxTriangles || numIndices > kMaxTriangles * 3u ||
        numIndices != static_cast<uint32_t>(numTriangles) * 3u)
        return Fail(error, "NetImmerse NiTriShapeData triangle count mismatch");
    out.triangleCount = numTriangles;
    out.indices.resize(numIndices);
    for (uint16_t &index : out.indices) {
        index = c.U16();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiTriShapeData triangles");
        if (index >= out.vertexCount)
            return Fail(error, "NetImmerse NiTriShapeData triangle index out of range");
    }
    const uint16_t matchGroups = c.U16();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiTriShapeData match groups");
    for (uint16_t g = 0; g < matchGroups; ++g) {
        const uint16_t count = c.U16();
        if (!c.ok || !c.Skip(size_t(count) * 2u))
            return Fail(error, "truncated NetImmerse NiTriShapeData match group");
    }
    return true;
}

bool ParseImmTriStripsData(Cursor &c, ImmShapeData &out, std::string &error)
{
    if (!ParseImmGeometryData(c, out, error))
        return false;
    c.U16(); // declared triangle count (recomputed from the strips)
    const uint16_t numStrips = c.U16();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiTriStripsData header");
    std::vector<uint16_t> lengths(numStrips);
    for (uint16_t &len : lengths) {
        len = c.U16();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiTriStripsData strip lengths");
    }
    out.indices.clear();
    uint32_t triangles = 0;
    for (uint16_t len : lengths) {
        if (len > 0 && len < 3)
            return Fail(error, "NetImmerse NiTriStripsData strip is too short");
        std::vector<uint16_t> strip(len);
        for (uint16_t &idx : strip) {
            idx = c.U16();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiTriStripsData points");
            if (idx >= out.vertexCount)
                return Fail(error, "NetImmerse NiTriStripsData index out of range");
        }
        for (size_t i = 2; i < strip.size(); ++i) {
            const uint16_t a = strip[i - 2];
            const uint16_t b = strip[i - 1];
            const uint16_t d = strip[i];
            if (a == b || b == d || a == d)
                continue;
            if ((i & 1u) == 0u) {
                out.indices.push_back(a);
                out.indices.push_back(b);
                out.indices.push_back(d);
            } else {
                out.indices.push_back(a);
                out.indices.push_back(d);
                out.indices.push_back(b);
            }
            ++triangles;
        }
    }
    out.triangleCount = triangles;
    return true;
}

bool SkipImmParticlesData(Cursor &c, bool rotating, std::string &error)
{
    ImmShapeData ignored;
    if (!ParseImmGeometryData(c, ignored, error))
        return false;
    c.U16(); // num particles
    c.F32(); // particle radius
    c.U16(); // num active
    const int32_t hasSizes = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiParticlesData");
    if (hasSizes != 0 && !c.Skip(size_t(ignored.vertexCount) * 4u))
        return Fail(error, "truncated NetImmerse NiParticlesData sizes");
    if (rotating) {
        const int32_t hasRotations = c.I32();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiRotatingParticlesData");
        if (hasRotations != 0 && !c.Skip(size_t(ignored.vertexCount) * 16u))
            return Fail(error, "truncated NetImmerse NiRotatingParticlesData rotations");
    }
    return true;
}

bool ParseImmTexturingProperty(Cursor &c, int32_t &baseTextureRef, std::string &error)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    baseTextureRef = -1;
    c.U16(); // flags
    c.U32(); // apply mode
    const uint32_t textureCount = c.U32();
    if (!c.ok || textureCount > 64u)
        return Fail(error, "invalid NetImmerse NiTexturingProperty texture count");
    for (uint32_t i = 0; i < textureCount; ++i) {
        const int32_t enabled = c.I32();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiTexturingProperty slot");
        if (enabled == 0)
            continue;
        const int32_t sourceRef = c.I32();
        c.U32(); // clamp
        c.U32(); // filter
        c.U32(); // UV set
        if (!c.Skip(4) || !c.Skip(2)) // PS2 filtering + unknown
            return Fail(error, "truncated NetImmerse NiTexturingProperty texture");
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiTexturingProperty");
        if (i == 0)
            baseTextureRef = sourceRef;
        if (i == 5) {
            if (!c.Skip(24)) // bump map luma bias + bump map matrix
                return Fail(error, "truncated NetImmerse NiTexturingProperty bump fields");
        }
    }
    return true;
}

bool ParseImmSourceTexture(Cursor &c, std::string &fileName, std::string &error)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    fileName.clear();
    const uint8_t external = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiSourceTexture");
    bool hasData = false;
    if (external == 0) {
        const uint8_t internal = c.U8();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiSourceTexture internal flag");
        hasData = internal != 0;
    }
    if (external != 0) {
        if (!ReadSizedString(c, fileName, 1024u, error))
            return false;
        const size_t nul = fileName.find('\0');
        if (nul != std::string::npos)
            fileName.resize(nul);
    }
    if (hasData)
        c.I32(); // pixel data ref
    if (!c.Skip(12) || !c.Skip(1)) // format prefs (3 x u32) + isStatic
        return Fail(error, "truncated NetImmerse NiSourceTexture format prefs");
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiSourceTexture");
    return true;
}

bool ParseImmMaterialProperty(Cursor &c, std::string &error)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    c.U16(); // flags
    if (!c.Skip(4u * 12u + 8u)) // ambient, diffuse, specular, emissive + glossiness, alpha
        return Fail(error, "truncated NetImmerse NiMaterialProperty");
    return true;
}

bool SkipImmIgnoredProperty(Cursor &c, const std::string &type, std::string &error)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    size_t tail = 0;
    if (type == "NiAlphaProperty")
        tail = 3;
    else if (type == "NiDitherProperty" || type == "NiShadeProperty" || type == "NiSpecularProperty" ||
             type == "NiWireframeProperty" || type == "NiZBufferProperty")
        tail = 2;
    else if (type == "NiFogProperty")
        tail = 18;
    else if (type == "NiVertexColorProperty")
        tail = 10;
    else
        return Fail(error, "unsupported NetImmerse property type '" + type + "'");
    if (!c.Skip(tail))
        return Fail(error, "truncated NetImmerse " + type);
    return true;
}

bool SkipImmKeyGroup(Cursor &c, size_t valueBytes, bool quatKeys, const char *what, std::string &error)
{
    const uint32_t count = c.U32();
    if (!c.ok)
        return Fail(error, std::string("truncated NetImmerse ") + what);
    if (count == 0)
        return true;
    const uint32_t interp = c.U32();
    if (!c.ok)
        return Fail(error, std::string("truncated NetImmerse ") + what + " interpolation");
    if (count > kMaxTriangles * 4u)
        return Fail(error, std::string("NetImmerse ") + what + " key count out of range");
    size_t keyBytes = 0;
    if (interp == 1 || interp == 5)
        keyBytes = 4u + (quatKeys ? 16u : valueBytes);
    else if (interp == 2)
        keyBytes = 4u + (quatKeys ? 16u : valueBytes * 3u);
    else if (interp == 3)
        keyBytes = 4u + (quatKeys ? 16u : valueBytes) + 12u;
    else
        return Fail(error, std::string("unsupported NetImmerse ") + what + " key interpolation " +
                               std::to_string(interp));
    if (!c.Skip(size_t(count) * keyBytes))
        return Fail(error, std::string("truncated NetImmerse ") + what + " keys");
    return true;
}

bool SkipImmKeyframeData(Cursor &c, std::string &error)
{
    const uint32_t numRotations = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiKeyframeData");
    if (numRotations != 0) {
        const uint32_t rotationType = c.U32();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiKeyframeData rotation type");
        if (rotationType == 4) {
            c.F32(); // axis order
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiKeyframeData axis order");
            for (int i = 0; i < 3; ++i) {
                if (!SkipImmKeyGroup(c, 4, false, "NiKeyframeData XYZ rotation", error))
                    return false;
            }
        } else {
            if (numRotations > kMaxTriangles * 4u)
                return Fail(error, "NetImmerse NiKeyframeData rotation key count out of range");
            size_t keyBytes = 0;
            if (rotationType == 1 || rotationType == 5 || rotationType == 2)
                keyBytes = 4u + 16u;
            else if (rotationType == 3)
                keyBytes = 4u + 16u + 12u;
            else
                return Fail(error, "unsupported NetImmerse NiKeyframeData rotation type " +
                                       std::to_string(rotationType));
            if (!c.Skip(size_t(numRotations) * keyBytes))
                return Fail(error, "truncated NetImmerse NiKeyframeData rotation keys");
        }
    }
    if (!SkipImmKeyGroup(c, 12, false, "NiKeyframeData translations", error))
        return false;
    if (!SkipImmKeyGroup(c, 4, false, "NiKeyframeData scales", error))
        return false;
    return true;
}

bool SkipImmMorphData(Cursor &c, std::string &error)
{
    const uint32_t numMorphs = c.U32();
    const uint32_t numVertices = c.U32();
    c.U8(); // relative targets
    if (!c.ok || numMorphs > 1024u || numVertices > kMaxVertices)
        return Fail(error, "invalid NetImmerse NiMorphData header");
    for (uint32_t m = 0; m < numMorphs; ++m) {
        const uint32_t numKeys = c.U32();
        const uint32_t interp = c.U32();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiMorphData morph");
        if (numKeys > kMaxTriangles * 4u)
            return Fail(error, "NetImmerse NiMorphData key count out of range");
        size_t keyBytes = 0;
        if (numKeys != 0) {
            if (interp == 1 || interp == 5)
                keyBytes = 4u + 4u;
            else if (interp == 2)
                keyBytes = 4u + 12u;
            else if (interp == 3)
                keyBytes = 4u + 4u + 12u;
            else
                return Fail(error, "unsupported NetImmerse NiMorphData key interpolation " +
                                       std::to_string(interp));
        }
        if (!c.Skip(size_t(numKeys) * keyBytes))
            return Fail(error, "truncated NetImmerse NiMorphData keys");
        if (!c.Skip(size_t(numVertices) * 12u))
            return Fail(error, "truncated NetImmerse NiMorphData vertices");
    }
    return true;
}

bool ReadImmNodeBody(Cursor &c, ImmBlock &block, std::string &error)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    block.name = net.name;
    if (!ReadImmAVObject(c, block.xform, block.properties, error))
        return false;
    const uint32_t childCount = c.U32();
    if (!c.ok || childCount > 100000u)
        return Fail(error, "invalid NetImmerse NiNode child count");
    block.children.resize(childCount);
    for (int32_t &child : block.children)
        child = c.I32();
    const uint32_t effectCount = c.U32();
    if (!c.ok || effectCount > 100000u || !c.Skip(size_t(effectCount) * 4u))
        return Fail(error, "truncated NetImmerse NiNode effects");
    return true;
}

bool ReadImmGeometryBlock(Cursor &c, ImmBlock &block, std::string &error)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    block.name = net.name;
    if (!ReadImmAVObject(c, block.xform, block.properties, error))
        return false;
    block.dataRef = c.I32();
    c.I32(); // skin instance
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiGeometry");
    return true;
}

bool SkipImmParticleController(Cursor &c, std::string &error)
{
    if (!c.Skip(26)) // NiTimeController
        return Fail(error, "truncated NetImmerse NiParticleSystemController");
    if (!c.Skip(24 + 40 + 15 + 16)) // emitter params, color/size/times, flags, dimensions, emitter ref
        return Fail(error, "truncated NetImmerse NiParticleSystemController");
    const uint16_t numSpawnGenerations = c.U16();
    c.F32(); // percentage spawned
    const uint16_t spawnMultiplier = c.U16();
    c.F32(); // spawn speed chaos
    c.F32(); // spawn dir chaos
    const uint16_t numParticles = c.U16();
    c.U16(); // num valid
    if (!c.ok || numSpawnGenerations > 10000u || spawnMultiplier > 10000u)
        return Fail(error, "invalid NetImmerse NiParticleSystemController counts");
    if (!c.Skip(size_t(numParticles) * 40u)) // NiParticleInfo records
        return Fail(error, "truncated NetImmerse NiParticleSystemController particles");
    if (!c.Skip(12 + 1)) // emitter modifier, particle modifier, collider refs + static target bound
        return Fail(error, "truncated NetImmerse NiParticleSystemController tail");
    return true;
}

bool SkipImmSkinData(Cursor &c, std::string &error)
{
    if (!c.Skip(52)) // skin transform (rotation 9 + translation 3 + scale)
        return Fail(error, "truncated NetImmerse NiSkinData transform");
    const uint32_t numBones = c.U32();
    if (!c.ok || numBones > 100000u)
        return Fail(error, "invalid NetImmerse NiSkinData bone count");
    if (!c.Skip(4)) // skin partition ref
        return Fail(error, "truncated NetImmerse NiSkinData partition ref");
    for (uint32_t b = 0; b < numBones; ++b) {
        if (!c.Skip(52 + 16)) // bone transform + bounding sphere
            return Fail(error, "truncated NetImmerse NiSkinData bone");
        const uint16_t numVertices = c.U16();
        if (!c.ok || !c.Skip(size_t(numVertices) * 6u)) // u16 vertex index + f32 weight
            return Fail(error, "truncated NetImmerse NiSkinData vertex weights");
    }
    return true;
}

bool SkipImmPixelData(Cursor &c, std::string &error)
{
    if (!c.Skip(32)) // pixel format: format, 4 color masks, bpp, 2 compare words
        return Fail(error, "truncated NetImmerse NiPixelData format");
    c.I32(); // palette ref
    const uint32_t numMipmaps = c.U32();
    c.U32(); // bytes per pixel
    if (!c.ok || numMipmaps > 64u)
        return Fail(error, "invalid NetImmerse NiPixelData header");
    if (!c.Skip(size_t(numMipmaps) * 12u)) // width, height, offset
        return Fail(error, "truncated NetImmerse NiPixelData mipmaps");
    const uint32_t numPixels = c.U32();
    if (!c.ok || numPixels > 256u * 1024u * 1024u || !c.Skip(numPixels))
        return Fail(error, "truncated NetImmerse NiPixelData payload");
    return true;
}

std::string ImmFindDiffuseTexture(const std::vector<ImmBlock> &blocks, const std::vector<int32_t> &properties,
                                  const std::string &inherited, std::string &error)
{
    std::string result = inherited;
    for (int32_t ref : properties) {
        if (ref < 0)
            continue;
        if (static_cast<size_t>(ref) >= blocks.size()) {
            Fail(error, "NetImmerse property reference out of range");
            return result;
        }
        const ImmBlock &prop = blocks[static_cast<size_t>(ref)];
        if (prop.kind != ImmBlock::Kind::Texturing || prop.baseTextureRef < 0)
            continue;
        const size_t texIndex = static_cast<size_t>(prop.baseTextureRef);
        if (texIndex >= blocks.size()) {
            Fail(error, "NetImmerse texture reference out of range");
            return result;
        }
        if (blocks[texIndex].kind == ImmBlock::Kind::Texture)
            result = blocks[texIndex].fileName;
    }
    return result;
}

struct ImmBuildContext {
    const std::vector<ImmBlock> &blocks;
    NifModel &model;
    std::vector<uint8_t> state;
};

bool EqualsIgnoreCaseAscii(const std::string &a, const char *b)
{
    const size_t len = std::strlen(b);
    if (a.size() != len)
        return false;
    for (size_t i = 0; i < len; ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool BuildImmGeometry(ImmBuildContext &ctx, uint32_t blockIndex, const Xform &parent, const std::string &inheritedTexture,
                      int depth, std::string &error)
{
    if (depth > 32)
        return Fail(error, "NetImmerse NIF node hierarchy exceeds depth limit");
    if (blockIndex >= ctx.blocks.size())
        return Fail(error, "NetImmerse NIF block reference out of range");
    if (ctx.state[blockIndex] == 1)
        return Fail(error, "NetImmerse NIF hierarchy contains a cycle");
    if (ctx.state[blockIndex] == 2)
        return true;
    const ImmBlock &block = ctx.blocks[blockIndex];
    if (block.kind == ImmBlock::Kind::Ignored) {
        ctx.state[blockIndex] = 2;
        return true;
    }
    ctx.state[blockIndex] = 1;

    if (block.kind == ImmBlock::Kind::Node) {
        if (block.rootCollision) {
            // RootCollisionNode holds invisible collision hulls; visual geometry comes from the other branches.
            ctx.state[blockIndex] = 2;
            return true;
        }
        if (ctx.model.rootName.empty())
            ctx.model.rootName = block.name;
        Xform local = block.xform;
        // OpenMW ignores root-node transforms in Morrowind NIFs except bip01.
        if (depth == 0 && blockIndex == 0 && !EqualsIgnoreCaseAscii(block.name, "bip01"))
            local = Xform{};
        const Xform world = MulXform(parent, local);
        const std::string texture = ImmFindDiffuseTexture(ctx.blocks, block.properties, inheritedTexture, error);
        if (!error.empty())
            return false;
        if (block.isSwitch && block.switchIndex < block.children.size()) {
            const int32_t child = block.children[block.switchIndex];
            if (child >= 0) {
                if (static_cast<uint32_t>(child) >= ctx.blocks.size())
                    return Fail(error, "NetImmerse NiNode child reference out of range");
                if (!BuildImmGeometry(ctx, static_cast<uint32_t>(child), world, texture, depth + 1, error))
                    return false;
            }
        } else {
            for (int32_t child : block.children) {
                if (child < 0)
                    continue;
                if (static_cast<uint32_t>(child) >= ctx.blocks.size())
                    return Fail(error, "NetImmerse NiNode child reference out of range");
                if (!BuildImmGeometry(ctx, static_cast<uint32_t>(child), world, texture, depth + 1, error))
                    return false;
            }
        }
        ctx.state[blockIndex] = 2;
        return true;
    }

    if (block.kind != ImmBlock::Kind::Shape)
        return Fail(error, "unsupported NetImmerse root/node block kind");

    if (block.dataRef < 0 || static_cast<size_t>(block.dataRef) >= ctx.blocks.size())
        return Fail(error, "NetImmerse NiTriShape data reference out of range");
    const ImmBlock &dataBlock = ctx.blocks[static_cast<size_t>(block.dataRef)];
    if (dataBlock.kind != ImmBlock::Kind::ShapeData)
        return Fail(error, "NetImmerse NiTriShape references a non-geometry-data block");
    if (dataBlock.strips != block.strips)
        return Fail(error, "NetImmerse geometry block and data block types do not match");
    const ImmShapeData &data = dataBlock.data;

    const std::string diffuse = ImmFindDiffuseTexture(ctx.blocks, block.properties, inheritedTexture, error);
    if (!error.empty())
        return false;

    const Xform world = MulXform(parent, block.xform);
    float normalM[3][3];
    if (!NormalMatrix(world, normalM)) {
        for (int r = 0; r < 3; ++r)
            for (int col = 0; col < 3; ++col)
                normalM[r][col] = world.m[r][col];
    }

    std::vector<float> normals = data.normals;
    if (normals.empty() ||
        std::all_of(normals.begin(), normals.end(), [](float v) { return v == 0.0f; })) {
        std::vector<float> accum(size_t(data.vertexCount) * 3u, 0.0f);
        for (size_t t = 0; t + 2 < data.indices.size(); t += 3) {
            const uint32_t i0 = data.indices[t], i1 = data.indices[t + 1], i2 = data.indices[t + 2];
            const float x0 = data.positions[size_t(i0) * 3u], y0 = data.positions[size_t(i0) * 3u + 1u],
                        z0 = data.positions[size_t(i0) * 3u + 2u];
            const float x1 = data.positions[size_t(i1) * 3u], y1 = data.positions[size_t(i1) * 3u + 1u],
                        z1 = data.positions[size_t(i1) * 3u + 2u];
            const float x2 = data.positions[size_t(i2) * 3u], y2 = data.positions[size_t(i2) * 3u + 1u],
                        z2 = data.positions[size_t(i2) * 3u + 2u];
            const float e1x = x1 - x0, e1y = y1 - y0, e1z = z1 - z0;
            const float e2x = x2 - x0, e2y = y2 - y0, e2z = z2 - z0;
            const float nx = e1y * e2z - e1z * e2y;
            const float ny = e1z * e2x - e1x * e2z;
            const float nz = e1x * e2y - e1y * e2x;
            for (uint32_t idx : {i0, i1, i2}) {
                accum[size_t(idx) * 3u] += nx;
                accum[size_t(idx) * 3u + 1u] += ny;
                accum[size_t(idx) * 3u + 2u] += nz;
            }
        }
        normals = std::move(accum);
    }

    const uint32_t baseVertex = static_cast<uint32_t>(ctx.model.vertices.size());
    ctx.model.vertices.reserve(ctx.model.vertices.size() + data.vertexCount);
    for (uint32_t i = 0; i < data.vertexCount; ++i) {
        const float px = data.positions[size_t(i) * 3u], py = data.positions[size_t(i) * 3u + 1u],
                    pz = data.positions[size_t(i) * 3u + 2u];
        float wx = 0, wy = 0, wz = 0;
        TransformPoint(world, px, py, pz, wx, wy, wz);
        const float nx = normals[size_t(i) * 3u], ny = normals[size_t(i) * 3u + 1u],
                    nz = normals[size_t(i) * 3u + 2u];
        float tnx = normalM[0][0] * nx + normalM[0][1] * ny + normalM[0][2] * nz;
        float tny = normalM[1][0] * nx + normalM[1][1] * ny + normalM[1][2] * nz;
        float tnz = normalM[2][0] * nx + normalM[2][1] * ny + normalM[2][2] * nz;
        const float nlen = std::sqrt(tnx * tnx + tny * tny + tnz * tnz);
        if (nlen > 1.0e-8f) {
            tnx /= nlen;
            tny /= nlen;
            tnz /= nlen;
        } else {
            tnx = 0.0f;
            tny = 1.0f;
            tnz = 0.0f;
        }
        const Vec3 ep = GameToEnginePoint(wx, wy, wz);
        const Vec3 en = GameToEnginePoint(tnx, tny, tnz);
        NifVertex v;
        v.px = ep.x;
        v.py = ep.y;
        v.pz = ep.z;
        const float enLen = std::sqrt(en.x * en.x + en.y * en.y + en.z * en.z);
        v.nx = enLen > 1.0e-8f ? en.x / enLen : 0.0f;
        v.ny = enLen > 1.0e-8f ? en.y / enLen : 1.0f;
        v.nz = enLen > 1.0e-8f ? en.z / enLen : 0.0f;
        v.r = data.colors[size_t(i) * 4u];
        v.g = data.colors[size_t(i) * 4u + 1u];
        v.b = data.colors[size_t(i) * 4u + 2u];
        v.a = data.colors[size_t(i) * 4u + 3u];
        v.u = data.uvs[size_t(i) * 2u];
        v.v = data.uvs[size_t(i) * 2u + 1u];
        if (!Finite(v.px) || !Finite(v.py) || !Finite(v.pz))
            return Fail(error, "NetImmerse NiTriShape produced a non-finite world vertex");
        ctx.model.vertices.push_back(v);
    }

    NifShape outShape;
    outShape.name = block.name;
    outShape.diffuseTexture = diffuse;
    outShape.firstIndex = static_cast<uint32_t>(ctx.model.indices.size());
    for (uint16_t idx : data.indices)
        ctx.model.indices.push_back(baseVertex + idx);
    outShape.indexCount = static_cast<uint32_t>(data.indices.size());
    ctx.model.shapes.push_back(std::move(outShape));
    ctx.model.shapeCount += 1;
    ctx.model.vertexCount += data.vertexCount;
    ctx.model.triangleCount += data.triangleCount;
    ctx.state[blockIndex] = 2;
    return true;
}

bool ParseNetImmerse4(const uint8_t *data, size_t size, NifModel &out, std::string &error)
{
    size_t lineEnd = 0;
    while (lineEnd < size && lineEnd < 256 && data[lineEnd] != '\n')
        ++lineEnd;
    if (lineEnd >= size || lineEnd >= 256)
        return Fail(error, "missing NetImmerse version line");
    std::string line(reinterpret_cast<const char *>(data), lineEnd);
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    if (line != "NetImmerse File Format, Version 4.0.0.2")
        return Fail(error, "unsupported NetImmerse version line '" + line + "' (expected 4.0.0.2)");

    Cursor c(data, size);
    c.pos = lineEnd + 1;
    const uint32_t version = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse header");
    if (version != kNifVersion4002)
        return Fail(error, "unsupported NetImmerse NIF version 0x" + std::to_string(version) + " (expected 4.0.0.2)");
    const uint32_t recordCount = c.U32();
    if (!c.ok || recordCount == 0 || recordCount > kMaxBlocks)
        return Fail(error, "invalid NetImmerse record count");

    std::vector<ImmBlock> blocks;
    blocks.reserve(recordCount);
    std::string scratch;
    for (uint32_t index = 0; index < recordCount; ++index) {
        std::string type;
        if (!ReadSizedString(c, type, 256u, error))
            return false;
        if (type.empty())
            return Fail(error, "blank NetImmerse record type at index " + std::to_string(index));
        ImmBlock block;
        if (type == "NiNode" || type == "RootCollisionNode" || type == "AvoidNode" || type == "NiBSAnimationNode" ||
            type == "NiBSParticleNode" || type == "NiBillboardNode" || type == "NiSwitchNode") {
            block.kind = ImmBlock::Kind::Node;
            block.rootCollision = type == "RootCollisionNode";
            block.isSwitch = type == "NiSwitchNode";
            if (!ReadImmNodeBody(c, block, error))
                return false;
            if (block.isSwitch) {
                block.switchIndex = c.U32();
                if (!c.ok)
                    return Fail(error, "truncated NetImmerse NiSwitchNode index");
            }
        } else if (type == "NiTriShape" || type == "NiTriStrips") {
            block.kind = ImmBlock::Kind::Shape;
            block.strips = type == "NiTriStrips";
            if (!ReadImmGeometryBlock(c, block, error))
                return false;
        } else if (type == "NiTriShapeData") {
            block.kind = ImmBlock::Kind::ShapeData;
            if (!ParseImmTriShapeData(c, block.data, error))
                return false;
        } else if (type == "NiTriStripsData") {
            block.kind = ImmBlock::Kind::ShapeData;
            block.strips = true;
            if (!ParseImmTriStripsData(c, block.data, error))
                return false;
        } else if (type == "NiParticles" || type == "NiRotatingParticles" || type == "NiAutoNormalParticles") {
            if (!ReadImmGeometryBlock(c, block, error))
                return false;
        } else if (type == "NiParticlesData" || type == "NiAutoNormalParticlesData") {
            if (!SkipImmParticlesData(c, false, error))
                return false;
        } else if (type == "NiRotatingParticlesData") {
            if (!SkipImmParticlesData(c, true, error))
                return false;
        } else if (type == "NiTexturingProperty") {
            block.kind = ImmBlock::Kind::Texturing;
            if (!ParseImmTexturingProperty(c, block.baseTextureRef, error))
                return false;
        } else if (type == "NiSourceTexture") {
            block.kind = ImmBlock::Kind::Texture;
            if (!ParseImmSourceTexture(c, block.fileName, error))
                return false;
        } else if (type == "NiMaterialProperty") {
            block.kind = ImmBlock::Kind::Material;
            if (!ParseImmMaterialProperty(c, error))
                return false;
        } else if (type == "NiAlphaProperty" || type == "NiDitherProperty" || type == "NiFogProperty" ||
                   type == "NiShadeProperty" || type == "NiSpecularProperty" || type == "NiWireframeProperty" ||
                   type == "NiZBufferProperty" || type == "NiVertexColorProperty") {
            if (!SkipImmIgnoredProperty(c, type, error))
                return false;
        } else if (type == "NiStringExtraData") {
            if (!SkipImmExact(c, 8, "NiStringExtraData header", error) ||
                !ReadSizedString(c, scratch, 1u << 20, error))
                return false;
        } else if (type == "NiTextKeyExtraData") {
            if (!SkipImmExact(c, 8, "NiTextKeyExtraData header", error))
                return false;
            const uint32_t count = c.U32();
            if (!c.ok || count > 100000u)
                return Fail(error, "invalid NetImmerse NiTextKeyExtraData count");
            for (uint32_t i = 0; i < count; ++i) {
                c.F32(); // time
                if (!c.ok || !ReadSizedString(c, scratch, 1u << 20, error))
                    return c.ok ? false : Fail(error, "truncated NetImmerse NiTextKeyExtraData key");
            }
        } else if (type == "NiVertWeightsExtraData") {
            if (!SkipImmExact(c, 8, "NiVertWeightsExtraData header", error))
                return false;
            const uint16_t count = c.U16();
            if (!c.ok || !c.Skip(size_t(count) * 4u))
                return Fail(error, "truncated NetImmerse NiVertWeightsExtraData");
        } else if (type == "NiFloatExtraData" || type == "NiIntegerExtraData" || type == "NiBooleanExtraData") {
            if (!SkipImmExact(c, 12, type.c_str(), error))
                return false;
        } else if (type == "NiVectorExtraData") {
            if (!SkipImmExact(c, 24, "NiVectorExtraData", error))
                return false;
        } else if (type == "NiStringsExtraData") {
            if (!SkipImmExact(c, 8, "NiStringsExtraData header", error))
                return false;
            const uint32_t count = c.U32();
            if (!c.ok || count > 100000u)
                return Fail(error, "invalid NetImmerse NiStringsExtraData count");
            for (uint32_t i = 0; i < count; ++i) {
                if (!ReadSizedString(c, scratch, 1u << 20, error))
                    return false;
            }
        } else if (type == "NiKeyframeController" || type == "NiVisController" || type == "NiAlphaController" ||
                   type == "NiMaterialColorController" || type == "NiLightColorController") {
            if (!SkipImmExact(c, 30, type.c_str(), error))
                return false;
        } else if (type == "NiUVController") {
            if (!SkipImmExact(c, 32, "NiUVController", error))
                return false;
        } else if (type == "NiGeomMorpherController") {
            if (!SkipImmExact(c, 31, "NiGeomMorpherController", error))
                return false;
        } else if (type == "NiPathController") {
            if (!SkipImmExact(c, 48, "NiPathController", error))
                return false;
        } else if (type == "NiParticleSystemController" || type == "NiBSPArrayController") {
            if (!SkipImmParticleController(c, error))
                return false;
        } else if (type == "NiParticleGrowFade") {
            if (!SkipImmExact(c, 16, "NiParticleGrowFade", error))
                return false;
        } else if (type == "NiParticleColorModifier") {
            if (!SkipImmExact(c, 12, "NiParticleColorModifier", error))
                return false;
        } else if (type == "NiGravity") {
            if (!SkipImmExact(c, 44, "NiGravity", error))
                return false;
        } else if (type == "NiParticleRotation") {
            if (!SkipImmExact(c, 25, "NiParticleRotation", error))
                return false;
        } else if (type == "NiPlanarCollider") {
            if (!SkipImmExact(c, 72, "NiPlanarCollider", error))
                return false;
        } else if (type == "NiSphericalCollider") {
            if (!SkipImmExact(c, 28, "NiSphericalCollider", error))
                return false;
        } else if (type == "NiParticleBomb") {
            if (!SkipImmExact(c, 56, "NiParticleBomb", error))
                return false;
        } else if (type == "NiKeyframeData") {
            if (!SkipImmKeyframeData(c, error))
                return false;
        } else if (type == "NiVisData") {
            const uint32_t count = c.U32();
            if (!c.ok || count > kMaxTriangles * 4u || !c.Skip(size_t(count) * 5u))
                return Fail(error, "truncated NetImmerse NiVisData");
        } else if (type == "NiFloatData") {
            if (!SkipImmKeyGroup(c, 4, false, "NiFloatData", error))
                return false;
        } else if (type == "NiPosData") {
            if (!SkipImmKeyGroup(c, 12, false, "NiPosData", error))
                return false;
        } else if (type == "NiColorData") {
            if (!SkipImmKeyGroup(c, 16, false, "NiColorData", error))
                return false;
        } else if (type == "NiUVData") {
            for (int i = 0; i < 4; ++i) {
                if (!SkipImmKeyGroup(c, 4, false, "NiUVData", error))
                    return false;
            }
        } else if (type == "NiMorphData") {
            if (!SkipImmMorphData(c, error))
                return false;
        } else if (type == "NiSkinInstance") {
            if (!SkipImmExact(c, 8, "NiSkinInstance header", error))
                return false;
            const uint32_t boneCount = c.U32();
            if (!c.ok || boneCount > 100000u || !c.Skip(size_t(boneCount) * 4u))
                return Fail(error, "truncated NetImmerse NiSkinInstance bones");
        } else if (type == "NiSkinData") {
            if (!SkipImmSkinData(c, error))
                return false;
        } else if (type == "NiPixelData") {
            if (!SkipImmPixelData(c, error))
                return false;
        } else if (type == "NiPalette") {
            if (!SkipImmExact(c, 1, "NiPalette header", error))
                return false;
            const uint32_t count = c.U32();
            if (!c.ok || count > 4096u || !c.Skip(size_t(count) * 4u))
                return Fail(error, "truncated NetImmerse NiPalette");
        } else if (type == "NiPointLight" || type == "NiTextureEffect" || type == "NiCamera") {
            ImmObjectNet net;
            if (!ReadImmObjectNet(c, net, error))
                return false;
            Xform ignoredXform;
            std::vector<int32_t> ignoredProperties;
            if (!ReadImmAVObject(c, ignoredXform, ignoredProperties, error))
                return false;
            if (type == "NiCamera") {
                if (!SkipImmExact(c, 52, "NiCamera", error))
                    return false;
            } else {
                const uint32_t affectedCount = c.U32();
                if (!c.ok || affectedCount > 100000u || !c.Skip(size_t(affectedCount) * 4u))
                    return Fail(error, "truncated NetImmerse " + type + " affected nodes");
                if (type == "NiPointLight") {
                    if (!SkipImmExact(c, 52, "NiPointLight", error))
                        return false;
                } else if (!SkipImmExact(c, 91, "NiTextureEffect", error)) {
                    return false;
                }
            }
        } else {
            return Fail(error, "unsupported NetImmerse 4.0.0.2 record type '" + type + "' at index " +
                                   std::to_string(index));
        }
        blocks.push_back(std::move(block));
    }

    const uint32_t rootCount = c.U32();
    if (!c.ok || rootCount > recordCount)
        return Fail(error, "invalid NetImmerse root count");
    std::vector<uint32_t> roots;
    for (uint32_t i = 0; i < rootCount; ++i) {
        const int32_t root = c.I32();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse root table");
        if (root < 0)
            continue;
        if (static_cast<uint32_t>(root) >= blocks.size())
            return Fail(error, "NetImmerse root index out of range");
        roots.push_back(static_cast<uint32_t>(root));
    }
    if (roots.empty())
        return Fail(error, "NetImmerse NIF has no root blocks");

    ImmBuildContext ctx{blocks, out, std::vector<uint8_t>(blocks.size(), 0)};
    for (uint32_t root : roots) {
        const ImmBlock::Kind kind = blocks[root].kind;
        if (kind != ImmBlock::Kind::Node && kind != ImmBlock::Kind::Shape)
            continue;
        if (!BuildImmGeometry(ctx, root, Xform{}, std::string(), 0, error))
            return false;
    }
    if (out.shapes.empty() || out.vertices.empty() || out.indices.empty())
        return Fail(error, "NIF contains no NiTriShape geometry");
    out.blockCount = recordCount;
    out.bsVersion = 0;
    out.nifVersion = kNifVersion4002;
    return true;
}

} // namespace

bool NifReader::Parse(const uint8_t *data, size_t size, NifModel &out, std::string &error)
{
    out = NifModel{};
    error.clear();
    if (data != nullptr && size >= 4 && std::memcmp(data, "NNIF", 4) == 0)
        return Fail(error, "custom NNIF container rejected: only real Gamebryo 20.2.0.7 and NetImmerse 4.0.0.2 NIF files are supported");
    if (data != nullptr && size >= 22 && std::memcmp(data, "NetImmerse File Format", 22) == 0)
        return ParseNetImmerse4(data, size, out, error);
    Header h;
    if (!ParseHeader(data, size, h, error))
        return false;
    out.blockCount = h.blockCount;
    out.nifVersion = h.version;
    out.bsVersion = h.bsVersion;

    BuildContext ctx{h, out, std::vector<uint8_t>(h.blocks.size(), 0), -1, Xform{}};
    for (uint32_t root : h.rootIndices) {
        const std::string &rootType = h.blocks[root].type;
        if (rootType != "NiNode" && rootType != "NiTriShape")
            return Fail(error, "unsupported NIF root block type '" + rootType + "'");
        if (!ParseNodeBlock(ctx, root, ctx.identity, 0, error))
            return false;
    }
    if (out.shapes.empty() || out.vertices.empty() || out.indices.empty())
        return Fail(error, "NIF contains no NiTriShape geometry");

    if (ctx.collisionRef >= 0) {
        if (static_cast<size_t>(ctx.collisionRef) >= h.blocks.size())
            return Fail(error, "collision object reference out of range");
        std::vector<BhkBlockView> views;
        views.reserve(h.blocks.size());
        for (const Block &b : h.blocks)
            views.push_back(BhkBlockView{b.type.c_str(), b.data, b.size});
        BhkBodyDesc body;
        std::string bhkError;
        if (!TranslateBhkCollisionObject(views.data(), views.size(), static_cast<uint32_t>(ctx.collisionRef),
                                         h.bsVersion, body, bhkError)) {
            return Fail(error, "bhk collision translation failed: " + bhkError);
        }
        ConvertBhkToEngine(body);
        out.collision = std::move(body);
        out.hasCollision = true;
    }
    return true;
}

bool NifReader::LoadFile(const std::string &path, NifModel &out, std::string &error)
{
    out = NifModel{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open NIF '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > 256ll * 1024ll * 1024ll)
        return Fail(error, "NIF '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return Fail(error, "failed to read NIF '" + path + "'");
    if (!Parse(bytes.data(), bytes.size(), out, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

} // namespace openck
