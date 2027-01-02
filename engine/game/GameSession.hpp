// OpenCK v3.0: pure C++17 gameplay session (stats, inventory, quests, combat, doors, saves).
#pragma once

#include "ai/NavMesh.hpp"
#include "ai/NpcAgent.hpp"
#include "game/EconomySystem.hpp"
#include "game/RpgSystem.hpp"
#include "render/GameWorld.hpp"
#include "script/ObScriptVm.hpp"
#include "script/PexVm.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace openck {

enum class GenreMode {
    Rpg,
    Shooter,
    Hybrid,
};

const char *GenreModeName(GenreMode mode);
GenreMode ParseGenreMode(const std::string &genre);
const char *CompassDirectionName(float yawRadians);
std::string FormatGameClock(float gameHour);

struct PlayerStats {
    float health = 100.0f;
    float maxHealth = 100.0f;
    float magicka = 50.0f;
    float maxMagicka = 50.0f;
    float stamina = 100.0f;
    float maxStamina = 100.0f;
    int level = 1;
    int xp = 0;
    bool dead = false;
};

struct DialogueState {
    bool active = false;
    std::string npcRefEditorId;
    std::string npcName;
    std::string topic;
    std::string text;                // filtered greeting or selected topic response
    std::vector<std::string> topics; // clickable topics with matching INFO entries
    bool goodbye = false;            // result script requested Goodbye
};

enum class ChargenMenu {
    None,
    Race,
    Class,
    Birthsign,
    StatReview,
    Stats,
    Name,
};

struct SoundEvent {
    std::string path;
    Vec3 position{};
    float volume = 1.0f;
    bool relative = false;
};

struct VfxEvent {
    enum class Kind { HitSpark, SpellBurst, SpellCast, DeathBurst };
    Kind kind = Kind::HitSpark;
    Vec3 position{};
    float r = 1.0f, g = 0.85f, b = 0.55f;
    float radius = 0.8f;
};

struct JournalEntry {
    std::string questId;
    int stage = 0;
    std::string text;
};

enum class WeatherType {
    Clear,
    Cloudy,
    Foggy,
    Overcast,
    Rain,
    Thunder,
    Ashstorm,
    Snow,
    Blizzard,
};

const char *WeatherTypeName(WeatherType weather);
RenderEnvironment ComputeEnvironmentLighting(float gameHour, WeatherType weather);

struct ContainerPanel {
    bool active = false;
    std::string refEditorId;
    std::string baseEditorId;
    std::string name;
    float maxWeight = 0.0f;
    std::map<std::string, int> items;
};

struct NpcSnapshot {
    std::string refEditorId;
    std::string baseEditorId;
    std::string name;
    std::string aiPackage = "None";
    Vec3 position{};
    float health = 0.0f;
    float maxHealth = 100.0f;
    float fatigue = 100.0f;
    float maxFatigue = 100.0f;
    float magicka = 0.0f;
    float maxMagicka = 0.0f;
    float attackDamage = 0.0f;
    float armorRating = 0.0f;
    bool alive = false;
    bool disabled = false;
    bool summoned = false;
    bool aiPackageDone = false;
    int alarm = 0;
    bool forcedRun = false;
    bool hostile = false;
    bool paralyzed = false;
    float knockoutTimer = 0.0f;
    int activeEffects = 0;
    NpcAgentState state = NpcAgentState::Patrol;
};

class GameSession {
public:
    static constexpr float kWeaponDamage = 50.0f;
    static constexpr float kMeleeDamage = 50.0f;
    static constexpr float kWeaponRange = 80.0f;
    static constexpr float kMeleeRange = 2.6f;
    static constexpr float kReloadDuration = 1.2f;
    static constexpr int kDefaultMagazineSize = 12;
    static constexpr int kNpcXpReward = 120;
    static constexpr float kBreathSeconds = 10.0f;
    static constexpr int kRestockDays = 3;
    static constexpr int kCurrentSaveSchemaVersion = 3;

    GameSession();
    ~GameSession();
    GameSession(const GameSession &) = delete;
    GameSession &operator=(const GameSession &) = delete;

