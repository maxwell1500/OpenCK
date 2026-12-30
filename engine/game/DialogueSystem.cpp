#include "game/DialogueSystem.hpp"

#include "game/SkyrimConditions.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace openck {
namespace {

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool EqualsCI(const std::string &a, const std::string &b) { return LowerAscii(a) == LowerAscii(b); }

bool StartsWithCI(const std::string &s, const std::string &prefix)
{
    if (s.size() < prefix.size())
        return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i])))
            return false;
    }
    return true;
}

int LookupCI(const std::map<std::string, int> &values, const std::string &key, int fallback = 0)
{
    const std::string wanted = LowerAscii(key);
    for (const auto &entry : values) {
        if (LowerAscii(entry.first) == wanted)
            return entry.second;
    }
    return fallback;
}

bool Compare(double actual, double expected, char op)
{
    switch (op) {
    case '0': return actual == expected;
    case '1': return actual != expected;
    case '2': return actual > expected;
    case '3': return actual >= expected;
    case '4': return actual < expected;
    case '5': return actual <= expected;
    default: return true;
    }
}

bool InCell(const DialogueWorldState &world, const std::string &cellPrefix)
{
    if (StartsWithCI(world.activeCellName, cellPrefix) || StartsWithCI(world.activeCellEditorId, cellPrefix))
        return true;
    // Cell editor ids and display names sometimes differ only in case/spacing.
    return EqualsCI(world.activeCellName, cellPrefix) || EqualsCI(world.activeCellEditorId, cellPrefix);
}

double NumericFunctionValue(int function, const DialogueActor &actor, const DialogueWorldState &world)
{
    // Enum values mirror OpenMW components/esm3/dialoguecondition.hpp Function (0..73).
    if (function < 0 || function > 73)
        return 0.0;
    if (function >= 11 && function <= 37) {
        // PcBlock .. PcHandToHand (skill index 0..26)
        return world.playerSkills[static_cast<size_t>(function - 11)];
    }
    switch (function) {
    case 0: // FacReactionLowest (faction reaction matrix not parsed by EsmReader yet)
    case 1: // FacReactionHighest
        return 0;
    case 2: // RankRequirement
        return 0;
    case 3: return actor.reputation; // Reputation
    case 4: return actor.healthPercent; // Health_Percent (actor)
    case 5: return world.playerReputation;
    case 6: return world.playerLevel;
    case 7: return world.playerHealthPercent;
    case 8: return world.playerMagicka;
    case 9: return world.playerFatigue;
    case 10: return world.playerAttributes[0]; // PcStrength
    case 38: return world.playerFemale ? 1 : 0; // PcGender: 0 male, 1 female
    case 39: // PcExpelled: player expelled from the actor's faction
        return (!actor.factionEditorId.empty() &&
                world.expelledFactions.count(LowerAscii(actor.factionEditorId)) != 0)
                   ? 1.0
                   : 0.0;
    case 40: return world.playerCommonDisease ? 1 : 0;
    case 41: return world.playerBlightDisease ? 1 : 0;
    case 42: return world.playerClothingMod;
    case 43: return world.playerCrimeLevel;
    case 44: return actor.female == world.playerFemale ? 1 : 0; // SameSex
    case 45: // SameRace
        return EqualsCI(actor.raceEditorId, world.playerRaceId.empty() ? world.playerRace : world.playerRaceId)
                   ? 1
                   : 0;
    case 46: return (!actor.factionEditorId.empty() && EqualsCI(actor.factionEditorId, world.playerFaction)) ? 1 : 0;
    case 47: { // FactionRankDifference
        if (actor.factionEditorId.empty())
            return 0;
        const int rank = EqualsCI(actor.factionEditorId, world.playerFaction) ? world.playerFactionRank : -1;
        return static_cast<double>(rank - actor.rank);
    }
    case 48: return world.detected ? 1 : 0; // Detected
    case 49: return (actor.hostile || actor.alarm > 0) ? 1 : 0; // Alarmed
    case 50: return world.choice; // Choice
    case 51: return world.playerAttributes[1]; // PcIntelligence
    case 52: return world.playerAttributes[2]; // PcWillpower
    case 53: return world.playerAttributes[3]; // PcAgility
    case 54: return world.playerAttributes[4]; // PcSpeed
    case 55: return world.playerAttributes[5]; // PcEndurance
    case 56: return world.playerAttributes[6]; // PcPersonality
    case 57: return world.playerAttributes[7]; // PcLuck
    case 58: return world.playerCorprus ? 1 : 0; // PcCorprus
    case 59: return world.weather;               // Weather
    case 60: return world.playerVampire;         // PcVampire
    case 61: return actor.level;                 // Level
    case 62: return actor.attacked ? 1 : 0;      // Attacked
    case 63: return world.talkedToPlayer ? 1 : 0; // TalkedToPc
    case 64: return world.playerHealth;           // PcHealth
    case 65: return 0;                            // CreatureTarget (NpcEntry has no combat target slot)
    case 66: return actor.friendlyHits;           // FriendHit
    case 67: return actor.fight;                  // Fight
    case 68: return actor.hello;                  // Hello
    case 69: return actor.alarm;                  // Alarm
    case 70: return actor.flee;                   // Flee
    case 71: return actor.hostile ? 1 : 0;        // ShouldAttack
    case 72: return world.playerWerewolf ? 1 : 0; // Werewolf
    case 73: return world.playerWerewolfKills;    // PcWerewolfKills
    default: return 0;
    }
}

