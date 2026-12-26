#include "audio/AudioEngine.hpp"
#include "audio/FuzXwmDecoder.hpp"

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

    const char *exts[] = {".wav", ".ogg", ".mp3", ".xwm", ".fuz"};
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
#undef OAL_LOAD_WIN
        return true;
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
        return DecodeAudioMemory(audioBytes.data(), audioBytes.size(), out, error);
    }
    if (IsXwmData(data, size))
        return DecodeXwm(data, size, out, error);
    if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WAVE", 4) == 0)
        return DecodeWav(data, size, out, error);
    if (std::memcmp(data, "OggS", 4) == 0)
        return DecodeOgg(data, size, out, error);
    if ((size >= 3 && std::memcmp(data, "ID3", 3) == 0) ||
        (data[0] == 0xff && (data[1] & 0xe0) == 0xe0))
        return DecodeMp3(data, size, out, error);
    return SetError(&error, "unsupported audio format (expected WAV RIFF/WAVE, XWMA, FUZE, OggS or MP3)");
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
        float volume = 1.0f;
        SoundHandle sound = 0;
        std::chrono::steady_clock::time_point startTime{};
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
    ALCcontext *context = mImpl->al.alcCreateContext(device, nullptr);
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
        for (Impl::Voice &voice : mImpl->voices) {
            if (voice.active && voice.source != 0) {
                mImpl->al.alSourceStop(voice.source);
                mImpl->al.alSourcei(voice.source, AL_BUFFER, 0);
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
    mImpl->sounds.clear();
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
