// OpenCK Phase 4: zero-Qt Skyrim/Fallout .lip viseme track parser (FUZE lip payload).
// Format facts from byte-level analysis of a vanilla Skyrim SE .fuz lip payload:
//   24-byte header { u32 version=1, u32 durationTicks, u32 numCurves, u16 frameCount,
//                    u16 keyMode=3, i32 firstFrame, u16 vocab (16 Skyrim / 43 FO4), u16 u22 }
//   payload = frame-major 30 fps grid of a rigid R-slot strip (R=33 Skyrim, 60 FO4):
//     token = f32 value [dup f32] [00 tag 00]  where dup repeats the value and tag/4 skips
//     resting slots; the resting sentinel 0x268ae8f9 decodes to 0.  Slot routing is positional.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace openck {

struct LipVisemeSample {
    bool valid = false;
    float jaw = 0.0f;      // 0..1 jaw-open curve (slot 22 on the 33-slot Skyrim grid)
    int topSlot = -1;      // highest-weight curve slot at this time
    float topWeight = 0.0f;
};

struct LipSyncTrack {
    static constexpr int kFps = 30;
    static constexpr int kMaxFrames = 4096;
    static constexpr int kMaxSlots = 64;
    static constexpr uint32_t kSentinelBits = 0x268ae8f9u;

    bool valid = false;
    uint32_t version = 0;
    uint32_t durationTicks = 0;
    uint32_t numCurves = 0;
    int frameCount = 0;
    int firstFrame = 0;
    int vocab = 0;
    int stride = 0;
    int jawSlot = -1;
    std::vector<float> grid; // stride * frameCount, row-major [slot * frameCount + frame]

    float SampleSlot(int slot, float timeSeconds) const
    {
        if (!valid || slot < 0 || slot >= stride || frameCount <= 0 || grid.size() != size_t(stride) * size_t(frameCount))
            return 0.0f;
        if (!std::isfinite(timeSeconds))
            timeSeconds = 0.0f;
        const float frameF = std::clamp(timeSeconds * float(kFps), 0.0f, float(frameCount - 1));
        const int f0 = static_cast<int>(frameF);
        const int f1 = std::min(f0 + 1, frameCount - 1);
        const float t = frameF - float(f0);
        const float a = grid[size_t(slot) * size_t(frameCount) + size_t(f0)];
        const float b = grid[size_t(slot) * size_t(frameCount) + size_t(f1)];
        return a + (b - a) * t;
    }

    float DurationSeconds() const { return float(frameCount) / float(kFps); }

    LipVisemeSample Sample(float timeSeconds) const
    {
        LipVisemeSample out;
        if (!valid || frameCount <= 0 || stride <= 0)
            return out;
        out.valid = true;
        if (jawSlot >= 0)
            out.jaw = std::clamp(SampleSlot(jawSlot, timeSeconds), 0.0f, 1.0f);
        for (int s = 0; s < stride; ++s) {
            const float w = SampleSlot(s, timeSeconds);
            if (std::isfinite(w) && w > out.topWeight) {
                out.topWeight = w;
                out.topSlot = s;
            }
        }
        return out;
    }
};

inline bool ParseLipSync(const uint8_t *data, size_t size, LipSyncTrack &out, std::string *error = nullptr)
{
    auto fail = [&](const std::string &msg) {
        if (error != nullptr)
            *error = msg;
        out = LipSyncTrack{};
        return false;
    };
    out = LipSyncTrack{};
    if (error != nullptr)
        error->clear();
    if (data == nullptr || size < 24u)
        return fail("LIP payload is truncated");

    auto u16 = [&](size_t o) { return uint16_t(uint16_t(data[o]) | (uint16_t(data[o + 1]) << 8)); };
    auto u32 = [&](size_t o) {
        return uint32_t(data[o]) | (uint32_t(data[o + 1]) << 8) | (uint32_t(data[o + 2]) << 16) |
               (uint32_t(data[o + 3]) << 24);
    };

    LipSyncTrack track;
    track.version = u32(0);
    track.durationTicks = u32(4);
    track.numCurves = u32(8);
    track.frameCount = int(u16(12));
    track.firstFrame = int(static_cast<int32_t>(u32(16)));
    track.vocab = int(u16(20));
    if (track.version != 1u)
        return fail("unsupported LIP version " + std::to_string(track.version));
    if (track.frameCount <= 0 || track.frameCount > LipSyncTrack::kMaxFrames)
        return fail("LIP frame count out of range");
    if (track.vocab == 16)
        track.stride = 33;
    else if (track.vocab == 43)
        track.stride = 60;
    else
        return fail("unsupported LIP target vocabulary " + std::to_string(track.vocab));
    track.jawSlot = (track.vocab == 16) ? 22 : -1;

    const size_t stride = size_t(track.stride);
    const size_t frames = size_t(track.frameCount);
    track.grid.assign(stride * frames, 0.0f);

    size_t pos = 24u;
    size_t slot = 0u;
    bool anyToken = false;
    while (pos < size) {
        if (pos + 4u > size)
            return fail("truncated LIP token");
        uint32_t raw0 = u32(pos);
        float value = 0.0f;
        std::memcpy(&value, &raw0, sizeof(value));
        const size_t tokenStart = pos;
        pos += 4u;
        bool dup = false;
        if (pos + 4u <= size && u32(pos) == raw0) {
            dup = true;
            pos += 4u;
        }
        uint8_t marker = 0u;
        if (pos + 3u <= size && data[pos] == 0u && data[pos + 2u] == 0u && data[pos + 1u] != 0u &&
            (data[pos + 1u] % 4u) == 0u) {
            marker = data[pos + 1u];
            pos += 3u;
        }
        if (tokenStart == pos)
            return fail("stalled LIP token stream");
        const size_t frame = slot / stride;
        const size_t curve = slot % stride;
        if (frame < frames) {
            const bool sentinel = raw0 == LipSyncTrack::kSentinelBits;
            track.grid[curve * frames + frame] = sentinel ? 0.0f : (std::isfinite(value) ? value : 0.0f);
        }
        slot += (dup ? 2u : 1u) + (marker != 0u ? size_t(marker) / 4u : 0u);
        anyToken = true;
    }
    if (!anyToken)
        return fail("LIP payload has no curve tokens");
    if (pos != size)
        return fail("trailing bytes in LIP payload");
    track.valid = true;
    out = std::move(track);
    return true;
}

} // namespace openck
