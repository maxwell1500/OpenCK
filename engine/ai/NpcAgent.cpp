#include "ai/NpcAgent.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace openck {
namespace {

bool Finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

Vec3 HorizontalDir(Vec3 from, Vec3 to)
{
    Vec3 d{to.x - from.x, 0.0f, to.z - from.z};
    const float len = std::sqrt(d.x * d.x + d.z * d.z);
    if (len <= 1.0e-5f)
        return {1.0f, 0.0f, 0.0f};
    return {d.x / len, 0.0f, d.z / len};
}

} // namespace

const char *NpcAgentStateName(NpcAgentState state)
{
    switch (state) {
    case NpcAgentState::Patrol: return "Patrol";
    case NpcAgentState::Chase: return "Chase";
    case NpcAgentState::Strafe: return "Strafe";
    case NpcAgentState::CoverRetreat: return "CoverRetreat";
    }
    return "Unknown";
}

float NpcAgent::DistanceTo(Vec3 p) const
{
    const float dx = p.x - mPosition.x;
    const float dy = p.y - mPosition.y;
    const float dz = p.z - mPosition.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void NpcAgent::SetPosition(Vec3 position)
{
    if (!Finite(position))
        return;
    mPosition = position;
    mPath.clear();
    mNeedsPath = true;
}

void NpcAgent::SetTravelGoal(Vec3 goal)
{
    if (!Finite(goal))
        return;
    mConfig.patrolPoints.assign(1, goal);
    mPatrolIndex = 0;
    mGoal = goal;
    mPath.clear();
    mNeedsPath = true;
    mState = NpcAgentState::Patrol;
}

void NpcAgent::SetPatrolPoints(std::vector<Vec3> points)
{
    mConfig.patrolPoints = std::move(points);
    mPatrolIndex = 0;
    mPath.clear();
    mNeedsPath = true;
    mState = NpcAgentState::Patrol;
}

bool NpcAgent::Initialize(const NavMesh &navMesh, const NpcAgentConfig &config, std::string *error)
{
    mNav = nullptr;
    mConfig = config;
    mPath.clear();
    mPathIndex = 0;
    mRepathTimer = 0.0f;
    mStateTimer = 0.0f;
    mStrafeDelayTimer = 0.0f;
    mPauseTimer = 0.0f;
    mCurrentSpeed = 0.0f;
    mHeadingYaw = 0.0f;
    mHasHeading = false;
    mStrafeSign = 1.0f;
    mHealth = 1.0f;
    mNeedsPath = true;
    mHasLineOfSight = false;
    mSelfBody = BodyId{};

    if (!navMesh.IsBaked()) {
        if (error != nullptr)
            *error = "NpcAgent requires a baked navmesh";
        return false;
    }
    if (!(config.patrolSpeed > 0.0f) || !(config.chaseSpeed > 0.0f) || !(config.strafeSpeed > 0.0f) ||
        !(config.retreatSpeed > 0.0f) || !(config.visionRange > 0.0f) || !(config.loseTargetRange > 0.0f) ||
        !(config.waypointTolerance > 0.0f) || config.eyeHeight <= 0.0f) {
        if (error != nullptr)
            *error = "invalid NpcAgent configuration";
        return false;
    }
    mPosition = config.patrolPoints.empty() ? config.startPosition : config.patrolPoints[0];
    if (!navMesh.IsPointWalkable(mPosition, 0.5f)) {
        Vec3 snapped;
        if (!navMesh.FindNearestPoint(mPosition, snapped, 2.0f)) {
            if (error != nullptr)
                *error = "NpcAgent start position is not on the navmesh";
            return false;
        }
        mPosition = snapped;
    }
    mNav = &navMesh;
    mState = NpcAgentState::Patrol;
    mPatrolIndex = 0;
    if (!mConfig.patrolPoints.empty()) {
        mPatrolIndex = mConfig.patrolPoints.size() > 1 ? 1 : 0;
        mGoal = mConfig.patrolPoints[mPatrolIndex];
    } else {
        mGoal = mPosition;
    }
    RequestPath(mGoal);
    return true;
}

bool NpcAgent::ComputeLineOfSight(const PhysicsWorld &physics, Vec3 target) const
{
    const Vec3 from{mPosition.x, mPosition.y + mConfig.eyeHeight, mPosition.z};
    const Vec3 to{target.x, target.y + mConfig.targetHeight, target.z};
    const Vec3 delta{to.x - from.x, to.y - from.y, to.z - from.z};
    const float dist = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
    if (dist <= 1.0e-4f)
        return true;
    const RayHit hit = physics.CastRay(from, delta, mSelfBody);
    if (!hit.hit)
        return true;
    return hit.fraction >= 0.995f;
}

bool NpcAgent::RequestPath(Vec3 goal)
{
    mGoal = goal;
    mPath.clear();
    mPathIndex = 0;
    if (mNav == nullptr) {
        mNeedsPath = true;
        return false;
    }
    std::string error;
    if (mNav->FindPath(mPosition, goal, mPath, &error) && !mPath.empty()) {
        mPathIndex = 0;
        mNeedsPath = false;
        mRepathTimer = mConfig.repathInterval;
        return true;
    }
    mNeedsPath = true;
    return false;
}

bool NpcAgent::FollowPath(float dt, float speed)
{
    if (mPath.empty())
        return true;
    float remaining = std::max(0.0f, speed) * std::max(0.0f, dt);
    while (mPathIndex < mPath.size()) {
        const Vec3 wp = mPath[mPathIndex];
        const float dx = wp.x - mPosition.x;
        const float dy = wp.y - mPosition.y;
        const float dz = wp.z - mPosition.z;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist <= mConfig.waypointTolerance) {
            if (dist > 1.0e-5f && remaining >= dist) {
                remaining -= dist;
                mPosition = wp;
            } else if (dist > 1.0e-5f) {
                const float t = remaining / dist;
                mPosition.x += dx * t;
                mPosition.y += dy * t;
                mPosition.z += dz * t;
                return false;
            }
            ++mPathIndex;
            continue;
        }
        if (remaining >= dist) {
            mPosition = wp;
            remaining -= dist;
            ++mPathIndex;
            continue;
        }
        const float t = remaining / dist;
        mPosition.x += dx * t;
        mPosition.y += dy * t;
        mPosition.z += dz * t;
        return false;
    }
    return true;
}

