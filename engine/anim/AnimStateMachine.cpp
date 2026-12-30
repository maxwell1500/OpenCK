#include "anim/AnimStateMachine.hpp"

#include <algorithm>
#include <cmath>

namespace openck {
namespace anim {

AnimStateMachine::AnimStateMachine(const Skeleton &skeleton, float defaultCrossFade)
    : mSkeleton(skeleton), mDefaultCrossFade(std::max(0.0f, defaultCrossFade))
{
}

void AnimStateMachine::SetClip(const std::string &stateName, const AnimationClip &clip)
{
    if (stateName.empty())
        return;
    mClips[stateName] = clip;
}

bool AnimStateMachine::HasClip(const std::string &stateName) const
{
    return mClips.find(stateName) != mClips.end();
}

float AnimStateMachine::CrossFadeAlpha() const
{
    if (!mCrossFading)
        return 1.0f;
    if (mFadeDuration <= 1.0e-6f)
        return 1.0f;
    return std::max(0.0f, std::min(1.0f, mFadeElapsed / mFadeDuration));
}

void AnimStateMachine::EvaluateStateLocal(const std::string &stateName, float time,
                                          std::vector<Transform> &localOut) const
{
    localOut.resize(mSkeleton.bones.size());
    for (size_t i = 0; i < mSkeleton.bones.size(); ++i)
        localOut[i] = mSkeleton.bones[i].localBindPose;
    auto it = mClips.find(stateName);
    if (it == mClips.end())
        return;
    std::vector<Transform> sampled;
    if (it->second.Sample(mSkeleton, time, sampled, nullptr))
        localOut = std::move(sampled);
}

bool AnimStateMachine::TransitionTo(const std::string &stateName, float crossFade)
{
    if (mClips.find(stateName) == mClips.end())
        return false;
    std::vector<Transform> from;
    if (SamplePose(from))
        mFromPose = std::move(from);
    else
        mFromPose.clear();

    mCurrentState = stateName;
    mStateTime = 0.0f;
    const float duration = crossFade >= 0.0f ? crossFade : mDefaultCrossFade;
    if (duration > 1.0e-6f && !mFromPose.empty() && mFromPose.size() == mSkeleton.bones.size()) {
        mCrossFading = true;
        mFadeElapsed = 0.0f;
        mFadeDuration = duration;
    } else {
        mCrossFading = false;
        mFadeElapsed = 0.0f;
        mFadeDuration = 0.0f;
    }
    return true;
}

bool AnimStateMachine::Start(const std::string &stateName, float crossFade)
{
    if (mClips.find(stateName) == mClips.end())
        return false;
    if (mCurrentState.empty()) {
        mCurrentState = stateName;
        mStateTime = 0.0f;
        mCrossFading = false;
        mFromPose.clear();
        return true;
    }
    return TransitionTo(stateName, crossFade);
}

void AnimStateMachine::SetUpperBodyClip(const AnimationClip &clip, float weight)
{
    mUpperClip = clip;
    mUpperTime = 0.0f;
    mUpperWeight = std::clamp(weight, 0.0f, 1.0f);
    mHasUpperLayer = true;
}

void AnimStateMachine::SetUpperBodyMask(const std::vector<uint8_t> &mask)
{
    mUpperMask = mask;
}

void AnimStateMachine::SetUpperBodyWeight(float weight)
{
    mUpperWeight = std::clamp(weight, 0.0f, 1.0f);
}

void AnimStateMachine::ClearUpperBodyClip()
{
    mHasUpperLayer = false;
    mUpperWeight = 0.0f;
    mUpperTime = 0.0f;
}

void AnimStateMachine::SetAdditiveClip(const AnimationClip &clip, float weight)
{
    mAdditiveClip = clip;
    mAdditiveTime = 0.0f;
    mAdditiveWeight = std::clamp(weight, 0.0f, 1.0f);
    mHasAdditiveLayer = true;
}

void AnimStateMachine::SetAdditiveWeight(float weight)
{
    mAdditiveWeight = std::clamp(weight, 0.0f, 1.0f);
}

void AnimStateMachine::ClearAdditiveClip()
{
    mHasAdditiveLayer = false;
    mAdditiveWeight = 0.0f;
    mAdditiveTime = 0.0f;
}

void AnimStateMachine::AddEvent(const std::string &stateName, float time, const std::string &eventName)
{
    if (stateName.empty() || eventName.empty() || !std::isfinite(time))
        return;
    mEvents[stateName].push_back({std::max(0.0f, time), eventName});
}

void AnimStateMachine::Update(float deltaSeconds, const AnimParameters &params)
{
    if (mCurrentState.empty()) {
        if (!mClips.empty() && !Start(Idle, 0.0f)) {
            const std::string first = mClips.begin()->first;
            Start(first, 0.0f);
        }
        if (mCurrentState.empty())
            return;
    }
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
        deltaSeconds = 0.0f;

    const float prevStateTime = mStateTime;
    mStateTime += deltaSeconds;
    if (mHasUpperLayer)
        mUpperTime += deltaSeconds;
    if (mHasAdditiveLayer)
        mAdditiveTime += deltaSeconds;
    if (mEventCallback) {
        const auto eit = mEvents.find(mCurrentState);
        if (eit != mEvents.end()) {
            for (const AnimEvent &ev : eit->second) {
                if (ev.time > prevStateTime && ev.time <= mStateTime)
                    mEventCallback(mCurrentState, ev.name);
            }
        }
    }
    if (mCrossFading) {
        mFadeElapsed += deltaSeconds;
        if (mFadeElapsed >= mFadeDuration) {
            mFadeElapsed = mFadeDuration;
            mCrossFading = false;
        }
    }

    if (mCurrentState == Dead)
        return; // terminal until an explicit Start()

    if (params.isDead) {
        if (HasClip(Dead))
            TransitionTo(Dead, mDefaultCrossFade);
        return;
    }

    if (mCurrentState == Idle || mCurrentState == Walk) {
        if (params.isAttacking && HasClip(Attack)) {
            TransitionTo(Attack, mDefaultCrossFade);
            return;
        }
        const char *target = params.speed > mWalkSpeedThreshold ? Walk : Idle;
        if (mCurrentState != target && HasClip(target)) {
            TransitionTo(target, mDefaultCrossFade);
            return;
        }
        return;
    }

    if (mCurrentState == Attack) {
        auto it = mClips.find(Attack);
        const float duration = it != mClips.end() ? it->second.duration : 0.0f;
        if (mStateTime >= duration && !params.isAttacking) {
            const char *target = params.speed > mWalkSpeedThreshold ? Walk : Idle;
            if (HasClip(target))
                TransitionTo(target, mDefaultCrossFade);
        }
        return;
    }

    // Custom states stay active until Start(name) or isDead (handled above).
}

bool AnimStateMachine::SamplePose(std::vector<Transform> &localOut) const
{
    if (mSkeleton.bones.empty())
        return false;
    std::vector<Transform> target;
    if (mCurrentState.empty()) {
        target.resize(mSkeleton.bones.size());
        for (size_t i = 0; i < mSkeleton.bones.size(); ++i)
            target[i] = mSkeleton.bones[i].localBindPose;
    } else {
        EvaluateStateLocal(mCurrentState, mStateTime, target);
    }
    if (mCrossFading && mFromPose.size() == target.size()) {
        const float alpha = CrossFadeAlpha();
        localOut.resize(target.size());
        for (size_t i = 0; i < target.size(); ++i)
            localOut[i] = BlendTransform(mFromPose[i], target[i], alpha);
    } else {
        localOut = std::move(target);
    }
    if (mHasUpperLayer && mUpperWeight > 1.0e-5f) {
        std::vector<Transform> upperPose;
        if (mUpperClip.Sample(mSkeleton, mUpperTime, upperPose, nullptr) && upperPose.size() == localOut.size()) {
            for (size_t i = 0; i < localOut.size(); ++i) {
                const bool masked = mUpperMask.empty() || (i < mUpperMask.size() && mUpperMask[i] != 0u);
                if (masked)
                    localOut[i] = BlendTransform(localOut[i], upperPose[i], mUpperWeight);
            }
        }
    }
    if (mHasAdditiveLayer && mAdditiveWeight > 1.0e-5f) {
        std::vector<Transform> addPose;
        if (mAdditiveClip.Sample(mSkeleton, mAdditiveTime, addPose, nullptr) && addPose.size() == localOut.size()) {
            for (size_t i = 0; i < localOut.size(); ++i) {
                const Transform &bind = mSkeleton.bones[i].localBindPose;
                const Transform &a = addPose[i];
                const Vec3 dT{a.translation.x - bind.translation.x,
                              a.translation.y - bind.translation.y,
                              a.translation.z - bind.translation.z};
                localOut[i].translation.x += dT.x * mAdditiveWeight;
                localOut[i].translation.y += dT.y * mAdditiveWeight;
                localOut[i].translation.z += dT.z * mAdditiveWeight;
                auto qMul = [](const Quat &lhs, const Quat &rhs) -> Quat {
                    return {lhs.w * rhs.x + lhs.x * rhs.w + lhs.y * rhs.z - lhs.z * rhs.y,
                            lhs.w * rhs.y - lhs.x * rhs.z + lhs.y * rhs.w + lhs.z * rhs.x,
                            lhs.w * rhs.z + lhs.x * rhs.y - lhs.y * rhs.x + lhs.z * rhs.w,
                            lhs.w * rhs.w - lhs.x * rhs.x - lhs.y * rhs.y - lhs.z * rhs.z};
                };
                auto qNorm = [](const Quat &q) -> Quat {
                    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
                    if (len <= 1.0e-8f)
                        return {0.0f, 0.0f, 0.0f, 1.0f};
                    const float inv = 1.0f / len;
                    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
                };
                const Quat invBind{-bind.rotation.x, -bind.rotation.y, -bind.rotation.z, bind.rotation.w};
                const Quat dR = qNorm(qMul(invBind, a.rotation));
                const Quat id{0.0f, 0.0f, 0.0f, 1.0f};
                const Quat blendedDR = Slerp(id, dR, mAdditiveWeight);
                localOut[i].rotation = qNorm(qMul(localOut[i].rotation, blendedDR));
                const Vec3 dS{a.scale.x - bind.scale.x, a.scale.y - bind.scale.y, a.scale.z - bind.scale.z};
                localOut[i].scale.x += dS.x * mAdditiveWeight;
                localOut[i].scale.y += dS.y * mAdditiveWeight;
                localOut[i].scale.z += dS.z * mAdditiveWeight;
            }
        }
    }
    return !localOut.empty();
}

bool AnimStateMachine::EvaluatePalette(std::vector<Mat4> &worldOut, std::vector<Mat4> &skinningOut) const
{
    std::vector<Transform> local;
    if (!SamplePose(local))
        return false;
    return mSkeleton.EvaluatePalette(local, worldOut, skinningOut, nullptr);
}

} // namespace anim
} // namespace openck
