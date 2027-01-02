// OpenCK v4.2 M51: Zero-Qt SCEN parsing & playback verification.
#include "EsmReader.hpp"
#include "GameSession.hpp"
#include "GameWorld.hpp"
#include "PhysicsWorld.hpp"
#include "SkyrimConditions.hpp"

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

std::vector<uint8_t> MakeGroup24Typed(uint32_t labelId, int32_t groupType, const std::vector<uint8_t> &body)
{
    std::vector<uint8_t> g;
    AppendTag(g, "GRUP");
    AppendU32(g, static_cast<uint32_t>(24u + body.size()));
    AppendU32(g, labelId);
    AppendU32(g, static_cast<uint32_t>(groupType));
    AppendU32(g, 0u);
    AppendU32(g, 0u);
    g.insert(g.end(), body.begin(), body.end());
    return g;
}

std::vector<uint8_t> MakeGroup24(const char label[4], const std::vector<uint8_t> &body)
{
    uint32_t labelId = 0;
    std::memcpy(&labelId, label, 4);
    return MakeGroup24Typed(labelId, 0, body);
}

std::vector<uint8_t> MakeStandardCtda32(uint16_t function, uint32_t param1, uint32_t param2, float value,
                                        uint8_t operatorFlags = 0u)
{
    std::vector<uint8_t> body(32, 0u);
    body[0] = operatorFlags;
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    std::memcpy(body.data() + 4, &bits, sizeof(bits));
    body[8] = static_cast<uint8_t>(function & 0xffu);
    body[9] = static_cast<uint8_t>((function >> 8) & 0xffu);
    std::memcpy(body.data() + 12, &param1, sizeof(param1));
    std::memcpy(body.data() + 16, &param2, sizeof(param2));
    return body;
}

