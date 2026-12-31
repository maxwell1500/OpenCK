#include "io/HkxReader.hpp"

#include "anim/AnimStateMachine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace openck {
namespace {

constexpr uint32_t kHkxMagic0 = 0x57E0E057u;
constexpr uint32_t kHkxMagic1 = 0x10C0C010u;

bool Fail(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

bool ReadU8(const uint8_t *data, size_t size, size_t off, uint8_t &out)
{
    if (off >= size)
        return false;
    out = data[off];
    return true;
}

bool ReadU16(const uint8_t *data, size_t size, size_t off, uint16_t &out, bool bigEndian = false)
{
    if (off + 2 > size)
        return false;
    out = bigEndian
              ? static_cast<uint16_t>((static_cast<uint16_t>(data[off]) << 8) | static_cast<uint16_t>(data[off + 1]))
              : static_cast<uint16_t>(data[off]) | (static_cast<uint16_t>(data[off + 1]) << 8);
    return true;
}

bool ReadU32(const uint8_t *data, size_t size, size_t off, uint32_t &out, bool bigEndian = false)
{
    if (off + 4 > size)
        return false;
    out = bigEndian
              ? ((static_cast<uint32_t>(data[off]) << 24) | (static_cast<uint32_t>(data[off + 1]) << 16) |
                 (static_cast<uint32_t>(data[off + 2]) << 8) | static_cast<uint32_t>(data[off + 3]))
              : (static_cast<uint32_t>(data[off]) | (static_cast<uint32_t>(data[off + 1]) << 8) |
                 (static_cast<uint32_t>(data[off + 2]) << 16) | (static_cast<uint32_t>(data[off + 3]) << 24));
    return true;
}

bool ReadF32(const uint8_t *data, size_t size, size_t off, float &out, bool bigEndian = false)
{
    uint32_t bits = 0;
    if (!ReadU32(data, size, off, bits, bigEndian))
        return false;
    std::memcpy(&out, &bits, sizeof(out));
    return std::isfinite(out);
}

std::string ReadCString(const uint8_t *data, size_t size, size_t off, size_t limit = 256)
{
    if (off >= size)
        return {};
    const size_t end = std::min(size, off + limit);
    size_t len = 0;
    while (off + len < end && data[off + len] != 0)
        ++len;
    return std::string(reinterpret_cast<const char *>(data + off), len);
}

uint32_t AlignUp(uint32_t value, uint32_t alignment)
{
    return alignment <= 1 ? value : (value + alignment - 1u) & ~(alignment - 1u);
}

struct Packfile {
    const uint8_t *data = nullptr;
    size_t size = 0;
    uint32_t ptrSize = 0;
    bool bigEndian = false;
    uint32_t classNamesStart = 0;
    uint32_t dataStart = 0;
    uint32_t dataEnd = 0;
    uint32_t dataSize = 0;
    std::unordered_map<uint32_t, uint32_t> localFixups;
    std::unordered_map<uint32_t, uint32_t> globalFixups;
    std::vector<std::pair<uint32_t, std::string>> objects;

    bool ResolveFixup(uint32_t src, uint32_t &dst) const
    {
        if (const auto it = localFixups.find(src); it != localFixups.end()) {
            dst = it->second;
            return true;
        }
        if (const auto it = globalFixups.find(src); it != globalFixups.end()) {
            dst = it->second;
            return true;
        }
        return false;
    }

    bool FindObject(const char *className, uint32_t &outRel) const
    {
        for (const auto &entry : objects) {
            if (entry.second == className) {
                outRel = entry.first;
                return true;
            }
        }
        return false;
    }

    bool ReadArray(uint32_t objectRel, uint32_t fieldOff, uint32_t &contentRel, uint32_t &count,
                   std::string *error) const
    {
        const uint64_t countOff = uint64_t(objectRel) + fieldOff + ptrSize;
        uint32_t c = 0;
        if (countOff + 4 > dataSize ||
            !ReadU32(data, dataEnd, dataStart + static_cast<size_t>(countOff), c, bigEndian)) {
            return Fail(error, "HKX array count is out of bounds");
        }
        if (c > 10000000u)
            return Fail(error, "HKX array count is unreasonable");
        contentRel = 0;
        count = c;
        if (c == 0)
            return true;
        uint32_t dst = 0;
        if (!ResolveFixup(objectRel + fieldOff, dst) || dst >= dataSize)
            return Fail(error, "HKX array pointer has no local/global fixup");
        contentRel = dst;
        return true;
    }
};

bool ParsePackfile(const uint8_t *data, size_t size, Packfile &pf, std::string *error)
{
    if (data == nullptr || size < 0x40)
        return Fail(error, "HKX file is truncated");
    if (data[0x11] != 0 && data[0x11] != 1)
        return Fail(error, "invalid HKX endianness flag");
    const bool bigEndian = (data[0x11] == 0);
    uint32_t magic0 = 0, magic1 = 0, numSections = 0;
    ReadU32(data, size, 0, magic0, bigEndian);
    ReadU32(data, size, 4, magic1, bigEndian);
    if (magic0 != kHkxMagic0 || magic1 != kHkxMagic1) {
        // Fallback: header magic is always stored in little-endian order on some Havok tools.
        uint32_t m0Le = 0, m1Le = 0;
        ReadU32(data, size, 0, m0Le, false);
        ReadU32(data, size, 4, m1Le, false);
        if (m0Le != kHkxMagic0 || m1Le != kHkxMagic1)
            return Fail(error, "not a Havok packfile (bad HKX magic)");
    }
    const uint32_t ptrSize = data[0x10];
    if (ptrSize != 4 && ptrSize != 8)
        return Fail(error, "unsupported HKX pointer size");
    if (!ReadU32(data, size, 0x14, numSections, bigEndian) || numSections < 3 || numSections > 16)
        return Fail(error, "invalid HKX section count");
    if (0x40u + size_t(numSections) * 0x30u > size)
        return Fail(error, "HKX section headers are truncated");

    uint32_t cnStart = 0, dataStart = 0, dataEnd = 0;
    uint32_t localAbs = 0, globalAbs = 0, virtualAbs = 0, exportsAbs = 0;
    uint32_t dataSectionIndex = 0;
    bool haveCn = false, haveData = false;
    for (uint32_t i = 0; i < numSections; ++i) {
        const size_t base = 0x40u + size_t(i) * 0x30u;
        // Real Skyrim SE packfiles store the 20-byte section tag at the start of the header;
        // synthetic/older fixtures place it at +16.
        std::string name = ReadCString(data, base + 0x20u, base, 20);
        if (name.rfind("__", 0) != 0) {
            const std::string alt = ReadCString(data, base + 0x20u, base + 16u, 16);
            if (alt.rfind("__", 0) == 0)
                name = alt;
        }
        uint32_t absStart = 0, localOff = 0, globalOff = 0, virtualOff = 0, exportsOff = 0, endOff = 0;
        if (!ReadU32(data, size, base + 0x14, absStart, bigEndian) ||
            !ReadU32(data, size, base + 0x18, localOff, bigEndian) ||
            !ReadU32(data, size, base + 0x1C, globalOff, bigEndian) ||
            !ReadU32(data, size, base + 0x20, virtualOff, bigEndian) ||
            !ReadU32(data, size, base + 0x24, exportsOff, bigEndian) ||
            !ReadU32(data, size, base + 0x2C, endOff, bigEndian)) {
            return Fail(error, "HKX section header is truncated");
        }
        if (name == "__classnames__") {
            cnStart = absStart;
            haveCn = true;
        } else if (name == "__data__") {
            dataStart = absStart;
            localAbs = absStart + localOff;
            globalAbs = absStart + globalOff;
            virtualAbs = absStart + virtualOff;
            exportsAbs = absStart + exportsOff;
            dataEnd = absStart + endOff;
            dataSectionIndex = i;
            haveData = true;
        }
    }
    if (!haveCn || !haveData)
        return Fail(error, "HKX packfile is missing __data__ or __classnames__");
    if (dataEnd > size || dataStart > dataEnd || localAbs < dataStart || globalAbs < localAbs ||
        virtualAbs < globalAbs || exportsAbs < virtualAbs || exportsAbs > dataEnd) {
        return Fail(error, "HKX section offsets are out of bounds");
    }
    pf.data = data;
    pf.size = size;
    pf.ptrSize = ptrSize;
    pf.bigEndian = bigEndian;
    pf.classNamesStart = cnStart;
    pf.dataStart = dataStart;
    pf.dataEnd = dataEnd;
    pf.dataSize = dataEnd - dataStart;

    for (size_t pos = localAbs; pos + 8 <= globalAbs; pos += 8) {
        uint32_t src = 0, dst = 0;
        if (!ReadU32(data, size, pos, src, bigEndian) || !ReadU32(data, size, pos + 4, dst, bigEndian))
            return Fail(error, "HKX local fixup table is truncated");
        if (src == 0xFFFFFFFFu)
            break;
        pf.localFixups[src] = dst;
    }
    for (size_t pos = globalAbs; pos + 12 <= virtualAbs; pos += 12) {
        uint32_t src = 0, sectionIndex = 0, dst = 0;
        if (!ReadU32(data, size, pos, src, bigEndian) || !ReadU32(data, size, pos + 4, sectionIndex, bigEndian) ||
            !ReadU32(data, size, pos + 8, dst, bigEndian))
            return Fail(error, "HKX global fixup table is truncated");
        if (src == 0xFFFFFFFFu)
            break;
        if (sectionIndex == dataSectionIndex && dst < pf.dataSize)
            pf.globalFixups[src] = dst;
    }
    for (size_t pos = virtualAbs; pos + 12 <= exportsAbs; pos += 12) {
        uint32_t src = 0, sectionIndex = 0, nameOff = 0;
        if (!ReadU32(data, size, pos, src, bigEndian) ||
            !ReadU32(data, size, pos + 4, sectionIndex, bigEndian) ||
            !ReadU32(data, size, pos + 8, nameOff, bigEndian)) {
            return Fail(error, "HKX virtual fixup table is truncated");
        }
        if (src == 0xFFFFFFFFu)
            break;
        const size_t nameAbs = size_t(cnStart) + nameOff;
        if (nameAbs >= size)
            return Fail(error, "HKX virtual fixup class name is out of bounds");
        pf.objects.emplace_back(src, ReadCString(data, size, nameAbs));
    }
    if (pf.objects.empty())
        return Fail(error, "HKX packfile has no objects");
    return true;
}

bool NormalizeQuat(std::array<float, 4> &q)
{
    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(len > 1.0e-8f) || !std::isfinite(len)) {
        q = {0.0f, 0.0f, 0.0f, 1.0f};
        return false;
    }
    for (float &v : q)
        v /= len;
    return true;
}

struct BlobCursor {
    const uint8_t *data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    bool ok = true;
    bool bigEndian = false;

