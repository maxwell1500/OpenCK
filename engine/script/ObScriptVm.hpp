// OpenCK Phase 6c: Zero-Qt TES4/FO3/FNV ObScript SCDA bytecode + SCTX source VM.
#pragma once

#include "io/EsmReader.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace openck {

// Host callbacks wired by GameSession (or mock harnesses in tests).
struct ObScriptHost {
    std::function<std::string(uint32_t formId)> resolveFormId;
    std::function<void(const std::string &questId, int stage)> setStage;
    std::function<int(const std::string &questId)> getStage;
    std::function<bool(const std::string &questId, int stage)> getStageDone;
    std::function<void(const std::string &questId)> startQuest;
    std::function<void(const std::string &questId)> stopQuest;
    std::function<void(const std::string &questId)> completeQuest;
    std::function<bool(const std::string &questId)> isQuestRunning;
    std::function<bool(const std::string &questId)> isQuestCompleted;
    std::function<void(const std::string &questId, int objective, bool displayed)> setObjectiveDisplayed;
    std::function<void(const std::string &questId, int objective, bool completed)> setObjectiveCompleted;
    std::function<bool(const std::string &questId, int objective)> getObjectiveDisplayed;
    std::function<bool(const std::string &questId, int objective)> getObjectiveCompleted;

    std::function<bool(const std::string &targetRef, const std::string &itemId, int count)> addItem;
    std::function<bool(const std::string &targetRef, const std::string &itemId, int count)> removeItem;
    std::function<int(const std::string &targetRef, const std::string &itemId)> getItemCount;

    std::function<double(const std::string &name)> getGlobal;
    std::function<void(const std::string &name, double value)> setGlobal;
    std::function<double(const std::string &ref, uint32_t varIndex)> getRefVar;
    std::function<void(const std::string &ref, uint32_t varIndex, double value)> setRefVar;

    std::function<float(const std::string &targetRef, const std::string &avName)> getAv;
    std::function<float(const std::string &targetRef, const std::string &avName)> getBaseAv;
    std::function<void(const std::string &targetRef, const std::string &avName, float value)> setAv;
    std::function<void(const std::string &targetRef, const std::string &avName, float delta)> modAv;
    std::function<void(const std::string &targetRef, const std::string &avName, float delta)> damageAv;
    std::function<void(const std::string &targetRef, const std::string &avName, float delta)> restoreAv;

    std::function<void(const std::string &targetRef, bool disabled)> setDisabled;
    std::function<bool(const std::string &targetRef)> isDisabled;
    std::function<void(const std::string &targetRef, bool locked)> setLocked;
    std::function<bool(const std::string &targetRef)> isLocked;
    std::function<void(const std::string &targetRef, bool open)> setOpen;
    std::function<bool(const std::string &targetRef)> isOpen;

    std::function<void(const std::string &targetRef)> kill;
    std::function<void(const std::string &targetRef)> resurrect;
    std::function<bool(const std::string &targetRef)> isDead;
    std::function<void(const std::string &targetRef, const std::string &target)> startCombat;
    std::function<void(const std::string &targetRef)> stopCombat;
    std::function<bool(const std::string &targetRef)> isInCombat;
    std::function<bool(const std::string &targetRef, const std::string &spellId)> addSpell;
    std::function<bool(const std::string &targetRef, const std::string &spellId)> removeSpell;
    std::function<bool(const std::string &targetRef, const std::string &itemId)> equipItem;
    std::function<bool(const std::string &targetRef, const std::string &itemId)> unequipItem;
    std::function<void(const std::string &targetRef, float scale)> setScale;
    std::function<void(const std::string &targetRef, const std::string &factionId, int rank)> addToFaction;
    std::function<void(const std::string &targetRef, const std::string &factionId)> removeFromFaction;
    std::function<bool(const std::string &targetRef, const std::string &factionId)> isInFaction;
    std::function<bool(const std::string &targetRef, const std::string &cellId)> getInCell;

    std::function<void(const std::string &targetRef, const std::string &destRef)> moveTo;
    std::function<float(const std::string &targetRef, const std::string &otherRef)> getDistance;
    std::function<void(const std::string &targetRef, const std::string &formId, int count)> placeAtMe;
    std::function<void(const std::string &targetRef, const std::string &actorRef)> activate;
    std::function<void(const std::string &soundId)> playSound;
    std::function<void(const std::string &topicId)> addTopic;
    std::function<void(const std::string &text)> showMessage;
    std::function<void(int amount)> rewardXp;
    std::function<float()> getSecondsPassed;
    std::function<int()> getRandomPercent;
    std::function<bool()> menuMode;
    std::function<bool(const std::string &targetRef, const std::string &command,
                       const std::vector<std::string> &args)>
        executeCommand;
};

struct ObScriptDecodeSummary {
    uint32_t statementsDecoded = 0;
    uint32_t invalidScripts = 0;
    std::set<uint16_t> opcodesSeen;
};

struct ObScriptExecResult {
    bool ok = false;
    bool returned = false;
    uint64_t statementsExecuted = 0;
    uint64_t unknownOpcodes = 0;
    std::vector<std::string> logs;
    std::string error;
};

struct ObScriptInstance {
    std::string scriptId;
    std::string ownerRef;
    EsmObScriptData data;
    std::map<uint32_t, double> varsByIndex;
    std::map<std::string, uint32_t> varNameToIndex;
    std::map<uint32_t, std::string> refHandlesByIndex;

    void InitFromData(const std::string &id, const std::string &owner, const EsmObScriptData &script);
    double GetVar(const std::string &name) const;
    void SetVar(const std::string &name, double value);
};

class ObScriptVm {
public:
    static bool ValidateBytecode(const EsmObScriptData &data, ObScriptDecodeSummary *summary = nullptr,
                                 std::string *error = nullptr);
    static const char *BlockTypeName(uint16_t blockType);
    static const char *ActorValueName(uint16_t avCode);

    static ObScriptExecResult Execute(const EsmObScriptData &script, const ObScriptHost &host,
                                      const std::string &selfRef = std::string(),
                                      const std::string &blockFilter = std::string(),
                                      const std::string &actionRef = std::string());

    static ObScriptExecResult ExecuteInstance(ObScriptInstance &instance, const ObScriptHost &host,
                                              const std::string &blockFilter = std::string("GameMode"),
                                              const std::string &actionRef = std::string());
};

} // namespace openck
