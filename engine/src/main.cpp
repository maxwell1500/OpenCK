#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "render/ImageLoader.hpp"

#include <SDL.h>
#include <SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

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
                std::printf("openck_engine 3.0.0-m3 headless: ticks=%d dt=1/60s gravity=%.2f\n", ticks, kGravity);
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

    int RunHeadlessLoad(const std::string &gameJson, const std::string &cellOverride) {
        openck::PhysicsWorld::InitializeJolt();
        int exitCode = 0;
        {
            openck::GameWorld world;
            std::string error;
            std::printf("openck_engine 3.0.0-m3 --headless-load\n");
            if (!openck::LoadGameWorld(gameJson, world, error, cellOverride)) {
                std::fprintf(stderr, "openck_engine: headless load failed: %s\n", error.c_str());
                exitCode = 1;
            } else {
                size_t totalVertices = 0, totalTriangles = 0;
                for (const openck::GameModel &model : world.models) {
                    totalVertices += model.nif.vertexCount;
                    totalTriangles += model.nif.triangleCount;
                }
                std::printf("manifest: title=\"%s\" plugin=\"%s\" dataDir=\"%s\" startCell=\"%s\"\n",
                            world.manifest.title.c_str(), world.manifest.plugin.c_str(),
                            world.manifest.dataDirPath.c_str(), world.manifest.startCell.c_str());
                std::printf("esm: objects=%zu cells=%zu refs=%zu\n", world.esm.objects.size(), world.esm.cells.size(),
                            TotalEsmRefs(world.esm));
                std::printf("cell: %s (%s) refs=%zu instances=%zu skipped=%zu\n", world.cell.editorId.c_str(),
                            world.cell.name.c_str(), world.esmRefCount, world.resolvedRefCount, world.skippedRefCount);
                std::printf("nifs: models=%zu vertices=%zu triangles=%zu bhk_instances=%zu\n", world.models.size(),
                            totalVertices, totalTriangles, world.nifWithBhk);
                std::printf("jolt: static_bodies=%zu dynamic_bodies=%zu character_spawned=%d\n", world.staticBodies,
                            world.dynamicBodies, world.player.IsValid() ? 1 : 0);
                if (!openck::VerifyGameWorld(world, error)) {
                    std::fprintf(stderr, "FAIL: %s\n", error.c_str());
                    exitCode = 1;
                } else {
                    const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                    std::printf("verify: character=(%.3f, %.3f, %.3f) grounded=%d wall_stop_z=%.3f\n", st.position.x,
                                st.position.y, st.position.z, st.onGround ? 1 : 0, st.position.z);
                    std::printf("PASS: ESM + NIFs + Jolt collision loaded with zero errors\n");
                }
            }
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
        openck::GameWorld world;
        std::string error;
        if (!openck::LoadGameWorld(gameJson, world, error, cellOverride)) {
            std::fprintf(stderr, "openck_engine: load failed: %s\n", error.c_str());
            openck::PhysicsWorld::ShutdownJolt();
            return 1;
        }

        bool sdlInit = false, windowCreated = false, contextCreated = false, rendererInit = false, imguiInit = false;
        SDL_Window *window = nullptr;
        SDL_GLContext glContext = nullptr;
        openck::GlRenderer renderer;
        std::vector<openck::RenderMesh> meshes(world.models.size());
        size_t meshCount = 0;
        int exitCode = 1;

        auto cleanup = [&]() {
            for (openck::RenderMesh &mesh : meshes) renderer.DestroyMesh(mesh);
            meshes.clear();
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
                                      (world.manifest.title.empty() ? world.cell.editorId : world.manifest.title);
            window = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                      world.manifest.windowWidth, world.manifest.windowHeight,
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
            for (size_t i = 0; i < world.models.size(); ++i) {
                if (!renderer.CreateModelMesh(world.models[i].nif, world.manifest.dataDirPath, meshes[i], error)) {
                    std::fprintf(stderr, "openck_engine: mesh upload failed for '%s': %s\n",
                                 world.models[i].relativePath.c_str(), error.c_str());
                    break;
                }
                ++meshCount;
            }
            if (meshCount != world.models.size()) break;

            if (!screenshotPath.empty()) {
                // Settle dynamic pickups then capture a clean frame (no ImGui overlay).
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
                camera.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                renderer.RenderFrame(world, meshes, camera, dw, dh);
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
                std::printf("openck_engine 3.0.0-m3 screenshot: %s (%dx%d, gl=%s, renderer=%s)\n", screenshotPath.c_str(),
                            dw, dh, renderer.GlVersion().c_str(), renderer.GlRendererName().c_str());
                std::printf("screenshot lit pixels: %zu / %d\n", litPixels, dw * dh);
                exitCode = 0;
                break;
            }

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::StyleColorsDark();
            ImGui_ImplSDL2_InitForOpenGL(window, glContext);
            ImGui_ImplOpenGL3_Init("#version 330 core");
            imguiInit = true;

            if (SDL_SetRelativeMouseMode(SDL_TRUE) != 0) {
                std::fprintf(stderr, "openck_engine: warning: relative mouse mode unavailable: %s\n", SDL_GetError());
            }
            std::printf("openck_engine 3.0.0-m3: cell '%s' (%s), refs=%zu, models=%zu, jolt static=%zu dynamic=%zu\n",
                        world.cell.editorId.c_str(), world.cell.name.c_str(), world.resolvedRefCount, world.models.size(),
                        world.staticBodies, world.dynamicBodies);
            std::printf("GL_VERSION=%s GL_RENDERER=%s\n", renderer.GlVersion().c_str(), renderer.GlRendererName().c_str());

            float yaw = 0.0f, pitch = 0.0f;
            bool relativeMouse = true;
            bool jumpQueued = false;
            bool running = true;
            double accumulator = 0.0;
            Uint64 freq = SDL_GetPerformanceFrequency();
            Uint64 prevCounter = SDL_GetPerformanceCounter();
            unsigned long long frames = 0;
            double fpsTimer = 0.0;
            int fpsValue = 0;
            size_t sceneVertices = 0, sceneTriangles = 0;
            for (const openck::GameModel &model : world.models) {
                sceneVertices += model.nif.vertexCount;
                sceneTriangles += model.nif.triangleCount;
            }

            while (running) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (imguiInit) ImGui_ImplSDL2_ProcessEvent(&event);
                    if (event.type == SDL_QUIT) {
                        running = false;
                    } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        running = false;
                    } else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) {
                        running = false;
                    } else if (event.type == SDL_MOUSEMOTION && relativeMouse) {
                        yaw += float(event.motion.xrel) * 0.0022f;
                        pitch -= float(event.motion.yrel) * 0.0022f;
                        pitch = std::max(-1.5f, std::min(1.5f, pitch));
                    } else if (event.type == SDL_MOUSEBUTTONDOWN && !relativeMouse) {
                        relativeMouse = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;
                    } else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_SPACE &&
                               !event.key.repeat) {
                        jumpQueued = true;
                    }
                }

                const Uint64 now = SDL_GetPerformanceCounter();
                double dt = double(now - prevCounter) / double(freq ? freq : 1);
                prevCounter = now;
                if (dt > 0.1) dt = 0.1;
                accumulator += dt;
                fpsTimer += dt;
                ++frames;
                if (fpsTimer >= 0.5) {
                    fpsValue = int(double(frames) / fpsTimer);
                    frames = 0;
                    fpsTimer = 0.0;
                }

                const Uint8 *keys = SDL_GetKeyboardState(nullptr);
                const float fwdInput = (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f);
                const float strafeInput = (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f);
                const bool crouch = keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_C];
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
                    input.jump = jumpQueued;
                    jumpQueued = false;
                    world.physics.SetCharacterInput(world.player, input);
                    world.physics.StepFixed();
                    accumulator -= double(openck::PhysicsWorld::FixedDeltaSeconds);
                    ++steps;
                }
                if (steps == 8) accumulator = 0.0;
                openck::SyncDynamicInstances(world);

                const openck::CharacterState st = world.physics.GetCharacterState(world.player);
                int dw = 0, dh = 0;
                SDL_GL_GetDrawableSize(window, &dw, &dh);
                openck::RenderCamera camera;
                camera.eye = {st.position.x, st.position.y + (st.crouching ? 1.0f : 1.5f), st.position.z};
                camera.yaw = yaw;
                camera.pitch = pitch;
                camera.aspect = dh > 0 ? float(dw) / float(dh) : 1.0f;
                renderer.RenderFrame(world, meshes, camera, dw, dh);

                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL2_NewFrame();
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowBgAlpha(0.65f);
                ImGui::Begin("OpenCK Engine 3.0", nullptr, ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize);
                ImGui::Text("%s - %s (%s)", world.manifest.title.c_str(), world.cell.name.c_str(),
                            world.cell.editorId.c_str());
                ImGui::Text("FPS: %d  pos: (%.2f, %.2f, %.2f)  grounded: %s", fpsValue, st.position.x, st.position.y,
                            st.position.z, st.onGround ? "yes" : "no");
                ImGui::Text("Jolt bodies: %zu static, %zu dynamic  models: %zu (%zu verts, %zu tris)", world.staticBodies,
                            world.dynamicBodies, world.models.size(), sceneVertices, sceneTriangles);
                ImGui::Text("WASD move | Mouse look | Space jump | Ctrl/C crouch | Esc quit");
                ImGui::End();
                ImGui::Render();
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                SDL_GL_SwapWindow(window);
            }
            exitCode = 0;
        } while (false);

        cleanup();
        return exitCode;
    }

    void PrintUsage() {
        std::fprintf(stderr,
                     "usage: openck_engine [options]\n"
                     "  --game <path/to/game.json>       run the cell in an OpenGL window\n"
                     "  --headless-load <game.json>      load ESM + NIFs + Jolt collision and verify\n"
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
            std::printf("openck_engine 3.0.0-m3\n");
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
        return RunHeadlessLoad(headlessLoadPath, cellOverride);
    }
    if (wantHeadlessTicks) return RunHeadless(ticks);
    if (!gamePath.empty()) return RunGame(gamePath, cellOverride, screenshotPath);
    PrintUsage();
    return 2;
}
