// OpenCK v3.0: minimal Havok packfile reader for Skyrim SE skeleton and
// spline-compressed animation HKX files (zero Qt).
#pragma once

#include "PhysicsWorld.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct HkxSkeletonPose {
    Vec3 translation{};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

struct HkxSkeleton {
    std::string name;
    std::vector<std::string> bones;
    std::vector<int32_t> parents;
    std::vector<HkxSkeletonPose> referencePose;
};

struct HkxAnimationTrack {
    // Game-space (Z-up centimetres / xyzw quaternion), 3/4/3 floats per frame.
    std::vector<float> translations;
    std::vector<float> rotations;
    std::vector<float> scales;
};

struct HkxAnimation {
    float duration = 0.0f;
    float blockDuration = 0.0f;
    float frameDuration = 0.0f;
    int32_t numFrames = 0;
    int32_t numTracks = 0;
    int32_t numBlocks = 0;
    int32_t maxFramesPerBlock = 0;
    int32_t blendHint = 0;
    std::vector<int16_t> trackToBone;
    std::vector<HkxAnimationTrack> tracks;
};

class HkxReader {
public:
    static bool ParseSkeleton(const uint8_t *data, size_t size, HkxSkeleton &out, std::string *error = nullptr);
    static bool ParseAnimation(const uint8_t *data, size_t size, HkxAnimation &out, std::string *error = nullptr);
};

} // namespace openck