    bool Need(size_t n)
    {
        if (!ok || pos > size || n > size - pos) {
            ok = false;
            return false;
        }
        return true;
    }
    uint8_t U8()
    {
        if (!Need(1))
            return 0;
        return data[pos++];
    }
    uint16_t U16()
    {
        if (!Need(2))
            return 0;
        const uint16_t v = bigEndian
                               ? static_cast<uint16_t>((static_cast<uint16_t>(data[pos]) << 8) |
                                                       static_cast<uint16_t>(data[pos + 1]))
                               : static_cast<uint16_t>(data[pos]) | (static_cast<uint16_t>(data[pos + 1]) << 8);
        pos += 2;
        return v;
    }
    uint32_t U32()
    {
        if (!Need(4))
            return 0;
        const uint32_t v =
            bigEndian
                ? ((static_cast<uint32_t>(data[pos]) << 24) | (static_cast<uint32_t>(data[pos + 1]) << 16) |
                   (static_cast<uint32_t>(data[pos + 2]) << 8) | static_cast<uint32_t>(data[pos + 3]))
                : (static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1]) << 8) |
                   (static_cast<uint32_t>(data[pos + 2]) << 16) | (static_cast<uint32_t>(data[pos + 3]) << 24));
        pos += 4;
        return v;
    }
    float F32()
    {
        const uint32_t bits = U32();
        float v = 0.0f;
        std::memcpy(&v, &bits, sizeof(v));
        if (!std::isfinite(v))
            ok = false;
        return v;
    }
    void Align(size_t alignment)
    {
        if (alignment > 1)
            pos = (pos + alignment - 1) & ~(alignment - 1);
    }
};

int FindKnotSpan(int degree, float value, int numCp, const std::vector<float> &knots)
{
    if (numCp <= 0 || knots.empty())
        return 0;
    const int last = std::min(numCp, static_cast<int>(knots.size()) - 1);
    if (value >= knots[static_cast<size_t>(last)])
        return std::max(0, last - 1);
    int low = degree;
    int high = numCp;
    int mid = (low + high) / 2;
    for (int iter = 0; iter < 100; ++iter) {
        if (mid < 0 || mid + 1 >= static_cast<int>(knots.size()))
            return std::clamp(mid, 0, last - 1);
        if (value < knots[static_cast<size_t>(mid)]) {
            high = mid;
        } else if (value >= knots[static_cast<size_t>(mid + 1)]) {
            low = mid;
        } else {
            break;
        }
        mid = (low + high) / 2;
    }
    return std::clamp(mid, 0, std::max(0, last - 1));
}

void BasisValues(int span, int degree, float t, const std::vector<float> &knots, std::array<float, 16> &out)
{
    out.fill(0.0f);
    out[0] = 1.0f;
    const int n = std::min(degree + 1, 16);
    for (int i = 1; i <= degree && i < 16; ++i) {
        for (int j = i - 1; j >= 0; --j) {
            const int k0 = span - j;
            const int k1 = span + i - j;
            const float denom = (k0 >= 0 && k1 >= 0 && k1 < static_cast<int>(knots.size()) &&
                                 k0 < static_cast<int>(knots.size()))
                                    ? knots[static_cast<size_t>(k1)] - knots[static_cast<size_t>(k0)]
                                    : 0.0f;
            const float a = (denom >= 1.0e-10f && k0 >= 0 && k0 < static_cast<int>(knots.size()))
                                ? (t - knots[static_cast<size_t>(k0)]) / denom
                                : 0.0f;
            const float tmp = out[static_cast<size_t>(j)] * a;
            if (j + 1 < n)
                out[static_cast<size_t>(j + 1)] += out[static_cast<size_t>(j)] - tmp;
            out[static_cast<size_t>(j)] = tmp;
        }
    }
}

float EvalSplineScalar(int span, int degree, float t, const std::vector<float> &knots,
                       const std::vector<float> &cp)
{
    if (cp.empty())
        return 0.0f;
    if (cp.size() == 1)
        return cp[0];
    std::array<float, 16> basis{};
    BasisValues(span, degree, t, knots, basis);
    float result = 0.0f;
    for (int i = 0; i <= degree && i < 16; ++i) {
        const int idx = span - i;
        if (idx >= 0 && idx < static_cast<int>(cp.size()))
            result += cp[static_cast<size_t>(idx)] * basis[static_cast<size_t>(i)];
    }
    return result;
}

std::array<float, 4> EvalSplineQuat(int span, int degree, float t, const std::vector<float> &knots,
                                    const std::vector<std::array<float, 4>> &cp)
{
    std::array<float, 4> result{0.0f, 0.0f, 0.0f, 0.0f};
    if (cp.empty())
        return {0.0f, 0.0f, 0.0f, 1.0f};
    if (cp.size() == 1)
        return cp[0];
    std::array<float, 16> basis{};
    BasisValues(span, degree, t, knots, basis);
    for (int i = 0; i <= degree && i < 16; ++i) {
        const int idx = span - i;
        if (idx < 0 || idx >= static_cast<int>(cp.size()))
            continue;
        for (int d = 0; d < 4; ++d)
            result[static_cast<size_t>(d)] += cp[static_cast<size_t>(idx)][static_cast<size_t>(d)] *
                                              basis[static_cast<size_t>(i)];
    }
    NormalizeQuat(result);
    return result;
}

std::array<float, 4> ReadQuat(BlobCursor &cur, int fmt)
{
    std::array<float, 4> q{0.0f, 0.0f, 0.0f, 1.0f};
    if (fmt == 0) {
        const uint32_t cval = cur.U32();
        constexpr uint32_t rMask = (1u << 10) - 1u;
        const float rFrac = 1.0f / float(rMask);
        float R = float((cval >> 18) & rMask) * rFrac;
        R = 1.0f - R * R;
        const float phiTheta = float(cval & 0x3FFFFu);
        float phi = std::floor(std::sqrt(phiTheta));
        float theta = 0.0f;
        if (phi > 0.0f) {
            theta = (3.14159265358979323846f / 4.0f) * (phiTheta - phi * phi) / phi;
            phi = (3.14159265358979323846f / 2.0f / 511.0f) * phi;
        }
        const float magnitude = std::sqrt(std::max(0.0f, 1.0f - R * R));
        const float sp = std::sin(phi), cp = std::cos(phi), st = std::sin(theta), ct = std::cos(theta);
        q = {sp * ct * magnitude, sp * st * magnitude, cp * magnitude, R};
        const uint32_t signs[4] = {0x10000000u, 0x20000000u, 0x40000000u, 0x80000000u};
        for (int i = 0; i < 4; ++i) {
            if ((cval & signs[i]) != 0)
                q[static_cast<size_t>(i)] = -q[static_cast<size_t>(i)];
        }
        NormalizeQuat(q);
    } else if (fmt == 1) {
        if (!cur.Need(5)) {
            cur.ok = false;
            return q;
        }
        const uint8_t *p = cur.data + cur.pos;
        const uint64_t raw = uint64_t(p[0]) | (uint64_t(p[1]) << 8) | (uint64_t(p[2]) << 16) |
                             (uint64_t(p[3]) << 24) | (uint64_t(p[4]) << 32);
        cur.pos += 5;
        constexpr float kFractal = 0.000345436f;
        const float vals[3] = {float(int(raw & 0xFFFu) - 2049) * kFractal,
                               float(int((raw >> 12) & 0xFFFu) - 2049) * kFractal,
                               float(int((raw >> 24) & 0xFFFu) - 2049) * kFractal};
        const float sumSq = vals[0] * vals[0] + vals[1] * vals[1] + vals[2] * vals[2];
        float w = std::sqrt(std::max(0.0f, 1.0f - sumSq));
        if ((raw >> 38) & 1u)
            w = -w;
        const uint32_t shift = static_cast<uint32_t>((raw >> 36) & 3u);
        if (shift == 0)
            q = {w, vals[0], vals[1], vals[2]};
        else if (shift == 1)
            q = {vals[0], w, vals[1], vals[2]};
        else if (shift == 2)
            q = {vals[0], vals[1], w, vals[2]};
        else
            q = {vals[0], vals[1], vals[2], w};
        NormalizeQuat(q);
    } else if (fmt == 2) {
        const uint16_t xRaw = cur.U16(), yRaw = cur.U16(), zRaw = cur.U16();
        constexpr float kFractal = 0.000043161f;
        constexpr int kMask = (1 << 15) - 1;
        constexpr int kHalf = kMask >> 1;
        const uint32_t shift = ((uint32_t(yRaw) >> 14) & 2u) | ((uint32_t(xRaw) >> 15) & 1u);
        const bool rSign = ((zRaw >> 15) & 1u) != 0;
        const float vals[3] = {float((int(xRaw) & kMask) - kHalf) * kFractal,
                               float((int(yRaw) & kMask) - kHalf) * kFractal,
                               float((int(zRaw) & kMask) - kHalf) * kFractal};
        const float sumSq = vals[0] * vals[0] + vals[1] * vals[1] + vals[2] * vals[2];
        float w = std::sqrt(std::max(0.0f, 1.0f - sumSq));
        if (rSign)
            w = -w;
        if (shift == 0)
            q = {w, vals[0], vals[1], vals[2]};
        else if (shift == 1)
            q = {vals[0], w, vals[1], vals[2]};
        else if (shift == 2)
            q = {vals[0], vals[1], w, vals[2]};
        else
            q = {vals[0], vals[1], vals[2], w};
        NormalizeQuat(q);
    } else if (fmt == 5) {
        q = {cur.F32(), cur.F32(), cur.F32(), cur.F32()};
        NormalizeQuat(q);
    } else {
        cur.ok = false;
    }
    return q;
}

int QuatAlignment(int fmt)
{
    switch (fmt) {
    case 0: return 4;
    case 1: return 1;
    case 2: return 2;
    case 3: return 1;
    case 4: return 2;
    default: return 4;
    }
}

