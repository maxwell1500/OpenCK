// OpenCK v3.0: zero-Qt reader for Fallout 4 binary materials (.bgsm / .bgem)
// and Starfield JSON materials (.mat).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {

struct MaterialInfo {
    std::string diffuseTexture;
    std::string normalTexture;
    std::string specularTexture;
    std::string roughnessTexture;
    std::string metalnessTexture;
    std::string emissiveTexture;
    std::string opacityTexture;
    std::string aoTexture;
    bool alphaTest = false;
    float alphaRef = 0.0f;
    bool twoSided = false;
    bool isGlow = false;
    bool hasBaseTint = false;
    float baseTint[3] = {1.0f, 1.0f, 1.0f};
    bool hasUvScale = false;
    float uvScale[2] = {1.0f, 1.0f};
};

// Lightweight zero-Qt index for Starfield's compiled material database (materialsbeta.cdb).
// Maps BSResource::ID (dirHash, fileHash) -> diffuse/normal DDS paths without retaining the
// raw 100+ MB CDB blob in memory.
class StarfieldCdb {
public:
    bool Load(const uint8_t *data, size_t size, std::string *error = nullptr);
    bool Resolve(const std::string &matPath, MaterialInfo &out) const;
    bool Loaded() const { return mLoaded; }
    size_t MaterialCount() const { return mObjects.size(); }
    void Clear();

private:
    struct ObjEntry {
        uint32_t ownId = 0;
        uint32_t parentId = 0;
    };
    struct OidTextures {
        std::string colorDds;
        std::string normalDds;
        std::string roughDds;
        std::string metalDds;
        std::string emissiveDds;
        std::string opacityDds;
        std::string aoDds;
        bool hasColor = false;
        float colorR = 1.0f;
        float colorG = 1.0f;
        float colorB = 1.0f;
        bool hasUvScale = false;
        float uvScaleU = 1.0f;
        float uvScaleV = 1.0f;
    };
    bool mLoaded = false;
    std::unordered_map<uint64_t, ObjEntry> mObjects;
    std::unordered_map<uint32_t, uint32_t> mParents;
    std::unordered_map<uint32_t, std::vector<uint32_t>> mChildren;
    std::unordered_map<uint32_t, OidTextures> mOidTextures;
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
