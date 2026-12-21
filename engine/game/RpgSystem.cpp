#include "game/RpgSystem.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace openck {
namespace {

const char *const kAttributeNames[kRpgAttributeCount] = {
    "Strength", "Intelligence", "Willpower", "Agility", "Speed", "Endurance", "Personality", "Luck",
};

const char *const kSkillNames[kRpgSkillCount] = {
    "Block",       "Armorer",     "Medium Armor", "Heavy Armor",  "Blunt Weapon", "Long Blade",
    "Axe",         "Spear",       "Athletics",    "Enchant",      "Destruction",  "Alteration",
    "Illusion",    "Conjuration", "Mysticism",    "Restoration",  "Alchemy",      "Unarmored",
    "Security",    "Sneak",       "Acrobatics",   "Light Armor",  "Short Blade",  "Marksman",
    "Mercantile",  "Speechcraft", "Hand-to-Hand",
};

const int kSkillAttributes[kRpgSkillCount] = {
    RpgAttrAgility,   RpgAttrStrength, RpgAttrEndurance, RpgAttrEndurance, RpgAttrStrength, RpgAttrStrength,
    RpgAttrStrength,  RpgAttrEndurance, RpgAttrSpeed,    RpgAttrIntelligence, RpgAttrWillpower, RpgAttrWillpower,
    RpgAttrPersonality, RpgAttrIntelligence, RpgAttrWillpower, RpgAttrWillpower, RpgAttrIntelligence, RpgAttrSpeed,
    RpgAttrIntelligence, RpgAttrAgility, RpgAttrStrength, RpgAttrAgility, RpgAttrSpeed, RpgAttrAgility,
    RpgAttrPersonality, RpgAttrPersonality, RpgAttrSpeed,
};

const int kSkillSpecializations[kRpgSkillCount] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2,
};

const char *const kKnownEffectNames[] = {
    "WaterBreathing", "SwiftSwim", "WaterWalking", "Shield", "FireShield", "LightningShield", "FrostShield",
    "Burden", "Feather", "Jump", "Levitate", "SlowFall", "Lock", "Open", "FireDamage", "ShockDamage",
    "FrostDamage", "DrainAttribute", "DrainHealth", "DrainMagicka", "DrainFatigue", "DrainSkill",
    "DamageAttribute", "DamageHealth", "DamageMagicka", "DamageFatigue", "DamageSkill", "Poison",
    "WeaknessToFire", "WeaknessToFrost", "WeaknessToShock", "WeaknessToMagicka", "WeaknessToCommonDisease",
    "WeaknessToBlightDisease", "WeaknessToCorprusDisease", "WeaknessToPoison", "WeaknessToNormalWeapons",
    "DisintegrateWeapon", "DisintegrateArmor", "Invisibility", "Chameleon", "Light", "Sanctuary",
    "NightEye", "Charm", "Paralyze", "Silence", "Blind", "Sound", "CalmHumanoid", "CalmCreature",
    "FrenzyHumanoid", "FrenzyCreature", "DemoralizeHumanoid", "DemoralizeCreature", "RallyHumanoid",
    "RallyCreature", "Dispel", "Soultrap", "Telekinesis", "Mark", "Recall", "DivineIntervention",
    "AlmsiviIntervention", "DetectAnimal", "DetectEnchantment", "DetectKey", "SpellAbsorption", "Reflect",
    "CureCommonDisease", "CureBlightDisease", "CureCorprusDisease", "CurePoison", "CureParalyzation",
    "RestoreAttribute", "RestoreHealth", "RestoreMagicka", "RestoreFatigue", "RestoreSkill", "FortifyAttribute",
    "FortifyHealth", "FortifyMagicka", "FortifyFatigue", "FortifySkill", "FortifyMaximumMagicka",
    "AbsorbAttribute", "AbsorbHealth", "AbsorbMagicka", "AbsorbFatigue", "AbsorbSkill", "ResistFire",
    "ResistFrost", "ResistShock", "ResistMagicka", "ResistCommonDisease", "ResistBlightDisease",
    "ResistCorprusDisease", "ResistPoison", "ResistNormalWeapons", "ResistParalysis", "RemoveCurse",
    "TurnUndead", "SummonScamp", "SummonClannfear", "SummonDaedroth", "SummonDremora", "SummonAncestralGhost",
    "SummonSkeletalMinion", "SummonBonewalker", "SummonGreaterBonewalker", "SummonBonelord",
    "SummonWingedTwilight", "SummonHunger", "SummonGoldenSaint", "SummonFlameAtronach", "SummonFrostAtronach",
    "SummonStormAtronach", "FortifyAttack", "CommandCreature", "CommandHumanoid", "BoundDagger", "BoundLongsword",
    "BoundMace", "BoundBattleAxe", "BoundSpear", "BoundLongbow", "ExtraSpell", "BoundCuirass", "BoundHelm",
    "BoundBoots", "BoundShield", "BoundGloves", "Corprus", "Vampirism", "SummonCenturionSphere", "SunDamage",
    "StuntedMagicka", "SummonFabricant", "SummonWolf", "SummonBear", "SummonBonewolf", "SummonCreature04",
    "SummonCreature05",
};

