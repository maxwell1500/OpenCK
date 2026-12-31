// OpenCK v3.0: zero-Qt Gamebryo 20.2.0.7 (Skyrim bsVersion 83/100, Fallout 4 bsVersion 130)
// and NetImmerse 4.0.0.2 NIF reader.
// Only real Gamebryo/NetImmerse containers are accepted; custom NNIF files are rejected.
#pragma once

#include "BhkToJolt.hpp"
#include "render/ParticleRuntime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

// Template game geometry and ESM placements are authored in centimetres; engine
// world space is Y-up metres. Skyrim's bhk values are NIF units / 69.99, so the
// same factor keeps aligned collision boxes matching the scaled geometry.
constexpr float kNifGameUnitToMeters = 0.01f;
constexpr float kNifHavokToMeters = kNifGameUnitToMeters / 0.0142875f;

struct NifVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float u = 0.0f, v = 0.0f;
    float tx = 0.0f, ty = 0.0f, tz = 0.0f, tw = 0.0f; // tw == 0: no authored tangent; +1/-1: bitangent handedness
};

struct NifKfTextKey {
    float time = 0.0f;
    std::string text;
};

// NetImmerse 4.0.0.2 NiGeomMorpherController / NiMorphData morph targets.
struct NifMorphKey {
    float time = 0.0f;
    float value = 0.0f;
    float inTan = 0.0f;
    float outTan = 0.0f;
};

struct NifMorphTarget {
    std::vector<NifMorphKey> keys;
    uint32_t interpolation = 0;
    std::vector<float> vertices; // engine-space per-vertex position deltas (3 per shape vertex)
    std::vector<float> normals;  // engine-space per-vertex normal deltas (derived from target positions)
};

struct NifMorphSet {
    std::vector<NifMorphTarget> targets;
};

// NetImmerse 4.0.0.2 NiNode bind-pose bone (engine-space local transform).
struct NifBone {
    std::string name;
    int32_t parentIndex = -1;
    Vec3 translation{};
    Quat rotation{};
    float scale = 1.0f;
};

struct NifShapePart {
    uint16_t bodyPart = 0;  // BSDismemberBodyPartType (0 = unspecified)
    uint32_t firstIndex = 0; // relative to NifModel::indices
    uint32_t indexCount = 0;
};

struct NifShape {
    std::string name;
    std::string diffuseTexture;
    std::string normalTexture; // BSShaderTextureSet slot 1 (BC5 _n.dds), optional
    std::string roughnessTexture; // optional PBR roughness map (Starfield _rough.dds)
    std::string metalnessTexture; // optional PBR metalness map (Starfield _metal.dds)
    std::string aoTexture;        // optional PBR ambient occlusion map (Starfield _ao.dds)
    std::string emissiveTexture;  // optional PBR emissive map (Starfield _emissive.dds)
    std::string opacityTexture;   // optional opacity map (Starfield _opacity.dds)
    std::string envCubeTexture;   // optional environment cubemap (Skyrim EnvMap/EyeEnvMap slot 4)
    std::string envMaskTexture;   // optional environment mask (Skyrim EnvMap/EyeEnvMap slot 5)
    float envMapScale = 0.0f;     // BSLightingShaderProperty EnvMap/EyeEnvMap scale
    bool modelSpaceNormals = false; // SLSF1_Model_Space_Normals (0x1000) or *_msn.dds
    bool hasBaseTint = false;
    bool baseTintIsLerp = false;
    float baseTint[3] = {1.0f, 1.0f, 1.0f};
    float baseTintWeight = 1.0f;
    // Optional Starfield secondary material layer (LayerID[1] + BlenderID[0]).
    bool hasLayer1 = false;
    std::string layer1Diffuse;
    std::string layer1Normal;
    std::string layer1Roughness;
    std::string blendMaskTexture;
    float layer1UvScale[2] = {1.0f, 1.0f};
    float layer1UvOffset[2] = {0.0f, 0.0f};
    uint8_t layer1BlendMode = 0; // 0=none, 4=vcolA, 5=mask
    std::string materialPath; // FO4 BSLightingShaderProperty root material (.bgsm/.bgem), recorded only
    bool hasLocalTransform = false; // Starfield BSGeometry deferred world transform (applied on .mesh load)
    Vec3 localTranslation{};
    Quat localRotation{};
    Vec3 localScale{1.0f, 1.0f, 1.0f};
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    int32_t skinIndex = -1; // index into NifModel::shapeSkins, -1 = static
    int32_t skinInfoIndex = -1; // index into NifModel::skinInfos (FO4 BSSkin::Instance), -1 = none
    int32_t morphIndex = -1; // index into NifModel::morphSets, -1 = none
    std::vector<std::string> nodePath; // ancestor NiNode names for NetImmerse 4 shapes
    bool alphaTest = true; // NiAlphaProperty alpha-test flag (legacy shapes keep cutout default)
    float alphaThreshold = 0.33f; // normalized NiAlphaProperty threshold
    std::vector<NifShapePart> dismemberParts; // SSE skinned partition ranges
    bool alphaBlend = false; // terrain ATXT overlays blend with vertex alpha over the opaque base
    bool isDecal = false;    // scope polygon offset strictly to decal geometry
    bool ssr = false;        // BGSM/BGEM SSR material flag (wired to RenderMesh::Range::ssr)
    bool wetnessSsr = false; // BGSM/BGEM wetness-SSR flag
    uint8_t alphaSrcBlend = 6; // NiAlphaProperty src blend mode (6 = SRC_ALPHA)
    uint8_t alphaDstBlend = 7; // NiAlphaProperty dst blend mode (7 = INV_SRC_ALPHA)
    bool twoSided = false;   // disable backface culling on transparent/decal shapes when true
    bool isLod = false; // NiAVObject 0x08000000 LOD-only sub-shape; skip when detail shapes exist
    std::array<std::string, 3> lodMeshPaths{}; // Starfield BSGeometry LOD slots 1..3
    uint8_t lodLevel = 0;                      // 0 = full detail, 1..3 = LOD slot
};

