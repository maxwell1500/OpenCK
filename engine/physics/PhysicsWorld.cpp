#include "PhysicsWorld.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Constraints/Constraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace openck {

namespace {

constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr JPH::ObjectLayer kLayerMoving = 1;
constexpr JPH::ObjectLayer kFirstIsolatedLayer = 2; // one layer per ragdoll (no self-collision)
constexpr JPH::ObjectLayer kLayerSensor = 0xfffd;   // kinematic frames/proxies: no collisions, no queries
constexpr JPH::ObjectLayer kLayerDisabled = 0xfffe; // excluded from collisions and queries (above ragdoll layers)
// Double-precision step keeps Advance(1.0f) at exactly 60 ticks; float 1/60 rounds up.
constexpr double kFixedDelta = 1.0 / 60.0;

namespace BroadPhaseLayers {
const JPH::BroadPhaseLayer kStatic(0);
const JPH::BroadPhaseLayer kMoving(1);
const JPH::BroadPhaseLayer kDisabled(2);
constexpr JPH::uint kCount = 3;
} // namespace BroadPhaseLayers

class BroadPhaseLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::kCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override {
        if (inLayer == kLayerDisabled || inLayer == kLayerSensor)
            return BroadPhaseLayers::kDisabled;
        return inLayer == kLayerStatic ? BroadPhaseLayers::kStatic : BroadPhaseLayers::kMoving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
        if (inLayer == BroadPhaseLayers::kDisabled)
            return "DISABLED";
        return inLayer == BroadPhaseLayers::kStatic ? "STATIC" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override {
        if (inLayer1 == kLayerDisabled || inLayer1 == kLayerSensor || inLayer2 == BroadPhaseLayers::kDisabled)
            return false;
        // Static objects do not need to find other static broadphase objects.
        return inLayer1 != kLayerStatic || inLayer2 == BroadPhaseLayers::kMoving;
    }
};

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::ObjectLayer inLayer2) const override {
        if (inLayer1 == kLayerDisabled || inLayer2 == kLayerDisabled || inLayer1 == kLayerSensor ||
            inLayer2 == kLayerSensor)
            return false;
        if (inLayer1 == kLayerStatic && inLayer2 == kLayerStatic)
            return false;
        if (inLayer1 == inLayer2 && inLayer1 >= kFirstIsolatedLayer)
            return false; // bodies of one ragdoll share an isolated layer
        return true;
    }
};

class NotDisabledLayerFilter final : public JPH::ObjectLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
        return inLayer != kLayerDisabled && inLayer != kLayerSensor;
    }
};

JPH::Vec3 ToJolt(Vec3 v) { return JPH::Vec3(v.x, v.y, v.z); }
JPH::RVec3 ToJoltR(Vec3 v) { return JPH::RVec3(v.x, v.y, v.z); }
template <class JoltVec> Vec3 FromJolt(const JoltVec &v) {
    return {float(v.GetX()), float(v.GetY()), float(v.GetZ())};
}
JPH::Quat ToJolt(Quat q) {
    JPH::Quat jq(q.x, q.y, q.z, q.w);
    return jq.LengthSq() > 1.0e-8f ? jq.Normalized() : JPH::Quat::sIdentity();
}
Quat FromJolt(JPH::Quat q) { return {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}; }

Vec3 RotateVec(Quat q, Vec3 v) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f) return v;
    const float inv = 1.0f / len;
    const Vec3 u{q.x * inv, q.y * inv, q.z * inv};
    const float w = q.w * inv;
    const Vec3 uv{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const Vec3 uuv{u.y * uv.z - u.z * uv.y, u.z * uv.x - u.x * uv.z, u.x * uv.y - u.y * uv.x};
    return {v.x + 2.0f * (w * uv.x + uuv.x), v.y + 2.0f * (w * uv.y + uuv.y),
            v.z + 2.0f * (w * uv.z + uuv.z)};
}

Quat QuatNormalized(Quat q) {
    const float lenSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!std::isfinite(lenSq) || lenSq <= 1.0e-12f)
        return Quat{};
    const float inv = 1.0f / std::sqrt(lenSq);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

// Rotation angle about world +Y (consistent with RotateY's sign convention).
float YawFromQuat(Quat q) {
    const Vec3 fwd = RotateVec(q, {0.0f, 0.0f, -1.0f});
    return std::atan2(-fwd.x, -fwd.z);
}

Vec3 RotateY(Vec3 v, float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c};
}