constexpr int kKnownEffectCount = static_cast<int>(sizeof(kKnownEffectNames) / sizeof(kKnownEffectNames[0]));

const EsmObject *FindRace(const EsmPlugin &plugin, const std::string &raceId)
{
    const EsmObject *obj = plugin.FindObjectByEditorId(raceId);
    if (obj != nullptr && obj->type == "RACE" && obj->race.present)
        return obj;
    return nullptr;
}

const EsmObject *FindClass(const EsmPlugin &plugin, const std::string &classId)
{
    const EsmObject *obj = plugin.FindObjectByEditorId(classId);
    if (obj != nullptr && obj->type == "CLAS" && obj->cls.present)
        return obj;
    return nullptr;
}

} // namespace

RpgCharacter::RpgCharacter()
{
    attributes.fill(40.0f);
    skills.fill(5.0f);
    skillProgress.fill(0.0f);
    skillTiers.fill(0);
    attributeProgress.fill(0);
}

const char *RpgSystem::AttributeName(int index)
{
    if (index < 0 || index >= kRpgAttributeCount)
        return "Unknown";
    return kAttributeNames[index];
}

const char *RpgSystem::SkillName(int index)
{
    if (index < 0 || index >= kRpgSkillCount)
        return "Unknown";
    return kSkillNames[index];
}

const char *RpgSystem::EffectName(int index)
{
    if (index < 0 || index >= kKnownEffectCount)
        return "Effect";
    return kKnownEffectNames[index];
}

int RpgSystem::SkillGoverningAttribute(int skillIndex)
{
    if (skillIndex < 0 || skillIndex >= kRpgSkillCount)
        return 0;
    return kSkillAttributes[skillIndex];
}

int RpgSystem::SkillSpecialization(int skillIndex)
{
    if (skillIndex < 0 || skillIndex >= kRpgSkillCount)
        return 0;
    return kSkillSpecializations[skillIndex];
}

int RpgSystem::MagicSchoolSkill(int schoolIndex)
{
    static const int kSchoolSkills[6] = {RpgSkillAlteration, RpgSkillConjuration, RpgSkillDestruction,
                                         RpgSkillIllusion,   RpgSkillMysticism,   RpgSkillRestoration};
    if (schoolIndex < 0 || schoolIndex >= 6)
        return -1;
    return kSchoolSkills[schoolIndex];
}

int RpgSystem::WeaponSkillForType(int weaponType)
{
    switch (weaponType) {
    case 0: return RpgSkillShortBlade;
    case 1:
    case 2: return RpgSkillLongBlade;
    case 3:
    case 4:
    case 5: return RpgSkillBluntWeapon;
    case 6: return RpgSkillSpear;
    case 7:
    case 8: return RpgSkillAxe;
    case 9:
    case 10:
    case 11:
    case 12:
    case 13: return RpgSkillMarksman;
    case -3: return RpgSkillHandToHand;
    default: return RpgSkillLongBlade;
    }
}

bool RpgSystem::WorldHasRpgData(const EsmPlugin &plugin)
{
    for (const EsmObject &obj : plugin.objects) {
        if (obj.type == "RACE" || obj.type == "CLAS" || obj.type == "SKIL")
            return true;
    }
    return false;
}

