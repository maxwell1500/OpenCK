// OpenCK v3.0: minimal Havok packfile reader for Skyrim SE skeleton and
// spline-compressed animation HKX files (zero Qt).
#pragma once

#include "PhysicsWorld.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace openck {

enum class HkxContainerFormat {
    Unknown,
    Packfile2010,
    Tagfile2014Plus
};

struct HkxTagSection {
    std::string fourcc;
    uint32_t flags = 0;
    size_t offset = 0; // payload offset from start of file (after 8-byte chunk header)
    size_t size = 0;   // payload size in bytes (excluding 8-byte chunk header)
};

struct HkxTagItem {
    uint32_t typeAndFlags = 0;
    uint32_t dataOffset = 0;
    uint32_t count = 0;
};

struct HkxTagfileInfo {
    std::string sdkVersion;
    std::vector<HkxTagSection> sections;
    std::vector<std::string> typeNames;
    std::vector<std::string> fieldNames;
    std::vector<HkxTagItem> items;
    bool hasData = false;
    size_t dataOffset = 0;
    size_t dataSize = 0;
    bool hasType = false;
    bool hasIndex = false;
};

struct HkxSkeletonPose {
    Vec3 translation{};
    Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

struct HkxSkeleton {
    std::string name;
    std::string sdkVersion;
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
    std::string sdkVersion;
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

struct HkxBehaviorStateRef {
    int32_t stateId = -1;
    std::string stateName;
    std::string generatorClass;
    std::string animationName;
    std::vector<int32_t> enterEventIds;
    std::vector<int32_t> exitEventIds;
};

struct HkxBehaviorTransition {
    int32_t fromStateId = -1; // -1 = wildcard transition
    int32_t toStateId = -1;
    int32_t eventId = -1;
    int32_t flags = 0;
    int32_t priority = 0;
    float blendDuration = 0.0f;
    std::string transitionClass;
};

struct HkxBehaviorClip {
    std::string name;
    std::string animationName;
    float playbackSpeed = 1.0f;
    uint8_t mode = 0;
};

// Skyrim SE Havok packfile behavior graph (hkbBehaviorGraph root state machine).
struct HkxBehaviorGraph {
    std::string sdkVersion;
    std::string stateMachineName;
    int32_t startStateId = -1;
    std::vector<std::string> eventNames;
    std::vector<std::string> variableNames;
    std::vector<HkxBehaviorStateRef> states;
    std::vector<HkxBehaviorTransition> transitions; // flattened from each state's transitions + wildcard
    std::vector<HkxBehaviorClip> clips;
};

namespace anim { class AnimStateMachine; }

class HkxReader {
public:
    static HkxContainerFormat DetectFormat(const uint8_t *data, size_t size);
    static bool ParseTagfileInfo(const uint8_t *data, size_t size, HkxTagfileInfo &out, std::string *error = nullptr);
    static bool ParseSkeleton(const uint8_t *data, size_t size, HkxSkeleton &out, std::string *error = nullptr);
    static bool ParseAnimation(const uint8_t *data, size_t size, HkxAnimation &out, std::string *error = nullptr);
    static bool ParseBehaviorGraph(const uint8_t *data, size_t size, HkxBehaviorGraph &out,
                                   std::string *error = nullptr);
};

// Applies parsed behavior transitions (event names resolved from eventIds, state names resolved from stateIds)
// to an AnimStateMachine using its existing event/transition/blend-duration runtime.
size_t ApplyHkxBehaviorGraph(const HkxBehaviorGraph &graph, anim::AnimStateMachine &machine);

} // namespace openck
