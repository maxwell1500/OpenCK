#include "procedurallandscape.hpp"

#include "../world/data.hpp"
#include "../world/idcollection.hpp"
#include "../world/record.hpp"
#include "editrecordcommand.hpp"
#include "macrocommand.hpp"
#include "navmeshgenerator.hpp"
#include "terrainedit.hpp"
#include "undostack.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/tes3record.hpp"
#include "../../../libs/files/esm/worldspacerecord.hpp"

#include <QAbstractItemModel>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>

namespace {

constexpr int kTes5Grid = 33;
constexpr int kTes5Quads = 32;
constexpr int kTes5CellSize = 4096;
constexpr int kTes3Grid = 65;
constexpr int kTes3Quads = 64;
constexpr int kTes3CellSize = 8192;
constexpr float kVertexStep = 128.0f;
constexpr float kPi = 3.14159265358979323846f;

bool Fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

quint64 SplitMix64(quint64 x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

struct DeterministicRng
{
    quint64 state = 0;

    explicit DeterministicRng(quint64 seed)
        : state(SplitMix64(seed))
    {
    }

    quint64 next()
    {
        state += 0x9e3779b97f4a7c15ull;
        return SplitMix64(state);
    }

    double unit()
    {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }

    float range(float lo, float hi)
    {
        return lo + static_cast<float>(unit()) * (hi - lo);
    }
};

float Hash2D(int ix, int iy, quint64 seed)
{
    const quint64 h = SplitMix64(seed ^ (static_cast<quint64>(static_cast<quint32>(ix)) * 0x9e3779b185ebca87ull)
                                 ^ (static_cast<quint64>(static_cast<quint32>(iy)) * 0xc2b2ae3d27d4eb4full));
    return static_cast<float>(h >> 40) * (1.0f / 16777216.0f); // [0, 1)
}

float Quintic(float t)
{
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

float Smoothstep(float edge0, float edge1, float x)
{
    if (edge1 <= edge0)
        return x >= edge1 ? 1.0f : 0.0f;
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float ValueNoise2D(float x, float y, quint64 seed)
{
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float fx = Quintic(x - static_cast<float>(ix));
    const float fy = Quintic(y - static_cast<float>(iy));
    const float v00 = Hash2D(ix, iy, seed);
    const float v10 = Hash2D(ix + 1, iy, seed);
    const float v01 = Hash2D(ix, iy + 1, seed);
    const float v11 = Hash2D(ix + 1, iy + 1, seed);
    const float top = v00 + (v10 - v00) * fx;
    const float bot = v01 + (v11 - v01) * fx;
    return top + (bot - top) * fy;
}

float Fbm2D(float x, float y, quint64 seed, int octaves, float lacunarity = 2.04f, float gain = 0.5f)
{
    float amp = 1.0f;
    float freq = 1.0f;
    float sum = 0.0f;
    float norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        const float n = ValueNoise2D(x * freq, y * freq, seed + static_cast<quint64>(i) * 1013ull);
        sum += (n * 2.0f - 1.0f) * amp;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
    }
    return norm > 0.0f ? (sum / norm) : 0.0f; // [-1, 1]
}

float RidgedMultifractal2D(float x, float y, quint64 seed, int octaves, float lacunarity = 2.1f, float gain = 0.52f)
{
    float amp = 1.0f;
    float freq = 1.0f;
    float weight = 1.0f;
    float sum = 0.0f;
    float norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        const float n = ValueNoise2D(x * freq, y * freq, seed + static_cast<quint64>(i) * 2027ull);
        float ridge = 1.0f - std::fabs(n * 2.0f - 1.0f);
        ridge *= ridge;
        ridge *= weight;
        weight = std::clamp(ridge * 1.85f, 0.15f, 1.0f);
        sum += ridge * amp;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
    }
    return norm > 0.0f ? (sum / norm) : 0.0f; // [0, 1]
}

struct Rgb
{
    float r = 255.0f;
    float g = 255.0f;
    float b = 255.0f;
};

Rgb LerpRgb(const Rgb& a, const Rgb& b, float t)
{
    const float k = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k};
}

void PutU16(QByteArray& bytes, int offset, quint16 value)
{
    bytes[offset] = static_cast<char>(value & 0xffu);
    bytes[offset + 1] = static_cast<char>((value >> 8) & 0xffu);
}

void PutU32(QByteArray& bytes, int offset, quint32 value)
{
    bytes[offset] = static_cast<char>(value & 0xffu);
    bytes[offset + 1] = static_cast<char>((value >> 8) & 0xffu);
    bytes[offset + 2] = static_cast<char>((value >> 16) & 0xffu);
    bytes[offset + 3] = static_cast<char>((value >> 24) & 0xffu);
}

quint32 GetU32(const QByteArray& bytes, int offset)
{
    return quint32(quint8(bytes[offset])) | (quint32(quint8(bytes[offset + 1])) << 8) |
           (quint32(quint8(bytes[offset + 2])) << 16) | (quint32(quint8(bytes[offset + 3])) << 24);
}

qint32 GetI32(const QByteArray& bytes, int offset) { return static_cast<qint32>(GetU32(bytes, offset)); }

void PutF32(QByteArray& bytes, int offset, float value)
{
    quint32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(bytes, offset, bits);
}

QByteArray MakeZBytes(const QString& text)
{
    QByteArray bytes = text.toUtf8();
    bytes.append('\0');
    return bytes;
}

void ComputeSlopes(const QVector<float>& heights, int cols, int rows, float step, QVector<float>& slopes)
{
    slopes.resize(cols * rows);
    for (int y = 0; y < rows; ++y) {
        const int ym = std::max(0, y - 1);
        const int yp = std::min(rows - 1, y + 1);
        for (int x = 0; x < cols; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(cols - 1, x + 1);
            const float dhdx = (heights[y * cols + xp] - heights[y * cols + xm]) /
                               (static_cast<float>(std::max(1, xp - xm)) * step);
            const float dhdy = (heights[yp * cols + x] - heights[ym * cols + x]) /
                               (static_cast<float>(std::max(1, yp - ym)) * step);
            slopes[y * cols + x] = std::sqrt(dhdx * dhdx + dhdy * dhdy);
        }
    }
}

void ApplyHydraulicAndThermalErosion(QVector<float>& heights, int cols, int rows, int iterations,
                                     ProceduralBiome biome)
{
    if (iterations <= 0 || cols < 3 || rows < 3)
        return;

    // Talus threshold in game units per 128-unit step (controls steepness before slumping).
    float talus = 80.0f;
    float erosionRate = 0.085f;
    float depositionRate = 0.035f;
    switch (biome) {
    case ProceduralBiome::TemperateValley:
        talus = 72.0f;
        erosionRate = 0.095f;
        break;
    case ProceduralBiome::AlpinePeaks:
        talus = 128.0f;
        erosionRate = 0.075f;
        break;
    case ProceduralBiome::DesertAshland:
        talus = 64.0f;
        erosionRate = 0.060f;
        break;
    case ProceduralBiome::CoastalIsland:
        talus = 76.0f;
        erosionRate = 0.085f;
        break;
    }

    const int n = cols * rows;
    QVector<float> delta(n, 0.0f);
    QVector<float> flow(n, 1.0f);
    QVector<int> order(n);
    for (int i = 0; i < n; ++i)
        order[i] = i;

    const int dx4[4] = {-1, 1, 0, 0};
    const int dy4[4] = {0, 0, -1, 1};
    const int dx8[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
    const int dy8[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
    const float dist8[8] = {1.4142f, 1.0f, 1.4142f, 1.0f, 1.0f, 1.4142f, 1.0f, 1.4142f};

    for (int iter = 0; iter < iterations; ++iter) {
        // 1) Thermal talus relaxation (eliminates sharp spikes & produces natural talus fans).
        std::fill(delta.begin(), delta.end(), 0.0f);
        for (int y = 1; y < rows - 1; ++y) {
            for (int x = 1; x < cols - 1; ++x) {
                const int idx = y * cols + x;
                const float h = heights[idx];
                float maxDiff = 0.0f;
                float totalExcess = 0.0f;
                float excess[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                for (int k = 0; k < 4; ++k) {
                    const float nh = heights[(y + dy4[k]) * cols + (x + dx4[k])];
                    const float diff = h - nh;
                    if (diff > talus) {
                        excess[k] = diff - talus;
                        totalExcess += excess[k];
                        maxDiff = std::max(maxDiff, diff);
                    }
                }
                if (totalExcess > 0.0f) {
                    const float move = 0.35f * (maxDiff - talus);
                    delta[idx] -= move;
                    for (int k = 0; k < 4; ++k) {
                        if (excess[k] > 0.0f) {
                            const int nidx = (y + dy4[k]) * cols + (x + dx4[k]);
                            delta[nidx] += move * (excess[k] / totalExcess);
                        }
                    }
                }
            }
        }
        for (int i = 0; i < n; ++i)
            heights[i] += delta[i];

        // 2) Hydraulic-lite drainage accumulation (highest-to-lowest pass).
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return heights[a] > heights[b];
        });
        std::fill(flow.begin(), flow.end(), 1.0f);
        std::fill(delta.begin(), delta.end(), 0.0f);

        for (int idx : order) {
            const int x = idx % cols;
            const int y = idx / cols;
            if (x == 0 || y == 0 || x == cols - 1 || y == rows - 1)
                continue;
            const float h = heights[idx];
            int bestIdx = -1;
            float bestSlope = 0.0f;
            float bestDiff = 0.0f;
            for (int k = 0; k < 8; ++k) {
                const int nidx = (y + dy8[k]) * cols + (x + dx8[k]);
                const float diff = h - heights[nidx];
                if (diff > 0.0f) {
                    const float slope = diff / dist8[k];
                    if (slope > bestSlope) {
                        bestSlope = slope;
                        bestDiff = diff;
                        bestIdx = nidx;
                    }
                }
            }
            if (bestIdx >= 0) {
                flow[bestIdx] += flow[idx];
                const float streamPower = std::min(6.0f, std::sqrt(flow[idx]));
                const float carve = std::min(bestDiff * 0.22f, erosionRate * bestSlope * streamPower);
                delta[idx] -= carve;
                delta[bestIdx] += carve * depositionRate * 10.0f;
            }
        }
        for (int i = 0; i < n; ++i)
            heights[i] += delta[i];
    }

    // Enforce safe max neighbor delta well below VHGT qint8 encoding limit (±1016 u).
    constexpr float kMaxSafeStep = 512.0f;
    for (int pass = 0; pass < 3; ++pass) {
        bool any = false;
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < cols; ++x) {
                const int idx = y * cols + x;
                if (x + 1 < cols) {
                    const int nidx = idx + 1;
                    const float diff = heights[nidx] - heights[idx];
                    if (std::fabs(diff) > kMaxSafeStep) {
                        const float excess = (std::fabs(diff) - kMaxSafeStep) * 0.5f * (diff > 0.0f ? 1.0f : -1.0f);
                        heights[idx] += excess;
                        heights[nidx] -= excess;
                        any = true;
                    }
                }
                if (y + 1 < rows) {
                    const int nidx = idx + cols;
                    const float diff = heights[nidx] - heights[idx];
                    if (std::fabs(diff) > kMaxSafeStep) {
                        const float excess = (std::fabs(diff) - kMaxSafeStep) * 0.5f * (diff > 0.0f ? 1.0f : -1.0f);
                        heights[idx] += excess;
                        heights[nidx] -= excess;
                        any = true;
                    }
                }
            }
        }
        if (!any)
            break;
    }
}

