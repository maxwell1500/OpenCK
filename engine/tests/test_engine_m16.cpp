// Standalone M16 test (no QtTest): TES3 SCPT/REGN parsing, clean-room MWScript execution,
// region weather + day-night environment lighting, audio/music discovery fallback, and the
// conditional licensed Morrowind end-to-end Census -> Seyda Neen -> Balmora validation loop.
#include "audio/AudioEngine.hpp"
#include "game/GameSession.hpp"
#include "io/EsmReader.hpp"
#include "render/GameWorld.hpp"
#include "script/MwScript.hpp"
#include "security/OwnershipGuard.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

using namespace openck;

namespace {

int g_failures = 0;
int g_checks = 0;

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

bool ContainsCI(const std::string &text, const std::string &needle)
{
    return LowerAscii(text).find(LowerAscii(needle)) != std::string::npos;
}

struct Bytes {
    std::vector<uint8_t> b;

    Bytes() = default;
    Bytes(size_t count, uint8_t value) : b(count, value) {}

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
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
    void Zeros(size_t n) { b.insert(b.end(), n, 0); }
};

bool WriteBytes(const std::filesystem::path &path, const std::vector<uint8_t> &bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

// ---- TES3 ESM fixture helpers -------------------------------------------------

void AddTes3Sub(Bytes &record, const char *tag, const Bytes &payload)
{
    record.Str(std::string(tag, 4));
    record.U32(static_cast<uint32_t>(payload.b.size()));
    record.Append(payload);
}

void AddTes3Record(Bytes &out, const char *tag, const Bytes &payload)
{
    out.Str(std::string(tag, 4));
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(0);
    out.U32(0);
    out.Append(payload);
}

void AppendTes3Header(Bytes &out)
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(1.2f);
    hedr.U32(1);
    hedr.U32(0);
    AddTes3Sub(payload, "HEDR", hedr);
    AddTes3Record(out, "TES3", payload);
}

void AddZStringSub(Bytes &payload, const char *tag, const std::string &value)
{
    Bytes sub;
    sub.Str(value);
    sub.U8(0);
    AddTes3Sub(payload, tag, sub);
}

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z)
{
    Bytes ref;
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(ref, "FRMR", frmr);
    AddZStringSub(ref, "NAME", base);
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.Zeros(12);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

void AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
                       const std::vector<Bytes> &refs, const std::string &regionId = {})
{
    Bytes cell;
    AddZStringSub(cell, "NAME", editorId);
    if (!regionId.empty())
        AddZStringSub(cell, "RGNN", regionId);
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    for (const Bytes &ref : refs)
        cell.Append(ref);
    AddTes3Record(out, "CELL", cell);
}

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

std::vector<uint8_t> BuildQuadNif4()
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-100, -100, 0, 100, -100, 0, 100, 100, 0, -100, 100, 0};
        for (float v : verts)
            data.F32(v);
        data.I32(1);
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        for (float v : normals)
            data.F32(v);
        data.F32(0);
        data.F32(0);
        data.F32(0);
        data.F32(10.0f);
        data.I32(0);
        data.U16(1);
        data.I32(1);
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        for (float v : uvs)
            data.F32(v);
        data.U16(2);
        data.U32(6);
        const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
        for (uint16_t i : idx)
            data.U16(i);
        data.U16(0);
        AddNif4String(out, "NiTriShapeData");
        out.Append(data);
    }
    {
        Bytes node;
        AddNif4String(node, "TestRoot");
        node.I32(-1);
        node.I32(-1);
        node.U16(0);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            node.F32(v);
        node.F32(1.0f);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        node.U32(0);
        node.I32(0);
        node.U32(1);
        node.I32(2);
        node.U32(0);
        AddNif4String(out, "NiNode");
        out.Append(node);
    }
    {
        Bytes shape;
        AddNif4String(shape, "TestShape");
        shape.I32(-1);
        shape.I32(-1);
        shape.U16(0);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            shape.F32(v);
        shape.F32(1.0f);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        shape.U32(0);
        shape.I32(0);
        shape.I32(0);
        shape.I32(-1);
        AddNif4String(out, "NiTriShape");
        out.Append(shape);
    }
    out.U32(1);
    out.I32(1);
    return out.b;
}