void RpgSystem::InitCharacter(RpgCharacter &character, const EsmPlugin &plugin, const std::string &raceId,
                              const std::string &classId, bool female)
{
    character = RpgCharacter{};
    character.raceId = raceId.empty() ? "Imperial" : raceId;
    character.classId = classId.empty() ? "Acrobat" : classId;
    character.female = female;

    std::array<int, kRpgSkillCount> skillAttributes{};
    std::array<int, kRpgSkillCount> skillSpecializations{};
    for (int i = 0; i < kRpgSkillCount; ++i) {
        skillAttributes[i] = SkillGoverningAttribute(i);
        skillSpecializations[i] = SkillSpecialization(i);
    }
    for (const EsmObject &obj : plugin.objects) {
        if (obj.type == "SKIL" && obj.skill.present && obj.skill.index >= 0 && obj.skill.index < kRpgSkillCount) {
            skillAttributes[obj.skill.index] = obj.skill.attribute;
            skillSpecializations[obj.skill.index] = obj.skill.specialization;
        }
    }

    const EsmObject *race = FindRace(plugin, character.raceId);
    const EsmObject *cls = FindClass(plugin, character.classId);
    if (race != nullptr) {
        character.raceId = race->editorId;
        const int genderOffset = character.female ? 1 : 0;
        for (int i = 0; i < kRpgAttributeCount; ++i) {
            const int32_t value = race->race.attributes[i * 2 + genderOffset];
            if (value > 0)
                character.attributes[i] = static_cast<float>(value);
        }
    }
    if (cls != nullptr) {
        character.classId = cls->editorId;
        for (int i = 0; i < 2; ++i) {
            const int attr = cls->cls.attributes[i];
            if (attr >= 0 && attr < kRpgAttributeCount)
                character.attributes[attr] += 5.0f;
        }
        for (int i = 0; i < 5; ++i) {
            const int minorSkill = cls->cls.skills[i][0];
            const int majorSkill = cls->cls.skills[i][1];
            if (minorSkill >= 0 && minorSkill < kRpgSkillCount && character.skillTiers[minorSkill] < 1)
                character.skillTiers[minorSkill] = 1;
            if (majorSkill >= 0 && majorSkill < kRpgSkillCount && character.skillTiers[majorSkill] < 2)
                character.skillTiers[majorSkill] = 2;
        }
        for (int i = 0; i < kRpgSkillCount; ++i) {
            if (character.skillTiers[i] == 2)
                character.skills[i] += 25.0f;
            else if (character.skillTiers[i] == 1)
                character.skills[i] += 10.0f;
            if (character.skillTiers[i] > 0 && skillSpecializations[i] == cls->cls.specialization)
                character.skills[i] += 5.0f;
        }
    }
    if (race != nullptr) {
        for (int i = 0; i < 7; ++i) {
            const int skill = race->race.skillBonusSkill[i];
            if (skill >= 0 && skill < kRpgSkillCount)
                character.skills[skill] += static_cast<float>(race->race.skillBonusValue[i]);
        }
    }
    for (int i = 0; i < kRpgSkillCount; ++i)
        character.skills[i] = std::clamp(character.skills[i], 0.0f, 100.0f);
    character.level = 1;
    character.levelProgress = 0;
    character.levelHealthBonus = 0.0f;
    character.skillProgress.fill(0.0f);
    character.attributeProgress.fill(0);
    character.activeEffects.clear();
}

std::string RpgSystem::RaceDisplayName(const EsmPlugin &plugin, const std::string &raceId)
{
    const EsmObject *race = FindRace(plugin, raceId);
    if (race != nullptr && !race->fullName.empty())
        return race->fullName;
    return raceId;
}

std::string RpgSystem::ClassDisplayName(const EsmPlugin &plugin, const std::string &classId)
{
    const EsmObject *cls = FindClass(plugin, classId);
    if (cls != nullptr && !cls->fullName.empty())
        return cls->fullName;
    return classId;
}

