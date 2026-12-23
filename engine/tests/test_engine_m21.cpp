// Standalone M21 test (no QtTest): TES5 VMAD/DIAL/INFO parsing + auto PEX dialogue fragments,
// expanded Skyrim CTDA evaluation, weapon/shield attachment + hair tint, texture cache planning
// and live Sunforge/Skyrim verification.
#include "game/DialogueSystem.hpp"
#include "game/GameSession.hpp"
#include "game/SkyrimConditions.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "render/GlRenderer.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

using namespace openck;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                                              \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        const double a_ = double(actual);                                                                              \
        const double e_ = double(expected);                                                                            \
        if (!(std::fabs(a_ - e_) <= double(tol))) {                                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #actual, a_,   \
                         e_, double(tol));                                                                             \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

double WorkingSetMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return double(counters.WorkingSetSize) / (1024.0 * 1024.0);
#endif
    return 0.0;
}

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string EnvString(const char *name)
{
#ifdef _WIN32
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string out(value);
        std::free(value);
        return out;
    }
#else
    (void)name;
#endif
    return {};
}

std::filesystem::path FindSunforgeGame()
{
    std::error_code ec;
    const std::filesystem::path fixed =
        std::filesystem::u8path("C:\\Users\\max\\Projects\\SunforgeTestGame\\game.json");
    if (std::filesystem::is_regular_file(fixed, ec))
        return fixed;
    const std::string env = EnvString("OPENCK_TEST_SUNFORGE_GAME");
    if (!env.empty()) {
        const std::filesystem::path path = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(path, ec))
            return path;
    }
    return {};
}

std::filesystem::path FindSkyrimEsm()
{
    std::error_code ec;
    const std::string env = EnvString("OPENCK_TEST_SKYRIM_ESM");
    if (!env.empty()) {
        const std::filesystem::path path = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(path, ec))
            return path;
    }
    const std::filesystem::path fixed = std::filesystem::u8path(
        "C:\\XboxGames\\The Elder Scrolls V- Skyrim Special Edition (PC)\\Content\\Data\\Skyrim.esm");
    if (std::filesystem::is_regular_file(fixed, ec))
        return fixed;
    return {};
}

// ---- ESM fixture builder (mirrors M17) ---------------------------------------

struct Bytes {
    std::vector<uint8_t> b;
    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    }
    void I16(int16_t v) { U16(static_cast<uint16_t>(v)); }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Raw(const void *data, size_t size)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        b.insert(b.end(), p, p + size);
    }
    void Str(const std::string &s) { Raw(s.data(), s.size()); }
    void ZStr(const std::string &s)
    {
        Str(s);
        U8(0);
    }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

Bytes MakeSub(const std::string &tag, const Bytes &body)
{
    Bytes out;
    out.Str(tag);
    out.U16(static_cast<uint16_t>(body.b.size()));
    out.Append(body);
    return out;
}

Bytes MakeSubStr(const std::string &tag, const std::string &text)
{
    Bytes body;
    body.ZStr(text);
    return MakeSub(tag, body);
}

Bytes MakeSubU8(const std::string &tag, uint8_t v)
{
    Bytes body;
    body.U8(v);
    return MakeSub(tag, body);
}

Bytes MakeSubU32(const std::string &tag, uint32_t v)
{
    Bytes body;
    body.U32(v);
    return MakeSub(tag, body);
}

Bytes MakeRecord(const std::string &type, uint32_t formId, uint32_t flags, const Bytes &payload,
                 uint16_t version = 44)
{
    Bytes out;
    out.Str(type);
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(flags);
    out.U32(formId);
    out.U32(0);
    out.U16(version);
    out.U16(0);
    out.Append(payload);
    return out;
}

std::array<uint8_t, 4> LabelTag(const char *tag)
{
    return {uint8_t(tag[0]), uint8_t(tag[1]), uint8_t(tag[2]), uint8_t(tag[3])};
}

std::array<uint8_t, 4> LabelId(uint32_t id)
{
    return {uint8_t(id & 0xff), uint8_t((id >> 8) & 0xff), uint8_t((id >> 16) & 0xff), uint8_t((id >> 24) & 0xff)};
}

Bytes MakeGrup(const std::array<uint8_t, 4> &label, uint32_t groupType, const Bytes &children)
{
    Bytes out;
    out.Str("GRUP");
    out.U32(static_cast<uint32_t>(24 + children.b.size()));
    out.Raw(label.data(), 4);
    out.U32(groupType);
    out.Zeros(8);
    out.Append(children);
    return out;
}

void VmadWString(Bytes &out, const std::string &s)
{
    out.U16(static_cast<uint16_t>(s.size() + 1));
    out.Raw(s.data(), s.size());
    out.U8(0);
}

void VmadScriptStart(Bytes &out, const std::string &name, uint16_t propertyCount)
{
    VmadWString(out, name);
    out.U8(0); // local script status
    out.U16(propertyCount);
}

void VmadObjectProp(Bytes &out, const std::string &name, uint32_t formId)
{
    VmadWString(out, name);
    out.U8(1); // Object
    out.U8(1); // edited
    out.U16(0); // unused (objectFormat 2)
    out.I16(-1); // no alias
    out.U32(formId);
}

void VmadStringProp(Bytes &out, const std::string &name, const std::string &value)
{
    VmadWString(out, name);
    out.U8(2);
    out.U8(1);
    VmadWString(out, value);
}

void VmadIntProp(Bytes &out, const std::string &name, int32_t value)
{
    VmadWString(out, name);
    out.U8(3);
    out.U8(1);
    out.I32(value);
}

void VmadFloatProp(Bytes &out, const std::string &name, float value)
{
    VmadWString(out, name);
    out.U8(4);
    out.U8(1);
    out.F32(value);
}

