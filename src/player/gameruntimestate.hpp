#ifndef GAMERUNTIMESTATE_HPP
#define GAMERUNTIMESTATE_HPP

#include "../model/game/gameownershipguard.hpp"
#include "../model/game/obscriptvm.hpp"
#include "../model/game/papyrusvm.hpp"
#include "../../libs/files/esm/gameformat.hpp"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QVector3D>

#include <memory>

class Data;
struct CtdaCondition;

class GameRuntimeState : public QObject, public ObScript::ScriptHostInterface
{
    Q_OBJECT

public:
    struct PlayerStats
    {
        float health = 100.0f;
        float maxHealth = 100.0f;
        float magicka = 100.0f;
        float maxMagicka = 100.0f;
        float stamina = 100.0f;
        float maxStamina = 100.0f;
        int level = 1;
        int xp = 0;
        int xpToNextLevel = 100;
        float armorRating = 0.0f;
        bool dead = false;
    };

    struct InventoryItem
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString kind; // "WEAP", "ARMO", "AMMO", "ALCH", "MISC", "BOOK", "KEYM"
        QString modelPath;
        int count = 0;
        bool equipped = false;
        float damage = 0.0f;
        float armorRating = 0.0f;
        float weight = 0.0f;
        quint32 value = 0;
        bool ranged = false;
        quint32 ammoFormId = 0;
        QString ammoEditorId;
    };

    struct SpellInfo
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        float magickaCost = 15.0f;
        bool offensive = true;
        float magnitude = 22.0f;
    };

    struct QuestView
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString description;
        int currentStage = 0;
        bool completed = false;
        QString objectiveText;
        QVector<int> completedStages;
    };

    struct CellWorldRef
    {
        quint32 formId = 0;
        quint32 baseFormId = 0;
        QString editorId;
        QString baseEditorId;
        QString displayName;
        QString recordType;
        QString modelPath;
        QVector3D position;
        QVector3D rotation; // radians
        float scale = 1.0f;
        bool visible = true;
        bool isDoor = false;
        QString doorDestCell;
        quint32 doorDestRefFormId = 0;
        QVector3D doorDestPos;
        QVector3D doorDestRot;
        bool isContainer = false;
        bool containerLooted = false;
        bool isNpc = false;
        bool isPickup = false;
        bool isActivator = false;
        bool locked = false;
        QVector3D boundsMin;
        QVector3D boundsMax;
    };

    struct LiveNpc
    {
        quint32 refFormId = 0;
        quint32 baseFormId = 0;
        QString editorId;
        QString refEditorId;
        QString name;
        QString modelPath;
        QVector3D position;
        QVector3D rotation; // radians
        float health = 100.0f;
        float maxHealth = 100.0f;
        bool hostile = false;
        bool dead = false;
        float attackCooldown = 0.0f;
        float moveSpeed = 140.0f;
        float damage = 12.0f;
        bool ranged = false;
        QVector3D homePos;
        float wanderTimer = 2.5f;
        QVector3D wanderTarget;
        int wanderStep = 0;
        float strafeDir = 1.0f;
        float strafeFlipTimer = 2.2f;
        QVector<QVector3D> pathWaypoints;
        int pathIndex = 0;
        float navRepathTimer = 0.0f;
        float animPhase = 0.0f;
        float animSpeed = 0.0f;
        float attackAnimTimer = 0.0f;
        float deathAnimProgress = 0.0f;
        bool movingThisTick = false;
    };

    struct WorldAabb
    {
        quint32 refFormId = 0;
        QVector3D min;
        QVector3D max;
        bool solid = true;
    };

    struct RuntimeTracerBeam
    {
        QVector3D start;
        QVector3D end;
        QVector3D color = QVector3D(1.0f, 0.7f, 0.2f);
        float ttl = 0.15f;
    };

    struct ActionResult
    {
        bool ok = false;
        QString actionType = QStringLiteral("none");
        QString message;
        quint32 targetFormId = 0;
        QString targetEditorId;
        bool cellChanged = false;
        bool dialogueStarted = false;
    };

    struct DialogueTopicView
    {
        int index = -1;
        quint32 dialFormId = 0;
        quint32 infoFormId = 0;
        QString dialEditorId;
        QString topicText;
    };

    struct DialogueResponseView
    {
        bool ok = false;
        quint32 dialFormId = 0;
        quint32 infoFormId = 0;
        QString speakerName;
        QString topicText;
        QString responseText;
        QString voiceFile;
        bool closed = false;
    };

    struct HudNotification
    {
        QString text;
        float remainingSeconds = 4.0f;
    };

    struct AudioCue
    {
        QString soundId;
        QString resolvedFile;
    };

    explicit GameRuntimeState(QObject* parent = nullptr);
    ~GameRuntimeState() override;

    // ─── Loading & Ownership Enforcement ─────────────────────────────────────
    bool loadPlugin(const QString& pluginPath,
                    const QString& dataDir,
                    const QString& startCell = QString(),
                    QString* errorOut = nullptr,
                    const QString& retailFallbackDataDir = QString());

    bool loadFromGameJson(const QString& gameJsonPath,
                          QString* errorOut = nullptr,
                          const GameOwnershipGuard::InstallScannerFn& customScanner = {});

    // ─── Input & 60 Hz Simulation ────────────────────────────────────────────
    void setMovementInput(float forward, float strafe, bool sprint, bool jumpPressed);
    void addLookDelta(float dYawDeg, float dPitchDeg);
    void tick(float dtSeconds);

    // ─── Gameplay Actions ────────────────────────────────────────────────────
    ActionResult activateNearest(float maxRange = 220.0f);
    ActionResult attackPrimary();
    ActionResult castEquippedSpell();
    bool startReload();
    void gainXp(int amount);

    void setGenreMode(const QString& genre);
    QString genreMode() const { return m_genreMode; }

    // ─── Shooter State Accessors ─────────────────────────────────────────────
    int ammoInMagazine() const { return m_ammoInMagazine; }
    int magazineSize() const { return m_magazineSize; }
    bool isReloading() const { return m_reloading; }
    float reloadProgress() const;
    float recoilPitchOffset() const { return m_recoilPitchOffset; }
    float hitMarkerRemaining() const { return m_hitMarkerRemaining; }
    float muzzleFlashRemaining() const { return m_muzzleFlashRemaining; }

    // ─── RPG Progression Accessors ───────────────────────────────────────────
    int playerXp() const { return m_playerStats.xp; }
    int xpToNextLevel() const { return m_playerStats.xpToNextLevel; }

    bool equipItem(const QString& editorIdOrName);
    bool useItem(const QString& editorIdOrName);
    bool selectSpell(const QString& editorIdOrName);
    bool selectQuickslot(int slotIndex);

    QVector<DialogueTopicView> availableDialogueTopics() const;
    DialogueResponseView selectDialogueTopic(int index);
    void closeDialogue();

    // ─── Save / Load ─────────────────────────────────────────────────────────
    bool saveToJson(const QString& filePath, QString* errorOut = nullptr) const;
    bool loadFromJson(const QString& filePath, QString* errorOut = nullptr);

    // ─── State Accessors ─────────────────────────────────────────────────────
    bool isLoaded() const { return m_loaded; }
    QString gameTitle() const { return m_gameTitle; }
    QString pluginPath() const { return m_pluginPath; }
    QString dataDir() const { return m_dataDir; }
    QString retailFallbackDataDir() const { return m_retailFallbackDataDir; }
    GameFormat::Game gameFormat() const { return m_gameFormat; }
    const GameOwnershipGuard::OwnershipCheckResult& ownershipCheck() const { return m_ownershipCheck; }

    const PlayerStats& playerStats() const { return m_playerStats; }
    QVector3D playerPosition() const { return m_playerPos; }
    QVector3D playerEyePosition() const { return m_playerPos + QVector3D(0.0f, 0.0f, 148.0f); }
    float playerYaw() const { return m_playerYawDeg; }
    float playerPitch() const { return m_playerPitchDeg; }
    void setPlayerPose(const QVector3D& feetPos, float yawDeg, float pitchDeg);

    QString currentCellEditorId() const { return m_currentCellEditorId; }
    QString currentCellName() const { return m_currentCellName; }
    quint32 currentCellFormId() const { return m_currentCellFormId; }
    const QVector<CellWorldRef>& currentCellRefs() const { return m_cellRefs; }
    const QVector<LiveNpc>& liveNpcs() const { return m_liveNpcs; }
    const QVector<WorldAabb>& worldAabbs() const { return m_worldAabbs; }
    const QVector<RuntimeTracerBeam>& activeTracerBeams() const { return m_tracerBeams; }

    QVector<InventoryItem> inventory() const { return m_inventory; }
    QVector<SpellInfo> knownSpells() const { return m_knownSpells; }
    QString equippedWeaponId() const { return m_equippedWeaponId; }
    QString equippedArmorId() const { return m_equippedArmorId; }
    QString equippedSpellId() const { return m_equippedSpellId; }

    QVector<QuestView> quests() const;
    QuestView activeQuest() const;
    QVector<HudNotification> hudNotifications() const { return m_notifications; }
    QStringList scriptDiagnostics() const { return m_scriptDiagnostics; }
    QVector<AudioCue> takePendingAudioCues();

    bool isInDialogue() const { return m_dialogueNpcIndex >= 0 && m_dialogueNpcIndex < m_liveNpcs.size(); }
    QString activeDialogueSpeakerName() const;
    QString activeDialogueSpeakerId() const;
    QString lastDialogueResponseText() const { return m_lastDialogueResponseText; }

    QString interactionPrompt(float maxRange = 220.0f) const;
    QString resolveAssetPath(const QString& relativePath) const;

    bool hasWalkableNavMesh() const { return m_navTriCount > 0; }
    int navMeshTriangleCount() const { return m_navTriCount; }

    // ─── ObScript::ScriptHostInterface ───────────────────────────────────────
    ObScript::Value getGlobal(const QString& name) const override;
    void setGlobal(const QString& name, const ObScript::Value& value) override;
    void setQuestStage(const QString& questId, int stage) override;
    int getQuestStage(const QString& questId) const override;
    bool isQuestRunning(const QString& questId) const override;
    bool getStageDone(const QString& questId, int stage) const override;
    void addItem(const QString& itemId, int count, const QString& targetRef = QString()) override;
    void removeItem(const QString& itemId, int count, const QString& targetRef = QString()) override;
    int getItemCount(const QString& itemId, const QString& targetRef = QString()) const override;
    double getActorValue(const QString& stat, const QString& targetRef = QString()) const override;
    void setActorValue(const QString& stat, double value, const QString& targetRef = QString()) override;
    void modActorValue(const QString& stat, double delta, const QString& targetRef = QString()) override;
    bool isActorDead(const QString& targetRef) const override;
    void killActor(const QString& targetRef) override;
    void resurrectActor(const QString& targetRef) override;
    void moveToCell(const QString& cellId, double x = 0.0, double y = 0.0, double z = 0.0) override;
    QString currentCell() const override { return m_currentCellEditorId; }
    double getDistance(const QString& refA, const QString& refB = QStringLiteral("player")) const override;
    void enableRef(const QString& refId) override;
    void disableRef(const QString& refId) override;
    void activateRef(const QString& refId) override;
    void unlockRef(const QString& refId) override;
    void showMessage(const QString& text) override;
    void playSound(const QString& soundId) override;
    void startDialogue(const QString& npcOrRefId) override;
    void castSpell(const QString& spellId, const QString& targetRef = QString()) override;
    void spawnActor(const QString& npcId, double x, double y, double z) override;
    void triggerExplosion(double x, double y, double z, double radius, double damage) override;

