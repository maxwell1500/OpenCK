#include <QTest>
#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QOpenGLWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QTemporaryDir>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>

#include "../../libs/files/esm/refrecord.hpp"
#include "../../libs/files/filepaths.hpp"
#include "../../libs/files/log/logger.hpp"
#include "../../src/model/tools/undostack.hpp"
#include "../../src/model/world/data.hpp"
#include "../../src/model/doc/document.hpp"
#include "../../src/model/tools/worldspacebuilder.hpp"
#include "../../src/model/tools/undostack.hpp"
#include "../../src/view/window/mainwindow.hpp"
#include "../../src/view/window/nifviewportwidget.hpp"
#include "../../src/view/window/windowlayout.hpp"
#include "../../src/view/window/cellsdialog.hpp"
#include "../../src/view/window/worldspacedialog.hpp"
#include "../../src/view/window/preferencesdialog.hpp"
#include "../../src/view/window/commandpalettedialog.hpp"
#include "../../src/model/doc/messages.hpp"
#include <QFile>
#include <QSet>
#include <QTableView>
#include <QTreeWidget>
#include <QListWidget>
#include <QLineEdit>

namespace {

// Consolidated top-level menu bar (Option C UI overhaul).
const QStringList kCanonicalMenus = {
    QStringLiteral("File"),
    QStringLiteral("Edit"),
    QStringLiteral("View"),
    QStringLiteral("World"),
    QStringLiteral("Character"),
    QStringLiteral("Gameplay"),
    QStringLiteral("Tools"),
    QStringLiteral("Plugins"),
    QStringLiteral("Window"),
    QStringLiteral("Help"),
};

QStringList menuBarTitles(const QMainWindow& window)
{
    QStringList titles;
    for (QAction* action : window.menuBar()->actions())
    {
        if (QMenu* menu = action->menu())
            titles << menu->title();
    }
    return titles;
}

/// A MainWindow wired to an empty Data model, matching the state a user reaches
/// after File > Data with no plugin selected.
struct Fixture
{
    FilePaths paths;
    Data data;
    MainWindow window;

    Fixture() : data(QStringList(), paths) { window.setData(&data); }
};

} // namespace

class TestMainWindow : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testCanonicalMenuBar();
    void testRenderWindowIsPinnedCentralDock();
    void testDefaultLayoutPlacesDocks();
    void testViewMenuTogglesDriveViewport();
    void testCameraSpeedScalesMovement();
    void testCoordinateReadoutTracksCameraAndSelection();
    void testDocksMenuListsEveryDock();
    void testLockDocksFreezesDockFeatures();
    void testWindowRendersLayout();
    void testViewportMultiSelectionAndMarquee();
    void testViewportDropToGroundAndDuplicate();
    void testMorrowindCellViewDoubleClicksIntoViewport();
    void testSkyrimExteriorWorldspaceCellViewRendersWorld();
    void testWorldspacesDialog();
    void testNavMeshOverlayBakeToggle();
    void testScriptingToLevelDesignHidesScriptEditor();
    void testPreferencesHasBlenderAndCommandPaletteListsIt();
    void testWorldMenuHasGenerateProceduralLandscape();
    void testWelcomeHubHasThreePrimaryActions();
};

void TestMainWindow::testViewportMultiSelectionAndMarquee()
{
    FilePaths paths;
    Data data(QStringList(), paths);
    auto addRef = [&data](const char* editorId, float x) {
        RefrRecord ref;
        ref.editorId = QString::fromLatin1(editorId);
        ref.formId = 0x00040000 + static_cast<quint32>(x);
        ref.posX = x;
        data.getRefrCollection().add(ref);
    };
    addRef("RefA", 0.0f);
    addRef("RefB", 10000.0f);
    addRef("RefC", 20000.0f);

    MainWindow window;
    window.setData(&data);
    auto* viewport = window.findChild<NifViewportWidget*>();
    QVERIFY(viewport);
    QCOMPARE(viewport->selectedRefIndex(), -1);

    // Shift-style membership: programmatic equivalent of Shift+Click.
    viewport->setSelectedRefIndices({ 0, 2 });
    QCOMPARE(viewport->selectedRefIndices(), QVector<int>({ 0, 2 }));
    QCOMPARE(viewport->selectedRefIndex(), 2);
    QVERIFY(viewport->isRefSelected(0));
    QVERIFY(!viewport->isRefSelected(1));

    // Compatibility: single selection clears the set.
    viewport->setSelectedRefIndex(1);
    QCOMPARE(viewport->selectedRefIndices(), QVector<int>({ 1 }));
    viewport->setSelectedRefIndex(-1);
    QVERIFY(viewport->selectedRefIndices().isEmpty());

    // Marquee: a rectangle around all three marker projections.
    viewport->setSelectedRefIndices({ 0, 1, 2 });
    viewport->setSelectedRefIndex(-1);
    viewport->selectMarqueeRect(QRect(-10000, -10000, 20000, 20000));
    QVERIFY(!viewport->selectedRefIndices().isEmpty());

    // A degenerate rectangle never selects.
    viewport->setSelectedRefIndex(-1);
    viewport->selectMarqueeRect(QRect(0, 0, 1, 1));
    QVERIFY(viewport->selectedRefIndices().isEmpty());
    QVERIFY(viewport->selectedRefIndex() == -1);
}