Quat QuatMul(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat QuatConj(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

bool IsNonZero(Vec3 v) { return v.x * v.x + v.y * v.y + v.z * v.z > 1.0e-8f; }
bool IsPerpendicular(Vec3 a, Vec3 b) {
    const float dot = a.x * b.x + a.y * b.y + a.z * b.z;
    const float la = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    const float lb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
    return std::fabs(dot) <= 1.0e-3f * la * lb;
}

struct CharacterEntry {
    JPH::RefConst<JPH::Shape> standingShape;
    JPH::RefConst<JPH::Shape> crouchShape;
    JPH::Ref<JPH::CharacterVirtual> character;
    CharacterSettings settings;
    CharacterSettings baseSettings;
    CharacterInput input;
    bool crouching = false;
    bool swimming = false;
    float waterLevel = 0.0f;
};

} // namespace

struct PhysicsWorld::Impl {
    JPH::TempAllocatorImpl tempAllocator{16 * 1024 * 1024};
    JPH::JobSystemThreadPool jobSystem;
    BroadPhaseLayerInterfaceImpl broadPhaseLayers;
    ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhase;
    ObjectLayerPairFilterImpl objectPairs;
    JPH::PhysicsSystem system;
    std::vector<JPH::Ref<JPH::Constraint>> constraints;
    std::vector<std::unique_ptr<CharacterEntry>> characters;
    std::vector<JPH::RefConst<JPH::Shape>> sharedMeshShapes;
    std::unordered_map<uint32_t, JPH::ObjectLayer> disabledLayers;
    double accumulator = 0.0;
    std::string lastError;
    float gravity = PhysicsWorld::DefaultGravity;
    struct KinematicMotion {
        Vec3 linear{};
        Vec3 angular{};
    };
    std::unordered_map<uint32_t, KinematicMotion> kinematicMotions;
    std::unordered_map<uint32_t, ParentFrame> bodyParents;
    std::unordered_map<uint32_t, ParentFrame> characterParents;

    Impl()
        : jobSystem(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
                    std::thread::hardware_concurrency() > 1 ? int(std::thread::hardware_concurrency()) - 1 : 1) {
        system.Init(16384, 0, 32768, 4096, broadPhaseLayers, objectVsBroadPhase, objectPairs);
        system.SetGravity(JPH::Vec3(0.0f, PhysicsWorld::DefaultGravity, 0.0f));
    }
};

namespace {

BodyId AddCreatedShape(PhysicsWorld::Impl &impl, const JPH::RefConst<JPH::Shape> &shape, const BodySettings &settings,
                      bool staticOnly) {
    if (settings.dynamic && staticOnly) {
        impl.lastError = "this shape only supports static bodies";
        return {};
    }
    const bool dynamic = settings.dynamic;
    const bool kinematic = settings.kinematic && !dynamic;
    JPH::ObjectLayer objectLayer = (dynamic || kinematic) ? kLayerMoving : kLayerStatic;
    if (settings.objectLayer >= 0) {
        if (settings.objectLayer > 0xffff) {
            impl.lastError = "object layer out of range";
            return {};
        }
        objectLayer = static_cast<JPH::ObjectLayer>(settings.objectLayer);
    }
    JPH::EMotionType motionType = dynamic ? JPH::EMotionType::Dynamic
                                 : kinematic ? JPH::EMotionType::Kinematic
                                             : JPH::EMotionType::Static;
    JPH::BodyCreationSettings body(shape, ToJoltR(settings.position), ToJolt(settings.rotation), motionType, objectLayer);
    body.mFriction = settings.friction;
    body.mRestitution = settings.restitution;
    body.mLinearDamping = settings.linearDamping;
    body.mAngularDamping = settings.angularDamping;
    body.mGravityFactor = settings.gravityFactor;
    if (dynamic && settings.mass > 0.0f) {
        body.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        body.mMassPropertiesOverride.mMass = settings.mass;
    }
    const JPH::BodyID id = impl.system.GetBodyInterface().CreateAndAddBody(
        body, (dynamic || kinematic) ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    if (id.IsInvalid()) {
        impl.lastError = "failed to create body";
        return {};
    }
    return {id.GetIndexAndSequenceNumber()};
}

BodyId AddShape(PhysicsWorld::Impl &impl, const JPH::ShapeSettings &shapeSettings, const BodySettings &settings,
                bool staticOnly) {
    if (settings.dynamic && staticOnly) {
        impl.lastError = "this shape only supports static bodies";
        return {};
    }
    JPH::ShapeSettings::ShapeResult shape = shapeSettings.Create();
    if (shape.HasError()) {
        impl.lastError = shape.GetError();
        return {};
    }
    return AddCreatedShape(impl, shape.Get(), settings, staticOnly);
}

bool IsAdded(const PhysicsWorld::Impl &impl, BodyId body) {
    return body.IsValid() && impl.system.GetBodyInterface().IsAdded(JPH::BodyID(body.value));
}

bool CheckBodyPair(PhysicsWorld::Impl &impl, BodyId a, BodyId b) {
    if (!IsAdded(impl, a) || !IsAdded(impl, b) || a.value == b.value) {
        impl.lastError = "constraint requires two distinct live bodies";
        return false;
    }
    return true;
}

void StepCharacter(PhysicsWorld::Impl &impl, CharacterEntry &entry) {
    JPH::CharacterVirtual &character = *entry.character;
    const CharacterSettings &settings = entry.settings;
    const CharacterInput &input = entry.input;
    JPH::TempAllocator &allocator = impl.tempAllocator;
    const auto broadPhaseFilter = impl.system.GetDefaultBroadPhaseLayerFilter(kLayerMoving);
    const auto objectFilter = impl.system.GetDefaultLayerFilter(kLayerMoving);
    const JPH::BodyFilter bodyFilter;
    const JPH::ShapeFilter shapeFilter;

    if (input.fly) {
        const float vertical = (input.jump ? 2.5f : 0.0f) - (input.crouch ? 2.5f : 0.0f);
        const JPH::Vec3 horizontal(input.velocity.x, 0.0f, input.velocity.z);
        character.SetLinearVelocity(JPH::Vec3(horizontal.GetX(), vertical, horizontal.GetZ()));
        JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
        updateSettings.mStickToFloorStepDown = JPH::Vec3::sZero();
        updateSettings.mWalkStairsStepUp = JPH::Vec3::sZero();
        character.ExtendedUpdate(PhysicsWorld::FixedDeltaSeconds, JPH::Vec3::sZero(), updateSettings,
                                 broadPhaseFilter, objectFilter, bodyFilter, shapeFilter, allocator);
        entry.input.jump = false;
        return;
    }

    if (entry.swimming) {
        const JPH::Vec3 up = character.GetUp();
        const JPH::Vec3 currentVelocity = character.GetLinearVelocity();
        const float y = character.GetPosition().GetY();
        const float buoyancy = std::max(-0.8f, std::min(1.2f, (entry.waterLevel - y) * 2.0f));
        const float verticalTarget = buoyancy + (input.jump ? 2.2f : 0.0f) - (input.crouch ? 2.2f : 0.0f);
        float verticalSpeed = currentVelocity.Dot(up);
        const float blend = std::min(1.0f, 8.0f * PhysicsWorld::FixedDeltaSeconds);
        verticalSpeed += (verticalTarget - verticalSpeed) * blend;
        const JPH::Vec3 horizontal(input.velocity.x * 0.6f, 0.0f, input.velocity.z * 0.6f);
        character.SetLinearVelocity(up * verticalSpeed + horizontal);
        const JPH::Vec3 waterGravity(0.0f, impl.gravity * 0.1f, 0.0f);
        JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
        updateSettings.mStickToFloorStepDown = JPH::Vec3::sZero();
        updateSettings.mWalkStairsStepUp = JPH::Vec3::sZero();
        character.ExtendedUpdate(PhysicsWorld::FixedDeltaSeconds, waterGravity, updateSettings, broadPhaseFilter,
                                 objectFilter, bodyFilter, shapeFilter, allocator);
        entry.input.jump = false;
        return;
    }

    if (input.crouch != entry.crouching) {
        const JPH::Shape *target = input.crouch ? entry.crouchShape.GetPtr() : entry.standingShape.GetPtr();
        const float maxPenetration = 1.5f * impl.system.GetPhysicsSettings().mPenetrationSlop;
        if (character.SetShape(target, maxPenetration, broadPhaseFilter, objectFilter, bodyFilter, shapeFilter,
                               allocator)) {
            entry.crouching = input.crouch;
        }
    }

    const JPH::Vec3 up = character.GetUp();
    const JPH::Vec3 currentVelocity = character.GetLinearVelocity();
    const JPH::Vec3 groundVelocity = character.GetGroundVelocity();
    const bool onGround = character.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround &&
                          !character.IsSlopeTooSteep(character.GetGroundNormal());
    const JPH::Vec3 horizontal(input.velocity.x, 0.0f, input.velocity.z);
    JPH::Vec3 velocity;
    if (onGround) {
        velocity = groundVelocity + horizontal;
        if (input.jump) {
            velocity += up * (settings.jumpSpeed * std::max(0.1f, input.jumpMultiplier));
        }
    } else {
        velocity = up * currentVelocity.Dot(up) + horizontal;
    }
    const JPH::Vec3 gravity(0.0f, impl.gravity, 0.0f);
    velocity += gravity * PhysicsWorld::FixedDeltaSeconds;
    character.SetLinearVelocity(velocity);

    JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
    updateSettings.mStickToFloorStepDown = -up * 0.5f;
    updateSettings.mWalkStairsStepUp = up * settings.maxStepHeight;
    character.ExtendedUpdate(PhysicsWorld::FixedDeltaSeconds, gravity, updateSettings, broadPhaseFilter, objectFilter,
                             bodyFilter, shapeFilter, allocator);

    entry.input.jump = false;
}

} // namespace

void PhysicsWorld::InitializeJolt() {
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
}

void PhysicsWorld::ShutdownJolt() {
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
}

Quat Quat::FromAxisAngle(Vec3 axis, float radians) {
    const float lengthSq = axis.x * axis.x + axis.y * axis.y + axis.z * axis.z;
    if (lengthSq <= 1.0e-12f) {
        return {};
    }
    const JPH::Quat q = JPH::Quat::sRotation(ToJolt(axis) / std::sqrt(lengthSq), radians);
    return FromJolt(q);
}

namespace {

std::atomic<size_t> sLeakedBodies{0};

void RemoveConstraintsForBody(PhysicsWorld::Impl &impl, BodyId body) {
    const JPH::BodyID id(body.value);
    auto &list = impl.constraints;
    for (auto it = list.begin(); it != list.end();) {
        JPH::Constraint *constraint = it->GetPtr();
        if (constraint->GetType() == JPH::EConstraintType::TwoBodyConstraint) {
            const JPH::TwoBodyConstraint *two = static_cast<const JPH::TwoBodyConstraint *>(constraint);
            if (two->GetBody1()->GetID() == id || two->GetBody2()->GetID() == id) {
                impl.system.RemoveConstraint(constraint);
                it = list.erase(it);
                continue;
            }
        }
        ++it;
    }
}

} // namespace

PhysicsWorld::PhysicsWorld() : mImpl(std::make_unique<Impl>()) {}

PhysicsWorld::~PhysicsWorld() {
    if (mImpl == nullptr)
        return;
    for (const JPH::Ref<JPH::Constraint> &constraint : mImpl->constraints)
        mImpl->system.RemoveConstraint(constraint.GetPtr());
    mImpl->constraints.clear();
    const size_t live = mImpl->system.GetNumBodies();
    if (live != 0)
        sLeakedBodies.fetch_add(live, std::memory_order_relaxed);
}

size_t PhysicsWorld::LiveBodyCount() const { return mImpl != nullptr ? mImpl->system.GetNumBodies() : 0; }

size_t PhysicsWorld::LeakedBodyCount() { return sLeakedBodies.load(std::memory_order_relaxed); }

BodyId PhysicsWorld::AddBox(Vec3 halfExtents, const BodySettings &settings) {
    if (halfExtents.x <= 0.0f || halfExtents.y <= 0.0f || halfExtents.z <= 0.0f) {
        mImpl->lastError = "box half extents must be positive";
        return {};
    }
    return AddShape(*mImpl, JPH::BoxShapeSettings(ToJolt(halfExtents)), settings, false);
}

BodyId PhysicsWorld::AddSphere(float radius, const BodySettings &settings) {
    if (radius <= 0.0f) {
        mImpl->lastError = "sphere radius must be positive";
        return {};
    }
    return AddShape(*mImpl, JPH::SphereShapeSettings(radius), settings, false);
}

BodyId PhysicsWorld::AddCapsule(float halfHeight, float radius, const BodySettings &settings) {
    if (radius <= 0.0f || halfHeight < 0.0f) {
        mImpl->lastError = "capsule needs radius > 0 and half height >= 0";
        return {};
    }
    return AddShape(*mImpl, JPH::CapsuleShapeSettings(halfHeight, radius), settings, false);
}

BodyId PhysicsWorld::AddConvexHull(const std::vector<Vec3> &points, const BodySettings &settings) {
    if (points.size() < 4) {
        mImpl->lastError = "convex hull needs at least 4 points";
        return {};
    }
    JPH::Array<JPH::Vec3> joltPoints;
    for (const Vec3 &point : points) {
        joltPoints.push_back(ToJolt(point));
    }
    return AddShape(*mImpl, JPH::ConvexHullShapeSettings(joltPoints), settings, false);
}

BodyId PhysicsWorld::AddTriangleMesh(const std::vector<Vec3> &vertices, const std::vector<uint32_t> &indices,
                                     const BodySettings &settings) {
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0) {
        mImpl->lastError = "triangle mesh needs vertices and a non-empty multiple of 3 indices";
        return {};
    }
    JPH::VertexList joltVertices;
    for (const Vec3 &vertex : vertices) {
        joltVertices.push_back(JPH::Float3(vertex.x, vertex.y, vertex.z));
    }
    JPH::IndexedTriangleList joltTriangles;
    for (size_t i = 0; i < indices.size(); i += 3) {
        if (indices[i] >= vertices.size() || indices[i + 1] >= vertices.size() ||
            indices[i + 2] >= vertices.size()) {
            mImpl->lastError = "triangle mesh index out of range";
            return {};
        }
        joltTriangles.push_back(JPH::IndexedTriangle(indices[i], indices[i + 1], indices[i + 2], 0));
    }
    // shortcut: mesh shapes are static-only (Jolt MustBeStatic); add decomposed dynamic proxies if destructible
    // meshes are needed.
    return AddShape(*mImpl, JPH::MeshShapeSettings(joltVertices, joltTriangles), settings, true);
}

PhysicsWorld::MeshShapeId PhysicsWorld::CreateTriangleMeshShape(const std::vector<Vec3> &vertices,
                                                                const std::vector<uint32_t> &indices) {
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0) {
        mImpl->lastError = "triangle mesh needs vertices and a non-empty multiple of 3 indices";
        return {};
    }
    JPH::VertexList joltVertices;
    joltVertices.reserve(vertices.size());
    for (const Vec3 &vertex : vertices)
        joltVertices.push_back(JPH::Float3(vertex.x, vertex.y, vertex.z));
    JPH::IndexedTriangleList joltTriangles;
    joltTriangles.reserve(indices.size() / 3);
    for (size_t i = 0; i < indices.size(); i += 3) {
        if (indices[i] >= vertices.size() || indices[i + 1] >= vertices.size() ||
            indices[i + 2] >= vertices.size()) {
            mImpl->lastError = "triangle mesh index out of range";
            return {};
        }
        joltTriangles.push_back(JPH::IndexedTriangle(indices[i], indices[i + 1], indices[i + 2], 0));
    }
    JPH::ShapeSettings::ShapeResult result = JPH::MeshShapeSettings(joltVertices, joltTriangles).Create();
    if (result.HasError()) {
        mImpl->lastError = result.GetError();
        return {};
    }
    const uint32_t id = static_cast<uint32_t>(mImpl->sharedMeshShapes.size());
    mImpl->sharedMeshShapes.push_back(result.Get());
    return MeshShapeId{id};
}

