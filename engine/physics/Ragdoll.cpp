#include "physics/Ragdoll.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cctype>
#include <cmath>
#include <string>

namespace openck {
namespace {

struct PartSpec {
    const char *name;
    const char *parent; // nullptr for the root part
    bool box;
    float a; // box: half extent x; capsule: half height
    float b; // box: half extent y; capsule: radius
    float c; // box: half extent z (unused for capsules)
    float swingCone;
    float twistMin;
    float twistMax;
};

constexpr PartSpec kPartSpecs[] = {
    {"pelvis", nullptr, true, 0.13f, 0.07f, 0.09f, 0.0f, 0.0f, 0.0f},
    {"spine", "pelvis", false, 0.12f, 0.11f, 0.0f, 0.45f, -0.35f, 0.35f},
    {"head", "spine", false, 0.08f, 0.10f, 0.0f, 0.60f, -0.50f, 0.50f},
    {"upper_arm_l", "spine", false, 0.09f, 0.05f, 0.0f, 1.15f, -0.40f, 0.40f},
    {"lower_arm_l", "upper_arm_l", false, 0.10f, 0.045f, 0.0f, 1.00f, -0.30f, 0.30f},
    {"upper_arm_r", "spine", false, 0.09f, 0.05f, 0.0f, 1.15f, -0.40f, 0.40f},
    {"lower_arm_r", "upper_arm_r", false, 0.10f, 0.045f, 0.0f, 1.00f, -0.30f, 0.30f},
    {"upper_leg_l", "pelvis", false, 0.14f, 0.065f, 0.0f, 1.00f, -0.30f, 0.30f},
    {"lower_leg_l", "upper_leg_l", false, 0.15f, 0.055f, 0.0f, 0.80f, -0.20f, 0.20f},
    {"upper_leg_r", "pelvis", false, 0.14f, 0.065f, 0.0f, 1.00f, -0.30f, 0.30f},
    {"lower_leg_r", "upper_leg_r", false, 0.15f, 0.055f, 0.0f, 0.80f, -0.20f, 0.20f},
};
static_assert(sizeof(kPartSpecs) / sizeof(kPartSpecs[0]) == Ragdoll::kPartCount, "ragdoll part count mismatch");

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

bool Finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

Vec3 Normalize(Vec3 v)
{
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len <= 1.0e-8f)
        return {};
    return {v.x / len, v.y / len, v.z / len};
}

Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

std::string LowerBoneName(std::string s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc))
            out.push_back(static_cast<char>(std::tolower(uc)));
    }
    return out;
}

bool HasLeftMarker(const std::string &name)
{
    return name.find("left") != std::string::npos || name.find("_l") != std::string::npos ||
           name.rfind("l_", 0) == 0 || name.rfind("bip01l", 0) == 0 || name.find("lupperarm") != std::string::npos ||
           name.find("lforearm") != std::string::npos || name.find("lthigh") != std::string::npos ||
           name.find("lcalf") != std::string::npos || name.find("larm") != std::string::npos ||
           name.find("lleg") != std::string::npos || name.find("lhand") != std::string::npos ||
           name.find("lfoot") != std::string::npos || name.find("lbiceps") != std::string::npos ||
           name.find("lwrist") != std::string::npos || name.find("lclavicle") != std::string::npos;
}

bool HasRightMarker(const std::string &name)
{
    return name.find("right") != std::string::npos || name.find("_r") != std::string::npos ||
           name.rfind("r_", 0) == 0 || name.rfind("bip01r", 0) == 0 || name.find("rupperarm") != std::string::npos ||
           name.find("rforearm") != std::string::npos || name.find("rthigh") != std::string::npos ||
           name.find("rcalf") != std::string::npos || name.find("rarm") != std::string::npos ||
           name.find("rleg") != std::string::npos || name.find("rhand") != std::string::npos ||
           name.find("rfoot") != std::string::npos || name.find("rbiceps") != std::string::npos ||
           name.find("rwrist") != std::string::npos || name.find("rclavicle") != std::string::npos;
}

