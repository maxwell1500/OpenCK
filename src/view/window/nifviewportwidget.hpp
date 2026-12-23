#ifndef NIFVIEWPORTWIDGET_HPP
#define NIFVIEWPORTWIDGET_HPP

#include <QWidget>
#include <memory>
#include <QMap>
#include <QMatrix4x4>
#include <QVector3D>
#include <functional>

#include "gizmomath.hpp"
#include "../../model/tools/primitivemeshgenerator.hpp"

class QOpenGLWidget;
class QOpenGLFunctions;
class QOpenGLShaderProgram;
class QOpenGLBuffer;
class QOpenGLVertexArrayObject;

class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QSplitter;
class QSlider;
class QComboBox;
class QPushButton;
class QTimer;
class QKeyEvent;
class QSpinBox;
class QDoubleSpinBox;
class QActionGroup;
class QAction;

#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLTexture>

class NifAnimationState;
struct ParticleSystemData;
class NifAnimation;
class ParticleSystem;
class ParticleRenderer;

struct ViewportCellRef {
    QVector3D position;
    bool enabled = true;
    int dataIndex = -1;                              // index into Data refrCollection, -1 if not backed
    float rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;     // radians (matches RefrRecord on-disk)
    float scale = 1.0f;
    quint32 formId = 0;                              // Placed reference form ID (0 if unset)
    quint32 baseFormId = 0;                          // Base record form ID (STAT, FURN, DOOR, etc.)
    QString modelPath;                               // Relative NIF mesh path
};

namespace Nif {
class NifParser;
struct Node;
struct TriShape;
struct CollisionShape;
}

struct OverlayVertex {
    QVector3D position;
    QVector3D color;
};

struct OverlayVBO {
    QOpenGLBuffer buffer{QOpenGLBuffer::VertexBuffer};
    int vertexCount = 0;
    bool dirty = true;
    unsigned int primitiveMode = 0x0004; // GL_TRIANGLES
    QVector<OverlayVertex> pending;      // CPU verts staged by handlers, built in paintGL
    float alpha = 1.0f;                  // overlay opacity (semi-transparent passes use < 1)

    ~OverlayVBO() { clear(); }
    void stage(const QVector<OverlayVertex>& vertices, unsigned int mode);   // CPU only, marks dirty
    void build(const QVector<OverlayVertex>& vertices, unsigned int mode = 0x0004);
    void draw(QOpenGLShaderProgram* shader, const QMatrix4x4& mvp);
    void clear();
};
struct TerrainVertex {
    QVector3D position;
    QVector3D normal;
    QVector2D texCoord;
    QVector3D color;
};

struct TerrainMeshVBO {
    QOpenGLBuffer buffer{QOpenGLBuffer::VertexBuffer};
    int vertexCount = 0;
    bool dirty = true;
    QVector<TerrainVertex> pending;

    ~TerrainMeshVBO() { clear(); }
    void stage(const QVector<TerrainVertex>& vertices);
    void build(const QVector<TerrainVertex>& vertices);
    void draw(QOpenGLShaderProgram* shader, const QMatrix4x4& mvp,
              const QVector3D& lightDir, const QVector3D& lightColor, float ambient,
              QOpenGLTexture* tex);
    void clear();
};
struct CellModel;

// Defined in the .cpp: the QOpenGLWidget child that owns initializeGL/resizeGL/
// paintGL for this viewport.
class ViewportGL;

class NifViewportWidget : public QWidget

{
    Q_OBJECT
    friend class ViewportGL;

public:
    explicit NifViewportWidget(QWidget* parent = nullptr);
    ~NifViewportWidget();

    // False when the file exists but no reader understood it; lastLoadError()
    // then says why. A false return leaves the previous mesh untouched.
    bool loadNif(const QString& fileName);
    /// Loads a primary NIF and attaches one or more OMOD attachment NIFs via
    /// BSConnectPoint sockets before building the viewport mesh.
    bool loadCompositeNif(const QStringList& fileNames);
    QString lastLoadError() const { return mLastLoadError; }
    QString lastRenderError() const { return m_lastRenderError; }
    QOpenGLWidget* viewportChild() const { return glWidget; }
    // Integration-test view of the per-viewport cell-model cache (see test_viewport_render):
    // GL buffers belong to one widget only, so two widgets must map one asset to
    // distinct objects.
    int cellModelsLoaded() const { return m_cellModelCache.size(); }
    int cellModelsOnGpu() const;
    quint64 cellModelHandleFor(const QString& modelPath);
    void clear();