BodyId PhysicsWorld::AddSharedTriangleMesh(MeshShapeId shape, float scale, const BodySettings &settings) {
    if (settings.dynamic) {
        mImpl->lastError = "this shape only supports static bodies";
        return {};
    }
    if (!shape.IsValid() || shape.value >= mImpl->sharedMeshShapes.size()) {
        mImpl->lastError = "invalid shared mesh shape id";
        return {};
    }
    if (!std::isfinite(scale) || scale <= 0.0f) {
        mImpl->lastError = "shared mesh scale must be finite and positive";
        return {};
    }
    const JPH::RefConst<JPH::Shape> &baseShape = mImpl->sharedMeshShapes[shape.value];
    if (std::fabs(scale - 1.0f) < 1.0e-4f)
        return AddCreatedShape(*mImpl, baseShape, settings, true);
    JPH::ShapeSettings::ShapeResult scaled =
        JPH::ScaledShapeSettings(baseShape, JPH::Vec3::sReplicate(scale)).Create();
    if (scaled.HasError()) {
        mImpl->lastError = scaled.GetError();
        return {};
    }
    return AddCreatedShape(*mImpl, scaled.Get(), settings, true);
}

void PhysicsWorld::OptimizeBroadPhase() {
    if (mImpl != nullptr)
        mImpl->system.OptimizeBroadPhase();
}

