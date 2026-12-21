// OpenCK v3.0: pure C++17 gameplay session (stats, inventory, quests, combat, doors, saves).
#pragma once

#include "ai/NavMesh.hpp"
#include "ai/NpcAgent.hpp"
#include "game/EconomySystem.hpp"
#include "game/RpgSystem.hpp"
#include "render/GameWorld.hpp"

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
    bool alive = false;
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

    GameSession();
    ~GameSession();
    GameSession(const GameSession &) = delete;
    GameSession &operator=(const GameSession &) = delete;

    // PhysicsWorld::InitializeJolt() must be called before Initialize().
    bool Initialize(const std::string &gameJsonPath, std::string *error = nullptr,
                    const std::string &cellOverride = std::string());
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
    bool IsNavMeshBaked() const;

    PlayerStats &Stats();
    const PlayerStats &Stats() const;
    bool ModifyHealth(float delta);
    void AddXp(int amount);
    int XpForNextLevel() const;

    bool AddItem(const std::string &id, int count = 1, const std::string &type = std::string());
    bool RemoveItem(const std::string &id, int count = 1);
    int ItemCount(const std::string &id) const;
    int CategoryCount(const std::string &type) const;
    const std::map<std::string, int> &Items(const std::string &type) const;
    std::string ItemType(const std::string &id) const;
    float ItemWeight(const std::string &id) const;
    int ItemValue(const std::string &id) const;
    float CurrentWeight() const;
    float MaxEncumbrance() const;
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

    // M16 SCPT runtime, game clock, region weather and day-night environment.
    bool ExecuteScriptSource(const std::string &source, std::string *error = nullptr);
    bool IsRefDisabled(const std::string &refEditorId) const;
    bool IsRefUnlocked(const std::string &refEditorId) const;
    float GameHour() const;
    void SetGameHour(float hour);
    void AdvanceGameHours(float hours);
    WeatherType CurrentWeather() const;
    void SetWeather(WeatherType weather);
    RenderEnvironment CurrentEnvironment() const;

    void SetQuestStage(const std::string &id, int stage);
    int GetQuestStage(const std::string &id) const;
    const std::map<std::string, int> &QuestStages() const;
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

    bool FireWeapon();
    bool MeleeAttack();
    bool Reload();
    void Update(float deltaSeconds);
    bool Rest(std::string *error = nullptr);

    // M14 RPG character sheet, identity, progression, magic and potions.
    bool IsRpgRulesEnabled() const;
    RpgCharacter &Character();
    const RpgCharacter &Character() const;
    RpgDerivedStats DerivedStats() const;
    void SetPlayerIdentity(const std::string &raceId, const std::string &classId, bool female,
                           const std::string &factionId = std::string(), int factionRank = 0);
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
    bool IsWaterWalking() const;
    bool IsWaterBreathing() const;
    float ShieldMagnitude() const;
    bool UsePotion(const std::string &itemId, std::string *error = nullptr);
    bool Interact();
    bool TeleportThroughDoor(const std::string &doorRefEditorId, std::string *error = nullptr);

    bool Save(const std::string &path, std::string *error = nullptr);
    bool Load(const std::string &path, std::string *error = nullptr);
    bool QuickSave(std::string *error = nullptr);
    bool QuickLoad(std::string *error = nullptr);

    int MagazineAmmo() const;
    int MagazineSize() const;
    bool IsReloading() const;
    float ReloadTimer() const;
    float RecoilOffset() const;
    float HitMarkerTimer() const;
    float MeleeCooldown() const;

    const std::vector<NpcSnapshot> &Npcs() const;
    bool IsNpcDefeated(const std::string &refEditorId) const;
    bool IsPickupCollected(const std::string &refEditorId) const;
    bool IsContainerOpened(const std::string &refEditorId) const;

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