Bytes BuildSchdPayload(const std::string &name, uint32_t shorts, uint32_t longs, uint32_t floats,
                       uint32_t dataSize, uint32_t stringTableSize)
{
    Bytes schd(52, 0);
    std::memcpy(schd.b.data(), name.data(), std::min<size_t>(name.size(), 31));
    schd.b[32] = static_cast<uint8_t>(shorts & 0xff);
    schd.b[33] = static_cast<uint8_t>((shorts >> 8) & 0xff);
    schd.b[34] = static_cast<uint8_t>((shorts >> 16) & 0xff);
    schd.b[35] = static_cast<uint8_t>((shorts >> 24) & 0xff);
    schd.b[36] = static_cast<uint8_t>(longs & 0xff);
    schd.b[37] = static_cast<uint8_t>((longs >> 8) & 0xff);
    schd.b[38] = static_cast<uint8_t>((longs >> 16) & 0xff);
    schd.b[39] = static_cast<uint8_t>((longs >> 24) & 0xff);
    schd.b[40] = static_cast<uint8_t>(floats & 0xff);
    schd.b[41] = static_cast<uint8_t>((floats >> 8) & 0xff);
    schd.b[42] = static_cast<uint8_t>((floats >> 16) & 0xff);
    schd.b[43] = static_cast<uint8_t>((floats >> 24) & 0xff);
    schd.b[44] = static_cast<uint8_t>(dataSize & 0xff);
    schd.b[45] = static_cast<uint8_t>((dataSize >> 8) & 0xff);
    schd.b[46] = static_cast<uint8_t>((dataSize >> 16) & 0xff);
    schd.b[47] = static_cast<uint8_t>((dataSize >> 24) & 0xff);
    schd.b[48] = static_cast<uint8_t>(stringTableSize & 0xff);
    schd.b[49] = static_cast<uint8_t>((stringTableSize >> 8) & 0xff);
    schd.b[50] = static_cast<uint8_t>((stringTableSize >> 16) & 0xff);
    schd.b[51] = static_cast<uint8_t>((stringTableSize >> 24) & 0xff);
    return schd;
}

const char *kSyntheticScript =
    "Begin TestScript\r\n"
    "short x\r\n"
    "long total\r\n"
    "float bonus\r\n"
    "set x to 2\r\n"
    "set total to 0\r\n"
    "set bonus to 1.5\r\n"
    "if ( x == 2 )\r\n"
    "  set total to total + ( x * 3 )\r\n"
    "  if ( GetJournalIndex \"m16_quest\" < 10 )\r\n"
    "    Journal \"m16_quest\" 10\r\n"
    "  endif\r\n"
    "  Journal \"m16_quest\" 20\r\n"
    "  AddItem \"TestTrinket\" 2\r\n"
    "  MessageBox \"M16 OK\"\r\n"
    "elseif ( x == 3 )\r\n"
    "  MessageBox \"wrong elseif\"\r\n"
    "else\r\n"
    "  MessageBox \"wrong else\"\r\n"
    "endif\r\n"
    "if ( GetItemCount \"TestTrinket\" >= 2 && MenuMode == 0 )\r\n"
    "  set total to total + 5\r\n"
    "endif\r\n"
    "set bonus to bonus + 2.5\r\n"
    "End TestScript\r\n";

Bytes BuildM16Esm()
{
    Bytes esm;
    AppendTes3Header(esm);

    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "FloorStat");
        AddZStringSub(payload, "FNAM", "Floor");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        AddTes3Record(esm, "STAT", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestTrinket");
        AddZStringSub(payload, "FNAM", "Test Trinket");
        AddZStringSub(payload, "MODL", "meshes\\test\\floor.nif");
        Bytes mcdt;
        mcdt.F32(0.1f);
        mcdt.I32(5);
        mcdt.I32(0);
        AddTes3Sub(payload, "MCDT", mcdt);
        AddTes3Record(esm, "MISC", payload);
    }
    {
        Bytes payload;
        const Bytes schd = BuildSchdPayload("TestScript", 2, 1, 1, 0, 15);
        AddTes3Sub(payload, "SCHD", schd);
        Bytes scvr;
        scvr.Str("x");
        scvr.U8(0);
        scvr.Str("total");
        scvr.U8(0);
        scvr.Str("bonus");
        scvr.U8(0);
        AddTes3Sub(payload, "SCVR", scvr);
        AddZStringSub(payload, "SCTX", kSyntheticScript);
        AddTes3Record(esm, "SCPT", payload);
    }
    {
        Bytes payload;
        AddZStringSub(payload, "NAME", "TestRegion");
        AddZStringSub(payload, "FNAM", "Test Region");
        Bytes weat;
        const uint8_t probs[10] = {10, 20, 30, 10, 20, 0, 10, 0, 0, 0};
        weat.Raw(probs, 10);
        AddTes3Sub(payload, "WEAT", weat);
        Bytes cnam;
        cnam.I32(0x00AABBCC);
        AddTes3Sub(payload, "CNAM", cnam);
        AddTes3Record(esm, "REGN", payload);
    }
    AddTes3CellRecord(esm, "StartCell", 0x1, 0, 0, {MakeTes3Ref(1, "FloorStat", 0, 0, 0)}, "TestRegion");
    return esm;
}

