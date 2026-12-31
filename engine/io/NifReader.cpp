#include "io/NifReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <unordered_map>
#include <utility>

namespace openck {
namespace {

constexpr uint32_t kNifVersion33013 = 0x0303000du;
constexpr uint32_t kNifVersion4002 = 0x04000002u;
constexpr uint32_t kNifVersion4210 = 0x04020100u;
constexpr uint32_t kNifVersion10200 = 0x0a020000u;
constexpr uint32_t kNifVersion20004 = 0x14000004u;
constexpr uint32_t kNifVersion20005 = 0x14000005u;
constexpr uint32_t kNifVersion20207 = 0x14020007u;
constexpr uint32_t kNifBsVersionOblivion = 11u;
constexpr uint32_t kNifBsVersionFallout3 = 34u;
constexpr uint32_t kNifUserVersionSkyrim = 12u;
constexpr uint32_t kNifBsVersionSkyrim = 83u;
constexpr uint32_t kNifBsVersionSkyrimSe = 100u;
constexpr uint32_t kNifBsVersionFallout4 = 130u;
constexpr uint32_t kNifBsVersionStarfield = 173u;
constexpr uint32_t kNifBsVersionStarfieldMax = 175u;
inline bool IsStarfieldBsVersion(uint32_t bsVersion)
{
    return bsVersion >= kNifBsVersionStarfield && bsVersion <= kNifBsVersionStarfieldMax;
}
// Header layout thresholds from the NIF format definition (nifgen Header).
constexpr uint32_t kNifVersionStringTable = 0x14010001u;    // 20.1.0.1
constexpr uint32_t kNifVersionIndexedStrings = 0x14010003u; // 20.1.0.3
constexpr uint32_t kNifVersionBlockSizeTable = 0x14020005u; // 20.2.0.5
constexpr uint32_t kNifVersionGeometryGroupId = 167837810u;
constexpr uint32_t kNifVersionFlagsBytes = 167837696u;      // 10.1.0.0
constexpr uint32_t kNifVersionConsistencyFlags = 167772416u;
constexpr uint32_t kNifVersionAdditionalData = 335544324u;  // 20.0.0.4
constexpr uint32_t kNifVersionMaterialList = 335675397u;    // 20.2.0.5
constexpr uint32_t kNifVersionMaterialListUpdate = 335675399u; // 20.2.0.7
constexpr uint32_t kNifVersionLegacyMaterialDataEnd = 335609859u; // 20.1.0.3
constexpr uint32_t kNifVersionTriStripsPoints = 167772419u;
constexpr uint32_t kNifVersionTriShapeHasTriangles = 167837696u;
constexpr uint32_t kNifVersionTriShapeMatchGroups = 50397184u;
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
    uint64_t U64()
    {
        const uint64_t lo = U32();
        const uint64_t hi = U32();
        return lo | (hi << 32);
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
    std::vector<NifParticleEmitter> particleEmitters;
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

bool ReadNifString(Cursor &c, const Header &h, std::string &out, std::string &error)
{
    // Inline length-prefixed strings through 20.0.0.5; header string-table
    // indices from 20.1.0.3 on (all 20.2.0.7 files).
    if (h.version >= kNifVersionIndexedStrings)
        return ReadIndexedString(c, h, out, error);
    return ReadSizedString(c, out, 1024u, error);
}

bool SkipObjectNetPrefix(Cursor &c, const Header &h, std::string &error, std::string *outName = nullptr)
{
    std::string name;
    if (!ReadNifString(c, h, name, error))
        return false;
    if (outName != nullptr)
        *outName = name;
    const uint32_t extraCount = c.U32();
    if (!c.ok || extraCount > 100000u)
        return Fail(error, "invalid extra data count");
    if (!c.Skip(static_cast<size_t>(extraCount) * 4u))
        return Fail(error, "truncated extra data list");
    c.I32(); // controller
    if (!c.ok)
        return Fail(error, "truncated NiObjectNET");
    return true;
}

bool WalkLegacyBlock(Cursor &c, const Header &h, const std::string &type, std::string &error,
                     std::vector<NifParticleEmitter> *emitters = nullptr);
void ExtractLegacyParticles(Header &h);

bool ParseHeader(const uint8_t *data, size_t size, Header &h, std::string &error)
{
    if (data == nullptr)
        return Fail(error, "empty or truncated NIF file");
    if (size >= 4 && std::memcmp(data, "NNIF", 4) == 0)
        return Fail(error, "custom NNIF container rejected: only real Gamebryo 20.0.0.x/20.2.0.7 and NetImmerse 4.0.0.2 NIF files are supported");
    if (size < 16)
        return Fail(error, "empty or truncated NIF file");
    if (std::memcmp(data, "NetImmerse File Format", 22) == 0 &&
        !(size >= 39 && std::memcmp(data, "NetImmerse File Format, Version 10.0.1.", 39) == 0))
        return Fail(error, "legacy NetImmerse NIF rejected: expected NetImmerse 4.0.0.2");

    size_t lineEnd = 0;
    while (lineEnd < size && lineEnd < 256 && data[lineEnd] != '\n')
        ++lineEnd;
    if (lineEnd >= size || lineEnd >= 256)
        return Fail(error, "missing Gamebryo version line");
    const std::string line(reinterpret_cast<const char *>(data), lineEnd);
    const std::string gbPrefix = "Gamebryo File Format, Version ";
    const std::string niPrefix = "NetImmerse File Format, Version ";
    std::string versionText;
    bool isNi1001 = false;
    if (line.rfind(gbPrefix, 0) == 0) {
        versionText = line.substr(gbPrefix.size());
    } else if (line.rfind(niPrefix, 0) == 0) {
        versionText = line.substr(niPrefix.size());
        isNi1001 = (versionText == "10.0.1.0" || versionText == "10.0.1.2");
        if (!isNi1001)
            return Fail(error, "unsupported NetImmerse version line '" + line + "'");
    } else {
        return Fail(error, "not a Gamebryo NIF (missing 'Gamebryo File Format' header)");
    }
    uint32_t expectedVersion = 0;
    if (versionText == "20.2.0.7")
        expectedVersion = kNifVersion20207;
    else if (versionText == "20.0.0.5")
        expectedVersion = kNifVersion20005;
    else if (versionText == "20.0.0.4")
        expectedVersion = kNifVersion20004;
    else if (versionText == "10.2.0.0")
        expectedVersion = kNifVersion10200;
    else if (versionText == "10.1.0.106")
        expectedVersion = 0x0A01006Au;
    else if (versionText == "10.1.0.101")
        expectedVersion = 0x0A010065u;
    else if (versionText == "10.0.1.0")
        expectedVersion = 0x0A000100u;
    else if (versionText == "10.0.1.2")
        expectedVersion = 0x0A000102u;
    else
        return Fail(error, "unsupported Gamebryo version line '" + line +
                               "' (expected 20.2.0.7, 20.0.0.5, 20.0.0.4, 10.2.0.0, 10.1.0.10x or 10.0.1.x)");

    Cursor c(data, size);
    c.pos = lineEnd + 1;
    h.version = c.U32();
    const uint8_t endian = (h.version >= kNifVersion20004) ? c.U8() : 1u;
    if (isNi1001) {
        // Most 10.0.1.x NIFs omit userVersion/bsVersion/exportInfo, but a subset of
        // 10.0.1.2 files (e.g. kvatch castle int entrance.nif) include bsVersion(u32) + 3 exportInfo strings.
        const bool has10012Export =
            (h.version == 0x0A000102u && c.Has(6u) &&
             (uint32_t(c.data[c.pos + 4]) | (uint32_t(c.data[c.pos + 5]) << 8) |
              (uint32_t(c.data[c.pos + 6]) << 16) | (uint32_t(c.data[c.pos + 7]) << 24)) <= 11u &&
             c.Has(10u) && c.data[c.pos + 8] > 0u && c.data[c.pos + 8] < 64u &&
             c.data[c.pos + 9] >= 32u && c.data[c.pos + 9] < 127u);
        h.userVersion = 10u;
        h.blockCount = c.U32();
        if (has10012Export) {
            h.bsVersion = c.U32();
            for (int i = 0; i < 3; ++i) {
                const uint8_t len = c.U8();
                if (!c.ok || len == 0 || !c.Skip(len))
                    return Fail(error, "malformed 10.0.1.2 NIF export info");
            }
        } else {
            h.bsVersion = 1u;
        }
    } else {
        h.userVersion = c.U32();
        h.blockCount = c.U32();
        h.bsVersion = c.U32();
    }
    if (!c.ok)
        return Fail(error, "truncated NIF header");
    if (h.version != expectedVersion)
        return Fail(error, "unsupported NIF file version 0x" + std::to_string(h.version));
    if (endian != 1)
        return Fail(error, "big-endian NIF files are unsupported");
    if (h.blockCount == 0 || h.blockCount > kMaxBlocks)
        return Fail(error, "invalid NIF block count " + std::to_string(h.blockCount));

    const bool legacy = h.version < kNifVersionBlockSizeTable;
    if (legacy) {
        const bool bsOk = (h.version <= kNifVersion10200)
                              ? (h.bsVersion >= 1u && h.bsVersion <= kNifBsVersionOblivion)
                              : (h.bsVersion == kNifBsVersionOblivion);
        if (!bsOk)
            return Fail(error, "unsupported NIF bsVersion " + std::to_string(h.bsVersion) +
                                   " (expected 11 for 20.0.0.x, 1-11 for 10.2.0.0)");
        if (h.userVersion != 10u && h.userVersion != 11u)
            return Fail(error, "unsupported NIF user version " + std::to_string(h.userVersion) +
                                   " (expected 10 or 11 for 20.0.0.x/10.2.0.0)");
    } else {
        const bool isFo3Early = ((h.bsVersion == 14u || h.bsVersion == 21u || h.bsVersion == 26u) && h.userVersion == 11u);
        const bool supported = ((h.bsVersion == kNifBsVersionFallout3 || isFo3Early) && h.userVersion == 11u) ||
                               ((h.bsVersion == kNifBsVersionSkyrim || h.bsVersion == kNifBsVersionSkyrimSe ||
                                 h.bsVersion == kNifBsVersionFallout4 || IsStarfieldBsVersion(h.bsVersion)) &&
                                h.userVersion == kNifUserVersionSkyrim);
        if (!supported) {
            if (h.bsVersion != kNifBsVersionFallout3 && h.bsVersion != 14u && h.bsVersion != 21u &&
                h.bsVersion != kNifBsVersionSkyrim &&
                h.bsVersion != kNifBsVersionSkyrimSe && h.bsVersion != kNifBsVersionFallout4 &&
                !IsStarfieldBsVersion(h.bsVersion))
                return Fail(error, "unsupported NIF bsVersion " + std::to_string(h.bsVersion) +
                                       " (expected 14, 21, 34, 83, 100, 130 or 173-175)");
            if (h.userVersion != 11u && h.userVersion != kNifUserVersionSkyrim)
                return Fail(error, "unsupported NIF user version " + std::to_string(h.userVersion) +
                                       " (expected 11 for bsVersion 34, 12 for 83/100/130/173-175)");
            return Fail(error, "unsupported NIF bsVersion " + std::to_string(h.bsVersion) +
                                   " for user version " + std::to_string(h.userVersion));
        }
    }

    // Export info: three length-prefixed NUL-terminated strings (absent in 10.0.1.x).
    if (!isNi1001) {
        for (int i = 0; i < 3; ++i) {
            const uint8_t len = c.U8();
            if (!c.ok || len == 0)
                return Fail(error, "malformed NIF export info");
            if (!c.Skip(len))
                return Fail(error, "truncated NIF export info");
        }
    }
    // Fallout 4 (bsVersion 130+) includes a fourth short string (maxFilePath / source path)
    // right before the block type count.
    if (h.bsVersion >= kNifBsVersionFallout4) {
        const uint8_t len = c.U8();
        if (!c.ok || !c.Skip(len))
            return Fail(error, "truncated NIF export path");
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

    // Per-block size table arrived in 20.2.0.5; earlier containers (Oblivion)
    // have to be walked sequentially to recover block boundaries.
    std::vector<uint32_t> blockSizes;
    if (!legacy) {
        blockSizes.resize(h.blockCount);
        for (uint32_t i = 0; i < h.blockCount; ++i) {
            blockSizes[i] = c.U32();
            if (!c.ok)
                return Fail(error, "truncated NIF block size table");
        }
    }

    // Header string table arrived in 20.1.0.1. Pre-20.1 containers use inline
    // length-prefixed strings everywhere.
    h.strings.clear();
    if (h.version >= kNifVersionStringTable) {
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
    }

    if (h.version < kNifVersion10200 && !c.Skip(4u))
        return Fail(error, "truncated pre-10.2 header unknown int");
    const uint32_t numGroups = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NIF groups field");
    if (numGroups > 10000u)
        return Fail(error, "invalid NIF group count " + std::to_string(numGroups));
    if (!c.Skip(size_t(numGroups) * 4u))
        return Fail(error, "truncated NIF group id table");

    // Block payloads.
    h.blocks.clear();
    h.blocks.reserve(h.blockCount);
    if (!legacy) {
        for (uint32_t i = 0; i < h.blockCount; ++i) {
            const uint32_t sz = blockSizes[i];
            if (!c.Has(sz))
                return Fail(error, "truncated NIF block payload " + std::to_string(i));
            h.blocks.push_back(Block{blockTypes[typeIndices[i]], c.data + c.pos, sz});
            c.pos += sz;
        }
    } else {
        for (uint32_t i = 0; i < h.blockCount; ++i) {
            const std::string &type = blockTypes[typeIndices[i]];
            if (h.version < kNifVersion10200 && i > 0u && c.Has(4u) &&
                c.data[c.pos] == 0u && c.data[c.pos + 1u] == 0u &&
                c.data[c.pos + 2u] == 0u && c.data[c.pos + 3u] == 0u) {
                // Pre-10.2 Gamebryo/NetImmerse inserts a 4-byte zero block prefix before each block.
                c.pos += 4u;
            }
            const size_t start = c.pos;
            Cursor walk = c;
            if (!WalkLegacyBlock(walk, h, type, error, &h.particleEmitters)) {
                const std::string detail = error.empty() ? ("unsupported NIF block '" + type + "'") : error;
                return Fail(error, "NIF block " + std::to_string(i) + " (" + type + "): " + detail);
            }
            if (!walk.ok || walk.pos < start)
                return Fail(error, "truncated NIF block payload " + std::to_string(i));
            h.blocks.push_back(Block{type, c.data + start, walk.pos - start});
            c.pos = walk.pos;
        }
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
    if (legacy)
        ExtractLegacyParticles(h);
    return true;
}

struct Xform {
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    float t[3] = {0, 0, 0};
    float scale = 1.0f;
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

float HalfToFloat(uint16_t h)
{
    const uint32_t sign = uint32_t(h & 0x8000u) << 16;
    uint32_t exponent = (h >> 10) & 0x1fu;
    uint32_t mantissa = h & 0x3ffu;
    uint32_t bits = 0;
    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign;
        } else {
            exponent = 1;
            while ((mantissa & 0x400u) == 0) {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3ffu;
            bits = sign | ((exponent + (127u - 15u)) << 23) | (mantissa << 13);
        }
    } else if (exponent == 31) {
        bits = sign | 0x7f800000u | (mantissa << 13);
    } else {
        bits = sign | ((exponent + (127u - 15u)) << 23) | (mantissa << 13);
    }
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool IsNifNodeType(const std::string &type)
{
    return type == "NiNode" || type == "BSFadeNode" || type == "BSTreeNode" || type == "BSLeafAnimNode" ||
           type == "BSMultiBoundNode" || type == "NiSwitchNode" || type == "NiBillboardNode" ||
           type == "BSOrderedNode" || type == "BSValueNode" || type == "BSDamageStage" ||
           type == "BSBlastNode" || type == "BSDebrisNode" || type == "BSLODNode" || type == "NiLODNode" ||
           type == "BSWeakReferenceNode" || type == "NiBSAnimationNode";
}

bool IsNifSseShapeType(const std::string &type)
{
    return type == "BSTriShape" || type == "BSSubIndexTriShape" || type == "BSMeshLODTriShape" ||
           type == "BSDynamicTriShape";
}

bool IsNifShapeType(const std::string &type)
{
    return type == "NiTriShape" || type == "NiTriStrips" || type == "BSLODTriShape" ||
           type == "BSGeometry" || IsNifSseShapeType(type);
}

struct NodeHeader {
    std::string name;
    uint32_t flags = 0;
    float translation[3] = {0, 0, 0};
    float rotation[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float scale = 1.0f;
    std::vector<int32_t> properties; // NiAVObject property list (bsVersion <= 34)
    int32_t collisionObject = -1;
    bool alphaTest = false;
    bool alphaBlend = false;
    uint8_t alphaSrcBlend = 6;
    uint8_t alphaDstBlend = 7;
    bool twoSided = false;
    float alphaThreshold = 0.33f;
};

bool ReadObjectPrefix(Cursor &c, const Header &h, NodeHeader &out, std::string &error)
{
    if (!SkipObjectNetPrefix(c, h, error, &out.name))
        return false;
    if (h.bsVersion > 26u)
        out.flags = c.U32();
    else if (h.version >= 0x03000000u)
        out.flags = c.U16();
    else
        return Fail(error, "unsupported NiAVObject flags layout");
    for (float &v : out.translation)
        v = c.F32();
    for (float &v : out.rotation)
        v = c.F32();
    out.scale = c.F32();
    out.properties.clear();
    if (h.bsVersion <= 34u) {
        const uint32_t propertyCount = c.U32();
        if (!c.ok || propertyCount > 100000u)
            return Fail(error, "invalid NiAVObject property count");
        out.properties.reserve(propertyCount);
        for (uint32_t i = 0; i < propertyCount; ++i)
            out.properties.push_back(c.I32());
    }
    out.collisionObject = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NiAVObject base fields");
    for (float &v : out.translation)
        if (!Finite(v))
            v = 0.0f;
    // Preserve authored scale == 0 (valid collapsed node); only clamp non-finite values.
    if (!Finite(out.scale))
        out.scale = 1.0f;
    // Rotation matrix: reset the entire matrix to identity if any element is non-finite
    // or the determinant deviates from +/-1 (non-orthonormal/corrupt transform).
    bool resetRotation = false;
    for (int i = 0; i < 9; ++i) {
        if (!Finite(out.rotation[i])) {
            resetRotation = true;
            break;
        }
    }
    if (!resetRotation) {
        const float *r = out.rotation;
        const float det = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
                          r[2] * (r[3] * r[7] - r[4] * r[6]);
        if (!Finite(det) || std::fabs(std::fabs(det) - 1.0f) > 1.0e-2f)
            resetRotation = true;
    }
    if (resetRotation) {
        for (int i = 0; i < 9; ++i) out.rotation[i] = (i % 4 == 0) ? 1.0f : 0.0f;
    }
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

namespace {

float ReadLeF32At(const uint8_t *p, size_t off)
{
    const uint32_t raw = uint32_t(p[off]) | (uint32_t(p[off + 1]) << 8) | (uint32_t(p[off + 2]) << 16) |
                         (uint32_t(p[off + 3]) << 24);
    float v = 0.0f;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

int32_t ReadLeI32At(const uint8_t *p, size_t off)
{
    return static_cast<int32_t>(uint32_t(p[off]) | (uint32_t(p[off + 1]) << 8) | (uint32_t(p[off + 2]) << 16) |
                                (uint32_t(p[off + 3]) << 24));
}

// Post-pass over legacy block payloads: resolves node world transforms and reads authored
// NiPSys* emitter / modifier / controller parameters for NiParticleSystem descriptors.
void ExtractLegacyParticlesImpl(Header &h)
{
    h.particleEmitters.clear();
    const size_t n = h.blocks.size();
    if (n == 0)
        return;
    struct NodeRec {
        bool valid = false;
        bool isNode = false;
        bool isParticle = false;
        NodeHeader nh;
        std::vector<int32_t> children;
        std::vector<int32_t> modifiers;
        std::string shaderName;
    };
    std::vector<NodeRec> recs(n);
    auto isNodeType = [](const std::string &t) {
        return t == "NiNode" || t == "NiBillboardNode" || t == "NiLODNode" || t == "NiSwitchNode";
    };
    auto isParticleType = [](const std::string &t) { return t == "NiParticleSystem" || t == "NiMeshParticleSystem"; };
    for (size_t i = 0; i < n; ++i) {
        const Block &b = h.blocks[i];
        if (!isNodeType(b.type) && !isParticleType(b.type))
            continue;
        Cursor c(b.data, b.size);
        std::string err;
        NodeRec &r = recs[i];
        if (!ReadObjectPrefix(c, h, r.nh, err))
            continue;
        if (isNodeType(b.type)) {
            const uint32_t nc = c.U32();
            if (!c.ok || nc > 100000u || !c.Has(size_t(nc) * 4u))
                continue;
            r.children.reserve(nc);
            for (uint32_t k = 0; k < nc; ++k)
                r.children.push_back(c.I32());
            r.isNode = true;
            r.valid = true;
        } else {
            c.I32(); // data ref
            c.I32(); // skin instance
            const uint8_t hasShader = c.U8();
            if (!c.ok)
                continue;
            if (hasShader != 0u) {
                if (!ReadNifString(c, h, r.shaderName, err) || !c.Skip(4u))
                    continue;
            }
            c.U8(); // world space
            const uint32_t nm = c.U32();
            if (!c.ok || nm > 4096u || !c.Skip(size_t(nm) * 4u))
                continue;
            c.pos -= size_t(nm) * 4u;
            r.modifiers.reserve(nm);
            for (uint32_t k = 0; k < nm; ++k)
                r.modifiers.push_back(c.I32());
            r.isParticle = true;
            r.valid = true;
        }
    }

    std::vector<Xform> world(n);
    std::vector<uint8_t> hasWorld(n, 0u);
    std::vector<uint8_t> visited(n, 0u);
    std::function<void(uint32_t, const Xform &, int)> visit = [&](uint32_t idx, const Xform &parent, int depth) {
        if (idx >= n || depth > 64 || visited[idx] != 0u || !recs[idx].valid)
            return;
        visited[idx] = 1u;
        const Xform w = MulXform(parent, LocalXform(recs[idx].nh));
        world[idx] = w;
        hasWorld[idx] = 1u;
        if (!recs[idx].isNode)
            return;
        for (int32_t child : recs[idx].children) {
            if (child >= 0)
                visit(static_cast<uint32_t>(child), w, depth + 1);
        }
    };
    for (uint32_t root : h.rootIndices)
        visit(root, Xform{}, 0);

    struct FloatCurveInfo {
        bool hasKeys = false;
        uint32_t interpolation = 0;
        std::vector<NifParticleFloatKey> keys;
        bool hasConstant = false;
        float constant = 0.0f;
    };
    std::vector<FloatCurveInfo> floatCurves(n);
    auto parseFloatData = [&](size_t dataIndex, FloatCurveInfo &out) -> bool {
        if (dataIndex >= n || h.blocks[dataIndex].type != "NiFloatData")
            return false;
        Cursor c(h.blocks[dataIndex].data, h.blocks[dataIndex].size);
        const uint32_t nk = c.U32();
        if (!c.ok || nk == 0u || nk > 100000u)
            return false;
        const uint32_t interp = c.U32();
        if (!c.ok)
            return false;
        size_t stride = 0u;
        if (interp == 1u || interp == 5u)
            stride = 8u;
        else if (interp == 2u)
            stride = 16u;
        else if (interp == 3u)
            stride = 20u;
        else
            return false;
        if (!c.Has(size_t(nk) * stride))
            return false;
        out.interpolation = interp;
        out.keys.clear();
        out.keys.reserve(nk);
        for (uint32_t k = 0; k < nk; ++k) {
            NifParticleFloatKey key;
            key.time = c.F32();
            key.value = c.F32();
            if (interp == 2u) {
                key.outTan = c.F32(); // forward
                key.inTan = c.F32();  // backward
            } else if (interp == 3u) {
                if (!c.Skip(16u))
                    return false;
            }
            if (!c.ok || !std::isfinite(key.time) || !std::isfinite(key.value))
                return false;
            out.keys.push_back(key);
        }
        out.hasKeys = !out.keys.empty();
        std::sort(out.keys.begin(), out.keys.end(),
                  [](const NifParticleFloatKey &a, const NifParticleFloatKey &b) { return a.time < b.time; });
        return out.hasKeys;
    };
    for (size_t i = 0; i < n; ++i) {
        const Block &b = h.blocks[i];
        if (b.type == "NiFloatInterpolator" && b.size >= 8u) {
            const float value = ReadLeF32At(b.data, 0);
            const int32_t dataRef = ReadLeI32At(b.data, 4);
            if (dataRef >= 0 && static_cast<size_t>(dataRef) < n)
                parseFloatData(static_cast<size_t>(dataRef), floatCurves[i]);
            if (!floatCurves[i].hasKeys && std::isfinite(value) && value > -3.0e38f) {
                floatCurves[i].hasConstant = true;
                floatCurves[i].constant = value;
            }
        } else if (b.type == "NiBlendFloatInterpolator" && b.size >= 10u) {
            // 20.0.0.x layout (version >= 167837808): flags(u8), arraySize(u8), weight(f32), value(f32).
            const uint8_t flags = b.data[0];
            if ((flags & 1u) != 0u) {
                const float value = ReadLeF32At(b.data, 6);
                if (std::isfinite(value) && value > -3.0e38f) {
                    floatCurves[i].hasConstant = true;
                    floatCurves[i].constant = value;
                }
            } else if (b.size >= 14u && (flags & 1u) == 0u) {
                // Non-manager blend: single_interpolator ref follows the 2-byte header.
                const int32_t singleRef = ReadLeI32At(b.data, 2);
                if (singleRef >= 0 && static_cast<size_t>(singleRef) < n) {
                    floatCurves[i] = floatCurves[static_cast<size_t>(singleRef)];
                }
            }
        }
    }

    struct ControllerInfo {
        int32_t target = -1;
        float start = 0.0f;
        float stop = 0.0f;
        int32_t interpolator = -1;
        bool speed = false;
        std::string modifierName;
    };
    std::vector<ControllerInfo> controllers;
    for (size_t i = 0; i < n; ++i) {
        const Block &b = h.blocks[i];
        const bool emitterCtlr = b.type == "NiPSysEmitterCtlr";
        const bool speedCtlr = b.type == "NiPSysEmitterSpeedCtlr";
        if ((!emitterCtlr && !speedCtlr) || b.size < 30u)
            continue;
        Cursor c(b.data, b.size);
        c.U32(); // next controller
        c.U16(); // flags
        c.F32(); // frequency
        c.F32(); // phase
        const float start = c.F32();
        const float stop = c.F32();
        const int32_t target = c.I32();
        if (!c.ok || !std::isfinite(start) || !std::isfinite(stop))
            continue;
        if (h.version < kNifVersion10200)
            c.U8(); // pre-10.2 extra controller byte before interpolator
        const int32_t interpolator = c.I32();
        std::string err;
        std::string modName;
        if (!c.ok || !ReadNifString(c, h, modName, err))
            continue;
        ControllerInfo info;
        info.target = target;
        info.start = std::max(0.0f, start);
        info.stop = std::max(0.0f, stop);
        info.interpolator = interpolator;
        info.speed = speedCtlr;
        info.modifierName = modName;
        controllers.push_back(std::move(info));
    }

    auto applyCurve = [&](NifParticleEmitter &em, const FloatCurveInfo &curve, bool speed) {
        std::vector<NifParticleFloatKey> keys = curve.keys;
        uint32_t interp = curve.interpolation;
        if (keys.empty() && curve.hasConstant) {
            keys.push_back({0.0f, curve.constant, 0.0f, 0.0f});
            interp = 1u;
        }
        if (keys.empty())
            return;
        if (speed) {
            em.speedKeys = std::move(keys);
            em.speedInterp = interp;
            em.hasSpeedCurve = true;
        } else {
            em.birthRateKeys = std::move(keys);
            em.birthRateInterp = interp;
            em.hasBirthRateCurve = true;
        }
    };
    std::unordered_map<std::string, size_t> modifierToEmitter;
    auto lowerKey = [](std::string s) {
        for (char &ch : s)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };

    for (size_t i = 0; i < n; ++i) {
        if (!recs[i].isParticle)
            continue;
        NifParticleEmitter em;
        const NodeRec &r = recs[i];
        if (hasWorld[i]) {
            float ox, oy, oz;
            TransformPoint(world[i], 0.0f, 0.0f, 0.0f, ox, oy, oz);
            em.position = {ox * 0.01f, oz * 0.01f, -oy * 0.01f};
            const float sx = std::sqrt(world[i].m[0][0] * world[i].m[0][0] + world[i].m[1][0] * world[i].m[1][0] +
                                       world[i].m[2][0] * world[i].m[2][0]);
            em.scale = (std::isfinite(sx) && sx > 1.0e-4f) ? sx : 1.0f;
        }
        std::string profile = r.nh.name + " " + r.shaderName;
        for (char &ch : profile)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (profile.find("smoke") != std::string::npos || profile.find("steam") != std::string::npos ||
            profile.find("fog") != std::string::npos || profile.find("mist") != std::string::npos ||
            profile.find("dust") != std::string::npos)
            em.style = 1;
        else if (profile.find("spark") != std::string::npos || profile.find("ember") != std::string::npos ||
                 profile.find("glow") != std::string::npos || profile.find("magic") != std::string::npos)
            em.style = 2;
        for (const ControllerInfo &ctl : controllers) {
            if (!ctl.speed && ctl.target == static_cast<int32_t>(i)) {
                em.controllerStart = ctl.start;
                em.controllerStop = ctl.stop;
                if (ctl.interpolator >= 0 && static_cast<size_t>(ctl.interpolator) < n)
                    applyCurve(em, floatCurves[static_cast<size_t>(ctl.interpolator)], false);
                break;
            }
        }
        for (int32_t modRef : r.modifiers) {
            if (modRef < 0 || static_cast<size_t>(modRef) >= n)
                continue;
            const Block &mb = h.blocks[static_cast<size_t>(modRef)];
            const bool isBox = mb.type == "NiPSysBoxEmitter";
            const bool isSphere = mb.type == "NiPSysSphereEmitter";
            const bool isCylinder = mb.type == "NiPSysCylinderEmitter";
            if (!isBox && !isSphere && !isCylinder)
                continue;
            Cursor c(mb.data, mb.size);
            std::string err;
            std::string modName;
            if (!ReadNifString(c, h, modName, err) || !c.Skip(9u))
                continue; // order(4) + target(4) + active(1)
            const float speed = c.F32();
            const float speedVar = c.F32();
            const float decl = c.F32();
            const float declVar = c.F32();
            const float planar = c.F32();
            const float planarVar = c.F32();
            const float minLife = c.F32();
            const float maxLife = c.F32();
            const float initRadius = c.F32();
            const float radiusVar = c.F32();
            c.F32(); // radius evolve
            c.F32(); // radius evolve speed
            const size_t baseEmit = (h.version <= kNifVersion10200) ? 56u : 60u;
            if (!c.ok || !c.Skip(baseEmit - 48u))
                continue;
            if (isBox) {
                for (float &d : em.boxSize)
                    d = c.F32();
                em.shape = 1;
            } else if (isSphere) {
                em.sphereRadius = c.F32();
                em.shape = 2;
            } else {
                em.cylinderRadius = c.F32();
                em.cylinderHeight = c.F32();
                em.shape = 3;
            }
            if (!c.ok)
                continue;
            auto fin = [](float v, float def, float lo, float hi) { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; };
            em.speed = fin(speed, 0.0f, 0.0f, 100000.0f);
            em.speedVar = fin(std::fabs(speedVar), 0.0f, 0.0f, 100000.0f);
            em.declination = fin(decl, 0.0f, -8.0f, 8.0f);
            em.declinationVar = fin(std::fabs(declVar), 0.0f, 0.0f, 8.0f);
            em.planarAngle = fin(planar, 0.0f, -16.0f, 16.0f);
            em.planarAngleVar = fin(std::fabs(planarVar), 0.0f, 0.0f, 16.0f);
            em.minLife = fin(minLife, 1.0f, 0.01f, 60.0f);
            em.maxLife = fin(maxLife, em.minLife, 0.01f, 60.0f);
            em.initialRadius = fin(initRadius, 1.0f, 0.0f, 100000.0f);
            em.radiusVar = fin(std::fabs(radiusVar), 0.0f, 0.0f, 100000.0f);
            em.sphereRadius = fin(em.sphereRadius, 0.0f, 0.0f, 100000.0f);
            em.cylinderRadius = fin(em.cylinderRadius, 0.0f, 0.0f, 100000.0f);
            em.cylinderHeight = fin(em.cylinderHeight, 0.0f, 0.0f, 100000.0f);
            for (float &d : em.boxSize)
                d = fin(d, em.initialRadius, 0.0f, 100000.0f);
            em.hasAuthoredParams = true;
            modifierToEmitter[lowerKey(modName)] = h.particleEmitters.size();
            break; // first emitter modifier on the particle system wins
        }
        h.particleEmitters.push_back(std::move(em));
    }
    // Speed controllers reference their emitter modifier by name; attach the keyed curve.
    for (const ControllerInfo &ctl : controllers) {
        if (!ctl.speed || ctl.interpolator < 0 || static_cast<size_t>(ctl.interpolator) >= n)
            continue;
        const auto it = modifierToEmitter.find(lowerKey(ctl.modifierName));
        if (it == modifierToEmitter.end() || it->second >= h.particleEmitters.size())
            continue;
        applyCurve(h.particleEmitters[it->second], floatCurves[static_cast<size_t>(ctl.interpolator)], true);
    }
}

} // namespace

void ExtractLegacyParticles(Header &h)
{
    ExtractLegacyParticlesImpl(h);
}

struct ParsedShapeData {
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    std::vector<float> positions; // 3 * vertexCount
    std::vector<float> normals;   // 3 * vertexCount
    std::vector<float> colors;    // 4 * vertexCount
    std::vector<float> uvs;       // 2 * vertexCount
    std::vector<uint32_t> indices;
    bool preSkinned = false;   // positions/normals are already in model game space
    bool hasBindXform = false; // skinned bind-pose transform replaces the shape node transform
    Xform bindXform;
    std::vector<NifShapePart> parts; // dismember partition ranges, firstIndex relative to indices
    std::vector<std::string> skinBoneNames; // SSE skin bones (parallel to skinBones slot indices)
    std::vector<std::array<uint16_t, 4>> skinBones;
    std::vector<std::array<float, 4>> skinWeights;
    bool hasSkinInfo = false; // Fallout 4 (bsVersion 130) BSSkin::Instance
    NifSkinInfo skinInfo;
    uint32_t invalidVertices = 0; // non-finite positions clamped to the previous vertex
};

bool ParseGeometryChannels(Cursor &c, const Header &h, ParsedShapeData &out, uint32_t &numVerticesOut,
                           std::string &error)
{
    if (h.version >= kNifVersionGeometryGroupId)
        c.I32(); // group id
    const uint16_t numVertices = c.U16();
    if (h.version >= kNifVersionFlagsBytes) {
        c.U8(); // keep flags
        c.U8(); // compress flags
    }
    const uint8_t hasVertices = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiGeometryData header");
    if (numVertices > kMaxVertices)
        return Fail(error, "NiGeometryData vertex count out of range");
    if (hasVertices == 0 && numVertices == 0) {
        out.vertexCount = 0;
        numVerticesOut = 0;
        return true;
    }
    if (hasVertices != 1)
        return Fail(error, "NiGeometryData has no stored vertices (compressed/flags variant unsupported)");

    out.vertexCount = numVertices;
    numVerticesOut = numVertices;
    out.positions.resize(size_t(numVertices) * 3u);
    for (float &v : out.positions) {
        v = c.F32();
        if (!c.ok)
            return Fail(error, "truncated NiGeometryData vertices");
        if (!Finite(v))
            return Fail(error, "non-finite NiGeometryData vertex");
    }

    uint16_t dataFlags = 0;
    uint32_t uvSetCount = 0;
    if (h.version == kNifVersion20207 && h.bsVersion > 0u) {
        dataFlags = c.U16(); // BSGeometryDataFlags
        if (h.bsVersion > kNifBsVersionFallout3)
            c.U32(); // material crc (Skyrim/SSE; absent in FO3/FNV)
        uvSetCount = dataFlags & 1u;
    } else if (h.version >= kNifVersionConsistencyFlags) {
        dataFlags = c.U16(); // NiGeometryDataFlags
        uvSetCount = dataFlags & 0x3fu;
    }
    if (!c.ok)
        return Fail(error, "truncated NiGeometryData flags");
    if (uvSetCount > 8u)
        return Fail(error, "NiGeometryData UV set count out of range");
    const bool hasTangentsBit = (dataFlags & 0x1000u) != 0;

    const uint8_t hasNormals = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiGeometryData normals flag");
    out.normals.assign(size_t(numVertices) * 3u, 0.0f);
    if (hasNormals == 1) {
        for (float &v : out.normals) {
            v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NiGeometryData normals");
            if (!Finite(v))
                return Fail(error, "non-finite NiGeometryData normal");
        }
    } else if (hasNormals != 0) {
        return Fail(error, "packed NiGeometryData normals are unsupported");
    }
    if (hasNormals == 1 && hasTangentsBit) {
        // Tangents + bitangents: two Vector3 arrays of numVertices.
        if (!c.Skip(size_t(numVertices) * 24u))
            return Fail(error, "truncated NiGeometryData tangents");
    }

    // Bounding sphere: center + radius.
    if (!c.Skip(16))
        return Fail(error, "truncated NiGeometryData bounds");

    const uint8_t hasColors = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiGeometryData colors flag");
    out.colors.assign(size_t(numVertices) * 4u, 1.0f);
    if (hasColors == 1) {
        for (float &v : out.colors) {
            v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NiGeometryData colors");
            if (!Finite(v))
                v = 1.0f;
        }
    } else if (hasColors != 0) {
        return Fail(error, "packed NiGeometryData colors are unsupported");
    }

    out.uvs.assign(size_t(numVertices) * 2u, 0.0f);
    for (uint32_t set = 0; set < uvSetCount; ++set) {
        for (uint32_t i = 0; i < numVertices; ++i) {
            const float u = c.F32();
            const float v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NiGeometryData UVs");
            if (set == 0) {
                out.uvs[size_t(i) * 2u] = Finite(u) ? u : 0.0f;
                out.uvs[size_t(i) * 2u + 1u] = Finite(v) ? v : 0.0f;
            }
        }
    }

    if (h.version >= kNifVersionConsistencyFlags)
        c.U16(); // consistency flags
    if (h.version >= kNifVersionAdditionalData)
        c.I32(); // additional data ref
    if (!c.ok)
        return Fail(error, "truncated NiGeometryData tail");
    return true;
}

bool ParseTriShapeDataFromCursor(Cursor &c, const Header &h, ParsedShapeData &out, std::string &error)
{
    uint32_t numVertices = 0;
    if (!ParseGeometryChannels(c, h, out, numVertices, error))
        return false;
    const uint16_t numTriangles = c.U16();
    const uint32_t numTrianglePoints = c.U32();
    uint8_t hasTriangles = 1;
    if (h.version >= kNifVersionTriShapeHasTriangles)
        hasTriangles = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiTriShapeData triangle header");
    if (numTriangles > kMaxTriangles)
        return Fail(error, "NiTriShapeData triangle count out of range");
    if (numTrianglePoints != uint32_t(numTriangles) * 3u)
        return Fail(error, "NiTriShapeData triangle point count mismatch");
    if (hasTriangles > 1)
        return Fail(error, "invalid NiTriShapeData has_triangles flag");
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
    if (h.version >= kNifVersionTriShapeMatchGroups) {
        const uint16_t matchGroups = c.U16();
        if (!c.ok)
            return Fail(error, "truncated NiTriShapeData match groups");
        for (uint16_t g = 0; g < matchGroups; ++g) {
            const uint16_t count = c.U16();
            if (!c.ok || !c.Skip(size_t(count) * 2u))
                return Fail(error, "truncated NiTriShapeData match group");
        }
    }
    return true;
}

bool ParseTriStripsDataFromCursor(Cursor &c, const Header &h, ParsedShapeData &out, std::string &error)
{
    uint32_t numVertices = 0;
    if (!ParseGeometryChannels(c, h, out, numVertices, error))
        return false;
    c.U16(); // declared triangle count (recomputed from the strips)
    const uint16_t numStrips = c.U16();
    if (!c.ok)
        return Fail(error, "truncated NiTriStripsData header");
    if (numStrips > 100000u)
        return Fail(error, "NiTriStripsData strip count out of range");
    std::vector<uint16_t> lengths(numStrips);
    for (uint16_t &len : lengths) {
        len = c.U16();
        if (!c.ok)
            return Fail(error, "truncated NiTriStripsData strip lengths");
    }
    uint8_t hasPoints = 1;
    if (h.version >= kNifVersionTriStripsPoints)
        hasPoints = c.U8();
    if (!c.ok || hasPoints > 1)
        return Fail(error, "invalid NiTriStripsData points flag");
    out.indices.clear();
    uint32_t triangles = 0;
    if (hasPoints == 1) {
        for (uint16_t len : lengths) {
            if (len < 3) {
                if (!c.Skip(size_t(len) * 2u))
                    return Fail(error, "truncated NiTriStripsData points");
                continue;
            }
            std::vector<uint16_t> strip(len);
            for (uint16_t &idx : strip) {
                idx = c.U16();
                if (!c.ok)
                    return Fail(error, "truncated NiTriStripsData points");
                if (idx >= numVertices)
                    return Fail(error, "NiTriStripsData index out of range");
            }
            for (size_t i = 0; i + 2 < strip.size(); ++i) {
                const uint16_t a = strip[i];
                const uint16_t b = strip[i + 1];
                const uint16_t d = strip[i + 2];
                if (a == b || b == d || a == d)
                    continue;
                const bool odd = (i & 1u) != 0u;
                out.indices.push_back(a);
                out.indices.push_back(odd ? d : b);
                out.indices.push_back(odd ? b : d);
                ++triangles;
            }
        }
    }
    out.triangleCount = triangles;
    return true;
}

bool ParseTriShapeData(const Block &block, const Header &h, ParsedShapeData &out, std::string &error)
{
    Cursor c(block.data, block.size);
    return ParseTriShapeDataFromCursor(c, h, out, error);
}

bool ParseTriStripsData(const Block &block, const Header &h, ParsedShapeData &out, std::string &error)
{
    Cursor c(block.data, block.size);
    return ParseTriStripsDataFromCursor(c, h, out, error);
}

struct ShaderMeta {
    uint32_t shaderType = 0;
    uint32_t shaderFlags1 = 0;
    uint32_t shaderFlags2 = 0;
    float envMapScale = 1.0f;
    bool valid = false;
};

bool ParseShaderTexturePath(const Header &h, int32_t shaderRef, std::string &outTexture, std::string *outMaterial,
                            std::string &error, ShaderMeta *outMeta = nullptr, std::string *outNormal = nullptr,
                            std::string *outEnvCube = nullptr, std::string *outEnvMask = nullptr)
{
    outTexture.clear();
    if (outMaterial != nullptr)
        outMaterial->clear();
    if (outMeta != nullptr)
        *outMeta = ShaderMeta{};
    if (outNormal != nullptr)
        outNormal->clear();
    if (outEnvCube != nullptr)
        outEnvCube->clear();
    if (outEnvMask != nullptr)
        outEnvMask->clear();
    if (shaderRef < 0)
        return true;
    if (static_cast<size_t>(shaderRef) >= h.blocks.size()) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "shader property reference out of range");
    }
    const Block &shader = h.blocks[static_cast<size_t>(shaderRef)];
    if (h.bsVersion >= kNifBsVersionStarfield) {
        if (shader.type != "BSLightingShaderProperty")
            return true;
        Cursor sc(shader.data, shader.size);
        std::string matName;
        if (!ReadIndexedString(sc, h, matName, error)) {
            error.clear();
            return true;
        }
        if (outMaterial != nullptr && !matName.empty())
            *outMaterial = matName;
        return true;
    }
    if (h.bsVersion >= kNifBsVersionFallout4) {
        if (shader.type != "BSLightingShaderProperty")
            return true;
        Cursor fc(shader.data, shader.size);
        // Fallout 4 BSLightingShaderProperty places uint32 shaderType BEFORE NiObjectNET.
        fc.U32(); // shaderType
        std::string shaderName;
        if (!ReadIndexedString(fc, h, shaderName, error)) {
            error.clear();
            return true;
        }
        // Skip extra data list + controller ref from NiObjectNET.
        const uint32_t numExtra = fc.U32();
        if (!fc.ok || numExtra > 4096u || !fc.Skip(size_t(numExtra) * 4u))
            return true;
        fc.I32(); // controller
        if (!fc.ok)
            return true;
        if (outMaterial != nullptr && !shaderName.empty()) {
            std::string lower = shaderName;
            for (char &ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (lower.find(".bgsm") != std::string::npos || lower.find(".bgem") != std::string::npos ||
                lower.find(".mat") != std::string::npos) {
                *outMaterial = shaderName;
            }
        }
        fc.U32(); // shader flags 1
        fc.U32(); // shader flags 2
        if (!fc.ok)
            return true;
        fc.Skip(16); // UV offset/scale
        const int32_t textureSetRef = fc.I32();
        fc.Skip(16); // emissive color + multiple
        std::string rootMaterial;
        if (ReadIndexedString(fc, h, rootMaterial, error)) {
            if (outMaterial != nullptr && outMaterial->empty() && !rootMaterial.empty())
                *outMaterial = rootMaterial;
        } else {
            error.clear();
        }
        if (!fc.ok || textureSetRef < 0 || static_cast<size_t>(textureSetRef) >= h.blocks.size())
            return true;
        const Block &texSet = h.blocks[static_cast<size_t>(textureSetRef)];
        if (texSet.type != "BSShaderTextureSet")
            return true;
        Cursor tc(texSet.data, texSet.size);
        const uint32_t numTextures = tc.U32();
        if (!tc.ok || numTextures > 64u)
            return true;
        for (uint32_t i = 0; i < numTextures; ++i) {
            std::string slot;
            if (!ReadSizedString(tc, slot, 1024u, error)) {
                error.clear();
                return true;
            }
            const size_t nul = slot.find('\0');
            if (nul != std::string::npos)
                slot.resize(nul);
            if (i == 0)
                outTexture = slot;
        }
        return true;
    }
    if (shader.type == "BSEffectShaderProperty") {
        // BSEffectShaderProperty has no texture-set block; its diffuse path is an inline string.
        Cursor c(shader.data, shader.size);
        c.U32(); // name string index
        const uint32_t extraCount = c.U32();
        if (!c.ok || extraCount > 100000u) {
            if (h.bsVersion >= kNifBsVersionSkyrimSe)
                return true;
            return Fail(error, "invalid BSEffectShaderProperty extra data count");
        }
        if (!c.Skip(size_t(extraCount) * 4u)) {
            if (h.bsVersion >= kNifBsVersionSkyrimSe)
                return true;
            return Fail(error, "truncated BSEffectShaderProperty extra data");
        }
        c.I32(); // controller
        const uint32_t sf1 = c.U32(); // shader flags 1
        const uint32_t sf2 = c.U32(); // shader flags 2
        if (outMeta != nullptr && c.ok) {
            outMeta->shaderFlags1 = sf1;
            outMeta->shaderFlags2 = sf2;
            outMeta->valid = true;
        }
        c.F32(); c.F32(); // uv offset
        c.F32(); c.F32(); // uv scale
        const uint32_t sourceLength = c.U32();
        if (!c.ok || sourceLength > 1024u || !c.Has(sourceLength)) {
            if (h.bsVersion >= kNifBsVersionSkyrimSe)
                return true;
            return Fail(error, "truncated BSEffectShaderProperty source texture");
        }
        std::string source(reinterpret_cast<const char *>(c.data + c.pos), sourceLength);
        const size_t nul = source.find('\0');
        if (nul != std::string::npos)
            source.resize(nul);
        outTexture = source;
        return true;
    }
    if (shader.type != "BSLightingShaderProperty") {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "shape references " + shader.type + " instead of BSLightingShaderProperty");
    }
    Cursor c(shader.data, shader.size);
    const uint32_t shaderType = c.U32(); // shader type
    std::string name;
    if (!ReadIndexedString(c, h, name, error)) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe) {
            error.clear();
            return true;
        }
        return false;
    }
    const uint32_t extraCount = c.U32();
    if (!c.ok || extraCount > 100000u) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "invalid BSLightingShaderProperty extra data count");
    }
    if (!c.Skip(size_t(extraCount) * 4u)) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "truncated BSLightingShaderProperty extra data");
    }
    c.I32(); // controller
    const uint32_t sf1 = c.U32(); // shader flags 1
    const uint32_t sf2 = c.U32(); // shader flags 2
    if (outMeta != nullptr && c.ok) {
        outMeta->shaderType = shaderType;
        outMeta->shaderFlags1 = sf1;
        outMeta->shaderFlags2 = sf2;
        outMeta->valid = true;
    }
    c.F32(); c.F32(); // uv offset
    c.F32(); c.F32(); // uv scale
    const int32_t textureSetRef = c.I32();
    if (!c.ok) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "truncated BSLightingShaderProperty");
    }
    if ((shaderType == 1u || shaderType == 16u) && outMeta != nullptr && c.Has(60u)) {
        // EnvMap (shType=1) and EyeEnvMap (shType=16): 56 bytes after textureSetRef, then float envMapScale.
        c.Skip(56u);
        const float es = c.F32();
        if (c.ok && std::isfinite(es))
            outMeta->envMapScale = std::max(0.0f, std::min(10.0f, es));
    }
    if (textureSetRef < 0)
        return true;
    if (static_cast<size_t>(textureSetRef) >= h.blocks.size()) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "texture set reference out of range");
    }
    const Block &texSet = h.blocks[static_cast<size_t>(textureSetRef)];
    if (texSet.type != "BSShaderTextureSet") {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "shader references " + texSet.type + " instead of BSShaderTextureSet");
    }
    Cursor tc(texSet.data, texSet.size);
    const uint32_t numTextures = tc.U32();
    if (!tc.ok || numTextures > 64u) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe)
            return true;
        return Fail(error, "invalid BSShaderTextureSet texture count");
    }
    std::string first;
    std::string second;
    std::string fifth;
    std::string sixth;
    for (uint32_t i = 0; i < numTextures; ++i) {
        std::string slot;
        if (!ReadSizedString(tc, slot, 1024u, error)) {
            if (h.bsVersion >= kNifBsVersionSkyrimSe) {
                error.clear();
                outTexture = first;
                if (outNormal != nullptr) *outNormal = second;
                if (outEnvCube != nullptr) *outEnvCube = fifth;
                if (outEnvMask != nullptr) *outEnvMask = sixth;
                return true;
            }
            return false;
        }
        const size_t nul = slot.find('\0');
        if (nul != std::string::npos)
            slot.resize(nul);
        if (i == 0)
            first = slot;
        else if (i == 1)
            second = slot;
        else if (i == 4)
            fifth = slot;
        else if (i == 5)
            sixth = slot;
    }
    outTexture = first;
    if (outNormal != nullptr) *outNormal = second;
    if (outEnvCube != nullptr) *outEnvCube = fifth;
    if (outEnvMask != nullptr) *outEnvMask = sixth;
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

