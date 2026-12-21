// OpenCK v3.0: zero-Qt TES3 RPG character sheet, derived stats, combat math, magic and progression.
#pragma once

#include "io/EsmReader.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

constexpr int kRpgAttributeCount = 8;
constexpr int kRpgSkillCount = 27;

enum RpgAttributeIndex {
    RpgAttrStrength = 0,
    RpgAttrIntelligence = 1,
    RpgAttrWillpower = 2,
    RpgAttrAgility = 3,
    RpgAttrSpeed = 4,
    RpgAttrEndurance = 5,
    RpgAttrPersonality = 6,
    RpgAttrLuck = 7,
};

enum RpgSkillIndex {
    RpgSkillBlock = 0,
    RpgSkillArmorer = 1,
    RpgSkillMediumArmor = 2,
    RpgSkillHeavyArmor = 3,
    RpgSkillBluntWeapon = 4,
    RpgSkillLongBlade = 5,
    RpgSkillAxe = 6,
    RpgSkillSpear = 7,
    RpgSkillAthletics = 8,
    RpgSkillEnchant = 9,
    RpgSkillDestruction = 10,
    RpgSkillAlteration = 11,
    RpgSkillIllusion = 12,
    RpgSkillConjuration = 13,
    RpgSkillMysticism = 14,
    RpgSkillRestoration = 15,
    RpgSkillAlchemy = 16,
    RpgSkillUnarmored = 17,
    RpgSkillSecurity = 18,
    RpgSkillSneak = 19,
    RpgSkillAcrobatics = 20,
    RpgSkillLightArmor = 21,
    RpgSkillShortBlade = 22,
    RpgSkillMarksman = 23,
    RpgSkillMercantile = 24,
    RpgSkillSpeechcraft = 25,
    RpgSkillHandToHand = 26,
};

namespace RpgEffect {
constexpr int WaterBreathing = 0;
constexpr int WaterWalking = 2;
constexpr int Shield = 3;
constexpr int FireDamage = 14;
constexpr int ShockDamage = 15;
constexpr int FrostDamage = 16;
constexpr int DrainAttribute = 17;
constexpr int DrainHealth = 18;
constexpr int DrainMagicka = 19;
constexpr int DrainFatigue = 20;
constexpr int DrainSkill = 21;
constexpr int DamageAttribute = 22;
constexpr int DamageHealth = 23;
constexpr int DamageMagicka = 24;
constexpr int DamageFatigue = 25;
constexpr int DamageSkill = 26;
constexpr int RestoreAttribute = 74;
constexpr int RestoreHealth = 75;
constexpr int RestoreMagicka = 76;
constexpr int RestoreFatigue = 77;
constexpr int RestoreSkill = 78;
constexpr int FortifyAttribute = 79;
constexpr int FortifyHealth = 80;
constexpr int FortifyMagicka = 81;
constexpr int FortifyFatigue = 82;
constexpr int FortifySkill = 83;
constexpr int FortifyMaximumMagicka = 84;
constexpr int AbsorbAttribute = 85;
constexpr int AbsorbHealth = 86;
constexpr int AbsorbMagicka = 87;
constexpr int AbsorbFatigue = 88;
constexpr int AbsorbSkill = 89;
} // namespace RpgEffect

struct RpgVitals {
    float health = 100.0f;
    float maxHealth = 100.0f;
    float magicka = 50.0f;
    float maxMagicka = 50.0f;
    float fatigue = 100.0f;
    float maxFatigue = 100.0f;
};

struct RpgActiveEffect {
    int effectIndex = -1;
    std::string effectName;
    int attribute = -1;
    int skill = -1;
    float magnitude = 0.0f;
    float remaining = 0.0f;
    float duration = 0.0f;
};

