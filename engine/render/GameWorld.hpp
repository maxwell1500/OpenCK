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
    Vec3 position{}; // engine-space model origin (updated from body when dynamic)
    Quat rotation{}; // engine-space model rotation
    BodyId body;
    Vec3 bodyToModelPos{}; // local offset from body pose to model origin
    Quat bodyToModelRot{}; // local rotation from body pose to model rotation
};

struct GameCell {
    std::string editorId;
    std::string name;
    std::vector<GameInstance> instances;
};

struct GameWorld {
    GameManifest manifest;
    EsmPlugin esm;
    std::vector<BsaReader> bsaArchives; // TES3 .bsa fallbacks in Data directory (Morrowind.bsa first)
    std::vector<GameModel> models;
    GameCell cell;
    PhysicsWorld physics;
    CharacterId player;
    size_t esmRefCount = 0;
    size_t resolvedRefCount = 0;
    size_t skippedRefCount = 0;
    size_t skippedNoModelRefs = 0;
    size_t staticBodies = 0;
    size_t dynamicBodies = 0;
    size_t nifWithBhk = 0;
    bool directPlugin = false;
    std::map<std::string, size_t> modelErrors; // summarized NIF/model failures -> count
};

// Spawns the cell's REFRs as Jolt bodies and a character above the cell's floor.
// PhysicsWorld::InitializeJolt() must have been called first.
bool LoadGameWorld(const std::string &gameJsonPath, GameWorld &world, std::string &error,
                   const std::string &cellOverride = std::string());

// Copies poses of dynamic rigid bodies back to their GameInstance transforms.
void SyncDynamicInstances(GameWorld &world);

// Steps the loaded world and checks floor/wall collision and character grounding.
bool VerifyGameWorld(GameWorld &world, std::string &error);

// Settles the player on whatever collision is under the spawn point and checks grounding.
bool VerifyCellPlayer(GameWorld &world, std::string &error);

} // namespace openck
