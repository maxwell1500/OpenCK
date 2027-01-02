// OpenCK v3.0: zero-Qt Papyrus PEX 3.1/3.2 (Skyrim) / 3.9 (Fallout 4) / 3.12 (Starfield) reader, disassembler and bytecode VM.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace openck {

class GameSession;

// Runtime/decode value. Ident and String both resolve their string-table entry
// into stringValue; Ident keeps the identifier tag for operands.
struct PexValue {
    enum class Type : uint8_t { Null = 0, Ident = 1, String = 2, Int = 3, Float = 4, Bool = 5, Object = 6, Array = 7, Struct = 8 };

    Type type = Type::Null;
    int32_t intValue = 0;
    float floatValue = 0.0f;
    bool boolValue = false;
    std::string stringValue;
    std::string structTypeName;
    std::shared_ptr<std::vector<PexValue>> arrayValue;
    std::shared_ptr<std::map<std::string, PexValue>> structValue;
};

struct PexInstruction {
    uint8_t opcode = 0;
    std::vector<PexValue> args; // flattened operands (vararg count + arguments included)
    uint32_t sourceLine = 0;
};

struct PexFunction {
    std::string name;
    std::string returnType;
    std::string docString;
    uint32_t userFlags = 0;
    uint8_t flags = 0; // bit0 global, bit1 native
    std::vector<std::pair<std::string, std::string>> params; // name, type
    std::vector<std::pair<std::string, std::string>> locals; // name, type
    std::vector<PexInstruction> instructions;
    std::vector<uint32_t> lineNumbers;
};

struct PexVariable {
    std::string name;
    std::string typeName;
    uint32_t userFlags = 0;
    PexValue initialValue;
    bool constFlag = false; // FO4 (PEX 3.9)
};

struct PexStructMember {
    std::string name;
    std::string typeName;
    uint32_t userFlags = 0;
    PexValue initialValue;
    bool constFlag = false; // FO4 (PEX 3.9)
    std::string docString;
};

struct PexStructInfo {
    std::string name;
    std::vector<PexStructMember> members;
};

struct PexProperty {
    std::string name;
    std::string typeName;
    std::string docString;
    uint32_t userFlags = 0;
    uint8_t flags = 0; // bit0 read, bit1 write, bit2 autovar
    std::string autoVarName;
    bool hasGetter = false;
    bool hasSetter = false;
    PexFunction getter;
    PexFunction setter;
};

struct PexState {
    std::string name;
    std::vector<PexFunction> functions;
};

struct PexObject {
    std::string name;
    std::string parentClassName;
    std::string docString;
    std::string autoStateName;
    uint32_t userFlags = 0;
    bool constFlag = false; // FO4 (PEX 3.9)
    std::vector<PexStructInfo> structs; // FO4 (PEX 3.9) / Starfield (PEX 3.12) per-object struct definitions
    std::vector<std::string> guards;    // Starfield (PEX 3.12) guard declarations
    std::vector<PexVariable> variables;
    std::vector<PexProperty> properties;
    std::vector<PexState> states;

    const PexFunction *FindFunction(const std::string &functionName, const std::string &stateName = std::string()) const;
};

struct PexDebugFunction {
    std::string objectName;
    std::string stateName;
    std::string functionName;
    uint8_t functionType = 0;
    std::vector<uint16_t> lineNumbers;
};

struct PexUserFlag {
    std::string name;
    uint8_t flagIndex = 0;
};

struct PexScript {
    uint32_t magic = 0;
    uint8_t majorVersion = 0;
    uint8_t minorVersion = 0;
    uint16_t gameId = 0;
    uint64_t compilationTime = 0;
    std::string sourceFileName;
    std::string userName;
    std::string machineName;
    std::vector<std::string> strings;
    bool hasDebugInfo = false;
    uint64_t modificationTime = 0;
    std::vector<PexDebugFunction> debugFunctions;
    std::vector<PexUserFlag> userFlags;
    std::vector<PexObject> objects;
    // Parse statistics for reporting (not part of the on-disk data).
    uint64_t functionCount = 0;
    uint64_t instructionCount = 0;
    uint64_t unsupportedOpcodeCount = 0;
    std::map<uint8_t, uint64_t> opcodeCounts;
};

// Host callbacks wired by GameSession (or supplied directly in tests).
struct PexHost {
    std::function<void(const std::string &)> showMessage;
    std::function<void(const std::string &)> trace;
    std::function<void(const std::string &, int)> setStage;
    std::function<int(const std::string &)> getStage;
    std::function<bool(const std::string &, int)> getStageDone;
    std::function<bool(const std::string &, int)> addItem;
    std::function<bool(const std::string &, int)> removeItem;
    std::function<int(const std::string &)> getItemCount;
    std::function<void(const std::string &, float)> modActorValue;
    std::function<float(const std::string &)> getActorValue;
    // Resolve external PEX script by object/script name (without .pex extension).
    std::function<bool(const std::string &scriptName, PexScript &out)> resolveScript;
    // Optional catch-all for native calls not handled by the built-ins above.
    std::function<PexValue(const std::string &, const std::string &, const PexValue &, const std::vector<PexValue> &)>
        callNative;
};