BodyId PhysicsWorld::AddHeightField(const std::vector<float> &samples, uint32_t sampleCount, Vec3 offset, Vec3 scale,
                                    const BodySettings &settings) {
    if (sampleCount < 2 || samples.size() != size_t(sampleCount) * sampleCount) {
        mImpl->lastError = "height field needs sampleCount >= 2 and sampleCount^2 samples";
        return {};
    }
    // shortcut: height fields are static-only (Jolt MustBeStatic).
    return AddShape(*mImpl, JPH::HeightFieldShapeSettings(samples.data(), ToJolt(offset), ToJolt(scale), sampleCount),
                    settings, true);
}

Vec3 PhysicsWorld::GetPosition(BodyId body) const {
    if (!body.IsValid()) {
        return {};
    }
    return FromJolt(mImpl->system.GetBodyInterface().GetPosition(JPH::BodyID(body.value)));
}

Quat PhysicsWorld::GetRotation(BodyId body) const {
    if (!body.IsValid()) {
        return {};
    }
    return FromJolt(mImpl->system.GetBodyInterface().GetRotation(JPH::BodyID(body.value)));
}

Vec3 PhysicsWorld::GetLinearVelocity(BodyId body) const {
    if (!body.IsValid()) {
        return {};
    }
    return FromJolt(mImpl->system.GetBodyInterface().GetLinearVelocity(JPH::BodyID(body.value)));
}

Vec3 PhysicsWorld::GetAngularVelocity(BodyId body) const {
    if (!body.IsValid()) {
        return {};
    }
    return FromJolt(mImpl->system.GetBodyInterface().GetAngularVelocity(JPH::BodyID(body.value)));
}

void PhysicsWorld::SetLinearVelocity(BodyId body, Vec3 velocity) {
    if (IsAdded(*mImpl, body)) {
        JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
        bodies.SetLinearVelocity(JPH::BodyID(body.value), ToJolt(velocity));
        bodies.ActivateBody(JPH::BodyID(body.value));
    }
}

void PhysicsWorld::SetAngularVelocity(BodyId body, Vec3 velocity) {
    if (IsAdded(*mImpl, body)) {
        JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
        bodies.SetAngularVelocity(JPH::BodyID(body.value), ToJolt(velocity));
        bodies.ActivateBody(JPH::BodyID(body.value));
    }
}

void PhysicsWorld::SetBodyPosition(BodyId body, Vec3 position) {
    if (IsAdded(*mImpl, body)) {
        mImpl->system.GetBodyInterface().SetPosition(JPH::BodyID(body.value), ToJoltR(position),
                                                     JPH::EActivation::DontActivate);
    }
}

void PhysicsWorld::SetBodyRotation(BodyId body, Quat rotation) {
    if (IsAdded(*mImpl, body)) {
        mImpl->system.GetBodyInterface().SetRotation(JPH::BodyID(body.value), ToJolt(rotation),
                                                     JPH::EActivation::DontActivate);
    }
}

void PhysicsWorld::RemoveBody(BodyId body) {
    if (!IsAdded(*mImpl, body)) {
        return;
    }
    mImpl->disabledLayers.erase(body.value);
    mImpl->kinematicMotions.erase(body.value);
    mImpl->bodyParents.erase(body.value);
    for (auto it = mImpl->bodyParents.begin(); it != mImpl->bodyParents.end();) {
        if (it->second.parent.value == body.value)
            it = mImpl->bodyParents.erase(it);
        else
            ++it;
    }
    for (auto it = mImpl->characterParents.begin(); it != mImpl->characterParents.end();) {
        if (it->second.parent.value == body.value)
            it = mImpl->characterParents.erase(it);
        else
            ++it;
    }
    RemoveConstraintsForBody(*mImpl, body);
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    bodies.RemoveBody(JPH::BodyID(body.value));
    bodies.DestroyBody(JPH::BodyID(body.value));
}

bool PhysicsWorld::SetBodyEnabled(BodyId body, bool enabled) {
    if (!IsAdded(*mImpl, body))
        return false;
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    const JPH::BodyID id(body.value);
    if (enabled) {
        JPH::ObjectLayer layer =
            bodies.GetMotionType(id) == JPH::EMotionType::Dynamic ? kLayerMoving : kLayerStatic;
        const auto savedIt = mImpl->disabledLayers.find(body.value);
        if (savedIt != mImpl->disabledLayers.end()) {
            layer = savedIt->second;
            mImpl->disabledLayers.erase(savedIt);
        }
        bodies.SetObjectLayer(id, layer);
        if (bodies.GetMotionType(id) == JPH::EMotionType::Dynamic)
            bodies.ActivateBody(id);
    } else {
        const JPH::ObjectLayer currentLayer = bodies.GetObjectLayer(id);
        if (currentLayer != kLayerDisabled)
            mImpl->disabledLayers[body.value] = currentLayer;
        if (bodies.GetMotionType(id) == JPH::EMotionType::Dynamic)
            bodies.DeactivateBody(id);
        bodies.SetObjectLayer(id, kLayerDisabled);
    }
    return true;
}

bool PhysicsWorld::ApplyImpulse(BodyId body, Vec3 impulse) {
    if (!IsAdded(*mImpl, body) || !std::isfinite(impulse.x) || !std::isfinite(impulse.y) ||
        !std::isfinite(impulse.z)) {
        mImpl->lastError = "impulse requires a live body and finite vector";
        return false;
    }
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    const JPH::BodyID id(body.value);
    if (bodies.GetMotionType(id) != JPH::EMotionType::Dynamic) {
        mImpl->lastError = "impulse requires a dynamic body";
        return false;
    }
    bodies.AddImpulse(id, ToJolt(impulse));
    bodies.ActivateBody(id);
    return true;
}