    bool saveNif(const QString& fileName);
    void exportNif();
    static QImage loadTextureImage(const QString& path);
    void translateMesh(float dx, float dy, float dz);
    void scaleMesh(float factor);
    void refreshMesh();
    int vertexCount() const;
    int triangleCount() const;
    QString currentFile() const { return currentNifFile; }

signals:
    void refSelected(int dataIndex);
    void refHovered(int dataIndex);
    void refTransformPreview(int dataIndex, const QVector3D& position,
                             const QVector3D& rotation, float scale);
    void refTransformCommitted(int dataIndex, const QVector3D& position,
                               const QVector3D& rotation, float scale);
    // Requested from the viewport (F key / Ctrl+D); MainWindow owns the
    // document and performs the atomic write-back.
    void dropSelectionToGroundRequested();
    void duplicateSelectionRequested();
    void deleteSelectionRequested();
    void refDoubleClicked(quint32 baseFormId, int dataIndex);
    void objectDroppedIntoCell(quint32 baseFormId, const QString& editorId, const QVector3D& worldPos);
    void displayFlagsChanged();
    void multiSelectionChanged(const QVector<int>& dataIndices);
    void openInBlenderRequested();
    void openInBlenderLiveSyncRequested();
    void viewportHintMessage(const QString& message);
public:
    void setSelectedRefIndex(int index);
    void setSelectedRefByDataIndex(int dataIndex);
    int selectedRefIndex() const { return mSelectedRefIndex; }
    QVector<int> selectedRefIndices() const { return mSelectedRefIndices; }
    bool isRefSelected(int index) const { return mSelectedRefIndices.contains(index); }
    void setSelectedRefIndices(const QVector<int>& indices);
    void selectMarqueeRect(const QRect& rect);
    void focusOnReference(const QVector3D& gameUnitsPos);
    void clearSelection();
protected:
    void paintGlScene();
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool eventFilter(QObject* obj, QEvent* event) override;
public:
    void updateCamera();
    void onFilterChanged(int index);
    void toggleHierarchy();
    void setSelectedShapeByName(const QString& name);

    // Camera nudges. Shared by every continuous input source (gamepad axes,
    // trackpad drag, keyboard nudge) so they all move the camera the same way
    // and stay redraw-scaling in one place. Values are in view-space units.
    void nudgeCamera(float dx, float dy, float dz);
    void orbitCamera(float pitchDeltaDeg, float yawDeltaDeg);
    void zoomCamera(float factor);
    void resetCamera();

    const Nif::NifParser* getNifParser() const;

    void setNavmeshData(const QVector<QVector3D>& triangles);
    void setNavmeshOverlayVisible(bool visible);
    bool isNavmeshOverlayVisible() const { return navmeshEnabled; }
    int navmeshTriangleCount() const { return navmeshTriangles.size() / 3; }
    void setNpcSpawnMarkers(const QVector<QVector3D>& markers);
    const QVector<QVector3D>& npcSpawnMarkers() const { return m_npcSpawnMarkers; }
    void setNavmeshTopologyData(const QVector<QVector3D>& vertices,
                                const QVector<QVector3D>& triangleFaces,
                                const QVector<QVector3D>& regularEdges,
                                const QVector<QVector3D>& coverEdges,
                                const QVector<QVector3D>& portalEdges,
                                const QVector<QVector3D>& waterEdges,
                                const QVector<QVector3D>& disconnectedFaces);
    void setPathData(const QVector<QVector3D>& waypoints);
    void highlightNavmeshTriangle(int index);
    void setSelectedNavmeshVertex(int index);
    void setSelectedNavmeshEdge(int v0, int v1);
    void setSelectedNavmeshTriangle(int index);
    int selectedNavmeshVertex() const { return mSelectedNavmeshVertex; }
    int selectedNavmeshTriangle() const { return mHighlightedTriangle; }
    void setCellReferences(const QVector<ViewportCellRef>& refs);
    int cellReferenceCount() const { return cellReferences.size(); }
    const QVector<ViewportCellRef>& cellReferencesList() const { return cellReferences; }
    void setDataDir(const QString& dir);
    QString dataDir() const { return mDataDir; }
    struct TerrainTileInput {
        qint32 cellX = 0;
        qint32 cellY = 0;
        float baseHeight = 0.0f;
        const qint8 (*heightData)[33] = nullptr;
        bool isDecoded = false;
        float decodedHeights[33][33] = {};
    };
    void setTerrainRing(qint32 centerCellX, qint32 centerCellY, const QVector<TerrainTileInput>& ring, float cellUnits = 4096.0f);
    void setTerrainHeightData(qint32 cellX, qint32 cellY, float baseHeight, const qint8 heightData[33][33]);
    void clearTerrain();
    void setWaterPlane(bool enabled, float waterHeight, qint32 cellX = 0, qint32 cellY = 0, float cellUnits = 4096.0f);
    void setTerrainTexture(const QString& texturePath);
    QString terrainTexturePath() const { return m_terrainTexturePath; }
    float terrainHeightAt(float worldX, float worldY, float defaultZ = 0.0f) const;
    bool hasTerrain() const { return m_terrain.hasTerrain; }
    // Renders a standalone preview primitive (cube/cylinder/plane/sphere)
    // centered at the origin, replacing any loaded NIF mesh display.
    void showPreviewPrimitive(PrimitiveMeshGenerator::Type type, float size = 1.0f);
    void clearPreviewPrimitive();
    bool isShowingPreviewPrimitive() const;

