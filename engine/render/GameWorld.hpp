// OpenCK v3.0: zero-Qt game world loader (game.json -> ESM -> NIFs -> Jolt bodies + CharacterVirtual).
#pragma once

#include "BhkToJolt.hpp"
#include "PhysicsWorld.hpp"
#include "physics/Ragdoll.hpp"
#include "anim/AnimStateMachine.hpp"
#include "anim/Skeleton.hpp"
#include "io/Ba2Reader.hpp"
#include "io/BsaReader.hpp"
#include "io/BtdReader.hpp"
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"
#include "io/MaterialReader.hpp"
#include "io/NifReader.hpp"
#include "game/SpaceshipSystem.hpp"
#include "render/ParticleRuntime.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openck {

struct RenderEnvironment {
    Vec3 sunDirection{0.35f, 0.80f, 0.45f};
    Vec3 sunColor{1.10f, 1.02f, 0.88f};
    Vec3 ambient{0.30f, 0.33f, 0.40f};
    Vec3 fogColor{0.66f, 0.72f, 0.80f};
    float fogStart = 10.0f;
    float fogEnd = 55.0f;
    Vec3 skyZenith{0.16f, 0.30f, 0.55f};
    Vec3 skyHorizon{0.66f, 0.72f, 0.80f};
    Vec3 groundColor{0.23f, 0.23f, 0.24f};
    Vec3 waterColor{0.13f, 0.34f, 0.42f};
    int weatherKind = 0; // 0 none, 1 rain, 2 ash, 3 snow, 4 blizzard
    float weatherIntensity = 0.0f;
    Vec3 weatherColor{0.58f, 0.66f, 0.78f};
    float cloudCover = 0.0f;
    bool moonRed = false; // TurnMoonRed / TurnMoonWhite script state
    bool hasDalc = false;
    Vec3 dalcColors[6]{}; // [0]+X, [1]-X, [2]+Y, [3]-Y, [4]+Z(down/floor), [5]-Z(up/ceiling)
    Vec3 dalcSpecular{};
    float dalcFresnelPower = 1.0f;
    // Starfield IMGS post-processing grading (applied in kCompositeFragmentShader).
    bool hasImageSpace = false;
    float imgSaturation = 1.0f;
    float imgBrightness = 1.0f;
    float imgContrast = 1.0f;
    float imgBloomScale = 0.22f;
    Vec3 imgTintColor{1.0f, 1.0f, 1.0f};
    float imgTintAmount = 0.0f;
    // Starfield VOLI volumetric fog/scatter settings (applied in kLitFragmentShader).
    bool hasVolumetricLighting = false;
    float voliFogDensity = 0.0f;
    Vec3 voliAlbedo{1.0f, 1.0f, 1.0f};
    float voliAnisotropy = 0.0f;
    // Starfield orbital/space mode: deep starfield + nebula band + solar disc.
    bool spaceMode = false;
    Vec3 planetDir{0.0f, -0.35f, 1.0f}; // optional nearby planet direction
    Vec3 planetColor{0.35f, 0.42f, 0.52f};
    float planetRadius = 0.18f;         // angular radius in dot space (0 disables)
    float spaceWarpEffect = 0.0f;       // 0..1 grav-jump radial star streaks + arrival flash
};

struct GameModel {
    std::string path;         // resolved absolute path
    std::string relativePath; // MODL path from ESM
    NifModel nif;
    PhysicsWorld::MeshShapeId cachedStaticMeshShape;
};

// TES3 leveled-list resolution (item LEVI / creature LEVC): returns the concrete base
// editor id or empty for chance-none/no eligible entry. rngState is advanced in place.
std::string ResolveLeveledItemId(const EsmPlugin &esm, const std::string &listEditorId, bool creature,
                                 int playerLevel, uint32_t &rngState);

// Expands a base object's NPCO inventory entries, resolving nested LEVI lists once (or per
// item for the Each flag) using the TES3 rules. Returns resolved (editorId, count) pairs.
std::vector<std::pair<std::string, int>> ResolveInitialInventory(const EsmPlugin &esm, const EsmObject &base,
                                                                 int playerLevel, uint32_t &rngState);