bool EvaluateLocal(const EsmDialogueCondition &condition, const DialogueActor &actor)
{
    const std::string wanted = LowerAscii(condition.variable);
    for (const auto &entry : actor.locals) {
        if (LowerAscii(entry.first) == wanted) {
            const double expected =
                condition.isFloat ? double(condition.floatValue) : double(condition.intValue);
            return Compare(double(entry.second), expected, condition.comparison);
        }
    }
    return false; // no script / local variable
}

} // namespace

void DialogueSystem::SetPlugin(const EsmPlugin *esm)
{
    mEsm = esm;
    mLoaded = false;
    mInfos.clear();
}

const std::vector<EsmDialogueInfo> &DialogueSystem::InfosAt(size_t index) const
{
    static const std::vector<EsmDialogueInfo> kEmpty;
    if (mEsm == nullptr || index >= mEsm->dialogues.size())
        return kEmpty;
    if (mEsm->dialogues[index].tes5)
        return mEsm->dialogues[index].infos;
    return index < mInfos.size() ? mInfos[index] : kEmpty;
}

bool DialogueSystem::EnsureLoaded(std::string *error)
{
    if (mLoaded)
        return true;
    if (mEsm == nullptr) {
        if (error != nullptr)
            *error = "dialogue system has no plugin";
        return false;
    }
    if (EsmPlugin::IsTes4Family(mEsm->format)) {
        mLoaded = true;
        return true;
    }
    std::string loadError;
    if (!EsmReader::LoadAllDialogueInfos(*mEsm, mInfos, &loadError)) {
        if (error != nullptr)
            *error = loadError;
        mInfos.clear();
        return false;
    }
    mLoaded = true;
    return true;
}