    void updateParticleSystem(const ParticleSystemData* data);

    // GPU skinning (§8.1): deform skinned shapes in the vertex shader from
    // rest vertices + per-vertex bone index/weight attributes and a per-shape
    // bone-matrix uniform array, instead of the CPU path. Falls back to CPU
    // for shapes that exceed the uniform budget. Toggling forces a rebuild.
    void setGpuSkinningEnabled(bool on);
    bool gpuSkinningEnabled() const { return gpuSkinning; }

    enum class ViewportMode { SceneEditor, AssetPreview };
    void setViewportMode(ViewportMode mode);
    ViewportMode viewportMode() const { return m_viewportMode; }

    enum class EditMode { Select, Move, Rotate, Scale };
    void setEditMode(EditMode mode);
    EditMode editMode() const { return mEditMode; }

    void setSnapToGrid(bool enabled);
    bool isSnapToGrid() const { return mSnapToGrid; }
    void setSnapToAngle(bool enabled);
    bool isSnapToAngle() const { return mSnapToAngle; }
    void setGridSnap(bool enabled, float step = 16.0f);
    bool gridSnapEnabled() const { return mSnapToGrid; }
    float gridSnapStep() const { return static_cast<float>(mSnapGridSize); }
    void setAngleSnap(bool enabled, float degrees = 15.0f);
    bool angleSnapEnabled() const { return mSnapToAngle; }
    float angleSnapDegrees() const { return mSnapAngleDegrees; }
    bool dropSelectedToGround();
    void setViewportHintOverlayEnabled(bool enabled);
    bool isViewportHintOverlayEnabled() const { return m_viewportHintOverlayEnabled; }

    void setWireframeMode(bool enabled);
    bool isWireframeMode() const { return wireframeMode; }
    void setGridEnabled(bool enabled);
    bool isGridEnabled() const { return gridEnabled; }
    void setGridHeight(float height);
    float gridHeight() const { return mGridHeight; }
    void setBoundsEnabled(bool enabled);
    bool isBoundsEnabled() const { return boundsEnabled; }
    void setCollisionEnabled(bool enabled);
    bool isCollisionEnabled() const { return collisionEnabled; }
    void setSkyEnabled(bool enabled);
    bool isSkyEnabled() const { return m_skyEnabled; }

    enum class TimeOfDay {
        Noon,       // Bright midday sun
        Morning,    // Warm golden dawn
        Sunset,     // Dusk / orange sunset
        Night       // Cool blue moonlight
    };

    void setTimeOfDay(TimeOfDay tod);
    TimeOfDay timeOfDay() const { return mTimeOfDay; }
    void setDefaultLightingEnabled(bool enabled);
    bool isDefaultLightingEnabled() const { return mDefaultLighting; }
    void setCellLighting(const QVector3D& ambientColor, const QVector3D& dirColor, const QVector3D& dir);
    void resetViewToObject();
    // Re-frames whatever is currently shown (loaded NIF or preview primitive)
    // so it fills the viewport. The preview camera sizes its ortho window to the
    // mesh's bounding sphere, so this is a zoom reset plus a recenter.
    void zoomToFit();

