#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <SDL.h>
#include <SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

constexpr float kTickSeconds = 1.0f / 60.0f;
constexpr float kGravity = -9.81f;
constexpr float kFloorHalfHeight = 1.0f;
constexpr float kBoxHalfExtent = 0.5f;
constexpr float kBoxStartY = 10.0f;
constexpr float kBoxRestY = kBoxHalfExtent; // floor top is y=0, box centre rests half an extent above it

constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr JPH::ObjectLayer kLayerMoving = 1;
constexpr JPH::uint kNumObjectLayers = 2;

namespace BroadPhaseLayers {
const JPH::BroadPhaseLayer kStatic(0);
const JPH::BroadPhaseLayer kMoving(1);
constexpr JPH::uint kCount = 2;
}

class BroadPhaseLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::kCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override {
        return inLayer == kLayerStatic ? BroadPhaseLayers::kStatic : BroadPhaseLayers::kMoving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
        return inLayer == BroadPhaseLayers::kStatic ? "STATIC" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override {
        return inLayer1 == kLayerMoving || inLayer2 == BroadPhaseLayers::kMoving;
    }
};

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::ObjectLayer inLayer2) const override {
        return inLayer1 == kLayerMoving || inLayer2 == kLayerMoving;
    }
};

struct PhysicsWorld {
    JPH::TempAllocatorImpl tempAllocator{16 * 1024 * 1024};
    JPH::JobSystemThreadPool jobSystem;
    BroadPhaseLayerInterfaceImpl broadPhaseLayers;
    ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhase;
    ObjectLayerPairFilterImpl objectPairs;
    JPH::PhysicsSystem system;
    JPH::BodyID box;
    std::string error;

    PhysicsWorld()
        : jobSystem(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
                    std::thread::hardware_concurrency() > 1 ? int(std::thread::hardware_concurrency()) - 1 : 1) {
        system.Init(1024, 0, 1024, 1024, broadPhaseLayers, objectVsBroadPhase, objectPairs);
        system.SetGravity(JPH::Vec3(0.0f, kGravity, 0.0f));

        JPH::ShapeSettings::ShapeResult floorShape =
            JPH::BoxShapeSettings(JPH::Vec3(50.0f, kFloorHalfHeight, 50.0f)).Create();
        if (floorShape.HasError()) {
            error = floorShape.GetError();
            return;
        }
        JPH::ShapeSettings::ShapeResult boxShape =
            JPH::BoxShapeSettings(JPH::Vec3(kBoxHalfExtent, kBoxHalfExtent, kBoxHalfExtent)).Create();
        if (boxShape.HasError()) {
            error = boxShape.GetError();
            return;
        }

        JPH::BodyInterface &bodies = system.GetBodyInterface();
        JPH::BodyCreationSettings floorSettings(floorShape.Get(), JPH::RVec3(0.0f, -kFloorHalfHeight, 0.0f),
                                                JPH::Quat::sIdentity(), JPH::EMotionType::Static, kLayerStatic);
        bodies.CreateAndAddBody(floorSettings, JPH::EActivation::DontActivate);
        JPH::BodyCreationSettings boxSettings(boxShape.Get(), JPH::RVec3(0.0f, kBoxStartY, 0.0f),
                                              JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, kLayerMoving);
        box = bodies.CreateAndAddBody(boxSettings, JPH::EActivation::Activate);
        system.OptimizeBroadPhase();
    }

    void Step() { system.Update(kTickSeconds, 1, &tempAllocator, &jobSystem); }
    JPH::RVec3 BoxPosition() const { return system.GetBodyInterface().GetPosition(box); }
    JPH::Vec3 BoxVelocity() const { return system.GetBodyInterface().GetLinearVelocity(box); }
};

void InitJolt() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
}

void ShutdownJolt() {
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
}

int RunHeadless(int ticks) {
    InitJolt();
    int exitCode = 0;
    {
        PhysicsWorld world;
        if (!world.error.empty()) {
            std::fprintf(stderr, "openck_engine: physics init failed: %s\n", world.error.c_str());
            exitCode = 1;
        } else {
            for (int i = 0; i < ticks; ++i) world.Step();
            const double y = world.BoxPosition().GetY();
            const double vy = world.BoxVelocity().GetY();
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
    ShutdownJolt();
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

    InitJolt();
    int exitCode = 0;
    {
        PhysicsWorld world;
        if (!world.error.empty()) {
            std::fprintf(stderr, "openck_engine: physics init failed: %s\n", world.error.c_str());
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

                world.Step();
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
                const JPH::RVec3 position = world.BoxPosition();
                const JPH::Vec3 velocity = world.BoxVelocity();
                ImGui::Text("Tick: %llu (dt = 1/60 s)", tick);
                ImGui::Text("Jolt gravity: %.2f m/s^2", kGravity);
                ImGui::Text("Falling box Y: %.3f (start %.1f, rest %.2f)", (double)position.GetY(), kBoxStartY,
                            kBoxRestY);
                ImGui::Text("Falling box velocity Y: %.3f m/s", (double)velocity.GetY());
                ImGui::End();
                ImGui::Render();
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

                SDL_GL_SwapWindow(window);
            }
        }
    }
    ShutdownJolt();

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
