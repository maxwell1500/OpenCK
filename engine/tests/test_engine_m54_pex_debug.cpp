// OpenCK v4.2 M54: Zero-Qt PexVm live debugger tests (breakpoints, locals, stepping, stop).
#include "PexVm.hpp"

#include <cstdio>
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

openck::PexValue MakeIdent(const std::string &name)
{
    openck::PexValue v;
    v.type = openck::PexValue::Type::Ident;
    v.stringValue = name;
    return v;
}

openck::PexValue MakeInt(int32_t value)
{
    openck::PexValue v;
    v.type = openck::PexValue::Type::Int;
    v.intValue = value;
    return v;
}

openck::PexScript BuildDebugTestScript()
{
    openck::PexScript script;
    script.magic = 0xFA57C0DEu;
    script.majorVersion = 3;
    script.minorVersion = 2;
    script.sourceFileName = "M54DebugTest.psc";

    openck::PexObject obj;
    obj.name = "M54DebugTest";

    openck::PexState emptyState;
    openck::PexFunction fn;
    fn.name = "Fragment_0";
    fn.returnType = "None";
    fn.locals = {{"x", "Int"}, {"y", "Int"}};

    // line 10: x = 7   (ASSIGN = 0x0D)
    openck::PexInstruction i0;
    i0.opcode = 0x0D;
    i0.sourceLine = 10;
    i0.args = {MakeIdent("x"), MakeInt(7)};
    fn.instructions.push_back(i0);

    // line 11: y = x + 5   (IADD = 0x01)
    openck::PexInstruction i1;
    i1.opcode = 0x01;
    i1.sourceLine = 11;
    i1.args = {MakeIdent("y"), MakeIdent("x"), MakeInt(5)};
    fn.instructions.push_back(i1);

    // line 12: return y   (RETURN = 0x1A)
    openck::PexInstruction i2;
    i2.opcode = 0x1A;
    i2.sourceLine = 12;
    i2.args = {MakeIdent("y")};
    fn.instructions.push_back(i2);

    emptyState.functions.push_back(std::move(fn));
    obj.states.push_back(std::move(emptyState));
    script.objects.push_back(std::move(obj));
    return script;
}

} // namespace

int main()
{
    openck::PexVm vm;
    std::string error;
    CHECK(vm.LoadScript(BuildDebugTestScript(), &error));

    // 1. Breakpoint management.
    vm.AddBreakpoint("M54DebugTest", 11);
    CHECK(vm.HasBreakpoint("m54debugtest", 11));
    CHECK(!vm.HasBreakpoint("M54DebugTest", 12));

    // 2. Hit breakpoint on line 11, inspect live locals, step into line 12, then continue.
    std::vector<uint32_t> hitLines;
    std::string xAtLine11;
    std::string yAtLine12;
    vm.SetDebugCallback([&](const openck::PexDebugFrame &frame) {
        hitLines.push_back(frame.sourceLine);
        if (frame.sourceLine == 11) {
            auto it = frame.locals.find("x");
            if (it != frame.locals.end())
                xAtLine11 = it->second;
            return openck::PexDebugAction::Step;
        }
        if (frame.sourceLine == 12) {
            auto it = frame.locals.find("y");
            if (it != frame.locals.end())
                yAtLine12 = it->second;
            return openck::PexDebugAction::Continue;
        }
        return openck::PexDebugAction::Continue;
    });

    const openck::PexExecutionResult res = vm.Execute("Fragment_0");
    CHECK(res.ok);
    CHECK(!res.stoppedByDebugger);
    CHECK(hitLines.size() == 2);
    CHECK(hitLines[0] == 11u);
    CHECK(hitLines[1] == 12u);
    CHECK(xAtLine11 == "7");
    CHECK(yAtLine12 == "12");
    CHECK(res.returnValue.type == openck::PexValue::Type::Int);
    CHECK(res.returnValue.intValue == 12);

    // 3. Stop action aborts execution cleanly.
    vm.SetDebugCallback([](const openck::PexDebugFrame &) { return openck::PexDebugAction::Stop; });
    const openck::PexExecutionResult stopped = vm.Execute("Fragment_0");
    CHECK(stopped.stoppedByDebugger);
    CHECK(!stopped.ok);

    // 4. Remove / Clear breakpoints.
    vm.RemoveBreakpoint("M54DebugTest", 11);
    CHECK(!vm.HasBreakpoint("M54DebugTest", 11));
    vm.AddBreakpoint("M54DebugTest.psc", 10);
    vm.ClearBreakpoints();
    CHECK(!vm.HasBreakpoint("M54DebugTest.psc", 10));

    std::printf("M54 PexVm live debug: bp_hit=11 step=12 locals=(x=%s,y=%s) stop=ok\n",
                xAtLine11.c_str(), yAtLine12.c_str());

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d / %d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
