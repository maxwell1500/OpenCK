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
    Vec3 pointA{};                  // Capsule
    Vec3 pointB{};                  // Capsule
    std::vector<Vec3> points;       // ConvexHull points, Mesh vertices
    std::vector<uint32_t> indices;  // Mesh triangles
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

// Decodes a Starfield bhkPhysicsSystem payload (u32 data_length + TAG0 hknp chunk stream)
// into a convex hull descriptor.
bool TranslateHknpPhysicsSystem(const uint8_t *data, size_t size, BhkShapeDesc &out, std::string &error);

// Creates the body in the world using the M1 PhysicsWorld shape helpers. Returns an
// invalid BodyId and fills error on malformed input or PhysicsWorld rejection.
BodyId SpawnBhkBody(PhysicsWorld &world, const BhkBodyDesc &body, std::string &error);

} // namespace openck
