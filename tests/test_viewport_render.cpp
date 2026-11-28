// Viewport renderer gate: the real QOpenGLWidget child (ViewportGL) inside a
// presented window, GLSL 1.30 program sources, and a grabbed framebuffer that
// shows mesh pixels — not just the clear color or a single fallback block.
#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QtOpenGLWidgets/QOpenGLWidget>
#include <QDirIterator>
#include <QImage>
#include <QOpenGLContext>
#include <QSet>
#include <QStringList>

#include "../../src/view/window/nifviewportwidget.hpp"
#include "../../src/model/world/data.hpp"
#include "../../src/model/world/ckid.hpp"
#include "../../src/model/doc/messages.hpp"
#include "../../libs/files/esm/Tes3record.hpp"
#include <QSet>
#include <cmath>
#include "../../libs/files/esm/tes3datalayout.hpp"

// Declared minimum: desktop GL 3.0 with GLSL 1.30. Below it the gate fails with
// a diagnostic; it never skips and never substitutes primitives.

static QString firstMeshUnder(const QString& root)
{
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    QStringList found;
    while (it.hasNext()) {
        const QString entry = it.next();
        if (entry.toLower().endsWith(QStringLiteral(".nif")))
            found.append(entry);
    }
    found.sort();
    return found.isEmpty() ? QString() : found.first();
}

class TestViewportRender : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void glContextMeetsDeclaredMinimum();
    void rendersRealMeshToFramebuffer();
    void cellRefsBeforeFirstPaintDrawsMesh();
    void twoViewportsIndependentGpuHandles();
    void tesDataDrivenCellDrawsTexturedMeshes();
    void exteriorWorldspaceDrawsTerrainAndMeshes();
};

// Presented host window: the GL child only paints and binds a context once the
// window is on screen, so every gate below needs the show()/qWait pair.
#define VIEWPORT_HOST_BEGIN() \
    QWidget host; \
    NifViewportWidget viewport(&host); \
    host.resize(560, 420); \
    host.show(); \
    QTest::qWait(300)

void TestViewportRender::initTestCase()
{
}

void TestViewportRender::glContextMeetsDeclaredMinimum()
{
    VIEWPORT_HOST_BEGIN();
    QOpenGLWidget* child = viewport.viewportChild();
    QVERIFY(child != nullptr);

    QOpenGLContext* context = child->context();
    // A live plugin context is required here: no context means the render path
    // is broken, which must fail rather than skip.
    if (!context) {
        QFAIL("No GL context after presenting the window: renderer cannot present a "
              "framebuffer, so it does not meet the declared OpenGL 3.0 minimum");
        return;
    }

    // Declared minimum probed through the GL loader instead of a version string
    // (this Qt build exposes no glVersion accessor and glGetString returns null
    // outside a paint cycle): VAOs are the desktop GL 3.x path the renderer needs,
    // so their absence means the context is below the declared OpenGL 3.0 minimum
    // and must fail here, not skip. ES-only drivers also fail; the mesh program
    // compiled at #version 130 in the render gate below proves the GLSL half of
    // the minimum on this same live context.
    QVERIFY2(!context->isOpenGLES(), "context is OpenGL ES: renderer targets desktop GLSL 1.30");
    QVERIFY2(context->getProcAddress("glGenVertexArrays") != nullptr,
             "no glGenVertexArrays entry point: desktop GL 3.x path unavailable, below the declared OpenGL 3.0 minimum");

    host.close();
}

