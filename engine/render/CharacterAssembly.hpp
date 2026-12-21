// OpenCK v3.0: real Morrowind NPC character assembly (BODY/NPC_/ARMO/CLOT + .kf animation).
#pragma once

#include "render/GameWorld.hpp"

#include <string>

namespace openck {

// Loads the shared skeleton and Idle/Walk/Attack/Dead clips for "male", "female" or "beast".
const CharacterAnimSet *EnsureCharacterAnimSet(GameWorld &world, const std::string &skeletonKind);

// Builds (or returns the cached) assembled character model for an NPC_ base object.
// Returns the index into GameWorld::characterModels, or -1 when a required body-part mesh is missing.
long long EnsureCharacterModel(GameWorld &world, const EsmObject &npcBase, std::string *error = nullptr);

// Creates an animation state machine bound to the skeleton of the character's skeleton kind.
std::unique_ptr<anim::AnimStateMachine> CreateCharacterAnimator(const GameWorld &world, const CharacterModel &model);

// Advances every character's animation state machine using the parameters stored on CharacterInstance.
void UpdateCharacterAnimations(GameWorld &world, float deltaSeconds);

// Drops character instances/models/caches no longer referenced by loaded GameInstances after streaming.
void PruneUnloadedCharacters(GameWorld &world);

} // namespace openck