void FlattenPoiPad(QVector<float>& heights, int cols, int rows, float originX, float originY,
                   const QPointF& poi, float innerRadius, float outerRadius)
{
    const float fx = static_cast<float>((poi.x() - originX) / kVertexStep);
    const float fy = static_cast<float>((poi.y() - originY) / kVertexStep);
    const int cx = std::clamp(static_cast<int>(std::lround(fx)), 0, cols - 1);
    const int cy = std::clamp(static_cast<int>(std::lround(fy)), 0, rows - 1);
    const float targetH = heights[cy * cols + cx];
    const int radVerts = static_cast<int>(std::ceil(outerRadius / kVertexStep)) + 1;
    const int minX = std::max(0, cx - radVerts);
    const int maxX = std::min(cols - 1, cx + radVerts);
    const int minY = std::max(0, cy - radVerts);
    const int maxY = std::min(rows - 1, cy + radVerts);
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            const float wx = originX + static_cast<float>(x) * kVertexStep;
            const float wy = originY + static_cast<float>(y) * kVertexStep;
            const float d = std::hypot(wx - static_cast<float>(poi.x()), wy - static_cast<float>(poi.y()));
            if (d >= outerRadius)
                continue;
            const float w = 1.0f - Smoothstep(innerRadius, outerRadius, d);
            heights[y * cols + x] = heights[y * cols + x] + (targetH - heights[y * cols + x]) * w;
        }
    }
}

QVector<QPointF> PickAutoPois(const QVector<float>& heights, const QVector<float>& slopes,
                              const QVector<float>& riverMask, int cols, int rows,
                              float originX, float originY, float waterHeight, int desiredCount)
{
    QVector<QPointF> pois;
    if (cols < 5 || rows < 5 || desiredCount <= 0)
        return pois;

    const float worldW = static_cast<float>(cols - 1) * kVertexStep;
    const float worldH = static_cast<float>(rows - 1) * kVertexStep;
    const float minSep = std::min(worldW, worldH) * 0.34f;
    const int margin = std::max(2, std::min(cols, rows) / 8);

    struct Candidate
    {
        float x = 0.0f;
        float y = 0.0f;
        float score = 0.0f;
    };
    QVector<Candidate> candidates;
    candidates.reserve((cols - 2 * margin) * (rows - 2 * margin));

    const float centerX = originX + worldW * 0.5f;
    const float centerY = originY + worldH * 0.5f;
    const float maxRad = std::hypot(worldW * 0.5f, worldH * 0.5f);

    for (int y = margin; y < rows - margin; ++y) {
        for (int x = margin; x < cols - margin; ++x) {
            const int idx = y * cols + x;
            const float h = heights[idx];
            if (h < waterHeight + 28.0f)
                continue;
            if (riverMask[idx] > 0.35f)
                continue;
            const float slope = slopes[idx];
            const float wx = originX + static_cast<float>(x) * kVertexStep;
            const float wy = originY + static_cast<float>(y) * kVertexStep;
            const float distCenter = std::hypot(wx - centerX, wy - centerY) / std::max(1.0f, maxRad);
            // Prefer gentle slopes, comfortable elevation above water, not hugging edges.
            const float slopePenalty = slope * 4.0f;
            const float edgePenalty = distCenter * 0.6f;
            const float score = 10.0f - slopePenalty - edgePenalty;
            candidates.append({wx, wy, score});
        }
    }

    // Fallback if island/water was high: relax height filter.
    if (candidates.size() < desiredCount) {
        candidates.clear();
        for (int y = margin; y < rows - margin; ++y) {
            for (int x = margin; x < cols - margin; ++x) {
                const int idx = y * cols + x;
                const float wx = originX + static_cast<float>(x) * kVertexStep;
                const float wy = originY + static_cast<float>(y) * kVertexStep;
                candidates.append({wx, wy, heights[idx] * 0.01f - slopes[idx] * 2.0f});
            }
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.score > b.score;
    });

    for (const Candidate& c : candidates) {
        bool tooClose = false;
        for (const QPointF& existing : pois) {
            if (std::hypot(c.x - static_cast<float>(existing.x()),
                           c.y - static_cast<float>(existing.y())) < minSep) {
                tooClose = true;
                break;
            }
        }
        if (tooClose)
            continue;
        pois.append(QPointF(c.x, c.y));
        if (pois.size() >= desiredCount)
            break;
    }

    // Guarantee at least 2 POIs even on a tiny 1x1 worldspace.
    if (pois.size() < 2) {
        pois.clear();
        pois.append(QPointF(originX + worldW * 0.30f, originY + worldH * 0.35f));
        pois.append(QPointF(originX + worldW * 0.70f, originY + worldH * 0.65f));
    }
    return pois;
}

QVector<QPointF> BuildRoadControlPoints(const QVector<QPointF>& pois, quint64 seed)
{
    QVector<QPointF> pts;
    if (pois.size() < 2)
        return pts;
    DeterministicRng rng(seed ^ 0x524f4144ull);
    pts.append(pois.first());
    for (int i = 0; i + 1 < pois.size(); ++i) {
        const QPointF& a = pois[i];
        const QPointF& b = pois[i + 1];
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double len = std::hypot(dx, dy);
        if (len > 512.0) {
            // Add a gentle S-curve midpoint so the auto-road feels organic rather than ruler-straight.
            const double nx = -dy / len;
            const double ny = dx / len;
            const double offset = (rng.unit() * 2.0 - 1.0) * std::min(512.0, len * 0.14);
            const QPointF mid((a.x() + b.x()) * 0.5 + nx * offset,
                              (a.y() + b.y()) * 0.5 + ny * offset);
            pts.append(mid);
        }
        pts.append(b);
    }
    return pts;
}

float DistanceToPolyline2D(const QVector<QPointF>& points, double x, double y)
{
    if (points.size() < 2)
        return std::numeric_limits<float>::max();
    double best2 = std::numeric_limits<double>::max();
    for (int i = 0; i + 1 < points.size(); ++i) {
        const double ax = points[i].x();
        const double ay = points[i].y();
        const double dx = points[i + 1].x() - ax;
        const double dy = points[i + 1].y() - ay;
        const double len2 = dx * dx + dy * dy;
        double t = 0.0;
        if (len2 > 1.0e-12)
            t = std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.0, 1.0);
        const double ex = x - (ax + dx * t);
        const double ey = y - (ay + dy * t);
        best2 = std::min(best2, ex * ex + ey * ey);
    }
    return static_cast<float>(std::sqrt(best2));
}

void ComputeBiomeVertexColors(const QVector<float>& heights, const QVector<float>& slopes,
                              const QVector<float>& riverMask, int cols, int rows,
                              const ProceduralLandscapeOptions& options,
                              float minH, float maxH, QVector<quint8>& outRgb)
{
    outRgb.resize(cols * rows * 3);
    const float relief = std::max(1.0f, maxH - minH);

    // Biome palette colors (subtle, realistic vertex shading — multiplies diffuse textures cleanly).
    Rgb shore, lowland, upland, cliff, peak;
    switch (options.biome) {
    case ProceduralBiome::TemperateValley:
        shore   = {210.0f, 196.0f, 158.0f};
        lowland = {152.0f, 198.0f, 134.0f};
        upland  = {124.0f, 168.0f, 114.0f};
        cliff   = {142.0f, 138.0f, 132.0f};
        peak    = {238.0f, 242.0f, 248.0f};
        break;
    case ProceduralBiome::AlpinePeaks:
        shore   = {164.0f, 168.0f, 162.0f};
        lowland = {138.0f, 164.0f, 126.0f};
        upland  = {156.0f, 158.0f, 152.0f};
        cliff   = {132.0f, 134.0f, 140.0f};
        peak    = {246.0f, 250.0f, 255.0f};
        break;
    case ProceduralBiome::DesertAshland:
        shore   = {186.0f, 154.0f, 118.0f};
        lowland = {224.0f, 194.0f, 144.0f};
        upland  = {196.0f, 158.0f, 120.0f};
        cliff   = {138.0f, 118.0f, 102.0f};
        peak    = {166.0f, 146.0f, 132.0f};
        break;
    case ProceduralBiome::CoastalIsland:
        shore   = {234.0f, 218.0f, 174.0f};
        lowland = {148.0f, 202.0f, 138.0f};
        upland  = {118.0f, 166.0f, 108.0f};
        cliff   = {146.0f, 142.0f, 134.0f};
        peak    = {198.0f, 202.0f, 196.0f};
        break;
    }

    for (int i = 0; i < cols * rows; ++i) {
        const float h = heights[i];
        const float relH = std::clamp((h - minH) / relief, 0.0f, 1.0f);
        const float aboveWater = h - options.waterHeight;
        const float slope = slopes[i];

        Rgb c = LerpRgb(lowland, upland, Smoothstep(0.25f, 0.70f, relH));
        // Shoreline / riverbed blend.
        const float shoreBlend = std::max(riverMask[i], 1.0f - Smoothstep(-16.0f, 56.0f, aboveWater));
        c = LerpRgb(c, shore, shoreBlend * 0.85f);
        // Cliff / steep rock blend.
        const float cliffBlend = Smoothstep(0.45f, 0.95f, slope);
        c = LerpRgb(c, cliff, cliffBlend);
        // Peak snow / summit tint.
        const float snowThreshold = (options.biome == ProceduralBiome::AlpinePeaks) ? 0.58f : 0.82f;
        const float snowBlend = Smoothstep(snowThreshold, 0.96f, relH) * (1.0f - cliffBlend * 0.55f);
        c = LerpRgb(c, peak, snowBlend);

        outRgb[i * 3 + 0] = static_cast<quint8>(std::clamp(std::lround(c.r), 0L, 255L));
        outRgb[i * 3 + 1] = static_cast<quint8>(std::clamp(std::lround(c.g), 0L, 255L));
        outRgb[i * 3 + 2] = static_cast<quint8>(std::clamp(std::lround(c.b), 0L, 255L));
    }
}

