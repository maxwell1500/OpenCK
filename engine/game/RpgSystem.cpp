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
    derived.maxHealth += std::max(0.0f, ActiveEffectMagnitude(character, RpgEffect::FortifyHealth));
    derived.maxMagicka += std::max(0.0f, ActiveEffectMagnitude(character, RpgEffect::FortifyMagicka));
    derived.maxMagicka += std::max(0.0f, ActiveEffectMagnitude(character, RpgEffect::FortifyMaximumMagicka));
    derived.maxFatigue += std::max(0.0f, ActiveEffectMagnitude(character, RpgEffect::FortifyFatigue));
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

float RpgSystem::HandToHandDamage(float skill, float strength)
{
    return std::max(1.0f, std::floor(std::max(0.0f, skill) * 0.12f + std::max(0.0f, strength) * 0.08f));
}

float RpgSystem::ArmorRatingFromItem(const EsmArmorData &armor, float armorSkill)
{
    if (armor.armorRating <= 0)
        return 0.0f;
    if (armor.weight == 0.0f)
        return static_cast<float>(armor.armorRating);
    return static_cast<float>(armor.armorRating) * std::max(0.0f, armorSkill) / 30.0f;
}

int RpgSystem::ArmorSkillForItem(const EsmPlugin &plugin, const EsmArmorData &armor)
{
    const char *weightGmst = "iCuirassWeight";
    float fallbackWeight = 30.0f;
    switch (armor.type) {
    case 0: weightGmst = "iHelmWeight"; fallbackWeight = 5.0f; break;
    case 1: weightGmst = "iCuirassWeight"; fallbackWeight = 30.0f; break;
    case 2:
    case 3: weightGmst = "iPauldronWeight"; fallbackWeight = 10.0f; break;
    case 4: weightGmst = "iGreavesWeight"; fallbackWeight = 10.0f; break;
    case 5: weightGmst = "iBootsWeight"; fallbackWeight = 10.0f; break;
    case 6:
    case 7:
    case 9:
    case 10: weightGmst = "iGauntletWeight"; fallbackWeight = 5.0f; break;
    case 8: weightGmst = "iShieldWeight"; fallbackWeight = 15.0f; break;
    default: return RpgSkillHeavyArmor;
    }
    float weightBase = fallbackWeight;
    plugin.GetGameSettingFloat(weightGmst, weightBase);
    weightBase = std::floor(weightBase);
    float lightMax = 0.3f;
    float medMax = 0.6f;
    plugin.GetGameSettingFloat("fLightMaxMod", lightMax);
    plugin.GetGameSettingFloat("fMedMaxMod", medMax);
    const float eps = 0.0005f;
    if (armor.weight <= weightBase * lightMax + eps)
        return RpgSkillLightArmor;
    if (armor.weight <= weightBase * medMax + eps)
        return RpgSkillMediumArmor;
    return RpgSkillHeavyArmor;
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
                            float &targetDamageOut, const std::string &source, bool permanent)
{
    bool any = false;
    auto pushActive = [&](int index, float magnitude, int duration, int attribute, int skill) {
        RpgActiveEffect active;
        active.effectIndex = index;
        active.effectName = EffectName(index);
        active.magnitude = magnitude;
        active.remaining = duration > 0 ? static_cast<float>(duration) : 1.0f;
        active.duration = active.remaining;
        active.sourceSpell = source;
        active.permanent = permanent;
        active.attribute = attribute;
        active.skill = skill;
        character.activeEffects.push_back(std::move(active));
    };
    for (const EsmSpellEffect &effect : effects) {
        const int index = effect.effectIndex;
        const float magnitude = EffectMagnitude(effect);
        const int duration = std::max(0, effect.duration);
        any = true;
        int attr = -1;
        int skill = -1;
        if (index == RpgEffect::DrainAttribute || index == RpgEffect::FortifyAttribute ||
            index == RpgEffect::DamageAttribute || index == RpgEffect::AbsorbAttribute)
            attr = effect.attribute;
        else if (index == RpgEffect::DrainSkill || index == RpgEffect::FortifySkill ||
                 index == RpgEffect::DamageSkill || index == RpgEffect::AbsorbSkill)
            skill = effect.skill;
        if (IsDamageEffect(index) || index == RpgEffect::SunDamage) {
            targetDamageOut += magnitude * static_cast<float>(std::max(1, duration));
            continue;
        }
        if (index == RpgEffect::RestoreHealth || index == RpgEffect::AbsorbHealth) {
            if (duration > 0)
                pushActive(index, magnitude, duration, -1, -1);
            else
                vitals.health += magnitude;
            continue;
        }
        if (index == RpgEffect::RestoreMagicka || index == RpgEffect::AbsorbMagicka) {
            if (duration > 0)
                pushActive(index, magnitude, duration, -1, -1);
            else
                vitals.magicka += magnitude;
            continue;
        }
        if (index == RpgEffect::RestoreFatigue || index == RpgEffect::AbsorbFatigue) {
            if (duration > 0)
                pushActive(index, magnitude, duration, -1, -1);
            else
                vitals.fatigue += magnitude;
            continue;
        }
        if (index == RpgEffect::DrainMagicka || index == RpgEffect::DamageMagicka) {
            vitals.magicka = std::max(0.0f, vitals.magicka - magnitude);
            if (index == RpgEffect::DrainMagicka)
                pushActive(index, magnitude, duration, -1, -1);
            continue;
        }
        if (index == RpgEffect::DrainFatigue || index == RpgEffect::DamageFatigue) {
            vitals.fatigue = std::max(0.0f, vitals.fatigue - magnitude);
            if (index == RpgEffect::DrainFatigue)
                pushActive(index, magnitude, duration, -1, -1);
            continue;
        }
        if (IsInstantRestore(index)) {
            if (index == RpgEffect::RestoreAttribute && attr >= 0 && attr < kRpgAttributeCount)
                character.attributes[attr] += magnitude;
            else if (index == RpgEffect::RestoreSkill && skill >= 0 && skill < kRpgSkillCount)
                character.skills[skill] = std::min(100.0f, character.skills[skill] + magnitude);
            continue;
        }
        if (index == RpgEffect::Dispel) {
            character.activeEffects.erase(
                std::remove_if(character.activeEffects.begin(), character.activeEffects.end(),
                               [](const RpgActiveEffect &fx) { return fx.sourceSpell.empty(); }),
                character.activeEffects.end());
            continue;
        }
        if (index == RpgEffect::CureParalyzation) {
            character.activeEffects.erase(
                std::remove_if(character.activeEffects.begin(), character.activeEffects.end(),
                               [](const RpgActiveEffect &fx) { return fx.effectIndex == RpgEffect::Paralyze; }),
                character.activeEffects.end());
            continue;
        }
        if (index == RpgEffect::CurePoison) {
            character.activeEffects.erase(
                std::remove_if(character.activeEffects.begin(), character.activeEffects.end(),
                               [](const RpgActiveEffect &fx) { return fx.effectIndex == RpgEffect::Poison; }),
                character.activeEffects.end());
            continue;
        }
        // Disease/curse spell removal is handled by GameSession, which owns the
        // spellbook and the spell->effect association.
        if (index == RpgEffect::CureCommonDisease || index == RpgEffect::CureBlightDisease ||
            index == RpgEffect::CureCorprusDisease || index == RpgEffect::RemoveCurse)
            continue;
        const bool summonEffect = index >= RpgEffect::SummonScamp && index <= RpgEffect::SummonCreature05;
        if (permanent || IsActiveEffect(index) || duration > 0.0f || index == RpgEffect::Paralyze ||
            index == RpgEffect::Levitate || index == RpgEffect::Poison || summonEffect) {
            pushActive(index, magnitude, duration, attr, skill);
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
    for (RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining <= 0.0f || effect.permanent)
            continue;
        const float elapsed = std::min(deltaSeconds, effect.remaining);
        if (effect.effectIndex == RpgEffect::RestoreHealth || effect.effectIndex == RpgEffect::AbsorbHealth)
            vitals.health += effect.magnitude * elapsed;
        else if (effect.effectIndex == RpgEffect::RestoreMagicka || effect.effectIndex == RpgEffect::AbsorbMagicka)
            vitals.magicka += effect.magnitude * elapsed;
        else if (effect.effectIndex == RpgEffect::RestoreFatigue || effect.effectIndex == RpgEffect::AbsorbFatigue)
            vitals.fatigue += effect.magnitude * elapsed;
        else if (effect.effectIndex == RpgEffect::Poison)
            vitals.health -= effect.magnitude * elapsed;
        else if (effect.effectIndex == RpgEffect::SunDamage)
            vitals.health -= effect.magnitude * elapsed;
        effect.remaining -= deltaSeconds;
    }
    ClampVitals(vitals);
    character.activeEffects.erase(
        std::remove_if(character.activeEffects.begin(), character.activeEffects.end(),
                       [](const RpgActiveEffect &effect) {
                           return !effect.permanent && effect.remaining <= 1.0e-5f;
                       }),
        character.activeEffects.end());
}

float RpgSystem::ActiveEffectMagnitude(const RpgCharacter &character, int effectIndex)
{
    float total = effectIndex >= 0 && effectIndex < static_cast<int>(character.baseEffectMagnitude.size())
                      ? character.baseEffectMagnitude[static_cast<size_t>(effectIndex)]
                      : 0.0f;
    for (const RpgActiveEffect &effect : character.activeEffects) {
        if (effect.remaining > 0.0f && effect.effectIndex == effectIndex)
            total += effect.magnitude;
    }
    return total;
}

bool RpgSystem::HasEffect(const RpgCharacter &character, int effectIndex)
{
    return ActiveEffectMagnitude(character, effectIndex) > 0.0f;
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

bool RpgSystem::IsParalyzed(const RpgCharacter &character) { return HasEffect(character, RpgEffect::Paralyze); }

float RpgSystem::LevitateMagnitude(const RpgCharacter &character)
{
    return ActiveEffectMagnitude(character, RpgEffect::Levitate);
}

float RpgSystem::ResistMultiplier(const RpgCharacter &character, int resistEffect, int weaknessEffect)
{
    const float resist = ActiveEffectMagnitude(character, resistEffect);
    const float weakness = ActiveEffectMagnitude(character, weaknessEffect);
    return std::clamp(1.0f - 0.01f * (resist - weakness), 0.0f, 2.0f);
}

float RpgSystem::ElementalMultiplier(const RpgCharacter &character, int damageEffect)
{
    if (damageEffect == RpgEffect::FireDamage)
        return ResistMultiplier(character, RpgEffect::ResistFire, RpgEffect::WeaknessToFire);
    if (damageEffect == RpgEffect::FrostDamage)
        return ResistMultiplier(character, RpgEffect::ResistFrost, RpgEffect::WeaknessToFrost);
    if (damageEffect == RpgEffect::ShockDamage)
        return ResistMultiplier(character, RpgEffect::ResistShock, RpgEffect::WeaknessToShock);
    return 1.0f;
}

float RpgSystem::DiseaseResistanceChance(const RpgCharacter &character, int spellType, bool corprus)
{
    int resistEffect = -1;
    int weaknessEffect = -1;
    if (corprus) {
        resistEffect = RpgEffect::ResistCorprusDisease;
        weaknessEffect = RpgEffect::WeaknessToCorprusDisease;
    } else if (spellType == 2) {
        resistEffect = RpgEffect::ResistBlightDisease;
        weaknessEffect = RpgEffect::WeaknessToBlightDisease;
    } else if (spellType == 3) {
        resistEffect = RpgEffect::ResistCommonDisease;
        weaknessEffect = RpgEffect::WeaknessToCommonDisease;
    } else {
        return 1.0f;
    }
    const float resist = ActiveEffectMagnitude(character, resistEffect);
    const float weakness = ActiveEffectMagnitude(character, weaknessEffect);
    return std::clamp(1.0f - 0.01f * (resist - weakness), 0.0f, 1.0f);
}

float RpgSystem::ReflectChance(const RpgCharacter &character)
{
    return std::clamp(ActiveEffectMagnitude(character, RpgEffect::Reflect), 0.0f, 100.0f);
}

float RpgSystem::SpellAbsorptionChance(const RpgCharacter &character)
{
    return std::clamp(ActiveEffectMagnitude(character, RpgEffect::SpellAbsorption), 0.0f, 100.0f);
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

std::array<int, kRpgAttributeCount> RpgSystem::LevelUpMultipliers(const RpgCharacter &character)
{
    std::array<int, kRpgAttributeCount> multipliers{};
    for (int i = 0; i < kRpgAttributeCount; ++i)
        multipliers[static_cast<size_t>(i)] = std::clamp(1 + character.attributeProgress[static_cast<size_t>(i)] / 2, 1, 5);
    return multipliers;
}

bool RpgSystem::ApplyLevelUp(RpgCharacter &character, const std::vector<int> &attributes)
{
    if (character.levelProgress < 10 || attributes.size() != 3)
        return false;
    std::array<bool, kRpgAttributeCount> chosen{};
    for (int index : attributes) {
        if (index < 0 || index >= kRpgAttributeCount || chosen[static_cast<size_t>(index)])
            return false;
        chosen[static_cast<size_t>(index)] = true;
    }
    character.levelProgress -= 10;
    ++character.level;
    const std::array<int, kRpgAttributeCount> multipliers = LevelUpMultipliers(character);
    for (int i = 0; i < kRpgAttributeCount; ++i) {
        if (chosen[static_cast<size_t>(i)])
            character.attributes[static_cast<size_t>(i)] += static_cast<float>(multipliers[static_cast<size_t>(i)]);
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