Quat MultiplyQuat(Quat a, Quat b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 RotateByQuat(Quat q, Vec3 v)
{
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 uv{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
    return {v.x + 2.0f * (q.w * uv.x + uuv.x), v.y + 2.0f * (q.w * uv.y + uuv.y),
            v.z + 2.0f * (q.w * uv.z + uuv.z)};
}

Quat GameQuatFromMatrix(const float m[9])
{
    const float r00 = m[0], r01 = m[1], r02 = m[2];
    const float r10 = m[3], r11 = m[4], r12 = m[5];
    const float r20 = m[6], r21 = m[7], r22 = m[8];
    const float trace = r00 + r11 + r22;
    Quat q;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (r21 - r12) / s;
        q.y = (r02 - r20) / s;
        q.z = (r10 - r01) / s;
    } else if (r00 > r11 && r00 > r22) {
        const float s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
        q.w = (r21 - r12) / s;
        q.x = 0.25f * s;
        q.y = (r01 + r10) / s;
        q.z = (r02 + r20) / s;
    } else if (r11 > r22) {
        const float s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
        q.w = (r02 - r20) / s;
        q.x = (r01 + r10) / s;
        q.y = 0.25f * s;
        q.z = (r12 + r21) / s;
    } else {
        const float s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
        q.w = (r10 - r01) / s;
        q.x = (r02 + r20) / s;
        q.y = (r12 + r21) / s;
        q.z = 0.25f * s;
    }
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f || !std::isfinite(len))
        return {};
    return {q.x / len, q.y / len, q.z / len, q.w / len};
}

void ConvertBhkToEngine(BhkBodyDesc &body, uint32_t bsVersion = kNifBsVersionFallout3)
{
    // Oblivion (bsVersion <= 11) uses 1 Havok unit = 7 game units = 0.07 m; FO3/SSE/FO4 use
    // kNifHavokToMeters (~0.70 m); Starfield (bsVersion >= 173) uses metres directly (1.0 m).
    const float k = (bsVersion >= 173u)
                        ? 1.0f
                        : ((bsVersion > 0u && bsVersion <= kNifBsVersionOblivion) ? 0.07f : kNifHavokToMeters);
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
        body.shape.radius1 *= k;
        body.shape.radius2 *= k;
        break;
    case BhkShapeKind::ConvexHull:
    case BhkShapeKind::Mesh:
        for (Vec3 &pt : body.shape.points)
            pt = point(pt);
        break;
    }
}

void ConvertConstraintToEngine(BhkConstraintDesc &c, uint32_t bsVersion)
{
    const float k = (bsVersion >= 173u)
                        ? 1.0f
                        : ((bsVersion > 0u && bsVersion <= kNifBsVersionOblivion) ? 0.07f : kNifHavokToMeters);
    auto point = [k](Vec3 v) { return Vec3{v.x * k, v.z * k, -v.y * k}; };
    auto axis = [](Vec3 v) { return Vec3{v.x, v.z, -v.y}; };
    c.pivotA = point(c.pivotA);
    c.pivotB = point(c.pivotB);
    c.axisA = axis(c.axisA);
    c.axisB = axis(c.axisB);
    c.planeAxisA = axis(c.planeAxisA);
    c.planeAxisB = axis(c.planeAxisB);
    c.minDistance *= k;
    c.maxDistance *= k;
}

// bhkCollisionObject hangs off a NiAVObject and inherits that node's world transform.
void ApplyCollisionOwnerXform(const Xform &node, BhkBodyDesc &body)
{
    const float sx = std::sqrt(node.m[0][0] * node.m[0][0] + node.m[1][0] * node.m[1][0] +
                               node.m[2][0] * node.m[2][0]);
    if (!std::isfinite(sx) || sx <= 1.0e-8f)
        return;
    float rot[9];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            rot[r * 3 + c] = node.m[r][c] / sx;
    const Quat nodeRotation = EngineQuatFromGame(GameQuatFromMatrix(rot));
    const Vec3 nodePosition = GameToEnginePoint(node.t[0], node.t[1], node.t[2]);
    const Vec3 local = RotateByQuat(nodeRotation, {body.position.x * sx, body.position.y * sx, body.position.z * sx});
    body.position = {nodePosition.x + local.x, nodePosition.y + local.y, nodePosition.z + local.z};
    body.rotation = MultiplyQuat(nodeRotation, body.rotation);
    if (sx == 1.0f)
        return;
    BhkShapeDesc &s = body.shape;
    s.radius *= sx;
    s.radius1 *= sx;
    s.radius2 *= sx;
    s.halfExtents = {s.halfExtents.x * sx, s.halfExtents.y * sx, s.halfExtents.z * sx};
    s.pointA = {s.pointA.x * sx, s.pointA.y * sx, s.pointA.z * sx};
    s.pointB = {s.pointB.x * sx, s.pointB.y * sx, s.pointB.z * sx};
    for (Vec3 &p : s.points)
        p = {p.x * sx, p.y * sx, p.z * sx};
}

struct BuildContext {
    const Header &h;
    NifModel &model;
    std::vector<uint8_t> state;
    int32_t collisionRef = -1;
    Xform collisionXform;
    std::unordered_map<int32_t, Xform> collisionOwners;
    Xform identity;
};

void RecordCollisionOwner(BuildContext &ctx, int32_t collisionObject, const Xform &xform)
{
    if (collisionObject < 0)
        return;
    if (ctx.collisionRef < 0) {
        ctx.collisionRef = collisionObject;
        ctx.collisionXform = xform;
    }
    ctx.collisionOwners.emplace(collisionObject, xform);
}

bool AppendParsedShape(BuildContext &ctx, const NodeHeader &shape, const ParsedShapeData &data,
                       const std::string &diffuse, const std::string *materialPath, const Xform &parent,
                       std::string &error, const std::string *normal = nullptr,
                       const std::string *envCube = nullptr, const std::string *envMask = nullptr,
                       float envMapScale = 0.0f, bool modelSpaceNormals = false)
{
    const Xform world =
        data.preSkinned ? Xform{} : (data.hasBindXform ? data.bindXform : MulXform(parent, LocalXform(shape)));
    float normalM[3][3];
    if (!NormalMatrix(world, normalM)) {
        for (int r = 0; r < 3; ++r)
            for (int col = 0; col < 3; ++col)
                normalM[r][col] = world.m[r][col];
    }

    // Fill missing normals from triangle geometry.
    std::vector<float> normals = data.normals;
    if (normals.empty() || std::all_of(normals.begin(), normals.end(), [](float v) { return v == 0.0f; })) {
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
            return Fail(error, "shape '" + shape.name + "' produced a non-finite world vertex");
        ctx.model.vertices.push_back(v);
    }

    NifShape outShape;
    outShape.name = shape.name;
    outShape.isLod = (shape.flags & 0x08000000u) != 0;
    outShape.diffuseTexture = diffuse;
    if (normal != nullptr && !normal->empty())
        outShape.normalTexture = *normal;
    if (envCube != nullptr && !envCube->empty())
        outShape.envCubeTexture = *envCube;
    if (envMask != nullptr && !envMask->empty())
        outShape.envMaskTexture = *envMask;
    outShape.envMapScale = envMapScale;
    outShape.modelSpaceNormals = modelSpaceNormals;
    if (materialPath != nullptr)
        outShape.materialPath = *materialPath;
    outShape.alphaTest = shape.alphaTest;
    outShape.alphaBlend = shape.alphaBlend;
    outShape.alphaSrcBlend = shape.alphaSrcBlend;
    outShape.alphaDstBlend = shape.alphaDstBlend;
    outShape.twoSided = shape.twoSided;
    outShape.alphaThreshold = shape.alphaThreshold;
    outShape.firstVertex = baseVertex;
    outShape.vertexCount = data.vertexCount;
    outShape.firstIndex = static_cast<uint32_t>(ctx.model.indices.size());
    for (const NifShapePart &part : data.parts) {
        NifShapePart shifted;
        shifted.bodyPart = part.bodyPart;
        shifted.firstIndex = outShape.firstIndex + part.firstIndex;
        shifted.indexCount = part.indexCount;
        outShape.dismemberParts.push_back(shifted);
    }
    for (uint32_t idx : data.indices)
        ctx.model.indices.push_back(baseVertex + idx);
    outShape.indexCount = static_cast<uint32_t>(data.indices.size());
    if (!data.skinBoneNames.empty() && data.skinBones.size() == data.vertexCount &&
        data.skinWeights.size() == data.vertexCount) {
        NifShapeSkin skin;
        skin.boneNames = data.skinBoneNames;
        skin.boneIndices.resize(data.skinBones.size());
        for (size_t i = 0; i < data.skinBones.size(); ++i) {
            for (size_t k = 0; k < 4; ++k)
                skin.boneIndices[i][k] = data.skinBones[i][k];
        }
        skin.boneWeights = data.skinWeights;
        outShape.skinIndex = static_cast<int32_t>(ctx.model.shapeSkins.size());
        ctx.model.shapeSkins.push_back(std::move(skin));
    }
    if (data.hasSkinInfo) {
        outShape.skinInfoIndex = static_cast<int32_t>(ctx.model.skinInfos.size());
        ctx.model.skinInfos.push_back(data.skinInfo);
    }
    // Count non-finite vertices clamped to the previous valid position (surfaced on NifModel).
    ctx.model.sanitizedVertexCount += data.invalidVertices;
    ctx.model.shapes.push_back(std::move(outShape));
    ctx.model.shapeCount += 1;
    ctx.model.vertexCount += data.vertexCount;
    ctx.model.triangleCount += data.triangleCount;
    return true;
}

