// OpenCK v3.0 M34 QA/UI smoke test: real editor dialogs captured to PNGs,
// NavMesh overlay toggle invariants, isolated openck.exe launch, and a
// synthetic TES3 -> TES5 migration rendered by the exported engine.
#include <QtTest>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QLayout>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "src/model/doc/document.hpp"
#include "src/model/tools/tes3to5migrator.hpp"
#include "src/model/tools/undostack.hpp"
#include "src/model/tools/worldauthoring.hpp"
#include "src/model/tools/worldspacebuilder.hpp"
#include "src/model/world/data.hpp"
#include "src/model/world/idcollection.hpp"
#include "src/view/window/mainwindow.hpp"
#include "src/view/window/nifviewportwidget.hpp"

#include "libs/files/esm/cellrecord.hpp"
#include "libs/files/esm/doorrecord.hpp"
#include "libs/files/esm/refrecord.hpp"
#include "libs/files/esm/tes3record.hpp"
#include "logger.hpp"

namespace {

QString qaDir()
{
    QString dir = qEnvironmentVariable("OPENCK_M34_QA_DIR");
    if (dir.isEmpty())
        dir = QDir::tempPath() + QStringLiteral("/openck_m34_qa");
    QDir().mkpath(dir);
    return dir;
}

QAction* findActionByText(QWidget& root, const QString& text)
{
    for (QAction* action : root.findChildren<QAction*>()) {
        QString candidate = action->text();
        candidate.remove(QLatin1Char('&'));
        if (candidate == text)
            return action;
    }
    return nullptr;
}

QByteArray zbytes(const QString& text)
{
    QByteArray bytes = text.toUtf8();
    bytes.append('\0');
    return bytes;
}

void appendU16(QByteArray& b, quint16 v)
{
    b.append(static_cast<char>(v & 0xff));
    b.append(static_cast<char>((v >> 8) & 0xff));
}

void appendU32(QByteArray& b, quint32 v)
{
    b.append(static_cast<char>(v & 0xff));
    b.append(static_cast<char>((v >> 8) & 0xff));
    b.append(static_cast<char>((v >> 16) & 0xff));
    b.append(static_cast<char>((v >> 24) & 0xff));
}

void appendI32(QByteArray& b, qint32 v) { appendU32(b, static_cast<quint32>(v)); }

void appendF32(QByteArray& b, float v)
{
    quint32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    appendU32(b, bits);
}

void appendSizedString(QByteArray& b, const QString& s)
{
    const QByteArray raw = s.toLatin1();
    appendU32(b, static_cast<quint32>(raw.size()));
    b.append(raw);
}

// Synthetic NetImmerse 4.0.0.2 static upright billboard quad with normals,
// UVs and a NiTexturingProperty -> NiSourceTexture path.
QByteArray buildNetImmerse4QuadNif(const QString& texturePath)
{
    QByteArray out;
    out.append("NetImmerse File Format, Version 4.0.0.2\n");
    appendU32(out, 0x04000002u);
    appendU32(out, 5);
    const auto objectNet = [](QByteArray& b, const QString& name) {
        appendSizedString(b, name);
        appendI32(b, -1);
        appendI32(b, -1);
    };
    const auto avObject = [](QByteArray& b, quint32 propCount, qint32 propRef) {
        appendU16(b, 0);
        appendF32(b, 0.0f); appendF32(b, 0.0f); appendF32(b, 0.0f);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            appendF32(b, v);
        appendF32(b, 1.0f);
        appendF32(b, 0.0f); appendF32(b, 0.0f); appendF32(b, 0.0f);
        appendU32(b, propCount);
        if (propCount > 0)
            appendI32(b, propRef);
        appendU32(b, 0);
    };
    {
        QByteArray n;
        objectNet(n, QStringLiteral("M34_StatueRoot"));
        avObject(n, 0, -1);
        appendU32(n, 1);
        appendI32(n, 1);
        appendU32(n, 0);
        appendSizedString(out, QStringLiteral("NiNode"));
        out.append(n);
    }
    {
        QByteArray s;
        objectNet(s, QStringLiteral("M34_StatueShape"));
        avObject(s, 1, 3);
        appendI32(s, 2);
        appendI32(s, -1);
        appendSizedString(out, QStringLiteral("NiTriShape"));
        out.append(s);
    }
    {
        QByteArray d;
        appendU16(d, 4);
        appendI32(d, 1);
        const float verts[12] = {-60, 0, 0, 60, 0, 0, 60, 0, 200, -60, 0, 200};
        for (float v : verts)
            appendF32(d, v);
        appendI32(d, 1);
        const float normals[12] = {0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0};
        for (float v : normals)
            appendF32(d, v);
        appendF32(d, 0.0f); appendF32(d, 0.0f); appendF32(d, 0.0f); appendF32(d, 10.0f);
        appendI32(d, 0);
        appendU16(d, 1);
        appendI32(d, 1);
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        for (float v : uvs)
            appendF32(d, v);
        appendU16(d, 2);
        appendU32(d, 6);
        const quint16 indices[6] = {0, 1, 2, 0, 2, 3};
        for (quint16 i : indices)
            appendU16(d, i);
        appendU16(d, 0);
        appendSizedString(out, QStringLiteral("NiTriShapeData"));
        out.append(d);
    }
    {
        QByteArray t;
        objectNet(t, QString());
        appendU16(t, 0);
        appendU32(t, 0);
        appendU32(t, 1);
        appendU32(t, 1);
        appendI32(t, 4);
        appendU32(t, 0);
        appendU32(t, 0);
        appendU32(t, 0);
        appendU16(t, 0);
        appendU16(t, 0);
        appendU16(t, 0);
        appendSizedString(out, QStringLiteral("NiTexturingProperty"));
        out.append(t);
    }
    {
        QByteArray t;
        objectNet(t, QString());
        t.append(static_cast<char>(1));
        appendSizedString(t, texturePath);
        for (int i = 0; i < 12; ++i)
            t.append('\0');
        t.append(static_cast<char>(1));
        appendSizedString(out, QStringLiteral("NiSourceTexture"));
        out.append(t);
    }
    appendU32(out, 1);
    appendI32(out, 0);
    return out;
}

// Simple uncompressed 32-bit BGRA DDS accepted by the engine's ImageLoader.
QByteArray buildSolidDds(int width, int height, quint8 r, quint8 g, quint8 b, quint8 a = 255)
{
    QByteArray out(128, '\0');
    out.replace(0, 4, "DDS ");
    const auto put = [&out](int off, quint32 v) {
        out[off] = static_cast<char>(v & 0xff);
        out[off + 1] = static_cast<char>((v >> 8) & 0xff);
        out[off + 2] = static_cast<char>((v >> 16) & 0xff);
        out[off + 3] = static_cast<char>((v >> 24) & 0xff);
    };
    put(4, 124);
    put(8, 0x1007u); // CAPS | HEIGHT | WIDTH | PIXELFORMAT
    put(12, static_cast<quint32>(height));
    put(16, static_cast<quint32>(width));
    put(76, 32);
    put(80, 0x40u); // DDPF_RGB
    put(88, 32);
    put(92, 0x00ff0000u);
    put(96, 0x0000ff00u);
    put(100, 0x000000ffu);
    put(104, 0xff000000u);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const quint8 shade = static_cast<quint8>(std::clamp(180 + (x + y) % 60, 0, 255));
            out.append(static_cast<char>(static_cast<quint8>((b * shade) / 255)));
            out.append(static_cast<char>(static_cast<quint8>((g * shade) / 255)));
            out.append(static_cast<char>(static_cast<quint8>((r * shade) / 255)));
            out.append(static_cast<char>(a));
        }
    }
    return out;
}

