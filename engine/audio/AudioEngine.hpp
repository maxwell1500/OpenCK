// OpenCK v3.0: OpenAL 1.1 dynamic loader + WAV (PCM16) / OGG Vorbis (stb_vorbis) audio engine.
// Zero Qt. Falls back to a headless/no-device mode when OpenAL or an audio device is unavailable.
#pragma once

#include "PhysicsWorld.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openck {

struct PcmClip {
    int sampleRate = 0;
    int channels = 0;
    std::vector<int16_t> samples; // interleaved signed 16-bit

    size_t FrameCount() const { return channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0; }
    float DurationSeconds() const
    {
        return sampleRate > 0 ? static_cast<float>(FrameCount()) / static_cast<float>(sampleRate) : 0.0f;
    }
};

struct WemVorbisInfo {
    uint16_t channels = 0;
    uint32_t sampleRate = 0;
    uint32_t avgBytesPerSec = 0;
    uint32_t channelMask = 0;
    uint32_t totalPcmFrames = 0;
    uint32_t loopCount = 0;
    uint32_t loopStartPacketOffset = 0;
    uint32_t setupPacketOffset = 0;
    uint32_t firstAudioPacketOffset = 0;
    uint32_t uid = 0;
    uint8_t blockSize0Pow = 0;
    uint8_t blockSize1Pow = 0;
};

// Optional external ww2ogg packed_codebooks_aoTuV_603.bin path for decoding Wwise Vorbis (0xFFFF) WEMs.
// Falls back to the OPENCK_WW2OGG_CODEBOOKS environment variable if empty; aoTuV 6.03 codebooks are bundled in wwise_codebooks_aotuv603.h.
void SetWwiseCodebooksPath(const std::string &path);
std::string WwiseCodebooksPath();

// Pure decoder helpers (usable without an audio device).
bool DecodeWav(const uint8_t *data, size_t size, PcmClip &out, std::string &error);
bool DecodeOgg(const uint8_t *data, size_t size, PcmClip &out, std::string &error);
bool DecodeMp3(const uint8_t *data, size_t size, PcmClip &out, std::string &error);
bool DecodeFlac(const uint8_t *data, size_t size, PcmClip &out, std::string &error);
bool ParseWemVorbisInfo(const uint8_t *data, size_t size, WemVorbisInfo &out, std::string &error);
bool ReconstructWwiseVorbisToOgg(const uint8_t *data, size_t size, const uint8_t *codebooksData, size_t codebooksSize,
                                  std::vector<uint8_t> &outOgg, std::string &error);
bool DecodeWem(const uint8_t *data, size_t size, PcmClip &out, std::string &error);
bool DecodeAudioMemory(const uint8_t *data, size_t size, PcmClip &out, std::string &error);
bool LoadAudioFile(const std::string &path, PcmClip &out, std::string &error);
// RMS loudness (0..1) of a PCM clip window around timeSeconds; used to drive speech lip morphs.
float ComputeClipLoudness(const PcmClip &clip, float timeSeconds, float windowSeconds = 0.015f);
// Built-in deterministic procedural SFX synthesizer (mono 16-bit PCM, zero external assets).
std::vector<std::string> BuiltinSfxIds();
bool SynthesizeBuiltinSfx(const std::string &id, PcmClip &out);

class AudioEngine {
public:
    using SoundHandle = uint32_t; // 0 = invalid
    using VoiceHandle = uint32_t; // 0 = invalid

    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine &) = delete;
    AudioEngine &operator=(const AudioEngine &) = delete;

    // Dynamically loads OpenAL32.dll (real OpenAL 1.1). Returns true even when no library or
    // device is available; check HasDevice()/BackendName()/LastError() for the actual mode.
    bool Initialize(std::string *statusOut = nullptr);
    void Shutdown();
    bool IsInitialized() const;
    bool HasDevice() const;
    const std::string &BackendName() const;
    const std::string &LastError() const;

    struct MusicLibrary {
        std::vector<std::string> exploreTracks;
        std::vector<std::string> battleTracks;
    };
    // Discovers Data Files/Music/{Explore,Battle}/*.mp3 without needing a decoder/device.
    void ScanMusicLibrary(const std::string &dataDirPath);
    const MusicLibrary &MusicLibraryInfo() const;
    const std::string &MusicStatus() const;
    // Optional WAV/OGG SFX hook: basePath or basePath + .wav/.ogg. Graceful false when unavailable.
    bool TriggerSfx(const std::string &basePath, Vec3 position = {}, float volume = 1.0f, bool relative = false);
    int SfxTriggerCount() const;
    int SfxPlayedCount() const;
    int SfxMissingCount() const;

    void SetListenerPosition(Vec3 position);
    void SetListenerOrientation(Vec3 forward, Vec3 up);

    SoundHandle LoadSoundFromMemory(const std::vector<uint8_t> &bytes, std::string *error = nullptr);
    SoundHandle LoadSoundFile(const std::string &path, std::string *error = nullptr);
    const PcmClip *GetClip(SoundHandle sound) const;

    // Positional one-shot/looping SFX; relative = true plays a listener-relative (non-positional) source.
    VoiceHandle Play(SoundHandle sound, Vec3 position, float volume = 1.0f, bool loop = false,
                     bool relative = false);
    void Stop(VoiceHandle voice);
    void SetVoiceVolume(VoiceHandle voice, float volume);
    void SetMasterVolume(float volume);
    float MasterVolume() const;
    // Current RMS loudness (0..1) of active relative voice lines (dialogue speech envelope).
    float VoiceLoudness() const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