    // PhysicsWorld::InitializeJolt() must be called before Initialize().
    bool Initialize(const std::string &gameJsonPath, std::string *error = nullptr,
                    const std::string &cellOverride = std::string(),
                    const GameWorldLoadOptions *loadOptions = nullptr);
    bool IsInitialized() const;

    GameWorld &World();
    const GameWorld &World() const;
    GenreMode Genre() const;
    const std::string &CellEditorId() const;
    uint64_t WorldRevision() const;

    Vec3 PlayerPosition() const;
    void SetPlayerPosition(Vec3 position);
    void SetPlayerAim(float yaw, float pitch);
    float PlayerYaw() const;
    float PlayerPitch() const;
    Vec3 AimDirection() const;
    bool IsSwimming() const;
    bool InCombat() const;
    bool IsNavMeshBaked() const;

    PlayerStats &Stats();
    const PlayerStats &Stats() const;
    bool ModifyHealth(float delta);
    void AddXp(int amount);
    int XpForNextLevel() const;

    bool AddItem(const std::string &id, int count = 1, const std::string &type = std::string());
    bool RemoveItem(const std::string &id, int count = 1);
    bool DropItem(const std::string &id, int count = 1, std::string *error = nullptr);
    int ItemCount(const std::string &id) const;
    int FilledSoulGemCount(const std::string &itemId = std::string()) const;
    struct FilledSoulGemInfo {
        std::string itemId;
        int soul = 0;
        std::string creatureId;
    };
    std::vector<FilledSoulGemInfo> FilledSoulGems() const;
    bool FillSoulGemWithSoul(const std::string &gemItemId, int soulValue, std::string *error = nullptr,
                             const std::string &creatureEditorId = std::string());
    int EnchantedItemCharge(const std::string &itemId) const;
    int EnchantedItemMaxCharge(const std::string &itemId) const;
    bool RechargeEnchantedItem(const std::string &itemId, const std::string &soulGemId,
                               std::string *error = nullptr);
    int CategoryCount(const std::string &type) const;
    const std::map<std::string, int> &Items(const std::string &type) const;
    std::string ItemType(const std::string &id) const;
    float ItemWeight(const std::string &id) const;
    int ItemValue(const std::string &id) const;
    float CurrentWeight() const;
    float MaxEncumbrance() const;
    bool IsOverEncumbered() const;
    bool IsSneaking() const;
    void SetSneaking(bool sneaking);
    int PlayerGold() const;
    void SetPlayerGold(int gold);
    bool Equip(const std::string &id);
    bool Unequip(const std::string &slot);
    std::string EquipSlotForItem(const std::string &id) const;
    const std::string &Equipped(const std::string &slot) const;
    const std::map<std::string, std::string> &Equipment() const;

    // M15 container loot, barter/travel, crime/bounty.
    const ContainerPanel &OpenContainer() const;
    bool TakeContainerItem(const std::string &itemId, int count = -1, std::string *error = nullptr);
    bool TakeAllContainerItems();
    bool CloseContainer();
    int Bounty() const;
    void AddBounty(int amount, const std::string &reason = std::string());
    int DialogueDisposition() const;
    bool Admire(std::string *error = nullptr);
    bool Intimidate(std::string *error = nullptr);
    bool Taunt(std::string *error = nullptr);
    bool Bribe(int gold, std::string *error = nullptr);
    bool Pickpocket(std::string *error = nullptr);
    bool JoinFaction(const std::string &factionId, std::string *error = nullptr);
    bool AdvanceFaction(std::string *error = nullptr);
    bool DialogueIsGuard() const;
    bool DialogueCanBarter() const;
    bool DialogueHasTravel() const;
    const std::map<std::string, int> &MerchantStock() const;
    int MerchantGold() const;
    int DialogueBuyPrice(const std::string &itemId) const;
    int DialogueSellPrice(const std::string &itemId) const;
    bool BuyFromMerchant(const std::string &itemId, int count = 1, std::string *error = nullptr);
    bool SellToMerchant(const std::string &itemId, int count = 1, std::string *error = nullptr);
    const std::vector<std::string> &TravelDestinations() const;
    bool TravelToDestination(const std::string &destination, std::string *error = nullptr);
    bool PayBounty(std::string *error = nullptr);
    bool ResistArrest(std::string *error = nullptr);
    bool GoToJail(std::string *error = nullptr);
    bool IsExpelledFromFaction(const std::string &factionId) const;

