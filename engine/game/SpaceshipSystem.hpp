// OpenCK Phase 2: Starfield spaceship assembly and stats aggregation (GBFM/BUO4/PKIN/PRPS/SHWB).
#pragma once

#include "game/StarMap.hpp"
#include "io/EsmReader.hpp"
#include "physics/PhysicsWorld.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct GameWorld;

struct SpaceshipBlueprintEntry {
    uint32_t formId = 0;
    uint32_t u1 = 0;
    float position[3] = {0.0f, 0.0f, 0.0f}; // game-space metres (X right, Y forward, Z up)
    float rotation[3] = {0.0f, 0.0f, 0.0f}; // game-space Euler radians
    uint32_t index = 0;
};

struct SpaceshipModuleInfo {
    uint32_t formId = 0;
    std::string editorId;
    std::string modelPath;
    SpaceshipBlueprintEntry placement;
    uint32_t exteriorCell = 0;
    uint32_t interiorCell = 0;
    uint32_t linkedWeaponFormId = 0;
    float mass = 0.0f;
    float health = 0.0f;
    float engineThrust = 0.0f;
    float engineMaxPower = 0.0f;
    float maxForwardSpeed = 0.0f;
    float boostSpeed = 0.0f;
    float shield = 0.0f;
    float shieldMaxPower = 0.0f;
    float shieldRegenRate = 0.0f;
    float shieldRegenRateNonCombat = 0.0f;
    float reactorPower = 0.0f;
    float repairRate = 0.0f;
    float fuel = 0.0f;
    float gravThrust = 0.0f;
    float gravMaxPower = 0.0f;
    float weaponPower = 0.0f;
    float engineHealth = 0.0f;
    float shieldSystemHealth = 0.0f;
    float gravDriveHealth = 0.0f;
    float reactorHealth = 0.0f;
    float weaponSystemHealth = 0.0f;
    float cargo = 0.0f;
    float crew = 0.0f;
    Vec3 enginePosition{}; // game position converted to engine space (Y-up, -Z forward)
};

struct SpaceshipStats {
    float mass = 0.0f;
    float hullHealth = 0.0f;
    float shieldCapacity = 0.0f;
    float shieldMaxPower = 0.0f;
    float shieldRegenRate = 0.0f;
    float shieldRegenRateNonCombat = 0.0f;
    float engineThrust = 0.0f;
    float engineMaxPower = 0.0f;
    float reactorPower = 0.0f;
    float repairRate = 0.0f;
    float fuel = 0.0f;
    float gravJumpThrust = 0.0f;
    float gravJumpMaxPower = 0.0f;
    float weaponMaxPower[3] = {4.0f, 4.0f, 4.0f};
    float engineSystemHealth = 0.0f;
    float shieldSystemHealth = 0.0f;
    float gravDriveSystemHealth = 0.0f;
    float reactorSystemHealth = 0.0f;
    float weaponSystemHealth[3] = {0.0f, 0.0f, 0.0f};
    float crewSlots = 0.0f;
    float cargoCapacity = 0.0f;
    float maxForwardSpeed = 0.0f;
    float boostSpeed = 0.0f;
    int moduleCount = 0;
};

struct SpaceshipWeaponGroup {
    uint32_t moduleFormId = 0;
    uint32_t linkedWeaponFormId = 0;
    std::string name;
    Vec3 mountPosition{}; // engine space
    int weaponType = 0;   // 0 laser, 1 ballistic, 2 missile
    float hullDamage = 0.0f;
    float shieldDamage = 0.0f;
    float fireRate = 0.0f;
    float maxRange = 0.0f;
    float maxPower = 0.0f;
};

constexpr uint32_t kEnemyShipEclipticScimitar01 = 0x00322c07u;
constexpr uint32_t kEnemyShipCfPrototype01 = 0x00214d8eu;
constexpr uint32_t kStarStationTheDen = 0x00128d5eu;
constexpr uint32_t kStarStationTheEye = 0x00012863u;