struct GameInstance {
    size_t modelIndex = 0;
    std::string refEditorId;
    std::string baseEditorId;
    std::string baseType;
    bool dynamic = false;
    bool bhkCollision = false;
    bool collected = false; // pickups removed from the world after interaction
    bool cellExterior = false;
    bool isTerrain = false;
    int32_t cellGridX = 0;
    int32_t cellGridY = 0;
    Vec3 position{}; // engine-space model origin (updated from body when dynamic)
    Quat rotation{}; // engine-space model rotation
    BodyId body;
    std::vector<BodyId> extraBodies; // additional bhk bodies in a multi-body constrained NIF
    Vec3 bodyToModelPos{}; // local offset from body pose to model origin
    Quat bodyToModelRot{}; // local rotation from body pose to model rotation
    bool assembledCharacter = false; // drawn through GameWorld::characterInstances
    bool disabled = false;           // script Disable/Enable state (hidden, non-colliding)
    size_t characterModelIndex = 0;  // index into GameWorld::characterModels
    int32_t characterIndex = -1;     // index into GameWorld::characterInstances
    bool visualOnly = false;         // decor/light fixtures without a collision body or navmesh contribution
    float scale = 1.0f;              // script SetScale visual scale
};

struct GameCell {
    std::string editorId;
    std::string name;
    int32_t gridX = 0;
    int32_t gridY = 0;
    bool exterior = false;
    std::vector<GameInstance> instances; // all loaded cells (1 interior or up to 9 exterior)
};

struct StreamedCell {
    uint32_t formId = 0; // ESM CELL form id (0 for synthetic terrain-only cells)
    int32_t gridX = 0;
    int32_t gridY = 0;
    std::string editorId;
    std::string name;
    bool exterior = false;
    bool hasTerrain = false;
    bool hasWater = false; // terrain below sea level or ocean cell
    float waterLevel = 0.0f; // engine-space Y of the water surface (scripts can raise/lower it)
    float centerTerrainHeight = 0.0f; // metres at the cell center vertex
    size_t esmRefCount = 0;
    size_t resolvedRefCount = 0;
    size_t skippedRefCount = 0;
    size_t skippedNoModelRefs = 0;
    size_t placeholderNpcs = 0;
    size_t assembledNpcs = 0;
};

// Distant terrain LOD tile: 9x9 downsampled LAND mesh outside the active 3x3 window.
// Vertices are baked in engine world space (with a small negative Y offset so they
// never z-fight high-res edges) and carry no collision body or NIF props.
struct LodTerrainTile {
    int32_t gridX = 0;
    int32_t gridY = 0;
    NifModel mesh;
};

// Shared bind skeleton + Idle/Walk/Attack/Dead clips per Morrowind skeleton kind.
struct CharacterAnimSet {
    std::string kind; // "male", "female", "beast"
    anim::Skeleton skeleton;
    anim::AnimationClip idle;
    anim::AnimationClip walk;
    anim::AnimationClip attack;
    anim::AnimationClip dead;
    std::vector<anim::AnimTwistBone> twistBones; // Starfield skeleton.rig twist/helper bone bindings
    bool hasIdle = false;
    bool hasWalk = false;
    bool hasAttack = false;
    bool hasDead = false;
};

// Assembled Morrowind NPC body mesh: body parts + equipped armor/clothing + weapon/shield,
// merged into one bind-pose skinned mesh whose vertex bones index the skeleton kind above.
struct CharacterMorphTarget {
    std::vector<NifMorphKey> keys;
    uint32_t interpolation = 0;
    std::vector<float> deltas; // 3 floats per vertex in the set, skeleton bind model space
    std::vector<float> normalDeltas; // 3 floats per vertex in the set, derived from morph target geometry
};

struct CharacterMorphSet {
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    std::vector<CharacterMorphTarget> targets;
};

struct CharacterModel {
    std::string key; // "__character__:<lowercase base editor id>"
    std::string baseEditorId;
    std::string skeletonKind;
    std::unordered_map<std::string, int32_t> boneAliases; // missing twist/helper bone -> driver skeleton bone
    NifModel mesh;
    std::vector<CharacterMorphSet> morphSets;
    std::vector<NifKfTextKey> textKeys; // head NIF Talk/Blink animation keys
    std::vector<std::string> partModels; // source NIF relative paths (unique, merge order)
    std::string weaponModel;
    std::string shieldModel;
    bool hasWeapon = false;
    bool hasShield = false;
};