bool ParseSseVertexData(const uint8_t *buffer, size_t bufferSize, uint64_t desc, uint32_t stride,
                        uint32_t numVertices, ParsedShapeData &data, const char *what, std::string &error,
                        uint32_t bsVersion, const std::vector<float> *dynamicPositions = nullptr)
{
    const bool fo4 = bsVersion >= kNifBsVersionFallout4;
    if (stride < (fo4 ? 8u : 16u))
        return Fail(error, std::string(what) + " vertex stride is too small");
    const uint32_t attrs = uint32_t((desc >> 44) & 0xFFFu);
    const bool hasVertex = (attrs & 0x1u) != 0;
    if (dynamicPositions == nullptr && !hasVertex)
        return Fail(error, std::string(what) + " has no position attribute");
    if (dynamicPositions != nullptr && dynamicPositions->size() < size_t(numVertices) * 4u)
        return Fail(error, std::string(what) + " dynamic position count mismatch");
    const uint64_t vertexBytes = uint64_t(numVertices) * stride;
    if (vertexBytes > bufferSize)
        return Fail(error, "truncated " + std::string(what) + " vertex data");
    const uint32_t uvOff = uint32_t((desc >> 8) & 0xFu) * 4u;
    const uint32_t normOff = uint32_t((desc >> 16) & 0xFu) * 4u;
    const uint32_t colorOff = uint32_t((desc >> 24) & 0xFu) * 4u;
    const bool hasUv = (attrs & 0x2u) != 0 && ((dynamicPositions != nullptr) ? (uvOff + 4u <= stride)
                                                                             : (uvOff > 0 && uvOff + 4u <= stride));
    const bool hasNormal = (attrs & 0x8u) != 0 && normOff > 0 && normOff + 4u <= stride;
    const bool hasColor = (attrs & 0x20u) != 0 && colorOff > 0 && colorOff + 4u <= stride;

    data.vertexCount = numVertices;
    data.positions.resize(size_t(numVertices) * 3u);
    data.normals.assign(size_t(numVertices) * 3u, 0.0f);
    data.uvs.assign(size_t(numVertices) * 2u, 0.0f);
    data.colors.assign(size_t(numVertices) * 4u, 1.0f);
    for (uint32_t i = 0; i < numVertices; ++i) {
        const uint8_t *v = buffer + size_t(i) * stride;
        // bsVersion 100 stores full-precision float positions; UVs are half floats.
        // Fallout 4 (bsVersion 130) uses half-float positions unless Full_Precision is set.
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (dynamicPositions != nullptr) {
            px = (*dynamicPositions)[size_t(i) * 4u];
            py = (*dynamicPositions)[size_t(i) * 4u + 1u];
            pz = (*dynamicPositions)[size_t(i) * 4u + 2u];
        } else if (fo4 && (attrs & 0x400u) == 0) {
            uint16_t hx = 0, hy = 0, hz = 0;
            std::memcpy(&hx, v, 2);
            std::memcpy(&hy, v + 2, 2);
            std::memcpy(&hz, v + 4, 2);
            px = HalfToFloat(hx);
            py = HalfToFloat(hy);
            pz = HalfToFloat(hz);
        } else {
            if (fo4 && stride < 12u)
                return Fail(error, std::string(what) + " full-precision vertex stride is too small");
            std::memcpy(&px, v, 4);
            std::memcpy(&py, v + 4, 4);
            std::memcpy(&pz, v + 8, 4);
        }
        if (!Finite(px) || !Finite(py) || !Finite(pz)) {
            // Count/log instead of silently snapping to (0,0,0) origin spikes; reuse the
            // previous valid vertex position so no degenerate spike is introduced.
            ++data.invalidVertices;
            if (i > 0u) {
                px = data.positions[size_t(i - 1u) * 3u];
                py = data.positions[size_t(i - 1u) * 3u + 1u];
                pz = data.positions[size_t(i - 1u) * 3u + 2u];
            } else {
                px = 0.0f;
                py = 0.0f;
                pz = 0.0f;
            }
        }
        data.positions[size_t(i) * 3u] = px;
        data.positions[size_t(i) * 3u + 1u] = py;
        data.positions[size_t(i) * 3u + 2u] = pz;
        if (hasUv) {
            uint16_t hu = 0, hv = 0;
            std::memcpy(&hu, v + uvOff, 2);
            std::memcpy(&hv, v + uvOff + 2, 2);
            const float u = HalfToFloat(hu);
            const float vv = HalfToFloat(hv);
            // Retail SSE/FO4 assets contain occasional 0x7fff/0xffff NaN half-float UVs.
            data.uvs[size_t(i) * 2u] = Finite(u) ? u : 0.0f;
            data.uvs[size_t(i) * 2u + 1u] = Finite(vv) ? vv : 0.0f;
        }
        if (hasNormal) {
            // BSTriShape packed byte normals are unsigned biased [0..255] -> [-1..+1].
            const float nx = std::max(-1.0f, std::min(1.0f, float(v[normOff]) / 255.0f * 2.0f - 1.0f));
            const float ny = std::max(-1.0f, std::min(1.0f, float(v[normOff + 1]) / 255.0f * 2.0f - 1.0f));
            const float nz = std::max(-1.0f, std::min(1.0f, float(v[normOff + 2]) / 255.0f * 2.0f - 1.0f));
            data.normals[size_t(i) * 3u] = nx;
            data.normals[size_t(i) * 3u + 1u] = ny;
            data.normals[size_t(i) * 3u + 2u] = nz;
        }
        if (hasColor) {
            data.colors[size_t(i) * 4u] = float(v[colorOff]) / 255.0f;
            data.colors[size_t(i) * 4u + 1u] = float(v[colorOff + 1]) / 255.0f;
            data.colors[size_t(i) * 4u + 2u] = float(v[colorOff + 2]) / 255.0f;
            data.colors[size_t(i) * 4u + 3u] = float(v[colorOff + 3]) / 255.0f;
        }
    }
    return true;
}

bool ReadNiTransform(Cursor &c, Xform &out)
{
    Xform x;
    for (int r = 0; r < 3; ++r) {
        for (int col = 0; col < 3; ++col)
            x.m[r][col] = c.F32();
    }
    x.t[0] = c.F32();
    x.t[1] = c.F32();
    x.t[2] = c.F32();
    const float scale = c.F32();
    if (!c.ok || !std::isfinite(scale) || scale <= 0.0f)
        return false;
    for (int r = 0; r < 3; ++r) {
        if (!std::isfinite(x.t[r]))
            return false;
        for (int col = 0; col < 3; ++col) {
            x.m[r][col] *= scale;
            if (!std::isfinite(x.m[r][col]))
                return false;
        }
    }
    out = x;
    return true;
}

bool SearchSseNodeWorld(const Header &h, uint32_t blockIndex, const Xform &parent, uint32_t target, int depth,
                        std::vector<uint8_t> &visited, Xform &outWorld)
{
    if (depth > 64 || blockIndex >= h.blocks.size() || visited[blockIndex] != 0)
        return false;
    const Block &block = h.blocks[blockIndex];
    if (!IsNifNodeType(block.type))
        return false;
    visited[blockIndex] = 1;
    Cursor c(block.data, block.size);
    NodeHeader node;
    std::string ignored;
    if (!ReadObjectPrefix(c, h, node, ignored))
        return false;
    const Xform world = MulXform(parent, LocalXform(node));
    if (blockIndex == target) {
        outWorld = world;
        return true;
    }
    const uint32_t numChildren = c.U32();
    if (!c.ok || numChildren > 100000u || !c.Has(size_t(numChildren) * 4u))
        return false;
    for (uint32_t i = 0; i < numChildren; ++i) {
        const int32_t child = c.I32();
        if (child < 0)
            continue;
        if (SearchSseNodeWorld(h, static_cast<uint32_t>(child), world, target, depth + 1, visited, outWorld))
            return true;
    }
    return false;
}

struct SseSkinBoneXform {
    Xform xform;
    float normalM[3][3] = {};
    bool valid = false;
};

// Resolves each skin bone's bind-pose matrix (shapeWorld * skinRoot * boneWorld * boneData).
bool CollectSseSkinBoneXforms(const BuildContext &ctx, const Block &skin, const Xform &shapeWorld,
                              std::vector<SseSkinBoneXform> &outBones,
                              std::vector<std::string> *outNames = nullptr)
{
    outBones.clear();
    if (outNames != nullptr)
        outNames->clear();
    Cursor sc(skin.data, skin.size);
    const int32_t skinDataRef = sc.I32();
    sc.I32(); // partition
    sc.I32(); // skeleton root
    const uint32_t numBones = sc.U32();
    if (!sc.ok || numBones == 0 || numBones > 100000u || !sc.Has(size_t(numBones) * 4u))
        return false;
    std::vector<int32_t> boneNodes(numBones);
    for (int32_t &node : boneNodes)
        node = sc.I32();
    if (!sc.ok || skinDataRef < 0 || static_cast<size_t>(skinDataRef) >= ctx.h.blocks.size())
        return false;
    const Block &skinData = ctx.h.blocks[static_cast<size_t>(skinDataRef)];
    if (skinData.type != "NiSkinData")
        return false;
    Cursor dc(skinData.data, skinData.size);
    Xform skinRoot;
    if (!ReadNiTransform(dc, skinRoot))
        return false;
    const uint32_t dataBones = dc.U32();
    const uint8_t hasWeights = dc.U8();
    if (!dc.ok || dataBones == 0)
        return false;
    outBones.resize(numBones);
    if (outNames != nullptr) {
        outNames->assign(numBones, std::string());
        for (uint32_t b = 0; b < numBones; ++b) {
            const int32_t nodeIdx = boneNodes[b];
            if (nodeIdx < 0 || static_cast<size_t>(nodeIdx) >= ctx.h.blocks.size())
                continue;
            const Block &nodeBlock = ctx.h.blocks[static_cast<size_t>(nodeIdx)];
            if (!IsNifNodeType(nodeBlock.type))
                continue;
            Cursor nc(nodeBlock.data, nodeBlock.size);
            NodeHeader nh;
            std::string ignored;
            if (ReadObjectPrefix(nc, ctx.h, nh, ignored))
                (*outNames)[b] = nh.name;
        }
    }
    bool anyValid = false;
    for (uint32_t b = 0; b < numBones && b < dataBones; ++b) {
        Xform boneData;
        if (!ReadNiTransform(dc, boneData) || !dc.Skip(16))
            break;
        const uint16_t weightCount = dc.U16();
        if (!dc.ok)
            break;
        if (hasWeights != 0 && !dc.Skip(size_t(weightCount) * (hasWeights == 15 ? 4u : 6u)))
            break;
        if (boneNodes[b] < 0 || static_cast<size_t>(boneNodes[b]) >= ctx.h.blocks.size())
            continue;
        Xform boneWorld;
        bool found = false;
        std::vector<uint8_t> visited(ctx.h.blocks.size(), 0);
        for (uint32_t root : ctx.h.rootIndices) {
            if (SearchSseNodeWorld(ctx.h, root, Xform{}, static_cast<uint32_t>(boneNodes[b]), 0, visited,
                                   boneWorld)) {
                found = true;
                break;
            }
        }
        if (!found)
            continue;
        SseSkinBoneXform &bone = outBones[b];
        bone.xform = MulXform(MulXform(MulXform(shapeWorld, skinRoot), boneWorld), boneData);
        bone.valid = true;
        if (!NormalMatrix(bone.xform, bone.normalM)) {
            for (int r = 0; r < 3; ++r)
                for (int col = 0; col < 3; ++col)
                    bone.normalM[r][col] = bone.xform.m[r][col];
        }
        anyValid = true;
    }
    return anyValid;
}

bool ParseSseSkinPartition(BuildContext &ctx, int32_t skinRef, ParsedShapeData &out, std::string &error,
                           const Xform &shapeWorld, const std::vector<float> *dynamicPositions = nullptr)
{
    if (skinRef < 0 || static_cast<size_t>(skinRef) >= ctx.h.blocks.size())
        return Fail(error, "skinned shape skin reference out of range");
    const Block &skin = ctx.h.blocks[static_cast<size_t>(skinRef)];
    if (skin.type != "NiSkinInstance" && skin.type != "BSDismemberSkinInstance")
        return Fail(error, "skinned shape references " + skin.type + " instead of NiSkinInstance");
    Cursor sc(skin.data, skin.size);
    sc.I32(); // skin data
    const int32_t partitionRef = sc.I32();
    sc.I32(); // skeleton root
    const uint32_t numBones = sc.U32();
    if (!sc.ok || numBones > 100000u || !sc.Skip(size_t(numBones) * 4u))
        return Fail(error, "truncated NiSkinInstance");
    std::vector<uint16_t> dismemberParts;
    if (skin.type == "BSDismemberSkinInstance") {
        const uint32_t dismemberCount = sc.U32();
        if (!sc.ok || dismemberCount > 1024u || !sc.Has(size_t(dismemberCount) * 4u))
            return Fail(error, "truncated BSDismemberSkinInstance partitions");
        dismemberParts.reserve(dismemberCount);
        for (uint32_t i = 0; i < dismemberCount; ++i) {
            sc.U16(); // part flag
            dismemberParts.push_back(sc.U16());
        }
    }
    if (partitionRef < 0 || static_cast<size_t>(partitionRef) >= ctx.h.blocks.size())
        return Fail(error, "NiSkinInstance skin partition reference out of range");
    const Block &partitionBlock = ctx.h.blocks[static_cast<size_t>(partitionRef)];
    if (partitionBlock.type != "NiSkinPartition")
        return Fail(error, "NiSkinInstance references " + partitionBlock.type + " instead of NiSkinPartition");

    std::vector<SseSkinBoneXform> boneXforms;
    std::vector<std::string> boneNames;
    const bool gotBoneXforms = CollectSseSkinBoneXforms(ctx, skin, shapeWorld, boneXforms, &boneNames);
    int32_t fallbackBone = -1;
    if (gotBoneXforms) {
        for (size_t i = 0; i < boneXforms.size(); ++i) {
            if (boneXforms[i].valid) {
                fallbackBone = static_cast<int32_t>(i);
                break;
            }
        }
    }

    Cursor pc(partitionBlock.data, partitionBlock.size);
    const uint32_t numPartitions = pc.U32();
    const uint32_t dataSize = pc.U32();
    const uint32_t vertexSize = pc.U32();
    const uint64_t vertexDesc = pc.U64();
    if (!pc.ok)
        return Fail(error, "truncated NiSkinPartition header");
    if (numPartitions == 0 || numPartitions > 1024u)
        return Fail(error, "NiSkinPartition partition count out of range");
    if (vertexSize < 16u || dataSize == 0 || dataSize % vertexSize != 0)
        return Fail(error, "invalid NiSkinPartition vertex buffer");
    const uint32_t vertexCount = dataSize / vertexSize;
    if (vertexCount == 0 || vertexCount > kMaxVertices || !pc.Has(dataSize))
        return Fail(error, "invalid NiSkinPartition vertex count");
    ParsedShapeData data;
    if (!ParseSseVertexData(partitionBlock.data + pc.pos, dataSize, vertexDesc, vertexSize, vertexCount, data,
                            "NiSkinPartition", error, ctx.h.bsVersion, dynamicPositions))
        return false;
    pc.pos += dataSize;

    std::vector<std::array<uint16_t, 4>> vertexBones(vertexCount);
    std::vector<std::array<float, 4>> vertexWeights(vertexCount);
    std::vector<uint8_t> vertexInfluences(vertexCount, 0);
    bool anyInfluences = false;

    std::vector<uint32_t> indices;
    for (uint32_t p = 0; p < numPartitions; ++p) {
        const size_t partStart = indices.size();
        const uint16_t partVertices = pc.U16();
        const uint16_t partTriangles = pc.U16();
        const uint16_t partBones = pc.U16();
        const uint16_t partStrips = pc.U16();
        const uint16_t weightsPerVertex = pc.U16();
        if (!pc.ok || partVertices > kMaxVertices || partTriangles > kMaxTriangles ||
            !pc.Has(size_t(partBones) * 2u))
            return Fail(error, "truncated SkinPartition header");
        std::vector<uint16_t> partBoneList(partBones);
        for (uint16_t &b : partBoneList)
            b = pc.U16();
        const uint8_t hasVertexMap = pc.U8();
        std::vector<uint16_t> vertexMap;
        if (hasVertexMap) {
            if (!pc.Has(size_t(partVertices) * 2u))
                return Fail(error, "truncated SkinPartition vertex map");
            vertexMap.resize(partVertices);
            for (uint16_t &v : vertexMap)
                v = pc.U16();
        }
        const uint8_t hasVertexWeights = pc.U8();
        if (!pc.ok)
            return Fail(error, "truncated SkinPartition flags");
        std::vector<float> partWeights;
        if (hasVertexWeights != 0 && weightsPerVertex != 0) {
            const size_t weightCount = size_t(partVertices) * weightsPerVertex;
            const uint64_t weightBytes = uint64_t(weightCount) * (hasVertexWeights == 15 ? 2u : 4u);
            if (weightBytes > partitionBlock.size || !pc.Has(size_t(weightBytes)))
                return Fail(error, "truncated SkinPartition weights");
            partWeights.resize(weightCount);
            for (float &w : partWeights)
                w = hasVertexWeights == 15 ? HalfToFloat(pc.U16()) : pc.F32();
        }
        if (!pc.Skip(size_t(partStrips) * 2u))
            return Fail(error, "truncated SkinPartition strip lengths");
        const uint8_t hasFaces = pc.U8();
        std::vector<std::array<uint16_t, 3>> triangles;
        if (!pc.ok)
            return Fail(error, "truncated SkinPartition faces flag");
        if (hasFaces && partStrips != 0)
            return Fail(error, "SkinPartition triangle strips are unsupported");
        if (hasFaces && partTriangles != 0) {
            if (!pc.Has(size_t(partTriangles) * 6u))
                return Fail(error, "truncated SkinPartition triangles");
            triangles.resize(partTriangles);
            for (uint16_t t = 0; t < partTriangles; ++t)
                triangles[t] = {pc.U16(), pc.U16(), pc.U16()};
        }
        const uint8_t hasBoneIndices = pc.U8();
        if (!pc.ok)
            return Fail(error, "truncated SkinPartition bone indices flag");
        std::vector<uint8_t> partBoneIds;
        if (hasBoneIndices) {
            const size_t count = size_t(partVertices) * weightsPerVertex;
            if (!pc.Has(count))
                return Fail(error, "truncated SkinPartition bone indices");
            partBoneIds.resize(count);
            for (uint8_t &b : partBoneIds)
                b = pc.U8();
        }
        pc.U8(); // LOD level
        pc.U8(); // global vertex buffer
        if (ctx.h.bsVersion == kNifBsVersionSkyrimSe) {
            pc.U64(); // partition vertex descriptor
            if (!pc.Has(size_t(partTriangles) * 6u))
                return Fail(error, "truncated SkinPartition triangle copy");
            pc.Skip(size_t(partTriangles) * 6u);
        }
        if (!pc.ok)
            return Fail(error, "truncated SkinPartition tail");
        for (const std::array<uint16_t, 3> &tri : triangles) {
            uint32_t mapped[3];
            for (int k = 0; k < 3; ++k) {
                uint32_t index = tri[static_cast<size_t>(k)];
                // Shipped SSE triangle indices already index the global partition vertex buffer;
                // a local index (if ever authored) falls back through the vertex map.
                if (index >= vertexCount && !vertexMap.empty() && index < vertexMap.size())
                    index = vertexMap[index];
                if (index >= vertexCount)
                    return Fail(error, "SkinPartition triangle index out of range");
                mapped[k] = index;
            }
            indices.push_back(mapped[0]);
            indices.push_back(mapped[1]);
            indices.push_back(mapped[2]);
        }
        if (p < dismemberParts.size()) {
            NifShapePart part;
            part.bodyPart = dismemberParts[p];
            part.firstIndex = static_cast<uint32_t>(partStart);
            part.indexCount = static_cast<uint32_t>(indices.size() - partStart);
            data.parts.push_back(part);
        }
        if (!partBoneIds.empty() && !partWeights.empty() && weightsPerVertex != 0 &&
            gotBoneXforms && fallbackBone >= 0) {
            for (uint32_t vi = 0; vi < partVertices; ++vi) {
                const uint32_t gi = hasVertexMap ? (vi < vertexMap.size() ? vertexMap[vi] : vertexCount) : vi;
                if (gi >= vertexCount)
                    continue;
                std::array<uint16_t, 4> bones{};
                std::array<float, 4> weights{};
                uint8_t count = 0;
                float total = 0.0f;
                for (uint32_t k = 0; k < weightsPerVertex && count < 4; ++k) {
                    const size_t wi = size_t(vi) * weightsPerVertex + k;
                    const float w = partWeights[wi];
                    if (!(w > 0.0f) || !std::isfinite(w))
                        continue;
                    const uint8_t localBone = partBoneIds[wi];
                    if (localBone >= partBoneList.size())
                        continue;
                    const uint16_t skinBone = partBoneList[localBone];
                    if (skinBone >= boneXforms.size() || !boneXforms[skinBone].valid)
                        continue;
                    bones[count] = skinBone;
                    weights[count] = w;
                    total += w;
                    ++count;
                }
                if (count != 0 && total > 0.0f && std::isfinite(total)) {
                    for (uint8_t k = 0; k < count; ++k)
                        weights[k] /= total;
                    vertexBones[gi] = bones;
                    vertexWeights[gi] = weights;
                    vertexInfluences[gi] = count;
                    anyInfluences = true;
                }
            }
        }
    }
    if (indices.empty())
        return Fail(error, "NiSkinPartition has no triangles");
    data.indices = std::move(indices);
    data.triangleCount = static_cast<uint32_t>(data.indices.size() / 3u);

    if (gotBoneXforms && fallbackBone >= 0) {
        // Preserve per-vertex influences for runtime GPU skinning; vertices stay in bind-pose model space.
        for (uint32_t vi = 0; vi < vertexCount; ++vi) {
            if (vertexInfluences[vi] == 0) {
                vertexBones[vi] = {static_cast<uint16_t>(fallbackBone), 0, 0, 0};
                vertexWeights[vi] = {1.0f, 0.0f, 0.0f, 0.0f};
                vertexInfluences[vi] = 1;
                anyInfluences = true;
            }
        }
        if (anyInfluences && boneNames.size() == boneXforms.size()) {
            data.skinBoneNames = boneNames;
            data.skinBones = vertexBones;
            data.skinWeights = vertexWeights;
        }
        if (anyInfluences) {
            bool hasRawNormals = false;
            for (float v : data.normals) {
                if (v != 0.0f) {
                    hasRawNormals = true;
                    break;
                }
            }
            const std::vector<float> rawPositions = data.positions;
            const std::vector<float> rawNormals = data.normals;
            data.positions.assign(rawPositions.size(), 0.0f);
            data.normals.assign(rawNormals.size(), 0.0f);
            const SseSkinBoneXform &fallback = boneXforms[static_cast<size_t>(fallbackBone)];
            for (uint32_t vi = 0; vi < vertexCount; ++vi) {
                const size_t o = size_t(vi) * 3u;
                const float px = rawPositions[o], py = rawPositions[o + 1u], pz = rawPositions[o + 2u];
                const float nx = rawNormals[o], ny = rawNormals[o + 1u], nz = rawNormals[o + 2u];
                float ox = 0.0f, oy = 0.0f, oz = 0.0f;
                float onx = 0.0f, ony = 0.0f, onz = 0.0f;
                const uint8_t count = vertexInfluences[vi];
                if (count == 0) {
                    TransformPoint(fallback.xform, px, py, pz, ox, oy, oz);
                    if (hasRawNormals) {
                        onx = fallback.normalM[0][0] * nx + fallback.normalM[0][1] * ny + fallback.normalM[0][2] * nz;
                        ony = fallback.normalM[1][0] * nx + fallback.normalM[1][1] * ny + fallback.normalM[1][2] * nz;
                        onz = fallback.normalM[2][0] * nx + fallback.normalM[2][1] * ny + fallback.normalM[2][2] * nz;
                    }
                } else {
                    for (uint8_t k = 0; k < count; ++k) {
                        const SseSkinBoneXform &bone = boneXforms[vertexBones[vi][k]];
                        const float w = vertexWeights[vi][k];
                        float tx = 0.0f, ty = 0.0f, tz = 0.0f;
                        TransformPoint(bone.xform, px, py, pz, tx, ty, tz);
                        ox += w * tx;
                        oy += w * ty;
                        oz += w * tz;
                        if (hasRawNormals) {
                            onx += w * (bone.normalM[0][0] * nx + bone.normalM[0][1] * ny + bone.normalM[0][2] * nz);
                            ony += w * (bone.normalM[1][0] * nx + bone.normalM[1][1] * ny + bone.normalM[1][2] * nz);
                            onz += w * (bone.normalM[2][0] * nx + bone.normalM[2][1] * ny + bone.normalM[2][2] * nz);
                        }
                    }
                }
                if (!Finite(ox) || !Finite(oy) || !Finite(oz))
                    return Fail(error, "SkinPartition produced a non-finite skinned vertex");
                data.positions[o] = ox;
                data.positions[o + 1u] = oy;
                data.positions[o + 2u] = oz;
                if (hasRawNormals) {
                    data.normals[o] = onx;
                    data.normals[o + 1u] = ony;
                    data.normals[o + 2u] = onz;
                }
            }
            data.preSkinned = true;
        } else {
            data.hasBindXform = true;
            data.bindXform = boneXforms[static_cast<size_t>(fallbackBone)].xform;
        }
    }
    out = std::move(data);
    return true;
}

bool SkipMaterialData(Cursor &c, const Header &h, int32_t &shaderRef, int32_t &alphaRef, std::string &error)
{
    shaderRef = -1;
    alphaRef = -1;
    if (h.version >= kNifVersionMaterialList) {
        const uint32_t numMaterials = c.U32();
        if (!c.ok || numMaterials > 1024u)
            return Fail(error, "invalid NiGeometry material count");
        if (!c.Skip(size_t(numMaterials) * 4u)) // material name string indices
            return Fail(error, "truncated NiGeometry material names");
        if (!c.Skip(size_t(numMaterials) * 4u)) // material extra data
            return Fail(error, "truncated NiGeometry material extra data");
        c.I32(); // active material
        if (h.version >= kNifVersionMaterialListUpdate)
            c.U8(); // material needs update
    } else if (h.version >= kNifVersionConsistencyFlags && h.version <= kNifVersionLegacyMaterialDataEnd) {
        const uint8_t hasShader = c.U8();
        if (!c.ok)
            return Fail(error, "truncated NiGeometry MaterialData");
        if (hasShader) {
            std::string shaderName;
            if (!ReadNifString(c, h, shaderName, error))
                return false;
            c.U32(); // shader extra data
        }
    }
    if (h.bsVersion > kNifBsVersionFallout3) {
        shaderRef = c.I32();
        alphaRef = c.I32();
    }
    if (!c.ok)
        return Fail(error, "truncated NiGeometry header");
    return true;
}

bool ReadGeometryHeaderAfterPrefix(Cursor &c, const Header &h, int32_t &dataRef, int32_t &skinRef, int32_t &shaderRef,
                                   int32_t &alphaRef, std::string &error)
{
    dataRef = c.I32();
    skinRef = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NiGeometry data/skin reference");
    return SkipMaterialData(c, h, shaderRef, alphaRef, error);
}

bool WalkTexDesc(Cursor &c, const Header &h, int32_t *sourceRefOut, std::string &error)
{
    const int32_t source = c.I32();
    if (sourceRefOut != nullptr)
        *sourceRefOut = source;
    if (h.version <= kNifVersion20005) {
        c.U32(); // clamp mode
        c.U32(); // filter mode
    }
    if (h.version >= kNifVersionLegacyMaterialDataEnd)
        c.U16(); // packed TexturingMapFlags (2 bytes in 20.1.0.3+)
    if (h.version >= 335872004u)
        c.U16(); // max anisotropy
    if (h.version <= kNifVersion20005)
        c.U32(); // UV set
    if (h.version <= 168034305u) {
        c.U16(); // PS2 L
        c.U16(); // PS2 K
    }
    if (h.version <= 67174412u)
        c.U16(); // unknown short
    if (h.version >= kNifVersionFlagsBytes) {
        const uint8_t hasTransform = c.U8();
        if (!c.ok)
            return Fail(error, "truncated NiTexturingProperty TexDesc");
        if (hasTransform && !c.Skip(32)) // translation, scale, rotation, method, center
            return Fail(error, "truncated NiTexturingProperty texture transform");
    }
    if (!c.ok)
        return Fail(error, "truncated NiTexturingProperty TexDesc");
    return true;
}