bool DecompressSpline(const uint8_t *blob, size_t blobSize, int32_t numTracks, int32_t numFrames,
                      int32_t numBlocks, int32_t maxFramesPerBlock, int32_t maskAndQuantSize,
                      const std::vector<uint32_t> &blockOffsets, std::vector<HkxAnimationTrack> &tracks,
                      std::string *error, bool bigEndian = false)
{
    if (numTracks <= 0 || numFrames <= 0 || numBlocks <= 0 || maxFramesPerBlock <= 1)
        return Fail(error, "HKX spline animation has invalid dimensions");
    if (blockOffsets.size() < static_cast<size_t>(numBlocks))
        return Fail(error, "HKX spline animation block offsets are missing");
    if (maskAndQuantSize < numTracks * 4)
        maskAndQuantSize = static_cast<int32_t>(AlignUp(static_cast<uint32_t>(numTracks * 4), 4));
    tracks.assign(static_cast<size_t>(numTracks), HkxAnimationTrack{});
    for (auto &t : tracks) {
        t.translations.reserve(static_cast<size_t>(numFrames) * 3u);
        t.rotations.reserve(static_cast<size_t>(numFrames) * 4u);
        t.scales.reserve(static_cast<size_t>(numFrames) * 3u);
    }

    for (int32_t block = 0; block < numBlocks; ++block) {
        const uint32_t blockStart = blockOffsets[static_cast<size_t>(block)];
        const int32_t firstFrame = block * (maxFramesPerBlock - 1);
        if (firstFrame >= numFrames)
            return Fail(error, "HKX spline block starts past the frame count");
        const int32_t framesInBlock = std::min(maxFramesPerBlock, numFrames - firstFrame);
        const int32_t skip = block > 0 ? 1 : 0;
        if (size_t(blockStart) >= blobSize ||
            size_t(blockStart) + size_t(maskAndQuantSize) > blobSize)
            return Fail(error, "HKX spline block is out of bounds");

        std::vector<std::array<uint8_t, 4>> masks(static_cast<size_t>(numTracks));
        for (int32_t t = 0; t < numTracks; ++t) {
            const size_t off = size_t(blockStart) + size_t(t) * 4u;
            masks[static_cast<size_t>(t)] = {blob[off], blob[off + 1], blob[off + 2], blob[off + 3]};
        }
        BlobCursor cur{blob, blobSize, size_t(blockStart) + size_t(maskAndQuantSize), true, bigEndian};

        for (int32_t trackIdx = 0; trackIdx < numTracks && cur.ok; ++trackIdx) {
            HkxAnimationTrack &track = tracks[static_cast<size_t>(trackIdx)];
            const std::array<uint8_t, 4> &mask = masks[static_cast<size_t>(trackIdx)];
            const int posQuant = mask[0] & 0x03;
            const int rotQuant = (mask[0] >> 2) & 0x0F;
            const int scaleQuant = (mask[0] >> 6) & 0x03;
            const uint8_t posFlags = mask[1];
            const uint8_t rotFlags = mask[2];
            const uint8_t scaleFlags = mask[3];
            auto posType = [&](int axis) {
                if ((posFlags >> (axis + 4)) & 1u)
                    return 2; // spline
                if ((posFlags >> axis) & 1u)
                    return 1; // static
                return 0;     // identity
            };
            auto scaleType = [&](int axis) {
                if ((scaleFlags >> (axis + 4)) & 1u)
                    return 2;
                if ((scaleFlags >> axis) & 1u)
                    return 1;
                return 0;
            };
            int rotType = 0;
            if (((rotFlags >> 4) & 0x0Fu) != 0)
                rotType = 2;
            else if ((rotFlags & 0x0Fu) != 0)
                rotType = 1;

            std::vector<std::array<float, 3>> posFrames;
            const bool anyPosSpline = posType(0) == 2 || posType(1) == 2 || posType(2) == 2;
            if (anyPosSpline) {
                const uint16_t numItems = cur.U16();
                const uint8_t degree = cur.U8();
                if (degree > 8 || numItems > 4096) {
                    cur.ok = false;
                    break;
                }
                const int numKnots = int(numItems) + int(degree) + 2;
                if (!cur.Need(static_cast<size_t>(numKnots))) {
                    cur.ok = false;
                    break;
                }
                std::vector<float> knots(static_cast<size_t>(numKnots));
                for (int i = 0; i < numKnots; ++i)
                    knots[static_cast<size_t>(i)] = float(cur.U8());
                cur.Align(4);
                struct AxisInfo {
                    int type = 0;
                    float min = 0.0f;
                    float max = 0.0f;
                };
                std::array<AxisInfo, 3> axes{};
                for (int axis = 0; axis < 3; ++axis) {
                    axes[static_cast<size_t>(axis)].type = posType(axis);
                    if (axes[static_cast<size_t>(axis)].type == 2) {
                        axes[static_cast<size_t>(axis)].min = cur.F32();
                        axes[static_cast<size_t>(axis)].max = cur.F32();
                    } else if (axes[static_cast<size_t>(axis)].type == 1) {
                        axes[static_cast<size_t>(axis)].min = cur.F32();
                        axes[static_cast<size_t>(axis)].max = axes[static_cast<size_t>(axis)].min;
                    }
                }
                std::array<std::vector<float>, 3> cps;
                for (int cp = 0; cp < int(numItems) + 1; ++cp) {
                    for (int axis = 0; axis < 3; ++axis) {
                        const AxisInfo &info = axes[static_cast<size_t>(axis)];
                        if (info.type != 2)
                            continue;
                        const float q = posQuant == 0 ? float(cur.U8()) / 255.0f : float(cur.U16()) / 65535.0f;
                        cps[static_cast<size_t>(axis)].push_back(info.min + (info.max - info.min) * q);
                    }
                }
                cur.Align(4);
                posFrames.reserve(static_cast<size_t>(framesInBlock));
                for (int32_t f = 0; f < framesInBlock; ++f) {
                    std::array<float, 3> p{0.0f, 0.0f, 0.0f};
                    const float ft = float(f);
                    for (int axis = 0; axis < 3; ++axis) {
                        const AxisInfo &info = axes[static_cast<size_t>(axis)];
                        if (info.type == 2) {
                            const std::vector<float> &axisCp = cps[static_cast<size_t>(axis)];
                            const int span =
                                FindKnotSpan(degree, ft, static_cast<int>(axisCp.size()), knots);
                            p[static_cast<size_t>(axis)] = EvalSplineScalar(span, degree, ft, knots, axisCp);
                        } else if (info.type == 1) {
                            p[static_cast<size_t>(axis)] = info.min;
                        }
                    }
                    posFrames.push_back(p);
                }
            } else {
                std::array<float, 3> p{0.0f, 0.0f, 0.0f};
                for (int axis = 0; axis < 3; ++axis) {
                    if (posType(axis) == 1)
                        p[static_cast<size_t>(axis)] = cur.F32();
                }
                posFrames.assign(static_cast<size_t>(framesInBlock), p);
            }
            cur.Align(4);
            for (int32_t f = skip; f < framesInBlock; ++f)
                track.translations.insert(track.translations.end(), posFrames[static_cast<size_t>(f)].begin(),
                                          posFrames[static_cast<size_t>(f)].end());

            std::vector<std::array<float, 4>> rotFrames;
            const int qAlign = QuatAlignment(rotQuant);
            if (rotType == 2) {
                const uint16_t numItems = cur.U16();
                const uint8_t degree = cur.U8();
                if (degree > 8 || numItems > 4096) {
                    cur.ok = false;
                    break;
                }
                const int numKnots = int(numItems) + int(degree) + 2;
                if (!cur.Need(static_cast<size_t>(numKnots))) {
                    cur.ok = false;
                    break;
                }
                std::vector<float> knots(static_cast<size_t>(numKnots));
                for (int i = 0; i < numKnots; ++i)
                    knots[static_cast<size_t>(i)] = float(cur.U8());
                if (qAlign > 1)
                    cur.Align(static_cast<size_t>(qAlign));
                std::vector<std::array<float, 4>> cps;
                cps.reserve(size_t(numItems) + 1);
                for (int i = 0; i < int(numItems) + 1; ++i) {
                    std::array<float, 4> q = ReadQuat(cur, rotQuant);
                    if (!cps.empty()) {
                        float dot = 0.0f;
                        for (int d = 0; d < 4; ++d)
                            dot += q[static_cast<size_t>(d)] * cps.back()[static_cast<size_t>(d)];
                        if (dot < 0.0f) {
                            for (float &v : q)
                                v = -v;
                        }
                    }
                    cps.push_back(q);
                }
                rotFrames.reserve(static_cast<size_t>(framesInBlock));
                for (int32_t f = 0; f < framesInBlock; ++f) {
                    const float ft = float(f);
                    const int span = FindKnotSpan(degree, ft, static_cast<int>(cps.size()), knots);
                    rotFrames.push_back(EvalSplineQuat(span, degree, ft, knots, cps));
                }
            } else if (rotType == 1) {
                if (qAlign > 1)
                    cur.Align(static_cast<size_t>(qAlign));
                const std::array<float, 4> q = ReadQuat(cur, rotQuant);
                rotFrames.assign(static_cast<size_t>(framesInBlock), q);
            } else {
                rotFrames.assign(static_cast<size_t>(framesInBlock), {0.0f, 0.0f, 0.0f, 1.0f});
            }
            cur.Align(4);
            for (int32_t f = skip; f < framesInBlock; ++f)
                track.rotations.insert(track.rotations.end(), rotFrames[static_cast<size_t>(f)].begin(),
                                       rotFrames[static_cast<size_t>(f)].end());

            std::vector<std::array<float, 3>> scaleFrames;
            const bool anyScaleSpline = scaleType(0) == 2 || scaleType(1) == 2 || scaleType(2) == 2;
            if (anyScaleSpline) {
                const uint16_t numItems = cur.U16();
                const uint8_t degree = cur.U8();
                if (degree > 8 || numItems > 4096) {
                    cur.ok = false;
                    break;
                }
                const int numKnots = int(numItems) + int(degree) + 2;
                if (!cur.Need(static_cast<size_t>(numKnots))) {
                    cur.ok = false;
                    break;
                }
                std::vector<float> knots(static_cast<size_t>(numKnots));
                for (int i = 0; i < numKnots; ++i)
                    knots[static_cast<size_t>(i)] = float(cur.U8());
                cur.Align(4);
                struct AxisInfo {
                    int type = 0;
                    float min = 1.0f;
                    float max = 1.0f;
                };
                std::array<AxisInfo, 3> axes{};
                for (int axis = 0; axis < 3; ++axis) {
                    axes[static_cast<size_t>(axis)].type = scaleType(axis);
                    if (axes[static_cast<size_t>(axis)].type == 2) {
                        axes[static_cast<size_t>(axis)].min = cur.F32();
                        axes[static_cast<size_t>(axis)].max = cur.F32();
                    } else if (axes[static_cast<size_t>(axis)].type == 1) {
                        axes[static_cast<size_t>(axis)].min = cur.F32();
                        axes[static_cast<size_t>(axis)].max = axes[static_cast<size_t>(axis)].min;
                    }
                }
                std::array<std::vector<float>, 3> cps;
                for (int cp = 0; cp < int(numItems) + 1; ++cp) {
                    for (int axis = 0; axis < 3; ++axis) {
                        const AxisInfo &info = axes[static_cast<size_t>(axis)];
                        if (info.type != 2)
                            continue;
                        const float q =
                            scaleQuant == 0 ? float(cur.U8()) / 255.0f : float(cur.U16()) / 65535.0f;
                        cps[static_cast<size_t>(axis)].push_back(info.min + (info.max - info.min) * q);
                    }
                }
                cur.Align(4);
                scaleFrames.reserve(static_cast<size_t>(framesInBlock));
                for (int32_t f = 0; f < framesInBlock; ++f) {
                    std::array<float, 3> s{1.0f, 1.0f, 1.0f};
                    const float ft = float(f);
                    for (int axis = 0; axis < 3; ++axis) {
                        const AxisInfo &info = axes[static_cast<size_t>(axis)];
                        if (info.type == 2) {
                            const std::vector<float> &axisCp = cps[static_cast<size_t>(axis)];
                            const int span =
                                FindKnotSpan(degree, ft, static_cast<int>(axisCp.size()), knots);
                            s[static_cast<size_t>(axis)] = EvalSplineScalar(span, degree, ft, knots, axisCp);
                        } else if (info.type == 1) {
                            s[static_cast<size_t>(axis)] = info.min;
                        }
                    }
                    scaleFrames.push_back(s);
                }
            } else {
                std::array<float, 3> s{1.0f, 1.0f, 1.0f};
                for (int axis = 0; axis < 3; ++axis) {
                    if (scaleType(axis) == 1)
                        s[static_cast<size_t>(axis)] = cur.F32();
                }
                scaleFrames.assign(static_cast<size_t>(framesInBlock), s);
            }
            cur.Align(4);
            for (int32_t f = skip; f < framesInBlock; ++f)
                track.scales.insert(track.scales.end(), scaleFrames[static_cast<size_t>(f)].begin(),
                                    scaleFrames[static_cast<size_t>(f)].end());
        }
        if (!cur.ok)
            return Fail(error, "HKX spline track data is truncated or malformed");
    }
    for (const HkxAnimationTrack &track : tracks) {
        if (track.translations.size() != size_t(numFrames) * 3u ||
            track.rotations.size() != size_t(numFrames) * 4u ||
            track.scales.size() != size_t(numFrames) * 3u) {
            return Fail(error, "HKX spline tracks did not produce the expected frame count");
        }
    }
    return true;
}