struct AssembledSpaceship {
    uint32_t templateFormId = 0;
    std::string editorId;
    std::string fullName;
    std::vector<SpaceshipModuleInfo> modules;
    SpaceshipStats stats;
    std::array<SpaceshipWeaponGroup, 3> weapons{};
    uint32_t shwb[3] = {0, 0, 0};
    // Phase 5e: SAIA -> NPC_ AIDT/ZNAM -> CSTY combat AI metadata.
    uint32_t aiActorFormId = 0;
    uint32_t combatStyleFormId = 0;
    uint8_t aiAggression = 0;
    uint8_t aiConfidence = 4;
    float aiTurnRateScale = 1.0f;
    float aiEngageMinRange = 500.0f;
    float aiEngageOptRange = 2000.0f;
    float aiEngageMaxRange = 6000.0f;
};

// Parses a BUO4 buffer (36-byte entries) into blueprint entries.
bool ParseSpaceshipBuo4(const std::vector<uint8_t> &buo4, std::vector<SpaceshipBlueprintEntry> &out);

// Converts a game-space point (X right, Y forward, Z up) to engine space (X right, Y up, -Z forward).
inline Vec3 GameToEnginePoint(float x, float y, float z) { return Vec3{x, z, -y}; }

// Resolves the ship template GBFM (default 0x0000b730 Frontier) into its modules,
// linked storage cells, aggregated stats and SHWB weapon groups.
bool AssembleSpaceship(const EsmPlugin &esm, uint32_t templateFormId, AssembledSpaceship &out,
                       std::string &error);

// True for helper REFRs inside ship storage cells that must not be spawned: initially
// disabled FX (landing plumes), EditorMarker/Markers\ gizmos (arrows), marker/trigger boxes.
bool IsSpaceshipHelperRef(const EsmPlugin &esm, const EsmRef &ref);

// 6-DOF ship flight model driven by aggregated PRPS stats.
struct ShipFlightInput {
    float forward = 0.0f;  // W/S
    float strafe = 0.0f;   // A/D
    float vertical = 0.0f; // Space/Ctrl
    float pitch = 0.0f;    // mouse Y
    float yaw = 0.0f;      // mouse X
    float roll = 0.0f;     // Q/E
    bool boost = false;
    bool dampeners = true;
};

struct ShipFlightState {
    Vec3 position{};
    Vec3 velocity{};
    Quat rotation{}; // engine orientation
    Vec3 angularVelocity{}; // rad/s (pitch x, yaw y, roll z)
    float boostFuel = 1.0f; // 0..1
};

// Advances ship linear/angular velocity (mass & thrust stats, dampeners, boost fuel,
// maxSpeed/angular clamps) only; pose integration is done by PhysicsWorld::MoveKinematic.
void StepShipFlight(ShipFlightState &state, const ShipFlightInput &input, const SpaceshipStats &stats, float dt,
                    float thrustPowerScale = 1.0f);
// Integrates rotation (normalized) and position from the flight velocities for standalone
// prediction/tests; the live ship runtime leaves pose integration to the kinematic body.
void IntegrateShipKinematics(ShipFlightState &state, float dt);

// Phase 5d: Reactor power distribution & subsystem health/damage model.
constexpr int kShipSubsystemPowerCount = 6;   // WPN0, WPN1, WPN2, ENG, SHD, GRV
constexpr int kShipSubsystemHealthCount = 7;  // + Reactor at index 6
constexpr float kShieldRegenDelayDamagedSec = 8.0f;
constexpr float kShieldRegenDelayDestroyedSec = 15.0f;

enum ShipSubsystemSlot {
    kSubWeapon0 = 0,
    kSubWeapon1 = 1,
    kSubWeapon2 = 2,
    kSubEngine = 3,
    kSubShield = 4,
    kSubGravDrive = 5,
    kSubReactor = 6,
};

struct ShipPowerState {
    int reactorCapacity = 14;
    int maxPips[kShipSubsystemPowerCount] = {4, 4, 4, 6, 3, 8};
    int pips[kShipSubsystemPowerCount] = {2, 1, 1, 3, 3, 4};
};

