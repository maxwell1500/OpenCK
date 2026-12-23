// OpenCK v3.0: zero-Qt OpenGL 3.3 core renderer (lit vertex-color/texture shader + sky/fog).
#pragma once

#include "anim/Skeleton.hpp"
#include "render/GameWorld.hpp"
#include "render/ImageLoader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openck {

// Column-major 4x4 view-projection -> six normalized clip planes (left,right,bottom,top,near,far).
struct FrustumPlanes {
    float planes[6][4] = {};
};

inline FrustumPlanes ExtractFrustumPlanes(const float *m)
{
    float rows[4][4];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c)
            rows[r][c] = m[c * 4 + r];
    }
    FrustumPlanes frustum;
    for (int p = 0; p < 6; ++p) {
        const int row = p / 2;
        const float sign = (p % 2 == 0) ? 1.0f : -1.0f;
        float a = rows[3][0] + sign * rows[row][0];
        float b = rows[3][1] + sign * rows[row][1];
        float c = rows[3][2] + sign * rows[row][2];
        float d = rows[3][3] + sign * rows[row][3];
        const float length = std::sqrt(a * a + b * b + c * c);
        if (length > 1.0e-8f) {
            a /= length;
            b /= length;
            c /= length;
            d /= length;
        }
        frustum.planes[p][0] = a;
        frustum.planes[p][1] = b;
        frustum.planes[p][2] = c;
        frustum.planes[p][3] = d;
    }
    return frustum;
}

inline bool FrustumIntersectsSphere(const FrustumPlanes &frustum, float x, float y, float z, float radius)
{
    for (int p = 0; p < 6; ++p) {
        const float distance = frustum.planes[p][0] * x + frustum.planes[p][1] * y +
                               frustum.planes[p][2] * z + frustum.planes[p][3];
        if (distance < -radius)
            return false;
    }
    return true;
}

struct RenderMesh {
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;
    bool skinned = false;
    int maxBoneIndex = -1;
    Vec3 boundsCenter{};
    float boundsRadius = 0.0f; // 0 = unknown bounds, never culled
    struct Range {
        unsigned int firstIndex = 0;
        unsigned int indexCount = 0;
        unsigned int texture = 0; // 0 = vertex colors only
        bool alphaTest = true;    // NIF cutouts use diffuse alpha; terrain/opaque meshes skip it
        float alphaCutoff = 0.33f;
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
    float scale = 1.0f;
    bool viewModel = false; // first-person view model: skip shadow pass
};

struct SkinnedMeshRange {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    std::string diffuseTexture;
    bool alphaTest = true;
    float alphaCutoff = 0.33f;
};

struct RenderCamera {
    Vec3 eye{};
    float yaw = 0.0f;   // radians, 0 looks along -Z
    float pitch = 0.0f; // radians, positive looks up
    float fovY = 1.15f;
    float aspect = 16.0f / 9.0f;
};

// World-space additive glow particle for combat/spell VFX (rendered as point sprites).
struct RenderVfxParticle {
    Vec3 position{};
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float size = 0.1f;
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
    // Optional GPU skinning path (4 bone indices + 4 weights, up to 128 palette bones).
    // Static meshes built by CreateModelMesh keep uSkinned = 0 and are unaffected.
    bool CreateSkinnedMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                           const std::string &diffuseTexture, const std::string &dataDir, RenderMesh &out,
                           std::string &error, const std::vector<BsaReader> *bsaArchives = nullptr);
    // Multi-material skinned mesh: one VAO/VBO/EBO with a texture range per body-part/equipment batch.
    bool CreateSkinnedModelMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                                const std::vector<SkinnedMeshRange> &ranges, const std::string &dataDir,
                                RenderMesh &out, std::string &error,
                                const std::vector<BsaReader> *bsaArchives = nullptr);
    // Re-uploads skinned vertex positions (used for per-frame head morph targets).
    bool UpdateSkinnedMeshVertices(RenderMesh &mesh, const std::vector<SkinnedVertex> &vertices);
    void DestroyMesh(RenderMesh &mesh);
    void RenderFrame(const GameWorld &world, const std::vector<RenderMesh> &meshes, const RenderCamera &camera,
                     int width, int height, const std::vector<SkinnedDraw> &skinnedDraws = {},
                     const RenderEnvironment *environment = nullptr, float timeSeconds = 0.0f,
                     const std::vector<RenderVfxParticle> &vfxParticles = {});

    const std::string &GlVersion() const;
    const std::string &GlRendererName() const;
    uint64_t LastFrameCulledInstances() const;
    uint64_t LastFrameShadowCulled() const;
    size_t CachedLightCount() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
