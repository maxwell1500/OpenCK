#include "anim/Skeleton.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace openck {
namespace anim {

namespace {

bool IsFinite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool IsFinite(Quat q)
{
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

void SetError(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
}

float QuatLength(Quat q) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); }

float QuatDot(Quat a, Quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

float Clamp01(float t) { return std::max(0.0f, std::min(1.0f, t)); }

} // namespace

Quat NormalizeQuat(Quat q)
{
    const float len = QuatLength(q);
    if (len <= 1.0e-8f || !std::isfinite(len))
        return Quat{};
    const float inv = 1.0f / len;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

Quat Slerp(Quat a, Quat b, float t)
{
    a = NormalizeQuat(a);
    b = NormalizeQuat(b);
    t = Clamp01(t);
    float dot = QuatDot(a, b);
    if (dot < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
        dot = -dot;
    }
    if (dot > 0.9995f) {
        return NormalizeQuat({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                              a.w + (b.w - a.w) * t});
    }
    const float theta = std::acos(std::max(-1.0f, std::min(1.0f, dot)));
    const float sinTheta = std::sin(theta);
    if (std::fabs(sinTheta) <= 1.0e-8f)
        return a;
    const float wa = std::sin((1.0f - t) * theta) / sinTheta;
    const float wb = std::sin(t * theta) / sinTheta;
    return NormalizeQuat({a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb});
}

Transform BlendTransform(const Transform &a, const Transform &b, float t)
{
    t = Clamp01(t);
    Transform r;
    r.translation = {a.translation.x + (b.translation.x - a.translation.x) * t,
                     a.translation.y + (b.translation.y - a.translation.y) * t,
                     a.translation.z + (b.translation.z - a.translation.z) * t};
    r.rotation = Slerp(a.rotation, b.rotation, t);
    r.scale = {a.scale.x + (b.scale.x - a.scale.x) * t, a.scale.y + (b.scale.y - a.scale.y) * t,
               a.scale.z + (b.scale.z - a.scale.z) * t};
    return r;
}

Mat4 Mat4::FromTRS(Vec3 translation, Quat rotation, Vec3 scale)
{
    const Quat q = NormalizeQuat(rotation);
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    Mat4 r;
    r.m[0] = (1.0f - 2.0f * (y * y + z * z)) * scale.x;
    r.m[1] = 2.0f * (x * y + w * z) * scale.x;
    r.m[2] = 2.0f * (x * z - w * y) * scale.x;
    r.m[3] = 0.0f;
    r.m[4] = 2.0f * (x * y - w * z) * scale.y;
    r.m[5] = (1.0f - 2.0f * (x * x + z * z)) * scale.y;
    r.m[6] = 2.0f * (y * z + w * x) * scale.y;
    r.m[7] = 0.0f;
    r.m[8] = 2.0f * (x * z + w * y) * scale.z;
    r.m[9] = 2.0f * (y * z - w * x) * scale.z;
    r.m[10] = (1.0f - 2.0f * (x * x + y * y)) * scale.z;
    r.m[11] = 0.0f;
    r.m[12] = translation.x;
    r.m[13] = translation.y;
    r.m[14] = translation.z;
    r.m[15] = 1.0f;
    return r;
}

Mat4 Mat4::FromTransform(const Transform &t)
{
    return FromTRS(t.translation, t.rotation, t.scale);
}

Mat4 Mat4::operator*(const Mat4 &rhs) const
{
    Mat4 r;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += m[k * 4 + row] * rhs.m[col * 4 + k];
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

Vec3 Mat4::TransformPoint(Vec3 p) const
{
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
            m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}

Vec3 Mat4::TransformDirection(Vec3 d) const
{
    return {m[0] * d.x + m[4] * d.y + m[8] * d.z, m[1] * d.x + m[5] * d.y + m[9] * d.z,
            m[2] * d.x + m[6] * d.y + m[10] * d.z};
}

Vec3 Mat4::GetTranslation() const { return {m[12], m[13], m[14]}; }

Vec3 Mat4::GetScale() const
{
    return {std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]),
            std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]),
            std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10])};
}

