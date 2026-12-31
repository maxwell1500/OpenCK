// Standalone Jolt physics core test (no QtTest). Exits 0 on pass, non-zero on failure.
#include "BhkToJolt.hpp"
#include "PhysicsWorld.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                                              \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const double a_ = double(actual);                                                                              \
        const double e_ = double(expected);                                                                            \
        if (std::fabs(a_ - e_) > double(tol)) {                                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

using openck::BodyId;
using openck::BodySettings;
using openck::CharacterId;
using openck::CharacterInput;
using openck::CharacterSettings;
using openck::CharacterState;
using openck::PhysicsWorld;
using openck::Quat;
using openck::Vec3;

Vec3 Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 Rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 uv = Cross(u, v);
    const Vec3 uuv = Cross(u, uv);
    return {v.x + 2.0f * (q.w * uv.x + uuv.x), v.y + 2.0f * (q.w * uv.y + uuv.y),
            v.z + 2.0f * (q.w * uv.z + uuv.z)};
}

float AngleBetween(Vec3 a, Vec3 b) {
    const float la = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    const float lb = std::sqrt(b.x * b.x + b.y * b.y + b.z * b.z);
    float c = (a.x * b.x + a.y * b.y + a.z * b.z) / (la * lb);
    if (c > 1.0f) c = 1.0f;
    if (c < -1.0f) c = -1.0f;
    return std::acos(c);
}

float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void TestGravityDrop() {
    PhysicsWorld world;
    BodySettings fall;
    fall.dynamic = true;
    fall.position = {0.0f, 10.0f, 0.0f};
    fall.linearDamping = 0.0f;
    fall.angularDamping = 0.0f;
    BodyId body = world.AddSphere(0.5f, fall);
    CHECK(body.IsValid());

    for (int i = 0; i < 60; ++i) world.StepFixed(); // multi-step tests drive StepFixed()
    const double dt = double(PhysicsWorld::FixedDeltaSeconds);
    const double expectedV = PhysicsWorld::DefaultGravity * dt * 60.0;
    const double expectedY = 10.0 + PhysicsWorld::DefaultGravity * dt * dt * 60.0 * 61.0 * 0.5;
    const Vec3 p = world.GetPosition(body);
    const Vec3 v = world.GetLinearVelocity(body);
    CHECK_NEAR(v.y, expectedV, 0.05);
    CHECK_NEAR(p.y, expectedY, 0.005);
    CHECK_NEAR(p.y, 10.0 - 0.5 * 9.81, 0.1);

    // Half-step Advance calls must match fixed stepping over the same time.
    PhysicsWorld fixedWorld;
    PhysicsWorld advancedWorld;
    BodyId fixedBody = fixedWorld.AddSphere(0.5f, fall);
    BodyId advancedBody = advancedWorld.AddSphere(0.5f, fall);
    for (int i = 0; i < 60; ++i) fixedWorld.StepFixed();
    for (int i = 0; i < 120; ++i) advancedWorld.Advance(1.0f / 120.0f);
    CHECK_NEAR(advancedWorld.GetPosition(advancedBody).y, fixedWorld.GetPosition(fixedBody).y, 0.001);

    // Runtime Advance() clamps to 0.25 s / 8 fixed steps per call.
    PhysicsWorld clampedWorld;
    BodySettings clampedFall;
    clampedFall.dynamic = true;
    clampedFall.position = {0.0f, 10.0f, 0.0f};
    clampedFall.linearDamping = 0.0f;
    clampedFall.angularDamping = 0.0f;
    BodyId clampedBody = clampedWorld.AddSphere(0.5f, clampedFall);
    clampedWorld.Advance(1.0f);
    const Vec3 clampedVel = clampedWorld.GetLinearVelocity(clampedBody);
    CHECK_NEAR(clampedVel.y, PhysicsWorld::DefaultGravity * dt * 8.0, 0.05);

    std::printf("gravity drop: y=%.4f (semi-implicit %.4f), vy=%.3f\n", p.y, expectedY, v.y);
}