bool FindTes5Worldspace(const Data& data, const QString& editorId, WorldspaceRecord* out)
{
    const IdCollection<WorldspaceRecord>& worlds = data.getWorldspaceCollection();
    for (int i = 0; i < worlds.size(); ++i) {
        const WorldspaceRecord& ws = worlds.getRecord(i).get();
        if (ws.editorId.compare(editorId, Qt::CaseInsensitive) == 0) {
            if (out)
                *out = ws;
            return true;
        }
    }
    return false;
}

bool ResolveTes5Ltex(Data& data, const QString& spec, quint32& outFormId, QString* error)
{
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        outFormId = 0;
        return true;
    }
    const IdCollection<LtexRecord>& ltexes = data.getLtexCollection();
    for (int i = 0; i < ltexes.size(); ++i) {
        if (ltexes.getRecord(i).isDeleted())
            continue;
        if (ltexes.getRecord(i).get().editorId.compare(trimmed, Qt::CaseInsensitive) == 0) {
            outFormId = ltexes.getRecord(i).get().formId;
            return outFormId != 0 || Fail(error, QStringLiteral("LTEX '%1' has no FormID").arg(trimmed));
        }
    }
    bool ok = false;
    const uint numeric = trimmed.toUInt(&ok, 0);
    if (ok && numeric != 0) {
        outFormId = numeric;
        return true;
    }
    return Fail(error, QStringLiteral("TES5 LTEX '%1' not found").arg(trimmed));
}

bool ResolveTes3Ltex(Data& data, const QString& spec, int& outIndex, QString* error)
{
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        outIndex = -1;
        return true;
    }
    if (IdCollection<Tes3Record>* ltexes = data.tes3CollectionFor(NAME('LTEX'))) {
        for (int i = 0; i < ltexes->size(); ++i) {
            if (ltexes->getRecord(i).isDeleted())
                continue;
            const Tes3Record& rec = ltexes->getRecord(i).get();
            if (rec.editorId.compare(trimmed, Qt::CaseInsensitive) != 0)
                continue;
            for (const RawSubRecord& raw : rec.rawSubRecords) {
                if (raw.name == NAME('INTV') && raw.data.size() >= 4) {
                    outIndex = GetI32(raw.data, 0);
                    return true;
                }
            }
        }
    }
    bool ok = false;
    const int numeric = trimmed.toInt(&ok, 10);
    if (ok && numeric >= 0) {
        outIndex = numeric;
        return true;
    }
    return Fail(error, QStringLiteral("TES3 LTEX '%1' not found").arg(trimmed));
}

void PaintTes5AlphaLayer(LandRecord& land, int quadrant, quint32 ltexFormId,
                         const QVector<QPair<quint16, float>>& samples)
{
    if (ltexFormId == 0 || samples.isEmpty())
        return;

    struct Entry
    {
        NAME name = 0;
        QByteArray data;
        bool raw = false;
    };
    QHash<NAME, QVector<QByteArray>> rawByName;
    for (const RawSubRecord& raw : land.rawSubRecords)
        rawByName[raw.name].append(raw.data);
    QHash<NAME, int> rawCursor;
    QVector<Entry> entries;
    for (NAME name : land.loadOrder) {
        const QVector<QByteArray>& candidates = rawByName[name];
        int& cursor = rawCursor[name];
        if (cursor < candidates.size())
            entries.append(Entry{name, candidates[cursor++], true});
        else
            entries.append(Entry{name, QByteArray(), false});
    }
    for (auto it = rawByName.constBegin(); it != rawByName.constEnd(); ++it) {
        int& cursor = rawCursor[it.key()];
        while (cursor < it.value().size())
            entries.append(Entry{it.key(), it.value()[cursor++], true});
    }

    // Remove previous ATXT/VTXT for the same texture+quadrant.
    for (int i = 0; i < entries.size(); ++i) {
        if (!entries[i].raw || entries[i].name != NAME('ATXT') || entries[i].data.size() < 8)
            continue;
        if (GetU32(entries[i].data, 0) != ltexFormId || static_cast<quint8>(entries[i].data[4]) != quadrant)
            continue;
        entries.removeAt(i);
        while (i < entries.size() && entries[i].raw && entries[i].name == NAME('VTXT'))
            entries.removeAt(i);
        --i;
    }

    // Ensure a base BTXT exists for this quadrant before appending ATXT/VTXT.
    bool hasBase = false;
    for (const Entry& entry : entries) {
        if (entry.raw && entry.name == NAME('BTXT') && entry.data.size() >= 8 &&
            static_cast<quint8>(entry.data[4]) == quadrant) {
            hasBase = true;
            break;
        }
    }
    if (!hasBase) {
        QByteArray base(8, '\0');
        PutU32(base, 0, ltexFormId);
        base[4] = static_cast<char>(static_cast<quint8>(quadrant));
        base[5] = static_cast<char>(0xff);
        base[6] = static_cast<char>(0xff);
        base[7] = static_cast<char>(0xff);
        entries.append(Entry{NAME('BTXT'), base, true});
    }

    int nextLayer = 1;
    for (const Entry& entry : entries) {
        if (entry.raw && entry.name == NAME('ATXT') && entry.data.size() >= 8 &&
            static_cast<quint8>(entry.data[4]) == quadrant) {
            nextLayer = std::max(nextLayer, static_cast<int>(static_cast<quint8>(entry.data[6])) + 1);
        }
    }

    QByteArray atxt(8, '\0');
    PutU32(atxt, 0, ltexFormId);
    atxt[4] = static_cast<char>(static_cast<quint8>(quadrant));
    atxt[5] = static_cast<char>(0x86);
    atxt[6] = static_cast<char>(static_cast<quint8>(std::min(nextLayer, 255)));
    atxt[7] = '\0';
    entries.append(Entry{NAME('ATXT'), atxt, true});

    QByteArray vtxt(samples.size() * 8, '\0');
    for (int i = 0; i < samples.size(); ++i) {
        const int off = i * 8;
        PutU16(vtxt, off, samples[i].first);
        PutU16(vtxt, off + 2, 0);
        PutF32(vtxt, off + 4, samples[i].second);
    }
    entries.append(Entry{NAME('VTXT'), vtxt, true});

    land.loadOrder.clear();
    land.rawSubRecords.clear();
    for (const Entry& entry : entries) {
        land.loadOrder.append(entry.name);
        if (entry.raw)
            land.rawSubRecords.append(RawSubRecord{entry.name, entry.data});
    }
}

void ComputeTes3Normals(const QVector<float>& heights, QByteArray& outVnml)
{
    outVnml.resize(kTes3Grid * kTes3Grid * 3);
    for (int y = 0; y < kTes3Grid; ++y) {
        const int ym = std::max(0, y - 1);
        const int yp = std::min(kTes3Grid - 1, y + 1);
        for (int x = 0; x < kTes3Grid; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(kTes3Grid - 1, x + 1);
            const float dhdx = (heights[y * kTes3Grid + xp] - heights[y * kTes3Grid + xm]) /
                               (static_cast<float>(std::max(1, xp - xm)) * kVertexStep);
            const float dhdy = (heights[yp * kTes3Grid + x] - heights[ym * kTes3Grid + x]) /
                               (static_cast<float>(std::max(1, yp - ym)) * kVertexStep);
            const float nx = -dhdx;
            const float ny = -dhdy;
            const float nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            const float inv = len > 1.0e-8f ? 127.0f / len : 127.0f;
            const int idx = (y * kTes3Grid + x) * 3;
            outVnml[idx + 0] = static_cast<char>(static_cast<qint8>(std::clamp(std::lround(nx * inv), -127L, 127L)));
            outVnml[idx + 1] = static_cast<char>(static_cast<qint8>(std::clamp(std::lround(ny * inv), -127L, 127L)));
            outVnml[idx + 2] = static_cast<char>(static_cast<qint8>(std::clamp(std::lround(nz * inv), 1L, 127L)));
        }
    }
}

void UpdateTes3LandAll(Tes3Record& land, const QVector<float>& localHeights, const QByteArray& localVclr,
                       const QByteArray* optionalVtex)
{
    QVector<float> quantized(kTes3Grid * kTes3Grid);
    for (int i = 0; i < quantized.size(); ++i)
        quantized[i] = WorldTerrainEditor::quantizeHeight(localHeights.value(i, 0.0f));

    QByteArray vhgt(4 + kTes3Grid * kTes3Grid, '\0');
    const float offsetUnits = quantized[0] / 8.0f;
    PutF32(vhgt, 0, offsetUnits);
    float rowUnits = offsetUnits;
    for (int y = 0; y < kTes3Grid; ++y) {
        const float targetRow = quantized[y * kTes3Grid] / 8.0f;
        int deltaRow = std::clamp(static_cast<int>(std::lround(targetRow - rowUnits)), -128, 127);
        vhgt[4 + y * kTes3Grid] = static_cast<char>(static_cast<qint8>(deltaRow));
        rowUnits += static_cast<float>(deltaRow);
        float colUnits = rowUnits;
        for (int x = 1; x < kTes3Grid; ++x) {
            const float target = quantized[y * kTes3Grid + x] / 8.0f;
            int delta = std::clamp(static_cast<int>(std::lround(target - colUnits)), -128, 127);
            vhgt[4 + y * kTes3Grid + x] = static_cast<char>(static_cast<qint8>(delta));
            colUnits += static_cast<float>(delta);
        }
    }

    QByteArray vnml;
    ComputeTes3Normals(quantized, vnml);

    const auto store = [&land](NAME name, const QByteArray& bytes) {
        for (RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name == name) {
                raw.data = bytes;
                return;
            }
        }
        land.rawSubRecords.append(RawSubRecord{name, bytes});
        land.loadOrder.append(name);
    };
    store(NAME('VHGT'), vhgt);
    store(NAME('VNML'), vnml);
    store(NAME('VCLR'), localVclr);
    if (optionalVtex && !optionalVtex->isEmpty())
        store(NAME('VTEX'), *optionalVtex);
}

