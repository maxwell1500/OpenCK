// OpenCK v3.0: side-effect-free TES5 CTDA evaluation shared by dialogue INFO filters and PACK scheduling.
#pragma once

#include "io/EsmReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace openck {

struct SkyrimConditionContext {
    const EsmPlugin *esm = nullptr;

    // Subject actor (dialogue speaker or package owner).
    uint32_t actorBaseFormId = 0;
    uint32_t actorRefFormId = 0;
    uint32_t actorRaceFormId = 0;
    std::string actorBaseEditorId;
    std::string actorRaceEditorId;
    std::string actorFactionEditorId;
    bool actorFemale = false;
    bool actorDead = false;
    bool actorInCombat = false;
    float actorHealth = 0.0f;
    float actorMagicka = 0.0f;
    float actorStamina = 0.0f;
    std::map<std::string, int> actorItemCounts; // lowercase editor id -> count

    // Player/world state.
    bool playerFemale = false;
    bool playerDead = false;
    bool playerInCombat = false;
    float playerHealth = 0.0f;
    float playerMagicka = 0.0f;
    float playerStamina = 0.0f;
    std::map<std::string, int> inventory; // lowercase editor id -> count
    std::map<std::string, int> questStages;
    std::map<std::string, double> globals;
    uint32_t activeCellFormId = 0;
    std::string activeCellEditorId;
    uint32_t activeLocationFormId = 0;
    bool scenePlaying = false;
    uint32_t sceneFormId = 0;
    std::set<uint32_t> activeSceneFormIds;
    float timeDead = 0.0f;
};

inline std::string SkyrimLowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool SkyrimEqualsCI(const std::string &a, const std::string &b)
{
    return SkyrimLowerAscii(a) == SkyrimLowerAscii(b);
}

inline const EsmObject *SkyrimFindForm(const SkyrimConditionContext &ctx, uint32_t formId)
{
    return (ctx.esm != nullptr && formId != 0) ? ctx.esm->FindObject(formId) : nullptr;
}

inline std::string SkyrimEditorId(const SkyrimConditionContext &ctx, uint32_t formId)
{
    const EsmObject *obj = SkyrimFindForm(ctx, formId);
    return obj != nullptr ? obj->editorId : std::string();
}

inline int SkyrimLookupIntCI(const std::map<std::string, int> &values, const std::string &key, int fallback = 0)
{
    if (key.empty())
        return fallback;
    const std::string lower = SkyrimLowerAscii(key);
    const auto exact = values.find(lower);
    if (exact != values.end())
        return exact->second;
    for (const auto &entry : values) {
        if (SkyrimLowerAscii(entry.first) == lower)
            return entry.second;
    }
    return fallback;
}

inline double SkyrimLookupDoubleCI(const std::map<std::string, double> &values, const std::string &key,
                                   double fallback = 0.0)
{
    if (key.empty())
        return fallback;
    const std::string lower = SkyrimLowerAscii(key);
    const auto exact = values.find(lower);
    if (exact != values.end())
        return exact->second;
    for (const auto &entry : values) {
        if (SkyrimLowerAscii(entry.first) == lower)
            return entry.second;
    }
    return fallback;
}

inline bool SkyrimCompareValue(double actual, double expected, uint8_t operatorFlags)
{
    switch ((operatorFlags >> 5) & 7u) {
    case 0: return actual == expected;
    case 1: return actual != expected;
    case 2: return actual > expected;
    case 3: return actual >= expected;
    case 4: return actual < expected;
    case 5: return actual <= expected;
    default: return false;
    }
}