bool ReadBeU32(const uint8_t *data, size_t size, size_t off, uint32_t &out)
{
    if (off > size || size - off < 4u)
        return false;
    out = (static_cast<uint32_t>(data[off]) << 24) | (static_cast<uint32_t>(data[off + 1]) << 16) |
          (static_cast<uint32_t>(data[off + 2]) << 8) | static_cast<uint32_t>(data[off + 3]);
    return true;
}

bool ReadHkVarUInt(const uint8_t *data, size_t end, size_t &pos, uint32_t &out)
{
    if (pos >= end)
        return false;
    const uint8_t b0 = data[pos++];
    if ((b0 & 0x80u) == 0u) {
        out = b0;
        return true;
    }
    if ((b0 & 0xC0u) == 0x80u) {
        if (pos >= end)
            return false;
        out = (static_cast<uint32_t>(b0 & 0x3Fu) << 8) | static_cast<uint32_t>(data[pos++]);
        return true;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        if (end - pos < 2u)
            return false;
        out = (static_cast<uint32_t>(b0 & 0x1Fu) << 16) | (static_cast<uint32_t>(data[pos]) << 8) |
              static_cast<uint32_t>(data[pos + 1]);
        pos += 2u;
        return true;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (end - pos < 3u)
            return false;
        out = (static_cast<uint32_t>(b0 & 0x0Fu) << 24) | (static_cast<uint32_t>(data[pos]) << 16) |
              (static_cast<uint32_t>(data[pos + 1]) << 8) | static_cast<uint32_t>(data[pos + 2]);
        pos += 3u;
        return true;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (end - pos < 4u)
            return false;
        out = (static_cast<uint32_t>(data[pos]) << 24) | (static_cast<uint32_t>(data[pos + 1]) << 16) |
              (static_cast<uint32_t>(data[pos + 2]) << 8) | static_cast<uint32_t>(data[pos + 3]);
        pos += 4u;
        return true;
    }
    return false;
}

void SplitNullStrings(const uint8_t *data, size_t offset, size_t length, std::vector<std::string> &out)
{
    size_t pos = offset;
    const size_t end = offset + length;
    while (pos < end) {
        const size_t start = pos;
        while (pos < end && data[pos] != 0)
            ++pos;
        if (pos > start)
            out.emplace_back(reinterpret_cast<const char *>(data + start), pos - start);
        if (pos < end)
            ++pos;
    }
}

bool ParseTagTnam(const uint8_t *data, size_t offset, size_t length, const std::vector<std::string> &typeNames,
                  std::vector<std::string> &typeTable, std::string *error)
{
    typeTable.clear();
    typeTable.emplace_back(); // slot 0 is null/invalid in Havok TAG0
    if (length == 0)
        return true;
    size_t pos = offset;
    const size_t end = offset + length;
    uint32_t typeCount = 0;
    if (!ReadHkVarUInt(data, end, pos, typeCount))
        return Fail(error, "TAG0 TNAM chunk is truncated");
    if (typeCount > 100000u)
        return Fail(error, "TAG0 TNAM type count is unreasonable");
    if (typeCount == 0)
        return true;
    typeTable.reserve(typeCount);
    for (uint32_t i = 1; i < typeCount; ++i) {
        uint32_t nameIndex = 0;
        uint32_t numArgs = 0;
        if (!ReadHkVarUInt(data, end, pos, nameIndex) || !ReadHkVarUInt(data, end, pos, numArgs))
            return Fail(error, "TAG0 TNAM type entry is truncated");
        if (numArgs > 64u)
            return Fail(error, "TAG0 TNAM template argument count is unreasonable");
        for (uint32_t a = 0; a < numArgs; ++a) {
            uint32_t argName = 0;
            uint32_t argValue = 0;
            if (!ReadHkVarUInt(data, end, pos, argName) || !ReadHkVarUInt(data, end, pos, argValue))
                return Fail(error, "TAG0 TNAM template argument is truncated");
        }
        if (nameIndex < typeNames.size())
            typeTable.push_back(typeNames[nameIndex]);
        else
            typeTable.emplace_back();
    }
    return true;
}

bool ParseTagfileChunkTree(const uint8_t *data, size_t fileSize, size_t start, size_t end,
                           const std::string &parentFourcc, HkxTagfileInfo &info,
                           std::vector<std::string> &typeTable, std::string *error)
{
    size_t pos = start;
    while (pos < end) {
        if (end - pos < 8u)
            return Fail(error, "TAG0 " + parentFourcc + " child chunk header is truncated");
        uint32_t sizeAndFlags = 0;
        if (!ReadBeU32(data, fileSize, pos, sizeAndFlags))
            return Fail(error, "TAG0 " + parentFourcc + " child chunk header is truncated");
        const uint32_t flags = (sizeAndFlags >> 24) & 0xFFu;
        const uint32_t chunkSize = sizeAndFlags & 0x00FFFFFFu;
        if (chunkSize < 8u)
            return Fail(error, "TAG0 chunk size is smaller than 8-byte header");
        if (chunkSize > end - pos)
            return Fail(error, "TAG0 chunk length exceeds parent bounds");
        const std::string fourcc(reinterpret_cast<const char *>(data + pos + 4u), 4u);
        const size_t payloadOff = pos + 8u;
        const size_t payloadSize = chunkSize - 8u;
        info.sections.push_back(HkxTagSection{fourcc, flags, payloadOff, payloadSize});

        if (parentFourcc == "TAG0") {
            if (fourcc == "SDKV") {
                size_t len = payloadSize;
                while (len > 0 && data[payloadOff + len - 1u] == 0)
                    --len;
                info.sdkVersion.assign(reinterpret_cast<const char *>(data + payloadOff), len);
            } else if (fourcc == "DATA") {
                info.hasData = true;
                info.dataOffset = payloadOff;
                info.dataSize = payloadSize;
            } else if (fourcc == "TYPE") {
                info.hasType = true;
                if (!ParseTagfileChunkTree(data, fileSize, payloadOff, payloadOff + payloadSize, "TYPE", info,
                                           typeTable, error))
                    return false;
            } else if (fourcc == "INDX") {
                info.hasIndex = true;
                if (!ParseTagfileChunkTree(data, fileSize, payloadOff, payloadOff + payloadSize, "INDX", info,
                                           typeTable, error))
                    return false;
            }
        } else if (parentFourcc == "TYPE") {
            if (fourcc == "TSTR") {
                SplitNullStrings(data, payloadOff, payloadSize, info.typeNames);
            } else if (fourcc == "FSTR") {
                SplitNullStrings(data, payloadOff, payloadSize, info.fieldNames);
            } else if (fourcc == "TNAM") {
                if (!ParseTagTnam(data, payloadOff, payloadSize, info.typeNames, typeTable, error))
                    return false;
            } else if (fourcc == "TPTR" || fourcc == "TBDY") {
                // Recorded in info.sections with strict framing bounds verified above.
            }
        } else if (parentFourcc == "INDX") {
            if (fourcc == "ITEM") {
                if (payloadSize % 12u != 0u)
                    return Fail(error, "TAG0 ITEM chunk size is not a multiple of 12 bytes");
                const size_t itemCount = payloadSize / 12u;
                info.items.reserve(info.items.size() + itemCount);
                for (size_t i = 0; i < itemCount; ++i) {
                    const size_t rec = payloadOff + i * 12u;
                    HkxTagItem item;
                    ReadU32(data, fileSize, rec, item.typeAndFlags);
                    ReadU32(data, fileSize, rec + 4u, item.dataOffset);
                    ReadU32(data, fileSize, rec + 8u, item.count);
                    if (item.count > 10000000u)
                        return Fail(error, "TAG0 ITEM record count is unreasonable");
                    info.items.push_back(item);
                }
            } else if (fourcc == "PTCH") {
                size_t p = payloadOff;
                const size_t pEnd = payloadOff + payloadSize;
                while (p < pEnd) {
                    if (pEnd - p == 4u) {
                        uint32_t pad = 0;
                        ReadU32(data, fileSize, p, pad);
                        if (pad == 0u)
                            break;
                    }
                    if (pEnd - p < 8u)
                        return Fail(error, "TAG0 PTCH chunk is truncated");
                    uint32_t patchType = 0;
                    uint32_t patchCount = 0;
                    ReadU32(data, fileSize, p, patchType);
                    ReadU32(data, fileSize, p + 4u, patchCount);
                    (void)patchType;
                    p += 8u;
                    if (static_cast<size_t>(patchCount) > (pEnd - p) / 4u)
                        return Fail(error, "TAG0 PTCH offset table is truncated");
                    p += static_cast<size_t>(patchCount) * 4u;
                }
            }
        }
        pos += chunkSize;
    }
    return true;
}

bool ParseTagfileInternal(const uint8_t *data, size_t size, HkxTagfileInfo &info,
                          std::vector<std::string> &typeTable, std::string *error)
{
    info = HkxTagfileInfo{};
    typeTable.clear();
    if (data == nullptr || size < 8u)
        return Fail(error, "TAG0 file is truncated");
    uint32_t rootHeader = 0;
    if (!ReadBeU32(data, size, 0, rootHeader))
        return Fail(error, "TAG0 root chunk header is truncated");
    if (std::memcmp(data + 4, "TAG0", 4) != 0)
        return Fail(error, "not a Havok TAG0 tagfile");
    const uint32_t rootFlags = (rootHeader >> 24) & 0xFFu;
    const uint32_t rootSize = rootHeader & 0x00FFFFFFu;
    if (rootSize < 8u)
        return Fail(error, "TAG0 root chunk size is smaller than 8-byte header");
    if (rootSize > size)
        return Fail(error, "TAG0 root chunk is truncated");
    info.sections.push_back(HkxTagSection{"TAG0", rootFlags, 8u, static_cast<size_t>(rootSize - 8u)});
    if (!ParseTagfileChunkTree(data, size, 8u, rootSize, "TAG0", info, typeTable, error))
        return false;
    return true;
}

