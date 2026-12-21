// Standalone M4 test (no QtTest): skeleton FK/skinning, animation state machine cross-fades,
// and Jolt ragdoll collapse/connectivity/impulse. Exits 0 on pass, non-zero on failure.
#include "anim/AnimStateMachine.hpp"
#include "anim/Skeleton.hpp"
#include "physics/Ragdoll.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace openck;
using namespace openck::anim;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                                              \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const double a_ = double(actual);                                                                              \
        const double e_ = double(expected);                                                                            \
        if (!(std::fabs(a_ - e_) <= double(tol))) {                                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

float QuatAngle(Quat q)
{
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len <= 1.0e-8f)
        return 0.0f;
    const float w = std::max(-1.0f, std::min(1.0f, std::fabs(q.w / len)));
    return 2.0f * std::acos(w);
}

float QuatDot(Quat a, Quat b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

void AddRotationTrack(AnimationClip &clip, int32_t bone, Quat q, float t1 = -1.0f)
{
    BoneTrack track;
    track.boneIndex = bone;
    const float end = t1 >= 0.0f ? t1 : clip.duration;
    track.rotation.push_back({0.0f, q});
    track.rotation.push_back({end, q});
    clip.tracks.push_back(track);
}

void AddTranslationTrack(AnimationClip &clip, int32_t bone, Vec3 v)
{
    BoneTrack track;
    track.boneIndex = bone;
    track.translation.push_back({0.0f, v});
    track.translation.push_back({clip.duration, v});
    clip.tracks.push_back(track);
}

AnimationClip MakeIdleClip(const Skeleton &skeleton)
{
    AnimationClip c;
    c.name = "Idle";
    c.duration = 1.0f;
    c.loop = true;
    AddRotationTrack(c, skeleton.FindBone("upper_arm_l"), Quat{});
    AddTranslationTrack(c, skeleton.FindBone("spine"), {0.0f, 0.25f, 0.0f});
    return c;
}

AnimationClip MakeWalkClip(const Skeleton &skeleton)
{
    AnimationClip c;
    c.name = "Walk";
    c.duration = 1.0f;
    c.loop = true;
    AddRotationTrack(c, skeleton.FindBone("upper_arm_l"), Quat::FromAxisAngle({1, 0, 0}, 1.0f));
    AddRotationTrack(c, skeleton.FindBone("lower_arm_l"), Quat::FromAxisAngle({1, 0, 0}, 0.4f));
    AddTranslationTrack(c, skeleton.FindBone("spine"), {0.0f, 0.30f, 0.0f});
    return c;
}

AnimationClip MakeAttackClip(const Skeleton &skeleton)
{
    AnimationClip c;
    c.name = "Attack";
    c.duration = 0.5f;
    c.loop = false;
    AddRotationTrack(c, skeleton.FindBone("upper_arm_l"), Quat::FromAxisAngle({1, 0, 0}, 2.4f));
    AddTranslationTrack(c, skeleton.FindBone("spine"), {0.0f, 0.32f, 0.0f});
    return c;
}

AnimationClip MakeDeadClip(const Skeleton &skeleton)
{
    AnimationClip c;
    c.name = "Dead";
    c.duration = 0.6f;
    c.loop = false;
    AddTranslationTrack(c, skeleton.FindBone("pelvis"), {0.0f, 0.20f, 0.0f});
    AddRotationTrack(c, skeleton.FindBone("spine"), Quat::FromAxisAngle({0, 0, 1}, 1.1f));
    AddRotationTrack(c, skeleton.FindBone("upper_arm_l"), Quat::FromAxisAngle({0, 0, 1}, 0.6f));
    return c;
}

AnimationClip MakeCustomClip(const Skeleton &skeleton)
{
    AnimationClip c;
    c.name = "Jump";
    c.duration = 1.0f;
    c.loop = true;
    AddRotationTrack(c, skeleton.FindBone("head"), Quat::FromAxisAngle({0, 1, 0}, 0.3f));
    return c;
}

bool MatrixNear(const Mat4 &a, const Mat4 &b, float tolerance)
{
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(a.m[i]) || !std::isfinite(b.m[i]) || std::fabs(a.m[i] - b.m[i]) > tolerance)
            return false;
    }
    return true;
}

