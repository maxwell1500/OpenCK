// OpenCK v3.0: navmesh-driven NPC agent states (Patrol / Chase / Strafe / CoverRetreat).
#pragma once

#include "ai/NavMesh.hpp"
#include "PhysicsWorld.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace openck {

enum class NpcAgentState {
    Patrol,
    Chase,
    Strafe,
    CoverRetreat,
};

const char *NpcAgentStateName(NpcAgentState state);

struct NpcAgentConfig {
    std::vector<Vec3> patrolPoints;
    Vec3 startPosition{};

    float patrolSpeed = 1.4f;
    float chaseSpeed = 2.6f;
    float strafeSpeed = 1.8f;
    float retreatSpeed = 3.0f;

    float visionRange = 15.0f;
    float loseTargetRange = 25.0f;
    float eyeHeight = 1.5f;
    float targetHeight = 1.2f;
    float waypointTolerance = 0.25f;
    float repathInterval = 0.35f;
    float targetMoveThreshold = 0.5f;

    float strafeRange = 4.5f;
    float strafeDuration = 1.2f;
    float strafeDelay = 1.0f;
    float strafeAngleRadians = 0.75f;

    float coverRetreatHealth = 0.35f;
    float coverRetreatDuration = 3.0f;
    float coverSearchRadius = 5.0f;

    float waypointPauseSeconds = 0.0f; // 0 keeps legacy continuous patrol (deterministic tests)
    float turnRateRadians = 4.5f;      // smooth heading turn rate when moving
};

class NpcAgent {
public:
    // navMesh must outlive the agent. physics is only passed to Update for LOS/cover rays.
    bool Initialize(const NavMesh &navMesh, const NpcAgentConfig &config, std::string *error = nullptr);
    // ignoreBody skips the agent's own physics body when tracing LOS/cover rays.
    void Update(float deltaSeconds, Vec3 targetPosition, bool targetAlive, PhysicsWorld &physics,
                BodyId ignoreBody = {});

    NpcAgentState State() const { return mState; }
    const char *StateName() const { return NpcAgentStateName(mState); }
    Vec3 Position() const { return mPosition; }
    void SetPosition(Vec3 position);
    void SetForcedRun(bool forced) { mForcedRun = forced; }
    bool ForcedRun() const { return mForcedRun; }
    // Script AI package overrides (AiTravel / AiWander / AiFollow).
    void SetTravelGoal(Vec3 goal);
    void SetPatrolPoints(std::vector<Vec3> points);
    bool HasLineOfSight() const { return mHasLineOfSight; }
    const std::vector<Vec3> &CurrentPath() const { return mPath; }
    Vec3 CurrentGoal() const { return mGoal; }
    const NpcAgentConfig &Config() const { return mConfig; }
    void SetHealth(float health) { mHealth = health; }
    float Health() const { return mHealth; }
    float FacingYaw() const { return mHeadingYaw; }
    bool IsPaused() const { return mPauseTimer > 0.0f; }

private:
    bool ComputeLineOfSight(const PhysicsWorld &physics, Vec3 target) const;
    bool RequestPath(Vec3 goal);
    bool FollowPath(float dt, float speed);
    void EnterPatrol();
    void EnterChase(Vec3 target);
    void EnterStrafe(Vec3 target);
    void EnterCoverRetreat(Vec3 target, PhysicsWorld &physics);
    Vec3 ChooseCoverGoal(Vec3 target, PhysicsWorld &physics) const;
    float DistanceTo(Vec3 p) const;

    const NavMesh *mNav = nullptr;
    NpcAgentConfig mConfig;
    NpcAgentState mState = NpcAgentState::Patrol;
    Vec3 mPosition{};
    Vec3 mGoal{};
    std::vector<Vec3> mPath;
    size_t mPathIndex = 0;
    size_t mPatrolIndex = 0;
    float mRepathTimer = 0.0f;
    float mStateTimer = 0.0f;
    float mStrafeDelayTimer = 0.0f;
    float mPauseTimer = 0.0f;
    float mCurrentSpeed = 0.0f;
    float mHeadingYaw = 0.0f;
    bool mHasHeading = false;
    float mStrafeSign = 1.0f;
    bool mForcedRun = false;
    float mHealth = 1.0f;
    bool mNeedsPath = true;
    bool mHasLineOfSight = false;
    bool mTargetAlive = false;
    BodyId mSelfBody;
};

} // namespace openck