Quat Mat4::GetRotation() const
{
    auto normalizeColumn = [](float x, float y, float z) -> Vec3 {
        const float len = std::sqrt(x * x + y * y + z * z);
        if (len <= 1.0e-8f || !std::isfinite(len))
            return {0.0f, 0.0f, 0.0f};
        return {x / len, y / len, z / len};
    };
    const Vec3 c0 = normalizeColumn(m[0], m[1], m[2]);
    const Vec3 c1 = normalizeColumn(m[4], m[5], m[6]);
    const Vec3 c2 = normalizeColumn(m[8], m[9], m[10]);
    if ((c0.x == 0.0f && c0.y == 0.0f && c0.z == 0.0f) || (c1.x == 0.0f && c1.y == 0.0f && c1.z == 0.0f) ||
        (c2.x == 0.0f && c2.y == 0.0f && c2.z == 0.0f))
        return Quat{};
    const float r00 = c0.x, r10 = c0.y, r20 = c0.z;
    const float r01 = c1.x, r11 = c1.y, r21 = c1.z;
    const float r02 = c2.x, r12 = c2.y, r22 = c2.z;
    const float trace = r00 + r11 + r22;
    Quat q;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (r21 - r12) / s;
        q.y = (r02 - r20) / s;
        q.z = (r10 - r01) / s;
    } else if (r00 > r11 && r00 > r22) {
        const float s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
        q.w = (r21 - r12) / s;
        q.x = 0.25f * s;
        q.y = (r01 + r10) / s;
        q.z = (r02 + r20) / s;
    } else if (r11 > r22) {
        const float s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
        q.w = (r02 - r20) / s;
        q.x = (r01 + r10) / s;
        q.y = 0.25f * s;
        q.z = (r12 + r21) / s;
    } else {
        const float s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
        q.w = (r10 - r01) / s;
        q.x = (r02 + r20) / s;
        q.y = (r12 + r21) / s;
        q.z = 0.25f * s;
    }
    return NormalizeQuat(q);
}

bool Mat4::Invert(Mat4 &out) const
{
    double a[4][8];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            a[r][c] = double(m[c * 4 + r]);
            a[r][4 + c] = (r == c) ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        double best = std::fabs(a[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            const double v = std::fabs(a[r][col]);
            if (v > best) {
                best = v;
                pivot = r;
            }
        }
        if (!std::isfinite(best) || best < 1.0e-12)
            return false;
        if (pivot != col) {
            for (int c = 0; c < 8; ++c)
                std::swap(a[col][c], a[pivot][c]);
        }
        const double invPivot = 1.0 / a[col][col];
        for (int c = 0; c < 8; ++c)
            a[col][c] *= invPivot;
        for (int r = 0; r < 4; ++r) {
            if (r == col)
                continue;
            const double factor = a[r][col];
            if (factor == 0.0)
                continue;
            for (int c = 0; c < 8; ++c)
                a[r][c] -= factor * a[col][c];
        }
    }
    out = Mat4{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float v = static_cast<float>(a[r][4 + c]);
            if (!std::isfinite(v))
                return false;
            out.m[c * 4 + r] = v;
        }
    }
    return true;
}

Mat4 Mat4::Inverse() const
{
    Mat4 out;
    if (!Invert(out))
        return Mat4::Identity();
    return out;
}

int32_t Skeleton::FindBone(const std::string &name) const
{
    for (size_t i = 0; i < bones.size(); ++i) {
        if (bones[i].name == name)
            return static_cast<int32_t>(i);
    }
    return -1;
}

bool Skeleton::Validate(std::string *error) const
{
    if (bones.empty()) {
        SetError(error, "skeleton has no bones");
        return false;
    }
    const int n = static_cast<int>(bones.size());
    for (int i = 0; i < n; ++i) {
        const Bone &b = bones[i];
        if (b.name.empty()) {
            SetError(error, "skeleton bone " + std::to_string(i) + " has no name");
            return false;
        }
        if (b.parentIndex < -1 || b.parentIndex >= n || b.parentIndex == i) {
            SetError(error, "skeleton bone '" + b.name + "' has an invalid parent index");
            return false;
        }
    }
    std::vector<int> state(bones.size(), 0);
    std::function<bool(int)> check = [&](int i) -> bool {
        if (state[i] == 2)
            return true;
        if (state[i] == 1) {
            SetError(error, "skeleton hierarchy contains a cycle");
            return false;
        }
        state[i] = 1;
        if (bones[i].parentIndex >= 0 && !check(bones[i].parentIndex))
            return false;
        state[i] = 2;
        return true;
    };
    for (int i = 0; i < n; ++i) {
        if (!check(i))
            return false;
    }
    return true;
}