// Maps the canonical ragdoll part names to Morrowind's "Bip01 ..." style bone names,
// while keeping exact matches for the synthetic humanoid skeleton used in tests.
int32_t FindPartBone(const anim::Skeleton &skeleton, const std::string &partName)
{
    const int32_t exact = skeleton.FindBone(partName);
    if (exact >= 0)
        return exact;
    const std::string wanted = LowerBoneName(partName);
    auto match = [&](auto predicate) -> int32_t {
        for (size_t i = 0; i < skeleton.bones.size(); ++i) {
            const std::string name = LowerBoneName(skeleton.bones[i].name);
            if (predicate(name))
                return static_cast<int32_t>(i);
        }
        return -1;
    };
    if (wanted == "pelvis")
        return match([](const std::string &n) {
            return n.find("pelvis") != std::string::npos || n.find("groin") != std::string::npos ||
                   n.find("hip") != std::string::npos;
        });
    if (wanted == "spine")
        return match([](const std::string &n) {
            return n.find("spine") != std::string::npos || n.find("chest") != std::string::npos ||
                   n.find("torso") != std::string::npos;
        });
    if (wanted == "head")
        return match([](const std::string &n) { return n.find("head") != std::string::npos; });
    const bool left = !partName.empty() && partName.back() == 'l';
    if (wanted.rfind("upperarm", 0) == 0)
        return match([&](const std::string &n) {
            return (n.find("upperarm") != std::string::npos || n.find("biceps") != std::string::npos) &&
                   (left ? HasLeftMarker(n) : HasRightMarker(n));
        });
    if (wanted.rfind("lowerarm", 0) == 0)
        return match([&](const std::string &n) {
            return (n.find("forearm") != std::string::npos || n.find("lowerarm") != std::string::npos) &&
                   (left ? HasLeftMarker(n) : HasRightMarker(n));
        });
    if (wanted.rfind("upperleg", 0) == 0)
        return match([&](const std::string &n) {
            return (n.find("upperleg") != std::string::npos || n.find("thigh") != std::string::npos) &&
                   (left ? HasLeftMarker(n) : HasRightMarker(n));
        });
    if (wanted.rfind("lowerleg", 0) == 0)
        return match([&](const std::string &n) {
            return (n.find("lowerleg") != std::string::npos || n.find("calf") != std::string::npos ||
                    n.find("shin") != std::string::npos || n.find("knee") != std::string::npos) &&
                   (left ? HasLeftMarker(n) : HasRightMarker(n));
        });
    return -1;
}

} // namespace

namespace {
std::mutex gRagdollLayerMutex;
std::vector<uint32_t> gRagdollFreeLayers;
std::atomic<uint32_t> gRagdollNextLayer{2};
} // namespace

void Ragdoll::Destroy()
{
    if (mWorld != nullptr) {
        for (RagdollPart &part : mParts) {
            if (part.body.IsValid())
                mWorld->RemoveBody(part.body);
            part.body = BodyId{};
        }
    }
    mParts.clear();
    mInitialBoneWorlds.clear();
    mInverseBindPose.clear();
    mJointCount = 0;
    if (mLayer != 0) {
        std::lock_guard<std::mutex> lock(gRagdollLayerMutex);
        gRagdollFreeLayers.push_back(mLayer);
    }
    mLayer = 0;
    mWorld = nullptr;
}

Ragdoll::~Ragdoll() { Destroy(); }