void VmadBoolProp(Bytes &out, const std::string &name, bool value)
{
    VmadWString(out, name);
    out.U8(5);
    out.U8(1);
    out.U8(value ? 1 : 0);
}

Bytes MakeStandardCtda(uint16_t function, uint32_t param1, uint32_t param2, float value, uint8_t operatorFlags = 0)
{
    Bytes body;
    body.Zeros(32);
    body.b[0] = operatorFlags;
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i)
        body.b[4 + i] = static_cast<uint8_t>((bits >> (8 * i)) & 0xff);
    body.b[8] = static_cast<uint8_t>(function & 0xff);
    body.b[9] = static_cast<uint8_t>((function >> 8) & 0xff);
    for (int i = 0; i < 4; ++i) {
        body.b[12 + i] = static_cast<uint8_t>((param1 >> (8 * i)) & 0xff);
        body.b[16 + i] = static_cast<uint8_t>((param2 >> (8 * i)) & 0xff);
    }
    return body;
}

Bytes BuildTes5VmadPlugin()
{
    const Bytes header = MakeRecord("TES4", 0, 0, [] {
        Bytes hedr;
        hedr.F32(1.7f);
        hedr.U32(0);
        hedr.U32(0x800);
        Bytes payload;
        payload.Append(MakeSub("HEDR", hedr));
        return payload;
    }());

    // QUST with scripts, all property types, and a stage fragment list.
    Bytes qustVmad;
    qustVmad.U16(5);
    qustVmad.U16(2);
    qustVmad.U16(1);
    VmadScriptStart(qustVmad, "QuestScript", 5);
    VmadObjectProp(qustVmad, "QuestRef", 0x100);
    VmadStringProp(qustVmad, "Label", "Hello");
    VmadIntProp(qustVmad, "Count", 42);
    VmadFloatProp(qustVmad, "Scale", 1.5f);
    VmadBoolProp(qustVmad, "Enabled", true);
    qustVmad.U8(2); // QUST fragment header marker
    qustVmad.U16(1); // fragment count
    VmadWString(qustVmad, "QF_TestQuest");
    qustVmad.U16(10); // stage index
    qustVmad.I16(0);
    qustVmad.I32(-1);
    qustVmad.U8(1);
    VmadWString(qustVmad, "QF_TestQuest");
    VmadWString(qustVmad, "Fragment_0");
    qustVmad.U16(0); // alias count
    Bytes qustPayload;
    qustPayload.Append(MakeSubStr("EDID", "TestQuest"));
    qustPayload.Append(MakeSubStr("FULL", "Test Quest"));
    qustPayload.Append(MakeSub("VMAD", qustVmad));
    const Bytes qustGroup = MakeGrup(LabelTag("QUST"), 0, MakeRecord("QUST", 0x100, 0, qustPayload));

    // NPC_ object with a VMAD script.
    Bytes npcVmad;
    npcVmad.U16(5);
    npcVmad.U16(2);
    npcVmad.U16(1);
    VmadScriptStart(npcVmad, "NpcScript", 1);
    VmadObjectProp(npcVmad, "Target", 0x102);
    Bytes npcPayload;
    npcPayload.Append(MakeSubStr("EDID", "TestNpc"));
    npcPayload.Append(MakeSubStr("FULL", "Test NPC"));
    npcPayload.Append(MakeSub("VMAD", npcVmad));
    const Bytes npcGroup = MakeGrup(LabelTag("NPC_"), 0, MakeRecord("NPC_", 0x101, 0, npcPayload));

    // DIAL with nested INFO group (type 7), standard 32-byte CTDA and INFO VMAD fragments.
    Bytes dialPayload;
    dialPayload.Append(MakeSubStr("EDID", "TestTopic"));
    dialPayload.Append(MakeSubStr("FULL", "Test Topic"));
    dialPayload.Append(MakeSubU32("TIFC", 1));

    Bytes infoVmad;
    infoVmad.U16(5);
    infoVmad.U16(2);
    infoVmad.U16(1);
    VmadScriptStart(infoVmad, "TIF__TestTopic", 1);
    VmadObjectProp(infoVmad, "TestQuest", 0x100);
    infoVmad.U8(2);
    infoVmad.U8(2); // end fragment flag
    VmadWString(infoVmad, "TIF__TestTopic");
    infoVmad.U8(1);
    VmadWString(infoVmad, "TIF__TestTopic");
    VmadWString(infoVmad, "Fragment_0");

    Bytes infoPayload;
    infoPayload.Append(MakeSubStr("CNAM", "Synthetic response text"));
    infoPayload.Append(MakeSub("CTDA", MakeStandardCtda(58, 0x100, 0, 0.0f)));
    infoPayload.Append(MakeSub("VMAD", infoVmad));
    const Bytes infoRecord = MakeRecord("INFO", 0x301, 0, infoPayload);
    const Bytes infoNested = MakeGrup(LabelId(0x300), 7, infoRecord);
    Bytes dialChildren;
    dialChildren.Append(MakeRecord("DIAL", 0x300, 0, dialPayload));
    dialChildren.Append(infoNested);
    const Bytes dialGroup = MakeGrup(LabelTag("DIAL"), 0, dialChildren);

    // REFR with VMAD inside a minimal interior cell.
    Bytes refVmad;
    refVmad.U16(5);
    refVmad.U16(2);
    refVmad.U16(1);
    VmadScriptStart(refVmad, "RefScript", 1);
    VmadStringProp(refVmad, "Tag", "RefTag");
    Bytes refData;
    refData.F32(10.0f);
    refData.F32(20.0f);
    refData.F32(30.0f);
    refData.F32(0.0f);
    refData.F32(0.0f);
    refData.F32(0.0f);
    Bytes refPayload;
    refPayload.Append(MakeSubStr("EDID", "TestRef"));
    refPayload.Append(MakeSubU32("NAME", 0x101));
    refPayload.Append(MakeSub("DATA", refData));
    refPayload.Append(MakeSub("VMAD", refVmad));
    const Bytes refRecord = MakeRecord("REFR", 0x200, 0, refPayload);

    Bytes cellPayload;
    cellPayload.Append(MakeSubStr("EDID", "TestCell"));
    cellPayload.Append(MakeSubU8("DATA", 1));
    Bytes cellSubblockChildren;
    cellSubblockChildren.Append(MakeRecord("CELL", 0x400, 0, cellPayload));
    cellSubblockChildren.Append(MakeGrup(LabelId(0x400), 6, MakeGrup(LabelId(0x400), 9, refRecord)));
    const Bytes cellGroup = MakeGrup(LabelTag("CELL"), 0,
                                     MakeGrup(LabelId(0), 2, MakeGrup(LabelId(0), 3, cellSubblockChildren)));

    Bytes out;
    out.Append(header);
    out.Append(cellGroup);
    out.Append(qustGroup);
    out.Append(npcGroup);
    out.Append(dialGroup);
    return out;
}