void TestMainWindow::testViewportDropToGroundAndDuplicate()
{
    FilePaths paths;
    Data data(QStringList(), paths);

    // Add terrain cell and land record with a known base height
    CellRecord cell;
    cell.editorId = QStringLiteral("WildernessCell");
    cell.formId = 0x00010001;
    cell.cellX = 0;
    cell.cellY = 0;
    data.getCellCollection().add(cell);

    LandRecord land;
    land.cellX = 0;
    land.cellY = 0;
    land.baseHeight = 128.0f;
    data.getLandCollection().add(land);

    // Reference floating in the air
    RefrRecord ref;
    ref.editorId = QStringLiteral("FloatingChest");
    ref.formId = 0x00020001;
    ref.posX = 100.0f;
    ref.posY = 100.0f;
    ref.posZ = 500.0f;
    data.getRefrCollection().add(ref);
    data.setRefrParentCell(ref.formId, cell.formId);

    MainWindow window;
    window.setData(&data);
    auto* viewport = window.findChild<NifViewportWidget*>();
    QVERIFY(viewport);

    // 1. Drop to Ground test
    viewport->setSelectedRefIndex(0);
    QCOMPARE(viewport->selectedRefIndex(), 0);
    window.dropViewportSelectionToGround();

    const auto& coll = data.getRefrCollection();
    QCOMPARE(coll.getRecord(0).get().posZ, 128.0f);

    // Undo drop
    QVERIFY(data.getUndoStack()->canUndo());
    data.getUndoStack()->undo();
    QCOMPARE(coll.getRecord(0).get().posZ, 500.0f);

    // Redo drop
    data.getUndoStack()->redo();
    QCOMPARE(coll.getRecord(0).get().posZ, 128.0f);

    // 2. Duplicate in Viewport test
    const int countBefore = coll.size();
    window.duplicateViewportSelection();
    QCOMPARE(coll.size(), countBefore + 1);

    const auto& copy = coll.getRecord(countBefore).get();
    QVERIFY(copy.formId != ref.formId);
    QCOMPARE(copy.posX, 164.0f); // 100 + 64 offset
    QCOMPARE(copy.posY, 164.0f);
    QCOMPARE(data.parentCellOfRefr(copy.formId), cell.formId);

    // Undo duplicate
    QVERIFY(data.getUndoStack()->canUndo());
    data.getUndoStack()->undo();
    QCOMPARE(coll.size(), countBefore);

    // Redo duplicate
    data.getUndoStack()->redo();
    QCOMPARE(coll.size(), countBefore + 1);

    // 3. Delete in Viewport test
    viewport->setSelectedRefIndex(countBefore);
    window.deleteViewportSelection();
    QCOMPARE(coll.size(), countBefore);

    // Undo delete
    QVERIFY(data.getUndoStack()->canUndo());
    data.getUndoStack()->undo();
    QCOMPARE(coll.size(), countBefore + 1);

    // Redo delete
    data.getUndoStack()->redo();
    QCOMPARE(coll.size(), countBefore);

    // 4. Drag and Drop into Viewport test
    window.loadCellIntoViewport(cell.formId);
    window.onObjectDroppedIntoCell(0x5678, QStringLiteral("NewStatObj"), QVector3D(250.0f, 350.0f, 0.0f));
    QCOMPARE(coll.size(), countBefore + 1);
    const auto& dropped = coll.getRecord(coll.size() - 1).get();
    QCOMPARE(dropped.baseId, 0x5678u);
    QCOMPARE(dropped.posX, 250.0f);
    QCOMPARE(dropped.posY, 350.0f);
    QCOMPARE(data.parentCellOfRefr(dropped.formId), cell.formId);
}