void TestKinematicMoveAndCleanup() {
    PhysicsWorld world;
    BodySettings kin;
    kin.kinematic = true;
    kin.position = {1.0f, 2.0f, 3.0f};
    BodyId parent = world.AddBox({0.5f, 0.5f, 0.5f}, kin);
    CHECK(parent.IsValid());
    CHECK(world.MoveKinematic(parent, {0.6f, 0.0f, 0.0f}, {0.0f, 0.3f, 0.0f}));
    world.StepFixed();
    const Vec3 p1 = world.GetPosition(parent);
    CHECK_NEAR(p1.x, 1.0f + 0.6f * float(PhysicsWorld::FixedDeltaSeconds), 0.002);
    // Jolt MoveKinematic sets the linear/angular velocity to reach the target in one step.
    const Vec3 v = world.GetLinearVelocity(parent);
    CHECK_NEAR(v.x, 0.6f, 0.02);
    const Vec3 av = world.GetAngularVelocity(parent);
    CHECK_NEAR(av.y, 0.3f, 0.05);
    const Quat r1 = world.GetRotation(parent);
    CHECK(std::fabs(r1.y) > 0.0015f && std::fabs(r1.w - 1.0f) < 0.001f);

    // Body child rides the parent rigidly (full 3D delta).
    BodySettings childSettings;
    childSettings.position = {1.0f, 2.0f, 3.0f};
    BodyId child = world.AddBox({0.2f, 0.2f, 0.2f}, childSettings);
    CHECK(world.AttachToParent(child, parent, {0.5f, 0.0f, 0.0f}, Quat{}));
    world.StepFixed();
    const Vec3 p2 = world.GetPosition(parent);
    const Vec3 cp = world.GetPosition(child);
    CHECK(std::fabs(cp.x - (p2.x + 0.5f)) < 0.01f);
    world.MoveKinematic(parent, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});

    // Sensor object layer is excluded from collision queries.
    BodySettings sensor;
    sensor.kinematic = true;
    sensor.position = {100.0f, 5.0f, 0.0f};
    sensor.objectLayer = PhysicsWorld::kSensorObjectLayer;
    BodyId sensorBody = world.AddBox({1.0f, 1.0f, 1.0f}, sensor);
    CHECK(sensorBody.IsValid());
    const auto sensorHit = world.CastRay({100.0f, 6.0f, 10.0f}, {0.0f, 0.0f, -20.0f});
    CHECK(!sensorHit.hit);

    // RemoveBody cleans kinematic/parent maps (no stale parent reference).
    world.RemoveBody(parent);
    world.StepFixed();
    CHECK(std::isfinite(world.GetPosition(child).x));
    world.RemoveBody(child);
    world.RemoveBody(sensorBody);

    // Non-finite gravity is rejected; a valid gravity change wakes a sleeping body.
    BodySettings floor;
    floor.position = {200.0f, -0.5f, 0.0f};
    BodyId floorBody = world.AddBox({10.0f, 0.5f, 10.0f}, floor);
    CHECK(floorBody.IsValid());
    BodySettings sleeper;
    sleeper.dynamic = true;
    sleeper.position = {203.0f, 0.5f, 0.0f};
    sleeper.linearDamping = 0.0f;
    sleeper.angularDamping = 0.0f;
    BodyId sleeperBody = world.AddBox({0.5f, 0.5f, 0.5f}, sleeper);
    for (int i = 0; i < 240; ++i) world.StepFixed();
    const float sleepY = world.GetPosition(sleeperBody).y;
    const float g0 = world.Gravity();
    world.SetGravity(std::numeric_limits<float>::quiet_NaN());
    CHECK_NEAR(world.Gravity(), g0, 1e-6);
    world.SetGravity(9.81f);
    for (int i = 0; i < 20; ++i) world.StepFixed();
    CHECK(world.GetPosition(sleeperBody).y > sleepY + 0.02f);
}

void TestBodyShapes() {
    PhysicsWorld world;
    BodySettings floor;
    floor.position = {0.0f, -0.5f, 0.0f};
    floor.friction = 0.8f;
    CHECK(world.AddBox({50.0f, 0.5f, 50.0f}, floor).IsValid());

    BodySettings dyn;
    dyn.dynamic = true;
    dyn.position = {0.0f, 6.0f, 0.0f};
    dyn.linearDamping = 0.0f;
    dyn.angularDamping = 0.0f;
    BodyId box = world.AddBox({0.5f, 0.5f, 0.5f}, dyn);
    dyn.position = {2.0f, 6.0f, 0.0f};
    BodyId sphere = world.AddSphere(0.5f, dyn);
    dyn.position = {-2.0f, 6.0f, 0.0f};
    BodyId capsule = world.AddCapsule(0.5f, 0.3f, dyn);
    dyn.position = {0.0f, 6.0f, 2.0f};
    BodyId hull = world.AddConvexHull({{0, 0, 0}, {0.6f, 0, 0}, {0, 0.6f, 0}, {0, 0, 0.6f}}, dyn);
    CHECK(box.IsValid());
    CHECK(sphere.IsValid());
    CHECK(capsule.IsValid());
    CHECK(hull.IsValid());

    // Static triangle mesh (two +Y facing triangles at y=1).
    const std::vector<Vec3> meshVertices = {{8, 1, 8}, {8, 1, 12}, {12, 1, 12}, {12, 1, 8}};
    const std::vector<uint32_t> meshIndices = {0, 1, 2, 0, 2, 3};
    BodyId mesh = world.AddTriangleMesh(meshVertices, meshIndices);
    CHECK(mesh.IsValid());

    // Static flat height field at y=1 over x,z in [-14,-10] x [-2,2].
    const uint32_t count = 5;
    const std::vector<float> samples(count * count, 0.0f);
    BodyId heightField = world.AddHeightField(samples, count, {-14.0f, 1.0f, -2.0f}, {1.0f, 1.0f, 1.0f});
    CHECK(heightField.IsValid());

    // Jolt only supports static mesh/heightfield bodies; dynamic requests must fail cleanly.
    dyn.position = {0.0f, 0.0f, 0.0f};
    CHECK(!world.AddTriangleMesh(meshVertices, meshIndices, dyn).IsValid());
    CHECK(!world.GetLastError().empty());
    CHECK(!world.AddHeightField(samples, count, {-14.0f, 1.0f, -2.0f}, {1.0f, 1.0f, 1.0f}, dyn).IsValid());

    for (int i = 0; i < 180; ++i) world.StepFixed();
    CHECK_NEAR(world.GetPosition(box).y, 0.5, 0.05);
    CHECK_NEAR(world.GetPosition(sphere).y, 0.5, 0.05);
    CHECK_NEAR(world.GetPosition(capsule).y, 0.8, 0.05);
    const Vec3 hullPos = world.GetPosition(hull);
    CHECK(hullPos.y > -0.5f && hullPos.y < 1.5f);
    CHECK(std::fabs(world.GetLinearVelocity(hull).y) < 0.1f);

    const openck::RayHit meshHit = world.CastRay({10.0f, 5.0f, 10.0f}, {0.0f, -4.0f, 0.0f});
    CHECK(meshHit.hit);
    CHECK(meshHit.body.value == mesh.value);
    CHECK_NEAR(meshHit.point.y, 1.0, 0.01);
    CHECK(Dot(meshHit.normal, {0, 1, 0}) > 0.99f);

    const openck::RayHit fieldHit = world.CastRay({-12.0f, 5.0f, 0.0f}, {0.0f, -4.0f, 0.0f});
    CHECK(fieldHit.hit);
    CHECK(fieldHit.body.value == heightField.value);
    CHECK_NEAR(fieldHit.point.y, 1.0, 0.02);
    CHECK(Dot(fieldHit.normal, {0, 1, 0}) > 0.95f);

    std::printf("body shapes: boxY=%.3f sphereY=%.3f capsuleY=%.3f hullY=%.3f meshY=%.3f fieldY=%.3f\n",
                world.GetPosition(box).y, world.GetPosition(sphere).y, world.GetPosition(capsule).y, hullPos.y,
                meshHit.point.y, fieldHit.point.y);
}

