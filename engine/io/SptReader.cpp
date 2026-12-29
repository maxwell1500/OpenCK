#include "io/SptReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace openck {
namespace {

constexpr uint32_t kTagBeginFile = 1000u;
constexpr uint32_t kTagTreeInfo = 2000u;
constexpr uint32_t kTagTreeSize = 2001u;
constexpr uint32_t kTagLeafInfo = 3000u;
constexpr uint32_t kTagLeafCluster = 4000u;
constexpr uint32_t kTagLeafTex = 4003u;
constexpr uint32_t kTagLeafOrigin = 4004u;
constexpr uint32_t kTagLeafSize = 4005u;
constexpr uint32_t kTagLeafWidthHeight = 4006u;
constexpr uint32_t kTagBranchLevel = 6000u;
constexpr float kPi = 3.14159265358979323846f;

uint32_t LeU32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

float LeF32(const uint8_t *p)
{
    const uint32_t bits = LeU32(p);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

bool ReadString(const uint8_t *data, size_t size, size_t &pos, std::string &out)
{
    if (pos + 4u > size)
        return false;
    const uint32_t len = LeU32(data + pos);
    pos += 4u;
    if (len > 4096u || pos + len > size)
        return false;
    out.assign(reinterpret_cast<const char *>(data + pos), len);
    pos += len;
    return true;
}

// Finds the next little-endian uint32 tag value starting at or after `from`.
size_t FindTag(const uint8_t *data, size_t size, size_t from, uint32_t tag)
{
    for (size_t i = from; i + 4u <= size; ++i) {
        if (LeU32(data + i) == tag)
            return i;
    }
    return size;
}

uint32_t NextRand(uint32_t &state)
{
    state = state * 1664525u + 1013904223u;
    return state;
}

float RandRange(uint32_t &state, float lo, float hi)
{
    const float t = static_cast<float>((NextRand(state) >> 8) & 0xFFFFu) / 65535.0f;
    return lo + (hi - lo) * t;
}

Vec3 NormalizeOr(Vec3 v, Vec3 fallback)
{
    const float len2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (!(len2 > 1.0e-8f))
        return fallback;
    const float inv = 1.0f / std::sqrt(len2);
    return {v.x * inv, v.y * inv, v.z * inv};
}

Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 Scale(Vec3 v, float s) { return {v.x * s, v.y * s, v.z * s}; }

void AppendTaperedTube(NifModel &model, const std::vector<Vec3> &spine, const std::vector<float> &radii,
                       int radialSegs, float uvVScale)
{
    if (spine.size() < 2u || spine.size() != radii.size() || radialSegs < 3)
        return;
    const uint32_t baseVertex = static_cast<uint32_t>(model.vertices.size());
    const int ringStride = radialSegs + 1;
    Vec3 prevRight{1.0f, 0.0f, 0.0f};
    float accumLen = 0.0f;

    for (size_t ri = 0; ri < spine.size(); ++ri) {
        if (ri > 0u) {
            const Vec3 d{spine[ri].x - spine[ri - 1u].x, spine[ri].y - spine[ri - 1u].y,
                         spine[ri].z - spine[ri - 1u].z};
            accumLen += std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        }
        Vec3 tangent;
        if (ri == 0u) {
            tangent = {spine[1].x - spine[0].x, spine[1].y - spine[0].y, spine[1].z - spine[0].z};
        } else if (ri + 1u == spine.size()) {
            tangent = {spine[ri].x - spine[ri - 1u].x, spine[ri].y - spine[ri - 1u].y,
                       spine[ri].z - spine[ri - 1u].z};
        } else {
            tangent = {spine[ri + 1u].x - spine[ri - 1u].x, spine[ri + 1u].y - spine[ri - 1u].y,
                       spine[ri + 1u].z - spine[ri - 1u].z};
        }
        tangent = NormalizeOr(tangent, {0.0f, 1.0f, 0.0f});
        Vec3 right = Cross(tangent, {0.0f, 0.0f, 1.0f});
        if (right.x * right.x + right.y * right.y + right.z * right.z < 1.0e-4f)
            right = Cross(tangent, {1.0f, 0.0f, 0.0f});
        if (ri > 0u) {
            // Keep frame continuous along curved branches.
            const float dot = right.x * prevRight.x + right.y * prevRight.y + right.z * prevRight.z;
            if (dot < 0.0f)
                right = Scale(right, -1.0f);
        }
        right = NormalizeOr(right, prevRight);
        prevRight = right;
        const Vec3 fwd = NormalizeOr(Cross(right, tangent), {0.0f, 0.0f, 1.0f});
        const float r = radii[ri];
        const float vCoord = accumLen * uvVScale;

        for (int si = 0; si <= radialSegs; ++si) {
            const float uCoord = static_cast<float>(si) / static_cast<float>(radialSegs);
            const float ang = uCoord * 2.0f * kPi;
            const float ca = std::cos(ang);
            const float sa = std::sin(ang);
            const Vec3 n = NormalizeOr(Add(Scale(right, ca), Scale(fwd, sa)), {1.0f, 0.0f, 0.0f});
            const Vec3 p = Add(spine[ri], Scale(n, r));
            NifVertex v{};
            v.px = p.x;
            v.py = p.y;
            v.pz = p.z;
            v.nx = n.x;
            v.ny = n.y;
            v.nz = n.z;
            v.u = uCoord * 2.0f;
            v.v = vCoord;
            v.r = 1.0f;
            v.g = 1.0f;
            v.b = 1.0f;
            v.a = 1.0f;
            model.vertices.push_back(v);
        }
    }

    for (size_t ri = 0; ri + 1u < spine.size(); ++ri) {
        const uint32_t row0 = baseVertex + static_cast<uint32_t>(ri) * static_cast<uint32_t>(ringStride);
        const uint32_t row1 = row0 + static_cast<uint32_t>(ringStride);
        for (int si = 0; si < radialSegs; ++si) {
            const uint32_t a = row0 + static_cast<uint32_t>(si);
            const uint32_t b = a + 1u;
            const uint32_t c = row1 + static_cast<uint32_t>(si);
            const uint32_t d = c + 1u;
            model.indices.push_back(a);
            model.indices.push_back(c);
            model.indices.push_back(b);
            model.indices.push_back(b);
            model.indices.push_back(c);
            model.indices.push_back(d);
        }
    }
}

void AppendLeafQuad(NifModel &model, Vec3 center, Vec3 axisU, Vec3 axisV, float halfW, float halfH)
{
    const Vec3 n = NormalizeOr(Cross(axisU, axisV), {0.0f, 1.0f, 0.0f});
    const Vec3 p0 = Add(center, Add(Scale(axisU, -halfW), Scale(axisV, -halfH)));
    const Vec3 p1 = Add(center, Add(Scale(axisU, halfW), Scale(axisV, -halfH)));
    const Vec3 p2 = Add(center, Add(Scale(axisU, halfW), Scale(axisV, halfH)));
    const Vec3 p3 = Add(center, Add(Scale(axisU, -halfW), Scale(axisV, halfH)));
    const uint32_t base = static_cast<uint32_t>(model.vertices.size());
    auto pushV = [&](Vec3 p, float u, float v) {
        NifVertex nv{};
        nv.px = p.x;
        nv.py = p.y;
        nv.pz = p.z;
        nv.nx = n.x;
        nv.ny = n.y;
        nv.nz = n.z;
        nv.u = u;
        nv.v = v;
        nv.r = 1.0f;
        nv.g = 1.0f;
        nv.b = 1.0f;
        nv.a = 1.0f;
        model.vertices.push_back(nv);
    };
    pushV(p0, 0.0f, 1.0f);
    pushV(p1, 1.0f, 1.0f);
    pushV(p2, 1.0f, 0.0f);
    pushV(p3, 0.0f, 0.0f);
    model.indices.push_back(base + 0u);
    model.indices.push_back(base + 1u);
    model.indices.push_back(base + 2u);
    model.indices.push_back(base + 0u);
    model.indices.push_back(base + 2u);
    model.indices.push_back(base + 3u);
}

} // namespace

std::string SptReader::ExtractTextureBaseName(const std::string &authoringPath)
{
    size_t slash = authoringPath.find_last_of("\\/");
    std::string name = (slash == std::string::npos) ? authoringPath : authoringPath.substr(slash + 1u);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos)
        name.resize(dot);
    for (char &c : name)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

bool SptReader::Parse(const uint8_t *data, size_t size, SptTreeDesc &out, std::string &error)
{
    out = SptTreeDesc{};
    error.clear();
    if (data == nullptr || size < 28u) {
        error = "SPT buffer too small";
        return false;
    }
    if (LeU32(data) != kTagBeginFile) {
        error = "SPT missing File_BeginFile tag (1000)";
        return false;
    }
    size_t pos = 4u;
    if (!ReadString(data, size, pos, out.headerVersion) || out.headerVersion.find("__IdvSpt_") != 0u) {
        error = "SPT invalid header signature '" + out.headerVersion + "'";
        return false;
    }

    // Locate TreeInfo (2000) -> bark texture string + tree size (2001).
    const size_t treePos = FindTag(data, size, pos, kTagTreeInfo);
    if (treePos >= size) {
        error = "SPT missing TreeInfo tag (2000)";
        return false;
    }
    pos = treePos + 4u;
    if (!ReadString(data, size, pos, out.barkTexturePath)) {
        error = "SPT truncated bark texture path";
        return false;
    }
    const size_t sizePos = FindTag(data, size, pos, kTagTreeSize);
    if (sizePos + 8u <= size) {
        const float sz = LeF32(data + sizePos + 4u);
        if (std::isfinite(sz) && sz > 10.0f && sz < 50000.0f)
            out.treeSize = sz;
    }

    // Count branch levels (6000) between TreeInfo and LeafInfo (3000).
    const size_t leafPos = FindTag(data, size, treePos + 4u, kTagLeafInfo);
    const size_t branchEnd = (leafPos < size) ? leafPos : size;
    size_t scan = treePos + 4u;
    while (scan + 4u <= branchEnd) {
        const size_t next = FindTag(data, branchEnd, scan, kTagBranchLevel);
        if (next >= branchEnd)
            break;
        ++out.branchLevelCount;
        scan = next + 4u;
    }

    // Parse LeafClusters (4000) inside LeafInfo section.
    if (leafPos < size) {
        out.hasLeafInfo = true;
        size_t lscan = leafPos + 4u;
        while (lscan + 4u <= size) {
            const size_t cpos = FindTag(data, size, lscan, kTagLeafCluster);
            if (cpos >= size)
                break;
            // Stop once we pass the WindInfo block (5000).
            const size_t windPos = FindTag(data, cpos, lscan, 5000u);
            if (windPos < cpos)
                break;
            SptLeafCluster cluster;
            if (cpos + 5u <= size)
                cluster.blossom = (data[cpos + 4u] != 0u);
            const size_t nextCluster = FindTag(data, size, cpos + 4u, kTagLeafCluster);
            const size_t windAfter = FindTag(data, size, cpos + 4u, 5000u);
            const size_t cend = std::min({nextCluster, windAfter, size});

            const size_t texTag = FindTag(data, cend, cpos + 4u, kTagLeafTex);
            if (texTag < cend) {
                size_t tpos = texTag + 4u;
                if (!ReadString(data, cend, tpos, cluster.texturePath))
                    cluster.texturePath.clear();
            }
            const size_t origTag = FindTag(data, cend, cpos + 4u, kTagLeafOrigin);
            if (origTag + 12u <= cend) {
                const float ox = LeF32(data + origTag + 4u);
                const float oy = LeF32(data + origTag + 8u);
                if (std::isfinite(ox) && std::isfinite(oy)) {
                    cluster.originX = ox;
                    cluster.originY = oy;
                }
            }
            const size_t szTag = FindTag(data, cend, cpos + 4u, kTagLeafSize);
            if (szTag + 12u <= cend) {
                const float s0 = LeF32(data + szTag + 4u);
                const float s1 = LeF32(data + szTag + 8u);
                if (std::isfinite(s0) && std::isfinite(s1) && s0 > 0.0f && s1 > 0.0f) {
                    cluster.sizeMin = s0;
                    cluster.sizeMax = s1;
                }
            }
            const size_t whTag = FindTag(data, cend, cpos + 4u, kTagLeafWidthHeight);
            if (whTag + 12u <= cend) {
                const float w = LeF32(data + whTag + 4u);
                const float h = LeF32(data + whTag + 8u);
                if (std::isfinite(w) && std::isfinite(h) && w > 0.0f && h > 0.0f) {
                    cluster.width = w;
                    cluster.height = h;
                }
            }
            out.leafClusters.push_back(std::move(cluster));
            lscan = cpos + 4u;
        }
    }

    return true;
}

bool SptReader::BuildModel(const SptTreeDesc &desc, const std::string &resolvedBarkTex,
                           const std::string &resolvedBarkNormal, const std::string &resolvedLeafTex,
                           uint32_t seed, NifModel &out, std::string &error)
{
    out = NifModel{};
    error.clear();
    const float heightM = std::clamp(desc.treeSize * kNifGameUnitToMeters, 1.2f, 40.0f);
    const float baseRadius = std::clamp(heightM * 0.042f, 0.08f, 0.9f);
    uint32_t rng = seed ? seed : 0x5EED7EEDu;
    std::vector<Vec3> canopyTips;

    // 1. Bark shape (trunk + primary + secondary branches).
    NifShape bark;
    bark.name = "SpeedTree_Bark";
    bark.diffuseTexture = resolvedBarkTex;
    bark.normalTexture = resolvedBarkNormal;
    bark.alphaTest = false;
    bark.alphaBlend = false;
    bark.twoSided = false;
    bark.firstVertex = 0u;
    bark.firstIndex = 0u;

    const int trunkRings = 7;
    std::vector<Vec3> trunkSpine;
    std::vector<float> trunkRadii;
    trunkSpine.reserve(trunkRings);
    trunkRadii.reserve(trunkRings);
    const float leanX = RandRange(rng, -0.05f, 0.05f) * heightM;
    const float leanZ = RandRange(rng, -0.05f, 0.05f) * heightM;
    for (int i = 0; i < trunkRings; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(trunkRings - 1);
        const float curve = t * t;
        trunkSpine.push_back({leanX * curve, heightM * 0.92f * t, leanZ * curve});
        const float flare = (i == 0) ? 1.38f : 1.0f;
        trunkRadii.push_back(baseRadius * flare * (1.0f - 0.80f * t));
    }
    AppendTaperedTube(out, trunkSpine, trunkRadii, 8, 0.85f);
    canopyTips.push_back(trunkSpine.back());

    const bool hasBranches = (desc.branchLevelCount >= 2u);
    if (hasBranches) {
        const int numPrimary = std::clamp(static_cast<int>(5 + (NextRand(rng) % 4u)), 5, 8);
        for (int bi = 0; bi < numPrimary; ++bi) {
            const float startT = 0.34f + 0.50f * (static_cast<float>(bi) / static_cast<float>(numPrimary));
            const float fIdx = startT * static_cast<float>(trunkRings - 1);
            const size_t i0 = std::min(static_cast<size_t>(fIdx), trunkSpine.size() - 2u);
            const float frac = fIdx - static_cast<float>(i0);
            const Vec3 origin{trunkSpine[i0].x + (trunkSpine[i0 + 1u].x - trunkSpine[i0].x) * frac,
                              trunkSpine[i0].y + (trunkSpine[i0 + 1u].y - trunkSpine[i0].y) * frac,
                              trunkSpine[i0].z + (trunkSpine[i0 + 1u].z - trunkSpine[i0].z) * frac};
            const float yaw = (2.0f * kPi * static_cast<float>(bi)) / static_cast<float>(numPrimary) +
                              RandRange(rng, -0.35f, 0.35f);
            const float pitch = RandRange(rng, 0.48f, 0.92f);
            const float branchLen = heightM * (0.44f - 0.16f * startT) * RandRange(rng, 0.85f, 1.15f);
            const float r0 = baseRadius * (0.44f - 0.18f * startT);
            const Vec3 dir{std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch)};

            std::vector<Vec3> bSpine;
            std::vector<float> bRadii;
            const int bRings = 4;
            for (int k = 0; k < bRings; ++k) {
                const float kt = static_cast<float>(k) / static_cast<float>(bRings - 1);
                Vec3 p = Add(origin, Scale(dir, branchLen * kt));
                p.y += branchLen * 0.08f * kt * kt;
                bSpine.push_back(p);
                bRadii.push_back(std::max(0.015f, r0 * (1.0f - 0.72f * kt)));
            }
            AppendTaperedTube(out, bSpine, bRadii, 6, 0.6f);
            canopyTips.push_back(bSpine.back());
            canopyTips.push_back(bSpine[2]);

            // Secondary twigs if branchLevelCount >= 3.
            if (desc.branchLevelCount >= 3u) {
                for (int si = 0; si < 2; ++si) {
                    const Vec3 sOrig = bSpine[1 + si];
                    const float sYaw = yaw + (si == 0 ? 0.65f : -0.65f) + RandRange(rng, -0.25f, 0.25f);
                    const float sPitch = pitch + RandRange(rng, 0.1f, 0.35f);
                    const float sLen = branchLen * 0.52f;
                    const Vec3 sDir{std::cos(sYaw) * std::cos(sPitch), std::sin(sPitch),
                                    std::sin(sYaw) * std::cos(sPitch)};
                    const Vec3 sEnd = Add(sOrig, Scale(sDir, sLen));
                    AppendTaperedTube(out, {sOrig, Add(sOrig, Scale(sDir, sLen * 0.5f)), sEnd},
                                      {std::max(0.012f, r0 * 0.45f), std::max(0.008f, r0 * 0.28f), 0.008f},
                                      4, 0.8f);
                    canopyTips.push_back(sEnd);
                }
            }
        }
    }