struct PexExecutionResult {
    bool ok = false;
    bool watchdogTripped = false;
    bool stoppedByDebugger = false;
    bool latentSuspended = false;
    PexValue returnValue;
    uint64_t instructionsExecuted = 0;
    uint64_t instructionLimit = 0;
    uint64_t unsupportedOpcodes = 0;
    uint64_t unknownNativeCalls = 0;
    std::vector<std::string> logs;
    std::string error;
};

enum class PexDebugAction {
    Continue = 0,
    Step,
    StepOver,
    StepOut,
    Stop,
};

struct PexDebugFrame {
    std::string objectName;
    std::string stateName;
    std::string functionName;
    uint32_t sourceLine = 0;
    size_t pc = 0;
    std::map<std::string, std::string> locals;
};

class PexVm {
public:
    PexVm();
    ~PexVm();
    PexVm(const PexVm &) = delete;
    PexVm &operator=(const PexVm &) = delete;

    static bool Parse(const uint8_t *data, size_t size, PexScript &out, std::string &error);
    static bool ParseFile(const std::string &path, PexScript &out, std::string &error);
    static const char *OpcodeName(uint8_t opcode, uint8_t minorVersion = 9);
    static std::string DisassembleScript(const PexScript &script);

    bool Load(const uint8_t *data, size_t size, std::string *error = nullptr);
    bool LoadFile(const std::string &path, std::string *error = nullptr);
    bool LoadScript(PexScript script, std::string *error = nullptr);
    // Register an external/parent/peer script available for CALLMETHOD/CALLPARENT/CALLSTATIC/IS/CAST.
    void RegisterScript(PexScript script);
    // Ensure a runtime instance exists bound to className (defaults to primary loaded object).
    bool EnsureInstance(const std::string &instanceKey, const std::string &className = std::string());
    void Clear();
    const PexScript &Script() const { return mScript; }
    PexScript &Script() { return mScript; }

    void SetHost(PexHost host);
    const PexHost &Host() const { return mHost; }
    void SetInstructionLimit(uint64_t limit);
    uint64_t InstructionLimit() const { return mInstructionLimit; }

    PexExecutionResult Execute(const std::string &functionName = std::string("Fragment_0"),
                               const std::string &stateName = std::string(),
                               const std::vector<PexValue> &args = std::vector<PexValue>());
    PexExecutionResult ExecuteOnInstance(const std::string &instanceKey,
                                         const std::string &functionName = std::string("Fragment_0"),
                                         const std::string &stateName = std::string(),
                                         const std::vector<PexValue> &args = std::vector<PexValue>());
    // Advance latent Utility.Wait coroutines and RegisterFor[Single]Update timers.
    // Returns number of latent waits/timers resumed or dispatched.
    size_t Tick(float deltaSeconds);
    PexExecutionResult DispatchEvent(const std::string &eventName,
                                     const std::vector<PexValue> &args = std::vector<PexValue>(),
                                     const std::string &instanceKey = std::string());
    size_t PendingLatentCount() const;
    size_t ActiveTimerCount() const;

    void ClearState();
    void SetVariable(const std::string &name, const PexValue &value);
    PexValue GetVariable(const std::string &name) const;
    void SetInstanceVariable(const std::string &instanceKey, const std::string &name, const PexValue &value);
    PexValue GetInstanceVariable(const std::string &instanceKey, const std::string &name) const;
    std::string ActiveState(const std::string &instanceKey = std::string()) const;
    void SetActiveState(const std::string &stateName, const std::string &instanceKey = std::string());
    bool IsGuardLocked(const std::string &guardName, const std::string &instanceKey = std::string()) const;

    struct InstanceStateSnapshot {
        std::string key;
        std::string className;
        std::string activeState;
        std::map<std::string, PexValue> variables;
        std::map<std::string, std::string> varTypes;
        std::vector<std::string> lockedGuards;
    };
    struct TimerSnapshot {
        std::string instanceKey;
        std::string eventName;
        float interval = 0.0f;
        float remaining = 0.0f;
        bool repeating = false;
    };
    struct StateSnapshot {
        std::string primaryInstanceKey;
        std::vector<InstanceStateSnapshot> instances;
        std::vector<TimerSnapshot> timers;
    };
    StateSnapshot SnapshotState() const;
    void RestoreState(const StateSnapshot &snapshot);

    // Live debugging hooks (zero-Qt): breakpoints, stepping, and local inspection.
    using DebugCallback = std::function<PexDebugAction(const PexDebugFrame &)>;
    void SetDebugCallback(DebugCallback callback);
    void AddBreakpoint(const std::string &scriptName, uint32_t line);
    void RemoveBreakpoint(const std::string &scriptName, uint32_t line);
    void ClearBreakpoints();
    bool HasBreakpoint(const std::string &scriptName, uint32_t line) const;
    void RequestStep();

    std::string Disassemble() const { return DisassembleScript(mScript); }

private:
    struct Impl;
    friend struct PexExecutionContext;
    std::unique_ptr<Impl> mImpl;
    PexScript mScript;
    PexHost mHost;
    uint64_t mInstructionLimit = 100000;
    DebugCallback mDebugCallback;
    std::map<std::string, std::vector<uint32_t>> mBreakpoints;
    bool mStepping = false;
};

// Connects PEX host natives to GameSession quest stages, inventory, messages and actor values.
PexHost MakeGameSessionPexHost(GameSession &session);

} // namespace openck