void TestQueries() {
    PhysicsWorld world;
    // Triangle at y=0 with vertices in CCW order seen from +Y -> face normal +Y.
    const std::vector<Vec3> vertices = {{0, 0, 0}, {0, 0, 1}, {1, 0, 0}};
    BodyId tri = world.AddTriangleMesh(vertices, {0, 1, 2});
    CHECK(tri.IsValid());

    const openck::RayHit hit = world.CastRay({0.2f, 5.0f, 0.2f}, {0.0f, -10.0f, 0.0f});
    CHECK(hit.hit);
    CHECK(hit.body.value == tri.value);
    CHECK_NEAR(hit.point.x, 0.2, 0.002);
    CHECK_NEAR(hit.point.y, 0.0, 0.002);
    CHECK_NEAR(hit.point.z, 0.2, 0.002);
    CHECK_NEAR(hit.fraction, 0.5, 0.002);
    CHECK_NEAR(hit.normal.x, 0.0, 0.001);
    CHECK_NEAR(hit.normal.y, 1.0, 0.001);
    CHECK_NEAR(hit.normal.z, 0.0, 0.001);

    // Ray that misses the triangle.
    const openck::RayHit miss = world.CastRay({5.0f, 5.0f, 5.0f}, {0.0f, -10.0f, 0.0f});
    CHECK(!miss.hit);

    BodySettings boxSettings;
    boxSettings.position = {5.0f, 1.0f, 0.0f};
    BodyId box = world.AddBox({1.0f, 1.0f, 1.0f}, boxSettings);
    CHECK(box.IsValid());

    // Sphere radius 0.5 swept +X at y=1: box face is at x=4, sphere center at x=3.5 -> fraction 0.35.
    const openck::ShapeCastHit cast = world.CastShape(0.5f, {0.0f, 1.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
    CHECK(cast.hit);
    CHECK(cast.body.value == box.value);
    CHECK_NEAR(cast.fraction, 0.35, 0.02);
    CHECK_NEAR(cast.point.x, 4.0, 0.03);
    CHECK_NEAR(cast.point.y, 1.0, 0.03);
    CHECK(Dot(cast.normal, {-1.0f, 0.0f, 0.0f}) > 0.99f);
    CHECK(!world.CastShape(0.5f, {0.0f, 5.0f, 0.0f}, {10.0f, 0.0f, 0.0f}).hit);

    std::printf("ray hit: p=(%.2f, %.2f, %.2f) n=(%.2f, %.2f, %.2f) fraction=%.3f\n", hit.point.x, hit.point.y,
                hit.point.z, hit.normal.x, hit.normal.y, hit.normal.z, hit.fraction);
    std::printf("shape cast: p=(%.2f, %.2f, %.2f) n=(%.2f, %.2f, %.2f) fraction=%.3f\n", cast.point.x, cast.point.y,
                cast.point.z, cast.normal.x, cast.normal.y, cast.normal.z, cast.fraction);
}

void TestHinge() {
    PhysicsWorld world;
    BodySettings post;
    post.position = {-1.0f, 1.0f, 0.0f}; // out of the door's swing radius
    BodyId postId = world.AddBox({0.1f, 1.0f, 0.1f}, post);
    BodySettings door;
    door.dynamic = true;
    door.position = {0.5f, 1.0f, 0.0f};
    door.linearDamping = 0.0f;
    door.angularDamping = 0.0f;
    BodyId doorId = world.AddBox({0.5f, 1.0f, 0.1f}, door);
    CHECK(postId.IsValid());
    CHECK(doorId.IsValid());

    const float limit = 1.0f;
    CHECK(world.AddHinge(postId, doorId, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.0f, limit));
    // Invalid axes must be rejected, not crash.
    CHECK(!world.AddHinge(postId, doorId, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.0f, limit));

    world.SetAngularVelocity(doorId, {0.0f, 4.0f, 0.0f});
    float maxAngle = 0.0f;
    for (int i = 0; i < 180; ++i) {
        world.StepFixed();
        const Quat rot = world.GetRotation(doorId);
        const float angle = 2.0f * std::atan2(rot.y, rot.w);
        if (angle > maxAngle) maxAngle = angle;
    }
    const Quat finalRot = world.GetRotation(doorId);
    const float finalAngle = 2.0f * std::atan2(finalRot.y, finalRot.w);
    const Vec3 pos = world.GetPosition(doorId);
    CHECK(finalAngle > 0.5f);
    CHECK_NEAR(finalAngle, limit, 0.08);
    CHECK(maxAngle <= limit + 0.15f);
    CHECK_NEAR(world.GetAngularVelocity(doorId).y, 0.0, 0.1);
    CHECK_NEAR(pos.y, 1.0, 0.05);
    // Door edge must stay on the hinge axis at radius 0.5 from the anchor.
    CHECK_NEAR(std::sqrt(pos.x * pos.x + pos.z * pos.z), 0.5, 0.05);

    std::printf("hinge: final angle=%.3f rad (limit %.2f), max=%.3f, pos=(%.3f, %.3f, %.3f)\n", finalAngle, limit,
                maxAngle, pos.x, pos.y, pos.z);
}

void TestFixedAndSwingTwist() {
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.0f, 0.0f};
        BodyId anchor = world.AddBox({0.2f, 0.2f, 0.2f}, anchorSettings);
        BodySettings plankSettings;
        plankSettings.dynamic = true;
        plankSettings.position = {1.0f, 5.0f, 0.0f};
        plankSettings.linearDamping = 0.0f;
        plankSettings.angularDamping = 0.0f;
        BodyId plank = world.AddBox({0.5f, 0.1f, 0.1f}, plankSettings);
        CHECK(anchor.IsValid());
        CHECK(plank.IsValid());
        CHECK(world.AddFixed(anchor, plank, {0.5f, 5.0f, 0.0f}));
        for (int i = 0; i < 180; ++i) world.StepFixed();
        const Vec3 pos = world.GetPosition(plank);
        const Quat rot = world.GetRotation(plank);
        CHECK_NEAR(pos.x, 1.0, 0.05);
        CHECK_NEAR(pos.y, 5.0, 0.05);
        CHECK_NEAR(pos.z, 0.0, 0.05);
        CHECK(Dot(Rotate(rot, {1, 0, 0}), {1, 0, 0}) > 0.999f);
        CHECK(Dot(Rotate(rot, {0, 1, 0}), {0, 1, 0}) > 0.999f);
        std::printf("fixed: pos=(%.3f, %.3f, %.3f)\n", pos.x, pos.y, pos.z);
    }
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.4f, 0.0f}; // clear of the hanging limb below
        BodyId anchor = world.AddBox({0.2f, 0.2f, 0.2f}, anchorSettings);
        BodySettings limbSettings;
        limbSettings.dynamic = true;
        limbSettings.position = {0.0f, 4.5f, 0.0f};
        limbSettings.linearDamping = 0.0f;
        limbSettings.angularDamping = 0.0f;
        BodyId limb = world.AddBox({0.2f, 0.5f, 0.2f}, limbSettings);
        CHECK(anchor.IsValid());
        CHECK(limb.IsValid());
        CHECK(world.AddSwingTwist(anchor, limb, {0.0f, 5.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.4f,
                                  -0.5f, 0.5f));
        for (int i = 0; i < 180; ++i) world.StepFixed();
        Vec3 pos = world.GetPosition(limb);
        CHECK_NEAR(pos.x, 0.0, 0.05);
        CHECK_NEAR(pos.y, 4.5, 0.05);
        CHECK_NEAR(pos.z, 0.0, 0.05);

        // Twist about the twist axis: rotates up to the twist limit, anchor and axis stay put.
        world.SetAngularVelocity(limb, {0.0f, 4.0f, 0.0f});
        for (int i = 0; i < 90; ++i) world.StepFixed();
        Quat rot = world.GetRotation(limb);
        pos = world.GetPosition(limb);
        const float twistAngle = 2.0f * std::atan2(rot.y, rot.w);
        CHECK(twistAngle > 0.2f);
        CHECK_NEAR(twistAngle, 0.5, 0.12);
        CHECK(Dot(Rotate(rot, {0, 1, 0}), {0, 1, 0}) > 0.99f);
        CHECK_NEAR(pos.x, 0.0, 0.05);
        CHECK_NEAR(pos.y, 4.5, 0.05);
        CHECK_NEAR(pos.z, 0.0, 0.05);

        // Swing about Z: twist axis tilts up to the swing cone, not further.
        world.SetAngularVelocity(limb, {0.0f, 0.0f, 6.0f});
        for (int i = 0; i < 60; ++i) world.StepFixed();
        rot = world.GetRotation(limb);
        pos = world.GetPosition(limb);
        const float swingAngle = AngleBetween(Rotate(rot, {0, 1, 0}), {0, 1, 0});
        CHECK(swingAngle > 0.15f);
        CHECK(swingAngle <= 0.4f + 0.12f);
        // Anchor stays at the top of the limb: COM keeps a 0.5 m radius around it.
        const Vec3 fromAnchor{pos.x, pos.y - 5.0f, pos.z};
        CHECK_NEAR(std::sqrt(Dot(fromAnchor, fromAnchor)), 0.5, 0.08);
        std::printf("swing-twist: twist=%.3f rad (limit 0.50), swing=%.3f rad (cone 0.40), pos=(%.3f, %.3f, %.3f)\n",
                    twistAngle, swingAngle, pos.x, pos.y, pos.z);
    }
}