void TestMainWindow::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Debug);
    OpenCK::Logging::Logger::instance().init(
        QStringLiteral("C:/Users/max/AppData/Local/Temp/opencode/test_mainwindow_log.txt"));
}

void TestMainWindow::testCanonicalMenuBar()
{
    Fixture f;
    const QStringList titles = menuBarTitles(f.window);

    int previous = -1;
    for (const QString& name : kCanonicalMenus)
    {
        const int index = titles.indexOf(name);
        QVERIFY2(index >= 0, qPrintable(QStringLiteral("Missing top-level menu: %1").arg(name)));
        QVERIFY2(index > previous, qPrintable(QStringLiteral("Menu out of order: %1").arg(name)));
        previous = index;
    }

    // Internal validation ("Run All Tests...") lives under Tools.
    QMenu* tools = f.window.findChild<QMenu*>(QStringLiteral("menuTools"));
    QVERIFY(tools);
    QStringList toolsEntries;
    for (QAction* action : tools->actions())
    {
        if (!action->isSeparator())
            toolsEntries << action->text();
    }
    QVERIFY(toolsEntries.contains(QStringLiteral("Run All Tests...")));
    QVERIFY(toolsEntries.contains(QStringLiteral("Migrate TES3 to TES5...")));

    // Window panels live under Window, not View.
    QMenu* view = f.window.findChild<QMenu*>(QStringLiteral("menuView"));
    QVERIFY(view);
    QStringList viewEntries;
    for (QAction* action : view->actions())
    {
        if (!action->isSeparator())
            viewEntries << action->text();
    }
    QVERIFY(!viewEntries.contains(QStringLiteral("Object Window...")));
}

void TestMainWindow::testRenderWindowIsPinnedCentralDock()
{
    Fixture f;
    auto* manager = f.window.findChild<ads::CDockManager*>();
    QVERIFY(manager);

    // The dock manager owns the QMainWindow's central area, so nothing else may
    // claim it (doing so used to schedule the manager itself for deletion).
    QCOMPARE(f.window.centralWidget(), static_cast<QWidget*>(manager));

    ads::CDockWidget* central = manager->centralWidget();
    QVERIFY(central);
    QVERIFY(qobject_cast<NifViewportWidget*>(central->widget()) != nullptr);

    QVERIFY(!central->features().testFlag(ads::CDockWidget::DockWidgetClosable));
    QVERIFY(!central->features().testFlag(ads::CDockWidget::DockWidgetMovable));
    QVERIFY(!central->features().testFlag(ads::CDockWidget::DockWidgetFloatable));
}

void TestMainWindow::testDefaultLayoutPlacesDocks()
{
    Fixture f;
    auto* manager = f.window.findChild<ads::CDockManager*>();
    QVERIFY(manager);

    WindowLayout::applyDefaultLayout(&f.window);
    f.window.resize(1400, 900);
    f.window.show();
    QTest::qWait(400);

    ads::CDockWidget* objectDock = manager->findDockWidget(QStringLiteral("Object Window"));
    QVERIFY(objectDock);
    QVERIFY(objectDock->isVisible());
    QVERIFY(objectDock->dockAreaWidget());

    ads::CDockWidget* cellDock = manager->findDockWidget(QStringLiteral("Cell View"));
    QVERIFY(cellDock);
    QVERIFY(cellDock->isVisible());

    // Object Window occupies the left column, the Render Window the centre.
    const int objectX = objectDock->dockAreaWidget()->mapToGlobal(QPoint(0, 0)).x();
    const int renderX = manager->centralWidget()->dockAreaWidget()->mapToGlobal(QPoint(0, 0)).x();
    QVERIFY2(objectX < renderX, qPrintable(QStringLiteral("Object Window x=%1, Render Window x=%2")
                                               .arg(objectX).arg(renderX)));

    // Tear down the way the application does. Closing releases the Render
    // Window's GL context; destroying a still-visible window does not.
    f.window.close();
    QTest::qWait(50);
    QFile::remove(QCoreApplication::applicationDirPath()
                  + QStringLiteral("/QtCreationKitSavedSettings.ini"));
}