    bark.vertexCount = static_cast<uint32_t>(out.vertices.size());
    bark.indexCount = static_cast<uint32_t>(out.indices.size());
    out.shapes.push_back(std::move(bark));

    // 2. Leaf cards (alpha-cutout, two-sided) only when a real leaf texture exists.
    if (!resolvedLeafTex.empty() && !desc.leafClusters.empty()) {
        NifShape leaves;
        leaves.name = "SpeedTree_Leaves";
        leaves.diffuseTexture = resolvedLeafTex;
        leaves.alphaTest = true;
        leaves.alphaThreshold = 0.35f;
        leaves.alphaBlend = false;
        leaves.twoSided = true;
        leaves.firstVertex = static_cast<uint32_t>(out.vertices.size());
        leaves.firstIndex = static_cast<uint32_t>(out.indices.size());

        const SptLeafCluster &cl = desc.leafClusters[0];
        const float cardScale = std::clamp(0.5f * (cl.sizeMin + cl.sizeMax) * heightM * 1.45f, 0.55f, 2.8f);
        for (const Vec3 &tip : canopyTips) {
            // Place 3 crossed/angled cards around each branch tip for full canopy silhouette.
            for (int ci = 0; ci < 3; ++ci) {
                const float yaw = RandRange(rng, 0.0f, 2.0f * kPi);
                const float tilt = RandRange(rng, -0.45f, 0.45f);
                const Vec3 u = NormalizeOr({std::cos(yaw), tilt * 0.35f, std::sin(yaw)}, {1.0f, 0.0f, 0.0f});
                const Vec3 v = NormalizeOr({-std::sin(yaw) * std::sin(tilt), std::cos(tilt),
                                            std::cos(yaw) * std::sin(tilt)},
                                           {0.0f, 1.0f, 0.0f});
                const Vec3 offset{RandRange(rng, -0.4f, 0.4f) * cardScale,
                                  RandRange(rng, -0.2f, 0.35f) * cardScale,
                                  RandRange(rng, -0.4f, 0.4f) * cardScale};
                AppendLeafQuad(out, Add(tip, offset), u, v, cardScale * 0.65f, cardScale * 0.65f);
            }
        }
        leaves.vertexCount = static_cast<uint32_t>(out.vertices.size()) - leaves.firstVertex;
        leaves.indexCount = static_cast<uint32_t>(out.indices.size()) - leaves.firstIndex;
        if (leaves.indexCount > 0u)
            out.shapes.push_back(std::move(leaves));
    }

    out.hasCollision = false;
    return !out.vertices.empty() && !out.indices.empty();
}

} // namespace openck
