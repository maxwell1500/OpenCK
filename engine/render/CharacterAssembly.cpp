#include "render/CharacterAssembly.hpp"
#include "io/HkxReader.hpp"
#include "io/StarfieldAnimReader.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace openck {
namespace {

std::string LowerAscii(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string NormalizeRel(std::string rel)
{
    for (char &c : rel) {
        if (c == '\\')
            c = '/';
    }
    while (!rel.empty() && rel.front() == '/')
        rel.erase(rel.begin());
    return rel;
}

std::string TrimAscii(const std::string &s)
{
    size_t begin = 0, end = s.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(s[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1])))
        --end;
    return s.substr(begin, end - begin);
}

bool StartsWithCI(const std::string &s, const std::string &prefix)
{
    if (s.size() < prefix.size())
        return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i])))
            return false;
    }
    return true;
}

bool ReadFileBytes(const std::string &path, std::vector<uint8_t> &out)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(path), ec))
        return false;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return false;
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > 256ll * 1024ll * 1024ll)
        return false;
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(length));
    return static_cast<bool>(file.read(reinterpret_cast<char *>(out.data()), length));
}

bool LoadBytesFromWorld(const GameWorld &world, const std::string &modelRel, std::vector<uint8_t> &out,
                        std::string &error)
{
    out.clear();
    const std::string rel = NormalizeRel(modelRel);
    const std::string dataDir = world.manifest.dataDirPath;
    auto looseMayExist = [&](const std::string &r) {
        if (!world.looseDirScanned)
            return true;
        const size_t slash = r.find('/');
        if (slash == std::string::npos)
            return true;
        return world.existingLooseTopDirs.find(LowerAscii(r.substr(0, slash))) !=
               world.existingLooseTopDirs.end();
    };
    if (looseMayExist(rel) && ReadFileBytes(dataDir + "/" + rel, out))
        return true;
    const std::string meshRel = "meshes/" + rel;
    if (rel.rfind("meshes/", 0) != 0 && looseMayExist(meshRel) && ReadFileBytes(dataDir + "/" + meshRel, out))
        return true;
    std::vector<std::string> candidates;
    candidates.push_back(rel);
    if (rel.rfind("meshes/", 0) != 0)
        candidates.push_back(meshRel);
    // Check BA2 before BSA (matches TryLoadAssetBytes), using O(1) index when built.
    for (const std::string &candidate : candidates) {
        const std::string key = LowerAscii(candidate);
        if (!world.ba2Index.empty()) {
            const auto it = world.ba2Index.find(key);
            if (it != world.ba2Index.end() && it->second < world.ba2Archives.size() &&
                world.ba2Archives[it->second].Extract(candidate, out, nullptr))
                return true;
        } else {
            for (const Ba2Reader &archive : world.ba2Archives) {
                if (archive.Extract(candidate, out, nullptr))
                    return true;
            }
        }
        if (!world.bsaIndex.empty()) {
            const auto it = world.bsaIndex.find(key);
            if (it != world.bsaIndex.end() && it->second < world.bsaArchives.size() &&
                world.bsaArchives[it->second].Extract(candidate, out, nullptr))
                return true;
        } else {
            for (const BsaReader &archive : world.bsaArchives) {
                if (archive.Extract(candidate, out, nullptr))
                    return true;
            }
        }
    }
    error = "missing NIF for character model '" + modelRel + "' (not found loose or in BSA/BA2 archives)";
    return false;
}

bool LoadPartModelIndex(GameWorld &world, const std::string &modelPath, size_t &outIndex, std::string &error)
{
    const std::string key = LowerAscii(NormalizeRel(modelPath));
    const auto it = world.partModelCache.find(key);
    if (it != world.partModelCache.end() && it->second < world.partModels.size()) {
        outIndex = it->second;
        return true;
    }
    std::vector<uint8_t> bytes;
    if (!LoadBytesFromWorld(world, modelPath, bytes, error))
        return false;
    NifModel nif;
    std::string parseError;
    if (!NifReader::Parse(bytes.data(), bytes.size(), nif, parseError)) {
        error = modelPath + ": " + parseError;
        return false;
    }
    ResolveModelExternalRefs(world, world.manifest.dataDirPath, nif);
    outIndex = world.partModels.size();
    world.partModels.push_back(std::move(nif));
    world.partModelCache[key] = outIndex;
    return true;
}

bool WorldFileExists(const GameWorld &world, const std::string &relPath)
{
    const std::string rel = NormalizeRel(relPath);
    bool checkLoose = true;
    if (world.looseDirScanned) {
        const size_t slash = rel.find('/');
        if (slash != std::string::npos) {
            checkLoose = world.existingLooseTopDirs.find(LowerAscii(rel.substr(0, slash))) !=
                         world.existingLooseTopDirs.end();
        }
    }
    if (checkLoose) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(std::filesystem::u8path(world.manifest.dataDirPath + "/" + rel), ec))
            return true;
    }
    std::vector<std::string> candidates{rel};
    if (rel.rfind("textures/", 0) != 0 && rel.rfind("meshes/", 0) != 0)
        candidates.push_back("textures/" + rel);
    for (const std::string &candidate : candidates) {
        const std::string key = LowerAscii(candidate);
        if (!world.ba2Index.empty()) {
            if (world.ba2Index.find(key) != world.ba2Index.end())
                return true;
        } else {
            for (const Ba2Reader &archive : world.ba2Archives) {
                if (archive.Contains(candidate))
                    return true;
            }
        }
        if (!world.bsaIndex.empty()) {
            if (world.bsaIndex.find(key) != world.bsaIndex.end())
                return true;
        } else {
            for (const BsaReader &archive : world.bsaArchives) {
                if (archive.Contains(candidate))
                    return true;
            }
        }
    }
    return false;
}

int32_t FindBoneIndexCI(const anim::Skeleton &skeleton, const std::string &name)
{
    const std::string wanted = LowerAscii(name);
    for (size_t i = 0; i < skeleton.bones.size(); ++i) {
        if (LowerAscii(skeleton.bones[i].name) == wanted)
            return static_cast<int32_t>(i);
    }
    return -1;
}

// ---- Skeleton + animation clip loading ----------------------------------------

bool BuildSkeletonFromNif(const NifModel &nif, anim::Skeleton &outSkeleton, std::string *error)
{
    if (nif.skeleton.empty()) {
        if (error != nullptr)
            *error = "NIF has no skeleton nodes";
        return false;
    }
    if (nif.skeleton.size() > 240) {
        if (error != nullptr)
            *error = "skeleton exceeds 240 bones";
        return false;
    }
    anim::Skeleton skel;
    skel.bones.reserve(nif.skeleton.size());
    for (const NifBone &nb : nif.skeleton) {
        anim::Bone bone;
        bone.name = nb.name.empty() ? ("__bone_" + std::to_string(skel.bones.size())) : nb.name;
        bone.parentIndex = nb.parentIndex;
        bone.localBindPose.translation = nb.translation;
        bone.localBindPose.rotation = nb.rotation;
        bone.localBindPose.scale = {nb.scale, nb.scale, nb.scale};
        skel.bones.push_back(std::move(bone));
    }
    if (!skel.ComputeBindPose(error))
        return false;
    outSkeleton = std::move(skel);
    return true;
}

bool LoadSkeletonFromWorld(const GameWorld &world, const std::string &relPath, anim::Skeleton &outSkeleton,
                           std::string *error)
{
    std::vector<uint8_t> bytes;
    std::string loadError;
    if (!LoadBytesFromWorld(world, relPath, bytes, loadError)) {
        if (error != nullptr)
            *error = loadError;
        return false;
    }
    NifModel nif;
    std::string parseError;
    if (!NifReader::Parse(bytes.data(), bytes.size(), nif, parseError)) {
        if (error != nullptr)
            *error = relPath + ": " + parseError;
        return false;
    }
    return BuildSkeletonFromNif(nif, outSkeleton, error);
}

struct KfEvent {
    std::string label; // lowercase
    std::string key;   // lowercase
    float time = 0.0f;
};

std::vector<KfEvent> ParseKfEvents(const std::vector<NifKfTextKey> &keys)
{
    std::vector<KfEvent> events;
    for (const NifKfTextKey &textKey : keys) {
        size_t start = 0;
        while (start <= textKey.text.size()) {
            size_t end = start;
            while (end < textKey.text.size() && textKey.text[end] != '\r' && textKey.text[end] != '\n')
                ++end;
            const std::string line = TrimAscii(textKey.text.substr(start, end - start));
            if (!line.empty()) {
                const size_t colon = line.find(':');
                if (colon != std::string::npos) {
                    const std::string label = LowerAscii(TrimAscii(line.substr(0, colon)));
                    const std::string key = LowerAscii(TrimAscii(line.substr(colon + 1)));
                    if (!line.empty() && !label.empty() && !key.empty())
                        events.push_back(KfEvent{label, key, textKey.time});
                }
            }
            if (end >= textKey.text.size())
                break;
            start = end + 1;
        }
    }
    return events;
}

bool FindEventTime(const std::vector<KfEvent> &events, const std::string &label, const std::string &key,
                   float &outTime)
{
    for (const KfEvent &event : events) {
        if (event.label == label && event.key == key) {
            outTime = event.time;
            return true;
        }
    }
    return false;
}

bool FindFirstEventTime(const std::vector<KfEvent> &events, const std::string &label,
                        const std::vector<std::string> &keys, float &outTime)
{
    for (const std::string &key : keys) {
        if (FindEventTime(events, label, key, outTime))
            return true;
    }
    return false;
}

template <typename Key>
std::vector<Key> TrimKeys(const std::vector<Key> &keys, float start, float end)
{
    std::vector<Key> out;
    if (keys.empty())
        return out;
    size_t firstGe = 0;
    while (firstGe < keys.size() && keys[firstGe].time < start)
        ++firstGe;
    size_t lastLe = 0;
    bool foundLe = false;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].time <= end) {
            lastLe = i;
            foundLe = true;
        }
    }
    size_t begin = firstGe > 0 ? firstGe - 1 : 0;
    if (firstGe >= keys.size())
        begin = keys.size() - 1;
    size_t finish = foundLe ? lastLe : 0;
    if (foundLe && finish + 1 < keys.size())
        ++finish;
    if (begin > finish)
        begin = finish;
    out.reserve(finish - begin + 1);
    for (size_t i = begin; i <= finish; ++i) {
        Key key = keys[i];
        key.time -= start;
        out.push_back(key);
    }
    return out;
}

anim::AnimationClip BuildClipFromSequence(const NifSequence &seq, const anim::Skeleton &skeleton,
                                          const std::string &name, float start, float end, bool loop)
{
    anim::AnimationClip clip;
    clip.name = name;
    clip.loop = loop;
    clip.duration = std::max(0.0f, end - start);
    if (!(end > start))
        return clip;
    for (const NifKfTrack &src : seq.tracks) {
        const int32_t boneIndex = FindBoneIndexCI(skeleton, src.targetName);
        if (boneIndex < 0)
            continue;
        anim::BoneTrack dst;
        dst.boneIndex = boneIndex;
        for (const NifKfTranslationKey &key : TrimKeys(src.translations, start, end)) {
            anim::TranslationKey out;
            out.time = key.time;
            out.value = key.value;
            dst.translation.push_back(out);
        }
        for (const NifKfRotationKey &key : TrimKeys(src.rotations, start, end)) {
            anim::RotationKey out;
            out.time = key.time;
            out.value = key.value;
            dst.rotation.push_back(out);
        }
        for (const NifKfScaleKey &key : TrimKeys(src.scales, start, end)) {
            anim::ScaleKey out;
            out.time = key.time;
            out.value = {key.value, key.value, key.value};
            dst.scale.push_back(out);
        }
        if (!dst.translation.empty() || !dst.rotation.empty() || !dst.scale.empty())
            clip.tracks.push_back(std::move(dst));
    }
    return clip;
}

bool BuildNamedClip(const NifSequence &seq, const anim::Skeleton &skeleton, const std::string &label,
                    const std::vector<std::string> &startKeys, const std::vector<std::string> &endKeys,
                    const std::string &name, bool loop, anim::AnimationClip &out)
{
    const std::vector<KfEvent> events = ParseKfEvents(seq.textKeys);
    float start = 0.0f, end = 0.0f;
    if (!FindFirstEventTime(events, label, startKeys, start))
        return false;
    if (!FindFirstEventTime(events, label, endKeys, end))
        return false;
    if (!(end > start))
        return false;
    anim::AnimationClip clip = BuildClipFromSequence(seq, skeleton, name, start, end, loop);
    if (clip.tracks.empty())
        return false;
    out = std::move(clip);
    return true;
}

void FillCharacterClips(const NifSequence &seq, CharacterAnimSet &set)
{
    set.hasIdle = BuildNamedClip(seq, set.skeleton, "idle", {"start"}, {"stop"}, anim::AnimStateMachine::Idle, true,
                                 set.idle);
    set.hasWalk = BuildNamedClip(seq, set.skeleton, "walkforward", {"loop start", "start"}, {"loop stop", "stop"},
                                 anim::AnimStateMachine::Walk, true, set.walk);
    set.hasAttack = BuildNamedClip(seq, set.skeleton, "weapononehand", {"slash start"},
                                   {"slash medium follow stop", "slash large follow stop", "slash small follow stop",
                                    "slash stop", "stop"},
                                   anim::AnimStateMachine::Attack, false, set.attack);
    if (!set.hasAttack)
        set.hasAttack = BuildNamedClip(seq, set.skeleton, "handtohand", {"slash start"},
                                       {"slash medium follow stop", "slash large follow stop",
                                        "slash small follow stop", "slash stop", "stop"},
                                       anim::AnimStateMachine::Attack, false, set.attack);
    set.hasDead = BuildNamedClip(seq, set.skeleton, "death1", {"start"}, {"stop"}, anim::AnimStateMachine::Dead,
                                 false, set.dead);
}

void FillCreatureClips(const NifSequence &seq, CharacterAnimSet &set)
{
    set.hasIdle = BuildNamedClip(seq, set.skeleton, "idle", {"start"}, {"stop"}, anim::AnimStateMachine::Idle, true,
                                 set.idle);
    set.hasWalk = BuildNamedClip(seq, set.skeleton, "walkforward", {"loop start", "start"}, {"loop stop", "stop"},
                                 anim::AnimStateMachine::Walk, true, set.walk);
    set.hasAttack = BuildNamedClip(seq, set.skeleton, "attack1", {"start"}, {"stop"},
                                   anim::AnimStateMachine::Attack, false, set.attack);
    if (!set.hasAttack)
        set.hasAttack = BuildNamedClip(seq, set.skeleton, "attack2", {"start"}, {"stop"},
                                       anim::AnimStateMachine::Attack, false, set.attack);
    set.hasDead = BuildNamedClip(seq, set.skeleton, "death1", {"start"}, {"stop"}, anim::AnimStateMachine::Dead, false,
                                 set.dead);
}

