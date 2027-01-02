// OpenCK v3.0: zero-Qt TES3 (Morrowind) and TES4 / Skyrim SE .esm reader.
// Decodes STAT/NPC_/DOOR/CONT/WEAP/ARMO/ALCH/AMMO objects, CELL and placed refs
// (EDID, MODL, DATA, NAME, FULL, XTEL; TES3 NAME/FNAM/MODL, FRMR, XSCL, DODT/DNAM).
#pragma once

#include "PhysicsWorld.hpp"
#include "script/MwScript.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace openck {

// Load-order slot allocation for stacked overlays: full plugins use bytes 0x00..0xFC
// (253 slots), medium masters (header flag 0x400) have a dedicated 0xFD slot space
// (0..255) so they never consume a full slot, and light plugins use 0xFE (4096 slots).
struct EsmOverlaySlotState {
    uint32_t nextFullSlot = 0;
    uint32_t nextMediumSlot = 0;
    uint32_t nextLightSlot = 0;
};
struct EsmOverlaySlotAssignment {
    bool isLight = false;
    bool isMedium = false;
    uint32_t index = 0;
};
inline bool AllocateOverlayPluginSlot(EsmOverlaySlotState &state, uint32_t headerFlags, bool eslExtension,
                                      EsmOverlaySlotAssignment &out, std::string &error)
{
    const bool isLight = (headerFlags & 0x200u) != 0u || eslExtension;
    const bool isMedium = (headerFlags & 0x400u) != 0u;
    if (isLight) {
        if (state.nextLightSlot > 4095u) {
            error = "light plugin (.esl) slot limit exceeded";
            return false;
        }
        out = EsmOverlaySlotAssignment{true, isMedium, state.nextLightSlot++};
    } else if (isMedium) {
        if (state.nextMediumSlot > 255u) {
            error = "medium-master plugin slot limit (256) exceeded";
            return false;
        }
        out = EsmOverlaySlotAssignment{false, true, state.nextMediumSlot++};
    } else {
        if (state.nextFullSlot >= 253u) {
            error = "plugin load-order slot limit (253) exceeded";
            return false;
        }
        out = EsmOverlaySlotAssignment{false, false, state.nextFullSlot++};
    }
    return true;
}

struct EsmPartRef {
    uint8_t part = 0;           // ARMO/CLOT INDX (PartReferenceType 0..26)
    std::string maleEditorId;   // BNAM
    std::string femaleEditorId; // CNAM
};

struct EsmNpcItem {
    int32_t count = 0; // NPCO count
    std::string itemEditorId;
};

// TES3 AI package subrecords (AI_W / AI_T / AI_F / AI_E / AI_A + CNDT).
struct EsmAiPackage {
    enum class Type { Wander, Travel, Follow, Escort, Activate };
    Type type = Type::Wander;
    // AI_W
    int16_t distance = 0;
    int16_t duration = 0;
    uint8_t timeOfDay = 0;
    uint8_t idle[8] = {};
    uint8_t shouldRepeat = 0;
    // AI_T / AI_F / AI_E target position (game units).
    Vec3 position{};
    std::string targetEditorId; // AI_F / AI_E id or AI_A object name
    std::string cellName;       // CNDT
};

struct EsmItemData {
    bool present = false;
    float weight = 0.0f;
    int32_t value = 0;
    int32_t type = 0; // CLOT slot type / BOOK scroll flag / MISC flags
    int32_t flags = 0;
    int32_t uses = 0;
    float quality = 0.0f;
};

struct EsmAiData {
    bool present = false;
    uint16_t hello = 0;
    uint8_t fight = 30;
    uint8_t flee = 30;
    uint8_t alarm = 0;
    int32_t services = 0; // NPC_ Services bitmask (AIDT)
};

struct EsmTransportDest {
    Vec3 position{}; // game units (cm, Z-up)
    Vec3 rotation{}; // radians
    std::string cellName; // DNAM destination cell
};

struct EsmContainerData {
    bool present = false;
    float maxWeight = 0.0f; // CNDT
    int32_t flags = 0;      // FLAG
};

struct EsmDialogueCondition {
    std::string rule; // raw SCVR rule text
    uint8_t index = 0;
    char function = '0'; // '1' numeric function, '2' global, '3' local, '4' journal, '5' item, '6' dead, '7'-'C' inverted
    int functionNumber = 0;
    char valueType = 'l'; // 's' short, 'l' long, 'f' float
    char comparison = '0'; // '0' =, '1' !=, '2' >, '3' >=, '4' <, '5' <=
    std::string variable;
    bool isFloat = false;
    int32_t intValue = 0;
    float floatValue = 0.0f;
    bool valid = false;
};

// TES5 CTDA condition. Standard Skyrim records are 32 bytes; the Sunforge synthetic
// fixture uses a compact 28-byte layout (function u32 at +4, param1 at +8, value f32 at +24).
struct EsmSkyrimCondition {
    uint8_t operatorFlags = 0; // top 3 bits: 0 ==, 1 !=, 2 >, 3 >=, 4 <, 5 <=
    float comparisonValue = 0.0f;
    uint16_t function = 0; // CTDA function index (Skyrim = Creation Kit id - 4096)
    uint32_t param1 = 0;
    uint32_t param2 = 0;
};

struct EsmVmAdProperty {
    std::string name;
    std::string typeName; // Object, String, Int, Float, Bool
    uint8_t status = 1;
    uint32_t objectFormId = 0;
    int16_t alias = -1;
    std::string stringValue;
    int32_t intValue = 0;
    float floatValue = 0.0f;
    bool boolValue = false;
};

struct EsmVmAdScript {
    std::string name;
    uint8_t status = 0;
    std::vector<EsmVmAdProperty> properties;
};

struct EsmVmAdFragment {
    uint16_t stageIndex = 0; // QUST INDX index
    int16_t unknown = 0;
    int32_t logEntry = -1;
    std::string scriptName;
    std::string functionName;
};

struct EsmVmAd {
    bool present = false;
    uint16_t version = 0;
    uint8_t objectFormat = 0;
    std::vector<EsmVmAdScript> scripts;
    std::string fragmentFile;
    uint8_t fragmentFlags = 0;
    std::vector<EsmVmAdFragment> fragments;
};

struct EsmObScriptVar {
    uint32_t index = 1; // 1-based SLSD variable index
    bool isInt = true;  // SLSD[16] == 1 -> int/short/long/ref; == 0 -> float
    std::string name;   // SCVR
};

struct EsmObScriptRef {
    bool isLocalVar = false; // false = SCRO formId, true = SCRV 1-based local variable index
    uint32_t value = 0;
};

struct EsmObScriptData {
    bool present = false;
    uint32_t refCount = 0;
    uint32_t compiledSize = 0;
    uint32_t variableCount = 0;
    uint16_t scriptType = 0; // 0=Object, 1=Quest, 0x100=MagicEffect
    uint16_t flags = 0;
    std::string source;             // SCTX
    std::vector<uint8_t> compiled;  // SCDA
    std::vector<EsmObScriptVar> vars;
    std::vector<EsmObScriptRef> refs; // 1-based SCRO/SCRV table in record order
};

struct EsmQuestAlias {
    uint32_t aliasId = 0;         // ALST / ALLS
    std::string name;             // ALID
    uint32_t forcedRefFormId = 0; // ALFR
    uint32_t uniqueActorFormId = 0; // ALUA
};

