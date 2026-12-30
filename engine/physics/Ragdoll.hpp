// OpenCK v3.0: articulated Jolt ragdoll (capsules/box + SwingTwistConstraint joints) via PhysicsWorld.
#pragma once

#include "anim/Skeleton.hpp"
#include "PhysicsWorld.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct RagdollPart {
    std::string name;
    int32_t boneIndex = -1;
    int32_t parentPart = -1;
    bool box = false;
    BodyId body;
};

class Ragdoll {
public:
    static constexpr size_t kPartCount = 11;

    Ragdoll() = default;
    ~Ragdoll();
    Ragdoll(const Ragdoll &) = delete;
    Ragdoll &operator=(const Ragdoll &) = delete;

    // Builds dynamic bodies for pelvis, spine, head, upper/lower arms and legs from the
    // skeleton's current world bone matrices, then links every child to its parent with
    // Jolt SwingTwistConstraints (cone + twist limits).
    bool Create(PhysicsWorld &world, const anim::Skeleton &skeleton,
                const std::vector<anim::Mat4> &boneWorldMatrices, std::string &error);
    // Removes every Jolt body/constraint and returns the isolating layer to the pool.
    // Called from ~Ragdoll() and at the top of Create() so re-Create never leaks.
    void Destroy();

    // Applies a world-space impulse at the torso (spine) center of mass.
    bool ApplyImpulse(Vec3 impulse);

    // Current physics-driven bone world matrices (unmapped skeleton bones keep initial matrices).
    void GetBoneWorldMatrices(std::vector<anim::Mat4> &out) const;
    // world[i] * inverseBindPose[i]
    void GetSkinningMatrices(std::vector<anim::Mat4> &out) const;

    const std::vector<RagdollPart> &Parts() const { return mParts; }
    const RagdollPart *FindPart(const std::string &name) const;
    BodyId BodyForBone(const std::string &name) const;
    size_t JointCount() const { return mJointCount; }
    uint16_t ObjectLayer() const { return mLayer; }
    bool IsValid() const { return mWorld != nullptr && mParts.size() == kPartCount; }

private:
    PhysicsWorld *mWorld = nullptr;
    std::vector<RagdollPart> mParts;
    std::vector<anim::Mat4> mInitialBoneWorlds;
    std::vector<anim::Mat4> mInverseBindPose;
    size_t mJointCount = 0;
    uint16_t mLayer = 0;
};

} // namespace openck
