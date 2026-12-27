// OpenCK v4.2 M51: Zero-Qt SCEN parsing & playback verification.
#include "EsmReader.hpp"
#include "GameSession.hpp"
#include "GameWorld.hpp"
#include "PhysicsWorld.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int gChecks = 0;
int gFailures = 0;

void Check(bool ok, const char *expr, int line)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void AppendU16(std::vector<uint8_t> &buf, uint16_t v)
{
    const auto *p = reinterpret_cast<const uint8_t *>(&v);
    buf.insert(buf.end(), p, p + sizeof(v));
}

void AppendU32(std::vector<uint8_t> &buf, uint32_t v)
{
    const auto *p = reinterpret_cast<const uint8_t *>(&v);
    buf.insert(buf.end(), p, p + sizeof(v));
}

void AppendF32(std::vector<uint8_t> &buf, float v)
{
    const auto *p = reinterpret_cast<const uint8_t *>(&v);
    buf.insert(buf.end(), p, p + sizeof(v));
}

void AppendTag(std::vector<uint8_t> &buf, const char tag[4])
{
    buf.insert(buf.end(), tag, tag + 4);
}

void AppendSub(std::vector<uint8_t> &buf, const char tag[4], const std::vector<uint8_t> &data)
{
    AppendTag(buf, tag);
    AppendU16(buf, static_cast<uint16_t>(data.size()));
    buf.insert(buf.end(), data.begin(), data.end());
}

void AppendSubZ(std::vector<uint8_t> &buf, const char tag[4], const std::string &s)
{
    std::vector<uint8_t> d(s.begin(), s.end());
    d.push_back(0);
    AppendSub(buf, tag, d);
}

void AppendSubU16(std::vector<uint8_t> &buf, const char tag[4], uint16_t v)
{
    std::vector<uint8_t> d;
    AppendU16(d, v);
    AppendSub(buf, tag, d);
}

void AppendSubU32(std::vector<uint8_t> &buf, const char tag[4], uint32_t v)
{
    std::vector<uint8_t> d;
    AppendU32(d, v);
    AppendSub(buf, tag, d);
}

void AppendSubF32(std::vector<uint8_t> &buf, const char tag[4], float v)
{
    std::vector<uint8_t> d;
    AppendF32(d, v);
    AppendSub(buf, tag, d);
}

std::vector<uint8_t> MakeRecord24(const char tag[4], uint32_t formId, const std::vector<uint8_t> &payload)
{
    std::vector<uint8_t> rec;
    AppendTag(rec, tag);
    AppendU32(rec, static_cast<uint32_t>(payload.size()));
    AppendU32(rec, 0u);
    AppendU32(rec, formId);
    AppendU32(rec, 0u);
    AppendU16(rec, 44u);
    AppendU16(rec, 0u);
    rec.insert(rec.end(), payload.begin(), payload.end());
    return rec;
}

std::vector<uint8_t> MakeGroup24(const char label[4], const std::vector<uint8_t> &body)
{
    std::vector<uint8_t> g;
    AppendTag(g, "GRUP");
    AppendU32(g, static_cast<uint32_t>(24u + body.size()));
    AppendTag(g, label);
    AppendU32(g, 0u);
    AppendU32(g, 0u);
    AppendU32(g, 0u);
    g.insert(g.end(), body.begin(), body.end());
    return g;
}

