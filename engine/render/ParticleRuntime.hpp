// OpenCK Phase 3: deterministic in-world NIF particle emitter runtime (zero Qt, header-only
// so GameWorld, GlRenderer and unit tests share the same simulation).
#pragma once

#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace openck {

struct NifParticleFloatKey {
    float time = 0.0f;
    float value = 0.0f;
    float inTan = 0.0f;  // backward tangent (NiQuadraticKey backward)
    float outTan = 0.0f; // forward tangent (NiQuadraticKey forward)
};

// Authored NIF particle emitter descriptor. Legacy NiPSysBox/Sphere/CylinderEmitter parameters
// and NiPSysGravityModifier / NiPSysEmitterCtlr timing are filled from parsed block payloads
// (hasAuthoredParams); position/scale come from the resolved node world transform in engine space.
struct NifParticleEmitter {
    Vec3 position{}; // engine space, model-local
    int style = 0;   // 0 fire/ember, 1 smoke/steam, 2 sparks/dust (palette hint)
    float scale = 1.0f;
    bool hasAuthoredParams = false;
    int shape = 0; // 0 point, 1 box, 2 sphere, 3 cylinder
    float speed = 0.0f;
    float speedVar = 0.0f;
    float declination = 0.0f;
    float declinationVar = 0.0f;
    float planarAngle = 0.0f;
    float planarAngleVar = 0.0f;
    float minLife = 1.0f;
    float maxLife = 1.0f;
    float initialRadius = 0.0f;
    float radiusVar = 0.0f;
    float boxSize[3] = {0.0f, 0.0f, 0.0f}; // authored NIF units (game X/Y/Z extents)
    float sphereRadius = 0.0f;
    float cylinderRadius = 0.0f;
    float cylinderHeight = 0.0f;
    float gravityStrength = 0.0f;
    Vec3 gravityDir{0.0f, 0.0f, -1.0f}; // NIF game space (Z up)
    float controllerStart = 0.0f;      // seconds
    float controllerStop = 0.0f;       // seconds (stop > start -> finite emission window)
    // Animated birth rate (NiPSysEmitterCtlr NiFloatInterpolator/NiFloatData) and emitter speed
    // (NiPSysEmitterSpeedCtlr). Times in controller seconds, speed values in NIF cm/s.
    std::vector<NifParticleFloatKey> birthRateKeys;
    uint32_t birthRateInterp = 0;
    bool hasBirthRateCurve = false;
    std::vector<NifParticleFloatKey> speedKeys;
    uint32_t speedInterp = 0;
    bool hasSpeedCurve = false;
};

struct ParticleEmitterDesc {
    Vec3 position{};
    float spawnRate = 14.0f; // particles per second
    float lifetime = 1.1f;
    float gravityFactor = 0.15f;
    float startSize = 0.28f;
    float endSize = 0.06f;
    Vec3 velocityMin{-0.35f, 0.7f, -0.35f};
    Vec3 velocityMax{0.35f, 1.7f, 0.35f};
    // Authored cone emission (game Z-up declination/planar angle, converted per particle).
    bool useConeEmission = false;
    float speedMin = 0.0f;
    float speedMax = 0.0f;
    float declination = 0.0f;
    float declinationVar = 0.0f;
    float planarAngle = 0.0f;
    float planarAngleVar = 0.0f;
    // Authored emission volume in game local metres (X/Y/Z, Z up).
    int emitShape = 0; // 0 point, 1 box, 2 sphere, 3 cylinder
    Vec3 boxSize{};
    float sphereRadius = 0.0f;
    float cylinderRadius = 0.0f;
    float cylinderHeight = 0.0f;
    float colorStartR = 1.0f, colorStartG = 0.55f, colorStartB = 0.18f, colorStartA = 0.95f;
    float colorEndR = 0.25f, colorEndG = 0.22f, colorEndB = 0.20f, colorEndA = 0.0f;
    int maxParticles = 48;
    float duration = 0.0f; // 0 = infinite emission window
    float startTime = 0.0f; // controller start offset in seconds
    // Keyed controller curves (engine units: birth rate particles/s, speed m/s).
    std::vector<NifParticleFloatKey> birthRateKeys;
    uint32_t birthRateInterp = 0;
    bool hasBirthRateCurve = false;
    std::vector<NifParticleFloatKey> speedKeys;
    uint32_t speedInterp = 0;
    bool hasSpeedCurve = false;
    float speedVariation = 0.0f; // relative speed variation (speedVar / speed)
};