RayHit PhysicsWorld::CastRay(Vec3 origin, Vec3 direction, BodyId ignoreBody) const {
    RayHit out;
    if (!IsNonZero(direction)) {
        return out;
    }
    const JPH::RRayCast ray(ToJoltR(origin), ToJolt(direction));
    JPH::RayCastResult result;
    const JPH::IgnoreSingleBodyFilter filter(JPH::BodyID(ignoreBody.value));
    const NotDisabledLayerFilter layerFilter;
    if (!mImpl->system.GetNarrowPhaseQuery().CastRay(ray, result, JPH::BroadPhaseLayerFilter{}, layerFilter,
                                                    filter)) {
        return out;
    }
    const JPH::RVec3 hitPosition = ray.GetPointOnRay(result.mFraction);
    JPH::Vec3 normal = JPH::Vec3::sZero();
    {
        JPH::BodyLockRead lock(mImpl->system.GetBodyLockInterface(), result.mBodyID);
        if (lock.Succeeded()) {
            normal = lock.GetBody().GetWorldSpaceSurfaceNormal(result.mSubShapeID2, hitPosition);
        }
    }
    out.hit = true;
    out.point = FromJolt(hitPosition);
    out.normal = FromJolt(normal);
    out.body = {result.mBodyID.GetIndexAndSequenceNumber()};
    out.fraction = result.mFraction;
    return out;
}

ShapeCastHit PhysicsWorld::CastShape(float radius, Vec3 origin, Vec3 direction) const {
    ShapeCastHit out;
    if (radius <= 0.0f || !IsNonZero(direction)) {
        return out;
    }
    JPH::ShapeSettings::ShapeResult shape = JPH::SphereShapeSettings(radius).Create();
    if (shape.HasError()) {
        mImpl->lastError = shape.GetError();
        return out;
    }
    const JPH::RShapeCast cast(shape.Get(), JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(ToJoltR(origin)),
                               ToJolt(direction));
    JPH::ShapeCastSettings settings;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    const NotDisabledLayerFilter layerFilter;
    mImpl->system.GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector,
                                                  JPH::BroadPhaseLayerFilter{}, layerFilter);
    if (!collector.HadHit()) {
        return out;
    }
    const JPH::ShapeCastResult &hit = collector.mHit;
    out.hit = true;
    out.point = FromJolt(hit.mContactPointOn2);
    out.normal = FromJolt(-hit.mPenetrationAxis.Normalized());
    out.body = {hit.mBodyID2.GetIndexAndSequenceNumber()};
    out.fraction = hit.mFraction;
    return out;
}

bool PhysicsWorld::AddHinge(BodyId body1, BodyId body2, Vec3 anchor, Vec3 hingeAxis, Vec3 normalAxis, float limitsMin,
                            float limitsMax, bool motorEnabled, float motorTargetVelocity, float motorMaxForce) {
    if (!CheckBodyPair(*mImpl, body1, body2)) {
        return false;
    }
    if (!IsNonZero(hingeAxis) || !IsNonZero(normalAxis) || !IsPerpendicular(hingeAxis, normalAxis)) {
        mImpl->lastError = "hinge axis and normal axis must be non-zero and perpendicular";
        return false;
    }
    if (!std::isfinite(motorTargetVelocity) || !std::isfinite(motorMaxForce) || motorMaxForce < 0.0f) {
        mImpl->lastError = "invalid hinge motor settings";
        return false;
    }
    JPH::HingeConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    settings.mPoint1 = settings.mPoint2 = ToJoltR(anchor);
    settings.mHingeAxis1 = settings.mHingeAxis2 = ToJolt(hingeAxis).Normalized();
    settings.mNormalAxis1 = settings.mNormalAxis2 = ToJolt(normalAxis).Normalized();
    settings.mLimitsMin = std::clamp(limitsMin, -JPH::JPH_PI, 0.0f);
    settings.mLimitsMax = std::clamp(limitsMax, 0.0f, JPH::JPH_PI);
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    JPH::TwoBodyConstraint *constraint =
        bodies.CreateConstraint(&settings, JPH::BodyID(body1.value), JPH::BodyID(body2.value));
    if (constraint == nullptr) {
        mImpl->lastError = "failed to create hinge constraint";
        return false;
    }
    if (motorEnabled) {
        auto *hinge = static_cast<JPH::HingeConstraint *>(constraint);
        hinge->GetMotorSettings().SetTorqueLimit(motorMaxForce);
        hinge->SetMotorState(JPH::EMotorState::Velocity);
        hinge->SetTargetAngularVelocity(motorTargetVelocity);
    }
    mImpl->constraints.emplace_back(constraint);
    mImpl->system.AddConstraint(constraint);
    return true;
}

bool PhysicsWorld::AddSlider(BodyId body1, BodyId body2, Vec3 anchor, Vec3 axis, Vec3 normalAxis, float limitsMin,
                             float limitsMax, bool motorEnabled, float motorTargetVelocity, float motorMaxForce,
                             float maxFrictionForce) {
    if (!CheckBodyPair(*mImpl, body1, body2)) {
        return false;
    }
    if (!IsNonZero(axis) || !IsNonZero(normalAxis) || !IsPerpendicular(axis, normalAxis)) {
        mImpl->lastError = "slider axis and normal axis must be non-zero and perpendicular";
        return false;
    }
    if (!std::isfinite(limitsMin) || !std::isfinite(limitsMax) || !std::isfinite(motorTargetVelocity) ||
        !std::isfinite(motorMaxForce) || motorMaxForce < 0.0f || !std::isfinite(maxFrictionForce) ||
        maxFrictionForce < 0.0f) {
        mImpl->lastError = "invalid slider limits or motor settings";
        return false;
    }
    if (limitsMin > limitsMax)
        std::swap(limitsMin, limitsMax);
    JPH::SliderConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    settings.mAutoDetectPoint = false;
    settings.mPoint1 = settings.mPoint2 = ToJoltR(anchor);
    settings.mSliderAxis1 = settings.mSliderAxis2 = ToJolt(axis).Normalized();
    settings.mNormalAxis1 = settings.mNormalAxis2 = ToJolt(normalAxis).Normalized();
    settings.mLimitsMin = limitsMin;
    settings.mLimitsMax = limitsMax;
    settings.mMaxFrictionForce = maxFrictionForce;
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    JPH::TwoBodyConstraint *constraint =
        bodies.CreateConstraint(&settings, JPH::BodyID(body1.value), JPH::BodyID(body2.value));
    if (constraint == nullptr) {
        mImpl->lastError = "failed to create slider constraint";
        return false;
    }
    if (motorEnabled) {
        auto *slider = static_cast<JPH::SliderConstraint *>(constraint);
        slider->GetMotorSettings().SetForceLimit(motorMaxForce);
        slider->SetMotorState(JPH::EMotorState::Velocity);
        slider->SetTargetVelocity(motorTargetVelocity);
    }
    mImpl->constraints.emplace_back(constraint);
    mImpl->system.AddConstraint(constraint);
    return true;
}

