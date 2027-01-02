// OpenCK v3.0: zero-Qt TES3 dialogue filters, scene topics and journal entry lookup.
#pragma once

#include "io/EsmReader.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace openck {

struct DialogueActor {
    std::string refEditorId;
    std::string baseEditorId;
    std::string name;
    std::string raceEditorId;
    uint32_t baseFormId = 0;
    uint32_t refFormId = 0;
    uint32_t raceFormId = 0;
    std::string classEditorId;
    std::string factionEditorId;
    std::string scriptEditorId;
    bool female = false;
    int disposition = 50;
    int rank = 0;
    int level = 1;
    int healthPercent = 100;
    int fight = 30;
    int hello = 30;
    int alarm = 0;
    int flee = 30;
    int reputation = 0;
    int friendlyHits = 0;
    int attacked = 0;
    bool hostile = false;
    std::map<std::string, int> locals; // script locals when known (empty = no script locals)
};

struct DialogueWorldState {
    const EsmPlugin *esm = nullptr; // TES5 form id resolution
    std::string activeCellName;
    std::string activeCellEditorId;
    std::string playerName = "Adventurer";
    std::string playerRace = "Imperial";
    std::string playerRaceId; // TES3 race record id (same-race SCVR checks)
    std::string playerClass = "Adventurer";
    std::string playerFaction;
    std::string playerFactionRankName;
    std::string playerNextRankName;
    bool playerFemale = false;
    int playerFactionRank = 0;
    int playerLevel = 1;
    int playerHealth = 100;
    int playerHealthPercent = 100;
    int playerMagicka = 50;
    int playerFatigue = 100;
    int playerClothingMod = 100;
    int playerCrimeLevel = 0;
    int playerReputation = 0;
    int playerWerewolfKills = 0;
    int playerCommonDisease = 0;
    int playerBlightDisease = 0;
    int playerCorprus = 0;
    int playerWerewolf = 0;
    int playerExpelled = 0; // actor's faction expelled check fallback
    int weather = 0;
    std::array<float, 8> playerAttributes{};
    std::array<float, 27> playerSkills{};
    std::set<std::string> expelledFactions; // lower-case faction ids
    bool talkedToPlayer = false;
    bool detected = true;
    int choice = -1;
    int playerVampire = 0;
    int random100 = 50;
    std::map<std::string, int> journalStages;
    std::map<std::string, double> globals;
    std::map<std::string, int> itemCounts;
    std::map<std::string, int> deadCounts;
    // TES5 dialogue INFo condition context.
    uint32_t activeCellFormId = 0;
    uint32_t activeLocationFormId = 0;
    std::map<std::string, int> actorItemCounts;
    bool actorDead = false;
    bool actorInCombat = false;
    float actorHealth = 0.0f;
    float actorMagicka = 0.0f;
    float actorStamina = 0.0f;
    float timeDead = 0.0f;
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
                             std::string *greetingTopic = nullptr, std::string *resultScriptOut = nullptr,
                             std::string *soundOut = nullptr, const EsmDialogueInfo **matchedInfoOut = nullptr);
    // First matching INFO for a topic (type 0) or other DIAL record.
    bool FindResponse(const std::string &topic, const DialogueActor &actor, const DialogueWorldState &world,
                      std::string &textOut, std::string &resultScriptOut, std::string *infoIdOut = nullptr,
                      std::string *soundOut = nullptr, const EsmDialogueInfo **matchedInfoOut = nullptr);
    // Clickable topics with a matching INFO, ranked by mention in preferredText and actor-specific entries.
    // When knownTopics is supplied, only topics the player already knows (AddTopic) are listed.
    std::vector<std::string> AvailableTopics(const DialogueActor &actor, const DialogueWorldState &world,
                                             const std::string &preferredText = std::string(),
                                             size_t maxTopics = 64,
                                             const std::vector<std::string> *knownTopics = nullptr);
    // Journal entry text: DIAL type 4 + INFO whose journal index (DATA[1]) equals stage.
    bool FindJournalText(const std::string &questId, int stage, const DialogueActor &actor,
                         const DialogueWorldState &world, std::string &textOut);

private:
    const std::vector<EsmDialogueInfo> &InfosAt(size_t index) const;
    const EsmPlugin *mEsm = nullptr;
    bool mLoaded = false;
    std::vector<std::vector<EsmDialogueInfo>> mInfos;
};

} // namespace openck
