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
    float speed = 0.0f;       // m/s: Idle when <= threshold, Walk when above
    bool isAttacking = false; // Idle/Walk -> Attack; Attack returns to locomotion once finished and cleared
    bool isDead = false;      // any state -> Dead (terminal)
};

struct AnimEvent {
    float time = 0.0f;
    std::string name;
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

    const Skeleton &mSkeleton;
    std::unordered_map<std::string, AnimationClip> mClips;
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
};

} // namespace anim
} // namespace openck