    void setCameraSpeedMultiplier(float mult) { m_cameraSpeedMultiplier = mult; }
    float cameraSpeedMultiplier() const { return m_cameraSpeedMultiplier; }
    /// Current free-fly camera position, in game units.
    QVector3D cameraPosition() const { return cameraPos; }
    /// Sets the free-fly viewport camera from a Z-up game-unit position and
    /// engine-style Y-up aim angles (radians) such as a PIE exit pose.
    void setFreeCameraPose(const QVector3D& gameUnitsPos, float yawRadians, float pitchRadians);
    float freeCameraYawRadians() const;
    float freeCameraPitchRadians() const;

    /// Live camera / selected-reference position shown in the render toolbar.
    QString coordinateReadout() const;

    // ─── Playable First-Person Runtime Hooks ─────────────────────────────────
    struct TracerBeam {
        QVector3D start;
        QVector3D end;
        QVector3D color = QVector3D(1.0f, 0.7f, 0.2f);
    };

    void setFirstPersonCameraEnabled(bool enabled);
    bool isFirstPersonCameraEnabled() const { return m_firstPersonMode; }
    void setFirstPersonPose(const QVector3D& eyePos, float yawDeg, float pitchDeg);
    QVector3D firstPersonPosition() const { return m_fpsEyePos; }
    float firstPersonYaw() const { return m_fpsYawDeg; }
    float firstPersonPitch() const { return m_fpsPitchDeg; }

    bool computeRefWorldBounds(int refIndex, QVector3D& minOut, QVector3D& maxOut) const;
    bool setCellRefVisible(quint32 formId, bool visible);
    bool setCellRefTransform(quint32 formId, const QVector3D& pos, const QVector3D& rot);
    void setTracerBeams(const QVector<TracerBeam>& beams);

    using RuntimeEventFilter = std::function<bool(QEvent*)>;
    void setRuntimeEventFilter(RuntimeEventFilter filter);

private:
    void setupOpenGL();
    void buildMesh();
    void buildMeshFromNode(Nif::Node* node, const QMatrix4x4& parentTransform);
    void renderMesh();
    void setupShaders();
    void clearTextures();
    void ensureTexture(int index, const QString& path);
    // Same load-and-cache, into a separate array so an alpha mask does not take
    // the albedo's slot for its shape.
    void ensureTextureIn(QVector<QOpenGLTexture*>& cache, int index, const QString& path);
    void ensureDefaultTexture();
    void applyFilterToTexture(QOpenGLTexture& tex);

    void buildHierarchyTree();
    void populateTreeItem(QTreeWidgetItem* parentItem, Nif::Node* node, const QMatrix4x4& parentTransform);
    void updateNodeMetadata();
    void drawNodeAxis(const QMatrix4x4& mvp);

    QOpenGLWidget* glWidget;

    // Per-viewport cell-model cache: GL handles must never be shared between two
    // QOpenGLWidget contexts (the old process-global cache did), and a failed
    // upload keeps gpuReady false so the next paint retries it.
    QHash<QString, CellModel*> m_cellModelCache;
    bool m_flushCellModels = false;
    void flushCellModelCache();
    bool m_filterDirty = false;   // textures rebuilt in renderMesh, on next paint
    std::unique_ptr<Nif::NifParser> nifParser;

    QString currentNifFile;
    QString nifFileDir;
    QString mLastLoadError;
    QString m_lastRenderError;

    QOpenGLShaderProgram* shaderProgram;
    QOpenGLShaderProgram* m_overlayShader = nullptr;
    QOpenGLBuffer vbo;
    QOpenGLBuffer ibo;
    QOpenGLVertexArrayObject vao;

    QVector<QVector3D> vertices;
    QVector<QVector3D> normals;
    QVector<QVector2D> uvs;
    QVector<unsigned int> indices;
    bool meshBuilt;
    bool m_meshDirty = true;