// Per-placed-NPC runtime animation state.
struct CharacterInstance {
    size_t modelIndex = 0; // into GameWorld::characterModels
    std::string refEditorId;
    std::string baseEditorId;
    bool cellExterior = false;
    int32_t cellGridX = 0;
    int32_t cellGridY = 0;
    bool dead = false;
    bool attacking = false;
    float attackPulse = 0.0f;
    float attackCooldown = 0.0f;
    float speed = 0.0f;
    std::string scriptedAnimation; // "walk" / "attack" / "idle" from PlayGroup/LoopGroup
    float scriptedAnimationTimer = 0.0f;
    bool scriptedLoop = false;
    bool talking = false;
    float talkPhase = 0.0f;
    float scale = 1.0f;
    bool consumeRootMotion = false; // opt-in visual root motion for the player avatar (NPCs stay on navmesh)
    Vec3 rootMotionOffset{};
    std::unique_ptr<anim::AnimStateMachine> anim;
    std::unique_ptr<openck::Ragdoll> ragdoll;
};

class AsyncCellStreamer;

struct EnemyShipSpawnInfo {
    AssembledSpaceship blueprint;
    Vec3 spawnPosition{};
    Quat spawnRotation{};
};

struct DockStationSpawnInfo {
    DockingStationInfo info;
    Vec3 spawnPosition{};
    Quat spawnRotation{};
};

struct GameWorld {
    GameManifest manifest;
    EsmPlugin esm;
    std::vector<BsaReader> bsaArchives; // TES3/BSA fallbacks in Data directory (Morrowind.bsa first)
    std::vector<Ba2Reader> ba2Archives; // Fallout 4 BA2 (GNRL/DX10) fallbacks in Data directory
    std::unordered_map<std::string, uint32_t> bsaIndex; // lower normalized path -> highest-priority BSA index
    std::unordered_map<std::string, uint32_t> ba2Index; // lower normalized path -> highest-priority BA2 index
    std::unordered_set<std::string> existingLooseTopDirs; // lower top-level subdirs under dataDirPath
    bool looseDirScanned = false;
    StarfieldCdb starfieldCdb;          // Starfield compiled material DB (materialsbeta.cdb)
    BtdReader starfieldBtd;             // Starfield planetary terrain heightmap for active worldspace
    uint32_t starfieldBtdWorldspace = 0;
    std::vector<uint16_t> starfieldBtdLod4Heights;  // global LOD4 height map (64 u16 per cell)
    std::vector<uint16_t> starfieldBtdLod4Textures; // global LOD4 land-texture map
    size_t starfieldBtdLodBlockCount = 0;           // decompressed LOD1..3 blocks cached for the ring
    std::vector<GameModel> models;
    GameCell cell; // active cell metadata + instances from every loaded cell
    std::vector<StreamedCell> streamedCells; // loaded cells (1 interior or up to 9 exterior)
    PhysicsWorld physics;
    CharacterId player;
    int playerAvatarInstance = -1; // index into characterInstances for opt-in player avatar (Starfield)
    bool playerAvatarEnabled = false; // opt-in: allocate/render the player avatar rig
    // Active-cell ref counts (single-cell compatible).
    size_t esmRefCount = 0;
    size_t resolvedRefCount = 0;
    size_t skippedRefCount = 0;
    size_t skippedNoModelRefs = 0;
    // Totals across the loaded window.
    size_t staticBodies = 0;
    size_t dynamicBodies = 0;
    // Player level and deterministic RNG used when resolving leveled-list spawns.
    int playerLevel = 1;
    uint32_t leveledRngState = 0x1234567u;
    size_t nifWithBhk = 0;
    size_t collisionHknpDecoded = 0; // Starfield/FO4 hknp/bhkPhysicsSystem bodies spawned
    size_t collisionBhkDecoded = 0;  // legacy bhk bodies spawned
    size_t visualMeshFallbackBodies = 0; // bodies using visual triangle-mesh fallback
    size_t collisionNoBlockFallback = 0; // fallback instances whose NIF has no collision block
    size_t collisionDecodeFailedFallback = 0; // fallback instances whose collision block failed to decode/spawn
    size_t collisionPickupBoundsFallback = 0; // decoded collisions replaced by a pickup bounds box
    size_t terrainCells = 0;
    size_t lodTerrainTileCount = 0; // distant low-res LAND ring tiles (no collision bodies)
    int lodRadius = 3; // distant LOD ring radius in cells beyond the active 3x3 window (0 disables)
    std::vector<LodTerrainTile> lodTerrainTiles;
    size_t placeholderNpcs = 0; // procedural placeholder fallbacks
    size_t assembledNpcs = 0;  // NPC refs rendered from assembled BODY meshes
    bool hasWater = false;
    float waterLevel = 0.0f;   // engine-space Y of the water surface (Set/ModWaterLevel)
    float gravity = PhysicsWorld::DefaultGravity; // per-world/cell gravity metadata (m/s^2; Starfield low-G/zero-G)
    uint64_t droppedSerial = 1; // per-world dropped pickup serial (deterministic per loaded world)
    bool directPlugin = false;
    uint32_t exteriorWorldspaceFormId = 0; // active Skyrim exterior WRLD form id
    bool hasDefaultYaw = false;            // authored XTEL/PGRD exterior spawn yaw
    float defaultYaw = 0.0f;
    std::map<std::string, size_t> modelErrors; // summarized NIF/model failures -> count
    // Real Morrowind character assembly (M12).
    std::map<std::string, CharacterAnimSet> characterAnimSets; // stable addresses for AnimStateMachine
    std::vector<CharacterModel> characterModels;
    std::vector<CharacterInstance> characterInstances;
    std::vector<NifModel> partModels; // parsed body-part/weapon/shield NIF cache
    std::unordered_map<std::string, size_t> partModelCache;
    std::unordered_map<std::string, size_t> characterModelCache;