bool PhysicsWorld::AddFixed(BodyId body1, BodyId body2, Vec3 anchor) {
    if (!CheckBodyPair(*mImpl, body1, body2)) {
        return false;
    }
    JPH::FixedConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    settings.mAutoDetectPoint = false;
    settings.mPoint1 = settings.mPoint2 = ToJoltR(anchor);
    settings.mAxisX1 = settings.mAxisX2 = JPH::Vec3::sAxisX();
    settings.mAxisY1 = settings.mAxisY2 = JPH::Vec3::sAxisY();
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    JPH::TwoBodyConstraint *constraint =
        bodies.CreateConstraint(&settings, JPH::BodyID(body1.value), JPH::BodyID(body2.value));
    if (constraint == nullptr) {
        mImpl->lastError = "failed to create fixed constraint";
        return false;
    }
    mImpl->constraints.emplace_back(constraint);
    mImpl->system.AddConstraint(constraint);
    return true;
}

bool PhysicsWorld::AddSwingTwist(BodyId body1, BodyId body2, Vec3 anchor, Vec3 twistAxis, Vec3 planeAxis,
                                 float swingConeAngle, float twistMin, float twistMax) {
    if (!CheckBodyPair(*mImpl, body1, body2)) {
        return false;
    }
    if (!IsNonZero(twistAxis) || !IsNonZero(planeAxis) || !IsPerpendicular(twistAxis, planeAxis)) {
        mImpl->lastError = "swing-twist axis and plane axis must be non-zero and perpendicular";
        return false;
    }
    JPH::SwingTwistConstraintSettings settings;
    settings.mSpace = JPH::EConstraintSpace::WorldSpace;
    settings.mPosition1 = settings.mPosition2 = ToJoltR(anchor);
    settings.mTwistAxis1 = settings.mTwistAxis2 = ToJolt(twistAxis).Normalized();
    settings.mPlaneAxis1 = settings.mPlaneAxis2 = ToJolt(planeAxis).Normalized();
    settings.mSwingType = JPH::ESwingType::Cone;
    const float cone = std::clamp(swingConeAngle, 0.0f, JPH::JPH_PI);
    settings.mNormalHalfConeAngle = cone;
    settings.mPlaneHalfConeAngle = cone;
    settings.mTwistMinAngle = std::clamp(twistMin, -JPH::JPH_PI, 0.0f);
    settings.mTwistMaxAngle = std::clamp(twistMax, 0.0f, JPH::JPH_PI);
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    JPH::TwoBodyConstraint *constraint =
        bodies.CreateConstraint(&settings, JPH::BodyID(body1.value), JPH::BodyID(body2.value));
    if (constraint == nullptr) {
        mImpl->lastError = "failed to create swing-twist constraint";
        return false;
    }
    mImpl->constraints.emplace_back(constraint);
    mImpl->system.AddConstraint(constraint);
    return true;
}

CharacterId PhysicsWorld::AddCharacter(const CharacterSettings &settings) {
    if (settings.radius <= 0.0f || settings.standingHeight < 0.0f || settings.crouchHeight < 0.0f ||
        settings.crouchHeight > settings.standingHeight || settings.maxSlopeAngleDegrees <= 0.0f ||
        settings.maxSlopeAngleDegrees >= 90.0f || settings.maxStepHeight < 0.0f || settings.mass <= 0.0f) {
        mImpl->lastError = "invalid character settings";
        return {};
    }
    auto makeShape = [&](float cylinderHeight) -> JPH::RefConst<JPH::Shape> {
        JPH::RotatedTranslatedShapeSettings shape(
            JPH::Vec3(0.0f, 0.5f * cylinderHeight + settings.radius, 0.0f), JPH::Quat::sIdentity(),
            new JPH::CapsuleShape(0.5f * cylinderHeight, settings.radius));
        JPH::ShapeSettings::ShapeResult result = shape.Create();
        if (result.HasError()) {
            mImpl->lastError = result.GetError();
            return nullptr;
        }
        return result.Get();
    };
    auto entry = std::make_unique<CharacterEntry>();
    entry->standingShape = makeShape(settings.standingHeight);
    entry->crouchShape = makeShape(settings.crouchHeight);
    if (entry->standingShape == nullptr || entry->crouchShape == nullptr) {
        return {};
    }
    JPH::CharacterVirtualSettings characterSettings;
    characterSettings.mShape = entry->standingShape;
    characterSettings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -settings.radius);
    characterSettings.mMaxSlopeAngle = settings.maxSlopeAngleDegrees * JPH::JPH_PI / 180.0f;
    characterSettings.mMass = settings.mass;
    entry->settings = settings;
    entry->baseSettings = settings;
    entry->character = new JPH::CharacterVirtual(&characterSettings, ToJoltR(settings.position),
                                                 JPH::Quat::sIdentity(), &mImpl->system);
    mImpl->characters.push_back(std::move(entry));
    return {uint32_t(mImpl->characters.size() - 1)};
}

bool PhysicsWorld::SetCharacterScale(CharacterId character, float scale)
{
    if (!character.IsValid() || character.value >= mImpl->characters.size() ||
        !std::isfinite(scale) || scale <= 0.0f) {
        return false;
    }
    CharacterEntry &entry = *mImpl->characters[character.value];
    CharacterSettings settings = entry.baseSettings;
    settings.radius *= scale;
    settings.standingHeight *= scale;
    settings.crouchHeight *= scale;
    settings.maxStepHeight *= scale;
    settings.jumpSpeed *= scale;
    settings.mass *= scale * scale * scale;
    auto makeShape = [&](float cylinderHeight) -> JPH::RefConst<JPH::Shape> {
        JPH::RotatedTranslatedShapeSettings shape(
            JPH::Vec3(0.0f, 0.5f * cylinderHeight + settings.radius, 0.0f), JPH::Quat::sIdentity(),
            new JPH::CapsuleShape(0.5f * cylinderHeight, settings.radius));
        JPH::ShapeSettings::ShapeResult result = shape.Create();
        if (result.HasError()) {
            mImpl->lastError = result.GetError();
            return nullptr;
        }
        return result.Get();
    };
    JPH::RefConst<JPH::Shape> standing = makeShape(settings.standingHeight);
    JPH::RefConst<JPH::Shape> crouch = makeShape(settings.crouchHeight);
    if (standing == nullptr || crouch == nullptr)
        return false;
    const auto broadPhaseFilter = mImpl->system.GetDefaultBroadPhaseLayerFilter(kLayerMoving);
    const auto objectFilter = mImpl->system.GetDefaultLayerFilter(kLayerMoving);
    const JPH::BodyFilter bodyFilter;
    const JPH::ShapeFilter shapeFilter;
    const JPH::Shape *target = entry.input.crouch ? crouch.GetPtr() : standing.GetPtr();
    const float maxPenetration = 1.5f * mImpl->system.GetPhysicsSettings().mPenetrationSlop;
    if (!entry.character->SetShape(target, maxPenetration, broadPhaseFilter, objectFilter, bodyFilter, shapeFilter,
                                   mImpl->tempAllocator)) {
        return false;
    }
    entry.crouching = entry.input.crouch;
    entry.standingShape = standing;
    entry.crouchShape = crouch;
    entry.settings = settings;
    entry.character->SetMass(settings.mass);
    return true;
}

