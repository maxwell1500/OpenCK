#include "audio/AudioEngine.hpp"
#include "audio/FuzXwmDecoder.hpp"
#include "audio/wwise_codebooks_aotuv603.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

// Real Ogg Vorbis decoder (vendored public-domain stb_vorbis).
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_STDIO
#include "../../external/stb_vorbis.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

// Real MP3 decoder (vendored CC0/public-domain minimp3).
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace openck {
namespace {

bool SetError(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr int kSynthSampleRate = 44100;

struct XorShift32 {
    uint32_t state;
    explicit XorShift32(uint32_t seed) : state(seed != 0 ? seed : 0x6D2B79F5u) {}
    uint32_t NextU32()
    {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return x;
    }
    // Uniform float in [-1, 1].
    float NextSigned()
    {
        return (static_cast<float>(NextU32() & 0x00FFFFFFu) / static_cast<float>(0x00800000u)) - 1.0f;
    }
};

std::string LowerAscii(const std::string &s)
{
    std::string out = s;
    for (char &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string NormalizeSfxToken(const std::string &raw)
{
    std::string s = LowerAscii(raw);
    for (char &c : s) {
        if (c == '\\')
            c = '/';
    }
    const size_t slash = s.find_last_of('/');
    if (slash != std::string::npos)
        s = s.substr(slash + 1);

    const char *exts[] = {".wav", ".ogg", ".mp3", ".flac", ".wem", ".xwm", ".fuz"};
    for (const char *ext : exts) {
        const size_t extLen = std::strlen(ext);
        if (s.size() > extLen && s.compare(s.size() - extLen, extLen, ext) == 0) {
            s.resize(s.size() - extLen);
            break;
        }
    }

    for (char &c : s) {
        if (c == '-' || c == ' ')
            c = '_';
    }
    while (!s.empty() && s.front() == '_')
        s.erase(s.begin());
    while (!s.empty() && s.back() == '_')
        s.pop_back();
    return s;
}

std::string StripUnderscores(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c != '_')
            out.push_back(c);
    }
    return out;
}

std::string CanonicalBuiltinSfxId(const std::string &rawId)
{
    const std::string token = NormalizeSfxToken(rawId);
    if (token.empty())
        return {};

    static const char *const kCanonical[] = {
        "footstep",     "blade_swing", "hit_impact", "blaster_fire",
        "reload_click", "door_creak",  "spell_cast", "ui_click",
    };
    const std::string compact = StripUnderscores(token);
    for (const char *id : kCanonical) {
        if (token == id || compact == StripUnderscores(id))
            return id;
    }

    struct AliasEntry {
        const char *alias;
        const char *canonical;
    };
    static const AliasEntry kAliases[] = {
        {"step", "footstep"},         {"steps", "footstep"},        {"footsteps", "footstep"},
        {"walk", "footstep"},         {"walk_step", "footstep"},    {"run_step", "footstep"},
        {"swing", "blade_swing"},     {"sword_swing", "blade_swing"},
        {"melee_swing", "blade_swing"}, {"slash", "blade_swing"},   {"whoosh", "blade_swing"},
        {"hit", "hit_impact"},        {"impact", "hit_impact"},     {"punch", "hit_impact"},
        {"melee_hit", "hit_impact"},  {"strike", "hit_impact"},     {"thud", "hit_impact"},
        {"blaster", "blaster_fire"},  {"laser", "blaster_fire"},    {"plasma", "blaster_fire"},
        {"fire", "blaster_fire"},     {"shot", "blaster_fire"},     {"gunshot", "blaster_fire"},
        {"shoot", "blaster_fire"},    {"pew", "blaster_fire"},
        {"reload", "reload_click"},   {"cock", "reload_click"},     {"chamber", "reload_click"},
        {"clip_in", "reload_click"},  {"mag_load", "reload_click"},
        {"door", "door_creak"},       {"door_open", "door_creak"},  {"door_close", "door_creak"},
        {"creak", "door_creak"},      {"latch", "door_creak"},
        {"spell", "spell_cast"},      {"cast", "spell_cast"},       {"magic", "spell_cast"},
        {"magic_cast", "spell_cast"}, {"fireball", "spell_cast"},   {"heal", "spell_cast"},
        {"ui", "ui_click"},           {"click", "ui_click"},        {"button", "ui_click"},
        {"select", "ui_click"},       {"menu_click", "ui_click"},   {"tick", "ui_click"},
    };
    for (const AliasEntry &entry : kAliases) {
        if (token == entry.alias)
            return entry.canonical;
    }
    return {};
}

void FinalizeSynthClip(const std::vector<float> &buffer, int sampleRate, float targetPeak, PcmClip &out)
{
    out = PcmClip{};
    if (buffer.empty() || sampleRate <= 0)
        return;

    float peak = 0.0f;
    for (float s : buffer) {
        if (std::isfinite(s))
            peak = (std::max)(peak, std::fabs(s));
    }
    // Soft-normalize quiet signals up to targetPeak while preventing clipping on loud ones.
    const float scale = peak > 1.0e-6f ? (targetPeak / peak) : 0.0f;

    out.sampleRate = sampleRate;
    out.channels = 1;
    out.samples.resize(buffer.size());
    for (size_t i = 0; i < buffer.size(); ++i) {
        const float v = std::isfinite(buffer[i]) ? buffer[i] * scale : 0.0f;
        const float clamped = (std::max)(-0.98f, (std::min)(0.98f, v));
        out.samples[i] = static_cast<int16_t>(clamped * 32767.0f);
    }
}

void SynthFootstep(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.14f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0xF00757E1u);
    float lpNoise = 0.0f;
    float phase = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        const float freq = 115.0f * std::exp(-t * 28.0f) + 38.0f;
        phase += kTwoPi * freq / static_cast<float>(kSynthSampleRate);
        const float thud = std::sin(phase) * std::exp(-t * 36.0f);

        const float rawNoise = rng.NextSigned();
        const float alpha = 0.18f + 0.15f * std::exp(-t * 20.0f);
        lpNoise += alpha * (rawNoise - lpNoise);
        const float gritEnv = (t < 0.01f ? t / 0.01f : 1.0f) * std::exp(-t * 24.0f);
        buf[static_cast<size_t>(i)] = thud * 0.85f + lpNoise * gritEnv * 0.55f;
    }
}

void SynthBladeSwing(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.24f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0xB1ADE501u);
    float lp = 0.0f;
    float bpPrev = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(kSamples);
        const float env = std::pow(std::sin(kPi * u), 1.6f);
        // Sweep filter cutoff up then down for a crisp whoosh arc.
        const float cutoff = 0.08f + 0.38f * std::sin(kPi * u);
        const float n = rng.NextSigned();
        lp += cutoff * (n - lp);
        const float hp = n - lp;
        const float band = (lp * (1.0f - u * 0.5f)) + (hp * 0.35f * env);
        bpPrev += 0.3f * (band - bpPrev);
        buf[static_cast<size_t>(i)] = bpPrev * env;
    }
}

void SynthHitImpact(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.22f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0x4171A103u);
    float phase = 0.0f;
    float lp = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        const float freq = 180.0f * std::exp(-t * 24.0f) + 46.0f;
        phase += kTwoPi * freq / static_cast<float>(kSynthSampleRate);
        const float body = std::sin(phase) * std::exp(-t * 18.0f);
        const float click = (t < 0.012f ? (1.0f - t / 0.012f) : 0.0f) *
                            (rng.NextSigned() * 0.8f + std::sin(kTwoPi * 1450.0f * t) * 0.4f);
        lp += 0.25f * (rng.NextSigned() - lp);
        const float crunch = lp * std::exp(-t * 32.0f) * 0.55f;
        buf[static_cast<size_t>(i)] = body * 0.85f + click * 0.7f + crunch;
    }
}

void SynthBlasterFire(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.20f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0xB1A57E12u);
    float phase = 0.0f;
    float subPhase = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        const float freq = 1650.0f * std::exp(-t * 22.0f) + 140.0f;
        phase += kTwoPi * freq / static_cast<float>(kSynthSampleRate);
        subPhase += kTwoPi * (freq * 0.5f) / static_cast<float>(kSynthSampleRate);
        const float chirp = (std::sin(phase) * 0.7f + std::sin(subPhase) * 0.3f) * std::exp(-t * 13.0f);
        const float transient = rng.NextSigned() * std::exp(-t * 110.0f) * 0.65f;
        const float drive = std::tanh((chirp + transient) * 1.4f);
        buf[static_cast<size_t>(i)] = drive;
    }
}

void SynthReloadClick(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.26f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0xAE10AD05u);
    auto snapAt = [&](float t, float offset, float baseFreq, float decay) -> float {
        const float dt = t - offset;
        if (dt < 0.0f)
            return 0.0f;
        const float env = std::exp(-dt * decay);
        const float metallic = std::sin(kTwoPi * baseFreq * dt) * 0.55f +
                               std::sin(kTwoPi * (baseFreq * 1.63f) * dt) * 0.35f +
                               std::sin(kTwoPi * (baseFreq * 2.41f) * dt) * 0.2f;
        const float burr = rng.NextSigned() * std::exp(-dt * (decay * 1.8f)) * 0.5f;
        return (metallic + burr) * env;
    };
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        buf[static_cast<size_t>(i)] = snapAt(t, 0.005f, 1850.0f, 85.0f) * 0.85f +
                                      snapAt(t, 0.115f, 1320.0f, 68.0f) * 1.0f;
    }
}

void SynthDoorCreak(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.55f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0xD00AC3E4u);
    float phase = 0.0f;
    float latchPhase = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        // Modulated stick-slip harmonic groan.
        const float wobble = 1.0f + 0.14f * std::sin(kTwoPi * 7.5f * t) + 0.05f * std::sin(kTwoPi * 23.0f * t);
        const float f0 = (165.0f - 42.0f * t) * wobble;
        phase += kTwoPi * f0 / static_cast<float>(kSynthSampleRate);
        const float creakEnv =
            (t < 0.04f ? t / 0.04f : 1.0f) * (t > 0.36f ? (std::max)(0.0f, 1.0f - (t - 0.36f) / 0.16f) : 1.0f);
        const float grain = 0.65f + 0.35f * std::sin(kTwoPi * 31.0f * t);
        const float groan = (std::sin(phase) * 0.45f + std::sin(phase * 2.02f) * 0.3f +
                             std::sin(phase * 3.11f) * 0.2f + rng.NextSigned() * 0.08f) *
                            creakEnv * grain;
        // Wooden latch thud near the end.
        float latch = 0.0f;
        const float lt = t - 0.44f;
        if (lt >= 0.0f) {
            latchPhase += kTwoPi * (140.0f * std::exp(-lt * 30.0f) + 52.0f) / static_cast<float>(kSynthSampleRate);
            latch = (std::sin(latchPhase) * 0.9f + rng.NextSigned() * 0.35f * std::exp(-lt * 80.0f)) *
                    std::exp(-lt * 28.0f);
        }
        buf[static_cast<size_t>(i)] = groan * 0.72f + latch * 0.85f;
    }
}

void SynthSpellCast(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.60f);
    buf.assign(kSamples, 0.0f);
    XorShift32 rng(0x59E11CA5u);
    static const float kChordHz[4] = {329.63f, 440.0f, 554.37f, 659.25f}; // A major shimmer arpeggio
    static const float kOnset[4] = {0.00f, 0.06f, 0.12f, 0.18f};
    float lpAir = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        float tone = 0.0f;
        for (int v = 0; v < 4; ++v) {
            const float dt = t - kOnset[v];
            if (dt < 0.0f)
                continue;
            const float env = (dt < 0.05f ? dt / 0.05f : 1.0f) * std::exp(-dt * 4.8f);
            const float vib = 1.0f + 0.008f * std::sin(kTwoPi * (5.5f + static_cast<float>(v) * 0.6f) * dt);
            const float f = kChordHz[v] * vib;
            tone += (std::sin(kTwoPi * f * dt) * 0.65f + std::sin(kTwoPi * f * 2.0f * dt) * 0.25f) * env;
        }
        const float u = static_cast<float>(i) / static_cast<float>(kSamples);
        const float airEnv = std::pow(std::sin(kPi * u), 1.3f) * std::exp(-u * 1.4f);
        const float n = rng.NextSigned();
        lpAir += (0.06f + 0.20f * u) * (n - lpAir);
        const float air = (n - lpAir) * airEnv * 0.28f;
        buf[static_cast<size_t>(i)] = tone * 0.35f + air;
    }
}

void SynthUiClick(std::vector<float> &buf)
{
    constexpr int kSamples = static_cast<int>(kSynthSampleRate * 0.045f);
    buf.assign(kSamples, 0.0f);
    for (int i = 0; i < kSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSynthSampleRate);
        const float attack = t < 0.002f ? t / 0.002f : 1.0f;
        const float env = attack * std::exp(-t * 145.0f);
        buf[static_cast<size_t>(i)] =
            (std::sin(kTwoPi * 2100.0f * t) * 0.72f + std::sin(kTwoPi * 4200.0f * t) * 0.28f) * env;
    }
}



uint16_t LeU16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

bool AudioDisabledByEnv()
{
#if defined(_WIN32)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "OPENCK_AUDIO_DISABLE") == 0 && value != nullptr) {
        const bool set = value[0] != '\0';
        std::free(value);
        return set;
    }
    return false;
#else
    const char *value = std::getenv("OPENCK_AUDIO_DISABLE");
    return value != nullptr && value[0] != '\0';
#endif
}

// Minimal OpenAL 1.1 ABI (avoiding any SDK header dependency; loaded dynamically at runtime).
using ALboolean = char;
using ALchar = char;
using ALbyte = signed char;
using ALubyte = unsigned char;
using ALshort = short;
using ALushort = unsigned short;
using ALint = int;
using ALuint = unsigned int;
using ALsizei = int;
using ALenum = int;
using ALfloat = float;
using ALdouble = double;
using ALCboolean = char;
using ALCchar = char;
using ALCint = int;
using ALCenum = int;
struct ALCdevice_struct;
struct ALCcontext_struct;
using ALCdevice = ALCdevice_struct;
using ALCcontext = ALCcontext_struct;

constexpr ALenum AL_NO_ERROR = 0;
constexpr ALenum AL_FORMAT_MONO16 = 0x1101;
constexpr ALenum AL_FORMAT_STEREO16 = 0x1103;
constexpr ALenum AL_POSITION = 0x1004;
constexpr ALenum AL_LOOPING = 0x1007;
constexpr ALenum AL_BUFFER = 0x1009;
constexpr ALenum AL_GAIN = 0x100A;
constexpr ALenum AL_ORIENTATION = 0x100F;
constexpr ALenum AL_SOURCE_RELATIVE = 0x0202;
// OpenAL EFX constants (efx.h) used for cell reverb and direct low-pass filtering.
constexpr ALenum AL_DIRECT_FILTER = 0x20005;
constexpr ALenum AL_AUXILIARY_SEND_FILTER = 0x20006;
constexpr ALenum AL_EFFECT_TYPE = 0x8001;
constexpr ALenum AL_EFFECT_REVERB = 0x0001;
constexpr ALenum AL_REVERB_DENSITY = 0x0001;
constexpr ALenum AL_REVERB_DIFFUSION = 0x0002;
constexpr ALenum AL_REVERB_GAIN = 0x0003;
constexpr ALenum AL_REVERB_GAINHF = 0x0004;
constexpr ALenum AL_REVERB_DECAY_TIME = 0x0005;
constexpr ALenum AL_REVERB_DECAY_HFRATIO = 0x0006;
constexpr ALenum AL_REVERB_REFLECTIONS_GAIN = 0x0007;
constexpr ALenum AL_REVERB_REFLECTIONS_DELAY = 0x0008;
constexpr ALenum AL_REVERB_LATE_REVERB_GAIN = 0x0009;
constexpr ALenum AL_REVERB_LATE_REVERB_DELAY = 0x000A;
constexpr ALenum AL_REVERB_AIR_ABSORPTION_GAINHF = 0x000B;
constexpr ALenum AL_REVERB_ROOM_ROLLOFF_FACTOR = 0x000C;
constexpr ALenum AL_EFFECTSLOT_EFFECT = 0x0001;
constexpr ALenum AL_FILTER_TYPE = 0x8001;
constexpr ALenum AL_FILTER_NULL = 0x0000;
constexpr ALenum AL_FILTER_LOWPASS = 0x0001;
constexpr ALenum AL_LOWPASS_GAIN = 0x0001;
constexpr ALenum AL_LOWPASS_GAINHF = 0x0002;
constexpr ALenum AL_BUFFERS_PROCESSED = 0x1016;
constexpr ALenum AL_SOURCE_STATE = 0x1010;
constexpr ALenum AL_PLAYING = 0x1012;