    // M17: screen fade, timed block, marksman attacks, daily powers, save slots.
    float ScreenFadeAlpha() const;
    bool Block();
    float BlockTimer() const;
    bool IsMarksmanEquipped() const;
    bool MarksmanAttack(std::string *error = nullptr);
    bool IsPowerUsed(const std::string &spellId) const;
    const std::set<std::string> &UnsupportedScriptCommands() const;
    static bool IsScriptCommandSupported(const std::string &command);
    struct SaveSlotInfo {
        int slot = 0; // 0 = quicksave, 1..3 = named slots
        bool quick = false;
        std::string path;
        std::string name;
        std::string character;
        std::string cell;
        std::string savedAt;
        long long modified = 0; // file mtime ticks for Continue/latest selection
    };
    static std::string SaveDirectory();
    static std::string SaveSlotPath(int slot);
    static std::vector<SaveSlotInfo> ListSaveSlots();
    bool SaveToSlot(int slot, std::string *error = nullptr);
    bool LoadFromSlot(int slot, std::string *error = nullptr);

    // M20 Papyrus PEX 3.2 execution: loose Data/Scripts/<name>.pex or BSA scripts/<name>.pex on demand.
    bool LoadPexScript(const std::string &scriptName, PexScript &out, std::string *error = nullptr) const;
    bool ExecutePexScript(const std::string &scriptName, const std::string &functionName = std::string("Fragment_0"),
                          const std::vector<PexValue> &args = std::vector<PexValue>(),
                          PexExecutionResult *result = nullptr, const std::string &stateName = std::string());

    // M16 SCPT runtime, game clock, region weather and day-night environment.
    bool ExecuteScriptSource(const std::string &source, std::string *error = nullptr);
    bool StartScript(const std::string &scriptId, std::string *error = nullptr);
    bool StartObjectScript(const std::string &refEditorId, std::string *error = nullptr);
    bool StopScript(const std::string &scriptId);
    bool IsScriptActive(const std::string &scriptId) const;
    std::string TakePendingSound();
    // Positional/relative script & SoundGen audio events (drained by the SDL loop).
    bool TakePendingSoundEvent(SoundEvent &out);
    bool TakePendingVfxEvent(VfxEvent &out);
    bool IsRefDisabled(const std::string &refEditorId) const;
    bool IsRefUnlocked(const std::string &refEditorId) const;
    float GameHour() const;
    float GameTimeScale() const;
    void SetGameHour(float hour);
    void AdvanceGameHours(float hours);
    WeatherType CurrentWeather() const;
    void SetWeather(WeatherType weather);
    RenderEnvironment CurrentEnvironment() const;

    void SetQuestStage(const std::string &id, int stage);
    int GetQuestStage(const std::string &id) const;
    const std::map<std::string, int> &QuestStages() const;
    bool IsQuestStageDone(const std::string &id, int stage) const;
    bool IsQuestRunning(const std::string &id) const;
    bool IsQuestCompleted(const std::string &id) const;
    bool IsQuestObjectiveDisplayed(const std::string &id, int objective) const;
    bool IsQuestObjectiveCompleted(const std::string &id, int objective) const;
    float GetGlobalValue(const std::string &id) const;
    void SetGlobalValue(const std::string &id, float value);
    float GetActorValue(const std::string &actorRef, const std::string &avName) const;
    void SetActorValue(const std::string &actorRef, const std::string &avName, float value);
    void ModActorValue(const std::string &actorRef, const std::string &avName, float delta);
    bool AddActorToFaction(const std::string &actorRef, const std::string &factionId, int rank = 0);
    int GetActorFactionRank(const std::string &actorRef, const std::string &factionId) const;
    PexVm &PersistentPexVm();
    // Phase 6c TES4/FO3 ObScript bytecode & source VM execution on SCPT/ref scripts.
    bool ExecuteObScript(const std::string &scriptIdOrRef, const std::string &block = std::string(),
                         ObScriptExecResult *result = nullptr, const std::string &actionRef = std::string());
    // TES3 journal: quest stage + chronological entry history (from DIAL type 4 journal INFO records).
    void SetJournalStage(const std::string &id, int stage);
    int GetJournalStage(const std::string &id) const;
    const std::vector<JournalEntry> &JournalEntries() const;