std::string ResolveTagTypeName(const HkxTagItem &item, const std::vector<std::string> &typeTable)
{
    const uint32_t typeIdx = item.typeAndFlags & 0x00FFFFFFu;
    if (typeIdx < typeTable.size())
        return typeTable[typeIdx];
    return {};
}

bool ParseTagfileSkeleton(const uint8_t *data, size_t size, HkxSkeleton &out, std::string *error)
{
    out = HkxSkeleton{};
    HkxTagfileInfo info;
    std::vector<std::string> typeTable;
    if (!ParseTagfileInternal(data, size, info, typeTable, error))
        return false;
    out.sdkVersion = info.sdkVersion;
    if (!info.hasData)
        return Fail(error, "TAG0 file is missing DATA chunk");
    if (!info.hasIndex)
        return Fail(error, "TAG0 file is missing INDX chunk");

    bool haveSkeleton = false;
    uint32_t expectedBones = 0;
    std::vector<std::string> charStrings;
    for (const HkxTagItem &item : info.items) {
        if (item.dataOffset > info.dataSize)
            return Fail(error, "TAG0 ITEM data offset is out of bounds");
        const std::string typeName = ResolveTagTypeName(item, typeTable);
        if (typeName == "hkaSkeleton") {
            haveSkeleton = true;
        } else if (typeName == "hkaBone") {
            if (item.count > 4096u)
                return Fail(error, "TAG0 skeleton has too many bones");
            if (item.count > expectedBones)
                expectedBones = item.count;
        } else if (typeName == "hkInt16" || typeName == "int16") {
            if (item.count > 4096u)
                return Fail(error, "TAG0 skeleton has too many parent indices");
            if (static_cast<size_t>(item.count) > (info.dataSize - item.dataOffset) / 2u)
                return Fail(error, "TAG0 parent index array is out of bounds");
            out.parents.clear();
            out.parents.reserve(item.count);
            const size_t base = info.dataOffset + item.dataOffset;
            for (uint32_t i = 0; i < item.count; ++i) {
                uint16_t v = 0;
                ReadU16(data, size, base + static_cast<size_t>(i) * 2u, v);
                out.parents.push_back(static_cast<int16_t>(v));
            }
        } else if (typeName == "hkQsTransform") {
            if (item.count > 4096u)
                return Fail(error, "TAG0 skeleton has too many reference poses");
            constexpr size_t kStride = 48u;
            if (static_cast<size_t>(item.count) > (info.dataSize - item.dataOffset) / kStride)
                return Fail(error, "TAG0 reference pose array is out of bounds");
            out.referencePose.clear();
            out.referencePose.reserve(item.count);
            const size_t base = info.dataOffset + item.dataOffset;
            for (uint32_t i = 0; i < item.count; ++i) {
                const size_t p = base + static_cast<size_t>(i) * kStride;
                HkxSkeletonPose pose;
                if (!ReadF32(data, size, p + 0u, pose.translation.x) ||
                    !ReadF32(data, size, p + 4u, pose.translation.y) ||
                    !ReadF32(data, size, p + 8u, pose.translation.z) ||
                    !ReadF32(data, size, p + 16u, pose.rotation.x) ||
                    !ReadF32(data, size, p + 20u, pose.rotation.y) ||
                    !ReadF32(data, size, p + 24u, pose.rotation.z) ||
                    !ReadF32(data, size, p + 28u, pose.rotation.w) ||
                    !ReadF32(data, size, p + 32u, pose.scale.x) ||
                    !ReadF32(data, size, p + 36u, pose.scale.y) ||
                    !ReadF32(data, size, p + 40u, pose.scale.z)) {
                    return Fail(error, "TAG0 reference pose contains a non-finite value");
                }
                out.referencePose.push_back(pose);
            }
        } else if (typeName == "char") {
            if (static_cast<size_t>(item.count) > info.dataSize - item.dataOffset)
                return Fail(error, "TAG0 string item is out of bounds");
            const size_t base = info.dataOffset + item.dataOffset;
            size_t len = item.count;
            while (len > 0 && data[base + len - 1u] == 0)
                --len;
            charStrings.emplace_back(reinterpret_cast<const char *>(data + base), len);
        }
    }

    if (!haveSkeleton)
        return Fail(error, "TAG0 file has no hkaSkeleton");
    if (expectedBones > 0 && charStrings.size() == static_cast<size_t>(expectedBones) + 1u) {
        out.name = charStrings[0];
        out.bones.assign(charStrings.begin() + 1, charStrings.end());
    } else if (expectedBones > 0 && charStrings.size() >= static_cast<size_t>(expectedBones)) {
        out.bones.assign(charStrings.begin(),
                         charStrings.begin() + static_cast<std::vector<std::string>::difference_type>(expectedBones));
    } else if (expectedBones == 0 && charStrings.size() >= 2u && charStrings.size() - 1u == out.parents.size()) {
        out.name = charStrings[0];
        out.bones.assign(charStrings.begin() + 1, charStrings.end());
    } else {
        out.bones = std::move(charStrings);
    }
    if (out.bones.empty())
        return Fail(error, "TAG0 hkaSkeleton contains no bones");
    return true;
}

bool ParseTagfileAnimation(const uint8_t *data, size_t size, HkxAnimation &out, std::string *error)
{
    out = HkxAnimation{};
    HkxTagfileInfo info;
    std::vector<std::string> typeTable;
    if (!ParseTagfileInternal(data, size, info, typeTable, error))
        return false;
    out.sdkVersion = info.sdkVersion;
    if (!info.hasData)
        return Fail(error, "TAG0 file is missing DATA chunk");
    if (!info.hasIndex)
        return Fail(error, "TAG0 file is missing INDX chunk");

    const HkxTagItem *animItem = nullptr;
    bool isSpline = false;
    const HkxTagItem *bindItem = nullptr;
    const HkxTagItem *blockOffItem = nullptr;
    const HkxTagItem *blobItem = nullptr;
    const HkxTagItem *trackToBoneItem = nullptr;

    for (const HkxTagItem &item : info.items) {
        if (item.dataOffset > info.dataSize)
            return Fail(error, "TAG0 ITEM data offset is out of bounds");
        const std::string typeName = ResolveTagTypeName(item, typeTable);
        if (animItem == nullptr && typeName == "hkaSplineCompressedAnimation") {
            animItem = &item;
            isSpline = true;
        } else if (animItem == nullptr && typeName == "hkaAnimation") {
            animItem = &item;
            isSpline = false;
        } else if (bindItem == nullptr && typeName == "hkaAnimationBinding") {
            bindItem = &item;
        } else if (blockOffItem == nullptr && (typeName == "hkUint32" || typeName == "uint32")) {
            blockOffItem = &item;
        } else if (blobItem == nullptr && (typeName == "hkUint8" || typeName == "uint8")) {
            blobItem = &item;
        } else if (trackToBoneItem == nullptr && (typeName == "hkInt16" || typeName == "int16")) {
            trackToBoneItem = &item;
        }
    }

    if (animItem == nullptr)
        return Fail(error, "TAG0 file has no hkaSplineCompressedAnimation or hkaAnimation");

    const size_t animBase = info.dataOffset + animItem->dataOffset;
    const size_t avail = info.dataSize - animItem->dataOffset;
    if (avail < 32u)
        return Fail(error, "TAG0 animation header is truncated");

    uint32_t durationBits = 0, numTracks = 0, numFloatTracks = 0;
    ReadU32(data, size, animBase + 20u, durationBits);
    ReadU32(data, size, animBase + 24u, numTracks);
    ReadU32(data, size, animBase + 28u, numFloatTracks);
    (void)numFloatTracks;
    std::memcpy(&out.duration, &durationBits, sizeof(out.duration));
    if (!std::isfinite(out.duration) || out.duration < 0.0f)
        return Fail(error, "TAG0 animation duration is invalid");
    if (numTracks == 0u || numTracks > 4096u)
        return Fail(error, "TAG0 animation track count is invalid");
    out.numTracks = static_cast<int32_t>(numTracks);

    uint32_t maskAndQuantSize = 0;
    if (isSpline) {
        if (avail < 84u)
            return Fail(error, "TAG0 spline animation header is truncated");
        uint32_t numFrames = 0, numBlocks = 0, maxFrames = 0;
        uint32_t blockDurBits = 0, frameDurBits = 0;
        ReadU32(data, size, animBase + 56u, numFrames);
        ReadU32(data, size, animBase + 60u, numBlocks);
        ReadU32(data, size, animBase + 64u, maxFrames);
        ReadU32(data, size, animBase + 68u, maskAndQuantSize);
        ReadU32(data, size, animBase + 72u, blockDurBits);
        ReadU32(data, size, animBase + 80u, frameDurBits);
        std::memcpy(&out.blockDuration, &blockDurBits, sizeof(out.blockDuration));
        std::memcpy(&out.frameDuration, &frameDurBits, sizeof(out.frameDuration));
        if (!std::isfinite(out.blockDuration) || !std::isfinite(out.frameDuration))
            return Fail(error, "TAG0 animation contains a non-finite duration");
        if (numFrames > 200000u || numBlocks > 10000u)
            return Fail(error, "TAG0 animation dimensions are invalid");
        out.numFrames = static_cast<int32_t>(numFrames);
        out.numBlocks = static_cast<int32_t>(numBlocks);
        out.maxFramesPerBlock = static_cast<int32_t>(maxFrames);

        if (blockOffItem != nullptr && blobItem != nullptr && numFrames > 0u && numBlocks > 0u && maxFrames > 1u) {
            if (blockOffItem->count < numBlocks)
                return Fail(error, "TAG0 spline block offset array is too short");
            if (static_cast<size_t>(blockOffItem->count) > (info.dataSize - blockOffItem->dataOffset) / 4u)
                return Fail(error, "TAG0 spline block offset array is out of bounds");
            if (static_cast<size_t>(blobItem->count) > info.dataSize - blobItem->dataOffset)
                return Fail(error, "TAG0 spline data blob is out of bounds");
            std::vector<uint32_t> blockOffsets(numBlocks);
            const size_t offBase = info.dataOffset + blockOffItem->dataOffset;
            for (uint32_t i = 0; i < numBlocks; ++i)
                ReadU32(data, size, offBase + static_cast<size_t>(i) * 4u, blockOffsets[i]);
            const uint8_t *blob = data + info.dataOffset + blobItem->dataOffset;
            if (!DecompressSpline(blob, blobItem->count, out.numTracks, out.numFrames, out.numBlocks,
                                  out.maxFramesPerBlock, static_cast<int32_t>(maskAndQuantSize), blockOffsets,
                                  out.tracks, error)) {
                return false;
            }
        }
    }

    if (trackToBoneItem != nullptr && trackToBoneItem->count > 0u) {
        if (trackToBoneItem->count > 4096u ||
            static_cast<size_t>(trackToBoneItem->count) > (info.dataSize - trackToBoneItem->dataOffset) / 2u) {
            return Fail(error, "TAG0 track-to-bone mapping is out of bounds");
        }
        out.trackToBone.resize(trackToBoneItem->count);
        const size_t base = info.dataOffset + trackToBoneItem->dataOffset;
        for (uint32_t i = 0; i < trackToBoneItem->count; ++i) {
            uint16_t v = 0;
            ReadU16(data, size, base + static_cast<size_t>(i) * 2u, v);
            out.trackToBone[i] = static_cast<int16_t>(v);
        }
    }
    if (bindItem != nullptr && info.dataSize - bindItem->dataOffset >= 64u) {
        uint32_t blend = 0;
        if (ReadU32(data, size, info.dataOffset + bindItem->dataOffset + 56u, blend))
            out.blendHint = static_cast<int32_t>(blend);
    }
    return true;
}

} // namespace

