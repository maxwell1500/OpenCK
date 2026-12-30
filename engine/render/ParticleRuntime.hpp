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

// Authored NIF particle emitter descriptor (presence/profile derived from NiParticleSystem
// blocks and node names; position is model-local engine space).
struct NifParticleEmitter {
    Vec3 position{}; // engine space, model-local
    int style = 0;   // 0 fire/ember, 1 smoke/steam, 2 sparks/dust
    float scale = 1.0f;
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
    float colorStartR = 1.0f, colorStartG = 0.55f, colorStartB = 0.18f, colorStartA = 0.95f;
    float colorEndR = 0.25f, colorEndG = 0.22f, colorEndB = 0.20f, colorEndA = 0.0f;
    int maxParticles = 48;
    float duration = 0.0f; // 0 = infinite
};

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
            if (em.desc.duration > 0.0f && em.age > em.desc.duration)
                continue;
            const int activeForEmitter = CountEmitter(em.id);
            const int allowed = std::max(0, std::min(em.desc.maxParticles, int(mPoolCap) - int(mParticles.size())));
            if (allowed <= 0)
                continue;
            em.accumulator += std::max(0.0f, em.desc.spawnRate) * dt;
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
                p.velocity = {Lerp(em.desc.velocityMin.x, em.desc.velocityMax.x, Rand01()),
                              Lerp(em.desc.velocityMin.y, em.desc.velocityMax.y, Rand01()),
                              Lerp(em.desc.velocityMin.z, em.desc.velocityMax.z, Rand01())};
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