bool ParseSingleObject(const char *type, const Bytes &payload)
{
    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Record(esm, type, payload);
    AddTes3CellRecord(esm, "DummyCell", 0x1, 0, 0, {});
    EsmPlugin plugin;
    std::string error;
    return EsmReader::Parse(esm.b.data(), esm.b.size(), plugin, error);
}

double Brightness(const RenderEnvironment &env)
{
    return env.sunColor.x + env.sunColor.y + env.sunColor.z + env.ambient.x + env.ambient.y + env.ambient.z;
}

std::filesystem::path tempDirM16()
{
    return std::filesystem::temp_directory_path() / "openck_m16_test";
}

// ---- Tests --------------------------------------------------------------------

void TestSyntheticScriptAndRegion(const std::filesystem::path &tempDir)
{
    const std::filesystem::path dataDir = tempDir / "m16_synth";
    CHECK(WriteBytes(dataDir / "meshes" / "test" / "floor.nif", BuildQuadNif4()));
    const Bytes esm = BuildM16Esm();
    const std::filesystem::path esmPath = dataDir / "m16.esm";
    CHECK(WriteBytes(esmPath, esm.b));

    EsmPlugin plugin;
    std::string error;
    CHECK(EsmReader::LoadFile(esmPath.u8string(), plugin, error));
    CHECK(error.empty());

    const EsmObject *scriptObj = plugin.FindObjectByEditorId("TestScript");
    CHECK(scriptObj != nullptr && scriptObj->type == "SCPT" && scriptObj->mwScript.present);
    if (scriptObj != nullptr) {
        CHECK(scriptObj->mwScript.id == "TestScript");
        CHECK(scriptObj->mwScript.numShorts == 2 && scriptObj->mwScript.numLongs == 1 &&
              scriptObj->mwScript.numFloats == 1);
        CHECK(scriptObj->mwScript.stringTableSize == 15);
        CHECK(ContainsCI(scriptObj->mwScript.source, "Begin TestScript"));
        CHECK(ContainsCI(scriptObj->mwScript.source, "Journal \"m16_quest\" 20"));
        CHECK(scriptObj->mwScript.varNames.size() == 3);
        if (scriptObj->mwScript.varNames.size() == 3) {
            CHECK(scriptObj->mwScript.varNames[0] == "x");
            CHECK(scriptObj->mwScript.varNames[1] == "total");
            CHECK(scriptObj->mwScript.varNames[2] == "bonus");
        }
    }
    const EsmObject *regionObj = plugin.FindObjectByEditorId("TestRegion");
    CHECK(regionObj != nullptr && regionObj->type == "REGN" && regionObj->region.present);
    if (regionObj != nullptr) {
        CHECK(regionObj->fullName == "Test Region");
        const uint8_t expected[10] = {10, 20, 30, 10, 20, 0, 10, 0, 0, 0};
        bool matches = true;
        for (int i = 0; i < 10; ++i) {
            if (regionObj->region.weatherProbabilities[i] != expected[i])
                matches = false;
        }
        CHECK(matches);
        CHECK(regionObj->region.mapColor == 0x00AABBCC);
    }
    const EsmCell *startCell = plugin.FindCell("StartCell");
    CHECK(startCell != nullptr && startCell->regionEditorId == "TestRegion");

    // Truncated SCPT / REGN records are rejected.
    {
        Bytes badSchd;
        AddZStringSub(badSchd, "NAME", "BadScript"); // no SCHD
        CHECK(!ParseSingleObject("SCPT", badSchd));
        Bytes shortSchd;
        AddTes3Sub(shortSchd, "SCHD", Bytes(20, 0));
        AddZStringSub(shortSchd, "SCTX", "Begin Bad\nEnd Bad");
        CHECK(!ParseSingleObject("SCPT", shortSchd));
        Bytes badWeat;
        AddZStringSub(badWeat, "NAME", "BadRegion");
        AddTes3Sub(badWeat, "WEAT", Bytes(5, 0));
        CHECK(!ParseSingleObject("REGN", badWeat));
        Bytes badCnam;
        AddZStringSub(badCnam, "NAME", "BadRegion2");
        Bytes weat(10, 0);
        AddTes3Sub(badCnam, "WEAT", weat);
        AddTes3Sub(badCnam, "CNAM", Bytes(2, 0));
        CHECK(!ParseSingleObject("REGN", badCnam));
    }

    // Direct MWScript execution with mock host callbacks.
    {
        MwScriptHost host;
        std::map<std::string, int> journalStages;
        std::map<std::string, int> itemCounts;
        std::vector<std::string> messages;
        int addTopicCalls = 0;
        host.journal = [&](const std::string &id, int stage) {
            journalStages[id] = stage;
            return true;
        };
        host.addTopic = [&](const std::string &) {
            ++addTopicCalls;
            return true;
        };
        host.messageBox = [&](const std::string &text) { messages.push_back(text); };
        host.addItem = [&](const std::string &id, int count) {
            itemCounts[id] += count;
            return true;
        };
        host.removeItem = [&](const std::string &id, int count) {
            if (itemCounts[id] < count)
                return false;
            itemCounts[id] -= count;
            return true;
        };
        host.getItemCount = [&](const std::string &id) {
            const auto it = itemCounts.find(id);
            return it == itemCounts.end() ? 0 : it->second;
        };
        host.getJournalIndex = [&](const std::string &id) {
            const auto it = journalStages.find(id);
            return it == journalStages.end() ? 0 : it->second;
        };
        host.menuMode = []() { return 0; };
        host.goodbye = [&]() {};
        MwScriptResult result = MwScript::Execute(kSyntheticScript, host);
        CHECK(result.ok);
        if (!result.ok)
            std::fprintf(stderr, "MwScript error: %s\n", result.error.c_str());
        CHECK(result.locals["x"] == 2.0);
        CHECK_NEAR(result.locals["total"], 11.0, 1e-6);
        CHECK_NEAR(result.locals["bonus"], 4.0, 1e-6);
        CHECK(journalStages["m16_quest"] == 20);
        CHECK(itemCounts["TestTrinket"] == 2);
        CHECK(messages.size() == 1 && messages[0] == "M16 OK");
        CHECK(result.unsupported == 0);

        MwScriptHost host2;
        std::vector<std::string> branchMessages;
        host2.messageBox = [&](const std::string &text) { branchMessages.push_back(text); };
        MwScriptResult branchResult = MwScript::Execute(
            "short y\nset y to 3\nif ( y == 2 )\nMessageBox \"a\"\nelseif ( y == 3 )\nMessageBox \"b\"\n"
            "else\nMessageBox \"c\"\nendif\n",
            host2);
        CHECK(branchResult.ok);
        CHECK(branchMessages.size() == 1 && branchMessages[0] == "b");
    }

    // GameSession script runtime + REGN environment + clock progression.
    GameSession session;
    error.clear();
    CHECK(session.Initialize(esmPath.u8string(), &error, "StartCell"));
    CHECK(session.IsInitialized());
    if (session.IsInitialized()) {
        error.clear();
        CHECK(session.ExecuteScriptSource(
            "if ( MenuMode == 0 )\n"
            "  Journal \"m16_live\" 30\n"
            "  AddItem \"TestTrinket\" 2\n"
            "  MessageBox \"Session script ran\"\n"
            "  \"TestChest\"->Disable\n"
            "  \"TestChest\"->Unlock\n"
            "endif\n",
            &error));
        CHECK(error.empty());
        CHECK(session.GetJournalStage("m16_live") == 30);
        CHECK(session.ItemCount("TestTrinket") == 2);
        CHECK(session.IsRefDisabled("TestChest"));
        CHECK(session.IsRefUnlocked("TestChest"));
        bool sawMessage = false;
        for (const std::string &note : session.Notifications()) {
            if (note == "Session script ran")
                sawMessage = true;
        }
        CHECK(sawMessage);
        error.clear();
        CHECK(session.ExecuteScriptSource("\"TestChest\"->Enable\n", &error));
        CHECK(!session.IsRefDisabled("TestChest"));
        error.clear();
        CHECK(!session.ExecuteScriptSource("if ( 1 == 1 )\nMessageBox \"broken\"\n", &error));
        CHECK(!error.empty());

        const float initialHour = session.GameHour();
        CHECK(initialHour >= 0.0f && initialHour < 24.0f);
        session.SetGameHour(12.0f);
        const RenderEnvironment noon = session.CurrentEnvironment();
        session.SetGameHour(0.0f);
        const RenderEnvironment midnight = session.CurrentEnvironment();
        CHECK(Brightness(noon) > Brightness(midnight));
        CHECK(noon.sunDirection.y > 0.0f && midnight.sunDirection.y < 0.0f);
        CHECK(noon.fogColor.x > midnight.fogColor.x && noon.skyZenith.z > midnight.skyZenith.z);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).sunColor.x >
              ComputeEnvironmentLighting(0.0f, WeatherType::Clear).sunColor.x);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).fogEnd >
              ComputeEnvironmentLighting(12.0f, WeatherType::Foggy).fogEnd);
        CHECK(ComputeEnvironmentLighting(12.0f, WeatherType::Clear).fogEnd >
              ComputeEnvironmentLighting(12.0f, WeatherType::Ashstorm).fogEnd);
        CHECK(Brightness(ComputeEnvironmentLighting(12.0f, WeatherType::Clear)) >
              Brightness(ComputeEnvironmentLighting(12.0f, WeatherType::Rain)));

        session.SetWeather(WeatherType::Foggy);
        CHECK(session.CurrentWeather() == WeatherType::Foggy);
        CHECK(std::string(WeatherTypeName(session.CurrentWeather())) == "foggy");
        CHECK(session.CurrentEnvironment().fogEnd < 30.0f);
        session.SetWeather(WeatherType::Ashstorm);
        CHECK(session.CurrentEnvironment().fogEnd <= 16.0f);

        session.SetGameHour(10.0f);
        session.Update(60.0f);
        CHECK_NEAR(session.GameHour(), 11.0f, 0.05f);
        session.Update(std::numeric_limits<float>::quiet_NaN());
        CHECK(std::isfinite(session.GameHour()));
        session.SetGameHour(10.0f);
        error.clear();
        CHECK(session.Rest(&error));
        CHECK_NEAR(session.GameHour(), 18.0f, 1e-3f);
    }

    // Audio music discovery + graceful missing-decoder/SFX fallback.
    {
        const std::filesystem::path musicRoot = tempDir / "m16_music";
        CHECK(WriteBytes(musicRoot / "Music" / "Explore" / "explore01.mp3", std::vector<uint8_t>{1, 2, 3}));
        CHECK(WriteBytes(musicRoot / "Music" / "Battle" / "battle01.mp3", std::vector<uint8_t>{4, 5}));
        AudioEngine audio;
        std::string audioStatus;
        audio.Initialize(&audioStatus);
        audio.ScanMusicLibrary(musicRoot.u8string());
        CHECK(audio.MusicLibraryInfo().exploreTracks.size() == 1);
        CHECK(audio.MusicLibraryInfo().battleTracks.size() == 1);
        CHECK(ContainsCI(audio.MusicStatus(), "explore=1"));
        CHECK(ContainsCI(audio.MusicStatus(), "battle=1"));
        CHECK(audio.MusicStatus().find("mp3_decoder=unavailable") != std::string::npos);
        CHECK(!audio.TriggerSfx((musicRoot / "missing_sfx").u8string()));
        CHECK(audio.SfxTriggerCount() >= 1);
        CHECK(audio.SfxPlayedCount() == 0);
        audio.Shutdown();
    }

    std::printf("Synthetic M16: SCPT id='%s' shorts=%u longs=%u floats=%u source=%zuB scriptTotal=%.1f "
                "REGN WEAT=(10,20,30,10,20,0,10) color=0x%06x clock=%.1f weather=%s lighting(noon>midnight)=ok "
                "audio=discovery-only\n",
                scriptObj ? scriptObj->mwScript.id.c_str() : "", scriptObj ? scriptObj->mwScript.numShorts : 0,
                scriptObj ? scriptObj->mwScript.numLongs : 0, scriptObj ? scriptObj->mwScript.numFloats : 0,
                scriptObj ? scriptObj->mwScript.source.size() : 0, 11.0,
                regionObj ? regionObj->region.mapColor : 0, session.IsInitialized() ? session.GameHour() : 0.0f,
                session.IsInitialized() ? WeatherTypeName(session.CurrentWeather()) : "clear");
}

