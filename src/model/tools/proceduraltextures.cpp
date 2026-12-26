#include "proceduraltextures.hpp"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{

constexpr float kTwoPi = 6.28318530717958647692f;

constexpr quint32 kDdsMagic = 0x20534444u; // "DDS "
constexpr quint32 kDdsHeaderSize = 124u;
constexpr quint32 kDdsPixelFormatSize = 32u;

// DDSD_* flags
constexpr quint32 kDdsdCaps = 0x00000001u;
constexpr quint32 kDdsdHeight = 0x00000002u;
constexpr quint32 kDdsdWidth = 0x00000004u;
constexpr quint32 kDdsdPitch = 0x00000008u;
constexpr quint32 kDdsdPixelFormat = 0x00001000u;
constexpr quint32 kDdsdMipMapCount = 0x00020000u;

// DDPF_* flags
constexpr quint32 kDdpfAlphaPixels = 0x00000001u;
constexpr quint32 kDdpfRgb = 0x00000040u;

// DDSCAPS_* flags
constexpr quint32 kDdsCapsComplex = 0x00000008u;
constexpr quint32 kDdsCapsTexture = 0x00001000u;
constexpr quint32 kDdsCapsMipMap = 0x00400000u;

enum MaterialKind
{
    MatGrass = 0,
    MatCobbleRoad = 1,
    MatRockCliff = 2,
    MatSnow = 3,
    MatDesertSand = 4,
    MatDesertRoad = 5,
    MatBasaltCliff = 6,
    MatOchreDune = 7
};

struct MaterialDef
{
    const char* name;
    quint64 seed;
    float normalStrength;
};

constexpr MaterialDef kMaterials[ProceduralTextureGenerator::kStarterMaterialCount] = {
    { "grass",        0x4752415353303031ull, 1.35f },
    { "cobble_road",  0x434F42424C453032ull, 2.20f },
    { "rock_cliff",   0x524F434B434C4633ull, 1.85f },
    { "snow",         0x534E4F5744524634ull, 0.90f },
    { "desert_sand",  0x4453414E44525035ull, 1.15f },
    { "desert_road",  0x44524F4144545236ull, 1.55f },
    { "basalt_cliff", 0x424153414C544337ull, 2.15f },
    { "ochre_dune",   0x4F43485245445538ull, 1.30f },
};

struct Rgb
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