    void ShowMessage(const std::string &message);
    const std::vector<std::string> &Notifications() const;
    const std::string &LastMessage() const;

    const DialogueState &Dialogue() const;
    bool EndDialogue();
    bool SelectDialogueTopic(const std::string &topic, std::string *error = nullptr);
    const std::vector<std::string> &KnownTopics() const;
    uint64_t DialogueFragmentExecutions() const;
    uint64_t DialogueFragmentFailures() const;
    const std::string &LastDialogueFragmentError() const;

    bool FireWeapon();
    bool MeleeAttack();
    bool Reload();
    void Update(float deltaSeconds);
    bool Rest(std::string *error = nullptr);
    bool TakeRestMenuRequest();
    bool IsRestEnabled() const;
    bool PlayerMovementEnabled() const;
    bool PlayerFightingEnabled() const;
    bool PlayerMagicEnabled() const;
    bool PlayerLookingEnabled() const;
    ChargenMenu ActiveChargenMenu() const;
    std::vector<std::string> ChargenMenuChoices() const;
    void ConfirmChargenMenu(const std::string &choiceId = std::string());
    bool InventoryMenuEnabled() const;
    bool MapMenuEnabled() const;
    bool MagicMenuEnabled() const;
    const std::map<std::pair<int32_t, int32_t>, std::string> &VisitedLocations() const;
    float SayTimeRemaining() const;
    bool MessageBoxOpen() const;
    const std::string &MessageBoxText() const;
    void DismissMessageBox();
    void SetUiMenuOpen(bool open);
    void SetFastScriptTimers(bool fast);