std::vector<uint8_t> BuildSyntheticScenePlugin()
{
    // TES4 header
    std::vector<uint8_t> hedr;
    AppendF32(hedr, 1.70f);
    AppendU32(hedr, 2u);
    AppendU32(hedr, 0x00001000u);
    std::vector<uint8_t> tes4Payload;
    AppendSub(tes4Payload, "HEDR", hedr);
    std::vector<uint8_t> esm = MakeRecord24("TES4", 0u, tes4Payload);

    // Simple CELL so GameWorld can load cleanly.
    std::vector<uint8_t> cellPayload;
    AppendSubZ(cellPayload, "EDID", "M51TestCell");
    AppendSubU16(cellPayload, "DATA", 1u); // interior
    std::vector<uint8_t> cellGrup = MakeGroup24("CELL", MakeRecord24("CELL", 0x00000100u, cellPayload));
    esm.insert(esm.end(), cellGrup.begin(), cellGrup.end());

    // Verified TES5 SCEN layout: FNAM, HNAM phases, ALID actors, ANAM actions, PNAM/INAM/VNAM.
    std::vector<uint8_t> scen;
    AppendSubZ(scen, "EDID", "M51DemoScene");
    AppendSubU32(scen, "FNAM", 3u);
    // Phase 0: Intro
    AppendSub(scen, "HNAM", {});
    AppendSubZ(scen, "NAM0", "Intro");
    AppendSub(scen, "NEXT", {});
    AppendSub(scen, "NEXT", {});
    AppendSubU32(scen, "WNAM", 250u);
    AppendSub(scen, "HNAM", {});
    // Phase 1: Finale
    AppendSub(scen, "HNAM", {});
    AppendSubZ(scen, "NAM0", "Finale");
    AppendSub(scen, "NEXT", {});
    AppendSub(scen, "NEXT", {});
    AppendSubU32(scen, "WNAM", 200u);
    AppendSub(scen, "HNAM", {});
    // Actors
    AppendSubU32(scen, "ALID", 5u);
    AppendSubU32(scen, "LNAM", 0u);
    AppendSubU32(scen, "DNAM", 0x1Au);
    AppendSubU32(scen, "ALID", 6u);
    AppendSubU32(scen, "LNAM", 1u);
    AppendSubU32(scen, "DNAM", 0x02u);
    // Action 0: Dialogue in phase 0
    AppendSubU16(scen, "ANAM", 0u);
    AppendSubZ(scen, "NAM0", "Greeting");
    AppendSubU32(scen, "ALID", 5u);
    AppendSubU32(scen, "INAM", 1u);
    AppendSubU32(scen, "SNAM", 0u);
    AppendSubU32(scen, "ENAM", 0u);
    AppendSubU32(scen, "DATA", 0x00002222u);
    AppendSubU32(scen, "HTID", 6u);
    AppendSubF32(scen, "DMAX", 10.0f);
    AppendSubF32(scen, "DMIN", 1.0f);
    AppendSubU32(scen, "DEMO", 0u);
    AppendSubU32(scen, "DEVA", 0u);
    AppendSub(scen, "ANAM", {});
    // Action 1: Timer (0.5s) in phase 0
    AppendSubU16(scen, "ANAM", 2u);
    AppendSubZ(scen, "NAM0", "PauseBeat");
    AppendSubU32(scen, "ALID", 5u);
    AppendSubU32(scen, "INAM", 2u);
    AppendSubU32(scen, "SNAM", 0u);
    AppendSubU32(scen, "ENAM", 0u);
    AppendSubF32(scen, "SNAM", 0.5f);
    AppendSub(scen, "ANAM", {});
    // Action 2: Package in phase 1
    AppendSubU16(scen, "ANAM", 1u);
    AppendSubZ(scen, "NAM0", "WalkAway");
    AppendSubU32(scen, "ALID", 6u);
    AppendSubU32(scen, "INAM", 3u);
    AppendSubU32(scen, "SNAM", 1u);
    AppendSubU32(scen, "ENAM", 1u);
    AppendSubU32(scen, "PNAM", 0x00003333u);
    AppendSub(scen, "ANAM", {});
    // Footer
    AppendSubU32(scen, "PNAM", 0x00004444u);
    AppendSubU32(scen, "INAM", 3u);
    std::vector<uint8_t> vnam(16, 0x01);
    AppendSub(scen, "VNAM", vnam);

    std::vector<uint8_t> scenGrup = MakeGroup24("SCEN", MakeRecord24("SCEN", 0x00005555u, scen));
    esm.insert(esm.end(), scenGrup.begin(), scenGrup.end());
    return esm;
}

