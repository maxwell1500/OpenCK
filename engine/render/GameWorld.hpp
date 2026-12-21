// OpenCK v3.0: zero-Qt game world loader (game.json -> ESM -> NIFs -> Jolt bodies + CharacterVirtual).
#pragma once

#include "BhkToJolt.hpp"
#include "PhysicsWorld.hpp"
#include "io/BsaReader.hpp"
#include "io/EsmReader.hpp"
#include "io/GameManifest.hpp"
#include "io/NifReader.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace openck {

struct GameModel {
    std::string path;         // resolved absolute path
    std::string relativePath; // MODL path from ESM
    NifModel nif;
};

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
    Vec3 bodyToModelPos{}; // local offset from body pose to model origin
    Quat bodyToModelRot{}; // local rotation from body pose to model rotation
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
    int32_t gridX = 0;
    int32_t gridY = 0;
    std::string editorId;
    std::string name;
    bool exterior = false;
    bool hasTerrain = false;
    bool hasWater = false; // terrain below sea level or ocean cell
    float centerTerrainHeight = 0.0f; // metres at the cell center vertex
    size_t esmRefCount = 0;
    size_t resolvedRefCount = 0;
    size_t skippedRefCount = 0;
    size_t skippedNoModelRefs = 0;
    size_t placeholderNpcs = 0;
};

struct GameWorld {
    GameManifest manifest;
    EsmPlugin esm;
    std::vector<BsaReader> bsaArchives; // TES3 .bsa fallbacks in Data directory (Morrowind.bsa first)
    std::vector<GameModel> models;
    GameCell cell; // active cell metadata + instances from every loaded cell
    std::vector<StreamedCell> streamedCells; // loaded cells (1 interior or up to 9 exterior)
    PhysicsWorld physics;
    CharacterId player;
    // Active-cell ref counts (single-cell compatible).
    size_t esmRefCount = 0;
    size_t resolvedRefCount = 0;
    size_t skippedRefCount = 0;
    size_t skippedNoModelRefs = 0;
    // Totals across the loaded window.
    size_t staticBodies = 0;
    size_t dynamicBodies = 0;
    size_t nifWithBhk = 0;
    size_t terrainCells = 0;
    size_t placeholderNpcs = 0;
    bool hasWater = false;
    bool directPlugin = false;
    std::map<std::string, size_t> modelErrors; // summarized NIF/model failures -> count

    const StreamedCell *FindStreamedCell(int32_t gridX, int32_t gridY) const;
    const StreamedCell *ActiveStreamedCell() const;
    bool IsInActiveCell(const GameInstance &inst) const;
};

// Spawns the cell (or 3x3 exterior neighborhood) as Jolt bodies and a character above the ground.
// PhysicsWorld::InitializeJolt() must have been called first. When cellGridX/cellGridY are provided
// the active exterior cell is resolved by exact grid instead of by name.
bool LoadGameWorld(const std::string &gameJsonPath, GameWorld &world, std::string &error,
                   const std::string &cellOverride = std::string(),
                   int32_t cellGridX = std::numeric_limits<int32_t>::min(),
                   int32_t cellGridY = std::numeric_limits<int32_t>::min());

// Re-centers an exterior 3x3 streaming window on (centerGridX, centerGridY), unloading cells
// outside the new window and loading only newly entered cells.
bool StreamExteriorWindow(GameWorld &world, int32_t centerGridX, int32_t centerGridY, bool &changed,
                          std::string &error);

// Converts an engine-space position to the TES3 exterior cell grid (8192 game units per cell).
void EnginePositionToCellGrid(Vec3 enginePosition, int32_t &gridX, int32_t &gridY);

// Copies poses of dynamic rigid bodies back to their GameInstance transforms.
void SyncDynamicInstances(GameWorld &world);

// Steps the loaded world and checks floor/wall collision and character grounding.
bool VerifyGameWorld(GameWorld &world, std::string &error);

// Settles the player on whatever collision is under the spawn point and checks grounding.
bool VerifyCellPlayer(GameWorld &world, std::string &error);

} // namespace openck