bool readFileBytes(const QString& path, QByteArray& out)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    out = file.readAll();
    return true;
}

bool writeFileBytes(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return file.write(bytes) == bytes.size();
}

int metricValue(const QString& text, const QString& key)
{
    const int pos = text.indexOf(key);
    if (pos < 0)
        return -1;
    const int start = pos + key.size();
    int end = start;
    while (end < text.size() && text.at(end).isDigit())
        ++end;
    if (end == start)
        return -1;
    return text.mid(start, end - start).toInt();
}

} // namespace

class TestM34UiQa : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testDialogScreenshots();
    void testNavMeshOverlayToggle();
    void testIsolatedEditorLaunch();
    void testMigratedTes3Screenshot();
};

void TestM34UiQa::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
}

void TestM34UiQa::testDialogScreenshots()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M34_UI_QA");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("m34_ui.esp")), true, pluginOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M34_UI_Dialog_World");
    worldOptions.displayName = QStringLiteral("M34 UI Dialog World");
    worldOptions.format = WorldspaceFormat::Tes5SkyrimSe;
    worldOptions.gridSize = 2;
    worldOptions.baseGroundHeight = 192.0f;
    worldOptions.profile = StarterHeightProfile::GentleHills;
    NewWorldspaceResult worldResult;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
             qPrintable(worldResult.error));

    quint32 extCellId = 0;
    for (quint32 cellId : worldResult.cellFormIds) {
        const CellRecord* cell = data.cellByFormId(cellId);
        if (cell != nullptr && cell->flags == 0) {
            extCellId = cellId;
            break;
        }
    }
    QVERIFY(extCellId != 0);

    auto makeDoorBase = [&data](const QString& id) -> quint32 {
        DoorRecord door;
        door.blank();
        door.editorId = id;
        door.formId = data.createNewRecord(CkId::Type_Door_, id);
        door.hasEdid = true;
        data.getDoorCollection().add(door);
        return door.formId;
    };
    const quint32 baseA = makeDoorBase(QStringLiteral("M34_UiDoorBase_A"));
    const quint32 baseB = makeDoorBase(QStringLiteral("M34_UiDoorBase_B"));

    CellRecord interior;
    interior.blank();
    interior.editorId = QStringLiteral("M34_UI_Interior");
    interior.formId = data.createNewRecord(CkId::Type_Cel_, interior.editorId);
    interior.cellName = QStringLiteral("M34 UI Interior");
    interior.hasFull = true;
    interior.hasData = true;
    interior.flags = 1;
    QVERIFY(data.addCell(interior));

    RefrRecord extDoor;
    extDoor.blank();
    extDoor.formId = data.createNewRecord(CkId::Type_Refr_, QString());
    extDoor.editorId = QStringLiteral("M34_UI_ExtDoorRef");
    extDoor.baseId = baseA;
    extDoor.posX = 1200.0f;
    extDoor.posY = -400.0f;
    extDoor.posZ = 256.0f;
    QVERIFY(data.addRef(extDoor));
    data.setRefrParentCell(extDoor.formId, extCellId);

    RefrRecord intDoor;
    intDoor.blank();
    intDoor.formId = data.createNewRecord(CkId::Type_Refr_, QString());
    intDoor.editorId = QStringLiteral("M34_UI_IntDoorRef");
    intDoor.baseId = baseB;
    intDoor.posX = 100.0f;
    intDoor.posY = 200.0f;
    intDoor.posZ = 16.0f;
    QVERIFY(data.addRef(intDoor));
    data.setRefrParentCell(intDoor.formId, interior.formId);

    MainWindow window;
    window.setData(&data);
    window.resize(1400, 900);
    window.show();
    QTest::qWait(200);

    struct DialogCase
    {
        const char* actionText;
        const char* expectedTitle;
        const char* pngName;
        int minWidth;
        int minHeight;
    };
    const DialogCase cases[] = {
        {"New Worldspace...", "New Worldspace", "ui_new_worldspace.png", 300, 200},
        {"Import Heightmap...", "Import Heightmap", "ui_import_heightmap.png", 300, 200},
        {"Scatter Foliage / Props...", "Scatter Foliage / Props", "ui_scatter_foliage_props.png", 200, 250},
        {"Paint Road Path...", "Paint Road Path", "ui_paint_road_path.png", 200, 180},
        {"Link Two Doors...", "Link Two Doors", "ui_link_two_doors.png", 200, 150},
        {"Migrate TES3 to TES5...", "Migrate TES3 to TES5", "ui_migrate_tes3_to_tes5.png", 700, 600},
    };
    for (const DialogCase& item : cases) {
        const QString actionText = QString::fromLatin1(item.actionText);
        QAction* action = findActionByText(window, actionText);
        QVERIFY2(action != nullptr, qPrintable(actionText));
        const QString pngPath = qaDir() + QLatin1Char('/') + QString::fromLatin1(item.pngName);

        bool found = false;
        bool saved = false;
        QString title;
        QString clippedDetail;
        QSize dialogSize;
        int clipped = 0;
        int widgets = 0;
        QTimer::singleShot(150, &window, [&]() {
            QWidget* modal = QApplication::activeModalWidget();
            if (modal == nullptr)
                return;
            found = true;
            title = modal->windowTitle();
            if (auto* dlg = qobject_cast<QDialog*>(modal)) {
                if (dlg->layout() != nullptr) {
                    dlg->layout()->activate();
                    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
                }
            }
            dialogSize = modal->size();
            widgets = modal->findChildren<QWidget*>().size();
            const QRect allowed = modal->rect().adjusted(-1, -1, 1, 1);
            for (QWidget* child : modal->findChildren<QWidget*>()) {
                if (!child->isVisible() || child->window() != modal || child->parentWidget() == nullptr)
                    continue;
                const QRect mapped(child->mapTo(modal, QPoint(0, 0)), child->size());
                if (!allowed.contains(mapped)) {
                    ++clipped;
                    if (clippedDetail.isEmpty()) {
                        clippedDetail = QStringLiteral("%1(%2,%3 %4x%5 in %6x%7)")
                                            .arg(child->metaObject()->className())
                                            .arg(mapped.x())
                                            .arg(mapped.y())
                                            .arg(mapped.width())
                                            .arg(mapped.height())
                                            .arg(modal->width())
                                            .arg(modal->height());
                    }
                }
            }
            const QPixmap pixmap = modal->grab();
            if (!pixmap.isNull())
                saved = pixmap.save(pngPath, "PNG");
            if (auto* dlg = qobject_cast<QDialog*>(modal))
                dlg->reject();
            else
                modal->close();
        });
        action->trigger();

        QVERIFY2(found, qPrintable(actionText));
        QVERIFY2(title == QString::fromLatin1(item.expectedTitle),
                 qPrintable(QStringLiteral("%1 title='%2'").arg(actionText, title)));
        QVERIFY2(saved, qPrintable(pngPath));
        QVERIFY2(QFileInfo(pngPath).size() > 1000, qPrintable(pngPath));
        QVERIFY2(dialogSize.width() >= item.minWidth && dialogSize.height() >= item.minHeight,
                 qPrintable(QStringLiteral("%1 size=%2x%3").arg(actionText).arg(dialogSize.width()).arg(dialogSize.height())));
        QVERIFY2(clipped == 0,
                 qPrintable(QStringLiteral("%1 clipped=%2 %3").arg(actionText).arg(clipped).arg(clippedDetail)));
        QVERIFY(widgets > 0);
        std::printf("M34 UI dialog: %-24s png=%s size=%dx%d widgets=%d clipped=0\n", item.expectedTitle,
                    qPrintable(QFileInfo(pngPath).fileName()), dialogSize.width(), dialogSize.height(), widgets);
        std::fflush(stdout);
    }
    window.close();
    QTest::qWait(50);
}