namespace {

bool EvaluateSkyrimInfoConditions(const EsmDialogueInfo &info, const DialogueActor &actor,
                                  const DialogueWorldState &world, const EsmPlugin *esm)
{
    if (info.skyrimConditions.empty())
        return true;
    SkyrimConditionContext ctx;
    ctx.esm = esm;
    ctx.actorBaseEditorId = actor.baseEditorId;
    ctx.actorRaceEditorId = actor.raceEditorId;
    ctx.actorFactionEditorId = actor.factionEditorId;
    ctx.actorBaseFormId = actor.baseFormId;
    ctx.actorRefFormId = actor.refFormId;
    ctx.actorRaceFormId = actor.raceFormId;
    if (esm != nullptr) {
        if (ctx.actorBaseFormId == 0 && !actor.baseEditorId.empty()) {
            const EsmObject *obj = esm->FindObjectByEditorId(actor.baseEditorId);
            if (obj != nullptr)
                ctx.actorBaseFormId = obj->formId;
        }
        if (ctx.actorRefFormId == 0 && !actor.refEditorId.empty()) {
            const EsmObject *obj = esm->FindObjectByEditorId(actor.refEditorId);
            if (obj != nullptr)
                ctx.actorRefFormId = obj->formId;
        }
        if (ctx.actorRaceFormId == 0 && !actor.raceEditorId.empty()) {
            const EsmObject *obj = esm->FindObjectByEditorId(actor.raceEditorId);
            if (obj != nullptr)
                ctx.actorRaceFormId = obj->formId;
        }
    }
    ctx.actorFemale = actor.female;
    ctx.actorDead = world.actorDead;
    ctx.actorInCombat = world.actorInCombat || actor.hostile;
    ctx.actorHealth = world.actorHealth;
    ctx.actorMagicka = world.actorMagicka;
    ctx.actorStamina = world.actorStamina;
    ctx.actorItemCounts = world.actorItemCounts;
    ctx.inventory = world.itemCounts;
    ctx.questStages = world.journalStages;
    ctx.globals = world.globals;
    ctx.activeCellFormId = world.activeCellFormId;
    ctx.activeCellEditorId = world.activeCellEditorId;
    ctx.activeLocationFormId = world.activeLocationFormId;
    ctx.timeDead = world.timeDead;
    bool inOrGroup = false;
    bool orGroupPassed = false;
    for (const EsmSkyrimCondition &condition : info.skyrimConditions) {
        bool supported = false;
        const bool passed = EvaluateSkyrimCondition(condition, ctx, &supported);
        const bool isOr = (condition.operatorFlags & 0x01u) != 0u;
        const bool ok = supported && passed;
        if (isOr) {
            inOrGroup = true;
            orGroupPassed = orGroupPassed || ok;
        } else if (inOrGroup) {
            if (!(orGroupPassed || ok))
                return false;
            inOrGroup = false;
            orGroupPassed = false;
        } else if (!ok) {
            return false;
        }
    }
    return !inOrGroup || orGroupPassed;
}

} // namespace

bool DialogueSystem::EvaluateCondition(const EsmDialogueCondition &condition, const DialogueActor &actor,
                                       const DialogueWorldState &world)
{
    if (!condition.valid)
        return false;
    const double expected =
        condition.isFloat ? double(condition.floatValue) : double(condition.intValue);
    switch (condition.function) {
    case '1':
        if (condition.functionNumber < 0 || condition.functionNumber > 73)
            return false;
        return Compare(NumericFunctionValue(condition.functionNumber, actor, world), expected,
                       condition.comparison);
    case '2': { // Global variable
        const std::string name = LowerAscii(condition.variable);
        if (name == "random100")
            return Compare(double(world.random100), expected, condition.comparison);
        for (const auto &entry : world.globals) {
            if (LowerAscii(entry.first) == name)
                return Compare(entry.second, expected, condition.comparison);
        }
        return false; // unknown globals fail closed
    }
    case '3': // Local variable
        return EvaluateLocal(condition, actor);
    case '4': // Journal stage
        return Compare(double(LookupCI(world.journalStages, condition.variable, 0)), expected,
                       condition.comparison);
    case '5': // Player item count
        return Compare(double(LookupCI(world.itemCounts, condition.variable, 0)), expected,
                       condition.comparison);
    case '6': // Dead count
        return Compare(double(LookupCI(world.deadCounts, condition.variable, 0)), expected,
                       condition.comparison);
    case '7': // NotId
        return !EqualsCI(actor.baseEditorId, condition.variable) &&
               !EqualsCI(actor.refEditorId, condition.variable);
    case '8': // NotFaction
        return !EqualsCI(actor.factionEditorId, condition.variable);
    case '9': // NotClass
        return !EqualsCI(actor.classEditorId, condition.variable);
    case 'A': // NotRace
        return !EqualsCI(actor.raceEditorId, condition.variable);
    case 'B': // NotCell
        return !StartsWithCI(world.activeCellName, condition.variable) &&
               !StartsWithCI(world.activeCellEditorId, condition.variable);
    case 'C': // NotLocal: !Local(compare)
        return !EvaluateLocal(condition, actor);
    default:
        return false;
    }
}