bool SceneLogContains(const std::vector<std::string> &log, const std::string &needle, size_t startIndex = 0)
{
    for (size_t i = startIndex; i < log.size(); ++i) {
        if (log[i].find(needle) != std::string::npos)
            return true;
    }
    return false;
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

std::vector<uint8_t> BuildPhase6eScenePlugin()
{
    std::vector<uint8_t> hedr;
    AppendF32(hedr, 1.70f);
    AppendU32(hedr, 9u);
    AppendU32(hedr, 0x00007000u);
    std::vector<uint8_t> tes4Payload;
    AppendSub(tes4Payload, "HEDR", hedr);
    std::vector<uint8_t> esm = MakeRecord24("TES4", 0u, tes4Payload);

    // GLOB: M51GateGlobal (initially 0.0f)
    std::vector<uint8_t> globPayload;
    AppendSubZ(globPayload, "EDID", "M51GateGlobal");
    AppendSub(globPayload, "FNAM", {static_cast<uint8_t>('f')});
    AppendSubF32(globPayload, "FLTV", 0.0f);
    std::vector<uint8_t> globGrup = MakeGroup24("GLOB", MakeRecord24("GLOB", 0x00001010u, globPayload));
    esm.insert(esm.end(), globGrup.begin(), globGrup.end());

    // NPC_: M51SpeakerNpc
    std::vector<uint8_t> npcPayload;
    AppendSubZ(npcPayload, "EDID", "M51SpeakerNpc");
    AppendSubZ(npcPayload, "FULL", "M51 Speaker");
    AppendSub(npcPayload, "ACBS", std::vector<uint8_t>(20, 0u));
    std::vector<uint8_t> npcGrup = MakeGroup24("NPC_", MakeRecord24("NPC_", 0x00001020u, npcPayload));
    esm.insert(esm.end(), npcGrup.begin(), npcGrup.end());

    // CELL + child ACHR M51SpeakerRef
    std::vector<uint8_t> cellPayload;
    AppendSubZ(cellPayload, "EDID", "M51Phase6eCell");
    AppendSubU16(cellPayload, "DATA", 1u);
    std::vector<uint8_t> achrPayload;
    AppendSubZ(achrPayload, "EDID", "M51SpeakerRef");
    AppendSubU32(achrPayload, "NAME", 0x00001020u);
    std::vector<uint8_t> refData;
    AppendF32(refData, 100.0f);
    AppendF32(refData, 100.0f);
    AppendF32(refData, 0.0f);
    AppendF32(refData, 0.0f);
    AppendF32(refData, 0.0f);
    AppendF32(refData, 0.0f);
    AppendSub(achrPayload, "DATA", refData);
    std::vector<uint8_t> cellBody = MakeRecord24("CELL", 0x00000200u, cellPayload);
    std::vector<uint8_t> cellChildren =
        MakeGroup24Typed(0x00000200u, 6, MakeRecord24("ACHR", 0x00001021u, achrPayload));
    cellBody.insert(cellBody.end(), cellChildren.begin(), cellChildren.end());
    std::vector<uint8_t> cellGrup = MakeGroup24("CELL", cellBody);
    esm.insert(esm.end(), cellGrup.begin(), cellGrup.end());

    // PACK: M51WalkPackage
    std::vector<uint8_t> packPayload;
    AppendSubZ(packPayload, "EDID", "M51WalkPackage");
    std::vector<uint8_t> pkdt(12, 0u);
    pkdt[4] = 18u; // package kind
    AppendSub(packPayload, "PKDT", pkdt);
    std::vector<uint8_t> packGrup = MakeGroup24("PACK", MakeRecord24("PACK", 0x00003333u, packPayload));
    esm.insert(esm.end(), packGrup.begin(), packGrup.end());

    // QUST: M51AliasQuest with ALST=0, ALID="SpeakerAlias", ALFR=0x00001021 (M51SpeakerRef)
    std::vector<uint8_t> qustPayload;
    AppendSubZ(qustPayload, "EDID", "M51AliasQuest");
    std::vector<uint8_t> dnam(8, 0u);
    dnam[0] = 1u;
    dnam[1] = 50u;
    AppendSub(qustPayload, "DNAM", dnam);
    AppendSubU32(qustPayload, "ALST", 0u);
    AppendSubZ(qustPayload, "ALID", "SpeakerAlias");
    AppendSubU32(qustPayload, "ALFR", 0x00001021u);
    std::vector<uint8_t> qustGrup = MakeGroup24("QUST", MakeRecord24("QUST", 0x00004444u, qustPayload));
    esm.insert(esm.end(), qustGrup.begin(), qustGrup.end());

    // DIAL + nested INFO (group type 7) for live DialogueSystem::FindResponse
    std::vector<uint8_t> dialPayload;
    AppendSubZ(dialPayload, "EDID", "M51SceneTopic");
    AppendSubZ(dialPayload, "FULL", "M51 Scene Topic");
    AppendSubU32(dialPayload, "TIFC", 1u);
    std::vector<uint8_t> infoPayload;
    AppendSubZ(infoPayload, "NAM1", "Halt, traveler! Let us speak.");
    AppendSubU32(infoPayload, "ANAM", 0x00001020u); // Speaker base M51SpeakerNpc
    std::vector<uint8_t> dialBody = MakeRecord24("DIAL", 0x00002222u, dialPayload);
    std::vector<uint8_t> infoGroup =
        MakeGroup24Typed(0x00002222u, 7, MakeRecord24("INFO", 0x00002223u, infoPayload));
    dialBody.insert(dialBody.end(), infoGroup.begin(), infoGroup.end());
    std::vector<uint8_t> dialGrup = MakeGroup24("DIAL", dialBody);
    esm.insert(esm.end(), dialGrup.begin(), dialGrup.end());

    auto appendTimerAction = [](std::vector<uint8_t> &scen, const std::string &name, uint32_t aliasId,
                                uint32_t idx, uint32_t startPhase, uint32_t endPhase, float seconds,
                                const std::vector<uint8_t> *ctda = nullptr) {
        AppendSubU16(scen, "ANAM", 2u);
        AppendSubZ(scen, "NAM0", name);
        AppendSubU32(scen, "ALID", aliasId);
        AppendSubU32(scen, "INAM", idx);
        AppendSubU32(scen, "SNAM", startPhase);
        AppendSubU32(scen, "ENAM", endPhase);
        AppendSubF32(scen, "SNAM", seconds);
        if (ctda != nullptr)
            AppendSub(scen, "CTDA", *ctda);
        AppendSub(scen, "ANAM", {});
    };

    // Scene 1: M51ConcurrentA
    std::vector<uint8_t> scenA;
    AppendSubZ(scenA, "EDID", "M51ConcurrentA");
    AppendSubU32(scenA, "FNAM", 1u);
    AppendSub(scenA, "HNAM", {});
    AppendSubZ(scenA, "NAM0", "PhaseA");
    AppendSubU32(scenA, "WNAM", 200u);
    AppendSub(scenA, "HNAM", {});
    AppendSubU32(scenA, "ALID", 0u);
    AppendSubU32(scenA, "LNAM", 0u);
    AppendSubU32(scenA, "DNAM", 0u);
    appendTimerAction(scenA, "TimerA", 0u, 0u, 0u, 0u, 0.50f);
    AppendSubU32(scenA, "INAM", 1u);

    // Scene 2: M51ConcurrentB
    std::vector<uint8_t> scenB;
    AppendSubZ(scenB, "EDID", "M51ConcurrentB");
    AppendSubU32(scenB, "FNAM", 1u);
    AppendSub(scenB, "HNAM", {});
    AppendSubZ(scenB, "NAM0", "PhaseB");
    AppendSubU32(scenB, "WNAM", 200u);
    AppendSub(scenB, "HNAM", {});
    AppendSubU32(scenB, "ALID", 0u);
    AppendSubU32(scenB, "LNAM", 0u);
    AppendSubU32(scenB, "DNAM", 0u);
    appendTimerAction(scenB, "TimerB", 0u, 0u, 0u, 0u, 0.30f);
    AppendSubU32(scenB, "INAM", 1u);

    // Scene 3: M51GatedScene (phase 0 CTDA + action CTDA on GetGlobalValue(M51GateGlobal) == 1.0f)
    const std::vector<uint8_t> gateCtda = MakeStandardCtda32(74u, 0x00001010u, 0u, 1.0f, 0u);
    std::vector<uint8_t> scenGated;
    AppendSubZ(scenGated, "EDID", "M51GatedScene");
    AppendSubU32(scenGated, "FNAM", 1u);
    // Phase 0: gated by M51GateGlobal == 1
    AppendSub(scenGated, "HNAM", {});
    AppendSubZ(scenGated, "NAM0", "GatedPhase");
    AppendSubU32(scenGated, "WNAM", 200u);
    AppendSub(scenGated, "CTDA", gateCtda);
    AppendSub(scenGated, "HNAM", {});
    // Phase 1: ungated phase containing one ungated action and one action gated by M51GateGlobal == 1
    AppendSub(scenGated, "HNAM", {});
    AppendSubZ(scenGated, "NAM0", "OpenPhase");
    AppendSubU32(scenGated, "WNAM", 200u);
    AppendSub(scenGated, "HNAM", {});
    AppendSubU32(scenGated, "ALID", 0u);
    AppendSubU32(scenGated, "LNAM", 0u);
    AppendSubU32(scenGated, "DNAM", 0u);
    appendTimerAction(scenGated, "GatedPhaseTimer", 0u, 0u, 0u, 0u, 0.10f);
    appendTimerAction(scenGated, "AlwaysActionTimer", 0u, 1u, 1u, 1u, 0.10f);
    appendTimerAction(scenGated, "GatedActionTimer", 0u, 2u, 1u, 1u, 0.10f, &gateCtda);
    AppendSubU32(scenGated, "INAM", 3u);

    // Scene 4: M51QuestDialogueScene (linked to M51AliasQuest via PNAM, Dialogue + Package actions)
    std::vector<uint8_t> scenQuest;
    AppendSubZ(scenQuest, "EDID", "M51QuestDialogueScene");
    AppendSubU32(scenQuest, "FNAM", 1u);
    AppendSub(scenQuest, "HNAM", {});
    AppendSubZ(scenQuest, "NAM0", "SpeakPhase");
    AppendSubU32(scenQuest, "WNAM", 200u);
    AppendSub(scenQuest, "HNAM", {});
    AppendSub(scenQuest, "HNAM", {});
    AppendSubZ(scenQuest, "NAM0", "WalkPhase");
    AppendSubU32(scenQuest, "WNAM", 200u);
    AppendSub(scenQuest, "HNAM", {});
    AppendSubU32(scenQuest, "ALID", 0u);
    AppendSubU32(scenQuest, "LNAM", 0u);
    AppendSubU32(scenQuest, "DNAM", 0u);
    // Action 0: Dialogue in phase 0
    AppendSubU16(scenQuest, "ANAM", 0u);
    AppendSubZ(scenQuest, "NAM0", "AliasSpeak");
    AppendSubU32(scenQuest, "ALID", 0u);
    AppendSubU32(scenQuest, "INAM", 0u);
    AppendSubU32(scenQuest, "SNAM", 0u);
    AppendSubU32(scenQuest, "ENAM", 0u);
    AppendSubU32(scenQuest, "DATA", 0x00002222u);
    AppendSub(scenQuest, "ANAM", {});
    // Action 1: Package in phase 1
    AppendSubU16(scenQuest, "ANAM", 1u);
    AppendSubZ(scenQuest, "NAM0", "AliasWalk");
    AppendSubU32(scenQuest, "ALID", 0u);
    AppendSubU32(scenQuest, "INAM", 1u);
    AppendSubU32(scenQuest, "SNAM", 1u);
    AppendSubU32(scenQuest, "ENAM", 1u);
    AppendSubU32(scenQuest, "PNAM", 0x00003333u);
    AppendSub(scenQuest, "ANAM", {});
    AppendSubU32(scenQuest, "PNAM", 0x00004444u);
    AppendSubU32(scenQuest, "INAM", 2u);

    // Scene 5: M51WatcherScene (SCEN-level CTDA IsScenePlaying(M51ConcurrentB) == 1)
    const std::vector<uint8_t> isPlayingCtda = MakeStandardCtda32(248u, 0x00006002u, 0u, 1.0f, 0u);
    std::vector<uint8_t> scenWatcher;
    AppendSubZ(scenWatcher, "EDID", "M51WatcherScene");
    AppendSubU32(scenWatcher, "FNAM", 1u);
    AppendSub(scenWatcher, "CTDA", isPlayingCtda);
    AppendSub(scenWatcher, "HNAM", {});
    AppendSubZ(scenWatcher, "NAM0", "WatchPhase");
    AppendSubU32(scenWatcher, "WNAM", 200u);
    AppendSub(scenWatcher, "HNAM", {});
    appendTimerAction(scenWatcher, "WatchTimer", 0u, 0u, 0u, 0u, 0.10f);
    AppendSubU32(scenWatcher, "INAM", 1u);

    std::vector<uint8_t> scenRecords;
    const auto appendRec = [&](const std::vector<uint8_t> &r) {
        scenRecords.insert(scenRecords.end(), r.begin(), r.end());
    };
    appendRec(MakeRecord24("SCEN", 0x00006001u, scenA));
    appendRec(MakeRecord24("SCEN", 0x00006002u, scenB));
    appendRec(MakeRecord24("SCEN", 0x00006003u, scenGated));
    appendRec(MakeRecord24("SCEN", 0x00006004u, scenQuest));
    appendRec(MakeRecord24("SCEN", 0x00006005u, scenWatcher));
    std::vector<uint8_t> scenGrup = MakeGroup24("SCEN", scenRecords);
    esm.insert(esm.end(), scenGrup.begin(), scenGrup.end());
    return esm;
}

void TestPhase6eSceneExtensions()
{
    const std::vector<uint8_t> bytes = BuildPhase6eScenePlugin();
    openck::EsmPlugin plugin;
    std::string error;
    CHECK(openck::EsmReader::Parse(bytes.data(), bytes.size(), plugin, error));

    // Verify QUST ALST/ALID/ALFR and SCEN CTDA parsing.
    const openck::EsmObject *questObj = plugin.FindObjectByEditorId("M51AliasQuest");
    CHECK(questObj != nullptr);
    if (questObj != nullptr) {
        CHECK(questObj->quest.present);
        CHECK(questObj->quest.aliases.size() == 1u);
        if (!questObj->quest.aliases.empty()) {
            CHECK(questObj->quest.aliases[0].aliasId == 0u);
            CHECK(questObj->quest.aliases[0].name == "SpeakerAlias");
            CHECK(questObj->quest.aliases[0].forcedRefFormId == 0x00001021u);
        }
    }
    const openck::EsmScene *gatedScen = plugin.FindScene("M51GatedScene");
    CHECK(gatedScen != nullptr);
    if (gatedScen != nullptr) {
        CHECK(gatedScen->phases.size() == 2u);
        CHECK(gatedScen->phases[0].conditions.size() == 1u);
        CHECK(gatedScen->phases[0].conditions[0].function == 74u);
        CHECK(gatedScen->actions.size() == 3u);
        CHECK(gatedScen->actions[2].conditions.size() == 1u);
    }

    const std::filesystem::path tmpEsp =
        std::filesystem::temp_directory_path() / "openck_m51_phase6e_test.esp";
    {
        std::ofstream out(tmpEsp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    openck::GameWorldLoadOptions opts;
    openck::GameSession session;
    const bool initOk = session.Initialize(tmpEsp.string(), &error, "M51Phase6eCell", &opts);
    if (!initOk)
        std::fprintf(stderr, "Phase 6e Initialize error: %s\n", error.c_str());
    CHECK(initOk);

    // 1. Concurrent multi-scene playback.
    CHECK(!session.IsSceneActive());
    CHECK(session.ActiveSceneCount() == 0u);
    CHECK(session.StartScene("M51ConcurrentA"));
    CHECK(session.StartScene("M51ConcurrentB"));
    CHECK(session.IsSceneActive());
    CHECK(session.ActiveSceneCount() == 2u);
    CHECK(session.IsSceneActive("M51ConcurrentA") && session.IsSceneActive("M51ConcurrentB"));

    // Verify IsScenePlaying (function 248) via SkyrimConditionsPass while active vs stopped,
    // plus SCEN-level IsScenePlaying CTDA gating on M51WatcherScene.
    openck::EsmSkyrimCondition isPlayingCond;
    isPlayingCond.operatorFlags = 0u;
    isPlayingCond.comparisonValue = 1.0f;
    isPlayingCond.function = 248u;
    isPlayingCond.param1 = 0x00006002u; // M51ConcurrentB
    openck::SkyrimConditionContext condCtx;
    condCtx.esm = &plugin;
    condCtx.scenePlaying = session.IsSceneActive("M51ConcurrentB");
    if (condCtx.scenePlaying)
        condCtx.activeSceneFormIds.insert(0x00006002u);
    CHECK(openck::SkyrimConditionsPass({isPlayingCond}, condCtx));
    CHECK(session.StartScene("M51WatcherScene"));
    CHECK(session.StopScene("M51WatcherScene"));

    CHECK(session.StopScene("M51ConcurrentA"));
    CHECK(session.ActiveSceneCount() == 1u);
    CHECK(!session.IsSceneActive("M51ConcurrentA"));
    CHECK(session.IsSceneActive("M51ConcurrentB"));
    CHECK(session.StopScene("M51ConcurrentB"));
    CHECK(!session.IsSceneActive());
    CHECK(session.ActiveSceneCount() == 0u);

    condCtx.scenePlaying = session.IsSceneActive("M51ConcurrentB");
    condCtx.activeSceneFormIds.clear();
    CHECK(!openck::SkyrimConditionsPass({isPlayingCond}, condCtx));
    CHECK(!session.StartScene("M51WatcherScene"));

    // 2. CTDA GetGlobalValue gating on phase and action.
    session.SetGlobalValue("M51GateGlobal", 0.0f);
    size_t logStart = session.SceneLog().size();
    CHECK(session.StartScene("M51GatedScene"));
    session.Update(0.05f); // Phase 0 CTDA fails -> skips directly to phase 1
    CHECK(session.IsSceneActive("M51GatedScene"));
    CHECK(session.ActiveScenePhase() == 1u);
    session.Update(0.05f); // Phase 1 runs AlwaysActionTimer; GatedActionTimer skipped by action CTDA
    session.Update(0.15f); // AlwaysActionTimer finishes -> scene completes
    CHECK(!session.IsSceneActive("M51GatedScene"));
    {
        const std::vector<std::string> log = session.SceneLog();
        CHECK(!SceneLogContains(log, "GatedPhaseTimer", logStart));
        CHECK(!SceneLogContains(log, "GatedActionTimer", logStart));
        CHECK(SceneLogContains(log, "AlwaysActionTimer", logStart));
    }

    session.SetGlobalValue("M51GateGlobal", 1.0f);
    logStart = session.SceneLog().size();
    CHECK(session.StartScene("M51GatedScene"));
    session.Update(0.05f); // Phase 0 CTDA passes -> GatedPhaseTimer runs on phase 0
    CHECK(session.IsSceneActive("M51GatedScene"));
    CHECK(session.ActiveScenePhase() == 0u);
    session.Update(0.10f); // GatedPhaseTimer completes -> advances to phase 1
    CHECK(session.ActiveScenePhase() == 1u);
    session.Update(0.05f); // Both AlwaysActionTimer and GatedActionTimer start
    session.Update(0.15f); // Both finish -> scene completes
    CHECK(!session.IsSceneActive("M51GatedScene"));
    {
        const std::vector<std::string> log = session.SceneLog();
        CHECK(SceneLogContains(log, "GatedPhaseTimer", logStart));
        CHECK(SceneLogContains(log, "GatedActionTimer", logStart));
    }

    // 3. QUST ALST/ALID/ALFR alias resolution + live Dialogue & Package actions.
    logStart = session.SceneLog().size();
    CHECK(session.StartScene("M51QuestDialogueScene"));
    CHECK(session.IsSceneActive("M51QuestDialogueScene"));
    session.Update(0.05f); // Phase 0: Dialogue dispatches FindResponse for M51SpeakerRef -> advances to phase 1
    CHECK(session.IsSceneActive("M51QuestDialogueScene"));
    CHECK(session.ActiveScenePhase() == 1u);
    session.Update(0.05f); // Phase 1: Package M51WalkPackage runs and completes scene
    CHECK(!session.IsSceneActive("M51QuestDialogueScene"));
    CHECK(session.ActiveSceneCount() == 0u);
    {
        const std::vector<std::string> log = session.SceneLog();
        CHECK(SceneLogContains(log, "Halt, traveler! Let us speak.", logStart));
        CHECK(SceneLogContains(log, "pkg=M51WalkPackage", logStart));
        CHECK(SceneLogContains(log, "Scene completed", logStart));
    }
    bool sawNpcPackage = false;
    for (const openck::NpcSnapshot &npc : session.Npcs()) {
        if (npc.refEditorId == "M51SpeakerRef") {
            sawNpcPackage = (npc.aiPackage == "M51WalkPackage");
            break;
        }
    }
    CHECK(sawNpcPackage);

    std::error_code ec;
    std::filesystem::remove(tmpEsp, ec);
    std::printf("M51 Phase 6e SCEN: concurrent=ok ctda_gate=ok is_scene_playing=ok alias_dial_pack=ok\n");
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
    TestPhase6eSceneExtensions();
    TestLiveSkyrimScenes();
    openck::PhysicsWorld::ShutdownJolt();
    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d / %d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