bool WalkNiTexturingProperty(Cursor &c, const Header &h, std::string &error, int32_t *baseSourceRefOut = nullptr)
{
    if (baseSourceRefOut != nullptr)
        *baseSourceRefOut = -1;
    if (!SkipObjectNetPrefix(c, h, error))
        return false;
    if (h.version <= 167772418u)
        c.U16(); // legacy flags
    else if (h.version >= 335609858u)
        c.U16(); // TexturingFlags bitfield
    if (h.version >= 50528269u && h.version <= 335609857u)
        c.U32(); // apply mode
    const uint32_t textureCount = c.U32();
    if (!c.ok || textureCount > 64u)
        return Fail(error, "invalid NiTexturingProperty texture count");
    for (uint32_t i = 0; i < textureCount; ++i) {
        const uint8_t present = c.U8();
        if (!c.ok)
            return Fail(error, "truncated NiTexturingProperty slot");
        if (!present)
            continue;
        int32_t sourceRef = -1;
        if (!WalkTexDesc(c, h, &sourceRef, error))
            return false;
        if (i == 0 && sourceRef >= 0 && baseSourceRefOut != nullptr)
            *baseSourceRefOut = sourceRef;
        if (i == 5) {
            if (!c.Skip(24)) // luma scale/offset + matrix22
                return Fail(error, "truncated NiTexturingProperty bump fields");
        } else if (h.version >= 335675397u && i == 7) {
            c.F32(); // parallax offset
        }
        if (!c.ok)
            return Fail(error, "truncated NiTexturingProperty slot");
    }
    if (h.version >= kNifVersionConsistencyFlags) {
        const uint32_t numShaderTextures = c.U32();
        if (!c.ok || numShaderTextures > 1000u)
            return Fail(error, "invalid NiTexturingProperty shader texture count");
        for (uint32_t i = 0; i < numShaderTextures; ++i) {
            const uint8_t hasMap = c.U8();
            if (!c.ok)
                return Fail(error, "truncated NiTexturingProperty shader texture");
            if (hasMap) {
                if (!WalkTexDesc(c, h, nullptr, error))
                    return false;
                c.U32(); // map id
                if (!c.ok)
                    return Fail(error, "truncated NiTexturingProperty shader texture map");
            }
        }
    }
    return true;
}

bool WalkNiSourceTexture(Cursor &c, const Header &h, std::string &error, std::string *fileNameOut = nullptr)
{
    if (fileNameOut != nullptr)
        fileNameOut->clear();
    if (!SkipObjectNetPrefix(c, h, error))
        return false;
    const uint8_t useExternal = c.U8();
    if (!c.ok)
        return Fail(error, "truncated NiSourceTexture");
    if (h.version <= 167772419u && useExternal == 0)
        c.U8(); // use internal
    std::string fileName;
    if (!ReadNifString(c, h, fileName, error))
        return false;
    const size_t nul = fileName.find('\0');
    if (nul != std::string::npos)
        fileName.resize(nul);
    bool hasPixelDataRef = false;
    if (h.version >= 167837696u && useExternal == 1)
        hasPixelDataRef = true;
    if (h.version >= 167772420u && useExternal == 0)
        hasPixelDataRef = true;
    if (hasPixelDataRef)
        c.I32(); // pixel data ref
    if (!c.Skip(12)) // format prefs (3 enums)
        return Fail(error, "truncated NiSourceTexture format prefs");
    c.U8(); // is static
    if (h.version >= 167837799u)
        c.U8(); // direct render
    if (h.version >= 335675396u)
        c.U8(); // persist render data
    if (!c.ok)
        return Fail(error, "truncated NiSourceTexture");
    if (fileNameOut != nullptr)
        *fileNameOut = fileName;
    return true;
}

bool WalkNiAlphaProperty(Cursor &c, const Header &h, std::string &error, uint16_t *flagsOut = nullptr,
                         uint8_t *thresholdOut = nullptr)
{
    if (!SkipObjectNetPrefix(c, h, error))
        return false;
    const uint16_t flags = c.U16();
    const uint8_t threshold = c.U8();
    if (flagsOut != nullptr)
        *flagsOut = flags;
    if (thresholdOut != nullptr)
        *thresholdOut = threshold;
    if (h.version <= 33751040u) {
        c.U16();
        c.U32();
    } else if (h.version >= 335741185u && h.version <= 335741186u) {
        c.U16();
    }
    if (!c.ok)
        return Fail(error, "truncated NiAlphaProperty");
    return true;
}

bool WalkBsShaderPPLightingProperty(Cursor &c, const Header &h, std::string &error, int32_t *textureSetRefOut = nullptr)
{
    if (textureSetRefOut != nullptr)
        *textureSetRefOut = -1;
    if (!SkipObjectNetPrefix(c, h, error))
        return false;
    if (h.bsVersion <= kNifBsVersionFallout3) {
        c.U16(); // NiShadeProperty flags
        c.U32(); // BSShaderType
        c.U32(); // BSShaderFlags
        c.U32(); // BSShaderFlags2
        c.F32(); // environment map scale
        c.U32(); // texture clamp mode
    }
    const int32_t textureSet = c.I32();
    if (h.bsVersion > 14u) {
        c.F32(); // refraction strength
        c.I32(); // refraction fire period
    }
    if (h.bsVersion > 24u) {
        c.F32(); // parallax max passes
        c.F32(); // parallax scale
    }
    if (h.bsVersion > 34u)
        c.Skip(16); // emissive color
    if (!c.ok)
        return Fail(error, "truncated BSShaderPPLightingProperty");
    if (textureSetRefOut != nullptr)
        *textureSetRefOut = textureSet;
    return true;
}

bool WalkBsShaderTextureSet(Cursor &c, std::string &firstTexture, std::string &error)
{
    firstTexture.clear();
    const uint32_t numTextures = c.U32();
    if (!c.ok || numTextures > 64u)
        return Fail(error, "invalid BSShaderTextureSet texture count");
    for (uint32_t i = 0; i < numTextures; ++i) {
        std::string slot;
        if (!ReadSizedString(c, slot, 1024u, error))
            return false;
        const size_t nul = slot.find('\0');
        if (nul != std::string::npos)
            slot.resize(nul);
        if (i == 0)
            firstTexture = slot;
    }
    return true;
}

bool ResolveLegacyShapeAppearance(const Header &h, NodeHeader &shape, std::string &diffuse, std::string &error)
{
    for (int32_t ref : shape.properties) {
        if (ref < 0)
            continue;
        if (static_cast<size_t>(ref) >= h.blocks.size())
            return Fail(error, "shape property reference out of range");
        const Block &prop = h.blocks[static_cast<size_t>(ref)];
        if (prop.type == "BSShaderPPLightingProperty") {
            Cursor c(prop.data, prop.size);
            int32_t textureSetRef = -1;
            if (!WalkBsShaderPPLightingProperty(c, h, error, &textureSetRef))
                return false;
            if (textureSetRef < 0)
                continue;
            if (static_cast<size_t>(textureSetRef) >= h.blocks.size())
                return Fail(error, "BSShaderPPLightingProperty texture set reference out of range");
            const Block &textureSet = h.blocks[static_cast<size_t>(textureSetRef)];
            if (textureSet.type != "BSShaderTextureSet")
                return Fail(error, "BSShaderPPLightingProperty references " + textureSet.type +
                                       " instead of BSShaderTextureSet");
            Cursor tc(textureSet.data, textureSet.size);
            std::string first;
            if (!WalkBsShaderTextureSet(tc, first, error))
                return false;
            if (diffuse.empty() && !first.empty())
                diffuse = first;
        } else if (prop.type == "NiTexturingProperty") {
            Cursor c(prop.data, prop.size);
            int32_t sourceRef = -1;
            if (!WalkNiTexturingProperty(c, h, error, &sourceRef))
                return false;
            if (sourceRef < 0)
                continue;
            if (static_cast<size_t>(sourceRef) >= h.blocks.size())
                return Fail(error, "NiTexturingProperty source texture reference out of range");
            const Block &texture = h.blocks[static_cast<size_t>(sourceRef)];
            if (texture.type != "NiSourceTexture")
                return Fail(error, "NiTexturingProperty references " + texture.type + " instead of NiSourceTexture");
            Cursor tc(texture.data, texture.size);
            std::string fileName;
            if (!WalkNiSourceTexture(tc, h, error, &fileName))
                return false;
            if (diffuse.empty() && !fileName.empty())
                diffuse = fileName;
        } else if (prop.type == "NiAlphaProperty") {
            Cursor c(prop.data, prop.size);
            uint16_t flags = 0;
            uint8_t threshold = 0;
            if (!WalkNiAlphaProperty(c, h, error, &flags, &threshold))
                return false;
            shape.alphaBlend = (flags & 0x0001u) != 0;
            shape.alphaTest = (flags & 0x0200u) != 0 && ((flags >> 10) & 0x7u) != 0;
            shape.alphaThreshold = float(threshold) / 255.0f;
        }
    }
    return true;
}

