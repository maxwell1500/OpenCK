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
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openck {

// ---- Light policy helpers (pure, shared by point/spot light loops and unit tests) ----
inline bool IsSpotLightFovDeg(float fovDeg) { return fovDeg > 0.0f && fovDeg < 179.9f; }

struct ResolvedLightEmission {
    float radius = 4.0f;
    Vec3 color{1.0f, 0.85f, 0.65f};
};

// Shared point/spot light colour+radius resolver. DAT2 uses physical lumens calibrated so
// 10000 lm ~ 1.0 (fade is only a fallback when lumens are absent, never double-multiplied);
// legacy LIGH DATA keeps radius*unitScale and FNAM fade calibration.
inline ResolvedLightEmission ResolveLightEmission(bool isDat2, uint32_t packedColor, float radiusRaw,
                                                  float intensityLumens, float fadeValue, float unitScale)
{
    auto srgbToLin = [](float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f); };
    const float r = srgbToLin(float(packedColor & 0xffu) / 255.0f);
    const float g = srgbToLin(float((packedColor >> 8) & 0xffu) / 255.0f);
    const float b = srgbToLin(float((packedColor >> 16) & 0xffu) / 255.0f);
    ResolvedLightEmission out;
    if (isDat2) {
        out.radius = std::clamp(radiusRaw, 0.75f, 30.0f);
        const float intensity =
            (intensityLumens > 0.0f)
                ? std::clamp(intensityLumens / 10000.0f, 0.05f, 2.5f)
                : ((std::isfinite(fadeValue) && fadeValue > 0.0f) ? std::clamp(fadeValue, 0.1f, 2.0f) : 0.5f);
        out.color = {std::min(2.5f, r * intensity), std::min(2.5f, g * intensity),
                     std::min(2.5f, b * intensity)};
    } else {
        // Legacy non-DAT2 interior lighting: compensate for pure-Lambert point diffuse and
        // the tighter 1/(1+0.35*d^2) falloff (was 0.73 * fade) without touching DAT2.
        out.radius = std::clamp(radiusRaw * unitScale, 0.75f, 30.0f);
        const float fade = (std::isfinite(fadeValue) && fadeValue > 0.0f)
                               ? std::clamp(fadeValue, 0.25f, 4.0f)
                               : 1.0f;
        out.color = {std::min(3.5f, r * fade * 1.25f), std::min(3.5f, g * fade * 1.25f),
                     std::min(3.5f, b * fade * 1.25f)};
    }
    return out;
}

// ---- Shadow atlas + spot shadow matrix helpers (GL 3.3 Core, pure/unit-testable) ----
struct ShadowAtlasRect {
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
};
inline constexpr int kShadowSpotCasters = 2;
inline constexpr int kSpotShadowAtlasWidth = 1024;
inline constexpr int kSpotShadowAtlasHeight = 512;
inline constexpr int kSpotShadowSize = 512;
inline ShadowAtlasRect SpotShadowAtlasRect(int index)
{
    if (index == 0) return {0.0f, 0.0f, 0.5f, 1.0f};
    return {0.5f, 0.0f, 1.0f, 1.0f};
}

// Column-major look-at * perspective for a spotlight (down -Z in light space).
inline void BuildSpotShadowViewProj(Vec3 lightPos, Vec3 lightDir, float fovYDeg, float nearZ, float farZ,
                                    float out[16])
{
    float dl = std::sqrt(lightDir.x * lightDir.x + lightDir.y * lightDir.y + lightDir.z * lightDir.z);
    Vec3 f = dl > 1e-6f ? Vec3{lightDir.x / dl, lightDir.y / dl, lightDir.z / dl} : Vec3{0.0f, -1.0f, 0.0f};
    Vec3 upRef{0.0f, 1.0f, 0.0f};
    if (std::fabs(f.y) > 0.95f)
        upRef = {1.0f, 0.0f, 0.0f};
    Vec3 r{f.y * upRef.z - f.z * upRef.y, f.z * upRef.x - f.x * upRef.z, f.x * upRef.y - f.y * upRef.x};
    float rl = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
    if (rl > 1e-6f) {
        r.x /= rl;
        r.y /= rl;
        r.z /= rl;
    } else {
        r = {1.0f, 0.0f, 0.0f};
    }
    Vec3 u{r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x};
    float ul = std::sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
    if (ul > 1e-6f) {
        u.x /= ul;
        u.y /= ul;
        u.z /= ul;
    }
    float view[16] = {r.x, u.x, -f.x, 0.0f, r.y, u.y, -f.y, 0.0f, r.z, u.z, -f.z, 0.0f,
                      -(r.x * lightPos.x + r.y * lightPos.y + r.z * lightPos.z),
                      -(u.x * lightPos.x + u.y * lightPos.y + u.z * lightPos.z),
                      (f.x * lightPos.x + f.y * lightPos.y + f.z * lightPos.z), 1.0f};
    const float fovRad = std::clamp(fovYDeg, 1.0f, 179.0f) * 3.14159265358979f / 180.0f;
    const float focal = 1.0f / std::tan(fovRad * 0.5f);
    const float aspect = 1.0f;
    const float nz = std::max(nearZ, 0.01f), fz = std::max(farZ, nz + 0.1f);
    float proj[16] = {focal / aspect, 0, 0, 0, 0, focal, 0, 0, 0, 0, (fz + nz) / (nz - fz), -1.0f,
                      0, 0, 2.0f * fz * nz / (nz - fz), 0};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += proj[k * 4 + row] * view[col * 4 + k];
            out[col * 4 + row] = sum;
        }
    }
}