struct NifConnectPoint {
    bool isParent = true; // true = BSConnectPoint::Parents, false = BSConnectPoint::Children
    std::string parent;
    std::string name;
    Vec3 translation{};
    Quat rotation{};
    float scale = 1.0f;
};

struct NifSkinBone {
    uint32_t skeletonBone = 0; // index into NifModel::skeleton
    Vec3 inverseBindTranslation{};
    Quat inverseBindRotation{};
    float inverseBindScale = 1.0f;
};

struct NifShapeSkin {
    std::vector<std::string> boneNames; // SSE skin bone names (local boneIndices slots)
    std::vector<NifSkinBone> bones;
    std::vector<std::array<uint32_t, 4>> boneIndices; // per shape vertex, indices into bones/boneNames
    std::vector<std::array<float, 4>> boneWeights;
};

// Per-vertex skinning for assembled character meshes (parallel to NifModel::vertices).
struct NifVertexSkin {
    std::array<uint32_t, 4> bone = {0, 0, 0, 0}; // indices into the character skeleton
    std::array<float, 4> weight = {1.0f, 0.0f, 0.0f, 0.0f};
};

// Fallout 4 (bsVersion 130) BSSkin::BoneData per-bone transform & bounding sphere.
struct NifBoneTransform {
    Vec3 boundCenter{};
    float boundRadius = 0.0f;
    std::array<float, 9> rotation{1.0f, 0.0f, 0.0f,
                                  0.0f, 1.0f, 0.0f,
                                  0.0f, 0.0f, 1.0f};
    Vec3 translation{};
    float scale = 1.0f;
};

// Fallout 4 (bsVersion 130) BSSkin::Instance + optional BSSkin::BoneData summary.
struct NifSkinInfo {
    int32_t skeletonRoot = -1;
    int32_t boneDataRef = -1;
    std::vector<int32_t> boneRefs;
    std::vector<std::string> boneNames;
    std::vector<Vec3> boneScales;
    bool hasSkinData = false;
    std::vector<NifBoneTransform> boneData;
};

struct NifModel {
    std::string rootName;
    uint32_t nifVersion = 0;
    uint32_t bsVersion = 0;
    uint32_t blockCount = 0;
    uint32_t shapeCount = 0;
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    // Engine-space local geometry: Y-up, metres.
    std::vector<NifVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<NifShape> shapes;
    std::vector<NifBone> skeleton;        // NetImmerse 4 NiNode hierarchy (engine space)
    std::vector<NifShapeSkin> shapeSkins; // skinned NetImmerse 4 shapes
    std::vector<NifSkinInfo> skinInfos;   // Fallout 4 (bsVersion 130) BSSkin::Instance data
    std::vector<NifVertexSkin> vertexSkin; // assembled character skinning (parallel to vertices)
    std::vector<NifMorphSet> morphSets;    // NetImmerse 4 NiGeomMorpherController targets
    std::vector<NifKfTextKey> textKeys;    // NetImmerse 4 NiTextKeyExtraData (Talk/Blink keys)
    std::vector<NifConnectPoint> connectPoints; // FO4/Starfield BSConnectPoint::Parents/Children
    bool hasCollision = false;
    bool hasCollisionBlock = false;      // NIF contains a collision object/physics-system block
    bool collisionDecodeFailed = false;  // collision block present but hknp/bhk translation failed
    std::string collisionDecodeError;
    // Bhk collision from the node collision_object graph, converted to engine space.
    BhkBodyDesc collision;
    // All reachable collision bodies (multi-body ragdolls/vehicles) and their source block indices.
    std::vector<BhkBodyDesc> collisionBodies;
    std::vector<uint32_t> collisionBodyBlocks;
    uint32_t primaryCollisionBodyBlock = 0xffffffffu;
    // Parsed bhk constraints in engine-space local body coordinates (entity indices are block indices).
    std::vector<BhkConstraintDesc> constraints;
    uint32_t sanitizedVertexCount = 0; // non-finite vertex positions clamped during parse (logged)
    std::vector<NifParticleEmitter> particleEmitters; // parsed NiParticleSystem emitter profiles
};

// NetImmerse 4.0.0.2 keyframe (.kf / NiKeyframeController) data in engine space.
struct NifKfTranslationKey {
    float time = 0.0f;
    Vec3 value{};
};

struct NifKfRotationKey {
    float time = 0.0f;
    Quat value{};
};

struct NifKfScaleKey {
    float time = 0.0f;
    float value = 1.0f;
};

struct NifKfTrack {
    std::string targetName;
    std::vector<NifKfTranslationKey> translations;
    std::vector<NifKfRotationKey> rotations;
    std::vector<NifKfScaleKey> scales;
};

struct NifSequence {
    std::vector<NifKfTextKey> textKeys;
    std::vector<NifKfTrack> tracks;
};

class NifReader {
public:
    static bool LoadFile(const std::string& path, NifModel& out, std::string& error);
    static bool Parse(const uint8_t* data, size_t size, NifModel& out, std::string& error);
    // Parses only the Skyrim SE NiNode hierarchy (skeleton.nif) into engine-space local bones.
    static bool ParseSseSkeleton(const uint8_t* data, size_t size, std::vector<NifBone>& out, std::string& error);
    static bool LoadKfFile(const std::string& path, NifSequence& out, std::string& error);
    static bool ParseKf(const uint8_t* data, size_t size, NifSequence& out, std::string& error);
};

} // namespace openck