void PhysicsWorld::SetCharacterInput(CharacterId character, const CharacterInput &input) {
    if (!character.IsValid() || character.value >= mImpl->characters.size()) {
        return;
    }
    CharacterEntry &entry = *mImpl->characters[character.value];
    entry.input = input;
    entry.input.velocity.y = 0.0f;
}

void PhysicsWorld::SetCharacterPosition(CharacterId character, Vec3 position) {
    if (!character.IsValid() || character.value >= mImpl->characters.size()) {
        return;
    }
    CharacterEntry &entry = *mImpl->characters[character.value];
    entry.character->SetPosition(ToJoltR(position));
    entry.character->SetLinearVelocity(JPH::Vec3::sZero());
    entry.input.velocity = {};
}

void PhysicsWorld::SetCharacterSwimming(CharacterId character, bool swimming, float waterLevel) {
    if (!character.IsValid() || character.value >= mImpl->characters.size()) {
        return;
    }
    CharacterEntry &entry = *mImpl->characters[character.value];
    entry.swimming = swimming;
    entry.waterLevel = waterLevel;
}

bool PhysicsWorld::IsCharacterSwimming(CharacterId character) const {
    if (!character.IsValid() || character.value >= mImpl->characters.size()) {
        return false;
    }
    return mImpl->characters[character.value]->swimming;
}

CharacterState PhysicsWorld::GetCharacterState(CharacterId character) const {
    CharacterState state;
    if (!character.IsValid() || character.value >= mImpl->characters.size()) {
        return state;
    }
    const CharacterEntry &entry = *mImpl->characters[character.value];
    const JPH::CharacterVirtual &virtualCharacter = *entry.character;
    state.position = FromJolt(virtualCharacter.GetPosition());
    state.velocity = FromJolt(virtualCharacter.GetLinearVelocity());
    state.onGround = virtualCharacter.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround &&
                     !virtualCharacter.IsSlopeTooSteep(virtualCharacter.GetGroundNormal());
    state.crouching = entry.crouching;
    return state;
}

void PhysicsWorld::SetGravity(float gravity) {
    if (!mImpl) return;
    if (!std::isfinite(gravity)) {
        mImpl->lastError = "gravity must be finite";
        return;
    }
    const bool changed = std::fabs(mImpl->gravity - gravity) > 1.0e-6f;
    mImpl->gravity = gravity;
    mImpl->system.SetGravity(JPH::Vec3(0.0f, gravity, 0.0f));
    if (changed) {
        JPH::BodyIDVector ids;
        mImpl->system.GetBodies(ids);
        for (const JPH::BodyID &id : ids)
            mImpl->system.GetBodyInterface().ActivateBody(id);
    }
}

float PhysicsWorld::Gravity() const {
    return mImpl ? mImpl->gravity : DefaultGravity;
}

bool PhysicsWorld::MoveKinematic(BodyId body, Vec3 linearVelocity, Vec3 angularVelocity) {
    if (!mImpl || !IsAdded(*mImpl, body)) {
        if (mImpl) mImpl->lastError = "MoveKinematic requires a live body";
        return false;
    }
    mImpl->kinematicMotions[body.value] = {linearVelocity, angularVelocity};
    return true;
}

bool PhysicsWorld::AttachToParent(BodyId child, BodyId parent, Vec3 localPosition, Quat localRotation) {
    if (!mImpl || !IsAdded(*mImpl, child) || !IsAdded(*mImpl, parent) || child.value == parent.value) {
        if (mImpl) mImpl->lastError = "AttachToParent requires two distinct live bodies";
        return false;
    }
    mImpl->bodyParents[child.value] = ParentFrame{parent, localPosition, localRotation, true};
    return true;
}

bool PhysicsWorld::DetachFromParent(BodyId child) {
    if (!mImpl) return false;
    return mImpl->bodyParents.erase(child.value) != 0;
}

bool PhysicsWorld::AttachCharacterToParent(CharacterId child, BodyId parent, Vec3 localPosition, Quat localRotation,
                                           bool rigidPin) {
    if (!mImpl || !child.IsValid() || child.value >= mImpl->characters.size() || !IsAdded(*mImpl, parent)) {
        if (mImpl) mImpl->lastError = "AttachCharacterToParent requires a valid character and parent";
        return false;
    }
    ParentFrame frame;
    frame.parent = parent;
    frame.localPosition = localPosition;
    frame.localRotation = localRotation;
    frame.valid = true;
    frame.rigidPin = rigidPin;
    const auto existing = mImpl->characterParents.find(child.value);
    if (existing != mImpl->characterParents.end() && existing->second.parent.value == parent.value &&
        existing->second.hasLastParent) {
        frame.lastParentPos = existing->second.lastParentPos;
        frame.lastParentRotation = existing->second.lastParentRotation;
        frame.hasLastParent = true;
    }
    mImpl->characterParents[child.value] = frame;
    return true;
}

bool PhysicsWorld::DetachCharacterFromParent(CharacterId child) {
    if (!mImpl) return false;
    return mImpl->characterParents.erase(child.value) != 0;
}

bool PhysicsWorld::IsCharacterFreeWalkAttached(CharacterId child, BodyId parent) const {
    if (!mImpl || !child.IsValid())
        return false;
    const auto it = mImpl->characterParents.find(child.value);
    return it != mImpl->characterParents.end() && it->second.parent.value == parent.value &&
           !it->second.rigidPin && IsAdded(*mImpl, it->second.parent);
}

bool PhysicsWorld::LocalToWorld(BodyId parent, Vec3 localPosition, Quat localRotation, Vec3 &worldPosition,
                                Quat &worldRotation) const {
    if (!mImpl || !IsAdded(*mImpl, parent)) return false;
    const Vec3 pp = GetPosition(parent);
    const Quat pr = GetRotation(parent);
    const Vec3 rp = RotateVec(pr, localPosition);
    worldPosition = {pp.x + rp.x, pp.y + rp.y, pp.z + rp.z};
    worldRotation = QuatMul(pr, localRotation);
    return true;
}

bool PhysicsWorld::WorldToLocal(BodyId parent, Vec3 worldPosition, Quat worldRotation, Vec3 &localPosition,
                                Quat &localRotation) const {
    if (!mImpl || !IsAdded(*mImpl, parent)) return false;
    const Vec3 pp = GetPosition(parent);
    const Quat pr = GetRotation(parent);
    const Vec3 d{worldPosition.x - pp.x, worldPosition.y - pp.y, worldPosition.z - pp.z};
    localPosition = RotateVec(QuatConj(pr), d);
    localRotation = QuatMul(QuatConj(pr), worldRotation);
    return true;
}