inline float clamp01(float v)
{
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

inline float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

inline Rgb lerpRgb(const Rgb& a, const Rgb& b, float t)
{
    const float k = clamp01(t);
    return { lerpf(a.r, b.r, k), lerpf(a.g, b.g, k), lerpf(a.b, b.b, k) };
}

inline float smoothstep(float edge0, float edge1, float x)
{
    const float denom = edge1 - edge0;
    if (std::fabs(denom) < 1e-6f)
        return x >= edge1 ? 1.0f : 0.0f;
    const float t = clamp01((x - edge0) / denom);
    return t * t * (3.0f - 2.0f * t);
}

inline float quintic(float t)
{
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

inline quint64 mix64(quint64 x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

inline float hash01(int ix, int iy, quint64 seed)
{
    const quint64 h = mix64(seed
        ^ (static_cast<quint64>(static_cast<quint32>(ix)) * 0xD6E8FEB86659FD93ull)
        ^ (static_cast<quint64>(static_cast<quint32>(iy)) * 0xA5A3564E27F8862Dull));
    return static_cast<float>(h & 0x00FFFFFFull) / static_cast<float>(0x01000000ull);
}

inline int wrapInt(int v, int period)
{
    const int m = v % period;
    return m < 0 ? (m + period) : m;
}

inline float wrapFloat01(float v)
{
    const float f = v - std::floor(v);
    return (f >= 1.0f) ? 0.0f : f;
}

// Periodic value noise with exact integer period on [0, 1) x [0, 1).
float periodicValueNoise(float u, float v, int period, quint64 seed)
{
    const int p = (std::max)(period, 1);
    const float fu = wrapFloat01(u) * static_cast<float>(p);
    const float fv = wrapFloat01(v) * static_cast<float>(p);
    const int x0 = wrapInt(static_cast<int>(std::floor(fu)), p);
    const int y0 = wrapInt(static_cast<int>(std::floor(fv)), p);
    const int x1 = (x0 + 1) % p;
    const int y1 = (y0 + 1) % p;
    const float tx = quintic(fu - std::floor(fu));
    const float ty = quintic(fv - std::floor(fv));

    const float v00 = hash01(x0, y0, seed);
    const float v10 = hash01(x1, y0, seed);
    const float v01 = hash01(x0, y1, seed);
    const float v11 = hash01(x1, y1, seed);

    const float top = lerpf(v00, v10, tx);
    const float bot = lerpf(v01, v11, tx);
    return lerpf(top, bot, ty);
}

float periodicFbm(float u, float v, int basePeriod, int octaves, quint64 seed)
{
    float sum = 0.0f;
    float amp = 0.5f;
    float weight = 0.0f;
    int period = (std::max)(basePeriod, 1);
    for (int i = 0; i < octaves; ++i)
    {
        sum += amp * periodicValueNoise(u, v, period, seed + static_cast<quint64>(i) * 0x9E3779B9ull);
        weight += amp;
        amp *= 0.5f;
        period *= 2;
    }
    return weight > 0.0f ? (sum / weight) : 0.0f;
}

float periodicRidgedFbm(float u, float v, int basePeriod, int octaves, quint64 seed)
{
    float sum = 0.0f;
    float amp = 0.5f;
    float weight = 0.0f;
    int period = (std::max)(basePeriod, 1);
    for (int i = 0; i < octaves; ++i)
    {
        const float n = periodicValueNoise(u, v, period, seed + static_cast<quint64>(i) * 0x517CC1B7ull);
        const float ridge = 1.0f - std::fabs(2.0f * n - 1.0f);
        sum += amp * (ridge * ridge);
        weight += amp;
        amp *= 0.5f;
        period *= 2;
    }
    return weight > 0.0f ? (sum / weight) : 0.0f;
}

struct VoronoiSample
{
    float f1 = 1.0f;
    float f2 = 1.0f;
    float edge = 1.0f; // f2 - f1
    float cellId = 0.0f;
};

VoronoiSample periodicVoronoi(float u, float v, int cellsX, int cellsY, float jitter, quint64 seed)
{
    const int px = (std::max)(cellsX, 2);
    const int py = (std::max)(cellsY, 2);
    const float fu = wrapFloat01(u) * static_cast<float>(px);
    const float fv = wrapFloat01(v) * static_cast<float>(py);
    const int ix = static_cast<int>(std::floor(fu));
    const int iy = static_cast<int>(std::floor(fv));
    const float fx = fu - std::floor(fu);
    const float fy = fv - std::floor(fv);

    VoronoiSample out;
    out.f1 = 10.0f;
    out.f2 = 10.0f;
    const float jit = clamp01(jitter);
    const float pad = 0.5f * (1.0f - jit);

    for (int oy = -1; oy <= 1; ++oy)
    {
        for (int ox = -1; ox <= 1; ++ox)
        {
            const int cx = wrapInt(ix + ox, px);
            const int cy = wrapInt(iy + oy, py);
            const float jx = pad + jit * hash01(cx, cy, seed ^ 0x13579BDFull);
            const float jy = pad + jit * hash01(cx, cy, seed ^ 0x2468ACE0ull);
            const float dx = static_cast<float>(ox) + jx - fx;
            const float dy = static_cast<float>(oy) + jy - fy;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist < out.f1)
            {
                out.f2 = out.f1;
                out.f1 = dist;
                out.cellId = hash01(cx, cy, seed ^ 0xDEADBEEFull);
            }
            else if (dist < out.f2)
            {
                out.f2 = dist;
            }
        }
    }
    out.edge = out.f2 - out.f1;
    return out;
}

inline quint32 packRgba(quint8 r, quint8 g, quint8 b, quint8 a)
{
    return static_cast<quint32>(r)
         | (static_cast<quint32>(g) << 8)
         | (static_cast<quint32>(b) << 16)
         | (static_cast<quint32>(a) << 24);
}

inline quint8 toByte(float v01)
{
    const float c = clamp01(v01) * 255.0f;
    return static_cast<quint8>(std::lround(c));
}

inline void writeLe32(char* dst, quint32 value)
{
    dst[0] = static_cast<char>(value & 0xFFu);
    dst[1] = static_cast<char>((value >> 8) & 0xFFu);
    dst[2] = static_cast<char>((value >> 16) & 0xFFu);
    dst[3] = static_cast<char>((value >> 24) & 0xFFu);
}

float evalMaterialHeight(int kind, float u, float v, quint64 seed)
{
    switch (kind)
    {
    case MatGrass:
    {
        const float macro = periodicFbm(u, v, 4, 4, seed);
        const float tufts = periodicFbm(u, v, 16, 3, seed ^ 0x1111ull);
        const float blades = periodicValueNoise(u, v, 64, seed ^ 0x2222ull);
        return clamp01(0.45f * macro + 0.35f * tufts + 0.20f * blades);
    }
    case MatCobbleRoad:
    {
        const float wu = u + 0.018f * (periodicFbm(u, v, 6, 3, seed ^ 0x3333ull) - 0.5f);
        const float wv = v + 0.018f * (periodicFbm(u, v, 6, 3, seed ^ 0x4444ull) - 0.5f);
        const VoronoiSample vor = periodicVoronoi(wu, wv, 6, 6, 0.72f, seed);
        const float crown = smoothstep(0.055f, 0.165f, vor.edge);
        const float dome = 1.0f - smoothstep(0.0f, 0.58f, vor.f1);
        const float wear = periodicFbm(u, v, 16, 3, seed ^ 0x5555ull);
        const float stoneHeight = 0.25f + 0.75f * (0.65f * crown + 0.35f * dome * crown);
        const float stoneBias = 0.88f + 0.22f * vor.cellId;
        return clamp01(stoneHeight * stoneBias * (0.86f + 0.18f * wear));
    }
    case MatRockCliff:
    {
        const float warp = 0.09f * (periodicFbm(u, v, 4, 3, seed ^ 0x6666ull) - 0.5f);
        const float strata = 0.5f + 0.5f * std::sin(kTwoPi * (v * 6.0f + warp * 5.0f));
        const float crags = periodicRidgedFbm(u + warp * 0.5f, v, 6, 4, seed);
        const float grit = periodicFbm(u, v, 24, 2, seed ^ 0x7777ull);
        return clamp01(0.45f * crags + 0.33f * strata + 0.22f * grit);
    }
    case MatSnow:
    {
        const float wu = u + 0.04f * (periodicFbm(u, v, 3, 2, seed ^ 0x8888ull) - 0.5f);
        const float drift = 0.5f + 0.5f * std::sin(kTwoPi * (wu * 2.0f + v * 1.0f));
        const float soft = periodicFbm(u, v, 4, 4, seed);
        const float grain = periodicValueNoise(u, v, 64, seed ^ 0x9999ull);
        return clamp01(0.42f * drift + 0.48f * soft + 0.10f * grain);
    }
    case MatDesertSand:
    {
        const float warp = 0.16f * (periodicFbm(u, v, 4, 3, seed ^ 0xAAAAull) - 0.5f);
        const float ripple = 0.5f + 0.5f * std::sin(kTwoPi * (v * 10.0f + u * 2.0f + warp * 4.0f));
        const float rippleSharp = std::pow(ripple, 0.85f);
        const float dune = periodicFbm(u, v, 3, 3, seed);
        const float grain = periodicValueNoise(u, v, 96, seed ^ 0xBBBBull);
        return clamp01(0.55f * rippleSharp + 0.30f * dune + 0.15f * grain);
    }
    case MatDesertRoad:
    {
        const float packed = periodicFbm(u, v, 6, 4, seed);
        const float rut = 0.5f + 0.5f * std::cos(kTwoPi * u * 2.0f);
        const VoronoiSample pebbles = periodicVoronoi(u, v, 14, 14, 0.85f, seed ^ 0xCCCCull);
        const float pebbleBump = (pebbles.cellId > 0.62f)
            ? (1.0f - smoothstep(0.0f, 0.24f, pebbles.f1))
            : 0.0f;
        const float grit = periodicValueNoise(u, v, 64, seed ^ 0xDDDDull);
        return clamp01(0.48f * packed + 0.14f * rut + 0.26f * pebbleBump + 0.12f * grit);
    }
    case MatBasaltCliff:
    {
        const float wu = u + 0.025f * (periodicFbm(u, v, 4, 2, seed ^ 0xEEEEull) - 0.5f);
        const float wv = v + 0.025f * (periodicFbm(u, v, 4, 2, seed ^ 0xFFFFull) - 0.5f);
        const VoronoiSample cols = periodicVoronoi(wu, wv, 7, 5, 0.62f, seed);
        const float facet = smoothstep(0.04f, 0.13f, cols.edge);
        const float tier = 0.5f + 0.5f * std::sin(kTwoPi * (v * 8.0f + cols.cellId * 3.0f));
        const float rough = periodicRidgedFbm(u, v, 12, 3, seed ^ 0x1234ull);
        return clamp01((0.18f + 0.60f * facet) * (0.78f + 0.28f * cols.cellId) + 0.14f * tier + 0.18f * rough);
    }
    case MatOchreDune:
    default:
    {
        const float warp = 0.18f * (periodicFbm(u, v, 3, 3, seed ^ 0x5678ull) - 0.5f);
        const float phase = wrapFloat01(v * 6.0f + u * 3.0f + warp * 2.5f);
        // Asymmetric windward/leeward dune ridge profile (periodic on [0, 1)).
        const float ridge = (phase < 0.72f)
            ? smoothstep(0.0f, 0.72f, phase)
            : (1.0f - smoothstep(0.72f, 1.0f, phase));
        const float subRipple = 0.5f + 0.5f * std::sin(kTwoPi * (v * 18.0f + u * 4.0f + warp * 6.0f));
        const float grit = periodicValueNoise(u, v, 80, seed ^ 0x9ABCull);
        return clamp01(0.66f * ridge + 0.22f * subRipple + 0.12f * grit);
    }
    }
}

void shadeMaterialPixel(int kind, float u, float v, float h, quint64 seed, Rgb& outRgb, quint8& outSpecMask)
{
    const float var = periodicFbm(u, v, 8, 3, seed ^ 0x42424242ull);
    const float fine = periodicValueNoise(u, v, 48, seed ^ 0x24242424ull);

    switch (kind)
    {
    case MatGrass:
    {
        const Rgb deep{ 0.17f, 0.25f, 0.11f };
        const Rgb mid{ 0.27f, 0.40f, 0.16f };
        const Rgb tip{ 0.39f, 0.52f, 0.21f };
        const Rgb dry{ 0.46f, 0.45f, 0.22f };
        Rgb c = (h < 0.55f) ? lerpRgb(deep, mid, h / 0.55f) : lerpRgb(mid, tip, (h - 0.55f) / 0.45f);
        c = lerpRgb(c, dry, smoothstep(0.68f, 0.96f, var) * 0.35f);
        outRgb = c;
        outSpecMask = toByte(0.16f + 0.15f * h);
        break;
    }
    case MatCobbleRoad:
    {
        const float wu = u + 0.018f * (periodicFbm(u, v, 6, 3, seed ^ 0x3333ull) - 0.5f);
        const float wv = v + 0.018f * (periodicFbm(u, v, 6, 3, seed ^ 0x4444ull) - 0.5f);
        const VoronoiSample vor = periodicVoronoi(wu, wv, 6, 6, 0.72f, seed);
        const float isStone = smoothstep(0.055f, 0.135f, vor.edge);
        const Rgb mortar{ 0.27f, 0.24f, 0.20f };
        const Rgb stoneCool{ 0.45f, 0.44f, 0.41f };
        const Rgb stoneWarm{ 0.58f, 0.53f, 0.45f };
        Rgb stone = lerpRgb(stoneCool, stoneWarm, vor.cellId);
        stone = lerpRgb(stone, Rgb{ 0.66f, 0.63f, 0.58f }, smoothstep(0.55f, 0.95f, h) * 0.35f);
        stone.r *= 0.88f + 0.22f * fine;
        stone.g *= 0.88f + 0.22f * fine;
        stone.b *= 0.88f + 0.22f * fine;
        outRgb = lerpRgb(mortar, stone, isStone);
        outSpecMask = toByte(lerpf(0.14f, 0.56f, isStone * (0.65f + 0.35f * h)));
        break;
    }
    case MatRockCliff:
    {
        const Rgb dark{ 0.25f, 0.26f, 0.28f };
        const Rgb mid{ 0.41f, 0.42f, 0.40f };
        const Rgb crest{ 0.55f, 0.54f, 0.50f };
        const Rgb moss{ 0.33f, 0.38f, 0.24f };
        Rgb c = (h < 0.5f) ? lerpRgb(dark, mid, h * 2.0f) : lerpRgb(mid, crest, (h - 0.5f) * 2.0f);
        c = lerpRgb(c, moss, smoothstep(0.72f, 0.96f, var) * 0.28f);
        outRgb = c;
        outSpecMask = toByte(0.24f + 0.24f * h);
        break;
    }
    case MatSnow:
    {
        const Rgb shadow{ 0.72f, 0.79f, 0.88f };
        const Rgb bright{ 0.93f, 0.96f, 0.99f };
        outRgb = lerpRgb(shadow, bright, smoothstep(0.12f, 0.88f, h));
        const float sparkle = (fine > 0.90f) ? 0.25f : 0.0f;
        outSpecMask = toByte(0.45f + 0.25f * h + sparkle);
        break;
    }
    case MatDesertSand:
    {
        const Rgb trough{ 0.69f, 0.55f, 0.36f };
        const Rgb crest{ 0.87f, 0.74f, 0.52f };
        Rgb c = lerpRgb(trough, crest, h);
        c.r *= 0.94f + 0.12f * fine;
        c.g *= 0.94f + 0.12f * fine;
        c.b *= 0.94f + 0.12f * fine;
        outRgb = c;
        outSpecMask = toByte(0.18f + 0.18f * h + (fine > 0.92f ? 0.12f : 0.0f));
        break;
    }
    case MatDesertRoad:
    {
        const Rgb silt{ 0.52f, 0.41f, 0.29f };
        const Rgb dust{ 0.71f, 0.58f, 0.42f };
        const Rgb stone{ 0.62f, 0.56f, 0.48f };
        Rgb c = lerpRgb(silt, dust, var);
        c = lerpRgb(c, stone, smoothstep(0.68f, 0.96f, h) * 0.55f);
        c.r *= 0.92f + 0.16f * fine;
        c.g *= 0.92f + 0.16f * fine;
        c.b *= 0.92f + 0.16f * fine;
        outRgb = c;
        outSpecMask = toByte(0.24f + 0.26f * h);
        break;
    }
    case MatBasaltCliff:
    {
        const Rgb crack{ 0.12f, 0.13f, 0.15f };
        const Rgb slate{ 0.24f, 0.26f, 0.29f };
        const Rgb rim{ 0.38f, 0.35f, 0.33f };
        const Rgb rust{ 0.44f, 0.27f, 0.19f };
        Rgb c = (h < 0.45f) ? lerpRgb(crack, slate, h / 0.45f) : lerpRgb(slate, rim, (h - 0.45f) / 0.55f);
        c = lerpRgb(c, rust, smoothstep(0.70f, 0.96f, var) * 0.25f);
        outRgb = c;
        outSpecMask = toByte(0.32f + 0.30f * h);
        break;
    }
    case MatOchreDune:
    default:
    {
        const Rgb sienna{ 0.63f, 0.34f, 0.20f };
        const Rgb amber{ 0.85f, 0.55f, 0.33f };
        const Rgb iron{ 0.52f, 0.26f, 0.16f };
        Rgb c = lerpRgb(sienna, amber, h);
        c = lerpRgb(c, iron, smoothstep(0.68f, 0.95f, var) * 0.30f);
        outRgb = c;
        outSpecMask = toByte(0.20f + 0.20f * h);
        break;
    }
    }
}

QVector<quint32> buildNormalPixels(int size,
                                   const QVector<float>& height,
                                   const QVector<quint8>& specMask,
                                   float strength)
{
    QVector<quint32> out(size * size);
    auto hAt = [&](int x, int y) -> float {
        const int wx = wrapInt(x, size);
        const int wy = wrapInt(y, size);
        return height[wy * size + wx];
    };

    for (int y = 0; y < size; ++y)
    {
        for (int x = 0; x < size; ++x)
        {
            const float tl = hAt(x - 1, y - 1);
            const float t  = hAt(x,     y - 1);
            const float tr = hAt(x + 1, y - 1);
            const float l  = hAt(x - 1, y);
            const float r  = hAt(x + 1, y);
            const float bl = hAt(x - 1, y + 1);
            const float b  = hAt(x,     y + 1);
            const float br = hAt(x + 1, y + 1);

            const float dx = (tr + 2.0f * r + br) - (tl + 2.0f * l + bl);
            const float dy = (bl + 2.0f * b + br) - (tl + 2.0f * t + tr);

            float nx = -dx * strength * 0.25f;
            float ny = -dy * strength * 0.25f;
            float nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1e-6f)
            {
                const float inv = 1.0f / len;
                nx *= inv;
                ny *= inv;
                nz *= inv;
            }
            else
            {
                nx = 0.0f;
                ny = 0.0f;
                nz = 1.0f;
            }

            const quint8 brByte = toByte(nx * 0.5f + 0.5f);
            const quint8 bgByte = toByte(ny * 0.5f + 0.5f);
            const quint8 bbByte = toByte(nz * 0.5f + 0.5f);
            out[y * size + x] = packRgba(brByte, bgByte, bbByte, specMask[y * size + x]);
        }
    }
    return out;
}

QVector<quint32> downsampleMip(const QVector<quint32>& src,
                               int srcW,
                               int srcH,
                               int dstW,
                               int dstH,
                               bool isNormalMap)
{
    QVector<quint32> dst(dstW * dstH);
    for (int y = 0; y < dstH; ++y)
    {
        const int sy0 = (std::min)(y * 2, srcH - 1);
        const int sy1 = (std::min)(y * 2 + 1, srcH - 1);
        for (int x = 0; x < dstW; ++x)
        {
            const int sx0 = (std::min)(x * 2, srcW - 1);
            const int sx1 = (std::min)(x * 2 + 1, srcW - 1);

            const quint32 p00 = src[sy0 * srcW + sx0];
            const quint32 p10 = src[sy0 * srcW + sx1];
            const quint32 p01 = src[sy1 * srcW + sx0];
            const quint32 p11 = src[sy1 * srcW + sx1];
            const quint32 samples[4] = { p00, p10, p01, p11 };

            if (isNormalMap)
            {
                float nx = 0.0f, ny = 0.0f, nz = 0.0f;
                quint32 aSum = 0;
                for (quint32 p : samples)
                {
                    nx += (static_cast<float>(p & 0xFFu) / 255.0f) * 2.0f - 1.0f;
                    ny += (static_cast<float>((p >> 8) & 0xFFu) / 255.0f) * 2.0f - 1.0f;
                    nz += (static_cast<float>((p >> 16) & 0xFFu) / 255.0f) * 2.0f - 1.0f;
                    aSum += (p >> 24) & 0xFFu;
                }
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6f)
                {
                    const float inv = 1.0f / len;
                    nx *= inv;
                    ny *= inv;
                    nz *= inv;
                }
                else
                {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = 1.0f;
                }
                const quint8 a = static_cast<quint8>((aSum + 2u) / 4u);
                dst[y * dstW + x] = packRgba(toByte(nx * 0.5f + 0.5f),
                                             toByte(ny * 0.5f + 0.5f),
                                             toByte(nz * 0.5f + 0.5f),
                                             a);
            }
            else
            {
                quint32 rSum = 0, gSum = 0, bSum = 0, aSum = 0;
                for (quint32 p : samples)
                {
                    rSum += p & 0xFFu;
                    gSum += (p >> 8) & 0xFFu;
                    bSum += (p >> 16) & 0xFFu;
                    aSum += (p >> 24) & 0xFFu;
                }
                dst[y * dstW + x] = packRgba(static_cast<quint8>((rSum + 2u) / 4u),
                                             static_cast<quint8>((gSum + 2u) / 4u),
                                             static_cast<quint8>((bSum + 2u) / 4u),
                                             static_cast<quint8>((aSum + 2u) / 4u));
            }
        }
    }
    return dst;
}

