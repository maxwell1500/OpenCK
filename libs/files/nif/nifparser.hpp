#ifndef NIFPARSER_HPP
#define NIFPARSER_HPP

#include <QString>
#include <QStringList>
#include <QVector>
#include <QMap>
#include <QByteArray>
#include <QHash>
#include <QtGui/QMatrix4x4>
#include <QtGui/QQuaternion>
#include <QtGui/QVector3D>

#include <memory>

class Ba2Archive;

namespace Nif {

struct Vector2 {
    float u, v;
};

struct Vector3 {
    float x, y, z;
};

struct Color4 {
    float r, g, b, a;
};

struct Color3 {
    float r, g, b;
};

// --- Animation data structures ---

struct Vector3Keyframe {
    float time;
    Vector3 value;
};

struct QuaternionKeyframe {
    float time;
    float w, x, y, z;
};

struct TransformKeyframe {
    float time;
    Vector3 translation;
    QuaternionKeyframe rotation;
    Vector3 scale;
    // A NiTransformData block keyed as XYZ stores one float per rotation axis.
    // Turning that into a quaternion and back is not the identity, so for those
    // blocks the axis values travel here instead and `rotation` is ignored.
    Vector3 euler;
    bool hasEuler = false;
};

struct AnimationClip {
    QString name;
    float startTime = 0.0f;
    float endTime = 0.0f;
    QVector<TransformKeyframe> keyframes; // node transforms over time
};

struct NiKeyframeController {
    quint32 targetNode = 0; // block ref of target node
    QVector<TransformKeyframe> keyframes;
    QString clipName;
};

struct CollisionShape {
    enum Type { Sphere, Box, Capsule };
    Type type = Sphere;
    Vector3 center = {0, 0, 0};
    Vector3 extents = {1, 1, 1};
    float radius = 1.0f;
};

// --- Per-vertex skinning data (REMAINING.md §8.1) ---
//
// A skinned shape carries, per bone, the scene node that drives it and, per
// vertex, a sparse (bone, weight) list. The blend runs in shape-local space
// and the owning node's world transform applies on top — identical to the
// rigid path with a single weight-1.0 bone at rest:
//     v' = OwnerWorld * Σ_b w(v,b) * (BoneWorld_b * BindInverse_b) * v
// BindInverse_b is the bone's rest world transform inverted; the viewport
// captures it from its own rest-pose table at load, so the blocks below only
// need to name the bones and weights.

struct Node;  // defined below; bones resolve to scene nodes at link time

struct SkinVertexWeight {
    quint32 vertex = 0;   // shape-local vertex index
    quint32 bone = 0;     // index into the shape's skinBones
    float weight = 0.0f;
};

struct SkinBone {
    QString boneName;
    Node* boneNode = nullptr;  // resolved scene node, null until linked
};

// FO4 / Starfield BSConnectPoint::Parents entry ("CPA" extra data) defining
// named attachment sockets (P-Optics, P-Barrel, P-Muzzle, P-Magazine, etc.)
// for multi-OMOD weapon and armor compositing.
struct ConnectPoint {
    QString parent;
    QString name;
    QQuaternion rotation;
    QVector3D translation;
    float scale = 1.0f;
};

// Local TRS as NIF stores it on every NiAVObject: a 3x3 row-major rotation
// matrix, a translation, and a uniform scale. Euler angles would lose every
// orientation the shipped meshes use that is not axis-aligned.
struct NodeTransform {
    QMatrix3x3 rotation{};
    Vector3 position = {0, 0, 0};
    float scale = 1.0f;

    void setRotationFromRows(const float m[3][3])
    {
        rotation.setToIdentity();
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                rotation(row, col) = m[row][col];
    }

    // Composition order: scale the local point, then rotate it, then translate
    // the result. Qt's translate()/scale() right-multiply, so the translation
    // matrix has to be multiplied in from the left to end up outermost.
    QMatrix4x4 localMatrix() const
    {
        QMatrix4x4 m(rotation);
        if (scale != 1.0f)
            m.scale(scale, scale, scale);
        QMatrix4x4 translated;
        translated.translate(position.x, position.y, position.z);
        return translated * m;
    }
};

struct TriShape {
    QString name;
    // A Bethesda BSGeometry shell carries its own TRS; without it every mesh
    // shell collapses onto its parent node's origin.
    NodeTransform transform;
    QVector<Vector3> vertices;
    QVector<Vector2> uvs;
    QVector<Vector3> normals;
    QVector<Color4> colors;
    QVector<unsigned int> indices;

    QVector<SkinBone> skinBones;
    QVector<SkinVertexWeight> skinWeights;