struct ShipSubsystemHealth {
    float health[kShipSubsystemHealthCount] = {50.0f, 50.0f, 50.0f, 100.0f, 50.0f, 50.0f, 50.0f};
    float maxHealth[kShipSubsystemHealthCount] = {50.0f, 50.0f, 50.0f, 100.0f, 50.0f, 50.0f, 50.0f};
};

int AllocatedPowerPips(const ShipPowerState &power);
int EffectiveReactorCapacity(const ShipPowerState &power, const ShipSubsystemHealth &subHealth);
int EffectiveSubsystemMaxPips(const ShipPowerState &power, const ShipSubsystemHealth &subHealth, int slot);
int AvailablePowerPips(const ShipPowerState &power, const ShipSubsystemHealth &subHealth);
void ReclaimExcessPowerPips(ShipPowerState &power, const ShipSubsystemHealth &subHealth);
bool AdjustSubsystemPower(ShipPowerState &power, const ShipSubsystemHealth &subHealth, int slot, int delta);
void InitializeShipPower(const SpaceshipStats &stats, ShipPowerState &power, ShipSubsystemHealth &subHealth);

// SHWB weapon group cooldowns/ammo and firing helpers.
struct ShipWeaponState {
    float cooldown[3] = {0.0f, 0.0f, 0.0f};
    int ammo[3] = {999999, 300, 12}; // laser effectively infinite, ballistic, missile
};

void TickShipWeapons(ShipWeaponState &state, float dt, const float rateScales[3] = nullptr);
// Fires group 0..2 if ready; outputs engine-space mount position/direction and weapon type.
bool FireShipWeapon(ShipWeaponState &state, int group, const AssembledSpaceship &ship, Vec3 &muzzle,
                    Vec3 &direction, float customBaseCooldown = -1.0f);
// Resolves effective WEAP-backed stats for group 0..2 (falling back to defaults when no WEAP is linked).
void EffectiveShipWeaponStats(const AssembledSpaceship &ship, int group, float &outHullDamage,
                              float &outShieldDamage, float &outBaseCooldown, float &outRange);
// Returns index of first target sphere hit along a ray (or -1); tHit is distance.
int TestShipProjectileHit(Vec3 origin, Vec3 direction, float range, const std::vector<Vec3> &targets,
                          const std::vector<float> &radii, float &tHit);

// Transforms a ship-local mount/direction into world space for a ship pose.
void TransformShipMount(Vec3 mountLocal, Vec3 dirLocal, Vec3 shipPosition, Quat shipRotation, Vec3 &outMuzzle,
                        Vec3 &outDirection);
// Weapon group damage/range/speed/colour tuning (laser, ballistic, missile).
float ShipWeaponDamage(int group);
float ShipWeaponRange(int group);
float ShipWeaponSpeed(int group);
// Lasers and ballistic guns are instant hitscan beams (damage applied with the beam);
// missiles are travelling projectiles that apply damage on arrival.
bool ShipWeaponIsHitscan(int group);

// Destructible target sphere (asteroid) used by the --ship-test firing range.
struct ShipTarget {
    int instanceIndex = -1; // into GameWorld::cell.instances, -1 if not rendered
    Vec3 position{};
    float radius = 2.0f;
    float health = 100.0f;
    float maxHealth = 100.0f;
    bool alive = true;
};

// Applies damage to a struck target; returns true when the target died this hit.
bool ApplyShipTargetDamage(std::vector<ShipTarget> &targets, int hitIndex, float damage, float &damageDealt);

struct ShipBolt {
    Vec3 position{};
    Vec3 direction{0.0f, 0.0f, -1.0f};
    float speed = 200.0f;
    float life = 0.5f;
    float maxLife = 0.5f;
    float size = 0.3f;
    float r = 0.3f, g = 0.8f, b = 1.0f;
    int group = 0;
    bool hasImpact = false;
    Vec3 impactPosition{};
    bool beam = false;      // hitscan beam: muzzle -> position + direction * beamLength
    float beamLength = 0.0f;
    int targetIndex = -1;   // projectile: target damaged on arrival (-1 = miss)
    int enemyIndex = -1;    // projectile targeting ShipRuntime::enemies[enemyIndex]
    bool fromEnemy = false; // enemy projectile targeting player ship
    float damage = 0.0f;
    float shieldDamage = 0.0f;
};

