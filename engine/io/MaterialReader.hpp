// OpenCK v3.0: zero-Qt reader for Fallout 4 binary materials (.bgsm / .bgem)
// and Starfield JSON materials (.mat).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace openck {

struct MaterialInfo {
    std::string diffuseTexture;
    std::string normalTexture;
    std::string specularTexture;
    std::string roughnessTexture;
    bool alphaTest = false;
    float alphaRef = 0.0f;
    bool twoSided = false;
    bool isGlow = false;
};

// Parses a Fallout 4 binary BGSM (magic 0x4D534742) material buffer.
bool ParseBgsm(const uint8_t *data, size_t size, MaterialInfo &out, std::string *error = nullptr);

// Parses a Fallout 4 binary BGEM (magic 0x4D454742) effect material buffer.
bool ParseBgem(const uint8_t *data, size_t size, MaterialInfo &out, std::string *error = nullptr);

// Parses a Starfield JSON .mat material buffer, extracting FileName / Color / Normal /
// Rough / Metal texture paths and basic flags while ignoring unknown fields safely.
bool ParseStarfieldMat(const uint8_t *data, size_t size, MaterialInfo &out, std::string *error = nullptr);

// Dispatches to ParseBgsm / ParseBgem / ParseStarfieldMat by magic bytes or file extension.
bool ParseMaterial(const std::string &path, const uint8_t *data, size_t size, MaterialInfo &out,
                   std::string *error = nullptr);

} // namespace openck