    QVector<QPair<int, int>> shapeIndexRanges;
    QVector<QColor> shapeBaseColors;
    QVector<QString> shapeTexturePaths;
    // Alpha-cutout masks for alpha-only decals, resolved from the same .mat.
    // Parallel to shapeTexturePaths: entry is empty unless the shape has no
    // albedo and its material supplies an opacity map.
    QVector<QString> shapeAlphaMaskPaths;
    QVector<QOpenGLTexture*> shapeMaskTextures;
    QVector<QString> shapeRoughnessPaths;
    QVector<QOpenGLTexture*> shapeRoughnessTextures;
    QVector<QString> shapeMetalnessPaths;
    QVector<QOpenGLTexture*> shapeMetalnessTextures;
    QVector<QOpenGLTexture*> shapeTextures;
    QVector<int> shapeAlphaModes;
    QVector<float> shapeOpacity;
    QVector<QVector3D> shapeSpecularColors;
    QVector<float> shapeSpecularExponents;
    QVector<QVector3D> shapeEmissionColors;
    QVector<QPair<QVector3D, QVector3D>> shapeBounds;
    QVector<QString> shapeNames;
    QOpenGLTexture* defaultTexture = nullptr;
    bool texturesBuilt;

    // Bounding sphere of the loaded mesh in view space, so the preview can
    // frame the object instead of assuming it is a particular size. Starfield
    // NIFs are ~2-3 units across, so scaling them to a 50-unit ortho window
    // pins them to a single pixel.
    QVector3D m_modelCentre = QVector3D(0.0f, 0.0f, 0.0f);
    float m_modelRadius = 0.0f;

    float rotationX, rotationY;
    float zoom;
    QVector3D cameraPos;
    bool dragging;
    QPoint lastMousePos;

    int selectedShape;
    bool highlightEnabled;

    enum class TexFilter { Linear, Nearest, Mipmap };
    TexFilter currentFilter = TexFilter::Linear;
    bool wireframeMode = false;
    bool gridEnabled = false;
    float mGridHeight = 0.0f;
    bool axisEnabled = false;
    bool boundsEnabled = false;

    bool collisionEnabled = false;
    float m_cameraSpeedMultiplier = 1.0f;
    bool m_skyEnabled = false;
    TimeOfDay mTimeOfDay = TimeOfDay::Noon;
    bool mDefaultLighting = true;
    QVector3D mLightDir = QVector3D(0.4f, 1.0f, 0.3f);
    QVector3D mLightColor = QVector3D(1.0f, 0.98f, 0.92f);
    float mAmbientStrength = 0.65f;
    QColor mSkyColor = QColor(107, 153, 217);
    bool navmeshEnabled = false;
    QVector<QVector3D> navmeshTriangles;
    QVector<QVector3D> navmeshVertices;
    QVector<QVector3D> navmeshRegularEdges;
    QVector<QVector3D> navmeshCoverEdges;
    QVector<QVector3D> navmeshPortalEdges;
    QVector<QVector3D> navmeshWaterEdges;
    QVector<QVector3D> navmeshDisconnectedFaces;
    QVector<QVector3D> m_npcSpawnMarkers;
    int mHighlightedTriangle = -1;
    int mSelectedNavmeshVertex = -1;
    QPair<int, int> mSelectedNavmeshEdge = { -1, -1 };
    bool pathEnabled = false;
    QVector<QVector3D> pathWaypoints;

    bool cellGridEnabled = false;
    QVector3D cellOrigin;
    QVector<ViewportCellRef> cellReferences;

    OverlayVBO m_navmeshVBO;
    OverlayVBO m_gridVBO;
    OverlayVBO m_bboxVBO;
    OverlayVBO m_pathVBO;
    OverlayVBO m_highlightTriVBO;
    OverlayVBO m_navmeshEdgesVBO;
    OverlayVBO m_navmeshCoverEdgesVBO;
    OverlayVBO m_navmeshPortalEdgesVBO;
    OverlayVBO m_navmeshWaterEdgesVBO;
    OverlayVBO m_navmeshVerticesVBO;
    OverlayVBO m_navmeshDisconnectedVBO;
    OverlayVBO m_npcSpawnVBO;
    OverlayVBO m_collisionVBO;
    OverlayVBO m_axisVBO_R, m_axisVBO_G, m_axisVBO_B;
    OverlayVBO m_cellGridVBO;
    OverlayVBO m_cellRefVBO;
    OverlayVBO m_cellRefSolidVBO;
    OverlayVBO m_nodeAxisVBO_R, m_nodeAxisVBO_G, m_nodeAxisVBO_B;
    OverlayVBO m_terrainSolidVBO;
    TerrainMeshVBO m_terrainMeshVBO;
    QOpenGLShaderProgram* m_terrainShader = nullptr;
    QOpenGLTexture* m_terrainTexture = nullptr;
    QString m_terrainTexturePath;
    OverlayVBO m_terrainWireVBO;
    OverlayVBO m_waterSolidVBO;
    OverlayVBO m_primitiveVBO;
    OverlayVBO m_marqueeVBO;