void TestSyntheticSceneParseAndPlayback()
{
    const std::vector<uint8_t> bytes = BuildSyntheticScenePlugin();
    openck::EsmPlugin plugin;
    std::string error;
    CHECK(openck::EsmReader::Parse(bytes.data(), bytes.size(), plugin, error));
    CHECK(plugin.scenes.size() == 1);

    const openck::EsmScene *sc = plugin.FindScene("M51DemoScene");
    CHECK(sc != nullptr);
    CHECK(plugin.FindSceneByFormId(0x00005555u) == sc);
    if (sc != nullptr) {
        CHECK(sc->flags == 3u);
        CHECK(sc->questFormId == 0x00004444u);
        CHECK(sc->lastActionIndex == 3u);
        CHECK(sc->phases.size() == 2);
        CHECK(sc->phases[0].name == "Intro");
        CHECK(sc->phases[0].width == 250u);
        CHECK(sc->phases[1].name == "Finale");
        CHECK(sc->actors.size() == 2);
        CHECK(sc->actors[0].aliasId == 5u);
        CHECK(sc->actors[0].behaviorFlags == 0x1Au);
        CHECK(sc->actors[1].aliasId == 6u);
        CHECK(sc->actions.size() == 3);
        CHECK(sc->actions[0].type == openck::EsmSceneAction::Dialogue);
        CHECK(sc->actions[0].topicFormId == 0x00002222u);
        CHECK(sc->actions[1].type == openck::EsmSceneAction::Timer);
        CHECK(sc->actions[1].timerSeconds > 0.49f && sc->actions[1].timerSeconds < 0.51f);
        CHECK(sc->actions[2].type == openck::EsmSceneAction::Package);
        CHECK(sc->actions[2].packageFormId == 0x00003333u);
    }

    // Playback test in GameSession via a temp .esp file (exercises full file-backed LoadFile path).
    const std::filesystem::path tmpEsp =
        std::filesystem::temp_directory_path() / "openck_m51_scene_test.esp";
    {
        std::ofstream out(tmpEsp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    openck::GameWorldLoadOptions opts;
    openck::GameSession session;
    const bool initOk = session.Initialize(tmpEsp.string(), &error, "M51TestCell", &opts);
    if (!initOk)
        std::fprintf(stderr, "Initialize error: %s\n", error.c_str());
    CHECK(initOk);

    CHECK(!session.IsSceneActive());
    CHECK(session.StartScene("M51DemoScene"));
    CHECK(session.IsSceneActive());
    CHECK(session.ActiveSceneId() == "M51DemoScene");
    CHECK(session.ActiveScenePhase() == 0u);

    // Tick 0.25s: Dialogue completes, Timer still running -> stays on phase 0.
    session.Update(0.25f);
    CHECK(session.IsSceneActive());
    CHECK(session.ActiveScenePhase() == 0u);
    CHECK(session.SceneActionsCompleted() == 1u);

    // Tick 0.30s: Timer completes -> advances to phase 1.
    session.Update(0.30f);
    CHECK(session.IsSceneActive());
    CHECK(session.ActiveScenePhase() == 1u);
    CHECK(session.SceneActionsCompleted() == 2u);

    // Tick 0.05s: Package completes -> scene completes cleanly.
    session.Update(0.05f);
    CHECK(!session.IsSceneActive());
    CHECK(session.SceneActionsCompleted() == 3u);
    CHECK(session.SceneLog().size() >= 5u);

    // StopScene cancellation test.
    CHECK(session.StartScene("00005555"));
    CHECK(session.IsSceneActive());
    CHECK(session.StopScene("M51DemoScene"));
    CHECK(!session.IsSceneActive());

    std::error_code ec;
    std::filesystem::remove(tmpEsp, ec);

    std::printf("M51 synthetic SCEN: scenes=%zu phases=2 actors=2 actions=3 playback=ok cancel=ok\n",
                plugin.scenes.size());
}

void TestLiveSkyrimScenes()
{
    const std::filesystem::path skyrimEsm =
        R"(C:\XboxGames\The Elder Scrolls V- Skyrim Special Edition (PC)\Content\Data\Skyrim.esm)";
    if (!std::filesystem::exists(skyrimEsm)) {
        std::printf("M51 live Skyrim SCEN: skipped (Skyrim.esm not present)\n");
        return;
    }
    openck::EsmPlugin plugin;
    std::string error;
    CHECK(openck::EsmReader::LoadFile(skyrimEsm.string(), plugin, error));
    CHECK(plugin.scenes.size() > 1000);
    size_t withPhases = 0, withActors = 0, withActions = 0;
    for (const openck::EsmScene &s : plugin.scenes) {
        if (!s.phases.empty()) ++withPhases;
        if (!s.actors.empty()) ++withActors;
        if (!s.actions.empty()) ++withActions;
    }
    CHECK(withPhases > 500);
    CHECK(withActors > 500);
    CHECK(withActions > 500);
    std::printf("M51 live Skyrim SCEN: total=%zu withPhases=%zu withActors=%zu withActions=%zu\n",
                plugin.scenes.size(), withPhases, withActors, withActions);
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    openck::PhysicsWorld::InitializeJolt();
    TestSyntheticSceneParseAndPlayback();
    TestLiveSkyrimScenes();
    openck::PhysicsWorld::ShutdownJolt();
    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d / %d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