#if defined(_WIN32)
#define OAL_APIENTRY __cdecl
#else
#define OAL_APIENTRY
#endif

struct OpenALApi {
#if defined(_WIN32)
    HMODULE module = nullptr;
#else
    void *module = nullptr;
#endif
    std::string loadedName;

    ALCdevice *(OAL_APIENTRY *alcOpenDevice)(const ALCchar *) = nullptr;
    ALCboolean (OAL_APIENTRY *alcCloseDevice)(ALCdevice *) = nullptr;
    ALCcontext *(OAL_APIENTRY *alcCreateContext)(ALCdevice *, const ALCint *) = nullptr;
    ALCboolean (OAL_APIENTRY *alcMakeContextCurrent)(ALCcontext *) = nullptr;
    void (OAL_APIENTRY *alcDestroyContext)(ALCcontext *) = nullptr;
    ALenum (OAL_APIENTRY *alGetError)(void) = nullptr;
    void (OAL_APIENTRY *alGenSources)(ALsizei, ALuint *) = nullptr;
    void (OAL_APIENTRY *alDeleteSources)(ALsizei, const ALuint *) = nullptr;
    void (OAL_APIENTRY *alSourcei)(ALuint, ALenum, ALint) = nullptr;
    void (OAL_APIENTRY *alSourcef)(ALuint, ALenum, ALfloat) = nullptr;
    void (OAL_APIENTRY *alSource3f)(ALuint, ALenum, ALfloat, ALfloat, ALfloat) = nullptr;
    void (OAL_APIENTRY *alSourcePlay)(ALuint) = nullptr;
    void (OAL_APIENTRY *alSourceStop)(ALuint) = nullptr;
    void (OAL_APIENTRY *alGenBuffers)(ALsizei, ALuint *) = nullptr;
    void (OAL_APIENTRY *alDeleteBuffers)(ALsizei, const ALuint *) = nullptr;
    void (OAL_APIENTRY *alBufferData)(ALuint, ALenum, const void *, ALsizei, ALint) = nullptr;
    void (OAL_APIENTRY *alListener3f)(ALenum, ALfloat, ALfloat, ALfloat) = nullptr;
    void (OAL_APIENTRY *alListenerfv)(ALenum, const ALfloat *) = nullptr;
    // Extension lookup entry points (EFX functions are resolved through alGetProcAddress on
    // OpenAL32.dll builds that do not export them directly).
    void *(OAL_APIENTRY *alGetProcAddress)(const ALchar *) = nullptr;
    ALCboolean (OAL_APIENTRY *alcIsExtensionPresent)(ALCdevice *, const ALCchar *) = nullptr;
    // Optional EFX / streaming queue entry points (may be null on a bare OpenAL build).
    void (OAL_APIENTRY *alGenFilters)(ALsizei, ALuint *) = nullptr;
    void (OAL_APIENTRY *alDeleteFilters)(ALsizei, const ALuint *) = nullptr;
    void (OAL_APIENTRY *alFilteri)(ALuint, ALenum, ALint) = nullptr;
    void (OAL_APIENTRY *alFilterf)(ALuint, ALenum, ALfloat) = nullptr;
    void (OAL_APIENTRY *alSource3i)(ALuint, ALenum, ALint, ALint, ALint) = nullptr;
    void (OAL_APIENTRY *alGenEffects)(ALsizei, ALuint *) = nullptr;
    void (OAL_APIENTRY *alDeleteEffects)(ALsizei, const ALuint *) = nullptr;
    void (OAL_APIENTRY *alEffecti)(ALuint, ALenum, ALint) = nullptr;
    void (OAL_APIENTRY *alEffectf)(ALuint, ALenum, ALfloat) = nullptr;
    void (OAL_APIENTRY *alGenAuxiliaryEffectSlots)(ALsizei, ALuint *) = nullptr;
    void (OAL_APIENTRY *alDeleteAuxiliaryEffectSlots)(ALsizei, const ALuint *) = nullptr;
    void (OAL_APIENTRY *alAuxiliaryEffectSloti)(ALuint, ALenum, ALint) = nullptr;
    void (OAL_APIENTRY *alSourceQueueBuffers)(ALuint, ALsizei, const ALuint *) = nullptr;
    void (OAL_APIENTRY *alSourceUnqueueBuffers)(ALuint, ALsizei, ALuint *) = nullptr;
    void (OAL_APIENTRY *alGetSourcei)(ALuint, ALenum, ALint *) = nullptr;
    bool efxSupported = false;

