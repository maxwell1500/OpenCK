// OpenCK v3.0: OpenAL 1.1 dynamic loader + WAV (PCM16) / OGG Vorbis (stb_vorbis) audio engine.
// Zero Qt. Falls back to a headless/no-device mode when OpenAL or an audio device is unavailable.
#pragma once

#include "PhysicsWorld.hpp"
#include "LipSync.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openck {

struct VoiceVisemeState {
    bool valid = false;
    float jaw = 0.0f;
    int topSlot = -1;
    float topWeight = 0.0f;
};

struct PcmClip {
    int sampleRate = 0;
    int channels = 0;
    std::vector<int16_t> samples; // interleaved signed 16-bit
    LipSyncTrack lipTrack;        // parsed .lip visemes when decoded from a .fuz container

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

// ---- Phase 3 audio DSP / streaming pure helpers (unit-testable without a device) ----
enum class AudioZone {
    Exterior = 0,
    InteriorStone = 1,
    InteriorHall = 2,
    ShipCabin = 3,
};

struct EfxReverbPreset {
    float density = 1.0f;
    float diffusion = 1.0f;
    float gain = 0.05f;
    float gainHF = 0.9f;
    float decayTime = 0.6f;
    float decayHFRatio = 0.8f;
    float reflectionsGain = 0.05f;
    float reflectionsDelay = 0.007f;
    float lateReverbGain = 0.4f;
    float lateReverbDelay = 0.011f;
    float airAbsorptionGainHF = 0.994f;
    float roomRolloffFactor = 0.0f;
};

inline EfxReverbPreset EfxReverbPresetForZone(AudioZone zone)
{
    EfxReverbPreset p;
    switch (zone) {
    case AudioZone::InteriorStone:
        p.density = 0.9f; p.diffusion = 0.85f; p.gain = 0.26f; p.gainHF = 0.72f; p.decayTime = 1.35f;
        p.decayHFRatio = 0.62f; p.reflectionsGain = 0.22f; p.reflectionsDelay = 0.015f;
        p.lateReverbGain = 0.85f; p.lateReverbDelay = 0.032f; p.roomRolloffFactor = 0.35f;
        break;
    case AudioZone::InteriorHall:
        p.density = 1.0f; p.diffusion = 0.95f; p.gain = 0.36f; p.gainHF = 0.80f; p.decayTime = 2.4f;
        p.decayHFRatio = 0.72f; p.reflectionsGain = 0.32f; p.reflectionsDelay = 0.022f;
        p.lateReverbGain = 1.1f; p.lateReverbDelay = 0.045f; p.roomRolloffFactor = 0.45f;
        break;
    case AudioZone::ShipCabin:
        p.density = 0.75f; p.diffusion = 0.80f; p.gain = 0.20f; p.gainHF = 0.78f; p.decayTime = 0.85f;
        p.decayHFRatio = 0.70f; p.reflectionsGain = 0.18f; p.reflectionsDelay = 0.010f;
        p.lateReverbGain = 0.55f; p.lateReverbDelay = 0.020f; p.roomRolloffFactor = 0.30f;
        break;
    case AudioZone::Exterior:
    default:
        p.density = 0.5f; p.diffusion = 0.6f; p.gain = 0.045f; p.gainHF = 0.92f; p.decayTime = 0.45f;
        p.decayHFRatio = 0.85f; p.reflectionsGain = 0.03f; p.reflectionsDelay = 0.005f;
        p.lateReverbGain = 0.18f; p.lateReverbDelay = 0.008f; p.roomRolloffFactor = 0.0f;
        break;
    }
    return p;
}

// Direct low-pass high-frequency gain: underwater is heavily muffled, occluded sources
// behind walls are partially muffled, open air is unity.
inline float LowPassGainHF(bool underwater, bool occluded)
{
    if (underwater) return 0.12f;
    if (occluded) return 0.34f;
    return 1.0f;
}

struct StreamChunk {
    size_t startFrame = 0;
    size_t frameCount = 0;
    bool endOfStream = false;
};

// Deterministic ring-buffer chunk planner for queued OpenAL streaming buffers.
class StreamRingCursor {
public:
    StreamRingCursor() = default;
    StreamRingCursor(size_t totalFrames, size_t chunkFrames, bool loop)
    {
        Reset(totalFrames, chunkFrames, loop);
    }
    void Reset(size_t totalFrames, size_t chunkFrames, bool loop)
    {
        mTotalFrames = totalFrames;
        mChunkFrames = chunkFrames > 0 ? chunkFrames : 1;
        mLoop = loop;
        mNextFrame = 0;
        mProduced = 0;
        mFinished = false;
    }
    bool Next(StreamChunk &out)
    {
        if (mTotalFrames == 0 || mFinished)
            return false;
        if (mNextFrame >= mTotalFrames) {
            if (!mLoop) {
                mFinished = true;
                return false;
            }
            mNextFrame = 0;
        }
        const size_t remaining = mTotalFrames - mNextFrame;
        const size_t count = remaining < mChunkFrames ? remaining : mChunkFrames;
        out.startFrame = mNextFrame;
        out.frameCount = count;
        mNextFrame += count;
        ++mProduced;
        if (mNextFrame >= mTotalFrames) {
            if (mLoop) {
                mNextFrame = 0;
                out.endOfStream = false;
            } else {
                out.endOfStream = true;
                mFinished = true;
            }
        } else {
            out.endOfStream = false;
        }
        return true;
    }
    size_t ChunksProduced() const { return mProduced; }
    bool Finished() const { return mFinished; }

private:
    size_t mTotalFrames = 0;
    size_t mChunkFrames = 1;
    size_t mNextFrame = 0;
    size_t mProduced = 0;
    bool mLoop = false;
    bool mFinished = false;
};

class AudioEngine {
public:
    using SoundHandle = uint32_t; // 0 = invalid
    using VoiceHandle = uint32_t; // 0 = invalid
    using StreamHandle = uint32_t; // 0 = invalid

    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine &) = delete;
    AudioEngine &operator=(const AudioEngine &) = delete;

    // XWMA (RIFF/XWMA with WMAv2 0x0161 or WMA Pro 0x0162 payload and dpds packet timings)
    // decoding is only available on Windows via dynamically loaded Media Foundation; other
    // platforms have no bundled WMA codec and DecodeXwm fails with an explicit unsupported error.
    static bool SupportsXwmaDecoding();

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
    // Current .lip viseme sample of active relative voice lines (valid=false -> use VoiceLoudness fallback).
    VoiceVisemeState VoiceViseme() const;

    // Phase 3 DSP: EFX reverb zone preset + underwater/occlusion low-pass (graceful no-op
    // when OpenAL EFX is unavailable).
    void SetAcousticZone(AudioZone zone);
    AudioZone AcousticZone() const;
    bool HasEfx() const;
    void SetUnderwater(bool underwater);
    bool Underwater() const;
    void SetVoiceOccluded(VoiceHandle voice, bool occluded);
    // Streaming ring-buffer path (queued OpenAL buffers) for long music/ambient tracks.
    StreamHandle PlayStreaming(SoundHandle sound, float volume = 1.0f, bool loop = false, bool relative = true);
    void StopStreaming(StreamHandle stream);
    void SetStreamVolume(StreamHandle stream, float volume);
    void UpdateStreams();

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
