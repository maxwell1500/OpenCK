#include "audio/AudioEngine.hpp"
#include "game/GameSession.hpp"
#include "game/SpaceshipSystem.hpp"
#include "game/StarMap.hpp"
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"
#include "render/CharacterAssembly.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "render/ImageLoader.hpp"
#include "render/StarMapView.hpp"
#include "security/OwnershipGuard.hpp"
#include "src/CrashHandler.hpp"

#include <SDL.h>
#include <SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {

#ifdef OPENCK_VERSION
    constexpr const char *kEngineVersion = OPENCK_VERSION;
#else
    constexpr const char *kEngineVersion = "3.0.0";
#endif

    constexpr float kGravity = openck::PhysicsWorld::DefaultGravity;
    constexpr float kFloorHalfHeight = 1.0f;
    constexpr float kBoxHalfExtent = 0.5f;
    constexpr float kBoxStartY = 10.0f;
    constexpr float kBoxRestY = kBoxHalfExtent;

    struct DemoWorld {
        openck::PhysicsWorld world;
        openck::BodyId box;

        DemoWorld() {
            openck::BodySettings floorSettings;
            floorSettings.position = {0.0f, -kFloorHalfHeight, 0.0f};
            openck::BodyId floor = world.AddBox({50.0f, kFloorHalfHeight, 50.0f}, floorSettings);
            openck::BodySettings boxSettings;
            boxSettings.dynamic = true;
            boxSettings.position = {0.0f, kBoxStartY, 0.0f};
            box = world.AddBox({kBoxHalfExtent, kBoxHalfExtent, kBoxHalfExtent}, boxSettings);
            ok = floor.IsValid() && box.IsValid();
        }

        bool ok = false;
    };

    int RunHeadless(int ticks) {
        openck::PhysicsWorld::InitializeJolt();
        int exitCode = 0;
        {
            DemoWorld demo;
            if (!demo.ok) {
                std::fprintf(stderr, "openck_engine: physics init failed: %s\n", demo.world.GetLastError().c_str());
                exitCode = 1;
            } else {
                for (int i = 0; i < ticks; ++i) demo.world.StepFixed();
                const openck::Vec3 position = demo.world.GetPosition(demo.box);
                const openck::Vec3 velocity = demo.world.GetLinearVelocity(demo.box);
                const double y = position.y;
                const double vy = velocity.y;
                const bool fell = y < kBoxStartY - 1.0;
                const bool restsOnFloor = std::fabs(y - kBoxRestY) < 0.02;
                const bool stopped = std::fabs(vy) < 0.05;
                std::printf("openck_engine %s headless: ticks=%d dt=1/60s gravity=%.2f\n", kEngineVersion, ticks,
                            kGravity);
                std::printf("final box Y: %.4f (start %.1f, rest %.2f)\n", y, kBoxStartY, kBoxRestY);
                std::printf("final box velocity Y: %.4f\n", vy);
                if (fell && restsOnFloor && stopped) {
                    std::printf("PASS: box fell and stopped on the static floor\n");
                } else {
                    std::printf("FAIL: fell=%d rests_on_floor=%d stopped=%d\n", fell, restsOnFloor, stopped);
                    exitCode = 1;
                }
            }
        }
        openck::PhysicsWorld::ShutdownJolt();
        return exitCode;
    }

    size_t TotalEsmRefs(const openck::EsmPlugin &esm) {
        size_t n = 0;
        for (const openck::EsmCell &c : esm.cells) n += c.refs.size();
        return n;
    }

    struct EngineCliOptions {
        bool playInEditor = false;
        bool hasSpawn = false;
        openck::Vec3 spawn{};
        bool groundSnap = true;
        bool hasYaw = false;
        float yaw = 0.0f;
        bool hasPitch = false;
        float pitch = 0.0f;
        std::string dataDir;
        std::string exitPoseFile;
        int lodRadius = 3;
        int shadowResolution = openck::kDefaultShadowResolution;
        float viewDistanceMeters = openck::kDefaultViewDistanceMeters;
        float fogEndScale = 1.0f;
        bool settingsSmoke = false;
        int aiVerifyTicks = 0;
        int displayIndex = -1;
        bool listDisplays = false;
        std::vector<std::string> masterPaths;
        std::string stringsLanguage = "en";
        bool shipTest = false;
        bool starMap = false; // standalone STDT/PNDT/SUNP star map (--star-map)
        bool shipFire = false; // scripted in-flight firing capture with HUD
        bool shipCombat = false; // Phase 5e: combat vs two real retail enemy GBFM ships
        uint32_t shipDockStationFormId = 0; // Phase 5f: --dock-test orbital station (SM020_TheDen)
        bool shipDockTest = false;
        std::string landPlanetTarget; // Phase 5g: --land-test <planet name/editorId>
        uint32_t shipFormId = 0x0000b730u;
        int shipView = 0; // 0 exterior, 1 interior
        bool playerAvatar = false; // opt-in first-person player avatar rig/visibility
        std::string gravJumpTarget; // --grav-jump <STDT EditorId>: test/screenshot jump
    };

    bool ParseFiniteFloat(const std::string &text, float &out) {
        const char *begin = text.c_str();
        while (*begin != '\0' && std::isspace(static_cast<unsigned char>(*begin))) ++begin;
        if (*begin == '\0') return false;
        char *end = nullptr;
        const float value = std::strtof(begin, &end);
        if (end == begin) return false;
        while (*end != '\0' && std::isspace(static_cast<unsigned char>(*end))) ++end;
        if (*end != '\0' || !std::isfinite(value)) return false;
        out = value;
        return true;
    }

    bool ParseSpawnArgument(const std::string &text, openck::Vec3 &out, std::string &error) {
        error.clear();
        std::string parts[3];
        size_t partIndex = 0;
        for (char ch : text) {
            if (ch == ',') {
                if (partIndex >= 2) {
                    error = "invalid --spawn value '" + text + "': expected x,y,z";
                    return false;
                }
                ++partIndex;
            } else {
                parts[partIndex].push_back(ch);
            }
        }
        if (partIndex != 2) {
            error = "invalid --spawn value '" + text + "': expected x,y,z";
            return false;
        }
        float values[3] = {0.0f, 0.0f, 0.0f};
        for (int i = 0; i < 3; ++i) {
            if (!ParseFiniteFloat(parts[i], values[i])) {
                error = "invalid --spawn value '" + text + "': expected 3 finite floats x,y,z";
                return false;
            }
        }
        out = {values[0], values[1], values[2]};
        return true;
    }

    std::string JsonEscape(const std::string &text) {
        std::string out;
        out.reserve(text.size() + 8);
        for (unsigned char ch : text) {
            switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
            }
        }
        return out;
    }

    bool WriteExitPoseFile(const std::string &path, const std::string &cellEditorId, int32_t gridX, int32_t gridY,
                           openck::Vec3 position, float yaw, float pitch, std::string &error) {
        error.clear();
        if (path.empty()) {
            error = "exit pose path is empty";
            return false;
        }
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
            !std::isfinite(yaw) || !std::isfinite(pitch)) {
            error = "exit pose contains non-finite values";
            return false;
        }
        pitch = std::max(-1.5f, std::min(1.5f, pitch));
        auto number = [](float value) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.6f", static_cast<double>(value));
            return std::string(buf);
        };
        const std::string json = "{\"cell\":\"" + JsonEscape(cellEditorId) + "\",\"gridX\":" +
                                 std::to_string(gridX) + ",\"gridY\":" + std::to_string(gridY) +
                                 ",\"x\":" + number(position.x) + ",\"y\":" + number(position.y) +
                                 ",\"z\":" + number(position.z) + ",\"yaw\":" + number(yaw) +
                                 ",\"pitch\":" + number(pitch) + "}";
        const std::filesystem::path target = std::filesystem::u8path(path);
        const std::filesystem::path temp = std::filesystem::u8path(path + ".tmp");
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "cannot open exit pose temp file '" + temp.u8string() + "'";
            return false;
        }
        out << json << "\n";
        out.flush();
        if (!out) {
            error = "failed to write exit pose temp file '" + temp.u8string() + "'";
            out.close();
            std::error_code removeEc;
            std::filesystem::remove(temp, removeEc);
            return false;
        }
        out.close();