struct ShipEnemy {
    AssembledSpaceship blueprint;
    std::string label;
    BodyId body;
    ShipFlightState flight;
    ShipWeaponState weapons;
    ShipPowerState power;
    ShipSubsystemHealth subsystems;
    float hull = 0.0f;
    float shield = 0.0f;
    float shieldRegenDelay = 0.0f;
    bool alive = true;
    bool enginesDisabled = false;
    float radius = 18.0f;
    float strafeSign = 1.0f;
    float aiTimer = 0.0f;
    int fireGroupCycle = 0;
    std::vector<size_t> instanceIndices;
    std::vector<Vec3> localPos;
    std::vector<Quat> localRot;
};

// Phase 5f: Orbital station & ship-to-ship docking/boarding metadata resolved from SMS_Docker_* / FLKW.
struct DockingStationInfo {
    bool valid = false;
    uint32_t gbfmFormId = 0;
    std::string name;
    uint32_t exteriorCellFormId = 0;
    uint32_t interiorCellFormId = 0;
    Vec3 dockerLocal{};
    Vec3 interiorSpawnLocal{};
};

struct DockingTarget {
    uint32_t gbfmFormId = 0;
    std::string name;
    uint32_t exteriorCellFormId = 0;
    uint32_t interiorCellFormId = 0;
    Vec3 position{};
    Quat rotation{};
    Vec3 dockerLocal{};
    Vec3 interiorSpawn{};
    BodyId body;
    bool isStation = false;
    bool boardable = false;
    int enemyIndex = -1;
};

struct ShipImpact {
    Vec3 position{};
    float r = 1.0f, g = 0.8f, b = 0.4f;
    float life = 0.0f;
    float maxLife = 0.25f;
    float size = 1.0f;
};

// Runtime state for the Phase 2b ship vertical slice: kinematic parent frame, 6-DOF
// flight, weapon bolts, destructible targets and camera/seat anchors.
struct ShipRuntime {
    bool active = false;
    bool interiorView = false;
    bool piloting = false;
    bool thirdPerson = true;
    bool dampeners = true;
    bool destroyed = false;
    BodyId body;          // kinematic parent body (ship origin frame)
    ShipFlightState flight;
    ShipWeaponState weapons;
    ShipPowerState power;
    ShipSubsystemHealth subsystems;
    float hull = 0.0f;
    float shield = 0.0f;
    float shieldRegenDelay = 0.0f;
    bool inCombat = false;
    Vec3 seatLocal{}; // seated character feet anchor (ship space)
    Vec3 eyeLocal{};  // cockpit first-person eye (ship space)
    Vec3 standLocal{}; // free-walk standing spot beside the seat
    Vec3 spawnLocal{}; // hab floor spawn (ship space)
    std::vector<size_t> shipInstances; // indices into GameWorld::cell.instances
    std::vector<Vec3> shipLocalPos;
    std::vector<Quat> shipLocalRot;
    std::vector<ShipTarget> targets;
    std::vector<ShipEnemy> enemies;
    int lockedEnemyIndex = -1;
    int targetedSubsystem = -1; // -1 = HULL, else kSubWeapon0..kSubReactor
    int enemyKills = 0;
    float playerHitRadius = 15.0f;
    // Phase 5f: Docking & boarding state.
    Vec3 dockerLocal{0.0f, 3.5f, 0.0f};
    std::vector<DockingTarget> dockingTargets;
    bool docked = false;
    int dockedTargetIndex = -1;
    std::string dockedTargetName;
    uint32_t dockedInteriorCellId = 0;
    uint32_t dockedTargetGbfmId = 0;
    Vec3 dockedInteriorSpawn{};
    bool dockedTargetIsStation = false;
    std::vector<ShipBolt> bolts;
    std::vector<ShipImpact> impacts;
    float muzzleLife[3] = {0.0f, 0.0f, 0.0f};
    Vec3 muzzlePos[3]{};
    int hits = 0;
    float damageDealt = 0.0f;
    int targetModelIndex = -1;