void TestM34UiQa::testNavMeshOverlayToggle()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M34_NavMesh_QA");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("m34_navmesh.esp")), true, pluginOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M34_QA_NavMesh_World");
    worldOptions.displayName = QStringLiteral("M34 QA NavMesh World");
    worldOptions.format = WorldspaceFormat::Tes5SkyrimSe;
    worldOptions.gridSize = 1;
    worldOptions.baseGroundHeight = 256.0f;
    worldOptions.profile = StarterHeightProfile::Flat;
    NewWorldspaceResult worldResult;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
             qPrintable(worldResult.error));
    QVERIFY(!worldResult.cellFormIds.isEmpty());
    const quint32 cellId = worldResult.cellFormIds.first();

    MainWindow window;
    window.setData(&data);
    auto* viewport = window.findChild<NifViewportWidget*>();
    QVERIFY(viewport);
    QAction* bakeAction = window.findChild<QAction*>(QStringLiteral("actionBakeNavMeshOverlay"));
    QVERIFY(bakeAction);

    const auto recordCount = [&data]() {
        int total = 0;
        for (IRecordCollection* collection : data.allCollections())
            total += collection ? collection->count() : 0;
        return total;
    };
    const int recordsBefore = recordCount();
    const int undoBefore = data.getUndoStack() ? data.getUndoStack()->undoCount() : 0;
    window.loadCellIntoViewport(cellId);
    QCOMPARE(window.loadedCellFormId(), cellId);
    bakeAction->trigger();
    QVERIFY(window.isNavMeshOverlayBaked());
    QVERIFY(window.isNavMeshOverlayVisible());
    QVERIFY(window.navMeshTriangleCount() > 0);
    QVERIFY(window.navMeshWalkableArea() > 0.0);
    QCOMPARE(viewport->navmeshTriangleCount(), window.navMeshTriangleCount());
    const int bakedTriangles = window.navMeshTriangleCount();
    const double bakedArea = window.navMeshWalkableArea();

    bakeAction->trigger();
    QVERIFY(!window.isNavMeshOverlayVisible());
    QVERIFY(!viewport->isNavmeshOverlayVisible());
    QCOMPARE(window.navMeshTriangleCount(), bakedTriangles);
    bakeAction->trigger();
    QVERIFY(window.isNavMeshOverlayVisible());
    QVERIFY(viewport->isNavmeshOverlayVisible());
    QCOMPARE(window.navMeshTriangleCount(), bakedTriangles);

    const int recordsAfter = recordCount();
    const int undoAfter = data.getUndoStack() ? data.getUndoStack()->undoCount() : 0;
    QCOMPARE(recordsAfter, recordsBefore);
    QCOMPARE(undoAfter, undoBefore);
    std::printf("M34 editor navmesh overlay: cell=0x%08x triangles=%d area=%.0f toggle=ok records_unchanged=%d "
                "undo_unchanged=%d\n",
                cellId, bakedTriangles, bakedArea, recordsAfter == recordsBefore ? 1 : 0,
                undoAfter == undoBefore ? 1 : 0);
    std::fflush(stdout);
}

