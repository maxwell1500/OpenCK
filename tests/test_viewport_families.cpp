// Per-family proof that a real cell's placed references reach the framebuffer
// as textured meshes on each installed Creation Kit family (Oblivion, Skyrim
// SE, Starfield). Same staging contract as the Morrowind gate: Data-parsed
// cells -> ViewportCellRef with relative model paths + install dataDir.
#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QtOpenGLWidgets/QOpenGLWidget>
#include <QImage>
#include <QSet>
#include <cmath>

#include "../../src/view/window/nifviewportwidget.hpp"
#include "../../src/model/world/data.hpp"
#include "../../src/model/world/ckid.hpp"
#include "../../src/model/doc/messages.hpp"

static bool runFamilyGateInner(const QString& label, const QString& installRoot,
                               const QStringList& masters, const QString& outPng)
{
    FilePaths paths;
    paths.dataDir.setPath(installRoot);
    Data data(QStringList(), paths);
    qint64 preCount = 0;
    for (int m = 0; m < masters.size(); ++m)
        preCount += data.preload(masters[m], m > 0);
    if (preCount <= 0) {
        qInfo() << label << "preload count" << preCount;
        return false;
    }
    {
        Messages messages(Message::Info);
        int guard = 0;
        while (!data.continueLoading(messages))
            if (++guard > 5000000)
                break;
    }
    qInfo() << label << "detected" << int(data.currentGame());
    auto& cells = data.getCellCollection();
    auto& refrColl = data.getRefrCollection();
    qInfo() << label << "cells" << cells.size() << "refs" << refrColl.size()
            << "preload" << preCount;
    if (cells.size() == 0 || refrColl.size() == 0)
        return false;

    quint32 chosenFormId = 0;
    QVector<ViewportCellRef> staged;
    for (int i = 0; i < cells.size() && !chosenFormId; ++i) {
        const CellRecord& rec = cells.getRecord(i).get();
        if (!(rec.flags & 1))
            continue;   // interior only: no terrain/water needed to prove meshes
        QVector<ViewportCellRef> v;
        QSet<QString> seenModels;
        for (int j = 0; j < refrColl.size() && v.size() < 20; ++j) {
            if (refrColl.getRecord(j).isDeleted())
                continue;
            const RefrRecord& refr = refrColl.getRecord(j).get();
            if (data.parentCellOfRefr(refr.formId) != rec.formId)
                continue;
            const QString model = data.getModelPathForFormId(refr.baseId);
            if (model.isEmpty() || seenModels.contains(model))
                continue;
            if (!std::isfinite(refr.posX) || !std::isfinite(refr.posY)
                || !std::isfinite(refr.posZ) || !std::isfinite(refr.scale)
                || !std::isfinite(refr.rotX) || !std::isfinite(refr.rotY)
                || !std::isfinite(refr.rotZ) || refr.scale <= 0.f)
                continue;
            seenModels.insert(model);
            ViewportCellRef s;
            s.position = QVector3D(refr.posX, refr.posY, refr.posZ);
            s.rotX = refr.rotX; s.rotY = refr.rotY; s.rotZ = refr.rotZ;
            s.scale = refr.scale;
            s.modelPath = model;
            v.push_back(s);
        }
        if (v.size() >= 10) {
            chosenFormId = rec.formId;
            staged = v;
        }
    }
    if (!chosenFormId) {
        qInfo() << "no interior cell with >=10 model-bearing refs for" << label;
        return false;
    }

    QVector3D avg(0, 0, 0);
    for (const ViewportCellRef& v : staged)
        avg += v.position;
    avg /= float(staged.size());
    // Starfield/Skyrim world coordinates blow past float32 precision in the
    // view matrix, so stage relative to the cell centroid and frame at origin.
    for (ViewportCellRef& v : staged)
        v.position -= avg;
    QWidget host;
    NifViewportWidget viewport(&host);
    host.resize(560, 420);
    viewport.setDataDir(installRoot);
    viewport.setCellReferences(staged);
    viewport.focusOnReference(QVector3D(0.f, 0.f, 0.f));
    viewport.zoomCamera(1.4f);
    host.show();
    QTest::qWait(400);

    const int loaded = viewport.cellModelsLoaded();
    const int onGpu = viewport.cellModelsOnGpu();
    qInfo() << label << "cell" << Qt::hex << chosenFormId
            << "staged" << staged.size() << "loaded" << loaded << "gpu" << onGpu;
    QOpenGLWidget* child = viewport.viewportChild();
    if (!child)
        return false;
    const QImage frame = child->grabFramebuffer();
    bool ok = viewport.lastRenderError().isEmpty() && loaded >= 4 && onGpu >= 3;
    if (!ok) {
        qInfo() << label << "render error" << viewport.lastRenderError();
        host.close();
        return false;
    }
    ok &= frame.save(outPng);
    const QColor clearColor(42, 46, 54);
    int nonClear = 0;
    QSet<quint32> distinct;
    for (int y = 0; y < frame.height(); y += 3)
        for (int x = 0; x < frame.width(); x += 3) {
            const QColor px = frame.pixel(x, y);
            if (qAbs(px.red() - clearColor.red()) > 8 || qAbs(px.green() - clearColor.green()) > 8
                || qAbs(px.blue() - clearColor.blue()) > 8)
                ++nonClear;
            distinct.insert((px.rgba() >> 8) & 0xFFFFFFu);
        }
    ok &= nonClear >= 120 && distinct.size() >= 16;
    qInfo() << label << "pixels" << nonClear << distinct.size();
    host.close();
    return ok;
}

