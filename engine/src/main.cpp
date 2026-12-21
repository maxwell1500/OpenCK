#include "audio/AudioEngine.hpp"
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "render/ImageLoader.hpp"
#include "security/OwnershipGuard.hpp"

#include <SDL.h>
#include <SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

    constexpr float kGravity = openck::PhysicsWorld::Gravity;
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
        std::printf("streamed: cells=%zu terrain_cells=%zu water=%d placeholder_npcs=%zu refs=%zu resolved=%zu "
                    "skipped=%zu\n",
                    world.streamedCells.size(), world.terrainCells, world.hasWater ? 1 : 0, world.placeholderNpcs,
                    streamedRefs, streamedResolved, streamedSkipped);
        std::printf("nifs: models=%zu vertices=%zu triangles=%zu bhk_instances=%zu\n", world.models.size(),
                    totalVertices, totalTriangles, world.nifWithBhk);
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
        const size_t shown = std::min<size_t>(errors.size(), 8);
        for (size_t i = 0; i < shown; ++i)
            std::printf("  error[%zu] x%zu: %s\n", i + 1, errors[i].second, errors[i].first.c_str());
        if (errors.size() > shown)
            std::printf("  ... %zu more error types omitted\n", errors.size() - shown);
    }

    int RunHeadlessLoad(const std::string &gameJson, const std::string &cellOverride) {
        openck::PhysicsWorld::InitializeJolt();
        int exitCode = 0;
        {
            openck::GameWorld world;
            std::string error;
            std::printf("openck_engine %s --headless-load\n", kEngineVersion);
            if (!openck::LoadGameWorld(gameJson, world, error, cellOverride)) {
                std::fprintf(stderr, "openck_engine: headless load failed: %s\n", error.c_str());
                exitCode = 1;
            } else {
                std::printf("manifest: title=\"%s\" plugin=\"%s\" dataDir=\"%s\" startCell=\"%s\"\n",
                            world.manifest.title.c_str(), world.manifest.plugin.c_str(),
                            world.manifest.dataDirPath.c_str(), world.manifest.startCell.c_str());
                std::printf("esm: objects=%zu cells=%zu refs=%zu\n", world.esm.objects.size(), world.esm.cells.size(),
                            TotalEsmRefs(world.esm));
                PrintWorldSummary(world);
                const bool verified = world.directPlugin ? openck::VerifyCellPlayer(world, error)
                                                         : openck::VerifyGameWorld(world, error);
                if (!verified) {
                    std::fprintf(stderr, "FAIL: %s\n", error.c_str());
                    exitCode = 1;
                } else {
                    const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                    std::printf("verify: character=(%.3f, %.3f, %.3f) grounded=%d\n", st.position.x,
                                st.position.y, st.position.z, st.onGround ? 1 : 0);
                    std::printf(world.directPlugin ? "PASS: plugin cell loaded with zero fatal errors\n"
                                                   : "PASS: ESM + NIFs + Jolt collision loaded with zero errors\n");
                }
            }
            std::printf("memory: working_set_mb=%.1f\n", WorkingSetMb());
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

    int RunGame(const std::string &gameJson, const std::string &cellOverride, const std::string &screenshotPath) {
        openck::PhysicsWorld::InitializeJolt();
        openck::GameSession session;
        std::string error;
        if (!session.Initialize(gameJson, &error, cellOverride)) {
            std::fprintf(stderr, "openck_engine: load failed: %s\n", error.c_str());
            openck::PhysicsWorld::ShutdownJolt();
            return 1;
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
        uint64_t uploadedRevision = 0;
        openck::AudioEngine audio;
        bool audioInitialized = false;
        int exitCode = 1;

        auto destroyMeshes = [&]() {
            for (auto &entry : meshCache) renderer.DestroyMesh(entry.second);
            meshCache.clear();
            cachedKeys.clear();
            meshes.clear();
            for (auto &entry : characterMeshCache) renderer.DestroyMesh(entry.second);
            characterMeshCache.clear();
            cachedCharacterKeys.clear();
            characterMeshes.clear();
        };

        auto rebuildMeshes = [&](std::string &meshError) -> bool {
            openck::GameWorld &world = session.World();
            std::vector<std::string> newKeys;
            newKeys.reserve(world.models.size());
            for (const openck::GameModel &model : world.models) {
                std::string key = model.relativePath;
                for (char &ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                newKeys.push_back(std::move(key));
            }
            const openck::MeshCachePlan plan = openck::PlanMeshCacheUpdate(cachedKeys, newKeys);
            for (const std::string &removed : plan.removedKeys) {
                auto it = meshCache.find(removed);
                if (it != meshCache.end()) {
                    renderer.DestroyMesh(it->second);
                    meshCache.erase(it);
                }
            }
            meshes.resize(world.models.size());
            for (size_t i = 0; i < world.models.size(); ++i) {
                auto it = meshCache.find(newKeys[i]);
                if (it == meshCache.end()) {
                    openck::RenderMesh mesh;
                    if (!renderer.CreateModelMesh(world.models[i].nif, world.manifest.dataDirPath, mesh, meshError,
                                                  &world.bsaArchives)) {
                        std::fprintf(stderr, "openck_engine: mesh upload failed for '%s': %s\n",
                                     world.models[i].relativePath.c_str(), meshError.c_str());
                        meshes.clear();
                        return false;
                    }
                    it = meshCache.emplace(newKeys[i], std::move(mesh)).first;
                }
                meshes[i] = it->second;
            }
            std::printf("mesh cache: uploaded=%zu removed=%zu resident=%zu\n", plan.uploadIndices.size(),
                        plan.removedKeys.size(), meshCache.size());
            cachedKeys = std::move(newKeys);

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
            for (size_t i = 0; i < world.characterModels.size(); ++i) {
                auto it = characterMeshCache.find(newCharacterKeys[i]);
                if (it == characterMeshCache.end()) {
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
                    std::vector<openck::SkinnedMeshRange> ranges;
                    ranges.reserve(model.mesh.shapes.size());
                    for (const openck::NifShape &shape : model.mesh.shapes) {
                        openck::SkinnedMeshRange range;
                        range.firstIndex = shape.firstIndex;
                        range.indexCount = shape.indexCount;
                        range.diffuseTexture = shape.diffuseTexture;
                        ranges.push_back(std::move(range));
                    }
                    openck::RenderMesh mesh;
                    if (!renderer.CreateSkinnedModelMesh(skinnedVertices, model.mesh.indices, ranges,
                                                         world.manifest.dataDirPath, mesh, meshError,
                                                         &world.bsaArchives)) {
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
            uploadedRevision = session.WorldRevision();
            return true;
        };

        auto buildSkinnedDraws = [&]() {
            std::vector<openck::SkinnedDraw> draws;
            openck::GameWorld &world = session.World();
            for (const openck::GameInstance &inst : world.cell.instances) {
                if (!inst.assembledCharacter || inst.collected)
                    continue;
                const openck::CharacterInstance *ci = world.FindCharacterForInstance(inst);
                if (ci == nullptr || ci->modelIndex >= characterMeshes.size() ||
                    ci->modelIndex >= world.characterModels.size())
                    continue;
                const openck::RenderMesh &mesh = characterMeshes[ci->modelIndex];
                if (mesh.vao == 0 || !mesh.skinned)
                    continue;
                std::vector<openck::anim::Mat4> worldMats;
                std::vector<openck::anim::Mat4> palette;
                bool ok = false;
                if (ci->anim)
                    ok = ci->anim->EvaluatePalette(worldMats, palette);
                if (!ok || palette.empty()) {
                    const openck::CharacterAnimSet *set =
                        world.FindCharacterAnimSet(world.characterModels[ci->modelIndex].skeletonKind);
                    if (set == nullptr)
                        continue;
                    std::vector<openck::anim::Transform> local;
                    local.reserve(set->skeleton.bones.size());
                    for (const openck::anim::Bone &bone : set->skeleton.bones)
                        local.push_back(bone.localBindPose);
                    ok = set->skeleton.EvaluatePalette(local, worldMats, palette);
                }
                if (!ok || palette.empty())
                    continue;
                openck::SkinnedDraw draw;
                draw.mesh = &mesh;
                draw.position = inst.position;
                draw.rotation = inst.rotation;
                draw.bonePalette = std::move(palette);
                draws.push_back(std::move(draw));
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
        auto triggerSfx = [&](const char *relative) {
            if (!audioInitialized)
                return;
            const std::string &dataDir = session.World().manifest.dataDirPath;
            if (dataDir.empty())
                return;
            audio.TriggerSfx(dataDir + "/" + relative);
        };

        do {
            SDL_SetMainReady();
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
            window = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                      session.World().manifest.windowWidth, session.World().manifest.windowHeight,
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

            if (!renderer.Initialize(error)) {
                std::fprintf(stderr, "openck_engine: renderer init failed: %s\n", error.c_str());
                break;
            }
            rendererInit = true;
            if (!rebuildMeshes(error)) break;

            if (!screenshotPath.empty()) {
                // Settle dynamic pickups then capture a clean frame (no ImGui overlay).
                openck::GameWorld &world = session.World();
                openck::CharacterInput idle;
                for (int i = 0; i < 30; ++i) {
                    world.physics.SetCharacterInput(world.player, idle);
                    world.physics.StepFixed();
                }
                openck::SyncDynamicInstances(world);
                const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                int dw = 0, dh = 0;
                SDL_GL_GetDrawableSize(window, &dw, &dh);
                openck::RenderCamera camera;
                camera.eye = {st.position.x, st.position.y + 1.5f, st.position.z};
                camera.yaw = 0.0f;
                camera.pitch = -0.04f;
                // Frame an assembled character with a clear line of sight so the screenshot shows real bodies.
                std::vector<const openck::GameInstance *> characterInstances;
                for (const openck::GameInstance &inst : world.cell.instances) {
                    if (inst.assembledCharacter && !inst.collected && world.IsInActiveCell(inst))
                        characterInstances.push_back(&inst);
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
                const std::vector<openck::SkinnedDraw> skinnedDraws = buildSkinnedDraws();
                const openck::RenderEnvironment screenshotEnvironment = session.CurrentEnvironment();
                renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &screenshotEnvironment);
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
                renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &screenshotEnvironment);
                glFinish();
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
                exitCode = 0;
                break;
            }

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::StyleColorsDark();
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
            UiState uiState = UiState::Title;
            float yaw = session.PlayerYaw();
            float pitch = session.PlayerPitch();
            float sensitivity = 1.0f;
            float volume = 1.0f;
            bool fullscreen = false;
            bool running = true;
            bool jumpQueued = false;
            bool showJournal = false;
            bool showCharacter = false;
            bool showInventory = false;
            bool showBarterWindow = false;
            bool showTravelWindow = false;
            bool relativeMouse = false;
            double accumulator = 0.0;
            Uint64 freq = SDL_GetPerformanceFrequency();
            Uint64 prevCounter = SDL_GetPerformanceCounter();
            unsigned long long frames = 0;
            double fpsTimer = 0.0;
            int fpsValue = 0;

            auto doQuickSave = [&]() {
                std::string saveError;
                if (session.QuickSave(&saveError))
                    session.ShowMessage("Quick saved");
                else
                    session.ShowMessage("Quick save failed: " + saveError);
            };
            auto doQuickLoad = [&]() {
                std::string loadError;
                if (!session.QuickLoad(&loadError)) {
                    session.ShowMessage("Quick load failed: " + loadError);
                    return;
                }
                std::string meshError;
                if (uploadedRevision != session.WorldRevision() && !rebuildMeshes(meshError)) {
                    session.ShowMessage("Quick load mesh error: " + meshError);
                    return;
                }
                yaw = session.PlayerYaw();
                pitch = session.PlayerPitch();
            };

            exitCode = 0;
            while (running) {
                session.SetPlayerAim(yaw, pitch);
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (imguiInit) ImGui_ImplSDL2_ProcessEvent(&event);
                    if (event.type == SDL_QUIT) {
                        running = false;
                    } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        running = false;
                    } else if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                        const SDL_Keycode sym = event.key.keysym.sym;
                        if (sym == SDLK_ESCAPE) {
                            if (uiState == UiState::Playing) {
                                uiState = UiState::Paused;
                                relativeMouse = false;
                                SDL_SetRelativeMouseMode(SDL_FALSE);
                            } else if (uiState == UiState::Paused) {
                                uiState = UiState::Playing;
                                relativeMouse = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;
                                prevCounter = SDL_GetPerformanceCounter();
                                accumulator = 0.0;
                            }
                        } else if (sym == SDLK_F5 && uiState != UiState::Title) {
                            doQuickSave();
                        } else if (sym == SDLK_F9 && uiState != UiState::Title) {
                            doQuickLoad();
                        } else if (sym == SDLK_j && uiState != UiState::Title) {
                            showJournal = !showJournal;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (sym == SDLK_TAB && uiState != UiState::Title) {
                            showCharacter = !showCharacter;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (sym == SDLK_i && uiState != UiState::Title) {
                            showInventory = !showInventory;
                            triggerSfx("Sound/OpenCK/UI/Click");
                        } else if (uiState == UiState::Playing) {
                            if (sym == SDLK_SPACE) {
                                jumpQueued = true;
                            } else if (sym == SDLK_r) {
                                session.Reload();
                            } else if (sym == SDLK_e) {
                                if (session.Dialogue().active)
                                    session.EndDialogue();
                                else
                                    session.Interact();
                                triggerSfx("Sound/OpenCK/UI/Interact");
                            } else if (sym == SDLK_c) {
                                std::string castError;
                                if (session.CastActiveSpell(&castError))
                                    triggerSfx("Sound/OpenCK/Combat/Cast");
                                else
                                    session.ShowMessage("Cast failed: " + castError);
                            } else if (sym == SDLK_x) {
                                if (session.CycleSpell(1)) {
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
                    } else if (event.type == SDL_MOUSEMOTION && uiState == UiState::Playing && relativeMouse) {
                        yaw += float(event.motion.xrel) * 0.0022f * sensitivity;
                        pitch -= float(event.motion.yrel) * 0.0022f * sensitivity;
                        pitch = std::max(-1.5f, std::min(1.5f, pitch));
                        session.SetPlayerAim(yaw, pitch);
                    } else if (event.type == SDL_MOUSEBUTTONDOWN && uiState == UiState::Playing &&
                               event.button.button == SDL_BUTTON_LEFT && !session.Dialogue().active) {
                        if (session.Genre() == openck::GenreMode::Rpg)
                            session.MeleeAttack();
                        else
                            session.FireWeapon();
                        triggerSfx("Sound/OpenCK/Combat/Hit");
                    }
                }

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
                    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
                    const bool alive = !session.Stats().dead;
                    const float fwdInput =
                        alive ? ((keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f))
                              : 0.0f;
                    const float strafeInput =
                        alive ? ((keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f))
                              : 0.0f;
                    const bool crouch = alive && (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_C]);
                    openck::CharacterInput input;
                    input.crouch = crouch;
                    const float fwdX = std::sin(yaw), fwdZ = -std::cos(yaw);
                    const float rightX = std::cos(yaw), rightZ = std::sin(yaw);
                    float moveX = fwdX * fwdInput + rightX * strafeInput;
                    float moveZ = fwdZ * fwdInput + rightZ * strafeInput;
                    const float moveLen = std::sqrt(moveX * moveX + moveZ * moveZ);
                    if (moveLen > 1.0e-4f) {
                        const float speed = crouch ? 1.8f : 3.4f;
                        moveX = moveX / moveLen * speed;
                        moveZ = moveZ / moveLen * speed;
                        input.velocity = {moveX, 0.0f, moveZ};
                    }
                    int steps = 0;
                    while (accumulator >= double(openck::PhysicsWorld::FixedDeltaSeconds) && steps < 8) {
                        input.jump = jumpQueued || (session.IsSwimming() && keys[SDL_SCANCODE_SPACE]);
                        jumpQueued = false;
                        world.physics.SetCharacterInput(world.player, input);
                        world.physics.StepFixed();
                        session.Update(float(openck::PhysicsWorld::FixedDeltaSeconds));
                        accumulator -= double(openck::PhysicsWorld::FixedDeltaSeconds);
                        ++steps;
                    }
                    if (steps == 8) accumulator = 0.0;
                    openck::SyncDynamicInstances(world);
                } else {
                    jumpQueued = false;
                }

                const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                int dw = 0, dh = 0;
                SDL_GL_GetDrawableSize(window, &dw, &dh);
                openck::RenderCamera camera;
                camera.eye = {st.position.x, st.position.y + (st.crouching ? 1.0f : 1.5f), st.position.z};
                camera.yaw = yaw;
                camera.pitch = std::max(-1.5f, std::min(1.5f, pitch + session.RecoilOffset()));
                camera.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                const std::vector<openck::SkinnedDraw> skinnedDraws = buildSkinnedDraws();
                if (audioInitialized)
                    audio.SetListenerPosition({st.position.x, st.position.y + 1.5f, st.position.z});
                const openck::RenderEnvironment environment = session.CurrentEnvironment();
                renderer.RenderFrame(world, meshes, camera, dw, dh, skinnedDraws, &environment);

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

                    ImGui::SetNextWindowPos(ImVec2(14.0f, 14.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowBgAlpha(0.58f);
                    ImGui::Begin("##hud", nullptr,
                                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                     ImGuiWindowFlags_AlwaysAutoResize);
                    ImGui::Text("%s - %s", world.manifest.title.c_str(), world.cell.name.c_str());
                    ImGui::Text("Genre: %s  FPS: %d  pos: (%.2f, %.2f, %.2f)  grounded: %s", GenreModeName(genre),
                                fpsValue, st.position.x, st.position.y, st.position.z, st.onGround ? "yes" : "no");
                    if (session.IsSwimming())
                        ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "Swimming  (Space up / Ctrl dive)");
                    char label[80];
                    std::snprintf(label, sizeof(label), "HP %.0f / %.0f", ps.health, ps.maxHealth);
                    ImGui::ProgressBar(ps.maxHealth > 0.0f ? std::max(0.0f, std::min(1.0f, ps.health / ps.maxHealth))
                                                           : 0.0f,
                                       ImVec2(210.0f, 14.0f), label);
                    std::snprintf(label, sizeof(label), "MP %.0f / %.0f", ps.magicka, ps.maxMagicka);
                    ImGui::ProgressBar(ps.maxMagicka > 0.0f
                                           ? std::max(0.0f, std::min(1.0f, ps.magicka / ps.maxMagicka))
                                           : 0.0f,
                                       ImVec2(210.0f, 14.0f), label);
                    std::snprintf(label, sizeof(label), "Fatigue %.0f / %.0f", ps.stamina, ps.maxStamina);
                    ImGui::ProgressBar(ps.maxStamina > 0.0f
                                           ? std::max(0.0f, std::min(1.0f, ps.stamina / ps.maxStamina))
                                           : 0.0f,
                                       ImVec2(210.0f, 14.0f), label);
                    if (genre != openck::GenreMode::Rpg) {
                        ImGui::Text("Ammo: %d / %d", session.MagazineAmmo(), session.MagazineSize());
                        if (session.IsReloading()) {
                            const float progress = std::max(
                                0.0f, std::min(1.0f, 1.0f - session.ReloadTimer() / openck::GameSession::kReloadDuration));
                            std::snprintf(label, sizeof(label), "Reloading %.1fs", std::max(0.0f, session.ReloadTimer()));
                            ImGui::ProgressBar(progress, ImVec2(210.0f, 14.0f), label);
                        } else {
                            ImGui::TextUnformatted("R: Reload");
                        }
                    }
                    if (genre != openck::GenreMode::Shooter)
                        ImGui::Text("Lv %d  XP %d / %d", ps.level, ps.xp, session.XpForNextLevel());
                    if (ps.dead) ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "You are dead");
                    const std::vector<std::string> &notes = session.Notifications();
                    if (!notes.empty()) {
                        ImGui::Separator();
                        for (const std::string &note : notes) ImGui::TextUnformatted(note.c_str());
                    }
                    ImGui::TextDisabled("WASD move | LMB attack | R reload | E interact | C cast | X spell | T rest | P potion | J journal | I inventory | Tab character | Esc pause");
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
                        }
                        ImGui::Separator();
                        if (ImGui::Button("End conversation (E)"))
                            session.EndDialogue();
                        ImGui::End();
                    }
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
                        bool anyItems = false;
                        for (const char *category : kCategories) {
                            const std::map<std::string, int> items = session.Items(category);
                            for (const auto &item : items) {
                                if (item.second <= 0)
                                    continue;
                                anyItems = true;
                                ImGui::Text("%s x%d (%.1f, %d gold)", itemName(item.first).c_str(), item.second,
                                            session.ItemWeight(item.first), session.ItemValue(item.first));
                                const std::string equipSlot = session.EquipSlotForItem(item.first);
                                const std::string categoryName(category);
                                const std::string buttonSuffix = "##" + categoryName + item.first;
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
                                }
                                if (ImGui::Button(("Drop" + buttonSuffix).c_str())) {
                                    const int dropped = item.second;
                                    if (session.RemoveItem(item.first, dropped))
                                        session.ShowMessage("Dropped " + itemName(item.first) + " x" +
                                                            std::to_string(dropped));
                                }
                            }
                        }
                        if (!anyItems)
                            ImGui::TextDisabled("Inventory is empty");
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
                    const std::map<std::string, int> items = panel.items;
                    if (items.empty()) {
                        ImGui::TextDisabled("Container is empty");
                    } else {
                        for (const auto &item : items) {
                            const openck::EsmObject *obj = world.esm.FindObjectByEditorId(item.first);
                            const std::string label = obj != nullptr && !obj->fullName.empty() ? obj->fullName
                                                                                               : item.first;
                            ImGui::Text("%s x%d (%.1f, %d gold)", label.c_str(), item.second,
                                        session.ItemWeight(item.first), session.ItemValue(item.first));
                            ImGui::SameLine();
                            if (ImGui::Button(("Take##" + item.first).c_str())) {
                                std::string takeError;
                                if (!session.TakeContainerItem(item.first, -1, &takeError))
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
                    ImGui::Separator();
                    if (ImGui::CollapsingHeader("Merchant Stock", ImGuiTreeNodeFlags_DefaultOpen)) {
                        const std::map<std::string, int> stock = session.MerchantStock();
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
                                if (!session.BuyFromMerchant(item.first, 1, &buyError))
                                    session.ShowMessage(buyError);
                            }
                        }
                    }
                    if (ImGui::CollapsingHeader("Sell Inventory", ImGuiTreeNodeFlags_DefaultOpen)) {
                        static const char *kCategories[] = {"WEAP", "ARMO", "CLOT", "ALCH", "MISC", "BOOK",
                                                            "INGR", "LOCK", "PROB", "REPA", "AMMO"};
                        for (const char *category : kCategories) {
                            const std::map<std::string, int> items = session.Items(category);
                            for (const auto &item : items) {
                                if (item.second <= 0)
                                    continue;
                                const openck::EsmObject *obj = world.esm.FindObjectByEditorId(item.first);
                                const std::string label = obj != nullptr && !obj->fullName.empty()
                                                              ? obj->fullName
                                                              : item.first;
                                const int price = session.DialogueSellPrice(item.first);
                                ImGui::Text("%s x%d - %d gold", label.c_str(), item.second,
                                            std::max(0, price));
                                ImGui::SameLine();
                                if (price >= 0 && ImGui::Button(("Sell##" + item.first).c_str())) {
                                    std::string sellError;
                                    if (!session.SellToMerchant(item.first, 1, &sellError))
                                        session.ShowMessage(sellError);
                                }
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
                        if (ImGui::Button(destination.c_str())) {
                            std::string travelError;
                            if (!session.TravelToDestination(destination, &travelError)) {
                                session.ShowMessage("Travel failed: " + travelError);
                            } else {
                                showTravelWindow = false;
                                showBarterWindow = false;
                            }
                        }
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
                    if (ImGui::Button("Start", ImVec2(280.0f, 36.0f))) {
                        uiState = UiState::Playing;
                        relativeMouse = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;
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
                        relativeMouse = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;
                        prevCounter = SDL_GetPerformanceCounter();
                        accumulator = 0.0;
                    }
                    if (ImGui::Button("Quick Save (F5)", ImVec2(280.0f, 34.0f))) doQuickSave();
                    if (ImGui::Button("Quick Load (F9)", ImVec2(280.0f, 34.0f))) doQuickLoad();
                    if (ImGui::Button("Journal (J)", ImVec2(280.0f, 34.0f))) showJournal = !showJournal;
                    if (ImGui::Button("Inventory (I)", ImVec2(280.0f, 34.0f))) showInventory = !showInventory;
                    if (ImGui::Button("Character / Spells (Tab)", ImVec2(280.0f, 34.0f)))
                        showCharacter = !showCharacter;
                    if (ImGui::CollapsingHeader("Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
                        ImGui::SliderFloat("Mouse sensitivity", &sensitivity, 0.2f, 3.0f);
                        if (ImGui::SliderFloat("Master volume", &volume, 0.0f, 1.0f) && audioInitialized)
                            audio.SetMasterVolume(volume);
                        if (ImGui::Checkbox("Fullscreen", &fullscreen))
                            SDL_SetWindowFullscreen(window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                    }
                    if (ImGui::Button("Quit", ImVec2(280.0f, 34.0f))) running = false;
                    if (!session.LastMessage().empty()) ImGui::TextDisabled("%s", session.LastMessage().c_str());
                    ImGui::End();
                }

                ImGui::Render();
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                SDL_GL_SwapWindow(window);
            }
        } while (false);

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

    bool CheckOwnershipForTarget(const std::string &targetPath, std::string &blockReason) {
        std::string pluginPath = targetPath;
        if (!PathEndsWithPluginExtension(targetPath)) {
            openck::GameManifest manifest;
            std::string manifestError;
            if (!openck::LoadGameManifest(targetPath, manifest, manifestError))
                return true; // let the normal loader report invalid/missing manifests
            pluginPath = manifest.pluginPath;
            if (pluginPath.empty())
                return true;
        }
        const openck::OwnershipResult check = openck::OwnershipGuard::VerifyExecutionAllowed(pluginPath);
        if (!check.allowed) {
            blockReason = check.reason;
            return false;
        }
        return true;
    }

    void PrintUsage() {
        std::fprintf(stderr,
                     "usage: openck_engine [options] [game.json]\n"
                     "  --game <path/to/game.json|plugin.esm>  run the cell in an OpenGL window\n"
                     "  --headless-load <game.json|plugin.esm> load ESM + NIFs + Jolt collision and verify\n"
                     "  --cell <editorId>                override start cell\n"
                     "  --screenshot <file.ppm>          capture one rendered frame and exit\n"
                     "  --headless-ticks <n>             legacy M0 box drop check\n"
                     "  --version                        print version\n");
    }

} // namespace

int main(int argc, char **argv) {
    std::string gamePath, headlessLoadPath, cellOverride, screenshotPath;
    bool wantHeadlessTicks = false;
    int ticks = 0;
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
        } else if (arg == "--game" && i + 1 < argc) {
            gamePath = argv[++i];
        } else if (arg == "--cell" && i + 1 < argc) {
            cellOverride = argv[++i];
        } else if (arg == "--screenshot" && i + 1 < argc) {
            screenshotPath = argv[++i];
        } else if (!arg.empty() && arg[0] != '-' && gamePath.empty()) {
            gamePath = arg;
        } else {
            PrintUsage();
            return 2;
        }
    }
    if (!headlessLoadPath.empty()) {
        if (!gamePath.empty()) {
            std::fprintf(stderr, "cannot combine --headless-load and --game\n");
            return 2;
        }
        std::string blockReason;
        if (!CheckOwnershipForTarget(headlessLoadPath, blockReason)) {
            std::fprintf(stderr, "Ownership verification failed: %s\n", blockReason.c_str());
            return 2;
        }
        return RunHeadlessLoad(headlessLoadPath, cellOverride);
    }
    if (wantHeadlessTicks) return RunHeadless(ticks);
    if (!gamePath.empty()) {
        std::string blockReason;
        if (!CheckOwnershipForTarget(gamePath, blockReason)) {
            std::fprintf(stderr, "Ownership verification failed: %s\n", blockReason.c_str());
            return 2;
        }
        return RunGame(gamePath, cellOverride, screenshotPath);
    }
    PrintUsage();
    return 2;
}