bool Skeleton::ComputeBindPose(std::string *error)
{
    if (!Validate(error))
        return false;
    const size_t n = bones.size();
    std::vector<int> state(n, 0);
    std::vector<Mat4> world(n);
    std::function<bool(size_t)> resolve = [&](size_t i) -> bool {
        if (state[i] == 2)
            return true;
        if (state[i] == 1) {
            SetError(error, "skeleton hierarchy contains a cycle");
            return false;
        }
        state[i] = 1;
        const Bone &b = bones[i];
        if (!IsFinite(b.localBindPose.translation) || !IsFinite(b.localBindPose.rotation) ||
            !IsFinite(b.localBindPose.scale)) {
            SetError(error, "skeleton bone '" + b.name + "' has a non-finite bind pose");
            return false;
        }
        const Mat4 local = Mat4::FromTransform(b.localBindPose);
        if (b.parentIndex >= 0) {
            if (b.parentIndex >= static_cast<int32_t>(n) || !resolve(static_cast<size_t>(b.parentIndex)))
                return false;
            world[i] = world[static_cast<size_t>(b.parentIndex)] * local;
        } else {
            world[i] = local;
        }
        state[i] = 2;
        return true;
    };
    for (size_t i = 0; i < n; ++i) {
        if (!resolve(i))
            return false;
    }
    for (size_t i = 0; i < n; ++i) {
        Mat4 inv;
        if (!world[i].Invert(inv)) {
            SetError(error, "skeleton bone '" + bones[i].name + "' bind matrix is singular");
            return false;
        }
        bones[i].inverseBindPose = inv;
    }
    return true;
}

bool Skeleton::EvaluateWorld(const std::vector<Transform> &localPose, std::vector<Mat4> &worldOut,
                             std::string *error) const
{
    const size_t n = bones.size();
    if (localPose.size() != n) {
        SetError(error, "local pose bone count does not match skeleton");
        return false;
    }
    worldOut.assign(n, Mat4::Identity());
    std::vector<int> state(n, 0);
    std::function<bool(size_t)> resolve = [&](size_t i) -> bool {
        if (state[i] == 2)
            return true;
        if (state[i] == 1) {
            SetError(error, "skeleton hierarchy contains a cycle");
            return false;
        }
        state[i] = 1;
        const Transform &t = localPose[i];
        if (!IsFinite(t.translation) || !IsFinite(t.rotation) || !IsFinite(t.scale)) {
            SetError(error, "non-finite local transform on bone '" + bones[i].name + "'");
            return false;
        }
        const Mat4 local = Mat4::FromTRS(t.translation, t.rotation, t.scale);
        if (bones[i].parentIndex >= 0) {
            if (bones[i].parentIndex >= static_cast<int32_t>(n) ||
                !resolve(static_cast<size_t>(bones[i].parentIndex)))
                return false;
            worldOut[i] = worldOut[static_cast<size_t>(bones[i].parentIndex)] * local;
        } else {
            worldOut[i] = local;
        }
        const Vec3 wp = worldOut[i].GetTranslation();
        if (!IsFinite(wp)) {
            SetError(error, "non-finite world transform on bone '" + bones[i].name + "'");
            return false;
        }
        state[i] = 2;
        return true;
    };
    for (size_t i = 0; i < n; ++i) {
        if (!resolve(i))
            return false;
    }
    return true;
}

bool Skeleton::EvaluatePalette(const std::vector<Transform> &localPose, std::vector<Mat4> &worldOut,
                               std::vector<Mat4> &skinningOut, std::string *error) const
{
    if (!EvaluateWorld(localPose, worldOut, error))
        return false;
    if (worldOut.size() != bones.size()) {
        SetError(error, "world matrix count does not match skeleton");
        return false;
    }
    skinningOut.resize(bones.size());
    for (size_t i = 0; i < bones.size(); ++i)
        skinningOut[i] = worldOut[i] * bones[i].inverseBindPose;
    return true;
}

