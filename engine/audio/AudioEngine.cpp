#include "audio/AudioEngine.hpp"

#include <algorithm>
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
    if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "WAVE", 4) == 0)
        return DecodeWav(data, size, out, error);
    if (std::memcmp(data, "OggS", 4) == 0)
        return DecodeOgg(data, size, out, error);
    if ((size >= 3 && std::memcmp(data, "ID3", 3) == 0) ||
        (data[0] == 0xff && (data[1] & 0xe0) == 0xe0))
        return DecodeMp3(data, size, out, error);
    return SetError(&error, "unsupported audio format (expected WAV RIFF/WAVE, OggS or MP3)");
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
    ALuint buffer = 0;
    if (mImpl->hasDevice) {
        mImpl->al.alGetError();
        mImpl->al.alGenBuffers(1, &buffer);
        if (buffer == 0 || mImpl->al.alGetError() != AL_NO_ERROR)
            return SetError(error, "OpenAL alGenBuffers failed"), 0;
        const ALenum format = clip.channels == 1 ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
        const size_t byteCount = clip.samples.size() * sizeof(int16_t);
        if (byteCount > size_t(std::numeric_limits<ALsizei>::max())) {
            mImpl->al.alDeleteBuffers(1, &buffer);
            return SetError(error, "decoded audio is too large for OpenAL"), 0;
        }
        mImpl->al.alBufferData(buffer, format, clip.samples.data(), static_cast<ALsizei>(byteCount), clip.sampleRate);
        if (mImpl->al.alGetError() != AL_NO_ERROR) {
            mImpl->al.alDeleteBuffers(1, &buffer);
            return SetError(error, "OpenAL alBufferData failed"), 0;
        }
    }
    Impl::Sound sound;
    sound.clip = std::move(clip);
    sound.buffer = buffer;
    mImpl->sounds.push_back(std::move(sound));
    return static_cast<SoundHandle>(mImpl->sounds.size());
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
    if (found.empty()) {
        ++mImpl->sfxMissing;
        return false;
    }
    SoundHandle handle = 0;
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

int AudioEngine::SfxTriggerCount() const { return mImpl->sfxTriggers; }
int AudioEngine::SfxPlayedCount() const { return mImpl->sfxPlayed; }
int AudioEngine::SfxMissingCount() const { return mImpl->sfxMissing; }

} // namespace openck