HkxContainerFormat HkxReader::DetectFormat(const uint8_t *data, size_t size)
{
    if (data == nullptr || size < 8u)
        return HkxContainerFormat::Unknown;
    uint32_t magic0 = 0, magic1 = 0;
    ReadU32(data, size, 0, magic0, false);
    ReadU32(data, size, 4, magic1, false);
    if (magic0 == kHkxMagic0 && magic1 == kHkxMagic1)
        return HkxContainerFormat::Packfile2010;
    ReadU32(data, size, 0, magic0, true);
    ReadU32(data, size, 4, magic1, true);
    if (magic0 == kHkxMagic0 && magic1 == kHkxMagic1)
        return HkxContainerFormat::Packfile2010;
    if (std::memcmp(data + 4, "TAG0", 4) == 0)
        return HkxContainerFormat::Tagfile2014Plus;
    return HkxContainerFormat::Unknown;
}

bool HkxReader::ParseTagfileInfo(const uint8_t *data, size_t size, HkxTagfileInfo &out, std::string *error)
{
    std::vector<std::string> typeTable;
    return ParseTagfileInternal(data, size, out, typeTable, error);
}

bool HkxReader::ParseSkeleton(const uint8_t *data, size_t size, HkxSkeleton &out, std::string *error)
{
    if (DetectFormat(data, size) == HkxContainerFormat::Tagfile2014Plus)
        return ParseTagfileSkeleton(data, size, out, error);
    out = HkxSkeleton{};
    Packfile pf;
    if (!ParsePackfile(data, size, pf, error))
        return false;
    uint32_t rel = 0;
    if (!pf.FindObject("hkaSkeleton", rel))
        return Fail(error, "HKX file has no hkaSkeleton");
    const uint32_t P = pf.ptrSize;
    const uint32_t arr = P + 8;
    const uint32_t base = 2 * P;
    const uint32_t nameField = base;
    const uint32_t parentsField = nameField + P;
    const uint32_t bonesField = parentsField + arr;
    const uint32_t poseField = bonesField + arr;

    uint32_t nameDst = 0;
    if (pf.ResolveFixup(rel + nameField, nameDst))
        out.name = ReadCString(data, pf.dataEnd, pf.dataStart + nameDst);

    uint32_t contentRel = 0, count = 0;
    uint32_t outCount = 0;
    if (pf.ReadArray(rel, parentsField, contentRel, count, error) && count > 0) {
        (void)outCount;
        if (count > 4096u)
            return Fail(error, "HKX skeleton has too many parent indices");
        if (size_t(pf.dataStart) + size_t(contentRel) + size_t(count) * 2u > pf.dataEnd)
            return Fail(error, "HKX parent index array is out of bounds");
        out.parents.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t v = 0;
            ReadU16(data, size, pf.dataStart + contentRel + size_t(i) * 2u, v, pf.bigEndian);
            out.parents.push_back(static_cast<int16_t>(v));
        }
    }

    if (pf.ReadArray(rel, bonesField, contentRel, count, error) && count > 0) {
        if (count > 4096u)
            return Fail(error, "HKX skeleton has too many bones");
        const uint32_t stride = P == 8 ? 16u : 8u;
        if (size_t(pf.dataStart) + size_t(contentRel) + size_t(count) * stride > pf.dataEnd)
            return Fail(error, "HKX bone array is out of bounds");
        out.bones.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t boneRel = contentRel + i * stride;
            uint32_t boneDst = 0;
            if (!pf.ResolveFixup(boneRel, boneDst)) {
                out.bones.emplace_back();
            } else {
                out.bones.push_back(ReadCString(data, pf.dataEnd, pf.dataStart + boneDst));
            }
        }
    }

    if (pf.ReadArray(rel, poseField, contentRel, count, error) && count > 0) {
        if (count > 4096u)
            return Fail(error, "HKX skeleton has too many reference poses");
        constexpr uint32_t stride = 0x30u;
        if (size_t(pf.dataStart) + size_t(contentRel) + size_t(count) * stride > pf.dataEnd)
            return Fail(error, "HKX reference pose array is out of bounds");
        out.referencePose.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const size_t p = size_t(pf.dataStart) + contentRel + size_t(i) * stride;
            HkxSkeletonPose pose;
            ReadF32(data, size, p + 0, pose.translation.x, pf.bigEndian);
            ReadF32(data, size, p + 4, pose.translation.y, pf.bigEndian);
            ReadF32(data, size, p + 8, pose.translation.z, pf.bigEndian);
            ReadF32(data, size, p + 16, pose.rotation.x, pf.bigEndian);
            ReadF32(data, size, p + 20, pose.rotation.y, pf.bigEndian);
            ReadF32(data, size, p + 24, pose.rotation.z, pf.bigEndian);
            ReadF32(data, size, p + 28, pose.rotation.w, pf.bigEndian);
            ReadF32(data, size, p + 32, pose.scale.x, pf.bigEndian);
            ReadF32(data, size, p + 36, pose.scale.y, pf.bigEndian);
            ReadF32(data, size, p + 40, pose.scale.z, pf.bigEndian);
            out.referencePose.push_back(pose);
        }
    }
    if (out.bones.empty())
        return Fail(error, "HKX skeleton contains no bones");
    return true;
}

bool HkxReader::ParseAnimation(const uint8_t *data, size_t size, HkxAnimation &out, std::string *error)
{
    if (DetectFormat(data, size) == HkxContainerFormat::Tagfile2014Plus)
        return ParseTagfileAnimation(data, size, out, error);
    out = HkxAnimation{};
    Packfile pf;
    if (!ParsePackfile(data, size, pf, error))
        return false;
    uint32_t rel = 0;
    if (!pf.FindObject("hkaSplineCompressedAnimation", rel))
        return Fail(error, "HKX file has no hkaSplineCompressedAnimation");
    const uint32_t P = pf.ptrSize;
    const uint32_t arr = P + 8;
    const uint32_t base = 2 * P;
    const size_t animAbs = size_t(pf.dataStart) + rel;
    auto u32At = [&](uint32_t off, uint32_t &v) {
        return ReadU32(data, size, animAbs + off, v, pf.bigEndian);
    };
    auto f32At = [&](uint32_t off, float &v) {
        return ReadF32(data, size, animAbs + off, v, pf.bigEndian);
    };

    uint32_t durationBits = 0, numTracks = 0, numFloatTracks = 0, numFrames = 0, numBlocks = 0;
    uint32_t maxFrames = 0, maskAndQuantSize = 0, blockDurBits = 0, frameDurBits = 0;
    if (!u32At(base + 4, durationBits) || !u32At(base + 8, numTracks) || !u32At(base + 12, numFloatTracks) ||
        !u32At(base + 16 + P + arr, numFrames) || !u32At(base + 16 + P + arr + 4, numBlocks) ||
        !u32At(base + 16 + P + arr + 8, maxFrames) || !u32At(base + 16 + P + arr + 12, maskAndQuantSize) ||
        !u32At(base + 16 + P + arr + 16, blockDurBits) || !u32At(base + 16 + P + arr + 24, frameDurBits)) {
        return Fail(error, "HKX animation header is truncated");
    }
    (void)numFloatTracks;
    std::memcpy(&out.blockDuration, &blockDurBits, sizeof(out.blockDuration));
    std::memcpy(&out.frameDuration, &frameDurBits, sizeof(out.frameDuration));
    std::memcpy(&out.duration, &durationBits, sizeof(out.duration));
    if (!std::isfinite(out.duration) || !std::isfinite(out.blockDuration) || !std::isfinite(out.frameDuration))
        return Fail(error, "HKX animation header contains a non-finite duration");
    if (numTracks == 0 || numTracks > 4096 || numFrames == 0 || numFrames > 200000 || numBlocks == 0 ||
        numBlocks > 10000 || maxFrames <= 1) {
        return Fail(error, "HKX animation dimensions are invalid");
    }
    out.numTracks = static_cast<int32_t>(numTracks);
    out.numFrames = static_cast<int32_t>(numFrames);
    out.numBlocks = static_cast<int32_t>(numBlocks);
    out.maxFramesPerBlock = static_cast<int32_t>(maxFrames);

    const uint32_t splineBase = base + 16 + P + arr;
    const uint32_t blockOffsetsField = AlignUp(splineBase + 28, P);
    const uint32_t floatBlockOffsetsField = blockOffsetsField + arr;
    const uint32_t transformOffsetsField = floatBlockOffsetsField + arr;
    const uint32_t floatOffsetsField = transformOffsetsField + arr;
    const uint32_t dataField = floatOffsetsField + arr;

    uint32_t contentRel = 0, count = 0;
    if (!pf.ReadArray(rel, blockOffsetsField, contentRel, count, error))
        return false;
    if (count < static_cast<uint32_t>(numBlocks))
        return Fail(error, "HKX block offset array is too short");
    std::vector<uint32_t> blockOffsets(count);
    if (size_t(pf.dataStart) + size_t(contentRel) + size_t(count) * 4u > pf.dataEnd)
        return Fail(error, "HKX block offset array is out of bounds");
    for (uint32_t i = 0; i < count; ++i)
        ReadU32(data, size, size_t(pf.dataStart) + contentRel + size_t(i) * 4u, blockOffsets[i], pf.bigEndian);
    blockOffsets.resize(static_cast<size_t>(numBlocks));

    if (!pf.ReadArray(rel, dataField, contentRel, count, error))
        return false;
    if (count == 0 || size_t(pf.dataStart) + size_t(contentRel) + size_t(count) > pf.dataEnd)
        return Fail(error, "HKX spline data blob is missing or out of bounds");
    const uint8_t *blob = data + pf.dataStart + contentRel;
    const size_t blobSize = count;

    if (!DecompressSpline(blob, blobSize, out.numTracks, out.numFrames, out.numBlocks, out.maxFramesPerBlock,
                          static_cast<int32_t>(maskAndQuantSize), blockOffsets, out.tracks, error, pf.bigEndian))
        return false;

    uint32_t bindRel = 0;
    if (pf.FindObject("hkaAnimationBinding", bindRel)) {
        const uint32_t idxField = base + 2 * P;
        const uint32_t fslotField = idxField + arr;
        const uint32_t blendField = fslotField + arr;
        uint32_t idxContent = 0, idxCount = 0;
        if (pf.ReadArray(bindRel, idxField, idxContent, idxCount, error) && idxCount > 0) {
            if (idxCount > 4096u || size_t(pf.dataStart) + idxContent + size_t(idxCount) * 2u > pf.dataEnd)
                return Fail(error, "HKX binding track-to-bone array is invalid");
            out.trackToBone.resize(idxCount);
            for (uint32_t i = 0; i < idxCount; ++i) {
                uint16_t v = 0;
                ReadU16(data, size, pf.dataStart + idxContent + size_t(i) * 2u, v, pf.bigEndian);
                out.trackToBone[i] = static_cast<int16_t>(v);
            }
        }
        uint32_t blend = 0;
        if (ReadU32(data, size, pf.dataStart + bindRel + blendField, blend, pf.bigEndian))
            out.blendHint = static_cast<int32_t>(blend);
    }
    return true;
}

