// OpenCK v3.0 physics core: Jolt-only, no Qt/SDL/ImGui. Public header is plain C++17.
#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace openck {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    static Quat FromAxisAngle(Vec3 axis, float radians);
};

struct BodyId {
    uint32_t value = 0xffffffffu;
    bool IsValid() const { return value != 0xffffffffu; }
};

struct CharacterId {
    uint32_t value = 0xffffffffu;
    bool IsValid() const { return value != 0xffffffffu; }
};

struct ParentFrame {
    BodyId parent;
    Vec3 localPosition{};
    Quat localRotation{};
    bool valid = false;
    bool rigidPin = true; // character frames: true = seated/passenger pin, false = free-walk carry
    Vec3 lastParentPos{};
    Quat lastParentRotation{};
    bool hasLastParent = false;
};

struct BodySettings {
    bool dynamic = false;
    bool kinematic = false; // moved by MoveKinematic / velocity each fixed step
    Vec3 position{};
    Quat rotation{};
    float friction = 0.5f;
    float restitution = 0.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    float mass = 0.0f;          // <= 0 keeps Jolt's density-derived mass
    float gravityFactor = 1.0f; // 0 disables gravity on this body
    // -1 picks the default layer: static (0) for static bodies, moving (1) for dynamic
    // bodies. Layers >= 2 are self-isolated: bodies sharing a layer >= 2 do not collide
    // with each other (used by ragdoll parts so adjacent limbs never fight joints).
    int32_t objectLayer = -1;
};

struct RayHit {
    bool hit = false;
    Vec3 point{};
    Vec3 normal{};
    BodyId body{};
    float fraction = 1.0f;
};

struct ShapeCastHit {
    bool hit = false;
    Vec3 point{};
    Vec3 normal{};
    BodyId body{};
    float fraction = 1.0f;
};

struct CharacterSettings {
    Vec3 position{}; // feet; character stands on the plane y = position.y
    float radius = 0.3f;
    float standingHeight = 1.35f; // capsule cylinder height; total height = height + 2 * radius
    float crouchHeight = 0.8f;
    float maxSlopeAngleDegrees = 50.0f;
    float maxStepHeight = 0.4f;
    float jumpSpeed = 5.0f;
    float mass = 70.0f;
};

struct CharacterInput {
    Vec3 velocity{}; // desired horizontal velocity (m/s); y is ignored
    bool jump = false; // consumed on the next fixed step
    bool crouch = false;
    bool fly = false; // levitation: jump/crouch move vertically with no gravity
    float jumpMultiplier = 1.0f; // Jump magic effect scales ground jump speed
};

struct CharacterState {
    Vec3 position{}; // feet
    Vec3 velocity{};
    bool onGround = false;
    bool crouching = false;
};

class PhysicsWorld {
public:
    static constexpr float FixedDeltaSeconds = 1.0f / 60.0f;
    static constexpr float DefaultGravity = -9.81f;
    // Non-colliding/non-queryable layer for kinematic frame/proxy bodies (sensors).
    static constexpr int32_t kSensorObjectLayer = 0xfffd;

    // Per-world gravity (m/s^2). Defaults to DefaultGravity. Non-finite values are rejected;
    // changing gravity wakes all sleeping bodies.
    void SetGravity(float gravity);
    float Gravity() const;

    // Kinematic parent frames (spaceships, elevators, carts). MoveKinematic sets the body's
    // target linear/angular velocity; it is integrated once per fixed step via Jolt
    // BodyInterface::MoveKinematic. Body children ride the parent with a full 3D delta;
    // character children support a rigid pin (seated) or yaw-only carry (free walk).
    bool MoveKinematic(BodyId body, Vec3 linearVelocity, Vec3 angularVelocity);
    // Attaches a body to a parent body's local frame (child rides the parent's full 3D
    // translation + rotation delta each fixed step, topologically ordered).
    bool AttachToParent(BodyId child, BodyId parent, Vec3 localPosition, Quat localRotation);
    bool DetachFromParent(BodyId child);
    // rigidPin=true (default): character is pinned to the parent-local anchor (seated mode,
    // full 3D). rigidPin=false: free-walk mode; the character is carried by the parent's
    // translation + yaw delta about world Y before its step and its localPosition is
    // refreshed post-step so walking sticks in the parent frame.
    bool AttachCharacterToParent(CharacterId child, BodyId parent, Vec3 localPosition, Quat localRotation,
                                 bool rigidPin = true);
    bool DetachCharacterFromParent(CharacterId child);
    bool IsCharacterFreeWalkAttached(CharacterId child, BodyId parent) const;
    bool LocalToWorld(BodyId parent, Vec3 localPosition, Quat localRotation, Vec3 &worldPosition,
                      Quat &worldRotation) const;
    bool WorldToLocal(BodyId parent, Vec3 worldPosition, Quat worldRotation, Vec3 &localPosition,
                      Quat &localRotation) const;