BodyId AddFlatFloor(PhysicsWorld &world) {
    BodySettings floor;
    floor.position = {0.0f, -0.5f, 0.0f};
    floor.friction = 0.8f;
    return world.AddBox({40.0f, 0.5f, 40.0f}, floor);
}

void PrintCharacterState(const char *label, const CharacterState &st) {
    std::printf("  %s: pos=(%.3f, %.3f, %.3f) vel=(%.2f, %.2f, %.2f) onGround=%d crouching=%d\n", label, st.position.x,
                st.position.y, st.position.z, st.velocity.x, st.velocity.y, st.velocity.z, st.onGround,
                st.crouching);
}

void TestCharacterSlope() {
    {
        PhysicsWorld world;
        CHECK(AddFlatFloor(world).IsValid());
        const float pi = 3.14159265f;
        const float theta = 20.0f * pi / 180.0f;
        const float length = 10.0f;
        const float halfT = 0.1f;
        const float x0 = 1.5f;
        BodySettings ramp;
        ramp.rotation = Quat::FromAxisAngle({0, 0, 1}, theta);
        ramp.position = {x0 + 0.5f * length * std::cos(theta) + halfT * std::sin(theta),
                         0.5f * length * std::sin(theta) - halfT * std::cos(theta), 0.0f};
        CHECK(world.AddBox({0.5f * length, halfT, 2.0f}, ramp).IsValid());

        CharacterId c = world.AddCharacter({{0.5f, 0.05f, 0.0f}});
        CHECK(c.IsValid());
        CharacterInput in;
        in.velocity = {3.0f, 0.0f, 0.0f};
        for (int i = 0; i < 150; ++i) {
            world.SetCharacterInput(c, in);
            world.StepFixed();
        }
        const CharacterState st = world.GetCharacterState(c);
        PrintCharacterState("slope 20deg", st);
        CHECK(st.position.x > 4.0f);
        CHECK(st.position.y > 1.0f);
        CHECK(st.onGround);
        CHECK_NEAR(st.position.y, std::tan(theta) * (st.position.x - x0), 0.15);
    }
    {
        PhysicsWorld world;
        CHECK(AddFlatFloor(world).IsValid());
        const float pi = 3.14159265f;
        const float theta = 60.0f * pi / 180.0f;
        const float length = 6.0f;
        const float halfT = 0.1f;
        const float x0 = 1.5f;
        BodySettings ramp;
        ramp.rotation = Quat::FromAxisAngle({0, 0, 1}, theta);
        ramp.position = {x0 + 0.5f * length * std::cos(theta) + halfT * std::sin(theta),
                         0.5f * length * std::sin(theta) - halfT * std::cos(theta), 0.0f};
        CHECK(world.AddBox({0.5f * length, halfT, 2.0f}, ramp).IsValid());

        CharacterId c = world.AddCharacter({{0.5f, 0.05f, 0.0f}});
        CHECK(c.IsValid());
        CharacterInput in;
        in.velocity = {3.0f, 0.0f, 0.0f};
        for (int i = 0; i < 120; ++i) {
            world.SetCharacterInput(c, in);
            world.StepFixed();
        }
        const CharacterState st = world.GetCharacterState(c);
        PrintCharacterState("slope 60deg", st);
        CHECK(st.position.x < 2.2f);
        CHECK(st.position.y < 0.5f);
    }
}

