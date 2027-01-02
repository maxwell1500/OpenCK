// OpenCK v4.0 M46 tests: zero-Qt FUZE/XWMA decoder, built-in procedural SFX synthesizer,
// and conditional live Skyrim SE .fuz/.xwm decode verification.
#include "audio/AudioEngine.hpp"
#include "audio/FuzXwmDecoder.hpp"
#include "io/BsaReader.hpp"
#include "io/Ba2Reader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool cond, const char *expr, int line)
{
    ++gChecks;
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void AppendU16(std::vector<uint8_t> &buf, uint16_t v)
{
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void AppendU32(std::vector<uint8_t> &buf, uint32_t v)
{
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void AppendTag(std::vector<uint8_t> &buf, const char tag[4])
{
    buf.insert(buf.end(), tag, tag + 4);
}

std::vector<uint8_t> MakeSyntheticWav(int sampleRate, int channels, const std::vector<int16_t> &samples)
{
    const uint32_t dataSize = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    const uint32_t riffSize = 4u + (8u + 16u) + (8u + dataSize);

    std::vector<uint8_t> wav;
    wav.reserve(static_cast<size_t>(riffSize) + 8u);
    AppendTag(wav, "RIFF");
    AppendU32(wav, riffSize);
    AppendTag(wav, "WAVE");

    AppendTag(wav, "fmt ");
    AppendU32(wav, 16u);
    AppendU16(wav, 1u); // PCM
    AppendU16(wav, static_cast<uint16_t>(channels));
    AppendU32(wav, static_cast<uint32_t>(sampleRate));
    AppendU32(wav, static_cast<uint32_t>(sampleRate * channels * 2));
    AppendU16(wav, static_cast<uint16_t>(channels * 2));
    AppendU16(wav, 16u);

    AppendTag(wav, "data");
    AppendU32(wav, dataSize);
    for (int16_t s : samples) {
        uint16_t raw = 0;
        std::memcpy(&raw, &s, sizeof(raw));
        AppendU16(wav, raw);
    }
    return wav;
}

std::vector<uint8_t> MakeFuzContainer(uint32_t version, const std::vector<uint8_t> &lip,
                                      const std::vector<uint8_t> &audio)
{
    std::vector<uint8_t> fuz;
    fuz.reserve(12u + lip.size() + audio.size());
    AppendTag(fuz, "FUZE");
    AppendU32(fuz, version);
    AppendU32(fuz, static_cast<uint32_t>(lip.size()));
    fuz.insert(fuz.end(), lip.begin(), lip.end());
    fuz.insert(fuz.end(), audio.begin(), audio.end());
    return fuz;
}

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void TestFuzExtractionAndRoundTrip()
{
    std::vector<int16_t> expectedSamples(256);
    for (size_t i = 0; i < expectedSamples.size(); ++i) {
        const float phase = static_cast<float>(i) * 0.15f;
        expectedSamples[i] = static_cast<int16_t>(std::sin(phase) * 18000.0f);
    }
    const std::vector<uint8_t> wav = MakeSyntheticWav(22050, 1, expectedSamples);
    const std::vector<uint8_t> lip = {0x4C, 0x49, 0x50, 0x31, 0x01, 0x02, 0x03, 0x04};
    const std::vector<uint8_t> fuz = MakeFuzContainer(1u, lip, wav);

    CHECK(openck::IsFuzData(fuz.data(), fuz.size()));
    CHECK(!openck::IsXwmData(fuz.data(), fuz.size()));

    std::vector<uint8_t> outAudio;
    std::vector<uint8_t> outLip;
    std::string err;
    CHECK(openck::ExtractFuzPayload(fuz.data(), fuz.size(), outAudio, outLip, err));
    CHECK(err.empty());
    CHECK(outLip == lip);
    CHECK(outAudio == wav);

    openck::PcmClip decoded;
    CHECK(openck::DecodeAudioMemory(fuz.data(), fuz.size(), decoded, err));
    CHECK(decoded.sampleRate == 22050);
    CHECK(decoded.channels == 1);
    CHECK(decoded.samples == expectedSamples);

    // Valid FUZE v1 with zero LIP bytes.
    const std::vector<uint8_t> fuzNoLip = MakeFuzContainer(1u, {}, wav);
    CHECK(openck::ExtractFuzPayload(fuzNoLip.data(), fuzNoLip.size(), outAudio, outLip, err));
    CHECK(outLip.empty());
    CHECK(outAudio == wav);
    CHECK(openck::DecodeAudioMemory(fuzNoLip.data(), fuzNoLip.size(), decoded, err));
    CHECK(decoded.samples == expectedSamples);

    std::printf("M46 FUZE round-trip: lip=%zu audio=%zu frames=%zu ok\n",
                lip.size(), wav.size(), decoded.FrameCount());
}

std::vector<uint8_t> MakeSyntheticLip()
{
    std::vector<uint8_t> lip;
    auto u16 = [&](uint16_t v) { lip.push_back(uint8_t(v & 0xff)); lip.push_back(uint8_t(v >> 8)); };
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) lip.push_back(uint8_t((v >> (8 * i)) & 0xff)); };
    auto f32 = [&](float v) { uint32_t bits = 0; std::memcpy(&bits, &v, 4); u32(bits); };
    u32(1u);      // version
    u32(132u * 2u + 28u); // duration ticks (Skyrim: 132/frame)
    u32(2u);      // num curves
    u16(2u);      // frame count
    u16(3u);      // key mode
    u32(static_cast<uint32_t>(-4)); // first frame
    u16(16u);     // Skyrim vocabulary (stride 33)
    u16(3u);      // u22
    f32(0.0f);    // placeholder replaced below by sentinel bits
    lip.resize(24u);
    u32(0x268ae8f9u); // resting sentinel at frame0 slot0
    lip.push_back(0); lip.push_back(84); lip.push_back(0); // skip 21 rest slots -> slot22
    f32(0.25f);   // jaw slot22 frame0
    lip.push_back(0); lip.push_back(128); lip.push_back(0); // skip 32 slots -> next frame slot22
    f32(1.0f);    // jaw slot22 frame1
    return lip;
}

void TestLipVisemeTrack()
{
    const std::vector<uint8_t> lip = MakeSyntheticLip();
    openck::LipSyncTrack track;
    std::string err;
    CHECK(openck::ParseLipSync(lip.data(), lip.size(), track, &err));
    CHECK(err.empty());
    CHECK(track.valid && track.frameCount == 2 && track.stride == 33 && track.jawSlot == 22);
    CHECK(track.DurationSeconds() > 0.066f && track.DurationSeconds() < 0.067f);
    CHECK(std::fabs(track.SampleSlot(22, 0.0f) - 0.25f) < 1e-4f);
    CHECK(std::fabs(track.SampleSlot(22, 0.5f / 30.0f) - 0.625f) < 1e-3f);
    CHECK(std::fabs(track.SampleSlot(22, 1.0f / 30.0f) - 1.0f) < 1e-4f);
    CHECK(std::fabs(track.SampleSlot(3, 0.0f)) < 1e-5f); // resting slots decode to 0
    const openck::LipVisemeSample sample = track.Sample(1.0f / 30.0f);
    CHECK(sample.valid && std::fabs(sample.jaw - 1.0f) < 1e-4f && sample.topSlot == 22);
    CHECK(!openck::ParseLipSync(lip.data(), 16u, track, &err));
    CHECK(!err.empty());
    std::vector<uint8_t> bad = lip;
    bad[0] = 2; // unsupported version
    CHECK(!openck::ParseLipSync(bad.data(), bad.size(), track, &err));

    // Decoding a FUZE container keeps the parsed .lip viseme track on the clip.
    std::vector<int16_t> samples(64, 1000);
    const std::vector<uint8_t> wav = MakeSyntheticWav(8000, 1, samples);
    const std::vector<uint8_t> fuz = MakeFuzContainer(1u, lip, wav);
    openck::PcmClip clip;
    CHECK(openck::DecodeAudioMemory(fuz.data(), fuz.size(), clip, err));
    CHECK(clip.lipTrack.valid && clip.lipTrack.jawSlot == 22);
    CHECK(std::fabs(clip.lipTrack.Sample(0.0f).jaw - 0.25f) < 1e-4f);

    // Malformed lip payload still decodes audio and falls back to loudness (invalid track).
    std::vector<uint8_t> badLip = lip;
    badLip.resize(10);
    const std::vector<uint8_t> fuzBadLip = MakeFuzContainer(1u, badLip, wav);
    CHECK(openck::DecodeAudioMemory(fuzBadLip.data(), fuzBadLip.size(), clip, err));
    CHECK(!clip.lipTrack.valid);
    CHECK(clip.samples == samples);
    std::printf("M46 LIP visemes: frames=2 jaw=0.25->1.0 fallback=ok\n");
}

void TestCorruptFuzAndInvalidXwm()
{
    std::vector<uint8_t> outAudio;
    std::vector<uint8_t> outLip;
    std::string err;
    openck::PcmClip clip;

    // Null / short buffers.
    CHECK(!openck::IsFuzData(nullptr, 16));
    CHECK(!openck::IsXwmData(nullptr, 16));
    CHECK(!openck::ExtractFuzPayload(nullptr, 0, outAudio, outLip, err));
    CHECK(!err.empty());

    const uint8_t tiny[8] = {'F', 'U', 'Z', 'E', 1, 0, 0, 0};
    CHECK(!openck::ExtractFuzPayload(tiny, sizeof(tiny), outAudio, outLip, err));
    CHECK(!err.empty());

    // Wrong magic.
    std::vector<uint8_t> badMagic(24, 0);
    std::memcpy(badMagic.data(), "XXXX", 4);
    CHECK(!openck::ExtractFuzPayload(badMagic.data(), badMagic.size(), outAudio, outLip, err));

    // Unsupported version.
    const std::vector<uint8_t> badVer = MakeFuzContainer(2u, {1, 2}, {3, 4, 5, 6});
    CHECK(!openck::ExtractFuzPayload(badVer.data(), badVer.size(), outAudio, outLip, err));

    // Overflowing lipSize (0xFFFFFFFF).
    std::vector<uint8_t> overflowFuz;
    AppendTag(overflowFuz, "FUZE");
    AppendU32(overflowFuz, 1u);
    AppendU32(overflowFuz, 0xFFFFFFFFu);
    AppendU32(overflowFuz, 0x12345678u);
    CHECK(!openck::ExtractFuzPayload(overflowFuz.data(), overflowFuz.size(), outAudio, outLip, err));
    CHECK(!err.empty());

    // No audio payload after lip data.
    const std::vector<uint8_t> noAudio = MakeFuzContainer(1u, {10, 20, 30, 40}, {});
    CHECK(!openck::ExtractFuzPayload(noAudio.data(), noAudio.size(), outAudio, outLip, err));

    // Nested FUZE container rejected cleanly without recursion.
    const std::vector<uint8_t> innerFuz = MakeFuzContainer(1u, {}, MakeSyntheticWav(22050, 1, {0, 1, 2, 3}));
    const std::vector<uint8_t> nestedFuz = MakeFuzContainer(1u, {}, innerFuz);
    CHECK(!openck::DecodeAudioMemory(nestedFuz.data(), nestedFuz.size(), clip, err));
    CHECK(!err.empty());

    // Invalid XWMA: bad header, truncated chunk, missing fmt/data, bad format tag.
    CHECK(!openck::DecodeXwm(nullptr, 0, clip, err));
    const uint8_t notXwm[12] = {'R', 'I', 'F', 'F', 4, 0, 0, 0, 'W', 'A', 'V', 'E'};
    CHECK(!openck::IsXwmData(notXwm, sizeof(notXwm)));
    CHECK(!openck::DecodeXwm(notXwm, sizeof(notXwm), clip, err));

    std::vector<uint8_t> truncChunk;
    AppendTag(truncChunk, "RIFF");
    AppendU32(truncChunk, 100u);
    AppendTag(truncChunk, "XWMA");
    AppendTag(truncChunk, "fmt ");
    AppendU32(truncChunk, 64u); // claims more bytes than present
    AppendU32(truncChunk, 0u);
    CHECK(openck::IsXwmData(truncChunk.data(), truncChunk.size()));
    CHECK(!openck::DecodeXwm(truncChunk.data(), truncChunk.size(), clip, err));

    std::vector<uint8_t> badFmtTag;
    AppendTag(badFmtTag, "RIFF");
    AppendU32(badFmtTag, 40u);
    AppendTag(badFmtTag, "XWMA");
    AppendTag(badFmtTag, "fmt ");
    AppendU32(badFmtTag, 16u);
    AppendU16(badFmtTag, 0x0055u); // MP3 tag, invalid for XWMA
    AppendU16(badFmtTag, 1u);
    AppendU32(badFmtTag, 44100u);
    AppendU32(badFmtTag, 16000u);
    AppendU16(badFmtTag, 512u);
    AppendU16(badFmtTag, 16u);
    AppendTag(badFmtTag, "data");
    AppendU32(badFmtTag, 4u);
    AppendU32(badFmtTag, 0u);
    CHECK(!openck::DecodeXwm(badFmtTag.data(), badFmtTag.size(), clip, err));
    CHECK(!openck::DecodeAudioMemory(badFmtTag.data(), badFmtTag.size(), clip, err));

#if defined(_WIN32)
    CHECK(openck::AudioEngine::SupportsXwmaDecoding());
    CHECK(!openck::HasRuntimeFfmpegXwmaBackend());
#else
    CHECK(openck::AudioEngine::SupportsXwmaDecoding() == openck::HasRuntimeFfmpegXwmaBackend());
#endif
    // Also reject zero-blockAlign or out-of-range sample rates in RIFF/XWMA before hitting backend.
    std::vector<uint8_t> badAlignXwm;
    AppendTag(badAlignXwm, "RIFF");
    AppendU32(badAlignXwm, 40u);
    AppendTag(badAlignXwm, "XWMA");
    AppendTag(badAlignXwm, "fmt ");
    AppendU32(badAlignXwm, 16u);
    AppendU16(badAlignXwm, 0x0161u); // WMAv2
    AppendU16(badAlignXwm, 2u);
    AppendU32(badAlignXwm, 44100u);
    AppendU32(badAlignXwm, 16000u);
    AppendU16(badAlignXwm, 0u); // invalid zero blockAlign
    AppendU16(badAlignXwm, 16u);
    AppendTag(badAlignXwm, "data");
    AppendU32(badAlignXwm, 4u);
    AppendU32(badAlignXwm, 0u);
    CHECK(!openck::DecodeXwm(badAlignXwm.data(), badAlignXwm.size(), clip, err));

    std::printf("M46 corrupt FUZE/XWMA rejection: ok (xwma_supported=%d)\n",
                openck::AudioEngine::SupportsXwmaDecoding() ? 1 : 0);
}

void TestProceduralBuiltinSfx()
{
    const std::vector<std::string> ids = openck::BuiltinSfxIds();
    CHECK(ids.size() == 8);

    for (const std::string &id : ids) {
        openck::PcmClip a;
        openck::PcmClip b;
        CHECK(openck::SynthesizeBuiltinSfx(id, a));
        CHECK(openck::SynthesizeBuiltinSfx(id, b));
        CHECK(a.sampleRate == 44100);
        CHECK(a.channels == 1);
        CHECK(!a.samples.empty());
        CHECK(a.DurationSeconds() > 0.02f);
        CHECK(a.samples == b.samples); // strictly deterministic

        double sumSq = 0.0;
        int peak = 0;
        for (int16_t s : a.samples) {
            const int mag = std::abs(static_cast<int>(s));
            peak = (std::max)(peak, mag);
            const double norm = static_cast<double>(s) / 32768.0;
            sumSq += norm * norm;
        }
        const double rms = std::sqrt(sumSq / static_cast<double>(a.samples.size()));
        CHECK(rms > 0.005);
        CHECK(std::isfinite(rms));
        CHECK(peak > 1000 && peak <= 32500); // audible and non-clipping

        std::printf("M46 synth sfx '%s': frames=%zu dur=%.3fs rms=%.4f peak=%d\n",
                    id.c_str(), a.FrameCount(), a.DurationSeconds(), rms, peak);
    }

    // Case-insensitive matching, path stems, and aliases.
    openck::PcmClip refHit;
    openck::PcmClip aliasHit;
    CHECK(openck::SynthesizeBuiltinSfx("hit_impact", refHit));
    CHECK(openck::SynthesizeBuiltinSfx("Sound/OpenCK/Combat/Hit", aliasHit));
    CHECK(aliasHit.samples == refHit.samples);

    openck::PcmClip refFire;
    openck::PcmClip aliasFire;
    CHECK(openck::SynthesizeBuiltinSfx("blaster_fire", refFire));
    CHECK(openck::SynthesizeBuiltinSfx("SOUND\\WEAPONS\\BlasterFire.wav", aliasFire));
    CHECK(aliasFire.samples == refFire.samples);

    openck::PcmClip refUi;
    openck::PcmClip aliasUi;
    CHECK(openck::SynthesizeBuiltinSfx("ui_click", refUi));
    CHECK(openck::SynthesizeBuiltinSfx("UI/Click", aliasUi));
    CHECK(aliasUi.samples == refUi.samples);

    openck::PcmClip missing;
    CHECK(!openck::SynthesizeBuiltinSfx("missing_sfx", missing));
}

void TestLiveSkyrimFuzOrXwm()
{
    const std::filesystem::path dataDir =
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data";
    const std::filesystem::path esmPath = dataDir / "Skyrim.esm";
    if (!std::filesystem::is_regular_file(esmPath)) {
        std::printf("M46 live SSE fuz/xwm decode: skipped (Skyrim.esm not installed)\n");
        return;
    }

    const std::filesystem::path candidates[] = {
        dataDir / "Skyrim - Voices_en0.bsa",
        dataDir / "Skyrim - Sounds.bsa",
    };

    bool testedOne = false;
    for (const std::filesystem::path &bsaPath : candidates) {
        if (!std::filesystem::is_regular_file(bsaPath))
            continue;
        openck::BsaReader bsa;
        std::string err;
        if (!bsa.LoadFile(bsaPath.u8string(), &err)) {
            std::printf("M46 live SSE: failed to open '%s': %s\n", bsaPath.u8string().c_str(), err.c_str());
            continue;
        }
        std::string target;
        for (const std::string &name : bsa.EntryNames()) {
            const std::string lower = LowerAscii(name);
            if ((lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".fuz") == 0) ||
                (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".xwm") == 0)) {
                target = name;
                break;
            }
        }
        if (target.empty())
            continue;

        std::vector<uint8_t> raw;
        CHECK(bsa.Extract(target, raw, &err));
        CHECK(!raw.empty());

        if (openck::IsFuzData(raw.data(), raw.size())) {
            std::vector<uint8_t> audioBytes;
            std::vector<uint8_t> lipBytes;
            CHECK(openck::ExtractFuzPayload(raw.data(), raw.size(), audioBytes, lipBytes, err));
            CHECK(!audioBytes.empty());
        }

        openck::PcmClip clip;
        const bool ok = openck::DecodeAudioMemory(raw.data(), raw.size(), clip, err);
        if (!ok) {
            std::fprintf(stderr, "Live decode error for '%s': %s\n", target.c_str(), err.c_str());
        }
        CHECK(ok);
        CHECK(clip.sampleRate > 0);
        CHECK(clip.channels >= 1 && clip.channels <= 2);
        CHECK(clip.FrameCount() > 0);
        if (openck::IsFuzData(raw.data(), raw.size()) && clip.lipTrack.valid)
            CHECK(clip.lipTrack.DurationSeconds() > 0.0f && clip.lipTrack.jawSlot == 22);
        std::printf("M46 live SSE decode: archive='%s' entry='%s' raw=%zu rate=%d ch=%d frames=%zu dur=%.3fs lip=%d\n",
                    bsaPath.filename().u8string().c_str(), target.c_str(), raw.size(),
                    clip.sampleRate, clip.channels, clip.FrameCount(), clip.DurationSeconds(),
                    int(clip.lipTrack.valid));
        testedOne = true;
        break;
    }

    if (!testedOne) {
        std::printf("M46 live SSE fuz/xwm decode: skipped (no Voices/Sounds BSA found)\n");
    }
}

