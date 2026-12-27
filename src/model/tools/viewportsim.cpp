#include "viewportsim.hpp"

#ifdef OPENCK_HAS_JOLT_PHYSICS
#include "PhysicsWorld.hpp"
#include <vector>
#include <QtMath>

namespace {
bool gJoltBootstrapped = false;

void ensureJoltInitialized()
{
    if (!gJoltBootstrapped)
    {
        openck::PhysicsWorld::InitializeJolt();
        gJoltBootstrapped = true;
    }
}
} // namespace

struct ViewportSim::JoltState
{
    openck::PhysicsWorld world;
    openck::BodyId groundBody{};
    std::vector<openck::BodyId> bodyIds;
    float groundY = 0.0f;

    ~JoltState()
    {
        for (openck::BodyId id : bodyIds)
        {
            if (id.IsValid())
                world.RemoveBody(id);
        }
        if (groundBody.IsValid())
            world.RemoveBody(groundBody);
    }
};
#else
struct ViewportSim::JoltState {};
#endif

ViewportSim::ViewportSim() = default;

ViewportSim::~ViewportSim()
{
    destroyWorld();
}

void ViewportSim::destroyWorld()
{
    mJolt.reset();
}

bool ViewportSim::usesJoltPhysics() const
{
#ifdef OPENCK_HAS_JOLT_PHYSICS
    return true;
#else
    return false;
#endif
}

void ViewportSim::ensureWorld(float groundY)
{
#ifdef OPENCK_HAS_JOLT_PHYSICS
    if (mJolt && qAbs(mJolt->groundY - groundY) < 1e-4f)
        return;

    destroyWorld();
    ensureJoltInitialized();

    mJolt = std::make_unique<JoltState>();
    mJolt->groundY = groundY;

    // Large static floor slab whose top surface lies exactly at y = groundY.
    openck::BodySettings floorSettings;
    floorSettings.dynamic = false;
    floorSettings.position = {0.0f, groundY - 0.5f, 0.0f};
    mJolt->groundBody = mJolt->world.AddBox({5000.0f, 0.5f, 5000.0f}, floorSettings);

    mJolt->bodyIds.resize(static_cast<size_t>(mBodies.size()));
    for (int i = 0; i < mBodies.size(); ++i)
    {
        const SimBody& b = mBodies[i];
        openck::BodySettings s;
        s.dynamic = !b.isStatic;
        s.position = {b.position.x(), b.position.y(), b.position.z()};
        s.restitution = 0.15f;
        s.friction = 0.65f;
        const float he = qMax(0.05f, b.halfExtent);
        const float hh = qMax(0.05f, b.halfHeight);
        mJolt->bodyIds[static_cast<size_t>(i)] = mJolt->world.AddBox({he, hh, he}, s);
        if (!b.isStatic && mJolt->bodyIds[static_cast<size_t>(i)].IsValid())
        {
            mJolt->world.SetLinearVelocity(
                mJolt->bodyIds[static_cast<size_t>(i)],
                {b.velocity.x(), b.velocity.y(), b.velocity.z()});
        }
    }
#else
    Q_UNUSED(groundY);
#endif
}

void ViewportSim::captureSnapshot(const QVector<SimBody>& bodies)
{
    destroyWorld();
    mSnapshot = bodies;
    mBodies = bodies;
}

void ViewportSim::step(float deltaSeconds, float groundY, float gravity)
{
    if (deltaSeconds <= 0.0f)
        return;

#ifdef OPENCK_HAS_JOLT_PHYSICS
    Q_UNUSED(gravity);
    ensureWorld(groundY);
    mJolt->world.Advance(deltaSeconds);

    for (int i = 0; i < mBodies.size(); ++i)
    {
        SimBody& b = mBodies[i];
        if (b.isStatic)
            continue;
        const openck::BodyId id = mJolt->bodyIds[static_cast<size_t>(i)];
        if (!id.IsValid())
            continue;
        const openck::Vec3 p = mJolt->world.GetPosition(id);
        const openck::Vec3 v = mJolt->world.GetLinearVelocity(id);
        b.position = QVector3D(p.x, p.y, p.z);
        b.velocity = QVector3D(v.x, v.y, v.z);
        const float speedSq = v.x * v.x + v.y * v.y + v.z * v.z;
        const float minY = groundY + b.halfHeight;
        if (p.y <= minY + 0.08f && speedSq < 0.04f)
            b.settled = true;
    }
#else
    for (SimBody& b : mBodies)
    {
        if (b.isStatic || b.settled)
            continue;
        b.velocity.setY(b.velocity.y() + gravity * deltaSeconds);
        b.position += b.velocity * deltaSeconds;
        const float minY = groundY + b.halfHeight;
        if (b.position.y() <= minY)
        {
            b.position.setY(minY);
            if (qAbs(b.velocity.y()) < 0.25f)
            {
                b.velocity = QVector3D(0.0f, 0.0f, 0.0f);
                b.settled = true;
            }
            else
            {
                b.velocity.setY(-b.velocity.y() * 0.25f);
                b.velocity.setX(b.velocity.x() * 0.7f);
                b.velocity.setZ(b.velocity.z() * 0.7f);
            }
        }
    }
#endif
}

void ViewportSim::runToSettle(int maxSteps, float stepDt, float groundY, float gravity)
{
    for (int i = 0; i < maxSteps && !allSettled(); ++i)
        step(stepDt, groundY, gravity);
}

void ViewportSim::resetToSnapshot()
{
    destroyWorld();
    mBodies = mSnapshot;
}

bool ViewportSim::allSettled() const
{
    for (const SimBody& b : mBodies)
        if (!b.isStatic && !b.settled)
            return false;
    return true;
}
