// Standalone M20 test (no QtTest): zero-Qt Papyrus PEX 3.2 parser, disassembler and VM,
// host bindings, synthetic fixture, real Sunforge PEX execution and live Skyrim BSA parse smoke.
#include "io/BsaReader.hpp"
#include "game/GameSession.hpp"
#include "script/PexVm.hpp"
#include "PhysicsWorld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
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
    void U64(uint64_t v)
    {
        U32(static_cast<uint32_t>(v & 0xffffffffu));
        U32(static_cast<uint32_t>(v >> 32));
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
    // Big-endian helpers for PEX payloads.
    void BE16(uint16_t v)
    {
        U8(static_cast<uint8_t>((v >> 8) & 0xff));
        U8(static_cast<uint8_t>(v & 0xff));
    }
    void BE32(uint32_t v)
    {
        U8(static_cast<uint8_t>((v >> 24) & 0xff));
        U8(static_cast<uint8_t>((v >> 16) & 0xff));
        U8(static_cast<uint8_t>((v >> 8) & 0xff));
        U8(static_cast<uint8_t>(v & 0xff));
    }
    void BEI32(int32_t v) { BE32(static_cast<uint32_t>(v)); }
    void BE64(uint64_t v)
    {
        BE32(static_cast<uint32_t>(v >> 32));
        BE32(static_cast<uint32_t>(v & 0xffffffffu));
    }
    void BEF32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        BE32(bits);
    }
};

// ---- Big-endian PEX 3.2 fixture builder --------------------------------------

struct FixtureValue {
    uint8_t type = 0; // 0 null, 1 ident, 2 string, 3 int, 4 float, 5 bool
    std::string text;
    int32_t intValue = 0;
    float floatValue = 0.0f;
    bool boolValue = false;
};

FixtureValue NullVal() { return FixtureValue{}; }
FixtureValue IdentVal(const std::string &s)
{
    FixtureValue v;
    v.type = 1;
    v.text = s;
    return v;
}
FixtureValue StringVal(const std::string &s)
{
    FixtureValue v;
    v.type = 2;
    v.text = s;
    return v;
}
FixtureValue IntVal(int32_t i)
{
    FixtureValue v;
    v.type = 3;
    v.intValue = i;
    return v;
}
FixtureValue FloatVal(float f)
{
    FixtureValue v;
    v.type = 4;
    v.floatValue = f;
    return v;
}
FixtureValue BoolVal(bool b)
{
    FixtureValue v;
    v.type = 5;
    v.boolValue = b;
    return v;
}

struct FixtureInstr {
    uint8_t opcode = 0;
    std::vector<FixtureValue> args;
};

struct FixtureVar {
    std::string name;
    std::string type;
};

struct FixtureProp {
    std::string name;
    std::string type;
    uint8_t flags = 0x07;
    std::string autoVar;
};

struct FixtureSpec {
    std::string objectName = "TestObject";
    std::string parentName = "ObjectReference";
    std::vector<FixtureVar> variables;
    std::vector<FixtureProp> properties;
    std::string stateName;
    std::string functionName = "Run";
    std::string functionReturn = "String";
    std::vector<std::pair<std::string, std::string>> params;
    std::vector<std::pair<std::string, std::string>> locals;
    std::vector<FixtureInstr> code;
    bool withDebugInfo = true;
};

struct StringTable {
    std::vector<std::string> entries;

    uint16_t Intern(const std::string &text)
    {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i] == text)
                return static_cast<uint16_t>(i);
        }
        entries.push_back(text);
        return static_cast<uint16_t>(entries.size() - 1);
    }
};

void WriteU16String(Bytes &out, const std::string &text)
{
    out.BE16(static_cast<uint16_t>(text.size()));
    out.Str(text);
}

void WriteFixtureValue(Bytes &out, const FixtureValue &value, StringTable &strings)
{
    out.U8(value.type);
    switch (value.type) {
    case 1:
    case 2: out.BE16(strings.Intern(value.text)); break;
    case 3: out.BEI32(value.intValue); break;
    case 4: out.BEF32(value.floatValue); break;
    case 5: out.U8(value.boolValue ? 1 : 0); break;
    default: break;
    }
}