void TestMainWindow::testViewMenuTogglesDriveViewport()
{
    Fixture f;
    auto* viewport = f.window.findChild<NifViewportWidget*>();
    QVERIFY(viewport);

    const auto action = [&f](const char* name) {
        return f.window.findChild<QAction*>(QString::fromLatin1(name));
    };

    QAction* grid = action("actionToggleGrid");
    QAction* wireframe = action("actionToggleWireframe");
    QAction* bounds = action("actionToggleBounds");
    QAction* sky = action("actionToggleSky");
    QAction* collision = action("actionToggleCollision");
    QVERIFY(grid && wireframe && bounds && sky && collision);

    QVERIFY(!viewport->isGridEnabled());
    QVERIFY(!viewport->isWireframeMode());
    QVERIFY(!viewport->isBoundsEnabled());
    QVERIFY(!viewport->isSkyEnabled());
    QVERIFY(!viewport->isCollisionEnabled());

    grid->setChecked(true);
    QVERIFY(viewport->isGridEnabled());
    wireframe->setChecked(true);
    QVERIFY(viewport->isWireframeMode());
    bounds->setChecked(true);
    QVERIFY(viewport->isBoundsEnabled());
    sky->setChecked(true);
    QVERIFY(viewport->isSkyEnabled());
    collision->setChecked(true);
    QVERIFY(viewport->isCollisionEnabled());

    // The Render Window's own Overlays menu drives the same state, and the
    // View menu checkmarks follow it back.
    auto* gridAct = viewport->findChild<QAction*>(QStringLiteral("gridAction"));
    QVERIFY(gridAct);
    QVERIFY(gridAct->isChecked());
    gridAct->trigger();
    QVERIFY(!viewport->isGridEnabled());
    QVERIFY(!grid->isChecked());
}

void TestMainWindow::testCameraSpeedScalesMovement()
{
    Fixture f;
    auto* viewport = f.window.findChild<NifViewportWidget*>();
    QVERIFY(viewport);

    QAction* normal = f.window.findChild<QAction*>("actionCameraSpeedNormal");
    QAction* fast = f.window.findChild<QAction*>("actionCameraSpeedFast");
    QVERIFY(normal && fast);
    QVERIFY(normal->isChecked());

    const auto forwardStep = [viewport]() {
        const QVector3D before = viewport->cameraPosition();
        QTest::keyClick(viewport, Qt::Key_W);
        return (viewport->cameraPosition() - before).length();
    };

    const float slowStep = forwardStep();
    QVERIFY(slowStep > 0.0f);

    fast->trigger();
    QVERIFY(fast->isChecked());
    QVERIFY(!normal->isChecked());
    QCOMPARE(viewport->cameraSpeedMultiplier(), 2.5f);

    const float fastStep = forwardStep();
    QVERIFY2(qAbs(fastStep / slowStep - 2.5f) < 0.01f,
             qPrintable(QStringLiteral("slow=%1 fast=%2").arg(slowStep).arg(fastStep)));
}

void TestMainWindow::testCoordinateReadoutTracksCameraAndSelection()
{
    FilePaths paths;
    Data data(QStringList(), paths);

    RefrRecord ref;
    ref.editorId = QStringLiteral("TestRef");
    ref.formId = 0x00040001;
    ref.posX = 100.0f;
    ref.posY = 200.0f;
    ref.posZ = 300.0f;
    data.getRefrCollection().add(ref);

    MainWindow window;
    window.setData(&data);

    auto* viewport = window.findChild<NifViewportWidget*>();
    QVERIFY(viewport);
    const QString idle = viewport->coordinateReadout();
    QVERIFY2(idle.contains(QStringLiteral("Cam (")), qPrintable(idle));
    QVERIFY2(idle.contains(QStringLiteral("Ref (-)")), qPrintable(idle));

    // Free-fly movement updates the camera half of the readout.
    QTest::keyClick(viewport, Qt::Key_S);
    const QString moved = viewport->coordinateReadout();
    QVERIFY2(moved != idle, qPrintable(moved));
    QVERIFY2(moved.contains(QStringLiteral("Ref (-)")), qPrintable(moved));

    // Focusing a placed reference reports its game-unit position. (W/E/R are
    // transform-mode shortcuts once a reference is selected, so the camera step
    // above has to run first.)
    viewport->setSelectedRefByDataIndex(0);
    const QString selected = viewport->coordinateReadout();
    QVERIFY2(selected.contains(QStringLiteral("Ref (100.0, 200.0, 300.0)")), qPrintable(selected));
}