RpgDerivedStats RpgSystem::Derive(const RpgCharacter &character)
{
    RpgDerivedStats derived;
    const float strength = EffectiveAttribute(character, RpgAttrStrength);
    const float intelligence = EffectiveAttribute(character, RpgAttrIntelligence);
    const float willpower = EffectiveAttribute(character, RpgAttrWillpower);
    const float agility = EffectiveAttribute(character, RpgAttrAgility);
    const float endurance = EffectiveAttribute(character, RpgAttrEndurance);
    derived.maxHealth = std::max(1.0f, std::floor(0.5f * (strength + endurance)) + character.levelHealthBonus);
    derived.maxMagicka = std::max(0.0f, intelligence);
    derived.maxFatigue = std::max(1.0f, strength + endurance + agility + willpower);
    return derived;
}

float RpgSystem::EffectiveAttribute(const RpgCharacter &character, int attributeIndex)
{
    if (attributeIndex < 0 || attributeIndex >= kRpgAttributeCount)
        return 0.0f;
    float value = character.attributes[attributeIndex];
    for (const RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining <= 0.0f || effect.attribute != attributeIndex)
            continue;
        if (effect.effectIndex == RpgEffect::FortifyAttribute)
            value += effect.magnitude;
        else if (effect.effectIndex == RpgEffect::DrainAttribute || effect.effectIndex == RpgEffect::DamageAttribute ||
                 effect.effectIndex == RpgEffect::AbsorbAttribute)
            value -= effect.magnitude;
    }
    return std::max(0.0f, value);
}

float RpgSystem::EffectiveSkill(const RpgCharacter &character, int skillIndex)
{
    if (skillIndex < 0 || skillIndex >= kRpgSkillCount)
        return 0.0f;
    float value = character.skills[skillIndex];
    for (const RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining <= 0.0f || effect.skill != skillIndex)
            continue;
        if (effect.effectIndex == RpgEffect::FortifySkill)
            value += effect.magnitude;
        else if (effect.effectIndex == RpgEffect::DrainSkill || effect.effectIndex == RpgEffect::DamageSkill ||
                 effect.effectIndex == RpgEffect::AbsorbSkill)
            value -= effect.magnitude;
    }
    return std::clamp(value, 0.0f, 100.0f);
}

float RpgSystem::FatigueTerm(float current, float maximum)
{
    const float normalized = maximum > 0.0f ? std::clamp(current / maximum, 0.0f, 1.0f) : 1.0f;
    return 1.25f - 0.5f * (1.0f - normalized);
}

float RpgSystem::TargetEvasion(float agility, float luck, float fatigueCurrent, float fatigueMax,
                               float sanctuaryMagnitude)
{
    const float evasion = (agility / 5.0f + luck / 10.0f) * FatigueTerm(fatigueCurrent, fatigueMax) +
                          std::min(100.0f, std::max(0.0f, sanctuaryMagnitude));
    return evasion;
}

float RpgSystem::HitChance(float weaponSkill, float agility, float luck, float fatigueCurrent, float fatigueMax,
                           float targetEvasion)
{
    const float attackTerm = (weaponSkill + agility / 5.0f + luck / 10.0f) * FatigueTerm(fatigueCurrent, fatigueMax);
    return std::round(attackTerm - targetEvasion);
}

float RpgSystem::HitChance(const RpgCharacter &attacker, const RpgVitals &attackerVitals, int weaponSkill,
                           const RpgCharacter &target, const RpgVitals &targetVitals)
{
    const float skill = weaponSkill >= 0 ? EffectiveSkill(attacker, weaponSkill) : 0.0f;
    const float targetEvasion =
        TargetEvasion(EffectiveAttribute(target, RpgAttrAgility), EffectiveAttribute(target, RpgAttrLuck),
                      targetVitals.fatigue, targetVitals.maxFatigue, 0.0f);
    return HitChance(skill, EffectiveAttribute(attacker, RpgAttrAgility), EffectiveAttribute(attacker, RpgAttrLuck),
                     attackerVitals.fatigue, attackerVitals.maxFatigue, targetEvasion);
}

