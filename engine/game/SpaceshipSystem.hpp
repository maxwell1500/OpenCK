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
    float mass = 0.0f;
    float health = 0.0f;
    float engineThrust = 0.0f;
    float maxForwardSpeed = 0.0f;
    float boostSpeed = 0.0f;
    float shield = 0.0f;
    float reactorPower = 0.0f;
    float fuel = 0.0f;
    float gravThrust = 0.0f;
    float gravMaxPower = 0.0f;
    float cargo = 0.0f;
    float crew = 0.0f;
    Vec3 enginePosition{}; // game position converted to engine space (Y-up, -Z forward)
};

struct SpaceshipStats {
    float mass = 0.0f;
    float hullHealth = 0.0f;
    float shieldCapacity = 0.0f;
    float engineThrust = 0.0f;
    float reactorPower = 0.0f;
    float fuel = 0.0f;
    float gravJumpThrust = 0.0f;
    float gravJumpMaxPower = 0.0f;
    float crewSlots = 0.0f;
    float cargoCapacity = 0.0f;
    float maxForwardSpeed = 0.0f;
    float boostSpeed = 0.0f;
    int moduleCount = 0;
};

struct SpaceshipWeaponGroup {
    uint32_t moduleFormId = 0;
    Vec3 mountPosition{}; // engine space
    int weaponType = 0;   // 0 laser, 1 ballistic, 2 missile
};

struct AssembledSpaceship {
    uint32_t templateFormId = 0;
    std::string editorId;
    std::string fullName;
    std::vector<SpaceshipModuleInfo> modules;
    SpaceshipStats stats;
    std::array<SpaceshipWeaponGroup, 3> weapons{};
    uint32_t shwb[3] = {0, 0, 0};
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
void StepShipFlight(ShipFlightState &state, const ShipFlightInput &input, const SpaceshipStats &stats, float dt);
// Integrates rotation (normalized) and position from the flight velocities for standalone
// prediction/tests; the live ship runtime leaves pose integration to the kinematic body.
void IntegrateShipKinematics(ShipFlightState &state, float dt);

// SHWB weapon group cooldowns/ammo and firing helpers.
struct ShipWeaponState {
    float cooldown[3] = {0.0f, 0.0f, 0.0f};
    int ammo[3] = {999999, 300, 12}; // laser effectively infinite, ballistic, missile
};

void TickShipWeapons(ShipWeaponState &state, float dt);
// Fires group 0..2 if ready; outputs engine-space mount position/direction and weapon type.
bool FireShipWeapon(ShipWeaponState &state, int group, const AssembledSpaceship &ship, Vec3 &muzzle,
                    Vec3 &direction);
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
    float damage = 0.0f;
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
    BodyId body;          // kinematic parent body (ship origin frame)
    ShipFlightState flight;
    ShipWeaponState weapons;
    float hull = 0.0f;
    float shield = 0.0f;
    Vec3 seatLocal{}; // seated character feet anchor (ship space)
    Vec3 eyeLocal{};  // cockpit first-person eye (ship space)
    Vec3 standLocal{}; // free-walk standing spot beside the seat
    Vec3 spawnLocal{}; // hab floor spawn (ship space)
    std::vector<size_t> shipInstances; // indices into GameWorld::cell.instances
    std::vector<Vec3> shipLocalPos;
    std::vector<Quat> shipLocalRot;
    std::vector<ShipTarget> targets;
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

// Pure input mapping shared by the interactive loop and headless input tests.
enum class ShipControlAction { None, ToggleCamera, ToggleSeat, ToggleDampeners, QueueMissile, GravJump };
ShipControlAction ClassifyShipControlKey(const ShipRuntime &rt, char key, bool seatNear);
void ApplyShipControlAction(ShipRuntime &rt, ShipControlAction action, int &shipFireMask);
int ResolveShipHoldFireMask(int queuedMask, bool leftMouse, bool rightMouse, bool uiCaptureMouse);

} // namespace openck