bool WalkLegacyBlock(Cursor &c, const Header &h, const std::string &type, std::string &error,
                     std::vector<NifParticleEmitter> *emitters)
{
    if (type == "NiNode" || type == "NiBillboardNode") {
        NodeHeader node;
        if (!ReadObjectPrefix(c, h, node, error))
            return false;
        const uint32_t numChildren = c.U32();
        if (!c.ok || numChildren > 100000u || !c.Skip(size_t(numChildren) * 4u))
            return Fail(error, "truncated NiNode children");
        const uint32_t numEffects = c.U32();
        if (!c.ok || numEffects > 100000u || !c.Skip(size_t(numEffects) * 4u))
            return Fail(error, "truncated NiNode effects");
        if (type == "NiBillboardNode" && h.version >= kNifVersionFlagsBytes) {
            if (!c.Skip(2))
                return Fail(error, "truncated NiBillboardNode");
        }
        return true;
    }
    if (type == "NiLODNode") {
        NodeHeader node;
        if (!ReadObjectPrefix(c, h, node, error))
            return false;
        const uint32_t numChildren = c.U32();
        if (!c.ok || numChildren > 100000u || !c.Skip(size_t(numChildren) * 4u))
            return Fail(error, "truncated NiLODNode children");
        const uint32_t numEffects = c.U32();
        if (!c.ok || numEffects > 100000u || !c.Skip(size_t(numEffects) * 4u))
            return Fail(error, "truncated NiLODNode effects");
        if (h.version >= kNifVersionFlagsBytes) {
            // NiSwitchNode (flags u16 + index i32) + NiLODNode (lodLevelData ref i32).
            if (!c.Skip(10))
                return Fail(error, "truncated NiLODNode");
        } else {
            // Pre-10.1.0.0 inline LOD center + ranges.
            if (!c.Skip(12))
                return Fail(error, "truncated NiLODNode center");
            const uint32_t numRanges = c.U32();
            if (!c.ok || numRanges > 1024u || !c.Skip(size_t(numRanges) * 8u))
                return Fail(error, "truncated NiLODNode ranges");
        }
        return true;
    }
    if (type == "bhkCollisionObject" || type == "bhkSPCollisionObject" || type == "bhkPCollisionObject") {
        // Wrapper header: target node ref (i32) + flags (u16) + rigid body ref (i32).
        if (!c.Skip(10))
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiTriShape" || type == "NiTriStrips" || type == "NiGeometry" || type == "BSLODTriShape") {
        NodeHeader node;
        if (!ReadObjectPrefix(c, h, node, error))
            return false;
        int32_t dataRef = -1, skinRef = -1, shaderRef = -1, alphaRef = -1;
        return ReadGeometryHeaderAfterPrefix(c, h, dataRef, skinRef, shaderRef, alphaRef, error);
    }
    if (type == "NiTriShapeData") {
        ParsedShapeData data;
        return ParseTriShapeDataFromCursor(c, h, data, error);
    }
    if (type == "NiTriStripsData") {
        ParsedShapeData data;
        return ParseTriStripsDataFromCursor(c, h, data, error);
    }
    if (type == "NiTexturingProperty")
        return WalkNiTexturingProperty(c, h, error);
    if (type == "NiSourceTexture")
        return WalkNiSourceTexture(c, h, error);
    if (type == "NiAlphaProperty")
        return WalkNiAlphaProperty(c, h, error);
    if (type == "NiMaterialProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        if (h.version >= 50331648u && h.version <= 167772418u)
            c.U16(); // legacy flags
        if (h.bsVersion < 26u)
            c.Skip(24); // ambient + diffuse
        c.Skip(24);     // specular + emissive
        c.F32();        // glossiness
        c.F32();        // alpha
        if (h.bsVersion > 21u)
            c.F32(); // emissive multiplier
        if (!c.ok)
            return Fail(error, "truncated NiMaterialProperty");
        return true;
    }
    if (type == "NiSpecularProperty" || type == "NiDitherProperty" || type == "NiWireframeProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        c.U16();
        if (!c.ok)
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiShadeProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        if (h.bsVersion <= kNifBsVersionFallout3) {
            c.U16();
            if (!c.ok)
                return Fail(error, "truncated NiShadeProperty");
        }
        return true;
    }
    if (type == "NiZBufferProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        c.U16(); // flags
        if (h.version >= 67174412u && h.version <= 335544325u)
            c.U32(); // test function
        if (!c.ok)
            return Fail(error, "truncated NiZBufferProperty");
        return true;
    }
    if (type == "NiVertexColorProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        c.U16(); // flags
        if (h.version <= 335544325u) {
            c.U32(); // vertex mode
            c.U32(); // lighting mode
        }
        if (!c.ok)
            return Fail(error, "truncated NiVertexColorProperty");
        return true;
    }
    if (type == "NiFogProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        if (!c.Skip(2 + 4 + 12)) // flags, depth, color
            return Fail(error, "truncated NiFogProperty");
        return true;
    }
    if (type == "NiStencilProperty") {
        if (!SkipObjectNetPrefix(c, h, error))
            return false;
        if (h.version >= kNifVersionLegacyMaterialDataEnd) {
            if (!c.Skip(8)) // flags + stencil ref
                return Fail(error, "truncated NiStencilProperty");
        } else {
            if (h.version <= 167772418u)
                c.U16(); // legacy flags
            if (!c.Skip(1 + 28)) // enabled byte + seven action/ref words
                return Fail(error, "truncated NiStencilProperty");
        }
        return true;
    }
    if (type == "NiStringExtraData") {
        std::string name, data;
        if (!ReadNifString(c, h, name, error) || !ReadNifString(c, h, data, error))
            return false;
        return true;
    }
    if (type == "NiBinaryExtraData") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        const uint32_t len = c.U32();
        if (!c.ok || len > 64u * 1024u * 1024u || !c.Skip(len))
            return Fail(error, "truncated NiBinaryExtraData");
        return true;
    }
    if (type == "NiIntegerExtraData" || type == "NiFloatExtraData") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        if (!c.Skip(4))
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiBooleanExtraData") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        if (!c.Skip(1))
            return Fail(error, "truncated NiBooleanExtraData");
        return true;
    }
    if (type == "NiExtraData") {
        std::string name;
        return ReadNifString(c, h, name, error);
    }
    if (type == "BSXFlags") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        if (!c.Skip(4))
            return Fail(error, "truncated BSXFlags");
        return true;
    }
    if (type == "NiTextKeyExtraData") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        const uint32_t count = c.U32();
        if (!c.ok || count > 100000u)
            return Fail(error, "invalid NiTextKeyExtraData count");
        for (uint32_t i = 0; i < count; ++i) {
            c.F32(); // time
            std::string text;
            if (!ReadNifString(c, h, text, error))
                return false;
        }
        return true;
    }
    if (type == "bhkConvexVerticesShape") {
        // bhkShape (material u32) + bhkConvexShape (radius f32) + unknown6Floats (24B)
        if (!c.Skip(4u + 4u + 24u))
            return Fail(error, "truncated bhkConvexVerticesShape header");
        const uint32_t numVertices = c.U32();
        if (!c.ok || numVertices > 100000u || !c.Skip(size_t(numVertices) * 16u))
            return Fail(error, "truncated bhkConvexVerticesShape vertices");
        const uint32_t numNormals = c.U32();
        if (!c.ok || numNormals > 100000u || !c.Skip(size_t(numNormals) * 16u))
            return Fail(error, "truncated bhkConvexVerticesShape normals");
        return true;
    }
    if (type == "hkPackedNiTriStripsData") {
        const uint32_t numTriangles = c.U32();
        // Oblivion 20.0.0.5 TriangleData: 3x u16 indices + u16 weldInfo + 3x f32 normal = 20B
        if (!c.ok || numTriangles > 500000u || !c.Skip(size_t(numTriangles) * 20u))
            return Fail(error, "truncated hkPackedNiTriStripsData triangles");
        const uint32_t numVertices = c.U32();
        if (!c.ok || numVertices > 500000u || !c.Skip(size_t(numVertices) * 12u))
            return Fail(error, "truncated hkPackedNiTriStripsData vertices");
        return true;
    }
    if (type == "bhkPackedNiTriStripsShape") {
        const uint16_t numSubShapes = c.U16();
        // Oblivion 20.0.0.5 OblivionSubShape (12B each): u8 layer, u8 colFilter, u16 unk, u32 numVertices, u32 material
        if (!c.ok || numSubShapes > 4096u || !c.Skip(size_t(numSubShapes) * 12u))
            return Fail(error, "truncated bhkPackedNiTriStripsShape subshapes");
        // userData(4) + unused1(4) + radius(4) + unused2(4) + scale(16) + radiusCopy(4) + scaleCopy(16) + dataRef(4) = 56B
        if (!c.Skip(56u))
            return Fail(error, "truncated bhkPackedNiTriStripsShape body");
        return true;
    }
    if (type == "bhkMoppBvTreeShape") {
        // Oblivion 20.0.0.5: shapeRef(4) + material(4) + unused(8) + scale(4) + moppDataSize(4) + origin(12) + moppScale(4) + bytes
        // NetImmerse 10.0.1.x (ungrdltraphingedoor.nif): moppDataSize(4) already spans origin(12)+scale(4)+bytecode.
        if (!c.Skip(4u + 4u + 8u + 4u))
            return Fail(error, "truncated bhkMoppBvTreeShape header");
        const uint32_t moppDataSize = c.U32();
        if (h.version > 0x0A000102u && !c.Skip(12u + 4u))
            return Fail(error, "truncated bhkMoppBvTreeShape origin/scale");
        if (!c.ok || moppDataSize > 16u * 1024u * 1024u || !c.Skip(moppDataSize))
            return Fail(error, "truncated bhkMoppBvTreeShape mopp data");
        return true;
    }
    if (type == "bhkRigidBody" || type == "bhkRigidBodyT") {
        // Oblivion 20.0.0.x fixed body block: 228B before numConstraints (u32 + refs) + u32 unknownInt9.
        // NetImmerse 10.0.1.x (HandScythe01.NIF): 204B before numConstraints.
        const size_t bodyBytes = (h.version <= 0x0A000102u) ? 204u : 228u;
        if (!c.Skip(bodyBytes))
            return Fail(error, "truncated " + type + " body");
        const uint32_t numConstraints = c.U32();
        if (!c.ok || numConstraints > 4096u || !c.Skip(size_t(numConstraints) * 4u))
            return Fail(error, "truncated " + type + " constraints");
        c.U32(); // unknownInt9 (0 or bodyFlags)
        return true;
    }
    if (type == "bhkSimpleShapePhantom") {
        // Oblivion 10.2/20.0.0.x: 36B bhkWorldObject header + 64B 4x4 hkTransform = 100B (verified on killbox01.nif).
        if (!c.Skip(100u))
            return Fail(error, "truncated bhkSimpleShapePhantom");
        return true;
    }
    auto skipLegacyKeyGroupF32 = [&](const char *what) -> bool {
        const uint32_t nk = c.U32();
        if (!c.ok || nk > 100000u)
            return Fail(error, std::string("invalid ") + what + " key count");
        if (nk == 0u)
            return true;
        const uint32_t interp = c.U32();
        size_t stride = 0u;
        if (interp == 1u || interp == 5u)
            stride = 8u;
        else if (interp == 2u)
            stride = 16u;
        else if (interp == 3u)
            stride = 20u;
        else
            return Fail(error, std::string("unsupported ") + what + " interpolation " + std::to_string(interp));
        if (!c.ok || !c.Skip(size_t(nk) * stride))
            return Fail(error, std::string("truncated ") + what + " keys");
        return true;
    };
    auto skipLegacyKeyGroupVec3 = [&](const char *what) -> bool {
        const uint32_t nk = c.U32();
        if (!c.ok || nk > 100000u)
            return Fail(error, std::string("invalid ") + what + " key count");
        if (nk == 0u)
            return true;
        const uint32_t interp = c.U32();
        size_t stride = 0u;
        if (interp == 1u || interp == 5u)
            stride = 16u;
        else if (interp == 2u)
            stride = 40u;
        else if (interp == 3u)
            stride = 28u;
        else
            return Fail(error, std::string("unsupported ") + what + " interpolation " + std::to_string(interp));
        if (!c.ok || !c.Skip(size_t(nk) * stride))
            return Fail(error, std::string("truncated ") + what + " keys");
        return true;
    };
    if (type == "bhkNiTriStripsShape") {
        // 10.0.1.x (kvatch castle int hallway01.nif): no scale(16B) -> 32B header.
        // 10.2/20.0: material(4) + radius(4) + unused(20) + growBy(4) + scale(16) = 48B.
        const size_t hdrBytes = (h.version <= 0x0A000102u) ? 32u : 48u;
        if (!c.Skip(hdrBytes))
            return Fail(error, "truncated bhkNiTriStripsShape header");
        const uint32_t nsd = c.U32();
        if (!c.ok || nsd > 4096u || !c.Skip(size_t(nsd) * 4u))
            return Fail(error, "truncated bhkNiTriStripsShape strips data refs");
        const uint32_t ndl = c.U32();
        if (!c.ok || ndl > 4096u || !c.Skip(size_t(ndl) * 4u))
            return Fail(error, "truncated bhkNiTriStripsShape data layers");
        return true;
    }
    if (type == "bhkBoxShape") {
        // material(4) + radius(4) + unused(8) + dimensions(12) + minSize(4) = 32B
        // (the 4B zero prefix before the block in pre-10.2 is already stripped by the header loop).
        if (!c.Skip(32u))
            return Fail(error, "truncated bhkBoxShape");
        return true;
    }
    if (type == "bhkSphereShape") {
        if (!c.Skip(8u))
            return Fail(error, "truncated bhkSphereShape");
        return true;
    }
    if (type == "bhkCapsuleShape") {
        // material(4) + radius(4) + unused(8) + pt1(12) + r1(4) + pt2(12) + r2(4) = 48B
        if (!c.Skip(48u))
            return Fail(error, "truncated bhkCapsuleShape");
        return true;
    }
    if (type == "bhkConvexTransformShape") {
        // shapeRef(4) + material(4) + radius(4) + unused(8) + transform(64) = 84B
        if (!c.Skip(84u))
            return Fail(error, "truncated bhkConvexTransformShape");
        return true;
    }
    if (type == "bhkTransformShape") {
        // 10.2/20.0 (citadelhall3wayspiketrap01, oblivionsmalltowerspikedamage, arswingblade01):
        // shapeRef(4) + material(4) + unknownFloat(4) + unused(8) + transform(64) = 84B.
        // 10.0.1.x (oar01, handscythe01): 88B.
        const size_t sz = (h.version <= 0x0A000102u) ? 88u : 84u;
        if (!c.Skip(sz))
            return Fail(error, "truncated bhkTransformShape");
        return true;
    }
    if (type == "bhkListShape") {
        const uint32_t nsh = c.U32();
        const size_t midPad = (h.version <= 0x0A000102u) ? 32u : 28u;
        if (!c.ok || nsh > 4096u || !c.Skip(size_t(nsh) * 4u + midPad))
            return Fail(error, "truncated bhkListShape subshapes");
        const uint32_t nunk = c.U32();
        if (!c.ok || nunk > 4096u || !c.Skip(size_t(nunk) * 4u))
            return Fail(error, "truncated bhkListShape trailing ints");
        return true;
    }
    if (type == "bhkLimitedHingeConstraint") {
        const uint32_t ne = c.U32();
        // entityRefs(4*ne) + priority(4) + 7*Vector4(112) + 3*f32(12)
        if (!c.ok || ne > 64u || !c.Skip(size_t(ne) * 4u + 4u + 124u))
            return Fail(error, "truncated bhkLimitedHingeConstraint");
        return true;
    }
    if (type == "bhkRagdollConstraint") {
        const uint32_t ne = c.U32();
        // entityRefs(4*ne) + priority(4) + Oblivion 6*Vector4(96) + 6*f32(24)
        if (!c.ok || ne > 64u || !c.Skip(size_t(ne) * 4u + 4u + 120u))
            return Fail(error, "truncated bhkRagdollConstraint");
        return true;
    }
    if (type == "BSFurnitureMarker") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        const uint32_t cnt = c.U32();
        if (!c.ok || cnt > 4096u || !c.Skip(size_t(cnt) * 16u))
            return Fail(error, "truncated BSFurnitureMarker");
        return true;
    }
    if (type == "BSBound") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        if (!c.Skip(24u))
            return Fail(error, "truncated BSBound");
        return true;
    }
    if (type == "NiSkinInstance") {
        // Pre-10.1.0.106 (minotaurold.nif): dataRef(4) + rootRef(4) + numBones(4) + refs (no partitionRef).
        // 10.1.0.106+: dataRef(4) + skinPartitionRef(4) + rootRef(4) + numBones(4) + refs.
        const size_t hdr = (h.version < 0x0A01006Au) ? 8u : 12u;
        if (!c.Skip(hdr))
            return Fail(error, "truncated NiSkinInstance header");
        const uint32_t nb = c.U32();
        if (!c.ok || nb > 100000u || !c.Skip(size_t(nb) * 4u))
            return Fail(error, "truncated NiSkinInstance bones");
        return true;
    }
    if (type == "NiSkinData") {
        if (!c.Skip(52u))
            return Fail(error, "truncated NiSkinData transform");
        const uint32_t nb = c.U32();
        if (!c.ok || nb > 100000u)
            return Fail(error, "invalid NiSkinData bone count");
        if (h.version < 0x0A01006Au && !c.Skip(4u))
            return Fail(error, "truncated NiSkinData partition ref");
        const uint8_t hasWeights = c.U8();
        if (!c.ok)
            return Fail(error, "truncated NiSkinData weight flag");
        for (uint32_t bi = 0; bi < nb; ++bi) {
            if (!c.Skip(68u))
                return Fail(error, "truncated NiSkinData bone entry");
            const uint16_t nw = c.U16();
            if (!c.ok)
                return Fail(error, "truncated NiSkinData weight count");
            if (hasWeights != 0 && !c.Skip(size_t(nw) * 6u))
                return Fail(error, "truncated NiSkinData weights");
        }
        return true;
    }
    if (type == "NiSkinPartition") {
        const uint32_t np = c.U32();
        if (!c.ok || np > 4096u)
            return Fail(error, "invalid NiSkinPartition count");
        for (uint32_t pi = 0; pi < np; ++pi) {
            const uint16_t nv = c.U16();
            const uint16_t nt = c.U16();
            const uint16_t nb = c.U16();
            const uint16_t ns = c.U16();
            const uint16_t nbv = c.U16();
            if (!c.ok || !c.Skip(size_t(nb) * 2u))
                return Fail(error, "truncated NiSkinPartition bones");
            const uint8_t hasVm = (h.version < 0x0A01006Au) ? 1u : c.U8();
            if (!c.ok || (hasVm != 0 && !c.Skip(size_t(nv) * 2u)))
                return Fail(error, "truncated NiSkinPartition vertex map");
            const uint8_t hasVw = (h.version < 0x0A01006Au) ? 1u : c.U8();
            if (!c.ok || (hasVw != 0 && !c.Skip(size_t(nv) * size_t(nbv) * 4u)))
                return Fail(error, "truncated NiSkinPartition vertex weights");
            size_t totalStrip = 0u;
            for (uint16_t si = 0; si < ns; ++si)
                totalStrip += c.U16();
            if (!c.ok || totalStrip > 500000u)
                return Fail(error, "invalid NiSkinPartition strip lengths");
            const uint8_t hasFaces = (h.version < 0x0A01006Au) ? 1u : c.U8();
            if (!c.ok)
                return Fail(error, "truncated NiSkinPartition faces flag");
            if (hasFaces != 0) {
                const size_t faceBytes = (ns > 0u) ? (totalStrip * 2u) : (size_t(nt) * 6u);
                if (!c.Skip(faceBytes))
                    return Fail(error, "truncated NiSkinPartition faces");
            }
            const uint8_t hasBi = c.U8();
            if (!c.ok || (hasBi != 0 && !c.Skip(size_t(nv) * size_t(nbv))))
                return Fail(error, "truncated NiSkinPartition bone indices");
        }
        return true;
    }
    if (type == "NiControllerManager") {
        // NiTimeController(26B) + cumulative(1B) + numSeq(4B) + seqRefs(4*n) + objPaletteRef(4B)
        if (!c.Skip(27u))
            return Fail(error, "truncated NiControllerManager header");
        const uint32_t nseq = c.U32();
        if (!c.ok || nseq > 100000u || !c.Skip(size_t(nseq) * 4u + 4u))
            return Fail(error, "truncated NiControllerManager sequences");
        return true;
    }
    if (type == "NiMultiTargetTransformController") {
        if (!c.Skip(26u))
            return Fail(error, "truncated NiMultiTargetTransformController header");
        const uint16_t nt = c.U16();
        if (!c.ok || !c.Skip(size_t(nt) * 4u))
            return Fail(error, "truncated NiMultiTargetTransformController targets");
        return true;
    }
    if (type == "NiDefaultAVObjectPalette") {
        if (!c.Skip(4u))
            return Fail(error, "truncated NiDefaultAVObjectPalette scene ref");
        const uint32_t no = c.U32();
        if (!c.ok || no > 100000u)
            return Fail(error, "invalid NiDefaultAVObjectPalette object count");
        for (uint32_t i = 0; i < no; ++i) {
            std::string name;
            if (!ReadNifString(c, h, name, error) || !c.Skip(4u))
                return Fail(error, "truncated NiDefaultAVObjectPalette entry");
        }
        return true;
    }
    if (type == "NiStringPalette") {
        // String palettes routinely exceed kMaxStringLen (1024B) — e.g. oblivionwargateani02.nif is 1826B.
        std::string buf;
        const bool okStr = (h.version >= kNifVersionIndexedStrings)
                               ? ReadIndexedString(c, h, buf, error)
                               : ReadSizedString(c, buf, 65536u, error);
        if (!okStr || !c.Skip(4u))
            return Fail(error, "truncated NiStringPalette");
        return true;
    }
    if (type == "NiControllerSequence") {
        std::string name;
        if (!ReadNifString(c, h, name, error))
            return false;
        const uint32_t nb = c.U32();
        if (!c.ok || nb > 100000u || !c.Skip(4u)) // arrayGrowBy
            return Fail(error, "truncated NiControllerSequence");
        if (h.version < kNifVersion10200) {
            // Pre-10.2 (10.1.0.x): inline strings in ControlledBlock (verified on a_b_c_d_seq.nif).
            for (uint32_t b = 0; b < nb; ++b) {
                if (!c.Skip(15u)) // interpolator(4) + controller(4) + blendInterp(4) + blendIndex(2) + priority(1)
                    return Fail(error, "truncated pre-10.2 NiControllerSequence block");
                std::string s1, s2, s3, s4, s5;
                if (!ReadNifString(c, h, s1, error) || !ReadNifString(c, h, s2, error) ||
                    !ReadNifString(c, h, s3, error) || !ReadNifString(c, h, s4, error) ||
                    !ReadNifString(c, h, s5, error))
                    return Fail(error, "truncated pre-10.2 NiControllerSequence strings");
            }
            if (!c.Skip(33u))
                return Fail(error, "truncated pre-10.2 NiControllerSequence tail");
            std::string accumRoot;
            if (!ReadNifString(c, h, accumRoot, error))
                return Fail(error, "truncated pre-10.2 NiControllerSequence accumRoot");
            return true;
        }
        const size_t seqTail = (h.version <= kNifVersion10200) ? 32u : 28u;
        if (!c.Skip(size_t(nb) * 33u) || !c.Skip(seqTail))
            return Fail(error, "truncated NiControllerSequence");
        std::string accumRoot;
        if (!ReadNifString(c, h, accumRoot, error) || !c.Skip(4u))
            return Fail(error, "truncated NiControllerSequence tail");
        return true;
    }
    if (type == "NiTransformInterpolator") {
        // Pre-10.2 (10.1.0.x, a_b_c_d_seq.nif): extra 3 validity bytes before dataRef -> 39B.
        const size_t sz = (h.version < kNifVersion10200) ? 39u : 36u;
        if (!c.Skip(sz))
            return Fail(error, "truncated NiTransformInterpolator");
        return true;
    }
    if (type == "NiTransformData" || type == "NiKeyframeData") {
        const uint32_t nr = c.U32();
        if (!c.ok || nr > 100000u)
            return Fail(error, "invalid NiTransformData rotation key count");
        if (nr > 0u) {
            const uint32_t rt = c.U32();
            if (!c.ok)
                return Fail(error, "truncated NiTransformData rotation type");
            if (rt == 4u) {
                if (type == "NiKeyframeData" && !c.Skip(4u)) // rotationOrder in NiKeyframeData (minotaurold.nif)
                    return Fail(error, "truncated NiKeyframeData rotationOrder");
                if (!skipLegacyKeyGroupF32("NiTransformData rotX") ||
                    !skipLegacyKeyGroupF32("NiTransformData rotY") ||
                    !skipLegacyKeyGroupF32("NiTransformData rotZ"))
                    return false;
            } else if (rt == 1u || rt == 2u) {
                if (!c.Skip(size_t(nr) * 20u))
                    return Fail(error, "truncated NiTransformData quat keys");
            } else if (rt == 3u) {
                if (!c.Skip(size_t(nr) * 32u))
                    return Fail(error, "truncated NiTransformData TBC quat keys");
            } else {
                return Fail(error, "unsupported NiTransformData rotation type " + std::to_string(rt));
            }
        }
        return skipLegacyKeyGroupVec3("NiTransformData trans") &&
               skipLegacyKeyGroupF32("NiTransformData scale");
    }
    if (type == "BSKeyframeController") {
        // Verified on minotaurold.nif (10.1.0.101): NiTimeController(26B) + dataRef(4B) + data2Ref(4B) = 34B.
        if (!c.Skip(34u))
            return Fail(error, "truncated BSKeyframeController");
        return true;
    }
    if (type == "NiTransformController" || type == "NiVisController") {
        // Pre-10.2 (10.1.0.x, _1stperson/skeleton.nif): NiSingleInterpController has +1B -> 31B.
        const size_t sz = (h.version < kNifVersion10200) ? 31u : 30u;
        if (!c.Skip(sz))
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiFloatInterpolator") {
        if (!c.Skip(8u))
            return Fail(error, "truncated NiFloatInterpolator");
        return true;
    }
    if (type == "NiGeomMorpherController") {
        // NiTimeController(26) + extraFlags(2) [+ 10.1.0.x unk(1)] + dataRef(4) + alwaysUpdate(1) + numInterpolators(4) + refs[]
        const size_t hdrBytes = (h.version < kNifVersion10200) ? 34u : 33u;
        if (!c.Skip(hdrBytes))
            return Fail(error, "truncated NiGeomMorpherController header");
        const uint32_t numInterp = c.U32();
        if (!c.ok || numInterp > 4096u || !c.Skip(size_t(numInterp) * 4u))
            return Fail(error, "truncated NiGeomMorpherController interpolators");
        // Gamebryo 10.2.0.0 bs>=11 (mud crbeye l00.nif) and 20.0.0.4+: trailing numUnknownInts(4) + unknownInts[]
        if (h.version >= 0x14000004u || (h.version == kNifVersion10200 && h.bsVersion >= 11u)) {
            const uint32_t numUnk = c.U32();
            if (!c.ok || numUnk > 4096u || !c.Skip(size_t(numUnk) * 4u))
                return Fail(error, "truncated NiGeomMorpherController trailing array");
        }
        return true;
    }
    if (type == "NiMorphData") {
        const uint32_t numMorphs = c.U32();
        const uint32_t numVerts = c.U32();
        (void)c.U8(); // relativeTargets
        if (!c.ok || numMorphs > 1024u || numVerts > kMaxVertices)
            return Fail(error, "invalid NiMorphData header");
        for (uint32_t mi = 0; mi < numMorphs; ++mi) {
            if (h.version >= 0x0A01006Au) {
                std::string frameName;
                if (!ReadNifString(c, h, frameName, error))
                    return Fail(error, "truncated NiMorphData frameName");
            }
            // In Gamebryo 10.2.0.0 bs=11+ (mud crbeye l00.nif), morph keys live in NiGeomMorpherController::interpolators[].
            // Earlier 10.1.0.x and 10.2.0.0 bs<=10 (goblin/head.nif, bs=9) still include the key count u32.
            if (h.version < kNifVersion10200 || (h.version == kNifVersion10200 && h.bsVersion <= 10u)) {
                const uint32_t nk = c.U32();
                if (!c.ok || nk > 100000u)
                    return Fail(error, "invalid NiMorphData key count");
                if (nk > 0u) {
                    const uint32_t interp = c.U32();
                    if (!c.ok || interp < 1u || interp > 5u)
                        return Fail(error, "unsupported NiMorphData interpolation " + std::to_string(interp));
                    const size_t keySize = (interp == 2u) ? 16u : (interp == 3u) ? 20u : 8u;
                    if (!c.Skip(size_t(nk) * keySize))
                        return Fail(error, "truncated NiMorphData keys");
                }
            }
            if (!c.Skip(size_t(numVerts) * 12u))
                return Fail(error, "truncated NiMorphData vertices");
        }
        return true;
    }
    if (type == "NiCamera") {
        // NiAVObject base + unknownShort(2) + frustum(24) + useOrtho(1) + viewport(16) + lodAdjust(4) + scene(4) + numScreenPolygons(4) + numScreenTextures(4) = 59B
        NodeHeader node;
        if (!ReadObjectPrefix(c, h, node, error) || !c.Skip(59u))
            return Fail(error, "truncated NiCamera");
        return true;
    }
    if (type == "NiParticleSystem" || type == "NiMeshParticleSystem") {
        NodeHeader node;
        if (!ReadObjectPrefix(c, h, node, error))
            return false;
        // dataRef(4) + skinInstance(4) + hasShader(1)
        if (!c.Skip(8u))
            return Fail(error, "truncated " + type + " refs");
        const uint8_t hasShader = c.U8();
        if (!c.ok)
            return Fail(error, "truncated " + type + " hasShader");
        std::string shaderName;
        if (hasShader != 0u) {
            if (!ReadNifString(c, h, shaderName, error) || !c.Skip(4u))
                return Fail(error, "truncated " + type + " shader");
        }
        // worldSpace(1) + numModifiers(4) + modifiers[]
        (void)c.U8();
        const uint32_t numMods = c.U32();
        if (!c.ok || numMods > 4096u || !c.Skip(size_t(numMods) * 4u))
            return Fail(error, "truncated " + type + " modifiers");
        if (emitters != nullptr) {
            // Profile selection from the node/shader naming; emitter position uses the node
            // origin converted to engine metres (shortcut: controller-driven offsets are not
            // evaluated; upgrade when full NiPSys emitter controller parsing lands).
            NifParticleEmitter emitter;
            emitter.position = {node.translation[0] * 0.01f, node.translation[2] * 0.01f,
                                -node.translation[1] * 0.01f};
            emitter.scale = std::isfinite(node.scale) && node.scale > 0.0f ? node.scale : 1.0f;
            std::string profile = node.name + " " + shaderName;
            for (char &ch : profile) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (profile.find("smoke") != std::string::npos || profile.find("steam") != std::string::npos ||
                profile.find("fog") != std::string::npos || profile.find("mist") != std::string::npos ||
                profile.find("dust") != std::string::npos)
                emitter.style = 1;
            else if (profile.find("spark") != std::string::npos || profile.find("ember") != std::string::npos ||
                     profile.find("glow") != std::string::npos || profile.find("magic") != std::string::npos)
                emitter.style = 2;
            else
                emitter.style = 0;
            emitters->push_back(emitter);
        }
        // Oblivion 20.0.0.4 NiMeshParticleSystem (rainheavy.nif) ends right after modifiers[].
        return true;
    }
    if (type == "NiPSysData" || type == "NiMeshPSysData") {
        // NiGeometryData base: groupId arrived in 10.1.0.114 (absent in 10.1.0.106 arwelkydclusterfx01.nif).
        if (h.version >= kNifVersionGeometryGroupId)
            (void)c.U32(); // groupId
        const uint16_t nv = c.U16();
        if (!c.ok)
            return Fail(error, "truncated " + type + " header");
        (void)c.U8(); // keepFlags
        (void)c.U8(); // compressFlags
        const uint8_t hasVerts = c.U8();
        if (hasVerts != 0u && !c.Skip(size_t(nv) * 12u))
            return Fail(error, "truncated " + type + " vertices");
        const uint16_t dataFlags = c.U16();
        const uint8_t hasNormals = c.U8();
        if (hasNormals != 0u && !c.Skip(size_t(nv) * 12u))
            return Fail(error, "truncated " + type + " normals");
        if (!c.Skip(16u)) // center(12) + radius(4)
            return Fail(error, "truncated " + type + " bounds");
        const uint8_t hasColors = c.U8();
        if (hasColors != 0u && !c.Skip(size_t(nv) * 16u))
            return Fail(error, "truncated " + type + " colors");
        const uint32_t numUvSets = dataFlags & 0x3Fu;
        if (numUvSets > 0u && !c.Skip(size_t(numUvSets) * size_t(nv) * 8u))
            return Fail(error, "truncated " + type + " UVs");
        if (!c.Skip(h.version >= 0x14000004u ? 6u : 2u)) // consistencyFlags(2) [+ additionalDataRef(4) in 20.0.0.4+]
            return Fail(error, "truncated " + type + " tail");
        // NiParticlesData / NiRotatingParticlesData
        const uint8_t hasRadii = c.U8();
        if (hasRadii != 0u && !c.Skip(size_t(nv) * 4u))
            return Fail(error, "truncated " + type + " radii");
        (void)c.U16(); // numActive
        const uint8_t hasSizes = c.U8();
        if (hasSizes != 0u && !c.Skip(size_t(nv) * 4u))
            return Fail(error, "truncated " + type + " sizes");
        const uint8_t hasRotations = c.U8();
        if (hasRotations != 0u && !c.Skip(size_t(nv) * 16u))
            return Fail(error, "truncated " + type + " rotations");
        if (h.version <= kNifVersion10200) {
            // Gamebryo 10.1.0.x & 10.2.0.0 (verified on argreatwelkydstoneitem01.nif & arwelkydclusterfx01.nif):
            // no additionalDataRef(4), no hasRotAngles/hasRotAxes/hasRotationSpeeds, 40B NiParticleInfo.
            if (!c.Skip(size_t(nv) * 40u + 4u)) // particleDesc[nv*40] + numAddedParticles(2) + addedParticlesBase(2)
                return Fail(error, "truncated " + type + " 10.2 particle desc");
        } else {
            const uint8_t hasRotAngles = c.U8();
            if (hasRotAngles != 0u && !c.Skip(size_t(nv) * 4u))
                return Fail(error, "truncated " + type + " rotAngles");
            const uint8_t hasRotAxes = c.U8();
            if (hasRotAxes != 0u && !c.Skip(size_t(nv) * 12u))
                return Fail(error, "truncated " + type + " rotAxes");
            // NiPSysData (Oblivion 20.0.0.4, uv=10 or 11): unconditional particleDesc (nv * 28B = NiParticleInfo)
            // followed by hasRotationSpeeds(1) [+ nv * 4B], numAddedParticles(2), addedParticlesBase(2).
            if (h.version >= 0x0A020000u && h.version <= 0x14000004u) {
                if (!c.Skip(size_t(nv) * 28u))
                    return Fail(error, "truncated " + type + " particle desc");
                const uint8_t hasRotSpeeds = c.U8();
                if (hasRotSpeeds != 0u && !c.Skip(size_t(nv) * 4u))
                    return Fail(error, "truncated " + type + " rotation speeds");
                if (!c.Skip(4u)) // numAddedParticles(2) + addedParticlesBase(2)
                    return Fail(error, "truncated " + type + " added base");
            } else {
                const uint8_t hasDesc = c.U8();
                if (hasDesc != 0u && !c.Skip(size_t(nv) * 60u))
                    return Fail(error, "truncated " + type + " particle desc");
                if (!c.Skip(4u)) // numAddedParticles(2) + addedParticlesBase(2)
                    return Fail(error, "truncated " + type + " added base");
            }
        }
        if (type == "NiMeshPSysData") {
            if (!c.Skip(5u)) // defaultPoolSize(4) + fillPoolsOnLoad(1)
                return Fail(error, "truncated NiMeshPSysData pool");
            const uint32_t ng = c.U32();
            if (!c.ok || ng > 4096u || !c.Skip(size_t(ng) * 4u))
                return Fail(error, "truncated NiMeshPSysData gens");
            if (!c.Skip(4u)) // nodeGroupsRef
                return Fail(error, "truncated NiMeshPSysData nodeGroups");
        }
        return true;
    }
    if (type == "NiPSysUpdateCtlr") {
        if (!c.Skip(26u))
            return Fail(error, "truncated NiPSysUpdateCtlr");
        return true;
    }
    if (type == "NiPSysEmitterCtlr") {
        std::string modName;
        // Pre-10.2 (arwelkydclusterfx01.nif): +1B controller byte before interpolator -> 31B.
        const size_t hdr = (h.version < kNifVersion10200) ? 31u : 30u;
        if (!c.Skip(hdr) || !ReadNifString(c, h, modName, error) || !c.Skip(4u))
            return Fail(error, "truncated NiPSysEmitterCtlr");
        return true;
    }
    if (type == "NiPSysResetOnLoopCtlr") {
        // Verified on blackwoodpump01.nif: NiTimeController(26B) only, no modifier name.
        if (!c.Skip(26u))
            return Fail(error, "truncated NiPSysResetOnLoopCtlr");
        return true;
    }
    if (type == "NiPSysModifierActiveCtlr" || type == "NiPSysEmitterSpeedCtlr" ||
        type == "NiPSysGravityStrengthCtlr" || type == "NiPSysEmitterInitialRadiusCtlr" ||
        type == "NiPSysEmitterLifeSpanCtlr" || type == "NiPSysEmitterDeclinationCtlr") {
        std::string modName;
        if (!c.Skip(30u) || !ReadNifString(c, h, modName, error))
            return Fail(error, "truncated " + type);
        return true;
    }
    auto skipPsysMod = [&]() -> bool {
        std::string name;
        return ReadNifString(c, h, name, error) && c.Skip(9u); // order(4) + target(4) + active(1)
    };
    if (type == "NiPSysAgeDeathModifier") {
        if (!skipPsysMod() || !c.Skip(5u))
            return Fail(error, "truncated NiPSysAgeDeathModifier");
        return true;
    }
    if (type == "NiPSysSpawnModifier") {
        if (!skipPsysMod() || !c.Skip(26u))
            return Fail(error, "truncated NiPSysSpawnModifier");
        return true;
    }
    if (type == "NiPSysMeshUpdateModifier") {
        if (!skipPsysMod())
            return Fail(error, "truncated " + type);
        const uint32_t nm = c.U32();
        if (!c.ok || nm > 4096u || !c.Skip(size_t(nm) * 4u))
            return Fail(error, "truncated NiPSysMeshUpdateModifier meshes");
        return true;
    }
    if (type == "NiPSysPositionModifier") {
        if (!skipPsysMod())
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiPSysBoundUpdateModifier") {
        if (!skipPsysMod() || !c.Skip(2u))
            return Fail(error, "truncated NiPSysBoundUpdateModifier");
        return true;
    }
    if (type == "NiPSysColorModifier" || type == "NiPSysColliderManager" ||
        type == "BSParentVelocityModifier") {
        if (!skipPsysMod() || !c.Skip(4u))
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiPSysGrowFadeModifier") {
        if (!skipPsysMod() || !c.Skip(12u))
            return Fail(error, "truncated NiPSysGrowFadeModifier");
        return true;
    }
    if (type == "NiPSysRotationModifier") {
        if (!skipPsysMod() || !c.Skip(30u))
            return Fail(error, "truncated NiPSysRotationModifier");
        return true;
    }
    if (type == "NiPSysGravityModifier") {
        if (!skipPsysMod() || !c.Skip(36u))
            return Fail(error, "truncated NiPSysGravityModifier");
        return true;
    }
    if (type == "NiPSysDragModifier") {
        if (!skipPsysMod() || !c.Skip(28u))
            return Fail(error, "truncated NiPSysDragModifier");
        return true;
    }
    if (type == "NiPSysBombModifier") {
        if (!skipPsysMod() || !c.Skip(32u))
            return Fail(error, "truncated NiPSysBombModifier");
        return true;
    }
    if (type == "NiPSysBoxEmitter" || type == "NiPSysSphereEmitter" ||
        type == "NiPSysCylinderEmitter" || type == "BSPSysArrayEmitter") {
        const size_t extra = (type == "NiPSysBoxEmitter") ? 12u
                           : (type == "NiPSysCylinderEmitter") ? 8u
                           : (type == "NiPSysSphereEmitter") ? 4u : 0u;
        const size_t baseEmit = (h.version <= kNifVersion10200) ? 56u : 60u;
        if (!skipPsysMod() || !c.Skip(baseEmit + extra)) // NiPSysEmitter + emitterObject + volume
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiPSysMeshEmitter") {
        const size_t base = (h.version <= kNifVersion10200) ? 52u : 56u;
        if (!skipPsysMod() || !c.Skip(base))
            return Fail(error, "truncated NiPSysMeshEmitter header");
        const uint32_t nm = c.U32();
        if (!c.ok || nm > 4096u || !c.Skip(size_t(nm) * 4u + 20u))
            return Fail(error, "truncated NiPSysMeshEmitter meshes");
        return true;
    }
    if (type == "NiPSysPlanarCollider") {
        // bounce(4) + spawn(1) + die(1) + spawnMod(4) + parent(4) + next(4) + colliderObj(4) + w(4) + h(4) + xAxis(12) + yAxis(12) = 54B
        if (!c.Skip(54u))
            return Fail(error, "truncated NiPSysPlanarCollider");
        return true;
    }
    if (type == "NiBoolTimelineInterpolator") {
        // Same 5B layout as NiBoolInterpolator: value(1B) + dataRef(4B).
        if (!c.Skip(5u))
            return Fail(error, "truncated NiBoolTimelineInterpolator");
        return true;
    }
    if (type == "NiPathInterpolator") {
        // flags(2) + bankDir(4) + maxBankAngle(4) + smoothing(4) + followAxis(2) + pathData(4) + percentData(4) = 24B
        if (!c.Skip(24u))
            return Fail(error, "truncated NiPathInterpolator");
        return true;
    }
    if (type == "NiTextureTransformController") {
        // NiTimeController(26) + interpolator(4) + shaderMap(1) + textureSlot(4) + operation(4) = 39B
        if (!c.Skip(39u))
            return Fail(error, "truncated NiTextureTransformController");
        return true;
    }
    if (type == "NiFlipController") {
        // NiTimeController(26) [+ pre-10.2 unk(1)] + interpolator(4) + textureSlot(4) + numSources(4) + sources[]
        const size_t hdr = (h.version < kNifVersion10200) ? 35u : 34u;
        if (!c.Skip(hdr))
            return Fail(error, "truncated NiFlipController header");
        const uint32_t numSources = c.U32();
        if (!c.ok || numSources > 4096u || !c.Skip(size_t(numSources) * 4u))
            return Fail(error, "truncated NiFlipController sources");
        return true;
    }
    if (type == "bhkPrismaticConstraint") {
        const uint32_t ne = c.U32();
        // entityRefs(4*ne) + priority(4) + 8*Vector4(128) + minDist(4) + maxDist(4) + friction(4) = 140B
        if (!c.ok || ne > 64u || !c.Skip(size_t(ne) * 4u + 4u + 140u))
            return Fail(error, "truncated bhkPrismaticConstraint");
        return true;
    }
    if (type == "bhkHingeConstraint") {
        const uint32_t ne = c.U32();
        // entityRefs(4*ne) + priority(4) + 5*Vector4(80B) (binary-verified on blades/m/greaves_gnd.nif)
        if (!c.ok || ne > 64u || !c.Skip(size_t(ne) * 4u + 4u + 80u))
            return Fail(error, "truncated bhkHingeConstraint");
        return true;
    }
    if (type == "bhkStiffSpringConstraint") {
        const uint32_t ne = c.U32();
        // entityRefs(4*ne) + priority(4) + pivotA(16) + pivotB(16) + length(4) = 36B
        if (!c.ok || ne > 64u || !c.Skip(size_t(ne) * 4u + 4u + 36u))
            return Fail(error, "truncated bhkStiffSpringConstraint");
        return true;
    }
    if (type == "bhkMeshShape") {
        // Legacy 10.0.1.x bhkMeshShape (ungrdltraphingedoor.nif):
        //   4B zero block prefix is already stripped by header loop;
        //   material(4) + radius(4) + unused(8) + scale(16) = 32B
        //   numUnknowns(4) + numUnknowns * 12B + unknowns(12) + numStripsData(4) + refs[]
        if (!c.Skip(32u))
            return Fail(error, "truncated bhkMeshShape header");
        const uint32_t numUnknowns = c.U32();
        if (!c.ok || numUnknowns > 4096u || !c.Skip(size_t(numUnknowns) * 12u))
            return Fail(error, "truncated bhkMeshShape unknowns");
        if (!c.Skip(12u))
            return Fail(error, "truncated bhkMeshShape tail");
        const uint32_t nsd = c.U32();
        if (!c.ok || nsd > 4096u || !c.Skip(size_t(nsd) * 4u))
            return Fail(error, "truncated bhkMeshShape refs");
        return true;
    }
    if (type == "NiBoolInterpolator") {
        if (!c.Skip(5u))
            return Fail(error, "truncated NiBoolInterpolator");
        return true;
    }
    if (type == "NiPoint3Interpolator") {
        if (!c.Skip(16u))
            return Fail(error, "truncated NiPoint3Interpolator");
        return true;
    }
    if (type == "NiFloatData")
        return skipLegacyKeyGroupF32("NiFloatData");
    if (type == "NiPosData")
        return skipLegacyKeyGroupVec3("NiPosData");
    if (type == "NiColorData") {
        const uint32_t nk = c.U32();
        if (!c.ok || nk > 100000u)
            return Fail(error, "invalid NiColorData key count");
        if (nk == 0u)
            return true;
        const uint32_t interp = c.U32();
        if (!c.ok || interp < 1u || interp > 5u)
            return Fail(error, "unsupported NiColorData interpolation " + std::to_string(interp));
        const size_t keySize = (interp == 2u) ? 52u : (interp == 3u) ? 32u : 20u;
        if (!c.Skip(size_t(nk) * keySize))
            return Fail(error, "truncated NiColorData keys");
        return true;
    }
    if (type == "NiBoolData") {
        const uint32_t nk = c.U32();
        if (!c.ok || nk > 100000u)
            return Fail(error, "invalid NiBoolData key count");
        if (nk == 0u)
            return true;
        const uint32_t interp = c.U32();
        if (!c.ok || interp < 1u || interp > 5u)
            return Fail(error, "unsupported NiBoolData interpolation " + std::to_string(interp));
        if (!c.Skip(size_t(nk) * 5u))
            return Fail(error, "truncated NiBoolData keys");
        return true;
    }
    if (type == "NiBSBoneLODController") {
        // NiTimeController(26B) + lod(4B) + numLods(4B) + numNodeGroups(4B) + nodeGroups[]
        if (!c.Skip(26u + 8u))
            return Fail(error, "truncated NiBSBoneLODController header");
        const uint32_t numGroups = c.U32();
        if (!c.ok || numGroups > 4096u)
            return Fail(error, "invalid NiBSBoneLODController group count");
        for (uint32_t g = 0; g < numGroups; ++g) {
            const uint32_t gn = c.U32();
            if (!c.ok || gn > 4096u || !c.Skip(size_t(gn) * 4u))
                return Fail(error, "truncated NiBSBoneLODController node group");
        }
        return true;
    }
    if (type == "bhkBlendController") {
        // NiTimeController(26B) + unknownInt(4B)
        if (!c.Skip(30u))
            return Fail(error, "truncated bhkBlendController");
        return true;
    }
    if (type == "bhkBlendCollisionObject") {
        // 20.0.0.x: bhkCollisionObject(10B) + heirGain(4B) + velGain(4B) = 18B.
        // 10.2.0.0 (boxtest/skeleton.nif): extra 8B -> 26B.
        const size_t sz = (h.version <= kNifVersion10200) ? 26u : 18u;
        if (!c.Skip(sz))
            return Fail(error, "truncated bhkBlendCollisionObject");
        return true;
    }
    if (type == "bhkMalleableConstraint") {
        // type(4B) + entityA(4B) + entityB(4B) + priority(4B) + subType(4B) + innerHdr(12B) + desc + tau(4B) + damping(4B)
        const uint32_t ctype = c.U32();
        if (!c.Skip(12u)) // entityA, entityB, priority
            return Fail(error, "truncated bhkMalleableConstraint header");
        const uint32_t subType = c.U32();
        if (!c.ok || !c.Skip(16u))
            return Fail(error, "truncated bhkMalleableConstraint inner header");
        const uint32_t effType = (subType == 2u || subType == 7u) ? subType : ctype;
        if (effType == 2u) {
            // Verified on lich/skeleton.nif blk[22]: 4 + 32 + 124 + 8 = 168B.
            if (!c.Skip(124u + 8u))
                return Fail(error, "truncated bhkMalleableConstraint limited hinge");
            return true;
        }
        if (effType == 7u) {
            // Verified on lich/skeleton.nif blk[79]: 4 + 32 + 120 + 8 = 164B.
            if (!c.Skip(120u + 8u))
                return Fail(error, "truncated bhkMalleableConstraint ragdoll");
            return true;
        }
        return Fail(error, "unsupported bhkMalleableConstraint type " + std::to_string(ctype));
    }
    if (type == "NiDirectionalLight" || type == "NiAmbientLight") {
        NodeHeader lightNode;
        if (!ReadObjectPrefix(c, h, lightNode, error))
            return false;
        if (h.version <= 0x0A000102u) {
            // NetImmerse 10.0.1.x (earshuman.nif): NiLight(40B) only (no switchState / affectedNodes).
            if (!c.Skip(40u))
                return Fail(error, "truncated " + type + " light fields");
            return true;
        }
        if (h.version == 0x0A010065u) {
            // Gamebryo 10.1.0.101 (vine01.nif): no switchState byte before affectedNodes.
            const uint32_t numAffected = c.U32();
            if (!c.ok || numAffected > 100000u || !c.Skip(size_t(numAffected) * 4u) || !c.Skip(40u))
                return Fail(error, "truncated " + type + " 10.1.0.101 light fields");
            return true;
        }
        // NiDynamicEffect: switchState(u8) + numAffectedNodes(u32) + refs + NiLight(40B)
        (void)c.U8();
        const uint32_t numAffected = c.U32();
        if (!c.ok || numAffected > 100000u || !c.Skip(size_t(numAffected) * 4u))
            return Fail(error, "truncated " + type + " affected nodes");
        // dimmer(4) + ambient(12) + diffuse(12) + specular(12) = 40B
        if (!c.Skip(40u))
            return Fail(error, "truncated " + type + " light fields");
        return true;
    }
    if (type == "bhkConvexSweepShape") {
        // shape(4) + unknown(4) + material(4) + radius(4) + unused(12) = 28B (binary-verified on HandScythe01.NIF)
        if (!c.Skip(28u))
            return Fail(error, "truncated bhkConvexSweepShape");
        return true;
    }
    if (type == "bhkMultiSphereShape") {
        // bhkSphereRepShape: material(4) + radius(4) + unknownFloats(8) + numSpheres(4) + spheres[numSpheres * 16]
        if (!c.Skip(16u))
            return Fail(error, "truncated bhkMultiSphereShape header");
        const uint32_t numSpheres = c.U32();
        if (!c.ok || numSpheres > 4096u || !c.Skip(size_t(numSpheres) * 16u))
            return Fail(error, "truncated bhkMultiSphereShape spheres");
        return true;
    }
    if (type == "NiMaterialColorController") {
        // NiTimeController(26B) [+ pre-10.2 unk(1B)] + interpolator(4B) + targetColor(2B)
        const size_t sz = (h.version < kNifVersion10200) ? 33u : 32u;
        if (!c.Skip(sz))
            return Fail(error, "truncated NiMaterialColorController");
        return true;
    }
    if (type == "NiAlphaController" || type == "NiVisController" || type == "NiLightColorController") {
        // NiTimeController(26B) + interpolator(4B)
        if (!c.Skip(30u))
            return Fail(error, "truncated " + type);
        return true;
    }
    if (type == "NiBlendPoint3Interpolator" || type == "NiBlendFloatInterpolator" ||
        type == "NiBlendBoolInterpolator" || type == "NiBlendTransformInterpolator") {
        // Gamebryo 20.0.0.4 (10.2+) NiBlendInterpolator:
        // flags(u8) + arraySize(u8) + weightThreshold(f32) = 6B
        // If !(flags & 0x01) (not MANAGER_CONTROLLED): arrayGrowBy(u8) + interpCount(u8) + singleIndex(u8)
        // + highPriority(u8) + nextHighPriority(u8) + singleTime(f32) + highWeightsSum(f32)
        // + nextHighWeightsSum(f32) + highEaseSpinner(f32) + InterpArrayItem[arraySize] (each 18B).
        const uint8_t flags = (h.version < kNifVersion10200) ? 0u : c.U8();
        const uint8_t arraySize = (h.version < kNifVersion10200) ? static_cast<uint8_t>(c.U16()) : c.U8();
        if (!c.ok || !c.Skip(4u)) // arrayGrowBy/weightThreshold
            return Fail(error, "truncated " + type + " header");
        if ((flags & 0x01u) == 0u) {
            if (!c.Skip((h.version < kNifVersion10200) ? 20u : 21u))
                return Fail(error, "truncated " + type + " non-managed header");
            if (!c.Skip(size_t(arraySize) * 18u))
                return Fail(error, "truncated " + type + " items");
        }
        if (type == "NiBlendPoint3Interpolator") {
            if (!c.Skip(12u))
                return Fail(error, "truncated NiBlendPoint3Interpolator value");
        } else if (type == "NiBlendFloatInterpolator") {
            if (!c.Skip(4u))
                return Fail(error, "truncated NiBlendFloatInterpolator value");
        } else if (type == "NiBlendBoolInterpolator") {
            if (!c.Skip(1u))
                return Fail(error, "truncated NiBlendBoolInterpolator value");
        } else if (type == "NiBlendTransformInterpolator" && h.version < kNifVersion10200) {
            // Pre-10.2 stores inline NiQuatTransform value (32B) + 3B tail (total 97B with 20B hdr + 36B items).
            if (!c.Skip(35u))
                return Fail(error, "truncated NiBlendTransformInterpolator value");
        }
        return true;
    }
    return Fail(error, "unsupported legacy NIF block type '" + type + "'");
}