inline float SampleParticleCurve(const std::vector<NifParticleFloatKey> &keys, uint32_t interp, float time,
                                 float fallback)
{
    if (keys.empty())
        return fallback;
    if (time <= keys.front().time)
        return keys.front().value;
    if (time >= keys.back().time)
        return keys.back().value;
    for (size_t i = 1; i < keys.size(); ++i) {
        if (time > keys[i].time)
            continue;
        const NifParticleFloatKey &a = keys[i - 1];
        const NifParticleFloatKey &b = keys[i];
        const float span = b.time - a.time;
        if (span <= 1.0e-6f)
            return b.value;
        const float t = (time - a.time) / span;
        if (interp == 2u) {
            const float t2 = t * t;
            const float t3 = t2 * t;
            const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
            const float h10 = t3 - 2.0f * t2 + t;
            const float h01 = -2.0f * t3 + 3.0f * t2;
            const float h11 = t3 - t2;
            return h00 * a.value + h10 * span * a.outTan + h01 * b.value + h11 * span * b.inTan;
        }
        return a.value + (b.value - a.value) * t;
    }
    return keys.back().value;
}

struct RuntimeParticle {
    Vec3 position{};
    Vec3 velocity{};
    float age = 0.0f;
    float life = 1.0f;
    float size = 0.2f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float gravityFactor = 0.0f;
    int emitterId = 0;
};