void WriteFixtureFunction(Bytes &out, const std::string &returnType,
                          const std::vector<std::pair<std::string, std::string>> &params,
                          const std::vector<std::pair<std::string, std::string>> &locals,
                          const std::vector<FixtureInstr> &code, StringTable &strings)
{
    out.BE16(strings.Intern(returnType));
    out.BE16(strings.Intern(""));
    out.BE32(0);
    out.U8(0);
    out.BE16(static_cast<uint16_t>(params.size()));
    for (const auto &param : params) {
        out.BE16(strings.Intern(param.first));
        out.BE16(strings.Intern(param.second));
    }
    out.BE16(static_cast<uint16_t>(locals.size()));
    for (const auto &local : locals) {
        out.BE16(strings.Intern(local.first));
        out.BE16(strings.Intern(local.second));
    }
    out.BE16(static_cast<uint16_t>(code.size()));
    for (const FixtureInstr &instruction : code) {
        out.U8(instruction.opcode);
        for (const FixtureValue &arg : instruction.args)
            WriteFixtureValue(out, arg, strings);
    }
}

Bytes BuildPexFixture(const FixtureSpec &spec)
{
    StringTable strings;
    const uint16_t objectNameIdx = strings.Intern(spec.objectName);
    Bytes objectData;
    objectData.BE16(strings.Intern(spec.parentName));
    objectData.BE16(strings.Intern(""));
    objectData.BE32(0);
    objectData.BE16(strings.Intern(spec.stateName));
    objectData.BE16(static_cast<uint16_t>(spec.variables.size()));
    for (const FixtureVar &variable : spec.variables) {
        objectData.BE16(strings.Intern(variable.name));
        objectData.BE16(strings.Intern(variable.type));
        objectData.BE32(0);
        objectData.U8(0); // null initial value
    }
    objectData.BE16(static_cast<uint16_t>(spec.properties.size()));
    for (const FixtureProp &property : spec.properties) {
        objectData.BE16(strings.Intern(property.name));
        objectData.BE16(strings.Intern(property.type));
        objectData.BE16(strings.Intern(""));
        objectData.BE32(0);
        objectData.U8(property.flags);
        if ((property.flags & 0x04u) != 0)
            objectData.BE16(strings.Intern(property.autoVar));
    }
    objectData.BE16(1); // states
    objectData.BE16(strings.Intern(spec.stateName));
    objectData.BE16(1); // functions
    objectData.BE16(strings.Intern(spec.functionName));
    WriteFixtureFunction(objectData, spec.functionReturn, spec.params, spec.locals, spec.code, strings);

    Bytes debugInfo;
    if (spec.withDebugInfo) {
        debugInfo.U8(1);
        debugInfo.BE64(0x1122334455667788ull);
        debugInfo.BE16(1);
        debugInfo.BE16(strings.Intern(spec.objectName));
        debugInfo.BE16(strings.Intern(spec.stateName));
        debugInfo.BE16(strings.Intern(spec.functionName));
        debugInfo.U8(0);
        debugInfo.BE16(static_cast<uint16_t>(spec.code.size()));
        for (size_t i = 0; i < spec.code.size(); ++i)
            debugInfo.BE16(static_cast<uint16_t>(i + 1));
    } else {
        debugInfo.U8(0);
    }

    Bytes out;
    out.BE32(0xFA57C0DEu);
    out.U8(3);
    out.U8(2);
    out.BE16(1); // Skyrim
    out.BE64(0x0102030405060708ull);
    WriteU16String(out, spec.objectName + ".psc");
    WriteU16String(out, "OpenCK");
    WriteU16String(out, "OpenCK-M20");
    out.BE16(static_cast<uint16_t>(strings.entries.size()));
    for (const std::string &entry : strings.entries)
        WriteU16String(out, entry);
    out.Append(debugInfo);
    out.BE16(0); // user flags
    out.BE16(1); // objects
    out.BE16(objectNameIdx);
    out.BE32(static_cast<uint32_t>(objectData.b.size() + 4));
    out.Append(objectData);
    return out;
}

