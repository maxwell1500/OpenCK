// OpenCK v3.0: clean-room TES3 SCPT record parser and lightweight MWScript interpreter.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace openck {

struct MwScriptRecord {
    bool present = false;
    bool deleted = false;
    std::string id;
    uint32_t numShorts = 0;
    uint32_t numLongs = 0;
    uint32_t numFloats = 0;
    uint32_t scriptDataSize = 0;
    uint32_t stringTableSize = 0;
    std::vector<std::string> varNames;
    std::vector<uint8_t> compiled;
    std::string source;
};

bool ParseMwScriptRecord(const uint8_t *payload, size_t size, MwScriptRecord &out, std::string &error);

struct MwScriptHost {
    std::function<bool(const std::string &, int)> journal;
    std::function<bool(const std::string &)> addTopic;
    std::function<void(const std::string &)> messageBox;
    std::function<bool(const std::string &, int)> addItem;
    std::function<bool(const std::string &, int)> removeItem;
    std::function<int(const std::string &)> getJournalIndex;
    std::function<int(const std::string &)> getItemCount;
    std::function<int()> menuMode;
    std::function<bool(const std::string &, bool)> setRefEnabled;
    std::function<bool(const std::string &)> unlockRef;
    std::function<void()> goodbye;
    std::function<int()> getPlayerLevel;
    std::function<int()> getPlayerHealthPercent;
    std::function<int()> getPlayerCrimeLevel;
    std::function<int()> getRandom100;
    std::function<int(const std::string &)> getGlobalInt;
    std::function<double(const std::string &)> getDistance;
    std::function<double()> getSecondsPassed;
    std::function<bool(const std::string &)> startScript;
    std::function<bool(const std::string &)> stopScript;
    std::function<void(const std::string &)> playSound;
    std::function<bool(const std::string &)> addSpell;
    std::function<bool(const std::string &)> removeSpell;

    // Extended TES3 command/expression hooks. Hosts may leave these unset.
    // Generic expression function: receives lower-case name and stringified args.
    std::function<bool(const std::string &name, const std::vector<std::string> &args, double &out)> evaluateFunction;
    // String-returning expression functions (e.g. GetRace).
    std::function<bool(const std::string &name, const std::vector<std::string> &args, std::string &out)>
        evaluateStringFunction;
    // Target-prefixed expression forms ("Ref"->GetDisabled, Fargoth->GetPos x).
    std::function<bool(const std::string &target, const std::string &name,
                       const std::vector<std::string> &args, double &out)>
        evaluateFunctionOnTarget;
    std::function<bool(const std::string &target, const std::string &name,
                       const std::vector<std::string> &args, std::string &out)>
        evaluateStringFunctionOnTarget;
    // Local variable on another reference ("Ref".local).
    std::function<double(const std::string &ref, const std::string &local)> getRefLocal;
    std::function<bool(const std::string &ref, const std::string &local, double value)> setRefLocal;
    // Indexed variants used by the compiled SCDT fallback, which stores local
    // slot numbers rather than names.
    std::function<bool(const std::string &ref, int index, bool isFloat, double &out)> getRefLocalIndexed;
    std::function<bool(const std::string &ref, int index, bool isFloat, double value)> setRefLocalIndexed;
    // Generic statement command with optional target ref ("" = script self/player).
    std::function<bool(const std::string &target, const std::string &command,
                       const std::vector<std::string> &args)>
        executeCommand;
    // Global (GLOB/engine) variable access for Set and expression identifiers.
    std::function<bool(const std::string &name, double &out)> getGlobal;
    std::function<bool(const std::string &name, double value)> setGlobal;
};

struct MwScriptResult {
    bool ok = true;
    std::string error;
    int statements = 0;
    int unsupported = 0;
    std::vector<std::string> messages;
    std::map<std::string, double> locals;
};

class MwScript {
public:
    static MwScriptResult Execute(const std::string &source, MwScriptHost &host,
                                  const std::map<std::string, double> *initialLocals = nullptr);
    static MwScriptResult ExecuteRecord(const MwScriptRecord &record, MwScriptHost &host,
                                        const std::map<std::string, double> *initialLocals = nullptr);
    // Executes the SCDT bytecode stream when source text is absent (or directly).
    static MwScriptResult ExecuteCompiled(const MwScriptRecord &record, MwScriptHost &host,
                                          const std::map<std::string, double> *initialLocals = nullptr);
};

} // namespace openck