inline ParticleEmitterDesc MakeParticleEmitterPreset(const NifParticleEmitter &src)
{
    ParticleEmitterDesc d;
    d.position = src.position;
    const float s = std::isfinite(src.scale) && src.scale > 0.0f ? std::clamp(src.scale, 0.25f, 4.0f) : 1.0f;
    if (src.style == 1) { // smoke / steam: slower, larger, grey-white fading out
        d.spawnRate = 10.0f;
        d.lifetime = 1.8f;
        d.gravityFactor = -0.02f;
        d.startSize = 0.32f * s;
        d.endSize = 0.85f * s;
        d.velocityMin = {-0.25f, 0.35f, -0.25f};
        d.velocityMax = {0.25f, 0.9f, 0.25f};
        d.colorStartR = 0.62f; d.colorStartG = 0.64f; d.colorStartB = 0.68f; d.colorStartA = 0.55f;
        d.colorEndR = 0.38f; d.colorEndG = 0.40f; d.colorEndB = 0.44f; d.colorEndA = 0.0f;
        d.maxParticles = 36;
    } else if (src.style == 2) { // sparks / dust: fast, small, warm
        d.spawnRate = 22.0f;
        d.lifetime = 0.55f;
        d.gravityFactor = 0.55f;
        d.startSize = 0.09f * s;
        d.endSize = 0.03f * s;
        d.velocityMin = {-0.9f, 0.6f, -0.9f};
        d.velocityMax = {0.9f, 2.4f, 0.9f};
        d.colorStartR = 1.0f; d.colorStartG = 0.82f; d.colorStartB = 0.35f; d.colorStartA = 1.0f;
        d.colorEndR = 0.85f; d.colorEndG = 0.25f; d.colorEndB = 0.08f; d.colorEndA = 0.0f;
        d.maxParticles = 56;
    } else { // fire / embers
        d.spawnRate = 16.0f;
        d.lifetime = 0.9f;
        d.gravityFactor = -0.25f; // hot embers rise
        d.startSize = 0.26f * s;
        d.endSize = 0.05f * s;
        d.velocityMin = {-0.25f, 0.8f, -0.25f};
        d.velocityMax = {0.25f, 1.9f, 0.25f};
        d.colorStartR = 1.0f; d.colorStartG = 0.62f; d.colorStartB = 0.18f; d.colorStartA = 0.95f;
        d.colorEndR = 0.55f; d.colorEndG = 0.12f; d.colorEndB = 0.04f; d.colorEndA = 0.0f;
        d.maxParticles = 48;
    }
    if (src.hasAuthoredParams) {
        const float s = std::isfinite(src.scale) && src.scale > 0.0f ? std::clamp(src.scale, 0.25f, 4.0f) : 1.0f;
        // NIF legacy units are centimetres; convert authored speeds/sizes to engine metres.
        d.lifetime = std::max(0.05f, 0.5f * (std::max(0.0f, src.minLife) + std::max(0.0f, src.maxLife)));
        d.useConeEmission = true;
        d.speedMin = std::max(0.0f, (src.speed - std::fabs(src.speedVar)) * 0.01f);
        d.speedMax = std::max(d.speedMin, (src.speed + std::fabs(src.speedVar)) * 0.01f);
        d.declination = src.declination;
        d.declinationVar = std::fabs(src.declinationVar);
        d.planarAngle = src.planarAngle;
        d.planarAngleVar = std::fabs(src.planarAngleVar);
        d.emitShape = src.shape;
        d.boxSize = {std::fabs(src.boxSize[0]) * 0.01f, std::fabs(src.boxSize[1]) * 0.01f,
                     std::fabs(src.boxSize[2]) * 0.01f};
        d.sphereRadius = std::max(0.0f, src.sphereRadius) * 0.01f;
        d.cylinderRadius = std::max(0.0f, src.cylinderRadius) * 0.01f;
        d.cylinderHeight = std::max(0.0f, src.cylinderHeight) * 0.01f;
        d.gravityFactor = std::clamp(src.gravityStrength, -4.0f, 4.0f);
        const float baseSize = std::max(0.02f, (src.initialRadius > 0.0f ? src.initialRadius * 0.01f : 0.12f) * 2.0f *
                                                  s);
        d.startSize = baseSize;
        d.endSize = baseSize * 0.25f;
        if (src.controllerStop > src.controllerStart)
            d.duration = src.controllerStop - src.controllerStart;
        d.startTime = std::max(0.0f, src.controllerStart);
        d.speedVariation = (src.speed > 1.0e-4f) ? std::clamp(src.speedVar / src.speed, 0.0f, 2.0f) : 0.0f;
        if (!src.birthRateKeys.empty() && src.hasBirthRateCurve) {
            d.birthRateKeys = src.birthRateKeys;
            d.birthRateInterp = src.birthRateInterp;
            d.hasBirthRateCurve = true;
            d.spawnRate = SampleParticleCurve(d.birthRateKeys, d.birthRateInterp, d.startTime, d.spawnRate);
        }
        if (!src.speedKeys.empty() && src.hasSpeedCurve) {
            // Authored speed keys are in NIF cm/s; convert values/tangents to engine m/s.
            d.speedKeys = src.speedKeys;
            for (NifParticleFloatKey &k : d.speedKeys) {
                k.value *= 0.01f;
                k.inTan *= 0.01f;
                k.outTan *= 0.01f;
            }
            d.speedInterp = src.speedInterp;
            d.hasSpeedCurve = true;
        }
    }
    return d;
}

class ParticleRuntime {
public:
    void Clear()
    {
        mEmitters.clear();
        mParticles.clear();
        mRng = 0x1234567u;
    }
    void SetPoolCap(size_t cap) { mPoolCap = cap > 0u ? cap : 1u; }
    size_t PoolCap() const { return mPoolCap; }
    int AddEmitter(const ParticleEmitterDesc &desc)
    {
        EmitterState st;
        st.desc = desc;
        st.id = static_cast<int>(mEmitters.size());
        mEmitters.push_back(st);
        return st.id;
    }
    size_t EmitterCount() const { return mEmitters.size(); }
    const std::vector<RuntimeParticle> &Particles() const { return mParticles; }
    std::vector<RuntimeParticle> &MutableParticles() { return mParticles; }