void NpcAgent::EnterPatrol()
{
    mState = NpcAgentState::Patrol;
    mNeedsPath = true;
    if (!mConfig.patrolPoints.empty()) {
        mGoal = mConfig.patrolPoints[mPatrolIndex % mConfig.patrolPoints.size()];
        RequestPath(mGoal);
    } else {
        mGoal = mPosition;
        mPath.clear();
    }
}

void NpcAgent::EnterChase(Vec3 target)
{
    mState = NpcAgentState::Chase;
    mNeedsPath = true;
    mStrafeDelayTimer = mConfig.strafeDelay;
    mStrafeSign = 1.0f;
    RequestPath(target);
}

void NpcAgent::EnterStrafe(Vec3 target)
{
    mState = NpcAgentState::Strafe;
    mStateTimer = mConfig.strafeDuration;
    const Vec3 offset{mPosition.x - target.x, 0.0f, mPosition.z - target.z};
    if (offset.x * offset.x + offset.z * offset.z < 0.01f) {
        mGoal = mPosition;
        mPath.clear();
        return;
    }
    Vec3 goal = mPosition;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const float sign = attempt == 0 ? mStrafeSign : -mStrafeSign;
        const float angle = mConfig.strafeAngleRadians * sign;
        const float c = std::cos(angle), s = std::sin(angle);
        const Vec3 rotated{c * offset.x + s * offset.z, 0.0f, -s * offset.x + c * offset.z};
        Vec3 candidate{target.x + rotated.x, mPosition.y, target.z + rotated.z};
        Vec3 snapped;
        if (mNav->FindNearestPoint(candidate, snapped, 0.75f) && mNav->IsPointWalkable(snapped, 0.5f) &&
            std::fabs(snapped.y - mPosition.y) < 1.0f) {
            goal = snapped;
            break;
        }
    }
    mStrafeSign = -mStrafeSign;
    mNeedsPath = !RequestPath(goal);
}