bool PoseNear(const std::vector<Transform> &a, const std::vector<Transform> &b, float tolerance)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const float dt = std::sqrt((a[i].translation.x - b[i].translation.x) * (a[i].translation.x - b[i].translation.x) +
                                   (a[i].translation.y - b[i].translation.y) * (a[i].translation.y - b[i].translation.y) +
                                   (a[i].translation.z - b[i].translation.z) * (a[i].translation.z - b[i].translation.z));
        if (dt > tolerance)
            return false;
        const float ds = std::sqrt((a[i].scale.x - b[i].scale.x) * (a[i].scale.x - b[i].scale.x) +
                                   (a[i].scale.y - b[i].scale.y) * (a[i].scale.y - b[i].scale.y) +
                                   (a[i].scale.z - b[i].scale.z) * (a[i].scale.z - b[i].scale.z));
        if (ds > tolerance)
            return false;
        const Quat qa = NormalizeQuat(a[i].rotation);
        const Quat qb = NormalizeQuat(b[i].rotation);
        if (1.0f - std::fabs(QuatDot(qa, qb)) > 2.0e-3f)
            return false;
    }
    return true;
}

void TestSkeletonAndSampling()
{
    Skeleton skeleton = MakeHumanoidSkeleton();
    std::string error;
    CHECK(skeleton.bones.size() == 11);
    CHECK(skeleton.Validate(&error));
    CHECK(skeleton.FindBone("pelvis") == 0);
    CHECK(skeleton.FindBone("spine") == 1);
    CHECK(skeleton.FindBone("head") == 2);
    CHECK(skeleton.FindBone("lower_leg_r") == 10);
    CHECK(skeleton.FindBone("missing") == -1);
    CHECK(skeleton.ComputeBindPose(&error));

    std::vector<Transform> bindLocal;
    for (const Bone &bone : skeleton.bones)
        bindLocal.push_back(bone.localBindPose);
    std::vector<Mat4> worlds, skinning;
    CHECK(skeleton.EvaluateWorld(bindLocal, worlds, &error));
    CHECK(skeleton.EvaluatePalette(bindLocal, worlds, skinning, &error));
    CHECK(worlds.size() == 11 && skinning.size() == 11);

    // Exact bind world positions of the humanoid hierarchy.
    auto checkWorld = [&](const char *name, Vec3 expected) {
        const size_t idx = static_cast<size_t>(skeleton.FindBone(name));
        const Vec3 p = worlds[idx].GetTranslation();
        CHECK_NEAR(p.x, expected.x, 1e-4);
        CHECK_NEAR(p.y, expected.y, 1e-4);
        CHECK_NEAR(p.z, expected.z, 1e-4);
    };
    checkWorld("pelvis", {0.0f, 0.95f, 0.0f});
    checkWorld("spine", {0.0f, 1.20f, 0.0f});
    checkWorld("head", {0.0f, 1.65f, 0.0f});
    checkWorld("upper_arm_l", {-0.20f, 1.38f, 0.0f});
    checkWorld("lower_arm_l", {-0.20f, 1.10f, 0.0f});
    checkWorld("lower_leg_r", {0.11f, 0.48f, 0.0f});
    const Vec3 headBindWorld = worlds[static_cast<size_t>(skeleton.FindBone("head"))].GetTranslation();

    // Skinning matrices are identity at the bind pose: world[i] * inverseBindPose[i] == I.
    bool bindIdentity = true;
    for (size_t i = 0; i < skinning.size(); ++i) {
        if (!MatrixNear(skinning[i], Mat4::Identity(), 2.0e-5f))
            bindIdentity = false;
    }
    CHECK(bindIdentity);

    // FK chain rotation: rotating the spine 90 degrees about Z swings the head to (-0.45, 1.20, 0).
    std::vector<Transform> posed = bindLocal;
    posed[static_cast<size_t>(skeleton.FindBone("spine"))].rotation = Quat::FromAxisAngle({0, 0, 1}, 1.5707963f);
    CHECK(skeleton.EvaluateWorld(posed, worlds, &error));
    const Vec3 headPos = worlds[static_cast<size_t>(skeleton.FindBone("head"))].GetTranslation();
    CHECK_NEAR(headPos.x, -0.45f, 1e-3);
    CHECK_NEAR(headPos.y, 1.20f, 1e-3);
    CHECK_NEAR(headPos.z, 0.0f, 1e-3);
    // Skinning matrix moves the bind-space head point to the posed head position.
    CHECK(skeleton.EvaluatePalette(posed, worlds, skinning, &error));
    const size_t headIdx = static_cast<size_t>(skeleton.FindBone("head"));
    const Vec3 skinHead = skinning[headIdx].TransformPoint(headBindWorld);
    CHECK_NEAR(skinHead.x, headPos.x, 1e-3);
    CHECK_NEAR(skinHead.y, headPos.y, 1e-3);
    CHECK_NEAR(skinHead.z, headPos.z, 1e-3);

    // Clip channel sampling: linear translation/scale, slerp rotation, loop wrap and clamp.
    AnimationClip sampledClip;
    sampledClip.name = "Sample";
    sampledClip.duration = 1.0f;
    sampledClip.loop = true;
    {
        BoneTrack track;
        track.boneIndex = skeleton.FindBone("pelvis");
        track.translation.push_back({0.0f, {0.0f, 0.95f, 0.0f}});
        track.translation.push_back({1.0f, {0.0f, 1.05f, 0.0f}});
        track.rotation.push_back({0.0f, Quat{}});
        track.rotation.push_back({1.0f, Quat::FromAxisAngle({1, 0, 0}, 1.0f)});
        track.scale.push_back({0.0f, {1.0f, 1.0f, 1.0f}});
        track.scale.push_back({1.0f, {2.0f, 2.0f, 2.0f}});
        sampledClip.tracks.push_back(track);
    }
    const size_t pelvisIdx = static_cast<size_t>(skeleton.FindBone("pelvis"));
    const size_t headIdx2 = static_cast<size_t>(skeleton.FindBone("head"));
    std::vector<Transform> sampled;
    CHECK(sampledClip.Sample(skeleton, 0.5f, sampled, &error));
    CHECK_NEAR(sampled[pelvisIdx].translation.y, 1.0f, 1e-4);
    CHECK_NEAR(sampled[pelvisIdx].scale.x, 1.5f, 1e-4);
    const float sampledHalfAngle = QuatAngle(sampled[pelvisIdx].rotation);
    CHECK_NEAR(sampledHalfAngle, 0.5f, 1e-3);
    CHECK_NEAR(sampled[pelvisIdx].rotation.x, std::sin(0.25f), 1e-3);
    // Untracked bone retains its local bind pose.
    CHECK_NEAR(sampled[headIdx2].translation.y, skeleton.bones[headIdx2].localBindPose.translation.y, 1e-6);
    // Loop wraps 1.25 -> 0.25.
    CHECK(sampledClip.Sample(skeleton, 1.25f, sampled, &error));
    CHECK_NEAR(sampled[pelvisIdx].translation.y, 0.975f, 1e-4);
    CHECK_NEAR(sampled[pelvisIdx].scale.x, 1.25f, 1e-4);
    CHECK_NEAR(QuatAngle(sampled[pelvisIdx].rotation), 0.25f, 1e-3);
    // Non-loop clamps to the end pose.
    AnimationClip clamped = sampledClip;
    clamped.loop = false;
    CHECK(clamped.Sample(skeleton, 5.0f, sampled, &error));
    CHECK_NEAR(sampled[pelvisIdx].translation.y, 1.05f, 1e-4);
    CHECK_NEAR(sampled[pelvisIdx].scale.x, 2.0f, 1e-4);
    CHECK_NEAR(QuatAngle(sampled[pelvisIdx].rotation), 1.0f, 1e-3);
    std::printf("Skeleton: 11 bones, bind pose skin matrices=identity, FK head=(%.2f, %.2f, %.2f), "
                "sample t=0.5 angle=%.3f scale=%.2f\n",
                headPos.x, headPos.y, headPos.z, sampledHalfAngle, 1.5);
}

