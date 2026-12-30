// OpenCK v3.0 M66: pure C++17 zero-Qt reader for Starfield CE2 animation files
// (.rig skeleton metadata, .af binary clip headers, .afx clip metadata XML, .agx graph XML).
#pragma once

#include "io/NifReader.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct StarfieldAfxInfo {
    bool isState = false;
    std::string tag;
    std::string filename;
    std::string suffix;
    int32_t rampOut = 0;
    int32_t compression = 0;
};

struct StarfieldAgxNode {
    std::string nodeType;
    std::string name;
};

// Transition link property sheet (Event / Blend Time / Transition Type / Allow Self Transition)
// and animation-node state metadata extracted from a retail Starfield .agx XML behavior graph.
struct StarfieldAgxTransition {
    std::string fromNode;
    std::string eventName;
    float blendTime = 0.0f;
    bool allowSelfTransition = false;
    std::string transitionType;
};

struct StarfieldAgxState {
    std::string name; // animation TagName
    std::string nodeType;
    float speedMultiplier = 1.0f;
    std::string sendEventOnEnd;
};

struct StarfieldAgxInfo {
    std::string name;
    std::string category;
    std::vector<StarfieldAgxNode> nodes;
    std::vector<StarfieldAgxTransition> transitions;
    std::vector<std::string> events;
    std::vector<StarfieldAgxState> states;
    std::vector<std::string> stateMachines;
};

struct StarfieldRigBone {
    std::string name;
    int32_t parentIndex = -1;
    int32_t twistFlag = 0; // -1 animated bone, 1 twist/helper bone
    int32_t driverBone = -1;
    int32_t mirrorIndex = -1;
    float localQuat[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // (x, y, z, w)
    float worldQuat[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // (x, y, z, w)
    Vec3 localPos{};                                // game Z-up metres
};

struct StarfieldRigInfo {
    uint32_t version = 0;
    uint32_t fileSize = 0;
    uint64_t boneOffset = 0;
    uint64_t stringTableOffset = 0;
    uint16_t totalBones = 0;
    uint16_t animatedBones = 0;
    std::vector<StarfieldRigBone> bones;
    std::vector<std::string> boneNames;
};

struct StarfieldAfTrackInfo {
    uint16_t boneSlot = 0;      // accumulated bone slot from (skip, count) run table
    uint16_t nRotA = 0;
    uint16_t nRotB = 0;
    uint16_t nPosA = 0;
    uint16_t nPosB = 0;
    uint16_t nScaleA = 0;
    uint16_t nScaleB = 0;
    size_t dataOffset = 0;      // offset of track header (6B or 12B) within buffer
    size_t payloadOffset = 0;   // offset of rotAData after frame indices (+ alignment pad)
    size_t posBOffset = 0;      // offset of posBData (2B-aligned when flags & 4)
    size_t scaleAOffset = 0;    // offset of scaleAData (2B-aligned when nScaleA > 0)
    size_t totalBytes = 0;      // exact byte length of this track record
    std::vector<uint16_t> rotAFrames;
    std::vector<uint16_t> posAFrames;
    std::vector<uint16_t> scaleAFrames;
};

struct StarfieldAfCurve {
    std::vector<std::pair<float, float>> controlKeys; // nk (x, y) pairs
    std::vector<float> frameValues;                   // numFrames sampled values
    std::vector<uint16_t> keyFrames;                  // nk frame indices
    std::vector<uint8_t> keyFlags;                    // nk flags (0x01 / 0x03)
};

struct StarfieldAfInfo {
    uint32_t version = 0;
    uint32_t flags = 0;         // @0x24: 2=u16 counts, 4=u16 frame idx (>255 frames), 8=scale channel present
    uint16_t numBones = 0;
    uint16_t numFrames = 0;
    uint16_t sectionCount = 0;  // @0x2E: even count (0 = curve-only/empty, 2*nRuns of (u8 skip, u8 count))
    uint16_t preBlockSize = 0;  // @0x32: byte size of pre-bone curve section at 0x40
    uint8_t skippedBones = 0;   // first run's skipped count when tracks parsed
    float duration = 0.0f;
    Vec3 rootDelta{}; // engine Y-up metres extracted from header
    std::vector<StarfieldAfCurve> preBlockCurves;
    std::vector<StarfieldAfTrackInfo> tracks;
    bool validHeader = false;
    bool validPreBlock = false;
    bool validTrackLayout = false; // true iff tracks (or empty/curve-only sec=0 clip) reached exact EOF
};

struct StarfieldAfRotKey {
    uint16_t frame = 0;
    float qx = 0.0f;
    float qy = 0.0f;
    float qz = 0.0f;
    float qw = 1.0f;
    uint8_t zeroCrossMask = 0; // rotB bit 7 per smallest-three component (value decode already masks bit 7)
};

struct StarfieldAfPosKey {
    uint16_t frame = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct StarfieldAfScaleKey {
    uint16_t frame = 0;
    float scale = 1.0f;
};

struct StarfieldAfDecodedTrack {
    uint16_t boneSlot = 0;
    std::vector<StarfieldAfRotKey> rotKeys;
    std::vector<StarfieldAfPosKey> posKeys;
    std::vector<StarfieldAfScaleKey> scaleKeys;
    std::vector<StarfieldAfScaleKey> scaleBKeys; // nScaleB delta keys (zero in all sampled retail clips)
    uint32_t zeroCrossFlags = 0;
};

bool ParseStarfieldAfx(const uint8_t *data, size_t size, StarfieldAfxInfo &out, std::string *error = nullptr);
bool ParseStarfieldAgx(const uint8_t *data, size_t size, StarfieldAgxInfo &out, std::string *error = nullptr);
bool ParseStarfieldRig(const uint8_t *data, size_t size, StarfieldRigInfo &out, std::string *error = nullptr);
bool ParseStarfieldAf(const uint8_t *data, size_t size, StarfieldAfInfo &out, std::string *error = nullptr);
// Decodes verified single-block .af v5 rotation (15-bit signed int7*256+u8 / 32768 smallest-three + RLE)
// and position (1/8192 24-bit fixed-point + RLE) keyframes from raw bytes.
bool DecodeStarfieldAfTracks(const uint8_t *data, size_t size, const StarfieldAfInfo &info,
                             std::vector<StarfieldAfDecodedTrack> &outTracks, std::string *error = nullptr);

} // namespace openck