Vec3 NpcAgent::ChooseCoverGoal(Vec3 target, PhysicsWorld &physics) const
{
    const Vec3 toTarget = HorizontalDir(mPosition, target);
    Vec3 best = mPosition;
    float bestScore = -1.0f;
    bool foundBlocked = false;
    constexpr int kSamples = 16;
    const float radii[] = {std::min(2.0f, mConfig.coverSearchRadius), std::min(3.5f, mConfig.coverSearchRadius),
                           mConfig.coverSearchRadius};
    for (float radius : radii) {
        if (!(radius > 0.1f))
            continue;
        for (int i = 0; i < kSamples; ++i) {
            const float angle = (2.0f * 3.14159265f * float(i)) / float(kSamples);
            const Vec3 candidate{mPosition.x + std::cos(angle) * radius, mPosition.y,
                                 mPosition.z + std::sin(angle) * radius};
            Vec3 snapped;
            if (!mNav->FindNearestPoint(candidate, snapped, 0.5f) || !mNav->IsPointWalkable(snapped, 0.5f) ||
                std::fabs(snapped.y - mPosition.y) > 1.0f)
                continue;
            // Avoid the direction straight through the target.
            const float toward = (snapped.x - mPosition.x) * toTarget.x + (snapped.z - mPosition.z) * toTarget.z;
            if (toward > 0.1f && !foundBlocked)
                continue;
            const Vec3 eye{snapped.x, snapped.y + mConfig.eyeHeight, snapped.z};
            const Vec3 tgt{target.x, target.y + mConfig.targetHeight, target.z};
            const Vec3 delta{tgt.x - eye.x, tgt.y - eye.y, tgt.z - eye.z};
            const RayHit hit = physics.CastRay(eye, delta, mSelfBody);
            const bool blocked = hit.hit && hit.fraction < 0.995f;
            const float distToTarget = std::sqrt((snapped.x - target.x) * (snapped.x - target.x) +
                                                 (snapped.z - target.z) * (snapped.z - target.z));
            // Prefer blocked-line-of-sight positions, then farther from target, then closer to agent.
            const float score = (blocked ? 1000.0f : 0.0f) + std::min(distToTarget, 20.0f) + radius * 0.01f;
            if (blocked)
                foundBlocked = true;
            if (score > bestScore) {
                bestScore = score;
                best = snapped;
            }
            if (blocked)
                return best;
        }
    }
    return best;
}

void NpcAgent::EnterCoverRetreat(Vec3 target, PhysicsWorld &physics)
{
    mState = NpcAgentState::CoverRetreat;
    mStateTimer = mConfig.coverRetreatDuration;
    mGoal = ChooseCoverGoal(target, physics);
    mNeedsPath = !RequestPath(mGoal);
}