    // M14 RPG character sheet, identity, progression, magic and potions.
    bool IsRpgRulesEnabled() const;
    RpgCharacter &Character();
    const RpgCharacter &Character() const;
    RpgDerivedStats DerivedStats() const;
    void SetPlayerIdentity(const std::string &raceId, const std::string &classId, bool female,
                           const std::string &factionId = std::string(), int factionRank = 0,
                           const std::string &birthSignId = std::string());
    bool SetBirthSign(const std::string &birthSignId);
    bool LearnSpell(const std::string &spellId);
    bool CreateSpell(const std::string &name, int effectA, int effectB, std::string *error = nullptr,
                     int magnitude = 0, int duration = 0, int range = 0, int area = 0);
    bool CreateSpellFromEffects(const std::string &name, const std::vector<EsmSpellEffect> &effects,
                                std::string *error = nullptr);
    bool BrewPotion(std::string *error = nullptr);
    bool BrewPotionFromIngredients(const std::vector<std::string> &ingredients, std::string *error = nullptr);
    bool EnchantItem(const std::string &itemId, int effectIndex, std::string *error = nullptr, int magnitude = 0,
                     int duration = 0, const std::string &soulGemId = std::string(), int enchantType = 2,
                     int range = 0, int area = 0);
    bool EnchantEquippedWeapon(int effectIndex, std::string *error = nullptr, int magnitude = 0, int duration = 0,
                               const std::string &soulGemId = std::string());
    bool AddSkillUse(int skillIndex, float amount = 1.0f);
    bool LevelUpReady() const;
    int LevelUpProgress() const;
    const std::vector<std::string> &Spellbook() const;
    const std::string &ActiveSpellId() const;
    bool SelectSpell(const std::string &spellId);
    bool SelectSpellByIndex(size_t index);
    bool CycleSpell(int direction = 1);
    bool CastActiveSpell(std::string *error = nullptr);
    const std::vector<RpgActiveEffect> &ActiveEffects() const;
    bool IsParalyzed() const;
    bool IsLevitating() const;
    bool IsWerewolf() const;
    bool PlayerForceRun() const;
    bool MoonRed() const;
    float PlayerScale() const;
    float PlayerRunSpeedMultiplier() const;
    uint64_t NavMeshBakeCount() const;
    float LevitateMagnitude() const;
    int CommonDiseaseCount() const;
    int BlightDiseaseCount() const;
    bool HasActiveEffect(int effectIndex) const;
    std::vector<std::string> SummonedCreatures() const;
    bool TryInfectFromNpcBase(const std::string &baseEditorId);
    bool HasCorprus() const;
    bool IsWaterWalking() const;
    bool IsWaterBreathing() const;
    float ShieldMagnitude() const;
    bool UsePotion(const std::string &itemId, std::string *error = nullptr);
    // Parity pack: books/scrolls/enchanted items, vampire, crafting/repair, hazards, upgrades.
    bool UseItem(const std::string &itemId, std::string *error = nullptr);
    bool UseEnchantedItem(const std::string &itemId, std::string *error = nullptr);
    bool ReadBook(const std::string &itemId, std::string *error = nullptr);
    const std::string &LastBookText() const;
    std::string ItemEnchantmentId(const std::string &itemId) const;
    int ItemEnchantmentType(const std::string &itemId) const;
    bool IsBookRead(const std::string &itemId) const;
    bool IsVampire() const;
    int VampireStage() const;
    bool FeedVampire(std::string *error = nullptr);
    bool HasServiceNearby(int serviceMask, float range = 4.0f) const;
    bool RepairItem(const std::string &itemId, std::string *error = nullptr);
    int ItemCondition(const std::string &itemId) const;
    int ItemMaxCondition(const std::string &itemId) const;
    std::array<int, kRpgAttributeCount> LevelUpMultipliers() const;
    bool ConfirmLevelUp(const std::vector<int> &attributes, std::string *error = nullptr);
    int TravelCost(const std::string &destination) const;
    float TravelHours(const std::string &destination) const;
    float SwimSpeedMultiplier() const;
    float JumpMultiplier() const;
    float BreathRemaining() const;
    float EffectiveWeight() const;
    std::vector<std::string> DetectedTargets() const;
    bool HasMarkedLocation() const;
    bool RecallToMark(std::string *error = nullptr);
    bool Intervention(bool almsivi, std::string *error = nullptr);
    bool DisarmTrap(const std::string &refEditorId, std::string *error = nullptr);
    bool Interact();
    bool TeleportThroughDoor(const std::string &doorRefEditorId, std::string *error = nullptr);
    bool TransitionToStarfieldCell(uint32_t cellFormId, uint32_t shipFormId, int shipView,
                                   const Vec3 *spawnPos, bool preserveSpawn, float gravity,
                                   std::string *error = nullptr, bool combatTest = false,
                                   uint32_t dockStationFormId = 0);

    // TES5 SCEN playback state machine (HNAM phases + ANAM Dialogue/Package/Timer actions).
    bool StartScene(const std::string &editorIdOrFormId);
    bool StopScene(const std::string &editorIdOrFormId = std::string());
    bool IsSceneActive() const;
    bool IsSceneActive(const std::string &editorIdOrFormId) const;
    size_t ActiveSceneCount() const;
    std::string ActiveSceneId() const;
    uint32_t ActiveScenePhase() const;
    size_t SceneActionsCompleted() const;
    std::vector<std::string> SceneLog() const;

    bool Save(const std::string &path, std::string *error = nullptr);
    bool Load(const std::string &path, std::string *error = nullptr);
    bool QuickSave(std::string *error = nullptr);
    bool QuickLoad(std::string *error = nullptr);
    int LastLoadedSaveSchemaVersion() const;

    int MagazineAmmo() const;
    int MagazineSize() const;
    bool IsReloading() const;
    float ReloadTimer() const;
    float RecoilOffset() const;
    float HitMarkerTimer() const;
    float MeleeCooldown() const;

    const std::vector<NpcSnapshot> &Npcs() const;
    bool IsNpcDefeated(const std::string &refEditorId) const;
    float NpcAttribute(const std::string &refEditorId, int attributeIndex) const;
    bool IsPickupCollected(const std::string &refEditorId) const;
    bool IsContainerOpened(const std::string &refEditorId) const;

    struct Impl;

private:
    friend PexHost MakeGameSessionPexHost(GameSession &session);
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