struct Tes3Target
{
    int cellIndex = -1;
    int landIndex = -1;
    int gridX = 0;
    int gridY = 0;
    quint32 cellFormId = 0;
};

bool CollectTes3Cells(Data& data, const QString& worldspaceEditorId, QVector<Tes3Target>& out)
{
    IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!cells || !lands)
        return false;
    QHash<quint64, int> landByGrid;
    for (int i = 0; i < lands->size(); ++i) {
        if (lands->getRecord(i).isDeleted())
            continue;
        const Tes3Record& land = lands->getRecord(i).get();
        for (const RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                landByGrid.insert(WorldTerrainEditor::gridKey(GetI32(raw.data, 0), GetI32(raw.data, 4)), i);
                break;
            }
        }
    }
    const QString prefix = worldspaceEditorId + QStringLiteral("_Cell_");
    out.clear();
    for (int i = 0; i < cells->size(); ++i) {
        if (cells->getRecord(i).isDeleted())
            continue;
        const Tes3Record& cell = cells->getRecord(i).get();
        if (!cell.editorId.startsWith(prefix, Qt::CaseInsensitive))
            continue;
        for (const RawSubRecord& raw : cell.rawSubRecords) {
            if (raw.name != NAME('DATA') || raw.data.size() < 12)
                continue;
            const quint32 flags = GetU32(raw.data, 0);
            if ((flags & 1u) != 0)
                break;
            const int gx = GetI32(raw.data, 4);
            const int gy = GetI32(raw.data, 8);
            const auto it = landByGrid.constFind(WorldTerrainEditor::gridKey(gx, gy));
            if (it == landByGrid.constEnd())
                break;
            out.append(Tes3Target{i, it.value(), gx, gy, cell.formId});
            break;
        }
    }
    return !out.isEmpty();
}

struct Tes5Target
{
    int landIndex = -1;
    int gridX = 0;
    int gridY = 0;
    quint32 cellFormId = 0;
};

bool CollectTes5Cells(Data& data, const QString& worldspaceEditorId, quint32& outWorldFormId,
                      QVector<Tes5Target>& out)
{
    WorldspaceRecord ws;
    if (!FindTes5Worldspace(data, worldspaceEditorId, &ws))
        return false;
    outWorldFormId = ws.formId;
    IdCollection<LandRecord>& lands = data.getLandCollection();
    QHash<quint64, int> landByGrid;
    for (int i = 0; i < lands.size(); ++i) {
        if (lands.getRecord(i).isDeleted())
            continue;
        const LandRecord& land = lands.getRecord(i).get();
        landByGrid.insert(WorldTerrainEditor::gridKey(land.cellX, land.cellY), i);
    }
    out.clear();
    for (quint32 cellFormId : data.cellsInWorldspace(ws.formId)) {
        const CellRecord* cell = data.cellByFormId(cellFormId);
        if (!cell || (cell->flags & 1u) != 0)
            continue;
        const int gx = static_cast<qint32>(cell->cellX);
        const int gy = static_cast<qint32>(cell->cellY);
        const auto it = landByGrid.constFind(WorldTerrainEditor::gridKey(gx, gy));
        if (it == landByGrid.constEnd())
            continue;
        out.append(Tes5Target{it.value(), gx, gy, cellFormId});
    }
    return !out.isEmpty();
}

struct ResolvedBaseProp
{
    quint32 formId = 0;
    QString editorId;
};

bool ResolveScatterBaseObject(Data& data, const BaseObjectRef& ref, ResolvedBaseProp& out, QString* error)
{
    if (ref.formId == 0 && ref.editorId.trimmed().isEmpty())
        return Fail(error, QStringLiteral("scatter base object must specify a FormID or Editor ID"));
    if (data.currentGame() == GameFormat::Game::Morrowind) {
        for (NAME code : data.tes3CollectionCodes()) {
            if (code == NAME('CELL') || code == NAME('LAND') || code == NAME('WRLD'))
                continue;
            IdCollection<Tes3Record>* coll = data.tes3CollectionFor(code);
            if (!coll)
                continue;
            for (int i = 0; i < coll->size(); ++i) {
                if (coll->getRecord(i).isDeleted())
                    continue;
                const Tes3Record& rec = coll->getRecord(i).get();
                const bool match = ref.formId != 0
                    ? (rec.formId == ref.formId)
                    : (rec.editorId.compare(ref.editorId.trimmed(), Qt::CaseInsensitive) == 0);
                if (match && !rec.editorId.isEmpty()) {
                    out.formId = rec.formId;
                    out.editorId = rec.editorId;
                    return true;
                }
            }
        }
        return Fail(error, QStringLiteral("TES3 scatter base object '%1' not found")
                               .arg(ref.editorId.isEmpty() ? QString::number(ref.formId) : ref.editorId));
    }

    const auto structural = [](CkId::Type type) {
        return type == CkId::Type_Cel_ || type == CkId::Type_Refr_ || type == CkId::Type_Achr_
            || type == CkId::Type_Land_ || type == CkId::Type_WRLD_ || type == CkId::Type_Ltex_
            || type == CkId::Type_Glob_ || type == CkId::Type_Scpt_ || type == CkId::Type_Txst_
            || type == CkId::Type_None;
    };
    for (const Data::TypedCollection& tc : data.allCollectionsWithTypes()) {
        if (!tc.collection || structural(tc.type))
            continue;
        IRecordCollection* coll = tc.collection;
        QSet<QString> activeIds;
        for (const QString& id : coll->getAllIds(false))
            activeIds.insert(id);
        for (int i = 0; i < coll->count(); ++i) {
            if (!activeIds.isEmpty() && !activeIds.contains(coll->getEditorId(i)))
                continue;
            const bool match = ref.formId != 0
                ? (coll->getFormId(i) == ref.formId)
                : (coll->getEditorId(i).compare(ref.editorId.trimmed(), Qt::CaseInsensitive) == 0);
            if (!match)
                continue;
            out.formId = coll->getFormId(i);
            out.editorId = coll->getEditorId(i);
            return out.formId != 0;
        }
    }
    return Fail(error, QStringLiteral("scatter base object '%1' not found")
                           .arg(ref.editorId.isEmpty() ? QString::number(ref.formId) : ref.editorId));
}

struct ProceduralScatterEntry
{
    RefrRecord record;
    quint32 cellFormId = 0;
};

class ProceduralScatterCommand : public Command
{
public:
    ProceduralScatterCommand(Data* data, QVector<ProceduralScatterEntry> entries, const QString& description)
        : mData(data), mEntries(std::move(entries)), mName(description)
    {
    }

    void execute() override
    {
        if (!mData)
            return;
        IdCollection<RefrRecord>& collection = mData->getRefrCollection();
        for (const ProceduralScatterEntry& entry : mEntries) {
            Record<RefrRecord> record(State_ModifiedOnly, nullptr, &entry.record);
            collection.appendRecord(record, CkId::Type_Refr_);
            mData->setRefrParentCell(entry.record.formId, entry.cellFormId);
        }
        if (QAbstractItemModel* model = mData->getTableModel(CkId::Type_Refr_))
            model->dataChanged(model->index(0, 0), model->index(model->rowCount() - 1, model->columnCount() - 1));
    }

    void undo() override
    {
        if (!mData)
            return;
        IdCollection<RefrRecord>& collection = mData->getRefrCollection();
        for (int i = mEntries.size() - 1; i >= 0; --i) {
            const ProceduralScatterEntry& entry = mEntries[i];
            mData->setRecordParentCell(NAME('REFR'), entry.record.formId, 0);
            const int index = collection.searchId(entry.record.editorId);
            if (index >= 0)
                collection.removeRows(index, 1);
        }
        if (QAbstractItemModel* model = mData->getTableModel(CkId::Type_Refr_))
            model->dataChanged(model->index(0, 0), model->index(model->rowCount() - 1, model->columnCount() - 1));
    }

    QString name() const override { return mName; }

private:
    Data* mData = nullptr;
    QVector<ProceduralScatterEntry> mEntries;
    QString mName;
};

quint32 NextTes3RefNum(const Tes3Record& cell)
{
    quint32 maxRef = 0;
    bool any = false;
    for (const RawSubRecord& raw : cell.rawSubRecords) {
        if (raw.name == NAME('FRMR') && raw.data.size() >= 4) {
            maxRef = std::max(maxRef, GetU32(raw.data, 0));
            any = true;
        }
    }
    return any ? maxRef + 1 : 1;
}

void AppendTes3Ref(Tes3Record& cell, quint32 refNum, const QString& baseEditorId, float x, float y, float z,
                   float yaw, float scale)
{
    const auto append = [&cell](NAME name, const QByteArray& data) {
        cell.rawSubRecords.append(RawSubRecord{name, data});
        cell.loadOrder.append(name);
    };
    QByteArray frmr(4, '\0');
    PutU32(frmr, 0, refNum);
    append(NAME('FRMR'), frmr);
    append(NAME('NAME'), MakeZBytes(baseEditorId));
    if (std::fabs(scale - 1.0f) > 1.0e-6f) {
        QByteArray xscl(4, '\0');
        PutF32(xscl, 0, scale);
        append(NAME('XSCL'), xscl);
    }
    QByteArray data(24, '\0');
    PutF32(data, 0, x);
    PutF32(data, 4, y);
    PutF32(data, 8, z);
    PutF32(data, 12, 0.0f);
    PutF32(data, 16, 0.0f);
    PutF32(data, 20, yaw);
    append(NAME('DATA'), data);
}

float SampleGlobalBilinear(const QVector<float>& grid, int cols, int rows, float fx, float fy)
{
    fx = std::clamp(fx, 0.0f, static_cast<float>(cols - 1));
    fy = std::clamp(fy, 0.0f, static_cast<float>(rows - 1));
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const int x1 = std::min(x0 + 1, cols - 1);
    const int y1 = std::min(y0 + 1, rows - 1);
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const float top = grid[y0 * cols + x0] + (grid[y0 * cols + x1] - grid[y0 * cols + x0]) * tx;
    const float bot = grid[y1 * cols + x0] + (grid[y1 * cols + x1] - grid[y1 * cols + x0]) * tx;
    return top + (bot - top) * ty;
}

} // namespace