void NpcAgent::Update(float deltaSeconds, Vec3 targetPosition, bool targetAlive, PhysicsWorld &physics,
                      BodyId ignoreBody)
{
    if (mNav == nullptr)
        return;
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
        deltaSeconds = 0.0f;
    mSelfBody = ignoreBody;
    mTargetAlive = targetAlive && Finite(targetPosition);
    const float distToTarget = mTargetAlive ? DistanceTo(targetPosition) : 1.0e9f;
    mHasLineOfSight = mTargetAlive && ComputeLineOfSight(physics, targetPosition);
    mRepathTimer -= deltaSeconds;
    mStateTimer -= deltaSeconds;
    mStrafeDelayTimer = std::max(0.0f, mStrafeDelayTimer - deltaSeconds);

    switch (mState) {
    case NpcAgentState::Patrol:
        if (mTargetAlive && distToTarget <= mConfig.visionRange && mHasLineOfSight) {
            EnterChase(targetPosition);
        }
        break;
    case NpcAgentState::Chase:
        if (!mTargetAlive || distToTarget > mConfig.loseTargetRange) {
            EnterPatrol();
        } else if (mHealth <= mConfig.coverRetreatHealth) {
            EnterCoverRetreat(targetPosition, physics);
        } else if (mHasLineOfSight && distToTarget <= mConfig.strafeRange && mStrafeDelayTimer <= 0.0f) {
            EnterStrafe(targetPosition);
        }
        break;
    case NpcAgentState::Strafe:
        if (!mTargetAlive || distToTarget > mConfig.loseTargetRange) {
            EnterPatrol();
        } else if (mHealth <= mConfig.coverRetreatHealth) {
            EnterCoverRetreat(targetPosition, physics);
        } else if (!mHasLineOfSight) {
            mState = NpcAgentState::Chase;
            mNeedsPath = true;
            mStrafeDelayTimer = mConfig.strafeDelay * 0.5f;
            RequestPath(targetPosition);
        } else if (mStateTimer <= 0.0f) {
            mState = NpcAgentState::Chase;
            mNeedsPath = true;
            mStrafeDelayTimer = mConfig.strafeDelay * 0.5f;
            RequestPath(targetPosition);
        }
        break;
    case NpcAgentState::CoverRetreat:
        if (!mTargetAlive || distToTarget > mConfig.loseTargetRange) {
            EnterPatrol();
        } else if (mHealth > mConfig.coverRetreatHealth && mStateTimer <= 0.0f) {
            mState = NpcAgentState::Chase;
            mNeedsPath = true;
            RequestPath(targetPosition);
        }
        break;
    }

    const Vec3 prevPos = mPosition;
    const float runScale = mForcedRun ? 1.35f : 1.0f;
    const bool smoothMotion = (mConfig.waypointPauseSeconds > 0.0f);
    auto stepSpeed = [&](float targetSpeed, float distToGoal) -> float {
        if (!smoothMotion)
            return targetSpeed;
        float desired = targetSpeed;
        if (distToGoal >= 0.0f && distToGoal < 1.0f)
            desired *= std::max(0.35f, distToGoal);
        const float accel = 4.0f;
        const float delta = accel * deltaSeconds;
        if (mCurrentSpeed < desired)
            mCurrentSpeed = std::min(desired, mCurrentSpeed + delta);
        else
            mCurrentSpeed = std::max(desired, mCurrentSpeed - delta);
        return mCurrentSpeed;
    };
    switch (mState) {
    case NpcAgentState::Patrol: {
        if (mPauseTimer > 0.0f) {
            mPauseTimer = std::max(0.0f, mPauseTimer - deltaSeconds);
            mCurrentSpeed = 0.0f;
            if (mPauseTimer <= 0.0f && mConfig.patrolPoints.size() > 1) {
                mPatrolIndex = (mPatrolIndex + 1) % mConfig.patrolPoints.size();
                mGoal = mConfig.patrolPoints[mPatrolIndex];
                RequestPath(mGoal);
            }
            break;
        }
        if (mPath.empty() || mNeedsPath) {
            if (!mConfig.patrolPoints.empty())
                mGoal = mConfig.patrolPoints[mPatrolIndex % mConfig.patrolPoints.size()];
            RequestPath(mGoal);
        }
        const float distToGoal = mConfig.patrolPoints.size() > 1 ? DistanceTo(mGoal) : -1.0f;
        const bool arrived = FollowPath(deltaSeconds, stepSpeed(mConfig.patrolSpeed * runScale, distToGoal));
        if (arrived && mConfig.patrolPoints.size() > 1) {
            if (mConfig.waypointPauseSeconds > 0.0f) {
                mPauseTimer = mConfig.waypointPauseSeconds;
                mCurrentSpeed = 0.0f;
                mPath.clear();
                mNeedsPath = false;
            } else {
                mPatrolIndex = (mPatrolIndex + 1) % mConfig.patrolPoints.size();
                mGoal = mConfig.patrolPoints[mPatrolIndex];
                RequestPath(mGoal);
            }
        } else if (arrived) {
            mPath.clear();
            mNeedsPath = false;
            mGoal = mPosition;
            mCurrentSpeed = 0.0f;
        }
        break;
    }
    case NpcAgentState::Chase: {
        mPauseTimer = 0.0f;
        if (!mTargetAlive)
            break;
        const float goalDrift = std::sqrt((mGoal.x - targetPosition.x) * (mGoal.x - targetPosition.x) +
                                          (mGoal.z - targetPosition.z) * (mGoal.z - targetPosition.z));
        if (mPath.empty() || mNeedsPath || mRepathTimer <= 0.0f || goalDrift > mConfig.targetMoveThreshold)
            RequestPath(targetPosition);
        FollowPath(deltaSeconds, stepSpeed(mConfig.chaseSpeed * runScale, -1.0f));
        break;
    }
    case NpcAgentState::Strafe: {
        mPauseTimer = 0.0f;
        if (mPath.empty() || mNeedsPath)
            RequestPath(mGoal);
        FollowPath(deltaSeconds, stepSpeed(mConfig.strafeSpeed * runScale, -1.0f));
        break;
    }
    case NpcAgentState::CoverRetreat: {
        mPauseTimer = 0.0f;
        if (mPath.empty() || mNeedsPath)
            RequestPath(mGoal);
        FollowPath(deltaSeconds, stepSpeed(mConfig.retreatSpeed * runScale, -1.0f));
        break;
    }
    }
    const float moveDx = mPosition.x - prevPos.x;
    const float moveDz = mPosition.z - prevPos.z;
    if (moveDx * moveDx + moveDz * moveDz > 1.0e-6f) {
        const float desiredYaw = std::atan2(moveDx, moveDz);
        if (!mHasHeading || mConfig.turnRateRadians <= 0.0f) {
            mHeadingYaw = desiredYaw;
            mHasHeading = true;
        } else {
            constexpr float kPi = 3.14159265358979323846f;
            float diff = desiredYaw - mHeadingYaw;
            while (diff > kPi) diff -= 2.0f * kPi;
            while (diff < -kPi) diff += 2.0f * kPi;
            const float maxStep = mConfig.turnRateRadians * deltaSeconds;
            mHeadingYaw += std::clamp(diff, -maxStep, maxStep);
        }
    }
}

} // namespace openck