    // Process-wide Jolt setup; call once before creating worlds and shutdown after destroying them.
    static void InitializeJolt();
    static void ShutdownJolt();

    PhysicsWorld();
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld &) = delete;
    PhysicsWorld &operator=(const PhysicsWorld &) = delete;

    // Rigid bodies. Triangle mesh and height field bodies are static-only (Jolt MustBeStatic).
    struct MeshShapeId {
        uint32_t value = std::numeric_limits<uint32_t>::max();
        bool IsValid() const { return value != std::numeric_limits<uint32_t>::max(); }
    };
    BodyId AddBox(Vec3 halfExtents, const BodySettings &settings = {});
    BodyId AddSphere(float radius, const BodySettings &settings = {});
    BodyId AddCapsule(float halfHeight, float radius, const BodySettings &settings = {});
    BodyId AddConvexHull(const std::vector<Vec3> &points, const BodySettings &settings = {});
    BodyId AddTriangleMesh(const std::vector<Vec3> &vertices, const std::vector<uint32_t> &indices,
                           const BodySettings &settings = {});
    MeshShapeId CreateTriangleMeshShape(const std::vector<Vec3> &vertices, const std::vector<uint32_t> &indices);
    BodyId AddSharedTriangleMesh(MeshShapeId shape, float scale, const BodySettings &settings = {});
    void OptimizeBroadPhase();
    BodyId AddHeightField(const std::vector<float> &samples, uint32_t sampleCount, Vec3 offset, Vec3 scale,
                          const BodySettings &settings = {});

    Vec3 GetPosition(BodyId body) const;
    Quat GetRotation(BodyId body) const;
    Vec3 GetLinearVelocity(BodyId body) const;
    Vec3 GetAngularVelocity(BodyId body) const;
    void SetLinearVelocity(BodyId body, Vec3 velocity);
    void SetAngularVelocity(BodyId body, Vec3 velocity);
    void SetBodyPosition(BodyId body, Vec3 position);
    void SetBodyRotation(BodyId body, Quat rotation);
    void RemoveBody(BodyId body);
    // Script Disable/Enable: disables collisions and physics queries without removing the body.
    bool SetBodyEnabled(BodyId body, bool enabled);
    // Applies a world-space impulse at the body's center of mass (dynamic bodies only).
    bool ApplyImpulse(BodyId body, Vec3 impulse);

    // Queries. direction is direction * max distance. ignoreBody skips one body (e.g. self LOS).
    RayHit CastRay(Vec3 origin, Vec3 direction, BodyId ignoreBody = {}) const;
    // Sweeps a sphere of the given radius along direction.
    ShapeCastHit CastShape(float radius, Vec3 origin, Vec3 direction) const;

    // Constraints. Axes must be non-zero; hinge normal is perpendicular to hingeAxis; swing-twist
    // planeAxis is perpendicular to twistAxis. Angles are radians.
    bool AddHinge(BodyId body1, BodyId body2, Vec3 anchor, Vec3 hingeAxis, Vec3 normalAxis, float limitsMin,
                  float limitsMax, bool motorEnabled = false, float motorTargetVelocity = 0.0f,
                  float motorMaxForce = 0.0f);
    bool AddFixed(BodyId body1, BodyId body2, Vec3 anchor);
    bool AddSwingTwist(BodyId body1, BodyId body2, Vec3 anchor, Vec3 twistAxis, Vec3 planeAxis,
                       float swingConeAngle, float twistMin, float twistMax);
    // Prismatic slider along axis (zero at anchor). Limits are metres; optional velocity motor in m/s and N.
    bool AddSlider(BodyId body1, BodyId body2, Vec3 anchor, Vec3 axis, Vec3 normalAxis, float limitsMin,
                   float limitsMax, bool motorEnabled = false, float motorTargetVelocity = 0.0f,
                   float motorMaxForce = 0.0f, float maxFrictionForce = 0.0f);

    CharacterId AddCharacter(const CharacterSettings &settings = {});
    void SetCharacterInput(CharacterId character, const CharacterInput &input);
    void SetCharacterPosition(CharacterId character, Vec3 position);
    bool SetCharacterScale(CharacterId character, float scale);
    CharacterState GetCharacterState(CharacterId character) const;
    // Swim mode: buoyancy toward waterLevel with damped horizontal speed; jump ascends, crouch dives.
    void SetCharacterSwimming(CharacterId character, bool swimming, float waterLevel = 0.0f);
    bool IsCharacterSwimming(CharacterId character) const;

    void StepFixed();
    // Feeds a variable frame delta into the fixed 1/60 s accumulator (runtime clamp: max
    // 0.25 s per call and at most 8 fixed steps per call). Multi-step tests use StepFixed().
    void Advance(float deltaSeconds);

    // Live rigid bodies (Jolt PhysicsSystem::GetNumBodies) and bodies left in any
    // destroyed PhysicsWorld, for ragdoll/streaming cleanup accounting.
    size_t LiveBodyCount() const;
    static size_t LeakedBodyCount();

    const std::string &GetLastError() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