struct RpgCharacter {
    std::string raceId = "Imperial";
    std::string classId = "Acrobat";
    bool female = false;
    std::string factionId;
    int factionRank = 0;
    int level = 1;
    std::array<float, kRpgAttributeCount> attributes{};
    std::array<float, kRpgSkillCount> skills{};
    std::array<float, kRpgSkillCount> skillProgress{};
    std::array<uint8_t, kRpgSkillCount> skillTiers{}; // 0 misc, 1 minor, 2 major
    std::array<int32_t, kRpgAttributeCount> attributeProgress{};
    int levelProgress = 0; // major/minor skill-ups toward the 10 needed for a level
    float levelHealthBonus = 0.0f;
    std::vector<RpgActiveEffect> activeEffects;

    RpgCharacter();
};

struct RpgDerivedStats {
    float maxHealth = 100.0f;
    float maxMagicka = 50.0f;
    float maxFatigue = 100.0f;
};

class RpgSystem {
public:
    static const char *AttributeName(int index);
    static const char *SkillName(int index);
    static const char *EffectName(int index);
    static int SkillGoverningAttribute(int skillIndex);
    static int SkillSpecialization(int skillIndex);
    static int MagicSchoolSkill(int schoolIndex);
    static int WeaponSkillForType(int weaponType);

    static bool WorldHasRpgData(const EsmPlugin &plugin);
    static void InitCharacter(RpgCharacter &character, const EsmPlugin &plugin, const std::string &raceId,
                              const std::string &classId, bool female);
    static std::string RaceDisplayName(const EsmPlugin &plugin, const std::string &raceId);
    static std::string ClassDisplayName(const EsmPlugin &plugin, const std::string &classId);

    static RpgDerivedStats Derive(const RpgCharacter &character);
    static float EffectiveAttribute(const RpgCharacter &character, int attributeIndex);
    static float EffectiveSkill(const RpgCharacter &character, int skillIndex);
    static float FatigueTerm(float current, float maximum);
    static float TargetEvasion(float agility, float luck, float fatigueCurrent, float fatigueMax,
                               float sanctuaryMagnitude = 0.0f);
    static float HitChance(float weaponSkill, float agility, float luck, float fatigueCurrent, float fatigueMax,
                           float targetEvasion);
    static float HitChance(const RpgCharacter &attacker, const RpgVitals &attackerVitals, int weaponSkill,
                           const RpgCharacter &target, const RpgVitals &targetVitals);

    static float WeaponDamage(const EsmWeaponData &weapon, int attackType, float attackStrength, float strength);
    static float ArmorRatingFromItem(const EsmArmorData &armor, float armorSkill = 30.0f);
    static float ArmorRatingWeightForSlot(int armorType);
    static float ArmorRatingFromInventory(const EsmPlugin &plugin, const std::vector<EsmNpcItem> &items,
                                          float armorSkill = 30.0f);
    static float MitigateDamage(float damage, float armorRating);

    static float EffectMagnitude(const EsmSpellEffect &effect);
    static float SpellCost(const EsmObject &spell);
    static bool CastEffects(RpgCharacter &character, RpgVitals &vitals, const std::vector<EsmSpellEffect> &effects,
                            float &targetDamageOut);
    static bool ApplyPotion(RpgCharacter &character, RpgVitals &vitals, const EsmObject &potion);
    static void UpdateEffects(RpgCharacter &character, RpgVitals &vitals, float deltaSeconds);
    static float ActiveEffectMagnitude(const RpgCharacter &character, int effectIndex);
    static bool HasEffect(const RpgCharacter &character, int effectIndex);
    static bool WaterWalking(const RpgCharacter &character);
    static bool WaterBreathing(const RpgCharacter &character);
    static float ShieldMagnitude(const RpgCharacter &character);

    static int AddSkillUse(RpgCharacter &character, int skillIndex, float amount = 1.0f);
    static bool LevelUpReady(const RpgCharacter &character) { return character.levelProgress >= 10; }
    static bool ApplyLevelUp(RpgCharacter &character);
    static void ClampVitals(RpgVitals &vitals);
};

} // namespace openck
