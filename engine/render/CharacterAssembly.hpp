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
// Builds (or returns the cached) skinned creature model from CREA MODL + paired x<model>.nif/.kf animation.
long long EnsureCreatureModel(GameWorld &world, const EsmObject &creaBase, std::string *error = nullptr);
// Builds (or returns the cached) Bloodmoon werewolf player model (skin.nif / skin.1st.nif + xskin skeleton/KF).
long long EnsureWerewolfModel(GameWorld &world, bool firstPerson, std::string *error = nullptr);

// Creates an animation state machine bound to the skeleton of the character's skeleton kind.
std::unique_ptr<anim::AnimStateMachine> CreateCharacterAnimator(const GameWorld &world, const CharacterModel &model);

// Advances every character's animation state machine using the parameters stored on CharacterInstance.
void UpdateCharacterAnimations(GameWorld &world, float deltaSeconds);

// Procedural talking head/jaw motion layered on top of the sampled local pose.
void ApplyTalkingPose(const anim::Skeleton &skeleton, std::vector<anim::Transform> &localPose, float phase);

// Head morph targets (NiGeomMorpherController/NiMorphData) keyframe evaluation and deformation.
float EvaluateMorphWeight(const std::vector<NifMorphKey> &keys, uint32_t interpolation, float time);
size_t ApplyCharacterMorphs(const CharacterModel &model, float headTime, std::vector<NifVertex> &vertices);
bool HeadMorphTimings(const CharacterModel &model, float &talkStart, float &talkStop, float &blinkStart,
                      float &blinkStop);

// Drops character instances/models/caches no longer referenced by loaded GameInstances after streaming.
void PruneUnloadedCharacters(GameWorld &world);

} // namespace openck