bool writeBinaryFile(const QString& absPath, const QByteArray& bytes, QString* errorOut)
{
    QFile file(absPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to open '%1' for writing: %2").arg(absPath, file.errorString());
        return false;
    }
    if (file.write(bytes) != bytes.size() || !file.flush())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to write '%1': %2").arg(absPath, file.errorString());
        return false;
    }
    return true;
}

} // namespace

QString ProceduralTextureGenerator::starterTextureSubdir()
{
    return QStringLiteral("textures/openck_starter");
}

QStringList ProceduralTextureGenerator::starterMaterialNames()
{
    QStringList names;
    names.reserve(kStarterMaterialCount);
    for (const MaterialDef& def : kMaterials)
        names.append(QString::fromLatin1(def.name));
    return names;
}

QVector<float> ProceduralTextureGenerator::synthesizeTileableHeight(int size, int kindIndex, quint64 seed)
{
    if (size <= 0)
        return {};
    const int wrappedKind = wrapInt(kindIndex, kStarterMaterialCount);
    const float invSize = 1.0f / static_cast<float>(size);
    QVector<float> height(size * size);
    for (int y = 0; y < size; ++y)
    {
        const float v = static_cast<float>(y) * invSize;
        for (int x = 0; x < size; ++x)
        {
            const float u = static_cast<float>(x) * invSize;
            height[y * size + x] = evalMaterialHeight(wrappedKind, u, v, seed);
        }
    }
    return height;
}