QString ProceduralLandscapeGenerator::biomeName(ProceduralBiome biome)
{
    switch (biome) {
    case ProceduralBiome::TemperateValley:
        return QStringLiteral("Temperate Valley");
    case ProceduralBiome::AlpinePeaks:
        return QStringLiteral("Alpine Peaks");
    case ProceduralBiome::DesertAshland:
        return QStringLiteral("Desert / Ashland");
    case ProceduralBiome::CoastalIsland:
        return QStringLiteral("Coastal Island");
    }
    return QStringLiteral("Temperate Valley");
}

ProceduralHeightfield ProceduralLandscapeGenerator::synthesizeHeightfield(
    int columns, int rows, float originWorldX, float originWorldY,
    const ProceduralLandscapeOptions& options)
{
    ProceduralHeightfield field;
    if (columns < 2 || rows < 2)
        return field;

    field.columns = columns;
    field.rows = rows;
    field.originWorldX = originWorldX;
    field.originWorldY = originWorldY;
    field.vertexStep = kVertexStep;
    field.heights.resize(columns * rows);
    field.riverMask.fill(0.0f, columns * rows);

    const float elevScale = std::clamp(options.elevationScale, 0.25f, 2.5f);
    const quint64 seedA = SplitMix64(options.seed ^ 0x4f50454e434bull);
    const quint64 seedB = SplitMix64(options.seed ^ 0x4d343242494full);
    const quint64 seedC = SplitMix64(options.seed ^ 0x524956455231ull);

    DeterministicRng rng(seedC);
    const float riverPhase = rng.range(0.0f, 2.0f * kPi);
    const float riverAmp = rng.range(0.10f, 0.20f);
    const float riverShift = rng.range(-0.12f, 0.12f);
    const bool riverHorizontal = (rng.next() & 1u) != 0;

    const float worldW = static_cast<float>(columns - 1) * kVertexStep;
    const float worldH = static_cast<float>(rows - 1) * kVertexStep;

    for (int y = 0; y < rows; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(rows - 1);
        for (int x = 0; x < columns; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(columns - 1);
            // World-scale normalized coordinates so TES3 (65x65) and TES5 (33x33) have natural feature sizes.
            const float wx = (originWorldX + static_cast<float>(x) * kVertexStep) / 4096.0f;
            const float wy = (originWorldY + static_cast<float>(y) * kVertexStep) / 4096.0f;

            // Slight domain warp for organic landforms.
            const float warpX = Fbm2D(wx * 0.55f, wy * 0.55f, seedB, 3) * 0.35f;
            const float warpY = Fbm2D(wx * 0.55f + 19.3f, wy * 0.55f - 7.1f, seedB + 97ull, 3) * 0.35f;
            const float sx = wx + warpX;
            const float sy = wy + warpY;

            const float fbm = Fbm2D(sx * 0.72f, sy * 0.72f, seedA, 5);
            const float ridged = RidgedMultifractal2D(sx * 0.65f, sy * 0.65f, seedB, 5);
            const float detail = Fbm2D(wx * 2.4f, wy * 2.4f, seedC, 3);

            float h = options.baseGroundHeight;
            float riverMask = 0.0f;

            switch (options.biome) {
            case ProceduralBiome::TemperateValley: {
                // Gentle rolling hills rising slightly toward the valley sides.
                const float hill = (fbm * 0.65f + (ridged - 0.35f) * 0.45f) * 320.0f + detail * 28.0f;
                h = options.baseGroundHeight + hill * elevScale;
                if (options.carveRiverOrCoast) {
                    const float along = riverHorizontal ? u : v;
                    const float across = riverHorizontal ? v : u;
                    const float centerline = 0.5f + riverShift + riverAmp * std::sin(along * 2.0f * kPi + riverPhase);
                    const float distNorm = std::fabs(across - centerline);
                    const float bedFactor = 1.0f - Smoothstep(0.035f, 0.115f, distNorm);
                    const float bankFactor = 1.0f - Smoothstep(0.08f, 0.24f, distNorm);
                    const float riverBedH = options.waterHeight - 56.0f;
                    const float bankH = options.waterHeight + 72.0f;
                    h = h + (bankH - h) * (bankFactor * 0.55f);
                    h = h + (riverBedH - h) * bedFactor;
                    riverMask = bedFactor;
                }
                break;
            }
            case ProceduralBiome::AlpinePeaks: {
                // Dramatic ridged mountain peaks with a glacial valley pass.
                const float peaks = (ridged * 920.0f + fbm * 220.0f + detail * 48.0f - 140.0f) * elevScale;
                h = options.baseGroundHeight + peaks;
                if (options.carveRiverOrCoast) {
                    const float along = riverHorizontal ? u : v;
                    const float across = riverHorizontal ? v : u;
                    const float centerline = 0.5f + riverShift * 0.7f +
                                             (riverAmp * 0.7f) * std::sin(along * 1.6f * kPi + riverPhase);
                    const float distNorm = std::fabs(across - centerline);
                    const float passFactor = 1.0f - Smoothstep(0.06f, 0.22f, distNorm);
                    const float passFloor = options.baseGroundHeight - 40.0f;
                    h = h + (passFloor - h) * (passFactor * 0.78f);
                    riverMask = 1.0f - Smoothstep(0.025f, 0.065f, distNorm);
                    if (riverMask > 0.0f)
                        h = h + ((options.waterHeight - 32.0f) - h) * (riverMask * 0.75f);
                }
                break;
            }
            case ProceduralBiome::DesertAshland: {
                // Wind-swept dunes + terraced mesa ridges + dry arroyo.
                const float dunes = std::sin((sx * 2.6f + sy * 1.1f) * kPi + fbm * 2.2f) * 56.0f;
                const float rawMesa = std::max(0.0f, ridged - 0.45f) * 680.0f;
                // Terraced plateau step for mesa silhouette.
                const float mesa = std::floor(rawMesa / 96.0f) * 96.0f +
                                   Smoothstep(0.25f, 0.85f, std::fmod(rawMesa, 96.0f) / 96.0f) * 96.0f;
                h = options.baseGroundHeight + (fbm * 140.0f + dunes + mesa * 0.65f + detail * 22.0f) * elevScale;
                if (options.carveRiverOrCoast) {
                    const float along = riverHorizontal ? u : v;
                    const float across = riverHorizontal ? v : u;
                    const float centerline = 0.5f + riverShift + riverAmp * std::sin(along * 2.2f * kPi + riverPhase);
                    const float distNorm = std::fabs(across - centerline);
                    const float arroyo = 1.0f - Smoothstep(0.03f, 0.11f, distNorm);
                    const float arroyoH = options.waterHeight + 24.0f;
                    h = h + (arroyoH - h) * (arroyo * 0.72f);
                    riverMask = arroyo * 0.45f;
                }
                break;
            }
            case ProceduralBiome::CoastalIsland: {
                // Radial island silhouette with perturbed coastline, beach shelf, and hilly interior.
                const float dx = (u - 0.5f) * 2.0f;
                const float dy = (v - 0.5f) * 2.0f;
                const float coastNoise = Fbm2D(wx * 0.8f + 5.1f, wy * 0.8f - 3.7f, seedC, 3) * 0.18f;
                const float r = std::hypot(dx, dy) + coastNoise;
                const float landMask = options.carveRiverOrCoast ? (1.0f - Smoothstep(0.55f, 0.96f, r)) : 1.0f;
                const float beachShelf = Smoothstep(0.45f, 0.72f, landMask);
                const float interior = (fbm * 210.0f + ridged * 380.0f + detail * 32.0f) * elevScale;
                const float seaFloor = options.waterHeight - 136.0f;
                const float landH = options.waterHeight + 28.0f +
                                    (options.baseGroundHeight - options.waterHeight + interior) * beachShelf;
                h = seaFloor + (landH - seaFloor) * landMask;
                riverMask = 1.0f - Smoothstep(0.08f, 0.42f, landMask);
                break;
            }
            }

            field.heights[y * columns + x] = h;
            field.riverMask[y * columns + x] = std::clamp(riverMask, 0.0f, 1.0f);
        }
    }

    // Apply hydraulic-lite + thermal talus erosion.
    const int iters = std::clamp(options.erosionIterations, 0, 24);
    ApplyHydraulicAndThermalErosion(field.heights, columns, rows, iters, options.biome);

    // Compute slopes and pick well-separated flat/gentle POIs.
    ComputeSlopes(field.heights, columns, rows, kVertexStep, field.slopes);
    const int poiCount = (worldW >= 8192.0f && worldH >= 8192.0f) ? 3 : 2;
    field.poiLocations = PickAutoPois(field.heights, field.slopes, field.riverMask,
                                      columns, rows, originWorldX, originWorldY,
                                      options.waterHeight, poiCount);

    // Gently flatten clearing pads around each POI so buildings / player spawns sit level.
    for (const QPointF& poi : field.poiLocations)
        FlattenPoiPad(field.heights, columns, rows, originWorldX, originWorldY, poi, 224.0f, 448.0f);

    // Quantize every vertex on the shared global grid to exact 8-unit VHGT steps -> guaranteed zero seams.
    float minH = std::numeric_limits<float>::max();
    float maxH = std::numeric_limits<float>::lowest();
    for (float& h : field.heights) {
        h = WorldTerrainEditor::quantizeHeight(h);
        minH = std::min(minH, h);
        maxH = std::max(maxH, h);
    }
    field.minHeight = minH;
    field.maxHeight = maxH;

    // Recompute final slopes and biome vertex colors from quantized heights.
    ComputeSlopes(field.heights, columns, rows, kVertexStep, field.slopes);
    ComputeBiomeVertexColors(field.heights, field.slopes, field.riverMask,
                             columns, rows, options, minH, maxH, field.colorsRgb);
    return field;
}