void TestM34UiQa::testIsolatedEditorLaunch()
{
    const QString exe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck.exe");
    QVERIFY2(QFileInfo::exists(exe), qPrintable(exe));
    QTemporaryDir isolatedDir;
    QVERIFY(isolatedDir.isValid());
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PATH"), QStringLiteral("C:\\Windows\\System32;C:\\Windows"));
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(isolatedDir.path());
    process.start(exe, QStringList());
    QVERIFY2(process.waitForStarted(15000), qPrintable(process.errorString()));
    const qint64 pid = process.processId();
    QTest::qWait(2500);
    const bool running = process.state() != QProcess::NotRunning;
    const QByteArray err = process.readAllStandardError();
    if (!running) {
        const QByteArray out = process.readAllStandardOutput();
        QVERIFY2(false, qPrintable(QStringLiteral("openck.exe exited early code=%1 error=%2 stderr=%3 stdout=%4")
                                       .arg(process.exitCode())
                                       .arg(process.errorString(), QString::fromLocal8Bit(err),
                                            QString::fromLocal8Bit(out))));
    }
    const QString lowerErr = QString::fromLocal8Bit(err).toLower();
    QVERIFY2(!lowerErr.contains(QStringLiteral("missing")) && !lowerErr.contains(QStringLiteral("cannot find")),
             qPrintable(QString::fromLocal8Bit(err)));
    process.kill();
    process.waitForFinished(5000);
    std::printf("M34 editor isolated launch: exe=%s pid=%lld running_after_2500ms=%d missing_dll_errors=0\n",
                QFileInfo(exe).fileName().toUtf8().constData(), static_cast<long long>(pid), running ? 1 : 0);
    std::fflush(stdout);
}