// Evaluates the supported no-side-effect Skyrim CTDA function set. Unsupported functions return false
// and set *supported = false so callers can skip the package/INFO conservatively.
inline bool EvaluateSkyrimCondition(const EsmSkyrimCondition &cond, const SkyrimConditionContext &ctx,
                                    bool *supported = nullptr)
{
    if (supported != nullptr)
        *supported = false;
    if ((cond.operatorFlags & 0x1au) != 0)
        return false; // alias/pack-data/swap flags are not evaluated (OR 0x01 handled by caller; use-global 0x04 below)

    double actual = 0.0;
    bool known = true;
    switch (cond.function) {
    case 56: { // GetQuestRunning(quest)
        const std::string quest = SkyrimEditorId(ctx, cond.param1);
        actual = (!quest.empty() && SkyrimLookupIntCI(ctx.questStages, quest, 0) > 0) ? 1.0 : 0.0;
        break;
    }
    case 57: { // GetQuestCompleted(quest)
        const std::string quest = SkyrimEditorId(ctx, cond.param1);
        actual = (!quest.empty() && SkyrimLookupIntCI(ctx.questStages, quest, 0) >= 100) ? 1.0 : 0.0;
        break;
    }
    case 58: { // GetStage(quest)
        const std::string quest = SkyrimEditorId(ctx, cond.param1);
        actual = quest.empty() ? 0.0 : static_cast<double>(SkyrimLookupIntCI(ctx.questStages, quest, 0));
        break;
    }
    case 59: { // GetStageDone(quest, stage)
        const std::string quest = SkyrimEditorId(ctx, cond.param1);
        const int stage = static_cast<int>(cond.param2);
        const int current = quest.empty() ? 0 : SkyrimLookupIntCI(ctx.questStages, quest, 0);
        actual = (stage > 0 && current >= stage) ? 1.0 : 0.0;
        break;
    }
    case 74: { // GetGlobalValue(global)
        const std::string name = SkyrimEditorId(ctx, cond.param1);
        actual = name.empty() ? 0.0 : SkyrimLookupDoubleCI(ctx.globals, name, 0.0);
        break;
    }
    case 67: { // GetInCell(cell)
        bool inside = false;
        if (cond.param1 != 0) {
            const EsmObject *cellObj = SkyrimFindForm(ctx, cond.param1);
            if (ctx.activeCellFormId != 0 && ctx.activeCellFormId == cond.param1)
                inside = true;
            else if (cellObj != nullptr && !ctx.activeCellEditorId.empty() &&
                     SkyrimEqualsCI(cellObj->editorId, ctx.activeCellEditorId))
                inside = true;
        }
        actual = inside ? 1.0 : 0.0;
        break;
    }
    case 359: { // GetInCurrentLoc(location)
        actual = (cond.param1 != 0 && ctx.activeLocationFormId != 0 && ctx.activeLocationFormId == cond.param1)
                     ? 1.0
                     : 0.0;
        break;
    }
    case 46: // GetDead
        actual = ctx.actorDead ? 1.0 : 0.0;
        break;
    case 47: { // GetItemCount(item)
        const std::string item = SkyrimEditorId(ctx, cond.param1);
        actual = item.empty() ? 0.0 : static_cast<double>(SkyrimLookupIntCI(ctx.actorItemCounts, item, 0));
        break;
    }
    case 72: { // GetIsID(base)
        const EsmObject *base = SkyrimFindForm(ctx, cond.param1);
        const bool sameForm = cond.param1 != 0 && ctx.actorBaseFormId == cond.param1;
        const bool sameId = base != nullptr && !ctx.actorBaseEditorId.empty() &&
                            SkyrimEqualsCI(base->editorId, ctx.actorBaseEditorId);
        actual = (sameForm || sameId) ? 1.0 : 0.0;
        break;
    }
    case 69: { // GetIsRace(race)
        const EsmObject *race = SkyrimFindForm(ctx, cond.param1);
        const bool sameForm = cond.param1 != 0 && ctx.actorRaceFormId == cond.param1;
        const bool sameId = race != nullptr && !ctx.actorRaceEditorId.empty() &&
                            SkyrimEqualsCI(race->editorId, ctx.actorRaceEditorId);
        actual = (sameForm || sameId) ? 1.0 : 0.0;
        break;
    }
    case 70: // GetIsSex: 0 male, 1 female
        actual = (static_cast<int>(cond.param1) == 1) == ctx.actorFemale ? 1.0 : 0.0;
        break;
    case 14: { // GetActorValue: 24 health, 25 magicka, 26 stamina
        if (cond.param1 == 24)
            actual = ctx.actorHealth;
        else if (cond.param1 == 25)
            actual = ctx.actorMagicka;
        else if (cond.param1 == 26)
            actual = ctx.actorStamina;
        else
            actual = 0.0;
        break;
    }
    case 361: // GetTimeDead
        actual = ctx.timeDead;
        break;
    case 289: // IsInCombat
        actual = ctx.actorInCombat ? 1.0 : 0.0;
        break;
    case 248: // IsScenePlaying(scene)
        actual = (ctx.scenePlaying &&
                  (cond.param1 == 0 || ctx.sceneFormId == cond.param1 ||
                   ctx.activeSceneFormIds.count(cond.param1) != 0))
                     ? 1.0
                     : 0.0;
        break;
    case 10: // GetKnockedState (0 = normal)
    case 13: // GetSitting (0 = not sitting)
    case 49: // GetSleeping (0 = not sleeping)
        actual = 0.0;
        break;
    case 77: // GetRandomPercent (deterministic neutral mid-value when no RNG context is attached)
        actual = 50.0;
        break;
    default:
        known = false;
        break;
    }
    if (!known)
        return false;
    if (supported != nullptr)
        *supported = true;

    double expected = cond.comparisonValue;
    if ((cond.operatorFlags & 0x04u) != 0) {
        uint32_t bits = 0;
        std::memcpy(&bits, &cond.comparisonValue, sizeof(bits));
        const EsmObject *global = SkyrimFindForm(ctx, bits);
        if (global != nullptr && global->type == "GLOB" && global->global.present) {
            expected = global->global.type == 'f' ? static_cast<double>(global->global.floatValue)
                                                  : static_cast<double>(global->global.intValue);
        } else {
            expected = 0.0;
        }
    }
    return SkyrimCompareValue(actual, expected, cond.operatorFlags);
}