void TestCharacterWall() {
    PhysicsWorld world;
    CHECK(AddFlatFloor(world).IsValid());
    BodySettings wall;
    wall.position = {4.0f, 2.0f, 0.0f};
    CHECK(world.AddBox({0.25f, 2.0f, 3.0f}, wall).IsValid());

    CharacterId c = world.AddCharacter({{1.0f, 0.05f, 0.0f}});
    CHECK(c.IsValid());
    CharacterInput in;
    in.velocity = {3.0f, 0.0f, 0.0f};
    for (int i = 0; i < 120; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    const CharacterState st = world.GetCharacterState(c);
    PrintCharacterState("wall", st);
    CHECK(st.position.x > 3.2f);
    CHECK(st.position.x < 3.6f);
    CHECK(st.onGround);
}

void TestCharacterJump() {
    PhysicsWorld world;
    CHECK(AddFlatFloor(world).IsValid());
    CharacterId c = world.AddCharacter({{0.0f, 0.05f, 0.0f}});
    CHECK(c.IsValid());
    CharacterInput in;
    for (int i = 0; i < 30; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    CharacterState st = world.GetCharacterState(c);
    CHECK(st.onGround);
    const float groundY = st.position.y;

    in.jump = true;
    world.SetCharacterInput(c, in);
    world.StepFixed();
    in.jump = false;
    st = world.GetCharacterState(c);
    CHECK(!st.onGround);
    CHECK(st.velocity.y > 3.0f);

    float maxY = st.position.y;
    for (int i = 0; i < 119; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
        const CharacterState mid = world.GetCharacterState(c);
        if (mid.position.y > maxY) maxY = mid.position.y;
    }
    st = world.GetCharacterState(c);
    PrintCharacterState("jump landed", st);
    CHECK(maxY - groundY > 0.8f);
    CHECK(maxY - groundY < 1.6f);
    CHECK(st.onGround);
    CHECK_NEAR(st.position.y, groundY, 0.05);
    std::printf("  jump apex height=%.3f m\n", maxY - groundY);
}

void TestCharacterCrouch() {
    PhysicsWorld world;
    CHECK(AddFlatFloor(world).IsValid());
    BodySettings ceiling;
    ceiling.position = {3.5f, 1.65f, 0.0f}; // bottom at y=1.55, x in [2,5]
    CHECK(world.AddBox({1.5f, 0.1f, 2.0f}, ceiling).IsValid());

    CharacterId c = world.AddCharacter({{0.0f, 0.05f, 0.0f}});
    CHECK(c.IsValid());
    CharacterInput in;
    for (int i = 0; i < 30; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    CHECK(!world.GetCharacterState(c).crouching);

    in.crouch = true;
    world.SetCharacterInput(c, in);
    world.StepFixed();
    CHECK(world.GetCharacterState(c).crouching);

    // Crouched walk under the low ceiling (x 0 -> ~3).
    in.velocity = {2.0f, 0.0f, 0.0f};
    for (int i = 0; i < 90; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    CharacterState st = world.GetCharacterState(c);
    CHECK(st.crouching);
    CHECK(st.position.x > 2.5f && st.position.x < 3.5f);

    // Standing up under the ceiling must fail and keep the character crouched.
    in.velocity = {0.0f, 0.0f, 0.0f};
    in.crouch = false;
    for (int i = 0; i < 10; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    st = world.GetCharacterState(c);
    CHECK(st.crouching);
    PrintCharacterState("under ceiling", st);

    // Crouched walk out from under the ceiling; standing then succeeds.
    in.velocity = {2.0f, 0.0f, 0.0f};
    for (int i = 0; i < 90; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    st = world.GetCharacterState(c);
    CHECK(!st.crouching);
    CHECK(st.position.x > 5.3f);
    PrintCharacterState("crouch released", st);
}

void TestCharacterStairs() {
    PhysicsWorld world;
    CHECK(AddFlatFloor(world).IsValid());
    const int stepCount = 5;

    const float stepHeight = 0.2f;
    const float stepDepth = 0.4f;
    const float startX = 1.5f;
    for (int i = 0; i < stepCount; ++i) {
        const float top = (i + 1) * stepHeight;
        BodySettings step;
        step.position = {startX + (i + 0.5f) * stepDepth, 0.5f * top, 0.0f};
        CHECK(world.AddBox({0.5f * stepDepth, 0.5f * top, 1.5f}, step).IsValid());
    }
    const float platformX0 = startX + stepCount * stepDepth; // 3.5
    BodySettings platform;
    platform.position = {0.5f * (platformX0 + 12.0f), 0.5f, 0.0f};
    CHECK(world.AddBox({0.5f * (12.0f - platformX0), 0.5f, 1.5f}, platform).IsValid());

    CharacterId c = world.AddCharacter({{0.5f, 0.05f, 0.0f}});
    CHECK(c.IsValid());
    CharacterInput in;
    in.velocity = {2.5f, 0.0f, 0.0f};
    for (int i = 0; i < 150; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    const CharacterState st = world.GetCharacterState(c);
    PrintCharacterState("stairs", st);
    CHECK(st.position.x > 4.5f);
    CHECK(st.position.y > 0.9f);
    CHECK_NEAR(st.position.y, 1.0, 0.08);
    CHECK(st.onGround);
}

void TestMovingParentFrames() {
    PhysicsWorld world;
    CHECK(AddFlatFloor(world).IsValid());
    BodySettings plat;
    plat.kinematic = true;
    plat.position = {0.0f, 0.5f, 0.0f};
    plat.friction = 0.9f;
    BodyId platform = world.AddBox({3.0f, 0.5f, 3.0f}, plat);
    CHECK(platform.IsValid());

    CharacterId c = world.AddCharacter({{1.5f, 1.05f, 0.0f}});
    CHECK(c.IsValid());
    CharacterInput in;
    for (int i = 0; i < 10; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    CharacterState st = world.GetCharacterState(c);
    Vec3 localPos{};
    Quat localRot{};
    CHECK(world.WorldToLocal(platform, st.position, Quat{}, localPos, localRot));
    const Vec3 anchor = localPos;

    CHECK(world.AttachCharacterToParent(c, platform, localPos, Quat{}));
    // Moving + yaw-rotating kinematic platform.
    CHECK(world.MoveKinematic(platform, {0.4f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f}));
    for (int i = 0; i < 60; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    st = world.GetCharacterState(c);
    CHECK(world.WorldToLocal(platform, st.position, Quat{}, localPos, localRot));
    CHECK_NEAR(localPos.x, anchor.x, 0.12);
    CHECK_NEAR(localPos.y, anchor.y, 0.12);
    CHECK_NEAR(localPos.z, anchor.z, 0.12);
    // Platform actually moved and rotated.
    const Vec3 platformPos = world.GetPosition(platform);
    CHECK(platformPos.x > 0.2f);

    // Zero-G: gravity off, character still rides the parent.
    world.SetGravity(0.0f);
    CHECK_NEAR(world.Gravity(), 0.0, 1e-6);
    CHECK(world.MoveKinematic(platform, {0.0f, 0.0f, 0.3f}, {0.0f, 0.0f, 0.0f}));
    for (int i = 0; i < 30; ++i) {
        world.SetCharacterInput(c, in);
        world.StepFixed();
    }
    st = world.GetCharacterState(c);
    CHECK(world.WorldToLocal(platform, st.position, Quat{}, localPos, localRot));
    CHECK_NEAR(localPos.x, anchor.x, 0.12);
    CHECK_NEAR(localPos.y, anchor.y, 0.12);
    CHECK_NEAR(localPos.z, anchor.z, 0.12);
    CHECK(world.DetachCharacterFromParent(c));
}

void TestSliderAndMotors() {
    using namespace openck;
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.5f, 0.0f};
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings moverSettings;
        moverSettings.dynamic = true;
        moverSettings.position = {0.3f, 5.0f, 0.0f};
        moverSettings.linearDamping = 0.0f;
        moverSettings.angularDamping = 0.0f;
        const BodyId mover = world.AddBox({0.1f, 0.1f, 0.1f}, moverSettings);
        CHECK(anchor.IsValid());
        CHECK(mover.IsValid());
        CHECK(world.AddSlider(anchor, mover, {0.2f, 5.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                              -0.5f, 1.0f));
        // Perpendicular axes are rejected.
        CHECK(!world.AddSlider(anchor, mover, {0.2f, 5.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                               -0.5f, 1.0f));
        world.SetLinearVelocity(mover, {3.0f, 0.0f, 0.0f});
        for (int i = 0; i < 180; ++i) world.StepFixed();
        Vec3 pos = world.GetPosition(mover);
        CHECK_NEAR(pos.x, 1.3f, 0.08f);
        CHECK_NEAR(pos.y, 5.0f, 0.05f);
        CHECK_NEAR(world.GetLinearVelocity(mover).x, 0.0f, 0.15f);
        world.SetLinearVelocity(mover, {-3.0f, 0.0f, 0.0f});
        for (int i = 0; i < 240; ++i) world.StepFixed();
        pos = world.GetPosition(mover);
        CHECK_NEAR(pos.x, -0.2f, 0.08f);
        CHECK_NEAR(pos.y, 5.0f, 0.05f);
        std::printf("slider: limits stop at x=%.3f / -0.2 (y=%.3f)\n", 1.3, pos.y);
    }
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.5f, 0.0f};
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings moverSettings;
        moverSettings.dynamic = true;
        moverSettings.position = {0.3f, 5.0f, 0.0f};
        moverSettings.linearDamping = 0.0f;
        moverSettings.angularDamping = 0.0f;
        const BodyId mover = world.AddBox({0.1f, 0.1f, 0.1f}, moverSettings);
        CHECK(world.AddSlider(anchor, mover, {0.2f, 5.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                              -0.5f, 2.0f, true, 2.0f, 200.0f));
        for (int i = 0; i < 180; ++i) world.StepFixed();
        const Vec3 pos = world.GetPosition(mover);
        CHECK(pos.x > 1.5f);
        CHECK_NEAR(pos.x, 2.3f, 0.1f);
        CHECK_NEAR(pos.y, 5.0f, 0.05f);
        CHECK(std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z));
        std::printf("slider motor: drove to x=%.3f (limit 2.0 m), y=%.3f\n", pos.x, pos.y);
    }
    {
        PhysicsWorld world;
        BodySettings postSettings;
        postSettings.position = {-1.0f, 1.0f, 0.0f};
        const BodyId post = world.AddBox({0.1f, 1.0f, 0.1f}, postSettings);
        BodySettings doorSettings;
        doorSettings.dynamic = true;
        doorSettings.position = {0.5f, 1.0f, 0.0f};
        doorSettings.linearDamping = 0.0f;
        doorSettings.angularDamping = 0.0f;
        const BodyId door = world.AddBox({0.5f, 1.0f, 0.1f}, doorSettings);
        CHECK(world.AddHinge(post, door, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.0f,
                             1.0f, true, 2.0f, 40.0f));
        for (int i = 0; i < 180; ++i) world.StepFixed();
        const Quat rot = world.GetRotation(door);
        const float angle = 2.0f * std::atan2(rot.y, rot.w);
        const Vec3 pos = world.GetPosition(door);
        CHECK(angle > 0.6f);
        CHECK_NEAR(angle, 1.0f, 0.08f);
        CHECK_NEAR(world.GetAngularVelocity(door).y, 0.0f, 0.15f);
        CHECK_NEAR(pos.y, 1.0f, 0.05f);
        CHECK(std::isfinite(angle) && std::isfinite(pos.x));
        std::printf("hinge motor: drove to angle=%.3f rad (limit 1.0)\n", angle);
    }
}

void TestBhkConstraintBridge() {
    using namespace openck;
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {0.0f, 5.0f, 0.0f};
        const BodyId anchor = world.AddBox({0.2f, 0.2f, 0.2f}, anchorSettings);
        BodySettings plankSettings;
        plankSettings.dynamic = true;
        plankSettings.position = {1.0f, 5.0f, 0.0f};
        plankSettings.linearDamping = 0.0f;
        plankSettings.angularDamping = 0.0f;
        const BodyId plank = world.AddBox({0.5f, 0.1f, 0.1f}, plankSettings);
        BhkConstraintDesc fixed;
        fixed.kind = BhkConstraintKind::Fixed;
        fixed.pivotA = {0.5f, 0.0f, 0.0f};
        std::string error;
        CHECK(InstantiateBhkConstraint(world, fixed, anchor, plank, error));
        for (int i = 0; i < 120; ++i) world.StepFixed();
        const Vec3 p = world.GetPosition(plank);
        CHECK_NEAR(p.x, 1.0, 0.05);
        CHECK_NEAR(p.y, 5.0, 0.05);
        CHECK_NEAR(p.z, 0.0, 0.05);
    }
    {
        PhysicsWorld world;
        BodySettings anchorSettings;
        anchorSettings.position = {-2.0f, 1.0f, 0.0f}; // clear of the door's swing radius
        const BodyId anchor = world.AddBox({0.1f, 0.1f, 0.1f}, anchorSettings);
        BodySettings doorSettings;
        doorSettings.dynamic = true;
        doorSettings.position = {0.5f, 1.0f, 0.0f};
        doorSettings.linearDamping = 0.0f;
        doorSettings.angularDamping = 0.0f;
        const BodyId door = world.AddBox({0.5f, 1.0f, 0.1f}, doorSettings);
        BhkConstraintDesc hinge;
        hinge.kind = BhkConstraintKind::LimitedHinge;
        hinge.pivotA = {2.0f, 0.0f, 0.0f}; // anchor world = (0,1,0)
        hinge.axisA = {0.0f, 1.0f, 0.0f};
        hinge.planeAxisA = {1.0f, 0.0f, 0.0f};
        hinge.minAngle = 0.0f;
        hinge.maxAngle = 0.75f;
        std::string error;
        CHECK(InstantiateBhkConstraint(world, hinge, anchor, door, error));
        world.SetAngularVelocity(door, {0.0f, 5.0f, 0.0f});
        float maxAngle = 0.0f;
        for (int i = 0; i < 180; ++i) {
            world.StepFixed();
            const Quat rot = world.GetRotation(door);
            const float angle = 2.0f * std::atan2(rot.y, rot.w);
            if (angle > maxAngle) maxAngle = angle;
        }
        const Quat rot = world.GetRotation(door);
        const float finalAngle = 2.0f * std::atan2(rot.y, rot.w);
        CHECK(finalAngle > 0.6f);
        CHECK(maxAngle <= 0.75f + 0.15f);
        CHECK_NEAR(world.GetPosition(door).y, 1.0, 0.05);
    }
    std::printf("bhk constraint bridge: fixed pivot + limited-hinge angle ok\n");
}

} // namespace

int main() {
    PhysicsWorld::InitializeJolt();
    TestGravityDrop();
    TestBodyShapes();
    TestQueries();
    TestHinge();
    TestFixedAndSwingTwist();
    TestSliderAndMotors();
    TestCharacterSlope();
    TestCharacterWall();
    TestCharacterJump();
    TestCharacterCrouch();
    TestCharacterStairs();
    TestMovingParentFrames();
    TestKinematicMoveAndCleanup();
    TestBhkConstraintBridge();
    PhysicsWorld::ShutdownJolt();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