bool DialogueSystem::MatchesInfo(const EsmDialogueInfo &info, const DialogueActor &actor,
                                 const DialogueWorldState &world)
{
    if (info.deleted)
        return false;
    if (!info.actorEditorId.empty()) {
        if (!EqualsCI(info.actorEditorId, actor.baseEditorId) &&
            !EqualsCI(info.actorEditorId, actor.refEditorId))
            return false;
    }
    if (!info.raceEditorId.empty() && !EqualsCI(info.raceEditorId, actor.raceEditorId))
        return false;
    if (!info.classEditorId.empty() && !EqualsCI(info.classEditorId, actor.classEditorId))
        return false;
    if (!info.factionEditorId.empty()) {
        if (EqualsCI(info.factionEditorId, "FFFF")) {
            if (!actor.factionEditorId.empty())
                return false;
        } else if (!EqualsCI(info.factionEditorId, actor.factionEditorId)) {
            return false;
        }
    }
    if (info.rank != -1 && actor.rank < info.rank)
        return false;
    if (info.gender != -1) {
        const int8_t actorGender = actor.female ? 1 : 0; // 0 male, 1 female
        if (info.gender != actorGender)
            return false;
    }
    if (!info.cellEditorId.empty() && !InCell(world, info.cellEditorId))
        return false;
    if (!info.pcFactionEditorId.empty()) {
        if (!EqualsCI(info.pcFactionEditorId, world.playerFaction))
            return false;
        if (info.pcRank >= 0 && world.playerFactionRank < info.pcRank)
            return false;
    } else if (info.pcRank != -1) {
        if (actor.factionEditorId.empty() || !EqualsCI(actor.factionEditorId, world.playerFaction) ||
            world.playerFactionRank < info.pcRank)
            return false;
    }
    if (actor.disposition < info.disposition)
        return false;
    if (info.tes5) {
        const EsmPlugin *esm = world.esm;
        if (info.speakerFormId != 0 && esm != nullptr) {
            const EsmObject *speaker = esm->FindObject(info.speakerFormId);
            const std::string speakerId = speaker != nullptr ? speaker->editorId : std::string();
            const bool refMatch = actor.refFormId != 0 && actor.refFormId == info.speakerFormId;
            const bool baseMatch = actor.baseFormId != 0 && actor.baseFormId == info.speakerFormId;
            if (!refMatch && !baseMatch && (speakerId.empty() || (!EqualsCI(speakerId, actor.baseEditorId) &&
                                                                  !EqualsCI(speakerId, actor.refEditorId))))
                return false;
        }
        return EvaluateSkyrimInfoConditions(info, actor, world, esm);
    }
    for (const EsmDialogueCondition &condition : info.conditions) {
        if (!EvaluateCondition(condition, actor, world))
            return false;
    }
    return true;
}