// Shared CTDA OR (0x01) chain evaluator: each condition reports ok = supported && passed;
// an OR run passes if any member passed, otherwise the chain fails. An empty list fails.
template <typename ConditionList, typename EvalOk>
inline bool SkyrimEvaluateConditionChain(const ConditionList &conditions, EvalOk &&evalOk)
{
    if (conditions.empty())
        return false;
    bool inOrGroup = false;
    bool orGroupPassed = false;
    for (const auto &cond : conditions) {
        const bool isOr = (cond.operatorFlags & 0x01u) != 0u;
        const bool ok = evalOk(cond);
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

// Evaluates a general CTDA condition list (empty list passes).
inline bool SkyrimConditionsPass(const std::vector<EsmSkyrimCondition> &conditions,
                                 const SkyrimConditionContext &context)
{
    if (conditions.empty())
        return true;
    return SkyrimEvaluateConditionChain(conditions, [&](const EsmSkyrimCondition &cond) {
        bool supported = false;
        const bool passed = EvaluateSkyrimCondition(cond, context, &supported);
        return supported && passed;
    });
}

// Evaluates conditions respecting CTDA OR (0x01) chaining; unknown functions fail conservatively.
inline bool SkyrimPackageConditionsPass(const EsmSkyrimPackage &pkg, const SkyrimConditionContext &context)
{
    if (!pkg.hasConditions)
        return true;
    return SkyrimEvaluateConditionChain(pkg.conditions, [&](const EsmSkyrimCondition &cond) {
        bool supported = false;
        const bool passed = EvaluateSkyrimCondition(cond, context, &supported);
        return supported && passed;
    });
}

} // namespace openck
