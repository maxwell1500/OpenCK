// OpenCK v4.0 M45 tests (Track A): ACES filmic tone mapping, 2-cascade CSM splits,
// synthetic golden-frame GL 3.3 render verification (sky dome, animated water, shadows,
// tone mapping), and conditional live Riverwood screenshot/FPS/magenta audit.
#include "game/GameSession.hpp"
#include "physics/PhysicsWorld.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
    ++gChecks;
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

struct HiddenGlContext {
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    bool sdlInitialized = false;

    bool Create(int width, int height, std::string &skipReason)
    {
        skipReason.clear();
        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            skipReason = std::string("SDL_Init(VIDEO) unavailable: ") + SDL_GetError();
            return false;
        }
        sdlInitialized = true;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        window = SDL_CreateWindow("openck_m45_render_test", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                  width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (window == nullptr) {
            skipReason = std::string("SDL_CreateWindow unavailable: ") + SDL_GetError();
            return false;
        }
        context = SDL_GL_CreateContext(window);
        if (context == nullptr) {
            skipReason = std::string("SDL_GL_CreateContext (3.3 core) unavailable: ") + SDL_GetError();
            return false;
        }
        SDL_GL_MakeCurrent(window, context);
        SDL_GL_SetSwapInterval(0);
        return true;
    }

    ~HiddenGlContext()
    {
        if (context != nullptr) {
            SDL_GL_DeleteContext(context);
            context = nullptr;
        }
        if (window != nullptr) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        if (sdlInitialized) {
            SDL_Quit();
            sdlInitialized = false;
        }
    }
};

struct FrameStats {
    size_t totalPixels = 0;
    size_t magentaPixels = 0;
    size_t litPixels = 0;
    double meanLuma = 0.0; // normalized [0, 1]
};

FrameStats AnalyzeRgba(const std::vector<uint8_t> &rgba, int width, int height)
{
    FrameStats stats;
    stats.totalPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (stats.totalPixels == 0 || rgba.size() < stats.totalPixels * 4u)
        return stats;
    double lumaSum = 0.0;
    for (size_t i = 0; i < stats.totalPixels; ++i) {
        const uint8_t r = rgba[i * 4u + 0u];
        const uint8_t g = rgba[i * 4u + 1u];
        const uint8_t b = rgba[i * 4u + 2u];
        if (r > 220u && g < 40u && b > 220u)
            ++stats.magentaPixels;
        const double luma = 0.2126 * double(r) + 0.7152 * double(g) + 0.0722 * double(b);
        if (luma > 25.0)
            ++stats.litPixels;
        lumaSum += luma / 255.0;
    }
    stats.meanLuma = lumaSum / double(stats.totalPixels);
    return stats;
}

openck::NifModel BuildQuadModel(float halfSize, float y, float r, float g, float b)
{
    openck::NifModel model;
    auto pushVert = [&](float px, float py, float pz) {
        openck::NifVertex v;
        v.px = px;
        v.py = py;
        v.pz = pz;
        v.nx = 0.0f;
        v.ny = 1.0f;
        v.nz = 0.0f;
        v.r = r;
        v.g = g;
        v.b = b;
        v.a = 1.0f;
        model.vertices.push_back(v);
    };
    pushVert(-halfSize, y, -halfSize);
    pushVert(halfSize, y, -halfSize);
    pushVert(halfSize, y, halfSize);
    pushVert(-halfSize, y, halfSize);
    model.indices = {0, 2, 1, 0, 3, 2};
    openck::NifShape shape;
    shape.name = "terrain_synth";
    shape.firstIndex = 0;
    shape.indexCount = 6;
    shape.firstVertex = 0;
    shape.vertexCount = 4;
    shape.alphaTest = false;
    model.shapes.push_back(shape);
    return model;
}