    void Step(float dt, Vec3 gravity)
    {
        if (!(dt > 0.0f) || !std::isfinite(dt))
            return;
        dt = std::min(dt, 0.1f);
        // Update live particles first so expired ones free pool slots for this tick.
        for (RuntimeParticle &p : mParticles) {
            p.age += dt;
            if (!std::isfinite(p.age) || p.age >= p.life) {
                p.age = p.life; // marked dead; culled below
                continue;
            }
            p.velocity.x += gravity.x * p.gravityFactor * dt;
            p.velocity.y += gravity.y * p.gravityFactor * dt;
            p.velocity.z += gravity.z * p.gravityFactor * dt;
            p.position.x += p.velocity.x * dt;
            p.position.y += p.velocity.y * dt;
            p.position.z += p.velocity.z * dt;
            const float t = std::clamp(p.age / std::max(p.life, 1e-4f), 0.0f, 1.0f);
            p.size = std::max(0.005f, p.size); // overwritten by per-emitter interpolation below
            (void)t;
        }
        mParticles.erase(std::remove_if(mParticles.begin(), mParticles.end(),
                                        [](const RuntimeParticle &p) { return p.age >= p.life; }),
                         mParticles.end());
        // Emit new particles.
        for (EmitterState &em : mEmitters) {
            em.age += dt;
            if (em.age < em.desc.startTime)
                continue;
            if (em.desc.duration > 0.0f && em.age > em.desc.startTime + em.desc.duration)
                continue;
            const int activeForEmitter = CountEmitter(em.id);
            const int allowed = std::max(0, std::min(em.desc.maxParticles, int(mPoolCap) - int(mParticles.size())));
            if (allowed <= 0)
                continue;
            const float spawnRate = em.desc.hasBirthRateCurve
                                        ? SampleParticleCurve(em.desc.birthRateKeys, em.desc.birthRateInterp, em.age,
                                                              em.desc.spawnRate)
                                        : em.desc.spawnRate;
            em.accumulator += std::max(0.0f, spawnRate) * dt;
            int burst = static_cast<int>(em.accumulator);
            em.accumulator -= float(burst);
            burst = std::min(burst, std::max(0, std::min(allowed, em.desc.maxParticles - activeForEmitter)));
            for (int i = 0; i < burst && mParticles.size() < mPoolCap; ++i) {
                RuntimeParticle p;
                p.emitterId = em.id;
                p.gravityFactor = em.desc.gravityFactor;
                p.life = std::max(0.05f, em.desc.lifetime * (0.75f + 0.5f * Rand01()));
                p.age = 0.0f;
                p.position = em.desc.position;
                if (em.desc.emitShape == 1) {
                    const Vec3 off{(Rand01() * 2.0f - 1.0f) * em.desc.boxSize.x * 0.5f,
                                   (Rand01() * 2.0f - 1.0f) * em.desc.boxSize.y * 0.5f,
                                   (Rand01() * 2.0f - 1.0f) * em.desc.boxSize.z * 0.5f};
                    p.position.x += off.x;
                    p.position.y += off.z;
                    p.position.z -= off.y;
                } else if (em.desc.emitShape == 2 && em.desc.sphereRadius > 0.0f) {
                    const float z = Rand01() * 2.0f - 1.0f;
                    const float a = Rand01() * 6.2831853f;
                    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
                    const float rr = em.desc.sphereRadius * std::cbrt(Rand01());
                    const Vec3 off{rr * r * std::cos(a), rr * r * std::sin(a), rr * z};
                    p.position.x += off.x;
                    p.position.y += off.z;
                    p.position.z -= off.y;
                } else if (em.desc.emitShape == 3) {
                    const float a = Rand01() * 6.2831853f;
                    const float rr = em.desc.cylinderRadius * std::sqrt(Rand01());
                    const float z = (Rand01() - 0.5f) * em.desc.cylinderHeight;
                    p.position.x += rr * std::cos(a);
                    p.position.y += z;
                    p.position.z -= rr * std::sin(a);
                }
                if (em.desc.useConeEmission) {
                    float speed = Lerp(em.desc.speedMin, em.desc.speedMax, Rand01());
                    if (em.desc.hasSpeedCurve) {
                        const float center = SampleParticleCurve(
                            em.desc.speedKeys, em.desc.speedInterp, em.age, 0.5f * (em.desc.speedMin + em.desc.speedMax));
                        const float variation = em.desc.speedVariation;
                        speed = std::max(0.0f, center * Lerp(1.0f - variation, 1.0f + variation, Rand01()));
                    }
                    const float decl = em.desc.declination + Lerp(-em.desc.declinationVar, em.desc.declinationVar, Rand01());
                    const float planar =
                        em.desc.planarAngle + Lerp(-em.desc.planarAngleVar, em.desc.planarAngleVar, Rand01());
                    // Game Z-up cone around +Z, then Z-up -> engine Y-up {x, z, -y}.
                    const float sx = std::sin(decl) * std::cos(planar);
                    const float sy = std::sin(decl) * std::sin(planar);
                    const float sz = std::cos(decl);
                    p.velocity = {speed * sx, speed * sz, -speed * sy};
                } else {
                    p.velocity = {Lerp(em.desc.velocityMin.x, em.desc.velocityMax.x, Rand01()),
                                  Lerp(em.desc.velocityMin.y, em.desc.velocityMax.y, Rand01()),
                                  Lerp(em.desc.velocityMin.z, em.desc.velocityMax.z, Rand01())};
                }
                p.size = em.desc.startSize;
                p.r = em.desc.colorStartR;
                p.g = em.desc.colorStartG;
                p.b = em.desc.colorStartB;
                p.a = em.desc.colorStartA;
                mParticles.push_back(p);
            }
        }
        // Re-evaluate fade (size/colour) for all live particles.
        for (RuntimeParticle &p : mParticles) {
            const EmitterState *em = FindEmitter(p.emitterId);
            if (em == nullptr)
                continue;
            const float t = std::clamp(p.age / std::max(p.life, 1e-4f), 0.0f, 1.0f);
            p.size = Lerp(em->desc.startSize, em->desc.endSize, t);
            p.r = Lerp(em->desc.colorStartR, em->desc.colorEndR, t);
            p.g = Lerp(em->desc.colorStartG, em->desc.colorEndG, t);
            p.b = Lerp(em->desc.colorStartB, em->desc.colorEndB, t);
            p.a = Lerp(em->desc.colorStartA, em->desc.colorEndA, t);
        }
        // Hard pool cap enforcement even if a caller mutates MutableParticles directly.
        if (mParticles.size() > mPoolCap)
            mParticles.resize(mPoolCap);
    }

private:
    struct EmitterState {
        ParticleEmitterDesc desc{};
        int id = 0;
        float accumulator = 0.0f;
        float age = 0.0f;
    };
    static float Lerp(float a, float b, float t) { return a + (b - a) * t; }
    int CountEmitter(int id) const
    {
        int n = 0;
        for (const RuntimeParticle &p : mParticles)
            if (p.emitterId == id) ++n;
        return n;
    }
    const EmitterState *FindEmitter(int id) const
    {
        for (const EmitterState &em : mEmitters)
            if (em.id == id) return &em;
        return nullptr;
    }
    float Rand01()
    {
        mRng = mRng * 1664525u + 1013904223u;
        return float(mRng >> 8) * (1.0f / 16777216.0f);
    }

    std::vector<EmitterState> mEmitters;
    std::vector<RuntimeParticle> mParticles;
    size_t mPoolCap = 2048;
    uint32_t mRng = 0x1234567u;
};

} // namespace openck