bool HkxReader::ParseBehaviorGraph(const uint8_t *data, size_t size, HkxBehaviorGraph &out, std::string *error)
{
    out = HkxBehaviorGraph{};
    Packfile pf;
    if (!ParsePackfile(data, size, pf, error))
        return false;
    out.sdkVersion = ReadCString(data, size, 0x28, 16);
    const size_t dataSize = pf.dataSize;
    const uint8_t *dbase = data + pf.dataStart;
    (void)dbase;

    auto readU32Rel = [&](uint32_t rel, uint32_t &v) -> bool {
        return rel <= dataSize && dataSize - rel >= 4u && ReadU32(data, pf.dataEnd, pf.dataStart + rel, v, pf.bigEndian);
    };
    auto readI32Rel = [&](uint32_t rel, int32_t &v) -> bool {
        uint32_t u = 0;
        if (!readU32Rel(rel, u)) return false;
        v = static_cast<int32_t>(u);
        return true;
    };
    auto readF32Rel = [&](uint32_t rel, float &v) -> bool {
        return rel <= dataSize && dataSize - rel >= 4u && ReadF32(data, pf.dataEnd, pf.dataStart + rel, v, pf.bigEndian);
    };
    auto readU8Rel = [&](uint32_t rel, uint8_t &v) -> bool {
        return rel < dataSize && ReadU8(data, pf.dataEnd, pf.dataStart + rel, v);
    };
    auto resolvePtr = [&](uint32_t src, uint32_t &dst) -> bool {
        return pf.ResolveFixup(src, dst) && dst < dataSize;
    };
    auto readStringPtr = [&](uint32_t src, std::string &s) -> bool {
        uint32_t dst = 0;
        if (!resolvePtr(src, dst)) { s.clear(); return false; }
        s = ReadCString(data, pf.dataEnd, pf.dataStart + dst, 256);
        return true;
    };
    std::unordered_map<uint32_t, std::string> classAtRel;
    std::vector<uint32_t> objectRels;
    for (const auto &entry : pf.objects) {
        classAtRel[entry.first] = entry.second;
        objectRels.push_back(entry.first);
    }
    std::sort(objectRels.begin(), objectRels.end());
    auto objectClass = [&](uint32_t rel) -> std::string {
        const auto it = classAtRel.find(rel);
        return it == classAtRel.end() ? std::string() : it->second;
    };
    auto objectEnd = [&](uint32_t rel) -> uint32_t {
        const auto it = std::upper_bound(objectRels.begin(), objectRels.end(), rel);
        return it == objectRels.end() ? static_cast<uint32_t>(dataSize) : *it;
    };
    auto readStringArray = [&](uint32_t objRel, uint32_t fieldOff, std::vector<std::string> &outStrings) -> bool {
        uint32_t content = 0, count = 0;
        if (!pf.ReadArray(objRel, fieldOff, content, count, error))
            return false;
        if (count > 100000u || uint64_t(content) + uint64_t(count) * pf.ptrSize > dataSize) {
            Fail(error, "HKX behavior string array out of bounds");
            return false;
        }
        outStrings.clear();
        outStrings.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            std::string s;
            if (!readStringPtr(content + i * pf.ptrSize, s))
                s.clear();
            outStrings.push_back(std::move(s));
        }
        return true;
    };
    auto readEventIdArray = [&](uint32_t objRel, uint32_t fieldOff, std::vector<int32_t> &ids) -> bool {
        uint32_t content = 0, count = 0;
        if (!pf.ReadArray(objRel, fieldOff, content, count, error))
            return false;
        if (count > 100000u || uint64_t(content) + uint64_t(count) * 0x10u > dataSize) {
            Fail(error, "HKX behavior event array out of bounds");
            return false;
        }
        ids.clear();
        for (uint32_t i = 0; i < count; ++i) {
            int32_t id = -1;
            if (!readI32Rel(content + i * 0x10u, id)) return false;
            ids.push_back(id);
        }
        return true;
    };
    auto parseTransitionArray = [&](uint32_t objRel, int32_t fromStateId, int32_t machineIndex,
                                    std::string &errOut) -> bool {
        if (objectClass(objRel) != "hkbStateMachineTransitionInfoArray") {
            errOut = "expected hkbStateMachineTransitionInfoArray object";
            return false;
        }
        uint32_t content = 0, count = 0;
        if (!pf.ReadArray(objRel, 0x10u, content, count, error)) return false;
        if (count > 100000u || uint64_t(content) + uint64_t(count) * 0x48u > dataSize) {
            Fail(error, "HKX behavior transition array out of bounds");
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t base = content + i * 0x48u;
            HkxBehaviorTransition tr;
            tr.fromStateId = fromStateId;
            tr.machineIndex = machineIndex;
            if (!readI32Rel(base + 0x30u, tr.eventId) || !readI32Rel(base + 0x34u, tr.toStateId) ||
                !readI32Rel(base + 0x40u, tr.priority) || !readI32Rel(base + 0x44u, tr.flags)) {
                Fail(error, "HKX behavior transition entry out of bounds");
                return false;
            }
            uint32_t effectRel = 0;
            if (resolvePtr(base + 0x20u, effectRel)) {
                tr.transitionClass = objectClass(effectRel);
                float duration = 0.0f;
                if (tr.transitionClass == "hkbBlendingTransitionEffect" && readF32Rel(effectRel + 0x50u, duration) &&
                    std::isfinite(duration)) {
                    tr.blendDuration = std::clamp(duration, 0.0f, 10.0f);
                }
            }
            out.transitions.push_back(std::move(tr));
        }
        return true;
    };
    auto forEachPtrArray = [&](uint32_t objRel, uint32_t fieldOff, uint32_t maxCount,
                               const std::function<void(uint32_t)> &fn) -> bool {
        uint32_t count = 0;
        if (!readU32Rel(objRel + fieldOff + pf.ptrSize, count) || count > maxCount)
            return false;
        if (count == 0)
            return true;
        uint32_t content = 0;
        if (!resolvePtr(objRel + fieldOff, content))
            return false;
        if (uint64_t(content) + uint64_t(count) * pf.ptrSize > dataSize)
            return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t itemRel = 0;
            if (resolvePtr(content + i * pf.ptrSize, itemRel))
                fn(itemRel);
        }
        return true;
    };

    uint32_t graphRel = 0;
    if (!pf.FindObject("hkbBehaviorGraph", graphRel))
        return Fail(error, "HKX file has no hkbBehaviorGraph");
    (void)readStringPtr(graphRel + 0x38u, out.behaviorName);
    uint32_t dataRel = 0;
    if (resolvePtr(graphRel + 0x88u, dataRel) && objectClass(dataRel) == "hkbBehaviorGraphData") {
        uint32_t stringRel = 0;
        if (resolvePtr(dataRel + 0x78u, stringRel) && objectClass(stringRel) == "hkbBehaviorGraphStringData") {
            if (!readStringArray(stringRel, 0x10u, out.eventNames) ||
                !readStringArray(stringRel, 0x30u, out.variableNames))
                return false;
        }
    }

    // Collect every clip generator in the graph (names, animation paths, playback speed, mode).
    for (uint32_t rel : objectRels) {
        if (objectClass(rel) != "hkbClipGenerator")
            continue;
        HkxBehaviorClip clip;
        (void)readStringPtr(rel + 0x38u, clip.name);
        (void)readStringPtr(rel + 0x48u, clip.animationName);
        float speed = 1.0f;
        if (readF32Rel(rel + 0x64u, speed) && std::isfinite(speed))
            clip.playbackSpeed = speed;
        (void)readU8Rel(rel + 0x72u, clip.mode);
        out.clips.push_back(std::move(clip));
    }

    uint32_t rootGenRel = 0;
    if (!resolvePtr(graphRel + 0x80u, rootGenRel))
        return true; // no state machine root; event/clip tables still valid
    if (objectClass(rootGenRel) != "hkbStateMachine")
        return true;

    constexpr int kMaxBehaviorDepth = 24;
    bool parseFailed = false;
    auto failParse = [&](const std::string &message) -> bool {
        parseFailed = true;
        return Fail(error, message);
    };

    std::unordered_map<uint32_t, int32_t> machineIndexByRel;
    std::function<bool(uint32_t, const std::string &, int)> ensureMachine;
    std::function<HkxBehaviorGeneratorNode(uint32_t, int, std::unordered_set<uint32_t> &,
                                           const std::string &, int)> buildGeneratorNode;

    buildGeneratorNode = [&](uint32_t rel, int depth, std::unordered_set<uint32_t> &active,
                             const std::string &statePrefix, int machineNestingDepth) -> HkxBehaviorGeneratorNode {
        HkxBehaviorGeneratorNode node;
        if (rel >= dataSize)
            return node;
        node.generatorClass = objectClass(rel);
        if (node.generatorClass.empty())
            return node;
        if (depth > kMaxBehaviorDepth) {
            node.depthLimited = true;
            return node;
        }
        if (!active.insert(rel).second) {
            node.cyclic = true;
            return node;
        }
        auto addChild = [&](uint32_t childRel) {
            if (childRel >= dataSize || objectClass(childRel).empty())
                return;
            node.children.push_back(
                buildGeneratorNode(childRel, depth + 1, active, statePrefix, machineNestingDepth));
        };
        const std::string &gc = node.generatorClass;
        if (gc == "hkbClipGenerator") {
            (void)readStringPtr(rel + 0x38u, node.name);
            (void)readStringPtr(rel + 0x48u, node.animationName);
            float speed = 1.0f;
            if (readF32Rel(rel + 0x64u, speed) && std::isfinite(speed))
                node.playbackSpeed = speed;
            (void)readU8Rel(rel + 0x72u, node.mode);
        } else if (gc == "hkbBlenderGenerator") {
            (void)readStringPtr(rel + 0x38u, node.name);
            (void)forEachPtrArray(rel, 0x60u, 4096u, [&](uint32_t childRel) { addChild(childRel); });
        } else if (gc == "hkbBlenderGeneratorChild") {
            float weight = 1.0f, wfmWeight = 1.0f;
            if (readF32Rel(rel + 0x40u, weight) && std::isfinite(weight))
                node.blendWeight = weight;
            if (readF32Rel(rel + 0x44u, wfmWeight) && std::isfinite(wfmWeight))
                node.worldFromModelWeight = wfmWeight;
            uint32_t genRel = 0;
            if (resolvePtr(rel + 0x30u, genRel))
                addChild(genRel);
        } else if (gc == "hkbManualSelectorGenerator") {
            (void)readStringPtr(rel + 0x38u, node.name);
            (void)readI32Rel(rel + 0x58u, node.selectedIndex);
            (void)readI32Rel(rel + 0x5cu, node.currentIndex);
            (void)forEachPtrArray(rel, 0x48u, 4096u, [&](uint32_t childRel) { addChild(childRel); });
        } else if (gc == "hkbModifierGenerator") {
            (void)readStringPtr(rel + 0x38u, node.name);
            uint32_t modifierRel = 0;
            if (resolvePtr(rel + 0x48u, modifierRel))
                node.modifierClass = objectClass(modifierRel);
            uint32_t genRel = 0;
            if (resolvePtr(rel + 0x50u, genRel))
                addChild(genRel);
        } else if (gc == "hkbBehaviorReferenceGenerator") {
            (void)readStringPtr(rel + 0x38u, node.name);
            (void)readStringPtr(rel + 0x48u, node.behaviorFileName);
        } else if (gc == "hkbStateMachine") {
            (void)readStringPtr(rel + 0x38u, node.name);
            (void)readI32Rel(rel + 0x68u, node.startStateId);
            node.stateMachineName = node.name;
            if (depth >= kMaxBehaviorDepth || machineNestingDepth >= kMaxBehaviorDepth) {
                node.depthLimited = true;
            } else if (!ensureMachine(rel, statePrefix, machineNestingDepth + 1)) {
                node.depthLimited = true;
            } else {
                const auto it = machineIndexByRel.find(rel);
                if (it != machineIndexByRel.end())
                    node.stateMachineIndex = it->second;
            }
        } else {
            // Unsupported generator wrapper (e.g. BSBoneSwitchGenerator / BSCyclicBlendTransitionGenerator):
            // pass through any direct generator/state-machine child references found in the object.
            (void)readStringPtr(rel + 0x38u, node.name);
            const uint32_t end = objectEnd(rel);
            std::vector<std::pair<uint32_t, uint32_t>> childFixups;
            for (const auto &[src, dst] : pf.globalFixups) {
                if (src < rel || src >= end)
                    continue;
                const std::string childClass = objectClass(dst);
                if (childClass.empty())
                    continue;
                const bool generatorLike =
                    childClass == "hkbClipGenerator" || childClass == "hkbBlenderGenerator" ||
                    childClass == "hkbBlenderGeneratorChild" || childClass == "hkbManualSelectorGenerator" ||
                    childClass == "hkbModifierGenerator" || childClass == "hkbBehaviorReferenceGenerator" ||
                    childClass == "hkbStateMachine" || childClass.find("Generator") != std::string::npos ||
                    childClass.find("StateMachine") != std::string::npos;
                if (!generatorLike)
                    continue;
                bool duplicate = false;
                for (const auto &entry : childFixups)
                    duplicate = duplicate || entry.second == dst;
                if (!duplicate)
                    childFixups.emplace_back(src, dst);
            }
            std::sort(childFixups.begin(), childFixups.end());
            for (const auto &entry : childFixups)
                addChild(entry.second);
        }
        active.erase(rel);
        return node;
    };

    std::function<std::string(const HkxBehaviorGeneratorNode &)> findFirstAnimation =
        [&](const HkxBehaviorGeneratorNode &node) -> std::string {
        if (node.generatorClass == "hkbClipGenerator")
            return node.animationName;
        if (node.generatorClass == "hkbManualSelectorGenerator" && node.selectedIndex >= 0 &&
            static_cast<size_t>(node.selectedIndex) < node.children.size()) {
            std::string selected = findFirstAnimation(node.children[static_cast<size_t>(node.selectedIndex)]);
            if (!selected.empty())
                return selected;
        }
        if (node.generatorClass == "hkbBlenderGenerator") {
            size_t bestIndex = node.children.size();
            float bestWeight = -std::numeric_limits<float>::max();
            for (size_t i = 0; i < node.children.size(); ++i) {
                const HkxBehaviorGeneratorNode &child = node.children[i];
                const float weight = child.generatorClass == "hkbBlenderGeneratorChild" ? child.blendWeight : 1.0f;
                if (weight <= bestWeight)
                    continue;
                if (findFirstAnimation(child).empty())
                    continue;
                bestWeight = weight;
                bestIndex = i;
            }
            if (bestIndex < node.children.size())
                return findFirstAnimation(node.children[bestIndex]);
        }
        for (const HkxBehaviorGeneratorNode &child : node.children) {
            std::string anim = findFirstAnimation(child);
            if (!anim.empty())
                return anim;
        }
        return {};
    };

    ensureMachine = [&](uint32_t machineRel, const std::string &prefix, int depth) -> bool {
        if (depth > kMaxBehaviorDepth) {
            Fail(error, "HKX behavior state machine nesting exceeds depth limit");
            parseFailed = true;
            return false;
        }
        if (machineIndexByRel.find(machineRel) != machineIndexByRel.end())
            return true;
        if (objectClass(machineRel) != "hkbStateMachine") {
            Fail(error, "HKX hkbStateMachine reference is invalid");
            parseFailed = true;
            return false;
        }
        const int32_t machineIndex = static_cast<int32_t>(out.stateMachines.size());
        machineIndexByRel.emplace(machineRel, machineIndex);
        out.stateMachines.push_back(HkxBehaviorStateMachineRef{});
        HkxBehaviorStateMachineRef machine;
        (void)readStringPtr(machineRel + 0x38u, machine.name);
        if (!readI32Rel(machineRel + 0x68u, machine.startStateId))
            return failParse("HKX hkbStateMachine startStateId out of bounds");
        if (machineIndex == 0) {
            out.stateMachineName = machine.name;
            out.startStateId = machine.startStateId;
        }
        uint32_t statesContent = 0, stateCount = 0;
        if (!pf.ReadArray(machineRel, 0x90u, statesContent, stateCount, error)) {
            parseFailed = true;
            return false;
        }
        if (stateCount > 10000u || uint64_t(statesContent) + uint64_t(stateCount) * pf.ptrSize > dataSize)
            return failParse("HKX hkbStateMachine states array out of bounds");
        std::string transitionError;
        for (uint32_t si = 0; si < stateCount; ++si) {
            uint32_t stateRel = 0;
            if (!resolvePtr(statesContent + si * pf.ptrSize, stateRel) ||
                objectClass(stateRel) != "hkbStateMachineStateInfo")
                return failParse("HKX hkbStateMachine state reference is invalid");
            HkxBehaviorStateRef state;
            state.machineIndex = machineIndex;
            (void)readStringPtr(stateRel + 0x60u, state.stateName);
            if (!readI32Rel(stateRel + 0x68u, state.stateId))
                return failParse("HKX state info stateId out of bounds");
            state.statePath = prefix.empty() ? state.stateName : prefix + "/" + state.stateName;
            uint32_t enterRel = 0, exitRel = 0;
            if (resolvePtr(stateRel + 0x40u, enterRel)) {
                if (objectClass(enterRel) != "hkbStateMachineEventPropertyArray" ||
                    !readEventIdArray(enterRel, 0x10u, state.enterEventIds))
                    return failParse("HKX state enter-notify events are invalid");
            }
            if (resolvePtr(stateRel + 0x48u, exitRel)) {
                if (objectClass(exitRel) != "hkbStateMachineEventPropertyArray" ||
                    !readEventIdArray(exitRel, 0x10u, state.exitEventIds))
                    return failParse("HKX state exit-notify events are invalid");
            }
            const int32_t stateIndex = static_cast<int32_t>(out.states.size());
            const std::string statePath = state.statePath;
            out.states.push_back(std::move(state));
            machine.stateIndexes.push_back(stateIndex);
            uint32_t genRel = 0;
            if (resolvePtr(stateRel + 0x58u, genRel)) {
                std::unordered_set<uint32_t> active;
                HkxBehaviorGeneratorNode tree =
                    buildGeneratorNode(genRel, 0, active, statePath, depth);
                out.states[static_cast<size_t>(stateIndex)].generatorClass = tree.generatorClass;
                out.states[static_cast<size_t>(stateIndex)].animationName = findFirstAnimation(tree);
                out.states[static_cast<size_t>(stateIndex)].generatorTree = std::move(tree);
                if (parseFailed)
                    return false;
            }
            uint32_t transRel = 0;
            if (resolvePtr(stateRel + 0x50u, transRel)) {
                if (!parseTransitionArray(transRel, out.states[static_cast<size_t>(stateIndex)].stateId,
                                          machineIndex, transitionError)) {
                    parseFailed = true;
                    return Fail(error, "HKX state transition array: " + transitionError);
                }
            }
        }
        uint32_t wildcardRel = 0;
        if (resolvePtr(machineRel + 0xa0u, wildcardRel)) {
            if (!parseTransitionArray(wildcardRel, -1, machineIndex, transitionError)) {
                parseFailed = true;
                return Fail(error, "HKX wildcard transition array: " + transitionError);
            }
        }
        out.stateMachines[static_cast<size_t>(machineIndex)] = std::move(machine);
        return true;
    };

    return ensureMachine(rootGenRel, "", 0);
}

