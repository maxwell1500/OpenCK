// OpenCK v3.0: zero-Qt clean-room animation state machine with cross-fade blending.
#pragma once

#include "anim/Skeleton.hpp"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {
namespace anim {

struct AnimParameters {
    float speed = 0.0f;       // m/s: Idle when <= threshold, Walk when above; blend-space X
    float strafe = 0.0f;      // lateral m/s for 2D locomotion blend spaces (Y axis)
    bool isAttacking = false; // Idle/Walk -> Attack; Attack returns to locomotion once finished and cleared
    bool isDead = false;      // any state -> Dead (terminal)
};

struct AnimEvent {
    float time = 0.0f;
    std::string name;
};

// Behavior-graph transition: optional event trigger plus the blend duration. An empty eventName
// installs a blend-duration override for the matching params-driven (from, to) transition.
struct AnimTransition {
    std::string fromState;
    std::string toState;
    std::string eventName;
    float blendDuration = 0.2f;
    bool allowSelfTransition = false;
};

// Independent twist bone driven by a driver bone's local rotation delta (swing-twist share).
struct AnimTwistBone {
    int32_t boneIndex = -1;
    int32_t driverIndex = -1;
    float share = 0.5f;
    Vec3 localAxis{0.0f, 1.0f, 0.0f};
};

// Data-driven locomotion blend spaces (1D speed axis, 2D speed/strafe grid).
class AnimBlendSpace1D {
public:
    void AddSample(float x, const AnimationClip &clip);
    bool Empty() const { return mSamples.empty(); }
    bool Sample(const Skeleton &skeleton, float x, float time, std::vector<Transform> &localOut) const;

private:
    struct Entry {
        float x = 0.0f;
        AnimationClip clip;
    };
    std::vector<Entry> mSamples;
};

class AnimBlendSpace2D {
public:
    void AddSample(float x, float y, const AnimationClip &clip);
    bool Empty() const { return mSamples.empty(); }
    bool Sample(const Skeleton &skeleton, float x, float y, float time, std::vector<Transform> &localOut) const;

private:
    struct Entry {
        float x = 0.0f;
        float y = 0.0f;
        AnimationClip clip;
    };
    std::vector<Entry> mSamples;
};

class AnimStateMachine {
public:
    using EventCallback = std::function<void(const std::string &stateName, const std::string &eventName)>;

    static constexpr const char *Idle = "Idle";
    static constexpr const char *Walk = "Walk";
    static constexpr const char *Attack = "Attack";
    static constexpr const char *Dead = "Dead";

    AnimStateMachine(const Skeleton &skeleton, float defaultCrossFade = 0.2f);

    void SetClip(const std::string &stateName, const AnimationClip &clip);
    bool HasClip(const std::string &stateName) const;
    // Custom blend-space states: evaluated from params.speed / params.strafe each Update().
    void SetBlendSpace1D(const std::string &stateName, const AnimBlendSpace1D &space);
    void SetBlendSpace2D(const std::string &stateName, const AnimBlendSpace2D &space);
    // Root motion consumption (opt-in; clip rootMotionDelta is integrated over the clip duration).
    void SetConsumeRootMotion(bool enabled) { mConsumeRootMotion = enabled; }
    bool ConsumeRootMotion() const { return mConsumeRootMotion; }
    Vec3 TakeRootMotionDelta(float deltaSeconds) const;
    void SetWalkSpeedThreshold(float threshold) { mWalkSpeedThreshold = threshold; }
    void SetDefaultCrossFade(float seconds) { mDefaultCrossFade = seconds; }
    float DefaultCrossFade() const { return mDefaultCrossFade; }

    // Upper-body / masked layer blending (applied on bones where mask[i] != 0).
    void SetUpperBodyClip(const AnimationClip &clip, float weight = 1.0f);
    void SetUpperBodyMask(const std::vector<uint8_t> &mask);
    void SetUpperBodyWeight(float weight);
    void ClearUpperBodyClip();

    // Additive delta layer (translation/rotation/scale deltas relative to bind pose).
    void SetAdditiveClip(const AnimationClip &clip, float weight = 1.0f);
    void SetAdditiveWeight(float weight);
    void ClearAdditiveClip();

    // Timeline animation events fired once per threshold crossing in Update().
    void AddEvent(const std::string &stateName, float time, const std::string &eventName);
    void SetEventCallback(EventCallback callback) { mEventCallback = std::move(callback); }

    // Behavior-graph transitions parsed from .agx/.hkx: TriggerEvent() starts the matching
    // transition using its authored blend duration; non-event entries override hardcoded blends.
    void AddTransition(const AnimTransition &transition);
    void ClearTransitions();
    size_t TransitionCount() const { return mTransitions.size(); }
    bool TriggerEvent(const std::string &eventName);
    const std::vector<AnimTransition> &Transitions() const { return mTransitions; }

    // Twist/helper bones that follow a driver bone's local rotation delta by a fractional share.
    void SetTwistBone(int32_t boneIndex, int32_t driverIndex, float share,
                      Vec3 localAxis = {0.0f, 1.0f, 0.0f});
    void ClearTwistBones() { mTwistBones.clear(); }
    const std::vector<AnimTwistBone> &TwistBones() const { return mTwistBones; }

    // Explicit state entry, used for custom states (crossFade < 0 picks the default).
    bool Start(const std::string &stateName, float crossFade = -1.0f);

    // Advances clips/cross-fade and applies parameter-driven transitions.
    void Update(float deltaSeconds, const AnimParameters &params);

    const std::string &CurrentState() const { return mCurrentState; }
    float StateTime() const { return mStateTime; }
    bool IsCrossFading() const { return mCrossFading; }
    float CrossFadeAlpha() const;

    bool SamplePose(std::vector<Transform> &localOut) const;
    bool EvaluatePalette(std::vector<Mat4> &worldOut, std::vector<Mat4> &skinningOut) const;

    const Skeleton &GetSkeleton() const { return mSkeleton; }

private:
    bool TransitionTo(const std::string &stateName, float crossFade);
    void EvaluateStateLocal(const std::string &stateName, float time, std::vector<Transform> &localOut) const;
    float TransitionBlend(const std::string &fromState, const std::string &toState, float fallback) const;

    const Skeleton &mSkeleton;
    std::unordered_map<std::string, AnimationClip> mClips;
    std::unordered_map<std::string, AnimBlendSpace1D> mBlend1D;
    std::unordered_map<std::string, AnimBlendSpace2D> mBlend2D;
    float mBlendX = 0.0f;
    float mBlendY = 0.0f;
    bool mConsumeRootMotion = false;
    std::string mCurrentState;
    float mStateTime = 0.0f;
    float mDefaultCrossFade = 0.2f;
    float mWalkSpeedThreshold = 0.1f;

    bool mCrossFading = false;
    float mFadeElapsed = 0.0f;
    float mFadeDuration = 0.0f;
    std::vector<Transform> mFromPose;

    bool mHasUpperLayer = false;
    AnimationClip mUpperClip;
    float mUpperTime = 0.0f;
    float mUpperWeight = 0.0f;
    std::vector<uint8_t> mUpperMask;

    bool mHasAdditiveLayer = false;
    AnimationClip mAdditiveClip;
    float mAdditiveTime = 0.0f;
    float mAdditiveWeight = 0.0f;

    std::unordered_map<std::string, std::vector<AnimEvent>> mEvents;
    EventCallback mEventCallback;
    std::vector<AnimTransition> mTransitions;
    std::vector<AnimTwistBone> mTwistBones;
};

} // namespace anim
} // namespace openck
