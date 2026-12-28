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

struct StarfieldAgxInfo {
    std::string name;
    std::string category;
    std::vector<StarfieldAgxNode> nodes;
};

struct StarfieldRigInfo {
    uint32_t version = 0;
    uint32_t fileSize = 0;
    uint64_t boneOffset = 0;
    uint64_t stringTableOffset = 0;
    std::vector<std::string> boneNames;
};

struct StarfieldAfInfo {
    uint32_t version = 0;
    uint16_t numBones = 0;
    uint16_t numFrames = 0;
    float duration = 0.0f;
    Vec3 rootDelta{}; // engine Y-up metres extracted from header
    bool validHeader = false;
};

bool ParseStarfieldAfx(const uint8_t *data, size_t size, StarfieldAfxInfo &out, std::string *error = nullptr);
bool ParseStarfieldAgx(const uint8_t *data, size_t size, StarfieldAgxInfo &out, std::string *error = nullptr);
bool ParseStarfieldRig(const uint8_t *data, size_t size, StarfieldRigInfo &out, std::string *error = nullptr);
bool ParseStarfieldAf(const uint8_t *data, size_t size, StarfieldAfInfo &out, std::string *error = nullptr);

} // namespace openck