void TestSyntheticVmadAndDialogues()
{
    const Bytes pluginBytes = BuildTes5VmadPlugin();
    EsmPlugin esm;
    std::string error;
    const bool parsed = EsmReader::Parse(pluginBytes.b.data(), pluginBytes.b.size(), esm, error);
    CHECK(parsed);
    if (!parsed) {
        std::fprintf(stderr, "M21 synthetic ESM parse error: %s\n", error.c_str());
        return;
    }
    CHECK(esm.format == EsmPlugin::Tes4Tes5);
    const EsmObject *quest = esm.FindObject(0x100);
    CHECK(quest != nullptr && quest->type == "QUST" && quest->editorId == "TestQuest");
    if (quest != nullptr) {
        const EsmVmAd &vmad = quest->vmad;
        CHECK(vmad.present && vmad.version == 5 && vmad.objectFormat == 2);
        CHECK(vmad.scripts.size() == 1u);
        if (!vmad.scripts.empty()) {
            const EsmVmAdScript &script = vmad.scripts[0];
            CHECK(script.name == "QuestScript" && script.status == 0);
            CHECK(script.properties.size() == 5u);
            if (script.properties.size() == 5u) {
                CHECK(script.properties[0].name == "QuestRef" && script.properties[0].typeName == "Object" &&
                      script.properties[0].objectFormId == 0x100u && script.properties[0].alias == -1);
                CHECK(script.properties[1].name == "Label" && script.properties[1].typeName == "String" &&
                      script.properties[1].stringValue == "Hello");
                CHECK(script.properties[2].name == "Count" && script.properties[2].typeName == "Int" &&
                      script.properties[2].intValue == 42);
                CHECK(script.properties[3].name == "Scale" && script.properties[3].typeName == "Float" &&
                      std::fabs(script.properties[3].floatValue - 1.5f) < 1e-6f);
                CHECK(script.properties[4].name == "Enabled" && script.properties[4].typeName == "Bool" &&
                      script.properties[4].boolValue);
            }
        }
        CHECK(vmad.fragmentFile == "QF_TestQuest");
        CHECK(vmad.fragments.size() == 1u);
        if (!vmad.fragments.empty()) {
            CHECK(vmad.fragments[0].stageIndex == 10 && vmad.fragments[0].scriptName == "QF_TestQuest" &&
                  vmad.fragments[0].functionName == "Fragment_0");
        }
    }
    const EsmObject *npc = esm.FindObject(0x101);
    CHECK(npc != nullptr && npc->type == "NPC_" && npc->vmad.present && npc->vmad.scripts.size() == 1u);
    if (npc != nullptr && !npc->vmad.scripts.empty())
        CHECK(npc->vmad.scripts[0].name == "NpcScript" && npc->vmad.scripts[0].properties.size() == 1u &&
              npc->vmad.scripts[0].properties[0].objectFormId == 0x102u);

    const EsmCell *cell = esm.FindCell("TestCell");
    CHECK(cell != nullptr && cell->refs.size() == 1u);
    if (cell != nullptr && !cell->refs.empty()) {
        const EsmRef &ref = cell->refs[0];
        CHECK(ref.editorId == "TestRef" && ref.vmad.present && ref.vmad.scripts.size() == 1u);
        if (!ref.vmad.scripts.empty() && !ref.vmad.scripts[0].properties.empty()) {
            CHECK(ref.vmad.scripts[0].name == "RefScript" &&
                  ref.vmad.scripts[0].properties[0].stringValue == "RefTag");
        }
    }

    const EsmDialogue *dialogue = esm.FindDialogue("TestTopic");
    CHECK(dialogue != nullptr && dialogue->tes5 && dialogue->infos.size() == 1u);
    if (dialogue != nullptr && !dialogue->infos.empty()) {
        const EsmDialogueInfo &info = dialogue->infos[0];
        CHECK(info.formId == 0x301u && info.responseText == "Synthetic response text");
        CHECK(info.skyrimConditions.size() == 1u);
        if (!info.skyrimConditions.empty()) {
            CHECK(info.skyrimConditions[0].function == 58 && info.skyrimConditions[0].param1 == 0x100u &&
                  info.skyrimConditions[0].comparisonValue == 0.0f);
        }
        CHECK(info.vmad.present && info.vmad.fragmentFile == "TIF__TestTopic" &&
              info.vmad.fragments.size() == 1u);
        if (!info.vmad.scripts.empty() && !info.vmad.scripts[0].properties.empty())
            CHECK(info.vmad.scripts[0].properties[0].name == "TestQuest" &&
                  info.vmad.scripts[0].properties[0].objectFormId == 0x100u);

        DialogueActor actor;
        actor.baseEditorId = "TestNpc";
        DialogueWorldState world;
        world.esm = &esm;
        world.journalStages["TestQuest"] = 0;
        CHECK(DialogueSystem::MatchesInfo(info, actor, world));
        world.journalStages["TestQuest"] = 10;
        CHECK(!DialogueSystem::MatchesInfo(info, actor, world));
    }
    std::printf("M21 synthetic VMAD: q_scripts=%zu q_props=%zu q_fragments=%zu info_fragments=%zu ref_vmad=%d\n",
                quest ? quest->vmad.scripts.size() : 0u,
                quest && !quest->vmad.scripts.empty() ? quest->vmad.scripts[0].properties.size() : 0u,
                quest ? quest->vmad.fragments.size() : 0u, dialogue && !dialogue->infos.empty()
                                                               ? dialogue->infos[0].vmad.fragments.size()
                                                               : 0u,
                cell && !cell->refs.empty() ? cell->refs[0].vmad.present : 0);
}