openck::NifModel BuildPillarModel(float halfW, float height, float r, float g, float b)
{
    openck::NifModel model;
    const float corners[8][3] = {
        {-halfW, 0.0f, -halfW}, {halfW, 0.0f, -halfW}, {halfW, height, -halfW}, {-halfW, height, -halfW},
        {-halfW, 0.0f, halfW},  {halfW, 0.0f, halfW},  {halfW, height, halfW},  {-halfW, height, halfW},
    };
    const int faces[6][4] = {
        {0, 1, 2, 3}, {5, 4, 7, 6}, {4, 0, 3, 7}, {1, 5, 6, 2}, {3, 2, 6, 7}, {4, 5, 1, 0},
    };
    const float normals[6][3] = {
        {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, -1, 0},
    };
    for (int f = 0; f < 6; ++f) {
        const uint32_t base = static_cast<uint32_t>(model.vertices.size());
        for (int k = 0; k < 4; ++k) {
            const int ci = faces[f][k];
            openck::NifVertex v;
            v.px = corners[ci][0];
            v.py = corners[ci][1];
            v.pz = corners[ci][2];
            v.nx = normals[f][0];
            v.ny = normals[f][1];
            v.nz = normals[f][2];
            v.r = r;
            v.g = g;
            v.b = b;
            v.a = 1.0f;
            model.vertices.push_back(v);
        }
        model.indices.push_back(base + 0u);
        model.indices.push_back(base + 1u);
        model.indices.push_back(base + 2u);
        model.indices.push_back(base + 0u);
        model.indices.push_back(base + 2u);
        model.indices.push_back(base + 3u);
    }
    openck::NifShape shape;
    shape.name = "pillar_synth";
    shape.firstIndex = 0;
    shape.indexCount = static_cast<uint32_t>(model.indices.size());
    shape.firstVertex = 0;
    shape.vertexCount = static_cast<uint32_t>(model.vertices.size());
    shape.alphaTest = false;
    model.shapes.push_back(shape);
    return model;
}

