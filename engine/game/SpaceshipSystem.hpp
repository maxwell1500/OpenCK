// OpenCK Phase 2: Starfield spaceship assembly and stats aggregation (GBFM/BUO4/PKIN/PRPS/SHWB).
#pragma once

#include "io/EsmReader.hpp"
#include "physics/PhysicsWorld.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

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
    uint32_t exteriorPackIn = 0;
    uint32_t interiorPackIn = 0;
    uint32_t exteriorCell = 0;
    uint32_t interiorCell = 0;
    float mass = 0.0f;
    float health = 0.0f;
    float engineThrust = 0.0f;
    float maxForwardSpeed = 0.0f;
    float boostSpeed = 0.0f;
    float shield = 0.0f;
    float reactorPower = 0.0f;
    float gravJumpThrust = 0.0f;
    float fuel = 0.0f;
    float cargo = 0.0f;
    float crew = 0.0f;
    float weaponPower = 0.0f;
    Vec3 enginePosition{}; // game position converted to engine space (Y-up, -Z forward)
};

struct SpaceshipStats {
    float mass = 0.0f;
    float hullHealth = 0.0f;
    float shieldCapacity = 0.0f;
    float engineThrust = 0.0f;
    float reactorPower = 0.0f;
    float gravJumpThrust = 0.0f;
    float fuel = 0.0f;
    float crewSlots = 0.0f;
    float cargoCapacity = 0.0f;
    float maxForwardSpeed = 0.0f;
    float boostSpeed = 0.0f;
    int moduleCount = 0;
};

struct SpaceshipWeaponGroup {
    uint32_t slot = 0; // SHWB index (BUO4 entry index)
    uint32_t moduleFormId = 0;
    std::string moduleEditorId;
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

} // namespace openck