signals:
    void cellChanged(const QString& cellEditorId);
    void refVisibilityChanged(quint32 formId, bool visible);
    void refTransformChanged(quint32 formId, const QVector3D& position, const QVector3D& rotation);
    void notificationAdded(const QString& text);
    void audioCueQueued(const QString& soundId);

private:
    struct ItemDef
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString kind;
        QString modelPath;
        float damage = 0.0f;
        float armorRating = 0.0f;
        float weight = 0.0f;
        quint32 value = 0;
        bool ranged = false;
        quint32 ammoFormId = 0;
        QString ammoEditorId;
    };

    struct NpcDef
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString modelPath;
        float health = 100.0f;
        bool hostile = false;
        float damage = 12.0f;
        QVector<quint32> itemIds;
        QVector<QString> itemNames;
        QVector<quint32> spellIds;
    };

    struct ContainerDef
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString modelPath;
        QVector<QPair<quint32, qint32>> tes4Items;
        QVector<QPair<QString, qint32>> tes3Items;
    };

    struct DoorDef
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString modelPath;
    };

    struct QuestState
    {
        quint32 formId = 0;
        QString editorId;
        QString name;
        QString description;
        int currentStage = 0;
        bool completed = false;
        QVector<quint32> stageIds;
        QVector<quint8> stageFlags;
        QVector<QString> stageDescriptions;
        QSet<int> completedStages;
    };

    struct ScriptRuntime
    {
        QString editorId;
        QString source;
        bool isPapyrus = false;
        ObScript::CompiledUnit unit;
        QHash<QString, ObScript::Value> locals;
        Papyrus::CompiledScript papyrusScript;
        QHash<QString, Papyrus::VM::InstanceState> papyrusInstances;
        bool papyrusOk = false;
        QString selfRefId;
    };

    struct PapyrusFragmentCacheEntry
    {
        QString source;
        Papyrus::CompiledScript script;
        bool ok = false;
    };

    struct PersistedNpcState
    {
        QString cellEditorId;
        QString editorId;
        QString refEditorId;
        QVector3D position;
        QVector3D rotation;
        float health = 100.0f;
        float maxHealth = 100.0f;
        bool hostile = false;
        bool dead = false;
    };

    struct NavTriangleZ
    {
        QVector3D v0, v1, v2;
        QVector3D center;
    };

    bool loadPluginInternal(const QString& pluginPath,
                            const QString& dataDir,
                            const QString& startCell,
                            QString* errorOut,
                            const QString& retailFallbackDataDir);

    void indexLoadedRecords();
    void indexTes3Records();
    void indexTes4Records();

    bool enterCell(const QString& cellIdOrFormId,
                   const QVector3D* spawnPos = nullptr,
                   float* spawnYawDeg = nullptr,
                   bool persistCurrent = true);
    void enterTes3Cell(const QString& cellEditorId, const QVector3D* spawnPos, float* spawnYawDeg);
    void enterTes4Cell(quint32 cellFormId, const QVector3D* spawnPos, float* spawnYawDeg);
    void rebuildWorldAabbsAndNavmesh();
    void persistCurrentCellNpcStates();

    int findRefIndexByTarget(const QString& targetRef) const;
    int findLiveNpcIndexByTarget(const QString& targetRef) const;
    const ItemDef* findItemDef(const QString& idOrName, quint32 formId = 0) const;
    void recomputeArmorRating();

    bool evaluateSingleCtda(const CtdaCondition& cond, quint32 speakerBaseFormId) const;
    bool evaluateCtdaConditions(const QVector<CtdaCondition>& conditions, quint32 speakerBaseFormId) const;
    void registerScriptRecord(const QString& editorId, const QString& source);
    void recordPapyrusDiagnostics(const QString& scriptLabel,
                                  const QVector<Papyrus::Diagnostic>& diags,
                                  bool isCompile);
    bool runPapyrusEvent(ScriptRuntime& script,
                         const QString& eventName,
                         const QString& instanceKey,
                         const QString& selfRefId,
                         const QString& selfEditorId,
                         const QVector<ObScript::Value>& args = {});
    void executeFragment(const QString& cacheKey, const QString& source, const QString& selfRefId, const QString& selfEditorId);

    QVector3D resolvePlayerMovement(const QVector3D& desiredDelta);
    QVector<QVector3D> computeNavPath(const QVector3D& start, const QVector3D& goal) const;
    void updateNpcAi(float dt);
    void updateNpcProceduralAnimation(float dt);
    void applyDamageToNpc(int npcIdx, float amount);

    std::unique_ptr<Data> m_data;
    ObScript::VM m_vm;
    Papyrus::VM m_papyrusVm;
    GameOwnershipGuard::OwnershipCheckResult m_ownershipCheck;

    bool m_loaded = false;
    QString m_gameTitle;
    QString m_pluginPath;
    QString m_dataDir;
    QString m_retailFallbackDataDir;
    GameFormat::Game m_gameFormat = GameFormat::Game::Unknown;

    // Static catalog indexed from loaded Data
    QHash<quint32, ItemDef> m_itemByFormId;
    QHash<QString, quint32> m_itemIdByEditorId;
    QHash<QString, ItemDef> m_tes3ItemByEditorId;
    QHash<quint32, NpcDef> m_npcByFormId;
    QHash<QString, NpcDef> m_tes3NpcByEditorId;
    QHash<quint32, ContainerDef> m_contByFormId;
    QHash<QString, ContainerDef> m_tes3ContByEditorId;
    QHash<quint32, DoorDef> m_doorByFormId;
    QHash<QString, DoorDef> m_tes3DoorByEditorId;
    QHash<quint32, QString> m_scriptNameByFormId;
    QHash<QString, QString> m_soundFiles; // lowercase editorId -> relative file

    // Dynamic world / gameplay state
    QHash<QString, float> m_globals;
    QVector<QuestState> m_quests;
    QHash<QString, int> m_questIdxByEditorId;
    QHash<quint32, int> m_questIdxByFormId;
    QVector<ScriptRuntime> m_scripts;
    QHash<QString, ObScript::Value> m_fragmentLocals;
    QHash<QString, PapyrusFragmentCacheEntry> m_papyrusFragments;
    QHash<QString, Papyrus::VM::InstanceState> m_papyrusFragmentStates;
    QStringList m_scriptDiagnostics;
    QSet<QString> m_seenRuntimeDiagnostics;
    float m_papyrusUpdateAccum = 0.0f;

    QString m_currentCellEditorId;
    QString m_currentCellName;
    quint32 m_currentCellFormId = 0;
    QVector<CellWorldRef> m_cellRefs;
    QVector<LiveNpc> m_liveNpcs;
    QVector<WorldAabb> m_worldAabbs;
    QHash<quint32, PersistedNpcState> m_npcStateByRefFormId;
    QSet<quint32> m_disabledRefs;
    QSet<quint32> m_lootedContainers;
    QSet<quint32> m_unlockedRefs;

    // NavMesh (Z-up converted)
    QVector<NavTriangleZ> m_navTriangles;
    QVector<QVector<int>> m_navAdj;
    int m_navTriCount = 0;

    // Player state
    PlayerStats m_playerStats;
    QVector3D m_playerPos{0.0f, 0.0f, 0.0f};
    float m_playerYawDeg = 0.0f;
    float m_playerPitchDeg = 0.0f;
    float m_playerVelZ = 0.0f;
    bool m_playerGrounded = true;

    float m_inputForward = 0.0f;
    float m_inputStrafe = 0.0f;
    bool m_inputSprint = false;
    bool m_inputJumpPressed = false;
    float m_attackCooldown = 0.0f;

    QVector<InventoryItem> m_inventory;
    QVector<SpellInfo> m_knownSpells;
    QString m_equippedWeaponId;
    QString m_equippedArmorId;
    QString m_equippedSpellId;

    // Dialogue state
    int m_dialogueNpcIndex = -1;
    QString m_lastDialogueResponseText;

    // Visual & audio feedback
    QVector<RuntimeTracerBeam> m_tracerBeams;
    QVector<HudNotification> m_notifications;
    QVector<AudioCue> m_pendingAudioCues;

    // Genre & shooter combat state
    QString m_genreMode = QStringLiteral("rpg");
    int m_magazineSize = 12;
    int m_ammoInMagazine = 12;
    bool m_reloading = false;
    float m_reloadTimer = 0.0f;
    float m_reloadDuration = 1.25f;
    float m_recoilPitchOffset = 0.0f;
    float m_hitMarkerRemaining = 0.0f;
    float m_muzzleFlashRemaining = 0.0f;
};

#endif // GAMERUNTIMESTATE_HPP