void TestFlacAndWemDecoders()
{
    // 1. Minimal valid FLAC stream: STREAMINFO + 1 CONSTANT frame (4 samples = 1234).
    auto pushFlacBits = [](std::vector<uint8_t> &buf, uint64_t &acc, int &bits, uint64_t val, int n) {
        acc = (acc << n) | (val & ((n == 64) ? ~0ull : ((1ull << n) - 1ull)));
        bits += n;
        while (bits >= 8) {
            bits -= 8;
            buf.push_back(static_cast<uint8_t>((acc >> bits) & 0xFFu));
        }
    };
    auto makeFlacHeader = [&](uint32_t sampleRate, uint32_t channels, uint32_t bps, uint64_t totalSamples) {
        std::vector<uint8_t> flac;
        AppendTag(flac, "fLaC");
        // Metadata block header: last=1, type=0 (STREAMINFO), len=34
        flac.push_back(0x80u);
        flac.push_back(0x00u);
        flac.push_back(0x00u);
        flac.push_back(34u);
        // min/max block size (16)
        flac.push_back(0x00u); flac.push_back(16u);
        flac.push_back(0x00u); flac.push_back(16u);
        // min/max frame size (0)
        flac.resize(flac.size() + 6u, 0u);
        // sampleRate (20b) | (channels-1) (3b) | (bps-1) (5b) | totalSamples (36b) = 8B
        uint64_t packed = (uint64_t(sampleRate) << 44) |
                          (uint64_t(channels - 1u) << 41) |
                          (uint64_t(bps - 1u) << 36) |
                          (totalSamples & 0xFFFFFFFFFull);
        for (int i = 7; i >= 0; --i)
            flac.push_back(static_cast<uint8_t>((packed >> (i * 8)) & 0xFFu));
        // MD5 (16B)
        flac.resize(flac.size() + 16u, 0u);
        return flac;
    };

    // Frame with CONSTANT subframe (16 samples of 1234, mono 16-bit 44100Hz)
    std::vector<uint8_t> flacConst = makeFlacHeader(44100u, 1u, 16u, 16u);
    {
        uint64_t acc = 0; int bits = 0;
        pushFlacBits(flacConst, acc, bits, 0x3FFEu, 14); // sync
        pushFlacBits(flacConst, acc, bits, 0u, 1);       // reserved
        pushFlacBits(flacConst, acc, bits, 0u, 1);       // fixed block
        pushFlacBits(flacConst, acc, bits, 6u, 4);       // blocksize = 8-bit + 1
        pushFlacBits(flacConst, acc, bits, 9u, 4);       // 44100Hz
        pushFlacBits(flacConst, acc, bits, 0u, 4);       // 1ch
        pushFlacBits(flacConst, acc, bits, 4u, 3);       // 16-bit
        pushFlacBits(flacConst, acc, bits, 0u, 1);       // reserved
        pushFlacBits(flacConst, acc, bits, 0u, 8);       // UTF-8 frame 0
        pushFlacBits(flacConst, acc, bits, 15u, 8);      // blocksize - 1 = 15 (16 samples)
        pushFlacBits(flacConst, acc, bits, 0u, 8);       // CRC-8 placeholder
        // CONSTANT subframe: pad(0) + type(000000) + wasted(0) + 16-bit sample(1234)
        pushFlacBits(flacConst, acc, bits, 0u, 8);
        pushFlacBits(flacConst, acc, bits, 1234u, 16);
        // CRC-16 placeholder
        pushFlacBits(flacConst, acc, bits, 0u, 16);
        if (bits > 0) flacConst.push_back(static_cast<uint8_t>((acc << (8 - bits)) & 0xFFu));
    }
    openck::PcmClip clip;
    std::string err;
    CHECK(openck::DecodeFlac(flacConst.data(), flacConst.size(), clip, err));
    CHECK(clip.sampleRate == 44100 && clip.channels == 1 && clip.samples.size() == 16u);
    if (clip.samples.size() == 16u)
        CHECK(clip.samples[0] == 1234 && clip.samples[15] == 1234);

    // Also test via DecodeAudioMemory dispatch.
    CHECK(openck::DecodeAudioMemory(flacConst.data(), flacConst.size(), clip, err));
    CHECK(clip.samples.size() == 16u);

    // VERBATIM stereo frame with 4 frames.
    std::vector<uint8_t> flacVerb = makeFlacHeader(48000u, 2u, 16u, 4u);
    {
        uint64_t acc = 0; int bits = 0;
        pushFlacBits(flacVerb, acc, bits, 0x3FFEu, 14);
        pushFlacBits(flacVerb, acc, bits, 0u, 1);
        pushFlacBits(flacVerb, acc, bits, 0u, 1);
        pushFlacBits(flacVerb, acc, bits, 6u, 4);  // 8-bit bs - 1
        pushFlacBits(flacVerb, acc, bits, 10u, 4); // 48000Hz
        pushFlacBits(flacVerb, acc, bits, 1u, 4);  // 2ch independent
        pushFlacBits(flacVerb, acc, bits, 4u, 3);  // 16-bit
        pushFlacBits(flacVerb, acc, bits, 0u, 1);
        pushFlacBits(flacVerb, acc, bits, 0u, 8);  // frame 0
        pushFlacBits(flacVerb, acc, bits, 3u, 8);  // bs = 4
        pushFlacBits(flacVerb, acc, bits, 0u, 8);  // CRC-8
        // ch 0 VERBATIM: pad(0) + type(000001) + wasted(0) = 0x02
        pushFlacBits(flacVerb, acc, bits, 0x02u, 8);
        for (int16_t s : {int16_t(100), int16_t(-200), int16_t(300), int16_t(-400)})
            pushFlacBits(flacVerb, acc, bits, static_cast<uint16_t>(s), 16);
        // ch 1 VERBATIM
        pushFlacBits(flacVerb, acc, bits, 0x02u, 8);
        for (int16_t s : {int16_t(10), int16_t(20), int16_t(-30), int16_t(-40)})
            pushFlacBits(flacVerb, acc, bits, static_cast<uint16_t>(s), 16);
        pushFlacBits(flacVerb, acc, bits, 0u, 16); // CRC-16
        if (bits > 0) flacVerb.push_back(static_cast<uint8_t>((acc << (8 - bits)) & 0xFFu));
    }
    CHECK(openck::DecodeFlac(flacVerb.data(), flacVerb.size(), clip, err));
    CHECK(clip.sampleRate == 48000 && clip.channels == 2 && clip.samples.size() == 8u);
    if (clip.samples.size() == 8u) {
        CHECK(clip.samples[0] == 100 && clip.samples[1] == 10 &&
              clip.samples[2] == -200 && clip.samples[3] == 20 &&
              clip.samples[6] == -400 && clip.samples[7] == -40);
    }

    // 2. WEM 0xFFFE PCM16 (Starfield format) via DecodeWem and DecodeAudioMemory.
    std::vector<uint8_t> wemPcm;
    AppendTag(wemPcm, "RIFF");
    AppendU32(wemPcm, 4u + 8u + 24u + 8u + 8u);
    AppendTag(wemPcm, "WAVE");
    AppendTag(wemPcm, "fmt ");
    AppendU32(wemPcm, 24u);
    AppendU16(wemPcm, 0xFFFEu);
    AppendU16(wemPcm, 1u);
    AppendU32(wemPcm, 48000u);
    AppendU32(wemPcm, 96000u);
    AppendU16(wemPcm, 2u);
    AppendU16(wemPcm, 16u);
    AppendU16(wemPcm, 6u);
    AppendU16(wemPcm, 0u);
    AppendU32(wemPcm, 0x4101u);
    AppendTag(wemPcm, "data");
    AppendU32(wemPcm, 8u);
    for (int16_t s : {int16_t(0), int16_t(1000), int16_t(-2000), int16_t(3000)})
        AppendU16(wemPcm, static_cast<uint16_t>(s));
    CHECK(openck::DecodeAudioMemory(wemPcm.data(), wemPcm.size(), clip, err));
    CHECK(clip.sampleRate == 48000 && clip.channels == 1 && clip.samples.size() == 4u);
    if (clip.samples.size() == 4u)
        CHECK(clip.samples[1] == 1000 && clip.samples[2] == -2000 && clip.samples[3] == 3000);

    // 3. WEM 0x0011 IMA-ADPCM mono block.
    std::vector<uint8_t> wemIma;
    AppendTag(wemIma, "RIFF");
    AppendU32(wemIma, 4u + 8u + 16u + 8u + 8u);
    AppendTag(wemIma, "WAVE");
    AppendTag(wemIma, "fmt ");
    AppendU32(wemIma, 16u);
    AppendU16(wemIma, 0x0011u);
    AppendU16(wemIma, 1u);
    AppendU32(wemIma, 22050u);
    AppendU32(wemIma, 11025u);
    AppendU16(wemIma, 8u);
    AppendU16(wemIma, 4u);
    AppendTag(wemIma, "data");
    AppendU32(wemIma, 8u);
    AppendU16(wemIma, 100u); // initial predictor
    wemIma.push_back(0u);    // stepIndex
    wemIma.push_back(0u);    // reserved
    wemIma.push_back(0x12u); wemIma.push_back(0x34u); wemIma.push_back(0x56u); wemIma.push_back(0x78u);
    CHECK(openck::DecodeWem(wemIma.data(), wemIma.size(), clip, err));
    CHECK(clip.sampleRate == 22050 && clip.channels == 1 && clip.samples.size() == 9u);
    if (!clip.samples.empty())
        CHECK(clip.samples[0] == 100);

    // 4. WEM 0xFFFF Wwise Vorbis parses typed metadata and returns explicit diagnostic error.
    std::vector<uint8_t> wemVorb;
    AppendTag(wemVorb, "RIFF");
    AppendU32(wemVorb, 4u + 8u + 66u + 8u + 4u);
    AppendTag(wemVorb, "WAVE");
    AppendTag(wemVorb, "fmt ");
    AppendU32(wemVorb, 66u);
    AppendU16(wemVorb, 0xFFFFu);
    AppendU16(wemVorb, 2u);
    AppendU32(wemVorb, 48000u);
    AppendU32(wemVorb, 12000u);
    AppendU16(wemVorb, 0u);
    AppendU16(wemVorb, 0u);
    AppendU16(wemVorb, 48u);       // cbSize (+16)
    AppendU16(wemVorb, 0u);        // Wwise flags/reserved (+18)
    AppendU32(wemVorb, 0x3102u);   // channelMask (+20)
    AppendU32(wemVorb, 1632000u);  // totalPcmFrames
    AppendU32(wemVorb, 0u);        // loopCount
    AppendU32(wemVorb, 0u);        // loopStartPacketOffset
    AppendU32(wemVorb, 0u);
    AppendU32(wemVorb, 396u);      // setupPacketOffset
    AppendU32(wemVorb, 613u);      // firstAudioPacketOffset
    AppendU32(wemVorb, 0u);
    AppendU32(wemVorb, 0u);
    AppendU32(wemVorb, 0u);
    AppendU32(wemVorb, 0x12345678u); // uid
    wemVorb.push_back(8u);         // blockSize0Pow
    wemVorb.push_back(11u);        // blockSize1Pow
    AppendTag(wemVorb, "data");
    AppendU32(wemVorb, 4u);
    AppendU32(wemVorb, 0u);
    openck::WemVorbisInfo vi;
    CHECK(openck::ParseWemVorbisInfo(wemVorb.data(), wemVorb.size(), vi, err));
    CHECK(vi.sampleRate == 48000u && vi.channels == 2u && vi.totalPcmFrames == 1632000u &&
          vi.setupPacketOffset == 396u && vi.firstAudioPacketOffset == 613u &&
          vi.blockSize0Pow == 8u && vi.blockSize1Pow == 11u);
    CHECK(!openck::DecodeWem(wemVorb.data(), wemVorb.size(), clip, err));
    CHECK(err.find("Wwise Vorbis") != std::string::npos && err.find("1632000") != std::string::npos);

    // 5. Optional ww2ogg codebook override hook + ReconstructWwiseVorbisToOgg bounds rejection.
    openck::SetWwiseCodebooksPath("nonexistent_codebooks.bin");
    CHECK(openck::WwiseCodebooksPath() == "nonexistent_codebooks.bin");
    std::vector<uint8_t> oggOut;
    CHECK(!openck::ReconstructWwiseVorbisToOgg(wemVorb.data(), wemVorb.size(), nullptr, 0u, oggOut, err));
    openck::SetWwiseCodebooksPath("");

    // 6. Live Starfield 0xFFFF WEM + 0xFFFE WEM end-to-end decode using embedded aoTuV 6.03 codebooks.
    const std::string sfBa2Path = "F:\\XboxGames\\Starfield\\Content\\Data\\Starfield - WwiseSounds01.ba2";
    if (std::filesystem::is_regular_file(sfBa2Path)) {
        openck::Ba2Reader ba2;
        std::string berr;
        if (ba2.LoadFile(sfBa2Path, &berr)) {
            int vorbOk = 0, vorbTried = 0, pcmOk = 0, pcmTried = 0;
            std::string firstVorbErr;
            for (const std::string &name : ba2.EntryNames()) {
                if (vorbOk >= 10 && pcmOk >= 2)
                    break;
                if (vorbTried >= 40 && pcmTried >= 10)
                    break;
                std::vector<uint8_t> raw;
                if (!ba2.Extract(name, raw, &berr) || raw.size() < 44u)
                    continue;
                if (std::memcmp(raw.data(), "RIFF", 4) != 0 || std::memcmp(raw.data() + 8, "WAVE", 4) != 0)
                    continue;
                const uint16_t tag = static_cast<uint16_t>(raw[20]) | (static_cast<uint16_t>(raw[21]) << 8);
                if (tag == 0xFFFFu && vorbOk < 10 && vorbTried < 40) {
                    ++vorbTried;
                    openck::PcmClip wclip;
                    std::string werr;
                    if (openck::DecodeWem(raw.data(), raw.size(), wclip, werr) && wclip.FrameCount() > 0u) {
                        openck::WemVorbisInfo wvi;
                        std::string ig;
                        if (openck::ParseWemVorbisInfo(raw.data(), raw.size(), wvi, ig) && wvi.totalPcmFrames > 0u)
                            CHECK(wclip.FrameCount() == wvi.totalPcmFrames);
                        double sumSq = 0.0;
                        int peak = 0;
                        for (int16_t s : wclip.samples) {
                            const int a = s < 0 ? -int(s) : int(s);
                            if (a > peak) peak = a;
                            const double v = double(s) / 32768.0;
                            sumSq += v * v;
                        }
                        const double rms = std::sqrt(sumSq / double(wclip.samples.size()));
                        CHECK(std::isfinite(rms) && peak > 0);
                        std::printf("M46 live SF WEM 0xFFFF OK: %s rate=%d ch=%d frames=%zu dur=%.2fs rms=%.4f peak=%d\n",
                                    name.c_str(), wclip.sampleRate, wclip.channels, wclip.FrameCount(),
                                    wclip.DurationSeconds(), rms, peak);
                        ++vorbOk;
                    } else if (firstVorbErr.empty()) {
                        firstVorbErr = name + ": " + werr;
                    }
                } else if (tag == 0xFFFEu && pcmOk < 2 && pcmTried < 10) {
                    ++pcmTried;
                    openck::PcmClip wclip;
                    std::string werr;
                    if (openck::DecodeWem(raw.data(), raw.size(), wclip, werr) && wclip.FrameCount() > 0u) {
                        std::printf("M46 live SF WEM 0xFFFE OK: %s rate=%d ch=%d frames=%zu dur=%.2fs\n",
                                    name.c_str(), wclip.sampleRate, wclip.channels, wclip.FrameCount(),
                                    wclip.DurationSeconds());
                        ++pcmOk;
                    }
                }
            }
            std::printf("M46 live SF WEM summary: 0xFFFF=%d/%d 0xFFFE=%d/%d\n",
                        vorbOk, vorbTried, pcmOk, pcmTried);
            if (vorbOk < vorbTried && !firstVorbErr.empty())
                std::fprintf(stderr, "First SF 0xFFFF error: %s\n", firstVorbErr.c_str());
            CHECK(pcmOk >= 1);
            CHECK(vorbOk >= 10 && vorbOk == vorbTried);
        }
    } else {
        std::printf("M46 live SF WEM decode: skipped (Starfield - WwiseSounds01.ba2 not installed)\n");
    }

    std::printf("M46 FLAC + WEM decoders: ok\n");
}