void TestMainWindow::testDocksMenuListsEveryDock()
{
    Fixture f;
    QMenu* docksMenu = f.window.findChild<QMenu*>(QStringLiteral("menuDocks"));
    QVERIFY(docksMenu);

    // Docks are created lazily, so the list is rebuilt whenever the menu opens.
    QMetaObject::invokeMethod(docksMenu, "aboutToShow", Qt::DirectConnection);

    QStringList entries;
    for (QAction* action : docksMenu->actions())
    {
        if (action->isSeparator())
            continue;
        entries << QString(action->text()).remove(QLatin1Char('&'));
    }

    QVERIFY(entries.contains(QStringLiteral("Object Window")));
    QVERIFY(entries.contains(QStringLiteral("Cell View")));
    QVERIFY(entries.contains(QStringLiteral("Inspector")));
    QVERIFY(entries.contains(QStringLiteral("Warnings")));
    QVERIFY(entries.contains(QStringLiteral("Object Palette")));
    // The Render Window is pinned: it has no show/hide entry.
    QVERIFY(!entries.contains(QStringLiteral("Render Window")));
}

void TestMainWindow::testLockDocksFreezesDockFeatures()
{
    Fixture f;
    auto* manager = f.window.findChild<ads::CDockManager*>();
    ads::CDockWidget* objectDock = manager->findDockWidget(QStringLiteral("Object Window"));
    QVERIFY(objectDock);
    QVERIFY(objectDock->features().testFlag(ads::CDockWidget::DockWidgetMovable));
    QVERIFY(objectDock->features().testFlag(ads::CDockWidget::DockWidgetFloatable));

    QAction* lock = f.window.findChild<QAction*>("actionLockDocks");
    QVERIFY(lock);
    lock->setChecked(true);
    QVERIFY(!objectDock->features().testFlag(ads::CDockWidget::DockWidgetMovable));
    QVERIFY(!objectDock->features().testFlag(ads::CDockWidget::DockWidgetFloatable));

    lock->setChecked(false);
    QVERIFY(objectDock->features().testFlag(ads::CDockWidget::DockWidgetMovable));
    QVERIFY(objectDock->features().testFlag(ads::CDockWidget::DockWidgetFloatable));
}

void TestMainWindow::testWindowRendersLayout()
{
    Fixture f;
    f.window.resize(1400, 900);
    f.window.show();
    QTest::qWait(500);

    const QPixmap shot = f.window.grab();
    QVERIFY(!shot.isNull());
    // grab() returns device pixels; on a HiDPI-scaled display the captured
    // image is the window size multiplied by the device pixel ratio.
    const qreal dpr = f.window.devicePixelRatio();
    const QSize expected(qRound(f.window.width() * dpr),
                         qRound(f.window.height() * dpr));
    QCOMPARE(shot.size(), expected);

    QString dir = qEnvironmentVariable("OPENCK_LOG_DIR");
    if (dir.isEmpty())
        dir = QDir::tempPath();
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/phase3_mainwindow.png");
    QVERIFY2(shot.save(path), qPrintable(path));
    qInfo() << "Captured layout screenshot:" << path;

    // Mirror the application's close path before the window is destroyed.
    f.window.close();
    QTest::qWait(50);
    QFile::remove(QCoreApplication::applicationDirPath()
                  + QStringLiteral("/QtCreationKitSavedSettings.ini"));
}

