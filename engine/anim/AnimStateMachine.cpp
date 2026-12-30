#include "anim/AnimStateMachine.hpp"

#include <algorithm>
#include <cmath>

namespace openck {
namespace anim {

namespace {

void BlendPosesWeighted(std::vector<Transform> &accPose, float &accWeight, const std::vector<Transform> &pose,
                        float weight)
{
    if (weight <= 0.0f || pose.empty())
        return;
    if (accPose.empty()) {
        accPose = pose;
        accWeight = weight;
        return;
    }
    if (accPose.size() != pose.size())
        return;
    const float alpha = weight / (accWeight + weight);
    for (size_t i = 0; i < accPose.size(); ++i)
        accPose[i] = BlendTransform(accPose[i], pose[i], alpha);
    accWeight += weight;
}

Quat MulQuat(const Quat &a, const Quat &b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat NormalizeOrIdentity(Quat q)
{
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f || !std::isfinite(len))
        return {0.0f, 0.0f, 0.0f, 1.0f};
    const float inv = 1.0f / len;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

} // namespace

void AnimBlendSpace1D::AddSample(float x, const AnimationClip &clip)
{
    if (!std::isfinite(x))
        return;
    mSamples.push_back({x, clip});
    std::sort(mSamples.begin(), mSamples.end(), [](const Entry &a, const Entry &b) { return a.x < b.x; });
}

bool AnimBlendSpace1D::Sample(const Skeleton &skeleton, float x, float time, std::vector<Transform> &localOut) const
{
    if (mSamples.empty() || !std::isfinite(x))
        return false;
    if (mSamples.size() == 1u)
        return mSamples[0].clip.Sample(skeleton, time, localOut, nullptr);
    // Piecewise-linear bracket between neighbouring speed samples; clamp outside the range.
    if (x <= mSamples.front().x)
        return mSamples.front().clip.Sample(skeleton, time, localOut, nullptr);
    if (x >= mSamples.back().x)
        return mSamples.back().clip.Sample(skeleton, time, localOut, nullptr);
    for (size_t i = 0; i + 1 < mSamples.size(); ++i) {
        if (x > mSamples[i + 1].x)
            continue;
        const float span = mSamples[i + 1].x - mSamples[i].x;
        const float a = span > 1.0e-6f ? (x - mSamples[i].x) / span : 0.0f;
        std::vector<Transform> pa, pb;
        if (!mSamples[i].clip.Sample(skeleton, time, pa, nullptr) ||
            !mSamples[i + 1].clip.Sample(skeleton, time, pb, nullptr) || pa.size() != pb.size())
            return false;
        localOut.resize(pa.size());
        for (size_t b = 0; b < pa.size(); ++b)
            localOut[b] = BlendTransform(pa[b], pb[b], a);
        return true;
    }
    return false;
}

void AnimBlendSpace2D::AddSample(float x, float y, const AnimationClip &clip)
{
    if (!std::isfinite(x) || !std::isfinite(y))
        return;
    mSamples.push_back({x, y, clip});
}

bool AnimBlendSpace2D::Sample(const Skeleton &skeleton, float x, float y, float time,
                              std::vector<Transform> &localOut) const
{
    if (mSamples.empty() || !std::isfinite(x) || !std::isfinite(y))
        return false;
    // Inverse-distance-squared kernel weights (exact hit at distance 0, bounded else).
    std::vector<Transform> acc;
    float accWeight = 0.0f;
    bool any = false;
    for (const Entry &s : mSamples) {
        const float dx = x - s.x;
        const float dy = y - s.y;
        const float d2 = dx * dx + dy * dy;
        const float w = (d2 <= 1.0e-8f) ? 1.0e6f : 1.0f / (d2 * d2);
        std::vector<Transform> pose;
        if (!s.clip.Sample(skeleton, time, pose, nullptr))
            continue;
        BlendPosesWeighted(acc, accWeight, pose, w);
        any = true;
    }
    if (!any || acc.empty())
        return false;
    localOut = std::move(acc);
    return true;
}

AnimStateMachine::AnimStateMachine(const Skeleton &skeleton, float defaultCrossFade)
    : mSkeleton(skeleton), mDefaultCrossFade(std::max(0.0f, defaultCrossFade))
{
}

void AnimStateMachine::SetBlendSpace1D(const std::string &stateName, const AnimBlendSpace1D &space)
{
    if (stateName.empty() || space.Empty())
        return;
    mBlend1D[stateName] = space;
    mBlend2D.erase(stateName);
    mClips.erase(stateName);
}

void AnimStateMachine::SetBlendSpace2D(const std::string &stateName, const AnimBlendSpace2D &space)
{
    if (stateName.empty() || space.Empty())
        return;
    mBlend2D[stateName] = space;
    mBlend1D.erase(stateName);
    mClips.erase(stateName);
}

Vec3 AnimStateMachine::TakeRootMotionDelta(float deltaSeconds) const
{
    if (!mConsumeRootMotion || !std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
        return {};
    if (mCurrentState != Idle && mCurrentState != Walk)
        return {};
    const auto it = mClips.find(mCurrentState);
    if (it == mClips.end() || !it->second.hasRootMotion || it->second.duration <= 1.0e-4f)
        return {};
    const float scale = std::min(deltaSeconds, it->second.duration) / it->second.duration;
    const Vec3 d = it->second.rootMotionDelta;
    if (!std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(d.z))
        return {};
    return {d.x * scale, d.y * scale, d.z * scale};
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
    if (const auto b2 = mBlend2D.find(stateName); b2 != mBlend2D.end()) {
        std::vector<Transform> blended;
        if (b2->second.Sample(mSkeleton, mBlendX, mBlendY, time, blended) &&
            blended.size() == mSkeleton.bones.size())
            localOut = std::move(blended);
        return;
    }
    if (const auto b1 = mBlend1D.find(stateName); b1 != mBlend1D.end()) {
        std::vector<Transform> blended;
        if (b1->second.Sample(mSkeleton, mBlendX, time, blended) && blended.size() == mSkeleton.bones.size())
            localOut = std::move(blended);
        return;
    }
    auto it = mClips.find(stateName);
    if (it == mClips.end())
        return;
    std::vector<Transform> sampled;
    if (it->second.Sample(mSkeleton, time, sampled, nullptr))
        localOut = std::move(sampled);
}

bool AnimStateMachine::TransitionTo(const std::string &stateName, float crossFade)
{
    if (mClips.find(stateName) == mClips.end() && mBlend1D.find(stateName) == mBlend1D.end() &&
        mBlend2D.find(stateName) == mBlend2D.end())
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
    if (mClips.find(stateName) == mClips.end() && mBlend1D.find(stateName) == mBlend1D.end() &&
        mBlend2D.find(stateName) == mBlend2D.end())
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

void AnimStateMachine::AddTransition(const AnimTransition &transition)
{
    if (transition.toState.empty())
        return;
    AnimTransition stored = transition;
    if (!std::isfinite(stored.blendDuration) || stored.blendDuration < 0.0f)
        stored.blendDuration = 0.0f;
    // Keep the latest authored entry for the same key.
    for (AnimTransition &existing : mTransitions) {
        if (existing.fromState == stored.fromState && existing.toState == stored.toState &&
            existing.eventName == stored.eventName) {
            existing = stored;
            return;
        }
    }
    mTransitions.push_back(std::move(stored));
}

void AnimStateMachine::ClearTransitions()
{
    mTransitions.clear();
}

void AnimStateMachine::SetTwistBone(int32_t boneIndex, int32_t driverIndex, float share, Vec3 localAxis)
{
    if (boneIndex < 0 || driverIndex < 0 || boneIndex == driverIndex ||
        static_cast<size_t>(boneIndex) >= mSkeleton.bones.size() ||
        static_cast<size_t>(driverIndex) >= mSkeleton.bones.size())
        return;
    if (!std::isfinite(share))
        share = 0.5f;
    if (!(localAxis.x * localAxis.x + localAxis.y * localAxis.y + localAxis.z * localAxis.z > 1.0e-8f))
        localAxis = {0.0f, 1.0f, 0.0f};
    for (AnimTwistBone &existing : mTwistBones) {
        if (existing.boneIndex == boneIndex) {
            existing = {boneIndex, driverIndex, share, localAxis};
            return;
        }
    }
    mTwistBones.push_back({boneIndex, driverIndex, share, localAxis});
}

float AnimStateMachine::TransitionBlend(const std::string &fromState, const std::string &toState,
                                        float fallback) const
{
    for (const AnimTransition &tr : mTransitions) {
        if (!tr.eventName.empty())
            continue;
        const bool fromMatch = tr.fromState.empty() || tr.fromState == "*" || tr.fromState == fromState;
        if (fromMatch && tr.toState == toState)
            return tr.blendDuration;
    }
    return fallback;
}

bool AnimStateMachine::TriggerEvent(const std::string &eventName)
{
    if (eventName.empty())
        return false;
    for (const AnimTransition &tr : mTransitions) {
        if (tr.eventName != eventName || tr.toState.empty())
            continue;
        const bool fromMatch = tr.fromState.empty() || tr.fromState == "*" || tr.fromState == mCurrentState;
        if (!fromMatch)
            continue;
        if (tr.toState == mCurrentState && !tr.allowSelfTransition)
            continue;
        if (!TransitionTo(tr.toState, tr.blendDuration))
            continue;
        if (mEventCallback)
            mEventCallback(tr.toState, eventName);
        return true;
    }
    return false;
}

void AnimStateMachine::Update(float deltaSeconds, const AnimParameters &params)
{
    if (mCurrentState.empty()) {
        if (!mClips.empty() && !Start(Idle, 0.0f)) {
            const std::string first = mClips.begin()->first;
            Start(first, 0.0f);
        }
        if (mCurrentState.empty() && !mBlend1D.empty())
            Start(mBlend1D.begin()->first, 0.0f);
        if (mCurrentState.empty() && !mBlend2D.empty())
            Start(mBlend2D.begin()->first, 0.0f);
        if (mCurrentState.empty())
            return;
    }
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
        deltaSeconds = 0.0f;
    mBlendX = std::isfinite(params.speed) ? params.speed : 0.0f;
    mBlendY = std::isfinite(params.strafe) ? params.strafe : 0.0f;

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
            TransitionTo(Dead, TransitionBlend(mCurrentState, Dead, mDefaultCrossFade));
        return;
    }

    if (mCurrentState == Idle || mCurrentState == Walk) {
        if (params.isAttacking && HasClip(Attack)) {
            TransitionTo(Attack, TransitionBlend(mCurrentState, Attack, mDefaultCrossFade));
            return;
        }
        const char *target = params.speed > mWalkSpeedThreshold ? Walk : Idle;
        if (mCurrentState != target && HasClip(target)) {
            TransitionTo(target, TransitionBlend(mCurrentState, target, mDefaultCrossFade));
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
                TransitionTo(target, TransitionBlend(mCurrentState, target, mDefaultCrossFade));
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
    // Independent twist bones: extract the driver's swing-twist twist component around the
    // bone's local roll axis and apply its fractional share to the bind pose.
    for (const AnimTwistBone &tb : mTwistBones) {
        if (tb.boneIndex < 0 || tb.driverIndex < 0 ||
            static_cast<size_t>(tb.boneIndex) >= localOut.size() ||
            static_cast<size_t>(tb.driverIndex) >= localOut.size())
            continue;
        const Transform &driverBind = mSkeleton.bones[static_cast<size_t>(tb.driverIndex)].localBindPose;
        const Quat invBind{-driverBind.rotation.x, -driverBind.rotation.y, -driverBind.rotation.z,
                           driverBind.rotation.w};
        Quat delta = NormalizeOrIdentity(MulQuat(invBind, localOut[static_cast<size_t>(tb.driverIndex)].rotation));
        if (delta.w < 0.0f)
            delta = {-delta.x, -delta.y, -delta.z, -delta.w};
        const Vec3 axis = tb.localAxis;
        const float proj = delta.x * axis.x + delta.y * axis.y + delta.z * axis.z;
        const float twistAngle = 2.0f * std::atan2(proj, delta.w);
        const float share = std::clamp(tb.share, 0.0f, 1.0f);
        const Quat twist = Quat::FromAxisAngle(axis, twistAngle * share);
        const Transform &boneBind = mSkeleton.bones[static_cast<size_t>(tb.boneIndex)].localBindPose;
        localOut[static_cast<size_t>(tb.boneIndex)].rotation = NormalizeOrIdentity(MulQuat(boneBind.rotation, twist));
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
