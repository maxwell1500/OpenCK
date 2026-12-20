// Standalone M0 gate: Jolt gravity drop matches kinematics and rests on a static floor. No Qt.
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

#include <cmath>
#include <cstdio>
#include <string>
#include <thread>

namespace {

constexpr float kTickSeconds = 1.0f / 60.0f;
constexpr double kGravity = 9.81;
constexpr float kBoxHalfExtent = 0.5f;

constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr JPH::ObjectLayer kLayerMoving = 1;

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

struct TestWorld {
    JPH::TempAllocatorImpl tempAllocator{16 * 1024 * 1024};
    JPH::JobSystemThreadPool jobSystem;
    BroadPhaseLayerInterfaceImpl broadPhaseLayers;
    ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhase;
    ObjectLayerPairFilterImpl objectPairs;
    JPH::PhysicsSystem system;
    std::string error;

    TestWorld()
        : jobSystem(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
                    std::thread::hardware_concurrency() > 1 ? int(std::thread::hardware_concurrency()) - 1 : 1) {
        system.Init(1024, 0, 1024, 1024, broadPhaseLayers, objectVsBroadPhase, objectPairs);
        system.SetGravity(JPH::Vec3(0.0f, float(-kGravity), 0.0f));
    }

    void Step(int ticks) {
        for (int i = 0; i < ticks; ++i) system.Update(kTickSeconds, 1, &tempAllocator, &jobSystem);
    }
};

// Creates a dynamic cube; damping is zeroed so free-fall matches the kinematic closed form.
JPH::BodyID AddBox(TestWorld &world, float startY, std::string &error) {
    JPH::ShapeSettings::ShapeResult shape =
        JPH::BoxShapeSettings(JPH::Vec3(kBoxHalfExtent, kBoxHalfExtent, kBoxHalfExtent)).Create();
    if (shape.HasError()) {
        error = shape.GetError();
        return JPH::BodyID();
    }
    JPH::BodyCreationSettings settings(shape.Get(), JPH::RVec3(0.0f, startY, 0.0f), JPH::Quat::sIdentity(),
                                       JPH::EMotionType::Dynamic, kLayerMoving);
    settings.mLinearDamping = 0.0f;
    settings.mAngularDamping = 0.0f;
    JPH::BodyInterface &bodies = world.system.GetBodyInterface();
    JPH::BodyID box = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
    world.system.OptimizeBroadPhase();
    return box;
}

bool FreeFallCheck() {
    TestWorld world;
    std::string error;
    const JPH::BodyID box = AddBox(world, 10.0f, error);
    if (!error.empty()) {
        std::printf("free-fall: FAIL (shape error: %s)\n", error.c_str());
        return false;
    }

    const int ticks = 60;
    world.Step(ticks);
    const double t = ticks * kTickSeconds;
    const double y = world.system.GetBodyInterface().GetPosition(box).GetY();
    // Jolt integrates semi-implicit Euler: y_n = y0 - 0.5 * g * dt^2 * n * (n + 1) = y0 - 0.5 * g * t * (t + dt)
    const double expected = 10.0 - 0.5 * kGravity * t * (t + kTickSeconds);
    const double tolerance = 0.01;
    const double diff = std::fabs(y - expected);
    const bool ok = diff <= tolerance;
    std::printf("free-fall: ticks=%d t=%.3fs y=%.5f expected=%.5f diff=%.5f tolerance=%.3f -> %s\n", ticks, t, y,
                expected, diff, tolerance, ok ? "PASS" : "FAIL");
    return ok;
}

bool FloorRestCheck() {
    TestWorld world;
    JPH::ShapeSettings::ShapeResult floorShape =
        JPH::BoxShapeSettings(JPH::Vec3(50.0f, 1.0f, 50.0f)).Create();
    if (floorShape.HasError()) {
        std::printf("floor-rest: FAIL (floor shape error: %s)\n", floorShape.GetError().c_str());
        return false;
    }
    JPH::BodyInterface &bodies = world.system.GetBodyInterface();
    JPH::BodyCreationSettings floorSettings(floorShape.Get(), JPH::RVec3(0.0f, -1.0f, 0.0f), JPH::Quat::sIdentity(),
                                            JPH::EMotionType::Static, kLayerStatic);
    bodies.CreateAndAddBody(floorSettings, JPH::EActivation::DontActivate);

    std::string error;
    const JPH::BodyID box = AddBox(world, 10.0f, error);
    if (!error.empty()) {
        std::printf("floor-rest: FAIL (shape error: %s)\n", error.c_str());
        return false;
    }

    const int ticks = 300;
    world.Step(ticks);
    const double y = bodies.GetPosition(box).GetY();
    const double vy = bodies.GetLinearVelocity(box).GetY();
    const double restY = kBoxHalfExtent;
    const bool fell = y < 10.0 - 1.0;
    const bool rests = std::fabs(y - restY) < 0.02;
    const bool stopped = std::fabs(vy) < 0.05;
    const bool ok = fell && rests && stopped;
    std::printf("floor-rest: ticks=%d y=%.5f (rest %.2f) vy=%.5f fell=%d rests=%d stopped=%d -> %s\n", ticks, y, restY,
                vy, fell, rests, stopped, ok ? "PASS" : "FAIL");
    return ok;
}

} // namespace

int main() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();

    const bool freeFallOk = FreeFallCheck();
    const bool floorOk = FloorRestCheck();

    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;

    if (freeFallOk && floorOk) {
        std::printf("test_engine_m0: PASS\n");
        return 0;
    }
    std::printf("test_engine_m0: FAIL\n");
    return 1;
}