void TestMainWindow::testMorrowindCellViewDoubleClicksIntoViewport()
{
    const QString esm = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files/Morrowind.esm");
    if (!QFile(esm).exists()) {
        QSKIP("Morrowind install fixture not present");
        return;
    }

    FilePaths paths;
    paths.dataDir.setPath(QFileInfo(esm).absolutePath());
    Data data(QStringList(), paths);
    QVERIFY(data.preload(QStringLiteral("Morrowind.esm"), false) > 0);
    {
        Messages messages(Message::Info);
        int guard = 0;
        while (!data.continueLoading(messages))
            if (++guard > 5000000)
                break;
    }
    QCOMPARE(data.currentGame(), GameFormat::Game::Morrowind);

    MainWindow window;
    window.setData(&data);
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);

    auto* panel = window.findChild<CellViewPanel*>();
    QVERIFY(panel != nullptr);
    auto* viewport = window.findChild<NifViewportWidget*>();
    QVERIFY(viewport != nullptr);

    CellTableModel* model = panel->cellModel();
    QVERIFY(model != nullptr);
    model->setWorldspace(nullptr, false);

    quint32 targetFid = 0;
    int targetRow = -1;
    for (int r = 0; r < model->rowCount(); ++r) {
        const quint32 f = model->rowFormId(r);
        const int n = f ? data.tes3CellRefs(f).size() : 0;
        if (n >= 5) {
            targetFid = f;
            targetRow = r;
            break;
        }
    }
    QVERIFY2(targetFid != 0, "No MW cell with >= 5 refs found");

    emit panel->cellTable()->doubleClicked(model->index(targetRow, 0));
    QTest::qWait(200);

    QCOMPARE(window.loadedCellFormId(), targetFid);
    QVERIFY2(viewport->cellReferenceCount() > 0, "Viewport never received MW cell references");

    const QPixmap shot = viewport->grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("viewport_render_mw_app.png"));

    const QImage frame = shot.toImage();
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
    QVERIFY2(nonClear >= 120, "Morrowind Cell View frame is empty");
    QVERIFY2(distinct.size() >= 16, "Morrowind Cell View frame has no mesh/texture variation");

    window.close();
    QTest::qWait(50);
}

void TestMainWindow::testSkyrimExteriorWorldspaceCellViewRendersWorld()
{
    const QString esm = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim.esm");
    if (!QFile(esm).exists()) {
        QSKIP("Skyrim SE install fixture not present");
        return;
    }

    FilePaths paths;
    paths.dataDir.setPath(QFileInfo(esm).absolutePath());
    Data data(QStringList(), paths);
    QVERIFY(data.preload(QStringLiteral("Skyrim.esm"), false) > 0);
    {
        Messages messages(Message::Info);
        int guard = 0;
        while (!data.continueLoading(messages))
            if (++guard > 5000000)
                break;
    }
    QCOMPARE(data.currentGame(), GameFormat::Game::Skyrim);

    MainWindow window;
    window.setData(&data);
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);

    auto* panel = window.findChild<CellViewPanel*>();
    QVERIFY(panel != nullptr);
    auto* viewport = window.findChild<NifViewportWidget*>();
    QVERIFY(viewport != nullptr);

    const auto& wsc = data.getWorldspaceCollection();
    int wsIdx = wsc.searchId(QStringLiteral("Tamriel"));
    QVERIFY2(wsIdx >= 0, "Tamriel worldspace not found");
    const WorldspaceRecord* tamriel = &wsc.getRecord(wsIdx).get();

    CellTableModel* model = panel->cellModel();
    QVERIFY(model != nullptr);
    model->setWorldspace(tamriel, false);
    QTest::qWait(100);

    const auto& lands = data.getLandCollection();
    quint32 targetFid = 0;
    int targetRow = -1;
    for (int r = 0; r < model->rowCount(); ++r) {
        const quint32 f = model->rowFormId(r);
        const CellRecord* c = data.cellByFormId(f);
        if (!c || (c->flags & 1) != 0) continue;
        for (int l = 0; l < lands.size(); ++l) {
            const auto& land = lands.getRecord(l).get();
            if (land.cellX == c->cellX && land.cellY == c->cellY && land.hasHeightData) {
                targetFid = f;
                targetRow = r;
                break;
            }
        }
        if (targetFid != 0) break;
    }
    QVERIFY2(targetFid != 0, "No Tamriel exterior cell with LAND found");

    emit panel->cellTable()->doubleClicked(model->index(targetRow, 0));
    QTest::qWait(400);

    QCOMPARE(window.loadedCellFormId(), targetFid);
    QVERIFY2(viewport->hasTerrain(), "Viewport never loaded terrain for Tamriel cell");

    const QPixmap shot = viewport->grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("viewport_render_tamriel_app.png"));

    const QImage frame = shot.toImage();
    const QColor clearColor(42, 46, 54);
    int nonClear = 0;
    QSet<quint32> distinct;
    for (int y = 0; y < frame.height(); y += 3) {
        for (int x = 0; x < frame.width(); x += 3) {
            const QColor px = frame.pixel(x, y);
            if (qAbs(px.red() - clearColor.red()) > 8 || qAbs(px.green() - clearColor.green()) > 8
                || qAbs(px.blue() - clearColor.blue()) > 8)
                ++nonClear;
            distinct.insert((px.rgba() >> 8) & 0xFFFFFFu);
        }
    }
    qInfo() << "Tamriel app render nonClear:" << nonClear << "distinct:" << distinct.size();
    QVERIFY2(nonClear >= 500, "Tamriel Cell View frame is empty/black!");
    QVERIFY2(distinct.size() >= 16, "Tamriel Cell View frame has no visual variation!");

    window.close();
    QTest::qWait(50);
}