float RpgSystem::WeaponDamage(const EsmWeaponData &weapon, int attackType, float attackStrength, float strength)
{
    int minimum = weapon.chopMin;
    int maximum = weapon.chopMax;
    if (attackType == 1) {
        minimum = weapon.slashMin;
        maximum = weapon.slashMax;
    } else if (attackType == 2) {
        minimum = weapon.thrustMin;
        maximum = weapon.thrustMax;
    }
    if (maximum < minimum)
        std::swap(minimum, maximum);
    const float t = std::clamp(attackStrength, 0.0f, 1.0f);
    const float base = static_cast<float>(minimum) + static_cast<float>(maximum - minimum) * t;
    const float strengthFactor = 0.5f + strength * 0.1f * 0.1f;
    return std::max(0.0f, base * strengthFactor);
}

float RpgSystem::ArmorRatingFromItem(const EsmArmorData &armor, float armorSkill)
{
    if (armor.armorRating <= 0)
        return 0.0f;
    if (armor.weight == 0.0f)
        return static_cast<float>(armor.armorRating);
    return static_cast<float>(armor.armorRating) * std::max(0.0f, armorSkill) / 30.0f;
}

float RpgSystem::ArmorRatingWeightForSlot(int armorType)
{
    switch (armorType) {
    case 1: return 0.30f; // Cuirass
    case 6:
    case 7: return 0.05f; // Gauntlets
    case 9:
    case 10: return 0.05f; // Bracers
    case 0:  // Helmet
    case 2:
    case 3:  // Pauldrons
    case 4:  // Greaves
    case 5:  // Boots
    case 8:  // Shield
        return 0.10f;
    default:
        return 0.10f;
    }
}

float RpgSystem::ArmorRatingFromInventory(const EsmPlugin &plugin, const std::vector<EsmNpcItem> &items,
                                          float armorSkill)
{
    float rating = 0.0f;
    for (const EsmNpcItem &item : items) {
        if (item.count <= 0)
            continue;
        const EsmObject *obj = plugin.FindObjectByEditorId(item.itemEditorId);
        if (obj == nullptr || obj->type != "ARMO" || !obj->armor.present)
            continue;
        rating += ArmorRatingFromItem(obj->armor, armorSkill) * ArmorRatingWeightForSlot(obj->armor.type);
    }
    return rating;
}

float RpgSystem::MitigateDamage(float damage, float armorRating)
{
    if (damage <= 0.0f)
        return 0.0f;
    const float armor = std::max(0.0f, armorRating);
    const float ratio = damage + armor > 0.0f ? damage / (damage + armor) : 1.0f;
    return damage * std::max(ratio, 0.25f);
}

float RpgSystem::EffectMagnitude(const EsmSpellEffect &effect)
{
    const float low = static_cast<float>(std::min(effect.magnitudeMin, effect.magnitudeMax));
    const float high = static_cast<float>(std::max(effect.magnitudeMin, effect.magnitudeMax));
    return 0.5f * (low + high);
}

float RpgSystem::SpellCost(const EsmObject &spell)
{
    if (spell.type != "SPEL" || !spell.spell.present)
        return 0.0f;
    return static_cast<float>(std::max(0, spell.spell.cost));
}

namespace {

bool IsRestoreVital(int effectIndex)
{
    return effectIndex == RpgEffect::RestoreHealth || effectIndex == RpgEffect::RestoreMagicka ||
           effectIndex == RpgEffect::RestoreFatigue;
}

bool IsInstantRestore(int effectIndex)
{
    return effectIndex == RpgEffect::RestoreAttribute || effectIndex == RpgEffect::RestoreSkill;
}

bool IsDamageEffect(int effectIndex)
{
    return effectIndex == RpgEffect::FireDamage || effectIndex == RpgEffect::ShockDamage ||
           effectIndex == RpgEffect::FrostDamage || effectIndex == RpgEffect::DamageHealth ||
           effectIndex == RpgEffect::DrainHealth;
}

bool IsActiveEffect(int effectIndex)
{
    switch (effectIndex) {
    case RpgEffect::Shield:
    case RpgEffect::WaterWalking:
    case RpgEffect::WaterBreathing:
    case RpgEffect::DrainAttribute:
    case RpgEffect::DrainSkill:
    case RpgEffect::FortifyAttribute:
    case RpgEffect::FortifySkill:
    case RpgEffect::FortifyHealth:
    case RpgEffect::FortifyMagicka:
    case RpgEffect::FortifyFatigue:
    case RpgEffect::FortifyMaximumMagicka:
    case RpgEffect::DamageAttribute:
    case RpgEffect::DamageSkill:
    case RpgEffect::AbsorbAttribute:
    case RpgEffect::AbsorbSkill:
        return true;
    default:
        return false;
    }
}

} // namespace