bool ParseAlphaProperty(const Header &h, int32_t alphaRef, bool &hasAlpha, uint16_t &flags, uint8_t &threshold,
                        std::string &error)
{
    hasAlpha = false;
    flags = 0;
    threshold = 0;
    if (alphaRef < 0 || static_cast<size_t>(alphaRef) >= h.blocks.size())
        return true;
    const Block &block = h.blocks[static_cast<size_t>(alphaRef)];
    if (block.type != "NiAlphaProperty") {
        if (h.bsVersion >= kNifBsVersionSkyrimSe) {
            error.clear();
            return true;
        }
        return Fail(error, "shape references " + block.type + " instead of NiAlphaProperty");
    }
    Cursor c(block.data, block.size);
    if (!SkipObjectNetPrefix(c, h, error)) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe) {
            error.clear();
            return true;
        }
        return false;
    }
    flags = c.U16();
    threshold = c.U8();
    if (!c.ok) {
        if (h.bsVersion >= kNifBsVersionSkyrimSe) {
            error.clear();
            return true;
        }
        return Fail(error, "truncated NiAlphaProperty");
    }
    hasAlpha = true;
    return true;
}

bool ParseFo4SkinInstance(const Header &h, int32_t skinRef, NifSkinInfo &out, std::string &error)
{
    out = NifSkinInfo{};
    if (skinRef < 0 || static_cast<size_t>(skinRef) >= h.blocks.size())
        return Fail(error, "FO4 skin reference out of range");
    const Block &skin = h.blocks[static_cast<size_t>(skinRef)];
    if (skin.type != "BSSkin::Instance")
        return Fail(error, "FO4 shape references " + skin.type + " instead of BSSkin::Instance");
    Cursor sc(skin.data, skin.size);
    out.skeletonRoot = sc.I32();
    out.boneDataRef = sc.I32();
    const uint32_t numBones = sc.U32();
    if (!sc.ok)
        return Fail(error, "truncated BSSkin::Instance header");
    if (numBones > 4096u || !sc.Has(size_t(numBones) * 4u))
        return Fail(error, "BSSkin::Instance bone array is out of range");
    out.boneRefs.resize(numBones);
    out.boneNames.resize(numBones);
    for (uint32_t i = 0; i < numBones; ++i) {
        const int32_t ref = sc.I32();
        out.boneRefs[i] = ref;
        if (ref >= 0 && static_cast<size_t>(ref) < h.blocks.size()) {
            const Block &nb = h.blocks[static_cast<size_t>(ref)];
            if (IsNifNodeType(nb.type)) {
                Cursor nc(nb.data, nb.size);
                NodeHeader nh;
                std::string ignored;
                if (ReadObjectPrefix(nc, h, nh, ignored))
                    out.boneNames[i] = nh.name;
            }
        }
    }
    if (sc.Has(4u)) {
        const uint32_t numScales = sc.U32();
        if (!sc.ok || numScales > 4096u)
            return Fail(error, "BSSkin::Instance bone scale count is invalid");
        if (numScales > 0u) {
            if (!sc.Has(size_t(numScales) * 12u))
                return Fail(error, "truncated BSSkin::Instance bone scales");
            out.boneScales.resize(numScales);
            for (uint32_t i = 0; i < numScales; ++i) {
                const float sx = sc.F32();
                const float sy = sc.F32();
                const float sz = sc.F32();
                if (!Finite(sx) || !Finite(sy) || !Finite(sz))
                    return Fail(error, "BSSkin::Instance contains a non-finite bone scale");
                out.boneScales[i] = Vec3{sx, sy, sz};
            }
        }
    }
    if (out.boneDataRef >= 0) {
        if (static_cast<size_t>(out.boneDataRef) >= h.blocks.size())
            return Fail(error, "BSSkin::BoneData reference out of range");
        const Block &bd = h.blocks[static_cast<size_t>(out.boneDataRef)];
        if (bd.type != "BSSkin::BoneData")
            return Fail(error, "BSSkin::Instance references " + bd.type + " instead of BSSkin::BoneData");
        Cursor dc(bd.data, bd.size);
        const uint32_t dataBones = dc.U32();
        if (!dc.ok)
            return Fail(error, "truncated BSSkin::BoneData header");
        if (dataBones > 4096u || !dc.Has(size_t(dataBones) * 68u))
            return Fail(error, "truncated BSSkin::BoneData entries");
        out.boneData.resize(dataBones);
        for (uint32_t i = 0; i < dataBones; ++i) {
            NifBoneTransform &bt = out.boneData[i];
            bt.boundCenter.x = dc.F32();
            bt.boundCenter.y = dc.F32();
            bt.boundCenter.z = dc.F32();
            bt.boundRadius = dc.F32();
            for (size_t k = 0; k < 9u; ++k)
                bt.rotation[k] = dc.F32();
            bt.translation.x = dc.F32();
            bt.translation.y = dc.F32();
            bt.translation.z = dc.F32();
            bt.scale = dc.F32();
            if (!dc.ok || !Finite(bt.boundCenter.x) || !Finite(bt.boundCenter.y) || !Finite(bt.boundCenter.z) ||
                !Finite(bt.boundRadius) || !Finite(bt.translation.x) || !Finite(bt.translation.y) ||
                !Finite(bt.translation.z) || !Finite(bt.scale)) {
                return Fail(error, "BSSkin::BoneData contains invalid or non-finite values");
            }
            for (float r : bt.rotation) {
                if (!Finite(r))
                    return Fail(error, "BSSkin::BoneData contains a non-finite rotation entry");
            }
        }
        out.hasSkinData = true;
    }
    return true;
}

bool ParseSseTriShape(BuildContext &ctx, uint32_t blockIndex, const Xform &parent, std::string &error)
{
    const Block &block = ctx.h.blocks[blockIndex];
    Cursor c(block.data, block.size);
    NodeHeader shape;
    if (!ReadObjectPrefix(c, ctx.h, shape, error))
        return false;
    if (!c.Skip(16))
        return Fail(error, "truncated " + block.type + " bounding sphere");
    const int32_t skinRef = c.I32();
    const int32_t shaderRef = c.I32();
    const int32_t alphaRef = c.I32();
    const uint64_t desc = c.U64();
    uint32_t numTriangles = 0;
    if (ctx.h.bsVersion >= kNifBsVersionFallout4)
        numTriangles = c.U32();
    else
        numTriangles = c.U16();
    const uint16_t numVertices = c.U16();
    const uint32_t dataSize = c.U32();
    if (!c.ok)
        return Fail(error, "truncated " + block.type + " header");
    if (numVertices > kMaxVertices || numTriangles > kMaxTriangles)
        return Fail(error, block.type + " vertex/triangle count out of range");
    {
        bool hasAlpha = false;
        uint16_t alphaFlags = 0;
        uint8_t alphaThreshold = 0;
        if (!ParseAlphaProperty(ctx.h, alphaRef, hasAlpha, alphaFlags, alphaThreshold, error))
            return false;
        shape.alphaBlend = hasAlpha && (alphaFlags & 0x0001u) != 0;
        shape.alphaSrcBlend = hasAlpha ? uint8_t((alphaFlags >> 1) & 0xFu) : 6u;
        shape.alphaDstBlend = hasAlpha ? uint8_t((alphaFlags >> 5) & 0xFu) : 7u;
        shape.alphaTest = hasAlpha && (alphaFlags & 0x0200u) != 0 && ((alphaFlags >> 10) & 0x7u) != 0;
        shape.alphaThreshold = float(alphaThreshold) / 255.0f;
    }

    ParsedShapeData data;
    if (dataSize == 0 && skinRef < 0) {
        // FO4 particle mesh-emitter BSTriShape blocks store vertices externally in BSPositionData.
        ctx.state[blockIndex] = 2;
        return true;
    }
    if (dataSize == 0 && skinRef >= 0) {
        if (ctx.h.bsVersion >= kNifBsVersionFallout4 && static_cast<size_t>(skinRef) < ctx.h.blocks.size() &&
            ctx.h.blocks[static_cast<size_t>(skinRef)].type == "BSSkin::Instance") {
            return Fail(error, block.type + " '" + shape.name + "': FO4 BSSkin::Instance shape has no inline vertex buffer");
        }
        // BSDynamicTriShape / skinned shape with no inline buffer: geometry lives in NiSkinPartition.
        std::vector<float> dynamicPositions;
        if (block.type == "BSDynamicTriShape") {
            // bsVersion 100 BSTriShape tail: particle_data_size, then BSDynamicTriShape dynamic_data_size + Vector4 vertices.
            const uint32_t particleSize = c.U32();
            if (!c.ok)
                return Fail(error, "truncated " + block.type + " particle data size");
            if (particleSize != 0)
                return Fail(error, block.type + " particle data is unsupported");
            const uint32_t dynamicSize = c.U32();
            if (!c.ok || dynamicSize % 16u != 0 || !c.Has(dynamicSize))
                return Fail(error, "invalid " + block.type + " dynamic vertex buffer");
            const uint32_t dynamicCount = dynamicSize / 16u;
            if (dynamicCount < numVertices)
                return Fail(error, block.type + " dynamic vertex count mismatch");
            dynamicPositions.resize(size_t(dynamicCount) * 4u);
            for (float &v : dynamicPositions)
                v = c.F32();
            if (!c.ok)
                return Fail(error, "truncated " + block.type + " dynamic vertices");
            for (size_t i = 0; i < size_t(dynamicCount) * 4u; ++i) {
                if (!std::isfinite(dynamicPositions[i]))
                    return Fail(error, block.type + " has a non-finite dynamic vertex");
            }
        }
        if (!ParseSseSkinPartition(ctx, skinRef, data, error, MulXform(parent, LocalXform(shape)),
                                   dynamicPositions.empty() ? nullptr : &dynamicPositions))
            return Fail(error, block.type + " '" + shape.name + "': " + error);
    } else {
        const uint32_t stride = uint32_t(desc & 0xFu) * 4u;
        const uint64_t vertexBytes = uint64_t(numVertices) * stride;
        const uint64_t indexBytes = uint64_t(numTriangles) * 6u;
        if (c.pos > block.size || vertexBytes + indexBytes > uint64_t(block.size) - c.pos)
            return Fail(error, "truncated " + block.type + " vertex/index data");
        if (uint64_t(dataSize) < vertexBytes + indexBytes)
            return Fail(error, block.type + " data size is smaller than vertex/index data");
        if (!ParseSseVertexData(block.data + c.pos, size_t(vertexBytes), desc, stride, numVertices, data, block.type.c_str(),
                                error, ctx.h.bsVersion))
            return false;
        const uint8_t *indexBase = block.data + c.pos + vertexBytes;
        data.triangleCount = numTriangles;
        data.indices.resize(size_t(numTriangles) * 3u);
        for (size_t t = 0; t < data.indices.size(); ++t) {
            uint16_t idx = 0;
            std::memcpy(&idx, indexBase + t * 2u, 2);
            if (idx >= numVertices)
                return Fail(error, block.type + " triangle index out of range");
            data.indices[t] = idx;
        }
    }
    if (ctx.h.bsVersion >= kNifBsVersionFallout4 && skinRef >= 0) {
        if (static_cast<size_t>(skinRef) >= ctx.h.blocks.size())
            return Fail(error, block.type + " '" + shape.name + "': FO4 skin reference out of range");
        if (ctx.h.blocks[static_cast<size_t>(skinRef)].type == "BSSkin::Instance") {
            if (!ParseFo4SkinInstance(ctx.h, skinRef, data.skinInfo, error))
                return Fail(error, block.type + " '" + shape.name + "': " + error);
            data.hasSkinInfo = true;
        }
    }

    std::string diffuse;
    std::string normal;
    std::string envCube;
    std::string envMask;
    std::string materialPath;
    ShaderMeta shaderMeta;
    if (!ParseShaderTexturePath(ctx.h, shaderRef, diffuse, &materialPath, error, &shaderMeta, &normal,
                                &envCube, &envMask))
        return Fail(error, block.type + " '" + shape.name + "': " + error);
    const bool isEnvMap = shaderMeta.valid &&
                          (shaderMeta.shaderType == 16u ||
                           (shaderMeta.shaderType == 1u && (shaderMeta.shaderFlags1 & 0x80u) != 0u));
    const bool isMsn = shaderMeta.valid && (shaderMeta.shaderFlags1 & 0x1000u) != 0u;
    if (!isEnvMap) {
        envCube.clear();
        envMask.clear();
    }
    if (shaderMeta.valid) {
        shape.twoSided = (shaderMeta.shaderFlags2 & 0x10u) != 0u; // SLSF2_Double_Sided
        if ((shaderMeta.shaderFlags2 & 0x20u) == 0u)              // SLSF2_Vertex_Colors unset
            std::fill(data.colors.begin(), data.colors.end(), 1.0f);
    }
    RecordCollisionOwner(ctx, shape.collisionObject, MulXform(parent, LocalXform(shape)));
    if (!AppendParsedShape(ctx, shape, data, diffuse, &materialPath, parent, error, &normal,
                           isEnvMap ? &envCube : nullptr, isEnvMap ? &envMask : nullptr,
                           isEnvMap ? shaderMeta.envMapScale : 0.0f, isMsn))
        return false;
    ctx.state[blockIndex] = 2;
    return true;
}

void ParseExtraDataConnectPoints(const Header &h, const Block &block, NifModel &model)
{
    if (h.version < kNifVersionIndexedStrings)
        return;
    Cursor ec(block.data, block.size);
    ec.I32(); // nameIdx
    const uint32_t numExtra = ec.U32();
    if (!ec.ok || numExtra > 64u)
        return;
    for (uint32_t ei = 0; ei < numExtra; ++ei) {
        const int32_t exRef = ec.I32();
        if (!ec.ok || exRef < 0 || static_cast<size_t>(exRef) >= h.blocks.size())
            continue;
        const Block &exBlock = h.blocks[static_cast<size_t>(exRef)];
        if (exBlock.type != "BSConnectPoint::Parents" && exBlock.type != "BSConnectPoint::Children")
            continue;
        Cursor cp(exBlock.data, exBlock.size);
        cp.I32(); // nameIdx
        const uint32_t count = cp.U32();
        const bool isParent = (exBlock.type == "BSConnectPoint::Parents");
        if (!cp.ok || count > 256u)
            continue;
        for (uint32_t ci = 0; ci < count; ++ci) {
            NifConnectPoint pt;
            pt.isParent = isParent;
            std::string cpErr;
            if (!ReadSizedString(cp, pt.parent, 256u, cpErr) ||
                !ReadSizedString(cp, pt.name, 256u, cpErr))
                break;
            if (isParent) {
                const float qx = cp.F32(), qy = cp.F32(), qz = cp.F32(), qw = cp.F32();
                const float tx = cp.F32(), ty = cp.F32(), tz = cp.F32();
                pt.scale = cp.F32();
                if (!cp.ok)
                    break;
                pt.rotation = EngineQuatFromGame({qx, qy, qz, qw});
                pt.translation = {tx, tz, -ty};
            } else {
                // Children only store a target parent name and string tag.
                cp.U8();
                cp.U32();
            }
            model.connectPoints.push_back(std::move(pt));
        }
    }
}

bool IsEditorMarkerName(const std::string &name)
{
    static constexpr char kPrefix[] = "editormarker";
    constexpr size_t kLen = sizeof(kPrefix) - 1u;
    if (name.size() < kLen)
        return false;
    for (size_t i = 0; i < kLen; ++i) {
        if (std::tolower(static_cast<unsigned char>(name[i])) != kPrefix[i])
            return false;
    }
    return true;
}

bool ParseNodeBlock(BuildContext &ctx, uint32_t blockIndex, const Xform &parent, int depth, std::string &error)
{
    if (depth > 64)
        return Fail(error, "NIF node hierarchy exceeds depth limit");
    if (blockIndex >= ctx.h.blocks.size())
        return Fail(error, "NIF node reference out of range");
    if (ctx.state[blockIndex] == 1)
        return Fail(error, "NIF node hierarchy contains a cycle");
    if (ctx.state[blockIndex] == 2)
        return true;
    const Block &block = ctx.h.blocks[blockIndex];

    if (IsNifNodeType(block.type)) {
        ctx.state[blockIndex] = 1;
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
        if (ctx.h.bsVersion < kNifBsVersionFallout4) {
            const uint32_t numEffects = c.U32();
            if (!c.ok || numEffects > 100000u)
                return Fail(error, "invalid NiNode effect count");
            if (!c.Skip(size_t(numEffects) * 4u))
                return Fail(error, "truncated NiNode effects");
        }
        if (depth > 0 && IsEditorMarkerName(node.name)) {
            ctx.state[blockIndex] = 2;
            return true;
        }
        if (ctx.model.rootName.empty())
            ctx.model.rootName = node.name;
        const Xform world = MulXform(parent, LocalXform(node));
        RecordCollisionOwner(ctx, node.collisionObject, world);
        ParseExtraDataConnectPoints(ctx.h, block, ctx.model);
        for (int32_t child : children) {
            if (child < 0)
                continue;
            if (static_cast<uint32_t>(child) >= ctx.h.blocks.size())
                return Fail(error, "NiNode child reference out of range");
            const std::string &childType = ctx.h.blocks[static_cast<size_t>(child)].type;
            // Non-geometry children (lights, particle helpers, properties) are skipped cleanly.
            if (!IsNifNodeType(childType) && !IsNifShapeType(childType))
                continue;
            if (!ParseNodeBlock(ctx, static_cast<uint32_t>(child), world, depth + 1, error))
                return false;
        }
        ctx.state[blockIndex] = 2;
        return true;
    }

    if (block.type == "NiTriShape" || block.type == "NiTriStrips" || block.type == "BSLODTriShape") {
        ctx.state[blockIndex] = 1;
        Cursor c(block.data, block.size);
        NodeHeader shape;
        if (!ReadObjectPrefix(c, ctx.h, shape, error))
            return false;
        int32_t dataRef = -1, skinRef = -1, shaderRef = -1, alphaRef = -1;
        if (!ReadGeometryHeaderAfterPrefix(c, ctx.h, dataRef, skinRef, shaderRef, alphaRef, error))
            return Fail(error, block.type + " '" + shape.name + "': " + error);
        if (depth > 0 && IsEditorMarkerName(shape.name)) {
            ctx.state[blockIndex] = 2;
            return true;
        }
        (void)skinRef;
        RecordCollisionOwner(ctx, shape.collisionObject, MulXform(parent, LocalXform(shape)));
        if (ctx.h.bsVersion > kNifBsVersionFallout3) {
            bool hasAlpha = false;
            uint16_t alphaFlags = 0;
            uint8_t alphaThreshold = 0;
            if (!ParseAlphaProperty(ctx.h, alphaRef, hasAlpha, alphaFlags, alphaThreshold, error))
                return false;
            shape.alphaBlend = hasAlpha && (alphaFlags & 0x0001u) != 0;
            shape.alphaSrcBlend = hasAlpha ? uint8_t((alphaFlags >> 1) & 0xFu) : 6u;
            shape.alphaDstBlend = hasAlpha ? uint8_t((alphaFlags >> 5) & 0xFu) : 7u;
            shape.alphaTest = hasAlpha && (alphaFlags & 0x0200u) != 0 && ((alphaFlags >> 10) & 0x7u) != 0;
            shape.alphaThreshold = float(alphaThreshold) / 255.0f;
        }
        if (dataRef < 0 || static_cast<size_t>(dataRef) >= ctx.h.blocks.size())
            return Fail(error, block.type + " data reference out of range");
        const Block &dataBlock = ctx.h.blocks[static_cast<size_t>(dataRef)];
        const bool strips = block.type == "NiTriStrips";
        const char *expectedType = strips ? "NiTriStripsData" : "NiTriShapeData";
        if (dataBlock.type != expectedType)
            return Fail(error, block.type + " references " + dataBlock.type + " instead of " + expectedType);

        ParsedShapeData data;
        if (strips) {
            if (!ParseTriStripsData(dataBlock, ctx.h, data, error))
                return Fail(error, block.type + " '" + shape.name + "': " + error);
        } else {
            if (!ParseTriShapeData(dataBlock, ctx.h, data, error))
                return Fail(error, block.type + " '" + shape.name + "': " + error);
        }

        std::string diffuse;
        std::string normal;
        std::string envCube;
        std::string envMask;
        bool isEnvMap = false;
        bool isMsn = false;
        float envMapScale = 0.0f;
        if (ctx.h.bsVersion > kNifBsVersionFallout3) {
            ShaderMeta shaderMeta;
            if (!ParseShaderTexturePath(ctx.h, shaderRef, diffuse, nullptr, error, &shaderMeta, &normal,
                                        &envCube, &envMask))
                return Fail(error, block.type + " '" + shape.name + "': " + error);
            isEnvMap = shaderMeta.valid &&
                       (shaderMeta.shaderType == 16u ||
                        (shaderMeta.shaderType == 1u && (shaderMeta.shaderFlags1 & 0x80u) != 0u));
            isMsn = shaderMeta.valid && (shaderMeta.shaderFlags1 & 0x1000u) != 0u;
            envMapScale = isEnvMap ? shaderMeta.envMapScale : 0.0f;
            if (shaderMeta.valid) {
                shape.twoSided = (shaderMeta.shaderFlags2 & 0x10u) != 0u;
                if ((shaderMeta.shaderFlags2 & 0x20u) == 0u)
                    std::fill(data.colors.begin(), data.colors.end(), 1.0f);
            }
        } else {
            if (!ResolveLegacyShapeAppearance(ctx.h, shape, diffuse, error))
                return Fail(error, block.type + " '" + shape.name + "': " + error);
        }

        if (!AppendParsedShape(ctx, shape, data, diffuse, nullptr, parent, error, &normal,
                               isEnvMap ? &envCube : nullptr, isEnvMap ? &envMask : nullptr, envMapScale, isMsn))
            return false;
        ctx.state[blockIndex] = 2;
        return true;
    }

    if (block.type == "BSGeometry") {
        ctx.state[blockIndex] = 1;
        Cursor c(block.data, block.size);
        NodeHeader shape;
        if (!ReadObjectPrefix(c, ctx.h, shape, error))
            return false;
        (void)parent;
        RecordCollisionOwner(ctx, shape.collisionObject, MulXform(parent, LocalXform(shape)));
        // Starfield BSGeometry: boundingSphere(16) + boundMinMax(24) + skinRef(4) + shaderRef(4) + alphaRef(4)
        if (!c.Skip(40u))
            return Fail(error, "truncated BSGeometry bounds");
        const int32_t skinRef = c.I32();
        const int32_t shaderRef = c.I32();
        const int32_t alphaRef = c.I32();
        if (!c.ok)
            return Fail(error, "truncated BSGeometry refs");
        const uint8_t hasMesh = c.U8();
        if (!c.ok)
            return Fail(error, "truncated BSGeometry mesh flag");
        std::string meshPath;
        std::array<std::string, 3> lodMeshPaths{};
        if (hasMesh != 0) {
            c.U32(); // indicesCount
            c.U32(); // verticesCount
            c.U32(); // meshFlags
            if (!ReadSizedString(c, meshPath, 512u, error))
                return Fail(error, "truncated BSGeometry mesh path: " + error);
        }
        // Starfield BSGeometry carries up to 4 LOD mesh slots (slot 0 primary, slots 1..3 LODs).
        for (size_t slot = 0; slot < 3u && c.Has(1u); ++slot) {
            const uint8_t hasLod = c.U8();
            if (!c.ok || hasLod == 0)
                continue;
            c.U32(); // indicesCount
            c.U32(); // verticesCount
            c.U32(); // meshFlags
            std::string lodPath;
            std::string lodErr;
            if (!c.ok || !ReadSizedString(c, lodPath, 512u, lodErr))
                break;
            lodMeshPaths[slot] = std::move(lodPath);
        }
        std::string diffuse;
        std::string materialPath;
        if (!ParseShaderTexturePath(ctx.h, shaderRef, diffuse, &materialPath, error)) {
            error.clear();
        }
        bool hasAlpha = false;
        uint16_t alphaFlags = 0;
        uint8_t alphaThreshold = 0;
        if (alphaRef >= 0) {
            if (!ParseAlphaProperty(ctx.h, alphaRef, hasAlpha, alphaFlags, alphaThreshold, error))
                error.clear();
        }
        if (meshPath.empty()) {
            for (const std::string &lod : lodMeshPaths) {
                if (!lod.empty()) {
                    meshPath = lod;
                    break;
                }
            }
        }
        if (!meshPath.empty()) {
            const Xform world = MulXform(parent, LocalXform(shape));
            float sx = std::sqrt(world.m[0][0] * world.m[0][0] + world.m[1][0] * world.m[1][0] +
                                 world.m[2][0] * world.m[2][0]);
            float sy = std::sqrt(world.m[0][1] * world.m[0][1] + world.m[1][1] * world.m[1][1] +
                                 world.m[2][1] * world.m[2][1]);
            float sz = std::sqrt(world.m[0][2] * world.m[0][2] + world.m[1][2] * world.m[1][2] +
                                 world.m[2][2] * world.m[2][2]);
            const float det =
                world.m[0][0] * (world.m[1][1] * world.m[2][2] - world.m[1][2] * world.m[2][1]) -
                world.m[0][1] * (world.m[1][0] * world.m[2][2] - world.m[1][2] * world.m[2][0]) +
                world.m[0][2] * (world.m[1][0] * world.m[2][1] - world.m[1][1] * world.m[2][0]);
            if (det < 0.0f)
                sx = -sx;
            const float invSx = std::fabs(sx) > 1.0e-6f ? (1.0f / sx) : 0.0f;
            const float invSy = std::fabs(sy) > 1.0e-6f ? (1.0f / sy) : 0.0f;
            const float invSz = std::fabs(sz) > 1.0e-6f ? (1.0f / sz) : 0.0f;
            const float flatM[9] = {
                invSx != 0.0f ? world.m[0][0] * invSx : 1.0f,
                invSy != 0.0f ? world.m[0][1] * invSy : 0.0f,
                invSz != 0.0f ? world.m[0][2] * invSz : 0.0f,
                invSx != 0.0f ? world.m[1][0] * invSx : 0.0f,
                invSy != 0.0f ? world.m[1][1] * invSy : 1.0f,
                invSz != 0.0f ? world.m[1][2] * invSz : 0.0f,
                invSx != 0.0f ? world.m[2][0] * invSx : 0.0f,
                invSy != 0.0f ? world.m[2][1] * invSy : 0.0f,
                invSz != 0.0f ? world.m[2][2] * invSz : 1.0f,
            };
            NifShape ns;
            ns.name = meshPath;
            ns.lodMeshPaths = std::move(lodMeshPaths);
            ns.diffuseTexture = diffuse;
            ns.materialPath = materialPath;
            ns.alphaBlend = hasAlpha && (alphaFlags & 0x0001u) != 0;
            ns.alphaSrcBlend = hasAlpha ? uint8_t((alphaFlags >> 1) & 0xFu) : 6u;
            ns.alphaDstBlend = hasAlpha ? uint8_t((alphaFlags >> 5) & 0xFu) : 7u;
            ns.alphaTest = hasAlpha && (alphaFlags & 0x0200u) != 0 && ((alphaFlags >> 10) & 0x7u) != 0;
            ns.alphaThreshold = float(alphaThreshold) / 255.0f;
            ns.hasLocalTransform = true;
            // Starfield CE2 .mesh / BSGeometry translations are already in Z-up metres ->
            // engine Y-up metres (no 0.01 cm->m scale).
            ns.localTranslation = {world.t[0], world.t[2], -world.t[1]};
            ns.localRotation = EngineQuatFromGame(GameQuatFromMatrix(flatM));
            ns.localScale = {std::fabs(sx) > 1.0e-6f ? sx : 1.0f,
                             std::fabs(sz) > 1.0e-6f ? sz : 1.0f,
                             std::fabs(sy) > 1.0e-6f ? sy : 1.0f};

            if (skinRef >= 0) {
                NifSkinInfo sfSkinInfo;
                std::string sfSkinErr;
                if (ParseFo4SkinInstance(ctx.h, skinRef, sfSkinInfo, sfSkinErr)) {
                    ns.skinInfoIndex = static_cast<int32_t>(ctx.model.skinInfos.size());
                    ctx.model.skinInfos.push_back(std::move(sfSkinInfo));
                }
            }

            ParseExtraDataConnectPoints(ctx.h, block, ctx.model);
            // Starfield SkinAttach extra data stores the ordered bone name table for .mesh weights.
            Cursor ec(block.data, block.size);
            ec.I32(); // nameIdx
            const uint32_t numExtra = ec.U32();
            if (ec.ok && numExtra <= 64u) {
                bool foundSkinAttach = false;
                for (uint32_t ei = 0; ei < numExtra; ++ei) {
                    const int32_t exRef = ec.I32();
                    if (!ec.ok || exRef < 0 || static_cast<size_t>(exRef) >= ctx.h.blocks.size())
                        continue;
                    const Block &exBlock = ctx.h.blocks[static_cast<size_t>(exRef)];
                    if (exBlock.type != "SkinAttach" || foundSkinAttach)
                        continue;
                    Cursor sc(exBlock.data, exBlock.size);
                    sc.I32(); // extraData nameIdx ("SkinBMP")
                    const uint32_t numBones = sc.U32();
                    if (!sc.ok || numBones == 0 || numBones > 256u)
                        continue;
                    NifShapeSkin skin;
                    skin.boneNames.reserve(numBones);
                    bool namesOk = true;
                    for (uint32_t bi = 0; bi < numBones; ++bi) {
                        std::string boneName;
                        std::string nameErr;
                        if (!ReadSizedString(sc, boneName, 256u, nameErr)) {
                            namesOk = false;
                            break;
                        }
                        skin.boneNames.push_back(std::move(boneName));
                    }
                    if (namesOk && !skin.boneNames.empty()) {
                        ns.skinIndex = static_cast<int32_t>(ctx.model.shapeSkins.size());
                        ctx.model.shapeSkins.push_back(std::move(skin));
                        foundSkinAttach = true;
                    }
                }
            }

            ctx.model.shapes.push_back(std::move(ns));
            ctx.model.shapeCount = static_cast<uint32_t>(ctx.model.shapes.size());
        }
        ctx.state[blockIndex] = 2;
        return true;
    }

    if (IsNifSseShapeType(block.type)) {
        ctx.state[blockIndex] = 1;
        return ParseSseTriShape(ctx, blockIndex, parent, error);
    }

    // Unknown helper block reached as a child: skip cleanly.
    return true;
}