struct EsmQuestStage {
    int16_t index = 0;            // INDX
    uint8_t flags = 0;            // QSDT (bit0 = Complete Quest)
    std::string logEntry;         // CNAM
    EsmObScriptData resultScript; // SCHR/SCDA/SCTX/SLSD/SCVR/SCRO/SCRV
};

struct EsmQuestData {
    bool present = false;
    uint8_t flags = 0;         // DNAM[0]
    uint8_t priority = 0;      // DNAM[1]
    float questDelay = 0.0f;   // DNAM+4
    uint32_t scriptFormId = 0; // SCRI -> SCPT
    std::vector<EsmQuestStage> stages;
    std::vector<EsmQuestAlias> aliases;
};

struct EsmDialogueInfo {
    std::string id;             // INAM
    std::string prev;           // PNAM
    std::string next;           // NNAM
    int32_t type = 0;           // DATA[0]
    int32_t disposition = 0;    // DATA[1], or journal index when type == 4
    int8_t rank = -1;           // DATA[8]
    int8_t gender = -1;         // DATA[9]
    int8_t pcRank = -1;         // DATA[10]
    std::string actorEditorId;  // ONAM
    std::string raceEditorId;   // RNAM
    std::string classEditorId;  // CNAM
    std::string factionEditorId; // FNAM ("FFFF" = factionless)
    std::string cellEditorId;   // ANAM
    std::string pcFactionEditorId; // DNAM
    std::string responseText;   // NAME (TES3) or CNAM (TES5)
    std::string sound;          // SNAM
    std::string resultScript;   // BNAM
    int questStatus = 0;        // QSTN/QSTF/QSTR
    std::vector<EsmDialogueCondition> conditions; // SCVR + INTV/FLTV
    bool deleted = false;
    // TES5 DIAL/INFO additions.
    uint32_t formId = 0;
    uint32_t speakerFormId = 0; // ANAM
    bool tes5 = false;
    bool hasTrdt = false;
    uint32_t emotionType = 0;
    uint32_t emotionValue = 0;
    uint8_t responseNumber = 0;
    EsmVmAd vmad;
    std::vector<EsmObScriptData> obResultScripts;
    std::vector<EsmSkyrimCondition> skyrimConditions;
};

struct EsmDialogueInfoRef {
    uint64_t fileOffset = 0;
    uint32_t payloadSize = 0;
};

struct EsmDialogue {
    std::string editorId; // NAME (topic id)
    uint8_t type = 0;     // DATA: 0 topic, 1 voice, 2 greeting, 3 persuasion, 4 journal
    std::vector<EsmDialogueInfoRef> infoRefs; // file-backed lazy INFO index
    std::vector<EsmDialogueInfo> infos;       // populated by in-memory Parse()
    // TES5 DIAL additions.
    uint32_t formId = 0;
    std::string fullName;
    uint32_t firstInfoFormId = 0; // Sunforge DIAL INAM
    bool tes5 = false;
};

// TES3 RPG record payloads (WEAP WPDT, ARMO AODT, RACE RADT, CLAS CLDT, SKIL SKDT,
// FACT FADT/RNAM, SPEL SPDT/ENAM, ENCH ENDT/ENAM, MGEF MEDT, ALCH ENAM).
struct EsmSpellEffect {
    int16_t effectIndex = 0; // MagicEffect index 0..142
    int8_t skill = -1;       // Skill index or -1
    int8_t attribute = -1;   // Attribute index or -1
    int32_t range = 0;
    int32_t area = 0;
    int32_t duration = 0;
    int32_t magnitudeMin = 0;
    int32_t magnitudeMax = 0;
};

struct EsmWeaponData {
    bool present = false;
    float weight = 0.0f;
    int32_t value = 0;
    int16_t type = 0;
    uint16_t health = 0;
    float speed = 0.0f;
    float reach = 0.0f;
    uint16_t enchant = 0;
    uint8_t chopMin = 0, chopMax = 0;
    uint8_t slashMin = 0, slashMax = 0;
    uint8_t thrustMin = 0, thrustMax = 0;
    int32_t flags = 0;
    // Starfield WEAP WDMG / DAMA / WFIR fields.
    bool hasStarfieldWeaponStats = false;
    float starfieldDamage = 0.0f;
    float starfieldShieldDamage = 0.0f;
    float starfieldMinRange = 0.0f;
    float starfieldMaxRange = 0.0f;
    float starfieldFireDelay = 0.0f;
    float starfieldFireRate = 0.0f;
};

struct EsmArmorData {
    bool present = false;
    int32_t type = 0;
    float weight = 0.0f;
    int32_t value = 0;
    int32_t health = 0;
    int32_t enchant = 0;
    int32_t armorRating = 0;
};

struct EsmSpellData {
    bool present = false;
    int32_t type = 0;
    int32_t cost = 0;
    int32_t flags = 0;
    std::vector<EsmSpellEffect> effects;
};

struct EsmEnchantData {
    bool present = false;
    int32_t type = 0;
    int32_t cost = 0;
    int32_t charge = 0;
    int32_t flags = 0;
    std::vector<EsmSpellEffect> effects;
};

struct EsmPotionData {
    std::vector<EsmSpellEffect> effects;
};

struct EsmMagicEffectData {
    bool present = false;
    int32_t index = -1;
    int32_t school = 0;
    float baseCost = 0.0f;
    int32_t flags = 0;
    int32_t red = 0, green = 0, blue = 0;
    float speed = 1.0f;
};

struct EsmRaceData {
    bool present = false;
    int32_t skillBonusSkill[7] = {-1, -1, -1, -1, -1, -1, -1};
    int32_t skillBonusValue[7] = {};
    int32_t attributes[16] = {}; // [attribute * 2 + (female ? 1 : 0)]
    float maleHeight = 1.0f, femaleHeight = 1.0f;
    float maleWeight = 1.0f, femaleWeight = 1.0f;
    int32_t flags = 0; // 0x1 playable, 0x2 beast
};

struct EsmClassData {
    bool present = false;
    int32_t attributes[2] = {};
    int32_t specialization = 0;
    int32_t skills[5][2] = {}; // [pair][0 = minor, 1 = major]
    int32_t isPlayable = 0;
    int32_t services = 0;
};

