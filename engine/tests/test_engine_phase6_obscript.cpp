// OpenCK Phase 6c: Zero-Qt TES4/FO3 ObScript SCDA bytecode + SCTX source VM & retail sweep tests.
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "physics/PhysicsWorld.hpp"
#include "script/ObScriptVm.hpp"

#include <cmath>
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

void AppU16(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void AppU32(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

void AppSub(std::vector<uint8_t> &b, const char tag[4], const std::vector<uint8_t> &data)
{
    b.insert(b.end(), tag, tag + 4);
    AppU16(b, static_cast<uint16_t>(data.size()));
    b.insert(b.end(), data.begin(), data.end());
}

void AppSubZ(std::vector<uint8_t> &b, const char tag[4], const std::string &s)
{
    std::vector<uint8_t> d(s.begin(), s.end());
    d.push_back(0);
    AppSub(b, tag, d);
}

std::vector<uint8_t> MakeRec24(const char tag[4], uint32_t fid, const std::vector<uint8_t> &pay)
{
    std::vector<uint8_t> r;
    r.insert(r.end(), tag, tag + 4);
    AppU32(r, static_cast<uint32_t>(pay.size()));
    AppU32(r, 0u);
    AppU32(r, fid);
    AppU32(r, 0u);
    AppU32(r, 40u);
    r.insert(r.end(), pay.begin(), pay.end());
    return r;
}

std::vector<uint8_t> MakeGrup24(const char label[4], const std::vector<uint8_t> &body)
{
    std::vector<uint8_t> g;
    g.insert(g.end(), "GRUP", "GRUP" + 4);
    AppU32(g, static_cast<uint32_t>(24 + body.size()));
    g.insert(g.end(), label, label + 4);
    AppU32(g, 0u);
    AppU32(g, 0u);
    AppU32(g, 0u);
    g.insert(g.end(), body.begin(), body.end());
    return g;
}

void AppendObScriptSubrecords(std::vector<uint8_t> &out, const openck::EsmObScriptData &s)
{
    std::vector<uint8_t> schr;
    AppU32(schr, 0u);
    AppU32(schr, static_cast<uint32_t>(s.refs.size()));
    AppU32(schr, static_cast<uint32_t>(s.compiled.size()));
    AppU32(schr, static_cast<uint32_t>(s.vars.size()));
    AppU16(schr, s.scriptType);
    AppU16(schr, s.flags);
    AppSub(out, "SCHR", schr);
    if (!s.compiled.empty())
        AppSub(out, "SCDA", s.compiled);
    if (!s.source.empty())
        AppSubZ(out, "SCTX", s.source);
    for (const auto &v : s.vars) {
        std::vector<uint8_t> slsd(24, 0);
        slsd[0] = static_cast<uint8_t>(v.index & 0xFF);
        slsd[1] = static_cast<uint8_t>((v.index >> 8) & 0xFF);
        slsd[16] = v.isInt ? 1 : 0;
        AppSub(out, "SLSD", slsd);
        AppSubZ(out, "SCVR", v.name);
    }
    for (const auto &r : s.refs) {
        std::vector<uint8_t> b;
        AppU32(b, r.value);
        AppSub(out, r.isLocalVar ? "SCRV" : "SCRO", b);
    }
}

void TestSyntheticObScriptVm()
{
    // Build SCDA containing:
    //   ScriptName (0x001D, len=0)
    //   Begin GameMode (0x0010, blockType=0)
    //     Set counter to counter + 1
    //     If GetStage P6cQuest == 10
    //       SetGlobal G1 = 99  (via 0x0015 'G' + ref1)
    //     ElseIf GetStage P6cQuest == 20
    //       Player.AddItem RewardItem 3
    //       SetStage P6cQuest 30
    //       RewardXP 150
    //       MessageBox "Stage20Done"
    //     Else
    //       Disable
    //     EndIf
    //   End
    std::vector<uint8_t> scda;
    auto pushStmt = [&](uint16_t op, const std::vector<uint8_t> &pay) {
        AppU16(scda, op);
        AppU16(scda, static_cast<uint16_t>(pay.size()));
        scda.insert(scda.end(), pay.begin(), pay.end());
    };
    pushStmt(0x001D, {});
    {
        std::vector<uint8_t> beginP;
        AppU16(beginP, 0u); // GameMode
        AppU16(beginP, 0u);
        pushStmt(0x0010, beginP);
    }
    {
        // Set s[1] = s[1] + 1
        std::vector<uint8_t> setP = {'s', 1, 0};
        std::vector<uint8_t> expr = {' ', 's', 1, 0, ' ', '1', ' ', '+'};
        AppU16(setP, static_cast<uint16_t>(expr.size()));
        setP.insert(setP.end(), expr.begin(), expr.end());
        pushStmt(0x0015, setP);
    }
    {
        // If GetStage(ref1=P6cQuest) == 10
        std::vector<uint8_t> ifP;
        AppU16(ifP, 0u);
        std::vector<uint8_t> fnCall = {0x01, 0x00, 'r', 1, 0};
        std::vector<uint8_t> expr = {' ', 'X', 0x3a, 0x10};
        AppU16(expr, static_cast<uint16_t>(fnCall.size()));
        expr.insert(expr.end(), fnCall.begin(), fnCall.end());
        expr.push_back(' ');
        expr.push_back('1');
        expr.push_back('0');
        expr.push_back(' ');
        expr.push_back('=');
        expr.push_back('=');
        AppU16(ifP, static_cast<uint16_t>(expr.size()));
        ifP.insert(ifP.end(), expr.begin(), expr.end());
        pushStmt(0x0016, ifP);
    }
    {
        // Set G[3] = 99
        std::vector<uint8_t> setP = {'G', 3, 0};
        std::vector<uint8_t> expr = {' ', '9', '9'};
        AppU16(setP, static_cast<uint16_t>(expr.size()));
        setP.insert(setP.end(), expr.begin(), expr.end());
        pushStmt(0x0015, setP);
    }
    {
        // ElseIf GetStage(ref1=P6cQuest) == 20
        std::vector<uint8_t> eifP;
        AppU16(eifP, 0u);
        std::vector<uint8_t> fnCall = {0x01, 0x00, 'r', 1, 0};
        std::vector<uint8_t> expr = {' ', 'X', 0x3a, 0x10};
        AppU16(expr, static_cast<uint16_t>(fnCall.size()));
        expr.insert(expr.end(), fnCall.begin(), fnCall.end());
        expr.push_back(' ');
        expr.push_back('2');
        expr.push_back('0');
        expr.push_back(' ');
        expr.push_back('=');
        expr.push_back('=');
        AppU16(eifP, static_cast<uint16_t>(expr.size()));
        eifP.insert(eifP.end(), expr.begin(), expr.end());
        pushStmt(0x0018, eifP);
    }
    {
        // Player.AddItem(ref2=RewardItem, 3): RefQual(0x001C, 4=Player) then AddItem(0x1002)
        AppU16(scda, 0x001C);
        AppU16(scda, 4u);
        std::vector<uint8_t> addP = {0x02, 0x00, 'r', 2, 0, 'n', 3, 0, 0, 0};
        pushStmt(0x1002, addP);
    }
    {
        // SetStage(ref1=P6cQuest, 30)
        std::vector<uint8_t> stP = {0x02, 0x00, 'r', 1, 0, 'n', 30, 0, 0, 0};
        pushStmt(0x1039, stP);
    }
    {
        // RewardXP 150
        std::vector<uint8_t> xpP = {0x01, 0x00, 'n', 150, 0, 0, 0};
        pushStmt(0x1177, xpP);
    }
    {
        // MessageBox "Stage20Done"
        const std::string msg = "Stage20Done";
        std::vector<uint8_t> msgP;
        AppU16(msgP, 1u);
        AppU16(msgP, static_cast<uint16_t>(msg.size()));
        msgP.insert(msgP.end(), msg.begin(), msg.end());
        pushStmt(0x1000, msgP);
    }
    pushStmt(0x0017, {0, 0}); // Else
    pushStmt(0x1022, {});     // Disable
    pushStmt(0x0019, {});     // EndIf
    pushStmt(0x0011, {});     // End

    openck::EsmObScriptData data;
    data.present = true;
    data.scriptType = 1;
    data.compiled = scda;
    data.vars = {{1, true, "counter"}};
    data.refs = {{false, 0x00001001u}, {false, 0x00001002u}, {false, 0x00001003u}, {false, 0x00000014u}};

    openck::ObScriptDecodeSummary sum;
    std::string err;
    CHECK(openck::ObScriptVm::ValidateBytecode(data, &sum, &err));
    CHECK(sum.invalidScripts == 0u && sum.statementsDecoded == 14u);

    int stage = 20;
    double glob = 0.0;
    int items = 0;
    int xp = 0;
    bool disabled = false;
    openck::ObScriptHost host;
    host.resolveFormId = [](uint32_t fid) -> std::string {
        if (fid == 0x00001001u) return "P6cQuest";
        if (fid == 0x00001002u) return "RewardItem";
        if (fid == 0x00001003u) return "G1";
        return {};
    };
    host.getStage = [&](const std::string &) { return stage; };
    host.setStage = [&](const std::string &, int s) { stage = s; };
    host.getGlobal = [&](const std::string &) { return glob; };
    host.setGlobal = [&](const std::string &, double v) { glob = v; };
    host.addItem = [&](const std::string &tgt, const std::string &id, int c) {
        if (tgt == "Player" && id == "RewardItem") items += c;
        return true;
    };
    host.rewardXp = [&](int v) { xp += v; };
    host.setDisabled = [&](const std::string &, bool d) { disabled = d; };

    openck::ObScriptInstance inst;
    inst.InitFromData("P6cScript", "P6cQuest", data);
    const openck::ObScriptExecResult r1 = openck::ObScriptVm::ExecuteInstance(inst, host, "GameMode");
    CHECK(r1.ok && r1.unknownOpcodes == 0u);
    CHECK(inst.GetVar("counter") == 1.0);
    CHECK(stage == 30 && items == 3 && xp == 150 && glob == 0.0 && !disabled);
    CHECK(r1.logs.size() == 1 && r1.logs[0] == "Stage20Done");

    // Wrong block filter skips GameMode cleanly without mutating state.
    const openck::ObScriptExecResult rSkip = openck::ObScriptVm::ExecuteInstance(inst, host, "MenuMode");
    CHECK(rSkip.ok && inst.GetVar("counter") == 1.0);

    // SCTX source fallback execution.
    openck::EsmObScriptData srcOnly;
    srcOnly.present = true;
    srcOnly.source = "scn FallbackSrc\nBegin GameMode\nsetstage P6cQuest 45\nEnd\n";
    const openck::ObScriptExecResult rSrc = openck::ObScriptVm::Execute(srcOnly, host, "", "GameMode");
    CHECK(rSrc.ok && stage == 45);

    // ESM parse + GameSession integration (SCPT + QUST stage resultScript + StartGameEnabled).
    std::vector<uint8_t> tes4Pay;
    {
        std::vector<uint8_t> hedr(12, 0);
        const float ver = 1.0f; // Oblivion/FO3 24B layout
        std::memcpy(hedr.data(), &ver, 4);
        AppSub(tes4Pay, "HEDR", hedr);
    }
    std::vector<uint8_t> esmBytes = MakeRec24("TES4", 0u, tes4Pay);
    {
        std::vector<uint8_t> sp;
        AppSubZ(sp, "EDID", "P6cQuestScript");
        AppendObScriptSubrecords(sp, data);
        auto g = MakeGrup24("SCPT", MakeRec24("SCPT", 0x00001010u, sp));
        esmBytes.insert(esmBytes.end(), g.begin(), g.end());
    }
    {
        std::vector<uint8_t> qp;
        AppSubZ(qp, "EDID", "P6cSessionQuest");
        std::vector<uint8_t> dnam(8, 0);
        dnam[0] = 0x01; // StartGameEnabled
        AppSub(qp, "DNAM", dnam);
        std::vector<uint8_t> indx = {10, 0};
        AppSub(qp, "INDX", indx);
        AppSub(qp, "QSDT", {0x00});
        AppSubZ(qp, "CNAM", "Stage 10 reached");
        openck::EsmObScriptData stRes;
        stRes.present = true;
        stRes.refs = {{false, 0x00000014u}, {false, 0x00001002u}};
        // SCDA: Player.AddItem(ref2=RewardItem, 2)
        std::vector<uint8_t> stScda;
        AppU16(stScda, 0x001C);
        AppU16(stScda, 1u);
        AppU16(stScda, 0x1002u);
        std::vector<uint8_t> stPay = {0x02, 0x00, 'r', 2, 0, 'n', 2, 0, 0, 0};
        AppU16(stScda, static_cast<uint16_t>(stPay.size()));
        stScda.insert(stScda.end(), stPay.begin(), stPay.end());
        stRes.compiled = stScda;
        AppendObScriptSubrecords(qp, stRes);
        auto g = MakeGrup24("QUST", MakeRec24("QUST", 0x00001001u, qp));
        esmBytes.insert(esmBytes.end(), g.begin(), g.end());
    }
    {
        std::vector<uint8_t> mp;
        AppSubZ(mp, "EDID", "RewardItem");
        auto g = MakeGrup24("MISC", MakeRec24("MISC", 0x00001002u, mp));
        esmBytes.insert(esmBytes.end(), g.begin(), g.end());
    }
    {
        std::vector<uint8_t> cp;
        AppSubZ(cp, "EDID", "P6cCell");
        auto g = MakeGrup24("CELL", MakeRec24("CELL", 0x00002020u, cp));
        esmBytes.insert(esmBytes.end(), g.begin(), g.end());
    }

    openck::EsmPlugin parsed;
    CHECK(openck::EsmReader::Parse(esmBytes.data(), esmBytes.size(), parsed, err));
    const openck::EsmObject *pScpt = parsed.FindObjectByEditorId("P6cQuestScript");
    const openck::EsmObject *pQust = parsed.FindObjectByEditorId("P6cSessionQuest");
    CHECK(pScpt != nullptr && pScpt->type == "SCPT" && pScpt->obScript.present);
    CHECK(pQust != nullptr && pQust->type == "QUST" && pQust->quest.stages.size() == 1u);
    if (pQust != nullptr && !pQust->quest.stages.empty())
        CHECK(pQust->quest.stages[0].resultScript.present);

    const std::filesystem::path tmpEsp =
        std::filesystem::temp_directory_path() / "openck_phase6c_obscript.esp";
    {
        std::ofstream out(tmpEsp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(esmBytes.data()), static_cast<std::streamsize>(esmBytes.size()));
    }
    openck::PhysicsWorld::InitializeJolt();
    {
        openck::GameSession session;
        openck::GameWorldLoadOptions opts;
        CHECK(session.Initialize(tmpEsp.string(), &err, "P6cCell", &opts));
        CHECK(session.IsQuestRunning("P6cSessionQuest"));
        session.SetQuestStage("P6cSessionQuest", 10);
        CHECK(session.ItemCount("RewardItem") == 2);
        openck::ObScriptExecResult directRes;
        CHECK(session.ExecuteObScript("P6cQuestScript", "GameMode", &directRes));
        CHECK(directRes.ok);
    }
    std::error_code ec;
    std::filesystem::remove(tmpEsp, ec);
    std::printf("Phase 6c synthetic ObScript VM + ESM + GameSession: ok\n");
}

void SweepRetailPlugin(const char *label, const std::string &path, size_t minScpts)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(path), ec)) {
        std::printf("Phase 6c retail %s: skipped (ESM not present)\n", label);
        return;
    }
    openck::EsmPlugin plugin;
    std::string err;
    CHECK(openck::EsmReader::LoadFile(path, plugin, err));
    size_t scptCount = 0;
    size_t qustCount = 0;
    size_t qustStageScripts = 0;
    size_t infoResultScripts = 0;
    openck::ObScriptDecodeSummary sum;
    for (const openck::EsmObject &obj : plugin.objects) {
        if (obj.type == "SCPT") {
            ++scptCount;
            if (obj.obScript.present && !obj.obScript.compiled.empty())
                CHECK(openck::ObScriptVm::ValidateBytecode(obj.obScript, &sum));
        } else if (obj.type == "QUST") {
            ++qustCount;
            for (const openck::EsmQuestStage &st : obj.quest.stages) {
                if (st.resultScript.present && !st.resultScript.compiled.empty()) {
                    ++qustStageScripts;
                    CHECK(openck::ObScriptVm::ValidateBytecode(st.resultScript, &sum));
                }
            }
        }
    }
    for (const openck::EsmDialogue &dlg : plugin.dialogues) {
        for (const openck::EsmDialogueInfo &info : dlg.infos) {
            for (const openck::EsmObScriptData &rs : info.obResultScripts) {
                if (rs.present && !rs.compiled.empty()) {
                    ++infoResultScripts;
                    CHECK(openck::ObScriptVm::ValidateBytecode(rs, &sum));
                }
            }
        }
    }
    CHECK(scptCount >= minScpts);
    CHECK(sum.invalidScripts == 0u);
    CHECK(sum.opcodesSeen.size() > 50u);
    std::printf("Phase 6c retail %s: SCPT=%zu QUST=%zu stageScripts=%zu infoScripts=%zu stmts=%u opcodes=%zu invalid=%u\n",
                label, scptCount, qustCount, qustStageScripts, infoResultScripts, sum.statementsDecoded,
                sum.opcodesSeen.size(), sum.invalidScripts);
}

} // namespace

int main()
{
    TestSyntheticObScriptVm();
    SweepRetailPlugin("Oblivion.esm",
                      R"(F:\XboxGames\The Elder Scrolls IV- Oblivion (PC)\Content\Oblivion GOTY English\Data\Oblivion.esm)",
                      2000u);
    SweepRetailPlugin("Fallout3.esm",
                      R"(F:\XboxGames\Fallout 3- Game of the Year Edition (PC)\Content\Fallout 3 GOTY English\Data\Fallout3.esm)",
                      1000u);
    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d / %d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
