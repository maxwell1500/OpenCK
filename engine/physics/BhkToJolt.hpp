// OpenCK v3.0: bhk*/hknp collision blocks -> plain POD descriptors -> Jolt via PhysicsWorld.
// Pure C++17, no Qt/SDL/ImGui.
#pragma once

#include "PhysicsWorld.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

enum class BhkShapeKind : uint8_t {
    Box,
    Sphere,
    Capsule,
    ConvexHull,
    Mesh,
};

struct BhkShapeDesc {
    BhkShapeKind kind = BhkShapeKind::Box;
    Vec3 halfExtents{};             // Box
    float radius = 0.0f;            // Sphere, Capsule
    float radius1 = 0.0f;           // Capsule end A (0 = use radius)
    float radius2 = 0.0f;           // Capsule end B (0 = use radius)
    Vec3 pointA{};                  // Capsule
    Vec3 pointB{};                  // Capsule
    std::vector<Vec3> points;       // ConvexHull points, Mesh vertices
    std::vector<uint32_t> indices;  // Mesh triangles
};

enum class BhkConstraintKind : uint8_t {
    Hinge,
    LimitedHinge,
    Ragdoll,
    Fixed,
    Prismatic,
};

// Decoded bhk constraint in NIF/Havok units; entityBlockA/B are bhkRigidBody block indices.
struct BhkConstraintDesc {
    BhkConstraintKind kind = BhkConstraintKind::Hinge;
    uint32_t entityBlockA = 0xffffffffu;
    uint32_t entityBlockB = 0xffffffffu;
    Vec3 pivotA{};
    Vec3 pivotB{};
    Vec3 axisA{};      // hinge/sliding/twist axis in A-local space
    Vec3 axisB{};      // axis in B-local space
    Vec3 planeAxisA{}; // hinge zero-angle / ragdoll plane normal in A-local space
    Vec3 planeAxisB{};
    float minAngle = 0.0f; // limited hinge
    float maxAngle = 0.0f;
    float coneMaxAngle = 0.0f; // ragdoll swing cone
    float planeMinAngle = 0.0f;
    float planeMaxAngle = 0.0f;
    float twistMinAngle = 0.0f;
    float twistMaxAngle = 0.0f;
    float maxFriction = 0.0f;
    float minDistance = 0.0f; // prismatic
    float maxDistance = 0.0f;
    // Runtime motor settings (classic bhk blocks only store the motor type byte; callers may
    // configure velocity/force before InstantiateBhkConstraint).
    int32_t motorType = 0;
    bool motorEnabled = false;
    float motorTargetVelocity = 0.0f; // rad/s for hinge, m/s for prismatic
    float motorMaxForce = 0.0f;       // N*m for hinge, N for prismatic
};

struct BhkBodyDesc {
    BhkShapeDesc shape;
    bool dynamic = false;
    Vec3 position{};
    Quat rotation{};
    Vec3 linearVelocity{};
    Vec3 angularVelocity{};
    float friction = 0.5f;
    float restitution = 0.0f;
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    float mass = 1.0f;         // parsed; Jolt derives mass from the shape in SpawnBhkBody
    float gravityFactor = 1.0f; // parsed; SpawnBhkBody forwards body.gravityFactor to Jolt
};

struct BhkBlockView {
    const char *type = nullptr;
    const uint8_t *data = nullptr;
    size_t size = 0;
};

// Resolves a bhkCollisionObject (or bhkSP/bhkP/bhkBlendCollisionObject) through its
// bhkRigidBody/bhkRigidBodyT and bhk shape graph. bsVersion selects the rigid body info
// layout (<= 34 -> 550660, >= 83 and != 130 -> 2010); bsVersion 130 (2014) is unsupported.
bool TranslateBhkCollisionObject(const BhkBlockView *blocks, size_t blockCount, uint32_t collisionObjectIndex,
                                 uint32_t bsVersion, BhkBodyDesc &out, std::string &error);

// Decodes a Fallout 4 hk_2014 packfile or Starfield TAG0 hknp physics system payload
// (convex hull, box hull, sphere, capsule, cylinder, LOD, compound, compressed mesh).
bool TranslateHknpPhysicsSystem(const uint8_t *data, size_t size, BhkShapeDesc &out, std::string &error);

// Parses every bhk*Constraint block in the NIF block table (hinge, limited hinge, ragdoll,
// fixed/ball-socket/stiff-spring, prismatic, and bhkMalleableConstraint inner type).
bool TranslateBhkConstraints(const BhkBlockView *blocks, size_t blockCount, uint32_t bsVersion,
                             std::vector<BhkConstraintDesc> &out, std::string &error);

// Creates the Jolt joint between two spawned bodies from a translated descriptor. The
// descriptor pivots/axes must already be in engine space (local to each body).
bool InstantiateBhkConstraint(PhysicsWorld &world, const BhkConstraintDesc &constraint, BodyId bodyA, BodyId bodyB,
                              std::string &error);

// Creates the body in the world using the M1 PhysicsWorld shape helpers. Returns an
// invalid BodyId and fills error on malformed input or PhysicsWorld rejection.
BodyId SpawnBhkBody(PhysicsWorld &world, const BhkBodyDesc &body, std::string &error);

} // namespace openck
