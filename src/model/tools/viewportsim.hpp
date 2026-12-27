#ifndef VIEWPORTSIM_HPP
#define VIEWPORTSIM_HPP

#include <QVector>
#include <QVector3D>
#include <memory>

// Snapshot-backed editor "Run Sim" solver backed by real Jolt Physics
// (openck::PhysicsWorld) when OPENCK_HAS_JOLT_PHYSICS is defined.
struct SimBody
{
    int refIndex = -1;
    QVector3D position;
    QVector3D velocity;
    float halfExtent = 0.5f;
    float halfHeight = 0.5f;
    bool isStatic = false;
    bool settled = false;
};

class ViewportSim
{
public:
    ViewportSim();
    ~ViewportSim();
    ViewportSim(const ViewportSim&) = delete;
    ViewportSim& operator=(const ViewportSim&) = delete;

    void captureSnapshot(const QVector<SimBody>& bodies);
    void step(float deltaSeconds, float groundY = 0.0f, float gravity = -9.81f);
    void runToSettle(int maxSteps = 240, float stepDt = 1.0f / 60.0f,
                     float groundY = 0.0f, float gravity = -9.81f);
    void resetToSnapshot();

    const QVector<SimBody>& bodies() const { return mBodies; }
    bool allSettled() const;
    bool usesJoltPhysics() const;

private:
    struct JoltState;
    void destroyWorld();
    void ensureWorld(float groundY);

    QVector<SimBody> mSnapshot;
    QVector<SimBody> mBodies;
    std::unique_ptr<JoltState> mJolt;
};

#endif // VIEWPORTSIM_HPP