    const StreamedCell *FindStreamedCell(int32_t gridX, int32_t gridY) const;
    const StreamedCell *ActiveStreamedCell() const;
    const LodTerrainTile *FindLodTerrainTile(int32_t gridX, int32_t gridY) const;
    size_t LodTerrainCount() const { return lodTerrainTileCount; }
    bool IsInActiveCell(const GameInstance &inst) const;
    CharacterInstance *FindCharacterForInstance(const GameInstance &inst);
    const CharacterInstance *FindCharacterForInstance(const GameInstance &inst) const;
    const CharacterAnimSet *FindCharacterAnimSet(const std::string &kind) const;
    GameWorld();
    ~GameWorld();
    std::unique_ptr<AsyncCellStreamer> asyncStreamer; // background exterior cell preparation
    AssembledSpaceship spaceship;  // Phase 2 assembled Starfield ship (when spaceshipActive)
    bool spaceshipActive = false;
    std::vector<EnemyShipSpawnInfo> enemyShipSpawns; // Phase 5e assembled enemy GBFM ships
    std::vector<DockStationSpawnInfo> dockStationSpawns; // Phase 5f orbital stations for docking
    ShipRuntime shipRuntime;       // Phase 2b kinematic flight/weapons/targets runtime
    std::vector<std::string> shipFilteredHelpers; // REFR/base/model lines skipped by IsSpaceshipHelperRef
    uint64_t revision = 0; // bumped on cell/world reload/streaming changes (render cache invalidation)
    ParticleRuntime particles; // Phase 3 authored NIF particle emitter runtime
};

// Rebuilds world.particles emitters from all loaded instances whose models carry NIF particle emitters.
void RebuildWorldParticleEmitters(GameWorld &world);

// Options for LoadGameWorld: overlay masters, data directory override and PIE spawn.
struct GameWorldLoadOptions {
    std::vector<std::string> masterPaths; // explicit --master paths
    std::string dataDirOverride;          // --data-dir (assets, BSA, loose files, MAST lookup)
    bool hasSpawn = false;
    Vec3 spawnPosition{};                 // engine-space metres (x, y, z)
    bool groundSnap = true;               // snap spawn to the floor below unless --no-ground-snap
    int lodRadius = 3;                    // distant LOD ring radius (0 = disabled)
    std::string stringsLanguage = "en";   // .strings language code (falls back to en)
    uint32_t spaceshipTestFormId = 0;     // Phase 2: assemble a Starfield GBFM ship into the cell
    int spaceshipView = 0;                // 0 = exterior modules, 1 = interior modules
    bool spaceshipCombatTest = false;     // Phase 5e: spawn retail enemy ships alongside Frontier
    uint32_t spaceshipDockStationFormId = 0; // Phase 5f: spawn orbital station GBFM (e.g. SM020_TheDen)
    uint32_t cellFormIdOverride = 0;      // Phase 5f/5g: load exact interior/exterior CELL by FormID
    bool hasGravityOverride = false;      // Phase 5g: PNDT surface gravity override (m/s^2)
    float gravityOverride = PhysicsWorld::DefaultGravity;
    bool playerAvatar = false;            // opt-in first-person player avatar rig/visibility (Starfield)
};