void TestSyntheticPexVm()
{
    FixtureSpec spec;
    spec.variables = {{"::Prop_var", "Int"}};
    spec.properties = {{"Counter", "Int", 0x07, "::Prop_var"}};
    spec.locals = {{"::i", "Int"},       {"::j", "Int"},         {"::k", "Int"},       {"::f", "Float"},
                   {"::s", "String"},    {"::b", "Bool"},        {"::len", "Int"},     {"::idx", "Int"},
                   {"::arr", "Var[]"},   {"::playerRef", "Actor"}, {"::gotStage", "Int"}, {"::stageDone", "Bool"},
                   {"::count", "Int"},   {"::av", "Float"},      {"::avInt", "Int"}};
    auto emit = [&](uint8_t opcode, std::vector<FixtureValue> args) {
        spec.code.push_back(FixtureInstr{opcode, std::move(args)});
        return static_cast<int>(spec.code.size() - 1);
    };
    emit(0x0D, {IdentVal("::i"), IntVal(2)});
    emit(0x0D, {IdentVal("::j"), IntVal(0)});
    const int loopIndex = static_cast<int>(spec.code.size());
    emit(0x01, {IdentVal("::j"), IdentVal("::j"), IdentVal("::i")});
    emit(0x03, {IdentVal("::i"), IdentVal("::i"), IntVal(1)});
    emit(0x12, {IdentVal("::b"), IdentVal("::i"), IntVal(0)});
    const int loopJump = emit(0x15, {IdentVal("::b"), IntVal(0)});
    spec.code[static_cast<size_t>(loopJump)].args[1].intValue = loopIndex - loopJump;

    emit(0x0D, {IdentVal("::f"), FloatVal(1.5f)});
    emit(0x02, {IdentVal("::f"), IdentVal("::f"), FloatVal(2.25f)});
    emit(0x06, {IdentVal("::f"), IdentVal("::f"), FloatVal(2.0f)});
    emit(0x04, {IdentVal("::f"), IdentVal("::f"), FloatVal(0.5f)});
    emit(0x08, {IdentVal("::f"), IdentVal("::f"), FloatVal(2.0f)});
    emit(0x0C, {IdentVal("::f"), IdentVal("::f")});
    emit(0x0E, {IdentVal("::i"), IdentVal("::f")});
    emit(0x0B, {IdentVal("::i"), IdentVal("::i")});
    emit(0x05, {IdentVal("::j"), IdentVal("::j"), IdentVal("::i")});
    emit(0x07, {IdentVal("::i"), IdentVal("::j"), IntVal(3)});
    emit(0x09, {IdentVal("::j"), IdentVal("::j"), IntVal(4)});
    emit(0x01, {IdentVal("::j"), IdentVal("::j"), IdentVal("::i")});
    emit(0x0F, {IdentVal("::b"), IdentVal("::i"), IntVal(3)});
    const int condJump = emit(0x16, {IdentVal("::b"), IntVal(0)});
    emit(0x1B, {IdentVal("::s"), StringVal("value="), IdentVal("::i")});
    const int skipBad = emit(0x14, {IntVal(0)});
    const int badIndex = emit(0x0D, {IdentVal("::s"), StringVal("bad-branch")});
    spec.code[static_cast<size_t>(condJump)].args[1].intValue = badIndex - condJump;
    spec.code[static_cast<size_t>(skipBad)].args[0].intValue = static_cast<int>(spec.code.size()) - skipBad;

    emit(0x1D, {IdentVal("Counter"), NullVal(), IntVal(77)});
    emit(0x1C, {IdentVal("Counter"), NullVal(), IdentVal("::i")});
    emit(0x0D, {IdentVal("::k"), IdentVal("::j")});
    emit(0x1E, {IdentVal("::arr"), IntVal(3)});
    emit(0x0D, {IdentVal("::j"), IntVal(0)});
    emit(0x21, {IdentVal("::arr"), IdentVal("::j"), IntVal(10)});
    emit(0x0D, {IdentVal("::j"), IntVal(1)});
    emit(0x21, {IdentVal("::arr"), IdentVal("::j"), IntVal(20)});
    emit(0x1F, {IdentVal("::len"), IdentVal("::arr")});
    emit(0x0D, {IdentVal("::idx"), IntVal(0)});
    emit(0x20, {IdentVal("::j"), IdentVal("::arr"), IdentVal("::idx")});
    emit(0x22, {IdentVal("::arr"), IdentVal("::idx"), IntVal(20), IntVal(0)});
    emit(0x23, {IdentVal("::arr"), IdentVal("::idx"), IntVal(10), IntVal(-1)});

    emit(0x19, {IdentVal("Debug"), IdentVal("Notification"), IdentVal("::nonevar"), IntVal(1),
                StringVal("hello-pex")});
    emit(0x17, {IdentVal("SetStage"), StringVal("TestQuest"), IdentVal("::nonevar"), IntVal(1), IntVal(25)});
    emit(0x19, {IdentVal("Game"), IdentVal("GetPlayer"), IdentVal("::playerRef"), IntVal(0)});
    emit(0x17, {IdentVal("AddItem"), IdentVal("::playerRef"), IdentVal("::nonevar"), IntVal(3),
                StringVal("TestSword"), IntVal(2), BoolVal(false)});
    emit(0x18, {IdentVal("ShowMessage"), IdentVal("::nonevar"), IntVal(1), StringVal("parent-message")});
    emit(0x19, {IdentVal("Debug"), IdentVal("Trace"), IdentVal("::nonevar"), IntVal(1), StringVal("trace-line")});
    emit(0x17, {IdentVal("GetStage"), StringVal("TestQuest"), IdentVal("::gotStage"), IntVal(0)});
    emit(0x17, {IdentVal("GetStageDone"), StringVal("TestQuest"), IdentVal("::stageDone"), IntVal(1), IntVal(25)});
    emit(0x17, {IdentVal("GetItemCount"), StringVal("TestSword"), IdentVal("::count"), IntVal(0)});
    emit(0x17, {IdentVal("RemoveItem"), IdentVal("::playerRef"), IdentVal("::nonevar"), IntVal(3),
                StringVal("TestSword"), IntVal(1), BoolVal(false)});
    emit(0x17, {IdentVal("ModActorValue"), IdentVal("::playerRef"), IdentVal("::nonevar"), IntVal(2),
                StringVal("Health"), FloatVal(-10.0f)});
    emit(0x17, {IdentVal("GetActorValue"), IdentVal("::playerRef"), IdentVal("::av"), IntVal(1),
                StringVal("Health")});
    emit(0x0E, {IdentVal("::avInt"), IdentVal("::av")});

    auto appendString = [&](const std::string &suffix) {
        emit(0x1B, {IdentVal("::s"), IdentVal("::s"), StringVal(suffix)});
    };
    auto appendIntVar = [&](const std::string &var) {
        emit(0x1B, {IdentVal("::s"), IdentVal("::s"), IdentVal(var)});
    };
    appendString(";j=");
    appendIntVar("::k");
    appendString(";i=");
    appendIntVar("::i");
    appendString(";len=");
    appendIntVar("::len");
    appendString(";idx=");
    appendIntVar("::idx");
    appendString(";arr=");
    appendIntVar("::j");
    appendString(";stage=");
    appendIntVar("::gotStage");
    appendString(";count=");
    appendIntVar("::count");
    appendString(";av=");
    appendIntVar("::avInt");
    emit(0x1A, {IdentVal("::s")});

    const Bytes fixture = BuildPexFixture(spec);
    PexScript parsed;
    std::string error;
    CHECK(PexVm::Parse(fixture.b.data(), fixture.b.size(), parsed, error));
    if (!error.empty())
        std::fprintf(stderr, "M20 fixture parse error: %s\n", error.c_str());
    CHECK(parsed.magic == 0xFA57C0DEu);
    CHECK(parsed.majorVersion == 3 && parsed.minorVersion == 2);
    CHECK(parsed.gameId == 1);
    CHECK(parsed.sourceFileName == "TestObject.psc");
    CHECK(parsed.objects.size() == 1u);
    CHECK(parsed.hasDebugInfo && parsed.debugFunctions.size() == 1u);
    CHECK(parsed.functionCount == 1u);
    CHECK(parsed.instructionCount == spec.code.size());
    CHECK(parsed.unsupportedOpcodeCount == 0u);
    if (!parsed.objects.empty() && !parsed.objects[0].states.empty() &&
        !parsed.objects[0].states[0].functions.empty()) {
        const PexFunction &fn = parsed.objects[0].states[0].functions[0];
        CHECK(fn.name == "Run");
        CHECK(fn.instructions.size() == spec.code.size());
        CHECK(fn.lineNumbers.size() == spec.code.size());
        CHECK(fn.instructions[0].sourceLine == 1);
    }

    std::vector<std::string> messages;
    std::vector<std::string> traces;
    std::vector<std::pair<std::string, int>> stages;
    std::vector<std::pair<std::string, int>> added;
    std::vector<std::pair<std::string, int>> removed;
    std::vector<std::pair<std::string, int>> stageDone;
    std::vector<std::pair<std::string, float>> modValue;
    int currentStage = 0;
    int itemCount = 0;
    PexHost host;
    host.showMessage = [&](const std::string &message) { messages.push_back(message); };
    host.trace = [&](const std::string &trace) { traces.push_back(trace); };
    host.setStage = [&](const std::string &id, int stage) {
        currentStage = stage;
        stages.emplace_back(id, stage);
    };
    host.getStage = [&](const std::string &) { return currentStage; };
    host.getStageDone = [&](const std::string &id, int stage) {
        stageDone.emplace_back(id, stage);
        return currentStage >= stage;
    };
    host.addItem = [&](const std::string &id, int count) {
        itemCount += count;
        added.emplace_back(id, count);
        return true;
    };
    host.removeItem = [&](const std::string &id, int count) {
        itemCount -= count;
        removed.emplace_back(id, count);
        return true;
    };
    host.getItemCount = [&](const std::string &) { return itemCount; };
    host.modActorValue = [&](const std::string &av, float delta) { modValue.emplace_back(av, delta); };
    host.getActorValue = [&](const std::string &) { return 90.0f; };

    PexVm vm;
    CHECK(vm.Load(fixture.b.data(), fixture.b.size(), &error));
    CHECK(vm.Script().objects.size() == 1u);
    const std::string disassembly = vm.Disassemble();
    CHECK(disassembly.find("Object TestObject") != std::string::npos);
    CHECK(disassembly.find("IADD") != std::string::npos);
    CHECK(disassembly.find("CALLMETHOD") != std::string::npos);
    CHECK(disassembly.find("CALLSTATIC") != std::string::npos);
    CHECK(disassembly.find("ARRAY_SETELEMENT") != std::string::npos);
    CHECK(disassembly.find("RETURN") != std::string::npos);

    vm.SetHost(host);
    const PexExecutionResult result = vm.Execute("Run");
    CHECK(result.ok);
    if (!result.ok)
        std::fprintf(stderr, "M20 VM error: %s\n", result.error.c_str());
    CHECK(!result.watchdogTripped);
    CHECK(result.unsupportedOpcodes == 0u);
    CHECK(result.unknownNativeCalls == 0u);
    CHECK(result.instructionsExecuted > spec.code.size());
    CHECK(result.returnValue.type == PexValue::Type::String);
    CHECK(result.returnValue.stringValue == "value=3;j=4;i=77;len=3;idx=0;arr=10;stage=25;count=2;av=90");
    if (result.returnValue.stringValue != "value=3;j=4;i=77;len=3;idx=0;arr=10;stage=25;count=2;av=90")
        std::fprintf(stderr, "M20 VM return: '%s'\n", result.returnValue.stringValue.c_str());
    CHECK(messages.size() == 2u && messages[0] == "hello-pex" && messages[1] == "parent-message");
    CHECK(traces.size() == 1u && traces[0] == "trace-line");
    CHECK(stages.size() == 1u && stages[0].first == "TestQuest" && stages[0].second == 25);
    CHECK(added.size() == 1u && added[0].first == "TestSword" && added[0].second == 2);
    CHECK(removed.size() == 1u && removed[0].first == "TestSword" && removed[0].second == 1);
    CHECK(stageDone.size() == 1u && stageDone[0].first == "TestQuest" && stageDone[0].second == 25);
    CHECK(modValue.size() == 1u && modValue[0].first == "Health");
    CHECK_NEAR(modValue[0].second, -10.0f, 1e-4f);
    CHECK(vm.GetVariable("::Prop_var").type == PexValue::Type::Int);
    CHECK(vm.GetVariable("::Prop_var").intValue == 77);

    // Watchdog: infinite loop must abort cleanly at the instruction limit.
    FixtureSpec spin;
    spin.objectName = "SpinObject";
    spin.functionName = "Spin";
    spin.functionReturn = "None";
    spin.locals = {{"::i", "Int"}};
    spin.code = {
        FixtureInstr{0x0D, {IdentVal("::i"), IntVal(0)}},
        FixtureInstr{0x01, {IdentVal("::i"), IdentVal("::i"), IntVal(1)}},
        FixtureInstr{0x14, {IntVal(-2)}},
    };
    spin.withDebugInfo = false;
    const Bytes spinBytes = BuildPexFixture(spin);
    PexVm spinVm;
    CHECK(spinVm.Load(spinBytes.b.data(), spinBytes.b.size(), &error));
    spinVm.SetInstructionLimit(150);
    const PexExecutionResult spinResult = spinVm.Execute("Spin");
    CHECK(!spinResult.ok);
    CHECK(spinResult.watchdogTripped);
    CHECK(spinResult.instructionsExecuted == 150u);
    CHECK(spinResult.error.find("instruction limit") != std::string::npos);

    // Malformed header / truncation / trailing-data rejection.
    {
        Bytes badMagic = fixture;
        badMagic.b[0] ^= 0xffu;
        PexScript bad;
        error.clear();
        CHECK(!PexVm::Parse(badMagic.b.data(), badMagic.b.size(), bad, error));
        CHECK(error.find("magic") != std::string::npos);
    }
    {
        Bytes truncated = fixture;
        truncated.b.resize(fixture.b.size() / 2u);
        PexScript bad;
        error.clear();
        CHECK(!PexVm::Parse(truncated.b.data(), truncated.b.size(), bad, error));
        CHECK(!error.empty());
    }
    {
        Bytes shortHeader = fixture;
        shortHeader.b.resize(12u);
        PexScript bad;
        error.clear();
        CHECK(!PexVm::Parse(shortHeader.b.data(), shortHeader.b.size(), bad, error));
        CHECK(!error.empty());
    }
    {
        Bytes badVersion = fixture;
        badVersion.b[4] = 2;
        PexScript bad;
        error.clear();
        CHECK(!PexVm::Parse(badVersion.b.data(), badVersion.b.size(), bad, error));
        CHECK(error.find("version") != std::string::npos);
    }
    {
        Bytes trailing = fixture;
        trailing.U8(0);
        PexScript bad;
        error.clear();
        CHECK(!PexVm::Parse(trailing.b.data(), trailing.b.size(), bad, error));
        CHECK(error.find("trailing") != std::string::npos);
    }

    std::printf("M20 synthetic PEX: parsed=1 functions=%llu instructions=%llu vmRun=ok return='%s' "
                "ops=(arith/branch/strcat/prop/call/array/return)=ok watchdog=abort@150 malformed=rejected\n",
                static_cast<unsigned long long>(parsed.functionCount),
                static_cast<unsigned long long>(parsed.instructionCount), result.returnValue.stringValue.c_str());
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
    return {};
#else
    const char *value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

std::filesystem::path FindSunforgeGame()
{
    std::error_code ec;
    const std::filesystem::path fixed = std::filesystem::u8path("C:\\Users\\max\\Projects\\SunforgeTestGame\\game.json");
    if (std::filesystem::is_regular_file(fixed, ec))
        return fixed;
    const std::string env = EnvString("OPENCK_TEST_SUNFORGE_GAME");
    if (!env.empty()) {
        const std::filesystem::path p = std::filesystem::u8path(env);
        if (std::filesystem::is_regular_file(p, ec))
            return p;
    }
    return {};
}

void TestSunforgePex(const std::filesystem::path &gameJson)
{
    const std::filesystem::path path = gameJson.empty() ? FindSunforgeGame() : gameJson;
    if (path.empty()) {
        std::printf("M20 Sunforge PEX: skipped (game.json not found)\n");
        return;
    }
    PhysicsWorld::InitializeJolt();
    {
        GameSession session;
        std::string error;
        const bool initialized = session.Initialize(path.u8string(), &error);
        CHECK(initialized);
        if (!initialized) {
            std::fprintf(stderr, "M20 Sunforge GameSession init error: %s\n", error.c_str());
        } else {
            const std::filesystem::path scriptsDir = path.parent_path() / "Data" / "Scripts";
            const bool briefingExists = std::filesystem::is_regular_file(scriptsDir / "TIF__Starter_InfoBriefing.pex");
            const bool turnInExists = std::filesystem::is_regular_file(scriptsDir / "TIF__Starter_InfoTurnIn.pex");
            if (!briefingExists || !turnInExists) {
                std::printf("M20 Sunforge PEX: skipped (Data/Scripts/*.pex not present)\n");
            } else {
                PexScript script;
                error.clear();
                const bool loaded = session.LoadPexScript("TIF__Starter_InfoBriefing", script, &error);
                CHECK(loaded);
                if (!loaded)
                    std::fprintf(stderr, "M20 Sunforge LoadPexScript error: %s\n", error.c_str());
                CHECK(script.objects.size() == 1u);
                if (!script.objects.empty()) {
                    CHECK(script.objects[0].name == "TIF__Starter_InfoBriefing");
                    CHECK(script.objects[0].FindFunction("Fragment_0") != nullptr);
                }
                PexExecutionResult briefingResult;
                const bool briefingOk =
                    session.ExecutePexScript("TIF__Starter_InfoBriefing", "Fragment_0", {}, &briefingResult);
                CHECK(briefingOk);
                if (!briefingOk)
                    std::fprintf(stderr, "M20 Sunforge briefing error: %s\n", briefingResult.error.c_str());
                CHECK(briefingResult.unknownNativeCalls == 0u);
                CHECK(briefingResult.unsupportedOpcodes == 0u);
                CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 10);
                CHECK(session.ItemCount("Starter_SunsteelBlade") == 1);

                PexExecutionResult turnInResult;
                const bool turnInOk =
                    session.ExecutePexScript("TIF__Starter_InfoTurnIn", "Fragment_0", {}, &turnInResult);
                CHECK(turnInOk);
                if (!turnInOk)
                    std::fprintf(stderr, "M20 Sunforge turn-in error: %s\n", turnInResult.error.c_str());
                CHECK(turnInResult.unknownNativeCalls == 0u);
                CHECK(session.GetQuestStage("Starter_SunforgeTrial") == 30);
                bool victoryNotification = false;
                for (const std::string &note : session.Notifications()) {
                    if (note == "Victory! The Sunforge stands secure.")
                        victoryNotification = true;
                }
                CHECK(victoryNotification);

                error.clear();
                PexScript missing;
                CHECK(!session.LoadPexScript("NoSuchSunforgeScript", missing, &error));
                CHECK(!error.empty());

                const double ws = WorkingSetMb();
                CHECK(ws > 0.0);
                std::printf("M20 Sunforge PEX: game='%s' scripts=2 briefing_stage=10 item='Starter_SunsteelBlade'x%d "
                            "turnin_stage=%d notification=ok unknown_natives=%llu working_set_mb=%.1f\n",
                            path.filename().u8string().c_str(), session.ItemCount("Starter_SunsteelBlade"),
                            session.GetQuestStage("Starter_SunforgeTrial"),
                            static_cast<unsigned long long>(briefingResult.unknownNativeCalls + turnInResult.unknownNativeCalls),
                            ws);
            }
        }
    }
    PhysicsWorld::ShutdownJolt();
}