    // Phase 5c: Grav Jump navigation & orbital visuals.
    int currentSystemIndex = -1;
    int currentPlanetIndex = 0;
    bool gravJumping = false;
    int gravTargetSystem = -1;
    int gravTargetPlanet = 0;
    float gravSpoolElapsed = 0.0f;
    float gravSpoolDuration = 0.0f;
    float gravWarpEffect = 0.0f;
    float gravFlashTimer = 0.0f;
    float remainingFuel = 0.0f;
    int gravPowerPips = 4;
    int gravJumpCount = 0;
    std::array<float, 3> spaceSunColor{1.20f, 1.12f, 0.96f};
    std::array<float, 3> spacePlanetColor{0.35f, 0.42f, 0.52f};
    float spacePlanetRadius = 0.11f;
    std::string currentSystemName = "Alpha Centauri";
    std::string currentPlanetName = "Jemison";
};

// Phase 5c: Grav Jump helpers driven by STDT parsec coordinates, PNDT bodies, and ship stats.
constexpr float kLightYearsPerParsec = 3.26156f;
constexpr float kGravJumpFuelPerLy = 0.4f;

struct GravJumpPlan {
    bool canJump = false;
    float distanceLy = 0.0f;
    float fuelCost = 0.0f;
    float maxRangeLy = 0.0f;
    float spoolSeconds = 0.0f;
    std::string reason;
};

float StarSystemDistanceLy(const StarMapSystem &a, const StarMapSystem &b);
float MaxGravJumpRangeLy(const SpaceshipStats &stats, int grvPips);
float GravJumpFuelCost(float distanceLy);
float GravJumpSpoolDuration(int grvPips);
GravJumpPlan EvaluateGravJump(const StarMap &map, int currentSystemIndex, int targetSystemIndex,
                              const SpaceshipStats &stats, float currentFuel, int grvPips);
void ApplySystemOrbitVisuals(ShipRuntime &rt, const StarMap &map, int systemIndex, int planetIndex);
bool StartGravJump(ShipRuntime &rt, const StarMap &map, int targetSystemIndex, int targetPlanetIndex,
                   const SpaceshipStats &stats, int grvPips, std::string *outReason = nullptr);
bool StepGravJump(ShipRuntime &rt, const StarMap &map, float dt, std::string *outArrivedSystem = nullptr);

// Builds the ship kinematic parent body, attaches ship instances, derives the cockpit
// seat/hab spawn anchors from the interior PKIN cells and spawns target asteroids.
bool InitializeShipRuntime(GameWorld &world, bool interiorView);

// Advances one fixed step for a ship-enabled world: flight integration, kinematic move,
// weapon fire for bitmask groups (bit 0 laser, bit 1 ballistic, bit 2 missile), bolt/impact
// updates, physics StepFixed and SyncShipRuntime.
void TickShip(GameWorld &world, const ShipFlightInput &input, int fireMask, float dt);

// Copies the kinematic parent pose back to the flight state and all ship visuals, rebases
// the world beyond 5000 m, and keeps the character anchored in the ship's local frame.
void SyncShipRuntime(GameWorld &world);

// Seat toggle helper: re-anchors the character as seated (seatLocal) or keeps/updates its
// free-walk local position after a physics step.
void MaintainShipCharacterAnchor(PhysicsWorld &physics, CharacterId character, BodyId parent, bool seated,
                                 Vec3 seatLocal);