// ---- Skyrim CTDA evaluator coverage -----------------------------------------

void AddConditionForm(EsmPlugin &esm, uint32_t formId, const std::string &type, const std::string &editorId,
                      double globalValue = 0.0)
{
    EsmObject obj;
    obj.formId = formId;
    obj.type = type;
    obj.editorId = editorId;
    if (type == "GLOB") {
        obj.global.present = true;
        obj.global.type = 'f';
        obj.global.floatValue = static_cast<float>(globalValue);
        obj.global.intValue = static_cast<int32_t>(globalValue);
    }
    const size_t index = esm.objects.size();
    esm.objectIndex[formId] = index;
    if (!editorId.empty())
        esm.objectEditorIndex.emplace(LowerAscii(editorId), index);
    esm.objects.push_back(std::move(obj));
}

EsmSkyrimCondition MakeCondition(uint16_t function, uint32_t param1, uint32_t param2, float value, uint8_t op)
{
    EsmSkyrimCondition cond;
    cond.function = function;
    cond.param1 = param1;
    cond.param2 = param2;
    cond.comparisonValue = value;
    cond.operatorFlags = op;
    return cond;
}

void TestSkyrimConditions()
{
    EsmPlugin esm;
    AddConditionForm(esm, 0x813, "QUST", "Starter_SunforgeTrial");
    AddConditionForm(esm, 0x900, "GLOB", "TestGlobal", 2.5);
    AddConditionForm(esm, 0x906, "GLOB", "HealthGlobal", 87.5);
    AddConditionForm(esm, 0x902, "CELL", "TestCell");
    AddConditionForm(esm, 0x903, "WEAP", "TestSword");
    AddConditionForm(esm, 0x904, "NPC_", "TestNpc");
    AddConditionForm(esm, 0x905, "RACE", "TestRace");

    SkyrimConditionContext ctx;
    ctx.esm = &esm;
    ctx.actorBaseFormId = 0x904;
    ctx.actorBaseEditorId = "TestNpc";
    ctx.actorRaceFormId = 0x905;
    ctx.actorRaceEditorId = "TestRace";
    ctx.actorFemale = true;
    ctx.actorDead = false;
    ctx.actorInCombat = true;
    ctx.actorHealth = 87.5f;
    ctx.actorMagicka = 40.0f;
    ctx.actorStamina = 75.0f;
    ctx.actorItemCounts["testsword"] = 2;
    ctx.timeDead = 3.25f;
    ctx.questStages["Starter_SunforgeTrial"] = 10;
    ctx.globals["TestGlobal"] = 2.5;
    ctx.globals["HealthGlobal"] = 87.5;
    ctx.activeCellFormId = 0xA01;
    ctx.activeCellEditorId = "TestCell";
    ctx.activeLocationFormId = 0xB01;

    const uint8_t eq = 0u << 5, ne = 1u << 5, gt = 2u << 5, ge = 3u << 5, lt = 4u << 5;
    bool supported = false;
    CHECK(EvaluateSkyrimCondition(MakeCondition(58, 0x813, 0, 10.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(58, 0x813, 0, 5.0f, ge), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(58, 0x813, 0, 15.0f, ge), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(59, 0x813, 10, 1.0f, eq), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(59, 0x813, 11, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(74, 0x900, 0, 2.5f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(74, 0x900, 0, 2.0f, gt), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(67, 0xA01, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(67, 0xA01, 0, 0.0f, ne), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(67, 0x902, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(67, 0xA03, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(359, 0xB01, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(359, 0xB02, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(46, 0, 0, 0.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(47, 0x903, 0, 2.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(47, 0x903, 0, 1.0f, gt), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(47, 0x903, 0, 3.0f, ge), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(72, 0x904, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(72, 0x999, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(69, 0x905, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(70, 1, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(!EvaluateSkyrimCondition(MakeCondition(70, 0, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(14, 24, 0, 87.5f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(14, 25, 0, 40.0f, ge), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(14, 26, 0, 80.0f, lt), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(361, 0, 0, 3.25f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(289, 0, 0, 1.0f, eq), ctx, &supported) && supported);
    CHECK(EvaluateSkyrimCondition(MakeCondition(248, 0, 0, 0.0f, eq), ctx, &supported) && supported);
    // UseGlobal flag (0x04): comparison value bits hold GLOB 0x906 = 87.5.
    EsmSkyrimCondition useGlobal = MakeCondition(14, 24, 0, 0.0f, 0x04u | eq);
    uint32_t globalBits = 0x906;
    std::memcpy(&useGlobal.comparisonValue, &globalBits, sizeof(globalBits));
    CHECK(EvaluateSkyrimCondition(useGlobal, ctx, &supported) && supported);
    ctx.actorDead = true;
    CHECK(EvaluateSkyrimCondition(MakeCondition(46, 0, 0, 1.0f, eq), ctx, &supported) && supported);
    ctx.scenePlaying = true;
    ctx.sceneFormId = 0x777;
    CHECK(EvaluateSkyrimCondition(MakeCondition(248, 0x777, 0, 1.0f, eq), ctx, &supported) && supported);
    // Unknown function must be reported unsupported (conservative package skip).
    CHECK(!EvaluateSkyrimCondition(MakeCondition(999, 0, 0, 1.0f, eq), ctx, &supported));
    CHECK(!supported);
    ctx.scenePlaying = false;
    EsmSkyrimPackage pkg;
    CHECK(SkyrimPackageConditionsPass(pkg, ctx));
    pkg.hasConditions = true;
    CHECK(!SkyrimPackageConditionsPass(pkg, ctx));
    pkg.conditions = {MakeCondition(58, 0x813, 0, 10.0f, eq), MakeCondition(248, 0, 0, 0.0f, eq)};
    CHECK(SkyrimPackageConditionsPass(pkg, ctx));
    pkg.conditions = {MakeCondition(58, 0x813, 0, 20.0f, eq)};
    CHECK(!SkyrimPackageConditionsPass(pkg, ctx));
    pkg.conditions = {MakeCondition(777, 0, 0, 0.0f, eq)};
    CHECK(!SkyrimPackageConditionsPass(pkg, ctx)); // unknown function skipped
    std::printf("M21 Skyrim CTDA: 14 functions + useGlobal + package_gate + unknown_unsupported=ok\n");
}

// ---- Texture cache planning -------------------------------------------------

void TestTextureCachePlanning()
{
    const std::vector<std::string> doomed = PlanTextureCachePrune({"a", "b", "c"}, {"b"});
    CHECK(doomed.size() == 2u && doomed[0] == "a" && doomed[1] == "c");
    CHECK(PlanTextureCachePrune({"a", "b"}, {"a", "b"}).empty());
    CHECK(PlanTextureCachePrune({}, {"a"}).empty());

    std::vector<TextureCacheCandidate> candidates = {
        {"oldest", 100, 0}, {"second", 200, 0}, {"live", 300, 1}, {"newest", 50, 0}};
    uint64_t remaining = 0;
    std::vector<std::string> evicted = PlanTextureBudgetEviction(candidates, 400, &remaining);
    CHECK(evicted.size() == 2u && evicted[0] == "oldest" && evicted[1] == "second");
    CHECK(remaining == 350u);
    evicted = PlanTextureBudgetEviction(candidates, 300, &remaining);
    CHECK(evicted.size() == 3u && evicted[0] == "oldest" && evicted[1] == "second" && evicted[2] == "newest");
    CHECK(remaining == 300u);
    evicted = PlanTextureBudgetEviction(candidates, 1000, &remaining);
    CHECK(evicted.empty() && remaining == 650u);
    std::vector<TextureCacheCandidate> liveHeavy = {{"live", 500, 2}, {"dead", 100, 0}};
    evicted = PlanTextureBudgetEviction(liveHeavy, 300, &remaining);
    CHECK(evicted.size() == 1u && evicted[0] == "dead" && remaining == 500u);
    std::printf("M21 texture cache plan: prune_unreferenced=ok lru_budget=ok live_protected=ok\n");
}

// ---- Live Sunforge dialogue auto dispatch -----------------------------------

bool BeginDialogueWith(GameSession &session, const std::string &refEditorId)
{
    if (session.Dialogue().active)
        session.EndDialogue();
    const NpcSnapshot *npc = nullptr;
    for (const NpcSnapshot &candidate : session.Npcs()) {
        if (candidate.refEditorId == refEditorId) {
            npc = &candidate;
            break;
        }
    }
    if (npc == nullptr)
        return false;
    const Vec3 npcPos = npc->position;
    for (int step = 0; step < 8; ++step) {
        const float angle = 6.2831853f * static_cast<float>(step) / 8.0f;
        const Vec3 offset{std::cos(angle) * 1.8f, 0.15f, std::sin(angle) * 1.8f};
        const Vec3 playerPos{npcPos.x + offset.x, npcPos.y + offset.y, npcPos.z + offset.z};
        session.SetPlayerPosition(playerPos);
        const Vec3 eye{playerPos.x, playerPos.y + 1.5f, playerPos.z};
        const Vec3 target{npcPos.x, npcPos.y + 1.2f, npcPos.z};
        const float dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
        const float yaw = std::atan2(dx, -dz);
        const float pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
        session.SetPlayerAim(yaw, pitch);
        if (session.Dialogue().active)
            session.EndDialogue();
        if (session.Interact() && session.Dialogue().active &&
            LowerAscii(session.Dialogue().npcRefEditorId) == LowerAscii(refEditorId))
            return true;
        if (session.Dialogue().active)
            session.EndDialogue();
    }
    return false;
}

void TestSunforgeDialogueAutoDispatch()
{
    const std::filesystem::path gameJson = FindSunforgeGame();
    if (gameJson.empty()) {
        std::printf("M21 Sunforge dialogue: skipped (game.json not found)\n");
        return;
    }
    const std::filesystem::path scriptsDir = gameJson.parent_path() / "Data" / "Scripts";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(scriptsDir / "TIF__Starter_InfoBriefing.pex", ec) ||
        !std::filesystem::is_regular_file(scriptsDir / "TIF__Starter_InfoTurnIn.pex", ec)) {
        std::printf("M21 Sunforge dialogue: skipped (TIF PEX scripts missing)\n");
        return;
    }
    PhysicsWorld::InitializeJolt();
    {
        GameSession session;
        std::string error;
        const bool initialized = session.Initialize(gameJson.u8string(), &error);
        CHECK(initialized);
        if (!initialized) {
            std::fprintf(stderr, "M21 Sunforge init error: %s\n", error.c_str());
        } else {
            CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 0);
            CHECK(session.ItemCount("Starter_SunsteelBlade") == 0);
            const bool began = BeginDialogueWith(session, "Starter_MentorNpcRef");
            CHECK(began);
            if (!began) {
                std::fprintf(stderr, "M21 Sunforge: could not start dialogue with Starter_MentorNpcRef\n");
            } else {
                // Greeting INFO requires GetStage == 0 and carries a VMAD fragment that advances stage + grants item.
                error.clear();
                const bool greeting = session.SelectDialogueTopic("Starter_GreetingTopic", &error);
                CHECK(greeting);
                if (!greeting)
                    std::fprintf(stderr, "M21 Sunforge greeting error: %s\n", error.c_str());
                CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 10);
                CHECK(session.ItemCount("Starter_SunsteelBlade") == 1);
                CHECK(session.DialogueFragmentExecutions() == 1u);
                CHECK(session.DialogueFragmentFailures() == 0u);
                CHECK(session.Dialogue().text.find("Welcome to Sunforge Keep") != std::string::npos);
                CHECK(session.DialogueFragmentExecutions() + session.DialogueFragmentFailures() == 1u);
                const int greetingStage = session.GetQuestStage("Starter_SunforgeTrial");

                // With stage 10 the status INFO (GetStage == 10, no VMAD) matches; topic refresh exposes it.
                bool statusListed = false;
                for (const std::string &topic : session.Dialogue().topics) {
                    if (LowerAscii(topic) == "starter_statustopic")
                        statusListed = true;
                }
                CHECK(statusListed);
                error.clear();
                const bool status = session.SelectDialogueTopic("Starter_StatusTopic", &error);
                CHECK(status);
                if (!status)
                    std::fprintf(stderr, "M21 Sunforge status error: %s\n", error.c_str());
                CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 10);
                CHECK(session.DialogueFragmentExecutions() == 1u);
                CHECK(session.Dialogue().text.find("Head through the Ironvault Gate") != std::string::npos);
                const int statusStage = session.GetQuestStage("Starter_SunforgeTrial");

                // Turn-in INFO requires GetStage == 20; must be rejected before stage 20.
                error.clear();
                CHECK(!session.SelectDialogueTopic("Starter_TurnInTopic", &error));
                CHECK(!error.empty());
                CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 10);
                CHECK(session.DialogueFragmentExecutions() == 1u);

                session.SetQuestStage("Starter_SunforgeTrial", 20);
                error.clear();
                const bool turnIn = session.SelectDialogueTopic("Starter_TurnInTopic", &error);
                CHECK(turnIn);
                if (!turnIn)
                    std::fprintf(stderr, "M21 Sunforge turn-in error: %s\n", error.c_str());
                CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 30);
                CHECK(session.DialogueFragmentExecutions() == 2u);
                CHECK(session.DialogueFragmentFailures() == 0u);
                bool victory = false;
                for (const std::string &note : session.Notifications()) {
                    if (note == "Victory! The Sunforge stands secure.")
                        victory = true;
                }
                CHECK(victory);
                std::printf("M21 Sunforge dialogue: initialized=1 active=1 greeting_stage=%d status_stage=%d "
                            "turnin_stage=%d blade=%d fragments_executed=%llu failures=%llu\n",
                            greetingStage, statusStage, session.GetQuestStage("Starter_SunforgeTrial"),
                            session.ItemCount("Starter_SunsteelBlade"),
                            static_cast<unsigned long long>(session.DialogueFragmentExecutions()),
                            static_cast<unsigned long long>(session.DialogueFragmentFailures()));
            }
        }
    }
    PhysicsWorld::ShutdownJolt();
}

// ---- TES4/TES5 ATXT/VTXT terrain layer blending ------------------------------

void TestTerrainLayerBlending()
{
    EsmPlugin esm;
    esm.format = EsmPlugin::Tes4Tes5;
    EsmLandTexture baseTex;
    baseTex.index = 0;
    baseTex.formId = 0x100u;
    baseTex.texturePath = "textures/base.dds";
    EsmLandTexture detailTex;
    detailTex.index = 1;
    detailTex.formId = 0x200u;
    detailTex.texturePath = "textures/detail.dds";
    esm.landTextures = {baseTex, detailTex};
    esm.landTextureFormIndex[0x100u] = 0;
    esm.landTextureFormIndex[0x200u] = 1;

    EsmLandData land;
    land.tes4 = true;
    land.gridSize = 33;
    land.gridX = 3;
    land.gridY = -4;
    land.hasHeights = true;
    land.heights.assign(33u * 33u, 0.0f);
    land.hasLayers = true;
    for (uint8_t q = 0; q < 4; ++q) {
        EsmLandLayer base;
        base.base = true;
        base.quadrant = q;
        base.textureFormId = 0x100u;
        land.layers.push_back(base);
    }
    EsmLandLayer extra;
    extra.quadrant = 1; // right half, lower y: local (0,0) maps to global (16,0)
    extra.layer = 1;
    extra.textureFormId = 0x200u;
    extra.positions = {0, 16, 17, 288};
    extra.opacities = {0.25f, 0.5f, 0.75f, 1.0f};
    land.layers.push_back(extra);
    // Zero-opacity and unresolved layers must not emit overlay geometry.
    EsmLandLayer zero = extra;
    zero.positions = {0};
    zero.opacities = {0.0f};
    land.layers.push_back(zero);
    EsmLandLayer missing = extra;
    missing.textureFormId = 0x999u;
    land.layers.push_back(missing);

    const NifModel model = BuildTerrainModel(land, esm);
    size_t baseShapes = 0, overlayShapes = 0;
    const NifShape *overlay = nullptr;
    for (const NifShape &shape : model.shapes) {
        if (shape.alphaBlend) {
            ++overlayShapes;
            overlay = &shape;
        } else {
            ++baseShapes;
        }
    }
    CHECK(baseShapes == 1u);
    CHECK(overlayShapes == 1u);
    CHECK(model.vertices.size() == 33u * 33u + 17u * 17u);
    CHECK(model.vertexCount == model.vertices.size());
    CHECK(model.triangleCount == model.indices.size() / 3u);
    if (overlay != nullptr) {
        CHECK(overlay->diffuseTexture == "textures/detail.dds");
        CHECK(!overlay->alphaTest);
        CHECK(overlay->firstVertex == 33u * 33u);
        CHECK(overlay->vertexCount == 17u * 17u);
        CHECK(overlay->indexCount > 0u && overlay->indexCount < 16u * 16u * 6u);
        auto alphaAt = [&](int lx, int ly) {
            return model.vertices[overlay->firstVertex + size_t(ly) * 17u + size_t(lx)].a;
        };
        CHECK_NEAR(alphaAt(0, 0), 0.25f, 1e-6f);
        CHECK_NEAR(alphaAt(16, 0), 0.5f, 1e-6f);
        CHECK_NEAR(alphaAt(0, 1), 0.75f, 1e-6f);
        CHECK_NEAR(alphaAt(16, 16), 1.0f, 1e-6f);
        CHECK_NEAR(alphaAt(1, 0), 0.0f, 1e-6f); // unlisted VTXT points stay transparent
        float maxReferencedAlpha = 0.0f;
        bool indicesInLayerRange = true;
        for (uint32_t i = 0; i < overlay->indexCount; ++i) {
            const uint32_t idx = model.indices[overlay->firstIndex + i];
            if (idx < overlay->firstVertex || idx >= overlay->firstVertex + overlay->vertexCount)
                indicesInLayerRange = false;
            else
                maxReferencedAlpha = std::max(maxReferencedAlpha, model.vertices[idx].a);
        }
        CHECK(indicesInLayerRange);
        CHECK_NEAR(maxReferencedAlpha, 1.0f, 1e-6f);
        // The base layer keeps its opaque alpha even where the overlay is dense.
        CHECK_NEAR(model.vertices[size_t(16) * 33u + 32u].a, 1.0f, 1e-6f);
    }
    std::printf("M21 terrain blending: base_shapes=%zu overlay_shapes=%zu overlays_vertices=%zu "
                "overlay_indices=%u zero_and_missing_skipped=1\n",
                baseShapes, overlayShapes, model.vertices.size(), overlay != nullptr ? overlay->indexCount : 0u);
}

// ---- Live Skyrim VMAD / Riverwood weapons, shields, hair tint ----------------

bool IsHairShapeName(const NifShape &shape)
{
    const std::string name = LowerAscii(shape.name);
    const std::string tex = LowerAscii(shape.diffuseTexture);
    return name.find("hair") != std::string::npos || name.find("brow") != std::string::npos ||
           name.find("beard") != std::string::npos || tex.find("hair") != std::string::npos ||
           tex.find("brow") != std::string::npos || tex.find("beard") != std::string::npos;
}

void TestLiveSkyrimM21()
{
    const std::filesystem::path esmPath = FindSkyrimEsm();
    if (esmPath.empty()) {
        std::printf("M21 Skyrim smoke: skipped (Skyrim.esm not found)\n");
        return;
    }
    PhysicsWorld::InitializeJolt();
    {
        GameWorld world;
        std::string error;
        const bool loaded = LoadGameWorld(esmPath.u8string(), world, error, "Riverwood");
        CHECK(loaded);
        if (!loaded) {
            std::fprintf(stderr, "M21 Skyrim Riverwood load error: %s\n", error.c_str());
        } else {
            size_t vmadObjects = 0, qustVmad = 0, npcVmad = 0, infoVmad = 0, refVmad = 0;
            size_t objectProps = 0, stringProps = 0, intProps = 0, floatProps = 0, boolProps = 0;
            size_t qustFragments = 0, infoFragments = 0;
            for (const EsmObject &obj : world.esm.objects) {
                if (!obj.vmad.present)
                    continue;
                ++vmadObjects;
                if (obj.type == "QUST") {
                    ++qustVmad;
                    qustFragments += obj.vmad.fragments.size();
                } else if (obj.type == "NPC_") {
                    ++npcVmad;
                }
                for (const EsmVmAdScript &script : obj.vmad.scripts) {
                    for (const EsmVmAdProperty &prop : script.properties) {
                        if (prop.typeName == "Object") ++objectProps;
                        else if (prop.typeName == "String") ++stringProps;
                        else if (prop.typeName == "Int") ++intProps;
                        else if (prop.typeName == "Float") ++floatProps;
                        else if (prop.typeName == "Bool") ++boolProps;
                    }
                }
            }
            for (const EsmDialogue &dialogue : world.esm.dialogues) {
                for (const EsmDialogueInfo &info : dialogue.infos) {
                    if (!info.vmad.present)
                        continue;
                    ++infoVmad;
                    infoFragments += info.vmad.fragments.size();
                    for (const EsmVmAdScript &script : info.vmad.scripts) {
                        for (const EsmVmAdProperty &prop : script.properties) {
                            if (prop.typeName == "Object") ++objectProps;
                            else if (prop.typeName == "String") ++stringProps;
                            else if (prop.typeName == "Int") ++intProps;
                            else if (prop.typeName == "Float") ++floatProps;
                            else if (prop.typeName == "Bool") ++boolProps;
                        }
                    }
                }
            }
            for (const EsmCell &cell : world.esm.cells) {
                for (const EsmRef &ref : cell.refs) {
                    if (ref.vmad.present)
                        ++refVmad;
                }
            }
            CHECK(qustVmad > 0u);
            CHECK(npcVmad > 0u);
            CHECK(infoVmad > 0u);
            CHECK(refVmad > 0u);
            CHECK(objectProps > 0u);
            CHECK(stringProps > 0u);
            CHECK(intProps > 0u);
            CHECK(floatProps > 0u);
            CHECK(qustFragments > 0u);
            CHECK(infoFragments > 0u);

            CHECK(world.esm.dialogues.size() >= 1000u);
            CHECK(world.placeholderNpcs == 0u);
            CHECK(world.modelErrors.empty());
            int weaponModels = 0, shieldModels = 0, attachedWeaponBones = 0, attachedShieldBones = 0;
            int hairTintedModels = 0;
            size_t hairTintedShapes = 0;
            for (const CharacterModel &cm : world.characterModels) {
                const CharacterAnimSet *animSet = world.FindCharacterAnimSet(cm.skeletonKind);
                if (cm.hasWeapon)
                    ++weaponModels;
                if (cm.hasShield)
                    ++shieldModels;
                if (animSet != nullptr) {
                    auto hasWeightedBone = [&](const char *boneName) {
                        const int32_t bone = [&]() {
                            for (size_t i = 0; i < animSet->skeleton.bones.size(); ++i) {
                                if (LowerAscii(animSet->skeleton.bones[i].name) == LowerAscii(boneName))
                                    return static_cast<int32_t>(i);
                            }
                            return -1;
                        }();
                        if (bone < 0)
                            return false;
                        for (const NifVertexSkin &vs : cm.mesh.vertexSkin) {
                            for (int k = 0; k < 4; ++k) {
                                if (vs.weight[static_cast<size_t>(k)] > 0.99f &&
                                    vs.bone[static_cast<size_t>(k)] == static_cast<uint32_t>(bone))
                                    return true;
                            }
                        }
                        return false;
                    };
                    if (cm.hasWeapon && hasWeightedBone("WEAPON"))
                        ++attachedWeaponBones;
                    if (cm.hasShield && hasWeightedBone("SHIELD"))
                        ++attachedShieldBones;
                }
                bool modelTinted = false;
                for (const NifShape &shape : cm.mesh.shapes) {
                    if (!IsHairShapeName(shape))
                        continue;
                    bool shapeTinted = false;
                    const uint32_t begin = shape.firstVertex;
                    const uint32_t end = std::min<uint32_t>(begin + shape.vertexCount,
                                                            static_cast<uint32_t>(cm.mesh.vertices.size()));
                    for (uint32_t vi = begin; vi < end; ++vi) {
                        const NifVertex &v = cm.mesh.vertices[vi];
                        if (v.r < 0.999f || v.g < 0.999f || v.b < 0.999f) {
                            shapeTinted = true;
                            break;
                        }
                    }
                    if (shapeTinted) {
                        ++hairTintedShapes;
                        modelTinted = true;
                    }
                }
                if (modelTinted)
                    ++hairTintedModels;
            }
            CHECK(weaponModels > 0);
            CHECK(shieldModels > 0);
            CHECK(attachedWeaponBones > 0);
            CHECK(attachedShieldBones > 0);
            CHECK(hairTintedModels > 0);
            CHECK(hairTintedShapes > 0u);
            size_t blendedTerrainShapes = 0;
            for (const GameModel &model : world.models) {
                if (model.relativePath.rfind("__terrain__:", 0) != 0)
                    continue;
                for (const NifShape &shape : model.nif.shapes) {
                    if (shape.alphaBlend)
                        ++blendedTerrainShapes;
                }
            }
            CHECK(blendedTerrainShapes > 0u);
            const double ws = WorkingSetMb();
            CHECK(ws > 0.0);
            std::printf("M21 Skyrim VMAD: vmad_objects=%zu qust=%zu npc=%zu info=%zu refs=%zu props{obj=%zu str=%zu "
                        "int=%zu float=%zu bool=%zu} fragments{qust=%zu info=%zu} dialogues=%zu\n",
                        vmadObjects, qustVmad, npcVmad, infoVmad, refVmad, objectProps, stringProps, intProps,
                        floatProps, boolProps, qustFragments, infoFragments, world.esm.dialogues.size());
            std::printf("M21 Skyrim Riverwood: placeholder_npcs=%zu weapon_models=%d shield_models=%d "
                        "weapon_bone_attached=%d shield_bone_attached=%d hair_tinted_models=%d "
                        "hair_tinted_shapes=%zu blended_terrain_shapes=%zu model_errors=%zu working_set_mb=%.1f\n",
                        world.placeholderNpcs, weaponModels, shieldModels, attachedWeaponBones, attachedShieldBones,
                        hairTintedModels, hairTintedShapes, blendedTerrainShapes, world.modelErrors.size(), ws);
        }
    }
    PhysicsWorld::ShutdownJolt();
}

} // namespace

int main()
{
    TestTextureCachePlanning();
    TestSkyrimConditions();
    TestSyntheticVmadAndDialogues();
    TestSunforgeDialogueAutoDispatch();
    TestTerrainLayerBlending();
    TestLiveSkyrimM21();
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