void MergeWalkOverride(anim::AnimationClip &base, const anim::AnimationClip &overrideClip)
{
    std::vector<anim::BoneTrack> merged = base.tracks;
    for (const anim::BoneTrack &ov : overrideClip.tracks) {
        bool replaced = false;
        for (anim::BoneTrack &bt : merged) {
            if (bt.boneIndex == ov.boneIndex) {
                bt = ov;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            merged.push_back(ov);
    }
    base.tracks = std::move(merged);
    base.duration = overrideClip.duration;
    base.loop = overrideClip.loop;
}

bool LoadKfFromWorld(const GameWorld &world, const std::string &relPath, NifSequence &out, std::string *error)
{
    std::vector<uint8_t> bytes;
    std::string loadError;
    if (!LoadBytesFromWorld(world, relPath, bytes, loadError)) {
        if (error != nullptr)
            *error = loadError;
        return false;
    }
    std::string parseError;
    if (!NifReader::ParseKf(bytes.data(), bytes.size(), out, parseError)) {
        if (error != nullptr)
            *error = relPath + ": " + parseError;
        return false;
    }
    return true;
}

// ---- Body-part slot tables ----------------------------------------------------

struct SlotBone {
    const char *attachBone;
    const char *filter;
};

const SlotBone kSlotBones[27] = {
    {"Head", "Head"},                     // 0 PRT_Head
    {"Head", "Hair"},                     // 1 PRT_Hair
    {"Neck", "Neck"},                     // 2 PRT_Neck
    {"Chest", "Chest"},                   // 3 PRT_Cuirass
    {"Groin", "Groin"},                   // 4 PRT_Groin
    {"Groin", "Groin"},                   // 5 PRT_Skirt
    {"Right Hand", "Right Hand"},         // 6 PRT_RHand
    {"Left Hand", "Left Hand"},           // 7 PRT_LHand
    {"Right Wrist", "Right Wrist"},       // 8 PRT_RWrist
    {"Left Wrist", "Left Wrist"},         // 9 PRT_LWrist
    {"Shield Bone", "Shield Bone"},       // 10 PRT_Shield
    {"Right Forearm", "Right Forearm"},   // 11 PRT_RForearm
    {"Left Forearm", "Left Forearm"},     // 12 PRT_LForearm
    {"Right Upper Arm", "Right Upper Arm"}, // 13 PRT_RUpperarm
    {"Left Upper Arm", "Left Upper Arm"},   // 14 PRT_LUpperarm
    {"Right Foot", "Right Foot"},         // 15 PRT_RFoot
    {"Left Foot", "Left Foot"},           // 16 PRT_LFoot
    {"Right Ankle", "Right Ankle"},       // 17 PRT_RAnkle
    {"Left Ankle", "Left Ankle"},         // 18 PRT_LAnkle
    {"Right Knee", "Right Knee"},         // 19 PRT_RKnee
    {"Left Knee", "Left Knee"},           // 20 PRT_LKnee
    {"Right Upper Leg", "Right Upper Leg"}, // 21 PRT_RLeg
    {"Left Upper Leg", "Left Upper Leg"},   // 22 PRT_LLeg
    {"Right Clavicle", "Right Clavicle"}, // 23 PRT_RPauldron
    {"Left Clavicle", "Left Clavicle"},   // 24 PRT_LPauldron
    {"Weapon Bone", "Weapon Bone"},       // 25 PRT_Weapon
    {"Tail", "Tail"},                     // 26 PRT_Tail
};

// PartReferenceType (27 armor slots) -> BodyPart::MeshPart (15 body parts); -1 = no base skin.
int MeshPartForSlot(int slot)
{
    static const int kMap[27] = {
        0,  // Head
        1,  // Hair
        2,  // Neck
        3,  // Cuirass -> Chest
        4,  // Groin
        4,  // Skirt -> Groin
        5,  // RHand -> Hand
        5,  // LHand -> Hand
        6,  // RWrist -> Wrist
        6,  // LWrist -> Wrist
        10, // Shield (no skin part)
        7,  // RForearm -> Forearm
        7,  // LForearm -> Forearm
        8,  // RUpperarm -> Upperarm
        8,  // LUpperarm -> Upperarm
        9,  // RFoot -> Foot
        9,  // LFoot -> Foot
        10, // RAnkle -> Ankle
        10, // LAnkle -> Ankle
        11, // RKnee -> Knee
        11, // LKnee -> Knee
        12, // RLeg -> Upperleg
        12, // LLeg -> Upperleg
        13, // RPauldron -> Clavicle
        13, // LPauldron -> Clavicle
        -1, // Weapon
        14, // Tail
    };
    return kMap[slot];
}

bool IsBeastRace(const std::string &race)
{
    const std::string lower = LowerAscii(race);
    return lower == "argonian" || lower == "khajiit";
}

const EsmBodyPart *FindSkinBodyPart(const EsmPlugin &esm, const std::string &race, bool female, int meshPart)
{
    const std::string wantedRace = LowerAscii(race);
    auto matches = [&](const EsmBodyPart &bp, bool wantFemale) {
        if (bp.type != 0 || bp.vampire != 0 || (bp.flags & 2u) != 0)
            return false;
        if (bp.part != meshPart)
            return false;
        if (LowerAscii(bp.raceEditorId) != wantedRace)
            return false;
        if (LowerAscii(bp.editorId).find("1st") != std::string::npos)
            return false;
        if (LowerAscii(bp.modelPath).find("1st") != std::string::npos)
            return false;
        return ((bp.flags & 1u) != 0) == wantFemale;
    };
    for (const EsmBodyPart &bp : esm.bodyParts) {
        if (matches(bp, female) && !bp.modelPath.empty())
            return &bp;
    }
    if (female) {
        // Male body parts are the retail fallback for female races missing a skin part.
        for (const EsmBodyPart &bp : esm.bodyParts) {
            if (matches(bp, false) && !bp.modelPath.empty())
                return &bp;
        }
    }
    return nullptr;
}

bool ShapeMatchesFilter(const NifShape &shape, const std::string &filter)
{
    if (StartsWithCI(shape.name, filter) || StartsWithCI(shape.name, "tri " + filter))
        return true;
    for (const std::string &node : shape.nodePath) {
        if (StartsWithCI(node, filter))
            return true;
    }
    return false;
}

Vec3 AddVec(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 MulVec(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 DivVec(Vec3 a, float s) { return s != 0.0f ? Vec3{a.x / s, a.y / s, a.z / s} : Vec3{}; }
Vec3 NormalizeVec(Vec3 v)
{
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len <= 1.0e-8f)
        return {0.0f, 1.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

bool MergePartModel(GameWorld &world, const CharacterAnimSet &animSet, const std::vector<anim::Mat4> &bindWorld,
                    const std::string &modelPath, const std::string &attachBone, const std::string &filter,
                    CharacterModel &cm, std::unordered_set<std::string> &usedModels, std::string &error)
{
    size_t partIndex = 0;
    if (!LoadPartModelIndex(world, modelPath, partIndex, error))
        return false;
    const NifModel &part = world.partModels[partIndex];
    const int32_t attachBoneIdx = FindBoneIndexCI(animSet.skeleton, attachBone);
    if (attachBoneIdx < 0)
        return true; // bone absent from this skeleton kind (e.g. Tail on humanoids)
    const bool mirrorLeft = LowerAscii(attachBone).find("left") != std::string::npos;
    bool partHasSkinned = false;
    for (const NifShape &shape : part.shapes) {
        if (shape.skinIndex >= 0)
            partHasSkinned = true;
    }
    bool mergedAny = false;

    auto appendShape = [&](const NifShape &shape, bool skinned) {
        if (shape.firstVertex + shape.vertexCount > part.vertices.size())
            return;
        if (shape.firstIndex + shape.indexCount > part.indices.size())
            return;
        if (shape.indexCount == 0 || shape.indexCount % 3u != 0)
            return;
        // Part indices are global into part.vertices; validate before appending any vertices.
        for (uint32_t k = 0; k < shape.indexCount; ++k) {
            const uint32_t globalIndex = part.indices[shape.firstIndex + k];
            if (globalIndex < shape.firstVertex || globalIndex - shape.firstVertex >= shape.vertexCount)
                return;
        }
        const uint32_t baseVertex = static_cast<uint32_t>(cm.mesh.vertices.size());
        std::vector<anim::Mat4> vertexMatrices(shape.vertexCount);
        if (skinned) {
            const NifShapeSkin &skin = part.shapeSkins[static_cast<size_t>(shape.skinIndex)];
            for (uint32_t vi = 0; vi < shape.vertexCount; ++vi) {
                const NifVertex &src = part.vertices[shape.firstVertex + vi];
                const Vec3 rawP{src.px, src.py, src.pz};
                const Vec3 rawN{src.nx, src.ny, src.nz};
                anim::Mat4 combined{};
                for (float &entryM : combined.m)
                    entryM = 0.0f;
                std::array<uint32_t, 4> boneIdx = {0, 0, 0, 0};
                std::array<float, 4> boneW = {0.0f, 0.0f, 0.0f, 0.0f};
                float weightSum = 0.0f;
                if (vi < skin.boneIndices.size() && vi < skin.boneWeights.size()) {
                    for (int k = 0; k < 4; ++k) {
                        const float w = skin.boneWeights[vi][k];
                        if (!(w > 0.0f))
                            continue;
                        const uint32_t localBone = skin.boneIndices[vi][k];
                        if (localBone >= skin.bones.size())
                            continue;
                        const NifSkinBone &nb = skin.bones[localBone];
                        int32_t masterBone = attachBoneIdx;
                        if (nb.skeletonBone < part.skeleton.size()) {
                            const int32_t found = FindBoneIndexCI(animSet.skeleton, part.skeleton[nb.skeletonBone].name);
                            if (found >= 0)
                                masterBone = found;
                        }
                        const anim::Mat4 invBind = anim::Mat4::FromTRS(
                            nb.inverseBindTranslation, nb.inverseBindRotation,
                            {nb.inverseBindScale, nb.inverseBindScale, nb.inverseBindScale});
                        const anim::Mat4 m = bindWorld[static_cast<size_t>(masterBone)] * invBind;
                        for (size_t q = 0; q < 16; ++q)
                            combined.m[q] += m.m[q] * w;
                        int slot = -1;
                        for (int q = 0; q < 4; ++q) {
                            if (boneW[q] > 0.0f && boneIdx[q] == static_cast<uint32_t>(masterBone)) {
                                slot = q;
                                break;
                            }
                        }
                        if (slot < 0) {
                            for (int q = 0; q < 4; ++q) {
                                if (boneW[q] <= 0.0f) {
                                    slot = q;
                                    break;
                                }
                            }
                        }
                        if (slot >= 0) {
                            boneIdx[static_cast<size_t>(slot)] = static_cast<uint32_t>(masterBone);
                            boneW[static_cast<size_t>(slot)] += w;
                        }
                        weightSum += w;
                    }
                }
                if (weightSum <= 1.0e-8f) {
                    combined = bindWorld[static_cast<size_t>(attachBoneIdx)];
                    boneIdx = {static_cast<uint32_t>(attachBoneIdx), 0, 0, 0};
                    boneW = {1.0f, 0.0f, 0.0f, 0.0f};
                } else {
                    for (float &entryM : combined.m)
                        entryM /= weightSum;
                    for (float &w : boneW)
                        w /= weightSum;
                }
                vertexMatrices[vi] = combined;
                const Vec3 modelP = combined.TransformPoint(rawP);
                const Vec3 modelN = NormalizeVec(combined.TransformDirection(rawN));
                NifVertex v = src;
                v.px = modelP.x;
                v.py = modelP.y;
                v.pz = modelP.z;
                v.nx = modelN.x;
                v.ny = modelN.y;
                v.nz = modelN.z;
                cm.mesh.vertices.push_back(v);
                NifVertexSkin vs;
                vs.bone = boneIdx;
                vs.weight = boneW;
                cm.mesh.vertexSkin.push_back(vs);
            }
        } else {
            const anim::Mat4 m = bindWorld[static_cast<size_t>(attachBoneIdx)];
            for (uint32_t vi = 0; vi < shape.vertexCount; ++vi) {
                vertexMatrices[vi] = m;
                NifVertex v = part.vertices[shape.firstVertex + vi];
                Vec3 p{v.px, v.py, v.pz};
                Vec3 n{v.nx, v.ny, v.nz};
                if (mirrorLeft) {
                    p.x = -p.x;
                    n.x = -n.x;
                }
                const Vec3 mp = m.TransformPoint(p);
                const Vec3 mn = NormalizeVec(m.TransformDirection(n));
                v.px = mp.x;
                v.py = mp.y;
                v.pz = mp.z;
                v.nx = mn.x;
                v.ny = mn.y;
                v.nz = mn.z;
                cm.mesh.vertices.push_back(v);
                NifVertexSkin vs;
                vs.bone = {static_cast<uint32_t>(attachBoneIdx), 0, 0, 0};
                vs.weight = {1.0f, 0.0f, 0.0f, 0.0f};
                cm.mesh.vertexSkin.push_back(vs);
            }
        }
        std::vector<CharacterMorphTarget> mergedMorph;
        if (shape.morphIndex >= 0 && static_cast<size_t>(shape.morphIndex) < part.morphSets.size()) {
            const NifMorphSet &morphSet = part.morphSets[static_cast<size_t>(shape.morphIndex)];
            for (const NifMorphTarget &src : morphSet.targets) {
                if (src.vertices.size() < size_t(shape.vertexCount) * 3u)
                    continue;
                CharacterMorphTarget target;
                target.keys = src.keys;
                target.interpolation = src.interpolation;
                target.deltas.resize(size_t(shape.vertexCount) * 3u);
                const bool hasNormals = src.normals.size() >= size_t(shape.vertexCount) * 3u;
                if (hasNormals)
                    target.normalDeltas.resize(size_t(shape.vertexCount) * 3u);
                for (uint32_t vi = 0; vi < shape.vertexCount; ++vi) {
                    Vec3 d{src.vertices[size_t(vi) * 3u], src.vertices[size_t(vi) * 3u + 1u],
                           src.vertices[size_t(vi) * 3u + 2u]};
                    if (mirrorLeft)
                        d.x = -d.x;
                    d = vertexMatrices[vi].TransformDirection(d);
                    target.deltas[size_t(vi) * 3u] = d.x;
                    target.deltas[size_t(vi) * 3u + 1u] = d.y;
                    target.deltas[size_t(vi) * 3u + 2u] = d.z;
                    if (hasNormals) {
                        Vec3 nd{src.normals[size_t(vi) * 3u], src.normals[size_t(vi) * 3u + 1u],
                                src.normals[size_t(vi) * 3u + 2u]};
                        if (mirrorLeft)
                            nd.x = -nd.x;
                        nd = vertexMatrices[vi].TransformDirection(nd);
                        target.normalDeltas[size_t(vi) * 3u] = nd.x;
                        target.normalDeltas[size_t(vi) * 3u + 1u] = nd.y;
                        target.normalDeltas[size_t(vi) * 3u + 2u] = nd.z;
                    }
                }
                mergedMorph.push_back(std::move(target));
            }
        }
        NifShape outShape;
        outShape.name = shape.name;
        outShape.diffuseTexture = shape.diffuseTexture;
        outShape.normalTexture = shape.normalTexture;
        outShape.roughnessTexture = shape.roughnessTexture;
        outShape.metalnessTexture = shape.metalnessTexture;
        outShape.aoTexture = shape.aoTexture;
        outShape.emissiveTexture = shape.emissiveTexture;
        outShape.opacityTexture = shape.opacityTexture;
        outShape.envCubeTexture = shape.envCubeTexture;
        outShape.envMaskTexture = shape.envMaskTexture;
        outShape.envMapScale = shape.envMapScale;
        outShape.modelSpaceNormals = shape.modelSpaceNormals;
        outShape.hasBaseTint = shape.hasBaseTint;
        outShape.baseTintIsLerp = shape.baseTintIsLerp;
        outShape.baseTint[0] = shape.baseTint[0];
        outShape.baseTint[1] = shape.baseTint[1];
        outShape.baseTint[2] = shape.baseTint[2];
        outShape.baseTintWeight = shape.baseTintWeight;
        outShape.alphaBlend = shape.alphaBlend;
        outShape.alphaSrcBlend = shape.alphaSrcBlend;
        outShape.alphaDstBlend = shape.alphaDstBlend;
        outShape.twoSided = shape.twoSided;
        outShape.alphaTest = shape.alphaTest;
        outShape.alphaThreshold = shape.alphaThreshold;
        outShape.firstIndex = static_cast<uint32_t>(cm.mesh.indices.size());
        outShape.firstVertex = baseVertex;
        outShape.vertexCount = shape.vertexCount;
        outShape.nodePath = shape.nodePath;
        for (uint32_t k = 0; k + 2u < shape.indexCount; k += 3u) {
            const uint32_t i0 = baseVertex + (part.indices[shape.firstIndex + k] - shape.firstVertex);
            const uint32_t i1 = baseVertex + (part.indices[shape.firstIndex + k + 1u] - shape.firstVertex);
            const uint32_t i2 = baseVertex + (part.indices[shape.firstIndex + k + 2u] - shape.firstVertex);
            cm.mesh.indices.push_back(i0);
            if (mirrorLeft) {
                cm.mesh.indices.push_back(i2);
                cm.mesh.indices.push_back(i1);
            } else {
                cm.mesh.indices.push_back(i1);
                cm.mesh.indices.push_back(i2);
            }
        }
        outShape.indexCount = static_cast<uint32_t>(cm.mesh.indices.size()) - outShape.firstIndex;
        if (outShape.indexCount > 0) {
            if (!mergedMorph.empty()) {
                CharacterMorphSet morphOut;
                morphOut.firstVertex = baseVertex;
                morphOut.vertexCount = shape.vertexCount;
                morphOut.firstIndex = outShape.firstIndex;
                morphOut.indexCount = outShape.indexCount;
                morphOut.targets = std::move(mergedMorph);
                cm.morphSets.push_back(std::move(morphOut));
            }
            cm.mesh.shapes.push_back(std::move(outShape));
            mergedAny = true;
        }
    };

    for (const NifShape &shape : part.shapes) {
        if (shape.skinIndex < 0)
            continue;
        if (shape.skinIndex >= static_cast<int32_t>(part.shapeSkins.size()))
            continue;
        if (!ShapeMatchesFilter(shape, filter))
            continue;
        appendShape(shape, true);
    }
    if (!partHasSkinned) {
        for (const NifShape &shape : part.shapes)
            appendShape(shape, false);
    }
    if (mergedAny) {
        if (!part.morphSets.empty() && cm.textKeys.empty())
            cm.textKeys = part.textKeys;
        const std::string key = LowerAscii(NormalizeRel(modelPath));
        if (usedModels.insert(key).second)
            cm.partModels.push_back(modelPath);
    }
    return true;
}

// ---- Skyrim SE (TES4/TES5) NPC assembly ---------------------------------------

uint32_t HashFnv1a(const std::string &s)
{
    uint32_t hash = 2166136261u;
    for (unsigned char c : s) {
        hash ^= c;
        hash *= 16777619u;
    }
    return hash;
}

uint32_t NextListRng(uint32_t &state)
{
    state = state * 1664525u + 1013904223u;
    return state;
}

// Picks one entry from a TES5 LVLI/LVLN list (the entry itself may be a nested list).
const EsmObject *PickSkyrimListEntry(const EsmPlugin &esm, const EsmObject &list, int level, uint32_t &rng)
{
    if (!list.leveledList.present || list.leveledList.items.empty())
        return nullptr;
    const int pcLevel = std::max(1, level);
    const bool allLevels = (list.leveledList.flags & 0x1) != 0;
    std::vector<const EsmLevelItem *> candidates;
    if (allLevels) {
        for (const EsmLevelItem &item : list.leveledList.items) {
            if (item.level <= pcLevel)
                candidates.push_back(&item);
        }
        if (candidates.empty()) {
            for (const EsmLevelItem &item : list.leveledList.items)
                candidates.push_back(&item);
        }
    } else {
        int highest = -1;
        for (const EsmLevelItem &item : list.leveledList.items) {
            if (item.level <= pcLevel)
                highest = std::max(highest, item.level);
        }
        for (const EsmLevelItem &item : list.leveledList.items) {
            if (highest < 0 || (item.level <= pcLevel && item.level == highest))
                candidates.push_back(&item);
        }
    }
    if (candidates.empty())
        return nullptr;
    const EsmLevelItem *pick = candidates[NextListRng(rng) % candidates.size()];
    return esm.FindObject(pick->formId);
}

// Expands an outfit item list: LVLI 0x4 ("Use All") yields every entry, otherwise one is picked.
void ExpandSkyrimList(const EsmPlugin &esm, const EsmObject &obj, int level, uint32_t &rng, int depth,
                      std::vector<const EsmObject *> &out)
{
    if (depth > 8)
        return;
    if (obj.type != "LVLI" && obj.type != "LVLN") {
        out.push_back(&obj);
        return;
    }
    if (!obj.leveledList.present)
        return;
    if ((obj.leveledList.flags & 0x4) == 0) {
        const EsmObject *pick = PickSkyrimListEntry(esm, obj, level, rng);
        if (pick == nullptr)
            return;
        ExpandSkyrimList(esm, *pick, level, rng, depth + 1, out);
        return;
    }
    for (const EsmLevelItem &item : obj.leveledList.items) {
        const EsmObject *entry = esm.FindObject(item.formId);
        if (entry == nullptr)
            continue;
        if (entry->type == "LVLI" || entry->type == "LVLN")
            ExpandSkyrimList(esm, *entry, level, rng, depth + 1, out);
        else
            out.push_back(entry);
    }
}

// Resolves an NPC_ template that may be an LVLN chain down to a concrete actor base.
const EsmObject *ResolveSkyrimTemplateActor(const EsmPlugin &esm, uint32_t formId, int level, uint32_t &rng)
{
    const EsmObject *obj = esm.FindObject(formId);
    for (int depth = 0; depth < 8 && obj != nullptr; ++depth) {
        if (obj->type != "LVLI" && obj->type != "LVLN")
            return obj;
        obj = PickSkyrimListEntry(esm, *obj, level, rng);
    }
    return nullptr;
}

bool SkyrimArmatureAppliesToRace(const EsmSkyrimArmature &arma, uint32_t raceFormId, bool isStarfield = false)
{
    constexpr uint32_t kDefaultRace = 0x00000019u;
    constexpr uint32_t kStarfieldHumanRace = 0x0000347Du;
    if (arma.raceFormId == raceFormId)
        return true;
    for (uint32_t allowed : arma.raceFormIds) {
        if (allowed == raceFormId)
            return true;
    }
    if (isStarfield && arma.raceFormId == kStarfieldHumanRace)
        return true;
    return arma.raceFormId == kDefaultRace && arma.raceFormIds.empty();
}

std::string SkyrimArmatureModel(const EsmSkyrimArmature &arma, bool female)
{
    if (female && !arma.femaleModel.empty())
        return arma.femaleModel;
    if (!arma.maleModel.empty())
        return arma.maleModel;
    return arma.femaleModel;
}

bool IsHairLikeShape(const NifShape &shape)
{
    const std::string name = LowerAscii(shape.name);
    const std::string tex = LowerAscii(shape.diffuseTexture);
    auto has = [](const std::string &value, const char *needle) { return value.find(needle) != std::string::npos; };
    return has(name, "hair") || has(name, "brow") || has(name, "beard") || has(name, "lash") ||
           has(tex, "hair") || has(tex, "brow") || has(tex, "beard") || has(tex, "lash");
}

// Converts a NIF Z-up BSSkin::BoneData transform (row-major R, scale S, translation T)
// into engine Y-up column-major anim::Mat4 via exact similarity transform C * M_zup * C^T,
// where C maps (x, y, z) -> (x, z, -y).
anim::Mat4 BoneDataToEngineMat4(const NifBoneTransform &bt)
{
    const float s = bt.scale;
    const float r00 = bt.rotation[0] * s, r01 = bt.rotation[1] * s, r02 = bt.rotation[2] * s;
    const float r10 = bt.rotation[3] * s, r11 = bt.rotation[4] * s, r12 = bt.rotation[5] * s;
    const float r20 = bt.rotation[6] * s, r21 = bt.rotation[7] * s, r22 = bt.rotation[8] * s;
    anim::Mat4 out = anim::Mat4::Identity();
    // Column 0
    out.m[0] = r00;
    out.m[1] = r20;
    out.m[2] = -r10;
    // Column 1
    out.m[4] = r02;
    out.m[5] = r22;
    out.m[6] = -r12;
    // Column 2
    out.m[8] = -r01;
    out.m[9] = -r21;
    out.m[10] = r11;
    // Translation (x, z, -y)
    out.m[12] = bt.translation.x;
    out.m[13] = bt.translation.z;
    out.m[14] = -bt.translation.y;
    return out;
}

void AppendSkyrimShape(CharacterModel &cm, const NifModel &part, const NifShape &shape,
                       const anim::Skeleton &skeleton, const std::unordered_set<uint16_t> &hiddenBodyParts,
                       const std::string &textureOverride, const float *tintRgb = nullptr,
                       const std::vector<anim::Mat4> *skeletonBindWorld = nullptr)
{
    if (shape.indexCount == 0 || shape.indexCount % 3u != 0 || shape.vertexCount == 0)
        return;
    if (shape.firstVertex + shape.vertexCount > part.vertices.size())
        return;
    if (shape.firstIndex + shape.indexCount > part.indices.size())
        return;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    if (shape.dismemberParts.empty()) {
        ranges.push_back({0, shape.indexCount});
    } else {
        for (const NifShapePart &dismember : shape.dismemberParts) {
            if (hiddenBodyParts.count(dismember.bodyPart) != 0)
                continue;
            if (dismember.firstIndex < shape.firstIndex)
                continue;
            const uint32_t offset = dismember.firstIndex - shape.firstIndex;
            if (offset + dismember.indexCount > shape.indexCount)
                continue;
            if (dismember.indexCount > 0)
                ranges.push_back({offset, dismember.indexCount});
        }
    }
    if (ranges.empty())
        return;
    const uint32_t baseVertex = static_cast<uint32_t>(cm.mesh.vertices.size());
    const NifShapeSkin *shapeSkin = nullptr;
    if (shape.skinIndex >= 0 && static_cast<size_t>(shape.skinIndex) < part.shapeSkins.size())
        shapeSkin = &part.shapeSkins[static_cast<size_t>(shape.skinIndex)];
    int32_t rootBone = FindBoneIndexCI(skeleton, "NPC Root [Root]");
    if (rootBone < 0)
        rootBone = 0;
    // Systemic fallback bone for vertices weighted to missing physics/strand/twist bones:
    // find the most common valid skeleton bone referenced by this shape (e.g. C_Head for hair,
    // instead of snapping unmatched hair/cloth vertices straight down to rootBone at y=0).
    int32_t shapeFallbackBone = rootBone;
    if (shapeSkin != nullptr) {
        std::unordered_map<int32_t, uint32_t> boneCounts;
        for (uint32_t vi = 0; vi < shape.vertexCount && vi < shapeSkin->boneIndices.size(); ++vi) {
            for (int k = 0; k < 4; ++k) {
                const float w = (vi < shapeSkin->boneWeights.size()) ? shapeSkin->boneWeights[vi][static_cast<size_t>(k)] : 0.0f;
                if (!(w > 0.0f) || !std::isfinite(w))
                    continue;
                const uint32_t lb = shapeSkin->boneIndices[vi][static_cast<size_t>(k)];
                std::string bn;
                if (lb < shapeSkin->boneNames.size())
                    bn = shapeSkin->boneNames[lb];
                else if (lb < shapeSkin->bones.size()) {
                    const uint32_t sb = shapeSkin->bones[lb].skeletonBone;
                    if (sb < part.skeleton.size())
                        bn = part.skeleton[sb].name;
                }
                if (bn.empty())
                    continue;
                const int32_t bi = FindBoneIndexCI(skeleton, bn);
                if (bi >= 0)
                    boneCounts[bi] += 1u;
            }
        }
        uint32_t bestCount = 0;
        for (const auto &entry : boneCounts) {
            if (entry.second > bestCount) {
                bestCount = entry.second;
                shapeFallbackBone = entry.first;
            }
        }
    }
    // Exact BSSkin::Instance / BSSkin::BoneData bind-pose alignment:
    // world[b] * invBind_skel[b] * (bindWorld_skel[b] * BoneData[b]) == world[b] * BoneData[b].
    // Handles both head-local attachments (BoneData = Identity -> lands at C_Head) and
    // Starfield body/outfit meshes (lifts feet from -1.63m to 0.00m without minY heuristics).
    std::vector<anim::Mat4> alignMats;
    std::vector<uint8_t> hasAlign;
    bool useBoneDataAlign = false;
    if (skeletonBindWorld != nullptr && shape.skinInfoIndex >= 0 &&
        static_cast<size_t>(shape.skinInfoIndex) < part.skinInfos.size()) {
        const NifSkinInfo &skinInfo = part.skinInfos[static_cast<size_t>(shape.skinInfoIndex)];
        if (skinInfo.hasSkinData && !skinInfo.boneData.empty()) {
            const size_t nBones = skinInfo.boneData.size();
            alignMats.assign(nBones, anim::Mat4::Identity());
            hasAlign.assign(nBones, 0u);
            for (size_t lb = 0; lb < nBones; ++lb) {
                std::string boneName;
                if (shapeSkin != nullptr && lb < shapeSkin->boneNames.size() && !shapeSkin->boneNames[lb].empty())
                    boneName = shapeSkin->boneNames[lb];
                else if (lb < skinInfo.boneNames.size())
                    boneName = skinInfo.boneNames[lb];
                if (boneName.empty())
                    continue;
                const int32_t sb = FindBoneIndexCI(skeleton, boneName);
                if (sb >= 0 && static_cast<size_t>(sb) < skeletonBindWorld->size()) {
                    alignMats[lb] = (*skeletonBindWorld)[static_cast<size_t>(sb)] *
                                    BoneDataToEngineMat4(skinInfo.boneData[lb]);
                    hasAlign[lb] = 1u;
                    useBoneDataAlign = true;
                }
            }
        }
    }
    for (uint32_t vi = 0; vi < shape.vertexCount; ++vi) {
        NifVertex outVert = part.vertices[shape.firstVertex + vi];
        if (tintRgb != nullptr) {
            outVert.r *= tintRgb[0];
            outVert.g *= tintRgb[1];
            outVert.b *= tintRgb[2];
        }
        NifVertexSkin vs;
        vs.bone = {0, 0, 0, 0};
        vs.weight = {0.0f, 0.0f, 0.0f, 0.0f};
        float totalWeight = 0.0f;
        Vec3 alignedPos{};
        Vec3 alignedNrm{};
        Vec3 alignedTan{};
        float alignedWeight = 0.0f;
        if (shapeSkin != nullptr && vi < shapeSkin->boneIndices.size() && vi < shapeSkin->boneWeights.size()) {
            for (int k = 0; k < 4; ++k) {
                const float w = shapeSkin->boneWeights[vi][static_cast<size_t>(k)];
                if (!(w > 0.0f) || !std::isfinite(w))
                    continue;
                const uint32_t localBone = shapeSkin->boneIndices[vi][static_cast<size_t>(k)];
                if (useBoneDataAlign && localBone < alignMats.size() && hasAlign[localBone] != 0u) {
                    const Vec3 tp = alignMats[localBone].TransformPoint({outVert.px, outVert.py, outVert.pz});
                    const Vec3 tn = alignMats[localBone].TransformDirection({outVert.nx, outVert.ny, outVert.nz});
                    alignedPos.x += tp.x * w;
                    alignedPos.y += tp.y * w;
                    alignedPos.z += tp.z * w;
                    alignedNrm.x += tn.x * w;
                    alignedNrm.y += tn.y * w;
                    alignedNrm.z += tn.z * w;
                    if (outVert.tw != 0.0f) {
                        const Vec3 tt = alignMats[localBone].TransformDirection({outVert.tx, outVert.ty, outVert.tz});
                        alignedTan.x += tt.x * w;
                        alignedTan.y += tt.y * w;
                        alignedTan.z += tt.z * w;
                    }
                    alignedWeight += w;
                }
                std::string boneName;
                if (localBone < shapeSkin->boneNames.size()) {
                    boneName = shapeSkin->boneNames[localBone];
                } else if (localBone < shapeSkin->bones.size()) {
                    const uint32_t sb = shapeSkin->bones[localBone].skeletonBone;
                    if (sb < part.skeleton.size())
                        boneName = part.skeleton[sb].name;
                }
                if (boneName.empty())
                    continue;
                int32_t boneIndex = FindBoneIndexCI(skeleton, boneName);
                if (boneIndex < 0) {
                    const auto aliasIt = cm.boneAliases.find(LowerAscii(boneName));
                    if (aliasIt != cm.boneAliases.end())
                        boneIndex = aliasIt->second;
                }
                if (boneIndex < 0)
                    continue;
                int slot = -1;
                for (int q = 0; q < 4; ++q) {
                    if (vs.weight[static_cast<size_t>(q)] > 0.0f &&
                        vs.bone[static_cast<size_t>(q)] == static_cast<uint32_t>(boneIndex)) {
                        slot = q;
                        break;
                    }
                }
                if (slot < 0) {
                    for (int q = 0; q < 4; ++q) {
                        if (vs.weight[static_cast<size_t>(q)] <= 0.0f) {
                            slot = q;
                            break;
                        }
                    }
                }
                if (slot >= 0) {
                    vs.bone[static_cast<size_t>(slot)] = static_cast<uint32_t>(boneIndex);
                    vs.weight[static_cast<size_t>(slot)] += w;
                    totalWeight += w;
                }
            }
        }
        if (alignedWeight > 1.0e-6f) {
            outVert.px = alignedPos.x / alignedWeight;
            outVert.py = alignedPos.y / alignedWeight;
            outVert.pz = alignedPos.z / alignedWeight;
            const float nlen = std::sqrt(alignedNrm.x * alignedNrm.x + alignedNrm.y * alignedNrm.y +
                                         alignedNrm.z * alignedNrm.z);
            if (nlen > 1.0e-6f) {
                outVert.nx = alignedNrm.x / nlen;
                outVert.ny = alignedNrm.y / nlen;
                outVert.nz = alignedNrm.z / nlen;
            }
            if (outVert.tw != 0.0f) {
                const float tlen = std::sqrt(alignedTan.x * alignedTan.x + alignedTan.y * alignedTan.y +
                                             alignedTan.z * alignedTan.z);
                if (tlen > 1.0e-6f) {
                    outVert.tx = alignedTan.x / tlen;
                    outVert.ty = alignedTan.y / tlen;
                    outVert.tz = alignedTan.z / tlen;
                }
            }
        } else if (useBoneDataAlign) {
            // Single-bone attachment or vertex with zero explicit bone weights: transform by bone 0 if valid.
            for (size_t lb = 0; lb < alignMats.size(); ++lb) {
                if (hasAlign[lb] != 0u) {
                    const Vec3 tp = alignMats[lb].TransformPoint({outVert.px, outVert.py, outVert.pz});
                    const Vec3 tn = alignMats[lb].TransformDirection({outVert.nx, outVert.ny, outVert.nz});
                    outVert.px = tp.x;
                    outVert.py = tp.y;
                    outVert.pz = tp.z;
                    const float nlen = std::sqrt(tn.x * tn.x + tn.y * tn.y + tn.z * tn.z);
                    if (nlen > 1.0e-6f) {
                        outVert.nx = tn.x / nlen;
                        outVert.ny = tn.y / nlen;
                        outVert.nz = tn.z / nlen;
                    }
                    if (outVert.tw != 0.0f) {
                        const Vec3 tt = alignMats[lb].TransformDirection({outVert.tx, outVert.ty, outVert.tz});
                        const float tlen = std::sqrt(tt.x * tt.x + tt.y * tt.y + tt.z * tt.z);
                        if (tlen > 1.0e-6f) {
                            outVert.tx = tt.x / tlen;
                            outVert.ty = tt.y / tlen;
                            outVert.tz = tt.z / tlen;
                        }
                    }
                    break;
                }
            }
        }
        cm.mesh.vertices.push_back(outVert);
        if (totalWeight > 1.0e-8f) {
            for (float &w : vs.weight)
                w /= totalWeight;
        } else {
            vs.bone = {static_cast<uint32_t>(shapeFallbackBone), 0, 0, 0};
            vs.weight = {1.0f, 0.0f, 0.0f, 0.0f};
        }
        cm.mesh.vertexSkin.push_back(vs);
    }
    NifShape outShape;
    outShape.name = shape.name;
    outShape.diffuseTexture = textureOverride.empty() ? shape.diffuseTexture : textureOverride;
    outShape.normalTexture = shape.normalTexture;
    outShape.roughnessTexture = shape.roughnessTexture;
    outShape.metalnessTexture = shape.metalnessTexture;
    outShape.aoTexture = shape.aoTexture;
    outShape.emissiveTexture = shape.emissiveTexture;
    outShape.opacityTexture = shape.opacityTexture;
    outShape.envCubeTexture = shape.envCubeTexture;
    outShape.envMaskTexture = shape.envMaskTexture;
    outShape.envMapScale = shape.envMapScale;
    outShape.modelSpaceNormals = shape.modelSpaceNormals;
    outShape.hasBaseTint = shape.hasBaseTint;
    outShape.baseTintIsLerp = shape.baseTintIsLerp;
    outShape.baseTint[0] = shape.baseTint[0];
    outShape.baseTint[1] = shape.baseTint[1];
    outShape.baseTint[2] = shape.baseTint[2];
    outShape.baseTintWeight = shape.baseTintWeight;
    outShape.alphaBlend = shape.alphaBlend;
    outShape.alphaSrcBlend = shape.alphaSrcBlend;
    outShape.alphaDstBlend = shape.alphaDstBlend;
    outShape.twoSided = shape.twoSided;
    outShape.alphaTest = shape.alphaTest;
    outShape.alphaThreshold = shape.alphaThreshold;
    outShape.firstVertex = baseVertex;
    outShape.vertexCount = shape.vertexCount;
    outShape.firstIndex = static_cast<uint32_t>(cm.mesh.indices.size());
    for (const auto &range : ranges) {
        for (uint32_t k = 0; k < range.second; ++k) {
            const uint32_t index = part.indices[shape.firstIndex + range.first + k];
            if (index < shape.firstVertex || index - shape.firstVertex >= shape.vertexCount)
                continue;
            cm.mesh.indices.push_back(baseVertex + (index - shape.firstVertex));
        }
    }
    outShape.indexCount = static_cast<uint32_t>(cm.mesh.indices.size()) - outShape.firstIndex;
    if (outShape.indexCount == 0) {
        cm.mesh.vertices.resize(baseVertex);
        cm.mesh.vertexSkin.resize(baseVertex);
        cm.mesh.indices.resize(outShape.firstIndex);
        return;
    }
    cm.mesh.shapes.push_back(std::move(outShape));
}

void CollectSkyrimDismemberParts(const NifModel &part, std::unordered_set<uint16_t> &out)
{
    for (const NifShape &shape : part.shapes) {
        for (const NifShapePart &dismember : shape.dismemberParts) {
            if (dismember.bodyPart != 0)
                out.insert(dismember.bodyPart);
        }
    }
}

int32_t FindFirstSkyrimBone(const anim::Skeleton &skeleton, const std::vector<std::string> &candidateBones)
{
    for (const std::string &name : candidateBones) {
        const int32_t index = FindBoneIndexCI(skeleton, name);
        if (index >= 0)
            return index;
    }
    return -1;
}

// Attaches a static Skyrim weapon/shield NIF (authored around origin) to a hand/attachment bone
// in bind-model space, weighted 100% to that bone.
bool AppendSkyrimAttachmentModel(CharacterModel &cm, const NifModel &part, const anim::Skeleton &skeleton,
                                 const std::vector<anim::Mat4> &bindWorld,
                                 const std::vector<std::string> &candidateBones,
                                 const std::string &preferredTexture,
                                 const std::vector<EsmSkyrimAltTexture> *altTextures, const EsmPlugin *esm,
                                 const std::string &baseTexture)
{
    const int32_t boneIndex = FindFirstSkyrimBone(skeleton, candidateBones);
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= bindWorld.size())
        return false;
    const anim::Mat4 &boneMatrix = bindWorld[static_cast<size_t>(boneIndex)];
    const std::unordered_set<uint16_t> noHidden;
    bool appended = false;
    for (const NifShape &shape : part.shapes) {
        if (shape.indexCount == 0 || shape.indexCount % 3u != 0 || shape.vertexCount == 0)
            continue;
        if (shape.firstVertex + shape.vertexCount > part.vertices.size())
            continue;
        if (shape.firstIndex + shape.indexCount > part.indices.size())
            continue;
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        if (shape.dismemberParts.empty()) {
            ranges.push_back({0, shape.indexCount});
        } else {
            for (const NifShapePart &dismember : shape.dismemberParts) {
                if (noHidden.count(dismember.bodyPart) != 0)
                    continue;
                if (dismember.firstIndex < shape.firstIndex)
                    continue;
                const uint32_t offset = dismember.firstIndex - shape.firstIndex;
                if (offset + dismember.indexCount > shape.indexCount)
                    continue;
                if (dismember.indexCount > 0)
                    ranges.push_back({offset, dismember.indexCount});
            }
        }
        if (ranges.empty())
            continue;
        std::string texture = preferredTexture;
        if (texture.empty() && altTextures != nullptr && esm != nullptr) {
            const std::string wanted = LowerAscii(shape.name);
            for (const EsmSkyrimAltTexture &alt : *altTextures) {
                if (LowerAscii(alt.shapeName) != wanted)
                    continue;
                const auto texIt = esm->textureSetPaths.find(alt.textureSetFormId);
                if (texIt != esm->textureSetPaths.end() && !texIt->second.empty()) {
                    texture = texIt->second;
                    break;
                }
            }
        }
        if (texture.empty())
            texture = baseTexture.empty() ? shape.diffuseTexture : baseTexture;
        const uint32_t baseVertex = static_cast<uint32_t>(cm.mesh.vertices.size());
        for (uint32_t vi = 0; vi < shape.vertexCount; ++vi) {
            const NifVertex &src = part.vertices[shape.firstVertex + vi];
            const Vec3 p = boneMatrix.TransformPoint({src.px, src.py, src.pz});
            Vec3 n = boneMatrix.TransformDirection({src.nx, src.ny, src.nz});
            const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
            if (len > 1.0e-8f) {
                n.x /= len;
                n.y /= len;
                n.z /= len;
            } else {
                n = {0.0f, 1.0f, 0.0f};
            }
            NifVertex v = src;
            v.px = p.x;
            v.py = p.y;
            v.pz = p.z;
            v.nx = n.x;
            v.ny = n.y;
            v.nz = n.z;
            cm.mesh.vertices.push_back(v);
            NifVertexSkin vs;
            vs.bone = {static_cast<uint32_t>(boneIndex), 0, 0, 0};
            vs.weight = {1.0f, 0.0f, 0.0f, 0.0f};
            cm.mesh.vertexSkin.push_back(vs);
        }
        NifShape outShape;
        outShape.name = shape.name;
        outShape.diffuseTexture = texture;
        outShape.normalTexture = shape.normalTexture;
        outShape.roughnessTexture = shape.roughnessTexture;
        outShape.metalnessTexture = shape.metalnessTexture;
        outShape.aoTexture = shape.aoTexture;
        outShape.emissiveTexture = shape.emissiveTexture;
        outShape.opacityTexture = shape.opacityTexture;
        outShape.envCubeTexture = shape.envCubeTexture;
        outShape.envMaskTexture = shape.envMaskTexture;
        outShape.envMapScale = shape.envMapScale;
        outShape.modelSpaceNormals = shape.modelSpaceNormals;
        outShape.hasBaseTint = shape.hasBaseTint;
        outShape.baseTintIsLerp = shape.baseTintIsLerp;
        outShape.baseTint[0] = shape.baseTint[0];
        outShape.baseTint[1] = shape.baseTint[1];
        outShape.baseTint[2] = shape.baseTint[2];
        outShape.baseTintWeight = shape.baseTintWeight;
        outShape.alphaBlend = shape.alphaBlend;
        outShape.alphaSrcBlend = shape.alphaSrcBlend;
        outShape.alphaDstBlend = shape.alphaDstBlend;
        outShape.twoSided = shape.twoSided;
        outShape.alphaTest = shape.alphaTest;
        outShape.alphaThreshold = shape.alphaThreshold;
        outShape.firstVertex = baseVertex;
        outShape.vertexCount = shape.vertexCount;
        outShape.firstIndex = static_cast<uint32_t>(cm.mesh.indices.size());
        for (const auto &range : ranges) {
            for (uint32_t k = 0; k < range.second; ++k) {
                const uint32_t index = part.indices[shape.firstIndex + range.first + k];
                if (index < shape.firstVertex || index - shape.firstVertex >= shape.vertexCount)
                    continue;
                cm.mesh.indices.push_back(baseVertex + (index - shape.firstVertex));
            }
        }
        outShape.indexCount = static_cast<uint32_t>(cm.mesh.indices.size()) - outShape.firstIndex;
        if (outShape.indexCount == 0) {
            cm.mesh.vertices.resize(baseVertex);
            cm.mesh.vertexSkin.resize(baseVertex);
            cm.mesh.indices.resize(outShape.firstIndex);
            continue;
        }
        cm.mesh.shapes.push_back(std::move(outShape));
        appended = true;
    }
    return appended;
}

long long EnsureSkyrimCharacterModel(GameWorld &world, const EsmObject &npcBase, std::string *error)
{
    const EsmPlugin &esm = world.esm;
    uint32_t rng = HashFnv1a(LowerAscii(npcBase.editorId)) | 1u;
    // Resolve template traits (ACBS template flags bit 0), through LVLN actor templates when needed.
    const EsmObject *traits = &npcBase;
    for (int depth = 0; depth < 8; ++depth) {
        if (!traits->skyrimNpc.present || (traits->skyrimNpc.templateFlags & 0x1u) == 0 ||
            traits->skyrimNpc.templateFormId == 0)
            break;
        const EsmObject *next = ResolveSkyrimTemplateActor(esm, traits->skyrimNpc.templateFormId,
                                                           world.playerLevel, rng);
        if (next == nullptr || next->type != "NPC_")
            break;
        traits = next;
    }
    if (traits == nullptr || !traits->skyrimNpc.present) {
        if (error != nullptr)
            *error = "missing Skyrim NPC appearance data";
        return -1;
    }
    const EsmSkyrimNpc &npc = traits->skyrimNpc;
    const bool female = npc.female;
    const EsmObject *raceObj = esm.FindObject(npc.raceFormId);
    if (raceObj == nullptr || raceObj->type != "RACE" || !raceObj->skyrimRace.present) {
        if (error != nullptr)
            *error = "missing Skyrim race for NPC '" + npcBase.editorId + "'";
        return -1;
    }
    const uint32_t raceFormId = raceObj->formId;
    const EsmSkyrimRace &race = raceObj->skyrimRace;
    const std::string skeletonPath =
        female && !race.femaleSkeleton.empty() ? race.femaleSkeleton : race.maleSkeleton;
    if (skeletonPath.empty()) {
        if (error != nullptr)
            *error = "race '" + raceObj->editorId + "' has no skeleton";
        return -1;
    }
    const std::string skeletonKind = "skyrim:" + LowerAscii(NormalizeRel(skeletonPath));
    const CharacterAnimSet *animSet = EnsureCharacterAnimSet(world, skeletonKind);
    if (animSet == nullptr || animSet->skeleton.bones.empty()) {
        if (error != nullptr)
            *error = "cannot load Skyrim skeleton '" + skeletonPath + "'";
        return -1;
    }

    // Collect equipped armor addons: default outfit first (checking template Inventory chain
    // if traits didn't carry an outfit), else worn inventory armor as a fallback.
    std::vector<const EsmObject *> armos;
    uint32_t outfitFormId = npc.outfitFormId != 0 ? npc.outfitFormId : npcBase.skyrimNpc.outfitFormId;
    if (outfitFormId == 0) {
        const EsmObject *invSrc = &npcBase;
        for (int depth = 0; depth < 8 && invSrc != nullptr; ++depth) {
            if (!invSrc->skyrimNpc.present)
                break;
            if (invSrc->skyrimNpc.outfitFormId != 0) {
                outfitFormId = invSrc->skyrimNpc.outfitFormId;
                break;
            }
            if (invSrc->skyrimNpc.templateFormId == 0)
                break;
            const EsmObject *next = ResolveSkyrimTemplateActor(esm, invSrc->skyrimNpc.templateFormId,
                                                               world.playerLevel, rng);
            if (next == nullptr || next->type != "NPC_" || next == invSrc)
                break;
            invSrc = next;
        }
    }
    if (outfitFormId != 0) {
        const EsmObject *outfit = esm.FindObject(outfitFormId);
        if (outfit != nullptr && outfit->type == "OTFT") {
            for (uint32_t itemFormId : outfit->skyrimItems) {
                const EsmObject *item = esm.FindObject(itemFormId);
                if (item != nullptr)
                    ExpandSkyrimList(esm, *item, world.playerLevel, rng, 0, armos);
            }
        }
    }
    if (armos.empty()) {
        for (const auto &entry : npc.items) {
            if (entry.second <= 0)
                continue;
            const EsmObject *item = esm.FindObject(entry.first);
            if (item != nullptr)
                ExpandSkyrimList(esm, *item, world.playerLevel, rng, 0, armos);
        }
    }
    // Equipped weapons/shields: outfit entries plus NPC inventory (guards keep blades in CNTO).
    std::vector<const EsmObject *> equipCandidates = armos;
    for (const auto &entry : npc.items) {
        if (entry.second <= 0)
            continue;
        const EsmObject *item = esm.FindObject(entry.first);
        if (item != nullptr)
            ExpandSkyrimList(esm, *item, world.playerLevel, rng, 0, equipCandidates);
    }
    const EsmObject *weaponObj = nullptr;
    const EsmObject *shieldObj = nullptr;
    for (const EsmObject *item : equipCandidates) {
        if (item == nullptr)
            continue;
        if (weaponObj == nullptr && item->type == "WEAP" && !item->modelPath.empty())
            weaponObj = item;
        if (shieldObj == nullptr && item->type == "ARMO" && item->skyrimArmor.present &&
            (item->skyrimArmor.slotMask & (1u << 9)) != 0)
            shieldObj = item;
    }
    bool hasHairTint = false;
    float hairTint[3] = {1.0f, 1.0f, 1.0f};
    if (npc.hairColorFormId != 0) {
        const EsmObject *colorObj = esm.FindObject(npc.hairColorFormId);
        if (colorObj != nullptr && colorObj->type == "CLFM" && colorObj->skyrimColor.present) {
            hairTint[0] = static_cast<float>(colorObj->skyrimColor.red) / 255.0f;
            hairTint[1] = static_cast<float>(colorObj->skyrimColor.green) / 255.0f;
            hairTint[2] = static_cast<float>(colorObj->skyrimColor.blue) / 255.0f;
            hasHairTint = true;
        }
    }

    struct SkyrimPart {
        size_t partIndex = 0;
        std::string modelPath;
        std::string textureOverride;
        std::string baseTexture;
        std::vector<EsmSkyrimAltTexture> altTextures;
        uint64_t slotMask = 0;
    };
    std::vector<SkyrimPart> armorParts;
    std::unordered_set<uint32_t> usedArmatures;
    std::vector<std::string> usedModelPaths;
    std::string failure;

    auto collectArmor = [&](const std::vector<const EsmObject *> &armorObjects, std::vector<SkyrimPart> &out) {
        for (const EsmObject *armorObj : armorObjects) {
            if (armorObj == nullptr || armorObj->type != "ARMO" || !armorObj->skyrimArmor.present)
                continue;
            if ((armorObj->skyrimArmor.slotMask & (1u << 9)) != 0)
                continue; // shield: attached to SHIELD bone below instead of merged as body armor
            for (uint32_t armaFormId : armorObj->skyrimArmor.armatures) {
                const EsmObject *armaObj = esm.FindObject(armaFormId);
                if (armaObj == nullptr || armaObj->type != "ARMA" || !armaObj->skyrimArmature.present)
                    continue;
                if (!SkyrimArmatureAppliesToRace(armaObj->skyrimArmature, raceFormId,
                                                 world.esm.format == EsmPlugin::Starfield))
                    continue;
                const std::string modelPath = SkyrimArmatureModel(armaObj->skyrimArmature, female);
                if (modelPath.empty())
                    continue;
                if (!usedArmatures.insert(armaFormId).second)
                    continue;
                size_t partIndex = 0;
                if (!LoadPartModelIndex(world, modelPath, partIndex, failure)) {
                    if (world.esm.format == EsmPlugin::Starfield)
                        continue;
                    out.clear();
                    return false;
                }
                SkyrimPart part;
                part.partIndex = partIndex;
                part.modelPath = modelPath;
                const EsmSkyrimArmature &armature = armaObj->skyrimArmature;
                part.slotMask = (armature.slotMask != 0) ? armature.slotMask : armorObj->skyrimArmor.slotMask;
                part.altTextures = female ? armature.femaleAltTextures : armature.maleAltTextures;
                const uint32_t baseTexId = female ? armature.femaleBaseTexture : armature.maleBaseTexture;
                if (baseTexId != 0) {
                    const auto texIt = esm.textureSetPaths.find(baseTexId);
                    if (texIt != esm.textureSetPaths.end())
                        part.baseTexture = texIt->second;
                }
                out.push_back(std::move(part));
                usedModelPaths.push_back(modelPath);
            }
        }
        return true;
    };

    auto armorShapeTexture = [&](const SkyrimPart &part, const NifShape &shape) {
        if (!part.textureOverride.empty())
            return part.textureOverride;
        const std::string wanted = LowerAscii(shape.name);
        for (const EsmSkyrimAltTexture &alt : part.altTextures) {
            if (LowerAscii(alt.shapeName) != wanted)
                continue;
            const auto texIt = esm.textureSetPaths.find(alt.textureSetFormId);
            if (texIt != esm.textureSetPaths.end() && !texIt->second.empty())
                return texIt->second;
        }
        return part.baseTexture;
    };

    // Race skin (SkinNaked ARMO) supplies the base body, hands and feet.
    std::vector<const EsmObject *> skinArmos;
    const EsmObject *skinArmor = esm.FindObject(race.skinArmorFormId);
    if (skinArmor != nullptr && skinArmor->type == "ARMO")
        skinArmos.push_back(skinArmor);
    std::vector<SkyrimPart> baseSkinParts;
    if (!collectArmor(skinArmos, baseSkinParts)) {
        if (error != nullptr)
            *error = failure;
        return -1;
    }
    if (!collectArmor(armos, armorParts)) {
        if (error != nullptr)
            *error = failure;
        return -1;
    }
    if (baseSkinParts.empty() && armorParts.empty() && world.esm.format == EsmPlugin::Starfield) {
        const char *bodyRel = female ? "meshes/actors/human/mesh/naked_body/naked_f.nif"
                                     : "meshes/actors/human/mesh/naked_body/naked_m.nif";
        const char *headRel = female ? "meshes/actors/human/characterassets/female/femalehead.nif"
                                     : "meshes/actors/human/characterassets/male/malehead.nif";
        for (const char *rel : {bodyRel, headRel}) {
            size_t partIndex = 0;
            std::string sfErr;
            if (LoadPartModelIndex(world, rel, partIndex, sfErr) && partIndex < world.partModels.size()) {
                SkyrimPart part;
                part.partIndex = partIndex;
                part.modelPath = rel;
                part.slotMask = (rel == bodyRel) ? 0x08ull : 0x0ull;
                baseSkinParts.push_back(std::move(part));
                usedModelPaths.push_back(rel);
            }
        }
    }
    if (baseSkinParts.empty() && armorParts.empty()) {
        if (error != nullptr)
            *error = "no Skyrim body or armor models for NPC '" + npcBase.editorId + "'";
        return -1;
    }

    // Head parts: single-slot types override race defaults; type 0 (misc/extra like lashes/scars)
    // accumulates without overwriting, and HNAM child HDPT references are expanded.
    std::map<uint32_t, uint32_t> typedHeadParts;
    std::vector<uint32_t> extraHeadParts;
    std::unordered_set<uint32_t> seenHeadParts;
    auto registerHeadPart = [&](uint32_t formId) {
        const EsmObject *hp = esm.FindObject(formId);
        if (hp == nullptr || hp->type != "HDPT" || !hp->skyrimHeadPart.present)
            return;
        if (hp->skyrimHeadPart.partType == 0u) {
            if (seenHeadParts.insert(formId).second)
                extraHeadParts.push_back(formId);
        } else {
            typedHeadParts[hp->skyrimHeadPart.partType] = formId;
        }
    };
    const std::vector<uint32_t> &defaultHeadParts = female ? race.femaleHeadParts : race.maleHeadParts;
    for (uint32_t formId : defaultHeadParts)
        registerHeadPart(formId);
    for (uint32_t formId : npc.headParts)
        registerHeadPart(formId);

    std::vector<std::pair<uint32_t, uint32_t>> headPartEntries;
    std::unordered_set<uint32_t> emittedHeadParts;
    auto queueHeadPart = [&](uint32_t formId) {
        if (!emittedHeadParts.insert(formId).second)
            return;
        const EsmObject *hp = esm.FindObject(formId);
        if (hp == nullptr || hp->type != "HDPT")
            return;
        headPartEntries.push_back({hp->skyrimHeadPart.partType, formId});
        for (uint32_t childId : hp->skyrimHeadPart.extraParts) {
            if (emittedHeadParts.insert(childId).second) {
                const EsmObject *ch = esm.FindObject(childId);
                if (ch != nullptr && ch->type == "HDPT")
                    headPartEntries.push_back({ch->skyrimHeadPart.partType, childId});
            }
        }
    };
    for (const auto &entry : typedHeadParts)
        queueHeadPart(entry.second);
    for (uint32_t extraId : extraHeadParts)
        queueHeadPart(extraId);

    std::string faceTexture;
    const auto faceIt = esm.textureSetPaths.find(npc.faceTextureFormId);
    if (faceIt != esm.textureSetPaths.end())
        faceTexture = faceIt->second;

    std::vector<anim::Mat4> skeletonBindWorld;
    {
        std::vector<anim::Transform> bindLocal;
        bindLocal.reserve(animSet->skeleton.bones.size());
        for (const anim::Bone &bone : animSet->skeleton.bones)
            bindLocal.push_back(bone.localBindPose);
        (void)animSet->skeleton.EvaluateWorld(bindLocal, skeletonBindWorld, nullptr);
    }

    CharacterModel cm;
    cm.key = "__character__:" + LowerAscii(npcBase.editorId);
    cm.baseEditorId = npcBase.editorId;
    cm.skeletonKind = skeletonKind;
    cm.mesh.rootName = "SKYRIM_" + npcBase.editorId;
    if (world.esm.format == EsmPlugin::Starfield) {
        // Map twist/helper bones from skeleton.rig (driverBone + twistFlag) onto their driver
        // skeleton bone instead of snapping their weighted vertices to an unrelated shape bone.
        const std::string skelRel = NormalizeRel(skeletonKind.substr(7));
        const size_t caPos = skelRel.find("/characterassets/");
        if (caPos != std::string::npos) {
            std::vector<uint8_t> rigBytes;
            std::string rigErr;
            StarfieldRigInfo rigInfo;
            if (LoadBytesFromWorld(world, skelRel.substr(0, caPos) + "/characterassets/skeleton.rig", rigBytes,
                                   rigErr) &&
                ParseStarfieldRig(rigBytes.data(), rigBytes.size(), rigInfo, nullptr)) {
                for (const StarfieldRigBone &rb : rigInfo.bones) {
                    if (rb.name.empty() || rb.driverBone < 0 ||
                        static_cast<size_t>(rb.driverBone) >= rigInfo.bones.size())
                        continue;
                    if (rb.twistFlag == 0 && rb.driverBone == rb.parentIndex)
                        continue;
                    if (FindBoneIndexCI(animSet->skeleton, rb.name) >= 0)
                        continue;
                    const int32_t driverIdx =
                        FindBoneIndexCI(animSet->skeleton, rigInfo.bones[static_cast<size_t>(rb.driverBone)].name);
                    if (driverIdx >= 0)
                        cm.boneAliases[LowerAscii(rb.name)] = driverIdx;
                }
            }
        }
    }

    // Merge armor first so its dismember body parts (Skyrim/FO4) or BO64 slot masks (Starfield)
    // hide the matching base body/head slots cleanly.
    std::unordered_set<uint16_t> claimedBodyParts;
    uint64_t claimedSlots = 0;
    for (const SkyrimPart &armorPart : armorParts) {
        claimedSlots |= armorPart.slotMask;
        if (armorPart.partIndex >= world.partModels.size())
            continue;
        const NifModel &part = world.partModels[armorPart.partIndex];
        std::unordered_set<uint16_t> hidden;
        for (const NifShape &shape : part.shapes) {
            for (const NifShapePart &dismember : shape.dismemberParts) {
                if (dismember.bodyPart != 0 && claimedBodyParts.count(dismember.bodyPart) != 0)
                    hidden.insert(dismember.bodyPart);
            }
        }
        for (const NifShape &shape : part.shapes)
            AppendSkyrimShape(cm, part, shape, animSet->skeleton, hidden, armorShapeTexture(armorPart, shape),
                              nullptr, &skeletonBindWorld);
        CollectSkyrimDismemberParts(part, claimedBodyParts);
    }
    if (world.esm.format == EsmPlugin::Starfield && (claimedSlots & (1ull << 35)) != 0)
        claimedSlots |= (1ull << 3); // Spacesuit Body (bit 35) covers base Body (bit 3).
    for (const SkyrimPart &basePart : baseSkinParts) {
        if (world.esm.format == EsmPlugin::Starfield && basePart.slotMask != 0 &&
            (basePart.slotMask & claimedSlots) == basePart.slotMask)
            continue;
        if (basePart.partIndex >= world.partModels.size())
            continue;
        const NifModel &part = world.partModels[basePart.partIndex];
        for (const NifShape &shape : part.shapes)
            AppendSkyrimShape(cm, part, shape, animSet->skeleton, claimedBodyParts,
                              armorShapeTexture(basePart, shape), nullptr, &skeletonBindWorld);
    }
    bool faceGenLoaded = false;
    {
        std::string facePlugin = "skyrim.esm";
        if (!esm.masterNames.empty() && !esm.masterNames[0].empty()) {
            facePlugin = LowerAscii(std::filesystem::u8path(esm.masterNames[0]).filename().u8string());
        } else if (!esm.sourcePath.empty()) {
            facePlugin = LowerAscii(std::filesystem::u8path(esm.sourcePath).filename().u8string());
        }
        char faceFile[32];
        std::snprintf(faceFile, sizeof(faceFile), "%08x", traits->formId);
        const std::string faceRel = "meshes/actors/character/facegendata/facegeom/" + facePlugin + "/" +
                                    std::string(faceFile) + ".nif";
        size_t facePartIndex = 0;
        std::string faceFailure;
        if (LoadPartModelIndex(world, faceRel, facePartIndex, faceFailure) &&
            facePartIndex < world.partModels.size()) {
            const NifModel &facePart = world.partModels[facePartIndex];
            if (!facePart.shapes.empty()) {
                const size_t shapesBefore = cm.mesh.shapes.size();
                auto isHeadShape = [](const NifShape &shape) {
                    const std::string name = LowerAscii(shape.name);
                    const std::string tex = LowerAscii(shape.diffuseTexture);
                    const bool namedHead = name.find("head") != std::string::npos || tex.find("head") != std::string::npos;
                    const bool otherPart = name.find("brow") != std::string::npos || name.find("beard") != std::string::npos ||
                                           name.find("hair") != std::string::npos || name.find("eye") != std::string::npos ||
                                           name.find("mouth") != std::string::npos || tex.find("brow") != std::string::npos ||
                                           tex.find("beard") != std::string::npos || tex.find("hair") != std::string::npos ||
                                           tex.find("eye") != std::string::npos || tex.find("mouth") != std::string::npos;
                    return namedHead && !otherPart;
                };
                int headShape = -1;
                size_t largestShape = 0;
                for (size_t i = 0; i < facePart.shapes.size(); ++i) {
                    const uint32_t verts = facePart.shapes[i].vertexCount;
                    if (verts > facePart.shapes[largestShape].vertexCount)
                        largestShape = i;
                    if (isHeadShape(facePart.shapes[i]) &&
                        (headShape < 0 || verts > facePart.shapes[static_cast<size_t>(headShape)].vertexCount))
                        headShape = static_cast<int>(i);
                }
                if (headShape < 0)
                    headShape = static_cast<int>(largestShape);
                const std::string tintRel =
                    "textures/actors/character/facegendata/facetint/" + facePlugin + "/" + std::string(faceFile) + ".dds";
                const bool hasTint = WorldFileExists(world, tintRel);
                for (size_t i = 0; i < facePart.shapes.size(); ++i) {
                    const std::string overrideTexture =
                        (static_cast<int>(i) == headShape && hasTint) ? tintRel : std::string();
                    const float *shapeTint =
                        (hasHairTint && IsHairLikeShape(facePart.shapes[i])) ? hairTint : nullptr;
                    AppendSkyrimShape(cm, facePart, facePart.shapes[i], animSet->skeleton, claimedBodyParts,
                                       overrideTexture, shapeTint, &skeletonBindWorld);
                }
                usedModelPaths.push_back(faceRel);
                faceGenLoaded = cm.mesh.shapes.size() > shapesBefore;
            }
        }
    }
    for (const auto &entry : headPartEntries) {
        if (faceGenLoaded)
            break;
        const EsmObject *hp = esm.FindObject(entry.second);
        if (hp == nullptr || hp->modelPath.empty())
            continue;
        size_t partIndex = 0;
        if (!LoadPartModelIndex(world, hp->modelPath, partIndex, failure))
            continue;
        if (partIndex >= world.partModels.size())
            continue;
        std::string textureOverride;
        if (entry.first == 1) { // head mesh: NPC face tint texture set
            textureOverride = faceTexture;
            if (textureOverride.empty() && hp->skyrimHeadPart.extraFormId != 0) {
                const auto extraIt = esm.textureSetPaths.find(hp->skyrimHeadPart.extraFormId);
                if (extraIt != esm.textureSetPaths.end())
                    textureOverride = extraIt->second;
            }
        } else if (entry.first == 2 && hp->skyrimHeadPart.extraFormId != 0) { // eyes: TXST override
            const auto extraIt = esm.textureSetPaths.find(hp->skyrimHeadPart.extraFormId);
            if (extraIt != esm.textureSetPaths.end())
                textureOverride = extraIt->second;
        }
        const NifModel &part = world.partModels[partIndex];
        const bool hairPart = entry.first == 3 || entry.first == 4 || entry.first == 6; // hair, beard, brows
        // For multi-shape legacy head NIFs, pick the primary opaque skin shape (largest non-alpha shape)
        // instead of matching shape name substrings.
        int primaryOpaqueHeadShape = -1;
        if (entry.first == 1 && !textureOverride.empty() && part.shapes.size() > 1u) {
            uint32_t bestVerts = 0;
            for (size_t si = 0; si < part.shapes.size(); ++si) {
                const NifShape &sh = part.shapes[si];
                if (sh.alphaBlend || sh.alphaTest)
                    continue;
                if (primaryOpaqueHeadShape < 0 || sh.vertexCount > bestVerts) {
                    primaryOpaqueHeadShape = static_cast<int>(si);
                    bestVerts = sh.vertexCount;
                }
            }
        }
        for (size_t si = 0; si < part.shapes.size(); ++si) {
            const NifShape &shape = part.shapes[si];
            const float *shapeTint = (hasHairTint && (hairPart || IsHairLikeShape(shape))) ? hairTint : nullptr;
            std::string shapeTexOverride;
            if (entry.first == 1 && !textureOverride.empty()) {
                const bool applyOverride = (part.shapes.size() == 1u) ||
                                           (static_cast<int>(si) == primaryOpaqueHeadShape);
                if (applyOverride)
                    shapeTexOverride = textureOverride;
            } else if (entry.first == 2 && !textureOverride.empty() && shape.diffuseTexture.empty()) {
                shapeTexOverride = textureOverride;
            }
            AppendSkyrimShape(cm, part, shape, animSet->skeleton, claimedBodyParts, shapeTexOverride, shapeTint,
                              &skeletonBindWorld);
        }
        usedModelPaths.push_back(hp->modelPath);
    }
    std::vector<anim::Transform> attachBindLocal;
    std::vector<anim::Mat4> attachBindWorld;
    auto ensureAttachBindWorld = [&]() {
        if (!attachBindWorld.empty())
            return true;
        attachBindLocal.reserve(animSet->skeleton.bones.size());
        for (const anim::Bone &bone : animSet->skeleton.bones)
            attachBindLocal.push_back(bone.localBindPose);
        return animSet->skeleton.EvaluateWorld(attachBindLocal, attachBindWorld, nullptr);
    };
    if (weaponObj != nullptr && !weaponObj->modelPath.empty()) {
        size_t weaponPartIndex = 0;
        std::string weaponError;
        if (LoadPartModelIndex(world, weaponObj->modelPath, weaponPartIndex, weaponError) &&
            ensureAttachBindWorld() && weaponPartIndex < world.partModels.size()) {
            if (AppendSkyrimAttachmentModel(cm, world.partModels[weaponPartIndex], animSet->skeleton, attachBindWorld,
                                            {"WEAPON", "NPC R Hand [RHnd]", "Weapon Bone"}, std::string(), nullptr, &esm,
                                            std::string())) {
                cm.hasWeapon = true;
                cm.weaponModel = weaponObj->modelPath;
                usedModelPaths.push_back(weaponObj->modelPath);
            }
        }
    }
    if (shieldObj != nullptr && shieldObj->skyrimArmor.present) {
        std::string shieldModel;
        std::string shieldBaseTexture;
        std::vector<EsmSkyrimAltTexture> shieldAltTextures;
        for (uint32_t armaFormId : shieldObj->skyrimArmor.armatures) {
            const EsmObject *armaObj = esm.FindObject(armaFormId);
            if (armaObj == nullptr || armaObj->type != "ARMA" || !armaObj->skyrimArmature.present)
                continue;
            if (!SkyrimArmatureAppliesToRace(armaObj->skyrimArmature, raceFormId,
                                              world.esm.format == EsmPlugin::Starfield))
                continue;
            const std::string modelPath = SkyrimArmatureModel(armaObj->skyrimArmature, female);
            if (modelPath.empty())
                continue;
            shieldModel = modelPath;
            shieldAltTextures = female ? armaObj->skyrimArmature.femaleAltTextures
                                       : armaObj->skyrimArmature.maleAltTextures;
            const uint32_t baseTexId = female ? armaObj->skyrimArmature.femaleBaseTexture
                                              : armaObj->skyrimArmature.maleBaseTexture;
            if (baseTexId != 0) {
                const auto texIt = esm.textureSetPaths.find(baseTexId);
                if (texIt != esm.textureSetPaths.end())
                    shieldBaseTexture = texIt->second;
            }
            break;
        }
        if (!shieldModel.empty()) {
            size_t shieldPartIndex = 0;
            std::string shieldError;
            if (LoadPartModelIndex(world, shieldModel, shieldPartIndex, shieldError) && ensureAttachBindWorld() &&
                shieldPartIndex < world.partModels.size()) {
                if (AppendSkyrimAttachmentModel(cm, world.partModels[shieldPartIndex], animSet->skeleton,
                                                attachBindWorld, {"SHIELD", "NPC L Hand [LHnd]", "Shield Bone"},
                                                std::string(), &shieldAltTextures, &esm, shieldBaseTexture)) {
                    cm.hasShield = true;
                    cm.shieldModel = shieldModel;
                    usedModelPaths.push_back(shieldModel);
                }
            }
        }
    }
    if (cm.mesh.vertices.empty() || cm.mesh.indices.empty() || cm.mesh.shapes.empty()) {
        if (error != nullptr)
            *error = "Skyrim character assembly produced no geometry for '" + npcBase.editorId + "'";
        return -1;
    }
    if (world.esm.format == EsmPlugin::Starfield) {
        float minY = cm.mesh.vertices[0].py;
        float maxY = minY;
        for (const NifVertex &v : cm.mesh.vertices) {
            minY = std::min(minY, v.py);
            maxY = std::max(maxY, v.py);
        }
        static int logged = 0;
        if (logged < 3) {
            std::fprintf(stderr, "openck_engine: sf_char bounds '%s': minY=%.3f maxY=%.3f\n",
                         cm.baseEditorId.c_str(), minY, maxY);
            ++logged;
        }
    }
    cm.mesh.vertexCount = static_cast<uint32_t>(cm.mesh.vertices.size());
    cm.mesh.triangleCount = static_cast<uint32_t>(cm.mesh.indices.size() / 3u);
    cm.mesh.shapeCount = static_cast<uint32_t>(cm.mesh.shapes.size());
    cm.mesh.nifVersion = 0x14020007u;
    cm.mesh.bsVersion = 100u;
    // Keep the part-model cache entries used by this character alive across streaming prunes.
    std::set<std::string> usedPartKeys;
    for (const std::string &path : usedModelPaths) {
        const std::string key = LowerAscii(NormalizeRel(path));
        if (world.partModelCache.count(key) != 0)
            usedPartKeys.insert(key);
    }
    cm.partModels.assign(usedPartKeys.begin(), usedPartKeys.end());
    const size_t index = world.characterModels.size();
    world.characterModels.push_back(std::move(cm));
    world.characterModelCache[LowerAscii(npcBase.editorId)] = index;
    return static_cast<long long>(index);
}

bool LoadSkyrimHkxSkeleton(const GameWorld &world, const std::string &nifRel, HkxSkeleton &out)
{
    std::string rel = NormalizeRel(nifRel);
    const size_t slash = rel.find_last_of('/');
    const size_t dot = rel.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        rel.erase(dot);
    rel += ".hkx";
    std::vector<uint8_t> bytes;
    std::string error;
    if (!LoadBytesFromWorld(world, rel, bytes, error))
        return false;
    return HkxReader::ParseSkeleton(bytes.data(), bytes.size(), out, &error);
}

bool BuildSkyrimClipFromHkx(const GameWorld &world, const std::string &relPath, const anim::Skeleton &skeleton,
                             const HkxSkeleton &hkxSkeleton, const std::string &name, bool loop,
                             anim::AnimationClip &out)
{
    std::vector<uint8_t> bytes;
    std::string error;
    if (!LoadBytesFromWorld(world, relPath, bytes, error))
        return false;
    HkxAnimation hkx;
    if (!HkxReader::ParseAnimation(bytes.data(), bytes.size(), hkx, &error))
        return false;
    if (!(hkx.duration > 0.0f) || hkx.numFrames < 2 || hkx.numTracks <= 0 ||
        static_cast<size_t>(hkx.numTracks) > hkx.tracks.size())
        return false;
    anim::AnimationClip clip;
    clip.name = name;
    clip.loop = loop;
    clip.duration = hkx.duration;
    const int32_t frames = hkx.numFrames;
    const float frameStep = hkx.duration / static_cast<float>(frames - 1);
    clip.tracks.reserve(static_cast<size_t>(hkx.numTracks));
    for (int32_t trackIdx = 0; trackIdx < hkx.numTracks; ++trackIdx) {
        int32_t hkxBone = trackIdx;
        if (!hkx.trackToBone.empty()) {
            if (trackIdx >= static_cast<int32_t>(hkx.trackToBone.size()))
                continue;
            hkxBone = hkx.trackToBone[static_cast<size_t>(trackIdx)];
        }
        if (hkxBone < 0 || static_cast<size_t>(hkxBone) >= hkxSkeleton.bones.size())
            continue;
        const int32_t boneIndex = FindBoneIndexCI(skeleton, hkxSkeleton.bones[static_cast<size_t>(hkxBone)]);
        if (boneIndex < 0)
            continue;
        const HkxAnimationTrack &src = hkx.tracks[static_cast<size_t>(trackIdx)];
        if (src.translations.size() != size_t(frames) * 3u || src.rotations.size() != size_t(frames) * 4u ||
            src.scales.size() != size_t(frames) * 3u)
            continue;
        anim::BoneTrack dst;
        dst.boneIndex = boneIndex;
        dst.translation.reserve(static_cast<size_t>(frames));
        dst.rotation.reserve(static_cast<size_t>(frames));
        bool scaleAnimated = false;
        for (int32_t f = 0; f < frames && !scaleAnimated; ++f) {
            const float *s = &src.scales[static_cast<size_t>(f) * 3u];
            if (std::fabs(s[0] - 1.0f) > 1.0e-4f || std::fabs(s[1] - 1.0f) > 1.0e-4f ||
                std::fabs(s[2] - 1.0f) > 1.0e-4f)
                scaleAnimated = true;
        }
        if (scaleAnimated) {
            dst.scale.reserve(static_cast<size_t>(frames));
            for (int32_t f = 0; f < frames; ++f) {
                const float t = f == frames - 1 ? hkx.duration : static_cast<float>(f) * frameStep;
                const float *s = &src.scales[static_cast<size_t>(f) * 3u];
                anim::ScaleKey key;
                key.time = t;
                key.value = {s[0], s[2], s[1]};
                dst.scale.push_back(key);
            }
        }
        Quat previous{0.0f, 0.0f, 0.0f, 1.0f};
        for (int32_t f = 0; f < frames; ++f) {
            const float t = f == frames - 1 ? hkx.duration : static_cast<float>(f) * frameStep;
            const float *tr = &src.translations[static_cast<size_t>(f) * 3u];
            anim::TranslationKey tk;
            tk.time = t;
            tk.value = {tr[0] * kNifGameUnitToMeters, tr[2] * kNifGameUnitToMeters,
                        -tr[1] * kNifGameUnitToMeters};
            dst.translation.push_back(tk);
            const float *rq = &src.rotations[static_cast<size_t>(f) * 4u];
            Quat q = anim::NormalizeQuat(Quat{rq[0], rq[2], -rq[1], rq[3]});
            if (f > 0 && q.x * previous.x + q.y * previous.y + q.z * previous.z + q.w * previous.w < 0.0f)
                q = {-q.x, -q.y, -q.z, -q.w};
            previous = q;
            anim::RotationKey rk;
            rk.time = t;
            rk.value = q;
            dst.rotation.push_back(rk);
        }
        if (!dst.translation.empty() || !dst.rotation.empty() || !dst.scale.empty())
            clip.tracks.push_back(std::move(dst));
    }
    if (clip.tracks.empty())
        return false;
    out = std::move(clip);
    return true;
}

void FillSkyrimClips(GameWorld &world, const std::string &skeletonRel, CharacterAnimSet &set)
{
    HkxSkeleton hkxSkeleton;
    if (!LoadSkyrimHkxSkeleton(world, skeletonRel, hkxSkeleton))
        return;
    const std::string lowerRel = LowerAscii(NormalizeRel(skeletonRel));
    bool humanoid = false;
    std::string animBase;
    if (lowerRel.rfind("actors/character/character assets", 0) == 0) {
        humanoid = true;
        const bool female = lowerRel.find("skeleton_female") != std::string::npos;
        animBase = std::string("actors/character/animations/") + (female ? "female/" : "male/");
    } else {
        size_t pos = lowerRel.find("/character assets");
        if (pos == std::string::npos)
            pos = lowerRel.find("/characterassets");
        if (pos != std::string::npos)
            animBase = lowerRel.substr(0, pos) + "/animations/";
    }
    auto tryLoad = [&](std::initializer_list<std::string> candidates, const char *clipName, bool loop,
                       anim::AnimationClip &clip, bool &hasClip) {
        for (const std::string &candidate : candidates) {
            if (candidate.empty())
                continue;
            if (BuildSkyrimClipFromHkx(world, candidate, set.skeleton, hkxSkeleton, clipName, loop, clip)) {
                hasClip = true;
                return;
            }
        }
    };
    if (humanoid) {
        tryLoad({animBase + "mt_idle.hkx", "actors/character/animations/idle.hkx"},
                anim::AnimStateMachine::Idle, true, set.idle, set.hasIdle);
        tryLoad({animBase + "mt_walkforward.hkx", "actors/character/animations/walkforward.hkx"},
                anim::AnimStateMachine::Walk, true, set.walk, set.hasWalk);
        tryLoad({"actors/character/animations/1hm_attackright.hkx"}, anim::AnimStateMachine::Attack, false,
                set.attack, set.hasAttack);
        tryLoad({"actors/character/animations/deathanimationa.hkx"}, anim::AnimStateMachine::Dead, false,
                set.dead, set.hasDead);
    } else if (!animBase.empty()) {
        tryLoad({animBase + "mt_idle.hkx", animBase + "idle.hkx"}, anim::AnimStateMachine::Idle, true, set.idle,
                set.hasIdle);
        tryLoad({animBase + "walkforward.hkx", animBase + "mt_walkforward.hkx"}, anim::AnimStateMachine::Walk,
                true, set.walk, set.hasWalk);
        tryLoad({animBase + "attack1.hkx", animBase + "mt_attack1.hkx"}, anim::AnimStateMachine::Attack, false,
                set.attack, set.hasAttack);
        tryLoad({animBase + "death.hkx", animBase + "deathpose.hkx"}, anim::AnimStateMachine::Dead, false, set.dead,
                set.hasDead);
    }
}

} // namespace

// ---- Public API ---------------------------------------------------------------

const CharacterAnimSet *EnsureCharacterAnimSet(GameWorld &world, const std::string &skeletonKind)
{
    const std::string kind = LowerAscii(skeletonKind);
    const auto existing = world.characterAnimSets.find(kind);
    if (existing != world.characterAnimSets.end())
        return &existing->second;

    if (kind.rfind("skyrim:", 0) == 0) {
        CharacterAnimSet set;
        set.kind = kind;
        std::vector<uint8_t> bytes;
        std::string err;
        if (LoadBytesFromWorld(world, kind.substr(7), bytes, err)) {
            NifModel skelNif;
            if (!NifReader::ParseSseSkeleton(bytes.data(), bytes.size(), skelNif.skeleton, err)) {
                std::fprintf(stderr, "openck_engine: skeleton parse failed (%s): %s\n",
                             kind.substr(7).c_str(), err.c_str());
            } else if (!BuildSkeletonFromNif(skelNif, set.skeleton, &err)) {
                std::fprintf(stderr, "openck_engine: skeleton build failed (%s): %s\n",
                             kind.substr(7).c_str(), err.c_str());
            }
        }
        if (!set.skeleton.bones.empty()) {
            if (world.esm.format == EsmPlugin::Starfield) {
                // Bind twist/helper bones (skeleton.rig twistFlag/driverBone) to fractional shares of
                // their driver's local twist delta. Multiple twist bones per driver get chain weights.
                const std::string skelRel = LowerAscii(NormalizeRel(kind.substr(7)));
                const size_t caPos = skelRel.find("/characterassets/");
                if (caPos != std::string::npos) {
                    std::vector<uint8_t> rigBytes;
                    std::string rigErr;
                    StarfieldRigInfo rigInfo;
                    if (LoadBytesFromWorld(world, skelRel.substr(0, caPos) + "/characterassets/skeleton.rig",
                                           rigBytes, rigErr) &&
                        ParseStarfieldRig(rigBytes.data(), rigBytes.size(), rigInfo, nullptr)) {
                        std::unordered_map<int32_t, std::vector<int32_t>> twistByDriver;
                        for (size_t bi = 0; bi < rigInfo.bones.size(); ++bi) {
                            const StarfieldRigBone &rb = rigInfo.bones[bi];
                            if (rb.name.empty() || rb.twistFlag == 0 || rb.driverBone < 0 ||
                                static_cast<size_t>(rb.driverBone) >= rigInfo.bones.size())
                                continue;
                            if (FindBoneIndexCI(set.skeleton, rb.name) < 0)
                                continue;
                            twistByDriver[rb.driverBone].push_back(static_cast<int32_t>(bi));
                        }
                        for (const auto &group : twistByDriver) {
                            const std::vector<int32_t> &twists = group.second;
                            const int32_t driverIdx = FindBoneIndexCI(
                                set.skeleton, rigInfo.bones[static_cast<size_t>(group.first)].name);
                            if (driverIdx < 0)
                                continue;
                            for (size_t k = 0; k < twists.size(); ++k) {
                                const StarfieldRigBone &rb = rigInfo.bones[static_cast<size_t>(twists[k])];
                                const int32_t boneIdx = FindBoneIndexCI(set.skeleton, rb.name);
                                if (boneIdx < 0 || boneIdx == driverIdx)
                                    continue;
                                const float share = static_cast<float>(k + 1) / static_cast<float>(twists.size() + 1);
                                set.twistBones.push_back({boneIdx, driverIdx, share, {0.0f, 1.0f, 0.0f}});
                            }
                        }
                    }
                }
            }
            FillSkyrimClips(world, kind.substr(7), set);
            if (world.esm.format == EsmPlugin::Starfield && !set.hasIdle) {
                auto mulQuat = [](Quat a, Quat b) -> Quat {
                    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
                };
                auto axisAngle = [](float ax, float ay, float az, float angle) -> Quat {
                    const float h = angle * 0.5f;
                    const float s = std::sin(h);
                    return {ax * s, ay * s, az * s, std::cos(h)};
                };
                auto addRotTrack = [&](anim::AnimationClip &clip, const char *boneName,
                                       const std::vector<float> &times,
                                       const std::vector<float> &angles, float ax, float ay, float az) {
                    const int32_t bi = FindBoneIndexCI(set.skeleton, boneName);
                    if (bi < 0)
                        return;
                    const anim::Transform &bind = set.skeleton.bones[static_cast<size_t>(bi)].localBindPose;
                    anim::BoneTrack track;
                    track.boneIndex = bi;
                    for (size_t i = 0; i < times.size(); ++i) {
                        track.translation.push_back({times[i], bind.translation});
                        track.rotation.push_back({times[i], mulQuat(bind.rotation, axisAngle(ax, ay, az, angles[i]))});
                        track.scale.push_back({times[i], bind.scale});
                    }
                    clip.tracks.push_back(std::move(track));
                };
                auto addBobTrack = [&](anim::AnimationClip &clip, const char *boneName,
                                       const std::vector<float> &times,
                                       const std::vector<float> &dy) {
                    const int32_t bi = FindBoneIndexCI(set.skeleton, boneName);
                    if (bi < 0)
                        return;
                    const anim::Transform &bind = set.skeleton.bones[static_cast<size_t>(bi)].localBindPose;
                    anim::BoneTrack track;
                    track.boneIndex = bi;
                    for (size_t i = 0; i < times.size(); ++i) {
                        track.translation.push_back(
                            {times[i], {bind.translation.x, bind.translation.y + dy[i], bind.translation.z}});
                        track.rotation.push_back({times[i], bind.rotation});
                        track.scale.push_back({times[i], bind.scale});
                    }
                    clip.tracks.push_back(std::move(track));
                };
                const std::vector<float> tIdle{0.0f, 0.6f, 1.2f, 1.8f, 2.4f};
                float idleDur = 2.4f;
                float walkDur = 1.0f;
                bool decodedIdle = false;
                bool decodedWalk = false;
                bool decodedDead = false;
                float deadDur = 0.8f;
                // Load native Starfield .rig v5 bone table + verified single-block .af v5 keyframes.
                {
                    std::string skelRel = LowerAscii(NormalizeRel(kind.substr(7)));
                    const size_t caPos = skelRel.find("/characterassets/");
                    if (caPos != std::string::npos) {
                        const std::string actorRoot = skelRel.substr(0, caPos);
                        std::vector<uint8_t> rigBytes;
                        std::string tmpErr;
                        StarfieldRigInfo rigInfo;
                        if (LoadBytesFromWorld(world, actorRoot + "/characterassets/skeleton.rig", rigBytes, tmpErr))
                            ParseStarfieldRig(rigBytes.data(), rigBytes.size(), rigInfo, nullptr);

                        auto tryBuildFromAf = [&](const std::string &clipRel, const char *clipName,
                                                  anim::AnimationClip &outClip, float &outDur) -> bool {
                            std::vector<uint8_t> afBytes;
                            std::string err;
                            if (!LoadBytesFromWorld(world, clipRel, afBytes, err))
                                return false;
                            StarfieldAfInfo afInfo;
                            if (!ParseStarfieldAf(afBytes.data(), afBytes.size(), afInfo, nullptr))
                                return false;
                            // A valid bone map suffices even when the rig's animatedBones count differs
                            // from the clip's track bone count (some combat/death clips animate subsets).
                            if (!afInfo.validTrackLayout || rigInfo.bones.empty() ||
                                rigInfo.bones.size() < afInfo.numBones) {
                                return false;
                            }
                            std::vector<StarfieldAfDecodedTrack> decoded;
                            if (!DecodeStarfieldAfTracks(afBytes.data(), afBytes.size(), afInfo, decoded, nullptr))
                                return false;
                            if (afInfo.duration >= 0.25f && afInfo.duration <= 15.0f)
                                outDur = afInfo.duration;
                            outClip = anim::AnimationClip{};
                            outClip.name = clipName;
                            outClip.loop = true;
                            outClip.duration = outDur;
                            for (const StarfieldAfDecodedTrack &dt : decoded) {
                                if (dt.boneSlot >= rigInfo.bones.size())
                                    continue;
                                const std::string &boneName = rigInfo.bones[dt.boneSlot].name;
                                if (boneName.rfind("AnimObject", 0) == 0)
                                    continue;
                                // Skip root translation so NPC stays locked to its physics capsule,
                                // while preserving root rotation/scale curves.
                                const bool skipTranslation = (boneName == "Root");
                                const int32_t bi = FindBoneIndexCI(set.skeleton, boneName);
                                if (bi < 0)
                                    continue;
                                const anim::Transform &bind = set.skeleton.bones[static_cast<size_t>(bi)].localBindPose;
                                anim::BoneTrack track;
                                track.boneIndex = bi;
                                for (const StarfieldAfRotKey &rk : dt.rotKeys) {
                                    const float t = static_cast<float>(rk.frame) / 30.0f;
                                    // Convert game Z-up delta quaternion -> engine Y-up basis (matching ParseSseSkeleton).
                                    const Quat dq{rk.qx, rk.qz, -rk.qy, rk.qw};
                                    track.rotation.push_back({t, mulQuat(bind.rotation, dq)});
                                }
                                if (skipTranslation && dt.posKeys.size() >= 2u) {
                                    // Preserve extracted root motion delta on the clip while keeping the capsule locked.
                                    const StarfieldAfPosKey &p0 = dt.posKeys.front();
                                    const StarfieldAfPosKey &p1 = dt.posKeys.back();
                                    outClip.rootMotionDelta = {p1.x - p0.x, p1.z - p0.z, -(p1.y - p0.y)};
                                    outClip.hasRootMotion = true;
                                } else if (!skipTranslation) {
                                    // Convert all bone local position deltas from game Z-up (x, y, z) -> engine Y-up (x, z, -y).
                                    for (const StarfieldAfPosKey &pk : dt.posKeys) {
                                        const float t = static_cast<float>(pk.frame) / 30.0f;
                                        const Vec3 dp{pk.x, pk.z, -pk.y};
                                        track.translation.push_back(
                                            {t, {bind.translation.x + dp.x, bind.translation.y + dp.y, bind.translation.z + dp.z}});
                                    }
                                }
                                for (const StarfieldAfScaleKey &sk : dt.scaleKeys) {
                                    const float t = static_cast<float>(sk.frame) / 30.0f;
                                    track.scale.push_back({t, {sk.scale, sk.scale, sk.scale}});
                                }
                                if (!track.rotation.empty() || !track.translation.empty() || !track.scale.empty())
                                    outClip.tracks.push_back(std::move(track));
                            }
                            if (outClip.tracks.empty())
                                return false;
                            std::fprintf(stderr, "openck_engine: sf_anim decoded '%s': tracks=%zu duration=%.2fs\n",
                                         clipRel.c_str(), outClip.tracks.size(), outClip.duration);
                            return true;
                        };

                        decodedIdle = tryBuildFromAf(
                            actorRoot + "/animations/melee/unarmed/charactergen/relaxed_idle.af",
                            anim::AnimStateMachine::Idle, set.idle, idleDur);
                        if (!decodedIdle) {
                            decodedIdle = tryBuildFromAf(
                                actorRoot + "/animations/chargen/idle_body.af",
                                anim::AnimStateMachine::Idle, set.idle, idleDur);
                        }
                        decodedWalk = tryBuildFromAf(
                            actorRoot + "/animations/melee/unarmed/relaxed_walkforward.af",
                            anim::AnimStateMachine::Walk, set.walk, walkDur);
                        if (!decodedWalk) {
                            decodedWalk = tryBuildFromAf(
                                actorRoot + "/animations/chargen/walkforward_body.af",
                                anim::AnimStateMachine::Walk, set.walk, walkDur);
                        }
                        // Use real retail combat/death clips when present instead of only procedural poses.
                        decodedDead = tryBuildFromAf(actorRoot + "/animations/common/death_boostpack_01.af",
                                                     anim::AnimStateMachine::Dead, set.dead, deadDur);
                        if (decodedDead) {
                            set.dead.loop = false;
                            set.hasDead = true;
                        }
                    }
                }
                if (!decodedIdle) {
                    const float idleScale = idleDur / 2.4f;
                    const std::vector<float> tIdleScaled{0.0f, 0.6f * idleScale, 1.2f * idleScale, 1.8f * idleScale, idleDur};
                    set.idle.name = anim::AnimStateMachine::Idle;
                    set.idle.loop = true;
                    set.idle.duration = idleDur;
                    addBobTrack(set.idle, "C_Hips", tIdleScaled, {0.0f, 0.012f, 0.0f, -0.008f, 0.0f});
                    addRotTrack(set.idle, "C_Spine", tIdleScaled, {0.0f, 0.025f, 0.0f, -0.015f, 0.0f}, 1.0f, 0.0f, 0.0f);
                    addRotTrack(set.idle, "C_Head", tIdleScaled, {0.0f, 0.04f, 0.0f, -0.04f, 0.0f}, 0.0f, 1.0f, 0.0f);
                    if (set.idle.tracks.empty())
                        addBobTrack(set.idle, set.skeleton.bones[0].name.c_str(), tIdleScaled,
                                    {0.0f, 0.015f, 0.0f, -0.01f, 0.0f});
                }
                set.hasIdle = !set.idle.tracks.empty();

                if (!decodedWalk) {
                    const std::vector<float> tWalk{0.0f, 0.25f * walkDur, 0.5f * walkDur, 0.75f * walkDur, walkDur};
                    set.walk.name = anim::AnimStateMachine::Walk;
                    set.walk.loop = true;
                    set.walk.duration = walkDur;
                    addBobTrack(set.walk, "C_Hips", tWalk, {0.0f, 0.03f, 0.0f, 0.03f, 0.0f});
                    addRotTrack(set.walk, "L_Thigh", tWalk, {0.42f, 0.0f, -0.42f, 0.0f, 0.42f}, 1.0f, 0.0f, 0.0f);
                    addRotTrack(set.walk, "R_Thigh", tWalk, {-0.42f, 0.0f, 0.42f, 0.0f, -0.42f}, 1.0f, 0.0f, 0.0f);
                    addRotTrack(set.walk, "L_Calf", tWalk, {0.0f, 0.35f, 0.05f, 0.1f, 0.0f}, 1.0f, 0.0f, 0.0f);
                    addRotTrack(set.walk, "R_Calf", tWalk, {0.05f, 0.1f, 0.0f, 0.35f, 0.05f}, 1.0f, 0.0f, 0.0f);
                    addRotTrack(set.walk, "L_Forearm", tWalk, {-0.28f, 0.0f, 0.28f, 0.0f, -0.28f}, 1.0f, 0.0f, 0.0f);
                    addRotTrack(set.walk, "R_Forearm", tWalk, {0.28f, 0.0f, -0.28f, 0.0f, 0.28f}, 1.0f, 0.0f, 0.0f);
                    if (set.walk.tracks.empty())
                        addBobTrack(set.walk, set.skeleton.bones[0].name.c_str(), tWalk,
                                    {0.0f, 0.03f, 0.0f, 0.03f, 0.0f});
                }
                set.hasWalk = !set.walk.tracks.empty();

                const std::vector<float> tAtk{0.0f, 0.2f, 0.4f, 0.65f};
                set.attack.name = anim::AnimStateMachine::Attack;
                set.attack.loop = false;
                set.attack.duration = 0.65f;
                addRotTrack(set.attack, "C_Spine", tAtk, {0.0f, -0.25f, 0.30f, 0.0f}, 0.0f, 1.0f, 0.0f);
                addRotTrack(set.attack, "R_Forearm", tAtk, {0.0f, -0.6f, 0.8f, 0.0f}, 1.0f, 0.0f, 0.0f);
                if (set.attack.tracks.empty())
                    addBobTrack(set.attack, set.skeleton.bones[0].name.c_str(), tAtk,
                                {0.0f, 0.02f, -0.02f, 0.0f});
                set.hasAttack = !set.attack.tracks.empty();

                if (!decodedDead) {
                    const std::vector<float> tDead{0.0f, 0.4f, 0.8f};
                    set.dead.name = anim::AnimStateMachine::Dead;
                    set.dead.loop = false;
                    set.dead.duration = 0.8f;
                    addRotTrack(set.dead, "C_Hips", tDead, {0.0f, 0.8f, 1.5f}, 1.0f, 0.0f, 0.0f);
                    addBobTrack(set.dead, "C_Hips", tDead, {0.0f, -0.45f, -0.82f});
                    if (set.dead.tracks.empty())
                        addBobTrack(set.dead, set.skeleton.bones[0].name.c_str(), tDead,
                                    {0.0f, -0.45f, -0.82f});
                    set.hasDead = !set.dead.tracks.empty();
                }
            }
        }
        const auto inserted = world.characterAnimSets.emplace(kind, std::move(set));
        return &inserted.first->second;
    }

    if (kind == "male" || kind == "female") {
        anim::Skeleton skeleton;
        std::string error;
        if (!LoadSkeletonFromWorld(world, "meshes/xbase_anim.nif", skeleton, &error))
            std::fprintf(stderr, "openck_engine: skeleton missing for '%s': %s (unskinned fallback)\n",
                         kind.c_str(), error.c_str());
        NifSequence baseSeq;
        const bool haveBaseKf =
            !skeleton.bones.empty() && LoadKfFromWorld(world, "meshes/xbase_anim.kf", baseSeq, nullptr);

        CharacterAnimSet maleSet;
        maleSet.kind = "male";
        maleSet.skeleton = skeleton;
        if (haveBaseKf)
            FillCharacterClips(baseSeq, maleSet);

        CharacterAnimSet femaleSet;
        femaleSet.kind = "female";
        femaleSet.skeleton = skeleton;
        femaleSet.idle = maleSet.idle;
        femaleSet.walk = maleSet.walk;
        femaleSet.attack = maleSet.attack;
        femaleSet.dead = maleSet.dead;
        femaleSet.hasIdle = maleSet.hasIdle;
        femaleSet.hasWalk = maleSet.hasWalk;
        femaleSet.hasAttack = maleSet.hasAttack;
        femaleSet.hasDead = maleSet.hasDead;

        NifSequence femaleSeq;
        if (LoadKfFromWorld(world, "meshes/xbase_anim_female.kf", femaleSeq, nullptr)) {
            anim::AnimationClip overrideWalk;
            if (BuildNamedClip(femaleSeq, skeleton, "walkforward", {"loop start", "start"}, {"loop stop", "stop"},
                               anim::AnimStateMachine::Walk, true, overrideWalk)) {
                if (femaleSet.hasWalk)
                    MergeWalkOverride(femaleSet.walk, overrideWalk);
                else {
                    femaleSet.walk = std::move(overrideWalk);
                    femaleSet.hasWalk = true;
                }
            }
        }
        world.characterAnimSets.emplace("male", std::move(maleSet));
        world.characterAnimSets.emplace("female", std::move(femaleSet));
        return &world.characterAnimSets.at(kind);
    }

    if (kind.rfind("creature:", 0) == 0) {
        CharacterAnimSet creatureSet;
        creatureSet.kind = kind;
        const std::string base = kind.substr(9); // normalized dir/x<model> without extension
        std::string error;
        if (!LoadSkeletonFromWorld(world, base + ".nif", creatureSet.skeleton, &error)) {
            world.characterAnimSets.emplace(kind, std::move(creatureSet));
            return &world.characterAnimSets.at(kind);
        }
        NifSequence seq;
        if (LoadKfFromWorld(world, base + ".kf", seq, nullptr))
            FillCreatureClips(seq, creatureSet);
        world.characterAnimSets.emplace(kind, std::move(creatureSet));
        return &world.characterAnimSets.at(kind);
    }

    CharacterAnimSet set;
    set.kind = kind;
    std::string error;
    if (!LoadSkeletonFromWorld(world, "meshes/xbase_animkna.nif", set.skeleton, &error) &&
        !LoadSkeletonFromWorld(world, "meshes/xbase_anim.nif", set.skeleton, &error)) {
        std::fprintf(stderr, "openck_engine: skeleton missing for '%s': %s (unskinned fallback)\n",
                     kind.c_str(), error.c_str());
    }
    NifSequence seq;
    if (!set.skeleton.bones.empty() && LoadKfFromWorld(world, "meshes/xbase_animkna.kf", seq, nullptr))
        FillCharacterClips(seq, set);
    const auto inserted = world.characterAnimSets.emplace(kind, std::move(set));
    return &inserted.first->second;
}

long long EnsureCreatureModel(GameWorld &world, const EsmObject &creaBase, std::string *error)
{
    if (creaBase.type != "CREA" || creaBase.modelPath.empty())
        return -1;
    const std::string cacheKey = "creature:" + LowerAscii(creaBase.editorId);
    const auto cacheIt = world.characterModelCache.find(cacheKey);
    if (cacheIt != world.characterModelCache.end() && cacheIt->second < world.characterModels.size())
        return static_cast<long long>(cacheIt->second);

    const std::string rel = NormalizeRel(creaBase.modelPath);
    const size_t slash = rel.find_last_of('/');
    const std::string dir = slash == std::string::npos ? std::string() : rel.substr(0, slash + 1);
    const std::string file = slash == std::string::npos ? rel : rel.substr(slash + 1);
    const size_t dot = file.find_last_of('.');
    const std::string stem = LowerAscii(dot == std::string::npos ? file : file.substr(0, dot));
    if (stem.empty()) {
        if (error != nullptr)
            *error = "creature model has an empty file name";
        return -1;
    }
    // Morrowind creature animation pairs x<model>.nif skeleton + x<model>.kf clips with <model>.nif mesh.
    const std::string kind = "creature:" + dir + "x" + stem;
    const CharacterAnimSet *animSet = EnsureCharacterAnimSet(world, kind);
    if (animSet == nullptr || animSet->skeleton.bones.empty()) {
        if (error != nullptr)
            *error = "no creature skeleton for '" + creaBase.editorId + "'";
        return -1;
    }
    std::vector<anim::Transform> bindLocal(animSet->skeleton.bones.size());
    for (size_t i = 0; i < animSet->skeleton.bones.size(); ++i)
        bindLocal[i] = animSet->skeleton.bones[i].localBindPose;
    std::vector<anim::Mat4> bindWorld;
    if (!animSet->skeleton.EvaluateWorld(bindLocal, bindWorld, nullptr)) {
        if (error != nullptr)
            *error = "creature bind pose evaluation failed";
        return -1;
    }

    CharacterModel cm;
    cm.key = "__creature__:" + cacheKey;
    cm.baseEditorId = creaBase.editorId;
    cm.skeletonKind = kind;
    cm.mesh.rootName = "CREATURE_" + creaBase.editorId;
    std::unordered_set<std::string> usedModels;
    std::string failure;
    const std::string rootBone = animSet->skeleton.bones.front().name;
    if (!MergePartModel(world, *animSet, bindWorld, creaBase.modelPath, rootBone, "", cm, usedModels, failure)) {
        if (error != nullptr)
            *error = failure;
        return -1;
    }
    if (cm.mesh.vertices.empty() || cm.mesh.indices.empty() || cm.mesh.shapes.empty()) {
        if (error != nullptr)
            *error = "creature assembly produced no geometry";
        return -1;
    }
    if (world.esm.format == EsmPlugin::Starfield) {
        float minY = cm.mesh.vertices[0].py;
        float maxY = minY;
        for (const NifVertex &v : cm.mesh.vertices) {
            minY = std::min(minY, v.py);
            maxY = std::max(maxY, v.py);
        }
        static int logged = 0;
        if (logged < 3) {
            std::fprintf(stderr, "openck_engine: sf_char bounds '%s': minY=%.3f maxY=%.3f\n",
                         cm.baseEditorId.c_str(), minY, maxY);
            ++logged;
        }
        if (std::isfinite(minY) && minY < -0.05f && minY > -3.0f) {
            const float lift = -minY;
            for (NifVertex &v : cm.mesh.vertices)
                v.py += lift;
        }
    }
    cm.mesh.vertexCount = static_cast<uint32_t>(cm.mesh.vertices.size());
    cm.mesh.triangleCount = static_cast<uint32_t>(cm.mesh.indices.size() / 3u);
    cm.mesh.shapeCount = static_cast<uint32_t>(cm.mesh.shapes.size());
    cm.mesh.nifVersion = 0x04000002u;
    const size_t index = world.characterModels.size();
    world.characterModels.push_back(std::move(cm));
    world.characterModelCache[cacheKey] = index;
    return static_cast<long long>(index);
}

long long EnsureWerewolfModel(GameWorld &world, bool firstPerson, std::string *error)
{
    const std::string cacheKey = firstPerson ? "werewolf:1st" : "werewolf:3rd";
    const auto cacheIt = world.characterModelCache.find(cacheKey);
    if (cacheIt != world.characterModelCache.end() && cacheIt->second < world.characterModels.size())
        return static_cast<long long>(cacheIt->second);
    const std::string rel = firstPerson ? "meshes/wolf/skin.1st.nif" : "meshes/wolf/skin.nif";
    const std::string kind = firstPerson ? "creature:meshes/wolf/xskin.1st" : "creature:meshes/wolf/xskin";
    const CharacterAnimSet *animSet = EnsureCharacterAnimSet(world, kind);
    if (animSet == nullptr || animSet->skeleton.bones.empty()) {
        if (error != nullptr) {
            std::string detail;
            anim::Skeleton probe;
            if (!LoadSkeletonFromWorld(world, kind.substr(9) + ".nif", probe, &detail))
                *error = detail;
            else
                *error = "no werewolf skeleton for '" + rel + "'";
        }
        return -1;
    }
    std::vector<anim::Transform> bindLocal(animSet->skeleton.bones.size());
    for (size_t i = 0; i < animSet->skeleton.bones.size(); ++i)
        bindLocal[i] = animSet->skeleton.bones[i].localBindPose;
    std::vector<anim::Mat4> bindWorld;
    if (!animSet->skeleton.EvaluateWorld(bindLocal, bindWorld, nullptr)) {
        if (error != nullptr)
            *error = "werewolf bind pose evaluation failed";
        return -1;
    }
    CharacterModel cm;
    cm.key = "__werewolf__:" + cacheKey;
    cm.baseEditorId = firstPerson ? "Werewolf1st" : "Werewolf";
    cm.skeletonKind = kind;
    cm.mesh.rootName = "WEREWOLF_" + cacheKey;
    std::unordered_set<std::string> usedModels;
    std::string failure;
    const std::string rootBone = animSet->skeleton.bones.front().name;
    if (!MergePartModel(world, *animSet, bindWorld, rel, rootBone, "", cm, usedModels, failure)) {
        if (error != nullptr)
            *error = failure;
        return -1;
    }
    if (cm.mesh.vertices.empty() || cm.mesh.indices.empty() || cm.mesh.shapes.empty()) {
        if (error != nullptr)
            *error = "werewolf assembly produced no geometry";
        return -1;
    }
    if (world.esm.format == EsmPlugin::Starfield) {
        float minY = cm.mesh.vertices[0].py;
        float maxY = minY;
        for (const NifVertex &v : cm.mesh.vertices) {
            minY = std::min(minY, v.py);
            maxY = std::max(maxY, v.py);
        }
        static int logged = 0;
        if (logged < 3) {
            std::fprintf(stderr, "openck_engine: sf_char bounds '%s': minY=%.3f maxY=%.3f\n",
                         cm.baseEditorId.c_str(), minY, maxY);
            ++logged;
        }
        if (std::isfinite(minY) && minY < -0.05f && minY > -3.0f) {
            const float lift = -minY;
            for (NifVertex &v : cm.mesh.vertices)
                v.py += lift;
        }
    }
    cm.mesh.vertexCount = static_cast<uint32_t>(cm.mesh.vertices.size());
    cm.mesh.triangleCount = static_cast<uint32_t>(cm.mesh.indices.size() / 3u);
    cm.mesh.shapeCount = static_cast<uint32_t>(cm.mesh.shapes.size());
    cm.mesh.nifVersion = 0x04000002u;
    const size_t index = world.characterModels.size();
    world.characterModels.push_back(std::move(cm));
    world.characterModelCache[cacheKey] = index;
    return static_cast<long long>(index);
}

long long EnsureCharacterModel(GameWorld &world, const EsmObject &npcBase, std::string *error)
{
    if (npcBase.type != "NPC_")
        return -1;
    const std::string cacheKey = LowerAscii(npcBase.editorId);
    const auto cacheIt = world.characterModelCache.find(cacheKey);
    if (cacheIt != world.characterModelCache.end() && cacheIt->second < world.characterModels.size())
        return static_cast<long long>(cacheIt->second);
    if (EsmPlugin::IsTes4Family(world.esm.format))
        return EnsureSkyrimCharacterModel(world, npcBase, error);

    const bool female = npcBase.female;
    const std::string skeletonKind = IsBeastRace(npcBase.raceEditorId) ? "beast" : (female ? "female" : "male");
    const CharacterAnimSet *animSet = EnsureCharacterAnimSet(world, skeletonKind);
    if (animSet == nullptr || animSet->skeleton.bones.empty()) {
        if (error != nullptr)
            *error = "no character skeleton for race '" + npcBase.raceEditorId + "'";
        return -1;
    }
    std::vector<anim::Transform> bindLocal(animSet->skeleton.bones.size());
    for (size_t i = 0; i < animSet->skeleton.bones.size(); ++i)
        bindLocal[i] = animSet->skeleton.bones[i].localBindPose;
    std::vector<anim::Mat4> bindWorld;
    if (!animSet->skeleton.EvaluateWorld(bindLocal, bindWorld, nullptr)) {
        if (error != nullptr)
            *error = "character bind pose evaluation failed";
        return -1;
    }

    struct SlotChoice {
        const EsmBodyPart *body = nullptr;
        std::string explicitModel;
        bool cleared = false;
    };
    std::array<SlotChoice, 27> slots{};

    for (int slot = 0; slot < 27; ++slot) {
        if (slot == 10 || slot == 25)
            continue;
        const int meshPart = MeshPartForSlot(slot);
        if (meshPart < 0)
            continue;
        const EsmBodyPart *bp = nullptr;
        if (slot == 0 && !npcBase.headEditorId.empty())
            bp = world.esm.FindBodyPart(npcBase.headEditorId);
        else if (slot == 1 && !npcBase.hairEditorId.empty())
            bp = world.esm.FindBodyPart(npcBase.hairEditorId);
        if (bp == nullptr)
            bp = FindSkinBodyPart(world.esm, npcBase.raceEditorId, female, meshPart);
        if (bp != nullptr)
            slots[static_cast<size_t>(slot)].body = bp;
    }
    // Base skin mesh parts 0..12 (head/hair/neck/chest/groin/hand/wrist/forearm/upperarm/foot/ankle/knee/upperleg)
    // are required; a missing race/gender part falls back to the procedural placeholder.
    for (int meshPart = 0; meshPart <= 12; ++meshPart) {
        bool found = false;
        for (int slot = 0; slot < 27 && !found; ++slot) {
            if (MeshPartForSlot(slot) == meshPart && slots[static_cast<size_t>(slot)].body != nullptr)
                found = true;
        }
        if (!found) {
            if (error != nullptr)
                *error = "missing skin body part " + std::to_string(meshPart) + " for race '" +
                         npcBase.raceEditorId + "'";
            return -1;
        }
    }

    bool hasWeapon = false;
    bool hasShield = false;
    std::string weaponModel;
    std::string shieldModel;
    for (const EsmNpcItem &item : npcBase.inventory) {
        if (item.count <= 0 || item.itemEditorId.empty())
            continue;
        const EsmObject *obj = world.esm.FindObjectByEditorId(item.itemEditorId);
        if (obj == nullptr)
            continue;
        if (obj->type == "WEAP") {
            if (!hasWeapon && !obj->modelPath.empty()) {
                hasWeapon = true;
                weaponModel = obj->modelPath;
            }
            continue;
        }
        if (obj->type != "ARMO" && obj->type != "CLOT")
            continue;
        for (const EsmPartRef &partRef : obj->partRefs) {
            if (partRef.part >= 27 || partRef.part == 25)
                continue;
            const std::string bodyId =
                (female && !partRef.femaleEditorId.empty()) ? partRef.femaleEditorId : partRef.maleEditorId;
            if (partRef.part == 10) {
                const EsmBodyPart *bp = bodyId.empty() ? nullptr : world.esm.FindBodyPart(bodyId);
                if (bp != nullptr && !bp->modelPath.empty()) {
                    shieldModel = bp->modelPath;
                    hasShield = true;
                } else if (!obj->modelPath.empty()) {
                    shieldModel = obj->modelPath;
                    hasShield = true;
                }
                continue;
            }
            SlotChoice &choice = slots[partRef.part];
            if (bodyId.empty()) {
                choice.body = nullptr;
                choice.explicitModel.clear();
                choice.cleared = true;
                continue;
            }
            const EsmBodyPart *bp = world.esm.FindBodyPart(bodyId);
            if (bp != nullptr && !bp->modelPath.empty()) {
                choice.body = bp;
                choice.explicitModel.clear();
                choice.cleared = false;
                if (partRef.part == 0) {
                    // Helmets replace the hair slot.
                    slots[1].body = nullptr;
                    slots[1].explicitModel.clear();
                    slots[1].cleared = true;
                }
            }
        }
    }

    CharacterModel cm;
    cm.key = "__character__:" + cacheKey;
    cm.baseEditorId = npcBase.editorId;
    cm.skeletonKind = skeletonKind;
    cm.hasWeapon = hasWeapon;
    cm.hasShield = hasShield;
    cm.weaponModel = weaponModel;
    cm.shieldModel = shieldModel;
    cm.mesh.rootName = "CHARACTER_" + npcBase.editorId;
    std::unordered_set<std::string> usedModels;
    std::string failure;

    for (int slot = 0; slot < 27; ++slot) {
        if (slot == 10 || slot == 25)
            continue;
        const SlotChoice &choice = slots[static_cast<size_t>(slot)];
        if (choice.cleared)
            continue;
        const std::string modelPath = choice.body != nullptr ? choice.body->modelPath : choice.explicitModel;
        if (modelPath.empty())
            continue;
        const SlotBone &bones = kSlotBones[slot];
        if (!MergePartModel(world, *animSet, bindWorld, modelPath, bones.attachBone, bones.filter, cm, usedModels,
                            failure)) {
            if (error != nullptr)
                *error = failure;
            return -1;
        }
    }
    if (hasWeapon && !weaponModel.empty()) {
        const std::string weaponBone = FindBoneIndexCI(animSet->skeleton, "Weapon Bone") >= 0
                                           ? "Weapon Bone"
                                           : (FindBoneIndexCI(animSet->skeleton, "R_Wrist") >= 0 ? "R_Wrist" : "Weapon Bone");
        if (!MergePartModel(world, *animSet, bindWorld, weaponModel, weaponBone, weaponBone, cm, usedModels,
                            failure)) {
            if (error != nullptr)
                *error = failure;
            return -1;
        }
    }
    if (hasShield && !shieldModel.empty()) {
        const std::string shieldBone = FindBoneIndexCI(animSet->skeleton, "Shield Bone") >= 0
                                           ? "Shield Bone"
                                           : (FindBoneIndexCI(animSet->skeleton, "WeaponLeft") >= 0
                                                  ? "WeaponLeft"
                                                  : (FindBoneIndexCI(animSet->skeleton, "L_Wrist") >= 0 ? "L_Wrist"
                                                                                                         : "Shield Bone"));
        if (!MergePartModel(world, *animSet, bindWorld, shieldModel, shieldBone, shieldBone, cm, usedModels,
                            failure)) {
            if (error != nullptr)
                *error = failure;
            return -1;
        }
    }
    if (cm.mesh.vertices.empty() || cm.mesh.indices.empty() || cm.mesh.shapes.empty()) {
        if (error != nullptr)
            *error = "character assembly produced no geometry";
        return -1;
    }
    if (world.esm.format == EsmPlugin::Starfield) {
        float minY = cm.mesh.vertices[0].py;
        float maxY = minY;
        for (const NifVertex &v : cm.mesh.vertices) {
            minY = std::min(minY, v.py);
            maxY = std::max(maxY, v.py);
        }
        static int logged = 0;
        if (logged < 3) {
            std::fprintf(stderr, "openck_engine: sf_char bounds '%s': minY=%.3f maxY=%.3f\n",
                         cm.baseEditorId.c_str(), minY, maxY);
            ++logged;
        }
        if (std::isfinite(minY) && minY < -0.05f && minY > -3.0f) {
            const float lift = -minY;
            for (NifVertex &v : cm.mesh.vertices)
                v.py += lift;
        }
    }
    cm.mesh.vertexCount = static_cast<uint32_t>(cm.mesh.vertices.size());
    cm.mesh.triangleCount = static_cast<uint32_t>(cm.mesh.indices.size() / 3u);
    cm.mesh.shapeCount = static_cast<uint32_t>(cm.mesh.shapes.size());
    cm.mesh.nifVersion = 0x04000002u;
    const size_t index = world.characterModels.size();
    world.characterModels.push_back(std::move(cm));
    world.characterModelCache[cacheKey] = index;
    return static_cast<long long>(index);
}

std::unique_ptr<anim::AnimStateMachine> CreateCharacterAnimator(const GameWorld &world, const CharacterModel &model)
{
    const CharacterAnimSet *animSet = world.FindCharacterAnimSet(model.skeletonKind);
    if (animSet == nullptr || animSet->skeleton.bones.empty())
        return nullptr;
    auto machine = std::make_unique<anim::AnimStateMachine>(animSet->skeleton, 0.15f);
    if (animSet->hasIdle)
        machine->SetClip(anim::AnimStateMachine::Idle, animSet->idle);
    if (animSet->hasWalk)
        machine->SetClip(anim::AnimStateMachine::Walk, animSet->walk);
    if (animSet->hasAttack)
        machine->SetClip(anim::AnimStateMachine::Attack, animSet->attack);
    if (animSet->hasDead)
        machine->SetClip(anim::AnimStateMachine::Dead, animSet->dead);
    for (const anim::AnimTwistBone &tb : animSet->twistBones)
        machine->SetTwistBone(tb.boneIndex, tb.driverIndex, tb.share, tb.localAxis);
    if (animSet->hasIdle)
        machine->Start(anim::AnimStateMachine::Idle, 0.0f);
    return machine;
}

void UpdateCharacterAnimations(GameWorld &world, float deltaSeconds)
{
    for (CharacterInstance &ci : world.characterInstances) {
        if (!ci.anim)
            continue;
        anim::AnimParameters params;
        params.speed = ci.speed;
        params.isAttacking = ci.attacking;
        params.isDead = ci.dead;
        if (ci.scriptedAnimationTimer > 0.0f && deltaSeconds > 0.0f) {
            if (ci.scriptedAnimation == "walk")
                params.speed = std::max(params.speed, 1.5f);
            else if (ci.scriptedAnimation == "attack")
                params.isAttacking = true;
            else if (ci.scriptedAnimation == "idle") {
                params.speed = 0.0f;
                params.isAttacking = false;
            }
            ci.scriptedAnimationTimer -= deltaSeconds;
            if (ci.scriptedAnimationTimer <= 0.0f && !ci.scriptedLoop)
                ci.scriptedAnimation.clear();
        }
        ci.anim->Update(deltaSeconds, params);
        if (ci.consumeRootMotion && deltaSeconds > 0.0f) {
            ci.anim->SetConsumeRootMotion(true);
            const Vec3 d = ci.anim->TakeRootMotionDelta(deltaSeconds);
            ci.rootMotionOffset.x += d.x;
            ci.rootMotionOffset.y += d.y;
            ci.rootMotionOffset.z += d.z;
        }
    }
}

float EvaluateMorphWeight(const std::vector<NifMorphKey> &keys, uint32_t interpolation, float time)
{
    if (keys.empty())
        return 0.0f;
    if (time <= keys.front().time)
        return keys.front().value;
    if (time >= keys.back().time)
        return keys.back().value;
    for (size_t i = 1; i < keys.size(); ++i) {
        if (time > keys[i].time)
            continue;
        const NifMorphKey &a = keys[i - 1];
        const NifMorphKey &b = keys[i];
        const float span = b.time - a.time;
        if (span <= 1.0e-8f)
            return a.value;
        const float t = (time - a.time) / span;
        if (interpolation == 5)
            return t > 0.5f ? b.value : a.value;
        if (interpolation == 2 || interpolation == 3) {
            const float t2 = t * t;
            const float t3 = t2 * t;
            const float b1 = 2.0f * t3 - 3.0f * t2 + 1.0f;
            const float b2 = -2.0f * t3 + 3.0f * t2;
            const float b3 = t3 - 2.0f * t2 + t;
            const float b4 = t3 - t2;
            return a.value * b1 + b.value * b2 + a.outTan * b3 + b.inTan * b4;
        }
        return a.value + (b.value - a.value) * t;
    }
    return keys.back().value;
}

size_t ApplyCharacterMorphs(const CharacterModel &model, float headTime, std::vector<NifVertex> &vertices)
{
    size_t modified = 0;
    for (const CharacterMorphSet &set : model.morphSets) {
        if (set.vertexCount == 0 || set.firstVertex > vertices.size() ||
            vertices.size() - set.firstVertex < set.vertexCount || set.targets.empty())
            continue;
        std::vector<float> weights(set.targets.size(), 0.0f);
        bool anyWeight = false;
        for (size_t ti = 0; ti < set.targets.size(); ++ti) {
            const CharacterMorphTarget &target = set.targets[ti];
            if (target.deltas.size() < size_t(set.vertexCount) * 3u)
                continue;
            const float weight = EvaluateMorphWeight(target.keys, target.interpolation, headTime);
            weights[ti] = weight;
            if (std::fabs(weight) <= 1.0e-6f)
                continue;
            anyWeight = true;
            for (uint32_t vi = 0; vi < set.vertexCount; ++vi) {
                NifVertex &v = vertices[set.firstVertex + vi];
                v.px += target.deltas[size_t(vi) * 3u] * weight;
                v.py += target.deltas[size_t(vi) * 3u + 1u] * weight;
                v.pz += target.deltas[size_t(vi) * 3u + 2u] * weight;
                ++modified;
            }
        }
        if (!anyWeight)
            continue;
        bool normalsComplete = true;
        for (size_t ti = 0; ti < set.targets.size(); ++ti) {
            if (std::fabs(weights[ti]) <= 1.0e-6f)
                continue;
            if (set.targets[ti].normalDeltas.size() < size_t(set.vertexCount) * 3u) {
                normalsComplete = false;
                break;
            }
        }
        if (normalsComplete) {
            // Blend precomputed target normal deltas and renormalize.
            for (size_t ti = 0; ti < set.targets.size(); ++ti) {
                const float weight = weights[ti];
                if (std::fabs(weight) <= 1.0e-6f)
                    continue;
                const CharacterMorphTarget &target = set.targets[ti];
                for (uint32_t vi = 0; vi < set.vertexCount; ++vi) {
                    NifVertex &v = vertices[set.firstVertex + vi];
                    v.nx += target.normalDeltas[size_t(vi) * 3u] * weight;
                    v.ny += target.normalDeltas[size_t(vi) * 3u + 1u] * weight;
                    v.nz += target.normalDeltas[size_t(vi) * 3u + 2u] * weight;
                }
            }
            for (uint32_t vi = 0; vi < set.vertexCount; ++vi) {
                NifVertex &v = vertices[set.firstVertex + vi];
                const float len = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
                if (len > 1.0e-8f) {
                    v.nx /= len;
                    v.ny /= len;
                    v.nz /= len;
                } else {
                    v.nx = 0.0f;
                    v.ny = 1.0f;
                    v.nz = 0.0f;
                }
            }
            continue;
        }
        if (set.indexCount == 0)
            continue;
        // Fallback: recompute morph-set vertex normals from the deformed positions/indices.
        std::vector<Vec3> accum(set.vertexCount, Vec3{});
        for (uint32_t t = 0; t + 2 < set.indexCount; t += 3) {
            const size_t i0 = static_cast<size_t>(set.firstIndex) + t;
            if (i0 + 2 >= model.mesh.indices.size())
                break;
            const uint32_t g0 = model.mesh.indices[i0];
            const uint32_t g1 = model.mesh.indices[i0 + 1];
            const uint32_t g2 = model.mesh.indices[i0 + 2];
            if (g0 < set.firstVertex || g0 - set.firstVertex >= set.vertexCount ||
                g1 < set.firstVertex || g1 - set.firstVertex >= set.vertexCount ||
                g2 < set.firstVertex || g2 - set.firstVertex >= set.vertexCount ||
                g0 >= vertices.size() || g1 >= vertices.size() || g2 >= vertices.size())
                continue;
            const NifVertex &p0 = vertices[g0];
            const NifVertex &p1 = vertices[g1];
            const NifVertex &p2 = vertices[g2];
            const float e1x = p1.px - p0.px, e1y = p1.py - p0.py, e1z = p1.pz - p0.pz;
            const float e2x = p2.px - p0.px, e2y = p2.py - p0.py, e2z = p2.pz - p0.pz;
            const Vec3 n{e1y * e2z - e1z * e2y, e1z * e2x - e1x * e2z, e1x * e2y - e1y * e2x};
            for (uint32_t g : {g0, g1, g2}) {
                Vec3 &a = accum[g - set.firstVertex];
                a.x += n.x;
                a.y += n.y;
                a.z += n.z;
            }
        }
        for (uint32_t vi = 0; vi < set.vertexCount; ++vi) {
            const Vec3 &a = accum[vi];
            const float len = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
            if (len <= 1.0e-10f)
                continue;
            NifVertex &v = vertices[set.firstVertex + vi];
            v.nx = a.x / len;
            v.ny = a.y / len;
            v.nz = a.z / len;
        }
    }
    return modified;
}

bool HeadMorphTimings(const CharacterModel &model, float &talkStart, float &talkStop, float &blinkStart,
                      float &blinkStop)
{
    talkStart = 0.0f;
    talkStop = 0.0f;
    blinkStart = 0.0f;
    blinkStop = 0.0f;
    bool hasTalk = false;
    bool hasBlink = false;
    for (const NifKfTextKey &key : model.textKeys) {
        const std::string text = LowerAscii(TrimAscii(key.text));
        if (text == "talk: start") {
            talkStart = key.time;
            hasTalk = true;
        } else if (text == "talk: stop") {
            talkStop = key.time;
            hasTalk = true;
        } else if (text == "blink: start") {
            blinkStart = key.time;
            hasBlink = true;
        } else if (text == "blink: stop") {
            blinkStop = key.time;
            hasBlink = true;
        }
    }
    return (hasTalk && talkStop > talkStart) || hasBlink;
}

void ApplyTalkingPose(const anim::Skeleton &skeleton, std::vector<anim::Transform> &localPose, float phase)
{
    if (localPose.size() != skeleton.bones.size() || localPose.empty())
        return;
    int head = -1;
    int jaw = -1;
    for (size_t i = 0; i < skeleton.bones.size(); ++i) {
        const std::string name = LowerAscii(skeleton.bones[i].name);
        if (head < 0 && name.find("head") != std::string::npos)
            head = static_cast<int>(i);
        if (jaw < 0 && name.find("jaw") != std::string::npos)
            jaw = static_cast<int>(i);
    }
    const float openness = 0.5f + 0.5f * std::sin(phase * 2.1f);
    const float nod = std::sin(phase * 1.7f) * 0.055f + (openness - 0.5f) * 0.035f;
    auto rotateLocal = [&](int index, Quat delta) {
        const Quat a = localPose[static_cast<size_t>(index)].rotation;
        const Quat b = delta;
        Quat r;
        r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
        r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
        r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
        r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
        localPose[static_cast<size_t>(index)].rotation = anim::NormalizeQuat(r);
    };
    const Vec3 nodAxis{1.0f, 0.0f, 0.0f};
    if (head >= 0)
        rotateLocal(head, Quat::FromAxisAngle(nodAxis, nod));
    if (jaw >= 0)
        rotateLocal(jaw, Quat::FromAxisAngle(nodAxis, 0.05f + openness * 0.18f));
}

void PruneUnloadedCharacters(GameWorld &world)
{
    // Keep only character instances still referenced by loaded GameInstances.
    std::vector<size_t> oldToNew(world.characterInstances.size(), std::numeric_limits<size_t>::max());
    std::vector<CharacterInstance> keptInstances;
    for (GameInstance &inst : world.cell.instances) {
        if (!inst.assembledCharacter)
            continue;
        if (inst.characterIndex < 0 || static_cast<size_t>(inst.characterIndex) >= world.characterInstances.size()) {
            inst.characterIndex = -1;
            continue;
        }
        const size_t oldIndex = static_cast<size_t>(inst.characterIndex);
        if (oldToNew[oldIndex] == std::numeric_limits<size_t>::max()) {
            oldToNew[oldIndex] = keptInstances.size();
            keptInstances.push_back(std::move(world.characterInstances[oldIndex]));
        }
        inst.characterIndex = static_cast<int32_t>(oldToNew[oldIndex]);
    }
    world.characterInstances = std::move(keptInstances);

    // Prune character models no longer referenced by any character instance.
    std::vector<size_t> modelRemap(world.characterModels.size(), std::numeric_limits<size_t>::max());
    std::vector<CharacterModel> keptModels;
    for (CharacterInstance &ci : world.characterInstances) {
        if (ci.modelIndex >= world.characterModels.size())
            continue;
        if (modelRemap[ci.modelIndex] == std::numeric_limits<size_t>::max()) {
            modelRemap[ci.modelIndex] = keptModels.size();
            keptModels.push_back(std::move(world.characterModels[ci.modelIndex]));
        }
        ci.modelIndex = modelRemap[ci.modelIndex];
    }
    world.characterModels = std::move(keptModels);
    world.characterModelCache.clear();
    for (size_t i = 0; i < world.characterModels.size(); ++i) {
        const std::string prefix =
            world.characterModels[i].skeletonKind.rfind("creature:", 0) == 0 ? "creature:" : "";
        world.characterModelCache[prefix + LowerAscii(world.characterModels[i].baseEditorId)] = i;
    }
    for (GameInstance &inst : world.cell.instances) {
        if (!inst.assembledCharacter)
            continue;
        if (inst.characterModelIndex < modelRemap.size() &&
            modelRemap[inst.characterModelIndex] != std::numeric_limits<size_t>::max()) {
            inst.characterModelIndex = modelRemap[inst.characterModelIndex];
        }
    }

    // Drop cached part NIFs that no remaining character model references.
    std::unordered_set<std::string> usedPartKeys;
    for (const CharacterModel &cm : world.characterModels) {
        for (const std::string &path : cm.partModels)
            usedPartKeys.insert(LowerAscii(NormalizeRel(path)));
        if (cm.hasWeapon && !cm.weaponModel.empty())
            usedPartKeys.insert(LowerAscii(NormalizeRel(cm.weaponModel)));
        if (cm.hasShield && !cm.shieldModel.empty())
            usedPartKeys.insert(LowerAscii(NormalizeRel(cm.shieldModel)));
    }
    std::vector<NifModel> keptParts;
    std::unordered_map<std::string, size_t> keptPartCache;
    for (const auto &entry : world.partModelCache) {
        if (usedPartKeys.count(entry.first) == 0 || entry.second >= world.partModels.size())
            continue;
        keptPartCache[entry.first] = keptParts.size();
        keptParts.push_back(std::move(world.partModels[entry.second]));
    }
    world.partModels = std::move(keptParts);
    world.partModelCache = std::move(keptPartCache);
}

} // namespace openck