// Phase 5d: Damage application (shield absorb -> delay -> hull overflow -> subsystem damage)
// and continuous shield regeneration / subsystem repair / effective power multipliers.
bool ApplyShipVitalsDamage(float &hull, float &shield, float &shieldRegenDelay, ShipPowerState &power,
                           ShipSubsystemHealth &subsystems, bool &destroyed, const SpaceshipStats &stats,
                           float hullDamage, float shieldDamage, int targetSubsystem = -1);
void TickShipVitals(float &hull, float &shield, float &shieldRegenDelay, ShipPowerState &power,
                    ShipSubsystemHealth &subsystems, bool destroyed, const SpaceshipStats &stats, float dt,
                    bool inCombat = true);
bool ApplyShipDamage(ShipRuntime &rt, const SpaceshipStats &stats, float hullDamage, float shieldDamage,
                     int targetSubsystem = -1);
void TickShipSystems(ShipRuntime &rt, const SpaceshipStats &stats, float dt, bool inCombat = true);
float EffectiveEngineThrustRatio(const ShipRuntime &rt);
float EffectiveWeaponCooldownRate(const ShipRuntime &rt, int group);
bool ClassifyShipPowerKey(char key, bool shiftHeld, int &outSlot, int &outDelta);

// Phase 5e: Enemy ship runtime, CSTY-guided flight/combat AI, and targeting helpers.
void InitializeEnemyShipState(ShipEnemy &enemy, const AssembledSpaceship &blueprint, Vec3 position, Quat rotation);
void ComputeEnemyShipAiInput(const ShipEnemy &enemy, Vec3 targetPos, Vec3 targetVel, float dt,
                             ShipFlightInput &outInput, int &outFireMask);
bool ApplyEnemyShipDamage(ShipEnemy &enemy, float hullDamage, float shieldDamage, int targetSubsystem = -1);

// Phase 5f: Docking markers, station resolution, latch/undock flow.
Vec3 ResolveShipDockerLocal(const EsmPlugin &esm, const AssembledSpaceship &ship);
bool ResolveDockingStation(const EsmPlugin &esm, uint32_t gbfmFormId, DockingStationInfo &out);
Vec3 DockingTargetWorldDocker(const DockingTarget &target);
Vec3 ShipWorldDocker(const ShipRuntime &rt);
bool CanDockWithTarget(const ShipRuntime &rt, const DockingTarget &target, float maxRangeMeters = 180.0f,
                       std::string *outReason = nullptr);
int FindNearestDockingTarget(const ShipRuntime &rt, float maxRangeMeters = 180.0f);
bool DockShipToTarget(GameWorld &world, int targetIndex, std::string *outReason = nullptr);
bool UndockShip(GameWorld &world);

// Phase 5g: Planet landing/takeoff & PNDT surface gravity (boost packs/O2 hazards remain Phase 9).
struct PlanetLandingInfo {
    bool canLand = false;
    bool isGasGiant = false;
    std::string planetName;
    uint32_t worldspaceFormId = 0;
    uint32_t cellFormId = 0;
    std::string cellEditorId;
    float surfaceGravityG = 1.0f;
    float gravityMps2 = PhysicsWorld::DefaultGravity;
    std::string reason;
};

float PlanetGravityMps2(float earthGravityG);
PlanetLandingInfo ResolvePlanetLandingSite(const EsmPlugin &esm, const StarMapPlanet &planet);
float ApplyPlanetGravity(PhysicsWorld &physics, const StarMapPlanet &planet);

// Pure input mapping shared by the interactive loop and headless input tests.
enum class ShipControlAction {
    None,
    ToggleCamera,
    ToggleSeat,
    ToggleDampeners,
    QueueMissile,
    GravJump,
    CycleTarget,
    CycleSubsystem,
    DockOrBoard,
    Undock,
    LandOrTakeoff
};
ShipControlAction ClassifyShipControlKey(const ShipRuntime &rt, char key, bool seatNear);
void ApplyShipControlAction(ShipRuntime &rt, ShipControlAction action, int &shipFireMask);
int ResolveShipHoldFireMask(int queuedMask, bool leftMouse, bool rightMouse, bool uiCaptureMouse);

} // namespace openck