QByteArray ProceduralTextureGenerator::buildRgbaDds(int size, const QVector<quint32>& rgbaPixels, bool isNormalMap)
{
    if (size <= 0 || rgbaPixels.size() != size * size)
        return {};

    quint32 mipCount = 1u;
    int totalTexels = size * size;
    {
        int w = size;
        int h = size;
        while (w > 1 || h > 1)
        {
            w = (std::max)(1, w / 2);
            h = (std::max)(1, h / 2);
            totalTexels += w * h;
            ++mipCount;
        }
    }

    QByteArray out;
    out.resize(128 + totalTexels * 4);
    out.fill('\0');

    char* hdr = out.data();
    writeLe32(hdr + 0, kDdsMagic);
    writeLe32(hdr + 4, kDdsHeaderSize);

    quint32 flags = kDdsdCaps | kDdsdHeight | kDdsdWidth | kDdsdPitch | kDdsdPixelFormat;
    quint32 caps = kDdsCapsTexture;
    if (mipCount > 1u)
    {
        flags |= kDdsdMipMapCount;
        caps |= kDdsCapsComplex | kDdsCapsMipMap;
    }

    writeLe32(hdr + 8, flags);
    writeLe32(hdr + 12, static_cast<quint32>(size));
    writeLe32(hdr + 16, static_cast<quint32>(size));
    writeLe32(hdr + 20, static_cast<quint32>(size * 4)); // pitch in bytes
    writeLe32(hdr + 24, 0u);                            // depth
    writeLe32(hdr + 28, mipCount);

    // DDS_PIXELFORMAT at offset 76 (RGBA8 little-endian byte order: R, G, B, A).
    writeLe32(hdr + 76, kDdsPixelFormatSize);
    writeLe32(hdr + 80, kDdpfAlphaPixels | kDdpfRgb);
    writeLe32(hdr + 84, 0u);          // fourCC (uncompressed)
    writeLe32(hdr + 88, 32u);         // bitCount
    writeLe32(hdr + 92, 0x000000FFu); // R mask
    writeLe32(hdr + 96, 0x0000FF00u); // G mask
    writeLe32(hdr + 100, 0x00FF0000u);// B mask
    writeLe32(hdr + 104, 0xFF000000u);// A mask
    writeLe32(hdr + 108, caps);

    char* dst = out.data() + 128;
    int curW = size;
    int curH = size;
    QVector<quint32> current = rgbaPixels;

    for (quint32 level = 0; level < mipCount; ++level)
    {
        const int count = curW * curH;
        for (int i = 0; i < count; ++i)
        {
            writeLe32(dst, current[i]);
            dst += 4;
        }
        if (level + 1u < mipCount)
        {
            const int nextW = (std::max)(1, curW / 2);
            const int nextH = (std::max)(1, curH / 2);
            current = downsampleMip(current, curW, curH, nextW, nextH, isNormalMap);
            curW = nextW;
            curH = nextH;
        }
    }

    return out;
}