void TestViewportRender::rendersRealMeshToFramebuffer()
{
    const QString installRoot = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files");
    if (!QDir(installRoot).exists()) {
        QSKIP("Morrowind install fixture not present");
        return;
    }
    const QString meshPath = firstMeshUnder(installRoot + "/.openck_cache/meshes");
    QVERIFY(!meshPath.isEmpty());

    VIEWPORT_HOST_BEGIN();
    QVERIFY(viewport.loadNif(meshPath));
    QOpenGLWidget* child = viewport.viewportChild();
    QVERIFY(child != nullptr);
    child->update();
    QTest::qWait(300);

    // Shader compile/link failure must surface here, never as a silent black FBO.
    QVERIFY2(viewport.lastRenderError().isEmpty(),
             qPrintable(QStringLiteral("render error: %1").arg(viewport.lastRenderError())));

    const QImage frame = child->grabFramebuffer();
    QVERIFY(!frame.isNull());
    QVERIFY(frame.width() >= 64 && frame.height() >= 64);
    // Keep the captured frame on disk even when a strict check below fails.
    QVERIFY(frame.save(QStringLiteral("viewport_render_morrowind.png")));

    // The captured frame must show more than the clear color and more than one
    // flat fallback block: count distinct quantized colors and non-clear pixels.
    const QColor clearColor(42, 46, 54);
    QSet<quint32> distinct;
    int nonClear = 0;
    for (int y = 0; y < frame.height(); y += 3) {
        for (int x = 0; x < frame.width(); x += 3) {
            const QColor px = frame.pixel(x, y);
            const quint32 key = (quint32(px.red() >> 3) << 14) | (quint32(px.green() >> 3) << 7)
                              | quint32(px.blue() >> 3);
            distinct.insert(key);
            if (qAbs(px.red() - clearColor.red()) > 8 || qAbs(px.green() - clearColor.green()) > 8
                || qAbs(px.blue() - clearColor.blue()) > 8) {
                ++nonClear;
            }
        }
    }
    // Absolute floor: the mesh silhouette must cover a real area of the frame,
    // not merely tint a few pixels of the clear color.
    QVERIFY2(nonClear >= 40, "frame shows only the clear color: nothing was drawn");
    // A single-color fallback block cannot produce this much color variation.
    QVERIFY2(distinct.size() >= 8, "single flat material in a supposedly textured mesh frame");


    host.close();
}