// Packs a bone palette as 4 RGBA32F texels per mat4 (column-major) for a samplerBuffer.
inline void PackBonePaletteForTexelBuffer(const std::vector<anim::Mat4> &palette, std::vector<float> &out)
{
    out.resize(palette.size() * 16u);
    for (size_t i = 0; i < palette.size(); ++i) {
        for (int k = 0; k < 16; ++k)
            out[i * 16u + size_t(k)] = palette[i].m[k];
    }
}

// Water composite helpers shared with unit tests: depth absorption + Schlick Fresnel.
inline float WaterDepthAbsorption(float depthBelowSurface, float density)
{
    if (!(depthBelowSurface > 0.0f) || !(density > 0.0f))
        return 0.0f;
    return 1.0f - std::exp(-depthBelowSurface * density);
}
inline float WaterFresnelTerm(float cosTheta)
{
    const float c = std::clamp(1.0f - cosTheta, 0.0f, 1.0f);
    return 0.04f + 0.96f * c * c * c * c * c;
}

inline uint64_t HashCombine64(uint64_t seed, uint64_t value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

inline uint64_t HashString64(const std::string &text)
{
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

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
        unsigned int texture = 0;          // 0 = vertex colors only
        unsigned int normalTexture = 0;    // 0 = no tangent-space normal map
        unsigned int roughnessTexture = 0; // 0 = default roughness (unit 4)
        unsigned int metalnessTexture = 0; // 0 = dielectric (unit 5)
        unsigned int aoTexture = 0;        // 0 = unoccluded (unit 6)
        unsigned int emissiveTexture = 0;  // 0 = no emissive map (unit 7)
        unsigned int opacityTexture = 0;   // 0 = use diffuse alpha (unit 8)
        unsigned int envCubeTexture = 0;   // 0 = no environment cubemap (unit 9)
        unsigned int envMaskTexture = 0;   // 0 = full environment reflection (unit 10)
        float envMapScale = 0.0f;
        float baseTint[3] = {1.0f, 1.0f, 1.0f};
        float baseTintWeight = 1.0f;
        uint8_t baseTintMode = 0; // 0 = none, 1 = Multiply, 2 = Lerp
        unsigned int layer1Diffuse = 0; // unit 11
        unsigned int layer1Normal = 0;  // unit 12
        unsigned int layer1Rough = 0;   // unit 13
        unsigned int blendMask = 0;     // unit 14
        float layer1UvScaleOffset[4] = {1.0f, 1.0f, 0.0f, 0.0f};
        uint8_t layer1BlendMode = 0; // 0=none, 4=vcolA, 5=mask
        bool alphaTest = true;    // NIF cutouts use diffuse alpha; terrain/opaque meshes skip it
        float alphaCutoff = 0.33f;
        bool alphaBlend = false;  // terrain detail overlays blend with vertex alpha
        bool isDecal = false;     // scope GL_POLYGON_OFFSET_FILL strictly to decals
        uint8_t alphaSrcBlend = 6; // NiAlphaProperty src blend mode (6 = SRC_ALPHA)
        uint8_t alphaDstBlend = 7; // NiAlphaProperty dst blend mode (7 = INV_SRC_ALPHA)
        uint8_t lodLevel = 0;      // 0 = full detail, 1..3 = Starfield BSGeometry LOD slot
        bool twoSided = false;
        bool normalMapSigned = false;
        bool layer1NormalSigned = false;
        bool modelSpaceNormals = false;
        bool ssr = false;        // BGSM SSR material flag
        bool wetnessSsr = false; // BGSM wetness-SSR flag
    };
    std::vector<Range> ranges;
    bool hasLodRanges = false; // true when ranges span multiple lodLevel slots (0..3)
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
    std::string normalTexture;
    std::string roughnessTexture;
    std::string metalnessTexture;
    std::string aoTexture;
    std::string emissiveTexture;
    std::string opacityTexture;
    std::string envCubeTexture;
    std::string envMaskTexture;
    float envMapScale = 0.0f;
    float baseTint[3] = {1.0f, 1.0f, 1.0f};
    float baseTintWeight = 1.0f;
    uint8_t baseTintMode = 0; // 0 = none, 1 = Multiply, 2 = Lerp
    bool alphaBlend = false;
    bool isDecal = false;
    uint8_t alphaSrcBlend = 6;
    uint8_t alphaDstBlend = 7;
    bool twoSided = false;
    bool alphaTest = true;
    float alphaCutoff = 0.33f;
    bool modelSpaceNormals = false;
    bool ssr = false;
    bool wetnessSsr = false;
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

// Pure reconciliation for the bounded GL texture cache (no GL needed; unit-testable).
struct TextureCacheCandidate {
    std::string key;
    uint64_t bytes = 0;
    int refs = 0;
};

inline std::vector<std::string> PlanTextureCachePrune(const std::vector<std::string> &residentKeys,
                                                      const std::vector<std::string> &referencedKeys)
{
    std::vector<std::string> evicted;
    auto referenced = [&](const std::string &key) {
        return std::find(referencedKeys.begin(), referencedKeys.end(), key) != referencedKeys.end();
    };
    for (const std::string &key : residentKeys) {
        if (!referenced(key))
            evicted.push_back(key);
    }
    return evicted;
}

inline constexpr uint64_t kDefaultTextureCacheBudgetBytes = 2048ull * 1024ull * 1024ull;

// OPENCK_TEXTURE_CACHE_MB accepts a positive whole number of MiB (1..65536);
// empty or malformed values keep the default budget.
inline uint64_t ParseTextureCacheBudgetBytes(const char *text)
{
    if (text == nullptr)
        return kDefaultTextureCacheBudgetBytes;
    while (*text == ' ' || *text == '\t')
        ++text;
    if (*text == '\0')
        return kDefaultTextureCacheBudgetBytes;
    uint64_t mb = 0;
    int digits = 0;
    while (*text >= '0' && *text <= '9') {
        mb = mb * 10u + uint64_t(*text - '0');
        if (mb > 65536u)
            return kDefaultTextureCacheBudgetBytes;
        ++digits;
        ++text;
    }
    while (*text == ' ' || *text == '\t')
        ++text;
    if (digits == 0 || *text != '\0' || mb == 0u)
        return kDefaultTextureCacheBudgetBytes;
    return mb * 1024ull * 1024ull;
}

// ---- View distance / LOD settings (pure helpers, shared by engine CLI/UI and tests) ----
inline constexpr int kDefaultLodRadius = 3;
inline constexpr float kDefaultViewDistanceMeters = 200.0f;
inline constexpr float kMinViewDistanceMeters = 100.0f;
inline constexpr float kMaxViewDistanceMeters = 600.0f;
inline constexpr float kMinFogEndScale = 0.25f;
inline constexpr float kMaxFogEndScale = 2.0f;

// ---- ACES filmic tone mapping & 2-cascade shadow map helpers (pure, unit-testable) ----
inline constexpr float kDefaultNearCascadeMeters = 20.0f;
inline constexpr float kDefaultFarCascadeMeters = 120.0f;
inline constexpr int kMinShadowResolution = 1024;
inline constexpr int kDefaultShadowResolution = 2048;
inline constexpr int kMaxShadowResolution = 4096;

// Clamps a requested CSM depth-map size to the supported power-of-two range [1024, 4096].
inline int ClampShadowResolution(int resolution)
{
    if (!(resolution > 0))
        return kDefaultShadowResolution;
    const int clamped = std::clamp(resolution, kMinShadowResolution, kMaxShadowResolution);
    int power = kMinShadowResolution;
    while (power < kMaxShadowResolution && (power << 1) <= clamped)
        power <<= 1;
    return power;
}

// Narkowicz (2015) ACES filmic tone mapping approximation: monotonic, bounded [0, 1].
inline float AcesToneMap(float x)
{
    if (std::isnan(x) || x <= 0.0f)
        return 0.0f;
    if (!std::isfinite(x))
        return 1.0f;
    constexpr float a = 2.51f;
    constexpr float b = 0.03f;
    constexpr float c = 2.43f;
    constexpr float d = 0.59f;
    constexpr float e = 0.14f;
    const float denom = x * (c * x + d) + e;
    if (denom <= 0.0f)
        return 0.0f;
    const float mapped = (x * (a * x + b)) / denom;
    return std::clamp(mapped, 0.0f, 1.0f);
}

inline Vec3 AcesToneMapRgb(Vec3 color)
{
    return {AcesToneMap(color.x), AcesToneMap(color.y), AcesToneMap(color.z)};
}

// Computes 2-cascade shadow map split distances (meters):
//   outSplits[0] = near plane
//   outSplits[1] = near crisp cascade end (~20m, safely clamped inside (near, far))
//   outSplits[2] = far cascade end (~120m, safely clamped to farPlane)
inline void ComputeCascadeSplits(float nearPlane, float farPlane, float outSplits[3])
{
    const float nearZ = (std::isfinite(nearPlane) && nearPlane > 0.0f) ? nearPlane : 0.05f;
    const float farZ = (std::isfinite(farPlane) && farPlane > nearZ) ? farPlane : (nearZ + 1.0f);
    const float farSplit = (nearZ < kDefaultFarCascadeMeters) ? (std::min)(farZ, kDefaultFarCascadeMeters) : farZ;
    const float farSpan = farSplit - nearZ;
    float nearSplit = (std::min)(kDefaultNearCascadeMeters, farSplit);
    if (nearSplit <= nearZ || nearSplit >= farSplit * 0.9f)
        nearSplit = nearZ + farSpan * (kDefaultNearCascadeMeters / kDefaultFarCascadeMeters);
    const float minGap = (std::min)(0.001f, farSpan * 0.1f);
    nearSplit = std::clamp(nearSplit, nearZ + minGap, farSplit - minGap);
    outSplits[0] = nearZ;
    outSplits[1] = nearSplit;
    outSplits[2] = farSplit;
}

// Snaps a cascade center onto the texel grid of its light-space orthographic projection.
// Keeps the snapped XY origin stable while the camera moves sub-texel (prevents shadow shimmer).
inline Vec3 SnapShadowCascadeCenter(Vec3 rawCenter, Vec3 lightRight, Vec3 lightUp, Vec3 lightForward,
                                    float halfExtent, int cascadeRes)
{
    if (!(halfExtent > 0.0f) || cascadeRes <= 0 || !std::isfinite(halfExtent))
        return rawCenter;
    const float texelWorld = (2.0f * halfExtent) / float(cascadeRes);
    const float lx = rawCenter.x * lightRight.x + rawCenter.y * lightRight.y + rawCenter.z * lightRight.z;
    const float ly = rawCenter.x * lightUp.x + rawCenter.y * lightUp.y + rawCenter.z * lightUp.z;
    const float lz = rawCenter.x * lightForward.x + rawCenter.y * lightForward.y + rawCenter.z * lightForward.z;
    const float snappedX = std::round(lx / texelWorld) * texelWorld;
    const float snappedY = std::round(ly / texelWorld) * texelWorld;
    return {lightRight.x * snappedX + lightUp.x * snappedY + lightForward.x * lz,
            lightRight.y * snappedX + lightUp.y * snappedY + lightForward.y * lz,
            lightRight.z * snappedX + lightUp.z * snappedY + lightForward.z * lz};
}

inline int ClampLodRadius(int radius) { return std::clamp(radius, 0, 8); }
inline float ClampViewDistanceMeters(float meters)
{
    return std::isfinite(meters) ? std::clamp(meters, kMinViewDistanceMeters, kMaxViewDistanceMeters)
                                 : kDefaultViewDistanceMeters;
}
inline float ClampFogEndScale(float scale)
{
    return std::isfinite(scale) ? std::clamp(scale, kMinFogEndScale, kMaxFogEndScale) : 1.0f;
}

// Scales fog end and clamps it to the active far plane (keeping fogStart < fogEnd).
inline void ApplyViewDistanceFog(float baseFogStart, float baseFogEnd, float fogEndScale, float viewDistanceMeters,
                                 float &outFogStart, float &outFogEnd)
{
    const float clampedScale = ClampFogEndScale(fogEndScale);
    const float clampedView = ClampViewDistanceMeters(viewDistanceMeters);
    const float baseEnd = std::isfinite(baseFogEnd) && baseFogEnd > 0.0f ? baseFogEnd : 1.0f;
    outFogEnd = std::clamp(baseEnd * clampedScale, 1.0f, clampedView);
    const float baseStart = std::isfinite(baseFogStart) && baseFogStart >= 0.0f ? baseFogStart : 0.0f;
    outFogStart = std::clamp(baseStart, 0.0f, std::max(0.0f, outFogEnd - 0.5f));
}

inline std::vector<std::string> PlanTextureBudgetEviction(const std::vector<TextureCacheCandidate> &lruOldestFirst,
                                                          uint64_t budgetBytes, uint64_t *bytesAfter = nullptr)
{
    uint64_t total = 0;
    for (const TextureCacheCandidate &entry : lruOldestFirst)
        total += entry.bytes;
    std::vector<std::string> evicted;
    if (total > budgetBytes) {
        for (const TextureCacheCandidate &entry : lruOldestFirst) {
            if (total <= budgetBytes)
                break;
            if (entry.refs > 0)
                continue;
            if (std::find(evicted.begin(), evicted.end(), entry.key) != evicted.end())
                continue;
            evicted.push_back(entry.key);
            total -= entry.bytes;
        }
    }
    if (bytesAfter != nullptr)
        *bytesAfter = total;
    return evicted;
}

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
    // Recreates the cascade shadow depth maps at the clamped power-of-two size [1024, 4096].
    bool SetShadowResolution(int resolution, std::string *error = nullptr);
    int ShadowResolution() const;

    bool CreateModelMesh(const NifModel &model, const std::string &dataDir, RenderMesh &out, std::string &error,
                         const std::vector<BsaReader> *bsaArchives = nullptr,
                         const std::vector<Ba2Reader> *ba2Archives = nullptr);
    // Optional GPU skinning path (4 bone indices + 4 weights, up to 240 palette bones).
    // Static meshes built by CreateModelMesh keep uSkinned = 0 and are unaffected.
    bool CreateSkinnedMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                           const std::string &diffuseTexture, const std::string &dataDir, RenderMesh &out,
                           std::string &error, const std::vector<BsaReader> *bsaArchives = nullptr,
                           const std::vector<Ba2Reader> *ba2Archives = nullptr);
    // Multi-material skinned mesh: one VAO/VBO/EBO with a texture range per body-part/equipment batch.
    bool CreateSkinnedModelMesh(const std::vector<SkinnedVertex> &vertices, const std::vector<uint32_t> &indices,
                                const std::vector<SkinnedMeshRange> &ranges, const std::string &dataDir,
                                RenderMesh &out, std::string &error,
                                const std::vector<BsaReader> *bsaArchives = nullptr,
                                const std::vector<Ba2Reader> *ba2Archives = nullptr);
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
    // Drops cached GL textures no live RenderMesh references and deletes LRU textures over budget.
    void PruneTextures();
    size_t CachedTextureCount() const;
    uint64_t CachedTextureBytes() const;
    uint64_t EvictedTextureCount() const;
    void SetTextureCacheBudgetBytes(uint64_t bytes);
    size_t CompressedTextureUploadCount() const;
    uint64_t CompressedTextureBytes() const;
    void SetArchiveLookupContext(const std::unordered_map<std::string, uint32_t> *ba2Index,
                                 const std::unordered_map<std::string, uint32_t> *bsaIndex,
                                 const std::unordered_set<std::string> *existingLooseTopDirs,
                                 const std::string &looseDataDir);
    void PrefetchTextures(const std::vector<std::string> &texturePaths, const std::string &dataDir,
                          const std::vector<BsaReader> *bsaArchives = nullptr,
                          const std::vector<Ba2Reader> *ba2Archives = nullptr);
    void SetViewDistanceMeters(float meters);
    void SetMaxTextureDim(uint32_t dim);
    uint32_t MaxTextureDim() const;
    void SetMaxAnisotropy(float aniso);
    float MaxAnisotropy() const;
    float ViewDistanceMeters() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