    // Starfield: the .mat file this shape's BSLightingShaderProperty names.
    // The material graph behind it decides the visible textures, so this is
    // the entry point for texturing, not a texture path itself.
    QString materialPath;

    bool isSkinned() const { return !skinBones.isEmpty() && !skinWeights.isEmpty(); }

    // Material / texture
    Color4 baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
    Color3 specularColor = {0.0f, 0.0f, 0.0f};
    float specularExponent = 32.0f;
    Color3 emissionColor = {0.0f, 0.0f, 0.0f};
    QString texture;
    float opacity = 1.0f;
    enum class AlphaMode { None, Blend, Additive, Multiply };
    AlphaMode alphaMode = AlphaMode::None;

    // --- Mesh editing primitives ---
    void translate(float dx, float dy, float dz);
    void scale(float factor);
    void setVertex(int index, const Vector3& v);
    Vector3 getVertex(int index) const;
    void setUV(int index, const Vector2& uv);
    Vector2 getUV(int index) const;
    void addVertex(const Vector3& v, const Vector2& uv, const Color4& c);
    void removeVertex(int index);
    void recalculateNormals();
    void extrudeFace(int faceIndex, float distance);
    void bevelFace(int faceIndex, float amount);
};

struct NifParticleSystemSettings {
    float emissionRate = 20.0f;
    float lifetime = 1.0f;
    float lifetimeRandom = 0.0f;
    float speed = 1.0f;
    float speedRandom = 0.0f;
    float spread = 0.0f;
    float gravityStrength = 0.0f;
    float startSize = 1.0f;
    float startSizeRandom = 0.0f;
    float endSize = 0.0f;
    float endSizeRandom = 0.0f;
    float emitRadius = 0.0f;
    float emitAngle = 3.14159f;
    Vector3 emitterPosition = {0, 0, 0};
    Vector3 emitterDirection = {0, 0, 1};
    QString texturePath;
    quint32 numColumns = 1;
    quint32 numRows = 1;
    quint32 rendererType = 0;
    bool additiveBlending = false;
    bool alphaTest = false;
    float startColorR = 1.0f, startColorG = 1.0f, startColorB = 1.0f, startColorA = 1.0f;
    float endColorR = 1.0f, endColorG = 1.0f, endColorB = 1.0f, endColorA = 0.0f;
};

struct Node {
    NodeTransform transform;

    QString name;
    QVector<Node*> children;
    QVector<TriShape> shapes;
    QVector<CollisionShape> collisionShapes;
    QVector<NifParticleSystemSettings> particleSystems;

    QVector<NiKeyframeController> animations;
    bool hasAnimation = false;

    // LOD data
    bool isLODNode = false;
    float lodMinScreenSize = 0.0f;
    float lodMaxScreenSize = 1e30f;
    QVector<float> lodMinScreens;
    QVector<float> lodMaxScreens;

    // Billboard data
    bool isBillboardNode = false;
    quint32 billboardMode = 0;

    TransformKeyframe getInterpolatedFrame(float time) const;

    ~Node() {
        for (auto child : children) {
            delete child;
        }
        children.clear();
    }
};

// Decoded Starfield .mesh stream (BSMeshData): the vertex payload that
// shipped BSGeometry blocks reference externally (meshes live in BA2s).
// Layout from NifSkope's #STF# definitions, validated by exact full-buffer
// consumption against a shipped mesh. Bone weight encoding is still
// unverified (no skinned mesh available loose), so weights stay raw.
struct BsMeshBoneWeight {
    quint16 bone = 0;
    quint16 weightRaw = 0;
};

struct BsMeshData {
    quint32 version = 0;
    float vertexScale = 1.0f;
    quint32 weightsPerVertex = 0;
    QVector<Vector3> vertices;    // short * vertexScale / 65536 (unit rule
                                  // verified against NIF bounds on two scales)
    QVector<Vector2> uvs;         // half floats
    QVector<Vector2> uv2;         // second channel, may be empty
    QVector<Color4> colors;       // BGRA bytes / 255, may be empty
    QVector<Vector3> normals;     // packed 10-10-10-2, may be empty
    QVector<Vector3> tangents;    // packed 10-10-10-2, may be empty
    QVector<quint32> triangles;   // flat index triples
    QVector<BsMeshBoneWeight> weights;
};

// Parses a .mesh byte buffer. False on any structural surprise (sizes,
// counts, trailing bytes) — never a partial mesh.
bool parseBsMeshData(const QByteArray& bytes, BsMeshData& out);

// Resolves the external .mesh paths shipped BSGeometry blocks carry
// against the game's mesh BA2s, with a process-wide archive cache (opening
// multi-GB archives per NIF load would dominate). Not thread-safe; NIF
// loads run on the main thread.
class MeshArchiveResolver {
public:
    // Builds a resolver for the install containing this NIF (walks up from
    // the NIF's directory to the Data dir, opens *Meshes*.ba2). Always
    // usable; simply finds no archives when there are none.
    static MeshArchiveResolver forNif(const QString& nifPath);