// ---- NetImmerse 4.0.0.2 (Morrowind) NIF parsing --------------------------------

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

bool ReadImmAVObject(Cursor &c, Xform &xform, std::vector<int32_t> &properties, std::string &error, bool isNi42 = false)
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
    const int32_t hasBounds = isNi42 ? static_cast<int32_t>(c.U8()) : c.I32();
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
    xform.scale = scale;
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

struct ImmSkinBoneData {
    Vec3 inverseBindTranslation{};
    Quat inverseBindRotation{};
    float inverseBindScale = 1.0f;
    std::vector<std::pair<uint16_t, float>> weights;
};

struct ImmSkinData {
    std::vector<ImmSkinBoneData> bones;
};

struct ImmKeyframeData {
    uint32_t rotationInterp = 0;
    std::vector<NifKfTranslationKey> translations;
    std::vector<NifKfRotationKey> rotations;
    std::vector<NifKfScaleKey> scales;
};

struct ImmBlock {
    enum class Kind {
        Ignored,
        Node,
        Shape,
        ShapeData,
        Texturing,
        Texture,
        Material,
        SkinInstance,
        SkinData,
        KeyframeController,
        KeyframeData,
        StringExtra,
        TextKeyExtra,
        SequenceHelper,
        Sequence,
        MorphController,
        MorphData,
    };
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
    // NetImmerse 4.0.0.2 extension fields.
    int32_t parent = -1;
    int32_t extraRef = -1;
    int32_t controllerRef = -1;
    int32_t skinRef = -1;
    int32_t nextRef = -1;
    std::string stringValue; // NiStringExtraData data
    std::vector<NifKfTextKey> textKeys;
    int32_t skinDataRef = -1;
    int32_t skinRootRef = -1;
    std::vector<int32_t> skinBones;
    ImmSkinData skinData;
    ImmKeyframeData keyframeData;
    // NiSequence (pre-10 KF alternative root) controlled blocks.
    std::vector<std::pair<std::string, int32_t>> controlledBlocks;
    // NetImmerse NiMorphData payload (raw NIF units; converted when attached to a shape).
    bool morphRelative = false;
    uint32_t morphVertexCount = 0;
    std::vector<NifMorphTarget> morphTargets;
};

bool SkipImmExact(Cursor &c, size_t bytes, const char *what, std::string &error)
{
    if (!c.Skip(bytes))
        return Fail(error, std::string("truncated NetImmerse ") + what);
    return true;
}

bool ParseImmGeometryData(Cursor &c, ImmShapeData &out, std::string &error, bool isNi42 = false)
{
    out = ImmShapeData{};
    const uint16_t numVertices = c.U16();
    const int32_t hasVertices = isNi42 ? static_cast<int32_t>(c.U8()) : c.I32();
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
    const int32_t hasNormals = isNi42 ? static_cast<int32_t>(c.U8()) : c.I32();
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
    const int32_t hasColors = isNi42 ? static_cast<int32_t>(c.U8()) : c.I32();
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
    const int32_t hasUV = isNi42 ? 1 : c.I32();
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

bool ParseImmTriShapeData(Cursor &c, ImmShapeData &out, std::string &error, bool isNi42 = false)
{
    if (!ParseImmGeometryData(c, out, error, isNi42))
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

bool ParseImmTriStripsData(Cursor &c, ImmShapeData &out, std::string &error, bool isNi42 = false)
{
    if (!ParseImmGeometryData(c, out, error, isNi42))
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

bool SkipImmIgnoredProperty(Cursor &c, const std::string &type, std::string &error, bool isNi42 = false)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    size_t tail = 0;
    if (type == "NiAlphaProperty")
        tail = 3;
    else if (type == "NiDitherProperty" || type == "NiShadeProperty" || type == "NiSpecularProperty" ||
             type == "NiWireframeProperty")
        tail = 2;
    else if (type == "NiZBufferProperty")
        tail = isNi42 ? 6 : 2;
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

bool ParseImmMorphData(Cursor &c, ImmBlock &block, std::string &error)
{
    const uint32_t numMorphs = c.U32();
    const uint32_t numVertices = c.U32();
    block.morphRelative = c.U8() != 0;
    block.morphVertexCount = numVertices;
    block.morphTargets.clear();
    if (!c.ok || numMorphs > 1024u || numVertices > kMaxVertices)
        return Fail(error, "invalid NetImmerse NiMorphData header");
    block.morphTargets.reserve(numMorphs);
    for (uint32_t m = 0; m < numMorphs; ++m) {
        NifMorphTarget target;
        const uint32_t numKeys = c.U32();
        target.interpolation = c.U32();
        if (!c.ok || numKeys > kMaxTriangles * 4u)
            return Fail(error, "invalid NetImmerse NiMorphData key header");
        target.keys.reserve(numKeys);
        for (uint32_t k = 0; k < numKeys; ++k) {
            NifMorphKey key;
            key.time = c.F32();
            if (target.interpolation == 1 || target.interpolation == 5) {
                key.value = c.F32();
            } else if (target.interpolation == 2) {
                key.value = c.F32();
                key.inTan = c.F32();
                key.outTan = c.F32();
            } else if (target.interpolation == 3) {
                key.value = c.F32();
                (void)c.F32(); // tension
                (void)c.F32(); // continuity
                (void)c.F32(); // bias
            } else {
                return Fail(error, "unsupported NetImmerse NiMorphData key interpolation " +
                                       std::to_string(target.interpolation));
            }
            if (!c.ok || !Finite(key.time) || !Finite(key.value))
                return Fail(error, "truncated NetImmerse NiMorphData keys");
            target.keys.push_back(key);
        }
        target.vertices.resize(size_t(numVertices) * 3u);
        for (float &v : target.vertices) {
            v = c.F32();
            if (!c.ok || !Finite(v))
                return Fail(error, "truncated NetImmerse NiMorphData vertices");
        }
        block.morphTargets.push_back(std::move(target));
    }
    return true;
}

bool ReadImmNodeBody(Cursor &c, ImmBlock &block, std::string &error, bool isNi42 = false)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    block.name = net.name;
    block.extraRef = net.extraRef;
    block.controllerRef = net.controllerRef;
    if (!ReadImmAVObject(c, block.xform, block.properties, error, isNi42))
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

bool ReadImmGeometryBlock(Cursor &c, ImmBlock &block, std::string &error, bool isNi42 = false)
{
    ImmObjectNet net;
    if (!ReadImmObjectNet(c, net, error))
        return false;
    block.name = net.name;
    block.extraRef = net.extraRef;
    block.controllerRef = net.controllerRef;
    if (!ReadImmAVObject(c, block.xform, block.properties, error, isNi42))
        return false;
    block.dataRef = c.I32();
    block.skinRef = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiGeometry");
    return true;
}

bool ParseImmSkinInstance(Cursor &c, ImmBlock &block, std::string &error)
{
    block.skinDataRef = c.I32();
    block.skinRootRef = c.I32();
    const uint32_t boneCount = c.U32();
    if (!c.ok || boneCount > 100000u)
        return Fail(error, "invalid NetImmerse NiSkinInstance bone count");
    block.skinBones.resize(boneCount);
    for (int32_t &bone : block.skinBones)
        bone = c.I32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiSkinInstance bones");
    return true;
}

bool ParseImmSkinData(Cursor &c, ImmBlock &block, std::string &error)
{
    if (!c.Skip(52)) // skin transform (identity in retail body parts)
        return Fail(error, "truncated NetImmerse NiSkinData transform");
    const uint32_t numBones = c.U32();
    c.I32(); // skin partition ref
    if (!c.ok || numBones > 100000u)
        return Fail(error, "invalid NetImmerse NiSkinData bone count");
    block.skinData.bones.resize(numBones);
    for (uint32_t b = 0; b < numBones; ++b) {
        float transform[13] = {};
        for (float &v : transform)
            v = c.F32();
        if (!c.Skip(16)) // bounding sphere
            return Fail(error, "truncated NetImmerse NiSkinData bounding sphere");
        const uint16_t numVertices = c.U16();
        if (!c.ok)
            return Fail(error, "truncated NetImmerse NiSkinData bone weights");
        ImmSkinBoneData &bone = block.skinData.bones[b];
        float rot[9] = {};
        for (int i = 0; i < 9; ++i)
            rot[i] = Finite(transform[i]) ? transform[i] : 0.0f;
        const float scale = Finite(transform[12]) && transform[12] != 0.0f ? transform[12] : 1.0f;
        bone.inverseBindRotation = EngineQuatFromGame(GameQuatFromMatrix(rot));
        bone.inverseBindTranslation =
            GameToEnginePoint(transform[9], transform[10], transform[11]);
        bone.inverseBindScale = scale;
        bone.weights.reserve(numVertices);
        for (uint16_t i = 0; i < numVertices; ++i) {
            const uint16_t vertexIndex = c.U16();
            const float weight = c.F32();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiSkinData vertex weights");
            if (std::isfinite(weight) && weight > 0.0f)
                bone.weights.emplace_back(vertexIndex, weight);
        }
    }
    return true;
}

bool ParseImmRotationKeyGroup(Cursor &c, ImmKeyframeData &out, std::string &error)
{
    const uint32_t count = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiKeyframeData rotations");
    if (count == 0)
        return true;
    const uint32_t interp = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse NiKeyframeData rotation interpolation");
    if (count > kMaxTriangles * 4u)
        return Fail(error, "NetImmerse NiKeyframeData rotation key count out of range");
    out.rotationInterp = interp;
    if (interp == 4) // XYZ Euler rotations: decode axis order and three float groups into quaternions.
    {
        const uint32_t axisOrder = c.U32();
        (void)axisOrder;
        struct AxisKey {
            float t = 0.0f;
            float v = 0.0f;
        };
        std::vector<AxisKey> axes[3];
        for (int group = 0; group < 3; ++group) {
            const uint32_t floatCount = c.U32();
            if (!c.ok || floatCount > kMaxTriangles * 4u)
                return Fail(error, "invalid NetImmerse NiKeyframeData XYZ rotation keys");
            if (floatCount != 0) {
                const uint32_t floatInterp = c.U32();
                size_t keyBytes = 0;
                if (floatInterp == 1 || floatInterp == 5)
                    keyBytes = 8;
                else if (floatInterp == 2)
                    keyBytes = 16;
                else if (floatInterp == 3)
                    keyBytes = 20;
                else
                    return Fail(error, "unsupported NetImmerse NiKeyframeData XYZ interpolation " +
                                           std::to_string(floatInterp));
                if (!c.Has(size_t(floatCount) * keyBytes))
                    return Fail(error, "truncated NetImmerse NiKeyframeData XYZ rotation keys");
                axes[group].reserve(floatCount);
                for (uint32_t ki = 0; ki < floatCount; ++ki) {
                    const float t = c.F32();
                    const float v = c.F32();
                    if (keyBytes > 8u)
                        c.Skip(keyBytes - 8u);
                    if (!c.ok)
                        return Fail(error, "truncated NetImmerse NiKeyframeData XYZ rotation key");
                    axes[group].push_back({t, v});
                }
            }
        }
        auto sampleAxis = [](const std::vector<AxisKey> &keys, float t) -> float {
            if (keys.empty())
                return 0.0f;
            if (t <= keys.front().t)
                return keys.front().v;
            if (t >= keys.back().t)
                return keys.back().v;
            for (size_t i = 0; i + 1 < keys.size(); ++i) {
                if (t >= keys[i].t && t <= keys[i + 1].t) {
                    const float dt = keys[i + 1].t - keys[i].t;
                    const float f = (dt > 1e-6f) ? (t - keys[i].t) / dt : 0.0f;
                    return keys[i].v + (keys[i + 1].v - keys[i].v) * f;
                }
            }
            return keys.back().v;
        };
        std::vector<float> times;
        for (int g = 0; g < 3; ++g)
            for (const AxisKey &k : axes[g])
                times.push_back(k.t);
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end(), [](float a, float b) { return std::fabs(a - b) < 1e-5f; }),
                    times.end());
        out.rotations.reserve(times.size());
        auto axisQuat = [](float ax, float ay, float az, float angle) -> Quat {
            const float half = angle * 0.5f;
            const float s = std::sin(half);
            return {ax * s, ay * s, az * s, std::cos(half)};
        };
        auto mulQ = [](const Quat &a, const Quat &b) -> Quat {
            return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                    a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                    a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
        };
        for (float t : times) {
            const float rx = sampleAxis(axes[0], t);
            const float ry = sampleAxis(axes[1], t);
            const float rz = sampleAxis(axes[2], t);
            const Quat gameQ = mulQ(mulQ(axisQuat(1, 0, 0, rx), axisQuat(0, 1, 0, ry)), axisQuat(0, 0, 1, rz));
            NifKfRotationKey rk;
            rk.time = t;
            rk.value = EngineQuatFromGame(gameQ);
            out.rotations.push_back(rk);
        }
        return true;
    }
    size_t keyBytes = 0;
    if (interp == 1 || interp == 5 || interp == 2)
        keyBytes = 4u + 16u; // quadratic quaternion keys carry no tangents
    else if (interp == 3)
        keyBytes = 4u + 16u + 12u;
    else
        return Fail(error, "unsupported NetImmerse NiKeyframeData rotation interpolation " +
                               std::to_string(interp));
    if (!c.Has(size_t(count) * keyBytes))
        return Fail(error, "truncated NetImmerse NiKeyframeData rotation keys");
    out.rotations.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        NifKfRotationKey key;
        key.time = c.F32();
        const float w = c.F32();
        const float x = c.F32();
        const float y = c.F32();
        const float z = c.F32();
        if (interp == 3)
            c.Skip(12); // tension, continuity, bias
        const Quat gameQ{x, y, z, w};
        key.value = EngineQuatFromGame(gameQ);
        if (std::isfinite(key.time))
            out.rotations.push_back(key);
    }
    return true;
}

bool ParseImmVectorKeyGroup(Cursor &c, std::vector<NifKfTranslationKey> &out, const char *what, std::string &error)
{
    const uint32_t count = c.U32();
    if (!c.ok)
        return Fail(error, std::string("truncated NetImmerse NiKeyframeData ") + what);
    if (count == 0)
        return true;
    const uint32_t interp = c.U32();
    if (!c.ok)
        return Fail(error, std::string("truncated NetImmerse NiKeyframeData ") + what + " interpolation");
    if (count > kMaxTriangles * 4u)
        return Fail(error, std::string("NetImmerse NiKeyframeData ") + what + " key count out of range");
    size_t keyBytes = 0;
    if (interp == 1 || interp == 5)
        keyBytes = 4u + 12u;
    else if (interp == 2)
        keyBytes = 4u + 36u;
    else if (interp == 3)
        keyBytes = 4u + 12u + 12u;
    else
        return Fail(error, std::string("unsupported NetImmerse NiKeyframeData ") + what + " interpolation " +
                               std::to_string(interp));
    if (!c.Has(size_t(count) * keyBytes))
        return Fail(error, std::string("truncated NetImmerse NiKeyframeData ") + what + " keys");
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        NifKfTranslationKey key;
        key.time = c.F32();
        const float x = c.F32();
        const float y = c.F32();
        const float z = c.F32();
        if (interp == 2)
            c.Skip(24); // in/out tangents
        else if (interp == 3)
            c.Skip(12); // tension, continuity, bias
        key.value = GameToEnginePoint(x, y, z);
        if (std::isfinite(key.time))
            out.push_back(key);
    }
    return true;
}

bool ParseImmFloatKeyGroup(Cursor &c, std::vector<NifKfScaleKey> &out, const char *what, std::string &error)
{
    const uint32_t count = c.U32();
    if (!c.ok)
        return Fail(error, std::string("truncated NetImmerse NiKeyframeData ") + what);
    if (count == 0)
        return true;
    const uint32_t interp = c.U32();
    if (!c.ok)
        return Fail(error, std::string("truncated NetImmerse NiKeyframeData ") + what + " interpolation");
    if (count > kMaxTriangles * 4u)
        return Fail(error, std::string("NetImmerse NiKeyframeData ") + what + " key count out of range");
    size_t keyBytes = 0;
    if (interp == 1 || interp == 5)
        keyBytes = 4u + 4u;
    else if (interp == 2)
        keyBytes = 4u + 12u;
    else if (interp == 3)
        keyBytes = 4u + 4u + 12u;
    else
        return Fail(error, std::string("unsupported NetImmerse NiKeyframeData ") + what + " interpolation " +
                               std::to_string(interp));
    if (!c.Has(size_t(count) * keyBytes))
        return Fail(error, std::string("truncated NetImmerse NiKeyframeData ") + what + " keys");
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        NifKfScaleKey key;
        key.time = c.F32();
        key.value = c.F32();
        if (interp == 2)
            c.Skip(8); // in/out tangents
        else if (interp == 3)
            c.Skip(12); // tension, continuity, bias
        if (std::isfinite(key.time))
            out.push_back(key);
    }
    return true;
}

bool ParseImmKeyframeData(Cursor &c, ImmKeyframeData &out, std::string &error)
{
    if (!ParseImmRotationKeyGroup(c, out, error))
        return false;
    if (!ParseImmVectorKeyGroup(c, out.translations, "translations", error))
        return false;
    if (!ParseImmFloatKeyGroup(c, out.scales, "scales", error))
        return false;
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
    const std::unordered_map<uint32_t, uint32_t> &blockToBone;
};

