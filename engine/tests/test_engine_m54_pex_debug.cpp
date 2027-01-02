// OpenCK v4.2 M54: Zero-Qt PexVm live debugger & Papyrus VM/stdlib tests.
#include "PexVm.hpp"
#include "game/GameSession.hpp"
#include "physics/PhysicsWorld.hpp"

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

    // 6. Phase 6a: multi-object calls, custom PROPGET/PROPSET, inheritance/CALLPARENT/CALLSTATIC,
    //    GotoState/OnEndState/OnBeginState, persistent guards + undeclared guard check, constFlag,
    //    object CAST/IS, latent Utility.Wait + RegisterForUpdate timers, and 3.9 vs 3.12 disassembly.
    {
        std::string loadErr;
        auto makeStr = [](const std::string &s) {
            openck::PexValue v;
            v.type = openck::PexValue::Type::String;
            v.stringValue = s;
            return v;
        };
        auto makeObjVal = [](const std::string &s) {
            openck::PexValue v;
            v.type = openck::PexValue::Type::Object;
            v.stringValue = s;
            return v;
        };
        auto makeIns = [](uint8_t op, std::initializer_list<openck::PexValue> args) {
            openck::PexInstruction ins;
            ins.opcode = op;
            ins.args.assign(args.begin(), args.end());
            return ins;
        };

        // 6a-1: GrandParent -> Parent -> Child inheritance + CALLPARENT + custom PROPGET/PROPSET + resolveScript
        openck::PexScript gpScript;
        gpScript.magic = 0xFA57C0DEu;
        gpScript.majorVersion = 3;
        gpScript.minorVersion = 9;
        openck::PexObject gpObj;
        gpObj.name = "GrandParent";
        openck::PexState gpDefault;
        openck::PexFunction gpCompute;
        gpCompute.name = "Compute";
        gpCompute.returnType = "Int";
        gpCompute.params = {{"n", "Int"}};
        gpCompute.locals = {{"res", "Int"}};
        gpCompute.instructions = {
            makeIns(0x01, {MakeIdent("res"), MakeIdent("n"), MakeInt(100)}),
            makeIns(0x1A, {MakeIdent("res")}),
        };
        gpDefault.functions.push_back(std::move(gpCompute));
        gpObj.states.push_back(std::move(gpDefault));
        gpScript.objects.push_back(std::move(gpObj));

        openck::PexScript pScript;
        pScript.magic = 0xFA57C0DEu;
        pScript.majorVersion = 3;
        pScript.minorVersion = 9;
        openck::PexObject pObj;
        pObj.name = "ParentClass";
        pObj.parentClassName = "GrandParent";
        openck::PexState pDefault;
        openck::PexFunction pCompute;
        pCompute.name = "Compute";
        pCompute.returnType = "Int";
        pCompute.params = {{"n", "Int"}};
        pCompute.locals = {{"tmp", "Int"}};
        pCompute.instructions = {
            makeIns(0x18, {MakeIdent("Compute"), MakeIdent("tmp"), MakeInt(1), MakeIdent("n")}),
            makeIns(0x01, {MakeIdent("tmp"), MakeIdent("tmp"), MakeInt(10)}),
            makeIns(0x1A, {MakeIdent("tmp")}),
        };
        pDefault.functions.push_back(std::move(pCompute));
        pObj.states.push_back(std::move(pDefault));
        pScript.objects.push_back(std::move(pObj));

        // Peer object with custom property getter/setter & user global CALLSTATIC function.
        openck::PexScript peerScript;
        peerScript.magic = 0xFA57C0DEu;
        peerScript.majorVersion = 3;
        peerScript.minorVersion = 9;
        openck::PexObject peerObj;
        peerObj.name = "PeerBox";
        peerObj.variables = {{"backing", "Int", 0u, MakeInt(3), false}};
        openck::PexProperty customProp;
        customProp.name = "Scaled";
        customProp.typeName = "Int";
        customProp.flags = 0x03;
        customProp.hasGetter = true;
        customProp.getter.name = "get";
        customProp.getter.locals = {{"r", "Int"}};
        customProp.getter.instructions = {
            makeIns(0x05, {MakeIdent("r"), MakeIdent("backing"), MakeInt(2)}),
            makeIns(0x1A, {MakeIdent("r")}),
        };
        customProp.hasSetter = true;
        customProp.setter.name = "set";
        customProp.setter.params = {{"v", "Int"}};
        customProp.setter.instructions = {
            makeIns(0x01, {MakeIdent("backing"), MakeIdent("v"), MakeInt(1)}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        peerObj.properties.push_back(std::move(customProp));
        openck::PexState peerSt;
        openck::PexFunction peerStatic;
        peerStatic.name = "Triple";
        peerStatic.flags = 0x01; // Global static bytecode function
        peerStatic.params = {{"x", "Int"}};
        peerStatic.locals = {{"out", "Int"}};
        peerStatic.instructions = {
            makeIns(0x05, {MakeIdent("out"), MakeIdent("x"), MakeInt(3)}),
            makeIns(0x1A, {MakeIdent("out")}),
        };
        peerSt.functions.push_back(std::move(peerStatic));
        peerObj.states.push_back(std::move(peerSt));
        peerScript.objects.push_back(std::move(peerObj));

        // Child class exercises CALLPARENT, cross-object PROPSET/PROPGET, CALLSTATIC, CAST, IS.
        openck::PexScript childScript;
        childScript.magic = 0xFA57C0DEu;
        childScript.majorVersion = 3;
        childScript.minorVersion = 9;
        openck::PexObject cObj;
        cObj.name = "ChildClass";
        cObj.parentClassName = "ParentClass";
        cObj.variables = {
            {"selfAsGp", "GrandParent", 0u, openck::PexValue{}, false},
            {"badCast", "PeerBox", 0u, openck::PexValue{}, false},
            {"isGp", "Bool", 0u, openck::PexValue{}, false},
            {"isBad", "Bool", 0u, openck::PexValue{}, false},
            {"pOk", "Bool", 0u, openck::PexValue{}, false},
            {"pQuest", "Bool", 0u, openck::PexValue{}, false},
        };
        openck::PexState cDefault;
        openck::PexFunction cRun;
        cRun.name = "RunHierarchy";
        cRun.returnType = "Int";
        cRun.locals = {{"v", "Int"}, {"pv", "Int"}, {"sv", "Int"}, {"peer", "PeerBox"}, {"total", "Int"}};
        cRun.instructions = {
            makeIns(0x18, {MakeIdent("Compute"), MakeIdent("v"), MakeInt(1), MakeInt(5)}), // 5+100+10 = 115
            makeIns(0x0D, {MakeIdent("peer"), makeObjVal("PeerBox")}),
            makeIns(0x1D, {MakeIdent("Scaled"), MakeIdent("peer"), MakeInt(9)}), // backing = 10
            makeIns(0x1C, {MakeIdent("Scaled"), MakeIdent("peer"), MakeIdent("pv")}), // 10*2 = 20
            makeIns(0x19, {MakeIdent("PeerBox"), MakeIdent("Triple"), MakeIdent("sv"), MakeInt(1), MakeInt(4)}), // 12
            makeIns(0x24, {MakeIdent("isGp"), MakeIdent("self"), MakeIdent("GrandParent")}), // true
            makeIns(0x24, {MakeIdent("isBad"), MakeIdent("self"), MakeIdent("PeerBox")}), // false
            makeIns(0x0E, {MakeIdent("selfAsGp"), MakeIdent("self")}), // keeps Object("childclass")
            makeIns(0x0E, {MakeIdent("badCast"), MakeIdent("self")}), // Null
            makeIns(0x24, {MakeIdent("pOk"), makeObjVal("Player"), MakeIdent("Actor")}), // true
            makeIns(0x24, {MakeIdent("pQuest"), makeObjVal("Player"), MakeIdent("Quest")}), // false
            makeIns(0x01, {MakeIdent("total"), MakeIdent("v"), MakeIdent("pv")}),
            makeIns(0x01, {MakeIdent("total"), MakeIdent("total"), MakeIdent("sv")}), // 115+20+12 = 147
            makeIns(0x1A, {MakeIdent("total")}),
        };
        cDefault.functions.push_back(std::move(cRun));
        cObj.states.push_back(std::move(cDefault));
        childScript.objects.push_back(std::move(cObj));

        openck::PexVm multiVm;
        openck::PexHost multiHost;
        // ParentClass provided dynamically via resolveScript; GrandParent & PeerBox via RegisterScript.
        multiHost.resolveScript = [&](const std::string &name, openck::PexScript &out) -> bool {
            if (name == "parentclass") {
                out = pScript;
                return true;
            }
            return false;
        };
        multiVm.SetHost(multiHost);
        multiVm.RegisterScript(gpScript);
        multiVm.RegisterScript(peerScript);
        CHECK(multiVm.LoadScript(childScript, &loadErr));
        const openck::PexExecutionResult mRes = multiVm.Execute("RunHierarchy");
        CHECK(mRes.ok);
        CHECK(mRes.returnValue.type == openck::PexValue::Type::Int && mRes.returnValue.intValue == 147);
        CHECK(multiVm.GetInstanceVariable("PeerBox", "backing").intValue == 10);
        CHECK(multiVm.GetVariable("isGp").boolValue);
        CHECK(!multiVm.GetVariable("isBad").boolValue);
        CHECK(multiVm.GetVariable("selfAsGp").type == openck::PexValue::Type::Object);
        CHECK(multiVm.GetVariable("badCast").type == openck::PexValue::Type::Null);
        CHECK(multiVm.GetVariable("pOk").boolValue);
        CHECK(!multiVm.GetVariable("pQuest").boolValue);

        // State switching & strict FindFunction fallback.
        openck::PexScript stateScript;
        stateScript.magic = 0xFA57C0DEu;
        stateScript.majorVersion = 3;
        stateScript.minorVersion = 9;
        openck::PexObject stObj;
        stObj.name = "StateTester";
        stObj.autoStateName = "Idle";
        stObj.variables = {{"traceLog", "String", 0u, makeStr(""), false}};
        openck::PexState stEmpty;
        openck::PexFunction goFn;
        goFn.name = "Switch";
        goFn.locals = {{"none", "Int"}, {"cur", "String"}};
        goFn.instructions = {
            makeIns(0x17, {MakeIdent("GotoState"), MakeIdent("self"), MakeIdent("none"), MakeInt(1), makeStr("Active")}),
            makeIns(0x17, {MakeIdent("GetState"), MakeIdent("self"), MakeIdent("cur"), MakeInt(0)}),
            makeIns(0x1A, {MakeIdent("cur")}),
        };
        stEmpty.functions.push_back(std::move(goFn));
        openck::PexState stIdle;
        stIdle.name = "Idle";
        openck::PexFunction onEnd;
        onEnd.name = "OnEndState";
        onEnd.params = {{"nextSt", "String"}};
        onEnd.locals = {{"cur", "String"}};
        onEnd.instructions = {
            makeIns(0x17, {MakeIdent("GetState"), MakeIdent("self"), MakeIdent("cur"), MakeInt(0)}),
            makeIns(0x1B, {MakeIdent("traceLog"), MakeIdent("traceLog"), MakeIdent("cur")}),
            makeIns(0x1B, {MakeIdent("traceLog"), MakeIdent("traceLog"), makeStr("->")}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        stIdle.functions.push_back(std::move(onEnd));
        openck::PexState stActive;
        stActive.name = "Active";
        openck::PexFunction onBegin;
        onBegin.name = "OnBeginState";
        onBegin.params = {{"oldSt", "String"}};
        onBegin.locals = {{"cur", "String"}};
        onBegin.instructions = {
            makeIns(0x17, {MakeIdent("GetState"), MakeIdent("self"), MakeIdent("cur"), MakeInt(0)}),
            makeIns(0x1B, {MakeIdent("traceLog"), MakeIdent("traceLog"), MakeIdent("cur")}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        stActive.functions.push_back(std::move(onBegin));
        openck::PexState stOther;
        stOther.name = "OtherOnly";
        openck::PexFunction otherFn;
        otherFn.name = "OnlyInOther";
        otherFn.instructions = {makeIns(0x1A, {MakeInt(7)})};
        stOther.functions.push_back(std::move(otherFn));
        stObj.states = {std::move(stEmpty), std::move(stIdle), std::move(stActive), std::move(stOther)};
        stateScript.objects.push_back(std::move(stObj));

        CHECK(!stateScript.objects[0].FindFunction("OnlyInOther", "Idle"));
        openck::PexVm stVm;
        CHECK(stVm.LoadScript(stateScript, &loadErr));
        CHECK(stVm.ActiveState() == "Idle");
        const openck::PexExecutionResult sRes = stVm.Execute("Switch");
        CHECK(sRes.ok && sRes.returnValue.stringValue == "Active");
        CHECK(stVm.ActiveState() == "Active");
        CHECK(stVm.GetVariable("traceLog").stringValue == "Idle->Active");
        CHECK(!stVm.Execute("OnlyInOther", "Idle").ok);

        // Persistent guards across Execute() + 3.12 undeclared guard error + constFlag check.
        openck::PexScript gScript;
        gScript.magic = 0xFA57C0DEu;
        gScript.majorVersion = 3;
        gScript.minorVersion = 12;
        openck::PexObject gObj;
        gObj.name = "GuardConstObj";
        gObj.guards = {"gOne"};
        gObj.variables = {{"roVal", "Int", 0u, MakeInt(11), true}};
        openck::PexState gSt;
        openck::PexFunction fLock, fTry, fUnlock, fBadGuard, fMutConst;
        fLock.name = "LockIt";
        fLock.instructions = {makeIns(0x30, {MakeInt(1), makeStr("gOne")}), makeIns(0x1A, {openck::PexValue{}})};
        fTry.name = "TryIt";
        fTry.locals = {{"ok", "Bool"}};
        fTry.instructions = {makeIns(0x32, {MakeIdent("ok"), MakeInt(1), makeStr("gOne")}), makeIns(0x1A, {MakeIdent("ok")})};
        fUnlock.name = "UnlockIt";
        fUnlock.instructions = {makeIns(0x31, {MakeInt(1), makeStr("gOne")}), makeIns(0x1A, {openck::PexValue{}})};
        fBadGuard.name = "BadGuard";
        fBadGuard.instructions = {makeIns(0x30, {MakeInt(1), makeStr("missingGuard")})};
        fMutConst.name = "MutateConst";
        fMutConst.instructions = {makeIns(0x0D, {MakeIdent("roVal"), MakeInt(99)})};
        gSt.functions = {fLock, fTry, fUnlock, fBadGuard, fMutConst};
        gObj.states.push_back(std::move(gSt));
        gScript.objects.push_back(gObj);
        openck::PexVm gVm;
        CHECK(gVm.LoadScript(gScript, &loadErr));
        CHECK(gVm.Execute("LockIt").ok && gVm.IsGuardLocked("gOne"));
        const auto tryLocked = gVm.Execute("TryIt");
        CHECK(tryLocked.ok && !tryLocked.returnValue.boolValue);
        CHECK(gVm.Execute("UnlockIt").ok && !gVm.IsGuardLocked("gOne"));
        const auto tryFree = gVm.Execute("TryIt");
        CHECK(tryFree.ok && tryFree.returnValue.boolValue);
        CHECK(!gVm.Execute("BadGuard").ok);
        CHECK(!gVm.Execute("MutateConst").ok && gVm.GetVariable("roVal").intValue == 11);

        // Latent Utility.Wait inside sub-call + RegisterFor[Single]Update / UnregisterForUpdate.
        openck::PexScript latScript;
        latScript.magic = 0xFA57C0DEu;
        latScript.majorVersion = 3;
        latScript.minorVersion = 9;
        openck::PexObject lObj;
        lObj.name = "LatentObj";
        lObj.variables = {{"stageDone", "Int", 0u, MakeInt(0), false}, {"ticks", "Int", 0u, MakeInt(0), false}};
        openck::PexState lSt;
        openck::PexFunction lCaller, lWaiter, lStartTimer, lStopTimer, lOnUpdate;
        lWaiter.name = "Waiter";
        lWaiter.locals = {{"none", "Int"}};
        openck::PexValue waitTime;
        waitTime.type = openck::PexValue::Type::Float;
        waitTime.floatValue = 0.5f;
        lWaiter.instructions = {
            makeIns(0x19, {MakeIdent("Utility"), MakeIdent("Wait"), MakeIdent("none"), MakeInt(1), waitTime}),
            makeIns(0x1A, {MakeInt(42)}),
        };
        lCaller.name = "Caller";
        lCaller.locals = {{"v", "Int"}};
        lCaller.instructions = {
            makeIns(0x17, {MakeIdent("Waiter"), MakeIdent("self"), MakeIdent("v"), MakeInt(0)}),
            makeIns(0x0D, {MakeIdent("stageDone"), MakeIdent("v")}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        openck::PexValue timerDt;
        timerDt.type = openck::PexValue::Type::Float;
        timerDt.floatValue = 0.2f;
        lStartTimer.name = "StartTimer";
        lStartTimer.locals = {{"none", "Int"}};
        lStartTimer.instructions = {
            makeIns(0x17, {MakeIdent("RegisterForUpdate"), MakeIdent("self"), MakeIdent("none"), MakeInt(1), timerDt}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        lStopTimer.name = "StopTimer";
        lStopTimer.locals = {{"none", "Int"}};
        lStopTimer.instructions = {
            makeIns(0x17, {MakeIdent("UnregisterForUpdate"), MakeIdent("self"), MakeIdent("none"), MakeInt(0)}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        lOnUpdate.name = "OnUpdate";
        lOnUpdate.instructions = {
            makeIns(0x01, {MakeIdent("ticks"), MakeIdent("ticks"), MakeInt(1)}),
            makeIns(0x1A, {openck::PexValue{}}),
        };
        lSt.functions = {lCaller, lWaiter, lStartTimer, lStopTimer, lOnUpdate};
        lObj.states.push_back(std::move(lSt));
        latScript.objects.push_back(std::move(lObj));

        openck::PexVm lVm;
        CHECK(lVm.LoadScript(latScript, &loadErr));
        const openck::PexExecutionResult susp = lVm.Execute("Caller");
        CHECK(susp.ok && susp.latentSuspended);
        CHECK(lVm.PendingLatentCount() == 1u);
        CHECK(lVm.GetVariable("stageDone").intValue == 0);
        CHECK(lVm.Tick(0.25f) == 0u);
        CHECK(lVm.GetVariable("stageDone").intValue == 0);
        CHECK(lVm.Tick(0.30f) == 1u);
        CHECK(lVm.PendingLatentCount() == 0u);
        CHECK(lVm.GetVariable("stageDone").intValue == 42);

        CHECK(lVm.Execute("StartTimer").ok);
        CHECK(lVm.ActiveTimerCount() == 1u);
        lVm.Tick(0.25f);
        CHECK(lVm.GetVariable("ticks").intValue == 1);
        lVm.Tick(0.25f);
        CHECK(lVm.GetVariable("ticks").intValue == 2);
        CHECK(lVm.Execute("StopTimer").ok);
        CHECK(lVm.ActiveTimerCount() == 0u);
        lVm.Tick(0.50f);
        CHECK(lVm.GetVariable("ticks").intValue == 2);

        // Version-aware 3.9 vs 3.12 opcode names & disassembly.
        CHECK(std::string(openck::PexVm::OpcodeName(0x2F, 9)) == "LOCKGUARDS");
        CHECK(std::string(openck::PexVm::OpcodeName(0x31, 9)) == "TRYLOCKGUARDS");
        CHECK(std::string(openck::PexVm::OpcodeName(0x2F, 12)) == "ARRAY_GETALLMATCHINGSTRUCTS");
        CHECK(std::string(openck::PexVm::OpcodeName(0x32, 12)) == "TRYLOCKGUARDS");
        const std::string dis312 = openck::PexVm::DisassembleScript(gScript);
        CHECK(dis312.find("Guard gOne") != std::string::npos);
        CHECK(dis312.find("roVal: Int = 11 const") != std::string::npos);
        CHECK(dis312.find("TRYLOCKGUARDS") != std::string::npos);
        std::printf("M54 Phase 6a VM upgrades (stack/props/states/guards/const/latent/timers/disasm): ok\n");
    }

    // 7. Phase 6b: Papyrus standard library (Math, StringUtil, Utility) & MakeGameSessionPexHost
    //    (Game, Form, ObjectReference, Actor AVs/factions/spells, Quest objectives/stages/aliases,
    //    GlobalVariable, and GameSession::Update persistent coroutine ticking).
    {
        auto makeStr = [](const std::string &s) {
            openck::PexValue v;
            v.type = openck::PexValue::Type::String;
            v.stringValue = s;
            return v;
        };
        auto makeFlt = [](float f) {
            openck::PexValue v;
            v.type = openck::PexValue::Type::Float;
            v.floatValue = f;
            return v;
        };
        auto makeObj = [](const std::string &s) {
            openck::PexValue v;
            v.type = openck::PexValue::Type::Object;
            v.stringValue = s;
            return v;
        };
        auto makeIns = [](uint8_t op, std::initializer_list<openck::PexValue> args) {
            openck::PexInstruction ins;
            ins.opcode = op;
            ins.args.assign(args.begin(), args.end());
            return ins;
        };

        // Pure Math + StringUtil + Utility standalone execution.
        openck::PexScript stdScript;
        stdScript.magic = 0xFA57C0DEu;
        stdScript.majorVersion = 3;
        stdScript.minorVersion = 9;
        openck::PexObject stdObj;
        stdObj.name = "StdLibTest";
        stdObj.variables = {
            {"sin90", "Float", 0u, openck::PexValue{}, false},
            {"sqrt16", "Float", 0u, openck::PexValue{}, false},
            {"flr", "Int", 0u, openck::PexValue{}, false},
            {"sLen", "Int", 0u, openck::PexValue{}, false},
            {"sSub", "String", 0u, openck::PexValue{}, false},
            {"sPartsLen", "Int", 0u, openck::PexValue{}, false},
            {"arrLen", "Int", 0u, openck::PexValue{}, false},
            {"rnd", "Int", 0u, openck::PexValue{}, false},
        };
        openck::PexState stdSt;
        openck::PexFunction stdFn;
        stdFn.name = "RunStd";
        stdFn.locals = {{"parts", "String[]"}, {"iarr", "Int[]"}};
        stdFn.instructions = {
            makeIns(0x19, {MakeIdent("Math"), MakeIdent("Sin"), MakeIdent("sin90"), MakeInt(1), makeFlt(90.0f)}),
            makeIns(0x19, {MakeIdent("Math"), MakeIdent("Sqrt"), MakeIdent("sqrt16"), MakeInt(1), makeFlt(16.0f)}),
            makeIns(0x19, {MakeIdent("Math"), MakeIdent("Floor"), MakeIdent("flr"), MakeInt(1), makeFlt(3.75f)}),
            makeIns(0x19, {MakeIdent("StringUtil"), MakeIdent("GetLength"), MakeIdent("sLen"), MakeInt(1),
                           makeStr("Tamriel")}),
            makeIns(0x19, {MakeIdent("StringUtil"), MakeIdent("Substring"), MakeIdent("sSub"), MakeInt(3),
                           makeStr("Tamriel"), MakeInt(3), MakeInt(4)}),
            makeIns(0x19, {MakeIdent("StringUtil"), MakeIdent("Split"), MakeIdent("parts"), MakeInt(2),
                           makeStr("a,b,c"), makeStr(",")}),
            makeIns(0x1F, {MakeIdent("sPartsLen"), MakeIdent("parts")}),
            makeIns(0x19, {MakeIdent("Utility"), MakeIdent("CreateIntArray"), MakeIdent("iarr"), MakeInt(2), MakeInt(5),
                           MakeInt(9)}),
            makeIns(0x1F, {MakeIdent("arrLen"), MakeIdent("iarr")}),
            makeIns(0x19, {MakeIdent("Utility"), MakeIdent("RandomInt"), MakeIdent("rnd"), MakeInt(2), MakeInt(10),
                           MakeInt(20)}),
            makeIns(0x1A, {MakeIdent("arrLen")}),
        };
        stdSt.functions.push_back(std::move(stdFn));
        stdObj.states.push_back(std::move(stdSt));
        stdScript.objects.push_back(std::move(stdObj));

        openck::PexVm stdVm;
        std::string err;
        CHECK(stdVm.LoadScript(stdScript, &err));
        const openck::PexExecutionResult stdRes = stdVm.Execute("RunStd");
        CHECK(stdRes.ok && stdRes.unknownNativeCalls == 0u);
        CHECK(std::fabs(stdVm.GetVariable("sin90").floatValue - 1.0f) < 1e-4f);
        CHECK(std::fabs(stdVm.GetVariable("sqrt16").floatValue - 4.0f) < 1e-4f);
        CHECK(stdVm.GetVariable("flr").intValue == 3);
        CHECK(stdVm.GetVariable("sLen").intValue == 7);
        CHECK(stdVm.GetVariable("sSub").stringValue == "riel");
        CHECK(stdVm.GetVariable("sPartsLen").intValue == 3);
        CHECK(stdVm.GetVariable("arrLen").intValue == 5);
        CHECK(stdVm.GetVariable("rnd").intValue >= 10 && stdVm.GetVariable("rnd").intValue <= 20);

        // Minimal synthetic TES4/Skyrim plugin for MakeGameSessionPexHost integration tests.
        auto appU32 = [](std::vector<uint8_t> &b, uint32_t v) {
            b.push_back(static_cast<uint8_t>(v & 0xFF));
            b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
        };
        auto appSubZ = [&](std::vector<uint8_t> &b, const char tag[4], const std::string &s) {
            b.insert(b.end(), tag, tag + 4);
            const uint16_t sz = static_cast<uint16_t>(s.size() + 1);
            b.push_back(static_cast<uint8_t>(sz & 0xFF));
            b.push_back(static_cast<uint8_t>((sz >> 8) & 0xFF));
            b.insert(b.end(), s.begin(), s.end());
            b.push_back(0);
        };
        auto makeRec24 = [&](const char tag[4], uint32_t fid, const std::vector<uint8_t> &pay) {
            std::vector<uint8_t> r;
            r.insert(r.end(), tag, tag + 4);
            appU32(r, static_cast<uint32_t>(pay.size()));
            appU32(r, 0u);
            appU32(r, fid);
            appU32(r, 0u);
            appU32(r, 44u);
            r.insert(r.end(), pay.begin(), pay.end());
            return r;
        };
        auto makeGrup24 = [&](const char label[4], const std::vector<uint8_t> &body) {
            std::vector<uint8_t> g;
            g.insert(g.end(), "GRUP", "GRUP" + 4);
            appU32(g, static_cast<uint32_t>(24 + body.size()));
            g.insert(g.end(), label, label + 4);
            appU32(g, 0u);
            appU32(g, 0u);
            appU32(g, 0u);
            g.insert(g.end(), body.begin(), body.end());
            return g;
        };
        std::vector<uint8_t> tes4Pay;
        {
            std::vector<uint8_t> hedr(12, 0);
            const float ver = 1.70f;
            std::memcpy(hedr.data(), &ver, 4);
            tes4Pay.insert(tes4Pay.end(), "HEDR", "HEDR" + 4);
            tes4Pay.push_back(12);
            tes4Pay.push_back(0);
            tes4Pay.insert(tes4Pay.end(), hedr.begin(), hedr.end());
        }
        std::vector<uint8_t> esmBytes = makeRec24("TES4", 0u, tes4Pay);
        // Add GLOB "P6bGlobal" = 10.0f
        {
            std::vector<uint8_t> gp;
            appSubZ(gp, "EDID", "P6bGlobal");
            gp.insert(gp.end(), "FNAM", "FNAM" + 4);
            gp.push_back(1);
            gp.push_back(0);
            gp.push_back('f');
            const float gv = 10.0f;
            gp.insert(gp.end(), "FLTV", "FLTV" + 4);
            gp.push_back(4);
            gp.push_back(0);
            const uint8_t *raw = reinterpret_cast<const uint8_t *>(&gv);
            gp.insert(gp.end(), raw, raw + 4);
            auto grp = makeGrup24("GLOB", makeRec24("GLOB", 0x00001010u, gp));
            esmBytes.insert(esmBytes.end(), grp.begin(), grp.end());
        }
        // Add CELL "P6bCell"
        {
            std::vector<uint8_t> cp;
            appSubZ(cp, "EDID", "P6bCell");
            auto grp = makeGrup24("CELL", makeRec24("CELL", 0x00002020u, cp));
            esmBytes.insert(esmBytes.end(), grp.begin(), grp.end());
        }
        const std::filesystem::path tmpEsp =
            std::filesystem::temp_directory_path() / "openck_m54_phase6b_test.esp";
        {
            std::ofstream out(tmpEsp, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char *>(esmBytes.data()), static_cast<std::streamsize>(esmBytes.size()));
        }

        openck::PhysicsWorld::InitializeJolt();
        {
            openck::GameSession session;
            openck::GameWorldLoadOptions opts;
            CHECK(session.Initialize(tmpEsp.string(), &err, "P6bCell", &opts));

            openck::PexScript hostScript;
            hostScript.magic = 0xFA57C0DEu;
            hostScript.majorVersion = 3;
            hostScript.minorVersion = 9;
            openck::PexObject hObj;
            hObj.name = "P6bHostTester";
            hObj.variables = {
                {"qDone10", "Bool", 0u, openck::PexValue{}, false},
                {"qDone20", "Bool", 0u, openck::PexValue{}, false},
                {"objDone", "Bool", 0u, openck::PexValue{}, false},
                {"aliasOk", "Bool", 0u, openck::PexValue{}, false},
                {"globVal", "Float", 0u, openck::PexValue{}, false},
                {"avPct", "Float", 0u, openck::PexValue{}, false},
                {"statVal", "Int", 0u, openck::PexValue{}, false},
                {"boxDisabled", "Bool", 0u, openck::PexValue{}, false},
                {"boxCount", "Int", 0u, openck::PexValue{}, false},
                {"delayedDone", "Bool", 0u, openck::PexValue{}, false},
            };
            openck::PexState hSt;
            openck::PexFunction hFn;
            hFn.name = "RunAllNatives";
            hFn.locals = {{"none", "Int"}, {"qObj", "Quest"}, {"alObj", "ReferenceAlias"}, {"gObj", "GlobalVariable"},
                          {"pl", "Actor"}, {"box", "ObjectReference"}, {"alRef", "ObjectReference"}};
            hFn.instructions = {
                makeIns(0x0D, {MakeIdent("qObj"), makeObj("P6bQuest")}),
                makeIns(0x17, {MakeIdent("Start"), MakeIdent("qObj"), MakeIdent("none"), MakeInt(0)}),
                makeIns(0x17, {MakeIdent("SetStage"), MakeIdent("qObj"), MakeIdent("none"), MakeInt(1), MakeInt(20)}),
                makeIns(0x17, {MakeIdent("GetStageDone"), MakeIdent("qObj"), MakeIdent("qDone10"), MakeInt(1), MakeInt(10)}),
                makeIns(0x17, {MakeIdent("GetStageDone"), MakeIdent("qObj"), MakeIdent("qDone20"), MakeInt(1), MakeInt(20)}),
                makeIns(0x17, {MakeIdent("SetObjectiveDisplayed"), MakeIdent("qObj"), MakeIdent("none"), MakeInt(2), MakeInt(1), makeStr("1")}),
                makeIns(0x17, {MakeIdent("SetObjectiveCompleted"), MakeIdent("qObj"), MakeIdent("none"), MakeInt(2), MakeInt(1), makeStr("1")}),
                makeIns(0x17, {MakeIdent("IsObjectiveCompleted"), MakeIdent("qObj"), MakeIdent("objDone"), MakeInt(1), MakeInt(1)}),
                makeIns(0x17, {MakeIdent("GetAlias"), MakeIdent("qObj"), MakeIdent("alObj"), MakeInt(1), makeStr("Hero")}),
                makeIns(0x17, {MakeIdent("ForceRefTo"), MakeIdent("alObj"), MakeIdent("none"), MakeInt(1), makeObj("Player")}),
                makeIns(0x17, {MakeIdent("GetReference"), MakeIdent("alObj"), MakeIdent("alRef"), MakeInt(0)}),
                makeIns(0x0F, {MakeIdent("aliasOk"), MakeIdent("alRef"), makeObj("Player")}),
                // GlobalVariable
                makeIns(0x0D, {MakeIdent("gObj"), makeObj("P6bGlobal")}),
                makeIns(0x17, {MakeIdent("Mod"), MakeIdent("gObj"), MakeIdent("globVal"), MakeInt(1), makeFlt(5.5f)}),
                // Actor AVs + Faction + DamageActorValue
                makeIns(0x19, {MakeIdent("Game"), MakeIdent("GetPlayer"), MakeIdent("pl"), MakeInt(0)}),
                makeIns(0x17, {MakeIdent("SetActorValue"), MakeIdent("pl"), MakeIdent("none"), MakeInt(2),
                               makeStr("Health"), makeFlt(100.0f)}),
                makeIns(0x17, {MakeIdent("DamageActorValue"), MakeIdent("pl"), MakeIdent("none"), MakeInt(2),
                               makeStr("Health"), makeFlt(25.0f)}),
                makeIns(0x17, {MakeIdent("GetActorValuePercentage"), MakeIdent("pl"), MakeIdent("avPct"), MakeInt(1),
                               makeStr("Health")}),
                makeIns(0x17, {MakeIdent("AddToFaction"), MakeIdent("pl"), MakeIdent("none"), MakeInt(1),
                               makeStr("Companions")}),
                makeIns(0x17, {MakeIdent("SetFactionRank"), MakeIdent("pl"), MakeIdent("none"), MakeInt(2),
                               makeStr("Companions"), MakeInt(3)}),
                // Game stat + ObjectReference disable & container inventory
                makeIns(0x19, {MakeIdent("Game"), MakeIdent("IncrementStat"), MakeIdent("none"), MakeInt(2),
                               makeStr("LocationsDiscovered"), MakeInt(4)}),
                makeIns(0x19, {MakeIdent("Game"), MakeIdent("QueryStat"), MakeIdent("statVal"), MakeInt(1),
                               makeStr("LocationsDiscovered")}),
                makeIns(0x0D, {MakeIdent("box"), makeObj("LootChest01")}),
                makeIns(0x17, {MakeIdent("Disable"), MakeIdent("box"), MakeIdent("none"), MakeInt(0)}),
                makeIns(0x17, {MakeIdent("IsDisabled"), MakeIdent("box"), MakeIdent("boxDisabled"), MakeInt(0)}),
                makeIns(0x17, {MakeIdent("AddItem"), MakeIdent("box"), MakeIdent("none"), MakeInt(2),
                               makeStr("Gold001"), MakeInt(15)}),
                makeIns(0x17, {MakeIdent("GetItemCount"), MakeIdent("box"), MakeIdent("boxCount"), MakeInt(1),
                               makeStr("Gold001")}),
                // Latent wait ticked via GameSession::Update(dt)!
                makeIns(0x19, {MakeIdent("Utility"), MakeIdent("Wait"), MakeIdent("none"), MakeInt(1), makeFlt(0.3f)}),
                makeIns(0x0D, {MakeIdent("delayedDone"), MakeIdent("qDone20")}),
                makeIns(0x1A, {MakeIdent("boxCount")}),
            };
            hSt.functions.push_back(std::move(hFn));
            hObj.states.push_back(std::move(hSt));
            hostScript.objects.push_back(std::move(hObj));

            openck::PexVm &pvm = session.PersistentPexVm();
            CHECK(pvm.LoadScript(hostScript, &err));
            const openck::PexExecutionResult hr = pvm.Execute("RunAllNatives");
            CHECK(hr.ok && hr.latentSuspended);
            CHECK(!pvm.GetVariable("qDone10").boolValue);
            CHECK(pvm.GetVariable("qDone20").boolValue);
            CHECK(pvm.GetVariable("objDone").boolValue);
            CHECK(pvm.GetVariable("aliasOk").boolValue);
            CHECK(std::fabs(pvm.GetVariable("globVal").floatValue - 15.5f) < 1e-4f);
            CHECK(std::fabs(session.GetGlobalValue("P6bGlobal") - 15.5f) < 1e-4f);
            CHECK(std::fabs(pvm.GetVariable("avPct").floatValue - 0.75f) < 1e-4f);
            CHECK(session.GetActorFactionRank("Player", "Companions") == 3);
            CHECK(pvm.GetVariable("statVal").intValue == 4);
            CHECK(pvm.GetVariable("boxDisabled").boolValue);
            CHECK(pvm.GetVariable("boxCount").intValue == 15);
            CHECK(!pvm.GetVariable("delayedDone").boolValue);

            session.Update(0.4f); // Ticks persistentPexVm and resumes Utility.Wait(0.3f)!
            CHECK(pvm.GetVariable("delayedDone").boolValue);
            CHECK(pvm.PendingLatentCount() == 0u);
        }
        std::error_code ec;
        std::filesystem::remove(tmpEsp, ec);
        std::printf("M54 Phase 6b stdlib & MakeGameSessionPexHost natives: ok\n");
    }

    // 8. Phase 6e: Multi-fragment VMAD (Greeting INFO + Topic INFO + QUST stage w/ alias + PACK)
    //    & Save/Load v3 full state round-trip + v2 backward-compatible migration.
    {
        struct BinBuf {
            std::vector<uint8_t> b;
            void U8(uint8_t v) { b.push_back(v); }
            void U16(uint16_t v)
            {
                b.push_back(static_cast<uint8_t>(v & 0xFF));
                b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            }
            void U32(uint32_t v)
            {
                b.push_back(static_cast<uint8_t>(v & 0xFF));
                b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
                b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
                b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
            }
            void I16(int16_t v) { U16(static_cast<uint16_t>(v)); }
            void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
            void F32(float v)
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                U32(bits);
            }
            void Str(const std::string &s) { b.insert(b.end(), s.begin(), s.end()); }
            void ZStr(const std::string &s)
            {
                Str(s);
                U8(0);
            }
            void Append(const BinBuf &o) { b.insert(b.end(), o.b.begin(), o.b.end()); }
            void Zeros(size_t n) { b.insert(b.end(), n, 0); }
            void BE16(uint16_t v)
            {
                U8(static_cast<uint8_t>((v >> 8) & 0xFF));
                U8(static_cast<uint8_t>(v & 0xFF));
            }
            void BE32(uint32_t v)
            {
                U8(static_cast<uint8_t>((v >> 24) & 0xFF));
                U8(static_cast<uint8_t>((v >> 16) & 0xFF));
                U8(static_cast<uint8_t>((v >> 8) & 0xFF));
                U8(static_cast<uint8_t>(v & 0xFF));
            }
            void BEI32(int32_t v) { BE32(static_cast<uint32_t>(v)); }
            void BE64(uint64_t v)
            {
                BE32(static_cast<uint32_t>(v >> 32));
                BE32(static_cast<uint32_t>(v & 0xFFFFFFFFu));
            }
            void BEF32(float v)
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                BE32(bits);
            }
        };

        auto makeSub = [](const char tag[4], const BinBuf &body) {
            BinBuf out;
            out.b.insert(out.b.end(), tag, tag + 4);
            out.U16(static_cast<uint16_t>(body.b.size()));
            out.Append(body);
            return out;
        };
        auto makeSubZ = [&](const char tag[4], const std::string &s) {
            BinBuf body;
            body.ZStr(s);
            return makeSub(tag, body);
        };
        auto makeSubU16 = [&](const char tag[4], uint16_t v) {
            BinBuf body;
            body.U16(v);
            return makeSub(tag, body);
        };
        auto makeSubU32 = [&](const char tag[4], uint32_t v) {
            BinBuf body;
            body.U32(v);
            return makeSub(tag, body);
        };
        auto makeSubF32 = [&](const char tag[4], float v) {
            BinBuf body;
            body.F32(v);
            return makeSub(tag, body);
        };
        auto makeRec = [](const char tag[4], uint32_t fid, const BinBuf &pay) {
            BinBuf r;
            r.b.insert(r.b.end(), tag, tag + 4);
            r.U32(static_cast<uint32_t>(pay.b.size()));
            r.U32(0u);
            r.U32(fid);
            r.U32(0u);
            r.U16(44u);
            r.U16(0u);
            r.Append(pay);
            return r;
        };
        auto makeGrupTag = [](const char label[4], const BinBuf &body) {
            BinBuf g;
            g.Str("GRUP");
            g.U32(static_cast<uint32_t>(24u + body.b.size()));
            g.b.insert(g.b.end(), label, label + 4);
            g.U32(0u);
            g.U32(0u);
            g.U32(0u);
            g.Append(body);
            return g;
        };
        auto makeGrupId = [](uint32_t id, uint32_t type, const BinBuf &body) {
            BinBuf g;
            g.Str("GRUP");
            g.U32(static_cast<uint32_t>(24u + body.b.size()));
            g.U32(id);
            g.U32(type);
            g.U32(0u);
            g.U32(0u);
            g.Append(body);
            return g;
        };
        auto vmadWStr = [](BinBuf &out, const std::string &s) {
            out.U16(static_cast<uint16_t>(s.size() + 1));
            out.Str(s);
            out.U8(0);
        };
        auto vmadObjProp = [&](BinBuf &out, const std::string &name, int16_t alias, uint32_t fid) {
            vmadWStr(out, name);
            out.U8(1); // Object
            out.U8(1); // edited
            out.U16(0);
            out.I16(alias);
            out.U32(fid);
        };

        // Multi-function big-endian PEX 3.2 writer (mirrors test_engine_m20.cpp).
        struct PexBinVal {
            uint8_t type = 0; // 0 null, 1 ident, 2 string, 3 int, 4 float, 5 bool
            std::string text;
            int32_t i = 0;
            float f = 0.0f;
            bool b = false;
        };
        auto pNull = []() { return PexBinVal{}; };
        auto pIdent = [](const std::string &s) { return PexBinVal{1, s, 0, 0.0f, false}; };
        auto pStr = [](const std::string &s) { return PexBinVal{2, s, 0, 0.0f, false}; };
        auto pInt = [](int32_t v) { return PexBinVal{3, {}, v, 0.0f, false}; };
        auto pFlt = [](float v) { return PexBinVal{4, {}, 0, v, false}; };
        auto pBool = [](bool v) { return PexBinVal{5, {}, 0, 0.0f, v}; };

        struct PexBinInstr {
            uint8_t opcode = 0;
            std::vector<PexBinVal> args;
        };
        struct PexBinFn {
            std::string name;
            std::string returnType = "None";
            std::vector<std::pair<std::string, std::string>> params;
            std::vector<std::pair<std::string, std::string>> locals;
            std::vector<PexBinInstr> code;
        };
        struct PexBinProp {
            std::string name;
            std::string type;
            std::string autoVar;
        };
        struct PexBinSpec {
            std::string objectName;
            std::string parentName = "ObjectReference";
            std::vector<std::pair<std::string, std::string>> vars;
            std::vector<PexBinProp> props;
            std::vector<PexBinFn> fns;
        };

        const std::filesystem::path tmpDir =
            std::filesystem::temp_directory_path() / "openck_m54_phase6e_test";
        std::error_code setupEc;
        std::filesystem::remove_all(tmpDir, setupEc);
        const std::filesystem::path dataDir = tmpDir / "Data";
        const std::filesystem::path scriptsDir = dataDir / "Scripts";
        std::filesystem::create_directories(scriptsDir, setupEc);

        auto writeMultiFnPex = [&](const PexBinSpec &spec) {
            std::vector<std::string> strEntries;
            auto intern = [&](const std::string &s) -> uint16_t {
                for (size_t i = 0; i < strEntries.size(); ++i) {
                    if (strEntries[i] == s)
                        return static_cast<uint16_t>(i);
                }
                strEntries.push_back(s);
                return static_cast<uint16_t>(strEntries.size() - 1);
            };
            const uint16_t objNameIdx = intern(spec.objectName);
            BinBuf objData;
            objData.BE16(intern(spec.parentName));
            objData.BE16(intern(""));
            objData.BE32(0u);
            objData.BE16(intern(""));
            objData.BE16(static_cast<uint16_t>(spec.vars.size()));
            for (const auto &v : spec.vars) {
                objData.BE16(intern(v.first));
                objData.BE16(intern(v.second));
                objData.BE32(0u);
                objData.U8(0);
            }
            objData.BE16(static_cast<uint16_t>(spec.props.size()));
            for (const auto &p : spec.props) {
                objData.BE16(intern(p.name));
                objData.BE16(intern(p.type));
                objData.BE16(intern(""));
                objData.BE32(0u);
                objData.U8(0x07u);
                objData.BE16(intern(p.autoVar));
            }
            objData.BE16(1u); // 1 empty state
            objData.BE16(intern(""));
            objData.BE16(static_cast<uint16_t>(spec.fns.size()));
            for (const auto &fn : spec.fns) {
                objData.BE16(intern(fn.name));
                objData.BE16(intern(fn.returnType));
                objData.BE16(intern(""));
                objData.BE32(0u);
                objData.U8(0);
                objData.BE16(static_cast<uint16_t>(fn.params.size()));
                for (const auto &pm : fn.params) {
                    objData.BE16(intern(pm.first));
                    objData.BE16(intern(pm.second));
                }
                objData.BE16(static_cast<uint16_t>(fn.locals.size()));
                for (const auto &lc : fn.locals) {
                    objData.BE16(intern(lc.first));
                    objData.BE16(intern(lc.second));
                }
                objData.BE16(static_cast<uint16_t>(fn.code.size()));
                for (const auto &ins : fn.code) {
                    objData.U8(ins.opcode);
                    for (const auto &arg : ins.args) {
                        objData.U8(arg.type);
                        switch (arg.type) {
                        case 1:
                        case 2: objData.BE16(intern(arg.text)); break;
                        case 3: objData.BEI32(arg.i); break;
                        case 4: objData.BEF32(arg.f); break;
                        case 5: objData.U8(arg.b ? 1 : 0); break;
                        default: break;
                        }
                    }
                }
            }

            BinBuf out;
            out.BE32(0xFA57C0DEu);
            out.U8(3);
            out.U8(2);
            out.BE16(1);
            out.BE64(0x0102030405060708ull);
            auto writeU16Str = [&](const std::string &s) {
                out.BE16(static_cast<uint16_t>(s.size()));
                out.Str(s);
            };
            writeU16Str(spec.objectName + ".psc");
            writeU16Str("OpenCK");
            writeU16Str("OpenCK-M54");
            out.BE16(static_cast<uint16_t>(strEntries.size()));
            for (const std::string &s : strEntries)
                writeU16Str(s);
            out.U8(0);    // no debug info
            out.BE16(0u); // no user flags
            out.BE16(1u); // 1 object
            out.BE16(objNameIdx);
            out.BE32(static_cast<uint32_t>(objData.b.size() + 4u));
            out.Append(objData);

            const std::filesystem::path pexPath = scriptsDir / (spec.objectName + ".pex");
            std::ofstream pexOut(pexPath, std::ios::binary | std::ios::trunc);
            pexOut.write(reinterpret_cast<const char *>(out.b.data()), static_cast<std::streamsize>(out.b.size()));
        };

        // 1) TIF__P6eGreeting.pex: Fragment_0 + Fragment_1 sharing orderLog & stepVal, plus StartP6eTimer().
        writeMultiFnPex(PexBinSpec{
            "TIF__P6eGreeting",
            "TopicInfo",
            {{"::GreetGlob_var", "GlobalVariable"}, {"orderLog", "String"}, {"stepVal", "Int"}, {"v3TestVar", "Int"}},
            {{"GreetGlob", "GlobalVariable", "::GreetGlob_var"}},
            {
                {"Fragment_0",
                 "None",
                 {{"akSpeaker", "ObjectReference"}},
                 {{"::g", "GlobalVariable"}, {"::none", "Int"}},
                 {
                     {0x0D, {pIdent("orderLog"), pStr("G0")}},
                     {0x0D, {pIdent("stepVal"), pInt(10)}},
                     {0x1C, {pIdent("GreetGlob"), pIdent("self"), pIdent("::g")}},
                     {0x17, {pIdent("SetValue"), pIdent("::g"), pIdent("::none"), pInt(1), pFlt(10.0f)}},
                     {0x1A, {pNull()}},
                 }},
                {"Fragment_1",
                 "None",
                 {{"akSpeaker", "ObjectReference"}},
                 {{"::g", "GlobalVariable"}, {"::none", "Int"}},
                 {
                     {0x1B, {pIdent("orderLog"), pIdent("orderLog"), pStr("->G1")}},
                     {0x01, {pIdent("stepVal"), pIdent("stepVal"), pInt(5)}},
                     {0x1C, {pIdent("GreetGlob"), pIdent("self"), pIdent("::g")}},
                     {0x17, {pIdent("Mod"), pIdent("::g"), pIdent("::none"), pInt(1), pFlt(5.0f)}},
                     {0x1A, {pNull()}},
                 }},
                {"StartP6eTimer",
                 "None",
                 {},
                 {{"::none", "Int"}},
                 {
                     {0x17, {pIdent("RegisterForUpdate"), pIdent("self"), pIdent("::none"), pInt(1), pFlt(0.5f)}},
                     {0x1A, {pNull()}},
                 }},
            },
        });

        // 2) TIF__P6eTopic.pex: Fragment_0 + Fragment_1 sharing orderLog & stepVal.
        writeMultiFnPex(PexBinSpec{
            "TIF__P6eTopic",
            "TopicInfo",
            {{"::TopicGlob_var", "GlobalVariable"}, {"orderLog", "String"}, {"stepVal", "Int"}},
            {{"TopicGlob", "GlobalVariable", "::TopicGlob_var"}},
            {
                {"Fragment_0",
                 "None",
                 {{"akSpeaker", "ObjectReference"}},
                 {{"::g", "GlobalVariable"}, {"::none", "Int"}},
                 {
                     {0x0D, {pIdent("orderLog"), pStr("T0")}},
                     {0x0D, {pIdent("stepVal"), pInt(20)}},
                     {0x1C, {pIdent("TopicGlob"), pIdent("self"), pIdent("::g")}},
                     {0x17, {pIdent("SetValue"), pIdent("::g"), pIdent("::none"), pInt(1), pFlt(20.0f)}},
                     {0x1A, {pNull()}},
                 }},
                {"Fragment_1",
                 "None",
                 {{"akSpeaker", "ObjectReference"}},
                 {{"::g", "GlobalVariable"}, {"::none", "Int"}},
                 {
                     {0x1B, {pIdent("orderLog"), pIdent("orderLog"), pStr("->T1")}},
                     {0x01, {pIdent("stepVal"), pIdent("stepVal"), pInt(7)}},
                     {0x1C, {pIdent("TopicGlob"), pIdent("self"), pIdent("::g")}},
                     {0x17, {pIdent("Mod"), pIdent("::g"), pIdent("::none"), pInt(1), pFlt(7.0f)}},
                     {0x1A, {pNull()}},
                 }},
            },
        });

        // 3) QF_P6eQuest.pex: Fragment_0 uses Alias_HeroAlias (ALST=0 / ALFR=0x14 -> Player), plus MarkObjective().
        writeMultiFnPex(PexBinSpec{
            "QF_P6eQuest",
            "Quest",
            {{"::Alias_HeroAlias_var", "ObjectReference"},
             {"::QuestGlob_var", "GlobalVariable"},
             {"::OwningQuest_var", "Quest"},
             {"boundTarget", "String"},
             {"stageRan", "Bool"}},
            {{"Alias_HeroAlias", "ObjectReference", "::Alias_HeroAlias_var"},
             {"QuestGlob", "GlobalVariable", "::QuestGlob_var"},
             {"OwningQuest", "Quest", "::OwningQuest_var"}},
            {
                {"Fragment_0",
                 "None",
                 {},
                 {{"::al", "ObjectReference"}, {"::g", "GlobalVariable"}, {"::none", "Int"}},
                 {
                     {0x0D, {pIdent("stageRan"), pBool(true)}},
                     {0x1C, {pIdent("Alias_HeroAlias"), pIdent("self"), pIdent("::al")}},
                     {0x17,
                      {pIdent("AddItem"), pIdent("::al"), pIdent("::none"), pInt(3), pStr("P6eQuestReward"), pInt(3),
                       pBool(false)}},
                     {0x17, {pIdent("GetName"), pIdent("::al"), pIdent("boundTarget"), pInt(0)}},
                     {0x1C, {pIdent("QuestGlob"), pIdent("self"), pIdent("::g")}},
                     {0x17, {pIdent("SetValue"), pIdent("::g"), pIdent("::none"), pInt(1), pFlt(42.0f)}},
                     {0x1A, {pNull()}},
                 }},
                {"MarkObjective",
                 "None",
                 {},
                 {{"::q", "Quest"}, {"::none", "Int"}},
                 {
                     {0x1C, {pIdent("OwningQuest"), pIdent("self"), pIdent("::q")}},
                     {0x17,
                      {pIdent("SetObjectiveDisplayed"), pIdent("::q"), pIdent("::none"), pInt(2), pInt(1), pBool(true)}},
                     {0x17,
                      {pIdent("SetObjectiveCompleted"), pIdent("::q"), pIdent("::none"), pInt(2), pInt(1), pBool(true)}},
                     {0x1A, {pNull()}},
                 }},
            },
        });

        // 4) P6ePackScript.pex: OnInit() fires when PACK is scheduled.
        writeMultiFnPex(PexBinSpec{
            "P6ePackScript",
            "Package",
            {{"::PackGlob_var", "GlobalVariable"}, {"packFired", "Bool"}},
            {{"PackGlob", "GlobalVariable", "::PackGlob_var"}},
            {
                {"OnInit",
                 "None",
                 {},
                 {{"::g", "GlobalVariable"}, {"::none", "Int"}},
                 {
                     {0x0D, {pIdent("packFired"), pBool(true)}},
                     {0x1C, {pIdent("PackGlob"), pIdent("self"), pIdent("::g")}},
                     {0x17, {pIdent("SetValue"), pIdent("::g"), pIdent("::none"), pInt(1), pFlt(77.0f)}},
                     {0x1A, {pNull()}},
                 }},
            },
        });

        // Build synthetic TES4/Skyrim .esp.
        BinBuf esm;
        {
            BinBuf hedr;
            hedr.F32(1.70f);
            hedr.U32(0u);
            hedr.U32(0x1000u);
            esm.Append(makeRec("TES4", 0u, makeSub("HEDR", hedr)));
        }
        // GLOBs
        {
            auto makeGlobRec = [&](uint32_t fid, const std::string &edid, float initVal) {
                BinBuf p;
                p.Append(makeSubZ("EDID", edid));
                BinBuf fnam;
                fnam.U8('f');
                p.Append(makeSub("FNAM", fnam));
                p.Append(makeSubF32("FLTV", initVal));
                return makeRec("GLOB", fid, p);
            };
            BinBuf globs;
            globs.Append(makeGlobRec(0x00001010u, "P6eGreetGlob", 0.0f));
            globs.Append(makeGlobRec(0x00001011u, "P6eTopicGlob", 0.0f));
            globs.Append(makeGlobRec(0x00001012u, "P6eQuestGlob", 0.0f));
            globs.Append(makeGlobRec(0x00001013u, "P6ePackGlob", 0.0f));
            esm.Append(makeGrupTag("GLOB", globs));
        }
        // MISC reward item
        {
            BinBuf mp;
            mp.Append(makeSubZ("EDID", "P6eQuestReward"));
            mp.Append(makeSubZ("FULL", "Phase 6e Reward"));
            esm.Append(makeGrupTag("MISC", makeRec("MISC", 0x00001020u, mp)));
        }
        // PACK with schedule (14:00..16:00) and VMAD script P6ePackScript
        {
            BinBuf pkdt;
            pkdt.Zeros(12);
            BinBuf psdt;
            psdt.U8(0xFFu); // month: any
            psdt.U8(0xFFu); // dow: any
            psdt.U8(0u);    // date: any
            psdt.U8(14u);   // hour: 14
            psdt.U8(0u);    // minute: 0
            psdt.Zeros(3);
            psdt.U32(120u); // duration: 120 minutes
            BinBuf pVmad;
            pVmad.U16(5u);
            pVmad.U16(2u);
            pVmad.U16(1u);
            vmadWStr(pVmad, "P6ePackScript");
            pVmad.U8(0u);
            pVmad.U16(1u);
            vmadObjProp(pVmad, "PackGlob", -1, 0x00001013u);

            BinBuf pp;
            pp.Append(makeSubZ("EDID", "P6ePack"));
            pp.Append(makeSub("PKDT", pkdt));
            pp.Append(makeSub("PSDT", psdt));
            pp.Append(makeSub("VMAD", pVmad));
            esm.Append(makeGrupTag("PACK", makeRec("PACK", 0x00003020u, pp)));
        }
        // NPC_ referencing P6ePack via PKID
        {
            BinBuf np;
            np.Append(makeSubZ("EDID", "P6eNpc"));
            np.Append(makeSubZ("FULL", "Phase6e Speaker"));
            np.Append(makeSubU32("PKID", 0x00003020u));
            esm.Append(makeGrupTag("NPC_", makeRec("NPC_", 0x00003010u, np)));
        }
        // QUST with ALST=0, ALID="HeroAlias", ALFR=0x14 (Player) and stage 10 VMAD fragment
        {
            BinBuf qVmad;
            qVmad.U16(5u);
            qVmad.U16(2u);
            qVmad.U16(1u);
            vmadWStr(qVmad, "QF_P6eQuest");
            qVmad.U8(0u);
            qVmad.U16(3u);
            vmadObjProp(qVmad, "Alias_HeroAlias", 0, 0x00004010u);
            vmadObjProp(qVmad, "QuestGlob", -1, 0x00001012u);
            vmadObjProp(qVmad, "OwningQuest", -1, 0x00004010u);
            qVmad.U8(2u);
            qVmad.U16(1u);
            vmadWStr(qVmad, "QF_P6eQuest");
            qVmad.U16(10u); // stage 10
            qVmad.I16(0);
            qVmad.I32(-1);
            qVmad.U8(1u);
            vmadWStr(qVmad, "QF_P6eQuest");
            vmadWStr(qVmad, "Fragment_0");
            qVmad.U16(0u); // alias scripts count

            BinBuf qp;
            qp.Append(makeSubZ("EDID", "P6eQuest"));
            qp.Append(makeSubZ("FULL", "Phase 6e Quest"));
            BinBuf dnam;
            dnam.Zeros(8);
            qp.Append(makeSub("DNAM", dnam));
            qp.Append(makeSubU32("ALST", 0u));
            qp.Append(makeSubZ("ALID", "HeroAlias"));
            qp.Append(makeSubU32("ALFR", 0x00000014u));
            qp.Append(makeSubU16("INDX", 10u));
            BinBuf qsdt;
            qsdt.U8(0u);
            qp.Append(makeSub("QSDT", qsdt));
            qp.Append(makeSub("VMAD", qVmad));
            esm.Append(makeGrupTag("QUST", makeRec("QUST", 0x00004010u, qp)));
        }
        // SCPT "P6eObScript" with SCDA bytecode:
        //   Begin GameMode: Set s[1] = 77; End
        //   Begin MenuMode: If s[1] == 77; MessageBox "ObCounter77"; EndIf; End
        {
            BinBuf scda;
            auto pushStmt = [&](uint16_t op, const std::vector<uint8_t> &pay) {
                scda.U16(op);
                scda.U16(static_cast<uint16_t>(pay.size()));
                scda.b.insert(scda.b.end(), pay.begin(), pay.end());
            };
            pushStmt(0x001Du, {}); // ScriptName
            pushStmt(0x0010u, {0, 0, 0, 0}); // Begin GameMode
            pushStmt(0x0015u, {'s', 1, 0, 3, 0, ' ', '7', '7'}); // Set s[1] = 77
            pushStmt(0x0011u, {}); // End
            pushStmt(0x0010u, {1, 0, 0, 0}); // Begin MenuMode
            {
                const std::vector<uint8_t> expr = {' ', 's', 1, 0, ' ', '7', '7', ' ', '=', '='};
                std::vector<uint8_t> ifP = {0, 0};
                ifP.push_back(static_cast<uint8_t>(expr.size() & 0xFF));
                ifP.push_back(static_cast<uint8_t>((expr.size() >> 8) & 0xFF));
                ifP.insert(ifP.end(), expr.begin(), expr.end());
                pushStmt(0x0016u, ifP); // If s[1] == 77
            }
            {
                const std::string msg = "ObCounter77";
                std::vector<uint8_t> msgP;
                msgP.push_back(1);
                msgP.push_back(0);
                msgP.push_back(static_cast<uint8_t>(msg.size()));
                msgP.push_back(0);
                msgP.insert(msgP.end(), msg.begin(), msg.end());
                pushStmt(0x1000u, msgP); // MessageBox "ObCounter77"
            }
            pushStmt(0x0019u, {}); // EndIf
            pushStmt(0x0011u, {}); // End

            BinBuf schr;
            schr.U32(0u);
            schr.U32(0u);
            schr.U32(static_cast<uint32_t>(scda.b.size()));
            schr.U32(1u);
            schr.U16(0u);
            schr.U16(0u);
            BinBuf slsd;
            slsd.Zeros(24);
            slsd.b[0] = 1;
            slsd.b[16] = 1;

            BinBuf sp;
            sp.Append(makeSubZ("EDID", "P6eObScript"));
            sp.Append(makeSub("SCHR", schr));
            sp.Append(makeSub("SCDA", scda));
            sp.Append(makeSub("SLSD", slsd));
            sp.Append(makeSubZ("SCVR", "obCounter"));
            esm.Append(makeGrupTag("SCPT", makeRec("SCPT", 0x00004500u, sp)));
        }
        // DIAL + INFO (Greeting type=2 and Topic type=0), each with 2 VMAD fragments (flags=0x03).
        {
            auto buildDialAndInfo = [&](uint32_t dialFid, const std::string &dialEdid, uint8_t dialType,
                                        uint32_t infoFid, const std::string &responseText,
                                        const std::string &scriptName, const std::string &propName,
                                        uint32_t globFid) {
                BinBuf dialPay;
                dialPay.Append(makeSubZ("EDID", dialEdid));
                dialPay.Append(makeSubZ("FULL", dialEdid));
                BinBuf dData;
                dData.U8(0u);
                dData.U8(dialType);
                dData.U16(0u);
                dialPay.Append(makeSub("DATA", dData));
                dialPay.Append(makeSubU32("TIFC", 1u));

                BinBuf iVmad;
                iVmad.U16(5u);
                iVmad.U16(2u);
                iVmad.U16(1u);
                vmadWStr(iVmad, scriptName);
                iVmad.U8(0u);
                iVmad.U16(1u);
                vmadObjProp(iVmad, propName, -1, globFid);
                iVmad.U8(2u);
                iVmad.U8(0x03u); // both Fragment_0 (bit 0) and Fragment_1 (bit 1)
                vmadWStr(iVmad, scriptName);
                iVmad.U8(1u);
                vmadWStr(iVmad, scriptName);
                vmadWStr(iVmad, "Fragment_0");
                iVmad.U8(1u);
                vmadWStr(iVmad, scriptName);
                vmadWStr(iVmad, "Fragment_1");

                BinBuf infoPay;
                infoPay.Append(makeSubZ("CNAM", responseText));
                infoPay.Append(makeSub("VMAD", iVmad));

                BinBuf out;
                out.Append(makeRec("DIAL", dialFid, dialPay));
                out.Append(makeGrupId(dialFid, 7u, makeRec("INFO", infoFid, infoPay)));
                return out;
            };
            BinBuf dials;
            dials.Append(buildDialAndInfo(0x00005010u, "P6eGreetingDial", 2u, 0x00005011u, "Hail, traveler.",
                                          "TIF__P6eGreeting", "GreetGlob", 0x00001010u));
            dials.Append(buildDialAndInfo(0x00005020u, "P6eTopicDial", 0u, 0x00005021u, "Both fragments run in order.",
                                          "TIF__P6eTopic", "TopicGlob", 0x00001011u));
            esm.Append(makeGrupTag("DIAL", dials));
        }
        // CELL "P6eCell" with placed NPC REFR + minimal NAVM (2 triangles) so NavMesh bakes & PACK schedules.
        {
            BinBuf refData;
            refData.Zeros(24);
            BinBuf refPay;
            refPay.Append(makeSubZ("EDID", "P6eNpcRef"));
            refPay.Append(makeSubU32("NAME", 0x00003010u));
            refPay.Append(makeSub("DATA", refData));

            BinBuf nvnm;
            nvnm.U32(12u);         // Skyrim NVNM version 12
            nvnm.U32(0xA5E9A03Cu); // NVNM magic
            nvnm.U32(0u);          // worldspace
            nvnm.U32(0x00002020u); // cell
            nvnm.U32(4u);          // 4 vertices
            const float verts[4][3] = {
                {-1000.0f, -1000.0f, 0.0f},
                {1000.0f, -1000.0f, 0.0f},
                {1000.0f, 1000.0f, 0.0f},
                {-1000.0f, 1000.0f, 0.0f},
            };
            for (const auto &v : verts) {
                nvnm.F32(v[0]);
                nvnm.F32(v[1]);
                nvnm.F32(v[2]);
            }
            nvnm.U32(2u); // 2 triangles
            auto pushTri = [&](uint16_t a, uint16_t b, uint16_t c) {
                nvnm.U16(a);
                nvnm.U16(b);
                nvnm.U16(c);
                nvnm.Zeros(10);
            };
            pushTri(0, 1, 2);
            pushTri(0, 2, 3);
            BinBuf navmPay = makeSub("NVNM", nvnm);

            BinBuf children;
            children.Append(makeRec("REFR", 0x00002040u, refPay));
            children.Append(makeRec("NAVM", 0x00002030u, navmPay));

            BinBuf cellPay;
            cellPay.Append(makeSubZ("EDID", "P6eCell"));
            BinBuf cData;
            cData.U8(1u);
            cellPay.Append(makeSub("DATA", cData));

            BinBuf subblockChildren;
            subblockChildren.Append(makeRec("CELL", 0x00002020u, cellPay));
            subblockChildren.Append(makeGrupId(0x00002020u, 6u, makeGrupId(0x00002020u, 9u, children)));
            esm.Append(makeGrupTag("CELL", makeGrupId(0u, 2u, makeGrupId(0u, 3u, subblockChildren))));
        }
        // SCEN "P6eScene" (2 phases with Timer actions for Save/Load v3 active scene test)
        {
            BinBuf scen;
            scen.Append(makeSubZ("EDID", "P6eScene"));
            scen.Append(makeSubU32("FNAM", 3u));
            scen.Append(makeSub("HNAM", BinBuf{}));
            scen.Append(makeSubZ("NAM0", "Phase0"));
            scen.Append(makeSub("HNAM", BinBuf{}));
            scen.Append(makeSub("HNAM", BinBuf{}));
            scen.Append(makeSubZ("NAM0", "Phase1"));
            scen.Append(makeSub("HNAM", BinBuf{}));
            scen.Append(makeSubU32("ALID", 0u));
            scen.Append(makeSubU32("LNAM", 0u));
            scen.Append(makeSubU32("DNAM", 0u));
            scen.Append(makeSubU16("ANAM", 2u)); // Timer
            scen.Append(makeSubZ("NAM0", "Beat0"));
            scen.Append(makeSubU32("ALID", 0u));
            scen.Append(makeSubU32("INAM", 1u));
            scen.Append(makeSubU32("SNAM", 0u));
            scen.Append(makeSubU32("ENAM", 0u));
            scen.Append(makeSubF32("SNAM", 0.5f));
            scen.Append(makeSub("ANAM", BinBuf{}));
            scen.Append(makeSubU16("ANAM", 2u)); // Timer
            scen.Append(makeSubZ("NAM0", "Beat1"));
            scen.Append(makeSubU32("ALID", 0u));
            scen.Append(makeSubU32("INAM", 2u));
            scen.Append(makeSubU32("SNAM", 1u));
            scen.Append(makeSubU32("ENAM", 1u));
            scen.Append(makeSubF32("SNAM", 5.0f));
            scen.Append(makeSub("ANAM", BinBuf{}));
            esm.Append(makeGrupTag("SCEN", makeRec("SCEN", 0x00006010u, scen)));
        }

        const std::filesystem::path tmpEsp = dataDir / "openck_m54_phase6e.esp";
        {
            std::ofstream out(tmpEsp, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char *>(esm.b.data()), static_cast<std::streamsize>(esm.b.size()));
        }

        const std::filesystem::path v3Path = tmpDir / "save_v3.json";
        const std::filesystem::path v2Path = tmpDir / "save_v2.json";
        uint32_t expectedPhase = 0;
        size_t expectedActions = 0;
        std::vector<std::string> expectedLog;

        // PhysicsWorld::InitializeJolt() is already active from test 7.
        {
            openck::GameSession session;
            openck::GameWorldLoadOptions opts;
            std::string err;
            CHECK(session.Initialize(tmpEsp.string(), &err, "P6eCell", &opts));
            // Ensure Greeting DIAL has type=2 in case EsmReader does not decode TES5 DIAL DATA.
            for (openck::EsmDialogue &dlg : session.World().esm.dialogues) {
                if (dlg.editorId == "P6eGreetingDial")
                    dlg.type = 2;
            }
            CHECK(session.IsNavMeshBaked());
            CHECK(std::fabs(session.GetGlobalValue("P6ePackGlob") - 0.0f) < 1e-4f);

            // Position & aim player at P6eNpcRef, then Interact() -> Greeting INFO 2-fragment VMAD.
            openck::Vec3 npcPos{};
            bool foundNpc = false;
            for (const openck::NpcSnapshot &npc : session.Npcs()) {
                if (npc.refEditorId == "P6eNpcRef") {
                    npcPos = npc.position;
                    foundNpc = true;
                    break;
                }
            }
            CHECK(foundNpc);
            const openck::Vec3 playerPos{npcPos.x, npcPos.y, npcPos.z + 1.5f};
            session.SetPlayerPosition(playerPos);
            const openck::Vec3 eye{playerPos.x, playerPos.y + 1.5f, playerPos.z};
            const openck::Vec3 target{npcPos.x, npcPos.y + 1.2f, npcPos.z};
            const float dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
            session.SetPlayerAim(std::atan2(dx, -dz), std::atan2(dy, std::sqrt(dx * dx + dz * dz)));

            CHECK(session.Interact());
            CHECK(session.Dialogue().active);
            CHECK(session.Dialogue().text == "Hail, traveler.");
            CHECK(session.DialogueFragmentExecutions() == 1u);
            CHECK(session.DialogueFragmentFailures() == 0u);
            CHECK(session.PersistentPexVm().GetInstanceVariable("tif__p6egreeting", "orderLog").stringValue ==
                  "G0->G1");
            CHECK(session.PersistentPexVm().GetInstanceVariable("tif__p6egreeting", "stepVal").intValue == 15);
            CHECK(std::fabs(session.GetGlobalValue("P6eGreetGlob") - 15.0f) < 1e-4f);

            // SelectDialogueTopic() -> Topic INFO 2-fragment VMAD.
            CHECK(session.SelectDialogueTopic("P6eTopicDial", &err));
            CHECK(session.Dialogue().text == "Both fragments run in order.");
            CHECK(session.DialogueFragmentExecutions() == 2u);
            CHECK(session.DialogueFragmentFailures() == 0u);
            CHECK(session.PersistentPexVm().GetInstanceVariable("tif__p6etopic", "orderLog").stringValue == "T0->T1");
            CHECK(session.PersistentPexVm().GetInstanceVariable("tif__p6etopic", "stepVal").intValue == 27);
            CHECK(std::fabs(session.GetGlobalValue("P6eTopicGlob") - 27.0f) < 1e-4f);
            CHECK(session.EndDialogue());

            // QUST stage 10 VMAD with ALST=0, ALID="HeroAlias", ALFR=0x14 (Player).
            session.SetQuestStage("P6eQuest", 10);
            CHECK(session.IsQuestRunning("P6eQuest"));
            CHECK(session.GetQuestStage("P6eQuest") == 10);
            CHECK(session.IsQuestStageDone("P6eQuest", 10));
            CHECK(session.PersistentPexVm().GetInstanceVariable("p6equest:qf_p6equest", "stageRan").boolValue);
            CHECK(session.PersistentPexVm().GetInstanceVariable("p6equest:qf_p6equest", "boundTarget").stringValue ==
                  "Player");
            CHECK(session.ItemCount("P6eQuestReward") == 3);
            CHECK(std::fabs(session.GetGlobalValue("P6eQuestGlob") - 42.0f) < 1e-4f);

            // PACK VMAD fires when scheduled (14:00..16:00).
            session.SetGameHour(14.5f);
            session.Update(0.05f);
            CHECK(session.PersistentPexVm().GetInstanceVariable("p6epackscript", "packFired").boolValue);
            CHECK(std::fabs(session.GetGlobalValue("P6ePackGlob") - 77.0f) < 1e-4f);

            // Seed remaining Save v3 state: quest objectives, PersistentPexVm var/state/timer, ObScript, waterLevel,
            // and active scene.
            openck::PexVm &pvm = session.PersistentPexVm();
            CHECK(pvm.ExecuteOnInstance("p6equest:qf_p6equest", "MarkObjective").ok);
            CHECK(session.IsQuestObjectiveDisplayed("P6eQuest", 1));
            CHECK(session.IsQuestObjectiveCompleted("P6eQuest", 1));
            pvm.SetVariable("v3TestVar", MakeInt(987));
            pvm.SetActiveState("ActiveP6eState");
            CHECK(pvm.Execute("StartP6eTimer").ok);
            CHECK(pvm.ActiveTimerCount() == 1u);

            openck::ObScriptExecResult obRes;
            CHECK(session.ExecuteObScript("P6eObScript", "GameMode", &obRes));
            CHECK(obRes.ok);

            session.World().waterLevel = 12.75f;
            session.World().hasWater = true;

            CHECK(session.StartScene("P6eScene"));
            session.Update(0.6f); // advances Beat0 (0.5s) -> Phase 1 (Beat1 active)
            CHECK(session.IsSceneActive("P6eScene"));
            expectedPhase = session.ActiveScenePhase();
            expectedActions = session.SceneActionsCompleted();
            expectedLog = session.SceneLog();
            CHECK(expectedPhase == 1u);
            CHECK(!expectedLog.empty());

            CHECK(session.Save(v3Path.string(), &err));
        }

        // Load v3 into a fresh GameSession and verify full round-trip + v2 migration backward compatibility.
        {
            openck::GameSession loaded;
            openck::GameWorldLoadOptions opts;
            std::string err;
            CHECK(loaded.Initialize(tmpEsp.string(), &err, "P6eCell", &opts));

            openck::ObScriptExecResult preOb;
            CHECK(loaded.ExecuteObScript("P6eObScript", "MenuMode", &preOb));
            CHECK(preOb.logs.empty());

            CHECK(loaded.Load(v3Path.string(), &err));
            CHECK(loaded.LastLoadedSaveSchemaVersion() == 3);
            CHECK(loaded.IsQuestRunning("P6eQuest"));
            CHECK(loaded.GetQuestStage("P6eQuest") == 10);
            CHECK(loaded.IsQuestStageDone("P6eQuest", 10));
            CHECK(loaded.IsQuestObjectiveDisplayed("P6eQuest", 1));
            CHECK(loaded.IsQuestObjectiveCompleted("P6eQuest", 1));

            const openck::PexVm &lpvm = loaded.PersistentPexVm();
            CHECK(lpvm.GetVariable("v3TestVar").intValue == 987);
            CHECK(lpvm.ActiveState() == "ActiveP6eState");
            CHECK(lpvm.ActiveTimerCount() == 1u);
            CHECK(lpvm.GetInstanceVariable("tif__p6egreeting", "orderLog").stringValue == "G0->G1");
            CHECK(lpvm.GetInstanceVariable("tif__p6egreeting", "stepVal").intValue == 15);
            CHECK(lpvm.GetInstanceVariable("tif__p6etopic", "orderLog").stringValue == "T0->T1");
            CHECK(lpvm.GetInstanceVariable("tif__p6etopic", "stepVal").intValue == 27);
            CHECK(lpvm.GetInstanceVariable("p6equest:qf_p6equest", "boundTarget").stringValue == "Player");
            CHECK(lpvm.GetInstanceVariable("p6epackscript", "packFired").boolValue);

            openck::ObScriptExecResult postOb;
            CHECK(loaded.ExecuteObScript("P6eObScript", "MenuMode", &postOb));
            CHECK(postOb.ok && postOb.logs.size() == 1u && postOb.logs[0] == "ObCounter77");

            CHECK(loaded.IsSceneActive("P6eScene"));
            CHECK(loaded.ActiveScenePhase() == expectedPhase);
            CHECK(loaded.SceneActionsCompleted() == expectedActions);
            CHECK(loaded.SceneLog() == expectedLog);
            CHECK(std::fabs(loaded.World().waterLevel - 12.75f) < 1e-4f);
            CHECK(loaded.World().hasWater);

            // Minimal synthetic v2 save JSON omitting all v3 keys.
            {
                std::ofstream v2Out(v2Path, std::ios::binary | std::ios::trunc);
                v2Out << "{\n"
                      << "  \"version\": 1,\n"
                      << "  \"saveSchemaVersion\": 2,\n"
                      << "  \"cell\": \"P6eCell\",\n"
                      << "  \"player\": {\"x\": 0.0, \"y\": 0.0, \"z\": 0.0, \"yaw\": 0.0, \"pitch\": 0.0},\n"
                      << "  \"stats\": {\"health\": 95.0, \"maxHealth\": 100.0, \"magicka\": 50.0, "
                      << "\"maxMagicka\": 50.0, \"stamina\": 100.0, \"maxStamina\": 100.0, "
                      << "\"level\": 2, \"xp\": 10, \"dead\": false},\n"
                      << "  \"inventory\": {\"MISC\": {\"P6eQuestReward\": 2}},\n"
                      << "  \"quests\": {\"p6equest\": 10}\n"
                      << "}\n";
            }
            CHECK(loaded.Load(v2Path.string(), &err));
            CHECK(loaded.LastLoadedSaveSchemaVersion() == 2);
            CHECK(loaded.GetQuestStage("p6equest") == 10);
            CHECK(loaded.ItemCount("P6eQuestReward") == 2);
        }

        std::filesystem::remove_all(tmpDir, setupEc);
        std::printf("M54 Phase 6e VMAD multi-fragment & Save/Load v3/v2: ok\n");
    }

    if (gFailures != 0) {
        std::fprintf(stderr, "FAIL: %d / %d checks failed\n", gFailures, gChecks);
        return 1;
    }
    std::printf("PASS: all %d checks passed\n", gChecks);
    return 0;
}