    bool hasArchives() const;
    // Raw .mesh bytes for a NIF mesh path (hash form "h1\\h2", or a plain
    // name resolved loosely and by archive search). Empty when
    // unresolvable. Results are cached per path.
    QByteArray meshBytes(const QString& meshPath);

private:
    bool addArchive(const QString& ba2Path);
    const QHash<QString, quint32>* nameIndexFor(const QString& ba2Path);

    QString m_dataDir;
    QMap<QString, std::shared_ptr<Ba2Archive>> m_archives;
    QMap<QString, QHash<QString, quint32>> m_nameIndex;
    QHash<QString, QByteArray> m_bytesCache;
};

class NifParser {
public:
    ~NifParser();

    bool load(const QString& fileName, const QString& skeletonPath = QString());
    bool save(const QString& fileName) const;

    // Starfield BSSkin bones carry names, not node refs, so a skinned shape
    // loads with named-but-unresolved bones and renders rigid. This loads an
    // external skeleton NIF, merges its node tree under ours (so the
    // viewport's rest-pose walk captures each bone's bind inverse), and
    // resolves skin-bone names to those nodes. Returns true if it loaded.
    bool attachSkeleton(const QString& skeletonPath);

    // Mounts an OMOD attachment NIF onto this NIF using matching
    // BSConnectPoint::Parents / BSConnectPoint::Children sockets (or under the
    // root node when the attachment is authored in weapon-root coordinates).
    bool attachCompositeNif(const QString& attachmentPath);

    const QVector<ConnectPoint>& connectPoints() const { return m_connectPoints; }
    void setConnectPoints(const QVector<ConnectPoint>& pts) { m_connectPoints = pts; }
    const QStringList& childConnectPoints() const { return m_childConnectPoints; }
    void setChildConnectPoints(const QStringList& pts) { m_childConnectPoints = pts; }

    Node* getRoot() const { return root; }
    void setRoot(Node* r) { root = r; }

    quint32 getVersion() const { return m_version; }
    void setVersion(quint32 v) { m_version = v; }
    QString getVersionString() const;

    // Why the last load() failed. Empty after a successful load. Without it a
    // rejected shipped NIF is indistinguishable from an empty one.
    QString lastError() const { return m_lastError; }
    void setLoadError(const QString& e) { m_lastError = e; }

    // External mesh references recorded by the Gamebryo reader: Starfield
    // BSGeometry blocks point at .mesh files (shipped inside BA2 archives),
    // so a static NIF loads as a named node hierarchy with these paths and
    // zero local vertices until the mesh streams are available.
    const QStringList& externalMeshRefs() const { return m_externalMeshes; }
    void setExternalMeshRefs(const QStringList& refs) { m_externalMeshes = refs; }

    // --- Whole-tree editing helpers ---
    void translateAll(float dx, float dy, float dz);
    void scaleAll(float factor);
    int totalVertexCount() const;
    int shapeCount() const;

    // --- Animation metadata ---
    float getAnimationDuration() const;
    int getAnimationClipCount() const;
    QString getAnimationClipName(int index) const;
    QVector<NiKeyframeController> getAllAnimationControllers() const;
    QVector<AnimationClip> getAnimClips() const;

private:
    bool loadFile(const QString& fileName);
    // The invented "NNIF" dialect: last resort after both shipped-container
    // readers rejected the file.
    bool loadDialectFile(const QString& fileName);
    bool parseHeader(QDataStream& stream, quint32* parsedVersion = nullptr);
    bool writeHeader(QDataStream& stream, const QString& fileName) const;
    void writeShape(QDataStream& stream, const TriShape& shape) const;
    void writeNodeTree(QDataStream& stream, const Node* node) const;
    bool readNodeTree(QDataStream& stream, Node*& node);
    bool readShape(QDataStream& stream, TriShape& shape);

    Node* root = nullptr;
    quint32 m_version = 0;
    QStringList m_externalMeshes;
    QVector<ConnectPoint> m_connectPoints;
    QStringList m_childConnectPoints;
    QString m_lastError;
};

} // namespace Nif

#endif // NIFPARSER_HPP
