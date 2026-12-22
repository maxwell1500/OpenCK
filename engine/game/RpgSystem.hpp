// OpenCK v3.0: zero-Qt TES3 RPG character sheet, derived stats, combat math, magic and progression.
#pragma once

#include "io/EsmReader.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>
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
constexpr int SwiftSwim = 1;
constexpr int WaterWalking = 2;
constexpr int Shield = 3;
constexpr int Feather = 8;
constexpr int Jump = 9;
constexpr int Burden = 7;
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
constexpr int DisintegrateWeapon = 37;
constexpr int DisintegrateArmor = 38;
constexpr int Invisibility = 39;
constexpr int Chameleon = 40;
constexpr int Light = 41;
constexpr int Sanctuary = 42;
constexpr int NightEye = 43;
constexpr int Blind = 47;
constexpr int Sound = 48;
constexpr int CalmHumanoid = 49;
constexpr int CalmCreature = 50;
constexpr int FrenzyHumanoid = 51;
constexpr int FrenzyCreature = 52;
constexpr int DemoralizeHumanoid = 53;
constexpr int DemoralizeCreature = 54;
constexpr int RallyHumanoid = 55;
constexpr int RallyCreature = 56;
constexpr int RestoreAttribute = 74;
constexpr int Soultrap = 58;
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
constexpr int Levitate = 10;
constexpr int SlowFall = 11;
constexpr int Poison = 27;
constexpr int Paralyze = 45;
constexpr int Silence = 46;
constexpr int Dispel = 57;
constexpr int CureCommonDisease = 69;
constexpr int CureBlightDisease = 70;
constexpr int CureCorprusDisease = 71;
constexpr int CurePoison = 72;
constexpr int CureParalyzation = 73;
constexpr int RemoveCurse = 100;
constexpr int SummonScamp = 102;
constexpr int SummonCreature05 = 121;
constexpr int WeaknessToFire = 28;
constexpr int WeaknessToFrost = 29;
constexpr int WeaknessToShock = 30;
constexpr int WeaknessToMagicka = 31;
constexpr int WeaknessToCommonDisease = 32;
constexpr int WeaknessToBlightDisease = 33;
constexpr int WeaknessToCorprusDisease = 34;
constexpr int WeaknessToPoison = 35;
constexpr int SpellAbsorption = 67;
constexpr int Reflect = 68;
constexpr int ResistFire = 90;
constexpr int ResistFrost = 91;
constexpr int ResistShock = 92;
constexpr int ResistMagicka = 93;
constexpr int ResistCommonDisease = 94;
constexpr int ResistBlightDisease = 95;
constexpr int ResistCorprusDisease = 96;
constexpr int ResistPoison = 97;
constexpr int ResistParalysis = 99;
constexpr int Corprus = 132;
constexpr int SunDamage = 135;
constexpr int FortifyAttack = 117;
constexpr int CommandCreature = 118;
constexpr int CommandHumanoid = 119;
constexpr int BoundDagger = 120;
constexpr int BoundLongsword = 121;
constexpr int BoundMace = 122;
constexpr int BoundBattleAxe = 123;
constexpr int BoundSpear = 124;
constexpr int BoundLongbow = 125;
constexpr int BoundCuirass = 127;
constexpr int BoundHelm = 128;
constexpr int BoundBoots = 129;
constexpr int BoundShield = 130;
constexpr int BoundGloves = 131;
constexpr int Mark = 60;
constexpr int Recall = 61;
constexpr int DivineIntervention = 62;
constexpr int AlmsiviIntervention = 63;
constexpr int DetectAnimal = 64;
constexpr int DetectEnchantment = 65;
constexpr int DetectKey = 66;
constexpr int TurnUndead = 101;
constexpr int StuntedMagicka = 136;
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
    std::string sourceSpell; // lower-case spell id for disease/curse effects; empty for casts
    int attribute = -1;
    int skill = -1;
    float magnitude = 0.0f;
    float remaining = 0.0f;
    float duration = 0.0f;
    bool permanent = false;
};

struct RpgCharacter {
    std::string raceId = "Imperial";
    std::string classId = "Acrobat";
    std::string birthSignId;
    bool female = false;
    std::string factionId;
    int factionRank = 0;
    int reputation = 0;
    int level = 1;
    std::array<float, kRpgAttributeCount> attributes{};
    std::array<float, kRpgSkillCount> skills{};
    std::array<float, kRpgSkillCount> skillProgress{};
    std::array<uint8_t, kRpgSkillCount> skillTiers{}; // 0 misc, 1 minor, 2 major
    std::array<int32_t, kRpgAttributeCount> attributeProgress{};
    int levelProgress = 0; // major/minor skill-ups toward the 10 needed for a level
    float levelHealthBonus = 0.0f;
    std::vector<RpgActiveEffect> activeEffects;
    std::array<float, 144> baseEffectMagnitude{}; // script Set/ModResist* base values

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
    static float HandToHandDamage(float skill, float strength);
    static float ArmorRatingFromItem(const EsmArmorData &armor, float armorSkill = 30.0f);
    static int ArmorSkillForItem(const EsmPlugin &plugin, const EsmArmorData &armor);
    static float ArmorRatingWeightForSlot(int armorType);
    static float ArmorRatingFromInventory(const EsmPlugin &plugin, const std::vector<EsmNpcItem> &items,
                                          float armorSkill = 30.0f);
    static float MitigateDamage(float damage, float armorRating);

    static float EffectMagnitude(const EsmSpellEffect &effect);
    static float SpellCost(const EsmObject &spell);
    static bool CastEffects(RpgCharacter &character, RpgVitals &vitals, const std::vector<EsmSpellEffect> &effects,
                            float &targetDamageOut, const std::string &source = std::string(),
                            bool permanent = false);
    static bool ApplyPotion(RpgCharacter &character, RpgVitals &vitals, const EsmObject &potion);
    static void UpdateEffects(RpgCharacter &character, RpgVitals &vitals, float deltaSeconds);
    static float ActiveEffectMagnitude(const RpgCharacter &character, int effectIndex);
    static bool HasEffect(const RpgCharacter &character, int effectIndex);
    static bool WaterWalking(const RpgCharacter &character);
    static bool WaterBreathing(const RpgCharacter &character);
    static float ShieldMagnitude(const RpgCharacter &character);
    static bool IsParalyzed(const RpgCharacter &character);
    static float LevitateMagnitude(const RpgCharacter &character);
    static float ResistMultiplier(const RpgCharacter &character, int resistEffect, int weaknessEffect);
    static float ElementalMultiplier(const RpgCharacter &character, int damageEffect);
    static float DiseaseResistanceChance(const RpgCharacter &character, int spellType, bool corprus);
    static float ReflectChance(const RpgCharacter &character);
    static float SpellAbsorptionChance(const RpgCharacter &character);

    static int AddSkillUse(RpgCharacter &character, int skillIndex, float amount = 1.0f);
    static bool LevelUpReady(const RpgCharacter &character) { return character.levelProgress >= 10; }
    static std::array<int, kRpgAttributeCount> LevelUpMultipliers(const RpgCharacter &character);
    static bool ApplyLevelUp(RpgCharacter &character, const std::vector<int> &attributes);
    static void ClampVitals(RpgVitals &vitals);
};

} // namespace openck
