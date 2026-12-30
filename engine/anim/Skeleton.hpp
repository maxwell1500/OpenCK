// OpenCK v3.0: zero-Qt skeleton, animation clips, FK and skinning palette evaluation.
#pragma once

#include "PhysicsWorld.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace openck {
namespace anim {

// Column-major 4x4 matrix (OpenGL / vertex-shader layout).
struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    static Mat4 Identity() { return Mat4{}; }
    static Mat4 FromTRS(Vec3 translation, Quat rotation, Vec3 scale = {1.0f, 1.0f, 1.0f});
    static Mat4 FromTransform(const struct Transform &t);

    Mat4 operator*(const Mat4 &rhs) const;
    Vec3 TransformPoint(Vec3 p) const;
    Vec3 TransformDirection(Vec3 d) const;
    Vec3 GetTranslation() const;
    Quat GetRotation() const;
    Vec3 GetScale() const;
    bool Invert(Mat4 &out) const;
    Mat4 Inverse() const;
};

struct Transform {
    Vec3 translation{};
    Quat rotation{};
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

Quat NormalizeQuat(Quat q);
Quat Slerp(Quat a, Quat b, float t); // shortest-arc spherical interpolation
Transform BlendTransform(const Transform &a, const Transform &b, float t); // lerp T/S, slerp R

struct Bone {
    std::string name;
    int32_t parentIndex = -1;
    Transform localBindPose;
    Mat4 inverseBindPose; // inverse of the bone's model-space bind matrix
};

class Skeleton {
public:
    std::vector<Bone> bones;

    int32_t FindBone(const std::string &name) const;
    bool ComputeBindPose(std::string *error = nullptr);
    bool EvaluateWorld(const std::vector<Transform> &localPose, std::vector<Mat4> &worldOut,
                       std::string *error = nullptr) const;
    // skinning[i] = world[i] * inverseBindPose[i]
    bool EvaluatePalette(const std::vector<Transform> &localPose, std::vector<Mat4> &worldOut,
                         std::vector<Mat4> &skinningOut, std::string *error = nullptr) const;
    bool Validate(std::string *error = nullptr) const;
};

struct TranslationKey {
    float time = 0.0f;
    Vec3 value{};
};

struct RotationKey {
    float time = 0.0f;
    Quat value{};
};

struct ScaleKey {
    float time = 0.0f;
    Vec3 value{1.0f, 1.0f, 1.0f};
};

struct BoneTrack {
    int32_t boneIndex = -1;
    std::vector<TranslationKey> translation;
    std::vector<RotationKey> rotation;
    std::vector<ScaleKey> scale;
};

struct AnimationClip {
    std::string name;
    float duration = 0.0f;
    bool loop = true;
    std::vector<BoneTrack> tracks;
    Vec3 rootMotionDelta{}; // extracted Root translation delta (engine Y-up metres)
    bool hasRootMotion = false;

    // Samples the clip at time (loop wraps, otherwise clamps). Channels without
    // keys keep the skeleton's local bind pose values.
    bool Sample(const Skeleton &skeleton, float time, std::vector<Transform> &localOut,
                std::string *error = nullptr) const;
};

// Bind-pose humanoid used by the ragdoll and tests. Bone names:
// pelvis, spine, head, upper_arm_l, lower_arm_l, upper_arm_r, lower_arm_r,
// upper_leg_l, lower_leg_l, upper_leg_r, lower_leg_r.
Skeleton MakeHumanoidSkeleton();

} // namespace anim
} // namespace openck