bool Ragdoll::Create(PhysicsWorld &world, const anim::Skeleton &skeleton,
                     const std::vector<anim::Mat4> &boneWorldMatrices, std::string &error)
{
    error.clear();
    Destroy(); // release any bodies/layer from a previous Create() before rebuilding
    mWorld = &world; // so Destroy()/destructor removes partially created parts on failure
    mLayer = 0;

    if (skeleton.bones.empty() || boneWorldMatrices.size() != skeleton.bones.size())
        return Fail(error, "ragdoll needs one world matrix per skeleton bone");
    for (size_t i = 0; i < boneWorldMatrices.size(); ++i) {
        if (!Finite(boneWorldMatrices[i].GetTranslation()))
            return Fail(error, "ragdoll bone world matrix " + std::to_string(i) + " is not finite");
    }

    int32_t boneIndices[kPartCount];
    for (size_t p = 0; p < kPartCount; ++p) {
        boneIndices[p] = FindPartBone(skeleton, kPartSpecs[p].name);
        if (boneIndices[p] < 0)
            return Fail(error, std::string("ragdoll skeleton is missing bone '") + kPartSpecs[p].name + "'");
    }

    uint32_t layer = 0;
    {
        std::lock_guard<std::mutex> lock(gRagdollLayerMutex);
        if (!gRagdollFreeLayers.empty()) {
            layer = gRagdollFreeLayers.back();
            gRagdollFreeLayers.pop_back();
        } else {
            layer = gRagdollNextLayer.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (layer == 0 || layer > 60000u)
        return Fail(error, "ragdoll isolating collision layer space exhausted");
    mLayer = static_cast<uint16_t>(layer);

    mParts.reserve(kPartCount);
    std::vector<Vec3> initialPositions;
    initialPositions.reserve(kPartCount);
    for (size_t p = 0; p < kPartCount; ++p) {
        const PartSpec &spec = kPartSpecs[p];
        const anim::Mat4 &worldMatrix = boneWorldMatrices[static_cast<size_t>(boneIndices[p])];
        const Vec3 position = worldMatrix.GetTranslation();
        const Quat rotation = worldMatrix.GetRotation();

        BodySettings settings;
        settings.dynamic = true;
        settings.position = position;
        settings.rotation = rotation;
        settings.friction = 0.8f;
        settings.restitution = 0.0f;
        settings.linearDamping = 0.08f;
        settings.angularDamping = 0.35f;
        settings.objectLayer = mLayer;
        int32_t parentPart = -1;
        if (spec.parent != nullptr) {
            for (size_t q = 0; q < mParts.size(); ++q) {
                if (mParts[q].name == spec.parent) {
                    parentPart = static_cast<int32_t>(q);
                    break;
                }
            }
            if (parentPart < 0)
                return Fail(error, std::string("ragdoll part '") + spec.name + "' has an unknown parent");
        }
        const BodyId body = spec.box ? world.AddBox({spec.a, spec.b, spec.c}, settings)
                                     : world.AddCapsule(spec.a, spec.b, settings);
        if (!body.IsValid())
            return Fail(error, std::string("failed to create ragdoll part '") + spec.name + "': " +
                                   world.GetLastError());

        RagdollPart part;
        part.name = spec.name;
        part.boneIndex = boneIndices[p];
        part.box = spec.box;
        part.body = body;
        part.parentPart = parentPart;
        mParts.push_back(part);
        initialPositions.push_back(position);
    }

    // Link every child to its parent with a world-space SwingTwistConstraint anchored
    // midway between the parent and child bone centers.
    for (size_t p = 0; p < kPartCount; ++p) {
        const RagdollPart &child = mParts[p];
        if (child.parentPart < 0)
            continue;
        const PartSpec &spec = kPartSpecs[p];
        const RagdollPart &parent = mParts[static_cast<size_t>(child.parentPart)];
        const Vec3 parentPos = initialPositions[static_cast<size_t>(child.parentPart)];
        const Vec3 childPos = initialPositions[p];
        const Vec3 anchor{0.5f * (parentPos.x + childPos.x), 0.5f * (parentPos.y + childPos.y),
                          0.5f * (parentPos.z + childPos.z)};

        Vec3 twistAxis = Normalize(boneWorldMatrices[static_cast<size_t>(child.boneIndex)].TransformDirection({0, 1, 0}));
        if (!Finite(twistAxis) || (twistAxis.x == 0.0f && twistAxis.y == 0.0f && twistAxis.z == 0.0f)) {
            const Vec3 delta{childPos.x - parentPos.x, childPos.y - parentPos.y, childPos.z - parentPos.z};
            twistAxis = Normalize(delta);
            if (twistAxis.x == 0.0f && twistAxis.y == 0.0f && twistAxis.z == 0.0f)
                twistAxis = {0.0f, 1.0f, 0.0f};
        }
        Vec3 reference{1.0f, 0.0f, 0.0f};
        const float dotRef = twistAxis.x;
        if (std::fabs(dotRef) > 0.9f)
            reference = {0.0f, 0.0f, 1.0f};
        Vec3 planeAxis = Normalize(Cross(twistAxis, reference));
        if (planeAxis.x == 0.0f && planeAxis.y == 0.0f && planeAxis.z == 0.0f) {
            const Vec3 fallback{0.0f, 0.0f, 1.0f};
            planeAxis = Normalize(Cross(twistAxis, fallback));
        }

        if (!world.AddSwingTwist(parent.body, child.body, anchor, twistAxis, planeAxis, spec.swingCone, spec.twistMin,
                                 spec.twistMax)) {
            return Fail(error, std::string("failed to create ragdoll joint '") + spec.name + "': " +
                                   world.GetLastError());
        }
        ++mJointCount;
    }

    mInitialBoneWorlds = boneWorldMatrices;
    mInverseBindPose.resize(skeleton.bones.size());
    for (size_t i = 0; i < skeleton.bones.size(); ++i)
        mInverseBindPose[i] = skeleton.bones[i].inverseBindPose;
    return true;
}

bool Ragdoll::ApplyImpulse(Vec3 impulse)
{
    if (!IsValid() || !Finite(impulse))
        return false;
    const RagdollPart *spine = FindPart("spine");
    if (spine == nullptr)
        return false;
    return mWorld->ApplyImpulse(spine->body, impulse);
}

void Ragdoll::GetBoneWorldMatrices(std::vector<anim::Mat4> &out) const
{
    out = mInitialBoneWorlds;
    if (mWorld == nullptr)
        return;
    for (const RagdollPart &part : mParts) {
        if (part.boneIndex < 0 || static_cast<size_t>(part.boneIndex) >= out.size())
            continue;
        const Vec3 position = mWorld->GetPosition(part.body);
        const Quat rotation = mWorld->GetRotation(part.body);
        out[static_cast<size_t>(part.boneIndex)] = anim::Mat4::FromTRS(position, rotation, {1.0f, 1.0f, 1.0f});
    }
}

void Ragdoll::GetSkinningMatrices(std::vector<anim::Mat4> &out) const
{
    GetBoneWorldMatrices(out);
    for (size_t i = 0; i < out.size() && i < mInverseBindPose.size(); ++i)
        out[i] = out[i] * mInverseBindPose[i];
}

const RagdollPart *Ragdoll::FindPart(const std::string &name) const
{
    for (const RagdollPart &part : mParts) {
        if (part.name == name)
            return &part;
    }
    return nullptr;
}

BodyId Ragdoll::BodyForBone(const std::string &name) const
{
    const RagdollPart *part = FindPart(name);
    return part != nullptr ? part->body : BodyId{};
}

} // namespace openck
