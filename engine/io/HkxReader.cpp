#include "io/HkxReader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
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

bool ReadU16(const uint8_t *data, size_t size, size_t off, uint16_t &out)
{
    if (off + 2 > size)
        return false;
    out = static_cast<uint16_t>(data[off]) | (static_cast<uint16_t>(data[off + 1]) << 8);
    return true;
}

bool ReadU32(const uint8_t *data, size_t size, size_t off, uint32_t &out)
{
    if (off + 4 > size)
        return false;
    out = static_cast<uint32_t>(data[off]) | (static_cast<uint32_t>(data[off + 1]) << 8) |
          (static_cast<uint32_t>(data[off + 2]) << 16) | (static_cast<uint32_t>(data[off + 3]) << 24);
    return true;
}

bool ReadF32(const uint8_t *data, size_t size, size_t off, float &out)
{
    uint32_t bits = 0;
    if (!ReadU32(data, size, off, bits))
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
    uint32_t classNamesStart = 0;
    uint32_t dataStart = 0;
    uint32_t dataEnd = 0;
    uint32_t dataSize = 0;
    std::unordered_map<uint32_t, uint32_t> localFixups;
    std::vector<std::pair<uint32_t, std::string>> objects;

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
        if (countOff + 4 > dataSize || !ReadU32(data, dataEnd, dataStart + static_cast<size_t>(countOff), c)) {
            return Fail(error, "HKX array count is out of bounds");
        }
        if (c > 10000000u)
            return Fail(error, "HKX array count is unreasonable");
        contentRel = 0;
        count = c;
        if (c == 0)
            return true;
        const auto it = localFixups.find(objectRel + fieldOff);
        if (it == localFixups.end())
            return Fail(error, "HKX array pointer has no local fixup");
        if (it->second >= dataSize)
            return Fail(error, "HKX array pointer is out of bounds");
        contentRel = it->second;
        return true;
    }
};

bool ParsePackfile(const uint8_t *data, size_t size, Packfile &pf, std::string *error)
{
    if (data == nullptr || size < 0x40)
        return Fail(error, "HKX file is truncated");
    uint32_t magic0 = 0, magic1 = 0, numSections = 0;
    ReadU32(data, size, 0, magic0);
    ReadU32(data, size, 4, magic1);
    if (magic0 != kHkxMagic0 || magic1 != kHkxMagic1)
        return Fail(error, "not a Havok packfile (bad HKX magic)");
    if (data[0x11] != 1)
        return Fail(error, "big-endian HKX files are not supported");
    const uint32_t ptrSize = data[0x10];
    if (ptrSize != 4 && ptrSize != 8)
        return Fail(error, "unsupported HKX pointer size");
    if (!ReadU32(data, size, 0x14, numSections) || numSections < 3 || numSections > 16)
        return Fail(error, "invalid HKX section count");
    if (0x40u + size_t(numSections) * 0x30u > size)
        return Fail(error, "HKX section headers are truncated");

    uint32_t cnStart = 0, dataStart = 0, dataEnd = 0;
    uint32_t localAbs = 0, globalAbs = 0, virtualAbs = 0, exportsAbs = 0;
    bool haveCn = false, haveData = false;
    for (uint32_t i = 0; i < numSections; ++i) {
        const size_t base = 0x40u + size_t(i) * 0x30u;
        const std::string name = ReadCString(data, base + 16, base, 16);
        uint32_t absStart = 0, localOff = 0, globalOff = 0, virtualOff = 0, exportsOff = 0, endOff = 0;
        if (!ReadU32(data, size, base + 0x14, absStart) || !ReadU32(data, size, base + 0x18, localOff) ||
            !ReadU32(data, size, base + 0x1C, globalOff) || !ReadU32(data, size, base + 0x20, virtualOff) ||
            !ReadU32(data, size, base + 0x24, exportsOff) || !ReadU32(data, size, base + 0x2C, endOff)) {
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
    pf.classNamesStart = cnStart;
    pf.dataStart = dataStart;
    pf.dataEnd = dataEnd;
    pf.dataSize = dataEnd - dataStart;

    for (size_t pos = localAbs; pos + 8 <= globalAbs; pos += 8) {
        uint32_t src = 0, dst = 0;
        if (!ReadU32(data, size, pos, src) || !ReadU32(data, size, pos + 4, dst))
            return Fail(error, "HKX local fixup table is truncated");
        if (src == 0xFFFFFFFFu)
            break;
        pf.localFixups[src] = dst;
    }
    for (size_t pos = virtualAbs; pos + 12 <= exportsAbs; pos += 12) {
        uint32_t src = 0, sectionIndex = 0, nameOff = 0;
        if (!ReadU32(data, size, pos, src) || !ReadU32(data, size, pos + 4, sectionIndex) ||
            !ReadU32(data, size, pos + 8, nameOff)) {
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
        const uint16_t v = static_cast<uint16_t>(data[pos]) | (static_cast<uint16_t>(data[pos + 1]) << 8);
        pos += 2;
        return v;
    }
    uint32_t U32()
    {
        if (!Need(4))
            return 0;
        const uint32_t v = static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1]) << 8) |
                           (static_cast<uint32_t>(data[pos + 2]) << 16) | (static_cast<uint32_t>(data[pos + 3]) << 24);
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
                      std::string *error)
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
        BlobCursor cur{blob, blobSize, size_t(blockStart) + size_t(maskAndQuantSize), true};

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

} // namespace

