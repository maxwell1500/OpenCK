#include "PhysicsWorld.hpp"

#include <SDL.h>
#include <SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr float kGravity = openck::PhysicsWorld::Gravity;
constexpr float kFloorHalfHeight = 1.0f;
constexpr float kBoxHalfExtent = 0.5f;
constexpr float kBoxStartY = 10.0f;
constexpr float kBoxRestY = kBoxHalfExtent; // floor top is y=0, box centre rests half an extent above it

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
            std::printf("openck_engine 3.0.0-m0 headless: ticks=%d dt=1/60s gravity=%.2f\n", ticks, kGravity);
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

int RunGui() {
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window *window =
        SDL_CreateWindow("OpenCK Engine 3.0 (M0)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                         SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_GLContext glContext = SDL_GL_CreateContext(window);
    if (!glContext) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, glContext);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplSDL2_InitForOpenGL(window, glContext);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    openck::PhysicsWorld::InitializeJolt();
    int exitCode = 0;
    {
        DemoWorld demo;
        if (!demo.ok) {
            std::fprintf(stderr, "openck_engine: physics init failed: %s\n", demo.world.GetLastError().c_str());
            exitCode = 1;
        } else {
            bool running = true;
            unsigned long long tick = 0;
            while (running) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    ImGui_ImplSDL2_ProcessEvent(&event);
                    if (event.type == SDL_QUIT) {
                        running = false;
                    } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        running = false;
                    } else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) {
                        running = false;
                    }
                }

                demo.world.StepFixed();
                ++tick;

                int width = 0, height = 0;
                SDL_GL_GetDrawableSize(window, &width, &height);
                glViewport(0, 0, width, height);
                glClearColor(0.08f, 0.10f, 0.14f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL2_NewFrame();
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_FirstUseEver);
                ImGui::Begin("OpenCK Engine 3.0 (M0)");
                const openck::Vec3 position = demo.world.GetPosition(demo.box);
                const openck::Vec3 velocity = demo.world.GetLinearVelocity(demo.box);
                ImGui::Text("Tick: %llu (dt = 1/60 s)", tick);
                ImGui::Text("Jolt gravity: %.2f m/s^2", kGravity);
                ImGui::Text("Falling box Y: %.3f (start %.1f, rest %.2f)", position.y, kBoxStartY, kBoxRestY);
                ImGui::Text("Falling box velocity Y: %.3f m/s", velocity.y);
                ImGui::End();
                ImGui::Render();
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

                SDL_GL_SwapWindow(window);
            }
        }
    }
    openck::PhysicsWorld::ShutdownJolt();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(glContext);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return exitCode;
}

} // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("openck_engine 3.0.0-m0\n");
            return 0;
        }
        if (std::strcmp(argv[i], "--headless-ticks") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "--headless-ticks requires a tick count\n");
                return 2;
            }
            char *end = nullptr;
            const long value = std::strtol(argv[i + 1], &end, 10);
            if (end == argv[i + 1] || *end != '\0' || value < 0 || value > 1000000) {
                std::fprintf(stderr, "invalid --headless-ticks value: %s\n", argv[i + 1]);
                return 2;
            }
            return RunHeadless(int(value));
        }
    }
    return RunGui();
}
