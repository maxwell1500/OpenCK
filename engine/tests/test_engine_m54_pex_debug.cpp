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

    // 5. Execute remaining opcodes: IS (0x24), STRUCT_CREATE (0x25), STRUCT_GET (0x26),
    //    STRUCT_SET (0x27), ARRAY_FINDSTRUCT (0x28), ARRAY_RFINDSTRUCT (0x29),
    //    LOCKGUARDS (0x2F), UNLOCKGUARDS (0x30), TRYLOCKGUARDS (0x31).
    {
        auto makeStr = [](const std::string &s) {
            openck::PexValue v;
            v.type = openck::PexValue::Type::String;
            v.stringValue = s;
            return v;
        };
        auto makeIns = [](uint8_t op, std::initializer_list<openck::PexValue> args) {
            openck::PexInstruction ins;
            ins.opcode = op;
            ins.args.assign(args.begin(), args.end());
            return ins;
        };
        openck::PexScript s;
        s.magic = 0xFA57C0DEu;
        s.majorVersion = 3;
        s.minorVersion = 9;
        openck::PexObject obj;
        obj.name = "OpTest";
        openck::PexStructInfo itemStruct;
        itemStruct.name = "ItemData";
        openck::PexStructMember mId;
        mId.name = "id";
        mId.typeName = "Int";
        mId.initialValue = MakeInt(0);
        itemStruct.members.push_back(mId);
        obj.structs.push_back(itemStruct);

        openck::PexState st;
        openck::PexFunction fn;
        fn.name = "RunAll";
        fn.returnType = "Int";
        fn.locals = {{"s0", "ItemData"}, {"s1", "ItemData"}, {"arr", "ItemData[]"},
                     {"got", "Int"}, {"isOk", "Bool"}, {"idxF", "Int"}, {"idxR", "Int"},
                     {"try1", "Bool"}, {"try2", "Bool"}, {"try3", "Bool"}};
        fn.instructions = {
            makeIns(0x25, {MakeIdent("s0")}),
            makeIns(0x27, {MakeIdent("s0"), MakeIdent("id"), MakeInt(42)}),
            makeIns(0x26, {MakeIdent("got"), MakeIdent("s0"), MakeIdent("id")}),
            makeIns(0x24, {MakeIdent("isOk"), MakeIdent("s0"), MakeIdent("ItemData")}),
            makeIns(0x25, {MakeIdent("s1")}),
            makeIns(0x27, {MakeIdent("s1"), MakeIdent("id"), MakeInt(42)}),
            makeIns(0x1E, {MakeIdent("arr"), MakeInt(2)}),
            makeIns(0x21, {MakeIdent("arr"), MakeInt(0), MakeIdent("s0")}),
            makeIns(0x21, {MakeIdent("arr"), MakeInt(1), MakeIdent("s1")}),
            makeIns(0x28, {MakeIdent("arr"), MakeIdent("idxF"), MakeIdent("id"), MakeInt(42), MakeInt(0)}),
            makeIns(0x29, {MakeIdent("arr"), MakeIdent("idxR"), MakeIdent("id"), MakeInt(42), MakeInt(-1)}),
            makeIns(0x2F, {MakeInt(1), makeStr("gA")}),
            makeIns(0x31, {MakeIdent("try1"), MakeInt(1), makeStr("gA")}), // already locked -> false
            makeIns(0x30, {MakeInt(1), makeStr("gA")}),
            makeIns(0x31, {MakeIdent("try2"), MakeInt(1), makeStr("gA")}), // unlocked -> true
            makeIns(0x31, {MakeIdent("try3"), MakeInt(1), makeStr("gB")}), // distinct -> true
            makeIns(0x1A, {MakeIdent("got")}),
        };
        st.functions.push_back(std::move(fn));
        obj.states.push_back(std::move(st));
        s.objects.push_back(std::move(obj));

        openck::PexVm opVm;
        std::string loadErr;
        CHECK(opVm.LoadScript(std::move(s), &loadErr));
        const openck::PexExecutionResult opRes = opVm.Execute("RunAll");
        CHECK(opRes.ok);
        CHECK(opRes.unsupportedOpcodes == 0u);
        CHECK(opRes.returnValue.type == openck::PexValue::Type::Int && opRes.returnValue.intValue == 42);

        // Starfield PEX 3.12: 0x2F ARRAY_GETALLMATCHINGSTRUCTS + 0x30/0x31/0x32 guards.
        openck::PexScript s12;
        s12.magic = 0xFA57C0DEu;
        s12.majorVersion = 3;
        s12.minorVersion = 12;
        openck::PexObject o12;
        o12.name = "SfOpTest";
        o12.guards = {"gA", "gB"};
        openck::PexState st12;
        openck::PexFunction fn12;
        fn12.name = "Run312";
        fn12.returnType = "Int";
        fn12.locals = {{"s0", "Item"}, {"s1", "Item"}, {"arr", "Item[]"}, {"matched", "Item[]"},
                       {"cnt", "Int"}, {"t1", "Bool"}, {"t2", "Bool"}};
        fn12.instructions = {
            makeIns(0x25, {MakeIdent("s0")}),
            makeIns(0x27, {MakeIdent("s0"), MakeIdent("id"), MakeInt(7)}),
            makeIns(0x25, {MakeIdent("s1")}),
            makeIns(0x27, {MakeIdent("s1"), MakeIdent("id"), MakeInt(7)}),
            makeIns(0x1E, {MakeIdent("arr"), MakeInt(2)}),
            makeIns(0x21, {MakeIdent("arr"), MakeInt(0), MakeIdent("s0")}),
            makeIns(0x21, {MakeIdent("arr"), MakeInt(1), MakeIdent("s1")}),
            makeIns(0x2F, {MakeIdent("matched"), MakeIdent("arr"), MakeIdent("id"), MakeInt(7), MakeInt(0), MakeInt(-1)}),
            makeIns(0x1F, {MakeIdent("cnt"), MakeIdent("matched")}),
            makeIns(0x30, {MakeInt(1), makeStr("gA")}),
            makeIns(0x32, {MakeIdent("t1"), MakeInt(1), makeStr("gA")}),
            makeIns(0x31, {MakeInt(1), makeStr("gA")}),
            makeIns(0x32, {MakeIdent("t2"), MakeInt(1), makeStr("gA")}),
            makeIns(0x1A, {MakeIdent("cnt")}),
        };
        st12.functions.push_back(std::move(fn12));
        o12.states.push_back(std::move(st12));
        s12.objects.push_back(std::move(o12));
        openck::PexVm vm12;
        CHECK(vm12.LoadScript(std::move(s12), &loadErr));
        const openck::PexExecutionResult r12 = vm12.Execute("Run312");
        CHECK(r12.ok && r12.unsupportedOpcodes == 0u &&
              r12.returnValue.type == openck::PexValue::Type::Int && r12.returnValue.intValue == 2);
        std::printf("M54 PexVm struct/is/guard opcodes (3.9 + 3.12): ok\n");
    }

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d / %d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
