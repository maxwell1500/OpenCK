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

    mStateTime += deltaSeconds;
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