std::vector<std::string> ImmNodePath(const std::vector<ImmBlock> &blocks, uint32_t blockIndex)
{
    std::vector<std::string> path;
    int32_t parent = blockIndex < blocks.size() ? blocks[blockIndex].parent : -1;
    size_t guard = 0;
    while (parent >= 0 && static_cast<size_t>(parent) < blocks.size() && guard++ < 256) {
        const ImmBlock &node = blocks[static_cast<size_t>(parent)];
        if (node.kind == ImmBlock::Kind::Node)
            path.push_back(node.name);
        parent = node.parent;
    }
    std::reverse(path.begin(), path.end());
    return path;
}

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
    if (depth > 64)
        return Fail(error, "NetImmerse NIF node hierarchy exceeds depth limit");
    if (blockIndex >= ctx.blocks.size())
        return Fail(error, "NetImmerse NIF block reference out of range");
    if (ctx.state[blockIndex] == 1)
        return Fail(error, "NetImmerse NIF hierarchy contains a cycle");
    if (ctx.state[blockIndex] == 2)
        return true;
    const ImmBlock &block = ctx.blocks[blockIndex];
    if (block.kind != ImmBlock::Kind::Node && block.kind != ImmBlock::Kind::Shape) {
        ctx.state[blockIndex] = 2;
        return true;
    }
    ctx.state[blockIndex] = 1;

    if (block.kind == ImmBlock::Kind::Node) {
        if (block.rootCollision) {
            // RootCollisionNode holds invisible Morrowind collision hulls; extract child
            // NiTriShape meshes into model.collision instead of adding them as visual shapes.
            if (!ctx.model.hasCollision) {
                BhkBodyDesc colBody;
                colBody.dynamic = false;
                colBody.shape.kind = BhkShapeKind::Mesh;
                std::function<void(uint32_t, const Xform &, int)> collectCol =
                    [&](uint32_t idx, const Xform &xfParent, int d) {
                        if (d > 16 || idx >= ctx.blocks.size())
                            return;
                        const ImmBlock &cb = ctx.blocks[idx];
                        const Xform xfWorld = MulXform(xfParent, cb.xform);
                        if (cb.kind == ImmBlock::Kind::Node) {
                            for (int32_t ch : cb.children) {
                                if (ch >= 0)
                                    collectCol(static_cast<uint32_t>(ch), xfWorld, d + 1);
                            }
                        } else if (cb.kind == ImmBlock::Kind::Shape && cb.dataRef >= 0 &&
                                   static_cast<size_t>(cb.dataRef) < ctx.blocks.size()) {
                            const ImmShapeData &sd = ctx.blocks[static_cast<size_t>(cb.dataRef)].data;
                            if (sd.positions.empty() || sd.indices.empty() || (sd.indices.size() % 3u) != 0u)
                                return;
                            const uint32_t base = static_cast<uint32_t>(colBody.shape.points.size());
                            for (size_t vi = 0; vi + 2 < sd.positions.size(); vi += 3) {
                                float gx = 0.0f, gy = 0.0f, gz = 0.0f;
                                TransformPoint(xfWorld, sd.positions[vi], sd.positions[vi + 1], sd.positions[vi + 2],
                                               gx, gy, gz);
                                colBody.shape.points.push_back(
                                    {gx * kNifGameUnitToMeters, gz * kNifGameUnitToMeters,
                                     -gy * kNifGameUnitToMeters});
                            }
                            for (uint32_t ii : sd.indices)
                                colBody.shape.indices.push_back(base + ii);
                        }
                    };
                collectCol(blockIndex, parent, depth);
                if (!colBody.shape.points.empty() && !colBody.shape.indices.empty()) {
                    ctx.model.collision = std::move(colBody);
                    ctx.model.hasCollision = true;
                }
            }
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

    // Skinned NetImmerse shapes store vertices in skin space; the skinning palette maps them into model space.
    const ImmBlock *skinInstance = nullptr;
    const ImmBlock *skinData = nullptr;
    if (block.skinRef >= 0 && static_cast<size_t>(block.skinRef) < ctx.blocks.size()) {
        const ImmBlock &candidate = ctx.blocks[static_cast<size_t>(block.skinRef)];
        if (candidate.kind == ImmBlock::Kind::SkinInstance && candidate.skinDataRef >= 0 &&
            static_cast<size_t>(candidate.skinDataRef) < ctx.blocks.size() &&
            ctx.blocks[static_cast<size_t>(candidate.skinDataRef)].kind == ImmBlock::Kind::SkinData &&
            !candidate.skinBones.empty() &&
            ctx.blocks[static_cast<size_t>(candidate.skinDataRef)].skinData.bones.size() >=
                candidate.skinBones.size()) {
            bool bonesValid = true;
            for (int32_t boneRef : candidate.skinBones) {
                if (boneRef < 0 || static_cast<size_t>(boneRef) >= ctx.blocks.size() ||
                    ctx.blocks[static_cast<size_t>(boneRef)].kind != ImmBlock::Kind::Node ||
                    ctx.blockToBone.find(static_cast<uint32_t>(boneRef)) == ctx.blockToBone.end()) {
                    bonesValid = false;
                    break;
                }
            }
            if (bonesValid) {
                skinInstance = &candidate;
                skinData = &ctx.blocks[static_cast<size_t>(candidate.skinDataRef)];
            }
        }
    }
    const bool skinned = skinInstance != nullptr && skinData != nullptr;

    const Xform world = skinned ? Xform{} : MulXform(parent, block.xform);
    float normalM[3][3];
    if (!skinned && !NormalMatrix(world, normalM)) {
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
        float tnx = nx, tny = ny, tnz = nz;
        if (!skinned) {
            tnx = normalM[0][0] * nx + normalM[0][1] * ny + normalM[0][2] * nz;
            tny = normalM[1][0] * nx + normalM[1][1] * ny + normalM[1][2] * nz;
            tnz = normalM[2][0] * nx + normalM[2][1] * ny + normalM[2][2] * nz;
        }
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
    outShape.firstVertex = baseVertex;
    outShape.vertexCount = data.vertexCount;
    outShape.nodePath = ImmNodePath(ctx.blocks, blockIndex);
    if (skinned) {
        NifShapeSkin skin;
        skin.bones.resize(skinInstance->skinBones.size());
        for (size_t j = 0; j < skinInstance->skinBones.size(); ++j) {
            const uint32_t boneRef = static_cast<uint32_t>(skinInstance->skinBones[j]);
            NifSkinBone &nb = skin.bones[j];
            nb.skeletonBone = ctx.blockToBone.at(boneRef);
            nb.inverseBindTranslation = skinData->skinData.bones[j].inverseBindTranslation;
            nb.inverseBindRotation = skinData->skinData.bones[j].inverseBindRotation;
            nb.inverseBindScale = skinData->skinData.bones[j].inverseBindScale;
        }
        std::vector<std::vector<std::pair<uint32_t, float>>> influences(data.vertexCount);
        for (size_t j = 0; j < skinInstance->skinBones.size(); ++j) {
            for (const auto &entry : skinData->skinData.bones[j].weights) {
                if (entry.first < data.vertexCount)
                    influences[entry.first].emplace_back(static_cast<uint32_t>(j), entry.second);
            }
        }
        skin.boneIndices.resize(data.vertexCount);
        skin.boneWeights.resize(data.vertexCount);
        for (uint32_t i = 0; i < data.vertexCount; ++i) {
            auto &list = influences[i];
            std::sort(list.begin(), list.end(),
                      [](const std::pair<uint32_t, float> &a, const std::pair<uint32_t, float> &b) {
                          return a.second > b.second;
                      });
            if (list.size() > 4)
                list.resize(4);
            float sum = 0.0f;
            for (const auto &entry : list)
                sum += entry.second;
            std::array<uint32_t, 4> idx = {0, 0, 0, 0};
            std::array<float, 4> wts = {0.0f, 0.0f, 0.0f, 0.0f};
            if (sum <= 1.0e-8f) {
                wts[0] = 1.0f;
            } else {
                for (size_t k = 0; k < list.size(); ++k) {
                    idx[k] = list[k].first;
                    wts[k] = list[k].second / sum;
                }
            }
            skin.boneIndices[i] = idx;
            skin.boneWeights[i] = wts;
        }
        outShape.skinIndex = static_cast<int32_t>(ctx.model.shapeSkins.size());
        ctx.model.shapeSkins.push_back(std::move(skin));
    }
    if (block.controllerRef >= 0 && static_cast<size_t>(block.controllerRef) < ctx.blocks.size()) {
        const ImmBlock &ctrl = ctx.blocks[static_cast<size_t>(block.controllerRef)];
        if (ctrl.kind == ImmBlock::Kind::MorphController && ctrl.dataRef >= 0 &&
            static_cast<size_t>(ctrl.dataRef) < ctx.blocks.size()) {
            const ImmBlock &morphBlock = ctx.blocks[static_cast<size_t>(ctrl.dataRef)];
            if (morphBlock.kind == ImmBlock::Kind::MorphData && !morphBlock.morphTargets.empty() &&
                morphBlock.morphVertexCount == data.vertexCount) {
                NifMorphSet set;
                set.targets.reserve(morphBlock.morphTargets.size());
                for (const NifMorphTarget &src : morphBlock.morphTargets) {
                    if (src.vertices.size() < size_t(data.vertexCount) * 3u)
                        continue;
                    NifMorphTarget outTarget;
                    outTarget.keys = src.keys;
                    outTarget.interpolation = src.interpolation;
                    outTarget.vertices.resize(size_t(data.vertexCount) * 3u);
                    for (uint32_t i = 0; i < data.vertexCount; ++i) {
                        float dx = src.vertices[size_t(i) * 3u];
                        float dy = src.vertices[size_t(i) * 3u + 1u];
                        float dz = src.vertices[size_t(i) * 3u + 2u];
                        if (!morphBlock.morphRelative) {
                            dx -= data.positions[size_t(i) * 3u];
                            dy -= data.positions[size_t(i) * 3u + 1u];
                            dz -= data.positions[size_t(i) * 3u + 2u];
                        }
                        const float tx = world.m[0][0] * dx + world.m[0][1] * dy + world.m[0][2] * dz;
                        const float ty = world.m[1][0] * dx + world.m[1][1] * dy + world.m[1][2] * dz;
                        const float tz = world.m[2][0] * dx + world.m[2][1] * dy + world.m[2][2] * dz;
                        const Vec3 delta = GameToEnginePoint(tx, ty, tz);
                        outTarget.vertices[size_t(i) * 3u] = delta.x;
                        outTarget.vertices[size_t(i) * 3u + 1u] = delta.y;
                        outTarget.vertices[size_t(i) * 3u + 2u] = delta.z;
                    }
                    // Derive per-target normal deltas from the target geometry (NiMorphData stores positions only).
                    if (!data.indices.empty() && baseVertex + data.vertexCount <= ctx.model.vertices.size()) {
                        outTarget.normals.assign(size_t(data.vertexCount) * 3u, 0.0f);
                        std::vector<Vec3> targetPos(data.vertexCount);
                        for (uint32_t i = 0; i < data.vertexCount; ++i) {
                            const NifVertex &base = ctx.model.vertices[baseVertex + i];
                            targetPos[i] = {base.px + outTarget.vertices[size_t(i) * 3u],
                                            base.py + outTarget.vertices[size_t(i) * 3u + 1u],
                                            base.pz + outTarget.vertices[size_t(i) * 3u + 2u]};
                        }
                        std::vector<Vec3> accum(data.vertexCount, Vec3{});
                        for (size_t t = 0; t + 2 < data.indices.size(); t += 3) {
                            const uint16_t i0 = data.indices[t], i1 = data.indices[t + 1], i2 = data.indices[t + 2];
                            if (i0 >= data.vertexCount || i1 >= data.vertexCount || i2 >= data.vertexCount)
                                continue;
                            const Vec3 &p0 = targetPos[i0];
                            const Vec3 &p1 = targetPos[i1];
                            const Vec3 &p2 = targetPos[i2];
                            const float e1x = p1.x - p0.x, e1y = p1.y - p0.y, e1z = p1.z - p0.z;
                            const float e2x = p2.x - p0.x, e2y = p2.y - p0.y, e2z = p2.z - p0.z;
                            const Vec3 n{e1y * e2z - e1z * e2y, e1z * e2x - e1x * e2z, e1x * e2y - e1y * e2x};
                            for (uint16_t idx : {i0, i1, i2}) {
                                accum[idx].x += n.x;
                                accum[idx].y += n.y;
                                accum[idx].z += n.z;
                            }
                        }
                        for (uint32_t i = 0; i < data.vertexCount; ++i) {
                            const NifVertex &base = ctx.model.vertices[baseVertex + i];
                            const float len = std::sqrt(accum[i].x * accum[i].x + accum[i].y * accum[i].y +
                                                        accum[i].z * accum[i].z);
                            Vec3 targetN = len > 1.0e-10f ? Vec3{accum[i].x / len, accum[i].y / len, accum[i].z / len}
                                                          : Vec3{base.nx, base.ny, base.nz};
                            outTarget.normals[size_t(i) * 3u] = targetN.x - base.nx;
                            outTarget.normals[size_t(i) * 3u + 1u] = targetN.y - base.ny;
                            outTarget.normals[size_t(i) * 3u + 2u] = targetN.z - base.nz;
                        }
                    }
                    set.targets.push_back(std::move(outTarget));
                }
                if (!set.targets.empty()) {
                    outShape.morphIndex = static_cast<int32_t>(ctx.model.morphSets.size());
                    ctx.model.morphSets.push_back(std::move(set));
                }
            }
        }
    }
    ctx.model.shapes.push_back(std::move(outShape));
    ctx.model.shapeCount += 1;
    ctx.model.vertexCount += data.vertexCount;
    ctx.model.triangleCount += data.triangleCount;
    ctx.state[blockIndex] = 2;
    return true;
}

bool ParseImmBlocks(const uint8_t *data, size_t size, std::vector<ImmBlock> &blocks,
                    std::vector<uint32_t> &roots, uint32_t &recordCount, std::string &error)
{
    size_t lineEnd = 0;
    while (lineEnd < size && lineEnd < 256 && data[lineEnd] != '\n')
        ++lineEnd;
    if (lineEnd >= size || lineEnd >= 256)
        return Fail(error, "missing NetImmerse version line");
    std::string line(reinterpret_cast<const char *>(data), lineEnd);
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    uint32_t expectedVersion = 0;
    bool isNi42 = false;
    if (line == "NetImmerse File Format, Version 4.0.0.2") {
        expectedVersion = kNifVersion4002;
    } else if (line == "NetImmerse File Format, Version 4.2.1.0") {
        expectedVersion = kNifVersion4210;
        isNi42 = true;
    } else if (line == "NetImmerse File Format, Version 3.3.0.13") {
        expectedVersion = kNifVersion33013;
    } else {
        return Fail(error, "unsupported NetImmerse version line '" + line + "' (expected 4.0.0.2, 4.2.1.0 or 3.3.0.13)");
    }

    Cursor c(data, size);
    c.pos = lineEnd + 1;
    const uint32_t version = c.U32();
    if (!c.ok)
        return Fail(error, "truncated NetImmerse header");
    if (version != expectedVersion)
        return Fail(error, "unsupported NetImmerse NIF version 0x" + std::to_string(version));
    recordCount = c.U32();
    if (!c.ok || recordCount == 0 || recordCount > kMaxBlocks)
        return Fail(error, "invalid NetImmerse record count");

    blocks.clear();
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
            if (!ReadImmNodeBody(c, block, error, isNi42))
                return false;
            if (block.isSwitch) {
                block.switchIndex = c.U32();
                if (!c.ok)
                    return Fail(error, "truncated NetImmerse NiSwitchNode index");
            }
        } else if (type == "NiTriShape" || type == "NiTriStrips") {
            block.kind = ImmBlock::Kind::Shape;
            block.strips = type == "NiTriStrips";
            if (!ReadImmGeometryBlock(c, block, error, isNi42))
                return false;
        } else if (type == "NiTriShapeData") {
            block.kind = ImmBlock::Kind::ShapeData;
            if (!ParseImmTriShapeData(c, block.data, error, isNi42))
                return false;
        } else if (type == "NiTriStripsData") {
            block.kind = ImmBlock::Kind::ShapeData;
            block.strips = true;
            if (!ParseImmTriStripsData(c, block.data, error, isNi42))
                return false;
        } else if (type == "NiParticles" || type == "NiRotatingParticles" || type == "NiAutoNormalParticles") {
            if (!ReadImmGeometryBlock(c, block, error, isNi42))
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
            if (!SkipImmIgnoredProperty(c, type, error, isNi42))
                return false;
        } else if (type == "NiStringExtraData") {
            block.kind = ImmBlock::Kind::StringExtra;
            block.nextRef = c.I32();
            c.U32(); // record size
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiStringExtraData header");
            if (!ReadSizedString(c, block.stringValue, 1u << 20, error))
                return false;
        } else if (type == "NiTextKeyExtraData") {
            block.kind = ImmBlock::Kind::TextKeyExtra;
            const size_t headerStart = c.pos;
            if (!SkipImmExact(c, 8, "NiTextKeyExtraData header", error))
                return false;
            Cursor hc(data, size);
            hc.pos = headerStart;
            block.nextRef = hc.I32();
            hc.U32(); // record size
            const uint32_t count = c.U32();
            if (!c.ok || count > 100000u)
                return Fail(error, "invalid NetImmerse NiTextKeyExtraData count");
            block.textKeys.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                NifKfTextKey key;
                key.time = c.F32();
                if (!c.ok || !ReadSizedString(c, key.text, 1u << 20, error))
                    return c.ok ? false : Fail(error, "truncated NetImmerse NiTextKeyExtraData key");
                block.textKeys.push_back(std::move(key));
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
        } else if (type == "NiKeyframeController") {
            block.kind = ImmBlock::Kind::KeyframeController;
            block.nextRef = c.I32();
            c.U16(); // flags
            c.Skip(16); // frequency, phase, start time, stop time
            c.I32(); // target node
            block.dataRef = c.I32();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiKeyframeController");
        } else if (type == "NiVisController" || type == "NiAlphaController" ||
                   type == "NiMaterialColorController" || type == "NiLightColorController") {
            if (!SkipImmExact(c, 30, type.c_str(), error))
                return false;
        } else if (type == "NiUVController") {
            if (!SkipImmExact(c, 32, "NiUVController", error))
                return false;
        } else if (type == "NiGeomMorpherController") {
            block.kind = ImmBlock::Kind::MorphController;
            block.nextRef = c.I32(); // next controller
            c.U16();                 // flags
            c.Skip(16);              // frequency, phase, start time, stop time
            c.I32();                 // target node
            block.dataRef = c.I32(); // NiMorphData
            c.U8();                  // always active
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiGeomMorpherController");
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
            block.kind = ImmBlock::Kind::KeyframeData;
            if (!ParseImmKeyframeData(c, block.keyframeData, error))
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
            block.kind = ImmBlock::Kind::MorphData;
            if (!ParseImmMorphData(c, block, error))
                return false;
        } else if (type == "NiSkinInstance") {
            block.kind = ImmBlock::Kind::SkinInstance;
            if (!ParseImmSkinInstance(c, block, error))
                return false;
        } else if (type == "NiSkinData") {
            block.kind = ImmBlock::Kind::SkinData;
            if (!ParseImmSkinData(c, block, error))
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
            if (!ReadImmAVObject(c, ignoredXform, ignoredProperties, error, isNi42))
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
        } else if (type == "NiSequenceStreamHelper") {
            block.kind = ImmBlock::Kind::SequenceHelper;
            if (!ReadSizedString(c, block.name, 1024u, error))
                return false;
            block.extraRef = c.I32();
            block.controllerRef = c.I32();
            if (!c.ok)
                return Fail(error, "truncated NetImmerse NiSequenceStreamHelper");
        } else if (type == "NiSequence") {
            block.kind = ImmBlock::Kind::Sequence;
            if (!ReadSizedString(c, block.name, 1024u, error) ||
                !ReadSizedString(c, block.stringValue, 1024u, error))
                return false;
            block.extraRef = c.I32();  // text key extra data ref
            const uint32_t count = c.U32();
            if (!c.ok || count > 100000u)
                return Fail(error, "invalid NetImmerse NiSequence controlled block count");
            block.controlledBlocks.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                std::string target;
                if (!ReadSizedString(c, target, 1024u, error))
                    return false;
                const int32_t controller = c.I32();
                if (!c.ok)
                    return Fail(error, "truncated NetImmerse NiSequence controlled block");
                block.controlledBlocks.emplace_back(std::move(target), controller);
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
    roots.clear();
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
    return true;
}

void LinkImmParents(std::vector<ImmBlock> &blocks)
{
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (blocks[i].kind != ImmBlock::Kind::Node)
            continue;
        for (int32_t child : blocks[i].children) {
            if (child >= 0 && static_cast<size_t>(child) < blocks.size() && blocks[static_cast<size_t>(child)].parent < 0)
                blocks[static_cast<size_t>(child)].parent = static_cast<int32_t>(i);
        }
    }
}

std::string LowerAsciiString(std::string s)
{
    for (char &ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

void BuildImmSkeleton(const std::vector<ImmBlock> &blocks, NifModel &out,
                      std::unordered_map<uint32_t, uint32_t> &blockToBone)
{
    blockToBone.clear();
    out.skeleton.clear();
    std::vector<int32_t> keep(blocks.size(), -1);
    for (size_t i = 0; i < blocks.size(); ++i) {
        const ImmBlock &block = blocks[i];
        if (block.kind != ImmBlock::Kind::Node || block.rootCollision)
            continue;
        const std::string lower = LowerAsciiString(block.name);
        if (lower == "bounding box" || lower == "shield" || lower == "weapon" || lower.empty())
            continue;
        if (block.parent < 0 && lower != "bip01")
            continue; // ignore identity wrapper roots (OpenMW root-node rule)
        keep[i] = static_cast<int32_t>(out.skeleton.size());
        blockToBone[static_cast<uint32_t>(i)] = static_cast<uint32_t>(out.skeleton.size());
        NifBone bone;
        bone.name = block.name;
        int32_t parent = block.parent;
        size_t guard = 0;
        while (parent >= 0 && static_cast<size_t>(parent) < blocks.size() && guard++ < 256) {
            if (keep[static_cast<size_t>(parent)] >= 0) {
                bone.parentIndex = keep[static_cast<size_t>(parent)];
                break;
            }
            parent = blocks[static_cast<size_t>(parent)].parent;
        }
        const float scale = block.xform.scale != 0.0f ? block.xform.scale : 1.0f;
        float rot[9];
        for (int r = 0; r < 3; ++r)
            for (int col = 0; col < 3; ++col)
                rot[r * 3 + col] = block.xform.m[r][col] / scale;
        bone.translation = GameToEnginePoint(block.xform.t[0], block.xform.t[1], block.xform.t[2]);
        bone.rotation = EngineQuatFromGame(GameQuatFromMatrix(rot));
        bone.scale = scale;
        out.skeleton.push_back(std::move(bone));
    }
}

bool ParseNetImmerse4(const uint8_t *data, size_t size, NifModel &out, std::string &error)
{
    std::vector<ImmBlock> blocks;
    std::vector<uint32_t> roots;
    uint32_t recordCount = 0;
    if (!ParseImmBlocks(data, size, blocks, roots, recordCount, error))
        return false;
    LinkImmParents(blocks);
    std::unordered_map<uint32_t, uint32_t> blockToBone;
    BuildImmSkeleton(blocks, out, blockToBone);

    ImmBuildContext ctx{blocks, out, std::vector<uint8_t>(blocks.size(), 0), blockToBone};
    for (uint32_t root : roots) {
        const ImmBlock::Kind kind = blocks[root].kind;
        if (kind != ImmBlock::Kind::Node && kind != ImmBlock::Kind::Shape)
            continue;
        if (!BuildImmGeometry(ctx, root, Xform{}, std::string(), 0, error))
            return false;
    }
    for (const ImmBlock &block : blocks) {
        if (block.kind != ImmBlock::Kind::TextKeyExtra)
            continue;
        for (const NifKfTextKey &key : block.textKeys)
            out.textKeys.push_back(key);
    }
    if (out.shapes.empty() || out.vertices.empty() || out.indices.empty())
        return Fail(error, "NIF contains no NiTriShape geometry");
    out.blockCount = recordCount;
    out.bsVersion = 0;
    out.nifVersion = kNifVersion4002;
    return true;
}

bool ParseKfImm4(const uint8_t *data, size_t size, NifSequence &out, std::string &error)
{
    std::vector<ImmBlock> blocks;
    std::vector<uint32_t> roots;
    uint32_t recordCount = 0;
    if (!ParseImmBlocks(data, size, blocks, roots, recordCount, error))
        return false;
    LinkImmParents(blocks);

    auto validIndex = [&](int32_t index) {
        return index >= 0 && static_cast<size_t>(index) < blocks.size();
    };
    auto appendTrack = [&](const std::string &targetName, int32_t controllerRef) {
        if (!validIndex(controllerRef))
            return;
        const ImmBlock &ctrl = blocks[static_cast<size_t>(controllerRef)];
        if (ctrl.kind != ImmBlock::Kind::KeyframeController || !validIndex(ctrl.dataRef))
            return;
        const ImmBlock &dataBlock = blocks[static_cast<size_t>(ctrl.dataRef)];
        if (dataBlock.kind != ImmBlock::Kind::KeyframeData)
            return;
        NifKfTrack track;
        track.targetName = targetName;
        track.translations = dataBlock.keyframeData.translations;
        track.rotations = dataBlock.keyframeData.rotations;
        track.scales = dataBlock.keyframeData.scales;
        out.tracks.push_back(std::move(track));
    };

    for (uint32_t root : roots) {
        if (root >= blocks.size())
            continue;
        const ImmBlock &rootBlock = blocks[root];
        if (rootBlock.kind == ImmBlock::Kind::SequenceHelper) {
            // Extra chain: first text keys, then one bone-name string per keyframe controller.
            std::vector<std::string> boneNames;
            std::vector<uint8_t> visited(blocks.size(), 0);
            int32_t extra = rootBlock.extraRef;
            size_t guard = 0;
            while (validIndex(extra) && guard++ < 10000) {
                if (visited[static_cast<size_t>(extra)])
                    return Fail(error, "NetImmerse KF extra data chain contains a cycle");
                visited[static_cast<size_t>(extra)] = 1;
                const ImmBlock &block = blocks[static_cast<size_t>(extra)];
                if (block.kind == ImmBlock::Kind::TextKeyExtra) {
                    out.textKeys.insert(out.textKeys.end(), block.textKeys.begin(), block.textKeys.end());
                } else if (block.kind == ImmBlock::Kind::StringExtra) {
                    boneNames.push_back(block.stringValue);
                }
                extra = block.nextRef;
            }
            visited.assign(blocks.size(), 0);
            int32_t controller = rootBlock.controllerRef;
            size_t index = 0;
            guard = 0;
            while (validIndex(controller) && guard++ < 10000) {
                if (visited[static_cast<size_t>(controller)])
                    return Fail(error, "NetImmerse KF controller chain contains a cycle");
                visited[static_cast<size_t>(controller)] = 1;
                const ImmBlock &ctrl = blocks[static_cast<size_t>(controller)];
                if (ctrl.kind != ImmBlock::Kind::KeyframeController)
                    break;
                if (index < boneNames.size())
                    appendTrack(boneNames[index], controller);
                ++index;
                controller = ctrl.nextRef;
            }
        } else if (rootBlock.kind == ImmBlock::Kind::Sequence) {
            if (validIndex(rootBlock.extraRef)) {
                const ImmBlock &keys = blocks[static_cast<size_t>(rootBlock.extraRef)];
                if (keys.kind == ImmBlock::Kind::TextKeyExtra)
                    out.textKeys = keys.textKeys;
            }
            for (const auto &entry : rootBlock.controlledBlocks)
                appendTrack(entry.first, entry.second);
        }
    }
    if (out.tracks.empty())
        return Fail(error, "NetImmerse KF contains no keyframe tracks");
    return true;
}

} // namespace

bool NifReader::Parse(const uint8_t *data, size_t size, NifModel &out, std::string &error)
{
    out = NifModel{};
    error.clear();
    if (data != nullptr && size >= 4 && std::memcmp(data, "NNIF", 4) == 0)
        return Fail(error, "custom NNIF container rejected: only real Gamebryo 20.2.0.7 and NetImmerse 4.0.0.2 NIF files are supported");
    if (data != nullptr && size >= 34 &&
        (std::memcmp(data, "NetImmerse File Format, Version 4.", 34) == 0 ||
         std::memcmp(data, "NetImmerse File Format, Version 3.", 34) == 0))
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
        if (!IsNifNodeType(rootType) && !IsNifShapeType(rootType))
            continue;
        if (!ParseNodeBlock(ctx, root, ctx.identity, 0, error))
            return false;
    }
    // Fallout 4 / Starfield bhkNPCollisionObject/bhkPhysicsSystem carry hknp binary payloads.
    // Route supported TAG0 hknp payloads through TranslateHknpPhysicsSystem; skip unsupported cleanly.
    if (ctx.collisionRef >= 0 && h.bsVersion < kNifBsVersionFallout4) {
        if (static_cast<size_t>(ctx.collisionRef) >= h.blocks.size()) {
            if (h.bsVersion < kNifBsVersionSkyrimSe)
                return Fail(error, "collision object reference out of range");
        } else {
            std::vector<BhkBlockView> views;
            views.reserve(h.blocks.size());
            for (const Block &b : h.blocks)
                views.push_back(BhkBlockView{b.type.c_str(), b.data, b.size});
            auto collisionBodyBlock = [&](uint32_t collisionObjectIndex) -> uint32_t {
                if (collisionObjectIndex >= h.blocks.size())
                    return 0xffffffffu;
                const Block &cb = h.blocks[collisionObjectIndex];
                if (cb.data == nullptr || cb.size < 10u)
                    return 0xffffffffu;
                return uint32_t(cb.data[6]) | (uint32_t(cb.data[7]) << 8) |
                       (uint32_t(cb.data[8]) << 16) | (uint32_t(cb.data[9]) << 24);
            };
            BhkBodyDesc body;
            std::string bhkError;
            if (TranslateBhkCollisionObject(views.data(), views.size(), static_cast<uint32_t>(ctx.collisionRef),
                                            h.bsVersion, body, bhkError)) {
                ConvertBhkToEngine(body, h.bsVersion);
                ApplyCollisionOwnerXform(ctx.collisionXform, body);
                out.collision = body;
                out.hasCollision = true;
                out.primaryCollisionBodyBlock = collisionBodyBlock(static_cast<uint32_t>(ctx.collisionRef));
                out.collisionBodies.push_back(std::move(body));
                out.collisionBodyBlocks.push_back(out.primaryCollisionBodyBlock);
            } else if (h.bsVersion < kNifBsVersionSkyrimSe && h.bsVersion != kNifBsVersionOblivion &&
                       h.version > 0x0A000102u && bhkError.find("bhkAabbPhantom") == std::string::npos) {
                return Fail(error, "bhk collision translation failed: " + bhkError);
            }
            // Additional collision bodies owned by reachable nodes (ragdolls, carts, articulated props).
            std::vector<int32_t> ownerObjects;
            ownerObjects.reserve(ctx.collisionOwners.size());
            for (const auto &entry : ctx.collisionOwners)
                ownerObjects.push_back(entry.first);
            std::sort(ownerObjects.begin(), ownerObjects.end());
            for (int32_t collisionObject : ownerObjects) {
                if (collisionObject < 0 || static_cast<size_t>(collisionObject) >= h.blocks.size() ||
                    collisionObject == ctx.collisionRef)
                    continue;
                BhkBodyDesc extra;
                std::string extraError;
                if (!TranslateBhkCollisionObject(views.data(), views.size(),
                                                 static_cast<uint32_t>(collisionObject), h.bsVersion, extra,
                                                 extraError))
                    continue;
                const uint32_t bodyBlock = collisionBodyBlock(static_cast<uint32_t>(collisionObject));
                if (bodyBlock == 0xffffffffu ||
                    std::find(out.collisionBodyBlocks.begin(), out.collisionBodyBlocks.end(), bodyBlock) !=
                        out.collisionBodyBlocks.end())
                    continue;
                ConvertBhkToEngine(extra, h.bsVersion);
                ApplyCollisionOwnerXform(ctx.collisionOwners[collisionObject], extra);
                out.collisionBodies.push_back(std::move(extra));
                out.collisionBodyBlocks.push_back(bodyBlock);
            }
            std::vector<BhkConstraintDesc> rawConstraints;
            std::string constraintError;
            if (!out.collisionBodies.empty() &&
                TranslateBhkConstraints(views.data(), views.size(), h.bsVersion, rawConstraints, constraintError)) {
                for (BhkConstraintDesc &c : rawConstraints) {
                    if (std::find(out.collisionBodyBlocks.begin(), out.collisionBodyBlocks.end(), c.entityBlockA) ==
                            out.collisionBodyBlocks.end() ||
                        std::find(out.collisionBodyBlocks.begin(), out.collisionBodyBlocks.end(), c.entityBlockB) ==
                            out.collisionBodyBlocks.end())
                        continue;
                    ConvertConstraintToEngine(c, h.bsVersion);
                    out.constraints.push_back(c);
                }
            }
        }
    } else if (h.bsVersion >= kNifBsVersionFallout4) {
        // Prefer bhkNPCollisionObject -> dataRef -> bhkPhysicsSystem when present.
        int32_t physSysRef = -1;
        for (const Block &b : h.blocks) {
            if (b.type == "bhkNPCollisionObject" && b.data != nullptr && b.size >= 10) {
                const uint32_t dRaw = uint32_t(b.data[6]) | (uint32_t(b.data[7]) << 8) |
                                      (uint32_t(b.data[8]) << 16) | (uint32_t(b.data[9]) << 24);
                const int32_t dRef = static_cast<int32_t>(dRaw);
                if (dRef >= 0 && static_cast<size_t>(dRef) < h.blocks.size() &&
                    h.blocks[static_cast<size_t>(dRef)].type == "bhkPhysicsSystem") {
                    physSysRef = dRef;
                    break;
                }
            }
        }
        auto tryPhysSys = [&](const Block &b) -> bool {
            if (b.type != "bhkPhysicsSystem" || b.data == nullptr || b.size < 8)
                return false;
            BhkShapeDesc hknpShape;
            std::string hknpError;
            out.hasCollisionBlock = true;
            if (TranslateHknpPhysicsSystem(b.data, b.size, hknpShape, hknpError)) {
                BhkBodyDesc body;
                body.shape = std::move(hknpShape);
                body.dynamic = false;
                ConvertBhkToEngine(body, h.bsVersion);
                ApplyCollisionOwnerXform(ctx.collisionXform, body);
                out.collision = std::move(body);
                out.hasCollision = true;
                out.collisionDecodeFailed = false;
                out.collisionDecodeError.clear();
                return true;
            }
            out.collisionDecodeFailed = true;
            if (out.collisionDecodeError.empty())
                out.collisionDecodeError = hknpError;
            return false;
        };
        if (physSysRef >= 0) {
            tryPhysSys(h.blocks[static_cast<size_t>(physSysRef)]);
        } else {
            for (const Block &b : h.blocks) {
                if (b.type == "bhkPhysicsSystem" && b.data != nullptr && b.size >= 8) {
                    if (tryPhysSys(b))
                        break;
                }
            }
        }
    }
    const bool starfieldExternal = h.bsVersion >= kNifBsVersionStarfield && !out.shapes.empty();
    if ((out.shapes.empty() && !out.hasCollision && out.connectPoints.empty()) ||
        (!out.shapes.empty() && !starfieldExternal && (out.vertices.empty() || out.indices.empty())))
        return Fail(error, "NIF contains no supported geometry");
    out.particleEmitters = h.particleEmitters;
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

bool NifReader::ParseSseSkeleton(const uint8_t *data, size_t size, std::vector<NifBone> &out, std::string &error)
{
    out.clear();
    error.clear();
    if (data == nullptr || size < 16)
        return Fail(error, "empty or truncated skeleton NIF");
    Header h;
    if (!ParseHeader(data, size, h, error))
        return false;
    struct Pending {
        uint32_t block = 0;
        int32_t parent = -1;
    };
    std::vector<Pending> stack;
    for (auto it = h.rootIndices.rbegin(); it != h.rootIndices.rend(); ++it)
        stack.push_back({*it, -1});
    std::vector<uint8_t> visited(h.blocks.size(), 0);
    while (!stack.empty()) {
        const Pending cur = stack.back();
        stack.pop_back();
        if (cur.block >= h.blocks.size() || visited[cur.block])
            continue;
        visited[cur.block] = 1;
        const Block &block = h.blocks[cur.block];
        if (!IsNifNodeType(block.type))
            continue;
        Cursor c(block.data, block.size);
        NodeHeader node;
        if (!ReadObjectPrefix(c, h, node, error))
            return false;
        const uint32_t numChildren = c.U32();
        if (!c.ok || numChildren > 100000u || !c.Has(size_t(numChildren) * 4u))
            return Fail(error, "invalid skeleton NiNode child list");
        std::vector<int32_t> children;
        children.reserve(numChildren);
        for (uint32_t i = 0; i < numChildren; ++i)
            children.push_back(c.I32());
        if (out.size() >= 256u)
            return Fail(error, "skeleton exceeds 256 bones");
        NifBone bone;
        bone.name = node.name;
        bone.parentIndex = cur.parent;
        // Starfield CE2 skeleton.nif (bsVersion >= 173) is already in Z-up metres -> engine Y-up metres
        // (do NOT apply the legacy 0.01f cm->m factor).
        bone.translation = (h.bsVersion >= kNifBsVersionStarfield)
                               ? Vec3{node.translation[0], node.translation[2], -node.translation[1]}
                               : GameToEnginePoint(node.translation[0], node.translation[1], node.translation[2]);
        bone.rotation = EngineQuatFromGame(GameQuatFromMatrix(node.rotation));
        bone.scale = node.scale;
        const int32_t boneIndex = static_cast<int32_t>(out.size());
        out.push_back(std::move(bone));
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (*it >= 0)
                stack.push_back({static_cast<uint32_t>(*it), boneIndex});
        }
    }
    if (out.empty())
        return Fail(error, "skeleton NIF contains no NiNode bones");
    return true;
}

bool NifReader::ParseKf(const uint8_t *data, size_t size, NifSequence &out, std::string &error)
{
    out = NifSequence{};
    error.clear();
    if (data == nullptr || size < 16)
        return Fail(error, "empty or truncated KF file");
    if (std::memcmp(data, "NetImmerse File Format", 22) != 0)
        return Fail(error, "not a NetImmerse 4.0.0.2 KF file");
    return ParseKfImm4(data, size, out, error);
}

bool NifReader::LoadKfFile(const std::string &path, NifSequence &out, std::string &error)
{
    out = NifSequence{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open KF '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > 64ll * 1024ll * 1024ll)
        return Fail(error, "KF '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return Fail(error, "failed to read KF '" + path + "'");
    if (!ParseKf(bytes.data(), bytes.size(), out, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

} // namespace openck