    struct ViewportTerrain {
        bool hasTerrain = false;
        qint32 centerCellX = 0;
        qint32 centerCellY = 0;
        qint32 cellX = 0;
        qint32 cellY = 0;
        float baseHeight = 0.0f;
        float heightGrid[33][33] = {};
        struct Tile {
            bool active = false;
            qint32 cellX = 0;
            qint32 cellY = 0;
            float baseHeight = 0.0f;
            float heights[33][33] = {};
        };
        Tile tiles[3][3] = {};
        bool hasWater = false;
        float waterHeight = 0.0f;
        qint32 waterCellX = 0;
        qint32 waterCellY = 0;
        float cellUnits = 4096.0f;
    };
    ViewportTerrain m_terrain;

    QSplitter* mainSplitter;
    QTreeWidget* hierarchyTree;
    QLabel* nodeInfoLabel;
    bool hierarchyVisible;

    Nif::Node* selectedNode;
    QMap<Nif::Node*, QMatrix4x4> nodeCumulativeTransforms;
    QVector<Nif::Node*> shapeOwnerNode;

    // Per-vertex skinning state (REMAINING.md §8.1), parallel to
    // shapeIndexRanges. shapeSources points back into the parser model so
    // bind poses can be captured after the rest-pose walk completes.
    struct ShapeSkinBone { Nif::Node* bone = nullptr; QMatrix4x4 bindInverse; };
    struct ShapeSkinWeight { int localVertex = 0; int bone = 0; float weight = 0.0f; };
    QVector<QPair<int, int>> shapeVertexRanges;   // (vertexOffset, vertexCount)
    QVector<QPair<Nif::Node*, int>> shapeSources; // (owner node, shape index)
    QVector<QVector<ShapeSkinBone>> shapeSkinBones;
    QVector<QVector<ShapeSkinWeight>> shapeSkinWeights;

    // GPU skinning: per-shape bone palettes for the current frame (owner *
    // boneWorld * bindInverse), parallel to shapeSkinBones. Empty when the
    // shape renders rigid or via the CPU path.
    static constexpr int kMaxGpuBones = 128;
    QVector<QVector<QMatrix4x4>> shapeSkinPalettes;
    bool gpuSkinning = true;
    bool gpuSkinnable(int shapeIdx) const;
    void computeSkinPalettes(int shapeIdx, const QMatrix4x4& ownerXform);

    QComboBox* m_shapePickerCombo = nullptr;
    QComboBox* m_cameraPresetCombo = nullptr;
    QLabel* m_pivotInfoLabel = nullptr;
    OverlayVBO m_pivotVBO;
    QVector3D m_pivotPosition;
    QVector<OverlayVertex> m_pivotVerts;
    bool m_pivotVisible = false;

    NifAnimationState* animState;
    NifAnimation* nifAnimData;
    QSlider* animTimeline;
    QLabel* animTimeLabel;
    QLabel* animClipLabel;
    QComboBox* animSpeedCombo;
    QComboBox* animClipCombo;
    QPushButton* animPlayBtn;
    QPushButton* animStopBtn;
    QPushButton* animLoopBtn;
    QWidget* animToolbar;
    bool animDraggingSlider;

    QComboBox* animBlendClipCombo = nullptr;
    QSlider* animBlendWeightSlider = nullptr;
    QLabel* animBlendWeightLabel = nullptr;
    QWidget* animBlendToolbar = nullptr;

    void setupAnimToolbar();
    void setupParticleToolbar();
    QString formatAnimTime(float seconds) const;
    void initAnimationState();
    void initParticleSystems();
    void applyAnimationFrame();
    void applySkinnedShape(int shapeIdx, const QMatrix4x4& ownerXform,
                           QVector<bool>& normalTransformed);
    void populateShapePicker();
    void rebuildPivot();
    void updatePivotInfo();
    void updateCoordinateReadout();

    QVector<QVector3D> restVertices;
    QVector<QVector3D> restNormals;

    ParticleSystem* m_particleSystem = nullptr;
    ParticleRenderer* m_particleRenderer = nullptr;
    QPushButton* m_particlePlayBtn = nullptr;
    QPushButton* m_particleStopBtn = nullptr;
    QWidget* m_particleToolbar = nullptr;