// A model-bearing ref staged before the window is shown must end up uploaded
// and drawn by the FIRST paint, with no manual update() in between.
void TestViewportRender::cellRefsBeforeFirstPaintDrawsMesh()
{
    const QString installRoot = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files");
    if (!QDir(installRoot).exists()) {
        QSKIP("Morrowind install fixture not present");
        return;
    }
    const QString meshPath = firstMeshUnder(installRoot + "/.openck_cache/meshes");
    QVERIFY(!meshPath.isEmpty());

    QWidget host;
    NifViewportWidget viewport(&host);
    host.resize(560, 420);
    ViewportCellRef ref;
    ref.modelPath = meshPath;
    ref.scale = 50.0f;   // frame the blob regardless of default camera distance
    viewport.setCellReferences({ref});
    // Handler ran CPU-only: parsed model staged, no GL object yet.
    QCOMPARE(viewport.cellModelsLoaded(), 1);
    QCOMPARE(viewport.cellModelsOnGpu(), 0);
    host.show();          // the window appears only after refs are staged

    QTest::qWait(300);   // exactly one paint cycle, driven by Qt itself
    QCOMPARE(viewport.cellModelsOnGpu(), 1);
    QVERIFY2(viewport.lastRenderError().isEmpty(),
             qPrintable(QStringLiteral("render error: %1").arg(viewport.lastRenderError())));

    QOpenGLWidget* child = viewport.viewportChild();
    QVERIFY(child != nullptr);
    const QImage frame = child->grabFramebuffer();
    QVERIFY(!frame.isNull());
    QVERIFY(frame.save(QStringLiteral("viewport_render_cellref.png")));
    const QColor clearColor(42, 46, 54);
    int nonClear = 0;
    for (int y = 0; y < frame.height(); y += 3) {
        for (int x = 0; x < frame.width(); x += 3) {
            const QColor px = frame.pixel(x, y);
            if (qAbs(px.red() - clearColor.red()) > 8 || qAbs(px.green() - clearColor.green()) > 8
                || qAbs(px.blue() - clearColor.blue()) > 8) {
                ++nonClear;
            }
        }
    }
    QVERIFY2(nonClear >= 40, "cell reference never reached the framebuffer");

    host.close();
}
// Data-driven gate: parse real MW CELL records, stage their embedded FRMR
// references (relative MODL paths + install dataDir), and demand textured
// mesh pixels on the FIRST paint — no scale hacks, one camera focus.
void TestViewportRender::tesDataDrivenCellDrawsTexturedMeshes()
{
    const QString installRoot = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files");
    if (!QDir(installRoot).exists()) {
        QSKIP("Morrowind install fixture not present");
        return;
    }

    FilePaths paths;
    paths.dataDir.setPath(installRoot);
    Data data(QStringList(), paths);
    QVERIFY(data.preload(QStringLiteral("Morrowind.esm"), false) > 0);
    {
        Messages messages(Message::Info);
        int guard = 0;
        while (!data.continueLoading(messages))
            if (++guard > 5000000)
                break;
    }

    auto* cellsColl = data.getCollectionByType(CkId::Type_Cel_);
    auto* cells = dynamic_cast<IdCollection<Tes3Record>*>(cellsColl);
    QVERIFY(cells != nullptr);

    quint32 chosenFormId = 0;
    QString chosenName;
    QVector<ViewportCellRef> staged;
    for (int i = 0; i < cells->size() && !chosenFormId; ++i) {
        const Tes3Record& rec = cells->getRecord(i).get();
        if (rec.code != NAME('CELL') || rec.editorId.isEmpty())
            continue;
        qint32 gx = 0, gy = 0;   // header DATA: grid -1 marks an interior
        bool hasGrid = false;
        for (const RawSubRecord& raw : rec.rawSubRecords) {
            if (raw.name != NAME('DATA') || raw.data.size() < 12)
                continue;
            memcpy(&gx, raw.data.constData() + 4, 4);
            memcpy(&gy, raw.data.constData() + 8, 4);
            hasGrid = true;
            break;
        }
        if (!hasGrid || (gx >= 0 && gy >= 0))
            continue;   // exteriors need the full master chain to resolve bases
        const auto refs = data.tes3CellRefs(rec.formId);
        QVector<ViewportCellRef> v;
        QSet<QString> seenModels;   // bounded GPU work: distinct assets only
        for (const Tes3CellRef& r : refs) {
            if (v.size() >= 20)
                break;   // shortcut: first 20 distinct meshes suffice to prove the path
            if (!std::isfinite(r.posX) || !std::isfinite(r.posY) || !std::isfinite(r.posZ)
                || !std::isfinite(r.scale) || r.scale <= 0.f)
                continue;
            const QString model = data.tes3ModelPathForName(r.baseEditorId);
            if (model.isEmpty() || seenModels.contains(model))
                continue;
            seenModels.insert(model);
            ViewportCellRef s;
            s.position = QVector3D(r.posX, r.posY, r.posZ);
            s.rotX = r.rotX; s.rotY = r.rotY; s.rotZ = r.rotZ;
            s.scale = r.scale;
            s.modelPath = model;   // relative MODL path, resolved via dataDir
            v.push_back(s);
        }
        if (v.size() >= 10) {
            chosenFormId = rec.formId;
            chosenName = rec.editorId;
            staged = v;
        }
    }
    QVERIFY2(chosenFormId != 0, "no interior MW cell with 10 distinct model-bearing refs found");
    qInfo() << "cell" << chosenName << "formId" << Qt::hex << chosenFormId
            << "staged refs:" << staged.size();
    QWidget host;
    NifViewportWidget viewport(&host);
    host.resize(560, 420);
    viewport.setDataDir(installRoot);   // textures/meshes resolve from the install
    QVector3D centroid;
    for (const ViewportCellRef& s : staged)
        centroid += s.position;
    centroid /= float(staged.size());
    for (ViewportCellRef& s : staged)
        s.position -= centroid;   // interior cells sit at world coords up to ~1e6: keep the local frame float-safe
    viewport.setCellReferences(staged);
    viewport.focusOnReference(QVector3D(0.f, 0.f, 0.f));   // stage cell-local around origin
    host.show();          // refs + dataDir staged before the first paint
    QTest::qWait(300);

    QVERIFY2(viewport.lastRenderError().isEmpty(),
             qPrintable(QStringLiteral("render error: %1").arg(viewport.lastRenderError())));
    QVERIFY(viewport.cellModelsLoaded() >= 4);       // distinct NIF assets
    QVERIFY(viewport.cellModelsOnGpu() >= 3);        // uploaded during first paint

    QOpenGLWidget* child = viewport.viewportChild();
    QVERIFY(child != nullptr);
    const QImage frame = child->grabFramebuffer();
    QVERIFY(!frame.isNull());
    QVERIFY(frame.save(QStringLiteral("viewport_render_tes3cell.png")));

    const QColor clearColor(42, 46, 54);
    QSet<quint32> distinct;
    int nonClear = 0;
    for (int y = 0; y < frame.height(); y += 3) {
        for (int x = 0; x < frame.width(); x += 3) {
            const QColor px = frame.pixel(x, y);
            const quint32 key = (quint32(px.red() >> 3) << 14) | (quint32(px.green() >> 3) << 7)
                              | quint32(px.blue() >> 3);
            distinct.insert(key);
            if (qAbs(px.red() - clearColor.red()) > 8 || qAbs(px.green() - clearColor.green()) > 8
                || qAbs(px.blue() - clearColor.blue()) > 8) {
                ++nonClear;
            }
        }
    }
    // A dozen meshes must cover a real area of the frame.
    QVERIFY2(nonClear >= 120, "cell references never reached the framebuffer");
    // Textured meshes from the install dataDir cannot collapse into few flat colors.
    QVERIFY2(distinct.size() >= 16, "single flat material in a supposedly textured cell frame");

    host.close();
}