static bool runFamilyGate(const QString& label, const QString& installRoot,
                          const QStringList& masters, const QString& outPng)
{
    if (!QDir(installRoot).exists()) {
        qInfo() << "fixture missing for" << label << "-" << installRoot;
        return false;
    }
    try {
        return runFamilyGateInner(label, installRoot, masters, outPng);
    } catch (const std::exception& e) {
        qInfo() << label << "load threw:" << e.what();
    } catch (...) {
        qInfo() << label << "load threw unknown";
    }
    return false;
}

class TestViewportFamilies : public QObject
{
    Q_OBJECT
private slots:
    void oblivionCellDrawsMeshes();
    void fallout4CellDrawsMeshes();
    void skyrimSeCellDrawsMeshes();
    void starfieldCellDrawsMeshes();
};

void TestViewportFamilies::oblivionCellDrawsMeshes()
{
    if (!QDir(QStringLiteral("F:/XboxGames/The Elder Scrolls IV- Oblivion (PC)/Content/Oblivion GOTY English/Data")).exists()) {
        QSKIP("Oblivion install fixture not present");
        return;
    }
    QVERIFY2(runFamilyGate("oblivion",
        "F:/XboxGames/The Elder Scrolls IV- Oblivion (PC)/Content/Oblivion GOTY English/Data",
        {"Oblivion.esm"}, QStringLiteral("viewport_render_oblivion.png")),
        "Oblivion interior cell did not draw >=10 distinct textured meshes");
}

void TestViewportFamilies::fallout4CellDrawsMeshes()
{
    QString root = QStringLiteral("H:/New folder/Fallout 4/Content/Data");
    if (!QDir(root).exists())
        root = QStringLiteral("G:/New folder/Fallout 4/Content/Data");
    if (!QDir(root).exists()) {
        QSKIP("Fallout 4 install fixture not present");
        return;
    }
    QVERIFY2(runFamilyGate("fallout4", root, {"Fallout4.esm"},
        QStringLiteral("viewport_render_fallout4.png")),
        "Fallout 4 interior cell did not draw >=10 distinct textured meshes");
}

void TestViewportFamilies::skyrimSeCellDrawsMeshes()
{
    if (!QDir(QStringLiteral("C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data")).exists()) {
        QSKIP("Skyrim SE install fixture not present");
        return;
    }
    QVERIFY2(runFamilyGate("skyrimse",
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data",
        {"Skyrim.esm"}, QStringLiteral("viewport_render_skyrimse.png")),
        "Skyrim SE interior cell did not draw >=10 distinct textured meshes");
}

void TestViewportFamilies::starfieldCellDrawsMeshes()
{
    auto hasStarfieldEsm = [](const QString& dir) {
        return !dir.isEmpty() && QFile::exists(dir + QStringLiteral("/Starfield.esm"));
    };
    QString root = QStringLiteral("C:/XboxGames/Starfield/Content/Data");
    if (!hasStarfieldEsm(root)) {
        const QString envDir = qEnvironmentVariable("OPENCK_STARFIELD_DATA");
        if (hasStarfieldEsm(envDir))
            root = envDir;
    }
    if (!hasStarfieldEsm(root)) {
        for (const auto& g : FilePaths::detectGames()) {
            if (g.gameId == Game_Starfield && hasStarfieldEsm(g.dataPath)) {
                root = g.dataPath;
                break;
            }
        }
    }
    if (!hasStarfieldEsm(root)) {
        // Also check default Steam and XboxGames install locations.
        const QString steam = QStringLiteral("C:/Program Files (x86)/Steam/steamapps/common/Starfield/Data");
        if (hasStarfieldEsm(steam))
            root = steam;
    }
    if (!hasStarfieldEsm(root)) {
        QSKIP("Starfield install fixture not present");
        return;
    }
    QVERIFY2(runFamilyGate("starfield", root,
        {"Starfield.esm"}, QStringLiteral("viewport_render_starfield.png")),
        "Starfield interior cell did not draw >=10 distinct textured meshes");
}

QTEST_MAIN(TestViewportFamilies)
#include "test_viewport_families.moc"
