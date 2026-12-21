// OpenCK v3.0: zero-Qt OpenGL 3.3 core renderer (lit vertex-color/texture shader + sky/fog).
#pragma once

#include "anim/Skeleton.hpp"
#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openck {

struct RenderMesh {
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;
    bool skinned = false;
    int maxBoneIndex = -1;
    struct Range {
        unsigned int firstIndex = 0;
        unsigned int indexCount = 0;
        unsigned int texture = 0; // 0 = vertex colors only
    };
    std::vector<Range> ranges;
};

// Skinned vertex with four bone influences (weights are normalized on upload).
struct SkinnedVertex {
    NifVertex vertex;
    uint32_t boneIndices[4] = {0, 0, 0, 0};
    float boneWeights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
};

struct SkinnedDraw {
    const RenderMesh *mesh = nullptr;
    Vec3 position{};
    Quat rotation{};
    std::vector<anim::Mat4> bonePalette; // world[i] * inverseBindPose[i]
};

struct SkinnedMeshRange {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    std::string diffuseTexture;
};

struct RenderCamera {
    Vec3 eye{};
    float yaw = 0.0f;   // radians, 0 looks along -Z
    float pitch = 0.0f; // radians, positive looks up
    float fovY = 1.15f;
    float aspect = 16.0f / 9.0f;
};

// Pure reconciliation for the incremental GL mesh cache: which resident keys to delete and
// which new-model indices need CreateModelMesh().
struct MeshCachePlan {
    std::vector<std::string> removedKeys;
    std::vector<size_t> uploadIndices; // indices into newKeys
    size_t retained = 0;
};

inline MeshCachePlan PlanMeshCacheUpdate(const std::vector<std::string> &residentKeys,
                                         const std::vector<std::string> &newKeys)
{
    MeshCachePlan plan;
    auto contains = [](const std::vector<std::string> &list, const std::string &key) {
        return std::find(list.begin(), list.end(), key) != list.end();
    };
    for (const std::string &key : residentKeys) {
        if (!contains(newKeys, key))
            plan.removedKeys.push_back(key);
    }
    std::vector<std::string> scheduled;
    for (size_t i = 0; i < newKeys.size(); ++i) {
        if (contains(residentKeys, newKeys[i])) {
            ++plan.retained;
        } else if (!contains(scheduled, newKeys[i])) {
            scheduled.push_back(newKeys[i]);
            plan.uploadIndices.push_back(i);
        } else {
            ++plan.retained;
        }
    }
    return plan;
}

class BsaReader;

class GlRenderer {
public:
    GlRenderer();
    ~GlRenderer();
    GlRenderer(const GlRenderer &) = delete;
    GlRenderer &operator=(const GlRenderer &) = delete;

    bool Initialize(std::string &error);
    void Shutdown();

    bool CreateModelMesh(const NifModel &model, const std::string &dataDir, RenderMesh &out, std::string &error,
                         const std::vector<BsaReader> *bsaArchives = nullptr);
    // Optional GPU skinning path (4 bone indices + 4 weights, up to 64 palette bones).
    // Static meshes built by CreateModelMesh keep uSkinned = 0 and are unaffected.
    bool CreateSkinnedMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                           const std::string &diffuseTexture, const std::string &dataDir, RenderMesh &out,
                           std::string &error, const std::vector<BsaReader> *bsaArchives = nullptr);
    // Multi-material skinned mesh: one VAO/VBO/EBO with a texture range per body-part/equipment batch.
    bool CreateSkinnedModelMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                                const std::vector<SkinnedMeshRange> &ranges, const std::string &dataDir,
                                RenderMesh &out, std::string &error,
                                const std::vector<BsaReader> *bsaArchives = nullptr);
    void DestroyMesh(RenderMesh &mesh);
    void RenderFrame(const GameWorld &world, const std::vector<RenderMesh> &meshes, const RenderCamera &camera,
                     int width, int height, const std::vector<SkinnedDraw> &skinnedDraws = {},
                     const RenderEnvironment *environment = nullptr);

    const std::string &GlVersion() const;
    const std::string &GlRendererName() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
