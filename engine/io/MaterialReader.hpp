// OpenCK v3.0: zero-Qt reader for Fallout 4 binary materials (.bgsm / .bgem)
// and Starfield JSON materials (.mat).
#pragma once

#include <array>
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
    bool alphaBlend = false;
    bool isDecal = false;
    bool isEffectRoute = false;
    bool twoSided = false;
    bool isGlow = false;
    // Fallout 4 BGSM flags exposed cleanly for renderer/shader consumption.
    bool ssr = false;
    bool wetnessSsr = false;
    bool decalNoFade = false;
    bool nonOccluder = false;
    bool refraction = false;
    bool refractionFalloff = false;
    float refractionPower = 0.0f;
    bool hasBaseTint = false;
    bool baseTintIsLerp = false;
    float baseTint[3] = {1.0f, 1.0f, 1.0f};
    float baseTintWeight = 1.0f; // Lerp weight in [0, 1]; always 1.0 for pre-weighted Multiply
    bool hasUvScale = false;
    float uvScale[2] = {1.0f, 1.0f};
    // Optional Starfield secondary material layer (LayerID[1] + BlenderID[0]).
    bool hasLayer1 = false;
    std::string layer1Diffuse;
    std::string layer1Normal;
    std::string layer1Roughness;
    float layer1UvScale[2] = {1.0f, 1.0f};
    float layer1UvOffset[2] = {0.0f, 0.0f};
    bool layer1HasTint = false;
    bool layer1TintIsLerp = false;
    float layer1Tint[3] = {1.0f, 1.0f, 1.0f};
    float layer1TintWeight = 1.0f;
    uint8_t layer1BlendMode = 0; // 0=none, 1=vcolR, 2=vcolG, 3=vcolB, 4=vcolA, 5=mask
    std::string blendMaskTexture;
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
    struct OidNode {
        std::array<uint32_t, 6> layerIds{};
        std::array<uint32_t, 5> blenderIds{};
        uint32_t materialId = 0;
        uint32_t textureSetId = 0;
        uint32_t uvStreamId = 0;
        std::string colorDds;
        std::string normalDds;
        std::string roughDds;
        std::string metalDds;
        std::string emissiveDds;
        std::string opacityDds;
        std::string aoDds;
        std::string shaderModel;
        bool hasColor = false;
        int8_t overrideColorType = -1; // -1 unset, 0 Multiply, 1 Lerp
        float colorR = 1.0f;
        float colorG = 1.0f;
        float colorB = 1.0f;
        float colorW = 1.0f;
        bool hasUvScale = false;
        float uvScaleU = 1.0f;
        float uvScaleV = 1.0f;
        bool hasUvOffset = false;
        float uvOffsetU = 0.0f;
        float uvOffsetV = 0.0f;
        int8_t hasOpacity = -1; // -1 unset, 0 false, 1 true
        bool hasAlphaThreshold = false;
        float alphaThreshold = 0.0f;
        int8_t effectAlphaTested = -1; // -1 unset, 0 false, 1 true
        int8_t isDecal = -1;           // -1 unset, 0 false, 1 true
        int8_t isEffectRoute = -1;     // -1 unset, 0 Deferred, 1 Effect
        bool hasOpacityComponent = false;
    };
    bool mLoaded = false;
    std::unordered_map<uint64_t, ObjEntry> mObjects;
    std::unordered_map<uint32_t, uint32_t> mParents;
    std::unordered_map<uint32_t, OidNode> mNodes;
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