// Two presented viewports loading one asset must own distinct GL objects: a
// shared cache would hand widget B a buffer from widget A's context.
void TestViewportRender::twoViewportsIndependentGpuHandles()
{
    const QString installRoot = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files");
    if (!QDir(installRoot).exists()) {
        QSKIP("Morrowind install fixture not present");
        return;
    }
    const QString meshPath = firstMeshUnder(installRoot + "/.openck_cache/meshes");
    QVERIFY(!meshPath.isEmpty());

    QWidget hostA;
    QWidget hostB;
    NifViewportWidget a(&hostA);
    NifViewportWidget b(&hostB);
    hostA.resize(320, 240);
    hostB.resize(320, 240);
    ViewportCellRef ref;
    ref.modelPath = meshPath;
    ref.scale = 50.0f;
    a.setCellReferences({ref});
    b.setCellReferences({ref});   // CPU-only handlers, before either window shows
    const quint64 handleA = a.cellModelHandleFor(meshPath);
    QVERIFY(handleA != 0);
    QCOMPARE(b.cellModelsLoaded(), 1);
    QVERIFY(handleA != b.cellModelHandleFor(meshPath));

    hostA.show();
    hostB.show();
    QTest::qWait(300);   // each viewport uploads on its own paint
    QCOMPARE(a.cellModelsOnGpu(), 1);
    QCOMPARE(b.cellModelsOnGpu(), 1);
    QVERIFY2(a.lastRenderError().isEmpty() && b.lastRenderError().isEmpty(),
             "one viewport drew with another widget's GL handles");

    hostA.close();
    hostB.close();
}

