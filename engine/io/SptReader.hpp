#pragma once

#include "io/NifReader.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct SptLeafCluster {
    std::string texturePath;
    float originX = 0.5f;
    float originY = 0.5f;
    float sizeMin = 0.08f;
    float sizeMax = 0.08f;
    float width = 10.0f;
    float height = 10.0f;
    float dimming = 0.3f;
    bool blossom = false;
};

struct SptTreeDesc {
    std::string headerVersion;
    std::string barkTexturePath;
    float treeSize = 600.0f; // SpeedTree game units (1/100 m)
    float sizeVariance = 0.1f;
    uint32_t branchLevelCount = 0;
    std::vector<SptLeafCluster> leafClusters;
    bool hasLeafInfo = false;
};

class SptReader {
public:
    // Clean-room parser for SpeedTree v2/v4 (.spt, "__IdvSpt_02_") binary files
    // used by Oblivion and Fallout 3 TREE records.
    static bool Parse(const uint8_t *data, size_t size, SptTreeDesc &out, std::string &error);

    // Generates a deterministic Y-up engine-space NifModel (bark trunk + branches
    // + optional alpha-cutout leaf cards) from a parsed SptTreeDesc.
    // `resolvedBarkTex` and `resolvedLeafTex` should be archive-relative DDS paths
    // (empty string skips leaf cards so dead FO3 wasteland trees stay bare).
    static bool BuildModel(const SptTreeDesc &desc, const std::string &resolvedBarkTex,
                           const std::string &resolvedBarkNormal, const std::string &resolvedLeafTex,
                           uint32_t seed, NifModel &out, std::string &error);

    // Extracts the lowercase basename without extension from an embedded SpeedTree
    // authoring path such as "C:\Hope\IDV\Cottonwood\\TreeCottonwoodBark.tga".
    static std::string ExtractTextureBaseName(const std::string &authoringPath);
};

} // namespace openck