void TestM34UiQa::testMigratedTes3Screenshot()
{
    const QString root = qaDir() + QStringLiteral("/m34_migrate_fixture");
    QDir(root).removeRecursively();
    QVERIFY(QDir().mkpath(root));
    const QString sourceData = root + QStringLiteral("/source_data");
    const QString srcPath = root + QStringLiteral("/m34_src.esp");
    const QString outDir = root + QStringLiteral("/migrated");
    const QString outPlugin = outDir + QStringLiteral("/M34_Migrated_TES5.esp");
    const QString reportPath = qaDir() + QStringLiteral("/m34_migration_report.json");
    QVERIFY(QDir().mkpath(outDir));
    const QByteArray nif = buildNetImmerse4QuadNif(QStringLiteral("textures\\m34\\statue.dds"));
    QVERIFY(nif.startsWith("NetImmerse File Format, Version 4.0.0.2"));
    QVERIFY(writeFileBytes(sourceData + QStringLiteral("/meshes/m34/statue.nif"), nif));

    const QString worldId = QStringLiteral("M34_Migrated_World");
    {
        QTemporaryDir tempPaths;
        FilePaths paths;
        paths.dataDir.setPath(tempPaths.path());
        paths.programDir.setPath(tempPaths.path());
        NewPluginOptions pluginOptions;
        pluginOptions.game = GameFormat::Game::Morrowind;
        pluginOptions.author = QStringLiteral("OpenCK_M34_QA");
        Document document(QStringList(), srcPath, true, pluginOptions, paths);
        Data& data = document.getData();

        NewWorldspaceOptions worldOptions;
        worldOptions.editorId = worldId;
        worldOptions.displayName = QStringLiteral("M34 Migrated Hills");
        worldOptions.format = WorldspaceFormat::Tes3Morrowind;
        worldOptions.gridSize = 2;
        worldOptions.baseGroundHeight = 192.0f;
        worldOptions.profile = StarterHeightProfile::GentleHills;
        NewWorldspaceResult worldResult;
        QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
                 qPrintable(worldResult.error));

        struct LtexFixture
        {
            const char* editorId;
            quint32 index;
            const char* texturePath;
        };
        const LtexFixture ltexFixtures[] = {
            {"M34_Migrated_GroundTex", 0, "textures\\m34\\ground.dds"},
            {"M34_Migrated_RoadTex", 1, "textures\\m34\\road.dds"},
        };
        for (const LtexFixture& fixture : ltexFixtures) {
            Tes3Record ltex;
            ltex.blank();
            ltex.code = NAME('LTEX');
            ltex.formId = data.nextTes3FormId();
            ltex.editorId = QString::fromLatin1(fixture.editorId);
            ltex.nameIndex = 0;
            ltex.nameRaw = zbytes(ltex.editorId);
            ltex.loadOrder = {NAME('NAME'), NAME('INTV'), NAME('DATA')};
            QByteArray intv(4, '\0');
            std::memcpy(intv.data(), &fixture.index, 4);
            ltex.rawSubRecords.append(RawSubRecord{NAME('INTV'), intv});
            ltex.rawSubRecords.append(RawSubRecord{NAME('DATA'), zbytes(QString::fromLatin1(fixture.texturePath))});
            data.tes3CollectionFor(NAME('LTEX'))->add(ltex);
        }
        const QString roadLtexId = QStringLiteral("M34_Migrated_RoadTex");

        Tes3Record stat;
        stat.blank();
        stat.code = NAME('STAT');
        stat.formId = data.nextTes3FormId();
        stat.editorId = QStringLiteral("M34_Migrated_Statue");
        stat.nameIndex = 0;
        stat.nameRaw = zbytes(stat.editorId);
        stat.loadOrder = {NAME('NAME'), NAME('MODL')};
        stat.rawSubRecords.append(RawSubRecord{NAME('MODL'), zbytes(QStringLiteral("meshes\\m34\\statue.nif"))});
        data.tes3CollectionFor(NAME('STAT'))->add(stat);

        const QVector<QPointF> road = {QPointF(4300.0, 4550.0), QPointF(5150.0, 5850.0),
                                       QPointF(6500.0, 6500.0), QPointF(7850.0, 5550.0)};
        RoadPaintResult roadResult;
        QVERIFY2(paintRoadPath(data, worldId, road, 320.0f, 220.0f, true, roadLtexId, nullptr, &roadResult),
                 qPrintable(roadResult.error));
        QVERIFY(roadResult.paintedTileCount > 0);

        ScatterPropsOptions scatter;
        scatter.count = 16;
        scatter.seed = 34;
        scatter.radius = 520.0f;
        scatter.minSpacing = 120.0f;
        scatter.minScale = 0.85f;
        scatter.maxScale = 1.25f;
        ScatterPropsResult scatterResult;
        QVERIFY2(scatterProps(data, worldId, 6450.0f, 6900.0f, {BaseObjectRef{0, stat.editorId}}, scatter, nullptr,
                              &scatterResult),
                 qPrintable(scatterResult.error));
        QCOMPARE(scatterResult.placedCount, 16);

        document.save(srcPath);
        QByteArray srcBytes;
        QVERIFY(readFileBytes(srcPath, srcBytes));
        QVERIFY(srcBytes.startsWith("TES3"));
        QVERIFY2(srcBytes.contains("statue.nif"), "TES3 fixture lost the STAT MODL path");
    }

    Tes3To5Options options;
    options.worldspaceEditorId = worldId;
    options.worldspaceName = QStringLiteral("M34 Migrated Hills");
    options.sourceDataDir = sourceData;
    QStringList progress;
    options.progress = [&progress](const QString& line) { progress.append(line); };
    MigrationReport report;
    QVERIFY2(migrateTes3ToTes5(srcPath, outPlugin, reportPath, options, &report), qPrintable(report.error));
    QVERIFY(report.ok);
    QVERIFY(report.meshesConverted >= 1);
    QVERIFY(QFileInfo::exists(outPlugin));
    const QString upgradedNif = outDir + QStringLiteral("/Data/meshes/m34/statue.nif");
    QByteArray upgraded;
    QVERIFY2(readFileBytes(upgradedNif, upgraded), qPrintable(upgradedNif));
    QVERIFY2(upgraded.startsWith("Gamebryo File Format, Version 20.2.0.7"), "upgraded NIF header mismatch");
    // Supply the referenced diffuse textures so terrain, road and upgraded markers render visibly.
    QVERIFY(writeFileBytes(outDir + QStringLiteral("/Data/textures/m34/statue.dds"),
                           buildSolidDds(64, 64, 70, 140, 230)));
    QVERIFY(writeFileBytes(outDir + QStringLiteral("/Data/textures/m34/ground.dds"),
                           buildSolidDds(64, 64, 92, 126, 72)));
    QVERIFY(writeFileBytes(outDir + QStringLiteral("/Data/textures/m34/road.dds"),
                           buildSolidDds(64, 64, 142, 122, 98)));

    const QString cellId = worldId + QStringLiteral("_Cell_1_1");
    const QString engineExe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    QVERIFY2(QFileInfo::exists(engineExe), qPrintable(engineExe));
    const QString shotPath = qaDir() + QStringLiteral("/migrated_tes3_to_tes5.ppm");
    QFile::remove(shotPath);
    QProcess engine;
    engine.setProcessChannelMode(QProcess::MergedChannels);
    engine.start(engineExe, {QStringLiteral("--game"), outPlugin, QStringLiteral("--data-dir"),
                             outDir + QStringLiteral("/Data"), QStringLiteral("--cell"), cellId,
                             QStringLiteral("--screenshot"), shotPath, QStringLiteral("--hour"),
                             QStringLiteral("10"), QStringLiteral("--weather"), QStringLiteral("clear"),
                             QStringLiteral("--yaw"), QStringLiteral("0.0"), QStringLiteral("--pitch"),
                             QStringLiteral("-0.16")});
    QVERIFY2(engine.waitForStarted(15000), qPrintable(engine.errorString()));
    QVERIFY2(engine.waitForFinished(120000), "openck_engine timed out on migrated fixture");
    const QByteArray output = engine.readAll();
    QVERIFY2(writeFileBytes(qaDir() + QStringLiteral("/migrated_tes3_to_tes5.log"), output),
             "could not write migrated screenshot log");
    if (engine.exitCode() != 0 || !QFileInfo::exists(shotPath))
        qWarning().noquote() << "M34 migrated engine output:\n" << QString::fromLocal8Bit(output);
    QCOMPARE(engine.exitCode(), 0);
    QVERIFY2(QFileInfo::exists(shotPath) && QFileInfo(shotPath).size() > 100000, qPrintable(shotPath));
    const QString text = QString::fromLocal8Bit(output);
    QVERIFY2(text.contains(QStringLiteral("terrain_cells=")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("grounded=1")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("model_errors: unique=0")), qPrintable(text));
    QVERIFY2(metricValue(text, QStringLiteral("textured_terrain_shapes=")) > 0, qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("openck_engine 3.0.0 screenshot:")), qPrintable(text));

    // Companion headless load reports process-level fatal/leak counts.
    QProcess headless;
    headless.setProcessChannelMode(QProcess::MergedChannels);
    headless.start(engineExe, {QStringLiteral("--headless-load"), outPlugin, QStringLiteral("--data-dir"),
                               outDir + QStringLiteral("/Data"), QStringLiteral("--cell"), cellId,
                               QStringLiteral("--play-in-editor")});
    QVERIFY2(headless.waitForStarted(15000), qPrintable(headless.errorString()));
    QVERIFY2(headless.waitForFinished(120000), "openck_engine --headless-load timed out on migrated fixture");
    const QByteArray headlessOutput = headless.readAll();
    QVERIFY2(writeFileBytes(qaDir() + QStringLiteral("/migrated_tes3_to_tes5.headless.log"), headlessOutput),
             "could not write migrated headless log");
    QCOMPARE(headless.exitCode(), 0);
    const QString headlessText = QString::fromLocal8Bit(headlessOutput);
    QVERIFY2(headlessText.contains(QStringLiteral("bodies: fatal_errors=0 leaked=0")), qPrintable(headlessText));
    QVERIFY2(headlessText.contains(QStringLiteral("model_errors: unique=0")), qPrintable(headlessText));
    std::printf("M34 migrated TES3->TES5 screenshot: cell=%s png=%s meshes_upgraded=%d meshes_skipped=%d "
                "refs=%d cells=%d terrain=%d nif_header=20.2.0.7\n",
                cellId.toUtf8().constData(), QFileInfo(shotPath).fileName().toUtf8().constData(),
                report.meshesConverted, report.meshesSkipped, report.refsConverted, report.cellsConverted,
                report.landCellsWritten);
    std::fflush(stdout);
}

QTEST_MAIN(TestM34UiQa)
#include "test_m34_ui_qa.moc"