    bool Load(std::string &error)
    {
        Unload();
#if defined(_WIN32)
        const wchar_t *candidates[] = {L"soft_oal.dll", L"OpenAL32.dll", L"OpenAL.dll"};
        for (const wchar_t *name : candidates) {
            module = LoadLibraryW(name);
            if (module != nullptr) {
                const size_t len = wcslen(name);
                loadedName.resize(len);
                for (size_t i = 0; i < len; ++i)
                    loadedName[i] = static_cast<char>(name[i] & 0x7f);
                break;
            }
        }
        if (module == nullptr) {
            error = "OpenAL DLL not available (tried soft_oal.dll, OpenAL32.dll, OpenAL.dll)";
            return false;
        }
#define OAL_LOAD_WIN(fn)                                                                                               \
    fn = reinterpret_cast<decltype(fn)>(GetProcAddress(module, #fn));                                                  \
    if (fn == nullptr) {                                                                                               \
        error = "OpenAL library is missing symbol " #fn;                                                               \
        Unload();                                                                                                      \
        return false;                                                                                                  \
    }
#else
        const char *candidates[] = {"libopenal.so.1", "libopenal.so"};
        for (const char *name : candidates) {
            module = dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (module != nullptr) {
                loadedName = name;
                break;
            }
        }
        if (module == nullptr) {
            error = "OpenAL library not available (tried libopenal.so.1)";
            return false;
        }
#define OAL_LOAD_WIN(fn)                                                                                               \
    fn = reinterpret_cast<decltype(fn)>(dlsym(module, #fn));                                                           \
    if (fn == nullptr) {                                                                                               \
        error = "OpenAL library is missing symbol " #fn;                                                               \
        Unload();                                                                                                      \
        return false;                                                                                                  \
    }
#endif
        OAL_LOAD_WIN(alcOpenDevice)
        OAL_LOAD_WIN(alcCloseDevice)
        OAL_LOAD_WIN(alcCreateContext)
        OAL_LOAD_WIN(alcMakeContextCurrent)
        OAL_LOAD_WIN(alcDestroyContext)
        OAL_LOAD_WIN(alGetError)
        OAL_LOAD_WIN(alGenSources)
        OAL_LOAD_WIN(alDeleteSources)
        OAL_LOAD_WIN(alSourcei)
        OAL_LOAD_WIN(alSourcef)
        OAL_LOAD_WIN(alSource3f)
        OAL_LOAD_WIN(alSourcePlay)
        OAL_LOAD_WIN(alSourceStop)
        OAL_LOAD_WIN(alGenBuffers)
        OAL_LOAD_WIN(alDeleteBuffers)
        OAL_LOAD_WIN(alBufferData)
        OAL_LOAD_WIN(alListener3f)
        OAL_LOAD_WIN(alListenerfv)
        OAL_LOAD_WIN(alGetProcAddress)
        OAL_LOAD_WIN(alcIsExtensionPresent)
#undef OAL_LOAD_WIN
        // Optional EFX + queued-buffer entry points: missing symbols degrade gracefully.
#if defined(_WIN32)
#define OAL_LOAD_OPT(fn) fn = reinterpret_cast<decltype(fn)>(GetProcAddress(module, #fn))
#else
#define OAL_LOAD_OPT(fn) fn = reinterpret_cast<decltype(fn)>(dlsym(module, #fn))
#endif
        OAL_LOAD_OPT(alGenFilters);
        OAL_LOAD_OPT(alDeleteFilters);
        OAL_LOAD_OPT(alFilteri);
        OAL_LOAD_OPT(alFilterf);
        OAL_LOAD_OPT(alSource3i);
        OAL_LOAD_OPT(alGenEffects);
        OAL_LOAD_OPT(alDeleteEffects);
        OAL_LOAD_OPT(alEffecti);
        OAL_LOAD_OPT(alEffectf);
        OAL_LOAD_OPT(alGenAuxiliaryEffectSlots);
        OAL_LOAD_OPT(alDeleteAuxiliaryEffectSlots);
        OAL_LOAD_OPT(alAuxiliaryEffectSloti);
        OAL_LOAD_OPT(alSourceQueueBuffers);
        OAL_LOAD_OPT(alSourceUnqueueBuffers);
        OAL_LOAD_OPT(alGetSourcei);
#undef OAL_LOAD_OPT
        efxSupported = alGenFilters != nullptr && alDeleteFilters != nullptr && alFilteri != nullptr &&
                       alFilterf != nullptr && alSource3i != nullptr && alGenEffects != nullptr &&
                       alDeleteEffects != nullptr && alEffecti != nullptr && alEffectf != nullptr &&
                       alGenAuxiliaryEffectSlots != nullptr && alDeleteAuxiliaryEffectSlots != nullptr &&
                       alAuxiliaryEffectSloti != nullptr;
        return true;
    }

    void ResolveEfx(ALCdevice *device)
    {
        if (efxSupported || alGetProcAddress == nullptr)
            return;
        if (device != nullptr && alcIsExtensionPresent != nullptr &&
            alcIsExtensionPresent(device, "ALC_EXT_EFX") == 0)
            return;
#define OAL_RESOLVE_EFX(fn)                                                                                            \
    if (fn == nullptr)                                                                                                 \
        fn = reinterpret_cast<decltype(fn)>(alGetProcAddress(#fn));
        OAL_RESOLVE_EFX(alGenFilters)
        OAL_RESOLVE_EFX(alDeleteFilters)
        OAL_RESOLVE_EFX(alFilteri)
        OAL_RESOLVE_EFX(alFilterf)
        OAL_RESOLVE_EFX(alSource3i)
        OAL_RESOLVE_EFX(alGenEffects)
        OAL_RESOLVE_EFX(alDeleteEffects)
        OAL_RESOLVE_EFX(alEffecti)
        OAL_RESOLVE_EFX(alEffectf)
        OAL_RESOLVE_EFX(alGenAuxiliaryEffectSlots)
        OAL_RESOLVE_EFX(alDeleteAuxiliaryEffectSlots)
        OAL_RESOLVE_EFX(alAuxiliaryEffectSloti)
#undef OAL_RESOLVE_EFX
        efxSupported = alGenFilters != nullptr && alDeleteFilters != nullptr && alFilteri != nullptr &&
                       alFilterf != nullptr && alSource3i != nullptr && alGenEffects != nullptr &&
                       alDeleteEffects != nullptr && alEffecti != nullptr && alEffectf != nullptr &&
                       alGenAuxiliaryEffectSlots != nullptr && alDeleteAuxiliaryEffectSlots != nullptr &&
                       alAuxiliaryEffectSloti != nullptr;
    }

    void Unload()
    {
#if defined(_WIN32)
        if (module != nullptr) {
            FreeLibrary(module);
            module = nullptr;
        }
#else
        if (module != nullptr) {
            dlclose(module);
            module = nullptr;
        }
#endif
        alcOpenDevice = nullptr;
        alcCloseDevice = nullptr;
        alcCreateContext = nullptr;
        alcMakeContextCurrent = nullptr;
        alcDestroyContext = nullptr;
        alGetError = nullptr;
        alGenSources = nullptr;
        alDeleteSources = nullptr;
        alSourcei = nullptr;
        alSourcef = nullptr;
        alSource3f = nullptr;
        alSourcePlay = nullptr;
        alSourceStop = nullptr;
        alGenBuffers = nullptr;
        alDeleteBuffers = nullptr;
        alBufferData = nullptr;
        alListener3f = nullptr;
        alListenerfv = nullptr;
        alGetProcAddress = nullptr;
        alcIsExtensionPresent = nullptr;
        alGenFilters = nullptr;
        alDeleteFilters = nullptr;
        alFilteri = nullptr;
        alFilterf = nullptr;
        alSource3i = nullptr;
        alGenEffects = nullptr;
        alDeleteEffects = nullptr;
        alEffecti = nullptr;
        alEffectf = nullptr;
        alGenAuxiliaryEffectSlots = nullptr;
        alDeleteAuxiliaryEffectSlots = nullptr;
        alAuxiliaryEffectSloti = nullptr;
        alSourceQueueBuffers = nullptr;
        alSourceUnqueueBuffers = nullptr;
        alGetSourcei = nullptr;
        efxSupported = false;
        loadedName.clear();
    }
};

} // namespace

bool DecodeWav(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    if (data == nullptr || size < 12 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
        return SetError(&error, "not a RIFF/WAVE file");
    bool haveFmt = false;
    int channels = 0, sampleRate = 0, bitsPerSample = 0;
    const uint8_t *pcm = nullptr;
    size_t pcmSize = 0;
    size_t pos = 12;
    while (pos + 8 <= size) {
        const uint32_t chunkSize = LeU32(data + pos + 4);
        const size_t chunkData = pos + 8;
        if (chunkData > size || chunkSize > size - chunkData)
            return SetError(&error, "truncated WAV chunk");
        if (std::memcmp(data + pos, "fmt ", 4) == 0) {
            if (chunkSize < 16)
                return SetError(&error, "WAV fmt chunk is too small");
            const uint16_t format = LeU16(data + chunkData);
            channels = LeU16(data + chunkData + 2);
            sampleRate = static_cast<int>(LeU32(data + chunkData + 4));
            bitsPerSample = LeU16(data + chunkData + 14);
            if (format != 1)
                return SetError(&error, "only PCM WAV format is supported");
            if (channels != 1 && channels != 2)
                return SetError(&error, "only mono or stereo WAV is supported");
            if (bitsPerSample != 16)
                return SetError(&error, "only 16-bit PCM WAV is supported");
            if (sampleRate <= 0 || sampleRate > 384000)
                return SetError(&error, "WAV sample rate out of range");
            haveFmt = true;
        } else if (std::memcmp(data + pos, "data", 4) == 0) {
            pcm = data + chunkData;
            pcmSize = chunkSize;
        }
        pos = chunkData + chunkSize + (chunkSize & 1u);
    }
    if (!haveFmt)
        return SetError(&error, "WAV is missing a fmt chunk");
    if (pcm == nullptr || pcmSize == 0)
        return SetError(&error, "WAV has no PCM data chunk");
    const size_t frameBytes = static_cast<size_t>(channels) * 2u;
    if (pcmSize % frameBytes != 0)
        return SetError(&error, "WAV data size is not a whole number of frames");
    const size_t sampleCount = pcmSize / 2u;
    if (sampleCount > size_t(std::numeric_limits<int>::max()))
        return SetError(&error, "WAV sample data is too large");
    out.channels = channels;
    out.sampleRate = sampleRate;
    out.samples.resize(sampleCount);
    for (size_t i = 0; i < sampleCount; ++i) {
        const uint16_t raw = LeU16(pcm + i * 2u);
        int16_t value = 0;
        std::memcpy(&value, &raw, sizeof(value));
        out.samples[i] = value;
    }
    return true;
}

bool DecodeOgg(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    if (data == nullptr || size < 4 || std::memcmp(data, "OggS", 4) != 0)
        return SetError(&error, "not an Ogg stream");
    if (size > size_t(std::numeric_limits<int>::max()))
        return SetError(&error, "Ogg stream is too large");
    int channels = 0;
    int sampleRate = 0;
    short *decoded = nullptr;
    const int frames = stb_vorbis_decode_memory(data, static_cast<int>(size), &channels, &sampleRate, &decoded);
    if (frames <= 0 || decoded == nullptr) {
        if (decoded != nullptr)
            std::free(decoded);
        return SetError(&error, "stb_vorbis failed to decode Ogg stream");
    }
    if (channels < 1 || channels > 2) {
        std::free(decoded);
        return SetError(&error, "only mono or stereo Ogg Vorbis is supported");
    }
    if (sampleRate <= 0) {
        std::free(decoded);
        return SetError(&error, "Ogg stream has an invalid sample rate");
    }
    out.channels = channels;
    out.sampleRate = sampleRate;
    out.samples.assign(decoded, decoded + static_cast<size_t>(frames) * static_cast<size_t>(channels));
    std::free(decoded);
    return true;
}

bool DecodeMp3(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    if (data == nullptr || size < 4)
        return SetError(&error, "not an MP3 stream");
    if (size > 64u * 1024u * 1024u)
        return SetError(&error, "MP3 stream is too large");
    size_t offset = 0;
    if (size >= 10 && std::memcmp(data, "ID3", 3) == 0) {
        const size_t tagSize = (size_t(data[6] & 0x7fu) << 21) | (size_t(data[7] & 0x7fu) << 14) |
                               (size_t(data[8] & 0x7fu) << 7) | size_t(data[9] & 0x7fu);
        offset = 10 + tagSize + ((data[5] & 0x10u) ? 10 : 0);
        if (offset >= size)
            return SetError(&error, "MP3 has no audio after its ID3 tag");
    }
    mp3dec_t decoder;
    mp3dec_init(&decoder);
    std::vector<int16_t> samples;
    int sampleRate = 0;
    int channels = 0;
    const uint8_t *cursor = data + offset;
    size_t remaining = size - offset;
    bool decodedAny = false;
    while (remaining > 0) {
        mp3dec_frame_info_t info{};
        int16_t frame[MINIMP3_MAX_SAMPLES_PER_FRAME];
        const int chunk = static_cast<int>(std::min<size_t>(remaining, 0x7fffffffu));
        const int frameSamples = mp3dec_decode_frame(&decoder, cursor, chunk, frame, &info);
        if (info.frame_bytes <= 0)
            break;
        cursor += info.frame_bytes;
        remaining -= static_cast<size_t>(info.frame_bytes);
        if (frameSamples <= 0)
            continue;
        if (!decodedAny) {
            sampleRate = info.hz;
            channels = info.channels;
            decodedAny = true;
        } else if (info.hz != sampleRate || info.channels != channels) {
            break;
        }
        if (channels > 0)
            samples.insert(samples.end(), frame, frame + size_t(frameSamples) * size_t(channels));
    }
    if (!decodedAny || sampleRate <= 0 || channels <= 0 || samples.empty())
        return SetError(&error, "minimp3 failed to decode MP3 stream");
    out.sampleRate = sampleRate;
    out.channels = channels;
    out.samples = std::move(samples);
    return true;
}

namespace {

class FlacBitReader {
public:
    FlacBitReader(const uint8_t *data, size_t size) : mData(data), mSize(size) {}

    size_t BytePos() const { return mBytePos; }
    bool Ok() const { return mOk; }
    void AlignToByte()
    {
        if (mBitCount > 0) {
            const uint32_t rem = mBitCount & 7u;
            if (rem > 0) {
                mBitCount -= rem;
                mBitBuf &= (mBitCount == 0) ? 0ull : ((1ull << mBitCount) - 1ull);
            }
        }
        while (mBitCount >= 8u && mBytePos > 0) {
            --mBytePos;
            mBitCount -= 8u;
        }
        mBitBuf = 0;
        mBitCount = 0;
    }

    uint64_t ReadBits(uint32_t count)
    {
        if (count == 0)
            return 0;
        if (count > 56u) {
            mOk = false;
            return 0;
        }
        while (mBitCount < count) {
            if (mBytePos >= mSize) {
                mOk = false;
                return 0;
            }
            mBitBuf = (mBitBuf << 8) | uint64_t(mData[mBytePos++]);
            mBitCount += 8u;
        }
        mBitCount -= count;
        const uint64_t out = (mBitBuf >> mBitCount) & ((1ull << count) - 1ull);
        mBitBuf &= (mBitCount == 0) ? 0ull : ((1ull << mBitCount) - 1ull);
        return out;
    }

    int64_t ReadSignedBits(uint32_t count)
    {
        if (count == 0)
            return 0;
        const uint64_t raw = ReadBits(count);
        const uint64_t signBit = 1ull << (count - 1u);
        if ((raw & signBit) != 0)
            return static_cast<int64_t>(raw | (~0ull << count));
        return static_cast<int64_t>(raw);
    }

    uint32_t ReadUnaryZeros()
    {
        uint32_t zeros = 0;
        for (;;) {
            if (ReadBits(1) != 0)
                return zeros;
            if (!mOk || ++zeros > 1u << 20) {
                mOk = false;
                return 0;
            }
        }
    }

    bool ReadUtf8U64(uint64_t &out)
    {
        const uint8_t b0 = static_cast<uint8_t>(ReadBits(8));
        if (!mOk)
            return false;
        if ((b0 & 0x80u) == 0) {
            out = b0;
            return true;
        }
        uint32_t extra = 0;
        uint64_t mask = 0;
        if ((b0 & 0xE0u) == 0xC0u) {
            extra = 1;
            mask = 0x1Fu;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            extra = 2;
            mask = 0x0Fu;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            extra = 3;
            mask = 0x07u;
        } else if ((b0 & 0xFCu) == 0xF8u) {
            extra = 4;
            mask = 0x03u;
        } else if ((b0 & 0xFEu) == 0xFCu) {
            extra = 5;
            mask = 0x01u;
        } else if (b0 == 0xFEu) {
            extra = 6;
            mask = 0x00u;
        } else {
            mOk = false;
            return false;
        }
        out = b0 & mask;
        for (uint32_t i = 0; i < extra; ++i) {
            const uint8_t bn = static_cast<uint8_t>(ReadBits(8));
            if (!mOk || (bn & 0xC0u) != 0x80u) {
                mOk = false;
                return false;
            }
            out = (out << 6) | uint64_t(bn & 0x3Fu);
        }
        return true;
    }

private:
    const uint8_t *mData = nullptr;
    size_t mSize = 0;
    size_t mBytePos = 0;
    uint64_t mBitBuf = 0;
    uint32_t mBitCount = 0;
    bool mOk = true;
};

int16_t ClampSampleToI16(int64_t sample, uint32_t bitsPerSample)
{
    if (bitsPerSample == 16u)
        return static_cast<int16_t>(std::clamp<int64_t>(sample, -32768, 32767));
    if (bitsPerSample < 16u)
        return static_cast<int16_t>(std::clamp<int64_t>(sample << (16u - bitsPerSample), -32768, 32767));
    return static_cast<int16_t>(std::clamp<int64_t>(sample >> (bitsPerSample - 16u), -32768, 32767));
}

bool DecodeFlacResidual(FlacBitReader &br, uint32_t blockSize, uint32_t predictorOrder, std::vector<int64_t> &out)
{
    const uint32_t method = static_cast<uint32_t>(br.ReadBits(2));
    if (!br.Ok() || method > 1u)
        return false;
    const uint32_t paramBits = (method == 0u) ? 4u : 5u;
    const uint32_t escapeParam = (method == 0u) ? 15u : 31u;
    const uint32_t partitionOrder = static_cast<uint32_t>(br.ReadBits(4));
    if (!br.Ok())
        return false;
    const uint32_t numPartitions = 1u << partitionOrder;
    if ((blockSize % numPartitions) != 0u)
        return false;
    const uint32_t partSamples = blockSize / numPartitions;
    if (partSamples <= predictorOrder)
        return false;

    const uint32_t totalResidual = blockSize - predictorOrder;
    out.assign(totalResidual, 0);
    uint32_t written = 0;
    for (uint32_t p = 0; p < numPartitions; ++p) {
        const uint32_t count = (p == 0u) ? (partSamples - predictorOrder) : partSamples;
        const uint32_t riceParam = static_cast<uint32_t>(br.ReadBits(paramBits));
        if (!br.Ok())
            return false;
        if (riceParam == escapeParam) {
            const uint32_t rawBits = static_cast<uint32_t>(br.ReadBits(5));
            for (uint32_t i = 0; i < count; ++i)
                out[written++] = (rawBits == 0u) ? 0 : br.ReadSignedBits(rawBits);
        } else {
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t msb = br.ReadUnaryZeros();
                const uint64_t lsb = br.ReadBits(riceParam);
                const uint64_t folded = (uint64_t(msb) << riceParam) | lsb;
                out[written++] = (folded & 1ull) ? -static_cast<int64_t>((folded >> 1) + 1ull)
                                                 : static_cast<int64_t>(folded >> 1);
            }
        }
        if (!br.Ok())
            return false;
    }
    return written == totalResidual;
}

bool DecodeFlacSubframe(FlacBitReader &br, uint32_t blockSize, uint32_t bps, std::vector<int64_t> &out)
{
    if (br.ReadBits(1) != 0u)
        return false; // mandatory zero pad bit
    const uint32_t type = static_cast<uint32_t>(br.ReadBits(6));
    uint32_t wasted = 0;
    if (br.ReadBits(1) != 0u)
        wasted = br.ReadUnaryZeros() + 1u;
    if (!br.Ok() || wasted >= bps || bps > 32u)
        return false;
    const uint32_t effBps = bps - wasted;

    out.assign(blockSize, 0);
    if (type == 0u) {
        // CONSTANT
        const int64_t val = br.ReadSignedBits(effBps);
        if (!br.Ok())
            return false;
        std::fill(out.begin(), out.end(), val);
    } else if (type == 1u) {
        // VERBATIM
        for (uint32_t i = 0; i < blockSize; ++i)
            out[i] = br.ReadSignedBits(effBps);
        if (!br.Ok())
            return false;
    } else if (type >= 8u && type <= 12u) {
        // FIXED prediction order 0..4
        const uint32_t order = type - 8u;
        if (order > blockSize)
            return false;
        for (uint32_t i = 0; i < order; ++i)
            out[i] = br.ReadSignedBits(effBps);
        std::vector<int64_t> res;
        if (!DecodeFlacResidual(br, blockSize, order, res))
            return false;
        for (uint32_t i = order; i < blockSize; ++i) {
            int64_t pred = 0;
            switch (order) {
            case 0: pred = 0; break;
            case 1: pred = out[i - 1]; break;
            case 2: pred = 2 * out[i - 1] - out[i - 2]; break;
            case 3: pred = 3 * out[i - 1] - 3 * out[i - 2] + out[i - 3]; break;
            case 4: pred = 4 * out[i - 1] - 6 * out[i - 2] + 4 * out[i - 3] - out[i - 4]; break;
            default: break;
            }
            out[i] = pred + res[i - order];
        }
    } else if (type >= 32u && type <= 63u) {
        // LPC prediction order 1..32
        const uint32_t order = type - 31u;
        if (order > blockSize)
            return false;
        for (uint32_t i = 0; i < order; ++i)
            out[i] = br.ReadSignedBits(effBps);
        const uint32_t precision = static_cast<uint32_t>(br.ReadBits(4)) + 1u;
        if (precision > 15u)
            return false;
        const int32_t shift = static_cast<int32_t>(br.ReadSignedBits(5));
        if (shift < 0 || !br.Ok())
            return false;
        int64_t coeffs[32] = {};
        for (uint32_t j = 0; j < order; ++j)
            coeffs[j] = br.ReadSignedBits(precision);
        std::vector<int64_t> res;
        if (!DecodeFlacResidual(br, blockSize, order, res))
            return false;
        for (uint32_t i = order; i < blockSize; ++i) {
            int64_t sum = 0;
            for (uint32_t j = 0; j < order; ++j)
                sum += coeffs[j] * out[i - 1u - j];
            out[i] = (sum >> shift) + res[i - order];
        }
    } else {
        return false;
    }

    if (wasted > 0u) {
        for (uint32_t i = 0; i < blockSize; ++i)
            out[i] <<= wasted;
    }
    return true;
}

int DecodeImaNibble(uint8_t nibble, int &predictor, int &stepIndex)
{
    static constexpr int kStepTable[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
        107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
        876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
        5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
        27086, 29794, 32767};
    static constexpr int kIndexTable[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

    const int step = kStepTable[stepIndex];
    int diff = step >> 3;
    if ((nibble & 4u) != 0u) diff += step;
    if ((nibble & 2u) != 0u) diff += step >> 1;
    if ((nibble & 1u) != 0u) diff += step >> 2;
    predictor += ((nibble & 8u) != 0u) ? -diff : diff;
    predictor = std::clamp(predictor, -32768, 32767);
    stepIndex = std::clamp(stepIndex + kIndexTable[nibble & 0xFu], 0, 88);
    return predictor;
}

bool DecodeImaAdpcmData(const uint8_t *src, size_t srcSize, int channels, uint16_t blockAlign,
                        std::vector<int16_t> &outSamples)
{
    if (blockAlign < size_t(channels) * 4u)
        return false;
    outSamples.clear();
    size_t pos = 0;
    while (pos + size_t(channels) * 4u <= srcSize) {
        const size_t blockEnd = std::min(srcSize, pos + size_t(blockAlign));
        int pred[2] = {};
        int idx[2] = {};
        for (int ch = 0; ch < channels; ++ch) {
            pred[ch] = static_cast<int>(static_cast<int16_t>(LeU16(src + pos)));
            idx[ch] = std::clamp<int>(src[pos + 2u], 0, 88);
            pos += 4u;
            outSamples.push_back(static_cast<int16_t>(pred[ch]));
        }
        if (channels == 1) {
            while (pos < blockEnd) {
                const uint8_t b = src[pos++];
                outSamples.push_back(static_cast<int16_t>(DecodeImaNibble(b & 0xFu, pred[0], idx[0])));
                outSamples.push_back(static_cast<int16_t>(DecodeImaNibble((b >> 4) & 0xFu, pred[0], idx[0])));
            }
        } else {
            // Stereo IMA-ADPCM interleaves 4 bytes (8 samples) per channel.
            while (pos + 8u <= blockEnd) {
                int chBuf[2][8];
                for (int ch = 0; ch < 2; ++ch) {
                    for (int k = 0; k < 4; ++k) {
                        const uint8_t b = src[pos + size_t(k)];
                        chBuf[ch][k * 2] = DecodeImaNibble(b & 0xFu, pred[ch], idx[ch]);
                        chBuf[ch][k * 2 + 1] = DecodeImaNibble((b >> 4) & 0xFu, pred[ch], idx[ch]);
                    }
                    pos += 4u;
                }
                for (int s = 0; s < 8; ++s) {
                    outSamples.push_back(static_cast<int16_t>(chBuf[0][s]));
                    outSamples.push_back(static_cast<int16_t>(chBuf[1][s]));
                }
            }
        }
        pos = blockEnd;
    }
    return !outSamples.empty();
}

bool DecodeMsAdpcmData(const uint8_t *src, size_t srcSize, int channels, uint16_t blockAlign,
                       std::vector<int16_t> &outSamples)
{
    static constexpr int kAdaptTable[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
    static constexpr int kCoeff1[7] = {256, 512, 0, 192, 240, 460, 392};
    static constexpr int kCoeff2[7] = {0, -256, 0, 64, 0, -208, -232};
    const size_t minHeader = size_t(channels) * 7u;
    if (blockAlign < minHeader)
        return false;
    outSamples.clear();
    size_t pos = 0;
    while (pos + minHeader <= srcSize) {
        const size_t blockEnd = std::min(srcSize, pos + size_t(blockAlign));
        int predIdx[2] = {};
        int delta[2] = {};
        int s1[2] = {};
        int s2[2] = {};
        for (int ch = 0; ch < channels; ++ch)
            predIdx[ch] = std::clamp<int>(src[pos++], 0, 6);
        for (int ch = 0; ch < channels; ++ch) {
            delta[ch] = static_cast<int>(static_cast<int16_t>(LeU16(src + pos)));
            pos += 2u;
        }
        for (int ch = 0; ch < channels; ++ch) {
            s1[ch] = static_cast<int>(static_cast<int16_t>(LeU16(src + pos)));
            pos += 2u;
        }
        for (int ch = 0; ch < channels; ++ch) {
            s2[ch] = static_cast<int>(static_cast<int16_t>(LeU16(src + pos)));
            pos += 2u;
        }
        for (int ch = 0; ch < channels; ++ch)
            outSamples.push_back(static_cast<int16_t>(s2[ch]));
        for (int ch = 0; ch < channels; ++ch)
            outSamples.push_back(static_cast<int16_t>(s1[ch]));
        auto decodeNib = [&](int ch, uint8_t nib) -> int16_t {
            const int signedNib = (nib & 8u) ? (int(nib) - 16) : int(nib);
            int pred = ((s1[ch] * kCoeff1[predIdx[ch]]) + (s2[ch] * kCoeff2[predIdx[ch]])) / 256;
            pred += signedNib * delta[ch];
            pred = std::clamp(pred, -32768, 32767);
            s2[ch] = s1[ch];
            s1[ch] = pred;
            delta[ch] = std::max(16, (delta[ch] * kAdaptTable[nib & 0xFu]) / 256);
            return static_cast<int16_t>(pred);
        };
        int ch = 0;
        while (pos < blockEnd) {
            const uint8_t b = src[pos++];
            outSamples.push_back(decodeNib(ch, (b >> 4) & 0xFu));
            if (channels == 2)
                ch ^= 1;
            outSamples.push_back(decodeNib(ch, b & 0xFu));
            if (channels == 2)
                ch ^= 1;
        }
        pos = blockEnd;
    }
    return !outSamples.empty();
}

} // namespace

bool DecodeFlac(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    if (data == nullptr || size < 42u || std::memcmp(data, "fLaC", 4) != 0)
        return SetError(&error, "not a FLAC stream (missing fLaC magic)");

    size_t pos = 4u;
    bool haveStreamInfo = false;
    uint32_t streamSampleRate = 0;
    uint32_t streamChannels = 0;
    uint32_t streamBps = 0;
    for (;;) {
        if (pos + 4u > size)
            return SetError(&error, "truncated FLAC metadata block header");
        const uint8_t hdr = data[pos];
        const bool isLast = (hdr & 0x80u) != 0u;
        const uint8_t blockType = hdr & 0x7Fu;
        const uint32_t blockLen =
            (uint32_t(data[pos + 1u]) << 16) | (uint32_t(data[pos + 2u]) << 8) | uint32_t(data[pos + 3u]);
        pos += 4u;
        if (blockLen > size - pos)
            return SetError(&error, "truncated FLAC metadata block payload");
        if (blockType == 0u) {
            if (blockLen < 34u)
                return SetError(&error, "invalid FLAC STREAMINFO size");
            const uint8_t *si = data + pos;
            streamSampleRate =
                (uint32_t(si[10]) << 12) | (uint32_t(si[11]) << 4) | (uint32_t(si[12] >> 4) & 0xFu);
            streamChannels = ((uint32_t(si[12]) >> 1) & 0x7u) + 1u;
            streamBps = (((uint32_t(si[12]) & 0x1u) << 4) | ((uint32_t(si[13]) >> 4) & 0xFu)) + 1u;
            haveStreamInfo = true;
        }
        pos += blockLen;
        if (isLast)
            break;
    }
    if (!haveStreamInfo || streamSampleRate == 0u)
        return SetError(&error, "FLAC stream is missing valid STREAMINFO");
    if (streamChannels < 1u || streamChannels > 2u)
        return SetError(&error, "only mono or stereo FLAC is supported");

    std::vector<int16_t> samples;
    FlacBitReader br(data + pos, size - pos);
    while (br.BytePos() + 6u <= size - pos) {
        const uint32_t sync = static_cast<uint32_t>(br.ReadBits(14));
        if (!br.Ok() || sync != 0x3FFEu)
            break;
        if (br.ReadBits(1) != 0u)
            return SetError(&error, "invalid FLAC frame reserved bit");
        (void)br.ReadBits(1); // blocking strategy
        const uint32_t bsCode = static_cast<uint32_t>(br.ReadBits(4));
        const uint32_t srCode = static_cast<uint32_t>(br.ReadBits(4));
        const uint32_t chAssign = static_cast<uint32_t>(br.ReadBits(4));
        const uint32_t bpsCode = static_cast<uint32_t>(br.ReadBits(3));
        if (br.ReadBits(1) != 0u || !br.Ok())
            return SetError(&error, "invalid FLAC frame header");

        uint64_t codedNum = 0;
        if (!br.ReadUtf8U64(codedNum))
            return SetError(&error, "invalid FLAC frame/sample number");

        uint32_t blockSize = 0;
        switch (bsCode) {
        case 1: blockSize = 192; break;
        case 2: case 3: case 4: case 5: blockSize = 576u << (bsCode - 2u); break;
        case 6: blockSize = static_cast<uint32_t>(br.ReadBits(8)) + 1u; break;
        case 7: blockSize = static_cast<uint32_t>(br.ReadBits(16)) + 1u; break;
        default:
            if (bsCode >= 8u && bsCode <= 15u)
                blockSize = 256u << (bsCode - 8u);
            else
                return SetError(&error, "invalid FLAC block size code");
            break;
        }
        uint32_t sampleRate = streamSampleRate;
        switch (srCode) {
        case 0: sampleRate = streamSampleRate; break;
        case 1: sampleRate = 88200; break;
        case 2: sampleRate = 176400; break;
        case 3: sampleRate = 192000; break;
        case 4: sampleRate = 8000; break;
        case 5: sampleRate = 16000; break;
        case 6: sampleRate = 22050; break;
        case 7: sampleRate = 24000; break;
        case 8: sampleRate = 32000; break;
        case 9: sampleRate = 44100; break;
        case 10: sampleRate = 48000; break;
        case 11: sampleRate = 96000; break;
        case 12: sampleRate = static_cast<uint32_t>(br.ReadBits(8)) * 1000u; break;
        case 13: sampleRate = static_cast<uint32_t>(br.ReadBits(16)); break;
        case 14: sampleRate = static_cast<uint32_t>(br.ReadBits(16)) * 10u; break;
        default: return SetError(&error, "invalid FLAC sample rate code");
        }
        (void)sampleRate;
        uint32_t bps = streamBps;
        switch (bpsCode) {
        case 0: bps = streamBps; break;
        case 1: bps = 8; break;
        case 2: bps = 12; break;
        case 4: bps = 16; break;
        case 5: bps = 20; break;
        case 6: bps = 24; break;
        default: return SetError(&error, "invalid FLAC sample size code");
        }
        (void)br.ReadBits(8); // frame header CRC-8
        if (!br.Ok() || blockSize == 0u || blockSize > 65536u)
            return SetError(&error, "truncated FLAC frame header");

        const uint32_t frameChannels = (chAssign <= 7u) ? (chAssign + 1u) : 2u;
        if (frameChannels != streamChannels)
            return SetError(&error, "FLAC frame channel count mismatch");

        std::vector<int64_t> ch[2];
        for (uint32_t c = 0; c < frameChannels; ++c) {
            uint32_t subBps = bps;
            if ((chAssign == 8u && c == 1u) || (chAssign == 9u && c == 0u) || (chAssign == 10u && c == 1u))
                subBps = bps + 1u;
            if (!DecodeFlacSubframe(br, blockSize, subBps, ch[c]))
                return SetError(&error, "failed to decode FLAC subframe");
        }

        if (chAssign == 8u) { // left-side
            for (uint32_t i = 0; i < blockSize; ++i)
                ch[1][i] = ch[0][i] - ch[1][i];
        } else if (chAssign == 9u) { // right-side
            for (uint32_t i = 0; i < blockSize; ++i)
                ch[0][i] = ch[0][i] + ch[1][i];
        } else if (chAssign == 10u) { // mid-side
            for (uint32_t i = 0; i < blockSize; ++i) {
                int64_t mid = (ch[0][i] << 1) | (ch[1][i] & 1);
                const int64_t side = ch[1][i];
                ch[0][i] = (mid + side) >> 1;
                ch[1][i] = (mid - side) >> 1;
            }
        }

        const size_t oldSize = samples.size();
        samples.resize(oldSize + size_t(blockSize) * size_t(frameChannels));
        for (uint32_t i = 0; i < blockSize; ++i) {
            for (uint32_t c = 0; c < frameChannels; ++c)
                samples[oldSize + size_t(i) * size_t(frameChannels) + c] = ClampSampleToI16(ch[c][i], bps);
        }

        br.AlignToByte();
        (void)br.ReadBits(16); // footer CRC-16
    }

    if (samples.empty())
        return SetError(&error, "FLAC stream decoded no PCM samples");
    out.sampleRate = static_cast<int>(streamSampleRate);
    out.channels = static_cast<int>(streamChannels);
    out.samples = std::move(samples);
    return true;
}

bool ParseWemVorbisInfo(const uint8_t *data, size_t size, WemVorbisInfo &out, std::string &error)
{
    out = WemVorbisInfo{};
    error.clear();
    if (data == nullptr || size < 12u || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
        return SetError(&error, "not a RIFF/WAVE WEM stream");
    const uint8_t *fmt = nullptr;
    size_t fmtSize = 0;
    size_t pos = 12u;
    while (pos + 8u <= size) {
        const uint32_t chunkSize = LeU32(data + pos + 4u);
        const size_t chunkData = pos + 8u;
        if (chunkSize > size - chunkData)
            return SetError(&error, "truncated WEM chunk");
        if (std::memcmp(data + pos, "fmt ", 4) == 0) {
            fmt = data + chunkData;
            fmtSize = chunkSize;
            break;
        }
        const size_t padded = size_t(chunkSize) + (chunkSize & 1u);
        if (padded > size - chunkData)
            break;
        pos = chunkData + padded;
    }
    if (fmt == nullptr || fmtSize < 16u)
        return SetError(&error, "WEM is missing fmt chunk");
    if (LeU16(fmt) != 0xFFFFu)
        return SetError(&error, "WEM fmt tag is not Wwise Vorbis (0xFFFF)");
    out.channels = LeU16(fmt + 2u);
    out.sampleRate = LeU32(fmt + 4u);
    out.avgBytesPerSec = LeU32(fmt + 8u);
    if (fmtSize >= 66u) {
        out.channelMask = LeU32(fmt + 20u);
        out.totalPcmFrames = LeU32(fmt + 24u);
        out.loopCount = LeU32(fmt + 28u);
        out.loopStartPacketOffset = LeU32(fmt + 32u);
        out.setupPacketOffset = LeU32(fmt + 40u);
        out.firstAudioPacketOffset = LeU32(fmt + 44u);
        out.uid = LeU32(fmt + 60u);
        out.blockSize0Pow = fmt[64u];
        out.blockSize1Pow = fmt[65u];
    }
    return true;
}

namespace {

std::string gWwiseCodebooksPath;

std::string ResolveWwiseCodebooksPath()
{
    if (!gWwiseCodebooksPath.empty())
        return gWwiseCodebooksPath;
#if defined(_WIN32)
    char *val = nullptr;
    size_t len = 0;
    if (_dupenv_s(&val, &len, "OPENCK_WW2OGG_CODEBOOKS") == 0 && val != nullptr) {
        std::string out(val);
        std::free(val);
        return out;
    }
    return {};
#else
    const char *val = std::getenv("OPENCK_WW2OGG_CODEBOOKS");
    return val != nullptr ? std::string(val) : std::string();
#endif
}

class LsbBitReader {
public:
    LsbBitReader(const uint8_t *data, size_t size) : mData(data), mSize(size) {}
    bool Ok() const { return mOk; }
    uint32_t Read(uint32_t bits)
    {
        uint32_t out = 0;
        for (uint32_t i = 0; i < bits; ++i) {
            if (mByte >= mSize) {
                mOk = false;
                return out;
            }
            const uint32_t b = (mData[mByte] >> mBit) & 1u;
            out |= (b << i);
            if (++mBit == 8u) {
                mBit = 0;
                ++mByte;
            }
        }
        return out;
    }
    void SeekBit(size_t totalBits)
    {
        mByte = totalBits / 8u;
        mBit = static_cast<uint32_t>(totalBits % 8u);
        if (mByte > mSize)
            mOk = false;
    }

private:
    const uint8_t *mData = nullptr;
    size_t mSize = 0;
    size_t mByte = 0;
    uint32_t mBit = 0;
    bool mOk = true;
};

class LsbBitWriter {
public:
    void Write(uint32_t val, uint32_t bits)
    {
        for (uint32_t i = 0; i < bits; ++i) {
            if (mBit == 0u)
                mBytes.push_back(0u);
            if (((val >> i) & 1u) != 0u)
                mBytes.back() |= static_cast<uint8_t>(1u << mBit);
            if (++mBit == 8u)
                mBit = 0;
        }
    }
    void WriteBytes(const void *src, size_t count)
    {
        const uint8_t *p = static_cast<const uint8_t *>(src);
        for (size_t i = 0; i < count; ++i)
            Write(p[i], 8u);
    }
    const std::vector<uint8_t> &Bytes() const { return mBytes; }

private:
    std::vector<uint8_t> mBytes;
    uint32_t mBit = 0;
};

uint32_t ILog(uint32_t v)
{
    uint32_t ret = 0;
    while (v != 0u) {
        ++ret;
        v >>= 1;
    }
    return ret;
}

uint32_t BookMapType1QuantVals(uint32_t entries, uint32_t dims)
{
    if (dims == 0u)
        return 0u;
    uint32_t bits = ILog(entries);
    uint32_t vals = entries >> ((bits - 1u) * (dims - 1u) / dims);
    while (true) {
        uint64_t acc = 1;
        uint64_t acc1 = 1;
        for (uint32_t i = 0; i < dims; ++i) {
            acc *= vals;
            acc1 *= (vals + 1u);
        }
        if (acc <= entries && acc1 > entries)
            return vals;
        if (acc > entries)
            --vals;
        else
            ++vals;
    }
}

uint32_t OggCrc32(const uint8_t *data, size_t size)
{
    uint32_t crc = 0;
    for (size_t i = 0; i < size; ++i) {
        crc ^= uint32_t(data[i]) << 24;
        for (int b = 0; b < 8; ++b)
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ 0x04C11DB7u) : (crc << 1);
    }
    return crc;
}

void AppendOggPage(std::vector<uint8_t> &ogg, uint8_t headerType, uint64_t granulePos,
                   uint32_t serial, uint32_t seq, const std::vector<uint8_t> &packet)
{
    std::vector<uint8_t> segs;
    size_t rem = packet.size();
    while (rem >= 255u) {
        segs.push_back(255u);
        rem -= 255u;
    }
    segs.push_back(static_cast<uint8_t>(rem));

    const size_t start = ogg.size();
    ogg.insert(ogg.end(), {'O', 'g', 'g', 'S', 0u, headerType});
    for (int i = 0; i < 8; ++i)
        ogg.push_back(static_cast<uint8_t>((granulePos >> (i * 8)) & 0xFFu));
    for (int i = 0; i < 4; ++i)
        ogg.push_back(static_cast<uint8_t>((serial >> (i * 8)) & 0xFFu));
    for (int i = 0; i < 4; ++i)
        ogg.push_back(static_cast<uint8_t>((seq >> (i * 8)) & 0xFFu));
    ogg.resize(ogg.size() + 4u, 0u); // CRC placeholder
    ogg.push_back(static_cast<uint8_t>(segs.size()));
    ogg.insert(ogg.end(), segs.begin(), segs.end());
    ogg.insert(ogg.end(), packet.begin(), packet.end());

    const uint32_t crc = OggCrc32(ogg.data() + start, ogg.size() - start);
    for (int i = 0; i < 4; ++i)
        ogg[start + 22u + size_t(i)] = static_cast<uint8_t>((crc >> (i * 8)) & 0xFFu);
}

bool RebuildPackedCodebook(const uint8_t *cbData, size_t cbSize, uint32_t bookId, LsbBitWriter &bw, std::string &error)
{
    if (cbData == nullptr || cbSize < 4u)
        return SetError(&error, "Wwise codebook library is empty or truncated");
    const uint32_t tableOffset = LeU32(cbData + cbSize - 4u);
    if (tableOffset >= cbSize - 4u || ((cbSize - 4u - tableOffset) % 4u) != 0u)
        return SetError(&error, "invalid Wwise codebook offset table");
    const uint32_t bookCount = static_cast<uint32_t>((cbSize - 4u - tableOffset) / 4u);
    if (bookId >= bookCount)
        return SetError(&error, "Wwise codebook id " + std::to_string(bookId) + " out of range");
    const uint32_t start = LeU32(cbData + tableOffset + size_t(bookId) * 4u);
    const uint32_t end = (bookId + 1u < bookCount) ? LeU32(cbData + tableOffset + size_t(bookId + 1u) * 4u) : tableOffset;
    if (start >= end || end > tableOffset)
        return SetError(&error, "corrupt Wwise codebook entry bounds");

    LsbBitReader br(cbData + start, end - start);
    const uint32_t dims = br.Read(4u);
    const uint32_t entries = br.Read(14u);
    bw.Write(0x564342u, 24u); // "BCV" sync
    bw.Write(dims, 16u);
    bw.Write(entries, 24u);

    const uint32_t ordered = br.Read(1u);
    bw.Write(ordered, 1u);
    if (ordered != 0u) {
        const uint32_t initialLen = br.Read(5u);
        bw.Write(initialLen, 5u);
        uint32_t cur = 0;
        while (cur < entries && br.Ok()) {
            const uint32_t n = br.Read(ILog(entries - cur));
            bw.Write(n, ILog(entries - cur));
            cur += n;
        }
    } else {
        const uint32_t codewordLengthBits = br.Read(3u);
        const uint32_t sparse = br.Read(1u);
        bw.Write(sparse, 1u);
        for (uint32_t i = 0; i < entries && br.Ok(); ++i) {
            bool present = true;
            if (sparse != 0u) {
                present = (br.Read(1u) != 0u);
                bw.Write(present ? 1u : 0u, 1u);
            }
            if (present) {
                const uint32_t len = br.Read(codewordLengthBits);
                bw.Write(len, 5u);
            }
        }
    }

    const uint32_t lookupType = br.Read(1u);
    bw.Write(lookupType, 4u);
    if (lookupType == 1u) {
        bw.Write(br.Read(32u), 32u); // min
        bw.Write(br.Read(32u), 32u); // delta
        const uint32_t valueBits = br.Read(4u);
        bw.Write(valueBits, 4u);
        bw.Write(br.Read(1u), 1u);   // sequence_p
        const uint32_t quantVals = BookMapType1QuantVals(entries, dims);
        for (uint32_t i = 0; i < quantVals && br.Ok(); ++i)
            bw.Write(br.Read(valueBits + 1u), valueBits + 1u);
    }
    if (!br.Ok())
        return SetError(&error, "truncated Wwise packed codebook " + std::to_string(bookId));
    return true;
}

} // namespace

void SetWwiseCodebooksPath(const std::string &path) { gWwiseCodebooksPath = path; }

std::string WwiseCodebooksPath() { return ResolveWwiseCodebooksPath(); }

bool ReconstructWwiseVorbisToOgg(const uint8_t *data, size_t size, const uint8_t *codebooksData, size_t codebooksSize,
                                  std::vector<uint8_t> &outOgg, std::string &error)
{
    outOgg.clear();
    error.clear();
    WemVorbisInfo vi;
    if (!ParseWemVorbisInfo(data, size, vi, error))
        return false;
    if (codebooksData == nullptr || codebooksSize < 4u)
        return SetError(&error, "no Wwise codebook library data supplied");

    const uint8_t *audio = nullptr;
    size_t audioSize = 0;
    size_t pos = 12u;
    while (pos + 8u <= size) {
        const uint32_t chunkSize = LeU32(data + pos + 4u);
        const size_t chunkData = pos + 8u;
        if (chunkSize > size - chunkData)
            return SetError(&error, "truncated WEM chunk");
        if (std::memcmp(data + pos, "data", 4) == 0) {
            audio = data + chunkData;
            audioSize = chunkSize;
            break;
        }
        pos = chunkData + size_t(chunkSize) + (chunkSize & 1u);
    }
    if (audio == nullptr || audioSize == 0u)
        return SetError(&error, "WEM is missing data chunk");
    if (vi.setupPacketOffset + 2u > audioSize || vi.firstAudioPacketOffset > audioSize ||
        vi.setupPacketOffset + 2u > vi.firstAudioPacketOffset) {
        return SetError(&error, "WEM Vorbis setup/audio packet offsets out of bounds");
    }

    const uint16_t setupSize = LeU16(audio + vi.setupPacketOffset);
    if (size_t(vi.setupPacketOffset) + 2u + setupSize > audioSize)
        return SetError(&error, "WEM Vorbis setup packet exceeds data chunk");

    // 1. Identification header packet (0x01 + "vorbis")
    LsbBitWriter idBw;
    idBw.Write(0x01u, 8u);
    idBw.WriteBytes("vorbis", 6u);
    idBw.Write(0u, 32u); // version
    idBw.Write(vi.channels, 8u);
    idBw.Write(vi.sampleRate, 32u);
    idBw.Write(0u, 32u); // bitrate max
    idBw.Write(vi.avgBytesPerSec * 8u, 32u);
    idBw.Write(0u, 32u); // bitrate min
    idBw.Write(vi.blockSize0Pow & 0xFu, 4u);
    idBw.Write(vi.blockSize1Pow & 0xFu, 4u);
    idBw.Write(1u, 1u);  // framing bit

    // 2. Comment header packet (0x03 + "vorbis")
    LsbBitWriter cmtBw;
    cmtBw.Write(0x03u, 8u);
    cmtBw.WriteBytes("vorbis", 6u);
    const std::string vendor = "OpenCK Wwise Vorbis";
    cmtBw.Write(static_cast<uint32_t>(vendor.size()), 32u);
    cmtBw.WriteBytes(vendor.data(), vendor.size());
    cmtBw.Write(0u, 32u); // user comment count
    cmtBw.Write(1u, 1u);  // framing bit

    // 3. Setup header packet (0x05 + "vorbis") reconstructed from Wwise stripped setup packet.
    LsbBitReader sr(audio + vi.setupPacketOffset + 2u, setupSize);
    LsbBitWriter setBw;
    setBw.Write(0x05u, 8u);
    setBw.WriteBytes("vorbis", 6u);

    const uint32_t cbCountMinus1 = sr.Read(8u);
    const uint32_t cbCount = cbCountMinus1 + 1u;
    setBw.Write(cbCountMinus1, 8u);
    for (uint32_t i = 0; i < cbCount; ++i) {
        const uint32_t bookId = sr.Read(10u);
        if (!sr.Ok())
            return SetError(&error, "truncated WEM Vorbis codebook index table");
        if (!RebuildPackedCodebook(codebooksData, codebooksSize, bookId, setBw, error))
            return false;
    }

    // Time domain transforms (single dummy entry per Vorbis spec)
    setBw.Write(0u, 6u);
    setBw.Write(0u, 16u);

    // Floors (Wwise strips floor type=1)
    const uint32_t floorCountMinus1 = sr.Read(6u);
    const uint32_t floorCount = floorCountMinus1 + 1u;
    setBw.Write(floorCountMinus1, 6u);
    std::vector<uint32_t> floorTypes(floorCount, 1u);
    for (uint32_t i = 0; i < floorCount; ++i) {
        setBw.Write(1u, 16u); // floor type 1
        const uint32_t partitions = sr.Read(5u);
        setBw.Write(partitions, 5u);
        std::vector<uint32_t> partClasses(partitions, 0u);
        int maxClass = -1;
        for (uint32_t j = 0; j < partitions; ++j) {
            partClasses[j] = sr.Read(4u);
            setBw.Write(partClasses[j], 4u);
            maxClass = std::max(maxClass, static_cast<int>(partClasses[j]));
        }
        std::vector<uint32_t> classDims(static_cast<size_t>(maxClass + 1), 0u);
        for (int c = 0; c <= maxClass; ++c) {
            classDims[static_cast<size_t>(c)] = sr.Read(3u);
            setBw.Write(classDims[static_cast<size_t>(c)], 3u);
            const uint32_t sub = sr.Read(2u);
            setBw.Write(sub, 2u);
            if (sub != 0u)
                setBw.Write(sr.Read(8u), 8u);
            const uint32_t subCount = 1u << sub;
            for (uint32_t s = 0; s < subCount; ++s)
                setBw.Write(sr.Read(8u), 8u);
        }
        setBw.Write(sr.Read(2u), 2u); // multiplier - 1
        const uint32_t rangeBits = sr.Read(4u);
        setBw.Write(rangeBits, 4u);
        for (uint32_t j = 0; j < partitions; ++j) {
            const uint32_t d = classDims[partClasses[j]] + 1u;
            for (uint32_t k = 0; k < d; ++k)
                setBw.Write(sr.Read(rangeBits), rangeBits);
        }
    }

    // Residues
    const uint32_t resCountMinus1 = sr.Read(6u);
    const uint32_t resCount = resCountMinus1 + 1u;
    setBw.Write(resCountMinus1, 6u);
    for (uint32_t i = 0; i < resCount; ++i) {
        const uint32_t resType = sr.Read(2u);
        setBw.Write(resType, 16u);
        setBw.Write(sr.Read(24u), 24u); // begin
        setBw.Write(sr.Read(24u), 24u); // end
        setBw.Write(sr.Read(24u), 24u); // partition size - 1
        const uint32_t clsMinus1 = sr.Read(6u);
        setBw.Write(clsMinus1, 6u);
        setBw.Write(sr.Read(8u), 8u);   // classbook
        const uint32_t clsCount = clsMinus1 + 1u;
        std::vector<uint32_t> cascades(clsCount, 0u);
        for (uint32_t c = 0; c < clsCount; ++c) {
            const uint32_t low = sr.Read(3u);
            const uint32_t bitFlag = sr.Read(1u);
            const uint32_t high = bitFlag ? sr.Read(5u) : 0u;
            setBw.Write(low, 3u);
            setBw.Write(bitFlag, 1u);
            if (bitFlag)
                setBw.Write(high, 5u);
            cascades[c] = (high << 3) | low;
        }
        for (uint32_t c = 0; c < clsCount; ++c) {
            for (uint32_t b = 0; b < 8u; ++b) {
                if (((cascades[c] >> b) & 1u) != 0u)
                    setBw.Write(sr.Read(8u), 8u);
            }
        }
    }

    // Mappings
    const uint32_t mapCountMinus1 = sr.Read(6u);
    const uint32_t mapCount = mapCountMinus1 + 1u;
    setBw.Write(mapCountMinus1, 6u);
    for (uint32_t i = 0; i < mapCount; ++i) {
        setBw.Write(0u, 16u); // mapping type 0
        const uint32_t submapsFlag = sr.Read(1u);
        uint32_t submaps = 1u;
        setBw.Write(submapsFlag, 1u);
        if (submapsFlag != 0u) {
            const uint32_t smMinus1 = sr.Read(4u);
            setBw.Write(smMinus1, 4u);
            submaps = smMinus1 + 1u;
        }
        const uint32_t couplingFlag = sr.Read(1u);
        setBw.Write(couplingFlag, 1u);
        if (couplingFlag != 0u) {
            const uint32_t stepsMinus1 = sr.Read(8u);
            setBw.Write(stepsMinus1, 8u);
            const uint32_t chBits = ILog(vi.channels > 1u ? vi.channels - 1u : 0u);
            for (uint32_t s = 0; s <= stepsMinus1; ++s) {
                setBw.Write(sr.Read(chBits), chBits);
                setBw.Write(sr.Read(chBits), chBits);
            }
        }
        setBw.Write(sr.Read(2u), 2u); // reserved
        if (submaps > 1u) {
            for (uint32_t ch = 0; ch < vi.channels; ++ch)
                setBw.Write(sr.Read(4u), 4u);
        }
        for (uint32_t s = 0; s < submaps; ++s) {
            setBw.Write(sr.Read(8u), 8u); // time
            setBw.Write(sr.Read(8u), 8u); // floor
            setBw.Write(sr.Read(8u), 8u); // residue
        }
    }

    // Modes
    const uint32_t modeCountMinus1 = sr.Read(6u);
    const uint32_t modeCount = modeCountMinus1 + 1u;
    setBw.Write(modeCountMinus1, 6u);
    std::vector<uint8_t> modeBlockFlags(modeCount, 0u);
    for (uint32_t i = 0; i < modeCount; ++i) {
        const uint32_t bf = sr.Read(1u);
        modeBlockFlags[i] = static_cast<uint8_t>(bf);
        setBw.Write(bf, 1u);
        setBw.Write(0u, 16u); // windowtype
        setBw.Write(0u, 16u); // transformtype
        setBw.Write(sr.Read(8u), 8u); // mapping
    }
    setBw.Write(1u, 1u); // framing bit
    if (!sr.Ok())
        return SetError(&error, "truncated WEM Vorbis setup packet");

    // Emit Ogg pages: 3 header pages + audio packets.
    const uint32_t serial = vi.uid != 0u ? vi.uid : 0x57574F47u;
    uint32_t seq = 0;
    AppendOggPage(outOgg, 0x02u, 0u, serial, seq++, idBw.Bytes());
    AppendOggPage(outOgg, 0x00u, 0u, serial, seq++, cmtBw.Bytes());
    AppendOggPage(outOgg, 0x00u, 0u, serial, seq++, setBw.Bytes());

    const uint32_t modeBits = ILog(modeCount > 1u ? modeCount - 1u : 0u);
    const uint32_t blockSmall = 1u << (vi.blockSize0Pow & 0xFu);
    const uint32_t blockLarge = 1u << (vi.blockSize1Pow & 0xFu);
    size_t ap = vi.firstAudioPacketOffset;
    uint64_t granule = 0;
    uint32_t prevBlock = 0;
    bool prevBlockFlag = false;
    while (ap + 2u <= audioSize) {
        const uint16_t pktLen = LeU16(audio + ap);
        ap += 2u;
        if (pktLen == 0u || ap + pktLen > audioSize)
            break;
        const uint8_t *pkt = audio + ap;
        ap += pktLen;
        const bool isLast = (ap + 2u > audioSize);

        // Prepend Vorbis audio packet type bit (0) + mode_number + window flags.
        LsbBitReader ar(pkt, pktLen);
        const uint32_t modeIdx = modeBits > 0u ? ar.Read(modeBits) : 0u;
        const bool longWin = (modeIdx < modeBlockFlags.size() && modeBlockFlags[modeIdx] != 0u);
        const uint32_t curBlock = longWin ? blockLarge : blockSmall;
        if (prevBlock != 0u)
            granule += (prevBlock + curBlock) / 4u;
        prevBlock = curBlock;

        LsbBitWriter pbw;
        pbw.Write(0u, 1u); // audio packet flag
        if (modeBits > 0u)
            pbw.Write(modeIdx, modeBits);
        if (longWin) {
            bool nextBlockFlag = false;
            if (!isLast) {
                const uint16_t nextLen = LeU16(audio + ap);
                if (nextLen > 0u && ap + 2u + nextLen <= audioSize) {
                    LsbBitReader nr(audio + ap + 2u, nextLen);
                    const uint32_t nextMode = modeBits > 0u ? nr.Read(modeBits) : 0u;
                    nextBlockFlag = (nextMode < modeBlockFlags.size() && modeBlockFlags[nextMode] != 0u);
                }
            }
            pbw.Write(prevBlockFlag ? 1u : 0u, 1u);
            pbw.Write(nextBlockFlag ? 1u : 0u, 1u);
        }
        prevBlockFlag = longWin;
        // Copy remaining bits verbatim.
        const size_t totalBits = size_t(pktLen) * 8u;
        for (size_t b = modeBits; b < totalBits; ++b)
            pbw.Write(ar.Read(1u), 1u);
        const uint64_t pageGranule =
            (isLast && vi.totalPcmFrames > 0u && granule > vi.totalPcmFrames)
                ? uint64_t(vi.totalPcmFrames)
                : granule;
        AppendOggPage(outOgg, isLast ? 0x04u : 0x00u, pageGranule, serial, seq++, pbw.Bytes());
    }
    return seq > 3u;
}

bool DecodeWem(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    if (data == nullptr || size < 12u || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
        return SetError(&error, "not a RIFF/WAVE WEM stream");

    const uint8_t *fmt = nullptr;
    size_t fmtSize = 0;
    const uint8_t *audio = nullptr;
    size_t audioSize = 0;
    size_t pos = 12u;
    while (pos + 8u <= size) {
        const uint32_t chunkSize = LeU32(data + pos + 4u);
        const size_t chunkData = pos + 8u;
        if (chunkSize > size - chunkData)
            return SetError(&error, "truncated WEM chunk");
        if (std::memcmp(data + pos, "fmt ", 4) == 0) {
            fmt = data + chunkData;
            fmtSize = chunkSize;
        } else if (std::memcmp(data + pos, "data", 4) == 0) {
            audio = data + chunkData;
            audioSize = chunkSize;
        }
        const size_t padded = size_t(chunkSize) + (chunkSize & 1u);
        if (padded > size - chunkData)
            break;
        pos = chunkData + padded;
    }
    if (fmt == nullptr || fmtSize < 16u || audio == nullptr || audioSize == 0u)
        return SetError(&error, "WEM is missing fmt or data chunk");

    const uint16_t formatTag = LeU16(fmt);
    const uint16_t channels = LeU16(fmt + 2u);
    const uint32_t sampleRate = LeU32(fmt + 4u);
    const uint32_t avgBytesPerSec = LeU32(fmt + 8u);
    const uint16_t blockAlign = LeU16(fmt + 12u);
    const uint16_t bitsPerSample = LeU16(fmt + 14u);

    if (channels < 1u || channels > 2u)
        return SetError(&error, "only mono or stereo WEM is supported");
    if (sampleRate < 8000u || sampleRate > 384000u)
        return SetError(&error, "WEM sample rate out of range");

    // 0xFFFF = Wwise Vorbis (reconstruct Ogg headers using optional override or embedded aoTuV 6.03 codebooks).
    if (formatTag == 0xFFFFu) {
        const uint8_t *cbPtr = kWwiseCodebooksAoTuV603;
        size_t cbSize = sizeof(kWwiseCodebooksAoTuV603);
        std::vector<uint8_t> overrideBytes;
        const std::string cbPath = ResolveWwiseCodebooksPath();
        if (!cbPath.empty()) {
            std::ifstream cbFile(std::filesystem::u8path(cbPath), std::ios::binary);
            if (cbFile) {
                cbFile.seekg(0, std::ios::end);
                const std::streamoff cbLen = cbFile.tellg();
                if (cbLen > 4 && cbLen <= 64ll * 1024ll * 1024ll) {
                    cbFile.seekg(0, std::ios::beg);
                    overrideBytes.resize(static_cast<size_t>(cbLen));
                    if (cbFile.read(reinterpret_cast<char *>(overrideBytes.data()), cbLen)) {
                        cbPtr = overrideBytes.data();
                        cbSize = overrideBytes.size();
                    }
                }
            }
        }
        std::vector<uint8_t> oggBytes;
        std::string reconErr;
        if (ReconstructWwiseVorbisToOgg(data, size, cbPtr, cbSize, oggBytes, reconErr)) {
            if (!DecodeOgg(oggBytes.data(), oggBytes.size(), out, error))
                return false;
            WemVorbisInfo vi;
            std::string ignored;
            if (ParseWemVorbisInfo(data, size, vi, ignored) && vi.totalPcmFrames > 0u &&
                out.FrameCount() > vi.totalPcmFrames) {
                out.samples.resize(size_t(vi.totalPcmFrames) * size_t(out.channels));
            }
            return true;
        }
        WemVorbisInfo vi;
        std::string ignored;
        (void)ParseWemVorbisInfo(data, size, vi, ignored);
        return SetError(&error, "Wwise Vorbis WEM reconstruction failed (0xFFFF, " + std::to_string(sampleRate) +
                                    "Hz " + std::to_string(channels) + "ch, pcmFrames=" +
                                    std::to_string(vi.totalPcmFrames) + "): " + reconErr);
    }

    // 0x0001 = PCM, 0xFFFE = Wwise WAVEFORMATEXTENSIBLE (raw PCM16/24/32/float in Starfield), 0x0003 = IEEE float.
    if (formatTag == 0x0001u || formatTag == 0xFFFEu || formatTag == 0x0003u) {
        const bool isFloat = (formatTag == 0x0003u) ||
                             (formatTag == 0xFFFEu && fmtSize >= 40u && LeU16(fmt + 24u) == 0x0003u);
        const size_t bytesPerSample = bitsPerSample / 8u;
        if (bytesPerSample == 0u || blockAlign != size_t(channels) * bytesPerSample)
            return SetError(&error, "WEM PCM/extensible header has non-PCM blockAlign (tag=0x" +
                                        std::to_string(formatTag) + ")");
        if (avgBytesPerSec != 0u && avgBytesPerSec != sampleRate * blockAlign)
            return SetError(&error, "WEM extensible avgBytesPerSec mismatch (compressed subformat)");
        const size_t sampleCount = audioSize / bytesPerSample;
        if (sampleCount == 0u)
            return SetError(&error, "WEM PCM data is empty");
        out.sampleRate = static_cast<int>(sampleRate);
        out.channels = static_cast<int>(channels);
        out.samples.resize(sampleCount);
        for (size_t i = 0; i < sampleCount; ++i) {
            const uint8_t *s = audio + i * bytesPerSample;
            if (isFloat && bitsPerSample == 32u) {
                float fv = 0.0f;
                std::memcpy(&fv, s, 4u);
                out.samples[i] = static_cast<int16_t>(std::clamp(fv, -1.0f, 1.0f) * 32767.0f);
            } else if (bitsPerSample == 8u) {
                out.samples[i] = static_cast<int16_t>((int(s[0]) - 128) * 256);
            } else if (bitsPerSample == 16u) {
                const uint16_t raw = LeU16(s);
                int16_t val = 0;
                std::memcpy(&val, &raw, 2u);
                out.samples[i] = val;
            } else if (bitsPerSample == 24u) {
                int32_t v = int32_t(s[0]) | (int32_t(s[1]) << 8) | (int32_t(s[2]) << 16);
                if (v & 0x800000)
                    v |= ~0xFFFFFF;
                out.samples[i] = static_cast<int16_t>(v >> 8);
            } else if (bitsPerSample == 32u) {
                const int32_t v = static_cast<int32_t>(LeU32(s));
                out.samples[i] = static_cast<int16_t>(v >> 16);
            } else {
                return SetError(&error, "unsupported WEM PCM bit depth " + std::to_string(bitsPerSample));
            }
        }
        return true;
    }

    if (formatTag == 0x0011u) {
        if (!DecodeImaAdpcmData(audio, audioSize, channels, blockAlign, out.samples))
            return SetError(&error, "failed to decode IMA-ADPCM WEM stream");
        out.sampleRate = static_cast<int>(sampleRate);
        out.channels = static_cast<int>(channels);
        return true;
    }
    if (formatTag == 0x0002u) {
        if (!DecodeMsAdpcmData(audio, audioSize, channels, blockAlign, out.samples))
            return SetError(&error, "failed to decode MS-ADPCM WEM stream");
        out.sampleRate = static_cast<int>(sampleRate);
        out.channels = static_cast<int>(channels);
        return true;
    }

    return SetError(&error, "unsupported WEM format tag " + std::to_string(formatTag));
}

bool DecodeAudioMemory(const uint8_t *data, size_t size, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    if (data == nullptr || size < 4)
        return SetError(&error, "empty or truncated audio data");
    if (IsFuzData(data, size)) {
        std::vector<uint8_t> audioBytes;
        std::vector<uint8_t> lipBytes;
        if (!ExtractFuzPayload(data, size, audioBytes, lipBytes, error))
            return false;
        // Guard against pathological nested FUZE payloads.
        if (IsFuzData(audioBytes.data(), audioBytes.size()))
            return SetError(&error, "nested FUZE container is not allowed");
        PcmClip decoded;
        if (!DecodeAudioMemory(audioBytes.data(), audioBytes.size(), decoded, error)) {
            out = std::move(decoded);
            return false;
        }
        out = std::move(decoded);
        if (!lipBytes.empty()) {
            std::string lipError;
            if (!ParseLipSync(lipBytes.data(), lipBytes.size(), out.lipTrack, &lipError))
                out.lipTrack = LipSyncTrack{}; // malformed lip payload falls back to RMS loudness
        }
        return true;
    }
    if (IsXwmData(data, size))
        return DecodeXwm(data, size, out, error);
    if (size >= 4 && std::memcmp(data, "fLaC", 4) == 0)
        return DecodeFlac(data, size, out, error);
    if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WAVE", 4) == 0) {
        if (DecodeWav(data, size, out, error))
            return true;
        return DecodeWem(data, size, out, error);
    }
    if (std::memcmp(data, "OggS", 4) == 0)
        return DecodeOgg(data, size, out, error);
    if ((size >= 3 && std::memcmp(data, "ID3", 3) == 0) ||
        (data[0] == 0xff && (data[1] & 0xe0) == 0xe0))
        return DecodeMp3(data, size, out, error);
    return SetError(&error, "unsupported audio format (expected WAV/WEM, XWMA, FUZE, FLAC, OggS or MP3)");
}

bool LoadAudioFile(const std::string &path, PcmClip &out, std::string &error)
{
    out = PcmClip{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return SetError(&error, "cannot open audio file '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || static_cast<uint64_t>(length) > 256ull * 1024ull * 1024ull)
        return SetError(&error, "audio file '" + path + "' has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return SetError(&error, "failed to read audio file '" + path + "'");
    if (!DecodeAudioMemory(bytes.data(), bytes.size(), out, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

struct AudioEngine::Impl {
    OpenALApi al;
    struct Sound {
        PcmClip clip;
        ALuint buffer = 0;
    };
    struct Voice {
        ALuint source = 0;
        bool active = false;
        bool loop = false;
        bool speech = false;
        bool occluded = false;
        float volume = 1.0f;
        SoundHandle sound = 0;
        ALuint filter = 0;
        std::chrono::steady_clock::time_point startTime{};
    };
    struct StreamVoice {
        ALuint source = 0;
        SoundHandle sound = 0;
        float volume = 1.0f;
        bool loop = false;
        bool active = false;
        bool eosQueued = false;
        size_t queued = 0;
        size_t chunkFrames = 0;
        StreamRingCursor cursor;
        std::vector<ALuint> buffers;
    };

    ALCdevice *device = nullptr;
    ALCcontext *context = nullptr;
    bool initialized = false;
    bool hasDevice = false;
    std::string backendName = "headless (not initialized)";
    std::string lastError;
    float masterVolume = 1.0f;
    Vec3 listenerPos{};
    Vec3 listenerForward{0.0f, 0.0f, -1.0f};
    Vec3 listenerUp{0.0f, 1.0f, 0.0f};
    std::vector<Sound> sounds;
    std::vector<Voice> voices;
    std::vector<StreamVoice> streams;
    AudioZone zone = AudioZone::Exterior;
    bool underwater = false;
    ALuint reverbEffect = 0;
    ALuint reverbSlot = 0;
    MusicLibrary music;
    std::string musicStatus = "not scanned";
    std::unordered_map<std::string, SoundHandle> sfxCache;
    int sfxTriggers = 0;
    int sfxPlayed = 0;
    int sfxMissing = 0;

    void ApplyListener()
    {
        if (!hasDevice)
            return;
        al.alListener3f(AL_POSITION, listenerPos.x, listenerPos.y, listenerPos.z);
        const ALfloat orientation[6] = {listenerForward.x, listenerForward.y, listenerForward.z,
                                        listenerUp.x,      listenerUp.y,      listenerUp.z};
        al.alListenerfv(AL_ORIENTATION, orientation);
    }

    void ApplyVoiceGain(Voice &voice)
    {
        if (!hasDevice || !voice.active || voice.source == 0)
            return;
        al.alSourcef(voice.source, AL_GAIN, voice.volume * masterVolume);
    }

    void ApplyEfxReverbPreset()
    {
        if (!hasDevice || !al.efxSupported || reverbEffect == 0 || reverbSlot == 0)
            return;
        al.alGetError();
        const EfxReverbPreset p = EfxReverbPresetForZone(zone);
        al.alEffecti(reverbEffect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
        al.alEffectf(reverbEffect, AL_REVERB_DENSITY, p.density);
        al.alEffectf(reverbEffect, AL_REVERB_DIFFUSION, p.diffusion);
        al.alEffectf(reverbEffect, AL_REVERB_GAIN, p.gain);
        al.alEffectf(reverbEffect, AL_REVERB_GAINHF, p.gainHF);
        al.alEffectf(reverbEffect, AL_REVERB_DECAY_TIME, p.decayTime);
        al.alEffectf(reverbEffect, AL_REVERB_DECAY_HFRATIO, p.decayHFRatio);
        al.alEffectf(reverbEffect, AL_REVERB_REFLECTIONS_GAIN, p.reflectionsGain);
        al.alEffectf(reverbEffect, AL_REVERB_REFLECTIONS_DELAY, p.reflectionsDelay);
        al.alEffectf(reverbEffect, AL_REVERB_LATE_REVERB_GAIN, p.lateReverbGain);
        al.alEffectf(reverbEffect, AL_REVERB_LATE_REVERB_DELAY, p.lateReverbDelay);
        al.alEffectf(reverbEffect, AL_REVERB_AIR_ABSORPTION_GAINHF, p.airAbsorptionGainHF);
        al.alEffectf(reverbEffect, AL_REVERB_ROOM_ROLLOFF_FACTOR, p.roomRolloffFactor);
        if (reverbSlot != 0)
            al.alAuxiliaryEffectSloti(reverbSlot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(reverbEffect));
        (void)al.alGetError();
    }

    void ApplyVoiceLowPass(Voice &voice)
    {
        if (!hasDevice || !al.efxSupported || !voice.active || voice.source == 0)
            return;
        const float gainHF = LowPassGainHF(underwater, voice.occluded);
        if (gainHF >= 0.999f) {
            if (voice.filter != 0) {
                al.alSourcei(voice.source, AL_DIRECT_FILTER, 0);
                al.alDeleteFilters(1, &voice.filter);
                voice.filter = 0;
            }
            return;
        }
        if (voice.filter == 0) {
            al.alGenFilters(1, &voice.filter);
            if (voice.filter == 0)
                return;
            al.alFilteri(voice.filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
            al.alFilterf(voice.filter, AL_LOWPASS_GAIN, 1.0f);
        }
        al.alFilterf(voice.filter, AL_LOWPASS_GAINHF, gainHF);
        al.alSourcei(voice.source, AL_DIRECT_FILTER, static_cast<ALint>(voice.filter));
    }

    void ApplySourceEfx(ALuint source)
    {
        if (!hasDevice || !al.efxSupported || source == 0 || reverbSlot == 0)
            return;
        al.alGetError();
        // EFX: alSource3i(AL_AUXILIARY_SEND_FILTER, sendIndex, slot, filter). Some Creative
        // OpenAL32 builds validate the legacy reversed order, so fall back to it.
        al.alSource3i(source, AL_AUXILIARY_SEND_FILTER, 0, static_cast<ALint>(reverbSlot), AL_FILTER_NULL);
        if (al.alGetError() != AL_NO_ERROR) {
            al.alSource3i(source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(reverbSlot), 0, AL_FILTER_NULL);
            (void)al.alGetError();
        }
    }

    void DestroyVoiceFilter(Voice &voice)
    {
        if (voice.filter != 0 && hasDevice && al.efxSupported) {
            if (voice.source != 0)
                al.alSourcei(voice.source, AL_DIRECT_FILTER, 0);
            al.alDeleteFilters(1, &voice.filter);
        }
        voice.filter = 0;
    }

    SoundHandle RegisterClip(PcmClip clip, std::string *error)
    {
        ALuint buffer = 0;
        if (hasDevice) {
            al.alGetError();
            al.alGenBuffers(1, &buffer);
            if (buffer == 0 || al.alGetError() != AL_NO_ERROR)
                return SetError(error, "OpenAL alGenBuffers failed"), 0;
            const ALenum format = clip.channels == 1 ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
            const size_t byteCount = clip.samples.size() * sizeof(int16_t);
            if (byteCount > size_t(std::numeric_limits<ALsizei>::max())) {
                al.alDeleteBuffers(1, &buffer);
                return SetError(error, "decoded audio is too large for OpenAL"), 0;
            }
            al.alBufferData(buffer, format, clip.samples.data(), static_cast<ALsizei>(byteCount),
                            clip.sampleRate);
            if (al.alGetError() != AL_NO_ERROR) {
                al.alDeleteBuffers(1, &buffer);
                return SetError(error, "OpenAL alBufferData failed"), 0;
            }
        }
        Sound sound;
        sound.clip = std::move(clip);
        sound.buffer = buffer;
        sounds.push_back(std::move(sound));
        return static_cast<SoundHandle>(sounds.size());
    }
};

bool AudioEngine::SupportsXwmaDecoding()
{
#if defined(_WIN32)
    // Runtime probe: Windows N editions may lack Media Foundation DLLs.
    static const bool available = [] {
        HMODULE mfplat = LoadLibraryA("mfplat.dll");
        HMODULE mfreadwrite = LoadLibraryA("mfreadwrite.dll");
        const bool ok = mfplat != nullptr && mfreadwrite != nullptr;
        if (mfreadwrite != nullptr)
            FreeLibrary(mfreadwrite);
        if (mfplat != nullptr)
            FreeLibrary(mfplat);
        return ok;
    }();
    return available;
#else
    // No clean-room WMAv2 (0x0161) / WMA Pro (0x0162) + dpds decoder is bundled.
    return false;
#endif
}

AudioEngine::AudioEngine() : mImpl(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() { Shutdown(); }

bool AudioEngine::Initialize(std::string *statusOut)
{
    if (mImpl->initialized)
        return true;
    mImpl->initialized = true;
    mImpl->hasDevice = false;
    mImpl->lastError.clear();
    mImpl->backendName = "headless (no audio device)";
    mImpl->sounds.clear();
    mImpl->voices.clear();

    if (AudioDisabledByEnv()) {
        mImpl->lastError = "audio disabled by OPENCK_AUDIO_DISABLE";
        mImpl->backendName = "headless (disabled by OPENCK_AUDIO_DISABLE)";
        if (statusOut != nullptr)
            *statusOut = mImpl->lastError;
        return true;
    }

    std::string loadError;
    if (!mImpl->al.Load(loadError)) {
        mImpl->lastError = loadError;
        mImpl->backendName = "headless (" + loadError + ")";
        if (statusOut != nullptr)
            *statusOut = mImpl->lastError;
        return true;
    }
    ALCdevice *device = mImpl->al.alcOpenDevice(nullptr);
    if (device == nullptr) {
        mImpl->lastError = "OpenAL could not open an audio device";
        mImpl->backendName = "headless (OpenAL device unavailable)";
        mImpl->al.Unload();
        if (statusOut != nullptr)
            *statusOut = mImpl->lastError;
        return true;
    }
    // Request EFX auxiliary sends up front (ALC_MAX_AUXILIARY_SENDS); ignored by non-EFX drivers.
    const ALCint contextAttrs[] = {0x20003, 2, 0};
    ALCcontext *context = mImpl->al.alcCreateContext(device, contextAttrs);
    if (context == nullptr || !mImpl->al.alcMakeContextCurrent(context)) {
        if (context != nullptr)
            mImpl->al.alcDestroyContext(context);
        mImpl->al.alcCloseDevice(device);
        mImpl->al.Unload();
        mImpl->lastError = "OpenAL context creation failed";
        mImpl->backendName = "headless (OpenAL context unavailable)";
        if (statusOut != nullptr)
            *statusOut = mImpl->lastError;
        return true;
    }
    mImpl->device = device;
    mImpl->context = context;
    mImpl->hasDevice = true;
    mImpl->backendName = "OpenAL 1.1 (dynamic: " + mImpl->al.loadedName + ")";
    mImpl->lastError.clear();
    mImpl->al.alGetError();
    mImpl->ApplyListener();
    mImpl->al.ResolveEfx(device);
    if (mImpl->al.efxSupported) {
        mImpl->al.alGenEffects(1, &mImpl->reverbEffect);
        mImpl->al.alGenAuxiliaryEffectSlots(1, &mImpl->reverbSlot);
        if (mImpl->reverbEffect != 0 && mImpl->reverbSlot != 0) {
            mImpl->al.alGetError();
            mImpl->al.alEffecti(mImpl->reverbEffect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
            mImpl->al.alAuxiliaryEffectSloti(mImpl->reverbSlot, AL_EFFECTSLOT_EFFECT,
                                             static_cast<ALint>(mImpl->reverbEffect));
            mImpl->al.alGetError();
            mImpl->ApplyEfxReverbPreset();
        } else {
            if (mImpl->reverbEffect != 0) mImpl->al.alDeleteEffects(1, &mImpl->reverbEffect);
            if (mImpl->reverbSlot != 0) mImpl->al.alDeleteAuxiliaryEffectSlots(1, &mImpl->reverbSlot);
            mImpl->reverbEffect = 0;
            mImpl->reverbSlot = 0;
        }
    }
    mImpl->backendName += mImpl->reverbEffect != 0 ? " +EFX" : " (no EFX)";
    if (statusOut != nullptr)
        *statusOut = mImpl->backendName;
    return true;
}

void AudioEngine::Shutdown()
{
    if (!mImpl)
        return;
    if (!mImpl->initialized && !mImpl->hasDevice && mImpl->al.module == nullptr)
        return;
    if (mImpl->hasDevice) {
        for (Impl::StreamVoice &stream : mImpl->streams) {
            if (stream.source != 0) {
                mImpl->al.alSourceStop(stream.source);
                if (mImpl->al.alSourceQueueBuffers != nullptr)
                    mImpl->al.alSourceQueueBuffers(stream.source, 0, nullptr);
                mImpl->al.alDeleteSources(1, &stream.source);
            }
            for (ALuint b : stream.buffers) {
                if (b != 0)
                    mImpl->al.alDeleteBuffers(1, &b);
            }
        }
        mImpl->streams.clear();
        for (Impl::Voice &voice : mImpl->voices) {
            if (voice.active && voice.source != 0) {
                mImpl->al.alSourceStop(voice.source);
                mImpl->al.alSourcei(voice.source, AL_BUFFER, 0);
                mImpl->DestroyVoiceFilter(voice);
                mImpl->al.alDeleteSources(1, &voice.source);
            }
            voice.active = false;
            voice.source = 0;
        }
        for (Impl::Sound &sound : mImpl->sounds) {
            if (sound.buffer != 0) {
                mImpl->al.alDeleteBuffers(1, &sound.buffer);
                sound.buffer = 0;
            }
        }
        if (mImpl->reverbSlot != 0) {
            mImpl->al.alAuxiliaryEffectSloti(mImpl->reverbSlot, AL_EFFECTSLOT_EFFECT, 0);
            mImpl->al.alDeleteAuxiliaryEffectSlots(1, &mImpl->reverbSlot);
            mImpl->reverbSlot = 0;
        }
        if (mImpl->reverbEffect != 0) {
            mImpl->al.alDeleteEffects(1, &mImpl->reverbEffect);
            mImpl->reverbEffect = 0;
        }
        if (mImpl->context != nullptr) {
            mImpl->al.alcMakeContextCurrent(nullptr);
            mImpl->al.alcDestroyContext(mImpl->context);
            mImpl->context = nullptr;
        }
        if (mImpl->device != nullptr) {
            mImpl->al.alcCloseDevice(mImpl->device);
            mImpl->device = nullptr;
        }
    }
    mImpl->voices.clear();
    mImpl->streams.clear();
    mImpl->sounds.clear();
    mImpl->reverbEffect = 0;
    mImpl->reverbSlot = 0;
    mImpl->underwater = false;
    mImpl->zone = AudioZone::Exterior;
    mImpl->al.Unload();
    mImpl->hasDevice = false;
    mImpl->initialized = false;
    mImpl->backendName = "headless (not initialized)";
}

bool AudioEngine::IsInitialized() const { return mImpl->initialized; }
bool AudioEngine::HasDevice() const { return mImpl->hasDevice; }
const std::string &AudioEngine::BackendName() const { return mImpl->backendName; }
const std::string &AudioEngine::LastError() const { return mImpl->lastError; }

void AudioEngine::SetListenerPosition(Vec3 position)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        return;
    mImpl->listenerPos = position;
    mImpl->ApplyListener();
}

void AudioEngine::SetListenerOrientation(Vec3 forward, Vec3 up)
{
    const float fl = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
    const float ul = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
    if (!std::isfinite(fl) || !std::isfinite(ul) || fl <= 1.0e-6f || ul <= 1.0e-6f)
        return;
    mImpl->listenerForward = {forward.x / fl, forward.y / fl, forward.z / fl};
    mImpl->listenerUp = {up.x / ul, up.y / ul, up.z / ul};
    mImpl->ApplyListener();
}

AudioEngine::SoundHandle AudioEngine::LoadSoundFromMemory(const std::vector<uint8_t> &bytes, std::string *error)
{
    if (!mImpl->initialized)
        return SetError(error, "AudioEngine is not initialized"), 0;
    PcmClip clip;
    std::string decodeError;
    if (!DecodeAudioMemory(bytes.data(), bytes.size(), clip, decodeError))
        return SetError(error, decodeError), 0;
    return mImpl->RegisterClip(std::move(clip), error);
}

AudioEngine::SoundHandle AudioEngine::LoadSoundFile(const std::string &path, std::string *error)
{
    if (!mImpl->initialized)
        return SetError(error, "AudioEngine is not initialized"), 0;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return SetError(error, "cannot open audio file '" + path + "'"), 0;
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || static_cast<uint64_t>(length) > 256ull * 1024ull * 1024ull)
        return SetError(error, "audio file '" + path + "' has an invalid size"), 0;
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), length))
        return SetError(error, "failed to read audio file '" + path + "'"), 0;
    std::string localError;
    const SoundHandle handle = LoadSoundFromMemory(bytes, &localError);
    if (handle == 0) {
        if (error != nullptr)
            *error = path + ": " + localError;
        return 0;
    }
    return handle;
}

const PcmClip *AudioEngine::GetClip(SoundHandle sound) const
{
    if (sound == 0 || sound > mImpl->sounds.size())
        return nullptr;
    return &mImpl->sounds[sound - 1].clip;
}

AudioEngine::VoiceHandle AudioEngine::Play(SoundHandle sound, Vec3 position, float volume, bool loop,
                                             bool relative)
{
    if (!mImpl->initialized) {
        mImpl->lastError = "AudioEngine is not initialized";
        return 0;
    }
    if (!mImpl->hasDevice) {
        mImpl->lastError = "no audio device (headless audio mode)";
        return 0;
    }
    if (sound == 0 || sound > mImpl->sounds.size() || mImpl->sounds[sound - 1].buffer == 0) {
        mImpl->lastError = "invalid sound handle";
        return 0;
    }
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
        !std::isfinite(volume)) {
        mImpl->lastError = "invalid voice position or volume";
        return 0;
    }
    size_t slot = mImpl->voices.size();
    for (size_t i = 0; i < mImpl->voices.size(); ++i) {
        if (!mImpl->voices[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == mImpl->voices.size()) {
        if (mImpl->voices.size() >= 64) {
            mImpl->lastError = "voice limit reached";
            return 0;
        }
        mImpl->voices.push_back(Impl::Voice{});
    }
    ALuint source = 0;
    mImpl->al.alGetError();
    mImpl->al.alGenSources(1, &source);
    if (source == 0 || mImpl->al.alGetError() != AL_NO_ERROR) {
        mImpl->lastError = "OpenAL alGenSources failed";
        return 0;
    }
    Impl::Voice &voice = mImpl->voices[slot];
    voice.source = source;
    voice.active = true;
    voice.loop = loop;
    voice.speech = false;
    voice.volume = std::max(0.0f, volume);
    voice.sound = sound;
    voice.startTime = std::chrono::steady_clock::now();
    mImpl->al.alSourcei(source, AL_BUFFER, static_cast<ALint>(mImpl->sounds[sound - 1].buffer));
    mImpl->al.alSourcei(source, AL_SOURCE_RELATIVE, relative ? 1 : 0);
    if (relative) {
        mImpl->al.alSource3f(source, AL_POSITION, 0.0f, 0.0f, 0.0f);
    } else {
        mImpl->al.alSource3f(source, AL_POSITION, position.x, position.y, position.z);
    }
    mImpl->al.alSourcei(source, AL_LOOPING, loop ? 1 : 0);
    mImpl->al.alSourcef(source, AL_GAIN, voice.volume * mImpl->masterVolume);
    mImpl->ApplySourceEfx(source);
    if (mImpl->underwater || voice.occluded)
        mImpl->ApplyVoiceLowPass(voice);
    mImpl->al.alSourcePlay(source);
    if (mImpl->al.alGetError() != AL_NO_ERROR) {
        mImpl->al.alDeleteSources(1, &source);
        voice = Impl::Voice{};
        mImpl->lastError = "OpenAL failed to start voice";
        return 0;
    }
    return static_cast<VoiceHandle>(slot + 1);
}

void AudioEngine::Stop(VoiceHandle voiceHandle)
{
    if (!mImpl->hasDevice || voiceHandle == 0 || voiceHandle > mImpl->voices.size())
        return;
    Impl::Voice &voice = mImpl->voices[voiceHandle - 1];
    if (!voice.active || voice.source == 0)
        return;
    mImpl->al.alSourceStop(voice.source);
    mImpl->al.alSourcei(voice.source, AL_BUFFER, 0);
    mImpl->DestroyVoiceFilter(voice);
    mImpl->al.alDeleteSources(1, &voice.source);
    voice = Impl::Voice{};
}

void AudioEngine::SetVoiceVolume(VoiceHandle voiceHandle, float volume)
{
    if (!std::isfinite(volume) || voiceHandle == 0 || voiceHandle > mImpl->voices.size())
        return;
    Impl::Voice &voice = mImpl->voices[voiceHandle - 1];
    if (!voice.active)
        return;
    voice.volume = std::max(0.0f, volume);
    mImpl->ApplyVoiceGain(voice);
}

void AudioEngine::SetMasterVolume(float volume)
{
    if (!std::isfinite(volume))
        return;
    mImpl->masterVolume = std::max(0.0f, volume);
    for (Impl::Voice &voice : mImpl->voices)
        mImpl->ApplyVoiceGain(voice);
}

float AudioEngine::MasterVolume() const { return mImpl->masterVolume; }

void AudioEngine::ScanMusicLibrary(const std::string &dataDirPath)
{
    mImpl->music = MusicLibrary{};
    auto scan = [](const std::filesystem::path &dir, std::vector<std::string> &out) {
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec))
            return;
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fileEc;
            if (!it->is_regular_file(fileEc))
                continue;
            std::string ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".mp3")
                out.push_back(it->path().generic_u8string());
        }
        std::sort(out.begin(), out.end());
    };
    if (!dataDirPath.empty()) {
        const std::filesystem::path base = std::filesystem::u8path(dataDirPath);
        scan(base / "Music" / "Explore", mImpl->music.exploreTracks);
        scan(base / "Music" / "Battle", mImpl->music.battleTracks);
    }
    mImpl->musicStatus = "explore=" + std::to_string(mImpl->music.exploreTracks.size()) +
                         " battle=" + std::to_string(mImpl->music.battleTracks.size()) +
                         " mp3_decoder=minimp3";
}

const AudioEngine::MusicLibrary &AudioEngine::MusicLibraryInfo() const { return mImpl->music; }
const std::string &AudioEngine::MusicStatus() const { return mImpl->musicStatus; }

bool AudioEngine::TriggerSfx(const std::string &basePath, Vec3 position, float volume, bool relative)
{
    ++mImpl->sfxTriggers;
    if (!mImpl->initialized || !mImpl->hasDevice || basePath.empty())
        return false;
    std::error_code ec;
    std::vector<std::filesystem::path> candidates;
    const std::filesystem::path base = std::filesystem::u8path(basePath);
    const std::string ext = base.extension().string();
    if (!ext.empty()) {
        candidates.push_back(base);
    } else {
        candidates.push_back(std::filesystem::path(base.u8string() + ".wav"));
        candidates.push_back(std::filesystem::path(base.u8string() + ".ogg"));
    }
    std::string found;
    for (const auto &candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate, ec)) {
            found = candidate.u8string();
            break;
        }
    }
    SoundHandle handle = 0;
    if (found.empty()) {
        const std::string builtinId = CanonicalBuiltinSfxId(basePath);
        if (builtinId.empty()) {
            ++mImpl->sfxMissing;
            return false;
        }
        const std::string cacheKey = "builtin:" + builtinId;
        const auto cacheIt = mImpl->sfxCache.find(cacheKey);
        if (cacheIt != mImpl->sfxCache.end()) {
            handle = cacheIt->second;
        } else {
            PcmClip clip;
            std::string error;
            if (!SynthesizeBuiltinSfx(builtinId, clip)) {
                ++mImpl->sfxMissing;
                return false;
            }
            handle = mImpl->RegisterClip(std::move(clip), &error);
            if (handle == 0) {
                ++mImpl->sfxMissing;
                return false;
            }
            mImpl->sfxCache[cacheKey] = handle;
        }
    } else {
        const auto cacheIt = mImpl->sfxCache.find(found);
        if (cacheIt != mImpl->sfxCache.end()) {
            handle = cacheIt->second;
        } else {
            std::string error;
            handle = LoadSoundFile(found, &error);
            if (handle == 0) {
                ++mImpl->sfxMissing;
                return false;
            }
            mImpl->sfxCache[found] = handle;
        }
    }
    const AudioEngine::VoiceHandle played = Play(handle, position, volume, false, relative);
    if (played == 0) {
        ++mImpl->sfxMissing;
        return false;
    }
    if (played <= mImpl->voices.size())
        mImpl->voices[played - 1].speech = relative;
    ++mImpl->sfxPlayed;
    return true;
}

float ComputeClipLoudness(const PcmClip &clip, float timeSeconds, float windowSeconds)
{
    if (clip.sampleRate <= 0 || clip.channels <= 0 || clip.samples.empty() || !std::isfinite(timeSeconds) ||
        !std::isfinite(windowSeconds) || timeSeconds < 0.0f || windowSeconds <= 0.0f)
        return 0.0f;
    const size_t frames = clip.FrameCount();
    const size_t channels = static_cast<size_t>(clip.channels);
    const double rate = static_cast<double>(clip.sampleRate);
    const size_t startFrame = static_cast<size_t>(static_cast<double>(timeSeconds) * rate);
    if (startFrame >= frames)
        return 0.0f;
    const size_t windowFrames =
        std::max<size_t>(1, static_cast<size_t>(static_cast<double>(windowSeconds) * rate));
    const size_t endFrame = std::min(frames, startFrame + windowFrames);
    double sumSquares = 0.0;
    size_t count = 0;
    for (size_t f = startFrame; f < endFrame; ++f) {
        for (size_t c = 0; c < channels; ++c) {
            const double sample = static_cast<double>(clip.samples[f * channels + c]) / 32768.0;
            sumSquares += sample * sample;
            ++count;
        }
    }
    if (count == 0)
        return 0.0f;
    return static_cast<float>(std::clamp(std::sqrt(sumSquares / static_cast<double>(count)), 0.0, 1.0));
}

float AudioEngine::VoiceLoudness() const
{
    if (!mImpl->initialized || !mImpl->hasDevice)
        return 0.0f;
    const auto now = std::chrono::steady_clock::now();
    float loudest = 0.0f;
    for (const Impl::Voice &voice : mImpl->voices) {
        if (!voice.active || !voice.speech || voice.source == 0 || voice.sound == 0 ||
            voice.sound > mImpl->sounds.size())
            continue;
        const PcmClip &clip = mImpl->sounds[voice.sound - 1].clip;
        const float elapsed =
            std::chrono::duration_cast<std::chrono::duration<float>>(now - voice.startTime).count();
        if (elapsed < 0.0f)
            continue;
        const float duration = clip.DurationSeconds();
        if (duration <= 0.0f)
            continue;
        if (!voice.loop && elapsed > duration)
            continue;
        const float t = voice.loop ? std::fmod(elapsed, duration) : elapsed;
        loudest = std::max(loudest, ComputeClipLoudness(clip, t));
    }
    return std::clamp(loudest, 0.0f, 1.0f);
}

VoiceVisemeState AudioEngine::VoiceViseme() const
{
    VoiceVisemeState result;
    if (!mImpl->initialized || !mImpl->hasDevice)
        return result;
    const auto now = std::chrono::steady_clock::now();
    for (const Impl::Voice &voice : mImpl->voices) {
        if (!voice.active || !voice.speech || voice.source == 0 || voice.sound == 0 ||
            voice.sound > mImpl->sounds.size())
            continue;
        const PcmClip &clip = mImpl->sounds[voice.sound - 1].clip;
        if (!clip.lipTrack.valid)
            continue;
        const float elapsed =
            std::chrono::duration_cast<std::chrono::duration<float>>(now - voice.startTime).count();
        if (elapsed < 0.0f)
            continue;
        const float duration = clip.DurationSeconds();
        if (duration <= 0.0f)
            continue;
        if (!voice.loop && elapsed > duration)
            continue;
        const float t = voice.loop ? std::fmod(elapsed, duration) : elapsed;
        const LipVisemeSample sample = clip.lipTrack.Sample(t);
        if (!sample.valid)
            continue;
        if (!result.valid || sample.jaw > result.jaw) {
            result.valid = true;
            result.jaw = sample.jaw;
            result.topSlot = sample.topSlot;
            result.topWeight = sample.topWeight;
        }
    }
    return result;
}

void AudioEngine::SetAcousticZone(AudioZone zone)
{
    if (mImpl->zone == zone)
        return;
    mImpl->zone = zone;
    mImpl->ApplyEfxReverbPreset();
}

AudioZone AudioEngine::AcousticZone() const { return mImpl->zone; }

bool AudioEngine::HasEfx() const
{
    return mImpl->initialized && mImpl->hasDevice && mImpl->al.efxSupported &&
           mImpl->reverbEffect != 0 && mImpl->reverbSlot != 0;
}

void AudioEngine::SetUnderwater(bool underwater)
{
    if (mImpl->underwater == underwater)
        return;
    mImpl->underwater = underwater;
    if (!mImpl->hasDevice || !mImpl->initialized)
        return;
    for (Impl::Voice &voice : mImpl->voices) {
        if (voice.active)
            mImpl->ApplyVoiceLowPass(voice);
    }
}

bool AudioEngine::Underwater() const { return mImpl->underwater; }

void AudioEngine::SetVoiceOccluded(VoiceHandle voiceHandle, bool occluded)
{
    if (voiceHandle == 0 || voiceHandle > mImpl->voices.size())
        return;
    Impl::Voice &voice = mImpl->voices[voiceHandle - 1];
    if (!voice.active || voice.occluded == occluded)
        return;
    voice.occluded = occluded;
    mImpl->ApplyVoiceLowPass(voice);
}

namespace {
void UploadStreamChunk(const OpenALApi &al, const PcmClip &clip, const StreamChunk &chunk, ALuint buffer)
{
    const size_t channels = clip.channels == 1 ? 1 : 2;
    if (chunk.startFrame >= clip.FrameCount() || clip.channels <= 0)
        return;
    const size_t frames = std::min(chunk.frameCount, clip.FrameCount() - chunk.startFrame);
    const size_t sampleOffset = chunk.startFrame * static_cast<size_t>(clip.channels);
    const size_t sampleCount = frames * channels;
    if (sampleCount == 0 || sampleOffset + sampleCount > clip.samples.size())
        return;
    const ALenum format = channels == 1 ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
    al.alBufferData(buffer, format, clip.samples.data() + sampleOffset,
                    static_cast<ALsizei>(sampleCount * sizeof(int16_t)), static_cast<ALint>(clip.sampleRate));
}
} // namespace

AudioEngine::StreamHandle AudioEngine::PlayStreaming(SoundHandle sound, float volume, bool loop, bool relative)
{
    mImpl->lastError.clear();
    if (!mImpl->initialized || !mImpl->hasDevice) {
        mImpl->lastError = "AudioEngine is not initialized or has no device";
        return 0;
    }
    if (mImpl->al.alSourceQueueBuffers == nullptr || mImpl->al.alSourceUnqueueBuffers == nullptr ||
        mImpl->al.alGetSourcei == nullptr) {
        mImpl->lastError = "OpenAL queued-buffer streaming unavailable";
        return 0;
    }
    if (sound == 0 || sound > mImpl->sounds.size() || mImpl->sounds[sound - 1].clip.FrameCount() == 0) {
        mImpl->lastError = "invalid streaming sound handle";
        return 0;
    }
    if (!std::isfinite(volume)) {
        mImpl->lastError = "invalid stream volume";
        return 0;
    }
    const PcmClip &clip = mImpl->sounds[sound - 1].clip;
    constexpr size_t kStreamBuffers = 4;
    const size_t chunkFrames = std::clamp<size_t>(static_cast<size_t>(clip.sampleRate) / 8, 1024, 16384);
    size_t slot = mImpl->streams.size();
    for (size_t i = 0; i < mImpl->streams.size(); ++i) {
        if (!mImpl->streams[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == mImpl->streams.size())
        mImpl->streams.push_back(Impl::StreamVoice{});
    Impl::StreamVoice &stream = mImpl->streams[slot];
    if (stream.source != 0)
        StopStreaming(static_cast<StreamHandle>(slot + 1));
    ALuint source = 0;
    mImpl->al.alGetError();
    mImpl->al.alGenSources(1, &source);
    if (source == 0 || mImpl->al.alGetError() != AL_NO_ERROR) {
        mImpl->lastError = "OpenAL alGenSources failed (stream)";
        return 0;
    }
    stream.source = source;
    stream.sound = sound;
    stream.volume = std::max(0.0f, volume);
    stream.loop = loop;
    stream.eosQueued = false;
    stream.queued = 0;
    stream.chunkFrames = chunkFrames;
    stream.cursor.Reset(clip.FrameCount(), chunkFrames, loop);
    stream.buffers.resize(kStreamBuffers, 0);
    mImpl->al.alGenBuffers(static_cast<ALsizei>(kStreamBuffers), stream.buffers.data());
    mImpl->al.alSourcef(source, AL_GAIN, stream.volume * mImpl->masterVolume);
    mImpl->al.alSourcei(source, AL_SOURCE_RELATIVE, relative ? 1 : 0);
    if (relative) {
        mImpl->al.alSource3f(source, AL_POSITION, 0.0f, 0.0f, 0.0f);
    } else {
        mImpl->al.alSource3f(source, AL_POSITION, 0.0f, 0.0f, 0.0f);
    }
    mImpl->al.alSourcei(source, AL_LOOPING, 0); // looping handled by the ring cursor
    mImpl->ApplySourceEfx(source);
    stream.active = true;
    for (size_t i = 0; i < kStreamBuffers; ++i) {
        StreamChunk chunk;
        if (!stream.cursor.Next(chunk)) {
            stream.eosQueued = true;
            break;
        }
        UploadStreamChunk(mImpl->al, clip, chunk, stream.buffers[i]);
        mImpl->al.alSourceQueueBuffers(source, 1, &stream.buffers[i]);
        ++stream.queued;
    }
    if (stream.queued == 0) {
        StopStreaming(static_cast<StreamHandle>(slot + 1));
        mImpl->lastError = "stream produced no audio chunks";
        return 0;
    }
    mImpl->al.alSourcePlay(source);
    if (mImpl->al.alGetError() != AL_NO_ERROR) {
        StopStreaming(static_cast<StreamHandle>(slot + 1));
        mImpl->lastError = "OpenAL failed to start stream";
        return 0;
    }
    return static_cast<StreamHandle>(slot + 1);
}

void AudioEngine::StopStreaming(StreamHandle streamHandle)
{
    if (!mImpl->hasDevice || streamHandle == 0 || streamHandle > mImpl->streams.size())
        return;
    Impl::StreamVoice &stream = mImpl->streams[streamHandle - 1];
    if (stream.source != 0) {
        mImpl->al.alSourceStop(stream.source);
        if (mImpl->al.alSourceUnqueueBuffers != nullptr) {
            while (stream.queued > 0) {
                ALuint discarded = 0;
                mImpl->al.alSourceUnqueueBuffers(stream.source, 1, &discarded);
                --stream.queued;
            }
        }
        mImpl->al.alSourcei(stream.source, AL_BUFFER, 0);
        mImpl->al.alDeleteSources(1, &stream.source);
    }
    for (ALuint buffer : stream.buffers) {
        if (buffer != 0)
            mImpl->al.alDeleteBuffers(1, &buffer);
    }
    stream = Impl::StreamVoice{};
}

void AudioEngine::SetStreamVolume(StreamHandle streamHandle, float volume)
{
    if (!std::isfinite(volume) || streamHandle == 0 || streamHandle > mImpl->streams.size())
        return;
    Impl::StreamVoice &stream = mImpl->streams[streamHandle - 1];
    if (!stream.active || stream.source == 0)
        return;
    stream.volume = std::max(0.0f, volume);
    if (mImpl->hasDevice)
        mImpl->al.alSourcef(stream.source, AL_GAIN, stream.volume * mImpl->masterVolume);
}

void AudioEngine::UpdateStreams()
{
    if (!mImpl->initialized || !mImpl->hasDevice || mImpl->al.alGetSourcei == nullptr)
        return;
    for (Impl::StreamVoice &stream : mImpl->streams) {
        if (!stream.active || stream.source == 0 || stream.sound == 0 || stream.sound > mImpl->sounds.size())
            continue;
        const PcmClip &clip = mImpl->sounds[stream.sound - 1].clip;
        ALint processed = 0;
        mImpl->al.alGetSourcei(stream.source, AL_BUFFERS_PROCESSED, &processed);
        while (processed-- > 0) {
            ALuint buffer = 0;
            mImpl->al.alSourceUnqueueBuffers(stream.source, 1, &buffer);
            if (stream.queued > 0)
                --stream.queued;
            if (stream.eosQueued || buffer == 0)
                continue;
            StreamChunk chunk;
            if (!stream.cursor.Next(chunk)) {
                stream.eosQueued = true;
                continue;
            }
            UploadStreamChunk(mImpl->al, clip, chunk, buffer);
            mImpl->al.alSourceQueueBuffers(stream.source, 1, &buffer);
            ++stream.queued;
        }
        // Keep the source fed if it underran (e.g. decoder hiccup or initial starvation).
        ALint state = 0;
        mImpl->al.alGetSourcei(stream.source, AL_SOURCE_STATE, &state);
        if (state != AL_PLAYING && !stream.eosQueued && stream.queued > 0)
            mImpl->al.alSourcePlay(stream.source);
        if (stream.eosQueued && stream.queued == 0 && state != AL_PLAYING)
            stream.active = false;
    }
}

std::vector<std::string> BuiltinSfxIds()
{
    return {
        "footstep",     "blade_swing", "hit_impact", "blaster_fire",
        "reload_click", "door_creak",  "spell_cast", "ui_click",
    };
}

bool SynthesizeBuiltinSfx(const std::string &id, PcmClip &out)
{
    out = PcmClip{};
    const std::string canonical = CanonicalBuiltinSfxId(id);
    if (canonical.empty())
        return false;

    std::vector<float> buf;
    float targetPeak = 0.85f;
    if (canonical == "footstep") {
        SynthFootstep(buf);
        targetPeak = 0.72f;
    } else if (canonical == "blade_swing") {
        SynthBladeSwing(buf);
        targetPeak = 0.78f;
    } else if (canonical == "hit_impact") {
        SynthHitImpact(buf);
        targetPeak = 0.88f;
    } else if (canonical == "blaster_fire") {
        SynthBlasterFire(buf);
        targetPeak = 0.85f;
    } else if (canonical == "reload_click") {
        SynthReloadClick(buf);
        targetPeak = 0.80f;
    } else if (canonical == "door_creak") {
        SynthDoorCreak(buf);
        targetPeak = 0.75f;
    } else if (canonical == "spell_cast") {
        SynthSpellCast(buf);
        targetPeak = 0.82f;
    } else if (canonical == "ui_click") {
        SynthUiClick(buf);
        targetPeak = 0.65f;
    } else {
        return false;
    }

    FinalizeSynthClip(buf, kSynthSampleRate, targetPeak, out);
    return !out.samples.empty();
}

int AudioEngine::SfxTriggerCount() const { return mImpl->sfxTriggers; }
int AudioEngine::SfxPlayedCount() const { return mImpl->sfxPlayed; }
int AudioEngine::SfxMissingCount() const { return mImpl->sfxMissing; }

} // namespace openck