void PhysicsWorld::StepFixed() {
    JPH::BodyInterface &bodies = mImpl->system.GetBodyInterface();
    struct Pose {
        Vec3 p{};
        Quat r{};
    };
    std::unordered_map<uint32_t, Pose> kinematicTargets;
    std::unordered_map<uint32_t, Pose> poseCache;
    std::unordered_set<uint32_t> visiting;

    // 1) Advance kinematic parent bodies to their target pose via Jolt MoveKinematic
    //    (sets the velocity Jolt integrates to the target during PhysicsSystem::Update).
    for (auto &kv : mImpl->kinematicMotions) {
        const BodyId id{kv.first};
        if (!IsAdded(*mImpl, id)) continue;
        const JPH::BodyID jid(id.value);
        if (bodies.GetMotionType(jid) != JPH::EMotionType::Kinematic) continue;
        const Vec3 p = GetPosition(id);
        const Quat r = GetRotation(id);
        const Vec3 lin = kv.second.linear;
        const Vec3 ang = kv.second.angular;
        const float angLen = std::sqrt(ang.x * ang.x + ang.y * ang.y + ang.z * ang.z);
        const Vec3 newPos{p.x + lin.x * float(kFixedDelta), p.y + lin.y * float(kFixedDelta),
                          p.z + lin.z * float(kFixedDelta)};
        Quat newRot = r;
        if (angLen > 1e-8f) {
            const Quat dq = Quat::FromAxisAngle({ang.x / angLen, ang.y / angLen, ang.z / angLen},
                                                angLen * float(kFixedDelta));
            newRot = QuatNormalized(QuatMul(r, dq));
        }
        bodies.MoveKinematic(jid, ToJoltR(newPos), ToJolt(newRot), float(kFixedDelta));
        kinematicTargets[id.value] = Pose{newPos, newRot};
    }

    // 2) Resolve attached body frames in topological order (parent before child). Kinematic
    //    parents use their target pose because Jolt applies the MoveKinematic velocity in
    //    PhysicsSystem::Update later this step.
    std::function<Pose(uint32_t)> computePose = [&](uint32_t idv) -> Pose {
        const auto cached = poseCache.find(idv);
        if (cached != poseCache.end())
            return cached->second;
        const BodyId child{idv};
        const auto bitch = mImpl->bodyParents.find(idv);
        if (bitch != mImpl->bodyParents.end() && IsAdded(*mImpl, child) && IsAdded(*mImpl, bitch->second.parent) &&
            visiting.insert(idv).second) {
            const ParentFrame &pf = bitch->second;
            const Pose pp = computePose(pf.parent.value);
            const Vec3 rp = RotateVec(pp.r, pf.localPosition);
            const Pose out{{pp.p.x + rp.x, pp.p.y + rp.y, pp.p.z + rp.z},
                           QuatNormalized(QuatMul(pp.r, pf.localRotation))};
            visiting.erase(idv);
            poseCache[idv] = out;
            bodies.SetPositionAndRotation(JPH::BodyID(idv), ToJoltR(out.p), ToJolt(out.r),
                                          JPH::EActivation::Activate);
            return out;
        }
        Pose base{};
        const auto kit = kinematicTargets.find(idv);
        if (kit != kinematicTargets.end()) {
            base = kit->second;
        } else {
            base.p = GetPosition(child);
            base.r = GetRotation(child);
        }
        poseCache[idv] = base;
        return base;
    };
    for (const auto &kv : mImpl->bodyParents)
        computePose(kv.first);

    // 3) Place attached characters: rigid pin (seated, full 3D) or free-walk carry
    //    (translation + yaw delta about world Y so upright characters ride rotating decks).
    for (auto &kv : mImpl->characterParents) {
        if (kv.first >= mImpl->characters.size()) continue;
        ParentFrame &pf = kv.second;
        if (!IsAdded(*mImpl, pf.parent)) continue;
        const Pose pp = computePose(pf.parent.value);
        CharacterEntry &entry = *mImpl->characters[kv.first];
        if (pf.rigidPin) {
            const Vec3 rp = RotateVec(pp.r, pf.localPosition);
            entry.character->SetPosition(ToJoltR(Vec3{pp.p.x + rp.x, pp.p.y + rp.y, pp.p.z + rp.z}));
            entry.character->SetRotation(ToJolt(QuatNormalized(QuatMul(pp.r, pf.localRotation))));
        } else {
            if (!pf.hasLastParent) {
                pf.lastParentPos = pp.p;
                pf.lastParentRotation = pp.r;
                pf.hasLastParent = true;
            }
            const float prevYaw = YawFromQuat(pf.lastParentRotation);
            const float curYaw = YawFromQuat(pp.r);
            const float dyaw = std::atan2(std::sin(curYaw - prevYaw), std::cos(curYaw - prevYaw));
            const JPH::RVec3 cp = entry.character->GetPosition();
            const Vec3 rel{float(cp.GetX()) - pf.lastParentPos.x, float(cp.GetY()) - pf.lastParentPos.y,
                           float(cp.GetZ()) - pf.lastParentPos.z};
            const Vec3 carried = RotateY(rel, dyaw);
            entry.character->SetPosition(ToJoltR(Vec3{pp.p.x + carried.x, pp.p.y + carried.y, pp.p.z + carried.z}));
        }
        pf.lastParentPos = pp.p;
        pf.lastParentRotation = pp.r;
        pf.hasLastParent = true;
    }
    for (const std::unique_ptr<CharacterEntry> &entry : mImpl->characters) {
        StepCharacter(*mImpl, *entry);
    }
    // 4) Refresh free-walk localPosition from the post-step world position.
    for (auto &kv : mImpl->characterParents) {
        if (kv.first >= mImpl->characters.size()) continue;
        ParentFrame &pf = kv.second;
        if (pf.rigidPin || !IsAdded(*mImpl, pf.parent)) continue;
        const Pose pp = computePose(pf.parent.value);
        const JPH::RVec3 cp = mImpl->characters[kv.first]->character->GetPosition();
        const Vec3 rel{float(cp.GetX()) - pp.p.x, float(cp.GetY()) - pp.p.y, float(cp.GetZ()) - pp.p.z};
        pf.localPosition = RotateVec(QuatConj(pp.r), rel);
        pf.localRotation = Quat{};
    }
    mImpl->system.Update(float(kFixedDelta), 1, &mImpl->tempAllocator, &mImpl->jobSystem);
}

void PhysicsWorld::Advance(float deltaSeconds) {
    if (deltaSeconds <= 0.0f || !std::isfinite(deltaSeconds)) {
        return;
    }
    constexpr int kMaxSubsteps = 8;
    const double clampedDelta = std::min(double(deltaSeconds), 0.25);
    mImpl->accumulator += clampedDelta;
    int steps = 0;
    // 1e-9 absorbs binary rounding of 1/60 so 1.0 s runs 60 ticks, not 59.
    while (mImpl->accumulator + 1.0e-9 >= kFixedDelta && steps < kMaxSubsteps) {
        mImpl->accumulator = std::max(0.0, mImpl->accumulator - kFixedDelta);
        StepFixed();
        ++steps;
    }
    if (steps >= kMaxSubsteps) {
        mImpl->accumulator = 0.0;
    }
}

const std::string &PhysicsWorld::GetLastError() const { return mImpl->lastError; }

} // namespace openck