void TestPhase3EfxAndStreaming()
{
    using namespace openck;
    // EFX zone presets: interiors reverberate longer than open air; halls > stone > ship cabin.
    const EfxReverbPreset ext = EfxReverbPresetForZone(AudioZone::Exterior);
    const EfxReverbPreset stone = EfxReverbPresetForZone(AudioZone::InteriorStone);
    const EfxReverbPreset hall = EfxReverbPresetForZone(AudioZone::InteriorHall);
    const EfxReverbPreset cabin = EfxReverbPresetForZone(AudioZone::ShipCabin);
    auto valid = [](const EfxReverbPreset &p) {
        return p.density >= 0.0f && p.density <= 1.0f && p.diffusion >= 0.0f && p.diffusion <= 1.0f &&
               p.gain >= 0.0f && p.gain <= 1.0f && p.gainHF >= 0.0f && p.gainHF <= 1.0f &&
               p.decayTime > 0.0f && p.decayHFRatio > 0.0f && p.reflectionsGain >= 0.0f &&
               p.reflectionsDelay >= 0.0f && p.lateReverbGain >= 0.0f && p.lateReverbDelay >= 0.0f &&
               p.airAbsorptionGainHF >= 0.0f && p.airAbsorptionGainHF <= 1.0f && p.roomRolloffFactor >= 0.0f;
    };
    CHECK(valid(ext) && valid(stone) && valid(hall) && valid(cabin));
    CHECK(hall.decayTime > stone.decayTime && stone.decayTime > ext.decayTime);
    CHECK(hall.gain > stone.gain && stone.gain > ext.gain);
    CHECK(stone.decayTime > cabin.decayTime && cabin.decayTime > ext.decayTime);
    CHECK(ext.roomRolloffFactor == 0.0f && stone.roomRolloffFactor > 0.0f);

    // Low-pass direct filter: underwater muffled hardest, occluded partially, open air unity.
    const float openHF = LowPassGainHF(false, false);
    const float occHF = LowPassGainHF(false, true);
    const float uwHF = LowPassGainHF(true, false);
    const float uwOccHF = LowPassGainHF(true, true);
    CHECK(openHF == 1.0f);
    CHECK(occHF > 0.0f && occHF < 0.5f);
    CHECK(uwHF > 0.0f && uwHF < occHF);
    CHECK(uwOccHF == uwHF);

    // Ring cursor non-loop: exact chunking, last chunk flagged EOS, then finished.
    {
        StreamRingCursor cursor(1000, 320, false);
        StreamChunk c;
        CHECK(cursor.Next(c) && c.startFrame == 0 && c.frameCount == 320 && !c.endOfStream);
        CHECK(cursor.Next(c) && c.startFrame == 320 && c.frameCount == 320 && !c.endOfStream);
        CHECK(cursor.Next(c) && c.startFrame == 640 && c.frameCount == 320 && !c.endOfStream);
        CHECK(cursor.Next(c) && c.startFrame == 960 && c.frameCount == 40 && c.endOfStream);
        CHECK(!cursor.Next(c));
        CHECK(cursor.Finished() && cursor.ChunksProduced() == 4u);
    }
    // Ring cursor loop: wraps at the end, never finishes, chunk sizes never exceed total.
    {
        StreamRingCursor cursor(1000, 320, true);
        StreamChunk c;
        size_t totalFrames = 0;
        bool allValid = true;
        for (int i = 0; i < 10; ++i) {
            if (!cursor.Next(c)) { allValid = false; break; }
            allValid = allValid && c.frameCount > 0 && c.startFrame + c.frameCount <= 1000u && !c.endOfStream;
            totalFrames += c.frameCount;
        }
        CHECK(allValid && totalFrames == 2u * 1000u + 320u + 320u); // two loops plus first two chunks
        CHECK(!cursor.Finished() && cursor.ChunksProduced() == 10u);
    }
    // Chunk larger than clip and zero-total edge cases.
    {
        StreamRingCursor cursor(50, 512, false);
        StreamChunk c;
        CHECK(cursor.Next(c) && c.startFrame == 0 && c.frameCount == 50 && c.endOfStream);
        CHECK(!cursor.Next(c));
        StreamRingCursor empty(0, 128, true);
        CHECK(!empty.Next(c));
    }

    // Live device path (graceful when no OpenAL device): zone switch, EFX query, streaming queue.
    AudioEngine audio;
    std::string status;
    const bool init = audio.Initialize(&status);
    std::printf("M46 phase3 audio backend: %s\n", audio.BackendName().c_str());
    CHECK(init || !status.empty());
    if (init && audio.HasDevice()) {
        audio.SetAcousticZone(AudioZone::InteriorStone);
        CHECK(audio.AcousticZone() == AudioZone::InteriorStone);
        audio.SetAcousticZone(AudioZone::InteriorHall);
        CHECK(audio.AcousticZone() == AudioZone::InteriorHall);
        audio.SetAcousticZone(AudioZone::Exterior);
        CHECK(audio.AcousticZone() == AudioZone::Exterior);
        std::printf("M46 phase3 EFX available: %s\n", audio.HasEfx() ? "yes" : "no");

        std::vector<int16_t> samples(16000);
        for (size_t i = 0; i < samples.size(); ++i)
            samples[i] = static_cast<int16_t>(8000.0 * std::sin(double(i) * 0.12));
        const std::vector<uint8_t> wav = MakeSyntheticWav(8000, 1, samples); // 2s -> >1 chunk
        std::string loadErr;
        const AudioEngine::SoundHandle sound = audio.LoadSoundFromMemory(wav, &loadErr);
        CHECK(sound != 0);
        if (sound != 0) {
            const AudioEngine::StreamHandle stream = audio.PlayStreaming(sound, 0.5f, true, true);
            CHECK(stream != 0);
            if (stream == 0)
                std::printf("stream error: %s\n", audio.LastError().c_str());
            if (stream != 0) {
                audio.SetStreamVolume(stream, 0.3f);
                for (int i = 0; i < 8; ++i)
                    audio.UpdateStreams();
                audio.StopStreaming(stream);
            }
            const AudioEngine::VoiceHandle voice = audio.Play(sound, {}, 0.4f, false, true);
            CHECK(voice != 0);
            if (voice == 0)
                std::printf("voice error: %s\n", audio.LastError().c_str());
            if (voice != 0) {
                audio.SetVoiceOccluded(voice, true);
                audio.SetVoiceOccluded(voice, false);
                audio.SetUnderwater(true);
                CHECK(audio.Underwater());
                audio.SetUnderwater(false);
                audio.Stop(voice);
            }
        }
    } else {
        std::printf("M46 phase3 live OpenAL checks skipped (no device)\n");
    }
    audio.Shutdown();
    std::printf("M46 Phase3 EFX + streaming ring helper: ok\n");
}

} // namespace

int main()
{
    TestFuzExtractionAndRoundTrip();
    TestLipVisemeTrack();
    TestCorruptFuzAndInvalidXwm();
    TestProceduralBuiltinSfx();
    TestLiveSkyrimFuzOrXwm();
    TestFlacAndWemDecoders();
    TestPhase3EfxAndStreaming();

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