bool ProceduralLandscapeGenerator::bakeWorldNavMesh(const ProceduralHeightfield& field, float waterHeight,
                                                    int* outTriangleCount, double* outWalkableArea)
{
    if (outTriangleCount)
        *outTriangleCount = 0;
    if (outWalkableArea)
        *outWalkableArea = 0.0;
    if (field.columns < 2 || field.rows < 2 || field.heights.size() != field.columns * field.rows)
        return false;

    // Subsample large grids slightly so NavMeshGenerator stays snappy while covering the entire world.
    const int maxDim = 97;
    const int stride = std::max(1, std::max(field.columns, field.rows) / maxDim);
    const int subCols = (field.columns - 1) / stride + 1;
    const int subRows = (field.rows - 1) / stride + 1;

    QVector<QVector3D> navVerts;
    navVerts.reserve(subCols * subRows);
    QVector<float> subHeights;
    subHeights.reserve(subCols * subRows);

    for (int sy = 0; sy < subRows; ++sy) {
        const int y = std::min(field.rows - 1, sy * stride);
        for (int sx = 0; sx < subCols; ++sx) {
            const int x = std::min(field.columns - 1, sx * stride);
            const float wx = field.originWorldX + static_cast<float>(x) * field.vertexStep;
            const float wy = field.originWorldY + static_cast<float>(y) * field.vertexStep;
            const float wz = field.heights[y * field.columns + x];
            // Same game->nav coordinate convention as MainWindow::bakeCellNavMesh: (x, z, -y).
            navVerts.append(QVector3D(wx, wz, -wy));
            subHeights.append(wz);
        }
    }

    QVector<unsigned int> navIndices;
    navIndices.reserve((subCols - 1) * (subRows - 1) * 6);
    for (int sy = 0; sy + 1 < subRows; ++sy) {
        for (int sx = 0; sx + 1 < subCols; ++sx) {
            const unsigned int v00 = static_cast<unsigned int>(sy * subCols + sx);
            const unsigned int v10 = v00 + 1u;
            const unsigned int v01 = v00 + static_cast<unsigned int>(subCols);
            const unsigned int v11 = v01 + 1u;

            // Skip submerged water quads so walkable navmesh reflects dry land.
            if (subHeights[v00] >= waterHeight && subHeights[v10] >= waterHeight && subHeights[v01] >= waterHeight) {
                navIndices.append(v00);
                navIndices.append(v10);
                navIndices.append(v01);
            }
            if (subHeights[v10] >= waterHeight && subHeights[v11] >= waterHeight && subHeights[v01] >= waterHeight) {
                navIndices.append(v10);
                navIndices.append(v11);
                navIndices.append(v01);
            }
        }
    }

    if (navIndices.isEmpty())
        return false;

    NavMeshGenerator generator;
    const NavMeshGenerator::NavMesh nav = generator.generateFromVertices(navVerts, navIndices);
    double area = 0.0;
    for (const NavMeshGenerator::NavTriangle& tri : nav.triangles)
        area += 0.5 * static_cast<double>(QVector3D::crossProduct(tri.v1 - tri.v0, tri.v2 - tri.v0).length());

    if (outTriangleCount)
        *outTriangleCount = nav.triangles.size();
    if (outWalkableArea)
        *outWalkableArea = area;
    return !nav.triangles.isEmpty();
}