bool HkxReader::ParseSkeleton(const uint8_t *data, size_t size, HkxSkeleton &out, std::string *error)
{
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

    if (const auto it = pf.localFixups.find(rel + nameField); it != pf.localFixups.end())
        out.name = ReadCString(data, pf.dataEnd, pf.dataStart + it->second);

    uint32_t contentRel = 0, count = 0;
    if (pf.ReadArray(rel, parentsField, contentRel, count, error) && count > 0) {
        if (count > 4096u)
            return Fail(error, "HKX skeleton has too many parent indices");
        if (size_t(pf.dataStart) + size_t(contentRel) + size_t(count) * 2u > pf.dataEnd)
            return Fail(error, "HKX parent index array is out of bounds");
        out.parents.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t v = 0;
            ReadU16(data, size, pf.dataStart + contentRel + size_t(i) * 2u, v);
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
            const auto it = pf.localFixups.find(boneRel);
            if (it == pf.localFixups.end()) {
                out.bones.emplace_back();
            } else {
                out.bones.push_back(ReadCString(data, pf.dataEnd, pf.dataStart + it->second));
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
            ReadF32(data, size, p + 0, pose.translation.x);
            ReadF32(data, size, p + 4, pose.translation.y);
            ReadF32(data, size, p + 8, pose.translation.z);
            ReadF32(data, size, p + 16, pose.rotation.x);
            ReadF32(data, size, p + 20, pose.rotation.y);
            ReadF32(data, size, p + 24, pose.rotation.z);
            ReadF32(data, size, p + 28, pose.rotation.w);
            ReadF32(data, size, p + 32, pose.scale.x);
            ReadF32(data, size, p + 36, pose.scale.y);
            ReadF32(data, size, p + 40, pose.scale.z);
            out.referencePose.push_back(pose);
        }
    }
    if (out.bones.empty())
        return Fail(error, "HKX skeleton contains no bones");
    return true;
}

bool HkxReader::ParseAnimation(const uint8_t *data, size_t size, HkxAnimation &out, std::string *error)
{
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
        return ReadU32(data, size, animAbs + off, v);
    };
    auto f32At = [&](uint32_t off, float &v) {
        return ReadF32(data, size, animAbs + off, v);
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
        ReadU32(data, size, size_t(pf.dataStart) + contentRel + size_t(i) * 4u, blockOffsets[i]);
    blockOffsets.resize(static_cast<size_t>(numBlocks));

    if (!pf.ReadArray(rel, dataField, contentRel, count, error))
        return false;
    if (count == 0 || size_t(pf.dataStart) + size_t(contentRel) + size_t(count) > pf.dataEnd)
        return Fail(error, "HKX spline data blob is missing or out of bounds");
    const uint8_t *blob = data + pf.dataStart + contentRel;
    const size_t blobSize = count;

    if (!DecompressSpline(blob, blobSize, out.numTracks, out.numFrames, out.numBlocks, out.maxFramesPerBlock,
                          static_cast<int32_t>(maskAndQuantSize), blockOffsets, out.tracks, error))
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
                ReadU16(data, size, pf.dataStart + idxContent + size_t(i) * 2u, v);
                out.trackToBone[i] = static_cast<int16_t>(v);
            }
        }
        uint32_t blend = 0;
        if (ReadU32(data, size, pf.dataStart + bindRel + blendField, blend))
            out.blendHint = static_cast<int32_t>(blend);
    }
    return true;
}

} // namespace openck