void TestStateMachine()
{
    Skeleton skeleton = MakeHumanoidSkeleton();
    const AnimationClip idle = MakeIdleClip(skeleton);
    const AnimationClip walk = MakeWalkClip(skeleton);
    const AnimationClip attack = MakeAttackClip(skeleton);
    const AnimationClip dead = MakeDeadClip(skeleton);
    const AnimationClip jump = MakeCustomClip(skeleton);

    AnimStateMachine machine(skeleton, 0.2f);
    machine.SetClip("Idle", idle);
    machine.SetClip("Walk", walk);
    machine.SetClip("Attack", attack);
    machine.SetClip("Dead", dead);
    machine.SetClip("Jump", jump); // custom state
    CHECK(machine.HasClip("Idle") && machine.HasClip("Jump"));
    CHECK(machine.Start("Idle"));

    const size_t upperArmL = static_cast<size_t>(skeleton.FindBone("upper_arm_l"));
    const size_t spineIdx = static_cast<size_t>(skeleton.FindBone("spine"));
    const size_t headIdx = static_cast<size_t>(skeleton.FindBone("head"));
    const size_t pelvisIdx = static_cast<size_t>(skeleton.FindBone("pelvis"));
    std::vector<Transform> pos, target, expected, idlePose, walkPose, attackPose, deadPose, customPose;
    CHECK(idle.Sample(skeleton, 0.0f, idlePose));
    CHECK(walk.Sample(skeleton, 0.0f, walkPose));
    CHECK(attack.Sample(skeleton, 0.0f, attackPose));
    CHECK(dead.Sample(skeleton, 0.0f, deadPose));
    CHECK(jump.Sample(skeleton, 0.0f, customPose));

    AnimParameters params;
    params.speed = 0.0f;
    machine.Update(0.1f, params);
    CHECK(machine.CurrentState() == "Idle");
    CHECK(!machine.IsCrossFading());
    CHECK(machine.SamplePose(pos));
    CHECK(QuatAngle(pos[upperArmL].rotation) < 1e-3f);

    // Idle -> Walk: starts a 0.2 s cross-fade.
    params.speed = 2.0f;
    machine.Update(0.016f, params);
    CHECK(machine.CurrentState() == "Walk");
    CHECK(machine.IsCrossFading());
    CHECK_NEAR(machine.CrossFadeAlpha(), 0.0, 1e-6);
    machine.Update(0.1f, params); // half of the 0.2 s fade
    CHECK(machine.CurrentState() == "Walk");
    CHECK(machine.IsCrossFading());
    CHECK_NEAR(machine.CrossFadeAlpha(), 0.5, 1e-3);
    CHECK(machine.SamplePose(pos));
    const float walkMidAngle = QuatAngle(pos[upperArmL].rotation);
    CHECK(walkMidAngle > 0.1f && walkMidAngle < 0.9f); // strictly between Idle 0 and Walk 1.0
    CHECK_NEAR(walkMidAngle, 0.5f, 0.02);
    CHECK(pos[spineIdx].translation.y > 0.255f && pos[spineIdx].translation.y < 0.295f);
    CHECK_NEAR(pos[spineIdx].translation.y, 0.275f, 0.002);
    const float alphaWalk = machine.CrossFadeAlpha();
    expected.resize(idlePose.size());
    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = BlendTransform(idlePose[i], walkPose[i], alphaWalk);
    CHECK(PoseNear(pos, expected, 1e-4f));
    machine.Update(0.15f, params);
    CHECK(!machine.IsCrossFading());
    CHECK(machine.SamplePose(pos));
    CHECK_NEAR(QuatAngle(pos[upperArmL].rotation), 1.0f, 1e-3);
    CHECK_NEAR(pos[spineIdx].translation.y, 0.30f, 1e-4);

    // Walk -> Attack on isAttacking; cross-fades, one-shot, then returns to Walk when cleared.
    params.isAttacking = true;
    machine.Update(0.016f, params);
    CHECK(machine.CurrentState() == "Attack");
    CHECK(machine.IsCrossFading());
    machine.Update(0.1f, params); // fade alpha 0.5, Attack state time 0.1
    CHECK(machine.CurrentState() == "Attack");
    CHECK_NEAR(machine.CrossFadeAlpha(), 0.5, 1e-3);
    CHECK(machine.SamplePose(pos));
    const float attackMidAngle = QuatAngle(pos[upperArmL].rotation);
    CHECK(attackMidAngle > 1.05f && attackMidAngle < 2.35f); // strictly between Walk 1.0 and Attack 2.4
    CHECK_NEAR(attackMidAngle, 1.7f, 0.03);
    CHECK(pos[spineIdx].translation.y > 0.30f && pos[spineIdx].translation.y < 0.32f);
    expected.resize(walkPose.size());
    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = BlendTransform(walkPose[i], attackPose[i], machine.CrossFadeAlpha());
    CHECK(PoseNear(pos, expected, 1e-4f));

    params.isAttacking = false;
    params.speed = 2.0f;
    machine.Update(0.45f, params); // Attack time 0.55 >= 0.5 duration -> back to Walk
    CHECK(machine.CurrentState() == "Walk");
    CHECK(machine.IsCrossFading());
    machine.Update(0.25f, params);
    CHECK(!machine.IsCrossFading());
    CHECK(machine.SamplePose(pos));
    CHECK_NEAR(QuatAngle(pos[upperArmL].rotation), 1.0f, 1e-3);

    // Walk -> Dead on isDead; dead is terminal.
    params.isDead = true;
    machine.Update(0.016f, params);
    CHECK(machine.CurrentState() == "Dead");
    CHECK(machine.IsCrossFading());
    machine.Update(0.1f, params);
    CHECK_NEAR(machine.CrossFadeAlpha(), 0.5, 1e-3);
    CHECK(machine.SamplePose(pos));
    expected.resize(walkPose.size());
    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = BlendTransform(walkPose[i], deadPose[i], machine.CrossFadeAlpha());
    CHECK(PoseNear(pos, expected, 1e-4f));
    machine.Update(0.4f, params);
    CHECK(machine.CurrentState() == "Dead");
    CHECK(!machine.IsCrossFading());
    CHECK(machine.SamplePose(pos));
    CHECK_NEAR(pos[pelvisIdx].translation.y, 0.20f, 1e-4);
    CHECK_NEAR(QuatAngle(pos[spineIdx].rotation), 1.1f, 1e-3);
    // Dead stays terminal even if parameters change.
    params.isDead = false;
    params.speed = 3.0f;
    params.isAttacking = true;
    machine.Update(0.5f, params);
    CHECK(machine.CurrentState() == "Dead");
    CHECK(machine.SamplePose(pos));
    CHECK_NEAR(pos[pelvisIdx].translation.y, 0.20f, 1e-4);

    // Custom state through explicit Start(), then evaluate the skinning palette.
    params.isAttacking = false;
    CHECK(machine.Start("Jump"));
    machine.Update(0.25f, params); // fade completes (0.2 s default), state time 0.25
    CHECK(machine.CurrentState() == "Jump");
    CHECK(!machine.IsCrossFading());
    CHECK(machine.SamplePose(pos));
    CHECK_NEAR(QuatAngle(pos[headIdx].rotation), 0.3f, 1e-3);
    expected.resize(customPose.size());
    for (size_t i = 0; i < expected.size(); ++i)
        expected[i] = BlendTransform(deadPose[i], customPose[i], 1.0f);
    CHECK(PoseNear(pos, expected, 1e-4f));

    std::vector<Mat4> worldA, skinA, worldB, skinB;
    CHECK(machine.EvaluatePalette(worldA, skinA));
    CHECK(skeleton.EvaluatePalette(pos, worldB, skinB));
    CHECK(worldA.size() == worldB.size() && skinA.size() == skinB.size());
    bool paletteOk = worldA.size() == worldB.size();
    for (size_t i = 0; i < worldA.size() && paletteOk; ++i) {
        if (!MatrixNear(worldA[i], worldB[i], 1e-4f) || !MatrixNear(skinA[i], skinB[i], 1e-4f))
            paletteOk = false;
    }
    CHECK(paletteOk);
    std::printf("State machine: Idle->Walk midAngle=%.3f spineY=%.3f | Walk->Attack midAngle=%.3f | "
                "Dead pelvisY=%.2f spineAngle=%.2f | custom Jump headAngle=%.2f\n",
                walkMidAngle, 0.275f, attackMidAngle, 0.20f, 1.1f, 0.3f);
}