void TestViewportRender::exteriorWorldspaceDrawsTerrainAndMeshes()
{
    const QString installRoot = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content");
    if (!QDir(installRoot).exists()) {
        QSKIP("Skyrim SE install fixture not present");
        return;
    }

    FilePaths paths;
    paths.dataDir.setPath(installRoot + "/Data");
    Data data(QStringList(), paths);
    QVERIFY(data.preload(QStringLiteral("Skyrim.esm"), false) > 0);
    {
        Messages messages(Message::Info);
        int guard = 0;
        while (!data.continueLoading(messages))
            if (++guard > 5000000)
                break;
    }

    auto& cells = data.getCellCollection();
    auto& lands = data.getLandCollection();
    auto& refrColl = data.getRefrCollection();
    qInfo() << "Skyrim cells:" << cells.size() << "lands:" << lands.size() << "refs:" << refrColl.size();

    quint32 chosenCellFormId = 0;
    qint32 cx = 0, cy = 0;
    for (int i = 0; i < cells.size(); ++i) {
        const CellRecord& cell = cells.getRecord(i).get();
        if ((cell.flags & 1) != 0)
            continue;
        bool hasLand = false;
        for (int l = 0; l < lands.size(); ++l) {
            const auto& land = lands.getRecord(l).get();
            if (land.cellX == cell.cellX && land.cellY == cell.cellY && land.hasHeightData) {
                hasLand = true;
                break;
            }
        }
        if (!hasLand) continue;
        int refCount = 0;
        for (int j = 0; j < refrColl.size(); ++j) {
            if (refrColl.getRecord(j).isDeleted()) continue;
            const auto& refr = refrColl.getRecord(j).get();
            if (data.parentCellOfRefr(refr.formId) == cell.formId) {
                if (!data.getModelPathForFormId(refr.baseId).isEmpty())
                    ++refCount;
            }
        }
        if (refCount >= 10) {
            chosenCellFormId = cell.formId;
            cx = cell.cellX;
            cy = cell.cellY;
            break;
        }
    }

    qInfo() << "Chosen exterior cell FormID:" << Qt::hex << chosenCellFormId
            << "grid:" << cx << cy;
    QVERIFY(chosenCellFormId != 0);

    QWidget host;
    NifViewportWidget viewport(&host);
    host.resize(800, 600);
    viewport.setDataDir(installRoot + "/Data");

    QVector<NifViewportWidget::TerrainTileInput> ring;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            qint32 targetX = cx + dx;
            qint32 targetY = cy + dy;
            for (int l = 0; l < lands.size(); ++l) {
                const auto& land = lands.getRecord(l).get();
                if (land.cellX == targetX && land.cellY == targetY && land.hasHeightData) {
                    ring.append({targetX, targetY, land.baseHeight, land.heightData});
                    break;
                }
            }
        }
    }
    viewport.setTerrainRing(cx, cy, ring);

    constexpr double kCellUnits = 4096.0;
    QVector<ViewportCellRef> staged;
    QVector3D avgPos(0, 0, 0);
    int matchCount = 0;
    for (int j = 0; j < refrColl.size(); ++j) {
        if (refrColl.getRecord(j).isDeleted()) continue;
        const auto& refr = refrColl.getRecord(j).get();
        const qint32 gx = static_cast<qint32>(std::floor(refr.posX / kCellUnits));
        const qint32 gy = static_cast<qint32>(std::floor(refr.posY / kCellUnits));
        if (std::abs(gx - cx) <= 1 && std::abs(gy - cy) <= 1) {
            const QString model = data.getModelPathForFormId(refr.baseId);
            if (model.isEmpty()) continue;
            ViewportCellRef r;
            r.position = QVector3D(refr.posX, refr.posY, refr.posZ);
            r.rotX = refr.rotX; r.rotY = refr.rotY; r.rotZ = refr.rotZ;
            r.scale = refr.scale;
            r.modelPath = model;
            staged.append(r);
            avgPos += r.position;
            ++matchCount;
            if (staged.size() >= 30) break;
        }
    }
    viewport.setCellReferences(staged);
    if (matchCount > 0) {
        avgPos /= static_cast<float>(matchCount);
        viewport.focusOnReference(avgPos);
    }

    host.show();
    QTest::qWait(500);

    QVERIFY2(viewport.lastRenderError().isEmpty(),
             qPrintable(QStringLiteral("render error: %1").arg(viewport.lastRenderError())));

    QOpenGLWidget* child = viewport.viewportChild();
    QVERIFY(child != nullptr);
    const QImage frame = child->grabFramebuffer();
    QVERIFY(!frame.isNull());
    frame.save(QStringLiteral("viewport_render_exterior_tamriel.png"));

    const QColor clearColor(42, 46, 54);
    int nonClear = 0;
    QSet<quint32> distinct;
    for (int y = 0; y < frame.height(); y += 2) {
        for (int x = 0; x < frame.width(); x += 2) {
            const QColor px = frame.pixel(x, y);
            if (qAbs(px.red() - clearColor.red()) > 8 || qAbs(px.green() - clearColor.green()) > 8
                || qAbs(px.blue() - clearColor.blue()) > 8) {
                ++nonClear;
            }
            const quint32 key = (quint32(px.red() >> 3) << 14) | (quint32(px.green() >> 3) << 7)
                              | quint32(px.blue() >> 3);
            distinct.insert(key);
        }
    }
    qInfo() << "Exterior frame nonClear pixels:" << nonClear << "distinct colors:" << distinct.size();

    QVERIFY2(nonClear >= 500, "Exterior worldspace rendered only clear color / black!");
    QVERIFY2(distinct.size() >= 16, "Exterior worldspace lacks variation (flat black/solid)!");

    host.close();
}
QTEST_MAIN(TestViewportRender)
#include "test_viewport_render.moc"

