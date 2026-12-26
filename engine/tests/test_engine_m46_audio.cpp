// OpenCK v4.0 M46 tests: zero-Qt FUZE/XWMA decoder, built-in procedural SFX synthesizer,
// and conditional live Skyrim SE .fuz/.xwm decode verification.
#include "audio/AudioEngine.hpp"
#include "audio/FuzXwmDecoder.hpp"
#include "io/BsaReader.hpp"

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

    std::printf("M46 corrupt FUZE/XWMA rejection: ok\n");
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
        std::printf("M46 live SSE decode: archive='%s' entry='%s' raw=%zu rate=%d ch=%d frames=%zu dur=%.3fs\n",
                    bsaPath.filename().u8string().c_str(), target.c_str(), raw.size(),
                    clip.sampleRate, clip.channels, clip.FrameCount(), clip.DurationSeconds());
        testedOne = true;
        break;
    }

    if (!testedOne) {
        std::printf("M46 live SSE fuz/xwm decode: skipped (no Voices/Sounds BSA found)\n");
    }
}

} // namespace

int main()
{
    TestFuzExtractionAndRoundTrip();
    TestCorruptFuzAndInvalidXwm();
    TestProceduralBuiltinSfx();
    TestLiveSkyrimFuzOrXwm();

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d/%d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