std::string DialogueSystem::FormatText(const std::string &text, const DialogueActor &actor,
                                       const DialogueWorldState &world)
{
    static const std::pair<const char *, std::string (*)(const DialogueActor &, const DialogueWorldState &)>
        kNoTable = {nullptr, nullptr};
    (void)kNoTable;
    std::string out;
    out.reserve(text.size() + 32);
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '%') {
            out.push_back(text[i++]);
            continue;
        }
        size_t end = i + 1;
        while (end < text.size() && std::isalpha(static_cast<unsigned char>(text[end])))
            ++end;
        const std::string token = LowerAscii(text.substr(i + 1, end - i - 1));
        std::string replacement;
        bool replaced = true;
        if (token == "pcname") {
            replacement = world.playerName;
        } else if (token == "name") {
            replacement = actor.name.empty() ? actor.baseEditorId : actor.name;
        } else if (token == "pcrace") {
            replacement = world.playerRace;
        } else if (token == "pcclass") {
            replacement = world.playerClass;
        } else if (token == "class") {
            replacement = actor.classEditorId.empty() ? std::string("commoner") : actor.classEditorId;
        } else if (token == "race") {
            replacement = actor.raceEditorId;
        } else if (token == "faction") {
            replacement = actor.factionEditorId.empty() ? std::string("commoners") : actor.factionEditorId;
        } else if (token == "rank") {
            replacement = actor.factionEditorId.empty() ? std::string("member")
                                                        : ("rank " + std::to_string(actor.rank));
        } else if (token == "pcrank") {
            replacement = "rank " + std::to_string(world.playerFactionRank);
        } else if (token == "pcgender") {
            replacement = world.playerFemale ? "female" : "male";
        } else if (token == "pcfaction") {
            replacement = world.playerFaction;
        } else if (token == "cell") {
            replacement = world.activeCellName;
        } else if (token == "pccrimelevel") {
            replacement = std::to_string(world.playerCrimeLevel);
        } else if (token == "nextpcrank" || token == "pcnextrank") {
            replacement = world.playerNextRankName.empty()
                              ? ("rank " + std::to_string(world.playerFactionRank + 1))
                              : world.playerNextRankName;
        } else if (token == "pcranks") {
            replacement = world.playerFactionRankName.empty()
                              ? ("rank " + std::to_string(world.playerFactionRank))
                              : world.playerFactionRankName;
        } else if (token == "pcraces") {
            replacement = world.playerRace;
        } else if (token == "crimegolddiscount") {
            replacement = std::to_string(std::max(0, world.playerCrimeLevel / 2));
        } else if (token == "crimegoldturnin") {
            replacement = std::to_string(std::max(0, world.playerCrimeLevel));
        } else {
            replaced = false;
        }
        if (replaced) {
            out += replacement;
            i = end;
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

const EsmDialogue *DialogueSystem::FindDialogue(const std::string &editorId) const
{
    return mEsm != nullptr ? mEsm->FindDialogue(editorId) : nullptr;
}

std::string DialogueSystem::FindGreeting(const DialogueActor &actor, const DialogueWorldState &world,
                                         std::string *greetingTopic, std::string *resultScriptOut,
                                         std::string *soundOut)
{
    if (greetingTopic != nullptr)
        greetingTopic->clear();
    if (resultScriptOut != nullptr)
        resultScriptOut->clear();
    if (soundOut != nullptr)
        soundOut->clear();
    if (mEsm == nullptr || !EnsureLoaded(nullptr))
        return std::string();
    for (size_t i = 0; i < mEsm->dialogues.size(); ++i) {
        if (mEsm->dialogues[i].type != 2)
            continue;
        for (const EsmDialogueInfo &info : InfosAt(i)) {
            if (MatchesInfo(info, actor, world)) {
                if (greetingTopic != nullptr)
                    *greetingTopic = mEsm->dialogues[i].editorId;
                if (resultScriptOut != nullptr)
                    *resultScriptOut = info.resultScript;
                if (soundOut != nullptr)
                    *soundOut = info.sound;
                return FormatText(info.responseText, actor, world);
            }
        }
    }
    return std::string();
}

bool DialogueSystem::FindResponse(const std::string &topic, const DialogueActor &actor,
                                  const DialogueWorldState &world, std::string &textOut,
                                  std::string &resultScriptOut, std::string *infoIdOut, std::string *soundOut,
                                  const EsmDialogueInfo **matchedInfoOut)
{
    textOut.clear();
    resultScriptOut.clear();
    if (infoIdOut != nullptr)
        infoIdOut->clear();
    if (soundOut != nullptr)
        soundOut->clear();
    if (matchedInfoOut != nullptr)
        *matchedInfoOut = nullptr;
    if (mEsm == nullptr || !EnsureLoaded(nullptr))
        return false;
    const std::string wanted = LowerAscii(topic);
    for (size_t i = 0; i < mEsm->dialogues.size(); ++i) {
        if (LowerAscii(mEsm->dialogues[i].editorId) != wanted)
            continue;
        for (const EsmDialogueInfo &info : InfosAt(i)) {
            if (MatchesInfo(info, actor, world)) {
                textOut = FormatText(info.responseText, actor, world);
                resultScriptOut = info.resultScript;
                if (infoIdOut != nullptr)
                    *infoIdOut = info.id;
                if (soundOut != nullptr)
                    *soundOut = info.sound;
                if (matchedInfoOut != nullptr)
                    *matchedInfoOut = &info;
                return true;
            }
        }
        return false;
    }
    return false;
}

std::vector<std::string> DialogueSystem::AvailableTopics(const DialogueActor &actor,
                                                         const DialogueWorldState &world,
                                                         const std::string &preferredText, size_t maxTopics,
                                                         const std::vector<std::string> *knownTopics)
{
    std::vector<std::string> topics;
    if (mEsm == nullptr || !EnsureLoaded(nullptr) || maxTopics == 0)
        return topics;
    const std::string preferred = LowerAscii(preferredText);
    struct RankedTopic {
        int score = 0;
        std::string name;
    };
    std::vector<RankedTopic> ranked;
    for (size_t i = 0; i < mEsm->dialogues.size(); ++i) {
        const EsmDialogue &dialogue = mEsm->dialogues[i];
        if (dialogue.type != 0 || EqualsCI(dialogue.editorId, "Info Refusal"))
            continue;
        bool known = knownTopics == nullptr || dialogue.tes5;
        if (!known) {
            for (const std::string &knownTopic : *knownTopics) {
                if (EqualsCI(knownTopic, dialogue.editorId)) {
                    known = true;
                    break;
                }
            }
        }
        if (!known)
            continue;
        const EsmDialogueInfo *matched = nullptr;
        for (const EsmDialogueInfo &info : InfosAt(i)) {
            if (MatchesInfo(info, actor, world)) {
                matched = &info;
                break;
            }
        }
        if (matched == nullptr && knownTopics != nullptr) {
            // Known topics remain selectable even when no INFO matches; the refusal fallback answers.
            RankedTopic entry;
            entry.name = dialogue.editorId;
            if (!preferred.empty() && preferred.find(LowerAscii(dialogue.editorId)) != std::string::npos)
                entry.score += 4;
            ranked.push_back(std::move(entry));
            continue;
        }
        if (matched == nullptr)
            continue;
        RankedTopic entry;
        entry.name = dialogue.editorId;
        if (!preferred.empty() && preferred.find(LowerAscii(dialogue.editorId)) != std::string::npos)
            entry.score += 4;
        if (!matched->actorEditorId.empty() &&
            (EqualsCI(matched->actorEditorId, actor.baseEditorId) ||
             EqualsCI(matched->actorEditorId, actor.refEditorId)))
            entry.score += 2;
        if (!matched->raceEditorId.empty() || !matched->classEditorId.empty() ||
            !matched->factionEditorId.empty() || !matched->cellEditorId.empty())
            entry.score += 1;
        ranked.push_back(std::move(entry));
    }
    std::sort(ranked.begin(), ranked.end(), [](const RankedTopic &a, const RankedTopic &b) {
        if (a.score != b.score)
            return a.score > b.score;
        return LowerAscii(a.name) < LowerAscii(b.name);
    });
    const size_t count = std::min(maxTopics, ranked.size());
    topics.reserve(count);
    for (size_t i = 0; i < count; ++i)
        topics.push_back(std::move(ranked[i].name));
    return topics;
}

bool DialogueSystem::FindJournalText(const std::string &questId, int stage, const DialogueActor &actor,
                                     const DialogueWorldState &world, std::string &textOut)
{
    textOut.clear();
    if (mEsm == nullptr || !EnsureLoaded(nullptr))
        return false;
    const std::string wanted = LowerAscii(questId);
    for (size_t i = 0; i < mEsm->dialogues.size(); ++i) {
        if (mEsm->dialogues[i].type != 4 || LowerAscii(mEsm->dialogues[i].editorId) != wanted)
            continue;
        for (const EsmDialogueInfo &info : InfosAt(i)) {
            if (info.deleted || info.disposition != stage)
                continue;
            textOut = FormatText(info.responseText, actor, world);
            return true;
        }
        return false;
    }
    return false;
}

} // namespace openck