void TestAcesToneMap()
{
    CHECK(openck::AcesToneMap(0.0f) == 0.0f);
    CHECK(openck::AcesToneMap(-1.0f) == 0.0f);
    CHECK(openck::AcesToneMap(-100.0f) == 0.0f);
    CHECK(openck::AcesToneMap(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
    const float posInf = openck::AcesToneMap(std::numeric_limits<float>::infinity());
    CHECK(std::isfinite(posInf) && posInf >= 0.0f && posInf <= 1.0f);

    const float samples[] = {0.0f, 0.02f, 0.05f, 0.1f, 0.18f, 0.5f, 1.0f, 2.0f, 4.0f, 5.0f, 8.0f, 16.0f, 100.0f};
    float prev = -1.0f;
    for (float s : samples) {
        const float v = openck::AcesToneMap(s);
        CHECK(std::isfinite(v));
        CHECK(v >= 0.0f && v <= 1.0f);
        CHECK(v >= prev);
        prev = v;
    }
    // Strictly increasing through the mid/high range and smooth roll-off < 1.0 before saturation.
    CHECK(openck::AcesToneMap(0.5f) > openck::AcesToneMap(0.18f));
    CHECK(openck::AcesToneMap(1.0f) > openck::AcesToneMap(0.5f));
    CHECK(openck::AcesToneMap(2.0f) > openck::AcesToneMap(1.0f));
    CHECK(openck::AcesToneMap(5.0f) > openck::AcesToneMap(2.0f));
    CHECK(openck::AcesToneMap(5.0f) < 1.0f);
    // Film shoulder compression: gain from [1, 2] is smaller than gain from [0, 1].
    const float lowSlope = openck::AcesToneMap(1.0f) - openck::AcesToneMap(0.0f);
    const float highSlope = openck::AcesToneMap(2.0f) - openck::AcesToneMap(1.0f);
    CHECK(highSlope < lowSlope);

    const openck::Vec3 mapped = openck::AcesToneMapRgb({0.0f, 0.5f, 4.0f});
    CHECK(mapped.x == 0.0f && mapped.y > mapped.x && mapped.z > mapped.y && mapped.z < 1.0f);
    std::printf("M45 AcesToneMap: 0->%.3f 0.18->%.3f 1.0->%.3f 5.0->%.3f ok\n",
                openck::AcesToneMap(0.0f), openck::AcesToneMap(0.18f),
                openck::AcesToneMap(1.0f), openck::AcesToneMap(5.0f));
}

void TestComputeCascadeSplits()
{
    float s[3] = {};
    // Typical exterior range.
    openck::ComputeCascadeSplits(0.05f, 200.0f, s);
    CHECK(std::fabs(s[0] - 0.05f) < 1e-5f);
    CHECK(std::fabs(s[1] - 20.0f) < 1e-4f);
    CHECK(std::fabs(s[2] - 120.0f) < 1e-4f);

    // Long view distance clamps far cascade to ~120m.
    openck::ComputeCascadeSplits(0.1f, 600.0f, s);
    CHECK(std::fabs(s[0] - 0.1f) < 1e-5f);
    CHECK(std::fabs(s[1] - 20.0f) < 1e-4f);
    CHECK(std::fabs(s[2] - 120.0f) < 1e-4f);

    // Medium view distance clamps far cascade to farPlane.
    openck::ComputeCascadeSplits(0.1f, 80.0f, s);
    CHECK(std::fabs(s[0] - 0.1f) < 1e-5f);
    CHECK(std::fabs(s[1] - 20.0f) < 1e-4f);
    CHECK(std::fabs(s[2] - 80.0f) < 1e-4f);

    // Compact far planes remain strictly increasing with near cascade inside (near, far).
    const std::pair<float, float> edgeCases[] = {
        {0.1f, 20.0f},
        {0.1f, 10.0f},
        {0.5f, 1.0f},
        {30.0f, 200.0f},
        {150.0f, 300.0f},
        {10.0f, 5.0f},
        {-2.0f, 100.0f},
        {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()},
    };
    for (const auto &ec : edgeCases) {
        openck::ComputeCascadeSplits(ec.first, ec.second, s);
        CHECK(std::isfinite(s[0]) && std::isfinite(s[1]) && std::isfinite(s[2]));
        CHECK(s[0] > 0.0f);
        CHECK(s[0] < s[1] && s[1] < s[2]);
    }
    std::printf("M45 ComputeCascadeSplits: 2-cascade bounds & edge cases ok\n");
}

void TestShadowCascadeSnap()
{
    const openck::Vec3 f{-0.35f, -0.80f, 0.48f};
    const float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    const openck::Vec3 lf{f.x / fl, f.y / fl, f.z / fl};
    openck::Vec3 right{lf.y * 0.0f - lf.z * 1.0f, lf.z * 0.0f - lf.x * 0.0f, lf.x * 1.0f - lf.y * 0.0f};
    const float rl = std::sqrt(right.x * right.x + right.y * right.y + right.z * right.z);
    right = {right.x / rl, right.y / rl, right.z / rl};
    const openck::Vec3 up{right.y * lf.z - right.z * lf.y, right.z * lf.x - right.x * lf.z,
                          right.x * lf.y - right.y * lf.x};
    const float halfExtent = 20.0f;
    const int res = 4096;
    const float texel = 2.0f * halfExtent / float(res);
    const openck::Vec3 raw{12.34f, 5.67f, -8.90f};
    const openck::Vec3 snapped =
        openck::SnapShadowCascadeCenter(raw, right, up, lf, halfExtent, res);
    auto dot = [](const openck::Vec3 &a, const openck::Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const float lx = dot(snapped, right) / texel;
    const float ly = dot(snapped, up) / texel;
    CHECK(std::fabs(lx - std::round(lx)) < 1e-3f);
    CHECK(std::fabs(ly - std::round(ly)) < 1e-3f);
    // Sub-texel camera motion keeps the snapped texel center stable (no shimmer).
    const openck::Vec3 sub{raw.x + right.x * texel * 0.1f, raw.y + right.y * texel * 0.1f,
                           raw.z + right.z * texel * 0.1f};
    const openck::Vec3 snappedSub =
        openck::SnapShadowCascadeCenter(sub, right, up, lf, halfExtent, res);
    CHECK(std::fabs(snappedSub.x - snapped.x) < 1e-4f);
    CHECK(std::fabs(snappedSub.y - snapped.y) < 1e-4f);
    CHECK(std::fabs(snappedSub.z - snapped.z) < 1e-4f);
    // Depth-axis movement only shifts depth, never the snapped XY grid coordinates.
    const openck::Vec3 along{raw.x + lf.x * 5.0f, raw.y + lf.y * 5.0f, raw.z + lf.z * 5.0f};
    const openck::Vec3 snappedAlong =
        openck::SnapShadowCascadeCenter(along, right, up, lf, halfExtent, res);
    CHECK(std::fabs(dot(snappedAlong, right) - dot(snapped, right)) < 1e-4f);
    CHECK(std::fabs(dot(snappedAlong, up) - dot(snapped, up)) < 1e-4f);
    CHECK(std::fabs(dot(snappedAlong, lf) - (dot(snapped, lf) + 5.0f)) < 1e-4f);
    // Invalid inputs pass through unchanged.
    const openck::Vec3 passthrough =
        openck::SnapShadowCascadeCenter(raw, right, up, lf, 0.0f, 0);
    CHECK(std::fabs(passthrough.x - raw.x) < 1e-6f);

    // Shadow resolution clamping: power-of-two values inside [1024, 4096].
    CHECK(openck::ClampShadowResolution(0) == 2048);
    CHECK(openck::ClampShadowResolution(-7) == 2048);
    CHECK(openck::ClampShadowResolution(512) == 1024);
    CHECK(openck::ClampShadowResolution(1500) == 1024);
    CHECK(openck::ClampShadowResolution(2048) == 2048);
    CHECK(openck::ClampShadowResolution(4096) == 4096);
    CHECK(openck::ClampShadowResolution(8192) == 4096);
    // Texel-snap step scales inversely with resolution (4096 is 4x finer than 1024).
    const float texel1024 = 2.0f * halfExtent / 1024.0f;
    const openck::Vec3 snapped1024 =
        openck::SnapShadowCascadeCenter(raw, right, up, lf, halfExtent, 1024);
    CHECK(std::fabs(dot(snapped1024, right) / texel1024 - std::round(dot(snapped1024, right) / texel1024)) < 1e-3f);
    CHECK(std::fabs(dot(snapped1024, up) / texel1024 - std::round(dot(snapped1024, up) / texel1024)) < 1e-3f);
    CHECK(std::fabs(texel - texel1024 * 0.25f) < 1e-6f);
    const float residual1024 = std::fabs(dot(raw, right) - dot(snapped1024, right));
    const float residual4096 = std::fabs(dot(raw, right) - dot(snapped, right));
    CHECK(residual1024 <= texel1024 * 0.5f + 1e-4f);
    CHECK(residual4096 <= texel * 0.5f + 1e-4f);
    CHECK(residual1024 >= residual4096 - 1e-4f);
    std::printf("M45 shadow cascade snap: texel alignment + sub-texel stability + res clamp ok (texel=%.5f m, 1024=%.5f m)\n",
                texel, texel1024);
}

void TestSyntheticGoldenFrame()
{
    constexpr int kW = 320;
    constexpr int kH = 180;
    HiddenGlContext glCtx;
    std::string skipReason;
    if (!glCtx.Create(kW, kH, skipReason)) {
        std::printf("M45 synthetic golden-frame: skipped (%s)\n", skipReason.c_str());
        return;
    }

    openck::GlRenderer renderer;
    std::string error;
    if (!renderer.Initialize(error)) {
        std::printf("M45 synthetic golden-frame: skipped (renderer init failed: %s)\n", error.c_str());
        return;
    }
    CHECK(renderer.ShadowResolution() == openck::kDefaultShadowResolution);
    CHECK(renderer.SetShadowResolution(4096));
    CHECK(renderer.ShadowResolution() == 4096);
    CHECK(renderer.SetShadowResolution(3000));
    CHECK(renderer.ShadowResolution() == 2048);
    CHECK(renderer.SetShadowResolution(1024));
    CHECK(renderer.ShadowResolution() == 1024);
    CHECK(renderer.SetShadowResolution(openck::kDefaultShadowResolution));
    CHECK(renderer.ShadowResolution() == openck::kDefaultShadowResolution);

    openck::PhysicsWorld::InitializeJolt();
    {
    openck::GameWorld world;
    world.cell.exterior = true;
    world.hasWater = true;
    world.waterLevel = 0.0f;

    openck::RenderMesh groundMesh;
    openck::RenderMesh pillarMesh;
    CHECK(renderer.CreateModelMesh(BuildQuadModel(10.0f, 0.25f, 0.36f, 0.44f, 0.28f), "", groundMesh, error));
    CHECK(renderer.CreateModelMesh(BuildPillarModel(0.8f, 5.0f, 0.72f, 0.68f, 0.60f), "", pillarMesh, error));
    std::vector<openck::RenderMesh> meshes;
    meshes.push_back(groundMesh);
    meshes.push_back(pillarMesh);

    openck::GameInstance ground;
    ground.modelIndex = 0;
    ground.position = {4.0f, 0.0f, -16.0f};
    ground.scale = 1.0f;
    world.cell.instances.push_back(ground);

    openck::GameInstance pillar;
    pillar.modelIndex = 1;
    pillar.position = {4.0f, 0.25f, -12.0f};
    pillar.scale = 1.0f;
    world.cell.instances.push_back(pillar);

    openck::RenderEnvironment env;
    env.sunDirection = {0.42f, 0.52f, -0.74f};
    env.sunColor = {1.15f, 1.05f, 0.88f};
    env.ambient = {0.28f, 0.32f, 0.42f};
    env.skyZenith = {0.14f, 0.28f, 0.58f};
    env.skyHorizon = {0.72f, 0.78f, 0.86f};
    env.fogColor = {0.68f, 0.74f, 0.82f};
    env.fogStart = 18.0f;
    env.fogEnd = 120.0f;
    env.cloudCover = 0.35f;

    openck::RenderCamera cam;
    cam.eye = {0.0f, 3.0f, 6.0f};
    cam.yaw = 0.0f;
    cam.pitch = 0.14f; // show both procedural sky dome and lit/water scene
    cam.fovY = 1.05f;
    cam.aspect = float(kW) / float(kH);

    std::vector<uint8_t> frame0(size_t(kW) * size_t(kH) * 4u, 0);
    std::vector<uint8_t> frame1(size_t(kW) * size_t(kH) * 4u, 0);
    renderer.RenderFrame(world, meshes, cam, kW, kH, {}, &env, 0.0f);
    glFinish();
    glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, frame0.data());

    // Render animated second frame (clouds & water ripples advance).
    renderer.RenderFrame(world, meshes, cam, kW, kH, {}, &env, 4.0f);
    glFinish();
    glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, frame1.data());

    const FrameStats stats = AnalyzeRgba(frame0, kW, kH);
    const FrameStats stats1 = AnalyzeRgba(frame1, kW, kH);
    CHECK(stats.magentaPixels == 0u);
    CHECK(stats1.magentaPixels == 0u);
    CHECK(stats.litPixels > stats.totalPixels / 5u);
    CHECK(stats.meanLuma >= 0.10 && stats.meanLuma <= 0.90);

    // Sky gradient check: GL readback row (kH - 1) is top of screen (zenith), mid-upper row is closer to horizon.
    auto rowMeanRgb = [&](const std::vector<uint8_t> &px, int y, double &r, double &g, double &b) {
        r = g = b = 0.0;
        for (int x = 0; x < kW; ++x) {
            const size_t idx = (size_t(y) * size_t(kW) + size_t(x)) * 4u;
            r += double(px[idx + 0u]);
            g += double(px[idx + 1u]);
            b += double(px[idx + 2u]);
        }
        r /= double(kW);
        g /= double(kW);
        b /= double(kW);
    };
    double topR = 0, topG = 0, topB = 0;
    double midR = 0, midG = 0, midB = 0;
    rowMeanRgb(frame0, kH - 6, topR, topG, topB);
    rowMeanRgb(frame0, (kH * 6) / 10, midR, midG, midB);
    const double skyDiff = std::fabs(topR - midR) + std::fabs(topG - midG) + std::fabs(topB - midB);
    CHECK(skyDiff > 8.0);
    CHECK(topB + 10.0 >= topR); // blue-dominant sky zenith (allowing subtle warm cloud tint)

    // Verify animated sky/water actually changed between t=0s and t=4s.
    size_t diffPixels = 0;
    for (size_t i = 0; i < stats.totalPixels; ++i) {
        const int dr = std::abs(int(frame0[i * 4u + 0u]) - int(frame1[i * 4u + 0u]));
        const int dg = std::abs(int(frame0[i * 4u + 1u]) - int(frame1[i * 4u + 1u]));
        const int db = std::abs(int(frame0[i * 4u + 2u]) - int(frame1[i * 4u + 2u]));
        if (dr + dg + db > 2)
            ++diffPixels;
    }
    CHECK(diffPixels > 0u);

    std::printf("M45 golden-frame: gl='%s' magenta=%zu lit=%.1f%% meanLuma=%.3f topRGB=(%.0f,%.0f,%.0f) "
                "midRGB=(%.0f,%.0f,%.0f) animDiff=%zu\n",
                renderer.GlRendererName().c_str(), stats.magentaPixels,
                100.0 * double(stats.litPixels) / double((std::max<size_t>)(1u, stats.totalPixels)),
                stats.meanLuma, topR, topG, topB, midR, midG, midB, diffPixels);

    for (openck::RenderMesh &mesh : meshes)
        renderer.DestroyMesh(mesh);
    }
    renderer.Shutdown();
    openck::PhysicsWorld::ShutdownJolt();
}

void TestLiveRiverwoodRender()
{
    const std::filesystem::path skyrimEsm =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim.esm";
    if (!std::filesystem::is_regular_file(skyrimEsm)) {
        std::printf("M45 live Riverwood render: skipped (Skyrim.esm not installed)\n");
        return;
    }

    constexpr int kW = 640;
    constexpr int kH = 360;
    HiddenGlContext glCtx;
    std::string skipReason;
    if (!glCtx.Create(kW, kH, skipReason)) {
        std::printf("M45 live Riverwood render: skipped (%s)\n", skipReason.c_str());
        return;
    }

    openck::GlRenderer renderer;
    std::string error;
    if (!renderer.Initialize(error)) {
        std::printf("M45 live Riverwood render: skipped (renderer init failed: %s)\n", error.c_str());
        return;
    }

    openck::PhysicsWorld::InitializeJolt();
    {
        openck::GameSession session;
        if (!session.Initialize(skyrimEsm.u8string(), &error, "Riverwood")) {
            std::printf("M45 live Riverwood render: skipped (session init failed: %s)\n", error.c_str());
            renderer.Shutdown();
            openck::PhysicsWorld::ShutdownJolt();
            return;
        }
        const openck::GameWorld &world = session.World();
        std::vector<openck::RenderMesh> meshes(world.models.size());
        for (size_t i = 0; i < world.models.size(); ++i) {
            std::string meshErr;
            openck::RenderMesh mesh;
            if (renderer.CreateModelMesh(world.models[i].nif, world.manifest.dataDirPath, mesh, meshErr,
                                         &world.bsaArchives)) {
                meshes[i] = mesh;
            }
        }
        openck::RenderCamera cam;
        cam.eye = session.PlayerPosition();
        cam.eye.y += 1.65f;
        cam.yaw = session.PlayerYaw();
        cam.pitch = (std::max)(-0.2f, session.PlayerPitch());
        cam.fovY = 1.15f;
        cam.aspect = float(kW) / float(kH);

        openck::RenderEnvironment env = session.CurrentEnvironment();
        openck::ApplyViewDistanceFog(env.fogStart, env.fogEnd, 1.0f, renderer.ViewDistanceMeters(),
                                     env.fogStart, env.fogEnd);

        // Warmup frame + 5 timed frames.
        renderer.RenderFrame(world, meshes, cam, kW, kH, {}, &env, 0.0f);
        glFinish();

        const auto t0 = std::chrono::steady_clock::now();
        constexpr int kTimedFrames = 5;
        for (int f = 0; f < kTimedFrames; ++f) {
            renderer.RenderFrame(world, meshes, cam, kW, kH, {}, &env, float(f) * 0.25f);
            glFinish();
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(t1 - t0).count();
        const double fps = seconds > 1e-6 ? double(kTimedFrames) / seconds : 0.0;

        std::vector<uint8_t> pixels(size_t(kW) * size_t(kH) * 4u, 0);
        glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        const FrameStats stats = AnalyzeRgba(pixels, kW, kH);
        CHECK(stats.magentaPixels == 0u);
        CHECK(stats.litPixels > stats.totalPixels / 10u);
        CHECK(stats.meanLuma >= 0.03 && stats.meanLuma <= 0.95);
        std::printf("M45 live Riverwood: %dx%d fps=%.1f magenta=%zu lit=%.1f%% meanLuma=%.3f\n",
                    kW, kH, fps, stats.magentaPixels,
                    100.0 * double(stats.litPixels) / double((std::max<size_t>)(1u, stats.totalPixels)),
                    stats.meanLuma);

        for (openck::RenderMesh &mesh : meshes)
            renderer.DestroyMesh(mesh);
    }
    renderer.Shutdown();
    openck::PhysicsWorld::ShutdownJolt();
}

void TestLightPolicy()
{
    using namespace openck;
    // Spotlights are LIGH records with 0 < fov < 179.9; those are excluded from the point loop.
    CHECK(!IsSpotLightFovDeg(0.0f));
    CHECK(!IsSpotLightFovDeg(179.9f));
    CHECK(!IsSpotLightFovDeg(180.0f));
    CHECK(!IsSpotLightFovDeg(-10.0f));
    CHECK(IsSpotLightFovDeg(0.1f) && IsSpotLightFovDeg(90.0f) && IsSpotLightFovDeg(179.8f));

    // DAT2 shared resolver: 10000 lm white == 1.0 linear; fade is not double-multiplied.
    const ResolvedLightEmission a = ResolveLightEmission(true, 0x00FFFFFFu, 5.0f, 10000.0f, 4.0f, 0.01f);
    CHECK(std::fabs(a.radius - 5.0f) < 1e-4f);
    CHECK(std::fabs(a.color.x - 1.0f) < 1e-3f && std::fabs(a.color.y - 1.0f) < 1e-3f &&
          std::fabs(a.color.z - 1.0f) < 1e-3f);
    const ResolvedLightEmission b = ResolveLightEmission(true, 0x00FFFFFFu, 5.0f, 20000.0f, 0.25f, 0.01f);
    CHECK(std::fabs(b.color.x - 2.0f) < 1e-3f); // old spot path /1000 gave 4+ clamp; now shared 10000 lm scale
    const ResolvedLightEmission c = ResolveLightEmission(true, 0x00FFFFFFu, 5.0f, 0.0f, 4.0f, 0.01f);
    CHECK(std::fabs(c.color.x - 2.0f) < 1e-3f); // fade fallback clamped 0.1..2.0, once
    const ResolvedLightEmission lo = ResolveLightEmission(true, 0x00FFFFFFu, 0.1f, 10000.0f, 1.0f, 0.01f);
    const ResolvedLightEmission hi = ResolveLightEmission(true, 0x00FFFFFFu, 99.0f, 10000.0f, 1.0f, 0.01f);
    CHECK(lo.radius == 0.75f && hi.radius == 30.0f);

    // Legacy non-DAT2 path keeps radius*unitScale and fade*1.25 interior calibration.
    const ResolvedLightEmission legacy = ResolveLightEmission(false, 0x00FFFFFFu, 128.0f, 0.0f, 1.0f, 0.01f);
    CHECK(std::fabs(legacy.radius - 1.28f) < 1e-4f);
    CHECK(std::fabs(legacy.color.x - 1.25f) < 1e-3f);

    // Light cache signature: hash-combine (baseEditorId + revision) is not additive mixing.
    const uint64_t s1 = HashCombine64(0x1234ULL, HashString64("LightA"));
    const uint64_t s2 = HashCombine64(0x1234ULL, HashString64("LightB"));
    const uint64_t s3 = HashCombine64(0x1235ULL, HashString64("LightA"));
    CHECK(s1 != s2 && s1 != s3 && s2 != s3);
}

void TestPhase3RenderHelpers()
{
    using namespace openck;
    // Spot shadow atlas: two 512x512 halves covering the 1024x512 atlas with no overlap.
    const ShadowAtlasRect r0 = SpotShadowAtlasRect(0);
    const ShadowAtlasRect r1 = SpotShadowAtlasRect(1);
    CHECK(kSpotShadowSize * kShadowSpotCasters == kSpotShadowAtlasWidth);
    CHECK(kSpotShadowSize == kSpotShadowAtlasHeight);
    CHECK(r0.u0 == 0.0f && r0.u1 == 0.5f && r1.u0 == 0.5f && r1.u1 == 1.0f);
    CHECK(r0.v0 == 0.0f && r0.v1 == 1.0f && r1.v0 == 0.0f && r1.v1 == 1.0f);

    // Spot shadow matrix: point straight ahead down the light axis lands at NDC center.
    float spotMat[16];
    BuildSpotShadowViewProj({1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, -1.0f}, 90.0f, 0.15f, 20.0f, spotMat);
    bool finite = true;
    for (float v : spotMat) finite = finite && std::isfinite(v);
    CHECK(finite);
    auto project = [&](Vec3 p, float ndc[4]) {
        const float x = spotMat[0] * p.x + spotMat[4] * p.y + spotMat[8] * p.z + spotMat[12];
        const float y = spotMat[1] * p.x + spotMat[5] * p.y + spotMat[9] * p.z + spotMat[13];
        const float z = spotMat[2] * p.x + spotMat[6] * p.y + spotMat[10] * p.z + spotMat[14];
        const float w = spotMat[3] * p.x + spotMat[7] * p.y + spotMat[11] * p.z + spotMat[15];
        ndc[0] = x / w; ndc[1] = y / w; ndc[2] = z / w; ndc[3] = w;
    };
    float ahead[4];
    project({1.0f, 2.0f, 3.0f - 5.0f}, ahead);
    CHECK(std::fabs(ahead[0]) < 1e-4f && std::fabs(ahead[1]) < 1e-4f);
    CHECK(ahead[2] > -1.0f && ahead[2] < 1.0f && ahead[3] > 0.0f);
    // A point behind the light is clipped (w < 0).
    float behind[4];
    project({1.0f, 2.0f, 3.0f + 5.0f}, behind);
    CHECK(behind[3] < 0.0f);

    // Bone palette texel buffer packing supports >240 bones (300-bone skin) with 4 RGBA32F texels/mat4.
    std::vector<anim::Mat4> palette(300);
    for (size_t i = 0; i < palette.size(); ++i) {
        palette[i] = anim::Mat4{};
        palette[i].m[0] = float(i) + 1.0f;
        palette[i].m[5] = 2.0f;
        palette[i].m[10] = 3.0f;
        palette[i].m[15] = 1.0f;
        palette[i].m[12] = float(i) * 0.5f;
    }
    std::vector<float> packed;
    PackBonePaletteForTexelBuffer(palette, packed);
    CHECK(palette.size() == 300u);
    CHECK(packed.size() == 300u * 16u);
    CHECK(std::fabs(packed[299u * 16u] - 300.0f) < 1e-4f);
    CHECK(std::fabs(packed[299u * 16u + 12u] - 149.5f) < 1e-4f);
    CHECK(std::fabs(packed[299u * 16u + 15u] - 1.0f) < 1e-4f);

    // Water composite helpers: absorption monotonic in depth, Fresnel 0.04 head-on -> 1 grazing.
    CHECK(WaterDepthAbsorption(-1.0f, 0.5f) == 0.0f);
    CHECK(WaterDepthAbsorption(0.0f, 0.5f) == 0.0f);
    const float shallow = WaterDepthAbsorption(0.5f, 0.5f);
    const float deep = WaterDepthAbsorption(4.0f, 0.5f);
    CHECK(shallow > 0.1f && shallow < 0.5f);
    CHECK(deep > shallow && deep < 1.0f);
    CHECK(std::fabs(WaterFresnelTerm(1.0f) - 0.04f) < 1e-4f);
    CHECK(std::fabs(WaterFresnelTerm(0.0f) - 1.0f) < 1e-4f);
    CHECK(WaterFresnelTerm(0.5f) > 0.04f && WaterFresnelTerm(0.5f) < 1.0f);
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestAcesToneMap();
    TestComputeCascadeSplits();
    TestShadowCascadeSnap();
    TestLightPolicy();
    TestPhase3RenderHelpers();
    TestSyntheticGoldenFrame();
    TestLiveRiverwoodRender();

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