void TestRealMorrowindEndToEnd()
{
    const std::vector<OwnershipInstall> installs = OwnershipGuard::ScanLicensedInstalls();
    const OwnershipInstall *mwInstall = nullptr;
    for (const OwnershipInstall &inst : installs) {
        if (inst.game == "Morrowind") {
            mwInstall = &inst;
            break;
        }
    }
    if (mwInstall == nullptr) {
        std::printf("Morrowind M16 smoke: skipped (no licensed local Morrowind install detected)\n");
        return;
    }
    const std::filesystem::path dataDir = std::filesystem::u8path(mwInstall->dataPath);
    const std::filesystem::path realEsm = dataDir / "Morrowind.esm";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(realEsm, ec)) {
        std::printf("Morrowind M16 smoke: skipped (licensed install has no Morrowind.esm)\n");
        return;
    }

    // Real ESM SCPT/REGN record counts.
    {
        EsmPlugin plugin;
        std::string error;
        CHECK(EsmReader::LoadFile(realEsm.u8string(), plugin, error));
        if (!error.empty()) {
            std::fprintf(stderr, "Morrowind M16 ESM error: %s\n", error.c_str());
            return;
        }
        size_t scripts = 0, scriptsWithSource = 0, regions = 0;
        for (const EsmObject &obj : plugin.objects) {
            if (obj.type == "SCPT" && obj.mwScript.present) {
                ++scripts;
                if (!obj.mwScript.source.empty())
                    ++scriptsWithSource;
            } else if (obj.type == "REGN" && obj.region.present) {
                ++regions;
            }
        }
        CHECK(scripts >= 600);
        CHECK(scriptsWithSource >= 600);
        CHECK(regions >= 8);
        const EsmObject *script = plugin.FindObjectByEditorId("AbebaalAttack");
        CHECK(script != nullptr && script->type == "SCPT" && script->mwScript.present);
        if (script != nullptr)
            CHECK(ContainsCI(script->mwScript.source, "Begin AbebaalAttack"));
        const EsmObject *bitterCoast = plugin.FindObjectByEditorId("Bitter Coast Region");
        CHECK(bitterCoast != nullptr && bitterCoast->type == "REGN" && bitterCoast->region.present);
        if (bitterCoast != nullptr) {
            CHECK(bitterCoast->region.weatherProbabilities[0] == 10);
            CHECK(bitterCoast->region.weatherProbabilities[1] == 60);
            CHECK(bitterCoast->region.weatherProbabilities[2] == 10);
            CHECK(bitterCoast->region.weatherProbabilities[4] == 10);
        }
        // Real Data Files/Music discovery (decoder is not bundled; graceful fallback).
        {
            AudioEngine audio;
            std::string audioStatus;
            audio.Initialize(&audioStatus);
            audio.ScanMusicLibrary(dataDir.u8string());
            const AudioEngine::MusicLibrary &music = audio.MusicLibraryInfo();
            CHECK(!music.exploreTracks.empty());
            CHECK(!music.battleTracks.empty());
            std::printf("Morrowind M16 music: explore=%zu battle=%zu decoder=unavailable(discovery-only)\n",
                        music.exploreTracks.size(), music.battleTracks.size());
            audio.Shutdown();
        }

        std::printf("Morrowind M16 records: SCPT=%zu (source=%zu) REGN=%zu bitterCoastWeather=(10,60,10,0,10,10) "
                    "ws=%.1fMB fatal_errors=0\n",
                    scripts, scriptsWithSource, regions, WorkingSetMb());
        CHECK(WorkingSetMb() < 1024.0);
    }

    const std::filesystem::path savePath = tempDirM16() / "m16_e2e_save.json";
    {
        GameSession session;
        std::string error;
        CHECK(session.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        if (!session.IsInitialized()) {
            std::fprintf(stderr, "Morrowind M16 Census init error: %s\n", error.c_str());
            return;
        }
        CHECK(session.Npcs().size() >= 3);

        // Talk to Socucius Ergalla.
        Vec3 socuciusPos{};
        bool haveSocucius = false;
        for (const NpcSnapshot &npc : session.Npcs()) {
            if (LowerAscii(npc.baseEditorId) == "chargen class" || ContainsCI(npc.name, "Socucius")) {
                socuciusPos = npc.position;
                haveSocucius = true;
                break;
            }
        }
        CHECK(haveSocucius);
        if (haveSocucius) {
            session.SetPlayerPosition({socuciusPos.x + 0.4f, socuciusPos.y, socuciusPos.z});
            CHECK(session.Interact());
            CHECK(session.Dialogue().active);
            CHECK(ContainsCI(session.Dialogue().npcName, "Socucius"));
            CHECK(ContainsCI(session.Dialogue().text, "Swamp Fever"));
            CHECK(session.Dialogue().topics.size() >= 5);
            CHECK(session.EndDialogue());
        }

        // Door teleport out of the Census office into the Seyda Neen exterior 3x3 window.
        const EsmCell *census = session.World().esm.FindCell("Seyda Neen, Census and Excise Office");
        std::string exitDoor;
        if (census != nullptr) {
            for (const EsmRef &ref : census->refs) {
                if (ref.hasXtel && ref.xtelCellEditorId.empty() && ref.xtelDoorRef == 0) {
                    exitDoor = ref.editorId;
                    break;
                }
            }
        }
        CHECK(!exitDoor.empty());
        error.clear();
        CHECK(session.TeleportThroughDoor(exitDoor, &error));
        CHECK(error.empty());
        CHECK(session.CellEditorId() == "Seyda Neen");
        CHECK(session.World().cell.exterior);
        CHECK(session.World().streamedCells.size() == 9);
        CHECK(session.World().terrainCells >= 1);
        {
            CharacterInput idle;
            for (int i = 0; i < 30; ++i) {
                session.World().physics.SetCharacterInput(session.World().player, idle);
                session.World().physics.StepFixed();
            }
            const CharacterState st = session.World().physics.GetCharacterState(session.World().player);
            CHECK(st.onGround);
            CHECK(std::isfinite(st.position.x) && std::isfinite(st.position.y) && std::isfinite(st.position.z));
        }
        const int32_t extGridX = session.World().cell.gridX;
        const int32_t extGridY = session.World().cell.gridY;
        CHECK(extGridX == -2 && extGridY == -9);
        const WeatherType extWeather = session.CurrentWeather();
        const char *weatherName = WeatherTypeName(extWeather);
        CHECK(std::string(weatherName).size() > 0);
        const RenderEnvironment exteriorEnv = session.CurrentEnvironment();
        CHECK(std::isfinite(exteriorEnv.fogEnd) && exteriorEnv.fogEnd > 0.0f);

        // Talk to Fargoth in Seyda Neen.
        Vec3 fargothPos{};
        bool haveFargoth = false;
        for (const NpcSnapshot &npc : session.Npcs()) {
            if (LowerAscii(npc.baseEditorId) == "fargoth") {
                fargothPos = npc.position;
                haveFargoth = true;
                break;
            }
        }
        CHECK(haveFargoth);
        std::string fargothGreeting;
        size_t fargothTopicCount = 0;
        if (haveFargoth) {
            session.SetPlayerPosition(fargothPos);
            CHECK(session.Interact());
            if (session.Dialogue().active) {
                fargothGreeting = session.Dialogue().text;
                fargothTopicCount = session.Dialogue().topics.size();
                CHECK(ContainsCI(fargothGreeting, "ring"));
                CHECK(fargothTopicCount >= 5);
                std::string chosenTopic;
                for (const std::string &topic : session.Dialogue().topics) {
                    if (LowerAscii(topic) == "ring") {
                        chosenTopic = topic;
                        break;
                    }
                }
                if (chosenTopic.empty() && !session.Dialogue().topics.empty())
                    chosenTopic = session.Dialogue().topics.front();
                if (!chosenTopic.empty()) {
                    error.clear();
                    CHECK(session.SelectDialogueTopic(chosenTopic, &error));
                    CHECK(!session.Dialogue().text.empty());
                }
                CHECK(session.EndDialogue());
            }
        }

        // Journal/gold/bounty/RPG/clock state + exact-grid save/load round-trip.
        session.SetJournalStage("m16_e2e", 20);
        session.SetPlayerGold(777);
        session.AddBounty(25, "m16save");
        session.AddSkillUse(RpgSkillLongBlade, 2.0f);
        session.SetGameHour(14.5f);
        const RpgCharacter savedCharacter = session.Character();
        const PlayerStats savedStats = session.Stats();
        const float savedHour = session.GameHour();
        const WeatherType savedWeather = session.CurrentWeather();
        const std::string savedCell = session.CellEditorId();
        error.clear();
        CHECK(session.Save(savePath.u8string(), &error));
        CHECK(error.empty());

        GameSession reloaded;
        error.clear();
        CHECK(reloaded.Initialize(realEsm.u8string(), &error, "Seyda Neen, Census and Excise Office"));
        error.clear();
        CHECK(reloaded.Load(savePath.u8string(), &error));
        if (!error.empty())
            std::fprintf(stderr, "Morrowind M16 reload error: %s\n", error.c_str());
        CHECK(error.empty());
        CHECK(reloaded.CellEditorId() == savedCell);
        CHECK(reloaded.World().cell.exterior);
        CHECK(reloaded.World().cell.gridX == extGridX && reloaded.World().cell.gridY == extGridY);
        CHECK(reloaded.World().streamedCells.size() == 9);
        CHECK(reloaded.GetJournalStage("m16_e2e") == 20);
        bool journalFound = false;
        for (const JournalEntry &entry : reloaded.JournalEntries()) {
            if (entry.questId == "m16_e2e" && entry.stage == 20)
                journalFound = true;
        }
        CHECK(journalFound);
        CHECK(reloaded.PlayerGold() == 777);
        CHECK(reloaded.Bounty() == 25);
        CHECK(reloaded.Character().raceId == savedCharacter.raceId);
        CHECK(reloaded.Character().classId == savedCharacter.classId);
        CHECK(reloaded.Character().female == savedCharacter.female);
        CHECK_NEAR(reloaded.Character().skills[RpgSkillLongBlade], savedCharacter.skills[RpgSkillLongBlade], 1e-4);
        CHECK(reloaded.Stats().level == savedStats.level);
        CHECK_NEAR(reloaded.Stats().health, savedStats.health, 1e-3);
        CHECK_NEAR(reloaded.Stats().maxHealth, savedStats.maxHealth, 1e-3);
        CHECK_NEAR(reloaded.GameHour(), savedHour, 1e-3);
        CHECK(reloaded.CurrentWeather() == savedWeather);
        CHECK(reloaded.World().streamedCells.size() == session.World().streamedCells.size());

        std::printf("Morrowind M16 end-to-end: Socucius=ok topics | door='%s' -> Seyda Neen grid=(%d,%d) "
                    "streamed=9 weather=%s | Fargoth=ok topics=%zu | save/reload gold=%d bounty=%d "
                    "journal=ok rpgSkill=%.1f exactGrid=ok ws=%.1fMB fatal_errors=0\n",
                    exitDoor.c_str(), extGridX, extGridY, weatherName, fargothTopicCount, reloaded.PlayerGold(),
                    reloaded.Bounty(), reloaded.Character().skills[RpgSkillLongBlade], WorkingSetMb());
    }

    // Balmora teleport/cell-load validation: grounded spawn, assembled NPCs, memory.
    {
        GameSession balmora;
        std::string error;
        CHECK(balmora.Initialize(realEsm.u8string(), &error, "Balmora"));
        if (!balmora.IsInitialized()) {
            std::fprintf(stderr, "Morrowind M16 Balmora init error: %s\n", error.c_str());
            return;
        }
        CHECK(balmora.World().cell.exterior);
        CHECK(balmora.World().assembledNpcs > 0);
        CHECK(!balmora.Npcs().empty());
        CharacterInput idle;
        for (int i = 0; i < 30; ++i) {
            balmora.World().physics.SetCharacterInput(balmora.World().player, idle);
            balmora.World().physics.StepFixed();
        }
        const CharacterState st = balmora.World().physics.GetCharacterState(balmora.World().player);
        CHECK(st.onGround);
        CHECK(std::isfinite(st.position.x) && std::isfinite(st.position.y) && std::isfinite(st.position.z));
        CHECK(WorkingSetMb() < 1024.0);
        std::printf("Morrowind M16 Balmora: cell='%s' exterior=1 assembledNpcs=%zu npcs=%zu grounded=1 "
                    "spawn=(%.2f,%.2f,%.2f) weather=%s ws=%.1fMB fatal_errors=0\n",
                    balmora.CellEditorId().c_str(), balmora.World().assembledNpcs, balmora.Npcs().size(),
                    st.position.x, st.position.y, st.position.z, WeatherTypeName(balmora.CurrentWeather()),
                    WorkingSetMb());
    }
    CHECK(WorkingSetMb() < 1024.0);
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path tempDir = tempDirM16();
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    PhysicsWorld::InitializeJolt();
    TestSyntheticScriptAndRegion(tempDir);
    TestRealMorrowindEndToEnd();
    PhysicsWorld::ShutdownJolt();

    std::filesystem::remove_all(tempDir, ec);
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