void TestRagdoll()
{
    PhysicsWorld::InitializeJolt();
    {
        PhysicsWorld world;
        BodySettings floor;
        floor.position = {0.0f, -0.5f, 0.0f};
        const BodyId floorId = world.AddBox({6.0f, 0.5f, 6.0f}, floor);
        CHECK(floorId.IsValid());

        Skeleton skeleton = MakeHumanoidSkeleton();
        // Initialize the ragdoll from the current animated bone world poses (Idle pose).
        AnimStateMachine machine(skeleton, 0.2f);
        machine.SetClip("Idle", MakeIdleClip(skeleton));
        CHECK(machine.Start("Idle"));
        AnimParameters params;
        machine.Update(0.25f, params);
        std::vector<Mat4> animatedWorlds, animatedSkinning;
        CHECK(machine.EvaluatePalette(animatedWorlds, animatedSkinning));
        CHECK(animatedWorlds.size() == skeleton.bones.size());

        Ragdoll ragdoll;
        std::string error;
        const bool created = ragdoll.Create(world, skeleton, animatedWorlds, error);
        CHECK(created);
        if (!created) {
            std::fprintf(stderr, "ragdoll create error: %s\n", error.c_str());
        } else {
            CHECK(ragdoll.IsValid());
            CHECK(ragdoll.Parts().size() == 11);
            CHECK(ragdoll.JointCount() == 10);
            CHECK(ragdoll.ObjectLayer() >= 2);
            const char *names[11] = {"pelvis", "spine", "head", "upper_arm_l", "lower_arm_l", "upper_arm_r",
                                     "lower_arm_r", "upper_leg_l", "lower_leg_l", "upper_leg_r", "lower_leg_r"};
            bool allPartsPresent = true;
            for (const char *name : names)
                if (ragdoll.FindPart(name) == nullptr) allPartsPresent = false;
            CHECK(allPartsPresent);
            CHECK(ragdoll.Parts()[0].box);
            CHECK(ragdoll.Parts()[0].name == "pelvis");

            // Body starts from the animated bone poses.
            bool initPosesOk = true;
            std::vector<Mat4> initWorlds;
            ragdoll.GetBoneWorldMatrices(initWorlds);
            CHECK(initWorlds.size() == skeleton.bones.size());
            for (const RagdollPart &part : ragdoll.Parts()) {
                const Vec3 expected = animatedWorlds[static_cast<size_t>(part.boneIndex)].GetTranslation();
                const Vec3 actual = world.GetPosition(part.body);
                if (std::fabs(expected.x - actual.x) > 1e-4f || std::fabs(expected.y - actual.y) > 1e-4f ||
                    std::fabs(expected.z - actual.z) > 1e-4f)
                    initPosesOk = false;
                const Quat expectedRot = animatedWorlds[static_cast<size_t>(part.boneIndex)].GetRotation();
                const Quat actualRot = world.GetRotation(part.body);
                if (1.0f - std::fabs(QuatDot(expectedRot, actualRot)) > 1e-3f)
                    initPosesOk = false;
            }
            CHECK(initPosesOk);

            const RagdollPart *headPart = ragdoll.FindPart("head");
            const RagdollPart *spinePart = ragdoll.FindPart("spine");
            CHECK(headPart != nullptr && spinePart != nullptr);
            const float headY0 = world.GetPosition(headPart->body).y;
            CHECK_NEAR(headY0, 1.65f, 1e-3);

            // Collapse under gravity onto the floor.
            for (int i = 0; i < 420; ++i)
                world.StepFixed();
            const Vec3 headSettled = world.GetPosition(headPart->body);
            const float headY = headSettled.y;
            CHECK(headY < headY0 - 0.6f);
            CHECK(headY >= 0.0f);

            auto validateRagdollState = [&](const char *label, float maxJointDistance) {
                bool finite = true, aboveFloor = true, connected = true;
                float maxJoint = 0.0f;
                float maxFromPelvis = 0.0f;
                const Vec3 pelvisPos = world.GetPosition(ragdoll.BodyForBone("pelvis"));
                for (const RagdollPart &part : ragdoll.Parts()) {
                    const Vec3 p = world.GetPosition(part.body);
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) finite = false;
                    if (p.y < -0.05f) aboveFloor = false;
                    const Vec3 rel = {p.x - pelvisPos.x, p.y - pelvisPos.y, p.z - pelvisPos.z};
                    const float distPelvis = std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
                    maxFromPelvis = std::max(maxFromPelvis, distPelvis);
                    if (part.parentPart >= 0) {
                        const Vec3 pp = world.GetPosition(ragdoll.Parts()[static_cast<size_t>(part.parentPart)].body);
                        const Vec3 d = {p.x - pp.x, p.y - pp.y, p.z - pp.z};
                        const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                        maxJoint = std::max(maxJoint, dist);
                        if (dist > maxJointDistance) connected = false;
                    }
                }
                if (maxFromPelvis > 2.0f) connected = false;
                if (!finite || !aboveFloor || !connected) {
                    std::fprintf(stderr, "ragdoll state '%s' failed: finite=%d aboveFloor=%d connected=%d maxJoint=%.3f maxPelvis=%.3f\n",
                                 label, int(finite), int(aboveFloor), int(connected), maxJoint, maxFromPelvis);
                }
                CHECK(finite);
                CHECK(aboveFloor);
                CHECK(connected);
                return maxJoint;
            };
            const float maxJointSettled = validateRagdollState("settled", 0.9f);
            // Settled: after another 60 ticks the parts barely move.
            std::vector<Vec3> before;
            for (const RagdollPart &part : ragdoll.Parts())
                before.push_back(world.GetPosition(part.body));
            for (int i = 0; i < 60; ++i)
                world.StepFixed();
            float maxCreep = 0.0f;
            for (size_t i = 0; i < before.size(); ++i) {
                const Vec3 p = world.GetPosition(ragdoll.Parts()[i].body);
                const Vec3 d = {p.x - before[i].x, p.y - before[i].y, p.z - before[i].z};
                maxCreep = std::max(maxCreep, std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
            }
            CHECK(maxCreep < 0.05f);

            // Settled bone world matrices + skinning palette written back out.
            std::vector<Mat4> ragWorlds, ragSkinning, ragWorlds2, ragSkinning2;
            ragdoll.GetBoneWorldMatrices(ragWorlds);
            ragdoll.GetSkinningMatrices(ragSkinning);
            CHECK(ragWorlds.size() == skeleton.bones.size());
            CHECK(ragSkinning.size() == skeleton.bones.size());
            const Vec3 headNow = world.GetPosition(headPart->body);
            const Mat4 headMat = Mat4::FromTRS(headNow, world.GetRotation(headPart->body), {1, 1, 1});
            CHECK(MatrixNear(ragWorlds[static_cast<size_t>(headPart->boneIndex)], headMat, 1e-4f));
            const size_t headIdx = static_cast<size_t>(headPart->boneIndex);
            CHECK(MatrixNear(ragSkinning[headIdx], ragWorlds[headIdx] * skeleton.bones[headIdx].inverseBindPose, 1e-4f));

            // Death impulse on the torso moves the collapsed ragdoll and keeps joints intact.
            const Vec3 spineBefore = world.GetPosition(spinePart->body);
            const Vec3 velBefore = world.GetLinearVelocity(spinePart->body);
            CHECK(ragdoll.ApplyImpulse({30.0f, 0.0f, 0.0f}));
            const Vec3 velAfter = world.GetLinearVelocity(spinePart->body);
            CHECK(velAfter.x - velBefore.x > 0.05f);
            for (int i = 0; i < 45; ++i)
                world.StepFixed();
            const Vec3 spineAfter = world.GetPosition(spinePart->body);
            CHECK(spineAfter.x - spineBefore.x > 0.05f);
            const float maxJointAfterImpulse = validateRagdollState("after-impulse", 0.9f);
            CHECK(world.GetPosition(headPart->body).y >= -0.05f);
            ragdoll.GetBoneWorldMatrices(ragWorlds2);
            ragdoll.GetSkinningMatrices(ragSkinning2);
            CHECK(ragWorlds2.size() == skeleton.bones.size());
            bool finiteMatrices = true;
            for (const Mat4 &m : ragWorlds2)
                for (float v : m.m)
                    if (!std::isfinite(v)) finiteMatrices = false;
            for (const Mat4 &m : ragSkinning2)
                for (float v : m.m)
                    if (!std::isfinite(v)) finiteMatrices = false;
            CHECK(finiteMatrices);

            std::printf("Ragdoll: parts=%zu joints=%zu headY %.3f->%.3f (floor 0.0), maxJoint=%.3f/%.3f, "
                        "creep=%.4f, impulse dx=%.3f\n",
                        ragdoll.Parts().size(), ragdoll.JointCount(), headY0, headY, maxJointSettled,
                        maxJointAfterImpulse, maxCreep, spineAfter.x - spineBefore.x);
        }
    }
    PhysicsWorld::ShutdownJolt();
}

} // namespace

int main()
{
    TestSkeletonAndSampling();
    TestStateMachine();
    TestRagdoll();

    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