// Sizes a CREA box collider from the creature mesh vertex bounds; returns false (and leaves the
// caller's defaults untouched) when the mesh has no vertices.
bool ComputeCreatureColliderBounds(const NifModel &nif, float scale, Vec3 &halfExtents, float &centerY);

// Spawns the cell (or 3x3 exterior neighborhood) as Jolt bodies and a character above the ground.
// PhysicsWorld::InitializeJolt() must have been called first. When cellGridX/cellGridY are provided
// the active exterior cell is resolved by exact grid instead of by name.
bool LoadGameWorld(const std::string &gameJsonPath, GameWorld &world, std::string &error,
                   const std::string &cellOverride = std::string(),
                   int32_t cellGridX = std::numeric_limits<int32_t>::min(),
                   int32_t cellGridY = std::numeric_limits<int32_t>::min(),
                   EsmPlugin *reuseEsm = nullptr,
                   const GameWorldLoadOptions *loadOptions = nullptr);

// Re-centers an exterior 3x3 streaming window on (centerGridX, centerGridY), unloading cells
// outside the new window and loading only newly entered cells.
bool StreamExteriorWindow(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                          std::string &error);

// Async exterior streaming: queues background cell asset preparation (NIF parsing) for
// newly entered cells, cancels stale/out-of-window jobs, and commits ready cells on the
// main thread without double-spawning. StreamExteriorWindow remains the synchronous fallback.
bool StreamExteriorWindowAsync(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                               std::string &error);
// Blocking flush of pending async jobs for the given window (deterministic fallback).
void FlushExteriorWindowAsync(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                              std::string &error);
// Introspection for tests / UI: number of pending, ready, cancelled and committed async jobs.
size_t AsyncStreamPendingCount(const GameWorld &world);
size_t AsyncStreamReadyCount(const GameWorld &world);
size_t AsyncStreamCancelledCount(const GameWorld &world);
size_t AsyncStreamCommittedCount(const GameWorld &world);

// Updates the distant terrain LOD ring radius (clamped 0..8) for the loaded world and
// rebuilds the ring around the current active cell. changed is false when unchanged.
bool SetWorldLodRadius(GameWorld &world, int lodRadius, bool &changed, std::string &error);

// World unit scale (metres per game unit): 1.0 for Starfield (100m cells),
// kNifGameUnitToMeters (0.01) for TES3/TES4/FO3/FNV/Skyrim/FO4.
float GameUnitToMetersForEsm(const EsmPlugin &esm);

// Cell edge length in game units (TES3 8192, TES4/TES5/FO4 4096, Starfield 100m).
float CellUnitsForEsm(const EsmPlugin &esm);

// Resolves external .mesh geometry references and .bgsm/.bgem/.mat material references
// on a loaded NifModel using loose files under dataDir and the world's BA2/BSA archives.
void ResolveModelExternalRefs(const GameWorld &world, const std::string &dataDir, NifModel &model);

// Builds a renderable terrain mesh (TES3 VTEX tiles or TES4/TES5 BTXT/ATXT layers).
NifModel BuildTerrainModel(const EsmLandData &land, const EsmPlugin &esm);

// Converts an engine-space position to the TES3 exterior cell grid (8192 game units per cell).
void EnginePositionToCellGrid(Vec3 enginePosition, int32_t &gridX, int32_t &gridY);
void EnginePositionToCellGrid(const EsmPlugin &esm, Vec3 enginePosition, int32_t &gridX, int32_t &gridY);

// Copies poses of dynamic rigid bodies back to their GameInstance transforms.
void SyncDynamicInstances(GameWorld &world);

// Spawns a dynamic dropped inventory pickup into the active cell. Returns the instance index or -1.
long long SpawnDroppedPickup(GameWorld &world, const EsmObject &base, Vec3 position, Quat rotation);

// Steps the loaded world and checks floor/wall collision and character grounding.
bool VerifyGameWorld(GameWorld &world, std::string &error);

// Settles the player on whatever collision is under the spawn point and checks grounding.
bool VerifyCellPlayer(GameWorld &world, std::string &error);

} // namespace openck