void TestMainWindow::testWorldspacesDialog()
{
    // Test 1: Morrowind data creates WorldspacesDialog with "Morrowind" worldspace
    {
        FilePaths paths;
        Data data(QStringList(), paths);
        data.configureNewFile(GameFormat::Game::Morrowind, {}, QStringLiteral("test"), 0);
        WorldspacesDialog dlg(&data);
        auto* tree = dlg.findChild<QTreeView*>();
        QVERIFY(tree != nullptr);
        QVERIFY(tree->model() != nullptr);
        QCOMPARE(tree->model()->rowCount(), 1);
        QCOMPARE(tree->model()->data(tree->model()->index(0, 1)).toString(), QStringLiteral("Morrowind"));
        QCOMPARE(tree->model()->data(tree->model()->index(0, 2)).toString(), QStringLiteral("Vvardenfell"));
    }

    // Test 2: Standard data with WRLD record loads worldspaces
    {
        FilePaths paths;
        Data data(QStringList(), paths);
        data.configureNewFile(GameFormat::Game::Skyrim, {}, QStringLiteral("test"), 0);
        WorldspaceRecord ws;
        ws.formId = 0x0000003C;
        ws.editorId = QStringLiteral("Tamriel");
        ws.name = QStringLiteral("Skyrim");
        data.getWorldspaceCollection().add(ws);

        WorldspacesDialog dlg(&data);
        auto* tree = dlg.findChild<QTreeView*>();
        QVERIFY(tree != nullptr);
        QVERIFY(tree->model() != nullptr);
        QCOMPARE(tree->model()->rowCount(), 1);
        QCOMPARE(tree->model()->data(tree->model()->index(0, 1)).toString(), QStringLiteral("Tamriel"));
        QCOMPARE(tree->model()->data(tree->model()->index(0, 2)).toString(), QStringLiteral("Skyrim"));
    }
}

void TestMainWindow::testNavMeshOverlayBakeToggle()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M27_UI_Test");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("m27_ui_navmesh.esp")), true,
                      pluginOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M27_UI_NavMesh_World");
    worldOptions.displayName = QStringLiteral("M27 UI NavMesh World");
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
    QMenu* worldMenu = window.findChild<QMenu*>(QStringLiteral("menuWorld"));
    QVERIFY(worldMenu);
    QVERIFY(worldMenu->actions().contains(bakeAction));

    int undoBefore = data.getUndoStack() ? data.getUndoStack()->undoCount() : 0;
    window.loadCellIntoViewport(cellId);
    QCOMPARE(window.loadedCellFormId(), cellId);
    QVERIFY(!window.isNavMeshOverlayBaked());
    QVERIFY(!window.isNavMeshOverlayVisible());

    bakeAction->trigger();
    QVERIFY(window.isNavMeshOverlayBaked());
    QVERIFY(window.isNavMeshOverlayVisible());
    QVERIFY(window.navMeshTriangleCount() > 0);
    QVERIFY(window.navMeshWalkableArea() > 0.0);
    QVERIFY(viewport->isNavmeshOverlayVisible());
    QCOMPARE(viewport->navmeshTriangleCount(), window.navMeshTriangleCount());
    const int bakedTriangles = window.navMeshTriangleCount();
    const double bakedArea = window.navMeshWalkableArea();

    // Toggle hides/shows the overlay without rebaking or mutating the plugin.
    bakeAction->trigger();
    QVERIFY(!window.isNavMeshOverlayVisible());
    QVERIFY(!viewport->isNavmeshOverlayVisible());
    QCOMPARE(window.navMeshTriangleCount(), bakedTriangles);
    QCOMPARE(window.navMeshWalkableArea(), bakedArea);

    bakeAction->trigger();
    QVERIFY(window.isNavMeshOverlayVisible());
    QVERIFY(viewport->isNavmeshOverlayVisible());
    QCOMPARE(window.navMeshTriangleCount(), bakedTriangles);
    QCOMPARE(window.navMeshWalkableArea(), bakedArea);
    int undoAfter = data.getUndoStack() ? data.getUndoStack()->undoCount() : 0;
    QCOMPARE(undoAfter, undoBefore);

    std::printf("M27 editor navmesh overlay: cell=0x%08x triangles=%d area=%.0f toggle=ok undo_unchanged=1\n",
                cellId, bakedTriangles, bakedArea);
    std::fflush(stdout);
}