struct EsmSkillData {
    bool present = false;
    int32_t index = -1;
    int32_t attribute = 0;
    int32_t specialization = 0;
    float useValue[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct EsmFactionRankData {
    int32_t attribute1 = 0;
    int32_t attribute2 = 0;
    int32_t primarySkill = 0;
    int32_t favouredSkill = 0;
    int32_t factReputation = 0;
};

struct EsmWeatherEntry {
    uint32_t formId = 0;
    uint32_t chance = 0;
    uint32_t globalFormId = 0;
};

struct EsmRegionData {
    bool present = false;
    uint8_t weatherProbabilities[10] = {}; // Clear, Cloudy, Foggy, Overcast, Rain, Thunder, Ash, Blight, Snow, Blizzard
    int32_t mapColor = 0;
    std::vector<EsmWeatherEntry> weatherList; // TES4/TES5+ REGN RDWT
};

// TES3 GLOB / GMST / LEVI / LEVC / PGRD / CREA payloads.
struct EsmGlobalData {
    bool present = false;
    char type = 'f'; // FNAM: 's' short, 'l' long, 'f' float
    float floatValue = 0.0f;
    int32_t intValue = 0;
};

struct EsmGameSettingData {
    bool present = false;
    char type = 0; // 's' string, 'i' int, 'f' float
    std::string stringValue;
    int32_t intValue = 0;
    float floatValue = 0.0f;
};

struct EsmLevelItem {
    std::string editorId;
    int32_t level = 0;
    uint32_t formId = 0; // TES4/TES5 LVLO form id (editorId stays empty)
    int32_t count = 1;
};

// TES4/TES5 (Skyrim) NPC_ / RACE / ARMO / ARMA / HDPT appearance data.
struct EsmSkyrimRace {
    bool present = false;
    std::string maleSkeleton;   // first ANAM
    std::string femaleSkeleton; // second ANAM
    uint32_t skinArmorFormId = 0; // WNAM -> SkinNaked ARMO
    std::vector<uint32_t> maleHeadParts;   // default HEAD list (INDX group 1)
    std::vector<uint32_t> femaleHeadParts; // default HEAD list (INDX group 2)
};

struct EsmSkyrimNpc {
    bool present = false;
    uint32_t raceFormId = 0;       // RNAM
    uint32_t templateFormId = 0;   // TPLT
    uint32_t outfitFormId = 0;     // DOFT
    uint32_t faceTextureFormId = 0; // FTST -> TXST
    uint32_t hairColorFormId = 0;  // HCLF -> CLFM
    uint32_t combatStyleFormId = 0; // ZNAM -> CSTY
    EsmAiData starfieldAiData;     // AIDT (aggression/confidence/energy/responsibility)
    uint16_t acbsFlags = 0;        // ACBS flags (bit 0 = female)
    uint16_t templateFlags = 0;    // ACBS offset 18 (bit 0 = use template traits)
    bool female = false;
    std::vector<uint32_t> headParts; // PNAM HDPT form ids
    std::vector<std::pair<uint32_t, int32_t>> items; // CNTO item form id + count
    std::vector<uint32_t> packageFormIds; // PKID package form ids
};

struct EsmCombatStyleData {
    bool present = false;
    float cstn[8] = {1.0f, 1.0f, 1000.0f, 1.0f, 2.0f, 8.0f, 10.0f, 5.0f}; // CSTN flight/turn tuning
    bool hasCstn = false;
    float minRange = 500.0f;    // CSSD[0]
    float engageRange = 2000.0f; // CSSD[1]
    float maxRange = 6000.0f;    // CSSD[2]
    bool hasCssd = false;
};

struct EsmSkyrimArmor {
    bool present = false;
    uint64_t slotMask = 0;  // BOD2 (32-bit) or Starfield BO64 (64-bit) slot bitmask
    uint32_t armorType = 0; // BOD2 armor type
    std::vector<uint32_t> armatures; // MODL ARMA form ids
};

struct EsmSkyrimAltTexture {
    std::string shapeName;   // 3D object name inside the model
    uint32_t textureSetFormId = 0; // TXST
    uint32_t index = 0;      // 3D index
};

struct EsmSkyrimArmature {
    bool present = false;
    uint32_t raceFormId = 0; // RNAM
    uint64_t slotMask = 0;   // BODT/BOD2 (32-bit) or Starfield BO64 (64-bit) slot bitmask
    std::vector<uint32_t> raceFormIds; // MODL additional races
    std::string maleModel;   // MOD2
    std::string femaleModel; // MOD3
    uint32_t maleBaseTexture = 0;   // NAM0 -> TXST
    uint32_t femaleBaseTexture = 0; // NAM1 -> TXST
    std::vector<EsmSkyrimAltTexture> maleAltTextures;   // MO2S
    std::vector<EsmSkyrimAltTexture> femaleAltTextures; // MO3S
};

struct EsmSkyrimHeadPart {
    bool present = false;
    uint32_t partType = 0;  // PNAM (0 misc/extra, 1 head, 2 eyes, 3 hair, 4 beard, 5 marks, 6 brows, 9 teeth, 12 left eye)
    uint32_t extraFormId = 0; // TNAM
    uint8_t dataType = 0;   // DATA
    std::vector<uint32_t> extraParts; // HNAM child HDPT form ids
};

struct EsmSkyrimColor {
    bool present = false;
    uint8_t red = 0, green = 0, blue = 0;
    uint32_t raw = 0;
};

struct EsmSkyrimPackageLocation {
    int32_t type = -1; // PLDT type: 0 ref, 1 cell, 2 package start, 3 editor loc, 6 keyword, 8/9 alias, 12 self
    uint32_t formId = 0;
    int32_t radius = 0;
};

struct EsmSkyrimPackage {
    bool present = false;
    uint32_t flags = 0;          // PKDT general flags
    uint8_t kind = 0;            // PKDT type (18 package, 19 template)
    uint8_t preferredSpeed = 0;  // 0 walk, 1 jog, 2 run, 3 fast walk
    uint16_t interruptFlags = 0; // PKDT interrupt flags
    uint32_t templateFormId = 0; // PKCU template PACK
    int32_t templateVersion = 0;
    bool hasSchedule = false;
    int8_t scheduleMonth = -1;
    int8_t scheduleDayOfWeek = -1;
    uint8_t scheduleDate = 0;
    int8_t scheduleHour = -1;
    int8_t scheduleMinute = -1;
    int32_t scheduleDurationMinutes = 0;
    std::vector<EsmSkyrimPackageLocation> locations; // PLDT entries
    uint32_t targetRefFormId = 0; // first concrete PTDA reference target
    bool hasConditions = false;   // CTDA conditions present (only a subset is evaluated)
    std::vector<EsmSkyrimCondition> conditions; // runtime CTDA conditions
};

struct EsmLeveledListData {
    bool present = false;
    int32_t flags = 0;
    int32_t chanceNone = 0;
    std::vector<EsmLevelItem> items;
};

struct EsmCreatureData {
    bool present = false;
    int32_t type = 0;
    int32_t level = 1;
    int32_t attributes[8] = {};
    int32_t health = 0;
    int32_t mana = 0;
    int32_t fatigue = 0;
    int32_t soul = 0;
    int32_t combat = 0;
    int32_t magic = 0;
    int32_t stealth = 0;
    int32_t attack[6] = {};
    int32_t gold = 0;
    int32_t flags = 0;
};

struct EsmSoundData {
    bool present = false;
    std::string file; // FNAM, relative to Data Files/Sound
    uint8_t volume = 0;
    uint8_t minRange = 0;
    uint8_t maxRange = 0;
};

struct EsmSoundGenData {
    bool present = false;
    int32_t type = 0; // 0 LFoot 1 RFoot 2 SwimL 3 SwimR 4 Moan 5 Roar 6 Scream 7 Land
    std::string creatureEditorId; // CNAM (empty = default fallback)
    std::string soundEditorId;    // SNAM -> SOUN record id
};

struct EsmLightData {
    bool present = false;
    bool isDat2 = false;          // Starfield LIGH DAT2 (76B)
    float weight = 0.0f;
    int32_t value = 0;
    int32_t time = -1;
    int32_t radius = 256;
    float radiusMeters = 0.0f;    // Starfield DAT2+4 radius (meters)
    uint32_t color = 0x00ffffffu; // 0x00BBGGRR packed
    uint32_t flags = 0;
    float falloffExponent = 1.0f; // TES4/TES5 LIGH DATA / DAT2+16
    float fov = 90.0f;            // TES4/TES5 LIGH DATA / DAT2+20
    float nearClip = 0.001f;      // TES5+ LIGH DATA / DAT2+24
    float fadeValue = 1.0f;       // TES4/TES5 LIGH FNAM / DAT2+28
    float intensityLumens = 0.0f; // Starfield DAT2+52 u32 lumens
    uint8_t lightType = 0;        // Starfield DAT2+56
};

struct EsmCellLighting {
    bool present = false;
    uint32_t ambientColor = 0;     // 0x00BBGGRR
    uint32_t directionalColor = 0; // 0x00BBGGRR
    uint32_t fogColor = 0;         // 0x00BBGGRR
    float fogNear = 0.0f;
    float fogFar = 0.0f;
    int32_t directionalRotXY = 0;
    int32_t directionalRotZ = 0;
    float directionalFade = 1.0f;
    float fogClipDist = 0.0f;
    float fogPower = 1.0f;
    bool hasDalc = false;
    uint32_t dalcColors[6] = {};
    uint32_t dalcSpecular = 0;
    float dalcFresnelPower = 1.0f;
    uint32_t fogColorFar = 0;
    float fogMax = 1.0f;
    float lightFadeStart = 0.0f;
    float lightFadeEnd = 0.0f;
    uint32_t inheritFlags = 0;
    bool hasInheritFlags = false;
};

struct EsmWeatherData {
    bool present = false;
    uint8_t windSpeed = 0;
    uint8_t cloudSpeed[4] = {};
    uint8_t translucency = 0;
    uint8_t sunGlare = 0;
    uint8_t sunDamage = 0;
    uint8_t precipBeginFadeIn = 0;
    uint8_t precipEndFadeOut = 0;
    uint8_t thunderBeginFadeIn = 0;
    uint8_t thunderEndFadeOut = 0;
    uint8_t thunderFrequency = 0;
    uint8_t flags = 0;
    uint32_t lightningColor = 0;
    std::vector<uint32_t> skyColors;   // NAM0 packed RGBA
    std::vector<uint32_t> cloudColors; // PNAM packed RGBA
};

struct EsmClimateData {
    bool present = false;
    uint8_t sunriseBegin = 0;
    uint8_t sunriseEnd = 0;
    uint8_t sunsetBegin = 0;
    uint8_t sunsetEnd = 0;
    uint8_t volatility = 0;
    uint8_t moonPhaseLength = 0;
    std::vector<EsmWeatherEntry> weatherList;         // TES4/TES5+ WLST -> WTHR
    std::vector<EsmWeatherEntry> weatherSettingsList; // Starfield WSLT -> WTHS
};

struct EsmImageSpaceData {
    bool present = false;
    std::vector<float> hdr;       // HNAM
    std::vector<float> cinematic; // CNAM
    float tintAmount = 0.0f;      // TNAM[0]
    uint32_t tintColor = 0;       // TNAM rgb
    // Starfield BETH REFL/RDIF parsed fields
    bool hasStarfieldSettings = false;
    uint32_t parentFormId = 0;
    float bloomScale = 0.22f;
    float saturation = 1.0f;
    float brightness = 1.0f;
    float contrast = 1.0f;
    bool hasTintColor = false;
    float tintColorRgb[3] = {1.0f, 1.0f, 1.0f};
    float tintBlendAmount = 0.0f;
    float fogScale = 1.0f;
    float aoIntensity = 1.0f;
};

struct EsmWeatherSettingsData {
    bool present = false;
    bool isDiff = false;
    uint32_t parentFormId = 0;
    uint32_t imageSpaceFormId = 0;
    uint32_t imageSpaceNightFormId = 0;
    uint32_t volumetricLightingFormId = 0;
    bool hasFogNear = false;
    float fogNearColor[3] = {0.6f, 0.65f, 0.72f};
    bool hasFogFar = false;
    float fogFarColor[3] = {0.6f, 0.65f, 0.72f};
    bool hasSunColor = false;
    float sunColor[3] = {1.0f, 0.96f, 0.90f};
    bool hasSunlightColor = false;
    float sunlightColor[3] = {1.0f, 0.96f, 0.90f};
    bool hasMoonlightColor = false;
    float moonlightColor[3] = {0.5f, 0.6f, 0.8f};
    bool hasEffectColor = false;
    float effectColor[3] = {1.0f, 1.0f, 1.0f};
};

struct EsmVolumetricLightingData {
    bool present = false;
    float minFogDensity = 0.0f;
    float maxFogDensity = 0.0f;
    float densityStartDist = 0.0f;
    float densityFullDist = 0.0f;
    float heightAboveTerrain = 0.0f;
    float heightFalloff = 1.0f;
    float albedo[3] = {1.0f, 1.0f, 1.0f};
    float anisotropy = 0.0f;
};

struct EsmWaterData {
    bool present = false;
    uint8_t opacity = 0; // ANAM
    uint32_t shallowColor = 0;
    uint32_t deepColor = 0;
    uint32_t reflectionColor = 0;
};

struct EsmPathgridPoint {
    int32_t x = 0, y = 0, z = 0;
    float fx = 0.0f, fy = 0.0f, fz = 0.0f; // TES4 world-space floats
    uint8_t autogenerated = 0;
    uint8_t connectionCount = 0;
};

struct EsmPathgridData {
    bool present = false;
    bool worldSpace = false; // true for TES4 PGRP world-space float coordinates
    uint32_t worldspaceFormId = 0;
    std::string cellName;
    int32_t gridX = 0, gridY = 0;
    int16_t granularity = 0;
    uint16_t pointCount = 0;
    std::vector<EsmPathgridPoint> points;
    std::vector<std::pair<uint32_t, uint32_t>> edges;
};

struct EsmFactionData {
    bool present = false;
    int32_t attributes[2] = {};
    EsmFactionRankData ranks[10] = {};
    int32_t skills[7] = {};
    int32_t isHidden = 0;
    std::vector<std::string> rankNames; // RNAM
};

struct EsmShipPrps {
    uint32_t avif = 0;
    float value = 0.0f;
};

struct EsmSpaceshipData {
    bool present = false;
    std::vector<uint8_t> buo4;       // Blueprint_Component BUO4 (20 x 36B entries)
    std::vector<uint32_t> bodc;
    uint32_t bodm = 0;
    uint32_t boid = 0;
    uint32_t shwb[3] = {0, 0, 0};    // weapon group indices
    bool hasShwb = false;
    uint32_t hull = 0;
    bool hasHull = false;
    std::vector<EsmShipPrps> prps;   // BGSPropertySheet_Component
    std::vector<uint32_t> flkw;      // form-link keywords
    std::vector<uint32_t> flfm;      // form-link form ids (PKIN)
    std::vector<std::pair<uint32_t, uint32_t>> flSequence; // record-order (0=FLKW, 1=FLFM, value)
    std::vector<uint8_t> strd;       // stored traversals
    std::vector<uint8_t> nvnm;       // embedded NVNM v17 navmesh
    uint32_t aiActor = 0;            // SAIA under BGSSpaceshipAIActor_Component
    bool hasAiActor = false;
};

struct EsmPackInData {
    bool present = false;
    uint32_t cellFormId = 0;         // PKIN CNAM
    std::string filter;              // FLTR
    std::vector<uint32_t> keywords;
};

struct EsmStarData {
    bool present = false;
    std::string displayName;
    bool hasParsecLocation = false;
    std::array<float, 3> parsecPosition{};
    uint32_t systemId = 0;
    uint32_t color = 0;
    uint32_t binaryStar = 0;
    uint32_t sunPreset = 0;
    std::string catalogueId;
    std::string spectralClass;
    float magnitude = 0.0f;
    float massSolarMasses = 0.0f;
    float innerHabitableZone = 0.0f;
    float outerHabitableZone = 0.0f;
    uint32_t hip = 0;
    uint32_t radius = 0;
    uint32_t temperatureK = 0;
    bool starDataValid = false;
};

struct EsmPlanetLandingSite {
    double lat = 0.0;
    double lon = 0.0;
    uint32_t worldspaceFormId = 0;
};

struct EsmPlanetData {
    bool present = false;
    uint32_t flags = 0;
    std::string starSystem;
    bool hasSystemLink = false; // PNDT GNAM present
    uint32_t systemId = 0;      // PNDT GNAM: STDT DNAM this planet belongs to
    uint32_t parentOrder = 0;   // 0 = orbits the star, else parent body's order index
    uint32_t orderIndex = 0;  // body order inside the system
    std::string planetType;   // PNDT HNAM planet-type string
    float temperature = 0.0f;
    float density = 1.0f;
    float phase = 1.0f;
    uint32_t resources = 0;
    float surfaceGravityG = 1.0f; // PNDT 24-byte FNAM +16 f32 (Earth g)
    bool hasSurfaceGravity = false;
    std::vector<EsmPlanetLandingSite> landingSites; // PNDT CNAM 20-byte entries
    std::vector<std::vector<uint8_t>> repeatedFlagPayloads;
};

struct EsmSunPresetData {
    bool present = false;
    bool isDiff = false;
    uint32_t parentFormId = 0;
    bool hasSunColor = false;
    std::array<float, 4> sunColor{1.0f, 1.0f, 1.0f, 1.0f};
    float sunIlluminance = 1.0f;
    std::array<float, 4> sunGlareColor{1.0f, 1.0f, 1.0f, 1.0f};
    std::string sunDiskTexture;
    float sunDiskScreenSizeMin = 0.0f;
    float sunDiskScreenSizeMax = 0.0f;
    std::array<float, 4> duskDawnColor{};
    float transitionStartAngle = 0.0f;
    float transitionEndAngle = 0.0f;
    std::array<float, 4> nightColor{};
    float nightIlluminance = 0.0f;
    std::array<float, 4> nightGlareColor{};
};

struct EsmObject {
    uint32_t formId = 0;
    std::string type; // STAT, NPC_, DOOR, CONT, WEAP, ARMO, ALCH, AMMO, ...
    std::string editorId;
    std::string fullName;
    std::string modelPath;
    std::string raceEditorId; // TES3 RNAM (NPC_ race)
    // TES3 NPC_ BNAM/KNAM/FLAG/NPCO.
    std::string headEditorId;
    std::string hairEditorId;
    bool female = false;
    std::vector<EsmNpcItem> inventory;
    // TES3 ARMO/CLOT INDX + BNAM/CNAM body-part overrides.
    std::vector<EsmPartRef> partRefs;
    // TES3 NPC_ CNAM/ANAM/SCRI/NPDT.
    std::string classEditorId;
    std::string factionEditorId;
    std::string scriptEditorId;
    int npcDisposition = -1;
    int npcRank = 0;
    int npcLevel = 1;
    int npcGold = 0;
    uint8_t npcAttributes[8] = {}; // TES3 NPDT 52-byte struct
    uint16_t npcHealth = 0;
    uint16_t npcMana = 0;
    uint16_t npcFatigue = 0;
    int8_t npcReputation = 0;
    std::vector<EsmAiPackage> aiPackages;
    EsmAiData aiData;
    std::vector<EsmTransportDest> transport;
    EsmContainerData container;
    // TES3 M14/M15 RPG/item record data.
    EsmItemData item;
    EsmWeaponData weapon;
    EsmArmorData armor;
    EsmSpellData spell;
    EsmEnchantData enchant;
    EsmPotionData potion;
    std::array<int32_t, 4> ingredientEffects = {-1, -1, -1, -1}; // TES3 INGR IRDT effect indices
    std::array<int8_t, 4> ingredientEffectSkill = {-1, -1, -1, -1};     // IRDT skill arg
    std::array<int8_t, 4> ingredientEffectAttribute = {-1, -1, -1, -1}; // IRDT attribute arg
    EsmMagicEffectData magicEffect;
    EsmRaceData race;
    EsmClassData cls;
    EsmSkillData skill;
    EsmFactionData faction;
    EsmRegionData region;
    std::vector<std::string> spells; // NPCS spell/power list (NPC_, CREA, RACE, BSGN)
    std::string enchantEditorId; // TES3 ENAM enchantment link on WEAP/ARMO/CLOT/BOOK
    std::string bookText;        // TES3 BOOK TEXT payload
    EsmLeveledListData leveledList;
    EsmCreatureData creature;
    EsmLightData light;
    EsmWeatherData weather;
    EsmClimateData climate;
    EsmImageSpaceData imageSpace;
    EsmWaterData water;
    EsmSoundData sound;
    EsmSoundGenData soundGen;
    EsmGlobalData global;
    EsmGameSettingData gameSetting;
    EsmPathgridData pathgrid;
    MwScriptRecord mwScript;
    // TES4/TES5 (Skyrim) actor appearance records.
    EsmSkyrimRace skyrimRace;
    EsmSkyrimNpc skyrimNpc;
    EsmSkyrimArmor skyrimArmor;
    EsmSkyrimArmature skyrimArmature;
    EsmSkyrimHeadPart skyrimHeadPart;
    EsmSkyrimPackage skyrimPackage;
    EsmCombatStyleData combatStyle;
    std::vector<uint32_t> skyrimItems; // OTFT INAM form ids
    EsmSkyrimColor skyrimColor;        // CLFM CNAM color
    EsmVmAd vmad;                      // TES5 VMAD scripts and fragments
    EsmWeatherSettingsData weatherSettings;       // Starfield WTHS (BETH REFL/RDIF)
    EsmVolumetricLightingData volumetricLighting; // Starfield VOLI (BETH REFL)
    EsmSpaceshipData spaceship; // Starfield GBFM (BUO4/BODM/BLUF/SHWB/PRPS/FLKW/FLFM/STRD/NVNM/SAIA)
    EsmPackInData packIn;       // Starfield PKIN (CNAM cell, FLTR, KWDA)
    EsmStarData star;           // Starfield STDT
    EsmPlanetData planet;       // Starfield PNDT
    EsmSunPresetData sunPreset; // Starfield SUNP
    uint32_t scriptFormId = 0;  // TES4/FO3 SCRI -> SCPT
    EsmObScriptData obScript;   // TES4/FO3 SCPT compiled/source script
    EsmQuestData quest;         // TES4/FO3 QUST stages & flags
};

struct EsmBodyPart {
    std::string editorId;
    std::string modelPath;
    std::string raceEditorId; // FNAM
    uint8_t part = 0;         // BYDT[0] MeshPart 0..14
    uint8_t vampire = 0;      // BYDT[1]
    uint8_t flags = 0;        // BYDT[2]: 1 female, 2 not playable
    uint8_t type = 0;         // BYDT[3]: 0 skin, 1 clothing, 2 armor
};

struct EsmRef {
    uint32_t formId = 0;
    uint32_t baseFormId = 0;
    std::string editorId;
    std::string baseEditorId; // TES3 NAME base object editor id
    Vec3 position{}; // game units (cm), Z-up
    Vec3 rotation{}; // radians
    float scale = 1.0f; // TES3 XSCL
    std::string ownerEditorId; // TES3 ANAM owner reference (crime/theft)
    int32_t lockLevel = 0;     // TES3 REFR FLTV (int32 lock level; INT_MAX = none)
    std::string keyEditorId;   // TES3 REFR KNAM
    std::string trapEditorId;  // TES3 REFR TNAM
    bool hasXtel = false;
    uint32_t xtelDoorRef = 0; // TES4 XTEL target door form id
    std::string xtelCellEditorId; // TES3 DNAM destination cell editor id
    Vec3 xtelPosition{};
    Vec3 xtelRotation{};
    uint32_t cellFormId = 0;        // owning cell form id (TES4/TES5)
    uint32_t enableParentFormId = 0; // TES4/TES5 XESP parent reference
    uint32_t enableParentFlags = 0;  // XESP flags (bit 0 = opposite parent state)
    bool initiallyDisabled = false;  // TES4/TES5 record flag 0x800
    EsmVmAd vmad;                    // TES4/TES5 VMAD scripts
    // Optional precomposed engine-space rotation quaternion (x,y,z,w) used by synthetic
    // placed references (e.g. assembled ship modules); overrides rotation when set.
    bool hasEngineRotation = false;
    float engineRotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
};

struct EsmCell {
    uint32_t formId = 0;
    std::string editorId;
    std::string fullName;
    std::string regionEditorId; // TES3 RGNN
    std::vector<uint32_t> regionFormIds; // TES4/TES5+ XCLR
    uint8_t flags = 0;
    int32_t gridX = 0; // TES3 exterior grid X
    int32_t gridY = 0; // TES3 exterior grid Y
    uint32_t worldspaceFormId = 0; // TES4/TES5 WRLD grouping
    bool isWorldspacePersistent = false; // TES4-family WRLD persistent CELL directly under GRUP type 1
    uint32_t locationFormId = 0;   // TES4/TES5 XLCN location form id
    bool hasWaterHeight = false; // TES4/TES5 XCLW / TES3 WHGT
    float waterHeight = 0.0f;    // game units (Z-up)
    uint32_t lightingTemplateFormId = 0; // TES4/TES5 LTMP
    EsmCellLighting lighting;            // TES4/TES5 XCLL or TES3 AMBI
    float tes3FogDensity = 0.0f;         // TES3 AMBI fogDensity
    std::vector<EsmRef> refs;
    bool IsInterior() const { return (flags & 0x01u) != 0; }
};

struct EsmWorldspace {
    uint32_t formId = 0;
    std::string editorId;
    std::string fullName;
    bool hasDefaultLandHeight = false;
    float defaultLandHeight = 0.0f; // DNAM[0], game units
    bool hasWaterHeight = false;
    float defaultWaterHeight = 0.0f; // DNAM[1], game units
    bool hasLodWaterHeight = false;
    float lodWaterHeight = 0.0f; // NAM4, game units
    uint32_t climateFormId = 0;          // TES4+ CNAM -> CLMT
    uint32_t parentWorldspaceFormId = 0; // TES4+ WNAM -> parent WRLD
};

struct EsmPlugin;

// TES4/TES5 LAND texture layer (BTXT base or ATXT additional) and its VTXT vertex opacities.
// VTXT positions are local indices into a 17x17 quadrant vertex grid (0..288).
struct EsmLandLayer {
    uint32_t textureFormId = 0;
    uint8_t quadrant = 0;
    uint16_t layer = 0;
    bool base = false;
    std::vector<uint16_t> positions;
    std::vector<float> opacities;
};

// TES3 LAND record: 65x65 heightmap (game units), int8 normals, optional RGB colors and 16x16 VTEX tiles.
// TES4/TES5 LAND records use gridSize = 33 and the same dynamic vectors (33x33).
struct EsmLandData {
    static constexpr int kSize = 65;
    static constexpr size_t kNumVerts = 65u * 65u;
    static constexpr int kTextureSize = 16;
    static constexpr size_t kNumTextures = 16u * 16u;
    int32_t gridX = 0;
    int32_t gridY = 0;
    uint32_t worldspaceFormId = 0;
    uint32_t flags = 0;
    int gridSize = kSize;
    bool tes4 = false;
    bool hasHeights = false;
    bool hasNormals = false;
    bool hasColors = false;
    bool hasTextures = false;
    bool hasLayers = false;
    float heightOffset = 0.0f;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
    std::vector<float> heights;     // gridSize*gridSize game units, index = x + y*gridSize
    std::vector<int8_t> normals;    // gridSize*gridSize*3 int8
    std::vector<uint8_t> colors;    // gridSize*gridSize*3 RGB
    std::vector<uint16_t> textures; // TES3 16*16 VTEX, value = LTEX index + 1 (0 = default terrain texture)
    std::vector<EsmLandLayer> layers; // TES4/TES5 BTXT/ATXT/VTXT texture layers
};

struct EsmLandTexture {
    std::string editorId;
    int32_t index = 0; // TES3 LTEX index
    std::string texturePath; // diffuse texture path
    uint32_t formId = 0;     // TES4/TES5 LTEX form id
    uint32_t textureSetFormId = 0; // TES4/TES5 LTEX TNAM -> TXST
    uint8_t friction = 0;          // TES4/TES5 HNAM[0]
    uint8_t restitution = 0;       // TES4/TES5 HNAM[1]
    uint8_t specularExponent = 0;  // TES4/TES5 SNAM[0]
    std::vector<uint32_t> grassFormIds; // TES4/TES5 GNAM entries
};

struct EsmLandRef {
    int32_t gridX = 0;
    int32_t gridY = 0;
    uint64_t fileOffset = 0; // payload offset inside the plugin file
    uint32_t payloadSize = 0;
    uint32_t worldspaceFormId = 0; // TES4/TES5
    uint32_t flags = 0;            // TES4/TES5 record flags (0x40000 = compressed)
};

struct EsmScenePhase {
    std::string name;
    uint32_t width = 200; // WNAM
    std::vector<EsmSkyrimCondition> conditions; // CTDA
};

struct EsmSceneActor {
    uint32_t aliasId = 0;       // ALID
    uint32_t flags = 0;         // LNAM
    uint32_t behaviorFlags = 0; // DNAM
};

struct EsmSceneAction {
    enum Type : uint16_t {
        Dialogue = 0,
        Package = 1,
        Timer = 2,
    };
    uint16_t type = Dialogue;
    std::string name;              // NAM0
    uint32_t actorAliasId = 0;     // ALID
    uint32_t index = 0;            // INAM
    uint32_t startPhase = 0;       // SNAM
    uint32_t endPhase = 0;         // ENAM
    uint32_t topicFormId = 0;      // DATA (Dialogue)
    uint32_t packageFormId = 0;    // PNAM (Package)
    float timerSeconds = 1.0f;     // SNAM float (Timer)
    uint32_t headtrackAliasId = 0xFFFFFFFFu; // HTID
    float dmax = 10.0f;            // DMAX
    float dmin = 1.0f;             // DMIN
    uint32_t emotion = 0;          // DEMO
    uint32_t emotionValue = 0;     // DEVA
    std::vector<EsmSkyrimCondition> conditions; // CTDA
};

struct EsmScene {
    std::string editorId;
    uint32_t formId = 0;
    uint32_t flags = 0;            // FNAM
    uint32_t questFormId = 0;      // PNAM
    uint32_t lastActionIndex = 0;  // INAM
    std::vector<EsmScenePhase> phases;
    std::vector<EsmSceneActor> actors;
    std::vector<EsmSceneAction> actions;
    std::vector<EsmSkyrimCondition> conditions; // CTDA
    EsmVmAd vmad;                  // VMAD
};

struct EsmSceneRef {
    uint32_t formId = 0;
    uint64_t fileOffset = 0;
    uint32_t payloadSize = 0;
    uint32_t flags = 0;
};

struct EsmNavMeshRef {
    uint32_t formId = 0;
    uint32_t cellFormId = 0;
    uint64_t fileOffset = 0;
    uint32_t payloadSize = 0;
    uint32_t flags = 0;
    std::string sourcePath; // owning plugin path for overlay safety
};

struct EsmNavMeshData {
    uint32_t formId = 0;
    uint32_t worldspaceFormId = 0;
    uint32_t cellFormId = 0;
    std::vector<Vec3> vertices;    // engine Y-up metres
    std::vector<uint32_t> indices; // triangle list (3 * numTriangles)
};

struct EsmStringsTable {
    enum class Type { LString = 0, DLString = 1, ILString = 2 };
    std::unordered_map<uint32_t, std::string> strings;   // .STRINGS (null-terminated)
    std::unordered_map<uint32_t, std::string> dlStrings; // .DLSTRINGS (u32 length-prefixed)
    std::unordered_map<uint32_t, std::string> ilStrings; // .ILSTRINGS (u32 length-prefixed)

    bool empty() const { return strings.empty() && dlStrings.empty() && ilStrings.empty(); }
    const std::string *Find(uint32_t id, Type type) const
    {
        const auto &map = (type == Type::DLString) ? dlStrings
                         : (type == Type::ILString) ? ilStrings
                                                    : strings;
        const auto it = map.find(id);
        return it == map.end() ? nullptr : &it->second;
    }
};

struct EsmPlugin {
    // Tes4Tes5 is kept as the legacy name for the Skyrim SE (formVersion 44)
    // family; every TES4-family game is also recognized distinctly.
    enum Format {
        Unknown = 0,
        Tes3,
        Tes4Tes5,
        Oblivion,
        Fallout3,
        FalloutNewVegas,
        SkyrimLE,
        Fallout4,
        Fallout76,
        Starfield,
        OblivionRemastered,
        SkyrimSE = Tes4Tes5
    };
    static bool IsTes4Family(Format format)
    {
        return format == Oblivion || format == Fallout3 || format == FalloutNewVegas || format == SkyrimLE ||
               format == SkyrimSE || format == Tes4Tes5 || format == Fallout4 || format == Fallout76 ||
               format == Starfield || format == OblivionRemastered;
    }
    Format format = Unknown;
    float hedrVersion = 0.0f;      // TES4 header HEDR version (e.g. 1.0, 0.94, 1.32, 1.70)
    uint16_t formVersion = 0;      // TES4 header record form version (44 = Skyrim SE, 0 = 20-byte Oblivion)
    bool hasFormVersionField = false; // true when records use 24-byte headers
    uint8_t recordHeaderSize = 24;    // 20 for Oblivion, 24 for FO3/FNV/Skyrim LE/SE
    bool localized = false;           // TES4 header flag 0x80
    EsmStringsTable stringsTable;     // external .STRINGS/.DLSTRINGS/.ILSTRINGS table
    std::vector<EsmObject> objects;
    std::vector<EsmCell> cells;
    std::vector<EsmWorldspace> worldspaces;
    size_t cellRecordCount = 0;
    size_t refRecordCount = 0;
    size_t worldspaceRecordCount = 0;
    size_t unknownRecordCount = 0;
    std::unordered_set<std::string> unknownRecordTypes;
    std::unordered_map<uint32_t, size_t> objectIndex;
    std::unordered_map<uint32_t, size_t> cellIndex;
    std::vector<EsmLandRef> lands;
    std::unordered_map<uint64_t, size_t> landIndex;
    std::unordered_map<uint64_t, size_t> tes4LandIndex;
    std::unordered_map<uint32_t, std::pair<size_t, size_t>> refIndex; // formId -> (cell, ref)
    std::vector<EsmLandData> inlineLands; // populated only by in-memory Parse()
    std::vector<EsmLandTexture> landTextures;
    std::unordered_map<int32_t, size_t> landTextureIndex;
    std::unordered_map<uint32_t, size_t> landTextureFormIndex;
    std::unordered_map<uint32_t, std::string> textureSetPaths; // TES4/TES5 TXST formId -> TX00 diffuse path
    std::unordered_map<uint32_t, std::array<std::string, 8>> textureSets; // TES4/TES5 TXST formId -> TX00..TX07
    std::vector<EsmBodyPart> bodyParts;
    std::unordered_map<std::string, size_t> bodyPartIndex; // lowercase editor id
    std::unordered_map<std::string, size_t> objectEditorIndex; // lowercase editor id
    std::vector<EsmDialogue> dialogues;
    std::unordered_map<std::string, size_t> dialogueIndex; // lowercase topic id
    std::unordered_map<uint32_t, size_t> dialogueFormIndex; // TES5 DIAL formId -> index
    std::vector<EsmScene> scenes;
    std::unordered_map<std::string, size_t> sceneIndex; // lowercase editor id
    std::unordered_map<uint32_t, size_t> sceneFormIndex; // TES5 SCEN formId -> index
    std::unordered_map<std::string, std::vector<size_t>> pathgridIndex; // lowercase cell/region name -> PGRD objects
    std::unordered_map<uint32_t, EsmCellLighting> lightingTemplates; // TES5+ LGTM formId -> parsed lighting
    std::vector<EsmNavMeshRef> navMeshes; // lazy file-offset index for Starfield NAVM records
    std::unordered_map<uint32_t, std::vector<size_t>> navMeshCellIndex; // cellFormId -> indices into navMeshes
    std::vector<EsmSceneRef> sceneRefs; // lazy file-offset index for Starfield SCEN records
    std::unordered_map<uint32_t, size_t> sceneRefFormIndex; // formId -> index into sceneRefs
    std::string sourcePath; // set by LoadFile() for lazy LAND/INFO reads
    std::vector<std::string> masterNames; // MAST entries resolved by LoadWithOverlay()
    size_t overlayObjectsOverridden = 0;
    size_t overlayCellsAdded = 0;
    size_t overlayRefsOverridden = 0;
    size_t overlayRefsAdded = 0;

    const EsmObject *FindObject(uint32_t formId) const;
    const EsmObject *FindObjectByEditorId(const std::string &editorId) const;
    const EsmCell *FindCellByFormId(uint32_t formId) const;
    const EsmRef *FindRef(uint32_t formId, const EsmCell **outCell = nullptr) const;
    bool IsRefInitiallyEnabled(const EsmRef &ref) const;
    const EsmBodyPart *FindBodyPart(const std::string &editorId) const;
    const EsmDialogue *FindDialogue(const std::string &editorId) const;
    const EsmScene *FindScene(const std::string &editorId) const;
    const EsmScene *FindSceneByFormId(uint32_t formId) const;
    const EsmCell *FindCell(const std::string &editorId) const;
    const EsmCell *FindExteriorCell(int32_t gridX, int32_t gridY) const;
    const EsmCell *FindExteriorCell(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY) const;
    const EsmCell *FindWorldspacePersistentCell(uint32_t worldspaceFormId) const;
    const EsmLandRef *FindLandRef(int32_t gridX, int32_t gridY) const;
    const EsmLandRef *FindLandRef(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY) const;
    const EsmLandData *FindInlineLand(int32_t gridX, int32_t gridY) const;
    const EsmLandData *FindInlineLand(uint32_t worldspaceFormId, int32_t gridX, int32_t gridY) const;
    const EsmLandTexture *FindLandTexture(int32_t index) const;
    const EsmLandTexture *FindLandTextureByFormId(uint32_t formId) const;
    const EsmPathgridData *FindPathgrid(const std::string &cellName) const;
    const EsmPathgridData *FindPathgrid(const std::string &cellName, int32_t gridX, int32_t gridY) const;
    bool GetGameSettingFloat(const std::string &name, float &out) const;
    bool GetGameSettingInt(const std::string &name, int &out) const;
    bool GetGameSettingString(const std::string &name, std::string &out) const;
    bool GetGlobalFloat(const std::string &name, float &out) const;
};

class EsmReader {
public:
    static bool LoadFile(const std::string &path, EsmPlugin &out, std::string &error,
                         const std::string &stringsLanguage = "en");
    // Resolves MAST entries from explicit master paths or searchDir (case-insensitive filename search),
    // loads masters first and overlays the plugin on top. Standalone plugins load unchanged.
    static bool LoadWithOverlay(const std::string &path, const std::vector<std::string> &explicitMasterPaths,
                                const std::string &searchDir, EsmPlugin &out, std::string &error,
                                const std::string &stringsLanguage = "en");
    // Stacks a master plugin and 0..N .esp/.esl overlays in order with last-wins record override
    // and FormID load-order remapping.
    static bool LoadWithOverlays(const std::string &masterPath, const std::vector<std::string> &overlayPaths,
                                 EsmPlugin &out, std::string *error = nullptr,
                                 const std::string &stringsLanguage = "en");
    // Discovers the enabled plugin load order from plugins.txt (leading '*' = enabled),
    // loadorder.txt, and Creation Club .ccc lists in dataDir. Explicit masters are ordered
    // before dependents; comments (#) and blank lines are ignored.
    static bool DiscoverLoadOrder(const std::string &dataDir, std::vector<std::string> &outPluginPaths,
                                  std::string *error = nullptr);
    // TES4 header flag probes: 0x200 = light/ESL master, 0x400 = medium master.
    static bool IsLightPlugin(const std::string &path);
    static bool IsMediumMasterPlugin(const std::string &path);
    // Merges patch onto base: TES3 by case-insensitive editorId, TES4/TES5 by formId.
    static bool ApplyOverlay(EsmPlugin &base, const EsmPlugin &patch, std::string &error);
    static bool ReadMasterNames(const std::string &path, std::vector<std::string> &out, std::string &error);
    // Zero-Qt .STRINGS/.DLSTRINGS/.ILSTRINGS binary table parser (lengthPrefixed=false for .STRINGS).
    static bool ParseStringsBuffer(const uint8_t *data, size_t size, bool lengthPrefixed,
                                   std::unordered_map<uint32_t, std::string> &out, std::string &error);
    static bool LoadStringsForPlugin(const std::string &pluginPath, const std::string &language,
                                     EsmStringsTable &out);
    static bool Parse(const uint8_t *data, size_t size, EsmPlugin &out, std::string &error);
    // Parses one LAND record payload (INTV/DATA/VNML/VHGT/VCLR subrecords).
    static bool ParseLand(const uint8_t *data, size_t size, EsmLandData &out, std::string &error);
    // Parses one TES4/TES5 LAND payload (33x33 VNML/VHGT/VCLR and optional BTXT/ATXT/VTXT layers).
    static bool ParseTes4Land(const uint8_t *data, size_t size, EsmLandData &out, std::string &error);
    // Reads the LAND payload for (gridX, gridY) from the indexed plugin file (or inline Parse data).
    static bool LoadLand(const EsmPlugin &plugin, int32_t gridX, int32_t gridY, EsmLandData &out,
                         std::string *error = nullptr);
    // TES4/TES5 worldspace-aware lazy LAND read (decompresses zlib-compressed records on demand).
    static bool LoadLand(const EsmPlugin &plugin, uint32_t worldspaceFormId, int32_t gridX, int32_t gridY,
                         EsmLandData &out, std::string *error = nullptr);
    // Parses a Starfield NVNM v17 subrecord payload into engine Y-up vertices and triangle indices.
    static bool ParseStarfieldNvnm(const uint8_t *data, size_t size, EsmNavMeshData &out, std::string &error);
    // Version-dispatched NVNM parser (SSE v12, FO4 v15, Starfield v17) -> engine Y-up metres.
    static bool ParseNvnm(const uint8_t *data, size_t size, EsmPlugin::Format format, EsmNavMeshData &out,
                          std::string &error);
    // Parses FO3/FNV NAVM record payload (NVVX 12B/vert + NVTR 16B/tri) -> engine Y-up metres.
    static bool ParseFo3Navm(const uint8_t *data, size_t size, EsmNavMeshData &out, std::string &error);
    // Lazy-loads and parses all indexed NAVM records belonging to cellFormId from plugin.sourcePath.
    static bool LoadCellNavMeshes(const EsmPlugin &plugin, uint32_t cellFormId, std::vector<EsmNavMeshData> &out,
                                  std::string *error = nullptr);
    // Loads a SCEN record by formId (from eager scenes or Starfield's lazy sceneRefs index).
    static bool LoadScene(const EsmPlugin &plugin, uint32_t formId, EsmScene &out,
                          std::string *error = nullptr);
    // Public wrapper around ParseVmad for unit testing VMAD v6+ records.
    static bool ParseVmadSubrecord(const uint8_t *data, size_t size, const std::string &recordType, EsmVmAd &out);
    // Parses one INFO record payload (INAM/PNAM/NNAM/DATA/SCVR/ONAM/...).
    static bool ParseDialogueInfo(const uint8_t *data, size_t size, EsmDialogueInfo &out, std::string &error);
    // Reads and parses every INFO record belonging to a DIAL topic (lazy by file offset, ordered by PNAM/NNAM).
    static bool LoadDialogueInfos(const EsmPlugin &plugin, const EsmDialogue &dialogue,
                                  std::vector<EsmDialogueInfo> &out, std::string *error = nullptr);
    // Reads every DIAL's INFO records using one file handle (called lazily by the dialogue filter).
    static bool LoadAllDialogueInfos(const EsmPlugin &plugin, std::vector<std::vector<EsmDialogueInfo>> &out,
                                     std::string *error = nullptr);
};

} // namespace openck