size_t ApplyHkxBehaviorGraph(const HkxBehaviorGraph &graph, anim::AnimStateMachine &machine)
{
    auto stateName = [&](int32_t machineIndex, int32_t id) -> std::string {
        if (id < 0) return {};
        for (const HkxBehaviorStateRef &s : graph.states) {
            if (s.machineIndex == machineIndex && s.stateId == id)
                return s.statePath.empty() ? s.stateName : s.statePath;
        }
        return {};
    };
    auto eventName = [&](int32_t id) -> std::string {
        if (id < 0 || static_cast<size_t>(id) >= graph.eventNames.size()) return {};
        return graph.eventNames[static_cast<size_t>(id)];
    };
    size_t applied = 0;
    for (const HkxBehaviorTransition &tr : graph.transitions) {
        anim::AnimTransition at;
        if (tr.fromStateId >= 0) {
            at.fromState = stateName(tr.machineIndex, tr.fromStateId);
            if (at.fromState.empty()) continue;
        }
        at.toState = stateName(tr.machineIndex, tr.toStateId);
        if (at.toState.empty()) continue;
        at.eventName = eventName(tr.eventId);
        if (tr.eventId >= 0 && at.eventName.empty()) continue;
        at.blendDuration = tr.blendDuration;
        at.allowSelfTransition = (tr.flags & (1 << 9)) != 0 || tr.fromStateId < 0;
        machine.AddTransition(at);
        ++applied;
    }
    return applied;
}

} // namespace openck