bool RpgSystem::CastEffects(RpgCharacter &character, RpgVitals &vitals, const std::vector<EsmSpellEffect> &effects,
                            float &targetDamageOut)
{
    bool any = false;
    for (const EsmSpellEffect &effect : effects) {
        const int index = effect.effectIndex;
        const float magnitude = EffectMagnitude(effect);
        const float duration = static_cast<float>(std::max(0, effect.duration));
        any = true;
        if (IsDamageEffect(index)) {
            const float total = magnitude * static_cast<float>(std::max(1, effect.duration));
            targetDamageOut += std::max(0.0f, total);
            continue;
        }
        if (index == RpgEffect::RestoreHealth) {
            if (duration > 0.0f) {
                RpgActiveEffect active;
                active.effectIndex = index;
                active.effectName = EffectName(index);
                active.magnitude = magnitude;
                active.remaining = duration;
                active.duration = duration;
                character.activeEffects.push_back(std::move(active));
            } else {
                vitals.health += magnitude;
            }
            continue;
        }
        if (index == RpgEffect::RestoreMagicka) {
            if (duration > 0.0f) {
                RpgActiveEffect active;
                active.effectIndex = index;
                active.effectName = EffectName(index);
                active.magnitude = magnitude;
                active.remaining = duration;
                active.duration = duration;
                character.activeEffects.push_back(std::move(active));
            } else {
                vitals.magicka += magnitude;
            }
            continue;
        }
        if (index == RpgEffect::RestoreFatigue) {
            if (duration > 0.0f) {
                RpgActiveEffect active;
                active.effectIndex = index;
                active.effectName = EffectName(index);
                active.magnitude = magnitude;
                active.remaining = duration;
                active.duration = duration;
                character.activeEffects.push_back(std::move(active));
            } else {
                vitals.fatigue += magnitude;
            }
            continue;
        }
        if (IsInstantRestore(index)) {
            if (index == RpgEffect::RestoreAttribute && effect.attribute >= 0 && effect.attribute < kRpgAttributeCount)
                character.attributes[effect.attribute] += magnitude;
            else if (index == RpgEffect::RestoreSkill && effect.skill >= 0 && effect.skill < kRpgSkillCount)
                character.skills[effect.skill] =
                    std::min(100.0f, character.skills[effect.skill] + magnitude);
            continue;
        }
        if (IsActiveEffect(index)) {
            RpgActiveEffect active;
            active.effectIndex = index;
            active.effectName = EffectName(index);
            active.magnitude = magnitude;
            active.remaining = duration > 0.0f ? duration : 1.0f;
            active.duration = active.remaining;
            if (index == RpgEffect::DrainAttribute || index == RpgEffect::FortifyAttribute ||
                index == RpgEffect::DamageAttribute || index == RpgEffect::AbsorbAttribute)
                active.attribute = effect.attribute;
            else if (index == RpgEffect::DrainSkill || index == RpgEffect::FortifySkill ||
                     index == RpgEffect::DamageSkill || index == RpgEffect::AbsorbSkill)
                active.skill = effect.skill;
            character.activeEffects.push_back(std::move(active));
            continue;
        }
        // Unknown/unsupported effects still count as processed cast effects.
    }
    ClampVitals(vitals);
    return any;
}

bool RpgSystem::ApplyPotion(RpgCharacter &character, RpgVitals &vitals, const EsmObject &potion)
{
    if (potion.type != "ALCH" || potion.potion.effects.empty())
        return false;
    float ignoredTargetDamage = 0.0f;
    return CastEffects(character, vitals, potion.potion.effects, ignoredTargetDamage);
}