void TestMainWindow::testScriptingToLevelDesignHidesScriptEditor()
{
    Fixture f;
    auto* manager = f.window.findChild<ads::CDockManager*>();
    QVERIFY(manager);
    f.window.resize(1280, 720);
    f.window.show();
    QTest::qWait(200);

    auto clickWorkspace = [&](const QString& label) -> bool {
        QWidget* cw = f.window.menuBar()->cornerWidget(Qt::TopRightCorner);
        if (!cw)
            return false;
        for (auto* btn : cw->findChildren<QPushButton*>())
        {
            if (btn->text() == label)
            {
                btn->click();
                return true;
            }
        }
        return false;
    };

    QVERIFY(clickWorkspace(QStringLiteral("Scripting")));
    QTest::qWait(150);
    ads::CDockWidget* scriptDock = manager->findDockWidget(QStringLiteral("Script Editor"));
    QVERIFY(scriptDock);
    QVERIFY(!scriptDock->isClosed());

    QVERIFY(clickWorkspace(QStringLiteral("Level Design")));
    QTest::qWait(150);
    QVERIFY(scriptDock->isClosed());

    f.window.close();
    QTest::qWait(50);
}

void TestMainWindow::testPreferencesHasBlenderAndCommandPaletteListsIt()
{
    Fixture f;
    PreferencesDialog prefs(&f.window);
    auto* tree = prefs.findChild<QTreeWidget*>();
    QVERIFY(tree);
    QStringList cats;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        cats << tree->topLevelItem(i)->text(0);
    QVERIFY2(cats.contains(QStringLiteral("Blender")),
             qPrintable(QStringLiteral("Categories: %1").arg(cats.join(", "))));

    CommandPaletteDialog cp(&f.window, &f.window);
    auto* search = cp.findChild<QLineEdit*>();
    auto* list = cp.findChild<QListWidget*>();
    QVERIFY(search && list);
    search->setText(QStringLiteral("blender"));
    QVERIFY2(list->count() >= 1, "CommandPalette should list Tools > Blender actions");
}

void TestMainWindow::testWorldMenuHasGenerateProceduralLandscape()
{
    Fixture f;
    QAction* action = f.window.findChild<QAction*>(QStringLiteral("actionGenerateProceduralLandscape"));
    QVERIFY2(action != nullptr, "World > Generate Procedural Landscape... action must exist");
}

void TestMainWindow::testWelcomeHubHasThreePrimaryActions()
{
    MainWindow window;
    auto* openBtn = window.findChild<QPushButton*>(QStringLiteral("welcomeOpenRetailBtn"));
    auto* newGameBtn = window.findChild<QPushButton*>(QStringLiteral("welcomeNewGameProjectBtn"));
    auto* migrateBtn = window.findChild<QPushButton*>(QStringLiteral("welcomeMigrateTes3Btn"));
    QVERIFY2(openBtn != nullptr, "Welcome Hub must expose Open Mod / Plugin button");
    QVERIFY2(newGameBtn != nullptr, "Welcome Hub must expose New Standalone Game button");
    QVERIFY2(migrateBtn != nullptr, "Welcome Hub must expose Migrate TES3 -> TES5 button");
}

QTEST_MAIN(TestMainWindow)
#include "test_mainwindow.moc"