#ifdef _WIN32
        if (!MoveFileExW(temp.wstring().c_str(), target.wstring().c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD code = GetLastError();
            std::error_code removeEc;
            std::filesystem::remove(temp, removeEc);
            error = "cannot replace exit pose file '" + path + "' (win32 error " + std::to_string(code) + ")";
            return false;
        }
#else
        std::error_code renameEc;
        std::filesystem::rename(temp, target, renameEc);
        if (renameEc) {
            std::error_code removeEc;
            std::filesystem::remove(temp, removeEc);
            error = "cannot replace exit pose file '" + path + "': " + renameEc.message();
            return false;
        }
#endif
        return true;
    }

    void PrintOverlaySummary(const openck::EsmPlugin &esm) {
        if (esm.masterNames.empty() && esm.overlayObjectsOverridden == 0 && esm.overlayCellsAdded == 0 &&
            esm.overlayRefsOverridden == 0 && esm.overlayRefsAdded == 0)
            return;
        std::printf("overlay: masters=%zu objects_overridden=%zu cells_added=%zu refs_overridden=%zu "
                    "refs_added=%zu\n",
                    esm.masterNames.size(), esm.overlayObjectsOverridden, esm.overlayCellsAdded,
                    esm.overlayRefsOverridden, esm.overlayRefsAdded);
    }

    double WorkingSetMb() {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS counters{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
            return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
#endif
        return 0.0;
    }

    void PrintWorldSummary(const openck::GameWorld &world) {
        size_t totalVertices = 0, totalTriangles = 0;
        for (const openck::GameModel &model : world.models) {
            totalVertices += model.nif.vertexCount;
            totalTriangles += model.nif.triangleCount;
        }
        std::printf("cell: %s (%s) grid=(%d,%d) refs=%zu resolved=%zu skipped=%zu instances=%zu\n",
                    world.cell.editorId.c_str(), world.cell.name.c_str(), world.cell.gridX, world.cell.gridY,
                    world.esmRefCount, world.resolvedRefCount, world.skippedRefCount, world.cell.instances.size());
        size_t streamedRefs = 0, streamedResolved = 0, streamedSkipped = 0;
        for (const openck::StreamedCell &sc : world.streamedCells) {
            streamedRefs += sc.esmRefCount;
            streamedResolved += sc.resolvedRefCount;
            streamedSkipped += sc.skippedRefCount;
        }
        std::printf("streamed: cells=%zu terrain_cells=%zu lod_terrain_tiles=%zu water=%d placeholder_npcs=%zu "
                    "refs=%zu resolved=%zu skipped=%zu\n",
                    world.streamedCells.size(), world.terrainCells, world.LodTerrainCount(), world.hasWater ? 1 : 0,
                    world.placeholderNpcs, streamedRefs, streamedResolved, streamedSkipped);
        std::printf("nifs: models=%zu vertices=%zu triangles=%zu bhk_instances=%zu\n", world.models.size(),
                    totalVertices, totalTriangles, world.nifWithBhk);
        std::printf("collision: hknp_decoded=%zu bhk_decoded=%zu visual_mesh_fallback=%zu no_collision_block=%zu decode_failed_fallback=%zu pickup_bounds_fallback=%zu\n",
                    world.collisionHknpDecoded, world.collisionBhkDecoded, world.visualMeshFallbackBodies,
                    world.collisionNoBlockFallback, world.collisionDecodeFailedFallback,
                    world.collisionPickupBoundsFallback);
        if (world.spaceshipActive) {
            const openck::ShipRuntime &rt = world.shipRuntime;
            std::printf("ship: runtime=%d kinematic_parent=%d ship_instances=%zu targets=%zu seat=(%.2f,%.2f,%.2f) "
                        "spawn=(%.2f,%.2f,%.2f) filtered_helpers=%zu\n",
                        rt.active ? 1 : 0, rt.body.IsValid() ? 1 : 0, rt.shipInstances.size(), rt.targets.size(),
                        rt.seatLocal.x, rt.seatLocal.y, rt.seatLocal.z, rt.spawnLocal.x, rt.spawnLocal.y,
                        rt.spawnLocal.z, world.shipFilteredHelpers.size());
            for (const std::string &line : world.shipFilteredHelpers)
                std::printf("  ship_helper_skipped: %s\n", line.c_str());
        }
        size_t characterVertices = 0, characterTriangles = 0, characterShapes = 0, characterWeapons = 0,
               characterShields = 0;
        for (const openck::CharacterModel &cm : world.characterModels) {
            characterVertices += cm.mesh.vertices.size();
            characterTriangles += cm.mesh.indices.size() / 3u;
            characterShapes += cm.mesh.shapes.size();
            if (cm.hasWeapon)
                ++characterWeapons;
            if (cm.hasShield)
                ++characterShields;
        }
        std::printf("characters: assembled=%zu fallback=%zu models=%zu vertices=%zu triangles=%zu shapes=%zu "
                    "weapons=%zu shields=%zu anim_sets=%zu\n",
                    world.assembledNpcs, world.placeholderNpcs, world.characterModels.size(), characterVertices,
                    characterTriangles, characterShapes, characterWeapons, characterShields,
                    world.characterAnimSets.size());
        for (const auto &entry : world.characterAnimSets) {
            const openck::CharacterAnimSet &set = entry.second;
            std::printf("  anim[%s]: bones=%zu idle=%d walk=%d attack=%d dead=%d\n", set.kind.c_str(),
                        set.skeleton.bones.size(), set.hasIdle ? 1 : 0, set.hasWalk ? 1 : 0,
                        set.hasAttack ? 1 : 0, set.hasDead ? 1 : 0);
        }
        size_t texturedTerrainShapes = 0;
        for (const openck::GameModel &model : world.models) {
            if (model.relativePath.rfind("__terrain__:", 0) != 0)
                continue;
            for (const openck::NifShape &shape : model.nif.shapes)
                if (!shape.diffuseTexture.empty())
                    ++texturedTerrainShapes;
        }
        std::printf("terrain_textures: ltex=%zu textured_terrain_shapes=%zu\n", world.esm.landTextures.size(),
                    texturedTerrainShapes);
        std::printf("jolt: static_bodies=%zu dynamic_bodies=%zu character_spawned=%d\n", world.staticBodies,
                    world.dynamicBodies, world.player.IsValid() ? 1 : 0);
        size_t bsaEntries = 0;
        for (const openck::BsaReader &archive : world.bsaArchives) bsaEntries += archive.EntryCount();
        std::printf("bsa: archives=%zu entries=%zu\n", world.bsaArchives.size(), bsaEntries);
        std::vector<std::pair<std::string, size_t>> errors(world.modelErrors.begin(), world.modelErrors.end());
        std::sort(errors.begin(), errors.end(), [](const auto &a, const auto &b) {
            if (a.second != b.second) return a.second > b.second;
            return a.first < b.first;
        });
        std::printf("model_errors: unique=%zu skipped_no_model_refs=%zu\n", errors.size(), world.skippedNoModelRefs);
        if (!errors.empty()) {
            const size_t shown = std::min<size_t>(errors.size(), 10);
            for (size_t i = 0; i < shown; ++i)
                std::printf("  error[%zu] x%zu: %s\n", i + 1, errors[i].second, errors[i].first.c_str());
            if (errors.size() > shown)
                std::printf("  ... %zu more error types omitted\n", errors.size() - shown);
        }
    }

    void CollectShipVfxParticles(const openck::ShipRuntime &rt, std::vector<openck::RenderVfxParticle> &out) {
        auto push = [&](openck::Vec3 pos, float r, float g, float b, float a, float size) {
            openck::RenderVfxParticle p;
            p.position = pos;
            p.r = r;
            p.g = g;
            p.b = b;
            p.a = std::clamp(a, 0.0f, 1.0f);
            p.size = size;
            out.push_back(p);
        };
        for (const openck::ShipBolt &b : rt.bolts) {
            if (b.beam) {
                const float fade = std::clamp(b.life / std::max(0.01f, b.maxLife), 0.0f, 1.0f);
                const int samples = b.group == 0 ? 28 : 18;
                for (int i = 0; i <= samples; ++i) {
                    const float t = float(i) / float(samples);
                    const float d = b.beamLength * t;
                    const openck::Vec3 p{b.position.x + b.direction.x * d, b.position.y + b.direction.y * d,
                                         b.position.z + b.direction.z * d};
                    push(p, b.r, b.g, b.b, 0.85f * fade * (0.55f + 0.45f * (1.0f - t)),
                         b.size * 3.2f * (0.75f + 0.25f * (1.0f - t)));
                }
                push(b.position, b.r, b.g, b.b, fade, b.size * 6.5f);
                if (b.hasImpact)
                    push(b.impactPosition, 1.0f, 0.85f, 0.6f, fade, b.size * 5.0f);
                continue;
            }
            const float age = b.maxLife - b.life;
            const float maxBack = age * b.speed;
            const int trail = b.group == 0 ? 16 : (b.group == 1 ? 10 : 12);
            const float spacing = b.group == 2 ? 0.55f : 1.1f;
            for (int i = 0; i < trail; ++i) {
                const float d = float(i) * spacing;
                if (d > maxBack)
                    break;
                const float fade = 1.0f - 0.62f * float(i) / float(trail);
                const openck::Vec3 p{b.position.x - b.direction.x * d, b.position.y - b.direction.y * d,
                                     b.position.z - b.direction.z * d};
                push(p, b.r, b.g, b.b, 0.95f * fade, b.size * 6.5f * fade);
            }
            push(b.position, b.r, b.g, b.b, 1.0f, b.size * 9.0f);
        }
        for (int g = 0; g < 3; ++g) {
            if (rt.muzzleLife[g] <= 0.0f)
                continue;
            const float t = std::clamp(rt.muzzleLife[g] / 0.11f, 0.0f, 1.0f);
            const float cr = g == 0 ? 0.55f : 1.0f;
            const float cg = g == 0 ? 0.92f : 0.68f;
            const float cb = g == 0 ? 1.0f : 0.28f;
            push(rt.muzzlePos[g], cr, cg, cb, t, 2.2f * t + 0.45f);
        }
        for (const openck::ShipImpact &im : rt.impacts) {
            const float t = std::clamp(im.life / std::max(0.01f, im.maxLife), 0.0f, 1.0f);
            push(im.position, im.r, im.g, im.b, t, im.size * (2.6f + 2.6f * t));
            for (int i = 0; i < 10; ++i) {
                const float a = float(i) * 0.6283185f + 0.3f;
                const float radius = (1.0f - t) * im.size * 2.2f + 0.25f;
                const openck::Vec3 p{im.position.x + std::cos(a) * radius,
                                     im.position.y + std::sin(a * 1.3f) * radius,
                                     im.position.z + std::sin(a) * radius};
                push(p, im.r, im.g, im.b, 0.9f * t, im.size * 0.7f * (0.4f + 0.6f * t));
            }
        }
    }

    void AppendParticleRuntimeVfx(const openck::ParticleRuntime &runtime,
                                  std::vector<openck::RenderVfxParticle> &out) {
        for (const openck::RuntimeParticle &p : runtime.Particles()) {
            if (p.a <= 0.002f || p.size <= 0.0f)
                continue;
            openck::RenderVfxParticle v;
            v.position = p.position;
            v.r = p.r;
            v.g = p.g;
            v.b = p.b;
            v.a = std::clamp(p.a, 0.0f, 1.0f);
            v.size = std::max(0.05f, p.size * 1.6f);
            out.push_back(v);
        }
    }

    void ConfigureShipEnvironment(openck::RenderEnvironment &env, bool interiorView,
                                  const openck::ShipRuntime *rt = nullptr) {
        env.spaceMode = true;
        env.sunDirection = {-0.55f, 0.12f, -0.82f};
        // Framed inside the exterior chase-camera view (up-right of the ship) for a clear
        // planet disc against the dark space/stars gradient.
        env.planetDir = {-0.30f, -0.08f, -0.95f};
        env.planetRadius = rt != nullptr ? rt->spacePlanetRadius : 0.11f;
        env.fogStart = 5000.0f;
        env.fogEnd = 20000.0f;
        if (interiorView) {
            // Interior IBL uses ambient (not the sky dome); keep only a subtle window fill
            // so the hab/cockpit are lit by ambient + local DAT2 fixtures instead of sun-whiteout.
            env.ambient = {0.34f, 0.35f, 0.38f};
            env.sunColor = {0.11f, 0.12f, 0.14f};
            env.skyZenith = {0.002f, 0.003f, 0.006f};
            env.skyHorizon = {0.003f, 0.004f, 0.008f};
            env.groundColor = {0.001f, 0.001f, 0.002f};
            env.spaceWarpEffect = 0.0f;
        } else {
            env.ambient = {0.28f, 0.30f, 0.33f};
            if (rt != nullptr) {
                env.sunColor = {rt->spaceSunColor[0], rt->spaceSunColor[1], rt->spaceSunColor[2]};
                env.planetColor = {rt->spacePlanetColor[0], rt->spacePlanetColor[1], rt->spacePlanetColor[2]};
                env.spaceWarpEffect = rt->gravWarpEffect;
            } else {
                env.sunColor = {1.20f, 1.12f, 0.96f};
            }
            env.sunDirection = {0.45f, 0.35f, 0.82f};
            env.skyZenith = {0.004f, 0.006f, 0.012f};
            env.skyHorizon = {0.006f, 0.008f, 0.016f};
            env.groundColor = {0.002f, 0.002f, 0.004f};
        }
    }

    void DrawShipHud(const openck::GameWorld &world) {
        if (!world.spaceshipActive)
            return;
        const openck::ShipRuntime &rt = world.shipRuntime;
        const openck::SpaceshipStats &st = world.spaceship.stats;
        const float speed = std::sqrt(rt.flight.velocity.x * rt.flight.velocity.x +
                                      rt.flight.velocity.y * rt.flight.velocity.y +
                                      rt.flight.velocity.z * rt.flight.velocity.z);
        const float boostMul = 1.0f + 0.5f * std::max(0.0f, st.boostSpeed);
        const float maxSpeed = std::max(1.0f, st.maxForwardSpeed);
        const float hullFrac = st.hullHealth > 0.0f ? std::clamp(rt.hull / st.hullHealth, 0.0f, 1.0f) : 0.0f;
        const float shieldFrac =
            st.shieldCapacity > 0.0f ? std::clamp(rt.shield / st.shieldCapacity, 0.0f, 1.0f) : 0.0f;
        const float speedFrac = std::clamp(speed / (maxSpeed * boostMul), 0.0f, 1.0f);

        ImGui::SetNextWindowPos(ImVec2(18.0f, 18.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(530.0f, 430.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.84f);
        ImGui::Begin("Ship HUD", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.36f, 0.88f, 1.0f, 1.0f));
        ImGui::Text("FRONTIER // PILOTING");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextDisabled("%s | %s (%s)", !rt.thirdPerson ? "1ST-PERSON" : "3RD-PERSON",
                            rt.currentSystemName.c_str(), rt.currentPlanetName.c_str());
        ImGui::Separator();

        char label[128];
        auto bar = [&](const char *text, float frac, const ImVec4 &col, float width, float height) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col);
            ImGui::ProgressBar(std::clamp(frac, 0.0f, 1.0f), ImVec2(width, height), text);
            ImGui::PopStyleColor();
        };
        std::snprintf(label, sizeof(label), "SPEED  %.1f m/s  (cap %.0f / boost %.0f | ENG %.0f%%)", speed, maxSpeed,
                      maxSpeed * boostMul, openck::EffectiveEngineThrustRatio(rt) * 100.0f);
        bar(label, speedFrac, ImVec4(0.20f, 0.70f, 0.86f, 1.0f), 495.0f, 15.0f);
        std::snprintf(label, sizeof(label), "HULL  %.0f / %.0f", rt.hull, st.hullHealth);
        bar(label, hullFrac, ImVec4(0.78f, 0.26f, 0.22f, 1.0f), 244.0f, 14.0f);
        ImGui::SameLine();
        if (rt.shieldRegenDelay > 0.05f && rt.shield < st.shieldCapacity)
            std::snprintf(label, sizeof(label), "SHD %.0f/%.0f (WAIT %.1fs)", rt.shield, st.shieldCapacity,
                          rt.shieldRegenDelay);
        else if (rt.shield < st.shieldCapacity && rt.power.pips[openck::kSubShield] > 0 &&
                 rt.subsystems.health[openck::kSubShield] > 0.0f)
            std::snprintf(label, sizeof(label), "SHD %.0f/%.0f (REGEN)", rt.shield, st.shieldCapacity);
        else
            std::snprintf(label, sizeof(label), "SHD %.0f/%.0f", rt.shield, st.shieldCapacity);
        bar(label, shieldFrac, ImVec4(0.22f, 0.62f, 0.92f, 1.0f), 244.0f, 14.0f);
        ImGui::Text("MASS %.0f  THRUST %.0f  CREW %.0f  FUEL %.1f/%.0f  CARGO %.0f", st.mass, st.engineThrust,
                    st.crewSlots, rt.remainingFuel, st.fuel, st.cargoCapacity);

        const int availPips = openck::AvailablePowerPips(rt.power, rt.subsystems);
        const int effReactor = openck::EffectiveReactorCapacity(rt.power, rt.subsystems);
        const float rcrHpFrac = rt.subsystems.maxHealth[openck::kSubReactor] > 0.0f
                                    ? std::clamp(rt.subsystems.health[openck::kSubReactor] /
                                                     rt.subsystems.maxHealth[openck::kSubReactor],
                                                 0.0f, 1.0f)
                                    : 1.0f;
        ImGui::Text("REACTOR POWER: FREE %d / CAP %d  (BASE %d | RCR HP %.0f%%)", availPips, effReactor,
                    rt.power.reactorCapacity, rcrHpFrac * 100.0f);
        static const char *kSubLabels[openck::kShipSubsystemPowerCount] = {"[1] LAS", "[2] BAL", "[3] MSL",
                                                                          "[4] ENG", "[5] SHD", "[6] GRV"};
        static const ImVec4 kSubCols[openck::kShipSubsystemPowerCount] = {
            ImVec4(0.22f, 0.78f, 1.0f, 1.0f), ImVec4(0.96f, 0.70f, 0.24f, 1.0f),
            ImVec4(0.96f, 0.36f, 0.18f, 1.0f), ImVec4(0.35f, 0.90f, 0.55f, 1.0f),
            ImVec4(0.28f, 0.64f, 0.98f, 1.0f), ImVec4(0.70f, 0.58f, 1.0f, 1.0f)};
        for (int s = 0; s < openck::kShipSubsystemPowerCount; ++s) {
            const int effMax = openck::EffectiveSubsystemMaxPips(rt.power, rt.subsystems, s);
            const int cur = rt.power.pips[s];
            const int capMax = std::max(1, rt.power.maxPips[s]);
            std::string pipStr;
            for (int p = 0; p < capMax; ++p)
                pipStr += (p < cur) ? '|' : (p < effMax ? '.' : 'x');
            const float hpPct = rt.subsystems.maxHealth[s] > 0.0f
                                    ? std::clamp(rt.subsystems.health[s] / rt.subsystems.maxHealth[s], 0.0f, 1.0f) *
                                          100.0f
                                    : 100.0f;
            std::snprintf(label, sizeof(label), "%s [%s] %d/%d  HP %.0f%%", kSubLabels[s], pipStr.c_str(), cur,
                          effMax, hpPct);
            const float frac = float(cur) / float(capMax);
            bar(label, frac, kSubCols[s], 244.0f, 12.0f);
            if ((s % 2) == 0)
                ImGui::SameLine();
        }
        if (rt.gravJumping) {
            const float gf = rt.gravSpoolDuration > 1e-4f
                                   ? std::clamp(rt.gravSpoolElapsed / rt.gravSpoolDuration, 0.0f, 1.0f)
                                   : 1.0f;
            std::snprintf(label, sizeof(label), "GRAV DRIVE SPOOLING  %.0f%%  (GRV %d)", gf * 100.0f,
                          rt.gravPowerPips);
            bar(label, gf, ImVec4(0.45f, 0.85f, 1.0f, 1.0f), 495.0f, 13.0f);
        } else {
            const float maxLy = openck::MaxGravJumpRangeLy(st, rt.gravPowerPips);
            ImGui::Text("GRAV DRIVE READY  GRV %d  RANGE %.1f ly  JUMPS %d", rt.gravPowerPips, maxLy,
                        rt.gravJumpCount);
        }
        std::snprintf(label, sizeof(label), "BOOST  %.0f%%", rt.flight.boostFuel * 100.0f);
        bar(label, rt.flight.boostFuel, ImVec4(0.92f, 0.62f, 0.18f, 1.0f), 244.0f, 12.0f);
        ImGui::SameLine();
        if (rt.dampeners)
            ImGui::TextColored(ImVec4(0.35f, 0.9f, 0.5f, 1.0f), "DAMPENERS ON");
        else
            ImGui::TextColored(ImVec4(0.98f, 0.55f, 0.25f, 1.0f), "NEWTONIAN DRIFT");
        ImGui::Separator();
        static const char *kWeaponNames[3] = {"LMB LASER", "RMB BALLISTIC", "G  MISSILE"};
        static const ImVec4 kWeaponCol[3] = {ImVec4(0.22f, 0.78f, 1.0f, 1.0f), ImVec4(0.96f, 0.70f, 0.24f, 1.0f),
                                             ImVec4(0.96f, 0.36f, 0.18f, 1.0f)};
        for (int g = 0; g < 3; ++g) {
            float wHullDmg = 0.0f, wShieldDmg = 0.0f, wBaseCd = 0.1f, wRange = 100.0f;
            openck::EffectiveShipWeaponStats(world.spaceship, g, wHullDmg, wShieldDmg, wBaseCd, wRange);
            const float ready = 1.0f - std::clamp(rt.weapons.cooldown[g] / std::max(0.01f, wBaseCd), 0.0f, 1.0f);
            if (rt.weapons.ammo[g] >= 100000)
                std::snprintf(label, sizeof(label), "%s [%u] %.0f/%.0f  INF", kWeaponNames[g],
                              world.spaceship.shwb[g], wHullDmg, wShieldDmg);
            else
                std::snprintf(label, sizeof(label), "%s [%u] %.0f/%.0f  AMMO %d", kWeaponNames[g],
                              world.spaceship.shwb[g], wHullDmg, wShieldDmg, rt.weapons.ammo[g]);
            bar(label, ready, kWeaponCol[g], 495.0f, 13.0f);
        }
        int aliveTargets = 0;
        for (const openck::ShipTarget &t : rt.targets)
            aliveTargets += t.alive ? 1 : 0;
        int aliveEnemies = 0;
        for (const openck::ShipEnemy &en : rt.enemies)
            aliveEnemies += en.alive ? 1 : 0;
        if (!rt.enemies.empty())
            ImGui::Text("HOSTILES %d / %zu  KILLS %d  HITS %d  DMG %.0f", aliveEnemies, rt.enemies.size(),
                        rt.enemyKills, rt.hits, rt.damageDealt);
        else
            ImGui::Text("TARGETS %d / %zu   HITS %d   DAMAGE %.0f", aliveTargets, rt.targets.size(), rt.hits,
                        rt.damageDealt);
        if (rt.docked) {
            ImGui::TextColored(ImVec4(0.36f, 0.95f, 0.65f, 1.0f), "DOCKED: %s  [R] BOARD  [U] UNDOCK",
                               rt.dockedTargetName.c_str());
        } else {
            const int nearDock = openck::FindNearestDockingTarget(rt, 180.0f);
            if (nearDock >= 0) {
                ImGui::TextColored(ImVec4(0.96f, 0.85f, 0.32f, 1.0f),
                                   "DOCKING READY: %s  [R] DOCK",
                                   rt.dockingTargets[static_cast<size_t>(nearDock)].name.c_str());
            }
        }
        ImGui::Separator();
        ImGui::TextDisabled("W/S A/D SPACE/CTRL Q/E | 1-6 power | LMB/RMB/G | T tgt  Y subsys");
        ImGui::TextDisabled("R dock/board  U undock  V cam  C seat  M map  J grav jump");
        ImGui::End();

        if (!rt.enemies.empty()) {
            const float winW = ImGui::GetIO().DisplaySize.x;
            ImGui::SetNextWindowPos(ImVec2(std::max(560.0f, winW - 360.0f), 18.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(342.0f, 168.0f), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.84f);
            ImGui::Begin("Target Lock HUD", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings);
            const char *subName = "HULL";
            if (rt.targetedSubsystem == openck::kSubShield) subName = "SHIELD";
            else if (rt.targetedSubsystem == openck::kSubEngine) subName = "ENGINE";
            else if (rt.targetedSubsystem == openck::kSubWeapon0) subName = "WEAPONS";
            else if (rt.targetedSubsystem == openck::kSubReactor) subName = "REACTOR";
            if (rt.lockedEnemyIndex >= 0 && static_cast<size_t>(rt.lockedEnemyIndex) < rt.enemies.size()) {
                const openck::ShipEnemy &en = rt.enemies[static_cast<size_t>(rt.lockedEnemyIndex)];
                const float dx = en.flight.position.x - rt.flight.position.x;
                const float dy = en.flight.position.y - rt.flight.position.y;
                const float dz = en.flight.position.z - rt.flight.position.z;
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.36f, 0.28f, 1.0f));
                ImGui::Text("TARGET LOCK // 0x%08x", en.blueprint.templateFormId);
                ImGui::PopStyleColor();
                ImGui::Text("%s", en.label.c_str());
                ImGui::Text("DIST %.0f m   SUBSYS [Y]: %s   %s", dist, subName,
                            en.enginesDisabled ? "ENGINES OFFLINE" : (en.alive ? "HOSTILE" : "DESTROYED"));
                const float ehFrac = en.blueprint.stats.hullHealth > 0.0f
                                         ? std::clamp(en.hull / en.blueprint.stats.hullHealth, 0.0f, 1.0f)
                                         : 0.0f;
                const float esFrac = en.blueprint.stats.shieldCapacity > 0.0f
                                         ? std::clamp(en.shield / en.blueprint.stats.shieldCapacity, 0.0f, 1.0f)
                                         : 0.0f;
                std::snprintf(label, sizeof(label), "TARGET HULL %.0f / %.0f", en.hull,
                              en.blueprint.stats.hullHealth);
                bar(label, ehFrac, ImVec4(0.88f, 0.24f, 0.22f, 1.0f), 312.0f, 13.0f);
                std::snprintf(label, sizeof(label), "TARGET SHD  %.0f / %.0f", en.shield,
                              en.blueprint.stats.shieldCapacity);
                bar(label, esFrac, ImVec4(0.26f, 0.68f, 0.96f, 1.0f), 312.0f, 13.0f);
            } else {
                ImGui::Text("ALL HOSTILES ELIMINATED (%d/%zu)", rt.enemyKills, rt.enemies.size());
            }
            ImGui::End();
        }
    }

    int RunHeadlessLoad(const std::string &gameJson, const std::string &cellOverride,
                        const EngineCliOptions &cli) {
        openck::PhysicsWorld::InitializeJolt();
        int exitCode = 0;
        bool directPlugin = false;
        {
            openck::GameWorld world;
            std::string error;
            openck::GameWorldLoadOptions loadOptions;
            loadOptions.masterPaths = cli.masterPaths;
            loadOptions.dataDirOverride = cli.dataDir;
            loadOptions.hasSpawn = cli.hasSpawn;
            loadOptions.spawnPosition = cli.spawn;
            loadOptions.groundSnap = cli.groundSnap;
            loadOptions.lodRadius = cli.lodRadius;
            loadOptions.stringsLanguage = cli.stringsLanguage;
            std::printf("openck_engine %s --headless-load\n", kEngineVersion);
            if (!openck::LoadGameWorld(gameJson, world, error, cellOverride,
                                       std::numeric_limits<int32_t>::min(),
                                       std::numeric_limits<int32_t>::min(), nullptr, &loadOptions)) {
                std::fprintf(stderr, "openck_engine: headless load failed: %s\n", error.c_str());
                exitCode = 1;
            } else {
                std::printf("manifest: title=\"%s\" plugin=\"%s\" dataDir=\"%s\" startCell=\"%s\"\n",
                            world.manifest.title.c_str(), world.manifest.plugin.c_str(),
                            world.manifest.dataDirPath.c_str(), world.manifest.startCell.c_str());
                PrintOverlaySummary(world.esm);
                std::printf("esm: objects=%zu cells=%zu refs=%zu\n", world.esm.objects.size(), world.esm.cells.size(),
                            TotalEsmRefs(world.esm));
                PrintWorldSummary(world);
                bool verified = false;
                if (cli.hasSpawn && !cli.groundSnap) {
                    if (world.cell.instances.empty()) {
                        error = "cell has no spawned REFR instances";
                    } else if (!world.player.IsValid()) {
                        error = "player character is invalid";
                    } else {
                        verified = true;
                    }
                } else if (world.directPlugin || cli.hasSpawn || cli.playInEditor) {
                    verified = openck::VerifyCellPlayer(world, error);
                } else {
                    verified = openck::VerifyGameWorld(world, error);
                }
                if (!verified) {
                    std::fprintf(stderr, "FAIL: %s\n", error.c_str());
                    exitCode = 1;
                } else {
                    const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                    std::printf("verify: character=(%.3f, %.3f, %.3f) grounded=%d\n", st.position.x,
                                st.position.y, st.position.z, st.onGround ? 1 : 0);
                    directPlugin = world.directPlugin;
                    if (!cli.exitPoseFile.empty()) {
                        std::string poseError;
                        const float yaw = cli.hasYaw ? cli.yaw : 0.0f;
                        const float pitch = std::clamp(cli.hasPitch ? cli.pitch : 0.0f, -1.5f, 1.5f);
                        if (!WriteExitPoseFile(cli.exitPoseFile, world.cell.editorId, world.cell.gridX,
                                               world.cell.gridY, st.position, yaw, pitch, poseError)) {
                            std::fprintf(stderr, "openck_engine: exit pose write failed: %s\n",
                                         poseError.c_str());
                            exitCode = 1;
                        }
                    }
                }
            }
            std::printf("memory: working_set_mb=%.1f\n", WorkingSetMb());
        }
        const size_t leakedBodies = openck::PhysicsWorld::LeakedBodyCount();
        std::printf("bodies: fatal_errors=0 leaked=%zu\n", leakedBodies);
        if (exitCode == 0 && leakedBodies == 0) {
            std::printf(directPlugin ? "PASS: plugin cell loaded with zero fatal errors, 0 leaked bodies\n"
                                     : "PASS: ESM + NIFs + Jolt collision loaded with zero errors, 0 leaked bodies\n");
        } else {
            if (leakedBodies != 0)
                std::fprintf(stderr, "FAIL: %zu leaked Jolt bodies\n", leakedBodies);
            if (exitCode == 0)
                exitCode = 1;
        }
        openck::PhysicsWorld::ShutdownJolt();
        return exitCode;
    }

    bool WriteScreenshotPpm(const std::string &path, int width, int height, const std::vector<unsigned char> &rgba,
                            size_t &litPixels, std::string &error) {
        std::ofstream out(path, std::ios::binary);
        if (!out) {
            error = "cannot open screenshot file '" + path + "'";
            return false;
        }
        out << "P6\n" << width << " " << height << "\n255\n";
        std::vector<unsigned char> row(size_t(width) * 3u);
        litPixels = 0;
        for (int y = 0; y < height; ++y) {
            const int srcY = height - 1 - y; // glReadPixels is bottom-up
            const unsigned char *src = rgba.data() + size_t(srcY) * size_t(width) * 4u;
            for (int x = 0; x < width; ++x) {
                const unsigned char *p = src + size_t(x) * 4u;
                row[size_t(x) * 3u + 0u] = p[0];
                row[size_t(x) * 3u + 1u] = p[1];
                row[size_t(x) * 3u + 2u] = p[2];
                if (int(p[0]) + int(p[1]) + int(p[2]) > 24)
                    ++litPixels;
            }
            out.write(reinterpret_cast<const char *>(row.data()), std::streamsize(row.size()));
        }
        if (!out) {
            error = "failed to write screenshot '" + path + "'";
            return false;
        }
        return true;
    }

    int RunStarMapMode(const std::string &pluginPath, const std::string &screenshotPath,
                       const EngineCliOptions &cli) {
        openck::EsmPlugin plugin;
        std::string error;
        std::string dataDir = cli.dataDir;
        if (dataDir.empty())
            dataDir = std::filesystem::u8path(pluginPath).parent_path().u8string();
        const std::string language = cli.stringsLanguage.empty() ? "en" : cli.stringsLanguage;
        if (!openck::EsmReader::LoadWithOverlay(pluginPath, cli.masterPaths, dataDir, plugin, error, language)) {
            std::fprintf(stderr, "openck_engine: star-map load failed: %s\n", error.c_str());
            return 1;
        }
        openck::StarMap map = openck::StarMap::Build(plugin);
        if (map.systems.empty()) {
            std::fprintf(stderr, "openck_engine: no STDT star systems found in %s\n", pluginPath.c_str());
            return 1;
        }
        if (map.selected < 0) {
            const int sol = map.FindSystem("SolStar");
            map.selected = sol >= 0 ? sol : 0;
        }

        bool sdlInit = false, windowCreated = false, contextCreated = false, imguiInit = false;
        SDL_Window *window = nullptr;
        SDL_GLContext glContext = nullptr;
        int exitCode = 1;
        do {
            if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
                std::fprintf(stderr, "openck_engine: SDL_Init failed: %s\n", SDL_GetError());
                break;
            }
            sdlInit = true;
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            window = SDL_CreateWindow("OpenCK Star Map", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 800,
                                      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
            if (window == nullptr) {
                std::fprintf(stderr, "openck_engine: SDL_CreateWindow failed: %s\n", SDL_GetError());
                break;
            }
            windowCreated = true;
            glContext = SDL_GL_CreateContext(window);
            if (glContext == nullptr) {
                std::fprintf(stderr, "openck_engine: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
                break;
            }
            contextCreated = true;
            SDL_GL_MakeCurrent(window, glContext);
            SDL_GL_SetSwapInterval(screenshotPath.empty() ? 1 : 0);

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::StyleColorsDark();
            if (!ImGui_ImplSDL2_InitForOpenGL(window, glContext) ||
                !ImGui_ImplOpenGL3_Init("#version 330 core")) {
                std::fprintf(stderr, "openck_engine: ImGui initialization failed\n");
                ImGui_ImplSDL2_Shutdown();
                ImGui::DestroyContext();
                break;
            }
            imguiInit = true;

            bool running = true;
            while (running) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    ImGui_ImplSDL2_ProcessEvent(&event);
                    if (event.type == SDL_QUIT)
                        running = false;
                    if (event.type == SDL_WINDOWEVENT &&
                        event.window.event == SDL_WINDOWEVENT_CLOSE &&
                        event.window.windowID == SDL_GetWindowID(window))
                        running = false;
                }
                int drawableWidth = 0, drawableHeight = 0;
                SDL_GL_GetDrawableSize(window, &drawableWidth, &drawableHeight);
                int windowWidth = 0, windowHeight = 0;
                SDL_GetWindowSize(window, &windowWidth, &windowHeight);
                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL2_NewFrame();
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(static_cast<float>(windowWidth), static_cast<float>(windowHeight)));
                openck::DrawStarMapWindow(map, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                ImGui::Render();
                glViewport(0, 0, drawableWidth, drawableHeight);
                glClearColor(0.015f, 0.02f, 0.035f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                if (!screenshotPath.empty()) {
                    glFinish();
                    std::vector<unsigned char> pixels(size_t(drawableWidth) * size_t(drawableHeight) * 4u);
                    glPixelStorei(GL_PACK_ALIGNMENT, 1);
                    glReadBuffer(GL_BACK);
                    glReadPixels(0, 0, drawableWidth, drawableHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    size_t litPixels = 0;
                    std::string writeError;
                    if (!WriteScreenshotPpm(screenshotPath, drawableWidth, drawableHeight, pixels, litPixels,
                                            writeError)) {
                        std::fprintf(stderr, "openck_engine: %s\n", writeError.c_str());
                        break;
                    }
                    std::printf("openck_engine star-map screenshot: %s (%dx%d)\n", screenshotPath.c_str(),
                                drawableWidth, drawableHeight);
                    std::printf("star-map systems: %zu\n", map.systems.size());
                    std::printf("screenshot lit pixels: %zu / %d\n", litPixels, drawableWidth * drawableHeight);
                    exitCode = 0;
                    running = false;
                } else {
                    SDL_GL_SwapWindow(window);
                }
            }
            if (screenshotPath.empty())
                exitCode = 0;
        } while (false);

        if (imguiInit) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL2_Shutdown();
            ImGui::DestroyContext();
        }
        if (contextCreated)
            SDL_GL_DeleteContext(glContext);
        if (windowCreated)
            SDL_DestroyWindow(window);
        if (sdlInit)
            SDL_Quit();
        return exitCode;
    }

    int RunGame(const std::string &gameJson, const std::string &cellOverride, const std::string &screenshotPath,
                float startupHour, const std::string &startupWeather, bool autoSmoke,
                const std::string &smokeShotPath, const std::string &travelBenchmarkCells,
                const EngineCliOptions &cli) {
        openck::PhysicsWorld::InitializeJolt();
        openck::GameSession session;
        std::string error;
        openck::GameWorldLoadOptions worldOptions;
        worldOptions.masterPaths = cli.masterPaths;
        worldOptions.dataDirOverride = cli.dataDir;
        worldOptions.hasSpawn = cli.hasSpawn;
        worldOptions.spawnPosition = cli.spawn;
        worldOptions.groundSnap = cli.groundSnap;
        worldOptions.lodRadius = cli.lodRadius;
        worldOptions.stringsLanguage = cli.stringsLanguage;
        worldOptions.spaceshipTestFormId = cli.shipTest ? cli.shipFormId : 0u;
        worldOptions.spaceshipView = cli.shipView;
        worldOptions.spaceshipCombatTest = cli.shipCombat;
        worldOptions.spaceshipDockStationFormId = cli.shipDockStationFormId;
        worldOptions.playerAvatar = cli.playerAvatar;
        if (!session.Initialize(gameJson, &error, cellOverride, &worldOptions)) {
            std::fprintf(stderr, "openck_engine: load failed: %s\n", error.c_str());
            openck::PhysicsWorld::ShutdownJolt();
            return 1;
        }
        openck::StarMap starMap = openck::StarMap::Build(session.World().esm);
        openck::StarMapJumpContext starMapJumpCtx;
        struct SavedShipSession {
            bool valid = false;
            uint32_t shipFormId = 0x0000b730u;
            bool combatTest = false;
            uint32_t dockStationFormId = 0u;
            int systemIndex = 0;
            int planetIndex = 0;
            float hull = 0.0f;
            float shield = 0.0f;
            float remainingFuel = 0.0f;
            openck::ShipPowerState power;
            openck::ShipSubsystemHealth subsystems;
            bool docked = false;
        };
        SavedShipSession savedShipSession;
        auto saveOrbitShipState = [&](const openck::GameWorld &w) {
            if (!w.spaceshipActive)
                return;
            const openck::ShipRuntime &r = w.shipRuntime;
            savedShipSession.valid = true;
            savedShipSession.shipFormId = w.spaceship.templateFormId;
            savedShipSession.combatTest = cli.shipCombat;
            savedShipSession.dockStationFormId = cli.shipDockStationFormId;
            savedShipSession.systemIndex = r.currentSystemIndex;
            savedShipSession.planetIndex = r.currentPlanetIndex;
            savedShipSession.hull = r.hull;
            savedShipSession.shield = r.shield;
            savedShipSession.remainingFuel = r.remainingFuel;
            savedShipSession.power = r.power;
            savedShipSession.subsystems = r.subsystems;
            savedShipSession.docked = r.docked;
        };
        auto doBoardDockedTarget = [&](std::string &outErr) -> bool {
            openck::GameWorld &w = session.World();
            if (!w.spaceshipActive || !w.shipRuntime.docked) {
                outErr = "Not docked";
                return false;
            }
            const uint32_t targetCell = w.shipRuntime.dockedInteriorCellId;
            const uint32_t targetGbfm = w.shipRuntime.dockedTargetGbfmId;
            const bool isStation = w.shipRuntime.dockedTargetIsStation;
            const openck::Vec3 targetSpawn = w.shipRuntime.dockedInteriorSpawn;
            const std::string targetName = w.shipRuntime.dockedTargetName;
            saveOrbitShipState(w);
            const bool ok = isStation
                                ? session.TransitionToStarfieldCell(targetCell, 0u, 0, &targetSpawn, true,
                                                                      openck::PhysicsWorld::DefaultGravity, &outErr)
                                : session.TransitionToStarfieldCell(0u, targetGbfm, 1, nullptr, false,
                                                                      openck::PhysicsWorld::DefaultGravity, &outErr);
            if (ok) {
                session.ShowMessage("Boarded " + targetName + " ([U] Undock to return)");
            }
            return ok;
        };
        auto doLandOnPlanet = [&](int sysIdx, int planetIdx, std::string &outErr) -> bool {
            openck::GameWorld &w = session.World();
            if (!w.spaceshipActive) {
                outErr = "Not piloting ship";
                return false;
            }
            if (sysIdx < 0 || size_t(sysIdx) >= starMap.systems.size() ||
                starMap.systems[size_t(sysIdx)].planets.empty()) {
                outErr = "No planet selected for landing";
                return false;
            }
            const auto &planets = starMap.systems[size_t(sysIdx)].planets;
            const int pIdx = std::clamp(planetIdx, 0, static_cast<int>(planets.size()) - 1);
            const openck::StarMapPlanet &pl = planets[size_t(pIdx)];
            const openck::PlanetLandingInfo landInfo = openck::ResolvePlanetLandingSite(w.esm, pl);
            if (!landInfo.canLand) {
                outErr = landInfo.reason.empty() ? "Cannot land on " + pl.name : landInfo.reason;
                return false;
            }
            saveOrbitShipState(w);
            if (!session.TransitionToStarfieldCell(landInfo.cellFormId, 0u, 0, nullptr, false,
                                                   landInfo.gravityMps2, &outErr))
                return false;
            char msg[160];
            std::snprintf(msg, sizeof(msg), "Landed on %s (%s | %.2fg / %.2f m/s2 | [U] Takeoff)",
                          pl.name.c_str(), landInfo.cellEditorId.c_str(), landInfo.surfaceGravityG,
                          landInfo.gravityMps2);
            session.ShowMessage(msg);
            return true;
        };
        auto doUndockBackToShip = [&](std::string &outErr) -> bool {
            if (!savedShipSession.valid) {
                outErr = "No docked ship to return to";
                return false;
            }
            if (!session.TransitionToStarfieldCell(0u, savedShipSession.shipFormId, 0, nullptr, false, 0.0f,
                                                   &outErr, savedShipSession.combatTest,
                                                   savedShipSession.dockStationFormId))
                return false;
            openck::GameWorld &w = session.World();
            if (w.spaceshipActive) {
                openck::ShipRuntime &r = w.shipRuntime;
                if (savedShipSession.systemIndex >= 0 && !starMap.systems.empty())
                    openck::ApplySystemOrbitVisuals(r, starMap, savedShipSession.systemIndex,
                                                    savedShipSession.planetIndex);
                r.hull = savedShipSession.hull;
                r.shield = savedShipSession.shield;
                r.remainingFuel = savedShipSession.remainingFuel;
                r.power = savedShipSession.power;
                r.subsystems = savedShipSession.subsystems;
                r.gravPowerPips = r.power.pips[openck::kSubGravDrive];
                if (savedShipSession.docked && !r.dockingTargets.empty())
                    openck::UndockShip(w);
            }
            savedShipSession.valid = false;
            session.ShowMessage("Undocked — back in orbit");
            return true;
        };
        if (session.World().spaceshipActive && !starMap.systems.empty()) {
            const int startSys = (!cli.gravJumpTarget.empty() && cli.gravJumpTarget != "SolStar")
                                     ? starMap.FindSystem("SolStar")
                                     : starMap.FindSystem("AlphaCentauriStar");
            const int resolvedStart = startSys >= 0 ? startSys : 0;
            const int initPlanet =
                (!starMap.systems[size_t(resolvedStart)].planets.empty() &&
                 starMap.systems[size_t(resolvedStart)].editorId == "SolStar")
                    ? 2
                    : 0;
            openck::ApplySystemOrbitVisuals(session.World().shipRuntime, starMap, resolvedStart, initPlanet);
            starMap.selected = resolvedStart;
        }
        if (cli.aiVerifyTicks > 0 && !session.Npcs().empty()) {
            const auto &initialNpcs = session.Npcs();
            std::vector<openck::Vec3> startPos(initialNpcs.size());
            size_t withPkg = 0;
            for (size_t i = 0; i < initialNpcs.size(); ++i) {
                startPos[i] = initialNpcs[i].position;
                if (!initialNpcs[i].aiPackage.empty() && initialNpcs[i].aiPackage != "None")
                    ++withPkg;
            }
            for (int tick = 0; tick < cli.aiVerifyTicks; ++tick)
                session.Update(1.0f / 30.0f);
            const auto &afterNpcs = session.Npcs();
            size_t moved = 0;
            float maxDisp = 0.0f;
            for (size_t i = 0; i < std::min(startPos.size(), afterNpcs.size()); ++i) {
                const float dx = afterNpcs[i].position.x - startPos[i].x;
                const float dy = afterNpcs[i].position.y - startPos[i].y;
                const float dz = afterNpcs[i].position.z - startPos[i].z;
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d > 0.05f)
                    ++moved;
                if (d > maxDisp)
                    maxDisp = d;
            }
            std::printf("ai_verify: ticks=%d navmesh_baked=%d npcs=%zu with_packages=%zu moved=%zu max_disp=%.3fm\n",
                        cli.aiVerifyTicks, session.IsNavMeshBaked() ? 1 : 0, afterNpcs.size(), withPkg, moved, maxDisp);
            for (size_t i = 0; i < std::min<size_t>(5, afterNpcs.size()); ++i) {
                std::printf("  npc[%zu]: id=%s pkg=%s alive=%d state=%d start=(%.2f,%.2f,%.2f) end=(%.2f,%.2f,%.2f)\n",
                            i, afterNpcs[i].baseEditorId.c_str(), afterNpcs[i].aiPackage.c_str(),
                            afterNpcs[i].alive ? 1 : 0, static_cast<int>(afterNpcs[i].state),
                            startPos[i].x, startPos[i].y, startPos[i].z,
                            afterNpcs[i].position.x, afterNpcs[i].position.y, afterNpcs[i].position.z);
            }
        } else if (cli.aiVerifyTicks > 0) {
            std::printf("ai_verify: ticks=%d navmesh_baked=%d npcs=0 with_packages=0 moved=0 max_disp=0.000m\n",
                        cli.aiVerifyTicks, session.IsNavMeshBaked() ? 1 : 0);
        }
        worldOptions.hasSpawn = false;
        if (cli.hasYaw || cli.hasPitch || session.World().hasDefaultYaw)
            session.SetPlayerAim(cli.hasYaw ? cli.yaw
                                            : (session.World().hasDefaultYaw ? session.World().defaultYaw
                                                                             : session.PlayerYaw()),
                                 cli.hasPitch ? cli.pitch : session.PlayerPitch());
        session.SetFastScriptTimers(autoSmoke);
        if (std::isfinite(startupHour))
            session.SetGameHour(startupHour);
        if (!startupWeather.empty()) {
            if (startupWeather == "clear") session.SetWeather(openck::WeatherType::Clear);
            else if (startupWeather == "cloudy") session.SetWeather(openck::WeatherType::Cloudy);
            else if (startupWeather == "foggy") session.SetWeather(openck::WeatherType::Foggy);
            else if (startupWeather == "overcast") session.SetWeather(openck::WeatherType::Overcast);
            else if (startupWeather == "rain") session.SetWeather(openck::WeatherType::Rain);
            else if (startupWeather == "thunder") session.SetWeather(openck::WeatherType::Thunder);
            else if (startupWeather == "ashstorm") session.SetWeather(openck::WeatherType::Ashstorm);
            else if (startupWeather == "snow") session.SetWeather(openck::WeatherType::Snow);
            else if (startupWeather == "blizzard") session.SetWeather(openck::WeatherType::Blizzard);
        }

        bool sdlInit = false, windowCreated = false, contextCreated = false, rendererInit = false, imguiInit = false;
        SDL_Window *window = nullptr;
        SDL_GLContext glContext = nullptr;
        openck::GlRenderer renderer;
        std::unordered_map<std::string, openck::RenderMesh> meshCache; // owns GPU buffers by model key
        std::vector<std::string> cachedKeys;
        std::vector<openck::RenderMesh> meshes; // aligned with world.models, shares ids with meshCache
        std::unordered_map<std::string, openck::RenderMesh> characterMeshCache; // assembled character meshes by key
        std::vector<std::string> cachedCharacterKeys;
        std::vector<openck::RenderMesh> characterMeshes; // aligned with world.characterModels
        std::vector<std::vector<openck::SkinnedVertex>> characterBaseSkinned; // bind-pose skinned vertices
        struct MorphMeshEntry {
            openck::RenderMesh mesh;
            std::string modelKey;
            float lastHeadTime = -1000.0f;
            bool deformed = false;
        };
        std::unordered_map<std::string, MorphMeshEntry> morphMeshes;
        struct BlinkState {
            float timer = -1000.0f;
            int cycles = 0;
        };
        std::unordered_map<std::string, BlinkState> blinkTimers;
        int werewolfModelIndex = -1;
        std::unique_ptr<openck::anim::AnimStateMachine> werewolfAnim;
        std::string werewolfAnimKey;
        float werewolfAttackPulse = 0.0f;
        float viewYaw = 0.0f;
        float viewPitch = 0.0f;
        uint64_t uploadedRevision = 0;
        openck::AudioEngine audio;
        bool audioInitialized = false;
        int exitCode = 1;
        int viewLodRadius = openck::ClampLodRadius(cli.lodRadius);
        float viewDistanceMeters = openck::ClampViewDistanceMeters(cli.viewDistanceMeters);
        float fogEndScale = openck::ClampFogEndScale(cli.fogEndScale);

        auto destroyMorphMeshes = [&]() {
            for (auto &entry : morphMeshes)
                renderer.DestroyMesh(entry.second.mesh);
            morphMeshes.clear();
            renderer.PruneTextures();
        };

        auto destroyMeshes = [&]() {
            renderer.SetArchiveLookupContext(nullptr, nullptr, nullptr, "");
            for (auto &entry : meshCache) renderer.DestroyMesh(entry.second);
            meshCache.clear();
            cachedKeys.clear();
            meshes.clear();
            for (auto &entry : characterMeshCache) renderer.DestroyMesh(entry.second);
            characterMeshCache.clear();
            cachedCharacterKeys.clear();
            characterMeshes.clear();
            characterBaseSkinned.clear();
            destroyMorphMeshes();
            renderer.PruneTextures();
            blinkTimers.clear();
            werewolfModelIndex = -1;
            werewolfAnim.reset();
            werewolfAnimKey.clear();
            werewolfAttackPulse = 0.0f;
        };

        auto makeCharacterRanges = [](const openck::CharacterModel &model) {
            std::vector<openck::SkinnedMeshRange> ranges;
            ranges.reserve(model.mesh.shapes.size());
            for (const openck::NifShape &shape : model.mesh.shapes) {
                openck::SkinnedMeshRange range;
                range.firstIndex = shape.firstIndex;
                range.indexCount = shape.indexCount;
                range.diffuseTexture = shape.diffuseTexture;
                range.normalTexture = shape.normalTexture;
                range.roughnessTexture = shape.roughnessTexture;
                range.metalnessTexture = shape.metalnessTexture;
                range.aoTexture = shape.aoTexture;
                range.emissiveTexture = shape.emissiveTexture;
                range.opacityTexture = shape.opacityTexture;
                range.envCubeTexture = shape.envCubeTexture;
                range.envMaskTexture = shape.envMaskTexture;
                range.envMapScale = shape.envMapScale;
                range.modelSpaceNormals = shape.modelSpaceNormals;
                range.baseTint[0] = shape.baseTint[0];
                range.baseTint[1] = shape.baseTint[1];
                range.baseTint[2] = shape.baseTint[2];
                range.baseTintWeight = shape.baseTintWeight;
                range.baseTintMode = shape.hasBaseTint ? (shape.baseTintIsLerp ? 2 : 1) : 0;
                range.alphaBlend = shape.alphaBlend;
                range.alphaSrcBlend = shape.alphaSrcBlend;
                range.alphaDstBlend = shape.alphaDstBlend;
                range.twoSided = shape.twoSided;
                range.alphaTest = shape.alphaTest;
                range.alphaCutoff = shape.alphaThreshold;
                ranges.push_back(std::move(range));
            }
            return ranges;
        };

        auto rebuildMeshes = [&](std::string &meshError) -> bool {
            const auto tUploadStart = std::chrono::steady_clock::now();
            openck::GameWorld &world = session.World();
            renderer.SetArchiveLookupContext(&world.ba2Index, &world.bsaIndex,
                                             world.looseDirScanned ? &world.existingLooseTopDirs : nullptr,
                                             world.manifest.dataDirPath);
            destroyMorphMeshes();
            werewolfModelIndex = -1;
            if (session.IsWerewolf()) {
                std::string wolfError;
                const long long wolfIndex = openck::EnsureWerewolfModel(world, true, &wolfError);
                if (wolfIndex >= 0)
                    werewolfModelIndex = static_cast<int>(wolfIndex);
            }
            std::vector<std::string> newKeys;
            newKeys.reserve(world.models.size() + world.lodTerrainTiles.size());
            for (const openck::GameModel &model : world.models) {
                std::string key = model.relativePath;
                for (char &ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                newKeys.push_back(std::move(key));
            }
            for (const openck::LodTerrainTile &tile : world.lodTerrainTiles) {
                newKeys.push_back("__terrain_lod__:" + std::to_string(tile.gridX) + "," + std::to_string(tile.gridY));
            }
            const openck::MeshCachePlan plan = openck::PlanMeshCacheUpdate(cachedKeys, newKeys);
            for (const std::string &removed : plan.removedKeys) {
                auto it = meshCache.find(removed);
                if (it != meshCache.end()) {
                    renderer.DestroyMesh(it->second);
                    meshCache.erase(it);
                }
            }
            const size_t totalMeshCount = world.models.size() + world.lodTerrainTiles.size();
            meshes.resize(totalMeshCount);
            // Parallel batch-prefetch all textures needed by uncached static/LOD/character meshes.
            const auto tPrefetchStart = std::chrono::steady_clock::now();
            {
                std::vector<std::string> prefetchPaths;
                auto queueShapeTex = [&](const std::string &p) {
                    if (!p.empty())
                        prefetchPaths.push_back(p);
                };
                for (size_t i = 0; i < world.models.size(); ++i) {
                    if (meshCache.find(newKeys[i]) != meshCache.end())
                        continue;
                    for (const openck::NifShape &sh : world.models[i].nif.shapes) {
                        queueShapeTex(sh.diffuseTexture);
                        queueShapeTex(sh.normalTexture);
                        queueShapeTex(sh.roughnessTexture);
                        queueShapeTex(sh.metalnessTexture);
                        queueShapeTex(sh.aoTexture);
                        queueShapeTex(sh.emissiveTexture);
                        queueShapeTex(sh.opacityTexture);
                        queueShapeTex(sh.envCubeTexture);
                        queueShapeTex(sh.envMaskTexture);
                    }
                }
                for (size_t i = 0; i < world.lodTerrainTiles.size(); ++i) {
                    if (meshCache.find(newKeys[world.models.size() + i]) != meshCache.end())
                        continue;
                    for (const openck::NifShape &sh : world.lodTerrainTiles[i].mesh.shapes) {
                        queueShapeTex(sh.diffuseTexture);
                        queueShapeTex(sh.normalTexture);
                    }
                }
                for (const openck::CharacterModel &cm : world.characterModels) {
                    if (characterMeshCache.find(cm.key) != characterMeshCache.end())
                        continue;
                    for (const openck::NifShape &sh : cm.mesh.shapes) {
                        queueShapeTex(sh.diffuseTexture);
                        queueShapeTex(sh.normalTexture);
                        queueShapeTex(sh.roughnessTexture);
                        queueShapeTex(sh.metalnessTexture);
                        queueShapeTex(sh.aoTexture);
                        queueShapeTex(sh.emissiveTexture);
                        queueShapeTex(sh.opacityTexture);
                        queueShapeTex(sh.envCubeTexture);
                        queueShapeTex(sh.envMaskTexture);
                    }
                }
                renderer.PrefetchTextures(prefetchPaths, world.manifest.dataDirPath,
                                          &world.bsaArchives, &world.ba2Archives);
            }
            const auto tMeshStart = std::chrono::steady_clock::now();
            const double prefetchMs = std::chrono::duration<double, std::milli>(tMeshStart - tPrefetchStart).count();
            for (size_t i = 0; i < world.models.size(); ++i) {
                if (world.models[i].nif.vertices.empty() || world.models[i].nif.indices.empty()) {
                    meshes[i] = openck::RenderMesh{};
                    continue;
                }
                auto it = meshCache.find(newKeys[i]);
                if (it == meshCache.end()) {
                    openck::RenderMesh mesh;
                    if (!renderer.CreateModelMesh(world.models[i].nif, world.manifest.dataDirPath, mesh, meshError,
                                                  &world.bsaArchives, &world.ba2Archives)) {
                        std::fprintf(stderr, "openck_engine: mesh upload failed for '%s': %s\n",
                                     world.models[i].relativePath.c_str(), meshError.c_str());
                        meshes.clear();
                        return false;
                    }
                    it = meshCache.emplace(newKeys[i], std::move(mesh)).first;
                }
                meshes[i] = it->second;
            }
            for (size_t i = 0; i < world.lodTerrainTiles.size(); ++i) {
                const size_t meshIndex = world.models.size() + i;
                auto it = meshCache.find(newKeys[meshIndex]);
                if (it == meshCache.end()) {
                    openck::RenderMesh mesh;
                    if (!renderer.CreateModelMesh(world.lodTerrainTiles[i].mesh, world.manifest.dataDirPath, mesh,
                                                  meshError, &world.bsaArchives, &world.ba2Archives)) {
                        std::fprintf(stderr, "openck_engine: LOD mesh upload failed for tile (%d,%d): %s\n",
                                     world.lodTerrainTiles[i].gridX, world.lodTerrainTiles[i].gridY,
                                     meshError.c_str());
                        meshes.clear();
                        return false;
                    }
                    it = meshCache.emplace(newKeys[meshIndex], std::move(mesh)).first;
                }
                meshes[meshIndex] = it->second;
            }
            std::printf("mesh cache: uploaded=%zu removed=%zu resident=%zu\n", plan.uploadIndices.size(),
                        plan.removedKeys.size(), meshCache.size());
            cachedKeys = std::move(newKeys);

            const auto tCharStart = std::chrono::steady_clock::now();
            const double meshesMs = std::chrono::duration<double, std::milli>(tCharStart - tMeshStart).count();
            // Assembled character skinned meshes (multi-texture, incremental cache).
            std::vector<std::string> newCharacterKeys;
            newCharacterKeys.reserve(world.characterModels.size());
            for (const openck::CharacterModel &model : world.characterModels)
                newCharacterKeys.push_back(model.key);
            const openck::MeshCachePlan charPlan = openck::PlanMeshCacheUpdate(cachedCharacterKeys, newCharacterKeys);
            for (const std::string &removed : charPlan.removedKeys) {
                auto it = characterMeshCache.find(removed);
                if (it != characterMeshCache.end()) {
                    renderer.DestroyMesh(it->second);
                    characterMeshCache.erase(it);
                }
            }
            characterMeshes.resize(world.characterModels.size());
            characterBaseSkinned.resize(world.characterModels.size());
            for (size_t i = 0; i < world.characterModels.size(); ++i) {
                const openck::CharacterModel &model = world.characterModels[i];
                std::vector<openck::SkinnedVertex> skinnedVertices;
                skinnedVertices.reserve(model.mesh.vertices.size());
                for (size_t v = 0; v < model.mesh.vertices.size(); ++v) {
                    openck::SkinnedVertex sv;
                    sv.vertex = model.mesh.vertices[v];
                    if (v < model.mesh.vertexSkin.size()) {
                        for (int k = 0; k < 4; ++k) {
                            sv.boneIndices[k] = model.mesh.vertexSkin[v].bone[k];
                            sv.boneWeights[k] = model.mesh.vertexSkin[v].weight[k];
                        }
                    }
                    skinnedVertices.push_back(sv);
                }
                characterBaseSkinned[i] = skinnedVertices;
                auto it = characterMeshCache.find(newCharacterKeys[i]);
                if (it == characterMeshCache.end()) {
                    openck::RenderMesh mesh;
                    if (!renderer.CreateSkinnedModelMesh(skinnedVertices, model.mesh.indices,
                                                         makeCharacterRanges(model), world.manifest.dataDirPath, mesh,
                                                         meshError, &world.bsaArchives, &world.ba2Archives)) {
                        std::fprintf(stderr, "openck_engine: character mesh upload failed for '%s': %s\n",
                                     model.key.c_str(), meshError.c_str());
                        meshes.clear();
                        return false;
                    }
                    it = characterMeshCache.emplace(newCharacterKeys[i], std::move(mesh)).first;
                }
                characterMeshes[i] = it->second;
            }
            std::printf("character mesh cache: uploaded=%zu removed=%zu resident=%zu\n",
                        charPlan.uploadIndices.size(), charPlan.removedKeys.size(), characterMeshCache.size());
            cachedCharacterKeys = std::move(newCharacterKeys);
            renderer.PruneTextures();
            std::printf("texture cache: resident=%zu bytes=%llu evicted=%llu\n", renderer.CachedTextureCount(),
                        static_cast<unsigned long long>(renderer.CachedTextureBytes()),
                        static_cast<unsigned long long>(renderer.EvictedTextureCount()));
            std::printf("texture uploads: compressed=%zu compressed_bytes=%llu\n",
                        renderer.CompressedTextureUploadCount(),
                        static_cast<unsigned long long>(renderer.CompressedTextureBytes()));
            const auto tUploadEnd = std::chrono::steady_clock::now();
            const double charsMs = std::chrono::duration<double, std::milli>(tUploadEnd - tCharStart).count();
            const double totalUploadMs = std::chrono::duration<double, std::milli>(tUploadEnd - tUploadStart).count();
            if (totalUploadMs >= 250.0) {
                std::fprintf(stderr,
                             "openck_engine: upload_timing: prefetch=%.0fms meshes=%.0fms chars=%.0fms total=%.0fms\n",
                             prefetchMs, meshesMs, charsMs, totalUploadMs);
            }
            uploadedRevision = session.WorldRevision();
            return true;
        };

        auto buildSkinnedDraws = [&](float frameDt) {
            std::vector<openck::SkinnedDraw> draws;
            openck::GameWorld &world = session.World();
            for (const openck::GameInstance &inst : world.cell.instances) {
                if (!inst.assembledCharacter || inst.collected || inst.disabled)
                    continue;
                const openck::CharacterInstance *ci = world.FindCharacterForInstance(inst);
                if (ci == nullptr || ci->modelIndex >= characterMeshes.size() ||
                    ci->modelIndex >= world.characterModels.size())
                    continue;
                const openck::RenderMesh &mesh = characterMeshes[ci->modelIndex];
                if (mesh.vao == 0 || !mesh.skinned)
                    continue;
                if (ci->ragdoll && ci->ragdoll->IsValid()) {
                    std::vector<openck::anim::Mat4> palette;
                    ci->ragdoll->GetSkinningMatrices(palette);
                    if (!palette.empty()) {
                        openck::SkinnedDraw draw;
                        draw.mesh = &mesh;
                        draw.bonePalette = std::move(palette);
                        draws.push_back(std::move(draw));
                    }
                    continue;
                }
                std::vector<openck::anim::Mat4> worldMats;
                std::vector<openck::anim::Mat4> palette;
                std::vector<openck::anim::Transform> local;
                const openck::anim::Skeleton *skeleton = nullptr;
                bool ok = false;
                if (ci->anim) {
                    skeleton = &ci->anim->GetSkeleton();
                    ok = ci->anim->SamplePose(local);
                }
                if (!ok || local.empty()) {
                    const openck::CharacterAnimSet *set =
                        world.FindCharacterAnimSet(world.characterModels[ci->modelIndex].skeletonKind);
                    if (set == nullptr)
                        continue;
                    skeleton = &set->skeleton;
                    local.reserve(set->skeleton.bones.size());
                    for (const openck::anim::Bone &bone : set->skeleton.bones)
                        local.push_back(bone.localBindPose);
                    ok = !local.empty();
                }
                if (ok && skeleton != nullptr) {
                    if (ci->talking)
                        openck::ApplyTalkingPose(*skeleton, local, ci->talkPhase);
                    ok = skeleton->EvaluatePalette(local, worldMats, palette);
                }
                if (!ok || palette.empty())
                    continue;
                const openck::RenderMesh *meshToDraw = &mesh;
                const openck::CharacterModel &characterModel = world.characterModels[ci->modelIndex];
                if (!ci->dead && !characterModel.morphSets.empty() &&
                    ci->modelIndex < characterBaseSkinned.size() &&
                    characterBaseSkinned[ci->modelIndex].size() == characterModel.mesh.vertices.size()) {
                    float talkStart = 0.0f, talkStop = 0.0f, blinkStart = 0.0f, blinkStop = 0.0f;
                    const bool hasTimings =
                        openck::HeadMorphTimings(characterModel, talkStart, talkStop, blinkStart, blinkStop);
                    std::string refKey = ci->refEditorId;
                    for (char &ch : refKey)
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    float headTime = blinkStop;
                    bool wantMorph = false;
                    const bool hasAudioDevice = audioInitialized && audio.HasDevice();
                    const float voiceLoudness = hasAudioDevice ? audio.VoiceLoudness() : 0.0f;
                    const openck::VoiceVisemeState viseme = hasAudioDevice ? audio.VoiceViseme() : openck::VoiceVisemeState{};
                    const bool sayActive = !hasAudioDevice || viseme.valid || voiceLoudness > 0.0005f;
                    if (ci->talking && sayActive && talkStop > talkStart) {
                        float envelope = 0.0f;
                        if (hasAudioDevice && viseme.valid) {
                            envelope = std::clamp(viseme.jaw, 0.0f, 1.0f);
                        } else if (hasAudioDevice) {
                            envelope = std::clamp(voiceLoudness * 2.0f, 0.0f, 1.0f);
                        } else {
                            envelope = 0.25f + 0.25f * std::fabs(std::sin(ci->talkPhase * 0.9f));
                        }
                        headTime = talkStart + (talkStop - talkStart) * envelope;
                        wantMorph = true;
                    } else if (blinkStop > blinkStart) {
                        BlinkState &blink = blinkTimers[refKey];
                        if (blink.timer < -100.0f)
                            blink.timer = -1.2f - 0.37f * static_cast<float>(blinkTimers.size() % 7);
                        if (frameDt > 0.0f)
                            blink.timer += std::min(frameDt, 0.1f);
                        const float blinkDuration = blinkStop - blinkStart;
                        if (blink.timer >= 0.0f && blink.timer <= blinkDuration) {
                            headTime = blinkStart + blink.timer;
                            wantMorph = true;
                        } else if (blink.timer > blinkDuration) {
                            blink.timer = -(1.8f + 0.45f * static_cast<float>(blink.cycles % 4));
                            ++blink.cycles;
                        }
                    }
                    if (wantMorph && hasTimings) {
                        MorphMeshEntry &entry = morphMeshes[refKey];
                        if (entry.mesh.vao == 0 || entry.modelKey != characterModel.key) {
                            if (entry.mesh.vao != 0)
                                renderer.DestroyMesh(entry.mesh);
                            entry = MorphMeshEntry{};
                            std::string morphError;
                            if (renderer.CreateSkinnedModelMesh(
                                    characterBaseSkinned[ci->modelIndex], characterModel.mesh.indices,
                                    makeCharacterRanges(characterModel), world.manifest.dataDirPath, entry.mesh,
                                    morphError, &world.bsaArchives, &world.ba2Archives)) {
                                entry.modelKey = characterModel.key;
                            }
                        }
                        if (entry.mesh.vao != 0) {
                            const bool sameTime =
                                entry.lastHeadTime > -999.0f && std::fabs(entry.lastHeadTime - headTime) < 1.0e-4f;
                            if (sameTime) {
                                if (entry.deformed)
                                    meshToDraw = &entry.mesh;
                            } else {
                                const std::vector<openck::NifVertex> &baseVertices = characterModel.mesh.vertices;
                                std::vector<openck::NifVertex> deformed = baseVertices;
                                if (openck::ApplyCharacterMorphs(characterModel, headTime, deformed) > 0) {
                                    std::vector<openck::SkinnedVertex> morphVerts =
                                        characterBaseSkinned[ci->modelIndex];
                                    for (size_t v = 0; v < morphVerts.size(); ++v)
                                        morphVerts[v].vertex = deformed[v];
                                    if (renderer.UpdateSkinnedMeshVertices(entry.mesh, morphVerts)) {
                                        entry.deformed = true;
                                        meshToDraw = &entry.mesh;
                                    } else {
                                        entry.deformed = false;
                                    }
                                } else {
                                    entry.deformed = false;
                                }
                                entry.lastHeadTime = headTime;
                            }
                        }
                    }
                }
                openck::SkinnedDraw draw;
                draw.mesh = meshToDraw;
                draw.position = {inst.position.x + ci->rootMotionOffset.x, inst.position.y + ci->rootMotionOffset.y,
                                 inst.position.z + ci->rootMotionOffset.z};
                draw.rotation = inst.rotation;
                draw.scale = ci->scale;
                draw.bonePalette = std::move(palette);
                draws.push_back(std::move(draw));
            }
            if (world.playerAvatarEnabled && world.playerAvatarInstance >= 0 &&
                static_cast<size_t>(world.playerAvatarInstance) < world.characterInstances.size()) {
                const openck::CharacterInstance &pa =
                    world.characterInstances[static_cast<size_t>(world.playerAvatarInstance)];
                if (pa.modelIndex < characterMeshes.size() && pa.modelIndex < world.characterModels.size() &&
                    characterMeshes[pa.modelIndex].vao != 0 && characterMeshes[pa.modelIndex].skinned && pa.anim &&
                    !pa.dead) {
                    std::vector<openck::anim::Mat4> worldMats;
                    std::vector<openck::anim::Mat4> palette;
                    if (pa.anim->EvaluatePalette(worldMats, palette) && !palette.empty()) {
                        const openck::CharacterState pst = world.physics.GetCharacterState(world.player);
                        openck::SkinnedDraw draw;
                        draw.mesh = &characterMeshes[pa.modelIndex];
                        draw.position = {pst.position.x + pa.rootMotionOffset.x, pst.position.y + pa.rootMotionOffset.y,
                                         pst.position.z + pa.rootMotionOffset.z};
                        draw.rotation = openck::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, -viewYaw);
                        draw.scale = pa.scale * session.PlayerScale();
                        draw.bonePalette = std::move(palette);
                        draws.push_back(std::move(draw));
                    }
                }
            }
            if (session.IsWerewolf() && werewolfModelIndex >= 0 &&
                werewolfModelIndex < static_cast<int>(characterMeshes.size()) &&
                werewolfModelIndex < static_cast<int>(world.characterModels.size())) {
                const openck::CharacterModel &wolfModel = world.characterModels[static_cast<size_t>(werewolfModelIndex)];
                const openck::RenderMesh &wolfMesh = characterMeshes[static_cast<size_t>(werewolfModelIndex)];
                if (wolfMesh.vao != 0 && wolfMesh.skinned) {
                    if (!werewolfAnim || werewolfAnimKey != wolfModel.key) {
                        werewolfAnim = openck::CreateCharacterAnimator(world, wolfModel);
                        werewolfAnimKey = wolfModel.key;
                        werewolfAttackPulse = 0.0f;
                    }
                    werewolfAttackPulse = std::max(0.0f, werewolfAttackPulse - frameDt);
                    const openck::CharacterState pst = world.physics.GetCharacterState(world.player);
                    const float hSpeed =
                        std::sqrt(pst.velocity.x * pst.velocity.x + pst.velocity.z * pst.velocity.z);
                    std::vector<openck::anim::Mat4> wolfWorld;
                    std::vector<openck::anim::Mat4> wolfPalette;
                    bool wolfOk = false;
                    if (werewolfAnim) {
                        openck::anim::AnimParameters wp;
                        wp.speed = hSpeed;
                        wp.isAttacking = werewolfAttackPulse > 0.0f;
                        if (frameDt > 0.0f)
                            werewolfAnim->Update(frameDt, wp);
                        std::vector<openck::anim::Transform> localPose;
                        if (werewolfAnim->SamplePose(localPose))
                            wolfOk = werewolfAnim->EvaluatePalette(wolfWorld, wolfPalette);
                    }
                    if (!wolfOk) {
                        const openck::CharacterAnimSet *set = world.FindCharacterAnimSet(wolfModel.skeletonKind);
                        if (set != nullptr) {
                            std::vector<openck::anim::Transform> local;
                            local.reserve(set->skeleton.bones.size());
                            for (const openck::anim::Bone &bone : set->skeleton.bones)
                                local.push_back(bone.localBindPose);
                            wolfOk = set->skeleton.EvaluatePalette(local, wolfWorld, wolfPalette);
                        }
                    }
                    if (wolfOk && !wolfPalette.empty()) {
                        const float eyeHeight = (pst.crouching ? 1.0f : 1.5f) * session.PlayerScale();
                        const openck::Vec3 eye{pst.position.x, pst.position.y + eyeHeight, pst.position.z};
                        auto mulQuat = [](const openck::Quat &a, const openck::Quat &b) {
                            return openck::Quat{
                                a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                                a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                                a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
                        };
                        const openck::Quat camRot =
                            mulQuat(openck::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, -viewYaw),
                                    openck::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, viewPitch));
                        openck::SkinnedDraw wolfDraw;
                        wolfDraw.mesh = &wolfMesh;
                        wolfDraw.position = eye;
                        wolfDraw.rotation = camRot;
                        wolfDraw.scale = session.PlayerScale();
                        wolfDraw.viewModel = true;
                        wolfDraw.bonePalette = std::move(wolfPalette);
                        draws.push_back(std::move(wolfDraw));
                    }
                }
            }
            return draws;
        };

        auto cleanup = [&]() {
            destroyMeshes();
            if (audioInitialized) {
                audio.Shutdown();
                audioInitialized = false;
            }
            renderer.Shutdown();
            if (imguiInit) {
                ImGui_ImplOpenGL3_Shutdown();
                ImGui_ImplSDL2_Shutdown();
                ImGui::DestroyContext();
                imguiInit = false;
            }
            if (contextCreated && glContext != nullptr) SDL_GL_DeleteContext(glContext);
            if (windowCreated && window != nullptr) SDL_DestroyWindow(window);
            if (sdlInit) SDL_Quit();
            openck::PhysicsWorld::ShutdownJolt();
        };

        std::string audioStatus;
        audioInitialized = audio.Initialize(&audioStatus);
        if (audioInitialized) audio.SetMasterVolume(1.0f);
        audio.ScanMusicLibrary(session.World().manifest.dataDirPath);
        std::printf("audio: backend=%s music=%s\n", audio.BackendName().c_str(), audio.MusicStatus().c_str());
        std::unordered_map<std::string, openck::AudioEngine::SoundHandle> musicHandles;
        int musicGroup = -1;
        openck::AudioEngine::StreamHandle musicVoice = 0;
        std::string currentMusicPath;
        float musicFade = 1.0f;
        const float musicVolume = 0.42f;
        auto tickMusic = [&](int desired, double deltaSeconds) {
            if (!audioInitialized)
                return;
            const float step = static_cast<float>(std::max(0.0, std::min(deltaSeconds, 0.1))) * 1.6f;
            if (musicVoice != 0 && musicGroup != desired) {
                musicFade = std::max(0.0f, musicFade - step);
                audio.SetStreamVolume(musicVoice, musicVolume * musicFade);
                if (musicFade <= 0.0f) {
                    audio.StopStreaming(musicVoice);
                    musicVoice = 0;
                    currentMusicPath.clear();
                }
                return;
            }
            if (musicVoice == 0) {
                if (musicGroup == desired)
                    return;
                const auto &library = audio.MusicLibraryInfo();
                const std::vector<std::string> &preferred =
                    desired == 1 ? library.battleTracks : library.exploreTracks;
                const std::vector<std::string> &fallback =
                    desired == 1 ? library.exploreTracks : library.battleTracks;
                const std::vector<std::string> &tracks = preferred.empty() ? fallback : preferred;
                musicGroup = desired;
                if (tracks.empty())
                    return;
                const std::string &path = tracks.front();
                auto it = musicHandles.find(path);
                openck::AudioEngine::SoundHandle handle = it != musicHandles.end() ? it->second : 0;
                if (handle == 0) {
                    std::string musicError;
                    handle = audio.LoadSoundFile(path, &musicError);
                    if (handle != 0)
                        musicHandles[path] = handle;
                    else
                        std::printf("audio: music decode failed: %s\n", musicError.c_str());
                }
                if (handle != 0) {
                    currentMusicPath = path;
                    musicFade = 0.02f;
                    musicVoice = audio.PlayStreaming(handle, musicVolume * musicFade, true, true);
                }
                return;
            }
            if (musicFade < 1.0f) {
                musicFade = std::min(1.0f, musicFade + step);
                audio.SetStreamVolume(musicVoice, musicVolume * musicFade);
            }
        };
        tickMusic(0, 0.0);
        std::unordered_map<std::string, openck::AudioEngine::SoundHandle> ambientHandles;
        openck::AudioEngine::StreamHandle ambientVoice = 0;
        std::string ambientPath;
        auto updateAmbient = [&](const openck::RenderEnvironment &env, const openck::CharacterState &st,
                                 bool interior) {
            if (!audioInitialized)
                return;
            const std::string dataDir = session.World().manifest.dataDirPath;
            std::string desired;
            if (!dataDir.empty()) {
                if (interior) {
                    bool nearLight = false;
                    for (const openck::GameInstance &inst : session.World().cell.instances) {
                        if (inst.baseType != "LIGH" || !session.World().IsInActiveCell(inst))
                            continue;
                        const float dx = inst.position.x - st.position.x;
                        const float dy = inst.position.y - st.position.y;
                        const float dz = inst.position.z - st.position.z;
                        if (dx * dx + dy * dy + dz * dz < 36.0f) {
                            nearLight = true;
                            break;
                        }
                    }
                    if (nearLight)
                        desired = dataDir + "/Sound/Fx/bm_large_fire.wav";
                } else if (env.weatherKind == 1 || env.weatherKind == 2) {
                    desired = dataDir + "/Sound/Fx/BMWind.wav";
                } else {
                    desired = dataDir + "/Sound/Fx/bm_wind00.wav";
                }
            }
            if (desired == ambientPath)
                return;
            if (ambientVoice != 0) {
                audio.StopStreaming(ambientVoice);
                ambientVoice = 0;
            }
            ambientPath = desired;
            if (desired.empty())
                return;
            auto it = ambientHandles.find(desired);
            openck::AudioEngine::SoundHandle handle = it != ambientHandles.end() ? it->second : 0;
            if (handle == 0) {
                std::string ambientError;
                handle = audio.LoadSoundFile(desired, &ambientError);
                if (handle != 0)
                    ambientHandles[desired] = handle;
            }
            if (handle != 0)
                ambientVoice = audio.PlayStreaming(handle, interior ? 0.30f : 0.26f, true, true);
        };
        auto triggerNpcVoice = [&](const openck::NpcSnapshot &npc, const std::string &prefix, float volume) {
            if (!audioInitialized)
                return;
            const std::string dataDir = session.World().manifest.dataDirPath;
            if (dataDir.empty())
                return;
            const openck::EsmObject *baseObj = session.World().esm.FindObjectByEditorId(npc.baseEditorId);
            std::string raceLower = baseObj != nullptr ? baseObj->raceEditorId : std::string();
            for (char &ch : raceLower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            char letter = raceLower.empty() ? 'i' : raceLower[0];
            if (raceLower.rfind("dark", 0) == 0)
                letter = 'd';
            else if (raceLower.rfind("wood", 0) == 0)
                letter = 'w';
            else if (raceLower.rfind("high", 0) == 0)
                letter = 'h';
            else if (raceLower.rfind("orc", 0) == 0)
                letter = 'o';
            const std::string gender = baseObj != nullptr && baseObj->female ? "f" : "m";
            const std::string dir = dataDir + "/Sound/Vo/" + std::string(1, letter) + "/" + gender;
            std::error_code dirEc;
            std::vector<std::string> files;
            for (std::filesystem::directory_iterator it(dir, dirEc), end; !dirEc && it != end; it.increment(dirEc)) {
                std::error_code fileEc;
                if (!it->is_regular_file(fileEc))
                    continue;
                const std::string name = it->path().filename().string();
                if (name.rfind(prefix + "_", 0) == 0 && it->path().extension() == ".mp3")
                    files.push_back(it->path().u8string());
            }
            if (files.empty())
                return;
            std::sort(files.begin(), files.end());
            uint32_t hash = 2166136261u;
            for (char ch : npc.refEditorId + prefix) {
                hash ^= static_cast<unsigned char>(ch);
                hash *= 16777619u;
                hash ^= hash >> 13;
            }
            audio.TriggerSfx(files[hash % files.size()], npc.position, volume);
        };
        bool playedSpecificVoice = false;
        auto triggerSfx = [&](const std::string &relative) {
            if (!audioInitialized || session.World().manifest.dataDirPath.empty())
                return false;
            const std::string dataDir = session.World().manifest.dataDirPath;
            std::string lowerRelative = relative;
            for (char &ch : lowerRelative)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (lowerRelative.rfind("sound/vo/", 0) == 0) {
                if (audio.TriggerSfx(dataDir + "/" + relative, {}, 0.9f, true))
                    playedSpecificVoice = true;
                return true;
            }
            if (audio.TriggerSfx(dataDir + "/" + relative))
                return true;
            static const std::pair<const char *, const char *> kVanillaFallbacks[] = {
                {"Sound/OpenCK/UI/Click", "Sound/Fx/menu click.wav"},
                {"Sound/OpenCK/Combat/Cast", "Sound/Fx/sggnmagic.wav"},
                {"Sound/OpenCK/Combat/Hit", "Sound/Fx/body hit.wav"},
                {"Sound/Fx/DOORW1.wav", "Sound/Fx/DOORW1.wav"},
            };
            for (const auto &fallback : kVanillaFallbacks) {
                if (relative == fallback.first)
                    return audio.TriggerSfx(dataDir + "/" + fallback.second);
            }
            return false;
        };

        std::vector<std::string> charRaces;
        for (const openck::EsmObject &obj : session.World().esm.objects) {
            if (obj.editorId.empty())
                continue;
            if (obj.type == "RACE")
                charRaces.push_back(obj.editorId);
        }
        std::sort(charRaces.begin(), charRaces.end());
        charRaces.erase(std::unique(charRaces.begin(), charRaces.end()), charRaces.end());
        int charRaceIndex = 0;
        for (size_t i = 0; i < charRaces.size(); ++i)
            if (charRaces[i] == session.Character().raceId)
                charRaceIndex = static_cast<int>(i);
        bool charFemale = session.Character().female;
        auto currentCharRace = [&]() {
            return charRaces.empty() ? std::string("Imperial") : charRaces[static_cast<size_t>(charRaceIndex)];
        };

        int smokeFrame = 0;
        int smokeStage = 0;
        bool smokeStartOk = false, smokePauseOk = false, smokeResumeOk = false, smokeCharOk = false;
        bool smokeLookOk = false;
        float smokeLookYaw = 0.0f, smokeLookPitch = 0.0f;
        bool smokeShotDone = false;

        do {
            SDL_SetMainReady();
            SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
            // RDP ignores cursor warps while the cursor is hidden; keeping it visible
            // lets SDL's relative-mode edge warping keep turning unlimited over RDP.
            SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_CURSOR_VISIBLE, "1");
            if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
                std::fprintf(stderr, "openck_engine: SDL_Init failed: %s\n", SDL_GetError());
                break;
            }
            sdlInit = true;
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
            SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
            const std::string title = std::string("OpenCK Engine 3.0 - ") +
                                      (session.World().manifest.title.empty() ? session.World().cell.editorId
                                                                              : session.World().manifest.title);
            int winX = SDL_WINDOWPOS_CENTERED;
            int winY = SDL_WINDOWPOS_CENTERED;
            if (cli.displayIndex >= 0 && cli.displayIndex < SDL_GetNumVideoDisplays()) {
                winX = SDL_WINDOWPOS_CENTERED_DISPLAY(cli.displayIndex);
                winY = SDL_WINDOWPOS_CENTERED_DISPLAY(cli.displayIndex);
            } else if (cli.displayIndex >= 0) {
                std::fprintf(stderr, "openck_engine: --display %d out of range (displays=%d), using default\n",
                             cli.displayIndex, SDL_GetNumVideoDisplays());
            }
            window = SDL_CreateWindow(title.c_str(), winX, winY,
                                      session.World().manifest.windowWidth, session.World().manifest.windowHeight,
                                      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                                          (travelBenchmarkCells.empty() ? 0 : SDL_WINDOW_HIDDEN));
            if (window == nullptr) {
                std::fprintf(stderr, "openck_engine: SDL_CreateWindow failed: %s\n", SDL_GetError());
                break;
            }
            windowCreated = true;
            glContext = SDL_GL_CreateContext(window);
            if (glContext == nullptr) {
                std::fprintf(stderr, "openck_engine: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
                break;
            }
            contextCreated = true;
            SDL_GL_MakeCurrent(window, glContext);
            SDL_GL_SetSwapInterval(screenshotPath.empty() ? 1 : 0);

            if (!renderer.Initialize(error)) {
                std::fprintf(stderr, "openck_engine: renderer init failed: %s\n", error.c_str());
                break;
            }
            rendererInit = true;
            openck::CrashHandler::SetContext(gameJson, session.World().cell.editorId, renderer.GlRendererName());
            renderer.SetViewDistanceMeters(viewDistanceMeters);
            {
                std::string shadowError;
                if (!renderer.SetShadowResolution(cli.shadowResolution, &shadowError)) {
                    std::fprintf(stderr, "openck_engine: shadow resolution setup failed: %s\n",
                                 shadowError.c_str());
                    break;
                }
            }

            if (!travelBenchmarkCells.empty()) {
                std::vector<std::string> cells;
                size_t start = 0;
                while (start <= travelBenchmarkCells.size()) {
                    const size_t comma = travelBenchmarkCells.find(',', start);
                    const std::string cell = travelBenchmarkCells.substr(
                        start, comma == std::string::npos ? std::string::npos : comma - start);
                    if (!cell.empty())
                        cells.push_back(cell);
                    if (comma == std::string::npos)
                        break;
                    start = comma + 1;
                }
                if (cells.empty()) {
                    std::fprintf(stderr, "openck_engine: --travel-benchmark needs at least one cell\n");
                    break;
                }
                auto cellMatches = [](const std::string &loaded, const std::string &wanted) {
                    if (loaded.size() != wanted.size())
                        return false;
                    return std::equal(loaded.begin(), loaded.end(), wanted.begin(), [](char a, char b) {
                        return std::tolower(static_cast<unsigned char>(a)) ==
                               std::tolower(static_cast<unsigned char>(b));
                    });
                };
                if (!cellMatches(session.World().cell.editorId, cells.front())) {
                    error.clear();
                    if (!session.Initialize(gameJson, &error, cells.front(), &worldOptions)) {
                        std::fprintf(stderr, "openck_engine: benchmark cell '%s' load failed: %s\n",
                                     cells.front().c_str(), error.c_str());
                        break;
                    }
                }
                bool benchmarkOk = cellMatches(session.World().cell.editorId, cells.front());
                if (!benchmarkOk)
                    std::fprintf(stderr, "openck_engine: benchmark cell '%s' not found (loaded '%s')\n",
                                 cells.front().c_str(), session.World().cell.editorId.c_str());
                if (!benchmarkOk || !rebuildMeshes(error)) {
                    exitCode = 1;
                    break;
                }
                double peakWorkingSetMb = 0.0;
                size_t transitions = 0;
                for (size_t i = 0; i < cells.size(); ++i) {
                    openck::GameWorld &world = session.World();
                    const double ws = WorkingSetMb();
                    peakWorkingSetMb = std::max(peakWorkingSetMb, ws);
                    std::printf("travel-benchmark load[%zu/%zu] cell=%s grid=(%d,%d) streamed_cells=%zu models=%zu "
                                "lod_tiles=%zu textures=%zu texture_bytes=%llu evicted=%llu working_set_mb=%.1f\n",
                                i + 1, cells.size(), world.cell.editorId.c_str(), world.cell.gridX, world.cell.gridY,
                                world.streamedCells.size(), world.models.size(), world.LodTerrainCount(),
                                renderer.CachedTextureCount(),
                                static_cast<unsigned long long>(renderer.CachedTextureBytes()),
                                static_cast<unsigned long long>(renderer.EvictedTextureCount()), ws);
                    std::fflush(stdout);
                    if (i + 1 >= cells.size())
                        break;
                    destroyMeshes();
                    const double unloadedWs = WorkingSetMb();
                    peakWorkingSetMb = std::max(peakWorkingSetMb, unloadedWs);
                    std::printf("travel-benchmark unload[%zu] cell=%s textures=%zu texture_bytes=%llu evicted=%llu "
                                "working_set_mb=%.1f\n",
                                i + 1, world.cell.editorId.c_str(), renderer.CachedTextureCount(),
                                static_cast<unsigned long long>(renderer.CachedTextureBytes()),
                                static_cast<unsigned long long>(renderer.EvictedTextureCount()), unloadedWs);
                    std::fflush(stdout);
                    error.clear();
                    if (!session.Initialize(gameJson, &error, cells[i + 1], &worldOptions)) {
                        std::fprintf(stderr, "openck_engine: benchmark cell '%s' load failed: %s\n",
                                     cells[i + 1].c_str(), error.c_str());
                        benchmarkOk = false;
                        break;
                    }
                    const openck::GameWorld &nextWorld = session.World();
                    const bool matched = cellMatches(nextWorld.cell.editorId, cells[i + 1]);
                    const double loadedWs = WorkingSetMb();
                    peakWorkingSetMb = std::max(peakWorkingSetMb, loadedWs);
                    std::printf("travel-benchmark world[%zu] cell=%s matched=%d models=%zu textures=%zu "
                                "working_set_mb=%.1f\n",
                                i + 2, nextWorld.cell.editorId.c_str(), matched ? 1 : 0, nextWorld.models.size(),
                                renderer.CachedTextureCount(), loadedWs);
                    std::fflush(stdout);
                    if (!matched) {
                        std::fprintf(stderr, "openck_engine: benchmark cell '%s' not found (loaded '%s')\n",
                                     cells[i + 1].c_str(), nextWorld.cell.editorId.c_str());
                        benchmarkOk = false;
                        break;
                    }
                    if (!rebuildMeshes(error)) {
                        benchmarkOk = false;
                        break;
                    }
                    ++transitions;
                }
                std::printf("travel-benchmark summary: cells=%zu transitions=%zu evicted_total=%llu "
                            "peak_working_set_mb=%.1f result=%s\n",
                            cells.size(), transitions,
                            static_cast<unsigned long long>(renderer.EvictedTextureCount()), peakWorkingSetMb,
                            benchmarkOk ? "PASS" : "FAIL");
                std::fflush(stdout);
                exitCode = benchmarkOk ? 0 : 1;
                break;
            }

            if (!rebuildMeshes(error)) break;

            if (cli.settingsSmoke) {
                openck::GameWorld &world = session.World();
                std::string smokeError;
                bool smokeOk = true;
                bool lodChanged = false;
                const size_t lodBefore = world.LodTerrainCount();
                if (openck::SetWorldLodRadius(world, 0, lodChanged, smokeError) && lodChanged) {
                    viewLodRadius = 0;
                    worldOptions.lodRadius = 0;
                    if (!rebuildMeshes(smokeError))
                        smokeOk = false;
                } else {
                    smokeOk = false;
                }
                const size_t lod0 = world.LodTerrainCount();
                lodChanged = false;
                if (smokeOk && openck::SetWorldLodRadius(world, 4, lodChanged, smokeError) && lodChanged) {
                    viewLodRadius = 4;
                    worldOptions.lodRadius = 4;
                    if (!rebuildMeshes(smokeError))
                        smokeOk = false;
                } else {
                    smokeOk = false;
                }
                const size_t lod4 = world.LodTerrainCount();
                renderer.SetViewDistanceMeters(100.0f);
                const float vd100 = renderer.ViewDistanceMeters();
                renderer.SetViewDistanceMeters(400.0f);
                const float vd400 = renderer.ViewDistanceMeters();
                viewDistanceMeters = vd400;
                openck::RenderEnvironment env = session.CurrentEnvironment();
                fogEndScale = 0.5f;
                float fogStart05 = 0.0f, fogEnd05 = 0.0f, fogStart15 = 0.0f, fogEnd15 = 0.0f;
                openck::ApplyViewDistanceFog(env.fogStart, env.fogEnd, fogEndScale, vd100, fogStart05, fogEnd05);
                fogEndScale = 1.5f;
                openck::ApplyViewDistanceFog(env.fogStart, env.fogEnd, fogEndScale, vd400, fogStart15, fogEnd15);
                const bool pass = smokeOk && lodBefore > 0u && lod0 == 0u && lod4 > 0u && vd100 == 100.0f &&
                                  vd400 == 400.0f && fogEnd15 > fogEnd05;
                std::printf("settings-smoke: lod tiles %zu->0->%zu view readback=%.0fm->%.0fm fog_end=%.1fm->%.1fm "
                            "result=%s%s%s\n",
                            lodBefore, lod4, vd100, vd400, fogEnd05, fogEnd15, pass ? "PASS" : "FAIL",
                            smokeError.empty() ? "" : " error=", smokeError.c_str());
                std::fflush(stdout);
                exitCode = pass ? 0 : 1;
                break;
            }

            if (!screenshotPath.empty()) {
                // Settle dynamic pickups then capture a clean frame (no ImGui overlay).
                openck::GameWorld &world = session.World();
                openck::CharacterInput idle;
                for (int i = 0; i < 30; ++i) {
                    if (world.spaceshipActive) {
                        openck::ShipFlightInput idleShip;
                        idleShip.dampeners = true;
                        openck::TickShip(world, idleShip, 0, openck::PhysicsWorld::FixedDeltaSeconds);
                    } else {
                        world.physics.SetCharacterInput(world.player, idle);
                        world.physics.StepFixed();
                    }
                }
                openck::SyncDynamicInstances(world);
                if (!cli.landPlanetTarget.empty() && world.spaceshipActive && !starMap.systems.empty()) {
                    std::string lowTarget = cli.landPlanetTarget;
                    for (char &ch : lowTarget)
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    int landSys = -1, landPlanet = -1;
                    for (size_t si = 0; si < starMap.systems.size() && landSys < 0; ++si) {
                        for (size_t pi = 0; pi < starMap.systems[si].planets.size(); ++pi) {
                            const auto &pl = starMap.systems[si].planets[pi];
                            std::string pn = pl.name, pe = pl.editorId;
                            for (char &ch : pn) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                            for (char &ch : pe) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                            if (pn == lowTarget || pe == lowTarget || pe.find(lowTarget) != std::string::npos) {
                                landSys = static_cast<int>(si);
                                landPlanet = static_cast<int>(pi);
                                break;
                            }
                        }
                    }
                    if (landSys < 0) {
                        std::fprintf(stderr, "openck_engine: --land-test planet '%s' not found\n",
                                     cli.landPlanetTarget.c_str());
                        exitCode = 1;
                        break;
                    }
                    openck::ApplySystemOrbitVisuals(world.shipRuntime, starMap, landSys, landPlanet);
                    const float gPre = world.physics.Gravity();
                    std::string lErr;
                    if (!doLandOnPlanet(landSys, landPlanet, lErr)) {
                        std::fprintf(stderr, "openck_engine: --land-test '%s' failed: %s\n",
                                     cli.landPlanetTarget.c_str(), lErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    std::string meshErr;
                    if (!rebuildMeshes(meshErr)) {
                        std::fprintf(stderr, "openck_engine: --land-test rebuildMeshes failed: %s\n",
                                     meshErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    openck::GameWorld &lw = session.World();
                    const openck::CharacterState lSt = lw.physics.GetCharacterState(lw.player);
                    const auto &pl = starMap.systems[size_t(landSys)].planets[size_t(landPlanet)];
                    std::printf("ship-land: planet=%s cell=%s gravity=%.2f->%.4f (%.2fg) instances=%zu pos=(%.2f,%.2f,%.2f)\n",
                                pl.name.c_str(), lw.cell.editorId.c_str(), gPre, lw.physics.Gravity(),
                                pl.surfaceGravityG, lw.cell.instances.size(), lSt.position.x, lSt.position.y,
                                lSt.position.z);
                    int dw = 0, dh = 0;
                    SDL_GL_GetDrawableSize(window, &dw, &dh);
                    openck::RenderCamera lCam;
                    lCam.eye = {lSt.position.x, lSt.position.y + 1.6f * session.PlayerScale(), lSt.position.z};
                    lCam.yaw = 0.0f;
                    lCam.pitch = -0.05f;
                    lCam.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                    openck::RenderEnvironment lEnv = session.CurrentEnvironment();
                    renderer.RenderFrame(lw, meshes, lCam, dw, dh, {}, &lEnv);
                    glFinish();
                    std::vector<unsigned char> pixels(size_t(dw) * size_t(dh) * 4u);
                    glPixelStorei(GL_PACK_ALIGNMENT, 1);
                    glReadBuffer(GL_BACK);
                    glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    size_t lLit = 0;
                    WriteScreenshotPpm(screenshotPath, dw, dh, pixels, lLit, lErr);
                    std::printf("openck_engine %s land screenshot: %s (%dx%d, lit=%zu)\n", kEngineVersion,
                                screenshotPath.c_str(), dw, dh, lLit);
                    if (!doUndockBackToShip(lErr)) {
                        std::fprintf(stderr, "openck_engine: --land-test takeoff failed: %s\n", lErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    openck::GameWorld &tw = session.World();
                    std::printf("ship-takeoff: active=%d gravity=%.2f planet=%s\n",
                                tw.spaceshipActive ? 1 : 0, tw.physics.Gravity(),
                                tw.shipRuntime.currentPlanetName.c_str());
                    std::fflush(stdout);
                    exitCode = 0;
                    break;
                }
                if (cli.shipDockTest && world.spaceshipActive) {
                    openck::ShipRuntime &rt = world.shipRuntime;
                    rt.thirdPerson = true;
                    rt.piloting = true;
                    std::string dockErr;
                    const int nearIdx = openck::FindNearestDockingTarget(rt, 180.0f);
                    if (nearIdx < 0 || !openck::DockShipToTarget(world, nearIdx, &dockErr)) {
                        std::fprintf(stderr, "openck_engine: --dock-test dock failed: %s\n",
                                     nearIdx < 0 ? "no docking target within 180m" : dockErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    std::printf("ship-dock: target=%s ext=0x%08x int=0x%08x docked=%d shipPos=(%.2f,%.2f,%.2f)\n",
                                rt.dockedTargetName.c_str(),
                                rt.dockingTargets[static_cast<size_t>(nearIdx)].exteriorCellFormId,
                                rt.dockedInteriorCellId, rt.docked ? 1 : 0, rt.flight.position.x,
                                rt.flight.position.y, rt.flight.position.z);
                    std::fflush(stdout);
                } else if (cli.shipCombat && world.spaceshipActive) {
                    openck::ShipRuntime &rt = world.shipRuntime;
                    rt.thirdPerson = true;
                    rt.piloting = true;
                    const float dt = openck::PhysicsWorld::FixedDeltaSeconds;
                    for (int i = 0; i < 80; ++i) {
                        openck::ShipFlightInput fly;
                        fly.forward = 0.7f;
                        fly.yaw = 0.14f;
                        fly.dampeners = true;
                        int mask = (i == 66 || i == 72 || i == 78) ? 7 : ((i > 60 && (i % 6) == 0) ? 1 : 0);
                        openck::TickShip(world, fly, mask, dt);
                    }
                    std::printf("ship-combat: enemies=%zu hits=%d kills=%d damage=%.0f playerHull=%.0f/%.0f "
                                "playerShield=%.0f/%.0f bolts=%zu\n",
                                rt.enemies.size(), rt.hits, rt.enemyKills, rt.damageDealt, rt.hull,
                                world.spaceship.stats.hullHealth, rt.shield,
                                world.spaceship.stats.shieldCapacity, rt.bolts.size());
                    for (size_t ei = 0; ei < rt.enemies.size(); ++ei) {
                        const openck::ShipEnemy &en = rt.enemies[ei];
                        std::printf("ship-enemy[%zu]: formId=0x%08x name=%s hull=%.0f/%.0f shield=%.0f/%.0f "
                                    "pos=(%.1f,%.1f,%.1f) cssd=[%.0f,%.0f,%.0f] alive=%d\n",
                                    ei, en.blueprint.templateFormId, en.label.c_str(), en.hull,
                                    en.blueprint.stats.hullHealth, en.shield, en.blueprint.stats.shieldCapacity,
                                    en.flight.position.x, en.flight.position.y, en.flight.position.z,
                                    en.blueprint.aiEngageMinRange, en.blueprint.aiEngageOptRange,
                                    en.blueprint.aiEngageMaxRange, en.alive ? 1 : 0);
                    }
                    std::fflush(stdout);
                } else if (cli.shipFire && world.spaceshipActive) {
                    openck::ShipRuntime &rt = world.shipRuntime;
                    rt.thirdPerson = true;
                    rt.piloting = true;
                    const float dt = openck::PhysicsWorld::FixedDeltaSeconds;
                    const openck::Vec3 startPos = rt.flight.position;
                    openck::ShipFlightInput thrustIn;
                    thrustIn.forward = 1.0f;
                    thrustIn.dampeners = true;
                    for (int i = 0; i < 36; ++i)
                        openck::TickShip(world, thrustIn, 0, dt);
                    const openck::Vec3 thrustPos = rt.flight.position;
                    const openck::Vec3 thrustVel = rt.flight.velocity;
                    openck::ShipFlightInput coastIn;
                    coastIn.dampeners = true;
                    for (int i = 0; i < 60; ++i) {
                        int mask = 0;
                        if (i == 49)
                            mask |= 7; // laser + ballistic beams + missile
                        if (i == 54)
                            mask |= 1; // laser beam
                        if (i == 59)
                            mask |= 1; // laser beam
                        openck::TickShip(world, coastIn, mask, dt);
                    }
                    // Exercise incoming shield hit so HUD shows active regen wait & subsystem status.
                    openck::ApplyShipDamage(rt, world.spaceship.stats, 160.0f, 160.0f, openck::kSubEngine);
                    std::printf("ship-telemetry: start=(%.2f,%.2f,%.2f) after_thrust=(%.2f,%.2f,%.2f) "
                                "vel=(%.2f,%.2f,%.2f) final=(%.2f,%.2f,%.2f) speed=%.2f\n",
                                startPos.x, startPos.y, startPos.z, thrustPos.x, thrustPos.y, thrustPos.z,
                                thrustVel.x, thrustVel.y, thrustVel.z, rt.flight.position.x,
                                rt.flight.position.y, rt.flight.position.z,
                                std::sqrt(rt.flight.velocity.x * rt.flight.velocity.x +
                                          rt.flight.velocity.y * rt.flight.velocity.y +
                                          rt.flight.velocity.z * rt.flight.velocity.z));
                    std::printf("ship-power: free=%d/%d hull=%.0f/%.0f shield=%.0f/%.0f regenDelay=%.1f "
                                "pips=[%d,%d,%d,%d,%d,%d]\n",
                                openck::AvailablePowerPips(rt.power, rt.subsystems),
                                openck::EffectiveReactorCapacity(rt.power, rt.subsystems), rt.hull,
                                world.spaceship.stats.hullHealth, rt.shield,
                                world.spaceship.stats.shieldCapacity, rt.shieldRegenDelay, rt.power.pips[0],
                                rt.power.pips[1], rt.power.pips[2], rt.power.pips[3], rt.power.pips[4],
                                rt.power.pips[5]);
                    std::printf("ship-weapons: hits=%d damage=%.0f bolts=%zu impacts=%zu ammo=[%d,%d,%d]\n", rt.hits,
                                rt.damageDealt, rt.bolts.size(), rt.impacts.size(), rt.weapons.ammo[0],
                                rt.weapons.ammo[1], rt.weapons.ammo[2]);
                    for (size_t ti = 0; ti < rt.targets.size(); ++ti)
                        std::printf("ship-target[%zu]: pos=(%.1f,%.1f,%.1f) health=%.0f/%.0f alive=%d\n", ti,
                                    rt.targets[ti].position.x, rt.targets[ti].position.y,
                                    rt.targets[ti].position.z, rt.targets[ti].health, rt.targets[ti].maxHealth,
                                    rt.targets[ti].alive ? 1 : 0);
                }
                const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                int dw = 0, dh = 0;
                SDL_GL_GetDrawableSize(window, &dw, &dh);
                openck::RenderCamera camera;
                camera.eye = {st.position.x, st.position.y + 1.5f * session.PlayerScale(), st.position.z};
                const bool explicitCamera = cli.hasYaw || cli.hasPitch || cli.shipTest;
                camera.yaw = cli.hasYaw ? cli.yaw
                                        : (world.hasDefaultYaw ? world.defaultYaw : session.PlayerYaw());
                camera.pitch = cli.hasPitch ? cli.pitch : -0.04f;
                if (cli.shipTest) {
                    openck::Vec3 eye{}, target{};
                    if (world.spaceshipActive &&
                        (cli.shipFire || cli.shipCombat || cli.shipDockTest || !cli.gravJumpTarget.empty())) {
                        const openck::ShipRuntime &rt = world.shipRuntime;
                        openck::Quat wr;
                        if (cli.shipDockTest) {
                            world.physics.LocalToWorld(rt.body, {24.0f, 16.0f, 22.0f}, openck::Quat{}, eye, wr);
                            world.physics.LocalToWorld(rt.body, {0.0f, 5.0f, -14.0f}, openck::Quat{}, target, wr);
                        } else if (cli.shipCombat) {
                            world.physics.LocalToWorld(rt.body, {14.0f, 14.0f, 38.0f}, openck::Quat{}, eye, wr);
                            world.physics.LocalToWorld(rt.body, {0.0f, 2.0f, -82.0f}, openck::Quat{}, target, wr);
                        } else if (cli.shipFire) {
                            world.physics.LocalToWorld(rt.body, {42.0f, 10.0f, -2.0f}, openck::Quat{}, eye, wr);
                            world.physics.LocalToWorld(rt.body, {0.0f, 1.0f, -18.0f}, openck::Quat{}, target, wr);
                        } else {
                            world.physics.LocalToWorld(rt.body, {10.0f, 7.5f, 34.0f}, openck::Quat{}, eye, wr);
                            world.physics.LocalToWorld(rt.body, {-4.0f, 0.0f, -16.0f}, openck::Quat{}, target, wr);
                        }
                    } else if (world.spaceshipActive && cli.shipView != 0) {
                        // Cockpit interior view: stand behind the pilot seat looking forward at the chair.
                        const openck::ShipRuntime &rt = world.shipRuntime;
                        eye = {rt.seatLocal.x, rt.seatLocal.y + 1.45f, rt.seatLocal.z + 4.2f};
                        target = {rt.seatLocal.x, rt.seatLocal.y + 0.85f, rt.seatLocal.z - 0.2f};
                    } else {
                        eye = {20.0f, 9.0f, 24.0f};
                        target = {0.0f, 0.0f, 0.0f};
                    }
                    camera.eye = eye;
                    const openck::Vec3 dir{target.x - eye.x, target.y - eye.y, target.z - eye.z};
                    camera.yaw = std::atan2(dir.x, -dir.z);
                    camera.pitch = std::atan2(dir.y, std::sqrt(dir.x * dir.x + dir.z * dir.z));
                    if (world.spaceshipActive && cli.shipView != 0 && !cli.shipFire) {
                        // Use the seated camera pitch floor so the cockpit chair horizon is centered.
                        camera.pitch = std::max(-0.35f, std::min(0.35f, camera.pitch));
                    }
                }
                // Frame an assembled character with a clear line of sight so the screenshot shows real bodies.
                std::vector<const openck::GameInstance *> characterInstances;
                if (!explicitCamera) {
                    for (const openck::GameInstance &inst : world.cell.instances) {
                        if (inst.assembledCharacter && !inst.collected && world.IsInActiveCell(inst))
                            characterInstances.push_back(&inst);
                    }
                }
                std::sort(characterInstances.begin(), characterInstances.end(),
                          [&](const openck::GameInstance *a, const openck::GameInstance *b) {
                              const float adx = a->position.x - st.position.x, adz = a->position.z - st.position.z;
                              const float bdx = b->position.x - st.position.x, bdz = b->position.z - st.position.z;
                              return adx * adx + adz * adz < bdx * bdx + bdz * bdz;
                          });
                bool cameraSet = false;
                for (const openck::GameInstance *inst : characterInstances) {
                    const openck::Vec3 target{inst->position.x, inst->position.y + 0.8f, inst->position.z};
                    const float baseAngle = std::atan2(st.position.x - inst->position.x,
                                                       st.position.z - inst->position.z);
                    for (float radius : {2.6f, 3.2f, 3.8f}) {
                        for (int step = 0; step < 8 && !cameraSet; ++step) {
                            const int dirIndex = (step % 2 == 0) ? (step / 2) : -((step + 1) / 2);
                            const float angle = baseAngle + float(dirIndex) * (3.14159265f / 4.0f);
                            const openck::Vec3 eye{inst->position.x + std::sin(angle) * radius,
                                                   inst->position.y + 0.95f,
                                                   inst->position.z + std::cos(angle) * radius};
                            const openck::Vec3 toEye{eye.x - target.x, eye.y - target.y, eye.z - target.z};
                            const openck::RayHit hit = world.physics.CastRay(target, toEye, inst->body);
                            if (hit.hit && hit.fraction < 0.96f)
                                continue;
                            camera.eye = eye;
                            const openck::Vec3 dir{target.x - eye.x, target.y - eye.y, target.z - eye.z};
                            camera.yaw = std::atan2(dir.x, -dir.z);
                            camera.pitch = std::atan2(dir.y, std::sqrt(dir.x * dir.x + dir.z * dir.z));
                            cameraSet = true;
                            break;
                        }
                        if (cameraSet)
                            break;
                    }
                    if (cameraSet)
                        break;
                }
                camera.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                const std::vector<openck::SkinnedDraw> skinnedDraws = buildSkinnedDraws(0.0f);
                if (world.spaceshipActive && !cli.gravJumpTarget.empty() && !starMap.systems.empty()) {
                    openck::ShipRuntime &rt = world.shipRuntime;
                    rt.thirdPerson = true;
                    rt.piloting = true;
                    const int dstSys = starMap.FindSystem(cli.gravJumpTarget);
                    const std::string preSys = rt.currentSystemName;
                    const float preFuel = rt.remainingFuel;
                    const auto preSun = rt.spaceSunColor;
                    std::string jumpErr;
                    if (dstSys < 0 ||
                        !openck::StartGravJump(rt, starMap, dstSys, 0, world.spaceship.stats, rt.gravPowerPips,
                                               &jumpErr)) {
                        std::fprintf(stderr, "openck_engine: --grav-jump '%s' failed: %s\n",
                                     cli.gravJumpTarget.c_str(),
                                     dstSys < 0 ? "system not found" : jumpErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    const float dt = openck::PhysicsWorld::FixedDeltaSeconds;
                    std::string arrived;
                    for (int step = 0; step < 600 && rt.gravJumping; ++step) {
                        openck::TickShip(world, openck::ShipFlightInput{}, 0, dt);
                        openck::StepGravJump(rt, starMap, dt, &arrived);
                    }
                    for (int step = 0; step < 12; ++step)
                        openck::StepGravJump(rt, starMap, dt, nullptr);
                    std::printf("grav-jump-telemetry: from=%s to=%s planet=%s fuel=%.2f->%.2f "
                                "jumps=%d sun=(%.2f,%.2f,%.2f)->(%.2f,%.2f,%.2f) warp=%.2f\n",
                                preSys.c_str(), rt.currentSystemName.c_str(), rt.currentPlanetName.c_str(),
                                preFuel, rt.remainingFuel, rt.gravJumpCount, preSun[0], preSun[1], preSun[2],
                                rt.spaceSunColor[0], rt.spaceSunColor[1], rt.spaceSunColor[2],
                                rt.gravWarpEffect);
                    std::fflush(stdout);
                }
                openck::RenderEnvironment screenshotEnvironment = session.CurrentEnvironment();
                if (cli.shipTest)
                    ConfigureShipEnvironment(screenshotEnvironment, cli.shipView != 0,
                                             world.spaceshipActive ? &world.shipRuntime : nullptr);
                // Static exterior hero shot: hide the firing-range targets for a clean ship view
                // (they stay live for interactive --ship-test and --ship-fire).
                if (world.spaceshipActive && cli.shipTest && !cli.shipFire && cli.shipView == 0) {
                    for (const openck::ShipTarget &t : world.shipRuntime.targets) {
                        if (t.instanceIndex >= 0 &&
                            static_cast<size_t>(t.instanceIndex) < world.cell.instances.size())
                            world.cell.instances[static_cast<size_t>(t.instanceIndex)].disabled = true;
                    }
                }
                openck::ApplyViewDistanceFog(screenshotEnvironment.fogStart, screenshotEnvironment.fogEnd,
                                             fogEndScale, viewDistanceMeters, screenshotEnvironment.fogStart,
                                             screenshotEnvironment.fogEnd);
                std::vector<openck::RenderVfxParticle> shipVfx;
                if (world.spaceshipActive && (cli.shipFire || cli.shipCombat))
                    CollectShipVfxParticles(world.shipRuntime, shipVfx);
                if (world.particles.EmitterCount() > 0) {
                    // Pre-warm authored emitters so the still frame shows steady-state particles.
                    for (int warm = 0; warm < 90; ++warm)
                        world.particles.Step(1.0f / 60.0f, {0.0f, world.gravity, 0.0f});
                    AppendParticleRuntimeVfx(world.particles, shipVfx);
                }
                renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &screenshotEnvironment, 0.0f,
                                     shipVfx);
                glFinish();
                const Uint64 benchFreq = SDL_GetPerformanceFrequency();
                const Uint64 benchStart = SDL_GetPerformanceCounter();
                constexpr int kBenchFrames = 30;
                for (int i = 0; i < kBenchFrames; ++i)
                    renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &screenshotEnvironment);
                glFinish();
                const Uint64 benchEnd = SDL_GetPerformanceCounter();
                const double avgFrameMs = double(benchEnd - benchStart) * 1000.0 /
                                          double(benchFreq ? benchFreq : 1) / double(kBenchFrames);
                renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &screenshotEnvironment, 0.0f,
                                     shipVfx);
                glFinish();
                if (world.spaceshipActive &&
                    (cli.shipFire || cli.shipCombat || cli.shipDockTest || !cli.gravJumpTarget.empty())) {
                    if (!imguiInit) {
                        IMGUI_CHECKVERSION();
                        ImGui::CreateContext();
                        ImGui::StyleColorsDark();
                        ImGui_ImplSDL2_InitForOpenGL(window, glContext);
                        ImGui_ImplOpenGL3_Init("#version 330 core");
                        imguiInit = true;
                    }
                    ImGui_ImplOpenGL3_NewFrame();
                    ImGui_ImplSDL2_NewFrame();
                    ImGui::NewFrame();
                    DrawShipHud(world);
                    ImGui::Render();
                    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                    glFinish();
                }
                std::vector<unsigned char> pixels(size_t(dw) * size_t(dh) * 4u);
                glPixelStorei(GL_PACK_ALIGNMENT, 1);
                glReadBuffer(GL_BACK);
                glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                size_t litPixels = 0;
                if (!WriteScreenshotPpm(screenshotPath, dw, dh, pixels, litPixels, error)) {
                    std::fprintf(stderr, "openck_engine: %s\n", error.c_str());
                    break;
                }
                PrintWorldSummary(world);
                std::printf("verify: character=(%.3f, %.3f, %.3f) grounded=%d\n", st.position.x, st.position.y,
                            st.position.z, st.onGround ? 1 : 0);
                std::printf("openck_engine %s screenshot: %s (%dx%d, gl=%s, renderer=%s)\n", kEngineVersion,
                            screenshotPath.c_str(), dw, dh, renderer.GlVersion().c_str(),
                            renderer.GlRendererName().c_str());
                std::printf("screenshot lit pixels: %zu / %d\n", litPixels, dw * dh);
                std::printf("render: avg_ms_per_frame=%.2f (%.1f fps over %d frames)\n", avgFrameMs,
                            1000.0 / std::max(avgFrameMs, 0.001), kBenchFrames);
                std::printf("memory: working_set_mb=%.1f\n", WorkingSetMb());
                if (cli.shipDockTest) {
                    std::string bErr;
                    if (!doBoardDockedTarget(bErr)) {
                        std::fprintf(stderr, "openck_engine: --dock-test board failed: %s\n", bErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    std::string meshErr;
                    if (!rebuildMeshes(meshErr)) {
                        std::fprintf(stderr, "openck_engine: boarded rebuildMeshes failed: %s\n", meshErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    openck::GameWorld &bw = session.World();
                    const openck::CharacterState bSt = bw.physics.GetCharacterState(bw.player);
                    openck::RenderCamera bCam;
                    bCam.eye = {bSt.position.x, bSt.position.y + 1.6f, bSt.position.z};
                    bCam.yaw = 0.0f;
                    bCam.pitch = -0.05f;
                    bCam.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                    openck::RenderEnvironment bEnv = session.CurrentEnvironment();
                    renderer.RenderFrame(bw, meshes, bCam, dw, dh, {}, &bEnv);
                    glFinish();
                    glReadPixels(0, 0, dw, dh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    const std::string boardPath =
                        screenshotPath.size() > 4 && screenshotPath.substr(screenshotPath.size() - 4) == ".ppm"
                            ? screenshotPath.substr(0, screenshotPath.size() - 4) + "_boarded.ppm"
                            : screenshotPath + "_boarded.ppm";
                    size_t bLit = 0;
                    WriteScreenshotPpm(boardPath, dw, dh, pixels, bLit, bErr);
                    std::printf("ship-board: cell=%s instances=%zu spawn=(%.2f,%.2f,%.2f) lit=%zu shot=%s\n",
                                bw.cell.editorId.c_str(), bw.cell.instances.size(), bSt.position.x,
                                bSt.position.y, bSt.position.z, bLit, boardPath.c_str());
                    if (!doUndockBackToShip(bErr)) {
                        std::fprintf(stderr, "openck_engine: --dock-test undock failed: %s\n", bErr.c_str());
                        exitCode = 1;
                        break;
                    }
                    openck::GameWorld &uw = session.World();
                    std::printf("ship-undock: active=%d docked=%d shipPos=(%.2f,%.2f,%.2f)\n",
                                uw.spaceshipActive ? 1 : 0, uw.shipRuntime.docked ? 1 : 0,
                                uw.shipRuntime.flight.position.x, uw.shipRuntime.flight.position.y,
                                uw.shipRuntime.flight.position.z);
                    std::fflush(stdout);
                }
                exitCode = 0;
                break;
            }

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::StyleColorsDark();
            {
                // M43: Stylized dark-glass RPG (antique gold) vs Shooter/Hybrid (tactical cyan) shell theme.
                ImGuiStyle &st = ImGui::GetStyle();
                st.WindowRounding = 6.0f;
                st.ChildRounding = 5.0f;
                st.FrameRounding = 4.0f;
                st.GrabRounding = 4.0f;
                st.ScrollbarRounding = 4.0f;
                st.WindowBorderSize = 1.0f;
                st.FrameBorderSize = 1.0f;
                st.WindowPadding = ImVec2(11.0f, 9.0f);
                st.ItemSpacing = ImVec2(8.0f, 6.0f);

                const bool isShooter = (session.Genre() != openck::GenreMode::Rpg);
                const ImVec4 accent = isShooter ? ImVec4(0.18f, 0.80f, 0.96f, 1.00f)
                                                : ImVec4(0.84f, 0.68f, 0.30f, 1.00f);
                const ImVec4 accentDim = isShooter ? ImVec4(0.12f, 0.45f, 0.58f, 0.72f)
                                                   : ImVec4(0.48f, 0.38f, 0.16f, 0.72f);
                st.Colors[ImGuiCol_WindowBg] = isShooter ? ImVec4(0.06f, 0.09f, 0.13f, 0.86f)
                                                         : ImVec4(0.08f, 0.07f, 0.07f, 0.86f);
                st.Colors[ImGuiCol_Border] = accentDim;
                st.Colors[ImGuiCol_TitleBg] = isShooter ? ImVec4(0.07f, 0.12f, 0.18f, 0.95f)
                                                        : ImVec4(0.12f, 0.10f, 0.08f, 0.95f);
                st.Colors[ImGuiCol_TitleBgActive] = isShooter ? ImVec4(0.10f, 0.24f, 0.34f, 0.96f)
                                                              : ImVec4(0.26f, 0.20f, 0.10f, 0.96f);
                st.Colors[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.14f, 0.17f, 0.85f);
                st.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.22f, 0.27f, 0.92f);
                st.Colors[ImGuiCol_Button] = accentDim;
                st.Colors[ImGuiCol_ButtonHovered] = accent;
                st.Colors[ImGuiCol_ButtonActive] = accent;
                st.Colors[ImGuiCol_Header] = accentDim;
                st.Colors[ImGuiCol_HeaderHovered] = accent;
                st.Colors[ImGuiCol_Separator] = accentDim;
            }
            ImGui_ImplSDL2_InitForOpenGL(window, glContext);
            ImGui_ImplOpenGL3_Init("#version 330 core");
            imguiInit = true;
            SDL_SetRelativeMouseMode(SDL_FALSE);

            const openck::GameWorld &startupWorld = session.World();
            std::printf("openck_engine %s: cell '%s' (%s), refs=%zu, models=%zu, jolt static=%zu dynamic=%zu\n",
                        kEngineVersion, startupWorld.cell.editorId.c_str(), startupWorld.cell.name.c_str(),
                        startupWorld.resolvedRefCount, startupWorld.models.size(), startupWorld.staticBodies,
                        startupWorld.dynamicBodies);
            std::printf("GL_VERSION=%s GL_RENDERER=%s\n", renderer.GlVersion().c_str(),
                        renderer.GlRendererName().c_str());

            enum class UiState { Title, Playing, Paused };
            UiState uiState = cli.playInEditor ? UiState::Playing : UiState::Title;
            float yaw = session.PlayerYaw();
            float pitch = session.PlayerPitch();
            float sensitivity = 1.0f;
            float volume = 1.0f;
            bool fullscreen = false;
            bool running = true;
            bool jumpQueued = false;
            bool showJournal = false;
            bool showMap = false;
            bool showCharacter = false;
            bool showInventory = false;
            bool showBarterWindow = false;
            bool showTravelWindow = false;
            bool showRestWindow = false;
            bool relativeMouse = false;
            bool mouseCaptureRequested = false;
            bool mouseLookFallback = false;
            int fallbackPrevX = 0, fallbackPrevY = 0;
            bool screenshotRequested = false;
            int screenshotSerial = 0;
            bool windowFocused = true;
            double accumulator = 0.0;
            int shipFireMask = 0;
            float shipYawLast = 0.0f;
            float shipPitchLast = 0.0f;
            openck::Vec3 chaseEye{};
            bool chaseInit = false;
            openck::Vec3 lastFootPos{};
            float footstepDistance = 0.0f;
            bool footstepLeft = false;
            Uint64 freq = SDL_GetPerformanceFrequency();
            Uint64 prevCounter = SDL_GetPerformanceCounter();
            double elapsedTime = 0.0;
            double nextAudioRetryTime = 4.0;
            unsigned long long frames = 0;
            double fpsTimer = 0.0;
            int fpsValue = 0;
            bool wasTalking = false;
            double nextIdleVoiceTime = 3.0;
            struct ActiveVfx {
                openck::VfxEvent event;
                double startTime = 0.0;
            };
            std::vector<ActiveVfx> activeVfx;
            char customSpellName[64] = "Custom Spell";
            int spellEffectA = openck::RpgEffect::FireDamage;
            int spellEffectB = -1;
            int spellMagnitude = 0;
            int spellDuration = 0;
            std::string enchantTargetId;
            std::string enchantGemId;
            int enchantEffect = openck::RpgEffect::FireDamage;
            int enchantMagnitude = 1;
            int enchantDuration = 1;
            char inventoryFilter[64] = "";
            char containerFilter[64] = "";
            char barterFilter[64] = "";
            int inventorySortMode = 0;
            int containerSortMode = 0;
            int barterSortMode = 0;
            char joinFactionId[64] = "";

            auto uiBlocksCapture = [&]() {
                return uiState != UiState::Playing || !windowFocused || session.Dialogue().active ||
                       session.OpenContainer().active || showJournal || showMap || showCharacter || showInventory ||
                       showBarterWindow || showTravelWindow || showRestWindow || session.MessageBoxOpen() ||
                       session.ActiveChargenMenu() != openck::ChargenMenu::None ||
                       !session.PlayerLookingEnabled() ||
                       (imguiInit && ImGui::GetIO().WantCaptureMouse);
            };
            auto setMouseCapture = [&](bool want) {
                if (want == mouseCaptureRequested)
                    return;
                mouseCaptureRequested = want;
                mouseLookFallback = false;
                if (!want) {
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                    relativeMouse = false;
                    return;
                }
                relativeMouse = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;
                if (!relativeMouse) {
                    // Fallback for platforms that refuse relative mode: poll the global
                    // cursor, recenter near the window edge, and ignore warp-sized jumps.
                    mouseLookFallback = true;
                    SDL_GetGlobalMouseState(&fallbackPrevX, &fallbackPrevY);
                }
                std::printf("mouse capture: mode=%s\n", relativeMouse ? "relative" : "poll");
                std::fflush(stdout);
            };
            if (uiState == UiState::Playing && !uiBlocksCapture())
                setMouseCapture(true);

            auto loadGameFromPath = [&](const std::string &path, bool enterPlaying) -> bool {
                std::string loadError;
                if (!session.Load(path, &loadError)) {
                    session.ShowMessage("Load failed: " + loadError);
                    return false;
                }
                std::string meshError;
                if (uploadedRevision != session.WorldRevision() && !rebuildMeshes(meshError)) {
                    session.ShowMessage("Load mesh error: " + meshError);
                    return false;
                }
                yaw = session.PlayerYaw();
                pitch = session.PlayerPitch();
                jumpQueued = false;
                accumulator = 0.0;
                prevCounter = SDL_GetPerformanceCounter();
                showTravelWindow = false;
                showBarterWindow = false;
                showRestWindow = false;
                for (size_t i = 0; i < charRaces.size(); ++i) {
                    if (charRaces[i] == session.Character().raceId)
                        charRaceIndex = static_cast<int>(i);
                }
                charFemale = session.Character().female;
                if (enterPlaying) {
                    uiState = UiState::Playing;
                    if (!uiBlocksCapture())
                        setMouseCapture(true);
                }
                session.ShowMessage("Loaded " + path);
                return true;
            };
            auto doQuickSave = [&]() {
                std::string saveError;
                if (session.QuickSave(&saveError))
                    session.ShowMessage("Quick saved");
                else
                    session.ShowMessage("Quick save failed: " + saveError);
            };
            auto doQuickLoad = [&]() { (void)loadGameFromPath(openck::GameSession::SaveSlotPath(0), false); };
            std::string pendingTravelDestination;

            exitCode = 0;
            while (running) {
                if (autoSmoke && smokeStage < 7) {
                    ++smokeFrame;
                    if (session.MessageBoxOpen())
                        session.DismissMessageBox();
                    auto pushKey = [&](SDL_Keycode sym, bool down) {
                        SDL_Event ev{};
                        ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
                        ev.key.type = ev.type;
                        ev.key.windowID = SDL_GetWindowID(window);
                        ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
                        ev.key.repeat = 0;
                        ev.key.keysym.sym = sym;
                        ev.key.keysym.scancode = SDL_GetScancodeFromKey(sym);
                        SDL_PushEvent(&ev);
                    };
                    if (smokeStage == 0 && smokeFrame >= 40) {
                        SDL_Event motion{};
                        motion.type = SDL_MOUSEMOTION;
                        motion.motion.windowID = SDL_GetWindowID(window);
                        motion.motion.which = 0;
                        motion.motion.x = 640;
                        motion.motion.y = 420;
                        SDL_PushEvent(&motion);
                        SDL_Event down{};
                        down.type = SDL_MOUSEBUTTONDOWN;
                        down.button.windowID = SDL_GetWindowID(window);
                        down.button.which = 0;
                        down.button.button = SDL_BUTTON_LEFT;
                        down.button.state = SDL_PRESSED;
                        down.button.clicks = 1;
                        down.button.x = 640;
                        down.button.y = 420;
                        SDL_PushEvent(&down);
                        SDL_Event up{};
                        up.type = SDL_MOUSEBUTTONUP;
                        up.button.windowID = SDL_GetWindowID(window);
                        up.button.which = 0;
                        up.button.button = SDL_BUTTON_LEFT;
                        up.button.state = SDL_RELEASED;
                        up.button.clicks = 1;
                        up.button.x = 640;
                        up.button.y = 420;
                        SDL_PushEvent(&up);
                        smokeStage = 1;
                        smokeFrame = 0;
                    } else if (smokeStage == 1 && smokeFrame >= 20) {
                        smokeStartOk = (uiState == UiState::Playing);
                        pushKey(SDLK_ESCAPE, true);
                        pushKey(SDLK_ESCAPE, false);
                        smokeStage = 2;
                        smokeFrame = 0;
                    } else if (smokeStage == 2 && smokeFrame >= 20) {
                        smokePauseOk = (uiState == UiState::Paused);
                        pushKey(SDLK_ESCAPE, true);
                        pushKey(SDLK_ESCAPE, false);
                        smokeStage = 3;
                        smokeFrame = 0;
                    } else if (smokeStage == 3 && smokeFrame >= 20) {
                        smokeResumeOk = (uiState == UiState::Playing);
                        if (session.ActiveChargenMenu() != openck::ChargenMenu::None) {
                            session.ConfirmChargenMenu();
                            smokeFrame = 0;
                        } else if (smokeFrame > 1200) {
                            smokeStage = 4;
                            smokeFrame = 0;
                        } else if (session.PlayerLookingEnabled() && smokeFrame >= 40) {
                            smokeLookYaw = session.PlayerYaw();
                            smokeLookPitch = session.PlayerPitch();
                            SDL_Event look{};
                            look.type = SDL_MOUSEMOTION;
                            look.motion.windowID = SDL_GetWindowID(window);
                            look.motion.which = 0;
                            look.motion.xrel = 240;
                            look.motion.yrel = 60;
                            SDL_PushEvent(&look);
                            smokeStage = 4;
                            smokeFrame = 0;
                        }
                    } else if (smokeStage == 4 && smokeFrame >= 20) {
                        const float yawDelta = session.PlayerYaw() - smokeLookYaw;
                        const float pitchDelta = session.PlayerPitch() - smokeLookPitch;
                        std::printf("smoke look: yawDelta=%.4f pitchDelta=%.4f relative=%d focused=%d\n", yawDelta,
                                    pitchDelta, relativeMouse ? 1 : 0, windowFocused ? 1 : 0);
                        std::fflush(stdout);
                        smokeLookOk = yawDelta > 0.45f && yawDelta < 0.60f && pitchDelta < -0.10f &&
                                      pitchDelta > -0.16f;
                        pushKey(SDLK_TAB, true);
                        pushKey(SDLK_TAB, false);
                        smokeStage = 5;
                        smokeFrame = 0;
                    } else if (smokeStage == 5 && smokeFrame >= 20) {
                        smokeCharOk = showCharacter;
                        smokeStage = 6;
                        smokeFrame = 0;
                    } else if (smokeStage == 6 && smokeFrame >= 20) {
                        smokeStage = 7;
                        running = false;
                    }
                }
                session.SetPlayerAim(yaw, pitch);
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (imguiInit) ImGui_ImplSDL2_ProcessEvent(&event);
                    if (event.type == SDL_QUIT) {
                        running = false;
                    } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        running = false;
                    } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                        windowFocused = false;
                        setMouseCapture(false);
                    } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                        windowFocused = true;
                        if (!uiBlocksCapture())
                            setMouseCapture(true);
                    } else if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                        const SDL_Keycode sym = event.key.keysym.sym;
                        if (sym == SDLK_ESCAPE) {
                            if (uiState == UiState::Playing) {
                                uiState = UiState::Paused;
                                setMouseCapture(false);
                            } else if (uiState == UiState::Paused) {
                                uiState = UiState::Playing;
                                if (!uiBlocksCapture())
                                    setMouseCapture(true);
                                prevCounter = SDL_GetPerformanceCounter();
                                accumulator = 0.0;
                            }
                        } else if (sym == SDLK_F5 && uiState != UiState::Title) {
                            doQuickSave();
                        } else if (sym == SDLK_F9 && uiState != UiState::Title) {
                            doQuickLoad();
                        } else if (sym == SDLK_F12 && uiState != UiState::Title) {
                            screenshotRequested = true;
                        } else if (sym == SDLK_j && uiState != UiState::Title) {
                            showJournal = !showJournal;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (sym == SDLK_TAB && uiState != UiState::Title && session.MagicMenuEnabled()) {
                            showCharacter = !showCharacter;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (sym == SDLK_i && uiState != UiState::Title && session.InventoryMenuEnabled()) {
                            showInventory = !showInventory;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (sym == SDLK_m && uiState != UiState::Title && session.MapMenuEnabled()) {
                            showMap = !showMap;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (uiState == UiState::Playing) {
                            bool shipKeyHandled = false;
                            openck::GameWorld &shipWorld = session.World();
                            if (shipWorld.spaceshipActive) {
                                openck::ShipRuntime &rt = shipWorld.shipRuntime;
                                auto seatDistanceSq = [&]() {
                                    openck::Vec3 lp;
                                    openck::Quat lr;
                                    const openck::CharacterState cs =
                                        shipWorld.physics.GetCharacterState(shipWorld.player);
                                    if (!shipWorld.physics.WorldToLocal(rt.body, cs.position, openck::Quat{}, lp, lr))
                                        return 1e9f;
                                    const float dx = lp.x - rt.seatLocal.x, dy = lp.y - rt.seatLocal.y,
                                                dz = lp.z - rt.seatLocal.z;
                                    return dx * dx + dy * dy + dz * dz;
                                };
                                auto setSeated = [&](bool seated) {
                                    rt.piloting = seated;
                                    openck::Vec3 wp;
                                    openck::Quat wr;
                                    const openck::Vec3 anchor = seated ? rt.seatLocal : rt.standLocal;
                                    if (shipWorld.physics.LocalToWorld(rt.body, anchor, openck::Quat{}, wp, wr))
                                        shipWorld.physics.SetCharacterPosition(shipWorld.player, wp);
                                    openck::MaintainShipCharacterAnchor(shipWorld.physics, shipWorld.player, rt.body,
                                                                        seated, rt.seatLocal);
                                    chaseInit = false;
                                    shipYawLast = yaw;
                                    shipPitchLast = pitch;
                                };
                                int pwrSlot = -1, pwrDelta = 0;
                                const bool shiftHeld = (SDL_GetModState() & KMOD_SHIFT) != 0;
                                const openck::ShipControlAction shipAction =
                                    openck::ClassifyShipControlKey(rt, static_cast<char>(sym), seatDistanceSq() < 9.0f);
                                if (sym >= SDLK_1 && sym <= SDLK_6 &&
                                    openck::ClassifyShipPowerKey(static_cast<char>(sym), shiftHeld, pwrSlot,
                                                                 pwrDelta)) {
                                    openck::AdjustSubsystemPower(rt.power, rt.subsystems, pwrSlot, pwrDelta);
                                    rt.gravPowerPips = rt.power.pips[openck::kSubGravDrive];
                                    shipKeyHandled = true;
                                } else if (shipAction == openck::ShipControlAction::ToggleSeat) {
                                    setSeated(!rt.piloting);
                                    shipKeyHandled = true;
                                } else if (shipAction == openck::ShipControlAction::DockOrBoard) {
                                    std::string dErr;
                                    if (!rt.docked) {
                                        const int nearIdx = openck::FindNearestDockingTarget(rt, 180.0f);
                                        if (nearIdx >= 0 && openck::DockShipToTarget(shipWorld, nearIdx, &dErr)) {
                                            session.ShowMessage("Docked with " + rt.dockedTargetName +
                                                                " ([R] Board / [U] Undock)");
                                        } else {
                                            session.ShowMessage(dErr.empty() ? "No docking port within 180 m" : dErr);
                                        }
                                    } else {
                                        if (!doBoardDockedTarget(dErr)) {
                                            session.ShowMessage(dErr);
                                        } else {
                                            std::string meshErr;
                                            rebuildMeshes(meshErr);
                                            yaw = session.PlayerYaw();
                                            pitch = session.PlayerPitch();
                                            uploadedRevision = session.WorldRevision();
                                        }
                                    }
                                    shipKeyHandled = true;
                                } else if (shipAction == openck::ShipControlAction::Undock) {
                                    if (rt.docked && openck::UndockShip(shipWorld))
                                        session.ShowMessage("Undocked from station");
                                    shipKeyHandled = true;
                                } else if (shipAction == openck::ShipControlAction::LandOrTakeoff) {
                                    std::string lErr;
                                    if (!doLandOnPlanet(rt.currentSystemIndex, rt.currentPlanetIndex, lErr)) {
                                        session.ShowMessage(lErr);
                                    } else {
                                        std::string meshErr;
                                        rebuildMeshes(meshErr);
                                        yaw = session.PlayerYaw();
                                        pitch = session.PlayerPitch();
                                        uploadedRevision = session.WorldRevision();
                                    }
                                    shipKeyHandled = true;
                                } else if (shipAction == openck::ShipControlAction::GravJump) {
                                    std::string jErr;
                                    const int dst = starMap.selected;
                                    const int dstPl = starMapJumpCtx.selectedPlanetIndex;
                                    if (!openck::StartGravJump(rt, starMap, dst, dstPl, shipWorld.spaceship.stats,
                                                               rt.gravPowerPips, &jErr)) {
                                        session.ShowMessage(jErr);
                                    } else if (dst >= 0 && size_t(dst) < starMap.systems.size()) {
                                        session.ShowMessage("Spooling Grav Drive -> " + starMap.systems[size_t(dst)].name);
                                    }
                                    shipKeyHandled = true;
                                } else if (shipAction != openck::ShipControlAction::None) {
                                    openck::ApplyShipControlAction(rt, shipAction, shipFireMask);
                                    shipKeyHandled = true;
                                }
                            }
                            if (shipKeyHandled) {
                                triggerSfx("Sound/OpenCK/UI/Click");
                            } else if (!shipWorld.spaceshipActive && savedShipSession.valid &&
                                       (sym == SDLK_u || sym == SDLK_l)) {
                                std::string uErr;
                                if (doUndockBackToShip(uErr)) {
                                    std::string meshErr;
                                    rebuildMeshes(meshErr);
                                    yaw = session.PlayerYaw();
                                    pitch = session.PlayerPitch();
                                    uploadedRevision = session.WorldRevision();
                                    triggerSfx("Sound/OpenCK/UI/Click");
                                } else {
                                    session.ShowMessage(uErr);
                                }
                            } else if (sym == SDLK_SPACE) {
                                if (session.PlayerMovementEnabled())
                                    jumpQueued = true;
                            } else if (sym == SDLK_r) {
                                if (session.PlayerFightingEnabled())
                                    session.Reload();
                            } else if (sym == SDLK_e) {
                                if (!session.PlayerMovementEnabled()) {
                                    // controls disabled by script
                                } else if (session.Dialogue().active) {
                                    session.EndDialogue();
                                } else {
                                    const std::string cellBefore = session.CellEditorId();
                                    const bool hadContainer = session.OpenContainer().active;
                                    if (session.Interact()) {
                                        if (session.CellEditorId() != cellBefore)
                                            triggerSfx("Sound/Fx/DOORW1.wav");
                                        else if (!hadContainer && session.OpenContainer().active)
                                            triggerSfx("Sound/Fx/chest_opn.wav");
                                    }
                                }
                                triggerSfx("Sound/OpenCK/UI/Interact");
                            } else if (sym == SDLK_c) {
                                if (session.PlayerMagicEnabled() && !session.IsParalyzed()) {
                                    std::string castError;
                                    if (session.CastActiveSpell(&castError))
                                        triggerSfx("Sound/OpenCK/Combat/Cast");
                                    else
                                        session.ShowMessage("Cast failed: " + castError);
                                }
                            } else if (sym == SDLK_x) {
                                if (session.PlayerMagicEnabled() && session.CycleSpell(1)) {
                                    session.ShowMessage("Spell: " + session.ActiveSpellId());
                                    triggerSfx("Sound/OpenCK/UI/Click");
                                }
                            } else if (sym == SDLK_t) {
                                std::string restError;
                                if (!session.Rest(&restError))
                                    session.ShowMessage("Rest failed: " + restError);
                                else
                                    triggerSfx("Sound/OpenCK/UI/Rest");
                            } else if (sym == SDLK_p) {
                                std::string potionId;
                                for (const auto &item : session.Items("ALCH")) {
                                    if (item.second > 0) {
                                        potionId = item.first;
                                        break;
                                    }
                                }
                                if (potionId.empty()) {
                                    session.ShowMessage("No potions in inventory");
                                } else {
                                    std::string potionError;
                                    if (!session.UsePotion(potionId, &potionError))
                                        session.ShowMessage("Potion failed: " + potionError);
                                }
                            }
                        }
                    } else if (event.type == SDL_MOUSEMOTION && uiState == UiState::Playing && relativeMouse &&
                               !uiBlocksCapture() && session.PlayerLookingEnabled()) {
                        yaw += float(event.motion.xrel) * 0.0022f * sensitivity;
                        pitch -= float(event.motion.yrel) * 0.0022f * sensitivity;
                        pitch = std::max(-1.5f, std::min(1.5f, pitch));
                        session.SetPlayerAim(yaw, pitch);
                    } else if (event.type == SDL_MOUSEBUTTONDOWN && uiState == UiState::Playing &&
                               event.button.button == SDL_BUTTON_LEFT && !session.Dialogue().active &&
                               session.PlayerFightingEnabled() && !session.IsParalyzed() && !uiBlocksCapture() &&
                               !(imguiInit && ImGui::GetIO().WantCaptureMouse)) {
                        if (session.Genre() == openck::GenreMode::Rpg) {
                            if (session.IsMarksmanEquipped()) {
                                std::string attackError;
                                if (session.MarksmanAttack(&attackError)) {
                                    triggerSfx("Sound/OpenCK/Combat/Hit");
                                } else if (!attackError.empty()) {
                                    session.ShowMessage(attackError);
                                }
                            } else if (session.MeleeAttack() && session.IsWerewolf()) {
                                werewolfAttackPulse = 0.7f;
                                triggerSfx("Sound/OpenCK/Combat/Hit");
                            } else {
                                triggerSfx("Sound/OpenCK/Combat/Hit");
                            }
                        } else {
                            session.FireWeapon();
                            triggerSfx("Sound/OpenCK/Combat/Hit");
                        }
                    } else if (event.type == SDL_MOUSEBUTTONDOWN && uiState == UiState::Playing &&
                               event.button.button == SDL_BUTTON_RIGHT && !session.Dialogue().active &&
                               session.PlayerFightingEnabled() && !session.IsParalyzed() && !uiBlocksCapture() &&
                               !(imguiInit && ImGui::GetIO().WantCaptureMouse) &&
                               session.Genre() == openck::GenreMode::Rpg) {
                        if (session.Block())
                            triggerSfx("Sound/OpenCK/UI/Click");
                    }
                }
                setMouseCapture(!uiBlocksCapture());

                if (uploadedRevision != session.WorldRevision()) {
                    std::string meshError;
                    if (!rebuildMeshes(meshError)) {
                        exitCode = 1;
                        break;
                    }
                    yaw = session.PlayerYaw();
                    pitch = session.PlayerPitch();
                    jumpQueued = false;
                }

                openck::GameWorld &world = session.World();
                const Uint64 now = SDL_GetPerformanceCounter();
                double dt = double(now - prevCounter) / double(freq ? freq : 1);
                prevCounter = now;
                elapsedTime += dt;
                if (!audio.HasDevice() && elapsedTime >= nextAudioRetryTime) {
                    nextAudioRetryTime = elapsedTime + 4.0;
                    audio.Shutdown();
                    std::string retryStatus;
                    audioInitialized = audio.Initialize(&retryStatus);
                    if (audioInitialized && audio.HasDevice()) {
                        audio.SetMasterVolume(volume);
                        musicHandles.clear();
                        ambientHandles.clear();
                        musicVoice = 0;
                        musicGroup = -1;
                        musicFade = 1.0f;
                        currentMusicPath.clear();
                        ambientVoice = 0;
                        ambientPath.clear();
                        std::printf("audio: device acquired backend=%s\n", audio.BackendName().c_str());
                        std::fflush(stdout);
                    }
                }
                if (dt > 0.1) dt = 0.1;
                fpsTimer += dt;
                ++frames;
                if (fpsTimer >= 0.5) {
                    fpsValue = int(double(frames) / fpsTimer);
                    frames = 0;
                    fpsTimer = 0.0;
                }

                if (uiState == UiState::Playing) {
                    accumulator += dt;
                    session.SetUiMenuOpen(session.Dialogue().active || session.OpenContainer().active || showJournal ||
                                          showMap || showCharacter || showInventory || showBarterWindow ||
                                          showTravelWindow || showRestWindow);
                    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
                    const bool alive = !session.Stats().dead;
                    const bool talking = session.Dialogue().active;
                    const bool shipPiloting = world.spaceshipActive && world.shipRuntime.piloting;
                    const bool canMove = alive && !talking && !session.IsParalyzed() && session.PlayerMovementEnabled() &&
                                         !shipPiloting && !(imguiInit && ImGui::GetIO().WantCaptureKeyboard);
                    const float fwdInput =
                        canMove ? ((keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f))
                                : 0.0f;
                    const float strafeInput =
                        canMove ? ((keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f))
                                : 0.0f;
                    const bool crouch = canMove && keys[SDL_SCANCODE_LCTRL];
                    session.SetSneaking(crouch);
                    if (!uiBlocksCapture() && session.PlayerLookingEnabled()) {
                        if (mouseLookFallback) {
                            int winX = 0, winY = 0, winW = 0, winH = 0;
                            SDL_GetWindowPosition(window, &winX, &winY);
                            SDL_GetWindowSize(window, &winW, &winH);
                            int gx = 0, gy = 0;
                            SDL_GetGlobalMouseState(&gx, &gy);
                            const int dx = gx - fallbackPrevX;
                            const int dy = gy - fallbackPrevY;
                            fallbackPrevX = gx;
                            fallbackPrevY = gy;
                            if ((dx != 0 || dy != 0) && std::abs(dx) < std::max(64, winW / 3) &&
                                std::abs(dy) < std::max(64, winH / 3)) {
                                yaw += float(dx) * 0.0022f * sensitivity;
                                pitch = std::max(-1.5f, std::min(1.5f, pitch - float(dy) * 0.0022f * sensitivity));
                                session.SetPlayerAim(yaw, pitch);
                            }
                            const int margin = std::min(100, std::min(winW, winH) / 6);
                            if (gx <= winX + margin || gx >= winX + winW - margin ||
                                gy <= winY + margin || gy >= winY + winH - margin) {
                                fallbackPrevX = winX + winW / 2;
                                fallbackPrevY = winY + winH / 2;
                                SDL_WarpMouseGlobal(fallbackPrevX, fallbackPrevY);
                            }
                        }
                        const float turnInput =
                            (keys[SDL_SCANCODE_RIGHT] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_LEFT] ? 1.0f : 0.0f);
                        const float lookInput =
                            (keys[SDL_SCANCODE_UP] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_DOWN] ? 1.0f : 0.0f);
                        if (turnInput != 0.0f || lookInput != 0.0f) {
                            yaw += turnInput * 2.2f * float(dt);
                            pitch = std::max(-1.5f, std::min(1.5f, pitch + lookInput * 1.6f * float(dt)));
                            session.SetPlayerAim(yaw, pitch);
                        }
                    }
                    openck::CharacterInput input;
                    input.crouch = crouch;
                    const bool levitating = session.IsLevitating();
                    input.fly = levitating;
                    const float fwdX = std::sin(yaw), fwdZ = -std::cos(yaw);
                    const float rightX = std::cos(yaw), rightZ = std::sin(yaw);
                    float moveX = fwdX * fwdInput + rightX * strafeInput;
                    float moveZ = fwdZ * fwdInput + rightZ * strafeInput;
                    const float moveLen = std::sqrt(moveX * moveX + moveZ * moveZ);
                    const bool overEncumbered = session.IsOverEncumbered();
                    if (moveLen > 1.0e-4f) {
                        const float speed = (crouch ? 1.8f : (session.PlayerForceRun() ? 4.3f : 3.4f)) *
                                            (overEncumbered ? 0.2f : 1.0f) * session.PlayerRunSpeedMultiplier() *
                                            (session.IsSwimming() ? session.SwimSpeedMultiplier() : 1.0f);
                        moveX = moveX / moveLen * speed;
                        moveZ = moveZ / moveLen * speed;
                        input.velocity = {moveX, 0.0f, moveZ};
                    }
                    if (talking)
                        jumpQueued = false;
                    int steps = 0;
                    bool worldReloaded = false;
                    while (accumulator >= double(openck::PhysicsWorld::FixedDeltaSeconds) && steps < 8) {
                        input.jump = canMove &&
                                     (levitating ? keys[SDL_SCANCODE_SPACE] != 0
                                                 : (!overEncumbered &&
                                                    (jumpQueued ||
                                                     (session.IsSwimming() && keys[SDL_SCANCODE_SPACE]))));
                        jumpQueued = false;
                        input.jumpMultiplier = session.JumpMultiplier();
                        world.physics.SetCharacterInput(world.player, input);
                        if (world.spaceshipActive) {
                            openck::ShipRuntime &rt = world.shipRuntime;
                            openck::ShipFlightInput shipIn;
                            shipIn.dampeners = rt.dampeners;
                            int fire = 0;
                            if (rt.piloting) {
                                const bool uiBlocks = imguiInit && ImGui::GetIO().WantCaptureKeyboard;
                                shipIn.forward = uiBlocks ? 0.0f
                                                          : ((keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) -
                                                             (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f));
                                shipIn.strafe = uiBlocks ? 0.0f
                                                         : ((keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) -
                                                            (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f));
                                shipIn.vertical = uiBlocks ? 0.0f
                                                           : ((keys[SDL_SCANCODE_SPACE] ? 1.0f : 0.0f) -
                                                              (keys[SDL_SCANCODE_LCTRL] ? 1.0f : 0.0f));
                                shipIn.roll = uiBlocks ? 0.0f
                                                       : ((keys[SDL_SCANCODE_Q] ? 1.0f : 0.0f) -
                                                          (keys[SDL_SCANCODE_E] ? 1.0f : 0.0f));
                                shipIn.boost = !uiBlocks && keys[SDL_SCANCODE_LSHIFT];
                                const float invDt = 1.0f / float(openck::PhysicsWorld::FixedDeltaSeconds);
                                auto wrapDelta = [](float a) { return std::atan2(std::sin(a), std::cos(a)); };
                                shipIn.yaw =
                                    std::clamp(wrapDelta(yaw - shipYawLast) * invDt * 0.12f, -1.0f, 1.0f);
                                shipIn.pitch =
                                    std::clamp((pitch - shipPitchLast) * invDt * 0.12f, -1.0f, 1.0f);
                                // Hold-to-fire: LMB laser, RMB ballistic (G missile queues above).
                                const Uint32 mouseButtons = SDL_GetMouseState(nullptr, nullptr);
                                fire = openck::ResolveShipHoldFireMask(
                                    shipFireMask, (mouseButtons & SDL_BUTTON(1)) != 0,
                                    (mouseButtons & SDL_BUTTON(2)) != 0, imguiInit && ImGui::GetIO().WantCaptureMouse);
                                shipYawLast = yaw;
                                shipPitchLast = pitch;
                                shipFireMask = 0;
                            }
                            const int hitsBefore = rt.hits;
                            openck::TickShip(world, shipIn, fire, float(openck::PhysicsWorld::FixedDeltaSeconds));
                            std::string arrivedSys;
                            if (openck::StepGravJump(rt, starMap, float(openck::PhysicsWorld::FixedDeltaSeconds),
                                                     &arrivedSys)) {
                                session.ShowMessage("Arrived in " + arrivedSys);
                            }
                            if (rt.hits > hitsBefore) {
                                int aliveTargets = 0;
                                for (const openck::ShipTarget &t : rt.targets)
                                    aliveTargets += t.alive ? 1 : 0;
                                std::printf("ship weapon hit: hits=%d damage=%.0f targets_alive=%d/%zu\n", rt.hits,
                                            rt.damageDealt, aliveTargets, rt.targets.size());
                                std::fflush(stdout);
                            }
                        } else {
                            world.physics.StepFixed();
                        }
                        session.Update(float(openck::PhysicsWorld::FixedDeltaSeconds));
                        if (uploadedRevision != session.WorldRevision()) {
                            // Teleport/script cell load replaced the GameWorld; `world` is dangling.
                            worldReloaded = true;
                            break;
                        }
                        accumulator -= double(openck::PhysicsWorld::FixedDeltaSeconds);
                        ++steps;
                    }
                    if (worldReloaded) {
                        std::string meshError;
                        if (!rebuildMeshes(meshError)) {
                            exitCode = 1;
                            running = false;
                            break;
                        }
                        yaw = session.PlayerYaw();
                        pitch = session.PlayerPitch();
                        jumpQueued = false;
                        accumulator = 0.0;
                        continue;
                    }
                    if (steps == 8) accumulator = 0.0;
                    for (openck::CharacterInstance &ci : world.characterInstances) {
                        const std::string &talkRef =
                            session.Dialogue().active ? session.Dialogue().npcRefEditorId : std::string();
                        const bool sameLen = talkRef.size() == ci.refEditorId.size();
                        bool sameRef = sameLen && !talkRef.empty();
                        for (size_t i = 0; sameRef && i < talkRef.size(); ++i) {
                            if (std::tolower(static_cast<unsigned char>(talkRef[i])) !=
                                std::tolower(static_cast<unsigned char>(ci.refEditorId[i])))
                                sameRef = false;
                        }
                        ci.talking = sameRef && !ci.dead;
                        if (ci.talking)
                            ci.talkPhase += static_cast<float>(std::min(dt, 0.1)) * 10.0f;
                        else
                            ci.talkPhase = 0.0f;
                    }
                    openck::SyncDynamicInstances(world);
                } else {
                    jumpQueued = false;
                }

                const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                if (uiState == UiState::Playing && !session.Stats().dead && st.onGround) {
                    const float stepDx = st.position.x - lastFootPos.x;
                    const float stepDz = st.position.z - lastFootPos.z;
                    const float moved = std::sqrt(stepDx * stepDx + stepDz * stepDz);
                    if (moved > 0.001f && moved < 2.0f)
                        footstepDistance += moved;
                    if (footstepDistance >= 2.4f) {
                        footstepDistance = 0.0f;
                        footstepLeft = !footstepLeft;
                        triggerSfx(footstepLeft ? "Sound/Fx/LEFTWK1.wav" : "Sound/Fx/RIGHTWK1.wav");
                    }
                }
                lastFootPos = st.position;
                int dw = 0, dh = 0;
                SDL_GL_GetDrawableSize(window, &dw, &dh);
                openck::RenderCamera camera;
                camera.eye = {st.position.x, st.position.y + (st.crouching ? 1.0f : 1.5f) * session.PlayerScale(),
                              st.position.z};
                camera.yaw = yaw;
                camera.pitch = std::max(-1.5f, std::min(1.5f, pitch + session.RecoilOffset()));
                if (world.spaceshipActive && world.shipRuntime.piloting) {
                    const openck::ShipRuntime &rt = world.shipRuntime;
                    openck::Quat wr;
                    if (!rt.thirdPerson) {
                        // Cockpit 1st-person camera: works for both interior and exterior ship modes.
                        openck::Vec3 eye{}, forwardPt{};
                        world.physics.LocalToWorld(rt.body, rt.eyeLocal, openck::Quat{}, eye, wr);
                        world.physics.LocalToWorld(
                            rt.body, {rt.eyeLocal.x, rt.eyeLocal.y, rt.eyeLocal.z - 10.0f}, openck::Quat{},
                            forwardPt, wr);
                        const openck::Vec3 d{forwardPt.x - eye.x, forwardPt.y - eye.y, forwardPt.z - eye.z};
                        camera.eye = eye;
                        camera.yaw = std::atan2(d.x, -d.z);
                        camera.pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
                    } else {
                        const openck::Vec3 chaseLocal = rt.interiorView ? openck::Vec3{4.5f, 3.0f, 9.5f}
                                                                        : openck::Vec3{9.0f, 5.5f, 26.0f};
                        const openck::Vec3 targetLocal = rt.interiorView ? openck::Vec3{0.0f, 0.0f, -8.0f}
                                                                         : openck::Vec3{0.0f, 0.0f, -14.0f};
                        openck::Vec3 targetEye{}, lookAt{};
                        world.physics.LocalToWorld(rt.body, chaseLocal, openck::Quat{}, targetEye, wr);
                        world.physics.LocalToWorld(rt.body, targetLocal, openck::Quat{}, lookAt, wr);
                        if (!chaseInit) {
                            chaseEye = targetEye;
                            chaseInit = true;
                        }
                        const float blend = std::min(1.0f, float(dt) * 7.0f);
                        chaseEye = {chaseEye.x + (targetEye.x - chaseEye.x) * blend,
                                    chaseEye.y + (targetEye.y - chaseEye.y) * blend,
                                    chaseEye.z + (targetEye.z - chaseEye.z) * blend};
                        const openck::Vec3 d{lookAt.x - chaseEye.x, lookAt.y - chaseEye.y, lookAt.z - chaseEye.z};
                        camera.eye = chaseEye;
                        camera.yaw = std::atan2(d.x, -d.z);
                        camera.pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
                    }
                } else {
                    chaseInit = false;
                }
                camera.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                viewYaw = camera.yaw;
                viewPitch = camera.pitch;
                const std::vector<openck::SkinnedDraw> skinnedDraws =
                    buildSkinnedDraws(static_cast<float>(dt));
                const std::string scriptSound = session.TakePendingSound();
                bool playedPendingVoice = false;
                if (!scriptSound.empty()) {
                    const bool isVoice = scriptSound.rfind("Sound/Vo/", 0) == 0 ||
                                         scriptSound.rfind("sound/vo/", 0) == 0;
                    playedSpecificVoice = false;
                    if (triggerSfx(scriptSound))
                        playedPendingVoice = isVoice && playedSpecificVoice;
                }
                {
                    openck::VfxEvent vfxEvent;
                    while (session.TakePendingVfxEvent(vfxEvent))
                        activeVfx.push_back(ActiveVfx{vfxEvent, elapsedTime});
                    activeVfx.erase(std::remove_if(activeVfx.begin(), activeVfx.end(),
                                                   [&](const ActiveVfx &vfx) {
                                                       const double life =
                                                           vfx.event.kind == openck::VfxEvent::Kind::SpellBurst ? 0.55
                                                           : vfx.event.kind == openck::VfxEvent::Kind::SpellCast
                                                               ? 0.22
                                                               : 0.35;
                                                       return elapsedTime - vfx.startTime > life;
                                                   }),
                                    activeVfx.end());
                }
                {
                    openck::SoundEvent soundEvent;
                    while (session.TakePendingSoundEvent(soundEvent)) {
                        if (!audioInitialized || session.World().manifest.dataDirPath.empty() ||
                            soundEvent.path.empty())
                            continue;
                        std::string relative = soundEvent.path;
                        std::string lowerPath = relative;
                        for (char &ch : lowerPath)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        if (lowerPath.rfind("sound/", 0) != 0)
                            relative = "Sound/" + relative;
                        audio.TriggerSfx(session.World().manifest.dataDirPath + "/" + relative, soundEvent.position,
                                         soundEvent.volume * 0.9f, soundEvent.relative);
                    }
                }
                if (audioInitialized) {
                    audio.SetListenerPosition({st.position.x, st.position.y + 1.5f * session.PlayerScale(), st.position.z});
                    const float cp = std::cos(pitch);
                    audio.SetListenerOrientation({-std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp},
                                                 {0.0f, 1.0f, 0.0f});
                }
                openck::RenderEnvironment environment = session.CurrentEnvironment();
                if (world.spaceshipActive)
                    ConfigureShipEnvironment(environment, world.shipRuntime.interiorView, &world.shipRuntime);
                openck::ApplyViewDistanceFog(environment.fogStart, environment.fogEnd, fogEndScale, viewDistanceMeters,
                                             environment.fogStart, environment.fogEnd);
                const bool talkingNow = session.Dialogue().active;
                if (talkingNow && !wasTalking && !session.Dialogue().npcRefEditorId.empty() &&
                    !playedPendingVoice) {
                    for (const openck::NpcSnapshot &npc : session.Npcs()) {
                        if (npc.refEditorId == session.Dialogue().npcRefEditorId) {
                            triggerNpcVoice(npc, "Hlo", 0.85f);
                            break;
                        }
                    }
                }
                wasTalking = talkingNow;
                if (uiState == UiState::Playing && !talkingNow && !session.Stats().dead &&
                    elapsedTime >= nextIdleVoiceTime) {
                    nextIdleVoiceTime = elapsedTime + 7.0;
                    const openck::NpcSnapshot *nearest = nullptr;
                    float bestSq = 144.0f;
                    for (const openck::NpcSnapshot &npc : session.Npcs()) {
                        if (!npc.alive || npc.disabled)
                            continue;
                        const float dx = npc.position.x - st.position.x;
                        const float dz = npc.position.z - st.position.z;
                        const float sq = dx * dx + dz * dz;
                        if (sq < bestSq) {
                            bestSq = sq;
                            nearest = &npc;
                        }
                    }
                    if (nearest != nullptr) {
                        const float voiceVolume = std::max(0.2f, std::min(0.8f, 1.0f - std::sqrt(bestSq) / 14.0f));
                        triggerNpcVoice(*nearest, "Idl", voiceVolume);
                    }
                }
                tickMusic(session.InCombat() ? 1 : 0, dt);
                updateAmbient(environment, st, !session.World().cell.exterior);
                if (audioInitialized && audio.HasDevice()) {
                    const bool interiorCell = !session.World().cell.exterior;
                    openck::AudioZone zone = openck::AudioZone::Exterior;
                    if (world.spaceshipActive && world.shipRuntime.interiorView) {
                        zone = openck::AudioZone::ShipCabin;
                    } else if (interiorCell) {
                        std::string cellName = session.World().cell.editorId;
                        for (char &ch : cellName)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        const bool large = cellName.find("hall") != std::string::npos ||
                                           cellName.find("palace") != std::string::npos ||
                                           cellName.find("keep") != std::string::npos ||
                                           cellName.find("temple") != std::string::npos;
                        zone = large ? openck::AudioZone::InteriorHall : openck::AudioZone::InteriorStone;
                    }
                    audio.SetAcousticZone(zone);
                    const bool underwaterNow = world.hasWater && !interiorCell &&
                                               camera.eye.y < world.waterLevel - 0.15f;
                    audio.SetUnderwater(underwaterNow);
                    audio.UpdateStreams();
                }
                std::vector<openck::RenderVfxParticle> vfxParticles;
                for (const ActiveVfx &av : activeVfx) {
                    const double life = av.event.kind == openck::VfxEvent::Kind::SpellBurst ? 0.55
                                        : av.event.kind == openck::VfxEvent::Kind::SpellCast ? 0.22
                                                                                              : 0.35;
                    const float t = static_cast<float>(std::clamp((elapsedTime - av.startTime) / life, 0.0, 1.0));
                    const float fade = 1.0f - t;
                    const openck::Vec3 origin = av.event.position;
                    auto pushParticle = [&](openck::Vec3 pos, float size, float alpha) {
                        openck::RenderVfxParticle p;
                        p.position = pos;
                        p.r = av.event.r;
                        p.g = av.event.g;
                        p.b = av.event.b;
                        p.a = std::clamp(alpha, 0.0f, 1.0f);
                        p.size = size;
                        vfxParticles.push_back(p);
                    };
                    if (av.event.kind == openck::VfxEvent::Kind::SpellBurst) {
                        pushParticle(origin, 0.55f * fade + 0.12f, fade);
                        const int count = 16;
                        for (int i = 0; i < count; ++i) {
                            const float a = float(i) * 2.39996323f;
                            const float y = 1.0f - (float(i) + 0.5f) / float(count) * 2.0f;
                            const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
                            const float radius = (0.25f + 1.15f * t) * std::max(0.5f, av.event.radius);
                            pushParticle({origin.x + r * std::cos(a) * radius, origin.y + y * radius * 0.7f + 0.15f,
                                          origin.z + r * std::sin(a) * radius},
                                         0.14f * (1.15f - 0.5f * t), fade * 0.95f);
                        }
                    } else if (av.event.kind == openck::VfxEvent::Kind::SpellCast) {
                        for (int i = 0; i < 8; ++i) {
                            const float a = float(i) * 0.785398f + t * 3.2f;
                            const float radius = 0.26f * (1.0f - 0.45f * t);
                            pushParticle({origin.x + std::cos(a) * radius, origin.y + 0.25f * t,
                                          origin.z + std::sin(a) * radius},
                                         0.085f, fade);
                        }
                    } else {
                        pushParticle(origin, 0.42f * fade + 0.08f, fade);
                        const int count = 10;
                        for (int i = 0; i < count; ++i) {
                            const float a = float(i) * 2.39996323f + 0.7f;
                            const float y = 1.0f - (float(i) + 0.5f) / float(count) * 2.0f;
                            const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
                            const float radius = (0.12f + 0.62f * t) * std::max(0.5f, av.event.radius);
                            pushParticle({origin.x + r * std::cos(a) * radius, origin.y + y * radius,
                                          origin.z + r * std::sin(a) * radius},
                                         0.075f * (1.15f - 0.65f * t), fade);
                        }
                    }
                }
                if (world.spaceshipActive)
                    CollectShipVfxParticles(world.shipRuntime, vfxParticles);
                world.particles.Step(float(dt), {0.0f, world.gravity, 0.0f});
                AppendParticleRuntimeVfx(world.particles, vfxParticles);
                renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &environment, float(elapsedTime),
                                     vfxParticles);

                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL2_NewFrame();
                ImGui::NewFrame();
                const ImVec2 display = ImGui::GetIO().DisplaySize;

                if (uiState != UiState::Title) {
                    const openck::PlayerStats &ps = session.Stats();
                    const openck::GenreMode genre = session.Genre();
                    if (uiState == UiState::Playing) {
                        ImDrawList *draw = ImGui::GetBackgroundDrawList();
                        const ImVec2 center(display.x * 0.5f, display.y * 0.5f);
                        if (genre == openck::GenreMode::Rpg) {
                            draw->AddCircleFilled(center, 2.5f, IM_COL32(245, 245, 245, 220));
                        } else {
                            const ImU32 color = session.HitMarkerTimer() > 0.0f ? IM_COL32(255, 90, 90, 255)
                                                                                : IM_COL32(240, 240, 240, 220);
                            draw->AddCircle(center, 7.0f, color, 20, 1.5f);
                            draw->AddLine(ImVec2(center.x - 14.0f, center.y), ImVec2(center.x - 6.0f, center.y),
                                          color, 1.5f);
                            draw->AddLine(ImVec2(center.x + 6.0f, center.y), ImVec2(center.x + 14.0f, center.y),
                                          color, 1.5f);
                            draw->AddLine(ImVec2(center.x, center.y - 14.0f), ImVec2(center.x, center.y - 6.0f),
                                          color, 1.5f);
                            draw->AddLine(ImVec2(center.x, center.y + 6.0f), ImVec2(center.x, center.y + 14.0f),
                                          color, 1.5f);
                        }
                        if (session.HitMarkerTimer() > 0.0f) {
                            const ImU32 hitColor = IM_COL32(255, 70, 70, 255);
                            draw->AddLine(ImVec2(center.x - 12.0f, center.y - 12.0f),
                                          ImVec2(center.x - 4.0f, center.y - 4.0f), hitColor, 2.0f);
                            draw->AddLine(ImVec2(center.x + 12.0f, center.y - 12.0f),
                                          ImVec2(center.x + 4.0f, center.y - 4.0f), hitColor, 2.0f);
                            draw->AddLine(ImVec2(center.x - 12.0f, center.y + 12.0f),
                                          ImVec2(center.x - 4.0f, center.y + 4.0f), hitColor, 2.0f);
                            draw->AddLine(ImVec2(center.x + 12.0f, center.y + 12.0f),
                                          ImVec2(center.x + 4.0f, center.y + 4.0f), hitColor, 2.0f);
                        }
                    }

                    const ImVec4 accentCol = (genre != openck::GenreMode::Rpg)
                                                 ? ImVec4(0.24f, 0.86f, 1.00f, 1.00f)
                                                 : ImVec4(0.92f, 0.76f, 0.36f, 1.00f);
                    if (uiState == UiState::Playing && world.spaceshipActive && world.shipRuntime.piloting)
                        DrawShipHud(world);

                    // Top-center compass & location strip
                    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, 14.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
                    ImGui::SetNextWindowBgAlpha(0.68f);
                    ImGui::Begin("##compass", nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                     ImGuiWindowFlags_AlwaysAutoResize);
                    const std::string clockText = openck::FormatGameClock(session.GameHour());
                    ImGui::TextColored(accentCol, "[ %s ]", openck::CompassDirectionName(session.PlayerYaw()));
                    ImGui::SameLine();
                    ImGui::Text("%s  -  %s", world.manifest.title.c_str(), world.cell.name.c_str());
                    ImGui::SameLine();
                    ImGui::TextDisabled("|  %s %s", clockText.c_str(), openck::WeatherTypeName(session.CurrentWeather()));
                    ImGui::End();

                    // Top-right active objective & notifications panel
                    {
                        const std::vector<openck::JournalEntry> &journalEntries = session.JournalEntries();
                        const std::map<std::string, int> &qStages = session.QuestStages();
                        const std::vector<std::string> &notes = session.Notifications();
                        if (!journalEntries.empty() || !qStages.empty() || !notes.empty()) {
                            ImGui::SetNextWindowPos(ImVec2(display.x - 14.0f, 14.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
                            ImGui::SetNextWindowSizeConstraints(ImVec2(240.0f, 0.0f), ImVec2(360.0f, 240.0f));
                            ImGui::SetNextWindowBgAlpha(0.68f);
                            ImGui::Begin("##objective", nullptr,
                                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                             ImGuiWindowFlags_AlwaysAutoResize);
                            if (!journalEntries.empty()) {
                                const openck::JournalEntry &latest = journalEntries.back();
                                ImGui::TextColored(accentCol, genre == openck::GenreMode::Shooter ? "MISSION" : "ACTIVE QUEST");
                                ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + 320.0f);
                                ImGui::TextUnformatted(latest.text.empty() ? latest.questId.c_str() : latest.text.c_str());
                                ImGui::PopTextWrapPos();
                            } else if (!qStages.empty()) {
                                const auto &activeQ = *qStages.begin();
                                ImGui::TextColored(accentCol, genre == openck::GenreMode::Shooter ? "MISSION" : "ACTIVE QUEST");
                                ImGui::Text("%s (Stage %d)", activeQ.first.c_str(), activeQ.second);
                            }
                            if (!notes.empty()) {
                                if (!journalEntries.empty() || !qStages.empty())
                                    ImGui::Separator();
                                const size_t start = notes.size() > 3 ? notes.size() - 3 : 0;
                                for (size_t i = start; i < notes.size(); ++i) {
                                    ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + 320.0f);
                                    ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.96f, 0.95f), "%s", notes[i].c_str());
                                    ImGui::PopTextWrapPos();
                                }
                            }
                            ImGui::End();
                        }
                    }

                    // Bottom-left color-coded vitals panel (HP / MP / Stamina / XP)
                    ImGui::SetNextWindowPos(ImVec2(14.0f, display.y - 14.0f), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
                    ImGui::SetNextWindowBgAlpha(0.72f);
                    ImGui::Begin("##hud", nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                     ImGuiWindowFlags_AlwaysAutoResize);
                    char label[96];
                    auto drawVitalBar = [&](const char *text, float value, float maxValue, const ImVec4 &fillCol,
                                            float barHeight = 16.0f) {
                        const float frac = maxValue > 0.0f ? std::max(0.0f, std::min(1.0f, value / maxValue)) : 0.0f;
                        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, fillCol);
                        ImGui::ProgressBar(frac, ImVec2(236.0f, barHeight), text);
                        ImGui::PopStyleColor();
                    };
                    std::snprintf(label, sizeof(label), "HP  %.0f / %.0f", ps.health, ps.maxHealth);
                    drawVitalBar(label, ps.health, ps.maxHealth, ImVec4(0.78f, 0.16f, 0.18f, 1.00f));

                    if (genre != openck::GenreMode::Shooter) {
                        std::snprintf(label, sizeof(label), "MP  %.0f / %.0f", ps.magicka, ps.maxMagicka);
                        drawVitalBar(label, ps.magicka, ps.maxMagicka, ImVec4(0.16f, 0.46f, 0.86f, 1.00f));
                    }
                    std::snprintf(label, sizeof(label), "%s  %.0f / %.0f",
                                  genre == openck::GenreMode::Shooter ? "SHIELD / STAM" : "STAMINA",
                                  ps.stamina, ps.maxStamina);
                    drawVitalBar(label, ps.stamina, ps.maxStamina, ImVec4(0.18f, 0.68f, 0.34f, 1.00f));

                    if (genre != openck::GenreMode::Shooter) {
                        const int nextXp = std::max(1, session.XpForNextLevel());
                        std::snprintf(label, sizeof(label), "LV %d   XP %d / %d", ps.level, ps.xp, nextXp);
                        drawVitalBar(label, float(ps.xp), float(nextXp), ImVec4(0.84f, 0.66f, 0.22f, 1.00f), 13.0f);
                    }
                    if (session.InCombat())
                        ImGui::TextColored(ImVec4(1.0f, 0.36f, 0.28f, 1.0f), "[!] IN COMBAT");
                    if (session.IsSneaking())
                        ImGui::TextColored(ImVec4(0.75f, 0.80f, 0.88f, 1.0f), "[SNEAKING]");
                    if (session.IsOverEncumbered())
                        ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.26f, 1.0f), "[OVER-ENCUMBERED]");
                    if (session.IsSwimming())
                        ImGui::TextColored(ImVec4(0.35f, 0.78f, 1.0f, 1.0f), "Swimming  Breath %.0fs (Space up / Ctrl dive)",
                                           session.BreathRemaining());
                    {
                        const std::vector<std::string> detected = session.DetectedTargets();
                        if (!detected.empty()) {
                            std::string line = "Detected:";
                            for (const std::string &name : detected)
                                line += " " + name;
                            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s", line.c_str());
                        }
                    }
                    if (ps.dead)
                        ImGui::TextColored(ImVec4(1.0f, 0.28f, 0.28f, 1.0f), "YOU ARE DEAD  (Press Esc to Load / Restart)");
                    ImGui::End();

                    // Bottom-right tactical loadout / ammo & quick controls card
                    ImGui::SetNextWindowPos(ImVec2(display.x - 14.0f, display.y - 14.0f), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
                    ImGui::SetNextWindowBgAlpha(0.72f);
                    ImGui::Begin("##loadout", nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                     ImGuiWindowFlags_AlwaysAutoResize);
                    const std::string &equippedWeap = session.Equipped("Weapon");
                    ImGui::TextColored(accentCol, "%s", equippedWeap.empty() ? "Unarmed" : equippedWeap.c_str());
                    if (genre != openck::GenreMode::Rpg) {
                        ImGui::SameLine();
                        ImGui::Text("|  AMMO %d / %d", session.MagazineAmmo(), session.MagazineSize());
                        if (session.IsReloading()) {
                            const float progress = std::max(
                                0.0f, std::min(1.0f, 1.0f - session.ReloadTimer() / openck::GameSession::kReloadDuration));
                            std::snprintf(label, sizeof(label), "RELOADING  %.1fs", std::max(0.0f, session.ReloadTimer()));
                            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.18f, 0.80f, 0.96f, 1.00f));
                            ImGui::ProgressBar(progress, ImVec2(210.0f, 14.0f), label);
                            ImGui::PopStyleColor();
                        }
                        ImGui::TextDisabled("WASD Move | LMB Fire | R Reload | E Interact | I Gear | J Mission | Esc Pause");
                    } else {
                        if (!session.ActiveSpellId().empty()) {
                            ImGui::SameLine();
                            ImGui::TextDisabled("|  Spell: %s", session.ActiveSpellId().c_str());
                        }
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.36f, 1.0f), "|  %d g", session.PlayerGold());
                        ImGui::TextDisabled("WASD Move | LMB Attack | RMB Block | C Cast | E Interact | J Journal | I Inv | Tab Stats | Esc Pause");
                    }
                    ImGui::End();

                    if (session.Dialogue().active && uiState == UiState::Playing) {
                        ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y - 170.0f), ImGuiCond_Always,
                                                ImVec2(0.5f, 0.5f));
                        ImGui::SetNextWindowSize(ImVec2(520.0f, 0.0f), ImGuiCond_Always);
                        ImGui::SetNextWindowBgAlpha(0.82f);
                        ImGui::Begin("##dialogue", nullptr,
                                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_AlwaysAutoResize);
                        ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "%s",
                                           session.Dialogue().npcName.c_str());
                        ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + 500.0f);
                        ImGui::TextUnformatted(session.Dialogue().text.c_str());
                        ImGui::PopTextWrapPos();
                        if (session.Dialogue().goodbye)
                            ImGui::TextDisabled("Goodbye.");
                        const std::vector<std::string> &topics = session.Dialogue().topics;
                        ImGui::Separator();
                        ImGui::Text("Disposition: %d", session.DialogueDisposition());
                        if (ImGui::Button("Admire")) {
                            std::string socialError;
                            if (!session.Admire(&socialError) && !socialError.empty())
                                session.ShowMessage(socialError);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Intimidate")) {
                            std::string socialError;
                            if (!session.Intimidate(&socialError) && !socialError.empty())
                                session.ShowMessage(socialError);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Taunt")) {
                            std::string socialError;
                            if (!session.Taunt(&socialError) && !socialError.empty())
                                session.ShowMessage(socialError);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Bribe 10g")) {
                            std::string socialError;
                            if (!session.Bribe(10, &socialError))
                                session.ShowMessage(socialError);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Pickpocket")) {
                            std::string socialError;
                            if (!session.Pickpocket(&socialError) && !socialError.empty())
                                session.ShowMessage(socialError);
                        }
                        if (!topics.empty()) {
                            ImGui::Separator();
                            for (const std::string &topic : topics) {
                                if (ImGui::Selectable(topic.c_str())) {
                                    std::string topicError;
                                    if (!session.SelectDialogueTopic(topic, &topicError))
                                        session.ShowMessage(topicError);
                                    else
                                        triggerSfx("Sound/OpenCK/UI/Click");
                                }
                            }
                        }
                        if (session.DialogueCanBarter()) {
                            if (ImGui::Button("Barter"))
                                showBarterWindow = !showBarterWindow;
                            if (session.DialogueHasTravel())
                                ImGui::SameLine();
                        }
                        if (session.DialogueHasTravel()) {
                            if (ImGui::Button("Travel"))
                                showTravelWindow = !showTravelWindow;
                        }
                        if (session.DialogueIsGuard() && session.Bounty() > 0) {
                            ImGui::Separator();
                            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "Bounty: %d gold",
                                               session.Bounty());
                            if (ImGui::Button("Pay Bounty")) {
                                std::string bountyError;
                                if (!session.PayBounty(&bountyError))
                                    session.ShowMessage(bountyError);
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("Resist Arrest")) {
                                std::string arrestError;
                                if (!session.ResistArrest(&arrestError))
                                    session.ShowMessage(arrestError);
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("Go to Jail")) {
                                std::string jailError;
                                if (!session.GoToJail(&jailError)) {
                                    if (!jailError.empty())
                                        session.ShowMessage(jailError);
                                } else {
                                    session.EndDialogue();
                                }
                            }
                        }
                        ImGui::Separator();
                        if (ImGui::Button("End conversation (E)"))
                            session.EndDialogue();
                        ImGui::End();
                    }

                    const openck::ChargenMenu chargen = session.ActiveChargenMenu();
                    static openck::ChargenMenu lastChargen = openck::ChargenMenu::None;
                    static std::string chargenChoice;
                    if (chargen == openck::ChargenMenu::None) {
                        lastChargen = openck::ChargenMenu::None;
                    } else {
                        if (chargen != lastChargen) {
                            lastChargen = chargen;
                            chargenChoice.clear();
                            const openck::RpgCharacter &character = session.Character();
                            if (chargen == openck::ChargenMenu::Class)
                                chargenChoice = character.classId;
                            else if (chargen == openck::ChargenMenu::Birthsign)
                                chargenChoice = character.birthSignId;
                            else if (chargen == openck::ChargenMenu::Race)
                                chargenChoice = character.raceId;
                        }
                        const char *chargenTitle = chargen == openck::ChargenMenu::Class      ? "Choose Your Class"
                                                 : chargen == openck::ChargenMenu::Birthsign  ? "Choose Your Birthsign"
                                                 : chargen == openck::ChargenMenu::Race       ? "Choose Your Race"
                                                 : chargen == openck::ChargenMenu::StatReview ? "Review Your Character"
                                                                                              : "Character Sheet";
                        ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always,
                                                ImVec2(0.5f, 0.5f));
                        ImGui::SetNextWindowSize(ImVec2(620.0f, 520.0f), ImGuiCond_Always);
                        ImGui::SetNextWindowBgAlpha(0.95f);
                        ImGui::Begin(chargenTitle, nullptr,
                                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                         ImGuiWindowFlags_NoSavedSettings);
                        if (chargen == openck::ChargenMenu::Class || chargen == openck::ChargenMenu::Birthsign ||
                            chargen == openck::ChargenMenu::Race) {
                            ImGui::TextWrapped("%s",
                                               chargen == openck::ChargenMenu::Class
                                                   ? "Select the class you will study and practice."
                                                   : chargen == openck::ChargenMenu::Birthsign
                                                         ? "Choose the star sign under which you were born."
                                                         : "Select your character's race.");
                            const std::vector<std::string> choices = session.ChargenMenuChoices();
                            if (chargenChoice.empty() && !choices.empty())
                                chargenChoice = choices.front();
                            ImGui::BeginChild("##chargen_choices", ImVec2(0.0f, 380.0f), true);
                            for (const std::string &choice : choices) {
                                const openck::EsmObject *obj = world.esm.FindObjectByEditorId(choice);
                                const std::string choiceLabel =
                                    obj != nullptr && !obj->fullName.empty() ? obj->fullName : choice;
                                if (ImGui::Selectable(choiceLabel.c_str(), chargenChoice == choice))
                                    chargenChoice = choice;
                            }
                            ImGui::EndChild();
                            if (!chargenChoice.empty() && ImGui::Button("Confirm", ImVec2(220.0f, 36.0f))) {
                                session.ConfirmChargenMenu(chargenChoice);
                                triggerSfx("Sound/OpenCK/UI/Click");
                            }
                        } else {
                            const openck::RpgCharacter &character = session.Character();
                            auto displayName = [&](const std::string &id) {
                                const openck::EsmObject *obj = world.esm.FindObjectByEditorId(id);
                                return obj != nullptr && !obj->fullName.empty() ? obj->fullName : id;
                            };
                            const openck::RpgDerivedStats derived = session.DerivedStats();
                            ImGui::Text("Race: %s    Sex: %s", displayName(character.raceId).c_str(),
                                        character.female ? "Female" : "Male");
                            ImGui::Text("Class: %s", displayName(character.classId).c_str());
                            ImGui::Text("Birthsign: %s",
                                        character.birthSignId.empty()
                                            ? "(none)"
                                            : displayName(character.birthSignId).c_str());
                            ImGui::Text("Level %d", character.level);
                            ImGui::Separator();
                            ImGui::Text("Health %.0f   Magicka %.0f   Fatigue %.0f", derived.maxHealth,
                                        derived.maxMagicka, derived.maxFatigue);
                            ImGui::Separator();
                            ImGui::TextDisabled("Attributes");
                            for (size_t i = 0; i < character.attributes.size(); ++i) {
                                ImGui::Text("%s: %.0f", openck::RpgSystem::AttributeName(static_cast<int>(i)),
                                            openck::RpgSystem::EffectiveAttribute(character, static_cast<int>(i)));
                                if ((i % 4) != 3 && i + 1 < character.attributes.size())
                                    ImGui::SameLine(0.0f, 28.0f);
                            }
                            ImGui::Separator();
                            ImGui::TextDisabled("Major skills");
                            for (size_t i = 0; i < character.skills.size(); ++i) {
                                if (character.skillTiers[i] != 2)
                                    continue;
                                ImGui::Text("%s: %.0f", openck::RpgSystem::SkillName(static_cast<int>(i)),
                                            openck::RpgSystem::EffectiveSkill(character, static_cast<int>(i)));
                            }
                            ImGui::Separator();
                            ImGui::TextWrapped("%s",
                                               chargen == openck::ChargenMenu::StatReview
                                                   ? "Make sure this information is correct before you continue."
                                                   : "Your journal (J), inventory (I), and character sheet (Tab) are "
                                                     "available at any time. Close this sheet to continue.");
                            if (ImGui::Button(chargen == openck::ChargenMenu::StatReview ? "Continue" : "Close",
                                              ImVec2(220.0f, 36.0f))) {
                                session.ConfirmChargenMenu();
                                triggerSfx("Sound/OpenCK/UI/Click");
                            }
                        }
                        ImGui::End();
                    }
                    if (session.MessageBoxOpen()) {
                        ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always,
                                                ImVec2(0.5f, 0.5f));
                        ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Always);
                        ImGui::SetNextWindowBgAlpha(0.97f);
                        ImGui::Begin("Message", nullptr,
                                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
                        ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + 450.0f);
                        ImGui::TextUnformatted(session.MessageBoxText().c_str());
                        ImGui::PopTextWrapPos();
                        ImGui::Separator();
                        if (ImGui::Button("OK", ImVec2(160.0f, 34.0f))) {
                            session.DismissMessageBox();
                            triggerSfx("Sound/OpenCK/UI/Click");
                        }
                        ImGui::End();
                    }
                }

                auto filterMatch = [](const std::string &id, const std::string &label, const char *filter) {
                    if (filter == nullptr || filter[0] == '\0')
                        return true;
                    auto lowerText = [](std::string s) {
                        for (char &ch : s)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        return s;
                    };
                    const std::string needle = lowerText(filter);
                    return lowerText(label).find(needle) != std::string::npos ||
                           lowerText(id).find(needle) != std::string::npos;
                };
                auto sortedItemEntries = [&](const std::map<std::string, int> &items, const char *filter,
                                             int sortMode) {
                    std::vector<std::pair<std::string, int>> list;
                    for (const auto &entry : items) {
                        if (entry.second <= 0)
                            continue;
                        const openck::EsmObject *obj = world.esm.FindObjectByEditorId(entry.first);
                        const std::string label =
                            obj != nullptr && !obj->fullName.empty() ? obj->fullName : entry.first;
                        if (filterMatch(entry.first, label, filter))
                            list.push_back(entry);
                    }
                    std::sort(list.begin(), list.end(), [&](const auto &a, const auto &b) {
                        const openck::EsmObject *oa = world.esm.FindObjectByEditorId(a.first);
                        const openck::EsmObject *ob = world.esm.FindObjectByEditorId(b.first);
                        const std::string la = oa != nullptr && !oa->fullName.empty() ? oa->fullName : a.first;
                        const std::string lb = ob != nullptr && !ob->fullName.empty() ? ob->fullName : b.first;
                        if (sortMode == 1)
                            return session.ItemValue(a.first) != session.ItemValue(b.first)
                                       ? session.ItemValue(a.first) > session.ItemValue(b.first)
                                       : la < lb;
                        if (sortMode == 2)
                            return session.ItemWeight(a.first) != session.ItemWeight(b.first)
                                       ? session.ItemWeight(a.first) > session.ItemWeight(b.first)
                                       : la < lb;
                        if (sortMode == 3)
                            return a.second != b.second ? a.second > b.second : la < lb;
                        return la < lb;
                    });
                    return list;
                };
                auto sortModeCombo = [](const char *label, int &mode) {
                    static const char *const kSortNames[] = {"Name", "Value", "Weight", "Count"};
                    const int clamped = std::max(0, std::min(3, mode));
                    if (ImGui::BeginCombo(label, kSortNames[clamped])) {
                        for (int i = 0; i < 4; ++i) {
                            if (ImGui::Selectable(kSortNames[i], clamped == i))
                                mode = i;
                        }
                        ImGui::EndCombo();
                    }
                };

                if (session.TakeRestMenuRequest())
                    showRestWindow = true;
                if (showRestWindow && uiState != UiState::Title) {
                    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always,
                                            ImVec2(0.5f, 0.5f));
                    ImGui::SetNextWindowSize(ImVec2(300.0f, 110.0f), ImGuiCond_Always);
                    ImGui::Begin("Rest", nullptr,
                                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
                    ImGui::TextUnformatted("Rest for 8 hours?");
                    if (ImGui::Button("Rest")) {
                        std::string restError;
                        if (!session.Rest(&restError))
                            session.ShowMessage("Rest failed: " + restError);
                        showRestWindow = false;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Cancel"))
                        showRestWindow = false;
                    ImGui::End();
                }

                if (showInventory && uiState != UiState::Title) {
                    ImGui::SetNextWindowPos(ImVec2(14.0f, 300.0f), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(430.0f, 470.0f), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Inventory & Equipment (I)", &showInventory, ImGuiWindowFlags_NoCollapse);
                    const auto itemName = [&world](const std::string &id) {
                        const openck::EsmObject *obj = world.esm.FindObjectByEditorId(id);
                        return obj != nullptr && !obj->fullName.empty() ? obj->fullName : id;
                    };
                    ImGui::Text("Gold: %d", session.PlayerGold());
                    ImGui::Text("Weight: %.1f / %.1f", session.CurrentWeight(), session.MaxEncumbrance());
                    const float loadFraction = session.MaxEncumbrance() > 0.0f
                                                   ? session.CurrentWeight() / session.MaxEncumbrance()
                                                   : 0.0f;
                    ImGui::ProgressBar(std::max(0.0f, std::min(1.0f, loadFraction)), ImVec2(300.0f, 14.0f));
                    if (ImGui::CollapsingHeader("Equipped", ImGuiTreeNodeFlags_DefaultOpen)) {
                        bool anyEquipped = false;
                        for (const std::string &slot : openck::EconomySystem::AllEquipSlots()) {
                            const std::string &equipped = session.Equipped(slot);
                            if (equipped.empty())
                                continue;
                            anyEquipped = true;
                            ImGui::Text("%s: %s", openck::EconomySystem::SlotDisplayName(slot),
                                        itemName(equipped).c_str());
                            ImGui::SameLine();
                            if (ImGui::Button(("Unequip##" + slot).c_str()))
                                session.Unequip(slot);
                        }
                        if (!anyEquipped)
                            ImGui::TextDisabled("Nothing equipped");
                    }
                    if (ImGui::CollapsingHeader("Inventory", ImGuiTreeNodeFlags_DefaultOpen)) {
                        static const char *kCategories[] = {"WEAP", "ARMO", "CLOT", "ALCH", "MISC", "BOOK",
                                                            "INGR", "LOCK", "PROB", "REPA", "AMMO", "LIGH",
                                                            "APPA"};
                        ImGui::InputText("Filter##inventory", inventoryFilter, sizeof(inventoryFilter));
                        ImGui::SameLine();
                        sortModeCombo("Sort##inventory", inventorySortMode);
                        static int inventoryQuantity = 1;
                        ImGui::InputInt("Quantity##inventory", &inventoryQuantity);
                        inventoryQuantity = std::max(1, std::min(999, inventoryQuantity));
                        bool anyItems = false;
                        for (const char *category : kCategories) {
                            const auto entries =
                                sortedItemEntries(session.Items(category), inventoryFilter, inventorySortMode);
                            for (const auto &item : entries) {
                                anyItems = true;
                                ImGui::Text("%s x%d (%.1f, %d gold)", itemName(item.first).c_str(), item.second,
                                            session.ItemWeight(item.first), session.ItemValue(item.first));
                                const std::string equipSlot = session.EquipSlotForItem(item.first);
                                const std::string categoryName(category);
                                const std::string buttonSuffix = "##" + categoryName + item.first;
                                const int maxCondition = session.ItemMaxCondition(item.first);
                                const int enchantType = session.ItemEnchantmentType(item.first);
                                if (maxCondition > 0) {
                                    ImGui::SameLine();
                                    ImGui::Text("(%d/%d)", session.ItemCondition(item.first), maxCondition);
                                    if (session.ItemCondition(item.first) < maxCondition) {
                                        ImGui::SameLine();
                                        if (ImGui::Button(("Repair" + buttonSuffix).c_str())) {
                                            std::string repairError;
                                            if (!session.RepairItem(item.first, &repairError))
                                                session.ShowMessage(repairError);
                                        }
                                    }
                                }
                                ImGui::SameLine();
                                if (!equipSlot.empty()) {
                                    if (session.Equipped(equipSlot) == item.first) {
                                        if (ImGui::Button(("Unequip" + buttonSuffix).c_str()))
                                            session.Unequip(equipSlot);
                                    } else {
                                        if (ImGui::Button(("Equip" + buttonSuffix).c_str()))
                                            session.Equip(item.first);
                                    }
                                    ImGui::SameLine();
                                }
                                if (categoryName == "ALCH") {
                                    if (ImGui::Button(("Use" + buttonSuffix).c_str())) {
                                        std::string potionError;
                                        if (!session.UsePotion(item.first, &potionError))
                                            session.ShowMessage(potionError);
                                    }
                                    ImGui::SameLine();
                                } else if (categoryName == "BOOK") {
                                    if (ImGui::Button(("Use" + buttonSuffix).c_str())) {
                                        std::string bookError;
                                        if (!session.UseItem(item.first, &bookError))
                                            session.ShowMessage(bookError);
                                    }
                                    ImGui::SameLine();
                                } else if (enchantType == 0 || enchantType == 2) {
                                    if (ImGui::Button(("Use" + buttonSuffix).c_str())) {
                                        std::string useError;
                                        if (!session.UseEnchantedItem(item.first, &useError))
                                            session.ShowMessage(useError);
                                    }
                                    ImGui::SameLine();
                                }
                                if (ImGui::Button(("Drop" + buttonSuffix).c_str())) {
                                    std::string dropError;
                                    if (!session.DropItem(item.first, std::min(item.second, inventoryQuantity),
                                                          &dropError) &&
                                        !dropError.empty())
                                        session.ShowMessage(dropError);
                                }
                            }
                        }
                        if (!anyItems)
                            ImGui::TextDisabled("Inventory is empty");
                    }
                    ImGui::End();
                }

                if (showMap && uiState != UiState::Title && !starMap.systems.empty()) {
                    if (world.spaceshipActive) {
                        openck::ShipRuntime &rt = world.shipRuntime;
                        const openck::GravJumpPlan plan = openck::EvaluateGravJump(
                            starMap, rt.currentSystemIndex, starMap.selected, world.spaceship.stats,
                            rt.remainingFuel, rt.gravPowerPips);
                        starMapJumpCtx.currentSystemIndex = rt.currentSystemIndex;
                        starMapJumpCtx.maxRangeLy = plan.maxRangeLy;
                        starMapJumpCtx.fuelRemaining = rt.remainingFuel;
                        starMapJumpCtx.gravPowerPips = rt.gravPowerPips;
                        starMapJumpCtx.jumpSpooling = rt.gravJumping;
                        starMapJumpCtx.canJump = plan.canJump;
                        starMapJumpCtx.distanceLy = plan.distanceLy;
                        starMapJumpCtx.fuelCost = plan.fuelCost;
                        starMapJumpCtx.spoolSeconds = plan.spoolSeconds;
                        starMapJumpCtx.statusMessage = plan.reason;
                        starMapJumpCtx.requestJump = false;
                        starMapJumpCtx.requestLand = false;
                        starMapJumpCtx.canLandPlanet = false;
                        starMapJumpCtx.selectedPlanetGravityG = 1.0f;
                        if (starMap.selected == rt.currentSystemIndex && starMap.selected >= 0 &&
                            size_t(starMap.selected) < starMap.systems.size() &&
                            !starMap.systems[size_t(starMap.selected)].planets.empty()) {
                            const auto &pls = starMap.systems[size_t(starMap.selected)].planets;
                            const int pi = std::clamp(starMapJumpCtx.selectedPlanetIndex, 0,
                                                      static_cast<int>(pls.size()) - 1);
                            const openck::PlanetLandingInfo linfo =
                                openck::ResolvePlanetLandingSite(world.esm, pls[size_t(pi)]);
                            starMapJumpCtx.selectedPlanetGravityG = linfo.surfaceGravityG;
                            starMapJumpCtx.canLandPlanet = linfo.canLand;
                        }
                        openck::DrawStarMapWindow(starMap, &showMap, 0, &starMapJumpCtx);
                        if (starMapJumpCtx.requestLand && starMap.selected == rt.currentSystemIndex) {
                            std::string lErr;
                            if (!doLandOnPlanet(rt.currentSystemIndex, starMapJumpCtx.selectedPlanetIndex, lErr)) {
                                session.ShowMessage(lErr);
                            } else {
                                showMap = false;
                                std::string meshErr;
                                rebuildMeshes(meshErr);
                                yaw = session.PlayerYaw();
                                pitch = session.PlayerPitch();
                                uploadedRevision = session.WorldRevision();
                            }
                        } else if (starMapJumpCtx.requestJump) {
                            std::string jErr;
                            if (openck::StartGravJump(rt, starMap, starMap.selected,
                                                      starMapJumpCtx.selectedPlanetIndex, world.spaceship.stats,
                                                      rt.gravPowerPips, &jErr)) {
                                showMap = false;
                            } else if (!jErr.empty()) {
                                session.ShowMessage(jErr);
                            }
                        }
                    } else {
                        openck::DrawStarMapWindow(starMap, &showMap);
                    }
                }
                if (showMap && uiState != UiState::Title && starMap.systems.empty()) {
                    ImGui::SetNextWindowPos(ImVec2(14.0f, 300.0f), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(320.0f, 260.0f), ImGuiCond_FirstUseEver);
                    ImGui::Begin("World Map", &showMap, ImGuiWindowFlags_NoCollapse);
                    ImGui::Text("Cell: %s", world.cell.name.c_str());
                    ImGui::Text("Grid: %d, %d", world.cell.gridX, world.cell.gridY);
                    ImGui::Text("Exterior: %s", world.cell.exterior ? "yes" : "no");
                    const auto &visited = session.VisitedLocations();
                    ImGui::Separator();
                    ImGui::Text("Visited locations: %zu", visited.size());
                    if (visited.empty()) {
                        ImGui::TextDisabled("No locations marked");
                    } else {
                        ImGui::BeginChild("##map_visited", ImVec2(0.0f, 110.0f), true);
                        for (const auto &entry : visited)
                            ImGui::Text("%s (%d, %d)", entry.second.c_str(), entry.first.first, entry.first.second);
                        ImGui::EndChild();
                    }
                    ImGui::End();
                }

                if (session.OpenContainer().active && uiState != UiState::Title) {
                    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always,
                                            ImVec2(0.5f, 0.5f));
                    ImGui::SetNextWindowSize(ImVec2(440.0f, 320.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowBgAlpha(0.92f);
                    ImGui::Begin("Container", nullptr,
                                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
                    const openck::ContainerPanel &panel = session.OpenContainer();
                    ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "%s", panel.name.c_str());
                    if (panel.maxWeight > 0.0f)
                        ImGui::TextDisabled("Max weight: %.0f", panel.maxWeight);
                    ImGui::Separator();
                    ImGui::InputText("Filter##container", containerFilter, sizeof(containerFilter));
                    ImGui::SameLine();
                    sortModeCombo("Sort##container", containerSortMode);
                    static int containerQuantity = 1;
                    ImGui::InputInt("Quantity##container", &containerQuantity);
                    containerQuantity = std::max(1, std::min(999, containerQuantity));
                    const auto entries = sortedItemEntries(panel.items, containerFilter, containerSortMode);
                    if (entries.empty()) {
                        ImGui::TextDisabled("Container is empty");
                    } else {
                        for (const auto &item : entries) {
                            const openck::EsmObject *obj = world.esm.FindObjectByEditorId(item.first);
                            const std::string label = obj != nullptr && !obj->fullName.empty() ? obj->fullName
                                                                                               : item.first;
                            ImGui::Text("%s x%d (%.1f, %d gold)", label.c_str(), item.second,
                                        session.ItemWeight(item.first), session.ItemValue(item.first));
                            ImGui::SameLine();
                            if (ImGui::Button(("Take##" + item.first).c_str())) {
                                std::string takeError;
                                if (!session.TakeContainerItem(item.first, std::min(item.second, containerQuantity),
                                                               &takeError))
                                    session.ShowMessage(takeError);
                            }
                        }
                    }
                    ImGui::Separator();
                    if (ImGui::Button("Take All"))
                        session.TakeAllContainerItems();
                    ImGui::SameLine();
                    if (ImGui::Button("Close (E)"))
                        session.CloseContainer();
                    ImGui::End();
                }

                if (showBarterWindow && session.Dialogue().active && session.DialogueCanBarter()) {
                    ImGui::SetNextWindowPos(ImVec2(display.x - 480.0f, 140.0f), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(460.0f, 420.0f), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Barter", &showBarterWindow, ImGuiWindowFlags_NoCollapse);
                    ImGui::Text("Player gold: %d   Merchant gold: %d", session.PlayerGold(),
                                session.MerchantGold());
                    ImGui::InputText("Filter##barter", barterFilter, sizeof(barterFilter));
                    ImGui::SameLine();
                    sortModeCombo("Sort##barter", barterSortMode);
                    static int barterQuantity = 1;
                    ImGui::InputInt("Quantity##barter", &barterQuantity);
                    barterQuantity = std::max(1, std::min(999, barterQuantity));
                    ImGui::Separator();
                    if (ImGui::CollapsingHeader("Merchant Stock", ImGuiTreeNodeFlags_DefaultOpen)) {
                        const auto stock = sortedItemEntries(session.MerchantStock(), barterFilter, barterSortMode);
                        if (stock.empty())
                            ImGui::TextDisabled("No stock");
                        for (const auto &item : stock) {
                            const openck::EsmObject *obj = world.esm.FindObjectByEditorId(item.first);
                            const std::string label = obj != nullptr && !obj->fullName.empty() ? obj->fullName
                                                                                               : item.first;
                            const int price = session.DialogueBuyPrice(item.first);
                            ImGui::Text("%s x%d - %d gold", label.c_str(), item.second, std::max(0, price));
                            ImGui::SameLine();
                            if (ImGui::Button(("Buy##" + item.first).c_str())) {
                                std::string buyError;
                                if (!session.BuyFromMerchant(item.first, std::min(item.second, barterQuantity),
                                                             &buyError))
                                    session.ShowMessage(buyError);
                            }
                        }
                    }
                    if (ImGui::CollapsingHeader("Sell Inventory", ImGuiTreeNodeFlags_DefaultOpen)) {
                        static const char *kCategories[] = {"WEAP", "ARMO", "CLOT", "ALCH", "MISC", "BOOK",
                                                            "INGR", "LOCK", "PROB", "REPA", "AMMO"};
                        std::map<std::string, int> sellable;
                        for (const char *category : kCategories) {
                            for (const auto &item : session.Items(category)) {
                                if (item.second > 0)
                                    sellable[item.first] += item.second;
                            }
                        }
                        const auto sellEntries = sortedItemEntries(sellable, barterFilter, barterSortMode);
                        if (sellEntries.empty())
                            ImGui::TextDisabled("Nothing to sell");
                        for (const auto &item : sellEntries) {
                            const openck::EsmObject *obj = world.esm.FindObjectByEditorId(item.first);
                            const std::string label =
                                obj != nullptr && !obj->fullName.empty() ? obj->fullName : item.first;
                            const int price = session.DialogueSellPrice(item.first);
                            ImGui::Text("%s x%d - %d gold", label.c_str(), item.second, std::max(0, price));
                            ImGui::SameLine();
                            if (price >= 0 && ImGui::Button(("Sell##" + item.first).c_str())) {
                                std::string sellError;
                                if (!session.SellToMerchant(item.first, std::min(item.second, barterQuantity),
                                                            &sellError))
                                    session.ShowMessage(sellError);
                            }
                        }
                    }
                    ImGui::End();
                }

                if (showTravelWindow && session.Dialogue().active && session.DialogueHasTravel()) {
                    ImGui::SetNextWindowPos(ImVec2(display.x - 460.0f, 140.0f), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(360.0f, 280.0f), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Travel", &showTravelWindow, ImGuiWindowFlags_NoCollapse);
                    const std::vector<std::string> destinations = session.TravelDestinations();
                    for (const std::string &destination : destinations) {
                        const int fare = session.TravelCost(destination);
                        const float hours = session.TravelHours(destination);
                        const std::string label = destination + " (" + std::to_string(fare) + " gold, " +
                                                  std::to_string(static_cast<int>(std::max(1.0f, hours))) + "h)";
                        ImGui::BeginDisabled(session.PlayerGold() < fare);
                        if (ImGui::Button(label.c_str())) {
                            // Deferred to the frame boundary: TravelToDestination replaces the
                            // GameWorld that later UI panels still read from this frame.
                            pendingTravelDestination = destination;
                            showTravelWindow = false;
                            showBarterWindow = false;
                        }
                        ImGui::EndDisabled();
                    }
                    ImGui::End();
                }

                if (showJournal && uiState != UiState::Title) {
                    ImGui::SetNextWindowPos(ImVec2(display.x - 430.0f, 90.0f), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(410.0f, 360.0f), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Journal (J)", &showJournal, ImGuiWindowFlags_NoCollapse);
                    const std::vector<openck::JournalEntry> &entries = session.JournalEntries();
                    if (entries.empty()) {
                        ImGui::TextDisabled("No journal entries yet.");
                    } else {
                        // One active entry per quest, ordered by latest update.
                        std::vector<size_t> latest;
                        for (size_t i = 0; i < entries.size(); ++i) {
                            bool replaced = false;
                            for (size_t &index : latest) {
                                if (entries[index].questId == entries[i].questId) {
                                    index = i;
                                    replaced = true;
                                    break;
                                }
                            }
                            if (!replaced)
                                latest.push_back(i);
                        }
                        std::sort(latest.begin(), latest.end());
                        for (size_t index : latest) {
                            const openck::JournalEntry &entry = entries[index];
                            ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "%s  (stage %d)",
                                               entry.questId.c_str(), entry.stage);
                            ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + 380.0f);
                            ImGui::TextUnformatted(entry.text.empty() ? "(no journal text)" : entry.text.c_str());
                            ImGui::PopTextWrapPos();
                            ImGui::Separator();
                        }
                    }
                    ImGui::End();
                }

                if (showCharacter && uiState != UiState::Title) {
                    ImGui::SetNextWindowPos(ImVec2(14.0f, 300.0f), ImGuiCond_FirstUseEver);
                    ImGui::SetNextWindowSize(ImVec2(430.0f, 470.0f), ImGuiCond_FirstUseEver);
                    ImGui::Begin("Character / Spells (Tab)", &showCharacter, ImGuiWindowFlags_NoCollapse);
                    const openck::RpgCharacter &ch = session.Character();
                    const std::string raceName =
                        openck::RpgSystem::RaceDisplayName(world.esm, ch.raceId);
                    const std::string className =
                        openck::RpgSystem::ClassDisplayName(world.esm, ch.classId);
                    ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "%s %s - Lv %d",
                                       ch.female ? "Female" : "Male", raceName.c_str(), session.Stats().level);
                    const std::string factionLabel =
                        ch.factionId.empty()
                            ? std::string("(none)")
                            : ch.factionId + " (" + std::to_string(ch.factionRank) + ")";
                    ImGui::Text("Class: %s  Faction: %s", className.c_str(), factionLabel.c_str());
                    ImGui::Text("HP %.0f/%.0f  MP %.0f/%.0f  Fatigue %.0f/%.0f", session.Stats().health,
                                session.Stats().maxHealth, session.Stats().magicka, session.Stats().maxMagicka,
                                session.Stats().stamina, session.Stats().maxStamina);
                    const int progress = std::max(0, std::min(10, session.LevelUpProgress()));
                    char progressLabel[64];
                    std::snprintf(progressLabel, sizeof(progressLabel), "Level progress %d / 10%s", progress,
                                  progress >= 10 ? " (rest with T)" : "");
                    ImGui::ProgressBar(float(progress) / 10.0f, ImVec2(280.0f, 14.0f), progressLabel);
                    if (session.LevelUpReady()) {
                        const std::array<int, openck::kRpgAttributeCount> multipliers = session.LevelUpMultipliers();
                        static std::array<bool, openck::kRpgAttributeCount> levelChoices{};
                        int chosenCount = 0;
                        for (bool value : levelChoices) {
                            if (value)
                                ++chosenCount;
                        }
                        ImGui::Separator();
                        ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "Level up: choose 3 attributes");
                        for (int i = 0; i < openck::kRpgAttributeCount; ++i) {
                            const std::string label =
                                std::string(openck::RpgSystem::AttributeName(i)) + " +" +
                                std::to_string(multipliers[static_cast<size_t>(i)]) + "##levelup";
                            ImGui::BeginDisabled(!levelChoices[static_cast<size_t>(i)] && chosenCount >= 3);
                            ImGui::Checkbox(label.c_str(), &levelChoices[static_cast<size_t>(i)]);
                            ImGui::EndDisabled();
                        }
                        if (ImGui::Button("Confirm Level Up##levelup")) {
                            std::vector<int> picked;
                            for (int i = 0; i < openck::kRpgAttributeCount; ++i) {
                                if (levelChoices[static_cast<size_t>(i)])
                                    picked.push_back(i);
                            }
                            std::string levelError;
                            if (!session.ConfirmLevelUp(picked, &levelError))
                                session.ShowMessage(levelError);
                            else
                                levelChoices.fill(false);
                        }
                    }
                    if (session.IsVampire()) {
                        ImGui::TextColored(ImVec4(0.85f, 0.35f, 0.35f, 1.0f), "Vampire (stage %d)",
                                           session.VampireStage());
                        ImGui::SameLine();
                        if (ImGui::Button("Feed##vampire")) {
                            std::string feedError;
                            if (!session.FeedVampire(&feedError))
                                session.ShowMessage(feedError);
                        }
                    }

                    if (ImGui::CollapsingHeader("Attributes", ImGuiTreeNodeFlags_DefaultOpen)) {
                        char valueLabel[64];
                        for (int i = 0; i < openck::kRpgAttributeCount; ++i) {
                            const float base = ch.attributes[static_cast<size_t>(i)];
                            const float effective = openck::RpgSystem::EffectiveAttribute(ch, i);
                            if (std::fabs(base - effective) > 1.0e-3f)
                                std::snprintf(valueLabel, sizeof(valueLabel), "%s: %.0f (eff %.0f)",
                                              openck::RpgSystem::AttributeName(i), base, effective);
                            else
                                std::snprintf(valueLabel, sizeof(valueLabel), "%s: %.0f",
                                              openck::RpgSystem::AttributeName(i), base);
                            ImGui::TextUnformatted(valueLabel);
                        }
                    }
                    if (ImGui::CollapsingHeader("Major / Minor Skills", ImGuiTreeNodeFlags_DefaultOpen)) {
                        char skillLabel[80];
                        for (int i = 0; i < openck::kRpgSkillCount; ++i) {
                            const int tier = ch.skillTiers[static_cast<size_t>(i)];
                            if (tier <= 0)
                                continue;
                            const float effective = openck::RpgSystem::EffectiveSkill(ch, i);
                            std::snprintf(skillLabel, sizeof(skillLabel), "%s %s: %.0f (%.0f%%)",
                                          tier == 2 ? "Major" : "Minor", openck::RpgSystem::SkillName(i),
                                          effective, ch.skillProgress[static_cast<size_t>(i)] * 100.0f);
                            ImGui::TextUnformatted(skillLabel);
                        }
                    }
                    if (ImGui::CollapsingHeader("Spells", ImGuiTreeNodeFlags_DefaultOpen)) {
                        const std::string &active = session.ActiveSpellId();
                        ImGui::Text("Active: %s", active.empty() ? "(none)" : active.c_str());
                        if (!active.empty() && session.IsPowerUsed(active)) {
                            ImGui::SameLine();
                            ImGui::TextDisabled("(power used today - rest to recover)");
                        }
                        if (ImGui::Button("Prev")) session.CycleSpell(-1);
                        ImGui::SameLine();
                        if (ImGui::Button("Next (X)")) session.CycleSpell(1);
                        ImGui::SameLine();
                        if (ImGui::Button("Cast (C)")) {
                            std::string castError;
                            if (!session.CastActiveSpell(&castError))
                                session.ShowMessage("Cast failed: " + castError);
                        }
                        if (ImGui::BeginCombo("Active Spell", active.empty() ? "(none)" : active.c_str())) {
                            for (const std::string &spellId : session.Spellbook()) {
                                const bool selected = spellId == active;
                                if (ImGui::Selectable(spellId.c_str(), selected))
                                    session.SelectSpell(spellId);
                                if (selected)
                                    ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                    }
                    if (ImGui::CollapsingHeader("Active Effects", ImGuiTreeNodeFlags_DefaultOpen)) {
                        const std::vector<openck::RpgActiveEffect> &effects = session.ActiveEffects();
                        if (effects.empty()) {
                            ImGui::TextDisabled("None");
                        } else {
                            for (const openck::RpgActiveEffect &effect : effects) {
                                ImGui::Text("%s  %.1f  (%.1fs / %.1fs)", effect.effectName.c_str(),
                                            effect.magnitude, effect.remaining, effect.duration);
                            }
                        }
                        if (session.IsWaterWalking()) ImGui::TextDisabled("Water Walking");
                        if (session.IsWaterBreathing()) ImGui::TextDisabled("Water Breathing");
                        if (session.ShieldMagnitude() > 0.0f)
                            ImGui::Text("Shield: %.0f", session.ShieldMagnitude());
                    }
                    if (ImGui::CollapsingHeader("Spellmaking & Enchanting")) {
                        const bool spellService = session.HasServiceNearby(openck::EconomyService::kSpellmaking);
                        const bool enchantService = session.HasServiceNearby(openck::EconomyService::kEnchanting);
                        ImGui::TextDisabled("Spellmaking: %s   Enchanting: %s",
                                            spellService ? "service nearby" : "no service nearby",
                                            enchantService ? "service nearby" : "no service nearby");
                        if (!spellService)
                            ImGui::BeginDisabled();
                        ImGui::InputText("Spell name##craft", customSpellName, sizeof(customSpellName));
                        ImGui::InputInt("Effect A##craft", &spellEffectA);
                        ImGui::InputInt("Effect B (-1 none)##craft", &spellEffectB);
                        ImGui::InputInt("Magnitude (0 auto)##craft", &spellMagnitude);
                        ImGui::InputInt("Duration (0 auto)##craft", &spellDuration);
                        static int spellRange = 0;
                        static int spellArea = 0;
                        const char *rangeNames[] = {"Self", "Touch", "Target"};
                        if (ImGui::BeginCombo("Range##craft", rangeNames[std::clamp(spellRange, 0, 2)])) {
                            for (int rangeIndex = 0; rangeIndex < 3; ++rangeIndex) {
                                const bool selected = rangeIndex == spellRange;
                                if (ImGui::Selectable(rangeNames[rangeIndex], selected))
                                    spellRange = rangeIndex;
                                if (selected)
                                    ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::InputInt("Area (ft, 0 single)##craft", &spellArea);
                        spellArea = std::max(0, std::min(50, spellArea));
                        if (ImGui::Button("Create Spell")) {
                            std::string craftError;
                            if (!session.CreateSpell(customSpellName, spellEffectA, spellEffectB, &craftError,
                                                     spellMagnitude, spellDuration, spellRange, spellArea))
                                session.ShowMessage(craftError);
                        }
                        if (!spellService)
                            ImGui::EndDisabled();
                        ImGui::Separator();
                        if (!enchantService)
                            ImGui::BeginDisabled();
                        if (ImGui::BeginCombo("Enchant item##enchant",
                                              enchantTargetId.empty() ? "(select weapon/armor/clothing)"
                                                                      : enchantTargetId.c_str())) {
                            for (const char *category : {"WEAP", "ARMO", "CLOT"}) {
                                for (const auto &item : session.Items(category)) {
                                    if (item.second <= 0)
                                        continue;
                                    const bool selected = item.first == enchantTargetId;
                                    if (ImGui::Selectable(item.first.c_str(), selected))
                                        enchantTargetId = item.first;
                                    if (selected)
                                        ImGui::SetItemDefaultFocus();
                                }
                            }
                            ImGui::EndCombo();
                        }
                        static int enchantTypeIndex = 2;
                        const char *enchantTypeNames[] = {"Cast Once", "Cast on Strike", "Cast When Used",
                                                          "Constant Effect"};
                        if (ImGui::BeginCombo("Enchant type##enchant", enchantTypeNames[std::clamp(enchantTypeIndex, 0, 3)])) {
                            for (int typeIndex = 0; typeIndex < 4; ++typeIndex) {
                                const bool selected = typeIndex == enchantTypeIndex;
                                if (ImGui::Selectable(enchantTypeNames[typeIndex], selected))
                                    enchantTypeIndex = typeIndex;
                                if (selected)
                                    ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                        const std::vector<openck::GameSession::FilledSoulGemInfo> filledGems = session.FilledSoulGems();
                        std::string gemLabel = "(select filled soul gem)";
                        for (const auto &gem : filledGems) {
                            if (gem.itemId == enchantGemId)
                                gemLabel = gem.itemId + " (soul " + std::to_string(gem.soul) + ", " + gem.creatureId + ")";
                        }
                        if (ImGui::BeginCombo("Soul gem##enchant", gemLabel.c_str())) {
                            for (const auto &gem : filledGems) {
                                const std::string label =
                                    gem.itemId + " (soul " + std::to_string(gem.soul) + ", " + gem.creatureId + ")";
                                const bool selected = gem.itemId == enchantGemId;
                                if (ImGui::Selectable(label.c_str(), selected))
                                    enchantGemId = gem.itemId;
                                if (selected)
                                    ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::InputInt("Enchant effect##enchant", &enchantEffect);
                        ImGui::InputInt("Enchant magnitude##enchant", &enchantMagnitude);
                        ImGui::InputInt("Enchant duration##enchant", &enchantDuration);
                        if (ImGui::Button("Enchant Item")) {
                            std::string craftError;
                            if (!session.EnchantItem(enchantTargetId, enchantEffect, &craftError, enchantMagnitude,
                                                     enchantDuration, enchantGemId, enchantTypeIndex, 0, 0))
                                session.ShowMessage(craftError);
                            else
                                enchantGemId.clear();
                        }
                        if (ImGui::Button("Recharge Item")) {
                            std::string craftError;
                            if (!session.RechargeEnchantedItem(enchantTargetId, enchantGemId, &craftError))
                                session.ShowMessage(craftError);
                            else
                                enchantGemId.clear();
                        }
                        if (!enchantService)
                            ImGui::EndDisabled();
                        for (const char *category : {"WEAP", "ARMO", "CLOT"}) {
                            for (const auto &item : session.Items(category)) {
                                if (item.second <= 0 || session.EnchantedItemCharge(item.first) <= 0)
                                    continue;
                                ImGui::Text("%s enchant charge: %d / %d", item.first.c_str(),
                                            session.EnchantedItemCharge(item.first),
                                            session.EnchantedItemMaxCharge(item.first));
                            }
                        }
                    }
                    if (ImGui::CollapsingHeader("Faction")) {
                        ImGui::Text("Faction: %s (rank %d)",
                                    session.Character().factionId.empty() ? "None"
                                                                          : session.Character().factionId.c_str(),
                                    session.Character().factionRank);
                        ImGui::InputText("Faction id##faction", joinFactionId, sizeof(joinFactionId));
                        if (ImGui::Button("Join")) {
                            std::string factionError;
                            if (!session.JoinFaction(joinFactionId, &factionError))
                                session.ShowMessage(factionError);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Advance")) {
                            std::string factionError;
                            if (!session.AdvanceFaction(&factionError))
                                session.ShowMessage(factionError);
                        }
                    }
                    if (ImGui::CollapsingHeader("Potions & Rest", ImGuiTreeNodeFlags_DefaultOpen)) {
                        for (const auto &item : session.Items("ALCH")) {
                            if (item.second <= 0)
                                continue;
                            ImGui::Text("%s x%d", item.first.c_str(), item.second);
                            ImGui::SameLine();
                            if (ImGui::Button(("Use##" + item.first).c_str())) {
                                std::string potionError;
                                if (!session.UsePotion(item.first, &potionError))
                                    session.ShowMessage("Potion failed: " + potionError);
                            }
                        }
                        static std::vector<std::string> brewSelection;
                        ImGui::Separator();
                        ImGui::TextDisabled("Ingredients (choose 2-4)");
                        for (const auto &item : session.Items("INGR")) {
                            if (item.second <= 0)
                                continue;
                            const bool selected =
                                std::find(brewSelection.begin(), brewSelection.end(), item.first) != brewSelection.end();
                            bool toggled = selected;
                            if (ImGui::Checkbox((item.first + " x" + std::to_string(item.second) + "##brew").c_str(),
                                                &toggled)) {
                                if (toggled && brewSelection.size() < 4)
                                    brewSelection.push_back(item.first);
                                else if (!toggled)
                                    brewSelection.erase(
                                        std::remove(brewSelection.begin(), brewSelection.end(), item.first),
                                        brewSelection.end());
                                else
                                    session.ShowMessage("Choose at most 4 ingredients");
                            }
                        }
                        if (ImGui::Button("Brew selected")) {
                            std::string brewError;
                            if (!session.BrewPotionFromIngredients(brewSelection, &brewError))
                                session.ShowMessage("Brew failed: " + brewError);
                            else
                                brewSelection.clear();
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Clear ingredients"))
                            brewSelection.clear();
                        ImGui::SameLine();
                        if (ImGui::Button("Rest (T)")) {
                            std::string restError;
                            if (!session.Rest(&restError))
                                session.ShowMessage("Rest failed: " + restError);
                        }
                    }
                    ImGui::End();
                }

                if (uiState == UiState::Title) {
                    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always,
                                            ImVec2(0.5f, 0.5f));
                    ImGui::SetNextWindowBgAlpha(0.85f);
                    ImGui::Begin("OpenCK Engine 3.0", nullptr,
                                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                     ImGuiWindowFlags_AlwaysAutoResize);
                    ImGui::Text("%s", world.manifest.title.empty() ? "OpenCK Game" : world.manifest.title.c_str());
                    ImGui::Text("Genre: %s  Cell: %s", GenreModeName(session.Genre()), world.cell.name.c_str());
                    ImGui::Separator();
                    ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "Character Creation");
                    if (!charRaces.empty() &&
                        ImGui::BeginCombo("Race##chargen", currentCharRace().c_str())) {
                        for (size_t i = 0; i < charRaces.size(); ++i) {
                            const bool selected = static_cast<int>(i) == charRaceIndex;
                            if (ImGui::Selectable(charRaces[i].c_str(), selected))
                                charRaceIndex = static_cast<int>(i);
                            if (selected)
                                ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }
                    if (ImGui::RadioButton("Male##chargen", !charFemale))
                        charFemale = false;
                    ImGui::SameLine();
                    if (ImGui::RadioButton("Female##chargen", charFemale))
                        charFemale = true;
                    ImGui::TextDisabled("Class and birthsign are chosen during the Census and Excise interview.");
                    {
                        const std::vector<openck::GameSession::SaveSlotInfo> saveSlots =
                            openck::GameSession::ListSaveSlots();
                        if (!saveSlots.empty()) {
                            int latest = -1;
                            for (size_t i = 0; i < saveSlots.size(); ++i) {
                                if (latest < 0 ||
                                    saveSlots[i].modified > saveSlots[static_cast<size_t>(latest)].modified)
                                    latest = static_cast<int>(i);
                            }
                            if (latest >= 0) {
                                const openck::GameSession::SaveSlotInfo &slot =
                                    saveSlots[static_cast<size_t>(latest)];
                                if (ImGui::Button("Continue (latest save)", ImVec2(280.0f, 34.0f)))
                                    loadGameFromPath(slot.path, true);
                                ImGui::TextDisabled("%s - %s%s%s", slot.character.c_str(), slot.cell.c_str(),
                                                    slot.savedAt.empty() ? "" : " - ", slot.savedAt.c_str());
                            }
                            ImGui::Separator();
                            ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.55f, 1.0f), "Load Game");
                            for (const openck::GameSession::SaveSlotInfo &slot : saveSlots) {
                                const std::string label = slot.name + " - " + slot.character + " - " + slot.cell +
                                                          (slot.savedAt.empty() ? "" : " - " + slot.savedAt);
                                ImGui::TextUnformatted(label.c_str());
                                ImGui::SameLine();
                                if (ImGui::Button(("Load##title" + std::to_string(slot.slot)).c_str()))
                                    loadGameFromPath(slot.path, true);
                            }
                            ImGui::Separator();
                        }
                    }
                    if (ImGui::Button("Start", ImVec2(280.0f, 36.0f))) {
                        session.SetPlayerIdentity(currentCharRace(), session.Character().classId, charFemale, "", 0,
                                                  "");
                        uiState = UiState::Playing;
                        if (!uiBlocksCapture())
                            setMouseCapture(true);
                        prevCounter = SDL_GetPerformanceCounter();
                        accumulator = 0.0;
                    }
                    if (ImGui::Button("Quit", ImVec2(280.0f, 36.0f))) running = false;
                    ImGui::End();
                } else if (uiState == UiState::Paused) {
                    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Always,
                                            ImVec2(0.5f, 0.5f));
                    ImGui::SetNextWindowBgAlpha(0.88f);
                    ImGui::Begin("Paused", nullptr,
                                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                     ImGuiWindowFlags_AlwaysAutoResize);
                    if (ImGui::Button("Resume", ImVec2(280.0f, 34.0f))) {
                        uiState = UiState::Playing;
                        if (!uiBlocksCapture())
                            setMouseCapture(true);
                        prevCounter = SDL_GetPerformanceCounter();
                        accumulator = 0.0;
                    }
                    if (ImGui::Button("Quick Save (F5)", ImVec2(280.0f, 34.0f))) doQuickSave();
                    if (ImGui::Button("Quick Load (F9)", ImVec2(280.0f, 34.0f))) doQuickLoad();
                    {
                        static int confirmSaveSlot = -1;
                        for (int slot = 1; slot <= 3; ++slot) {
                            const std::string slotPath = openck::GameSession::SaveSlotPath(slot);
                            std::error_code slotEc;
                            const bool slotExists = std::filesystem::exists(std::filesystem::u8path(slotPath), slotEc);
                            const std::string saveLabel =
                                (slotExists && confirmSaveSlot == slot ? "Confirm##save" : "Save Slot ") +
                                (slotExists && confirmSaveSlot == slot ? std::to_string(slot)
                                                                       : std::to_string(slot));
                            if (ImGui::Button((saveLabel + "##s" + std::to_string(slot)).c_str(),
                                              ImVec2(136.0f, 28.0f))) {
                                if (slotExists && confirmSaveSlot != slot) {
                                    confirmSaveSlot = slot;
                                } else {
                                    confirmSaveSlot = -1;
                                    std::string saveError;
                                    if (session.SaveToSlot(slot, &saveError))
                                        session.ShowMessage("Saved slot " + std::to_string(slot));
                                    else
                                        session.ShowMessage("Save failed: " + saveError);
                                }
                            }
                            ImGui::SameLine();
                            if (ImGui::Button(("Load Slot " + std::to_string(slot)).c_str(), ImVec2(136.0f, 28.0f)))
                                (void)loadGameFromPath(slotPath, true);
                        }
                    }
                    if (ImGui::Button("Journal (J)", ImVec2(280.0f, 34.0f))) showJournal = !showJournal;
                    if (ImGui::Button("Inventory (I)", ImVec2(280.0f, 34.0f)) && session.InventoryMenuEnabled())
                        showInventory = !showInventory;
                    if (ImGui::Button("Character / Spells (Tab)", ImVec2(280.0f, 34.0f)) &&
                        session.MagicMenuEnabled())
                        showCharacter = !showCharacter;
                    if (ImGui::Button("World Map (M)", ImVec2(280.0f, 34.0f)) && session.MapMenuEnabled())
                        showMap = !showMap;
                    if (ImGui::CollapsingHeader("Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
                        ImGui::SliderFloat("Mouse sensitivity", &sensitivity, 0.2f, 3.0f);
                        if (ImGui::SliderFloat("Master volume", &volume, 0.0f, 1.0f) && audioInitialized)
                            audio.SetMasterVolume(volume);
                        if (ImGui::Checkbox("Fullscreen", &fullscreen))
                            SDL_SetWindowFullscreen(window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                        if (ImGui::SliderInt("LOD radius (cells)", &viewLodRadius, 0, 8)) {
                            viewLodRadius = openck::ClampLodRadius(viewLodRadius);
                            bool lodChanged = false;
                            std::string lodError;
                            if (openck::SetWorldLodRadius(world, viewLodRadius, lodChanged, lodError)) {
                                worldOptions.lodRadius = viewLodRadius;
                                if (lodChanged) {
                                    std::string meshError;
                                    if (!rebuildMeshes(meshError)) {
                                        session.ShowMessage("LOD rebuild failed: " + meshError);
                                        exitCode = 1;
                                        running = false;
                                    }
                                }
                            } else {
                                session.ShowMessage("LOD update failed: " + lodError);
                            }
                        }
                        if (ImGui::SliderFloat("View distance", &viewDistanceMeters, openck::kMinViewDistanceMeters,
                                               openck::kMaxViewDistanceMeters, "%.0f m")) {
                            viewDistanceMeters = openck::ClampViewDistanceMeters(viewDistanceMeters);
                            renderer.SetViewDistanceMeters(viewDistanceMeters);
                        }
                        if (ImGui::SliderFloat("Fog end scale", &fogEndScale, openck::kMinFogEndScale,
                                               openck::kMaxFogEndScale, "%.2fx")) {
                            fogEndScale = openck::ClampFogEndScale(fogEndScale);
                        }
                        {
                            static const char *kTexDimLabels[] = {"Uncapped", "512", "1024", "2048", "4096"};
                            static const uint32_t kTexDimValues[] = {0u, 512u, 1024u, 2048u, 4096u};
                            const uint32_t curDim = renderer.MaxTextureDim();
                            int texIdx = 2;
                            for (int i = 0; i < 5; ++i) {
                                if (kTexDimValues[i] == curDim) {
                                    texIdx = i;
                                    break;
                                }
                            }
                            if (ImGui::Combo("Max texture size", &texIdx, kTexDimLabels, 5)) {
                                renderer.SetMaxTextureDim(kTexDimValues[texIdx]);
                            }
                            float af = renderer.MaxAnisotropy();
                            if (ImGui::SliderFloat("Anisotropic filter", &af, 1.0f, 16.0f, "%.0fx")) {
                                renderer.SetMaxAnisotropy(af);
                            }
                        }
                        ImGui::TextDisabled("LOD %d cells, far %.0f m, fog x%.2f", viewLodRadius, viewDistanceMeters,
                                            fogEndScale);
                    }
                    if (ImGui::Button("Quit", ImVec2(280.0f, 34.0f))) running = false;
                    if (!session.LastMessage().empty()) ImGui::TextDisabled("%s", session.LastMessage().c_str());
                    ImGui::End();
                }

                const float fadeAlpha = session.ScreenFadeAlpha();
                if (fadeAlpha > 0.001f) {
                    ImDrawList *foreground = ImGui::GetForegroundDrawList();
                    foreground->AddRectFilled(
                        ImVec2(0.0f, 0.0f), display,
                        IM_COL32(0, 0, 0, static_cast<int>(std::clamp(fadeAlpha, 0.0f, 1.0f) * 255.0f)));
                }
                ImGui::Render();
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                if (screenshotRequested) {
                    screenshotRequested = false;
                    int sw = 0, sh = 0;
                    SDL_GL_GetDrawableSize(window, &sw, &sh);
                    if (sw > 0 && sh > 0) {
                        std::vector<unsigned char> pixels(size_t(sw) * size_t(sh) * 4u);
                        glPixelStorei(GL_PACK_ALIGNMENT, 1);
                        glReadBuffer(GL_BACK);
                        glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                        size_t litPixels = 0;
                        std::string shotError;
                        char shotPath[64];
                        std::snprintf(shotPath, sizeof(shotPath), "screenshot_%04d.ppm", ++screenshotSerial);
                        if (WriteScreenshotPpm(shotPath, sw, sh, pixels, litPixels, shotError)) {
                            session.ShowMessage(std::string("Screenshot saved: ") + shotPath);
                            std::printf("saved screenshot %s (%dx%d, lit=%zu)\n", shotPath, sw, sh, litPixels);
                        } else {
                            session.ShowMessage("Screenshot failed: " + shotError);
                        }
                    }
                }
                if (autoSmoke && smokeStage >= 2 && !smokeShotDone && !smokeShotPath.empty()) {
                    int sw = 0, sh = 0;
                    SDL_GL_GetDrawableSize(window, &sw, &sh);
                    if (sw > 0 && sh > 0) {
                        std::vector<unsigned char> pixels(size_t(sw) * size_t(sh) * 4u);
                        glPixelStorei(GL_PACK_ALIGNMENT, 1);
                        glReadBuffer(GL_BACK);
                        glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                        size_t litPixels = 0;
                        std::string shotError;
                        if (WriteScreenshotPpm(smokeShotPath, sw, sh, pixels, litPixels, shotError)) {
                            smokeShotDone = true;
                            std::printf("smoke screenshot lit pixels: %zu / %d (%s)\n", litPixels, sw * sh,
                                        smokeShotPath.c_str());
                        }
                    }
                }
                SDL_GL_SwapWindow(window);
                if (!pendingTravelDestination.empty()) {
                    const std::string destination = pendingTravelDestination;
                    pendingTravelDestination.clear();
                    std::string travelError;
                    if (!session.TravelToDestination(destination, &travelError)) {
                        session.ShowMessage("Travel failed: " + travelError);
                    } else {
                        std::string meshError;
                        if (uploadedRevision != session.WorldRevision() && !rebuildMeshes(meshError)) {
                            session.ShowMessage("Travel mesh error: " + meshError);
                            exitCode = 1;
                            running = false;
                        } else {
                            yaw = session.PlayerYaw();
                            pitch = session.PlayerPitch();
                            jumpQueued = false;
                            accumulator = 0.0;
                            prevCounter = SDL_GetPerformanceCounter();
                        }
                    }
                }
            }
        } while (false);

        if (autoSmoke) {
            std::printf("SMOKE culling: main_culled_last_frame=%llu shadow_culled_last_frame=%llu cached_lights=%zu\n",
                        static_cast<unsigned long long>(renderer.LastFrameCulledInstances()),
                        static_cast<unsigned long long>(renderer.LastFrameShadowCulled()),
                        renderer.CachedLightCount());
            const bool audioOk = audioInitialized && audio.HasDevice();
            const bool musicOk = musicVoice != 0;
            const bool ambientOk = ambientVoice != 0;
            const bool smokeOk = smokeStartOk && smokePauseOk && smokeResumeOk && smokeLookOk &&
                                 smokeCharOk && audioOk && musicOk;
            std::printf("SMOKE: start_click=%d pause=%d resume=%d mouse_look=%d character_panel=%d audio_device=%d "
                        "music_voice=%d ambient_voice=%d backend=%s result=%s\n",
                        smokeStartOk ? 1 : 0, smokePauseOk ? 1 : 0, smokeResumeOk ? 1 : 0, smokeLookOk ? 1 : 0,
                        smokeCharOk ? 1 : 0, audioOk ? 1 : 0, musicOk ? 1 : 0, ambientOk ? 1 : 0,
                        audio.BackendName().c_str(), smokeOk ? "PASS" : "FAIL");
            exitCode = smokeOk ? 0 : 1;
        }

        if (!cli.exitPoseFile.empty() && exitCode == 0 && session.IsInitialized()) {
            std::string poseError;
            if (!WriteExitPoseFile(cli.exitPoseFile, session.CellEditorId(), session.World().cell.gridX,
                                   session.World().cell.gridY, session.PlayerPosition(), session.PlayerYaw(),
                                   session.PlayerPitch(), poseError)) {
                std::fprintf(stderr, "openck_engine: exit pose write failed: %s\n", poseError.c_str());
                exitCode = 1;
            }
        }

        cleanup();
        return exitCode;
    }

    bool PathEndsWithPluginExtension(const std::string &path) {
        std::string lower = path;
        for (char &ch : lower)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return (lower.size() >= 4 &&
                (lower.compare(lower.size() - 4, 4, ".esm") == 0 ||
                 lower.compare(lower.size() - 4, 4, ".esp") == 0 ||
                 lower.compare(lower.size() - 4, 4, ".esl") == 0));
    }

    bool CheckOwnershipForTarget(const std::string &targetPath, const std::vector<std::string> &masterPaths,
                                 const std::string &dataDir, std::string &blockReason) {
        std::string pluginPath = targetPath;
        if (!PathEndsWithPluginExtension(targetPath)) {
            openck::GameManifest manifest;
            std::string manifestError;
            if (!openck::LoadGameManifest(targetPath, manifest, manifestError))
                return true; // let the normal loader report invalid/missing manifests
            pluginPath = manifest.pluginPath;
            if (pluginPath.empty())
                return true;
            if (!dataDir.empty() && !manifest.plugin.empty()) {
                const std::filesystem::path pluginRel = std::filesystem::u8path(manifest.plugin);
                if (!pluginRel.is_absolute()) {
                    std::error_code ec;
                    const std::filesystem::path candidate = std::filesystem::u8path(dataDir) / pluginRel;
                    if (std::filesystem::is_regular_file(candidate, ec))
                        pluginPath = candidate.lexically_normal().generic_string();
                }
            }
        }
        auto verify = [&](const std::string &path) -> bool {
            if (path.empty())
                return true;
            const openck::OwnershipResult check = openck::OwnershipGuard::VerifyExecutionAllowed(path);
            if (!check.allowed) {
                blockReason = check.reason;
                return false;
            }
            return true;
        };
        if (!verify(pluginPath))
            return false;
        for (const std::string &masterPath : masterPaths) {
            if (!verify(masterPath))
                return false;
        }
        const openck::OwnershipInspection inspection = openck::OwnershipGuard::InspectPluginDependencies(pluginPath);
        if (inspection.readable && !inspection.masterNames.empty()) {
            std::vector<std::filesystem::path> searchDirs;
            if (!dataDir.empty())
                searchDirs.push_back(std::filesystem::u8path(dataDir));
            const std::filesystem::path pluginDir = std::filesystem::u8path(pluginPath).parent_path();
            if (!pluginDir.empty())
                searchDirs.push_back(pluginDir);
            for (const std::string &masterName : inspection.masterNames) {
                std::string lowerTarget = masterName;
                for (char &ch : lowerTarget)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                bool resolved = false;
                for (const std::filesystem::path &dir : searchDirs) {
                    std::error_code ec;
                    const std::filesystem::path direct = dir / std::filesystem::u8path(masterName);
                    if (std::filesystem::is_regular_file(direct, ec)) {
                        if (!verify(direct.generic_string()))
                            return false;
                        resolved = true;
                        break;
                    }
                    std::filesystem::directory_iterator it(dir, ec);
                    if (ec)
                        continue;
                    for (const std::filesystem::directory_iterator end; it != end; it.increment(ec)) {
                        if (ec)
                            break;
                        if (!it->is_regular_file(ec))
                            continue;
                        std::string fileName = it->path().filename().u8string();
                        for (char &ch : fileName)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        if (fileName == lowerTarget) {
                            if (!verify(it->path().generic_string()))
                                return false;
                            resolved = true;
                            break;
                        }
                    }
                    if (resolved)
                        break;
                }
            }
        }
        return true;
    }

    void PrintUsage() {
        std::fprintf(stderr,
                     "usage: openck_engine [options] [game.json]\n"
                     "  --game <path/to/game.json|plugin.esm>  run the cell in an OpenGL window\n"
                     "  --headless-load <game.json|plugin.esm> load ESM + NIFs + Jolt collision and verify\n"
                     "  --ship-test [--ship-formid <hex>]  assemble a Starfield GBFM ship and print modules/stats\n"
            "  --star-map [--screenshot <ppm>]   real STDT/PNDT/SUNP star map (requires --game plugin.esm)\n"
            "  --ship-interior                   render/enter the ship's hab + cockpit interior cells\n"
            "  --ship-fire --screenshot <ppm>    scripted in-flight firing shot at target asteroids + HUD\n"
            "  --ship-combat [--screenshot <ppm>] spawn 2 real retail enemy GBFM ships + combat AI\n"
            "  --dock-test [--screenshot <ppm>]  dock with orbital station SM020_TheDen, board & undock\n"
            "  --land-test <planet> --screenshot <ppm> land with PNDT gravity & take off back to orbit\n"
            "  --grav-jump <sys> [--screenshot <ppm>] spool and execute a Starfield grav jump\n"
            "  --player-avatar                   opt-in player avatar rig/visibility (Starfield)\n"
                     "  --cell <editorId>                override start cell\n"
                     "  --play-in-editor                 skip title and enter gameplay immediately\n"
                     "  --spawn <x,y,z>                  PIE spawn position in engine metres\n"
                     "  --no-ground-snap                 keep the exact --spawn pose without floor snapping\n"
                     "  --yaw <rad>                      initial PIE yaw in radians\n"
                     "  --pitch <rad>                    initial PIE pitch in radians (clamped +/-1.5)\n"
                     "  --data-dir <path>                override asset, BSA, loose-file and MAST lookup directory\n"
                     "  --lod-radius <0..8>              distant terrain LOD ring radius in cells (default 3)\n"
                     "  --shadow-res <1024|2048|4096>    cascade shadow map resolution (default 2048)\n"
                     "  --view-distance <100..600>       camera far plane in metres (default 200)\n"
                     "  --fog-end-scale <0.25..2.0>      scale weather fog end; clamped to view distance (default 1.0)\n"
                     "  --master <path>                  master plugin for an overlay .esp (repeatable)\n"
                     "  --exit-pose-file <path>          atomically write PIE exit pose JSON on clean quit\n"
                     "  --screenshot <file.ppm>          capture one rendered frame and exit\n"
                     "  --travel-benchmark <cellA,cellB,...>  load/unload cells in one GL session and report memory\n"
                     "  --auto-smoke [--smoke-shot <file.ppm>]  run scripted interactive UI smoke test and exit\n"
                     "  --settings-smoke                  live-toggle LOD/view/fog settings in one GL session and exit\n"
                     "  --ai-verify <ticks>               step NPC AI for <ticks> frames (1..600) and print ai_verify summary\n"
                     "  --display <index>                place window on SDL display <index> (see --list-displays)\n"
                     "  --list-displays                  list detected video displays and exit\n"
                     "  --hour <0..24>                   initial game hour\n"
                     "  --weather <clear|cloudy|foggy|overcast|rain|thunder|ashstorm|snow|blizzard>\n"
                     "  --headless-ticks <n>             legacy M0 box drop check\n"
                     "  --version                        print version\n");
    }

} // namespace

int main(int argc, char **argv) {
    openck::CrashHandler::Install();
    std::string gamePath, headlessLoadPath, cellOverride, screenshotPath, travelBenchmarkCells;
    float startupHour = std::numeric_limits<float>::quiet_NaN();
    std::string startupWeather;
    bool autoSmoke = false;
    std::string smokeShotPath;
    bool wantHeadlessTicks = false;
    int ticks = 0;
    EngineCliOptions cli;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--version") {
            std::printf("openck_engine %s\n", kEngineVersion);
            return 0;
        }
        if (arg == "--headless-ticks") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--headless-ticks requires a tick count\n");
                return 2;
            }
            char *end = nullptr;
            const long value = std::strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || value < 0 || value > 1000000) {
                std::fprintf(stderr, "invalid --headless-ticks value: %s\n", argv[i]);
                return 2;
            }
            wantHeadlessTicks = true;
            ticks = int(value);
        } else if (arg == "--headless-load" && i + 1 < argc) {
            headlessLoadPath = argv[++i];
        } else if (arg == "--player-avatar") {
            cli.playerAvatar = true;
        } else if (arg == "--ship-test") {
            cli.shipTest = true;
        } else if (arg == "--star-map") {
            cli.starMap = true;
        } else if (arg == "--ship-interior") {
            cli.shipTest = true;
            cli.shipView = 1;
        } else if (arg == "--ship-fire") {
            cli.shipTest = true;
            cli.shipFire = true;
            cli.shipView = 0;
        } else if (arg == "--ship-combat") {
            cli.shipTest = true;
            cli.shipCombat = true;
            cli.shipView = 0;
        } else if (arg == "--dock-test") {
            cli.shipTest = true;
            cli.shipDockTest = true;
            cli.shipDockStationFormId = openck::kStarStationTheDen;
            cli.shipView = 0;
        } else if (arg == "--land-test" && i + 1 < argc) {
            cli.shipTest = true;
            cli.shipView = 0;
            cli.landPlanetTarget = argv[++i];
        } else if (arg == "--grav-jump" && i + 1 < argc) {
            cli.shipTest = true;
            cli.shipView = 0;
            cli.gravJumpTarget = argv[++i];
        } else if (arg == "--ship-formid" && i + 1 < argc) {
            cli.shipFormId = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 0));
            cli.shipTest = true;
        } else if (arg == "--game" && i + 1 < argc) {
            gamePath = argv[++i];
        } else if (arg == "--cell" && i + 1 < argc) {
            cellOverride = argv[++i];
        } else if (arg == "--screenshot" && i + 1 < argc) {
            screenshotPath = argv[++i];
        } else if (arg == "--travel-benchmark" && i + 1 < argc) {
            travelBenchmarkCells = argv[++i];
        } else if (arg == "--hour" && i + 1 < argc) {
            char *end = nullptr;
            const float value = std::strtof(argv[++i], &end);
            if (end == argv[i] || *end != '\0' || !std::isfinite(value)) {
                std::fprintf(stderr, "invalid --hour value\n");
                return 2;
            }
            startupHour = value;
        } else if (arg == "--weather" && i + 1 < argc) {
            startupWeather = argv[++i];
        } else if (arg == "--auto-smoke") {
            autoSmoke = true;
        } else if (arg == "--settings-smoke") {
            cli.settingsSmoke = true;
        } else if (arg == "--smoke-shot" && i + 1 < argc) {
            smokeShotPath = argv[++i];
        } else if (arg == "--play-in-editor") {
            cli.playInEditor = true;
        } else if (arg == "--no-ground-snap") {
            cli.groundSnap = false;
        } else if (arg == "--spawn") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--spawn requires x,y,z\n");
                return 2;
            }
            const std::string value = argv[++i];
            std::string spawnError;
            if (!ParseSpawnArgument(value, cli.spawn, spawnError)) {
                std::fprintf(stderr, "%s\n", spawnError.c_str());
                return 2;
            }
            cli.hasSpawn = true;
        } else if (arg == "--yaw") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--yaw requires a value\n");
                return 2;
            }
            const std::string value = argv[++i];
            if (!ParseFiniteFloat(value, cli.yaw)) {
                std::fprintf(stderr, "invalid --yaw value '%s': expected a finite number\n", value.c_str());
                return 2;
            }
            cli.hasYaw = true;
        } else if (arg == "--pitch") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--pitch requires a value\n");
                return 2;
            }
            const std::string value = argv[++i];
            if (!ParseFiniteFloat(value, cli.pitch)) {
                std::fprintf(stderr, "invalid --pitch value '%s': expected a finite number\n", value.c_str());
                return 2;
            }
            cli.hasPitch = true;
        } else if (arg == "--data-dir") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--data-dir requires a path\n");
                return 2;
            }
            cli.dataDir = argv[++i];
        } else if (arg == "--lang" || arg == "--language") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--lang requires a language code\n");
                return 2;
            }
            cli.stringsLanguage = argv[++i];
        } else if (arg == "--lod-radius") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--lod-radius requires a value 0..8\n");
                return 2;
            }
            char *end = nullptr;
            const long value = std::strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || value < 0 || value > 8) {
                std::fprintf(stderr, "invalid --lod-radius value: %s\n", argv[i]);
                return 2;
            }
            cli.lodRadius = int(value);
        } else if (arg == "--shadow-res") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--shadow-res requires a value 1024..4096\n");
                return 2;
            }
            char *end = nullptr;
            const long value = std::strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || value <= 0 || value > 16384) {
                std::fprintf(stderr, "invalid --shadow-res value: %s\n", argv[i]);
                return 2;
            }
            cli.shadowResolution = openck::ClampShadowResolution(int(value));
        } else if (arg == "--view-distance") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--view-distance requires a value 100..600\n");
                return 2;
            }
            float value = openck::kDefaultViewDistanceMeters;
            if (!ParseFiniteFloat(argv[++i], value)) {
                std::fprintf(stderr, "invalid --view-distance value: %s\n", argv[i]);
                return 2;
            }
            cli.viewDistanceMeters = openck::ClampViewDistanceMeters(value);
        } else if (arg == "--fog-end-scale") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--fog-end-scale requires a value 0.25..2.0\n");
                return 2;
            }
            float value = 1.0f;
            if (!ParseFiniteFloat(argv[++i], value)) {
                std::fprintf(stderr, "invalid --fog-end-scale value: %s\n", argv[i]);
                return 2;
            }
            cli.fogEndScale = openck::ClampFogEndScale(value);
        } else if (arg == "--ai-verify") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--ai-verify requires a tick count 1..600\n");
                return 2;
            }
            const char *raw = argv[++i];
            char *endPtr = nullptr;
            const long aiTicks = std::strtol(raw, &endPtr, 10);
            if (raw == endPtr || *endPtr != '\0' || aiTicks < 1 || aiTicks > 600) {
                std::fprintf(stderr, "invalid --ai-verify value: %s (expected 1..600)\n", raw);
                return 2;
            }
            cli.aiVerifyTicks = static_cast<int>(aiTicks);
        } else if (arg == "--exit-pose-file") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--exit-pose-file requires a path\n");
                return 2;
            }
            cli.exitPoseFile = argv[++i];
        } else if (arg == "--master") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--master requires a path\n");
                return 2;
            }
            cli.masterPaths.push_back(argv[++i]);
        } else if (arg == "--display") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--display requires a display index\n");
                return 2;
            }
            char *endPtr = nullptr;
            const long idx = std::strtol(argv[++i], &endPtr, 10);
            if (endPtr == argv[i] || *endPtr != '\0' || idx < 0 || idx > 64) {
                std::fprintf(stderr, "invalid --display value: %s\n", argv[i]);
                return 2;
            }
            cli.displayIndex = static_cast<int>(idx);
        } else if (arg == "--list-displays") {
            cli.listDisplays = true;
        } else if (!arg.empty() && arg[0] != '-' && gamePath.empty()) {
            gamePath = arg;
        } else {
            PrintUsage();
            return 2;
        }
    }
    if (cli.listDisplays) {
        SDL_SetMainReady();
        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            std::fprintf(stderr, "openck_engine: SDL_Init failed: %s\n", SDL_GetError());
            return 1;
        }
        const int count = SDL_GetNumVideoDisplays();
        for (int d = 0; d < count; ++d) {
            SDL_Rect bounds{};
            SDL_GetDisplayBounds(d, &bounds);
            const char *name = SDL_GetDisplayName(d);
            std::printf("display[%d]: name=\"%s\" bounds=(%d,%d,%dx%d)\n",
                        d, name != nullptr ? name : "", bounds.x, bounds.y, bounds.w, bounds.h);
        }
        SDL_Quit();
        return 0;
    }
    if (!headlessLoadPath.empty()) {
        if (!gamePath.empty()) {
            std::fprintf(stderr, "cannot combine --headless-load and --game\n");
            return 2;
        }
        std::string blockReason;
        if (!CheckOwnershipForTarget(headlessLoadPath, cli.masterPaths, cli.dataDir, blockReason)) {
            std::fprintf(stderr, "Ownership verification failed: %s\n", blockReason.c_str());
            return 2;
        }
        return RunHeadlessLoad(headlessLoadPath, cellOverride, cli);
    }
    if (wantHeadlessTicks) return RunHeadless(ticks);
    if (cli.starMap && gamePath.empty()) {
        std::fprintf(stderr, "--star-map requires --game <plugin.esm>\n");
        return 2;
    }
    if (!gamePath.empty()) {
        std::string blockReason;
        if (!CheckOwnershipForTarget(gamePath, cli.masterPaths, cli.dataDir, blockReason)) {
            std::fprintf(stderr, "Ownership verification failed: %s\n", blockReason.c_str());
            return 2;
        }
        if (cli.starMap)
            return RunStarMapMode(gamePath, screenshotPath, cli);
        if (autoSmoke) {
            // Keep the scripted title-button smoke independent from the player's real saves.
            std::error_code smokeEc;
            const std::filesystem::path smokeSaves =
                std::filesystem::temp_directory_path() / "openck_auto_smoke_saves";
            std::filesystem::remove_all(smokeSaves, smokeEc);
#ifdef _WIN32
            _putenv_s("OPENCK_SAVE_DIR", smokeSaves.u8string().c_str());
#else
            setenv("OPENCK_SAVE_DIR", smokeSaves.u8string().c_str(), 1);
#endif
        }
        return RunGame(gamePath, cellOverride, screenshotPath, startupHour, startupWeather, autoSmoke, smokeShotPath,
                       travelBenchmarkCells, cli);
    }
    PrintUsage();
    return 2;
}