bool AnimationClip::Sample(const Skeleton &skeleton, float time, std::vector<Transform> &localOut,
                           std::string *error) const
{
    const size_t n = skeleton.bones.size();
    localOut.resize(n);
    for (size_t i = 0; i < n; ++i)
        localOut[i] = skeleton.bones[i].localBindPose;

    float effectiveDuration = duration;
    if (effectiveDuration <= 0.0f) {
        for (const BoneTrack &track : tracks) {
            for (const TranslationKey &k : track.translation) effectiveDuration = std::max(effectiveDuration, k.time);
            for (const RotationKey &k : track.rotation) effectiveDuration = std::max(effectiveDuration, k.time);
            for (const ScaleKey &k : track.scale) effectiveDuration = std::max(effectiveDuration, k.time);
        }
    }
    if (!std::isfinite(time)) {
        SetError(error, "animation sample time is not finite");
        return false;
    }
    float t = time;
    if (loop && effectiveDuration > 0.0f) {
        t = std::fmod(time, effectiveDuration);
        if (t < 0.0f)
            t += effectiveDuration;
    } else {
        t = std::max(0.0f, std::min(time, effectiveDuration));
    }

    auto sampleVec3 = [t](const std::vector<TranslationKey> &keys, Vec3 fallback) -> Vec3 {
        if (keys.empty())
            return fallback;
        if (t <= keys.front().time)
            return keys.front().value;
        if (t >= keys.back().time)
            return keys.back().value;
        for (size_t i = 1; i < keys.size(); ++i) {
            if (t <= keys[i].time) {
                const float span = keys[i].time - keys[i - 1].time;
                const float a = span > 1.0e-8f ? (t - keys[i - 1].time) / span : 0.0f;
                return {keys[i - 1].value.x + (keys[i].value.x - keys[i - 1].value.x) * a,
                        keys[i - 1].value.y + (keys[i].value.y - keys[i - 1].value.y) * a,
                        keys[i - 1].value.z + (keys[i].value.z - keys[i - 1].value.z) * a};
            }
        }
        return keys.back().value;
    };
    auto sampleScale = [t](const std::vector<ScaleKey> &keys, Vec3 fallback) -> Vec3 {
        if (keys.empty())
            return fallback;
        if (t <= keys.front().time)
            return keys.front().value;
        if (t >= keys.back().time)
            return keys.back().value;
        for (size_t i = 1; i < keys.size(); ++i) {
            if (t <= keys[i].time) {
                const float span = keys[i].time - keys[i - 1].time;
                const float a = span > 1.0e-8f ? (t - keys[i - 1].time) / span : 0.0f;
                return {keys[i - 1].value.x + (keys[i].value.x - keys[i - 1].value.x) * a,
                        keys[i - 1].value.y + (keys[i].value.y - keys[i - 1].value.y) * a,
                        keys[i - 1].value.z + (keys[i].value.z - keys[i - 1].value.z) * a};
            }
        }
        return keys.back().value;
    };
    auto sampleQuat = [t](const std::vector<RotationKey> &keys, Quat fallback) -> Quat {
        if (keys.empty())
            return fallback;
        if (t <= keys.front().time)
            return keys.front().value;
        if (t >= keys.back().time)
            return keys.back().value;
        for (size_t i = 1; i < keys.size(); ++i) {
            if (t <= keys[i].time) {
                const float span = keys[i].time - keys[i - 1].time;
                const float a = span > 1.0e-8f ? (t - keys[i - 1].time) / span : 0.0f;
                return Slerp(keys[i - 1].value, keys[i].value, a);
            }
        }
        return keys.back().value;
    };

    for (const BoneTrack &track : tracks) {
        if (track.boneIndex < 0 || static_cast<size_t>(track.boneIndex) >= n) {
            SetError(error, "animation track references invalid bone index " + std::to_string(track.boneIndex));
            return false;
        }
        Transform &dst = localOut[static_cast<size_t>(track.boneIndex)];
        const Transform &bind = skeleton.bones[static_cast<size_t>(track.boneIndex)].localBindPose;
        if (!track.translation.empty())
            dst.translation = sampleVec3(track.translation, bind.translation);
        if (!track.rotation.empty())
            dst.rotation = NormalizeQuat(sampleQuat(track.rotation, bind.rotation));
        if (!track.scale.empty())
            dst.scale = sampleScale(track.scale, bind.scale);
    }
    return true;
}

Skeleton MakeHumanoidSkeleton()
{
    Skeleton s;
    auto add = [&](const char *name, int32_t parent, Vec3 localTranslation) {
        Bone b;
        b.name = name;
        b.parentIndex = parent;
        b.localBindPose.translation = localTranslation;
        b.localBindPose.rotation = Quat{};
        b.localBindPose.scale = {1.0f, 1.0f, 1.0f};
        s.bones.push_back(b);
    };
    add("pelvis", -1, {0.0f, 0.95f, 0.0f});
    add("spine", 0, {0.0f, 0.25f, 0.0f});
    add("head", 1, {0.0f, 0.45f, 0.0f});
    add("upper_arm_l", 1, {-0.20f, 0.18f, 0.0f});
    add("lower_arm_l", 3, {0.0f, -0.28f, 0.0f});
    add("upper_arm_r", 1, {0.20f, 0.18f, 0.0f});
    add("lower_arm_r", 5, {0.0f, -0.28f, 0.0f});
    add("upper_leg_l", 0, {-0.11f, -0.05f, 0.0f});
    add("lower_leg_l", 7, {0.0f, -0.42f, 0.0f});
    add("upper_leg_r", 0, {0.11f, -0.05f, 0.0f});
    add("lower_leg_r", 9, {0.0f, -0.42f, 0.0f});
    std::string error;
    s.ComputeBindPose(&error);
    return s;
}

} // namespace anim
} // namespace openck