void RpgSystem::UpdateEffects(RpgCharacter &character, RpgVitals &vitals, float deltaSeconds)
{
    if (!(deltaSeconds > 0.0f))
        return;
    bool changed = false;
    for (RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining <= 0.0f)
            continue;
        const float elapsed = std::min(deltaSeconds, effect.remaining);
        if (effect.effectIndex == RpgEffect::RestoreHealth)
            vitals.health += effect.magnitude * elapsed;
        else if (effect.effectIndex == RpgEffect::RestoreMagicka)
            vitals.magicka += effect.magnitude * elapsed;
        else if (effect.effectIndex == RpgEffect::RestoreFatigue)
            vitals.fatigue += effect.magnitude * elapsed;
        effect.remaining -= deltaSeconds;
        changed = true;
    }
    if (changed)
        ClampVitals(vitals);
    character.activeEffects.erase(
        std::remove_if(character.activeEffects.begin(), character.activeEffects.end(),
                       [](const RpgActiveEffect &effect) { return effect.remaining <= 1.0e-5f; }),
        character.activeEffects.end());
}

float RpgSystem::ActiveEffectMagnitude(const RpgCharacter &character, int effectIndex)
{
    float total = 0.0f;
    for (const RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining > 0.0f && effect.effectIndex == effectIndex)
            total += effect.magnitude;
    }
    return total;
}

bool RpgSystem::HasEffect(const RpgCharacter &character, int effectIndex)
{
    for (const RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining > 0.0f && effect.effectIndex == effectIndex)
            return true;
    }
    return false;
}

bool RpgSystem::WaterWalking(const RpgCharacter &character) { return HasEffect(character, RpgEffect::WaterWalking); }
bool RpgSystem::WaterBreathing(const RpgCharacter &character)
{
    return HasEffect(character, RpgEffect::WaterBreathing);
}
float RpgSystem::ShieldMagnitude(const RpgCharacter &character)
{
    return ActiveEffectMagnitude(character, RpgEffect::Shield);
}

int RpgSystem::AddSkillUse(RpgCharacter &character, int skillIndex, float amount)
{
    if (skillIndex < 0 || skillIndex >= kRpgSkillCount || !(amount > 0.0f))
        return 0;
    if (character.skills[skillIndex] >= 100.0f)
        return 0;
    character.skillProgress[skillIndex] += amount;
    int gained = 0;
    while (character.skillProgress[skillIndex] >= 1.0f && character.skills[skillIndex] < 100.0f) {
        character.skillProgress[skillIndex] -= 1.0f;
        character.skills[skillIndex] = std::min(100.0f, character.skills[skillIndex] + 1.0f);
        ++gained;
        const int attribute = SkillGoverningAttribute(skillIndex);
        character.attributeProgress[attribute] += 1;
        if (character.skillTiers[skillIndex] > 0)
            ++character.levelProgress;
    }
    if (character.skills[skillIndex] >= 100.0f)
        character.skillProgress[skillIndex] = 0.0f;
    return gained;
}

bool RpgSystem::ApplyLevelUp(RpgCharacter &character)
{
    if (character.levelProgress < 10)
        return false;
    character.levelProgress -= 10;
    ++character.level;
    for (int i = 0; i < kRpgAttributeCount; ++i) {
        const int gain = 1 + std::min(4, character.attributeProgress[i] / 2);
        character.attributes[i] += static_cast<float>(gain);
    }
    character.attributeProgress.fill(0);
    const float enduranceGain = character.attributes[RpgAttrEndurance] * 0.1f;
    character.levelHealthBonus += enduranceGain;
    return true;
}

void RpgSystem::ClampVitals(RpgVitals &vitals)
{
    vitals.maxHealth = std::max(1.0f, vitals.maxHealth);
    vitals.maxMagicka = std::max(0.0f, vitals.maxMagicka);
    vitals.maxFatigue = std::max(1.0f, vitals.maxFatigue);
    vitals.health = std::clamp(vitals.health, 0.0f, vitals.maxHealth);
    vitals.magicka = std::clamp(vitals.magicka, 0.0f, vitals.maxMagicka);
    vitals.fatigue = std::clamp(vitals.fatigue, 0.0f, vitals.maxFatigue);
}

} // namespace openck
