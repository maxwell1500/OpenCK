// OpenCK v3.0: zero-Qt TES3 dialogue filters, scene topics and journal entry lookup.
#pragma once

#include "io/EsmReader.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace openck {

struct DialogueActor {
    std::string refEditorId;
    std::string baseEditorId;
    std::string name;
    std::string raceEditorId;
    std::string classEditorId;
    std::string factionEditorId;
    std::string scriptEditorId;
    bool female = false;
    int disposition = 50;
    int rank = 0;
    int level = 1;
    std::map<std::string, int> locals; // script locals when known (empty = no script locals)
};

struct DialogueWorldState {
    std::string activeCellName;
    std::string activeCellEditorId;
    std::string playerName = "Adventurer";
    std::string playerRace = "Imperial";
    std::string playerRaceId; // TES3 race record id (same-race SCVR checks)
    std::string playerClass = "Adventurer";
    std::string playerFaction;
    bool playerFemale = false;
    int playerFactionRank = 0;
    int playerLevel = 1;
    int playerHealthPercent = 100;
    int playerMagicka = 50;
    int playerFatigue = 100;
    int playerClothingMod = 100;
    int playerCrimeLevel = 0;
    int playerReputation = 0;
    bool talkedToPlayer = false;
    bool detected = true;
    int choice = -1;
    std::map<std::string, int> journalStages;
    std::map<std::string, int> globals;
    std::map<std::string, int> itemCounts;
    std::map<std::string, int> deadCounts;
};

class DialogueSystem {
public:
    void SetPlugin(const EsmPlugin *esm);
    const EsmPlugin *Plugin() const { return mEsm; }
    // Reads INFO payloads lazily by file offset on first use (Morrowind.esm stays low in RAM).
    bool EnsureLoaded(std::string *error = nullptr);
    bool IsLoaded() const { return mLoaded; }

    static bool EvaluateCondition(const EsmDialogueCondition &condition, const DialogueActor &actor,
                                  const DialogueWorldState &world);
    static bool MatchesInfo(const EsmDialogueInfo &info, const DialogueActor &actor,
                            const DialogueWorldState &world);
    static std::string FormatText(const std::string &text, const DialogueActor &actor,
                                  const DialogueWorldState &world);

    const EsmDialogue *FindDialogue(const std::string &editorId) const;
    // First INFO matching in any Greeting DIAL (type 2), greetings in topic-id order.
    std::string FindGreeting(const DialogueActor &actor, const DialogueWorldState &world,
                             std::string *greetingTopic = nullptr, std::string *resultScriptOut = nullptr);
    // First matching INFO for a topic (type 0) or other DIAL record.
    bool FindResponse(const std::string &topic, const DialogueActor &actor, const DialogueWorldState &world,
                      std::string &textOut, std::string &resultScriptOut, std::string *infoIdOut = nullptr);
    // Clickable topics with a matching INFO, ranked by mention in preferredText and actor-specific entries.
    std::vector<std::string> AvailableTopics(const DialogueActor &actor, const DialogueWorldState &world,
                                             const std::string &preferredText = std::string(),
                                             size_t maxTopics = 64);
    // Journal entry text: DIAL type 4 + INFO whose journal index (DATA[1]) equals stage.
    bool FindJournalText(const std::string &questId, int stage, const DialogueActor &actor,
                         const DialogueWorldState &world, std::string &textOut);

private:
    const EsmPlugin *mEsm = nullptr;
    bool mLoaded = false;
    std::vector<std::vector<EsmDialogueInfo>> mInfos;
};

} // namespace openck