std::filesystem::path FindSkyrimMiscBsa()
{
    std::error_code ec;
    const std::string env = EnvString("OPENCK_TEST_SKYRIM_ESM");
    if (!env.empty()) {
        const std::filesystem::path esm = std::filesystem::u8path(env);
        const std::filesystem::path bsa = esm.parent_path() / "Skyrim - Misc.bsa";
        if (std::filesystem::is_regular_file(bsa, ec))
            return bsa;
    }
    const std::filesystem::path fixed =
        std::filesystem::u8path("C:\\XboxGames\\The Elder Scrolls V- Skyrim Special Edition (PC)\\Content\\Data\\Skyrim - Misc.bsa");
    if (std::filesystem::is_regular_file(fixed, ec))
        return fixed;
    return {};
}

void TestLiveSkyrimPex()
{
    const std::filesystem::path bsaPath = FindSkyrimMiscBsa();
    if (bsaPath.empty()) {
        std::printf("Skyrim M20 PEX smoke: skipped (Skyrim - Misc.bsa not found)\n");
        return;
    }
    BsaReader archive;
    std::string error;
    const bool loaded = archive.LoadFile(bsaPath.u8string(), &error);
    CHECK(loaded);
    if (!loaded) {
        std::fprintf(stderr, "Skyrim M20 BSA load error: %s\n", error.c_str());
        return;
    }
    CHECK(archive.IsFileBacked());
    size_t pexEntries = 0;
    size_t parsed = 0;
    size_t failed = 0;
    uint64_t functions = 0;
    uint64_t instructions = 0;
    uint64_t unsupported = 0;
    std::map<uint8_t, uint64_t> opcodeCounts;
    for (const BsaReader::Entry &entry : archive.Entries()) {
        if (entry.normalized.size() < 4 || entry.normalized.substr(entry.normalized.size() - 4) != ".pex")
            continue;
        ++pexEntries;
        std::vector<uint8_t> bytes;
        std::string extractError;
        if (!archive.Extract(entry.name, bytes, &extractError)) {
            ++failed;
            if (failed <= 3)
                std::fprintf(stderr, "M20 Skyrim extract error %s: %s\n", entry.name.c_str(), extractError.c_str());
            continue;
        }
        PexScript script;
        if (!PexVm::Parse(bytes.data(), bytes.size(), script, error)) {
            ++failed;
            if (failed <= 3)
                std::fprintf(stderr, "M20 Skyrim parse error %s: %s\n", entry.name.c_str(), error.c_str());
            continue;
        }
        ++parsed;
        functions += script.functionCount;
        instructions += script.instructionCount;
        unsupported += script.unsupportedOpcodeCount;
        for (const auto &kv : script.opcodeCounts)
            opcodeCounts[kv.first] += kv.second;
    }
    CHECK(pexEntries > 1000u);
    CHECK(parsed == pexEntries);
    CHECK(failed == 0u);
    CHECK(unsupported == 0u);
    CHECK(functions > 10000u);
    CHECK(instructions > 100000u);
    const double ws = WorkingSetMb();
    CHECK(ws > 0.0);
    std::printf("Skyrim M20 PEX smoke: archive='%s' file_backed=1 pex_entries=%zu parsed=%zu failed=%zu "
                "functions=%llu instructions=%llu unsupported_opcodes=%llu distinct_opcodes=%zu "
                "working_set_mb=%.1f\n",
                bsaPath.filename().u8string().c_str(), pexEntries, parsed, failed,
                static_cast<unsigned long long>(functions), static_cast<unsigned long long>(instructions),
                static_cast<unsigned long long>(unsupported), opcodeCounts.size(), ws);
}

} // namespace

int main()
{
    TestSyntheticPexVm();
    TestSunforgePex({});
    TestLiveSkyrimPex();
    if (g_failures != 0) {
        std::printf("FAIL: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", g_checks);
    return 0;
}