bool ProceduralLandscapeGenerator::generate(Data& data, const ProceduralLandscapeOptions& options,
                                            UndoStack* undoStack, ProceduralLandscapeResult* result)
{
    ProceduralLandscapeResult local;
    if (result)
        *result = local;

    auto fail = [&](const QString& message) {
        local.ok = false;
        local.error = message;
        if (result)
            *result = local;
        return false;
    };

    const QString editorId = options.worldspaceEditorId.trimmed();
    if (editorId.isEmpty())
        return fail(QStringLiteral("worldspaceEditorId is required"));
    if (options.gridSize < 1 || options.gridSize > 5)
        return fail(QStringLiteral("gridSize must be between 1 and 5"));
    if (!std::isfinite(options.baseGroundHeight) || !std::isfinite(options.waterHeight) ||
        !std::isfinite(options.elevationScale) || options.elevationScale <= 0.0f) {
        return fail(QStringLiteral("height and elevation parameters must be finite and positive"));
    }

    const bool isTes3 = (options.format == WorldspaceFormat::Tes3Morrowind);
    if (isTes3 && data.currentGame() != GameFormat::Game::Morrowind)
        return fail(QStringLiteral("TES3 procedural landscape requires an active Morrowind plugin"));
    if (!isTes3 && data.currentGame() == GameFormat::Game::Morrowind)
        return fail(QStringLiteral("TES5/FO4/Starfield procedural landscape requires a non-Morrowind plugin"));

    // Resolve scatter props up front before mutating anything.
    QVector<ResolvedBaseProp> resolvedProps;
    if (options.scatterFoliage && !options.scatterProps.isEmpty()) {
        QString propErr;
        for (const BaseObjectRef& ref : options.scatterProps) {
            ResolvedBaseProp prop;
            if (!ResolveScatterBaseObject(data, ref, prop, &propErr))
                return fail(propErr);
            resolvedProps.append(prop);
        }
    }

    // Resolve optional cliff / accent terrain textures up front.
    quint32 tes5CliffLtex = 0;
    quint32 tes5AccentLtex = 0;
    int tes3DefaultLtex = -1;
    int tes3CliffLtex = -1;
    int tes3AccentLtex = -1;
    {
        QString ltexErr;
        if (!isTes3) {
            if (!ResolveTes5Ltex(data, options.cliffLtex, tes5CliffLtex, &ltexErr))
                return fail(ltexErr);
            if (!ResolveTes5Ltex(data, options.accentLtex, tes5AccentLtex, &ltexErr))
                return fail(ltexErr);
        } else {
            if (!ResolveTes3Ltex(data, options.defaultGroundLtex, tes3DefaultLtex, &ltexErr))
                return fail(ltexErr);
            if (!ResolveTes3Ltex(data, options.cliffLtex, tes3CliffLtex, &ltexErr))
                return fail(ltexErr);
            if (!ResolveTes3Ltex(data, options.accentLtex, tes3AccentLtex, &ltexErr))
                return fail(ltexErr);
        }
    }

    // ─── TES3 / Morrowind path ───────────────────────────────────────────
    if (isTes3) {
        QVector<Tes3Target> targets;
        if (!CollectTes3Cells(data, editorId, targets)) {
            if (!options.createWorldspaceIfMissing)
                return fail(QStringLiteral("TES3 worldspace '%1' not found").arg(editorId));
            NewWorldspaceOptions createOpts;
            createOpts.editorId = editorId;
            createOpts.displayName = options.displayName.trimmed().isEmpty() ? editorId : options.displayName.trimmed();
            createOpts.format = WorldspaceFormat::Tes3Morrowind;
            createOpts.gridSize = options.gridSize;
            createOpts.baseGroundHeight = options.baseGroundHeight;
            createOpts.waterHeight = options.waterHeight;
            createOpts.defaultGroundLtex = options.defaultGroundLtex;
            createOpts.profile = StarterHeightProfile::Flat;
            NewWorldspaceResult createRes;
            if (!WorldspaceBuilder::createWorldspace(data, createOpts, &createRes))
                return fail(createRes.error);
            local.createdWorldspace = true;
            if (!CollectTes3Cells(data, editorId, targets))
                return fail(QStringLiteral("failed to locate newly created TES3 exterior cells"));
        }

        int minX = std::numeric_limits<int>::max(), minY = std::numeric_limits<int>::max();
        int maxX = std::numeric_limits<int>::min(), maxY = std::numeric_limits<int>::min();
        for (const Tes3Target& t : targets) {
            minX = std::min(minX, t.gridX);
            minY = std::min(minY, t.gridY);
            maxX = std::max(maxX, t.gridX);
            maxY = std::max(maxY, t.gridY);
        }
        const int cols = (maxX - minX + 1) * kTes3Quads + 1;
        const int rows = (maxY - minY + 1) * kTes3Quads + 1;
        const float originX = static_cast<float>(minX * kTes3CellSize);
        const float originY = static_cast<float>(minY * kTes3CellSize);

        const ProceduralHeightfield field = synthesizeHeightfield(cols, rows, originX, originY, options);
        if (field.heights.isEmpty())
            return fail(QStringLiteral("failed to synthesize TES3 procedural heightfield"));

        IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
        IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
        if (!lands || !cells)
            return fail(QStringLiteral("TES3 CELL/LAND collections unavailable"));

        // Capture exact pre-generation state for atomic undo.
        QVector<Tes3Record> beforeLands;
        beforeLands.reserve(targets.size());
        for (const Tes3Target& t : targets)
            beforeLands.append(lands->getRecord(t.landIndex).get());

        // Write synthesized heights, VCLR, and optional biome VTEX into Data.
        const float relief = std::max(1.0f, field.maxHeight - field.minHeight);
        for (int ti = 0; ti < targets.size(); ++ti) {
            const Tes3Target& t = targets[ti];
            QVector<float> localH(kTes3Grid * kTes3Grid, 0.0f);
            QByteArray localVclr(kTes3Grid * kTes3Grid * 3, '\0');
            for (int ly = 0; ly < kTes3Grid; ++ly) {
                for (int lx = 0; lx < kTes3Grid; ++lx) {
                    const int gx = (t.gridX - minX) * kTes3Quads + lx;
                    const int gy = (t.gridY - minY) * kTes3Quads + ly;
                    const int gIdx = gy * cols + gx;
                    localH[ly * kTes3Grid + lx] = field.heights[gIdx];
                    localVclr[(ly * kTes3Grid + lx) * 3 + 0] = static_cast<char>(field.colorsRgb[gIdx * 3 + 0]);
                    localVclr[(ly * kTes3Grid + lx) * 3 + 1] = static_cast<char>(field.colorsRgb[gIdx * 3 + 1]);
                    localVclr[(ly * kTes3Grid + lx) * 3 + 2] = static_cast<char>(field.colorsRgb[gIdx * 3 + 2]);
                }
            }
            QByteArray vtex;
            const bool paintBiomeVtex = (tes3DefaultLtex >= 0 || tes3CliffLtex >= 0 || tes3AccentLtex >= 0);
            if (paintBiomeVtex) {
                vtex.resize(16 * 16 * 2);
                const quint16 baseVal = tes3DefaultLtex >= 0
                    ? static_cast<quint16>(std::min(tes3DefaultLtex + 1, 65535))
                    : 0;
                const quint16 cliffVal = tes3CliffLtex >= 0
                    ? static_cast<quint16>(std::min(tes3CliffLtex + 1, 65535))
                    : baseVal;
                const quint16 accentVal = tes3AccentLtex >= 0
                    ? static_cast<quint16>(std::min(tes3AccentLtex + 1, 65535))
                    : baseVal;
                for (int ty = 0; ty < 16; ++ty) {
                    for (int tx = 0; tx < 16; ++tx) {
                        const int gx = (t.gridX - minX) * kTes3Quads + tx * 4 + 2;
                        const int gy = (t.gridY - minY) * kTes3Quads + ty * 4 + 2;
                        const int gIdx = std::clamp(gy, 0, rows - 1) * cols + std::clamp(gx, 0, cols - 1);
                        const float h = field.heights[gIdx];
                        const float slope = field.slopes[gIdx];
                        const float relH = (h - field.minHeight) / relief;
                        quint16 tile = baseVal;
                        if (tes3CliffLtex >= 0 && slope > 0.55f)
                            tile = cliffVal;
                        else if (tes3AccentLtex >= 0 &&
                                 ((options.biome == ProceduralBiome::AlpinePeaks && relH > 0.62f) ||
                                  (options.biome == ProceduralBiome::CoastalIsland && h < options.waterHeight + 56.0f)))
                            tile = accentVal;
                        PutU16(vtex, (ty * 16 + tx) * 2, tile);
                    }
                }
            }
            Tes3Record updated = beforeLands[ti];
            UpdateTes3LandAll(updated, localH, localVclr, paintBiomeVtex ? &vtex : nullptr);
            lands->getRecord(t.landIndex).setModified(updated);
        }

        // Auto-road connecting POIs using existing paintRoadPath (direct mutate; captured in atomic undo below).
        local.poiLocations = field.poiLocations;
        if (options.generateRoad && field.poiLocations.size() >= 2) {
            local.roadControlPoints = BuildRoadControlPoints(field.poiLocations, options.seed);
            RoadPaintResult roadRes;
            if (paintRoadPath(data, editorId, local.roadControlPoints,
                              options.roadWidth, options.roadFalloff, true,
                              options.roadLtex, nullptr, &roadRes)) {
                local.roadEditedCells = roadRes.editedCellCount;
                local.roadPaintedTiles = roadRes.paintedTileCount;
            }
        }

        // Collect final after-states of LAND records.
        QVector<Tes3Record> afterLands;
        afterLands.reserve(targets.size());
        for (const Tes3Target& t : targets)
            afterLands.append(lands->getRecord(t.landIndex).get());

        // Filtered prop scatter across the worldspace (avoids water, cliffs, road, POI pads).
        QMap<int, QPair<Tes3Record, Tes3Record>> cellEdits;
        if (options.scatterFoliage && !resolvedProps.isEmpty() && options.scatterCount > 0) {
            DeterministicRng rng(options.seed ^ 0x53434154544552ull);
            const float worldW = static_cast<float>(cols - 1) * kVertexStep;
            const float worldH = static_cast<float>(rows - 1) * kVertexStep;
            const float roadKeepout = options.roadWidth + options.roadFalloff * 0.6f;
            const float margin = 256.0f;

            QHash<quint64, const Tes3Target*> targetByGrid;
            for (const Tes3Target& t : targets)
                targetByGrid.insert(WorldTerrainEditor::gridKey(t.gridX, t.gridY), &t);

            QVector<QPointF> placedXY;
            placedXY.reserve(options.scatterCount);
            QHash<int, quint32> nextRefNumByCell;

            const int maxAttempts = options.scatterCount * 120;
            for (int attempt = 0; attempt < maxAttempts && placedXY.size() < options.scatterCount; ++attempt) {
                const float x = originX + margin + rng.range(0.0f, std::max(1.0f, worldW - 2.0f * margin));
                const float y = originY + margin + rng.range(0.0f, std::max(1.0f, worldH - 2.0f * margin));

                const float fx = (x - originX) / kVertexStep;
                const float fy = (y - originY) / kVertexStep;
                const float z = SampleGlobalBilinear(field.heights, cols, rows, fx, fy);
                if (z < options.waterHeight + 24.0f)
                    continue;
                const float slope = SampleGlobalBilinear(field.slopes, cols, rows, fx, fy);
                if (slope > 0.65f)
                    continue;
                if (local.roadControlPoints.size() >= 2 &&
                    DistanceToPolyline2D(local.roadControlPoints, x, y) < roadKeepout)
                    continue;
                bool nearPoi = false;
                for (const QPointF& poi : field.poiLocations) {
                    if (std::hypot(x - static_cast<float>(poi.x()), y - static_cast<float>(poi.y())) < 256.0f) {
                        nearPoi = true;
                        break;
                    }
                }
                if (nearPoi)
                    continue;
                bool tooClose = false;
                const float minSp2 = options.scatterMinSpacing * options.scatterMinSpacing;
                for (const QPointF& p : placedXY) {
                    const float dx = x - static_cast<float>(p.x());
                    const float dy = y - static_cast<float>(p.y());
                    if (dx * dx + dy * dy < minSp2) {
                        tooClose = true;
                        break;
                    }
                }
                if (tooClose)
                    continue;

                const int gx = static_cast<int>(std::floor(x / static_cast<float>(kTes3CellSize)));
                const int gy = static_cast<int>(std::floor(y / static_cast<float>(kTes3CellSize)));
                const Tes3Target* owner = targetByGrid.value(WorldTerrainEditor::gridKey(gx, gy), nullptr);
                if (!owner)
                    continue;

                if (!cellEdits.contains(owner->cellIndex)) {
                    const Tes3Record& orig = cells->getRecord(owner->cellIndex).get();
                    cellEdits.insert(owner->cellIndex, {orig, orig});
                    nextRefNumByCell.insert(owner->cellIndex, NextTes3RefNum(orig));
                }
                const ResolvedBaseProp& prop = resolvedProps[static_cast<int>(rng.next() % static_cast<quint64>(resolvedProps.size()))];
                const float yaw = rng.range(0.0f, 2.0f * kPi);
                const float scale = rng.range(options.scatterMinScale, options.scatterMaxScale);
                AppendTes3Ref(cellEdits[owner->cellIndex].second,
                              nextRefNumByCell[owner->cellIndex]++,
                              prop.editorId, x, y, z, yaw, scale);
                placedXY.append(QPointF(x, y));
            }
            local.scatteredPropCount = placedXY.size();
        }

        // Commit all TES3 LAND + CELL changes through a single atomic MacroCommand.
        auto* macro = new MacroCommand(QStringLiteral("Generate Procedural Landscape"));
        for (int ti = 0; ti < targets.size(); ++ti) {
            if (beforeLands[ti] != afterLands[ti]) {
                macro->addCommand(new EditRecordCommand<Tes3Record>(
                    lands, targets[ti].landIndex, beforeLands[ti], afterLands[ti],
                    QStringLiteral("Generate Procedural Landscape")));
            }
        }
        for (auto it = cellEdits.constBegin(); it != cellEdits.constEnd(); ++it) {
            macro->addCommand(new EditRecordCommand<Tes3Record>(
                cells, it.key(), it.value().first, it.value().second,
                QStringLiteral("Generate Procedural Landscape")));
        }
        if (undoStack) {
            undoStack->push(macro);
        } else {
            macro->execute();
            delete macro;
        }

        if (options.bakeNavMesh)
            bakeWorldNavMesh(field, options.waterHeight, &local.navMeshTriangleCount, &local.navMeshWalkableArea);

        local.worldspaceFormId = 0;
        local.gridSize = maxX - minX + 1;
        local.cellsModified = targets.size();
        local.minHeight = field.minHeight;
        local.maxHeight = field.maxHeight;
        for (const Tes3Target& t : targets) {
            local.cellGrids.append({t.gridX, t.gridY});
            local.cellFormIds.append(t.cellFormId);
        }
        local.ok = true;
        if (result)
            *result = local;
        return true;
    }

    // ─── TES5 / Skyrim SE path ───────────────────────────────────────────
    quint32 worldspaceFormId = 0;
    QVector<Tes5Target> targets;
    if (!CollectTes5Cells(data, editorId, worldspaceFormId, targets)) {
        if (!options.createWorldspaceIfMissing)
            return fail(QStringLiteral("TES5 worldspace '%1' not found").arg(editorId));
        NewWorldspaceOptions createOpts;
        createOpts.editorId = editorId;
        createOpts.displayName = options.displayName.trimmed().isEmpty() ? editorId : options.displayName.trimmed();
        createOpts.format = WorldspaceFormat::Tes5SkyrimSe;
        createOpts.gridSize = options.gridSize;
        createOpts.baseGroundHeight = options.baseGroundHeight;
        createOpts.waterHeight = options.waterHeight;
        createOpts.defaultGroundLtex = options.defaultGroundLtex;
        createOpts.profile = StarterHeightProfile::Flat;
        NewWorldspaceResult createRes;
        if (!WorldspaceBuilder::createWorldspace(data, createOpts, &createRes))
            return fail(createRes.error);
        local.createdWorldspace = true;
        if (!CollectTes5Cells(data, editorId, worldspaceFormId, targets))
            return fail(QStringLiteral("failed to locate newly created TES5 exterior cells"));
    }

    int minX = std::numeric_limits<int>::max(), minY = std::numeric_limits<int>::max();
    int maxX = std::numeric_limits<int>::min(), maxY = std::numeric_limits<int>::min();
    for (const Tes5Target& t : targets) {
        minX = std::min(minX, t.gridX);
        minY = std::min(minY, t.gridY);
        maxX = std::max(maxX, t.gridX);
        maxY = std::max(maxY, t.gridY);
    }
    const int cols = (maxX - minX + 1) * kTes5Quads + 1;
    const int rows = (maxY - minY + 1) * kTes5Quads + 1;
    const float originX = static_cast<float>(minX * kTes5CellSize);
    const float originY = static_cast<float>(minY * kTes5CellSize);

    const ProceduralHeightfield field = synthesizeHeightfield(cols, rows, originX, originY, options);
    if (field.heights.isEmpty())
        return fail(QStringLiteral("failed to synthesize TES5 procedural heightfield"));

    IdCollection<LandRecord>& lands = data.getLandCollection();
    QVector<LandRecord> beforeLands;
    beforeLands.reserve(targets.size());
    for (const Tes5Target& t : targets)
        beforeLands.append(lands.getRecord(t.landIndex).get());

    const float baseH = WorldTerrainEditor::quantizeHeight((field.minHeight + field.maxHeight) * 0.5f);
    const float relief = std::max(1.0f, field.maxHeight - field.minHeight);

    for (int ti = 0; ti < targets.size(); ++ti) {
        const Tes5Target& t = targets[ti];
        LandRecord updated = beforeLands[ti];

        QVector<float> localH(kTes5Grid * kTes5Grid, 0.0f);
        updated.hasColorData = true;
        updated.colorChannels = 3;
        for (int ly = 0; ly < kTes5Grid; ++ly) {
            for (int lx = 0; lx < kTes5Grid; ++lx) {
                const int gx = (t.gridX - minX) * kTes5Quads + lx;
                const int gy = (t.gridY - minY) * kTes5Quads + ly;
                const int gIdx = gy * cols + gx;
                localH[ly * kTes5Grid + lx] = field.heights[gIdx];
                updated.colorData[ly][lx] = LandRecord::Color{
                    field.colorsRgb[gIdx * 3 + 0],
                    field.colorsRgb[gIdx * 3 + 1],
                    field.colorsRgb[gIdx * 3 + 2],
                    0
                };
            }
        }
        WorldTerrainEditor::encodeLandHeights(updated, localH, baseH, true);
        if (!updated.loadOrder.contains(NAME('VCLR')))
            updated.loadOrder.append(NAME('VCLR'));

        // Optional slope cliff & elevation/shore accent ATXT/VTXT alpha layers per quadrant.
        if (tes5CliffLtex != 0 || tes5AccentLtex != 0) {
            for (int quadrant = 0; quadrant < 4; ++quadrant) {
                const int qx = (quadrant & 1) ? 16 : 0;
                const int qy = (quadrant & 2) ? 16 : 0;
                QVector<QPair<quint16, float>> cliffSamples;
                QVector<QPair<quint16, float>> accentSamples;
                for (int ly = 0; ly < 17; ++ly) {
                    for (int lx = 0; lx < 17; ++lx) {
                        const int gx = (t.gridX - minX) * kTes5Quads + qx + lx;
                        const int gy = (t.gridY - minY) * kTes5Quads + qy + ly;
                        const int gIdx = gy * cols + gx;
                        const quint16 pos = static_cast<quint16>(ly * 17 + lx);
                        if (tes5CliffLtex != 0) {
                            const float w = Smoothstep(0.45f, 0.90f, field.slopes[gIdx]);
                            if (w > 0.02f)
                                cliffSamples.append({pos, w});
                        }
                        if (tes5AccentLtex != 0) {
                            float w = 0.0f;
                            const float h = field.heights[gIdx];
                            const float relH = (h - field.minHeight) / relief;
                            if (options.biome == ProceduralBiome::CoastalIsland)
                                w = 1.0f - Smoothstep(0.0f, 72.0f, h - options.waterHeight);
                            else if (options.biome == ProceduralBiome::AlpinePeaks)
                                w = Smoothstep(0.58f, 0.92f, relH);
                            else
                                w = Smoothstep(0.78f, 0.98f, relH);
                            if (w > 0.02f)
                                accentSamples.append({pos, w});
                        }
                    }
                }
                if (!cliffSamples.isEmpty())
                    PaintTes5AlphaLayer(updated, quadrant, tes5CliffLtex, cliffSamples);
                if (!accentSamples.isEmpty())
                    PaintTes5AlphaLayer(updated, quadrant, tes5AccentLtex, accentSamples);
            }
        }
        lands.getRecord(t.landIndex).setModified(updated);
    }

    // Auto-road between POIs (flattened + textured via shared paintRoadPath).
    local.poiLocations = field.poiLocations;
    if (options.generateRoad && field.poiLocations.size() >= 2) {
        local.roadControlPoints = BuildRoadControlPoints(field.poiLocations, options.seed);
        RoadPaintResult roadRes;
        if (paintRoadPath(data, editorId, local.roadControlPoints,
                          options.roadWidth, options.roadFalloff, true,
                          options.roadLtex, nullptr, &roadRes)) {
            local.roadEditedCells = roadRes.editedCellCount;
            local.roadPaintedTiles = roadRes.paintedTileCount;
        }
    }

    // Build exact before->after terrain edits across every cell (includes terrain + VCLR + biome layers + road).
    QVector<TerrainCellEdit> terrainEdits;
    terrainEdits.reserve(targets.size());
    for (int ti = 0; ti < targets.size(); ++ti) {
        const Tes5Target& t = targets[ti];
        const LandRecord& after = lands.getRecord(t.landIndex).get();
        if (beforeLands[ti] != after) {
            TerrainCellEdit edit;
            edit.collectionIndex = t.landIndex;
            edit.gridX = t.gridX;
            edit.gridY = t.gridY;
            edit.before = beforeLands[ti];
            edit.after = after;
            terrainEdits.append(std::move(edit));
        }
    }

    // Re-sample final post-road terrain for accurate scatter height placement.
    QVector<ProceduralScatterEntry> scatterEntries;
    if (options.scatterFoliage && !resolvedProps.isEmpty() && options.scatterCount > 0) {
        DeterministicRng rng(options.seed ^ 0x53434154544552ull);
        const float worldW = static_cast<float>(cols - 1) * kVertexStep;
        const float worldH = static_cast<float>(rows - 1) * kVertexStep;
        const float roadKeepout = options.roadWidth + options.roadFalloff * 0.6f;
        const float margin = 256.0f;

        QHash<quint64, const Tes5Target*> targetByGrid;
        for (const Tes5Target& t : targets)
            targetByGrid.insert(WorldTerrainEditor::gridKey(t.gridX, t.gridY), &t);

        QVector<QPointF> placedXY;
        placedXY.reserve(options.scatterCount);
        const int maxAttempts = options.scatterCount * 120;
        for (int attempt = 0; attempt < maxAttempts && placedXY.size() < options.scatterCount; ++attempt) {
            const float x = originX + margin + rng.range(0.0f, std::max(1.0f, worldW - 2.0f * margin));
            const float y = originY + margin + rng.range(0.0f, std::max(1.0f, worldH - 2.0f * margin));

            const float fx = (x - originX) / kVertexStep;
            const float fy = (y - originY) / kVertexStep;
            const float slope = SampleGlobalBilinear(field.slopes, cols, rows, fx, fy);
            if (slope > 0.65f)
                continue;
            if (local.roadControlPoints.size() >= 2 &&
                DistanceToPolyline2D(local.roadControlPoints, x, y) < roadKeepout)
                continue;
            bool nearPoi = false;
            for (const QPointF& poi : field.poiLocations) {
                if (std::hypot(x - static_cast<float>(poi.x()), y - static_cast<float>(poi.y())) < 256.0f) {
                    nearPoi = true;
                    break;
                }
            }
            if (nearPoi)
                continue;
            bool tooClose = false;
            const float minSp2 = options.scatterMinSpacing * options.scatterMinSpacing;
            for (const QPointF& p : placedXY) {
                const float dx = x - static_cast<float>(p.x());
                const float dy = y - static_cast<float>(p.y());
                if (dx * dx + dy * dy < minSp2) {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose)
                continue;

            const int gx = static_cast<int>(std::floor(x / static_cast<float>(kTes5CellSize)));
            const int gy = static_cast<int>(std::floor(y / static_cast<float>(kTes5CellSize)));
            const Tes5Target* owner = targetByGrid.value(WorldTerrainEditor::gridKey(gx, gy), nullptr);
            if (!owner)
                continue;

            const LandRecord& ownerLand = lands.getRecord(owner->landIndex).get();
            const float relX = (x - static_cast<float>(gx * kTes5CellSize)) / static_cast<float>(kTes5CellSize);
            const float relY = (y - static_cast<float>(gy * kTes5CellSize)) / static_cast<float>(kTes5CellSize);
            const float z = ownerLand.sampleHeight(relX, relY);
            if (z < options.waterHeight + 24.0f)
                continue;

            const ResolvedBaseProp& prop = resolvedProps[static_cast<int>(rng.next() % static_cast<quint64>(resolvedProps.size()))];
            RefrRecord ref;
            ref.blank();
            try {
                ref.formId = data.createNewRecord(CkId::Type_Refr_, QString());
            } catch (const std::exception& e) {
                return fail(QStringLiteral("failed to allocate REFR FormID: %1").arg(QString::fromLatin1(e.what())));
            }
            ref.editorId = QStringLiteral("REFR_%1").arg(ref.formId, 8, 16, QChar('0')).toUpper();
            ref.baseId = prop.formId;
            ref.posX = x;
            ref.posY = y;
            ref.posZ = z;
            ref.rotX = 0.0f;
            ref.rotY = 0.0f;
            ref.rotZ = rng.range(0.0f, 2.0f * kPi);
            ref.scale = rng.range(options.scatterMinScale, options.scatterMaxScale);
            ref.initiallyDisabled = false;

            scatterEntries.append(ProceduralScatterEntry{ref, owner->cellFormId});
            local.scatteredRefFormIds.append(ref.formId);
            placedXY.append(QPointF(x, y));
        }
        local.scatteredPropCount = scatterEntries.size();
    }

    auto* macro = new MacroCommand(QStringLiteral("Generate Procedural Landscape"));
    if (!terrainEdits.isEmpty())
        macro->addCommand(new TerrainStrokeCommand(&data, terrainEdits, QStringLiteral("Generate Procedural Landscape")));
    if (!scatterEntries.isEmpty())
        macro->addCommand(new ProceduralScatterCommand(&data, scatterEntries, QStringLiteral("Generate Procedural Landscape")));

    if (undoStack) {
        undoStack->push(macro);
    } else {
        macro->execute();
        delete macro;
    }

    if (options.bakeNavMesh)
        bakeWorldNavMesh(field, options.waterHeight, &local.navMeshTriangleCount, &local.navMeshWalkableArea);

    local.worldspaceFormId = worldspaceFormId;
    local.gridSize = maxX - minX + 1;
    local.cellsModified = targets.size();
    local.minHeight = field.minHeight;
    local.maxHeight = field.maxHeight;
    for (const Tes5Target& t : targets) {
        local.cellGrids.append({t.gridX, t.gridY});
        local.cellFormIds.append(t.cellFormId);
    }
    local.ok = true;
    if (result)
        *result = local;
    return true;
}