    ViewportMode m_viewportMode = ViewportMode::SceneEditor;
    QWidget* m_viewportBar = nullptr;
    QAction* m_snapMenuAction = nullptr;
    QAction* m_meshMenuAction = nullptr;
    EditMode mEditMode = EditMode::Select;
    QActionGroup* mEditModeGroup = nullptr;
    QAction* mActionSelect = nullptr;
    QAction* mActionMove = nullptr;
    QLabel* m_coordLabel = nullptr;
    QLabel* m_emptyHintLabel = nullptr;
    QLabel* m_hintOverlayLabel = nullptr;
    bool m_viewportHintOverlayEnabled = false;
    QAction* mActionRotate = nullptr;
    QAction* mActionScale = nullptr;
    QAction* mActionSnapGrid = nullptr;
    QAction* mActionSnapAngle = nullptr;
    QSpinBox* mSnapAngleSpin = nullptr;
    QDoubleSpinBox* mSnapGridSpin = nullptr;
    bool mSnapToGrid = false;
    bool mSnapToAngle = false;
    int mSnapAngleIncrement = 15;
    float mSnapAngleDegrees = 15.0f;
    double mSnapGridSize = 1.0;
    void updateHintOverlay();

    int mSelectedRefIndex = -1;
    // Multi-selection: Shift+Click toggles membership; drag with no hit starts
    // a screen-space rectangle that selects every reference inside it.
    QVector<int> mSelectedRefIndices;
    int mHoverRefIndex = -1;
    bool mMarqueeSelecting = false;
    QPoint mMarqueeStart;
    QPoint mMarqueeCurrent;
    bool mGizmoDragging = false;
    int mGizmoAxis = -1;                 // 0=X, 1=Y, 2=Z, -1=none
    int mHoverAxis = -1;
    QPoint mGizmoStartScreen;
    QPointF mGizmoStartValue;            // per-axis float at drag start
    QVector3D mGizmoStartPos;            // world-space ref position at drag start
    float mGizmoStartRotRad[3] = {0,0,0};
    float mGizmoStartScale = 1.0f;
    OverlayVBO m_translateGizmoVBO;
    OverlayVBO m_rotateGizmoVBO;
    OverlayVBO m_scaleGizmoVBO;

    void buildTranslateGizmo(float len, const QVector3D& origin, int highlightAxis);
    void buildRotateGizmo(float len, const QVector3D& origin, int highlightAxis);
    void buildScaleGizmo(float len, const QVector3D& origin, int highlightAxis);
    int pickGizmoAxis(const QPoint& pos, const gizmo::ViewTransform& t);
    // Rotation matrix mapping a reference's local axes to world axes (same
    // XYZ Euler order RefrRecord uses on disk), plus the world-space OBB of
    // the reference: marker radius when no base mesh is known, otherwise the
    // base mesh bounds transformed by rotation and scale.
    static QMatrix4x4 refRotationMatrix(const ViewportCellRef& ref);
    QPair<QVector3D, QVector3D> refObb(const ViewportCellRef& ref) const;   // reads the per-viewport cache, so not static
    bool uploadCellModelGpu(CellModel& model, const QString& nifDir);
    CellModel* getOrLoadCellModel(const QString& modelPath);
    int pickRefMarker(const QPoint& pos, const gizmo::ViewTransform& t);
    void applyGizmoDrag(const QPoint& currentPos);
    QString mDataDir;
    void commitGizmoDrag();
    gizmo::ViewTransform currentViewTransform() const;

    // First-person runtime state
    bool m_firstPersonMode = false;
    QVector3D m_fpsEyePos{0.0f, 0.0f, 148.0f};
    float m_fpsYawDeg = 0.0f;
    float m_fpsPitchDeg = 0.0f;
    bool m_savedViewportBarVisible = true;
    bool m_savedCoordLabelVisible = true;
    bool m_savedAnimToolbarVisible = false;
    bool m_savedAnimBlendToolbarVisible = false;
    bool m_savedParticleToolbarVisible = false;
    QVector<TracerBeam> m_tracerBeams;
    OverlayVBO m_tracerVBO;
    RuntimeEventFilter m_runtimeEventFilter;
    const QEvent* m_declinedRuntimeEvent = nullptr;
    bool tryRuntimeEventFilter(QEvent* event);
};

#endif // NIFVIEWPORTWIDGET_HPP