bool ProceduralTextureGenerator::generateStarterTerrainTextures(const QString& dataDir,
                                                                QStringList* writtenRelPaths,
                                                                QString* errorOut)
{
    if (writtenRelPaths)
        writtenRelPaths->clear();
    if (dataDir.trimmed().isEmpty())
    {
        if (errorOut)
            *errorOut = QStringLiteral("Target Data directory is empty.");
        return false;
    }

    const QString relDir = starterTextureSubdir();
    const QString absDir = QDir(dataDir).filePath(relDir);
    if (!QDir().mkpath(absDir))
    {
        if (errorOut)
            *errorOut = QStringLiteral("Unable to create texture directory '%1'.").arg(absDir);
        return false;
    }

    constexpr int size = kDefaultSize;
    const float invSize = 1.0f / static_cast<float>(size);

    for (int kind = 0; kind < kStarterMaterialCount; ++kind)
    {
        const MaterialDef& def = kMaterials[kind];
        const QString baseName = QString::fromLatin1(def.name);
        const QVector<float> height = synthesizeTileableHeight(size, kind, def.seed);
        if (height.size() != size * size)
        {
            if (errorOut)
                *errorOut = QStringLiteral("Failed to synthesize height field for '%1'.").arg(baseName);
            return false;
        }

        QVector<quint32> diffusePixels(size * size);
        QVector<quint8> specMask(size * size);
        for (int y = 0; y < size; ++y)
        {
            const float v = static_cast<float>(y) * invSize;
            for (int x = 0; x < size; ++x)
            {
                const float u = static_cast<float>(x) * invSize;
                const int idx = y * size + x;
                Rgb rgb;
                quint8 spec = 64u;
                shadeMaterialPixel(kind, u, v, height[idx], def.seed, rgb, spec);
                diffusePixels[idx] = packRgba(toByte(rgb.r), toByte(rgb.g), toByte(rgb.b), 255u);
                specMask[idx] = spec;
            }
        }

        const QVector<quint32> normalPixels = buildNormalPixels(size, height, specMask, def.normalStrength);
        const QByteArray diffuseDds = buildRgbaDds(size, diffusePixels, false);
        const QByteArray normalDds = buildRgbaDds(size, normalPixels, true);
        if (diffuseDds.isEmpty() || normalDds.isEmpty())
        {
            if (errorOut)
                *errorOut = QStringLiteral("Failed to encode DDS output for '%1'.").arg(baseName);
            return false;
        }

        const QString diffRel = relDir + QLatin1Char('/') + baseName + QStringLiteral(".dds");
        const QString normRel = relDir + QLatin1Char('/') + baseName + QStringLiteral("_n.dds");
        if (!writeBinaryFile(QDir(dataDir).filePath(diffRel), diffuseDds, errorOut))
            return false;
        if (!writeBinaryFile(QDir(dataDir).filePath(normRel), normalDds, errorOut))
            return false;

        if (writtenRelPaths)
        {
            writtenRelPaths->append(diffRel);
            writtenRelPaths->append(normRel);
        }
    }

    return true;
}
