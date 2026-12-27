#include "mainwindow.hpp"

#include "ui_mainwindow.h"

#include "../../model/tools/searchalgorithm.hpp"
#include "../../model/tools/npcvalidator.hpp"
#include "../../model/tools/weaponvalidator.hpp"
#include "../../model/tools/questvalidator.hpp"
#include "../../model/tools/coveragevalidator.hpp"
#include "../../model/tools/undostack.hpp"
#include "../../model/tools/macrocommand.hpp"
#include "../../model/tools/addrecordcommand.hpp"
#include "../../model/tools/blankrecordfactory.hpp"
#include "../../model/world/idtable.hpp"
#include "../../model/tools/editrecordcommand.hpp"
#include "../../model/world/data.hpp"
#include "../../model/tools/gitrepository.hpp"
#include "../../model/tools/perforcerepository.hpp"
#include "../../model/tools/primitivemeshgenerator.hpp"
#include "../../model/tools/plugincompactor.hpp"
#include "../../model/tools/formidcompactor.hpp"
#include "../../model/tools/bnetclient.hpp"
#include "../../model/tools/assetresolver.hpp"
#include "../../model/tools/btdterrain.hpp"
#include "../../model/tools/blenderlauncher.hpp"
#include "../../model/doc/messages.hpp"
#include "../../model/doc/document.hpp"
#include "filepaths.hpp"
#include "searchdialog.hpp"
#include "loadorderdialog.hpp"
#include "windowlayout.hpp"
#include "masterslistdialog.hpp"
#include "conflictdialog.hpp"
#include "../../../libs/files/nif/matfile.hpp"
#include "../../../libs/files/esm/Tes3record.hpp"
#include "nifviewportwidget.hpp"
#include "gamepadnavigator.hpp"
#include "recordeditsession.hpp"
#include "qtformdialogmanager.hpp"
#include <QTimer>
#include <QProgressDialog>
#include <QThread>
#include "scripteditorwidget.hpp"
#include "scriptmanagerdialog.hpp"
#include "dialogueeditorwidget.hpp"
#include "formideditorwidget.hpp"
#include "assetbrowserwidget.hpp"
#include "spellwizard.hpp"
#include "pluginmergedialog.hpp"
#include "conflictresolutiondialog.hpp"
#include "dialoguetreeeditor.hpp"
#include "questgrapheditor.hpp"
#include "aipackageeditor.hpp"
#include "weatherlighteditor.hpp"
#include "navmesheditor.hpp"
#include "watereditor.hpp"
#include "celltransitionseditor.hpp"
#include "landscapeeditor.hpp"
#include "objectpalette.hpp"
#include "materialeditor.hpp"
#include "soundeditor.hpp"
#include "archivebrowserdialog.hpp"
#include "animationeditor.hpp"
#include "particleeffectseffecteditor.hpp"
#include "planeteditordialog.hpp"
#include "opalplacementdialog.hpp"
#include "starfieldtoolsdialog.hpp"
#include "papyrusdebugger.hpp"
#include "papyruscompiler.hpp"
#include "../../../libs/files/ba2/ba2archive.hpp"
#include "../../../libs/files/ba2/bsaarchive.hpp"
#include "loadorderoptimizerdialog.hpp"
#include "externaltoolsdialog.hpp"
#include "logger.hpp"
#include "preferencesdialog.hpp"
#include "worldspacedialog.hpp"
#include "cellsdialog.hpp"
#include "objectwindowdialog.hpp"
#include <QTableView>
#include "qtformdialogmanager.hpp"
#include "../../model/tools/formcomponentsresolver.hpp"
#include "../../model/tools/worldspacebuilder.hpp"
#include "../../model/tools/worldauthoring.hpp"
#include "../../model/tools/procedurallandscape.hpp"
#include "../../model/tools/terrainedit.hpp"
#include <QRandomGenerator>
#include "../../model/tools/navmeshgenerator.hpp"
#include "../../../libs/files/esm/achrrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/npcrecord.hpp"
#include "../../../libs/files/esm/tes3datalayout.hpp"
#include "../../../libs/files/nif/nifparser.hpp"
#include <QHash>
#include <QMatrix4x4>
#include <QSet>
#include "exportdialog.hpp"
#include "batchexportdialog.hpp"
#include "exporttemplatesdialog.hpp"
#include "bashedpatchdialog.hpp"
#include "modmanagerdialog.hpp"
#include "migrationdialog.hpp"
#include "../../model/tools/facegenexporter.hpp"
#include "tes3to5migratedialog.hpp"
#include "recorddiffdialog.hpp"
#include "pluginmergedialog.hpp"
#include "validationreportdialog.hpp"
#include "inspectorwidget.hpp"
#include "testlogdialog.hpp"
#include "warningsdockwidget.hpp"
#include "previewwindowdock.hpp"
#include "../../model/tools/assetvalidator.hpp"
#include "../../model/tools/assetdependencyscanner.hpp"
#include "../../model/tools/batchtools.hpp"
#include "../../model/tools/lodgenerator.hpp"
#include "../../model/world/shortcutmanager.hpp"
#include "shortcuteditordialog.hpp"
#include "toolbarcustomizationdialog.hpp"
#include "thememanager.hpp"
#include "commandpalettedialog.hpp"
#include "../widgets/iconhelper.hpp"
#include "../../../libs/files/ini/ckconfiginspector.hpp"

#include <QButtonGroup>

#include <QInputDialog>
#include <QActionGroup>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeView>
#include <QDesktopServices>
#include <QUrl>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMenu>
#include <QAction>
#include <QMessageBox>
#include <QKeySequence>
#include <QDockWidget>
#include <QLabel>
#include <QProgressBar>
#include <QShortcut>
#include <QPushButton>
#include <QComboBox>
#include <QFormLayout>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QDialog>
#include <QLineEdit>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QHeaderView>
#include <QFileDialog>
#include <QFrame>
#include <QListWidget>
#include <QProcess>
#include <QStyle>
#include <QPlainTextEdit>
#include <QSettings>
#include <QCloseEvent>
#include <QRegularExpression>
#include <cmath>
#include <QVector3D>

#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/esmwriter.hpp"
#include "../../../libs/files/esm/gameformat.hpp"
#include "../../model/world/idcollection.hpp"
#include "../../model/game/gameownershipguard.hpp"
#include "../../model/game/gametemplate.hpp"
#include "gameexporterdialog.hpp"
#include <QFontDatabase>

namespace
{

GameId gameIdFromFormat(GameFormat::Game format)
{
    switch (format)
    {
    case GameFormat::Game::Morrowind: return Game_Morrowind;
    case GameFormat::Game::Oblivion:  return Game_Oblivion;
    case GameFormat::Game::Skyrim:    return Game_Skyrim;
    case GameFormat::Game::Fallout4:  return Game_Fallout4;
    case GameFormat::Game::Starfield: return Game_Starfield;
    default:                          return Game_None;
    }
}

QString genreFromTemplateKind(GameTemplateKind kind)
{
    switch (kind)
    {
    case GameTemplateKind::SciFiShooterStarter:
        return QStringLiteral("shooter");
    case GameTemplateKind::FantasyRpgStarter:
    case GameTemplateKind::BlankOriginal:
    default:
        return QStringLiteral("rpg");
    }
}

struct NavNifGeometry
{
    QVector<QVector3D> vertices;
    QVector<unsigned int> indices;
};

QVector3D navPointFromGame(const QVector3D& p)
{
    return QVector3D(p.x(), p.z(), -p.y());
}

QVector3D gamePointFromNav(const QVector3D& p)
{
    return QVector3D(p.x(), -p.z(), p.y());
}

void collectNavNifGeometry(const Nif::Node* node, const QMatrix4x4& parent, NavNifGeometry& out)
{
    if (!node)
        return;
    const QMatrix4x4 cumulative = parent * node->transform.localMatrix();
    for (const Nif::TriShape& shape : node->shapes)
    {
        if (shape.vertices.isEmpty())
            continue;
        const QMatrix4x4 xform = cumulative * shape.transform.localMatrix();
        const unsigned int base = static_cast<unsigned int>(out.vertices.size());
        for (const Nif::Vector3& v : shape.vertices)
            out.vertices.append(xform.map(QVector3D(v.x, v.y, v.z)));
        const int vertexCount = shape.vertices.size();
        if (!shape.indices.isEmpty())
        {
            for (int i = 0; i + 2 < shape.indices.size(); i += 3)
            {
                const unsigned int a = shape.indices[i];
                const unsigned int b = shape.indices[i + 1];
                const unsigned int c = shape.indices[i + 2];
                if (a < static_cast<unsigned int>(vertexCount) && b < static_cast<unsigned int>(vertexCount)
                    && c < static_cast<unsigned int>(vertexCount))
                {
                    out.indices.append(base + a);
                    out.indices.append(base + b);
                    out.indices.append(base + c);
                }
            }
        }
        else
        {
            for (int i = 0; i + 2 < vertexCount; i += 3)
            {
                out.indices.append(base + static_cast<unsigned int>(i));
                out.indices.append(base + static_cast<unsigned int>(i + 1));
                out.indices.append(base + static_cast<unsigned int>(i + 2));
            }
        }
    }
    for (const Nif::Node* child : node->children)
        collectNavNifGeometry(child, cumulative, out);
}

QString resolveNavNifPath(const Data& data, const QString& modelPath)
{
    const QString dataDir = data.getPaths().dataDir.absolutePath();
    if (dataDir.isEmpty() || modelPath.isEmpty())
        return QString();
    QString norm = modelPath;
    norm.replace(QLatin1Char('\\'), QLatin1Char('/'));
    QString resolved = AssetResolver::resolveOrExtract(norm, dataDir);
    if (resolved.isEmpty() && !norm.startsWith(QStringLiteral("meshes/"), Qt::CaseInsensitive))
        resolved = AssetResolver::resolveOrExtract(QStringLiteral("meshes/") + norm, dataDir);
    return resolved;
}

void appendNavHeightGrid(const float* heights, int gridSize, int gx, int gy, float cellUnits,
                         QVector<QVector3D>& verts, QVector<unsigned int>& indices)
{
    if (!heights || gridSize < 2)
        return;
    const unsigned int base = static_cast<unsigned int>(verts.size());
    const float step = cellUnits / static_cast<float>(gridSize - 1);
    for (int y = 0; y < gridSize; ++y)
    {
        for (int x = 0; x < gridSize; ++x)
        {
            const QVector3D game(static_cast<float>(gx) * cellUnits + static_cast<float>(x) * step,
                                 static_cast<float>(gy) * cellUnits + static_cast<float>(y) * step,
                                 heights[y * gridSize + x]);
            verts.append(navPointFromGame(game));
        }
    }
    for (int y = 0; y + 1 < gridSize; ++y)
    {
        for (int x = 0; x + 1 < gridSize; ++x)
        {
            const unsigned int v00 = base + static_cast<unsigned int>(y * gridSize + x);
            const unsigned int v10 = v00 + 1u;
            const unsigned int v01 = v00 + static_cast<unsigned int>(gridSize);
            const unsigned int v11 = v01 + 1u;
            indices.append(v00);
            indices.append(v10);
            indices.append(v01);
            indices.append(v10);
            indices.append(v11);
            indices.append(v01);
        }
    }
}

struct CellNavMeshBakeResult
{
    bool ok = false;
    QString error;
    QVector<QVector3D> triangles; // game-space (Z-up) triangle soup for the viewport overlay
    QVector<QVector3D> npcMarkers; // placed NPC spawn points (game space)
    int triangleCount = 0;
    double walkableArea = 0.0; // square game units
    bool staticBudgetTruncated = false;
};

CellNavMeshBakeResult bakeCellNavMesh(Data& data, quint32 cellFormId)
{
    CellNavMeshBakeResult result;
    QVector<QVector3D> navVerts;
    QVector<unsigned int> navIndices;
    QHash<QString, NavNifGeometry> geometryCache;
    QSet<QString> failedModels;
    // shortcut: static REFR geometry is capped so O(n^2) edge pairing stays interactive;
    // upgrade to spatial edge hashing if full-cell navmesh over every static mesh is needed.
    constexpr int kMaxStaticTriangles = 4096;
    int staticTriangles = 0;

    auto addModelRef = [&](const QString& modelPath, float px, float py, float pz,
                           float rx, float ry, float rz, float scale) {
        if (modelPath.isEmpty() || staticTriangles >= kMaxStaticTriangles)
            return;
        const QString resolved = resolveNavNifPath(data, modelPath);
        if (resolved.isEmpty() || failedModels.contains(resolved))
            return;
        auto it = geometryCache.find(resolved);
        if (it == geometryCache.end())
        {
            Nif::NifParser parser;
            if (!parser.load(resolved))
            {
                failedModels.insert(resolved);
                return;
            }
            NavNifGeometry geom;
            collectNavNifGeometry(parser.getRoot(), QMatrix4x4(), geom);
            if (geom.indices.isEmpty())
            {
                failedModels.insert(resolved);
                return;
            }
            it = geometryCache.insert(resolved, geom);
        }
        const NavNifGeometry& geom = it.value();
        QMatrix4x4 xform;
        xform.translate(px, py, pz);
        constexpr float kRadToDeg = 57.29577951308232f;
        xform.rotate(rz * kRadToDeg, 0.0f, 0.0f, 1.0f);
        xform.rotate(ry * kRadToDeg, 0.0f, 1.0f, 0.0f);
        xform.rotate(rx * kRadToDeg, 1.0f, 0.0f, 0.0f);
        const float safeScale = (std::isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
        xform.scale(safeScale);

        const unsigned int base = static_cast<unsigned int>(navVerts.size());
        navVerts.reserve(navVerts.size() + geom.vertices.size());
        for (const QVector3D& v : geom.vertices)
            navVerts.append(navPointFromGame(xform.map(v)));
        const int triCount = geom.indices.size() / 3;
        const int take = (std::min)(triCount, kMaxStaticTriangles - staticTriangles);
        navIndices.reserve(navIndices.size() + take * 3);
        for (int t = 0; t < take; ++t)
        {
            navIndices.append(base + geom.indices[t * 3]);
            navIndices.append(base + geom.indices[t * 3 + 1]);
            navIndices.append(base + geom.indices[t * 3 + 2]);
        }
        staticTriangles += take;
        if (take < triCount)
            result.staticBudgetTruncated = true;
    };

    if (data.currentGame() == GameFormat::Game::Morrowind)
    {
        IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
        const Tes3Record* cell = nullptr;
        for (int i = 0; cells && i < cells->size(); ++i)
        {
            if (cells->getFormId(i) == cellFormId)
            {
                cell = &cells->getRecord(i).get();
                break;
            }
        }
        if (!cell)
        {
            result.error = QStringLiteral("No active TES3 cell is loaded.");
            return result;
        }
        quint32 flags = 0;
        qint32 gx = 0, gy = 0;
        bool hasGrid = false;
        for (const RawSubRecord& raw : cell->rawSubRecords)
        {
            if (raw.name == NAME('DATA') && raw.data.size() >= 12)
            {
                std::memcpy(&flags, raw.data.constData(), 4);
                std::memcpy(&gx, raw.data.constData() + 4, 4);
                std::memcpy(&gy, raw.data.constData() + 8, 4);
                hasGrid = true;
                break;
            }
        }
        const bool isInterior = (flags & 1u) != 0 || !hasGrid;
        if (!isInterior)
        {
            IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
            for (int i = 0; lands && i < lands->size(); ++i)
            {
                const Tes3Record& land = lands->getRecord(i).get();
                qint32 lx = 0, ly = 0;
                bool match = false;
                QByteArray vhgt;
                for (const RawSubRecord& raw : land.rawSubRecords)
                {
                    if (raw.name == NAME('INTV') && raw.data.size() >= 8)
                    {
                        std::memcpy(&lx, raw.data.constData(), 4);
                        std::memcpy(&ly, raw.data.constData() + 4, 4);
                        match = (lx == gx && ly == gy);
                    }
                    else if (raw.name == NAME('VHGT') && raw.data.size() >= 4 + 65 * 65)
                    {
                        vhgt = raw.data;
                    }
                }
                if (!match || vhgt.isEmpty())
                    continue;
                float baseHeight = 0.0f;
                std::memcpy(&baseHeight, vhgt.constData(), 4);
                const qint8* deltas = reinterpret_cast<const qint8*>(vhgt.constData() + 4);
                QVector<float> heights(65 * 65);
                float rowUnits = baseHeight;
                for (int r = 0; r < 65; ++r)
                {
                    rowUnits += static_cast<float>(deltas[r * 65]);
                    float colUnits = rowUnits;
                    heights[r * 65] = colUnits * 8.0f;
                    for (int c = 1; c < 65; ++c)
                    {
                        colUnits += static_cast<float>(deltas[r * 65 + c]);
                        heights[r * 65 + c] = colUnits * 8.0f;
                    }
                }
                appendNavHeightGrid(heights.constData(), 65, gx, gy, 8192.0f, navVerts, navIndices);
                break;
            }
        }

        QSet<QString> actorIds;
        for (NAME code : {NAME('NPC_'), NAME('CREA')})
        {
            IdCollection<Tes3Record>* coll = data.tes3CollectionFor(code);
            if (!coll)
                continue;
            for (int i = 0; i < coll->size(); ++i)
            {
                const Tes3Record& rec = coll->getRecord(i).get();
                if (!rec.editorId.isEmpty())
                    actorIds.insert(rec.editorId.toLower());
            }
        }
        for (const Tes3CellRef& ref : data.tes3CellRefs(cellFormId))
        {
            if (actorIds.contains(ref.baseEditorId.toLower()))
            {
                result.npcMarkers.append(QVector3D(ref.posX, ref.posY, ref.posZ));
                continue;
            }
            const QString modelPath = data.tes3ModelPathForName(ref.baseEditorId);
            if (modelPath.isEmpty())
                continue;
            addModelRef(modelPath, ref.posX, ref.posY, ref.posZ, ref.rotX, ref.rotY, ref.rotZ, ref.scale);
        }
    }
    else
    {
        const CellRecord* cell = data.cellByFormId(cellFormId);
        if (!cell)
        {
            result.error = QStringLiteral("No active cell is loaded. Open a cell in Cell View first.");
            return result;
        }
        const bool isInterior = (cell->flags & 1u) != 0;
        const bool isStarfield = data.currentGame() == GameFormat::Game::Starfield;
        const float cellUnits = isStarfield ? 100.0f : 4096.0f;
        const qint32 gx = static_cast<qint32>(cell->cellX);
        const qint32 gy = static_cast<qint32>(cell->cellY);
        if (!isInterior && !isStarfield)
        {
            data.ensureCellTerrainLoaded(cellFormId);
            const auto& lands = data.getLandCollection();
            for (int l = 0; l < lands.size(); ++l)
            {
                const LandRecord& land = lands.getRecord(l).get();
                if (land.cellX != gx || land.cellY != gy)
                    continue;
                QVector<float> heights(33 * 33);
                if (land.hasHeightData)
                {
                    float decoded[33][33];
                    land.getDecodedHeights(decoded);
                    for (int y = 0; y < 33; ++y)
                        for (int x = 0; x < 33; ++x)
                            heights[y * 33 + x] = decoded[y][x];
                }
                else
                {
                    std::fill(heights.begin(), heights.end(), land.baseHeight);
                }
                appendNavHeightGrid(heights.constData(), 33, gx, gy, 4096.0f, navVerts, navIndices);
                break;
            }
        }

        QSet<quint32> actorBaseIds;
        const auto& npcs = data.getNpcCollection();
        for (int i = 0; i < npcs.size(); ++i)
        {
            if (!npcs.getRecord(i).isDeleted())
                actorBaseIds.insert(npcs.getRecord(i).get().formId);
        }
        const auto& creatures = data.getCreatureCollection();
        for (int i = 0; i < creatures.size(); ++i)
        {
            if (!creatures.getRecord(i).isDeleted())
                actorBaseIds.insert(creatures.getRecord(i).get().formId);
        }

        data.ensureCellRefsLoaded(cellFormId);
        auto belongsToCell = [&](float px, float py, quint32 formId) {
            const quint32 parent = data.parentCellOfRefr(formId);
            if (parent != 0)
                return parent == cellFormId;
            if (isInterior)
                return false;
            return static_cast<qint32>(std::floor(px / cellUnits)) == gx
                && static_cast<qint32>(std::floor(py / cellUnits)) == gy;
        };
        const auto& refrs = data.getRefrCollection();
        for (int i = 0; i < refrs.size(); ++i)
        {
            if (refrs.getRecord(i).isDeleted())
                continue;
            const RefrRecord& rec = refrs.getRecord(i).get();
            if (!belongsToCell(rec.posX, rec.posY, rec.formId))
                continue;
            if (actorBaseIds.contains(rec.baseId))
            {
                if (!rec.initiallyDisabled)
                    result.npcMarkers.append(QVector3D(rec.posX, rec.posY, rec.posZ));
                continue;
            }
            if (rec.initiallyDisabled)
                continue;
            const QString modelPath = data.getModelPathForFormId(rec.baseId);
            if (modelPath.isEmpty())
                continue;
            addModelRef(modelPath, rec.posX, rec.posY, rec.posZ, rec.rotX, rec.rotY, rec.rotZ, rec.scale);
        }
        const auto& achrs = data.getAchrCollection();
        for (int i = 0; i < achrs.size(); ++i)
        {
            if (achrs.getRecord(i).isDeleted())
                continue;
            const AchrRecord& rec = achrs.getRecord(i).get();
            if (!belongsToCell(rec.posX, rec.posY, rec.formId))
                continue;
            if (!rec.initiallyDisabled)
                result.npcMarkers.append(QVector3D(rec.posX, rec.posY, rec.posZ));
        }
    }

    NavMeshGenerator generator;
    const NavMeshGenerator::NavMesh nav = generator.generateFromVertices(navVerts, navIndices);
    result.triangles.reserve(nav.triangles.size() * 3);
    for (const NavMeshGenerator::NavTriangle& tri : nav.triangles)
    {
        const QVector3D a = gamePointFromNav(tri.v0);
        const QVector3D b = gamePointFromNav(tri.v1);
        const QVector3D c = gamePointFromNav(tri.v2);
        result.triangles.append(a);
        result.triangles.append(b);
        result.triangles.append(c);
        result.walkableArea += 0.5 * QVector3D::crossProduct(b - a, c - a).length();
    }
    result.triangleCount = nav.triangles.size();
    result.ok = true;
    return result;
}

} // namespace

MainWindow::MainWindow(QWidget *parent) :
    QMainWindow(parent),
    ui(new Ui::mainwindow),
    mData(nullptr),
    mUndoStack(nullptr),
    mUndoAction(nullptr),
    mRedoAction(nullptr),
    mExportMenu(nullptr),
      nifViewportWidget(nullptr),
      scriptEditorWidget(nullptr),
      dialogueEditorWidget(nullptr),
      formIdEditorWidget(nullptr),
      assetBrowserWidget(nullptr),
      objectWindowDock(nullptr),
      landscapeEditor(nullptr),
      landscapeDock(nullptr),
      objectPalette(nullptr),
      mCellViewPanel(nullptr),
      mCellViewDock(nullptr),
      mWarningsDock(nullptr),
      mWarningsWidget(nullptr),
      mInspectorWidget(nullptr),
      mInspectorDock(nullptr),
      mDockManager(nullptr),
      mStatusRecordCount(nullptr),
      mStatusPluginInfo(nullptr),
      mStatusCellCoords(nullptr),
      mStatusSelectedObject(nullptr),
      mStatusProgressBar(nullptr)
{
    ui->setupUi(this);

    mDockManager = new ads::CDockManager(this);

    setupCanonicalMenus();
    mReturnCameraOnStopAction = new QAction(tr("Return Camera on Stop"), this);
    mReturnCameraOnStopAction->setObjectName(QStringLiteral("actionReturnCameraOnStop"));
    mReturnCameraOnStopAction->setCheckable(true);
    mReturnCameraOnStopAction->setChecked(true);
    mReturnCameraOnStopAction->setToolTip(
        tr("Move the viewport camera to the player's final pose when Play-in-Editor exits cleanly"));
    if (ui->menuGameplay)
        ui->menuGameplay->addAction(mReturnCameraOnStopAction);
    setupEditMenu();
    setupTerrainMenu();
    setupPrimitivePreviewMenu();
    setupTestsMenu();
    setupOptionCChrome();
    setupWelcomeWidget();
    setupShortcuts();
    restoreUiState();
    updatePieActionState();

    // Wire Theme menu actions to ThemeManager
    connect(ui->actionThemeDefault, &QAction::triggered, this, []() {
        auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
        if (app) ThemeManager::setTheme(*app, ThemeManager::Theme::System);
    });
    connect(ui->actionThemeLight, &QAction::triggered, this, []() {
        auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
        if (app) ThemeManager::setTheme(*app, ThemeManager::Theme::Light);
    });
    connect(ui->actionThemeDark, &QAction::triggered, this, []() {
        auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
        if (app) ThemeManager::setTheme(*app, ThemeManager::Theme::Dark);
    });
    
    // Initialize status bar telemetry pills (permanent right-aligned so transient messages never hide them)
    mStatusProgressBar = new QProgressBar(ui->statusBar);
    mStatusProgressBar->setVisible(false);
    mStatusProgressBar->setRange(0, 100);
    mStatusProgressBar->setMaximumWidth(180);
    ui->statusBar->addPermanentWidget(mStatusProgressBar);

    mStatusPluginInfo = new QLabel(ui->statusBar);
    mStatusPluginInfo->setText("No plugin loaded");
    ui->statusBar->addPermanentWidget(mStatusPluginInfo);

    mStatusRecordCount = new QLabel(ui->statusBar);
    mStatusRecordCount->setText("Records: 0");
    ui->statusBar->addPermanentWidget(mStatusRecordCount);

    mStatusCellCoords = new QLabel(ui->statusBar);
    mStatusCellCoords->setText("Cell: -, -");
    ui->statusBar->addPermanentWidget(mStatusCellCoords);

    mStatusSelectedObject = new QLabel(ui->statusBar);
    mStatusSelectedObject->setText("No selection");
    ui->statusBar->addPermanentWidget(mStatusSelectedObject);

    mStatusWarningsBtn = new QPushButton(tr("Warnings: 0"), ui->statusBar);
    mStatusWarningsBtn->setProperty("role", "warningsBadge");
    mStatusWarningsBtn->setIcon(openck::IconHelper::icon(QStringLiteral("warning")));
    mStatusWarningsBtn->setIconSize(QSize(14, 14));
    mStatusWarningsBtn->setFlat(true);
    mStatusWarningsBtn->setCursor(Qt::PointingHandCursor);
    mStatusWarningsBtn->setToolTip(tr("Open Warnings panel"));
    connect(mStatusWarningsBtn, &QPushButton::clicked, this, [this]() {
        if (mWarningsDock)
        {
            mWarningsDock->toggleView(true);
            mWarningsDock->setAsCurrentTab();
        }
    });
    ui->statusBar->addPermanentWidget(mStatusWarningsBtn);
    
    // Connect toolbar buttons
    connect(ui->actionSaveAllButton, &QAction::triggered, this, &MainWindow::on_actionSaveAllButton_triggered);
    connect(ui->actionCheckOut, &QAction::triggered, this, &MainWindow::on_actionCheckOut_triggered);
    connect(ui->actionCheckIn, &QAction::triggered, this, &MainWindow::on_actionCheckIn_triggered);

    // Reset Window Layout action lives in the Docks menu (defined in the UI file)
    connect(ui->actionResetWindowLayout, &QAction::triggered, this, [this]() {
        WindowLayout::applyDefaultLayout(this);
        LOG_INFO("Window layout reset to default");
    });

    // Save / Load Layout actions (enabled in code; disabled in the UI file)
    ui->actionSaveLayout->setEnabled(true);
    ui->actionLoadLayout->setEnabled(true);
    connect(ui->actionSaveLayout, &QAction::triggered, this, &MainWindow::on_actionSaveLayout_triggered);
    connect(ui->actionLoadLayout, &QAction::triggered, this, &MainWindow::on_actionLoadLayout_triggered);

    ui->actionPreviewWindow->setEnabled(true);
    ui->actionNpcEditor->setEnabled(true);
    ui->actionRaceEditor->setEnabled(true);
    ui->actionClassEditor->setEnabled(true);
    ui->actionFactionEditor->setEnabled(true);

    const auto detectedGames = FilePaths::detectGames();
    if (!detectedGames.isEmpty() && statusBar())
    {
        statusBar()->showMessage(
            tr("Installed games: %1 detected from Windows programs listing")
                .arg(detectedGames.size()), 6000);
    }
}
MainWindow::~MainWindow()
{
    stopActivePreview();

    // Hide first: closing the window is what releases the Render Window's
    // OpenGL context, and destroying an initialized QOpenGLWidget that is still
    // visible faults inside Qt's GL cleanup. File > Exit quits the application
    // without closing the window, so this path is reached with it still on
    // screen. Widgets parented to 'this' (the Render Window, the editor docks,
    // the Object Window) are then destroyed by Qt.
    hide();

    if (ui)
    {
        delete ui;
    }
}

void MainWindow::setDocument(Document* document)
{
    mDocument = document;
    updatePieActionState();
}

bool MainWindow::saveActiveDocument()
{
    if (!mDocument || mDocument->getSavePath().isEmpty()) return false;

    // Optional pre-save policy. Off by default: the real CK does not block a
    // save on validation, and a hard block on a rule this project has not
    // finished verifying would be worse than the problem it prevents. When it is
    // on, the user is asked rather than silently refused, and the navigable
    // report is one click away.
    if (mValidateBeforeSave && mData)
    {
        Messages recordMessages(Message::Warning);
        NpcValidator().validate(*mData, recordMessages);
        WeaponValidator().validate(*mData, recordMessages);
        QuestValidator().validate(*mData, recordMessages);
        CoverageValidator().validate(*mData, recordMessages);

        int recordErrors = 0;
        for (const auto& msg : recordMessages) {
            if (msg.level == Message::Error)
                ++recordErrors;
        }

        const QString dataDir = mData->getPaths().dataDir.absolutePath();
        const AssetValidator::ValidationReport report =
            AssetValidator::validateAll(*mData, dataDir);
        const int totalErrors = recordErrors + report.errors();

        if (totalErrors > 0)
        {
            const QMessageBox::StandardButton answer = QMessageBox::warning(
                this, tr("Save Anyway?"),
                tr("Validation found %1 error(s) in this plugin (%2 record error(s), %3 asset error(s)).\n\n"
                   "Saving anyway may produce a plugin the game cannot load.")
                    .arg(totalErrors).arg(recordErrors).arg(report.errors()),
                QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save);
            if (answer != QMessageBox::Save)
                return false;
        }
    }

    if (!mDocument->save(mDocument->getSavePath()))
    {
        QMessageBox::critical(this, tr("Save Failed"),
            mDocument->lastSaveError().isEmpty()
                ? tr("Could not save %1.").arg(mDocument->getSavePath())
                : mDocument->lastSaveError());
        return false;
    }
    return true;
}

void MainWindow::setData(Data* data)
{
    if (mPieController && mPieController->isRunning())
        mPieController->stop();
    mData = data;
    // The data dir and material sources are per-install; a new document can
    // point at a different install, so re-derive them.
    mViewportDataConfigured = false;
    if (mData)
    {
        mUndoStack = mData->getUndoStack();
        // Show a modal progress popup while deferred master record groups
        // (such as Worldspace or 30k+ Cells from Starfield.esm) are parsed so
        // the user never stares at a silently frozen window.
        mData->setMaterializeProgressCallback(
            [this](const QString& typeName, int done, int total) {
                static QDialog* sDlg = nullptr;
                static QLabel* sTitle = nullptr;
                static QLabel* sCount = nullptr;
                static QProgressBar* sBar = nullptr;
                static QElapsedTimer sPumpTimer;

                if (total <= 50 && !sDlg)
                    return;

                if (done >= total)
                {
                    if (sDlg)
                    {
                        sDlg->hide();
                        sDlg->deleteLater();
                        sDlg = nullptr;
                        sTitle = nullptr;
                        sCount = nullptr;
                        sBar = nullptr;
                        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
                    }
                    return;
                }

                if (!sDlg)
                {
                    sDlg = new QDialog(this, Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
                    sDlg->setWindowTitle(tr("Loading Records"));
                    sDlg->setWindowModality(Qt::ApplicationModal);
                    sDlg->setFixedWidth(440);

                    auto* layout = new QVBoxLayout(sDlg);
                    layout->setContentsMargins(18, 16, 18, 16);
                    layout->setSpacing(10);

                    sTitle = new QLabel(tr("<b>Loading %1 records...</b>").arg(typeName), sDlg);
                    auto* note = new QLabel(
                        tr("Reading records from master files. Large record groups may take a "
                           "moment to load and the window may briefly appear unresponsive."),
                        sDlg);
                    note->setWordWrap(true);
                    note->setProperty("role", "muted");

                    sBar = new QProgressBar(sDlg);
                    sBar->setRange(0, total);
                    sBar->setValue(0);

                    sCount = new QLabel(tr("0 / %1 records").arg(total), sDlg);
                    sCount->setAlignment(Qt::AlignRight);

                    layout->addWidget(sTitle);
                    layout->addWidget(note);
                    layout->addWidget(sBar);
                    layout->addWidget(sCount);

                    sDlg->show();
                    sDlg->raise();
                    sPumpTimer.start();
                    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
                    return;
                }

                if (sTitle) sTitle->setText(tr("<b>Loading %1 records...</b>").arg(typeName));
                if (sBar) { sBar->setMaximum(total); sBar->setValue(done); }
                if (sCount) sCount->setText(tr("%1 / %2 records").arg(done).arg(total));
                if (sPumpTimer.elapsed() >= 40)
                {
                    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
                    sPumpTimer.restart();
                }
            });
        // Pre-save validation is opt-in and remembered, so a user who wants a
        // clean save does not re-enable it every session.
        mValidateBeforeSave = QSettings()
            .value(QStringLiteral("ValidateBeforeSave/Enabled"), false).toBool();
        updateUndoRedoActions();
        updateWindowTitle();
        updateStatus("Data loaded");
        // Create the 3D Viewport as the central widget (matches real CK layout)
        if (!nifViewportWidget)
            ensureViewport();

        // Populate the viewport's cell references only for small plugins.
        // Large masters (e.g., Skyrim.esm, Fallout4.esm, Starfield.esm) contain
        // hundreds of thousands of REFRs across thousands of cells; loading every
        // reference and warming every NIF from BA2 archives on the UI thread
        // freezes the app. For large masters, references load on demand when the
        // user selects a cell in Cell View (matching real Creation Kit behavior).
        if (nifViewportWidget && mData)
        {
            const auto& coll = mData->getRefrCollection();
            constexpr int kMaxAutoLoadRefs = 2000;
            if (coll.size() <= kMaxAutoLoadRefs)
            {
                QVector<ViewportCellRef> refs;
                refs.reserve(coll.size());
                for (int i = 0; i < coll.size(); ++i)
                {
                    const auto& rec = coll.getRecord(i).get();
                    if (coll.getRecord(i).isDeleted()) continue;
                    ViewportCellRef r;
                    r.position = QVector3D(rec.posX, rec.posY, rec.posZ);
                    r.enabled = !rec.initiallyDisabled;
                    r.dataIndex = i;
                    r.rotX = rec.rotX; r.rotY = rec.rotY; r.rotZ = rec.rotZ;
                    r.scale = rec.scale;
                    r.formId = rec.formId;
                    r.baseFormId = rec.baseId;
                    r.modelPath = mData->getModelPathForFormId(rec.baseId);
                    refs.append(r);
                }
                nifViewportWidget->setCellReferences(refs);
            }
            else
            {
                nifViewportWidget->setCellReferences({});
                LOG_INFO(QString("Skipping global viewport pre-load for %1 references; select a cell in Cell View to render.")
                             .arg(coll.size()));
                updateStatus(tr("Data loaded (%1 references). Select a cell in Cell View to render.")
                                 .arg(coll.size()));
            }
        }

        if (!mViewportRefsConnected)
        {
            // Render window selection -> status bar + Inspector
            connect(nifViewportWidget, &NifViewportWidget::refSelected,
                    this, [this](int dataIndex) {
                if (dataIndex < 0 || !mData)
                {
                    if (mStatusSelectedObject) mStatusSelectedObject->setText(QStringLiteral("No selection"));
                    if (mInspectorWidget) mInspectorWidget->clear();
                    return;
                }
                auto& coll = mData->getRefrCollection();
                if (dataIndex >= coll.size()) return;
                RefrRecord& rec = coll.getRecord(dataIndex).get();
                const QString id = QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'));
                if (mStatusSelectedObject) mStatusSelectedObject->setText(QStringLiteral("REFR %1").arg(id));
                if (mInspectorWidget) mInspectorWidget->showComponents(&rec.components, QStringLiteral("Reference %1").arg(id));
                if (mCellViewPanel) mCellViewPanel->selectRefByFormId(rec.formId);
            });

            // Live transform readout in the status bar while dragging
            connect(nifViewportWidget, &NifViewportWidget::refTransformPreview,
                    this, [this](int, const QVector3D& pos, const QVector3D& rot, float scale) {
                if (mStatusSelectedObject)
                    mStatusSelectedObject->setText(
                        QStringLiteral("X %1  Y %2  Z %3  RX %4  RY %5  RZ %6  S %7")
                            .arg(pos.x(), 0, 'f', 1).arg(pos.y(), 0, 'f', 1).arg(pos.z(), 0, 'f', 1)
                            .arg(rot.x() * 57.2957795f, 0, 'f', 1).arg(rot.y() * 57.2957795f, 0, 'f', 1)
                            .arg(rot.z() * 57.2957795f, 0, 'f', 1).arg(scale, 0, 'f', 2));
            });

            // Undoable write-back on drag end
            connect(nifViewportWidget, &NifViewportWidget::refTransformCommitted,
                    this, [this](int dataIndex, const QVector3D& pos, const QVector3D& rot, float scale) {
                if (!mData) return;
                if (dataIndex >= 0)
                {
                    auto& coll = mData->getRefrCollection();
                    if (dataIndex >= coll.size()) return;
                    RefrRecord original = coll.getRecord(dataIndex).get();
                    RefrRecord edited = original;
                    edited.applyTransform(pos.x(), pos.y(), pos.z(),
                                          rot.x(), rot.y(), rot.z(), scale);
                    auto* cmd = new EditRecordCommand<RefrRecord>(
                        &coll, dataIndex, original, edited,
                        QStringLiteral("Transform Reference 0x%1").arg(edited.formId, 8, 16, QChar('0')));
                    if (mUndoStack && cmd->hasChanged())
                        mUndoStack->push(cmd);
                    else
                        delete cmd;
                }
                else if (dataIndex < -1)
                {
                    const int achrIdx = -dataIndex - 2;
                    auto& coll = mData->getAchrCollection();
                    if (achrIdx >= coll.size()) return;
                    AchrRecord original = coll.getRecord(achrIdx).get();
                    AchrRecord edited = original;
                    edited.applyTransform(pos.x(), pos.y(), pos.z(),
                                          rot.x(), rot.y(), rot.z(), scale);
                    auto* cmd = new EditRecordCommand<AchrRecord>(
                        &coll, achrIdx, original, edited,
                        QStringLiteral("Transform Actor Reference 0x%1").arg(edited.formId, 8, 16, QChar('0')));
                    if (mUndoStack && cmd->hasChanged())
                        mUndoStack->push(cmd);
                    else
                        delete cmd;
                }
                if (mStatusSelectedObject)
                    mStatusSelectedObject->setText(QStringLiteral("X %1  Y %2  Z %3")
                        .arg(pos.x(), 0, 'f', 1).arg(pos.y(), 0, 'f', 1).arg(pos.z(), 0, 'f', 1));
            });

            // Drop to Ground (F): snap each selected reference onto terrain.
            connect(nifViewportWidget, &NifViewportWidget::dropSelectionToGroundRequested,
                    this, &MainWindow::dropViewportSelectionToGround);
            connect(nifViewportWidget, &NifViewportWidget::viewportHintMessage,
                    this, [this](const QString& msg) { updateStatus(msg); });

            // Duplicate (Ctrl+D): clone each selected reference in place.
            connect(nifViewportWidget, &NifViewportWidget::duplicateSelectionRequested,
                    this, &MainWindow::duplicateViewportSelection);

            // Delete (Del): remove each selected reference.
            connect(nifViewportWidget, &NifViewportWidget::deleteSelectionRequested,
                    this, &MainWindow::deleteViewportSelection);

            // Double click reference: open reference properties dialog.
            connect(nifViewportWidget, &NifViewportWidget::refDoubleClicked,
                    this, [this](quint32 baseFormId, int dataIndex) {
                Q_UNUSED(baseFormId);
                editReferenceByDataIndex(dataIndex);
            });

            // Drag and drop from Object Window into 3D viewport.
            connect(nifViewportWidget, &NifViewportWidget::objectDroppedIntoCell,
                    this, &MainWindow::onObjectDroppedIntoCell);
        }
        
        // Create Object Window dock widget
        ads::CDockAreaWidget* objectArea = nullptr;
        if (!objectWindowDock)
        {
            objectWindowDock = new ObjectWindowDialog(mData, this);
            auto* objectDockWidget = new ads::CDockWidget("Object Window");
            objectDockWidget->setWidget(objectWindowDock);
            objectArea = mDockManager->addDockWidget(ads::LeftDockWidgetArea, objectDockWidget);
        }
        
        // Create Cell View on application load (not on-demand) docked full-width
        // along the Bottom beneath the Render Window (classic Creation Kit layout).
        ads::CDockAreaWidget* cellArea = nullptr;
        if (!mCellViewPanel)
        {
            mCellViewPanel = new CellViewPanel(mData, this);
            mCellViewDock = new ads::CDockWidget(QStringLiteral("Cell View"));
            mCellViewDock->setWidget(mCellViewPanel);
            cellArea = mDockManager->addDockWidget(ads::BottomDockWidgetArea, mCellViewDock);
        }
        else
        {
            mCellViewPanel->setData(mData);
        }
        if (objectArea)
        {
            const int totalW = qMax(width(), 1280);
            const int leftW = qBound(320, totalW / 4, 420);
            mDockManager->setSplitterSizes(objectArea, { leftW, qMax(600, totalW - leftW) });
        }
        if (cellArea)
        {
            const int totalH = qMax(height(), 800);
            const int bottomH = qBound(240, totalH / 3, 320);
            mDockManager->setSplitterSizes(cellArea, { qMax(450, totalH - bottomH), bottomH });
        }
        if (mCellViewDock)
        {
            mCellViewDock->toggleView(true);
            mCellViewDock->setAsCurrentTab();
        }
        if (!mCellViewConnected)
        {
            // Cell View selection -> status bar + Inspector + Render Window focus
            connect(mCellViewPanel, &CellViewPanel::refSelected,
                    this, [this](const RefrRecord* rec) {
                if (!rec || !mData)
                {
                    if (mStatusSelectedObject) mStatusSelectedObject->setText(QStringLiteral("No selection"));
                    return;
                }
                const QString id = QStringLiteral("0x%1").arg(rec->formId, 8, 16, QChar('0'));
                const int idx = mData->getRefrCollection().searchId(
                    QStringLiteral("%1").arg(rec->formId, 8, 16, QLatin1Char('0')));
                if (mStatusSelectedObject) mStatusSelectedObject->setText(QStringLiteral("REFR %1").arg(id));
                if (idx >= 0)
                {
                    RefrRecord& fullRec = mData->getRefrCollection().getRecord(idx).get();
                    if (mInspectorWidget) mInspectorWidget->showComponents(&fullRec.components, QStringLiteral("Reference %1").arg(id));
                    if (nifViewportWidget) nifViewportWidget->setSelectedRefByDataIndex(idx);
                }
            });

            // Double clicking a ref in Cell View centers the 3D viewport on it
            connect(mCellViewPanel, &CellViewPanel::refDoubleClicked,
                    this, [this](quint32 formId) {
                if (!mData || !nifViewportWidget) return;
                const int idx = mData->getRefrCollection().searchId(
                    QStringLiteral("%1").arg(formId, 8, 16, QLatin1Char('0')));
                if (idx >= 0)
                {
                    nifViewportWidget->setSelectedRefByDataIndex(idx);
                }
            });

            // Double-clicking a cell loads its references and terrain into the 3D viewport
            // (matching OG Creation Kit: single-click inspects the cell's object list).
            connect(mCellViewPanel, &CellViewPanel::cellDoubleClicked, this, &MainWindow::loadCellIntoViewport);

            // Cell View cursor position -> status bar cell coords
            connect(mCellViewPanel, &CellViewPanel::cursorWorldPos,
                    this, [this](const QPointF& wp) {
                if (!mStatusCellCoords) return;
                const int gx = static_cast<int>(std::floor(wp.x() / 4096.0));
                const int gy = static_cast<int>(std::floor(wp.y() / 4096.0));
                mStatusCellCoords->setText(QStringLiteral("Cell (%1, %2)  X %3  Y %4")
                    .arg(gx).arg(gy).arg(wp.x(), 0, 'f', 1).arg(wp.y(), 0, 'f', 1));
            });
            mCellViewConnected = true;
        }
        
        // Create Warnings dock widget (keep open until bottom tabs are attached,
        // then close all bottom tabs together so ADS never attaches tabs to a
        // closed dock area).
        bool closeWarningsAfterBottomTabs = false;
        if (!mWarningsDock)
        {
            mWarningsWidget = new WarningsDockWidget(this);
            connect(mWarningsWidget, &WarningsDockWidget::recordDoubleClicked, this, [this](const QString& recordId) {
                if (objectWindowDock)
                    objectWindowDock->selectRecord(recordId);
            });
            connect(mWarningsWidget, &WarningsDockWidget::scanAssetsRequested, this, [this]() {
                if (!mData || !mWarningsWidget)
                    return;
                const QString dataDir = mData->getPaths().dataDir.absolutePath();
                mWarningsWidget->setDiagnosticSource(mData, dataDir);
                const auto items = WarningsDockWidget::scanProjectAssets(mData, dataDir);
                mWarningsWidget->setWarningItems(items);
                updateWarningsBadge(mWarningsWidget->count());
                updateStatus(tr("Asset scan complete: %1 issue(s) found").arg(items.size()));
            });
            mWarningsDock = new ads::CDockWidget("Warnings");
            mWarningsDock->setWidget(mWarningsWidget);
            mDockManager->addDockWidget(ads::BottomDockWidgetArea, mWarningsDock);
            closeWarningsAfterBottomTabs = true;
        }

        // Create Inspector dock widget tabbed at the bottom so it never
        // hijacks the Right dock area away from Cell View.
        bool closeInspectorAfterBottomTabs = false;
        if (!mInspectorWidget)
        {
            mInspectorWidget = new InspectorWidget(this);
            mInspectorDock = new ads::CDockWidget("Inspector");
            mInspectorDock->setWidget(mInspectorWidget);
            if (mWarningsDock && !mWarningsDock->isClosed() && mWarningsDock->dockAreaWidget())
                mDockManager->addDockWidgetTabToArea(mInspectorDock, mWarningsDock->dockAreaWidget());
            else
                mDockManager->addDockWidget(ads::BottomDockWidgetArea, mInspectorDock);
            closeInspectorAfterBottomTabs = true;

            connect(objectWindowDock, &ObjectWindowDialog::recordSelected,
                    this, [this](int cat, int rec, const QString& eid) {
                auto lookup = objectWindowDock->getFormComponentsForIndex(cat, rec);
                const QStringList modelPaths = objectWindowDock->getModelPathsForRecord(cat, rec);
                const QString rawModelPath = objectWindowDock->getModelPathForRecord(cat, rec);
                if (lookup.components) {
                    QString title = QString("%1 (%2)")
                        .arg(lookup.recordType)
                        .arg(eid);
                    QString summary;
                    if (!modelPaths.isEmpty())
                    {
                        const QString baseShow = modelPaths.first();
                        const bool differsFromDummy = baseShow.compare(rawModelPath, Qt::CaseInsensitive) != 0
                            || modelPaths.size() > 1;
                        if (differsFromDummy)
                        {
                            summary = (modelPaths.size() > 1)
                                ? tr("Assembled 3D Preview: %1 (+%2 parts)").arg(baseShow).arg(modelPaths.size() - 1)
                                : tr("Resolved 3D Model: %1").arg(baseShow);
                        }
                    }
                    mInspectorWidget->showComponents(lookup.components, title, summary);
                } else {
                    mInspectorWidget->clear();
                }
                if (mStatusSelectedObject)
                    mStatusSelectedObject->setText(QStringLiteral("%1: %2")
                        .arg(lookup.recordType, eid));

                // Dedicated 3D Preview Window (Creation Kit Dialog 315)
                ensurePreviewWindowDock();
                QString modelPath = objectWindowDock->getModelPathForRecord(cat, rec);
                QString resolved = (!modelPath.isEmpty()) ? resolveNifFilePath(modelPath) : QString();
                CkId::Type type = static_cast<CkId::Type>(objectWindowDock->getCategoryType(cat));
                quint32 formId = 0;
                if (mData)
                {
                    BaseCollection* coll = mData->getCollectionByType(type);
                    if (coll && rec >= 0 && rec < coll->size())
                        formId = coll->getFormId(rec);
                }
                if (previewWindowDock)
                {
                    previewWindowDock->previewRecord(eid, formId, modelPath, resolved, type);
                }

                // Fallback: Preview in 3D Render Viewport ONLY if no cell is loaded
                if (nifViewportWidget && mLoadedCellFormId == 0)
                {
                    nifViewportWidget->setCellReferences({});
                    configureViewportData();
                    bool loaded = false;
                    QStringList resolvedParts;
                    for (const QString& mp : modelPaths)
                    {
                        const QString r = resolveNifFilePath(mp);
                        if (!r.isEmpty() && QFileInfo::exists(r))
                            resolvedParts.append(r);
                    }
                    if (!resolvedParts.isEmpty())
                    {
                        loaded = (resolvedParts.size() > 1)
                            ? nifViewportWidget->loadCompositeNif(resolvedParts)
                            : nifViewportWidget->loadNif(resolvedParts.first());
                        if (loaded)
                            nifViewportWidget->zoomToFit();
                    }
                    if (!loaded)
                    {
                        PrimitiveMeshGenerator::Type prim = PrimitiveMeshGenerator::Type::Cube;
                        if (type == CkId::Type_Weap_ || type == CkId::Type_Proj_ || type == CkId::Type_Appa_) prim = PrimitiveMeshGenerator::Type::Cylinder;
                        else if (type == CkId::Type_Spel_ || type == CkId::Type_Ligh_ || type == CkId::Type_Expl_ || type == CkId::Type_Hdpt_ || type == CkId::Type_Hair_) prim = PrimitiveMeshGenerator::Type::Sphere;
                        else if (type == CkId::Type_Acti_ || type == CkId::Type_Tact_ || type == CkId::Type_Door_) prim = PrimitiveMeshGenerator::Type::Cylinder;
                        else if (type == CkId::Type_Npc_ || type == CkId::Type_Crea_) prim = PrimitiveMeshGenerator::Type::Cylinder;
                        nifViewportWidget->showPreviewPrimitive(prim, 50.0f);
                    }
                }
            });

            // Double-clicking a record is the "show me this" gesture: preview
            // the model, then frame it so it fills the viewport.
            connect(objectWindowDock, &ObjectWindowDialog::recordFitToWindow,
                    this, [this]() {
                        if (previewWindowDock && mPreviewDock && !mPreviewDock->isClosed())
                            previewWindowDock->zoomToFit();
                        if (nifViewportWidget && mLoadedCellFormId == 0)
                            nifViewportWidget->zoomToFit();
                    });

            auto reloadAssetViewport = [this](const QString& assetPath) {
                if (!QFileInfo::exists(assetPath))
                    return;
                if (nifViewportWidget && mLoadedCellFormId == 0)
                {
                    nifViewportWidget->loadNif(assetPath);
                    nifViewportWidget->zoomToFit();
                }
                if (previewWindowDock && mPreviewDock && !mPreviewDock->isClosed())
                {
                    previewWindowDock->loadNif(assetPath, previewWindowDock->currentEditorId());
                }
            };
            connect(objectWindowDock, &ObjectWindowDialog::assetReverted, this, reloadAssetViewport);
            connect(objectWindowDock, &ObjectWindowDialog::assetModified, this, reloadAssetViewport);
        }

        // Create Landscape Editor dock widget tabbed at bottom
        bool closeLandscapeAfterBottomTabs = false;
        if (!landscapeEditor)
        {
            landscapeEditor = new LandscapeEditor(this);
            landscapeEditor->setData(mData);
            landscapeDock = new ads::CDockWidget("Landscape Editor");
            landscapeDock->setWidget(landscapeEditor);
            if (mWarningsDock && !mWarningsDock->isClosed() && mWarningsDock->dockAreaWidget())
                mDockManager->addDockWidgetTabToArea(landscapeDock, mWarningsDock->dockAreaWidget());
            else
                mDockManager->addDockWidget(ads::BottomDockWidgetArea, landscapeDock);
            closeLandscapeAfterBottomTabs = true;

            connect(landscapeDock, &ads::CDockWidget::visibilityChanged, this, [this](bool visible) {
                if (!visible && landscapeEditor)
                {
                    landscapeEditor->clear();
                }
            });
        }
        
        // Create Object Palette dock widget tabbed at bottom
        ads::CDockWidget* paletteDockWidget = nullptr;
        if (!objectPalette)
        {
            objectPalette = new ObjectPalette(mData, this);
            paletteDockWidget = new ads::CDockWidget("Object Palette");
            paletteDockWidget->setWidget(objectPalette);
            if (mWarningsDock && !mWarningsDock->isClosed() && mWarningsDock->dockAreaWidget())
                mDockManager->addDockWidgetTabToArea(paletteDockWidget, mWarningsDock->dockAreaWidget());
            else
                mDockManager->addDockWidget(ads::BottomDockWidgetArea, paletteDockWidget);
        }
        else
        {
            objectPalette->populateObjectList();
        }

        if (paletteDockWidget) paletteDockWidget->toggleView(false);
        if (closeLandscapeAfterBottomTabs && landscapeDock) landscapeDock->toggleView(false);
        if (closeInspectorAfterBottomTabs && mInspectorDock) mInspectorDock->toggleView(false);
        if (closeWarningsAfterBottomTabs && mWarningsDock) mWarningsDock->toggleView(false);

        objectWindowDock->setVisible(true);

        int totalRecords = 0;
        const QVector<Data::TypedCollection> allTypes = mData->allCollectionsWithTypes();
        for (const auto& entry : allTypes)
            totalRecords += entry.collection ? entry.collection->count() : 0;
        updateRecordCount(totalRecords);

        QStringList contentFiles = mData->getContentFiles();
        QString active = contentFiles.isEmpty() ? QString() : contentFiles.last();
        updatePluginInfo(active);

        updateStatus("Data loaded");

        WindowLayout::applyDefaultLayout(this);

        if (!mPendingStartCellEditorId.isEmpty())
        {
            const QString targetCell = mPendingStartCellEditorId;
            mPendingStartCellEditorId.clear();
            quint32 targetFormId = 0;
            if (mData->currentGame() == GameFormat::Game::Morrowind)
            {
                if (const auto* cells = mData->tes3CollectionFor(NAME('CELL')))
                {
                    for (int i = 0; i < cells->size(); ++i)
                    {
                        if (cells->getRecord(i).get().editorId.compare(targetCell, Qt::CaseInsensitive) == 0)
                        {
                            targetFormId = cells->getFormId(i);
                            break;
                        }
                    }
                }
            }
            else
            {
                const auto& cells = mData->getCellCollection();
                for (int i = 0; i < cells.size(); ++i)
                {
                    if (cells.getRecord(i).get().editorId.compare(targetCell, Qt::CaseInsensitive) == 0)
                    {
                        targetFormId = cells.getFormId(i);
                        break;
                    }
                }
            }
            if (targetFormId != 0)
                loadCellIntoViewport(targetFormId);
        }
    }
    else
    {
        updateStatus("");
    }

    // The archive browser can outlive the plugin, and its collection action is only
    // meaningful while one is open. Re-evaluated here rather than at construction
    // so closing a plugin disables the button instead of leaving a live control
    // that would do nothing.
    if (mArchiveBrowser)
    {
        mArchiveBrowser->setPluginProvider([this]() -> Data* { return mData; });
    }
    updatePieActionState();
}

void MainWindow::ensureViewport()
{
    if (nifViewportWidget) return;

    // The Render Window is the permanently pinned central ADS widget (as in
    // the real CK): it cannot be closed, moved or floated, and every other
    // dock attaches around it. ADS only allows setCentralWidget() once per
    // CDockManager, so if mWelcomeDock already occupies the central slot,
    // swap its content widget in place instead of removing it.
    nifViewportWidget = new NifViewportWidget(this);
    if (mWelcomeDock)
    {
        QWidget* oldWelcome = mWelcomeDock->takeWidget();
        if (oldWelcome)
            oldWelcome->deleteLater();
        mWelcomeDock->setWindowTitle(QStringLiteral("Render Window"));
        mWelcomeDock->setObjectName(QStringLiteral("Render Window"));
        mWelcomeDock->setWidget(nifViewportWidget, ads::CDockWidget::ForceNoScrollArea);
        mWelcomeDock->setFeature(ads::CDockWidget::DockWidgetClosable, false);
        mWelcomeDock->setFeature(ads::CDockWidget::DockWidgetMovable, false);
        mWelcomeDock->setFeature(ads::CDockWidget::DockWidgetFloatable, false);
        mWelcomeDock->toggleView(true);
        mWelcomeDock = nullptr;
    }
    else
    {
        auto* renderDock = new ads::CDockWidget(QStringLiteral("Render Window"));
        renderDock->setWidget(nifViewportWidget, ads::CDockWidget::ForceNoScrollArea);
        renderDock->setFeature(ads::CDockWidget::DockWidgetClosable, false);
        renderDock->setFeature(ads::CDockWidget::DockWidgetMovable, false);
        renderDock->setFeature(ads::CDockWidget::DockWidgetFloatable, false);
        mDockManager->setCentralWidget(renderDock);
    }

    bindViewportActions();
}

void MainWindow::bindViewportActions()
{
    if (!nifViewportWidget) return;

    // Push the menu's current state into the new viewport...
    nifViewportWidget->setGridEnabled(ui->actionToggleGrid->isChecked());
    nifViewportWidget->setWireframeMode(ui->actionToggleWireframe->isChecked());
    nifViewportWidget->setBoundsEnabled(ui->actionToggleBounds->isChecked());
    nifViewportWidget->setSkyEnabled(ui->actionToggleSky->isChecked());
    nifViewportWidget->setCollisionEnabled(ui->actionToggleCollision->isChecked());
    nifViewportWidget->setCameraSpeedMultiplier(mCameraSpeed);

    // Steam Deck / gamepad navigation. The navigator polls the pad from a
    // timer and feeds the viewport's shared camera nudges, so a thumbstick
    // behaves exactly like a mouse drag in the same direction.
    if (!mGamepadNavigator)
    {
        mGamepadNavigator = new GamepadNavigator(this);
        mGamepadNavigator->setViewport(nifViewportWidget);
        auto* gamepadTimer = new QTimer(this);
        gamepadTimer->setInterval(16);
        connect(gamepadTimer, &QTimer::timeout, this, [this] {
            if (mGamepadNavigator && nifViewportWidget)
                mGamepadNavigator->advance(0.016);
        });
        gamepadTimer->start();
    }
    else
    {
        mGamepadNavigator->setViewport(nifViewportWidget);
    }

    // ...and keep the checkmarks in step with the viewport's own toolbar.
    connect(nifViewportWidget, &NifViewportWidget::displayFlagsChanged, this, [this]() {
        if (!nifViewportWidget) return;
        auto sync = [](QAction* action, bool value) {
            QSignalBlocker blocker(action);
            action->setChecked(value);
        };
        sync(ui->actionToggleGrid, nifViewportWidget->isGridEnabled());
        sync(ui->actionToggleWireframe, nifViewportWidget->isWireframeMode());
        sync(ui->actionToggleBounds, nifViewportWidget->isBoundsEnabled());
        sync(ui->actionToggleSky, nifViewportWidget->isSkyEnabled());
        sync(ui->actionToggleCollision, nifViewportWidget->isCollisionEnabled());
    });
    connect(nifViewportWidget, &NifViewportWidget::openInBlenderRequested, this, [this]() {
        const QString vpFile = nifViewportWidget ? nifViewportWidget->currentFile() : QString();
        if (!vpFile.isEmpty() && QFileInfo::exists(vpFile))
        {
            if (!BlenderLauncher::openInBlender(vpFile))
            {
                QMessageBox::information(this, tr("Blender"),
                    tr("Could not launch Blender. Configure Blender under Settings > Preferences > Blender."));
            }
            return;
        }
        if (objectWindowDock)
            objectWindowDock->openInBlender();
    });
    connect(nifViewportWidget, &NifViewportWidget::openInBlenderLiveSyncRequested, this, [this]() {
        const QString vpFile = nifViewportWidget ? nifViewportWidget->currentFile() : QString();
        if (objectWindowDock && !vpFile.isEmpty() && QFileInfo::exists(vpFile))
        {
            objectWindowDock->startLiveSyncForPath(vpFile);
            return;
        }
        if (objectWindowDock)
            objectWindowDock->openInBlenderLiveSync();
    });
}

void MainWindow::populateDocksMenu()
{
    if (!mDockManager) return;

    // Show/Hide entries for every dock except the pinned Render Window. Docks
    // are created lazily, so this runs each time the menu opens.
    const auto docks = mDockManager->dockWidgetsMap();
    for (ads::CDockWidget* dock : docks)
    {
        if (dock == mDockManager->centralWidget()) continue;
        QAction* toggle = dock->toggleViewAction();
        if (ui->menuDocks->actions().contains(toggle)) continue;
        if (!mDockTogglesAdded)
        {
            ui->menuDocks->addSeparator();
            mDockTogglesAdded = true;
        }
        ui->menuDocks->addAction(toggle);
    }
}

void MainWindow::setupCanonicalMenus()
{
    // ---- Edit -------------------------------------------------------------
    connect(ui->actionFindForms, &QAction::triggered, this,
            &MainWindow::on_actionSearchAndReplace_triggered);

    // ---- View: render-window toggles and camera speed ---------------------
    connect(ui->actionToggleGrid, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setGridEnabled(on);
    });
    connect(ui->actionToggleWireframe, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setWireframeMode(on);
    });
    connect(ui->actionToggleBounds, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setBoundsEnabled(on);
    });
    connect(ui->actionToggleSky, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setSkyEnabled(on);
    });
    connect(ui->actionToggleCollision, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setCollisionEnabled(on);
    });

    auto* speedGroup = new QActionGroup(this);
    const struct { QAction* action; float multiplier; } speeds[] = {
        { ui->actionCameraSpeedSlow, 0.5f },
        { ui->actionCameraSpeedNormal, 1.0f },
        { ui->actionCameraSpeedFast, 2.5f },
    };
    for (const auto& speed : speeds)
    {
        speed.action->setCheckable(true);
        speedGroup->addAction(speed.action);
        const float multiplier = speed.multiplier;
        connect(speed.action, &QAction::triggered, this, [this, multiplier]() {
            mCameraSpeed = multiplier;
            if (nifViewportWidget) nifViewportWidget->setCameraSpeedMultiplier(multiplier);
        });
    }
    ui->actionCameraSpeedNormal->setChecked(true);

    connect(ui->actionRefreshViewport, &QAction::triggered, this, [this]() {
        if (nifViewportWidget) nifViewportWidget->refreshMesh();
    });

    // ---- Category jumps: focus a record category in the Object Window -----
    auto showCategory = [this](const QString& label) {
        if (!objectWindowDock || !mDockManager)
        {
            QMessageBox::information(this, label,
                tr("No document is currently loaded.\n\nOpen a plugin file first via File > Data."));
            return;
        }
        if (ads::CDockWidget* dock = mDockManager->findDockWidget(QStringLiteral("Object Window")))
        {
            dock->toggleView(true);
            dock->setAsCurrentTab();
        }
        if (QLineEdit* filter = objectWindowDock->getFilterEdit())
            filter->clear();

        QTreeView* tree = objectWindowDock->getTreeView();
        QAbstractItemModel* model = tree ? tree->model() : nullptr;
        if (!model) return;

        const auto matches = [&label](const QModelIndex& idx) {
            const QString text = idx.data(Qt::DisplayRole).toString();
            return text == label || text.startsWith(label + QLatin1Char(' '))
                || text.startsWith(label + QLatin1Char('('));
        };
        QModelIndex found;
        for (int g = 0; g < model->rowCount() && !found.isValid(); ++g)
        {
            const QModelIndex group = model->index(g, 0);
            if (matches(group)) { found = group; break; }
            for (int c = 0; c < model->rowCount(group); ++c)
            {
                const QModelIndex category = model->index(c, 0, group);
                if (matches(category)) { found = category; break; }
            }
        }
        if (!found.isValid())
        {
            QMessageBox::information(this, label,
                tr("The '%1' category is not available in the Object Window.").arg(label));
            return;
        }
        for (QModelIndex p = found.parent(); p.isValid(); p = p.parent())
            tree->expand(p);
        tree->setCurrentIndex(found);
        tree->scrollTo(found);
        tree->setFocus();
    };

    // ---- Character / Gameplay / World / ObjectWindows ---------------------
    connect(ui->actionHairEyes, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Hair")); });
    connect(ui->actionCombatStyles, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Combat Style")); });
    connect(ui->actionMagicEffects, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Magic Effect")); });
    connect(ui->actionPerks, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Perk")); });
    connect(ui->actionRegions, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Region")); });
    connect(ui->actionClimate, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Climate")); });
    connect(ui->actionAcousticSpaces, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Acoustic Space")); });
    connect(ui->actionMusicTypes, &QAction::triggered, this, [showCategory]() { showCategory(QStringLiteral("Music Type")); });

    connect(ui->actionSceneView, &QAction::triggered, this, [this]() {
        if (!mInspectorDock)
        {
            QMessageBox::information(this, tr("Scene View"),
                tr("No document is currently loaded.\n\nOpen a plugin file first via File > Data."));
            return;
        }
        mInspectorDock->toggleView(mInspectorDock->isClosed());
    });

    // ---- Starfield tool windows -------------------------------------------
    auto openStarfieldTools = [this](const QString& tabTitle) {
        StarfieldToolsDialog dialog(this);
        if (auto* tabs = dialog.findChild<QTabWidget*>())
        {
            for (int i = 0; i < tabs->count(); ++i)
            {
                if (tabs->tabText(i) == tabTitle)
                {
                    tabs->setCurrentIndex(i);
                    break;
                }
            }
        }
        dialog.exec();
    };
    connect(ui->actionReflectionProbes, &QAction::triggered, this,
            [openStarfieldTools]() { openStarfieldTools(QObject::tr("Reflection Probe")); });
    connect(ui->actionStarMap, &QAction::triggered, this,
            [openStarfieldTools]() { openStarfieldTools(QObject::tr("Galaxy")); });
    connect(ui->actionPlanetGeneration, &QAction::triggered, this, [this]() {
        PlanetEditorDialog dialog(this);
        dialog.exec();
    });

    // ---- Terrain ----------------------------------------------------------
    connect(ui->actionSaveLandscape, &QAction::triggered, this, [this]() {
        if (!landscapeEditor)
        {
            QMessageBox::information(this, tr("Save Landscape"),
                tr("No landscape editor is available.\n\nOpen a plugin file first via File > Data."));
            return;
        }
        landscapeEditor->saveLandscapeToRecord();
    });

    // ---- Docks ------------------------------------------------------------
    connect(ui->actionLockDocks, &QAction::toggled, this, [this](bool locked) {
        mDockManager->lockDockWidgetFeaturesGlobally(
            locked ? ads::CDockWidget::GloballyLockableFeatures
                   : ads::CDockWidget::NoDockWidgetFeatures);
    });
    connect(ui->menuDocks, &QMenu::aboutToShow, this, &MainWindow::populateDocksMenu);

    // ---- Help -------------------------------------------------------------
    connect(ui->actionDocumentation, &QAction::triggered, this, [this]() {
        QDir dir(QCoreApplication::applicationDirPath());
        QString docsTarget;
        for (int depth = 0; depth < 5; ++depth)
        {
            if (dir.exists(QStringLiteral("docs/USER_GUIDE.md")))
            {
                docsTarget = dir.filePath(QStringLiteral("docs/USER_GUIDE.md"));
                break;
            }
            if (dir.exists(QStringLiteral("docs")))
            {
                docsTarget = dir.filePath(QStringLiteral("docs"));
                break;
            }
            if (!dir.cdUp()) break;
        }
        if (docsTarget.isEmpty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(docsTarget)))
        {
            QMessageBox::information(this, tr("Documentation"),
                tr("No local documentation folder was found next to the application."));
        }
    });

    connect(ui->actionGameDetection, &QAction::triggered, this, [this]() {
        auto detected = FilePaths::detectGames();
        QString report = tr("Installed Games (Windows Programs Listing):\n\n");
        if (detected.isEmpty())
        {
            report += tr("No installed Bethesda games were found in the Windows programs listing.\n"
                         "Check that games are installed or set OPENCK_DATA_DIR.\n\n");
        }
        else
        {
            for (const auto& g : detected)
            {
                QString name = !g.displayName.isEmpty() ? g.displayName : FilePaths::gameName(g.gameId);
                report += QString("- %1 (%2)\n  %3\n\n")
                              .arg(name, FilePaths::gameName(g.gameId), QDir::toNativeSeparators(g.dataPath));
            }
        }
        const QString ckDir = CkConfigInspector::detectCreationKitDirectory();
        if (!ckDir.isEmpty())
        {
            report += tr("Creation Kit Installation:\n%1\n").arg(QDir::toNativeSeparators(ckDir));
        }
        QMessageBox::information(this, tr("Game Detection"), report);
    });
}

void MainWindow::setupEditMenu()
{
    // Actions are already defined in the UI file, just connect them
    mUndoAction = ui->actionUndo;
    mRedoAction = ui->actionRedo;
    mExportMenu = ui->menuExport;

    QAction* exportRecordsAction = new QAction(tr("Export/Import Records..."), this);
    connect(exportRecordsAction, &QAction::triggered, this, [this]() {
        ExportDialog dialog(mData, this);
        dialog.exec();
    });
    mExportMenu->addSeparator();
    mExportMenu->addAction(exportRecordsAction);

    QAction* exportTemplatesAction = new QAction(tr("Export Templates..."), this);
    connect(exportTemplatesAction, &QAction::triggered, this, [this]() {
        ExportTemplatesDialog dialog(mData, this);
        dialog.exec();
    });
    mExportMenu->addAction(exportTemplatesAction);

    connect(mUndoAction, &QAction::triggered, this, &MainWindow::on_actionUndo_triggered);
    connect(mRedoAction, &QAction::triggered, this, &MainWindow::on_actionRedo_triggered);

    // Add Asset Validation action to Tools menu
    QAction* assetValidationAction = new QAction(tr("Validate Assets..."), this);
    connect(assetValidationAction, &QAction::triggered, this, &MainWindow::openAssetValidation);
    ui->menuTools->addSeparator();
    ui->menuTools->addAction(assetValidationAction);

    // Pre-save validation is a policy choice, so it gets a visible toggle next
    // to the report it depends on rather than living only in a settings file.
    mValidateBeforeSaveAction = new QAction(tr("Validate Before Saving"), this);
    mValidateBeforeSaveAction->setCheckable(true);
    mValidateBeforeSaveAction->setChecked(mValidateBeforeSave);
    mValidateBeforeSaveAction->setToolTip(
        tr("Ask for confirmation before saving a plugin that validation reports errors in"));
    connect(mValidateBeforeSaveAction, &QAction::triggered, this,
        [this](bool checked) {
            mValidateBeforeSave = checked;
            QSettings().setValue(QStringLiteral("ValidateBeforeSave/Enabled"), checked);
        });
    ui->menuTools->addAction(mValidateBeforeSaveAction);

    // Add Asset Dependency Scanner action to Tools menu
    QAction* assetDepScanAction = new QAction(tr("Check Asset Dependencies..."), this);
    connect(assetDepScanAction, &QAction::triggered, this, &MainWindow::openAssetDependencyScanner);
    ui->menuTools->addAction(assetDepScanAction);

    // Cross-game migration: rebuild an archive in another game's container,
    // or move a plugin's records into another game's plugin.
    QAction* migrationAction = new QAction(tr("Cross-Game Migration..."), this);
    connect(migrationAction, &QAction::triggered, this, [this]() {
        MigrationDialog dialog(this);
        dialog.exec();
    });
    ui->menuTools->addAction(migrationAction);

    QAction* tes3To5Action = new QAction(tr("Migrate TES3 to TES5..."), this);
    tes3To5Action->setObjectName(QStringLiteral("actionMigrateTes3To5"));
    connect(tes3To5Action, &QAction::triggered, this, &MainWindow::on_actionMigrateTes3To5_triggered);
    ui->menuTools->addAction(tes3To5Action);

    // M53: Export NPC FaceGen (Creation Kit Ctrl+F4 equivalent).
    QAction* faceGenAction = new QAction(tr("Export NPC FaceGen (Ctrl+F4)..."), this);
    faceGenAction->setObjectName(QStringLiteral("actionExportNpcFaceGen"));
    faceGenAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F4));
    connect(faceGenAction, &QAction::triggered, this, [this]() {
        if (!mDocument)
        {
            QMessageBox::information(this, tr("Export NPC FaceGen"),
                                     tr("Open a plugin before exporting NPC FaceGen."));
            return;
        }
        const QString outDir = QFileDialog::getExistingDirectory(
            this, tr("Select Output Data Directory for FaceGen"));
        if (outDir.isEmpty())
            return;
        if (FaceGenExporter::isUnsafeRetailDirectory(outDir))
        {
            QMessageBox::warning(this, tr("Export NPC FaceGen"),
                                 tr("Refusing to write FaceGen directly into a retail game directory."));
            return;
        }
        const QString pluginFile = QFileInfo(mDocument->getSavePath()).fileName();
        const QString effectivePlugin = pluginFile.isEmpty() ? QStringLiteral("OpenCK.esp") : pluginFile;
        const auto& npcs = mDocument->getData().getNpcCollection();
        int exported = 0;
        int failed = 0;
        QString lastErr;
        for (int i = 0; i < npcs.size(); ++i)
        {
            const auto& rec = npcs.getRecord(i);
            if (rec.state == State_Erased)
                continue;
            const auto& npc = rec.get();
            FaceGenRequest req;
            req.outputDataDir = outDir;
            req.pluginFilename = effectivePlugin;
            req.npcFormId = npc.formId;
            req.npcEditorId = npc.editorId;
            const FaceGenResult res = FaceGenExporter::exportNpc(req);
            if (res.ok)
                ++exported;
            else
            {
                ++failed;
                lastErr = res.error;
            }
        }
        QMessageBox::information(
            this, tr("Export NPC FaceGen"),
            tr("Exported %1 NPC FaceGen file pair(s) to %2 (failed: %3)%4")
                .arg(exported)
                .arg(outDir)
                .arg(failed)
                .arg(lastErr.isEmpty() ? QString() : QStringLiteral("\nLast error: ") + lastErr));
    });
    ui->menuTools->addAction(faceGenAction);

    // Phase 10: record diff and three-way merge for version-controlled mods.
    QAction* diffAction = new QAction(tr("Record Diff..."), this);
    connect(diffAction, &QAction::triggered, this, [this]() {
        RecordDiffDialog dialog(this);
        dialog.exec();
    });
    ui->menuTools->addAction(diffAction);

    QAction* mergeAction = new QAction(tr("Three-Way Plugin Merge..."), this);
    connect(mergeAction, &QAction::triggered, this, [this]() {
        PluginMergeDialog dialog(this);
        dialog.exec();
    });
    ui->menuTools->addAction(mergeAction);

    // Add Batch Export action to Tools menu
    QAction* batchExportAction = new QAction(tr("Batch Export..."), this);
    connect(batchExportAction, &QAction::triggered, this, &MainWindow::openBatchExport);
    ui->menuTools->addAction(batchExportAction);

    // Starfield planet (PNDT) editor
    QAction* planetEditorAction = new QAction(tr("Planet Editor..."), this);
    connect(planetEditorAction, &QAction::triggered, this, [this]() {
        PlanetEditorDialog dialog(this);
        dialog.exec();
    });
    ui->menuTools->addAction(planetEditorAction);

    // Starfield OPAL procedural-placement list editor
    QAction* opalEditorAction = new QAction(tr("OPAL Placement Editor..."), this);
    connect(opalEditorAction, &QAction::triggered, this, [this]() {
        OpalPlacementDialog dialog(this);
        dialog.exec();
    });
    ui->menuTools->addAction(opalEditorAction);

    // Starfield feature-slot editors (spaceship, galaxy, probes, crowd,
    // morph, RoboVoicer, Houdini)
    QAction* starfieldToolsAction = new QAction(tr("Starfield Tools..."), this);
    connect(starfieldToolsAction, &QAction::triggered, this, [this]() {
        StarfieldToolsDialog dialog(this);
        dialog.exec();
    });
    ui->menuTools->addAction(starfieldToolsAction);

    // Add Batch Tools actions to Tools menu
    QAction* batchRenameAction = new QAction(tr("Batch Rename Records..."), this);
    connect(batchRenameAction, &QAction::triggered, this, [this]() {
        if (!mData) {
            QMessageBox::information(this, "Batch Rename",
                "No document is currently loaded.\n\n"
                "Open a plugin file first via File > Data.");
            return;
        }

        QDialog dialog(this);
        dialog.setWindowTitle("Batch Rename Records");
        dialog.setMinimumWidth(400);

        auto* formLayout = new QFormLayout(&dialog);

        auto* typeCombo = new QComboBox(&dialog);
        typeCombo->addItems({
            "NPCs", "Weapons", "Armor", "Spells", "Magic",
            "Quests", "Dialogues", "Infos", "Globals", "Location Ref Types",
            "Packages", "Trees", "Alchemy", "Ingredients", "Containers",
            "Enchantments", "Books", "Misc Items", "Activators", "Statics",
            "Races", "Classes", "Factions", "Perks", "Cells",
            "Worldspaces", "Locations", "References", "Materials"
        });
        formLayout->addRow("Record Type:", typeCombo);

        auto* findEdit = new QLineEdit(&dialog);
        findEdit->setPlaceholderText("Text to find");
        formLayout->addRow("Find:", findEdit);

        auto* replaceEdit = new QLineEdit(&dialog);
        replaceEdit->setPlaceholderText("Replacement text");
        formLayout->addRow("Replace:", replaceEdit);

        auto* regexCheck = new QCheckBox("Use Regular Expression", &dialog);
        formLayout->addRow("", regexCheck);

        auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        formLayout->addRow(buttonBox);

        if (dialog.exec() != QDialog::Accepted) return;

        CkId::Type types[] = {
            CkId::Type_Npc_, CkId::Type_Weap_, CkId::Type_Armor_, CkId::Type_Spel_,
            CkId::Type_Magic_, CkId::Type_Quest_, CkId::Type_Dial_, CkId::Type_Info_,
            CkId::Type_Glob_, CkId::Type_Lcrt_, CkId::Type_Pack_, CkId::Type_Tree_,
            CkId::Type_Alch_, CkId::Type_Ingr_, CkId::Type_Cont_, CkId::Type_Ench_,
            CkId::Type_Book_, CkId::Type_Misc_, CkId::Type_Acti_, CkId::Type_Stat_,
            CkId::Type_Race_, CkId::Type_Class_, CkId::Type_Fact_, CkId::Type_PerK_,
            CkId::Type_Cel_, CkId::Type_WRLD_, CkId::Type_LOCT_, CkId::Type_Plnt_, CkId::Type_Refr_,
            CkId::Type_Material_
        };

        int idx = typeCombo->currentIndex();
        if (idx < 0 || idx >= 29) return;

        QString findText = findEdit->text();
        QString replaceText = replaceEdit->text();

        if (findText.isEmpty()) {
            QMessageBox::warning(this, "Batch Rename", "Find pattern cannot be empty.");
            return;
        }

        if (regexCheck->isChecked()) {
            QRegularExpression test(findText);
            if (!test.isValid()) {
                QMessageBox::warning(this, "Batch Rename",
                    "Invalid regular expression: " + test.errorString());
                return;
            }
        }

        BatchTools::RenameResult result = BatchTools::batchRename(
            *mData, types[idx], findText, replaceText, regexCheck->isChecked());

        QString msg = QString("Batch rename completed.\n\nRecords renamed: %1").arg(result.recordsRenamed);
        if (!result.warnings.isEmpty()) {
            msg += "\n\nWarnings:\n" + result.warnings.join("\n");
        }
        QMessageBox::information(this, "Batch Rename", msg);
    });
    ui->menuTools->addAction(batchRenameAction);

    QAction* reassignFormIdsAction = new QAction(tr("Reassign FormIds..."), this);
    connect(reassignFormIdsAction, &QAction::triggered, this, [this]() {
        if (!mData) {
            QMessageBox::information(this, "Reassign FormIds",
                "No document is currently loaded.\n\n"
                "Open a plugin file first via File > Data.");
            return;
        }

        bool ok;
        quint32 startFormId = static_cast<quint32>(QInputDialog::getInt(
            this, "Reassign FormIds",
            "Start FormId (hex, e.g. 800):",
            static_cast<int>(0x800), 0, 0x7FFFFFFF, 1, &ok));

        if (!ok) return;

        BatchTools::FormIdResult result = BatchTools::batchReassignFormIds(*mData, startFormId);

        QString msg = QString("FormId reassignment completed.\n\nFormIds reassigned: %1").arg(result.formIdsReassigned);
        if (!result.warnings.isEmpty()) {
            msg += "\n\nWarnings:\n" + result.warnings.join("\n");
        }
        QMessageBox::information(this, "Reassign FormIds", msg);
    });
    ui->menuTools->addAction(reassignFormIdsAction);

    QAction* lodGenAction = new QAction(tr("Generate LOD Meshes..."), this);
    connect(lodGenAction, &QAction::triggered, this, [this]() {
        QDialog dialog(this);
        dialog.setWindowTitle("Generate LOD Meshes");
        dialog.setMinimumWidth(380);

        auto* formLayout = new QFormLayout(&dialog);

        auto* reductionSpin = new QSpinBox(&dialog);
        reductionSpin->setRange(10, 90);
        reductionSpin->setValue(50);
        reductionSpin->setSuffix("%");
        formLayout->addRow("Reduction Percent:", reductionSpin);

        auto* lodLevelsSpin = new QSpinBox(&dialog);
        lodLevelsSpin->setRange(2, 5);
        lodLevelsSpin->setValue(3);
        formLayout->addRow("LOD Levels:", lodLevelsSpin);

        auto* preserveUVsCheck = new QCheckBox("Preserve UVs", &dialog);
        preserveUVsCheck->setChecked(true);
        formLayout->addRow("", preserveUVsCheck);

        auto* preserveNormalsCheck = new QCheckBox("Preserve Normals", &dialog);
        preserveNormalsCheck->setChecked(true);
        formLayout->addRow("", preserveNormalsCheck);

        auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        formLayout->addRow(buttonBox);

        if (dialog.exec() != QDialog::Accepted)
            return;

        QString dataDir;
        if (mData) {
            dataDir = mData->getPaths().dataDir.absolutePath();
        } else {
            QMessageBox::information(this, "LOD Generation",
                "No plugin loaded. Select a data directory.");
            dataDir = QFileDialog::getExistingDirectory(this, "Select Data Directory");
            if (dataDir.isEmpty()) return;
        }

        LodGenerator::LodOptions opts;
        opts.reductionPercent = reductionSpin->value() / 100.0f;
        opts.targetLodLevels = lodLevelsSpin->value();
        opts.preserveUVs = preserveUVsCheck->isChecked();
        opts.preserveNormals = preserveNormalsCheck->isChecked();

        QStringList nifFiles;
        QDir scanDir(dataDir);
        QFileInfoList entries = scanDir.entryInfoList(QStringList() << "*.nif", QDir::Files, QDir::Name);
        for (const auto& entry : entries) {
            nifFiles.append(scanDir.relativeFilePath(entry.absoluteFilePath()));
        }

        if (nifFiles.isEmpty()) {
            QMessageBox::information(this, "LOD Generation", "No NIF files found in data directory.");
            return;
        }

        int processed = LodGenerator::batchGenerateLod(dataDir, nifFiles, opts);

        QMessageBox::information(this, "LOD Generation",
            QString("LOD generation complete.\n\nFiles processed: %1").arg(processed));
    });
    ui->menuTools->addAction(lodGenAction);
    ui->menuTerrain->addAction(lodGenAction);

    QMenu* blenderMenu = ui->menuTools->addMenu(tr("Blender"));
    QAction* configureBlenderAct = blenderMenu->addAction(tr("Configure Blender..."));
    connect(configureBlenderAct, &QAction::triggered, this, [this]() {
        PreferencesDialog dialog(this);
        dialog.selectCategory(QStringLiteral("Blender"));
        dialog.exec();
    });
    QAction* openInBlenderAct = blenderMenu->addAction(tr("Open Selected Record in Blender..."));
    connect(openInBlenderAct, &QAction::triggered, this, [this]() {
        if (!objectWindowDock)
        {
            QMessageBox::information(this, tr("Blender"),
                tr("Load a plugin and select a record with a 3D model first."));
            return;
        }
        objectWindowDock->openInBlender();
    });
    QAction* liveSyncBlenderAct = blenderMenu->addAction(tr("Open Selected Record in Blender (Live Sync)..."));
    connect(liveSyncBlenderAct, &QAction::triggered, this, [this]() {
        if (!objectWindowDock)
        {
            QMessageBox::information(this, tr("Blender Live-Sync"),
                tr("Load a plugin and select a record with a 3D model first."));
            return;
        }
        objectWindowDock->openInBlenderLiveSync();
    });
    QAction* assetHistoryBlenderAct = blenderMenu->addAction(tr("Asset Version History / Revert..."));
    connect(assetHistoryBlenderAct, &QAction::triggered, this, [this]() {
        if (!objectWindowDock)
        {
            QMessageBox::information(this, tr("Asset Version History"),
                tr("Load a plugin and select a record with a 3D model first."));
            return;
        }
        objectWindowDock->openAssetHistory();
    });
}

void MainWindow::setupTerrainMenu()
{
    // File / World -> New Worldspace... (TES5/Skyrim SE or TES3/Morrowind)
    QAction* newWorldAction = new QAction(tr("New Worldspace..."), this);
    connect(newWorldAction, &QAction::triggered, this, &MainWindow::on_actionNewWorldspace_triggered);

    QAction* procLandscapeAction = new QAction(tr("Generate Procedural Landscape..."), this);
    procLandscapeAction->setObjectName(QStringLiteral("actionGenerateProceduralLandscape"));
    procLandscapeAction->setToolTip(tr("Generate a biome-based procedural worldspace with erosion, river/coast, auto-road, scatter, and instant NavMesh"));
    connect(procLandscapeAction, &QAction::triggered, this, &MainWindow::on_actionGenerateProceduralLandscape_triggered);

    if (ui->menuWorld)
    {
        if (ui->actionWorldspaces)
        {
            ui->menuWorld->insertAction(ui->actionWorldspaces, newWorldAction);
            ui->menuWorld->insertAction(ui->actionWorldspaces, procLandscapeAction);
            ui->menuWorld->insertSeparator(ui->actionWorldspaces);
        }
        else
        {
            ui->menuWorld->addAction(newWorldAction);
            ui->menuWorld->addAction(procLandscapeAction);
        }
    }
    if (ui->menuTerrain)
        ui->menuTerrain->addAction(procLandscapeAction);
    if (ui->menuFile)
    {
        if (ui->actionNewStarterGameProject)
            ui->menuFile->insertAction(ui->actionNewStarterGameProject, newWorldAction);
        else
            ui->menuFile->addAction(newWorldAction);
    }

    QAction* importHeightAction = new QAction(tr("Import Heightmap..."), this);
    connect(importHeightAction, &QAction::triggered, this, &MainWindow::on_actionImportHeightmap_triggered);
    if (ui->menuTerrain)
        ui->menuTerrain->addAction(importHeightAction);

    QAction* scatterPropsAction = new QAction(tr("Scatter Foliage / Props..."), this);
    connect(scatterPropsAction, &QAction::triggered, this, &MainWindow::on_actionScatterProps_triggered);
    if (ui->menuTerrain)
        ui->menuTerrain->addAction(scatterPropsAction);

    QAction* paintRoadAction = new QAction(tr("Paint Road Path..."), this);
    connect(paintRoadAction, &QAction::triggered, this, &MainWindow::on_actionPaintRoadPath_triggered);
    if (ui->menuTerrain)
        ui->menuTerrain->addAction(paintRoadAction);

    QAction* linkDoorsAction = new QAction(tr("Link Two Doors..."), this);
    connect(linkDoorsAction, &QAction::triggered, this, &MainWindow::on_actionLinkDoors_triggered);
    if (ui->menuWorld)
    {
        if (ui->actionWorldspaces)
            ui->menuWorld->insertAction(ui->actionWorldspaces, linkDoorsAction);
        else
            ui->menuWorld->addAction(linkDoorsAction);
    }

    QAction* bakeNavMeshAction = new QAction(tr("Bake / Toggle NavMesh Overlay"), this);
    bakeNavMeshAction->setObjectName(QStringLiteral("actionBakeNavMeshOverlay"));
    bakeNavMeshAction->setToolTip(tr("Bake a walkable navmesh over the active cell's static geometry and terrain, or toggle the overlay"));
    connect(bakeNavMeshAction, &QAction::triggered, this, &MainWindow::on_actionBakeNavMesh_triggered);
    if (ui->menuWorld)
    {
        if (ui->actionNavmesh)
            ui->menuWorld->insertAction(ui->actionNavmesh, bakeNavMeshAction);
        else
            ui->menuWorld->addAction(bakeNavMeshAction);
    }

    // Papyrus Script Manager (File menu equivalent)
    QAction* scriptManagerAction = new QAction(tr("Script Manager..."), this);
    connect(scriptManagerAction, &QAction::triggered, this, [this]() {
        if (!mData)
        {
            QMessageBox::information(this, tr("Script Manager"),
                tr("No document is currently loaded.\n\n"
                   "Open a plugin file first via File > Data."));
            return;
        }
        const QString scriptsRoot = mData->getPaths().dataDir.path()
            + QStringLiteral("/Scripts/Source");
        ScriptManagerDialog dialog(scriptsRoot, this);
        if (dialog.exec() == QDialog::Accepted && !dialog.selectedScript().isEmpty())
        {
            on_actionScriptEditor_triggered();
            if (scriptEditorWidget)
            {
                scriptEditorWidget->loadScript(dialog.selectedScript());
            }
        }
    });
    ui->menuTools->addSeparator();
    ui->menuTools->addAction(scriptManagerAction);
}

void MainWindow::setupPrimitivePreviewMenu()
{
    QMenu* previewMenu = new QMenu(tr("Preview Primitive"), ui->menuView);
    auto addPrimitiveAction = [this, previewMenu](const QString& label,
        PrimitiveMeshGenerator::Type type) {
        QAction* action = previewMenu->addAction(label);
        connect(action, &QAction::triggered, this, [this, type]() {
            if (nifViewportWidget)
            {
                nifViewportWidget->showPreviewPrimitive(type, 1.0f);
            }
        });
    };
    addPrimitiveAction(tr("Cube"), PrimitiveMeshGenerator::Type::Cube);
    addPrimitiveAction(tr("Cylinder"), PrimitiveMeshGenerator::Type::Cylinder);
    addPrimitiveAction(tr("Plane"), PrimitiveMeshGenerator::Type::Plane);
    addPrimitiveAction(tr("Sphere"), PrimitiveMeshGenerator::Type::Sphere);

    QAction* clearAction = previewMenu->addAction(tr("Clear Preview"));
    connect(clearAction, &QAction::triggered, this, [this]() {
        if (nifViewportWidget)
        {
            nifViewportWidget->clearPreviewPrimitive();
        }
    });

    ui->menuView->addSeparator();
    ui->menuView->addMenu(previewMenu);
}

void MainWindow::setupTestsMenu()
{
    ui->menuTools->addSeparator();
    QAction* runAllTestsAction = ui->menuTools->addAction(tr("Run All Tests..."));
    connect(runAllTestsAction, &QAction::triggered, this, &MainWindow::runAllTests);

    QAction* cmdPaletteAction = new QAction(openck::IconHelper::icon(QStringLiteral("search")),
                                            tr("Command Palette..."), this);
    cmdPaletteAction->setShortcuts({ QKeySequence(QStringLiteral("Ctrl+K")),
                                     QKeySequence(QStringLiteral("Ctrl+Shift+P")) });
    connect(cmdPaletteAction, &QAction::triggered, this, &MainWindow::openCommandPalette);
    ui->menuHelp->insertAction(ui->actionDocumentation, cmdPaletteAction);
    ui->menuHelp->insertSeparator(ui->actionDocumentation);
}

void MainWindow::openCommandPalette()
{
    CommandPaletteDialog dlg(this, this);
    dlg.exec();
}

void MainWindow::updateWarningsBadge(int count)
{
    if (!mStatusWarningsBtn)
        return;
    mStatusWarningsBtn->setText(tr("Warnings: %1").arg(count));
}

void MainWindow::setupOptionCChrome()
{
    using openck::IconHelper;

    // 1. Top-right MenuBar corner widget: Workspace Switcher + Command Palette pill
    auto* cornerWidget = new QWidget(ui->menuBar);
    auto* cornerLayout = new QHBoxLayout(cornerWidget);
    cornerLayout->setContentsMargins(0, 0, 6, 0);
    cornerLayout->setSpacing(2);

    auto* wsGroup = new QButtonGroup(cornerWidget);
    wsGroup->setExclusive(true);

    struct WsSpec { const char* label; WindowLayout::Workspace ws; };
    const WsSpec specs[] = {
        { "Level Design", WindowLayout::Workspace::LevelDesign },
        { "Terrain",      WindowLayout::Workspace::Terrain },
        { "Quests",       WindowLayout::Workspace::Quests },
        { "Scripting",    WindowLayout::Workspace::Scripting },
    };
    for (int i = 0; i < 4; ++i)
    {
        auto* btn = new QPushButton(tr(specs[i].label), cornerWidget);
        btn->setProperty("role", "workspaceTab");
        btn->setCheckable(true);
        if (i == 0) btn->setChecked(true);
        btn->setCursor(Qt::PointingHandCursor);
        wsGroup->addButton(btn, i);
        cornerLayout->addWidget(btn);
        const WindowLayout::Workspace ws = specs[i].ws;
        connect(btn, &QPushButton::clicked, this, [this, ws]() {
            if (ws == WindowLayout::Workspace::Scripting && !scriptEditorWidget)
                on_actionScriptEditor_triggered();
            else if (ws == WindowLayout::Workspace::Quests && !dialogueEditorWidget)
                on_actionDialogueEditor_triggered();
            WindowLayout::applyWorkspace(this, ws);
        });
    }

    auto* cmdBtn = new QPushButton(IconHelper::icon(QStringLiteral("search")),
                                   tr("Search Commands (Ctrl+K)"), cornerWidget);
    cmdBtn->setProperty("role", "commandPalette");
    cmdBtn->setIconSize(QSize(13, 13));
    cmdBtn->setCursor(Qt::PointingHandCursor);
    cmdBtn->setToolTip(tr("Open Command Palette (Ctrl+K)"));
    connect(cmdBtn, &QPushButton::clicked, this, &MainWindow::openCommandPalette);
    cornerLayout->addSpacing(8);
    cornerLayout->addWidget(cmdBtn);

    ui->menuBar->setCornerWidget(cornerWidget, Qt::TopRightCorner);

    // 2. Unified Option C Master Icon Toolbar (crisp monochrome icons, icon-only)
    ui->mainToolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    ui->mainToolBar->setIconSize(QSize(18, 18));
    ui->mainToolBar->clear();

    // Assign monochrome vector icons to canonical actions
    ui->actionNewPlugin->setIcon(IconHelper::icon(QStringLiteral("new")));
    ui->actionData->setIcon(IconHelper::icon(QStringLiteral("open")));
    ui->actionSave->setIcon(IconHelper::icon(QStringLiteral("save")));
    ui->actionSaveAllButton->setIcon(IconHelper::icon(QStringLiteral("save-all")));
    ui->actionPreferences->setIcon(IconHelper::icon(QStringLiteral("preferences")));
    ui->actionUndo->setIcon(IconHelper::icon(QStringLiteral("undo")));
    ui->actionRedo->setIcon(IconHelper::icon(QStringLiteral("redo")));
    ui->actionLandscapeEditing->setIcon(IconHelper::icon(QStringLiteral("landscape")));
    ui->actionNavmesh->setIcon(IconHelper::icon(QStringLiteral("navmesh")));
    ui->actionToggleGrid->setIcon(IconHelper::icon(QStringLiteral("grid")));
    ui->actionToggleWireframe->setIcon(IconHelper::icon(QStringLiteral("wireframe")));
    ui->actionToggleSky->setIcon(IconHelper::icon(QStringLiteral("sky")));
    ui->actionToggleBounds->setIcon(IconHelper::icon(QStringLiteral("bounds")));
    ui->actionToggleCollision->setIcon(IconHelper::icon(QStringLiteral("collision")));
    ui->actionObjectWindow->setIcon(IconHelper::icon(QStringLiteral("object-window")));
    ui->actionCells->setIcon(IconHelper::icon(QStringLiteral("cell-view")));
    ui->actionPreviewWindow->setIcon(IconHelper::icon(QStringLiteral("preview")));
    ui->actionValidate->setIcon(IconHelper::icon(QStringLiteral("validate")));
    ui->actionCheckOut->setIcon(IconHelper::icon(QStringLiteral("checkout")));
    ui->actionCheckIn->setIcon(IconHelper::icon(QStringLiteral("checkin")));
    ui->actionTestPlay->setIcon(IconHelper::icon(QStringLiteral("play")));

    // Group 1: File & Preferences
    ui->mainToolBar->addAction(ui->actionNewPlugin);
    ui->mainToolBar->addAction(ui->actionData);
    ui->mainToolBar->addAction(ui->actionSave);
    ui->mainToolBar->addAction(ui->actionSaveAllButton);
    ui->mainToolBar->addAction(ui->actionPreferences);
    ui->mainToolBar->addSeparator();

    // Group 2: Undo / Redo
    ui->mainToolBar->addAction(ui->actionUndo);
    ui->mainToolBar->addAction(ui->actionRedo);
    ui->mainToolBar->addSeparator();

    // Group 3: Transform & Snapping (synced with NifViewportWidget)
    auto* transformGroup = new QActionGroup(this);
    transformGroup->setExclusive(true);

    mTbSelectAction = transformGroup->addAction(IconHelper::icon(QStringLiteral("select")), tr("Select (Q)"));
    mTbSelectAction->setObjectName(QStringLiteral("actionTbSelect"));
    mTbSelectAction->setCheckable(true);
    mTbSelectAction->setChecked(true);
    mTbMoveAction = transformGroup->addAction(IconHelper::icon(QStringLiteral("move")), tr("Move (W)"));
    mTbMoveAction->setObjectName(QStringLiteral("actionTbMove"));
    mTbMoveAction->setCheckable(true);
    mTbRotateAction = transformGroup->addAction(IconHelper::icon(QStringLiteral("rotate")), tr("Rotate (E)"));
    mTbRotateAction->setObjectName(QStringLiteral("actionTbRotate"));
    mTbRotateAction->setCheckable(true);
    mTbScaleAction = transformGroup->addAction(IconHelper::icon(QStringLiteral("scale")), tr("Scale (R)"));
    mTbScaleAction->setObjectName(QStringLiteral("actionTbScale"));
    mTbScaleAction->setCheckable(true);

    connect(transformGroup, &QActionGroup::triggered, this, [this](QAction* a) {
        if (!nifViewportWidget) return;
        if (a == mTbSelectAction) nifViewportWidget->setEditMode(NifViewportWidget::EditMode::Select);
        else if (a == mTbMoveAction) nifViewportWidget->setEditMode(NifViewportWidget::EditMode::Move);
        else if (a == mTbRotateAction) nifViewportWidget->setEditMode(NifViewportWidget::EditMode::Rotate);
        else if (a == mTbScaleAction) nifViewportWidget->setEditMode(NifViewportWidget::EditMode::Scale);
    });

    mTbSnapGridAction = new QAction(IconHelper::icon(QStringLiteral("snap-grid")), tr("Snap to Grid"), this);
    mTbSnapGridAction->setObjectName(QStringLiteral("actionTbSnapGrid"));
    mTbSnapGridAction->setCheckable(true);
    connect(mTbSnapGridAction, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setSnapToGrid(on);
    });

    mTbSnapAngleAction = new QAction(IconHelper::icon(QStringLiteral("snap-angle")), tr("Snap to Angle"), this);
    mTbSnapAngleAction->setObjectName(QStringLiteral("actionTbSnapAngle"));
    mTbSnapAngleAction->setCheckable(true);
    connect(mTbSnapAngleAction, &QAction::toggled, this, [this](bool on) {
        if (nifViewportWidget) nifViewportWidget->setSnapToAngle(on);
    });

    ui->mainToolBar->addAction(mTbSelectAction);
    ui->mainToolBar->addAction(mTbMoveAction);
    ui->mainToolBar->addAction(mTbRotateAction);
    ui->mainToolBar->addAction(mTbScaleAction);
    ui->mainToolBar->addAction(mTbSnapGridAction);
    ui->mainToolBar->addAction(mTbSnapAngleAction);
    ui->mainToolBar->addSeparator();

    // Group 4: World Tools
    ui->mainToolBar->addAction(ui->actionLandscapeEditing);
    ui->mainToolBar->addAction(ui->actionNavmesh);
    ui->mainToolBar->addSeparator();

    // Group 5: Viewport Display Toggles
    ui->mainToolBar->addAction(ui->actionToggleGrid);
    ui->mainToolBar->addAction(ui->actionToggleWireframe);
    ui->mainToolBar->addAction(ui->actionToggleSky);
    ui->mainToolBar->addAction(ui->actionToggleBounds);
    ui->mainToolBar->addAction(ui->actionToggleCollision);
    ui->mainToolBar->addSeparator();

    // Group 6: Core Panels, Validation & Version Control
    ui->mainToolBar->addAction(ui->actionObjectWindow);
    ui->mainToolBar->addAction(ui->actionCells);
    ui->mainToolBar->addAction(ui->actionPreviewWindow);
    ui->mainToolBar->addSeparator();
    ui->mainToolBar->addAction(ui->actionValidate);
    ui->mainToolBar->addAction(ui->actionCheckOut);
    ui->mainToolBar->addAction(ui->actionCheckIn);
    ui->mainToolBar->addSeparator();
    ui->mainToolBar->addAction(ui->actionTestPlay);
}

void MainWindow::setupWelcomeWidget()
{
    auto* welcome = new QWidget(this);
    auto* outer = new QVBoxLayout(welcome);
    outer->addStretch(1);

    auto* center = new QWidget(welcome);
    center->setMaximumWidth(720);
    auto* vbox = new QVBoxLayout(center);
    vbox->setSpacing(12);

    auto* title = new QLabel(tr("OpenCK"), center);
    QFont tf = title->font();
    tf.setPointSize(tf.pointSize() + 10);
    tf.setBold(true);
    title->setFont(tf);
    title->setAlignment(Qt::AlignCenter);
    vbox->addWidget(title);

    auto* subtitle = new QLabel(
        tr("Open-source Creation Kit & zero-Qt standalone game engine for Gamebryo / Creation Engine worlds.\n"
           "Open a mod, build a standalone RPG or shooter with procedural landscapes, or migrate TES3 plugins to TES5."),
        center);
    subtitle->setProperty("role", "muted");
    subtitle->setAlignment(Qt::AlignCenter);
    subtitle->setWordWrap(true);
    vbox->addWidget(subtitle);

    // Primary 3-button Welcome Hub (M44)
    auto* primaryRow = new QHBoxLayout();
    primaryRow->setSpacing(12);
    primaryRow->addStretch();

    auto* openRetailBtn = new QPushButton(openck::IconHelper::icon(QStringLiteral("open")),
                                          tr("Open Mod / Plugin…"), center);
    openRetailBtn->setObjectName(QStringLiteral("welcomeOpenRetailBtn"));
    openRetailBtn->setMinimumHeight(40);
    openRetailBtn->setMinimumWidth(185);
    openRetailBtn->setToolTip(tr("Open an ESM/ESP/ESL plugin or licensed retail master via File > Data"));
    connect(openRetailBtn, &QPushButton::clicked, this, &MainWindow::on_actionData_triggered);
    primaryRow->addWidget(openRetailBtn);

    auto* newGameBtn = new QPushButton(openck::IconHelper::icon(QStringLiteral("new")),
                                       tr("New Standalone Game…"), center);
    newGameBtn->setObjectName(QStringLiteral("welcomeNewGameProjectBtn"));
    newGameBtn->setProperty("role", "primary");
    newGameBtn->setMinimumHeight(40);
    newGameBtn->setMinimumWidth(195);
    newGameBtn->setToolTip(tr("Create a standalone Fantasy RPG or Sci-Fi Shooter project with procedural terrain & zero-Qt .exe export"));
    connect(newGameBtn, &QPushButton::clicked, this, &MainWindow::on_actionNewStarterGameProject_triggered);
    primaryRow->addWidget(newGameBtn);

    auto* migrateTes3Btn = new QPushButton(tr("Migrate TES3 → TES5…"), center);
    migrateTes3Btn->setObjectName(QStringLiteral("welcomeMigrateTes3Btn"));
    migrateTes3Btn->setMinimumHeight(40);
    migrateTes3Btn->setMinimumWidth(185);
    migrateTes3Btn->setToolTip(tr("Convert a TES3 (Morrowind-format) plugin, terrain, AI, scripts, and custom static NIFs to TES5"));
    connect(migrateTes3Btn, &QPushButton::clicked, this, &MainWindow::on_actionMigrateTes3To5_triggered);
    primaryRow->addWidget(migrateTes3Btn);

    primaryRow->addStretch();
    vbox->addLayout(primaryRow);

    // Secondary actions
    auto* secondaryRow = new QHBoxLayout();
    secondaryRow->setSpacing(10);
    secondaryRow->addStretch();

    auto* openProjectBtn = new QPushButton(openck::IconHelper::icon(QStringLiteral("open")),
                                           tr("Open Project (project.json)…"), center);
    openProjectBtn->setObjectName(QStringLiteral("welcomeOpenProjectBtn"));
    openProjectBtn->setToolTip(tr("Open and validate an existing OpenCK project.json manifest"));
    connect(openProjectBtn, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this,
            tr("Open Game Project"),
            QString(),
            tr("OpenCK Project (project.json *.json);;All Files (*)"));
        if (!path.isEmpty())
            openProjectManifest(path);
    });
    secondaryRow->addWidget(openProjectBtn);

    auto* newPluginBtn = new QPushButton(tr("New Blank Plugin (Ctrl+N)"), center);
    newPluginBtn->setObjectName(QStringLiteral("welcomeNewPluginBtn"));
    connect(newPluginBtn, &QPushButton::clicked, this, &MainWindow::on_actionNewPlugin_triggered);
    secondaryRow->addWidget(newPluginBtn);

    auto* prefsBtn = new QPushButton(openck::IconHelper::icon(QStringLiteral("preferences")),
                                     tr("Preferences"), center);
    prefsBtn->setObjectName(QStringLiteral("welcomePrefsBtn"));
    connect(prefsBtn, &QPushButton::clicked, this, &MainWindow::on_actionPreferences_triggered);
    secondaryRow->addWidget(prefsBtn);
    secondaryRow->addStretch();
    vbox->addLayout(secondaryRow);

    // Recent Projects section
    auto* recentHeader = new QHBoxLayout();
    auto* recentLabel = new QLabel(tr("<b>Recent Projects</b>"), center);
    recentHeader->addWidget(recentLabel);
    recentHeader->addStretch();

    auto* pruneBtn = new QPushButton(tr("Prune Missing"), center);
    pruneBtn->setObjectName(QStringLiteral("welcomePruneRecentBtn"));
    pruneBtn->setToolTip(tr("Remove recent entries whose project.json files no longer exist on disk"));
    connect(pruneBtn, &QPushButton::clicked, this, [this]() {
        const int removed = RecentProjectsStore().pruneMissing();
        refreshRecentProjectsList();
        updateStatus(tr("Pruned %1 missing recent project(s)").arg(removed));
    });
    recentHeader->addWidget(pruneBtn);
    vbox->addLayout(recentHeader);

    mRecentProjectsList = new QListWidget(center);
    mRecentProjectsList->setObjectName(QStringLiteral("welcomeRecentProjectsList"));
    mRecentProjectsList->setMaximumHeight(150);
    mRecentProjectsList->setMinimumHeight(96);
    mRecentProjectsList->setAlternatingRowColors(true);
    connect(mRecentProjectsList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item)
            return;
        const QString path = item->data(Qt::UserRole).toString();
        if (!path.isEmpty())
            openProjectManifest(path);
    });
    vbox->addWidget(mRecentProjectsList);

    mRecentProjectsEmptyLabel = new QLabel(
        tr("No recent projects yet. Create a New Game Project or open a project.json manifest."),
        center);
    mRecentProjectsEmptyLabel->setProperty("role", "muted");
    mRecentProjectsEmptyLabel->setAlignment(Qt::AlignCenter);
    vbox->addWidget(mRecentProjectsEmptyLabel);

    refreshRecentProjectsList();

    // Getting Started / Quick Tips card
    auto* tipsCard = new QFrame(center);
    tipsCard->setObjectName(QStringLiteral("welcomeQuickTipsCard"));
    tipsCard->setFrameShape(QFrame::StyledPanel);
    tipsCard->setFrameShadow(QFrame::Plain);
    auto* tipsLayout = new QVBoxLayout(tipsCard);
    tipsLayout->setContentsMargins(12, 10, 12, 10);
    tipsLayout->setSpacing(4);

    auto* tipsTitle = new QLabel(tr("<b>Getting Started &amp; Quick Tips</b>"), tipsCard);
    tipsLayout->addWidget(tipsTitle);

    auto* tipsBody = new QLabel(
        tr("• <b>Play in Editor (F5):</b> Press <b>F5</b> in any loaded cell to launch the zero-Qt "
           "<i>openck_engine</i> runtime with Jolt physics, HKX animation, and camera-return on stop.<br>"
           "• <b>Procedural Worlds:</b> Use <i>World → Generate Procedural Landscape…</i> to synthesize "
           "eroded valleys, alpine peaks, deserts, or coastal islands with auto-roads, props, and NavMesh.<br>"
           "• <b>3D Asset Round-Trip:</b> Bundled <b>Blender 4.2.5 LTS + NifTools</b> opens directly "
           "from the Object Window for NIF editing.<br>"
           "• <b>Ownership Guard:</b> Original standalone games export cleanly as zero-Qt executables; "
           "plugins referencing retail masters require a licensed local install."),
        tipsCard);
    tipsBody->setWordWrap(true);
    tipsBody->setTextFormat(Qt::RichText);
    tipsLayout->addWidget(tipsBody);
    vbox->addWidget(tipsCard);

    const auto detectedGames = FilePaths::detectGames();
    if (!detectedGames.isEmpty())
    {
        QStringList names;
        for (const auto& g : detectedGames)
            names.append(!g.displayName.isEmpty() ? g.displayName : FilePaths::gameName(g.gameId));
        auto* gamesLabel = new QLabel(tr("Detected games: %1").arg(names.join(QStringLiteral("  •  "))), center);
        gamesLabel->setProperty("role", "muted");
        gamesLabel->setAlignment(Qt::AlignCenter);
        gamesLabel->setWordWrap(true);
        vbox->addWidget(gamesLabel);
    }

    auto* hcenter = new QHBoxLayout();
    hcenter->addStretch(1);
    hcenter->addWidget(center);
    hcenter->addStretch(1);
    outer->addLayout(hcenter);
    outer->addStretch(2);

    mWelcomeDock = new ads::CDockWidget(QStringLiteral("Welcome"));
    mWelcomeDock->setWidget(welcome);
    mWelcomeDock->setFeature(ads::CDockWidget::DockWidgetClosable, false);
    mWelcomeDock->setFeature(ads::CDockWidget::DockWidgetMovable, false);
    mWelcomeDock->setFeature(ads::CDockWidget::DockWidgetFloatable, false);
    mDockManager->setCentralWidget(mWelcomeDock);
}

void MainWindow::refreshRecentProjectsList()
{
    if (!mRecentProjectsList)
        return;

    mRecentProjectsList->clear();
    const QVector<RecentProjectsStore::Entry> entries = RecentProjectsStore().list();
    if (mRecentProjectsEmptyLabel)
        mRecentProjectsEmptyLabel->setVisible(entries.isEmpty());

    for (const RecentProjectsStore::Entry& entry : entries)
    {
        const bool exists = QFileInfo::exists(entry.projectJsonPath);
        const QString displayTitle = entry.title.isEmpty()
            ? QFileInfo(entry.projectJsonPath).dir().dirName()
            : entry.title;
        QString meta = entry.schemaName;
        if (!entry.genre.isEmpty())
            meta = meta.isEmpty() ? entry.genre : QStringLiteral("%1 • %2").arg(meta, entry.genre);

        QString text = meta.isEmpty()
            ? QStringLiteral("%1 — %2").arg(displayTitle, QDir::toNativeSeparators(entry.projectJsonPath))
            : QStringLiteral("%1  [%2] — %3").arg(displayTitle, meta, QDir::toNativeSeparators(entry.projectJsonPath));
        if (!exists)
            text += tr("  (missing)");

        auto* item = new QListWidgetItem(text, mRecentProjectsList);
        item->setData(Qt::UserRole, entry.projectJsonPath);
        item->setToolTip(QDir::toNativeSeparators(entry.projectJsonPath));
        if (!exists)
            item->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
    }
}

bool MainWindow::openProjectManifest(const QString& projectJsonPath)
{
    const QString cleanManifestPath = QDir::cleanPath(QFileInfo(projectJsonPath).absoluteFilePath());
    GameProject proj;
    QString loadErr;
    if (!GameProject::loadFromFile(cleanManifestPath, &proj, &loadErr))
    {
        LOG_WARNING(QString("Failed to load project manifest '%1': %2").arg(cleanManifestPath, loadErr));
        updateStatus(tr("Failed to open project: %1").arg(loadErr));
        QMessageBox::critical(this, tr("Open Project Failed"),
                              tr("Could not load project manifest:\n%1\n\n%2")
                                  .arg(QDir::toNativeSeparators(cleanManifestPath), loadErr));
        return false;
    }

    const QString projectDir = QFileInfo(cleanManifestPath).absolutePath();
    if (!proj.workspaceDataDir.trimmed().isEmpty() && QFileInfo(proj.workspaceDataDir.trimmed()).isRelative())
    {
        proj.workspaceDataDir = QDir::cleanPath(QDir(projectDir).filePath(proj.workspaceDataDir.trimmed()));
    }

    const GameProjectValidator::ValidationReport report = GameProjectValidator::validate(proj);
    QStringList errorLines;
    QStringList warningLines;
    for (const GameProjectValidator::ValidationIssue& issue : report.issues)
    {
        if (issue.severity == GameProjectValidator::ValidationIssue::Severity::Error)
            errorLines.append(QStringLiteral("[ERROR] %1: %2").arg(issue.code, issue.message));
        else if (issue.severity == GameProjectValidator::ValidationIssue::Severity::Warning)
            warningLines.append(QStringLiteral("[WARNING] %1: %2").arg(issue.code, issue.message));
    }

    if (report.hasErrors())
    {
        QString detail = errorLines.join(QLatin1Char('\n'));
        if (!warningLines.isEmpty())
            detail += QStringLiteral("\n\n") + warningLines.join(QLatin1Char('\n'));
        LOG_WARNING(QString("Project validation failed for '%1':\n%2").arg(cleanManifestPath, detail));
        updateStatus(tr("Project validation failed (%1 error(s))").arg(errorLines.size()));
        QMessageBox::critical(this, tr("Project Validation Failed"),
                              tr("Project '%1' cannot be opened:\n\n%2")
                                  .arg(proj.title.isEmpty() ? cleanManifestPath : proj.title, detail));
        return false;
    }

    if (report.hasWarnings())
    {
        const QString warnText = warningLines.join(QLatin1Char('\n'));
        LOG_WARNING(QString("Project validation warnings for '%1':\n%2").arg(cleanManifestPath, warnText));
        updateStatus(tr("Project opened with %1 warning(s)").arg(warningLines.size()));
        QMessageBox::warning(this, tr("Project Warnings"),
                             tr("Project '%1' opened with warnings:\n\n%2")
                                 .arg(proj.title.isEmpty() ? cleanManifestPath : proj.title, warnText));
    }

    const QString resolvedPlugin = proj.resolvedPluginPath();
    const QFileInfo fi(resolvedPlugin);
    const QString dataDir = !proj.workspaceDataDir.trimmed().isEmpty()
        ? QDir::cleanPath(proj.workspaceDataDir.trimmed())
        : fi.absolutePath();
    const QString programDir = projectDir;

    mActiveProject = proj;
    mHasActiveProject = true;
    mActiveProjectPath = cleanManifestPath;
    mPendingStartCellEditorId = proj.startCell.trimmed();

    RecentProjectsStore::Entry entry;
    entry.title = proj.title.isEmpty() ? fi.completeBaseName() : proj.title;
    entry.projectJsonPath = cleanManifestPath;
    entry.schemaName = proj.schemaName.isEmpty() ? GameFormat::gameName(proj.schemaFormat) : proj.schemaName;
    entry.genre = proj.genre;
    RecentProjectsStore().recordOpened(entry);
    refreshRecentProjectsList();

    if (assetBrowserWidget)
        assetBrowserWidget->setProjectRoot(projectDir);

    updateWindowTitle();
    updatePieActionState();
    emit openStarterPluginRequested(QStringList{ fi.fileName() },
                                    resolvedPlugin,
                                    false,
                                    gameIdFromFormat(proj.schemaFormat),
                                    dataDir,
                                    programDir);
    updateStatus(tr("Opened project: %1").arg(entry.title));
    return true;
}

void MainWindow::stopActivePreview()
{
    if (mPieController && mPieController->isRunning())
        mPieController->stop();
    if (mActivePreviewProcess)
    {
        QProcess* proc = mActivePreviewProcess.data();
        mActivePreviewProcess.clear();
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning)
        {
            proc->terminate();
            if (!proc->waitForFinished(1000))
                proc->kill();
        }
        proc->deleteLater();
    }
}

void MainWindow::runAllTests()
{
    LOG_INFO("Running all tests from Tests menu");
    TestLogDialog::runAllTests(this);
}

void MainWindow::setupShortcuts()
{
    auto& mgr = ShortcutManager::instance();
    mgr.init();

    applyShortcuts();
}

void MainWindow::applyShortcuts()
{
    auto& mgr = ShortcutManager::instance();

    // Clean up previously created dynamic actions and shortcuts
    for (QAction* action : mDynamicActions)
    {
        if (action->parent() == this)
            ui->menuEdit->removeAction(action);
        else if (action->parent() == ui->menuView)
            ui->menuView->removeAction(action);
        delete action;
    }
    mDynamicActions.clear();

    for (QShortcut* shortcut : mDynamicShortcuts)
        delete shortcut;
    mDynamicShortcuts.clear();

    // ========================================================================
    // FILE MENU SHORTCUTS
    // ========================================================================
    ui->actionNewPlugin->setShortcut(mgr.get("NewPlugin"));
    ui->actionNewPlugin->setToolTip(tr("New Plugin (%1)").arg(mgr.get("NewPlugin").toString()));
    ui->actionData->setShortcut(mgr.get("OpenPlugin"));
    ui->actionData->setToolTip(tr("Open Plugin (%1)").arg(mgr.get("OpenPlugin").toString()));
    ui->actionSave->setShortcut(mgr.get("SavePlugin"));
    ui->actionSave->setToolTip(tr("Save Plugin (%1)").arg(mgr.get("SavePlugin").toString()));
    ui->actionSaveAs->setShortcut(mgr.get("SaveAsPlugin"));
    ui->actionSaveAs->setToolTip(tr("Save As (%1)").arg(mgr.get("SaveAsPlugin").toString()));
    ui->actionClosePlugin->setShortcut(mgr.get("ClosePlugin"));
    ui->actionClosePlugin->setToolTip(tr("Close Plugin (%1)").arg(mgr.get("ClosePlugin").toString()));
    ui->actionExit->setShortcut(mgr.get("Exit"));
    ui->actionExit->setToolTip(tr("Exit (%1)").arg(mgr.get("Exit").toString()));
    
    // ========================================================================
    // EDIT MENU SHORTCUTS
    // ========================================================================
    ui->actionUndo->setShortcut(mgr.get("Undo"));
    ui->actionUndo->setToolTip(tr("Undo (%1)").arg(mgr.get("Undo").toString()));
    ui->actionRedo->setShortcut(mgr.get("Redo"));
    ui->actionRedo->setToolTip(tr("Redo (%1)").arg(mgr.get("Redo").toString()));
    ui->actionCut->setShortcut(mgr.get("Cut"));
    ui->actionCut->setToolTip(tr("Cut (%1)").arg(mgr.get("Cut").toString()));
    ui->actionCopy->setShortcut(mgr.get("Copy"));
    ui->actionCopy->setToolTip(tr("Copy (%1)").arg(mgr.get("Copy").toString()));
    ui->actionPaste->setShortcut(mgr.get("Paste"));
    ui->actionPaste->setToolTip(tr("Paste (%1)").arg(mgr.get("Paste").toString()));
    ui->actionDuplicate->setShortcut(mgr.get("Duplicate"));
    ui->actionDuplicate->setToolTip(tr("Duplicate (%1)").arg(mgr.get("Duplicate").toString()));
    ui->actionSelectAll->setShortcut(mgr.get("SelectAll"));
    ui->actionSelectAll->setToolTip(tr("Select All (%1)").arg(mgr.get("SelectAll").toString()));
    ui->actionSearchAndReplace->setShortcut(mgr.get("SearchAndReplace"));
    ui->actionSearchAndReplace->setToolTip(tr("Search and Replace (%1)").arg(mgr.get("SearchAndReplace").toString()));
    ui->actionFindNext->setShortcut(mgr.get("FindNext"));
    ui->actionFindNext->setToolTip(tr("Find Next (%1)").arg(mgr.get("FindNext").toString()));
    ui->actionFindPrevious->setShortcut(mgr.get("FindPrevious"));
    ui->actionFindPrevious->setToolTip(tr("Find Previous (%1)").arg(mgr.get("FindPrevious").toString()));
    
    // Find Forms (Ctrl+F) - opens the search dialog
    ui->actionFindForms->setShortcut(mgr.get("Find"));
    ui->actionFindForms->setToolTip(tr("Find Forms (%1)").arg(mgr.get("Find").toString()));
    
    // ========================================================================
    // VIEW MENU SHORTCUTS
    // ========================================================================
    ui->actionObjectWindow->setShortcut(mgr.get("ObjectWindow"));
    ui->actionObjectWindow->setToolTip(tr("Object Window (%1)").arg(mgr.get("ObjectWindow").toString()));
    ui->action3DViewport->setShortcut(mgr.get("NifViewport"));
    ui->action3DViewport->setToolTip(tr("3D Viewport (%1)").arg(mgr.get("NifViewport").toString()));
    ui->actionScriptEditor->setShortcut(mgr.get("ScriptEditor"));
    ui->actionScriptEditor->setToolTip(tr("Script Editor (%1)").arg(mgr.get("ScriptEditor").toString()));
    ui->actionDialogueEditor->setShortcut(mgr.get("DialogueEditor"));
    ui->actionDialogueEditor->setToolTip(tr("Dialogue Editor (%1)").arg(mgr.get("DialogueEditor").toString()));
    ui->actionDialogueTree->setShortcut(mgr.get("DialogueTree"));
    ui->actionQuestGraph->setShortcut(mgr.get("QuestGraph"));
    ui->actionQuestGraph->setToolTip(tr("Quest Graph (%1)").arg(mgr.get("QuestGraph").toString()));
    ui->actionAIPackages->setShortcut(mgr.get("AIPackages"));
    ui->actionAIPackages->setToolTip(tr("AI Packages (%1)").arg(mgr.get("AIPackages").toString()));
    ui->actionWeatherLight->setShortcut(mgr.get("WeatherLight"));
    ui->actionWeatherLight->setToolTip(tr("Weather and Lighting (%1)").arg(mgr.get("WeatherLight").toString()));
    ui->actionNavmesh->setShortcut(mgr.get("Navmesh"));
    ui->actionNavmesh->setToolTip(tr("Navmesh Editor (%1)").arg(mgr.get("Navmesh").toString()));
    ui->actionWater->setShortcut(mgr.get("WaterEditor"));
    ui->actionWater->setToolTip(tr("Water Editor (%1)").arg(mgr.get("WaterEditor").toString()));
    ui->actionCellTransitions->setShortcut(mgr.get("CellTransitions"));
    ui->actionCellTransitions->setToolTip(tr("Cell Transitions (%1)").arg(mgr.get("CellTransitions").toString()));
    ui->actionMaterialEditor->setShortcut(mgr.get("MaterialEditor"));
    ui->actionMaterialEditor->setToolTip(tr("Material Editor (%1)").arg(mgr.get("MaterialEditor").toString()));
    ui->actionPapyrusDebugger->setShortcut(mgr.get("PapyrusDebugger"));
    ui->actionPapyrusDebugger->setToolTip(tr("Papyrus Debugger (%1)").arg(mgr.get("PapyrusDebugger").toString()));
    ui->actionFormIdEditor->setShortcut(mgr.get("FormIdEditor"));
    ui->actionFormIdEditor->setToolTip(tr("Form ID Editor (%1)").arg(mgr.get("FormIdEditor").toString()));
    
    // ========================================================================
    // DISABLED ACTIONS (kept disabled; tooltips explain why)
    // ========================================================================
    ui->actionPreviewWindow->setToolTip(tr("Toggle the 3D Preview Window (Dialog 315)"));
    ui->actionLighting->setToolTip(tr("Lighting editor (not available)"));
    ui->actionNpcEditor->setToolTip(tr("Create a new NPC record and open its editor"));
    ui->actionRaceEditor->setToolTip(tr("Create a new race record and open its editor"));
    ui->actionClassEditor->setToolTip(tr("Create a new class record and open its editor"));
    ui->actionFactionEditor->setToolTip(tr("Create a new faction record and open its editor"));
    ui->actionSaveLayout->setToolTip(tr("Save the current window layout to a file"));
    ui->actionLoadLayout->setToolTip(tr("Load a saved window layout from a file"));
    
    // Refresh (Shift+F5)
    ui->actionRefreshViewport->setShortcut(mgr.get("Refresh"));
    ui->actionRefreshViewport->setToolTip(tr("Refresh Viewport (%1)").arg(mgr.get("Refresh").toString()));

    // Gameplay Menu (Test Play F5) & Project Actions
    ui->actionNewStarterGameProject->setToolTip(
        tr("Create a standalone starter game project with project.json manifest, .esm plugin, and procedural .nif assets"));
    ui->actionBuildGameExecutable->setToolTip(
        tr("Package the active plugin and assets into a standalone executable (.exe) verified by GameOwnershipGuard"));
    ui->actionTestPlay->setShortcut(mgr.get("TestPlay"));
    ui->actionTestPlay->setToolTip(
        tr("Launch or restart Test Play with latest changes (%1) — spawns in the active cell or project start cell")
            .arg(mgr.get("TestPlay").toString()));
    
    // ========================================================================
    // WORLD MENU SHORTCUTS
    // ========================================================================
    ui->actionWorldspaces->setShortcut(mgr.get("Worldspaces"));
    ui->actionWorldspaces->setToolTip(tr("Worldspaces (%1)").arg(mgr.get("Worldspaces").toString()));
    ui->actionCells->setShortcut(mgr.get("Cells"));
    ui->actionCells->setToolTip(tr("Cells (%1)").arg(mgr.get("Cells").toString()));
    ui->actionLandscapeEditing->setShortcut(mgr.get("LandscapeEditing"));
    ui->actionLandscapeEditing->setToolTip(tr("Landscape Editing (%1)").arg(mgr.get("LandscapeEditing").toString()));
    ui->actionObjectPalette->setShortcut(mgr.get("ObjectPalette"));
    
    // ========================================================================
    // PLUGINS MENU SHORTCUTS
    // ========================================================================
    ui->actionLoadOrder->setShortcut(mgr.get("LoadOrder"));
    ui->actionLoadOrder->setToolTip(tr("Load Order (%1)").arg(mgr.get("LoadOrder").toString()));
    ui->actionMasterFiles->setShortcut(mgr.get("MasterFiles"));
    ui->actionConflictDetection->setShortcut(mgr.get("ConflictDetection"));
    ui->actionConflictDetection->setToolTip(tr("Conflict Detection (%1)").arg(mgr.get("ConflictDetection").toString()));
    ui->actionConflictResolution->setShortcut(mgr.get("ConflictResolution"));
    ui->actionConflictResolution->setToolTip(tr("Conflict Resolution (%1)").arg(mgr.get("ConflictResolution").toString()));
    ui->actionPluginMerge->setShortcut(mgr.get("PluginMerge"));
    ui->actionPluginMerge->setToolTip(tr("Plugin Merge (%1)").arg(mgr.get("PluginMerge").toString()));
    ui->actionLoadOrderOptimizer->setShortcut(mgr.get("LoadOrderOptimizer"));
    ui->actionBashedPatch->setShortcut(mgr.get("BashedPatch"));
    ui->actionBashedPatch->setToolTip(tr("Bashed Patch (%1)").arg(mgr.get("BashedPatch").toString()));
    ui->actionExternalTools->setShortcut(mgr.get("ExternalTools"));
    
    // ========================================================================
    // UTILITY SHORTCUTS
    // ========================================================================
    ui->actionPreferences->setShortcut(mgr.get("Preferences"));
    ui->actionPreferences->setToolTip(tr("Preferences (%1)").arg(mgr.get("Preferences").toString()));
    ui->actionValidate->setShortcut(mgr.get("Validate"));
    ui->actionValidate->setToolTip(tr("Validate Plugin (%1)").arg(mgr.get("Validate").toString()));
    ui->actionAbout->setShortcut(mgr.get("About"));
    
    // ========================================================================
    // NAVIGATION SHORTCUTS (Object Window)
    // ========================================================================
    ui->actionNextRecord->setShortcut(mgr.get("NextRecord"));
    ui->actionPreviousRecord->setShortcut(mgr.get("PreviousRecord"));
    ui->actionFirstRecord->setShortcut(mgr.get("FirstRecord"));
    ui->actionLastRecord->setShortcut(mgr.get("LastRecord"));
    ui->actionExpandAll->setShortcut(mgr.get("ExpandAll"));
    ui->actionCollapseAll->setShortcut(mgr.get("CollapseAll"));
    
    // ========================================================================
    // RENDER WINDOW SHORTCUTS (Ctrl+G, Ctrl+B, Ctrl+Shift+Z)
    // ========================================================================
    auto* gridShortcut = new QShortcut(mgr.get("ToggleGrid"), this);
    connect(gridShortcut, &QShortcut::activated, this, [this]() {
        ui->actionToggleGrid->toggle();
    });
    mDynamicShortcuts.append(gridShortcut);

    auto* boundsShortcut = new QShortcut(mgr.get("ToggleBoundingBoxes"), this);
    connect(boundsShortcut, &QShortcut::activated, this, [this]() {
        ui->actionToggleBounds->toggle();
    });
    mDynamicShortcuts.append(boundsShortcut);

    auto* wireframeShortcut = new QShortcut(mgr.get("ToggleWireframe"), this);
    connect(wireframeShortcut, &QShortcut::activated, this, [this]() {
        ui->actionToggleWireframe->toggle();
    });
    mDynamicShortcuts.append(wireframeShortcut);

    // Customize Toolbar
    auto* customizeToolbarAction = new QAction(tr("Customize Toolbar..."), this);
    connect(customizeToolbarAction, &QAction::triggered, this, [this]() {
        ToolbarCustomizationDialog dlg(ui->mainToolBar, this);
        dlg.exec();
    });
    ui->menuView->addAction(customizeToolbarAction);
    mDynamicActions.append(customizeToolbarAction);

    // Restore saved toolbar state
    ToolbarCustomizationDialog::restoreToolbarConfig(ui->mainToolBar);
    updatePieActionState();
    
    LOG_INFO("Keyboard shortcuts configured");
}



void MainWindow::updateUndoRedoActions()
{
    if (!mUndoStack)
    {
        return;
    }

    mUndoAction->setEnabled(mUndoStack->canUndo());
    mRedoAction->setEnabled(mUndoStack->canRedo());
    updateWindowTitle();
}

void MainWindow::updateStatus(const QString& message)
{
    statusBar()->showMessage(message);
}

void MainWindow::on_actionPreferences_triggered()
{
    PreferencesDialog dialog(this);
    dialog.exec();
}

void MainWindow::on_actionValidate_triggered()
{
    runValidation();
}

void MainWindow::on_actionSearchAndReplace_triggered()
{
    if (mData)
    {
        SearchDialog dialog(mData, this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Search",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionAbout_triggered()
{
    const QString ver = QCoreApplication::applicationVersion().isEmpty()
        ? QStringLiteral(OPENCK_VERSION)
        : QCoreApplication::applicationVersion();
    QMessageBox::about(this, "About OpenCK",
        QStringLiteral("<h2>OpenCK %1</h2>"
                       "<p>An open-source Creation Kit replacement built with Qt 6 and C++.</p>"
                       "<p>Supports ESM/ESP/ESL plugins and NIF/BA2/BSA assets for Morrowind, "
                       "Oblivion, Skyrim (LE/SE/AE), Fallout 3/NV/4, and Starfield.</p>")
            .arg(ver.toHtmlEscaped()));
}

void MainWindow::on_actionObjectWindow_triggered()
{
    if (objectWindowDock)
    {
        objectWindowDock->setVisible(!objectWindowDock->isVisible());
    }
}

void MainWindow::on_actionUndo_triggered()
{
    if (mUndoStack && mUndoStack->canUndo())
    {
        mUndoStack->undo();
        updateUndoRedoActions();
    }
}

void MainWindow::on_actionRedo_triggered()
{
    if (mUndoStack && mUndoStack->canRedo())
    {
        mUndoStack->redo();
        updateUndoRedoActions();
    }
}

void MainWindow::on_actionExit_triggered()
{
    // Close rather than quit(): the close path saves the UI state and lets the
    // OpenGL-backed docks tear down while the window is still valid. The
    // application exits when the last window closes.
    close();
}

void MainWindow::on_actionSaveLayout_triggered()
{
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Layout"), "", tr("OpenCK Layout (*.layout);;All Files (*)"));
    if (path.isEmpty()) {
        return;
    }

    QSettings settings(path, QSettings::IniFormat);
    settings.setValue("mainWindow/geometry", saveGeometry());
    WindowLayout::saveLayout(this, settings);
    settings.sync();

    LOG_INFO(QString("Window layout saved to %1").arg(path));
}

void MainWindow::on_actionLoadLayout_triggered()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Load Layout"), "", tr("OpenCK Layout (*.layout);;All Files (*)"));
    if (path.isEmpty()) {
        return;
    }

    QSettings settings(path, QSettings::IniFormat);
    if (settings.contains("mainWindow/geometry")) {
        restoreGeometry(settings.value("mainWindow/geometry").toByteArray());
    }
    WindowLayout::restoreLayout(this, settings);

    LOG_INFO(QString("Window layout loaded from %1").arg(path));
}

void MainWindow::on_actionLoadOrder_triggered()
{
    LOG_DEBUG("Load Order dialog triggered");
    if (mData)
    {
        QStringList currentOrder;
        const auto& metaData = mData->getMetaData().getRecords();
        for (const auto& rec : metaData)
        {
            currentOrder << rec.get().editorId;
        }
        LOG_INFO(QString("Loaded %1 plugins for load order").arg(currentOrder.size()));
        
        LoadOrderDialog dialog(currentOrder, this);
        if (dialog.exec() == QDialog::Accepted)
        {
            LOG_INFO("Load order updated");
        }
    }
    else
    {
        QMessageBox::information(this, "Load Order",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionMasterFiles_triggered()
{
    if (mData)
    {
        MastersListDialog dialog(mData, this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Master Files",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionConflictDetection_triggered()
{
    if (mData)
    {
        ConflictDialog dialog(mData, this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Conflict Detection",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionConflictResolution_triggered()
{
    if (mData)
    {
        ConflictResolutionDialog dialog(mData, this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Conflict Resolution",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionDialogueTree_triggered()
{
    if (mData)
    {
        DialogueTreeEditor editor(mData, [this] { return saveActiveDocument(); }, this);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "Dialogue Tree",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionQuestGraph_triggered()
{
    if (mData)
    {
        QuestGraphEditor editor(mData, this);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "Quest Graph",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionAIPackages_triggered()
{
    if (mData)
    {
        AIPackageEditor editor(mData, [this] { return saveActiveDocument(); }, this);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "AI Packages",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionWeatherLight_triggered()
{
    if (mData)
    {
        WeatherLightEditor editor(mData, [this] { return saveActiveDocument(); }, this);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "Lighting & Weather",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionNavmesh_triggered()
{
    if (mData)
    {
        NavmeshEditor editor(mData, this, nifViewportWidget);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "Navmesh Editor",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionWater_triggered()
{
    if (mData)
    {
        WaterEditor editor(mData, [this] { return saveActiveDocument(); }, this);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "Water Editor",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionCellTransitions_triggered()
{
    if (mData)
    {
        CellTransitionsEditor editor(mData, this);
        editor.exec();
    }
    else
    {
        QMessageBox::information(this, "Cell Transitions",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionMaterialEditor_triggered()
{
    if (!mData) return;

    auto& matCollection = mData->getMaterialCollection();
    
    if (matCollection.size() == 0) {
        QMessageBox::information(this, "No Materials",
            "No material records found. Create a material first.");
        return;
    }
    
    MaterialRecord* mat = &matCollection.getRecord(0).get();
    MaterialRecord originalState = *mat;
    MaterialEditor editor(mData, mat, this);
    if (editor.exec() == QDialog::Accepted) {
        auto& coll = mData->getMaterialCollection();
        int idx = coll.searchId(mat->editorId);
        if (idx >= 0 && mData->getUndoStack()) {
            EditRecordCommand<MaterialRecord>* cmd = new EditRecordCommand<MaterialRecord>(&coll, idx, originalState, *mat,
                "Edit material: " + mat->editorId);
            if (cmd->hasChanged()) {
                mData->getUndoStack()->push(cmd);
            } else {
                delete cmd;
            }
        }
    }
}

void MainWindow::on_actionPapyrusDebugger_triggered()
{
    PapyrusDebugger debugger(mData, this);
    debugger.exec();
}

void MainWindow::openNifViewport()
{
    LOG_DEBUG("3D Viewport toggle");
    
    if (!nifViewportWidget)
    {
        ensureViewport();
        LOG_INFO("3D Viewport created as central widget");
    }
    else
    {
        nifViewportWidget->setVisible(!nifViewportWidget->isVisible());
    }
}

void MainWindow::on_actionScriptEditor_triggered()
{
    LOG_DEBUG("Script Editor toggle");
    
    if (!scriptEditorWidget)
    {
        scriptEditorWidget = new ScriptEditorWidget(this);
        auto* dockWidget = new ads::CDockWidget("Script Editor");
        dockWidget->setWidget(scriptEditorWidget);
        mDockManager->addDockWidget(ads::RightDockWidgetArea, dockWidget);
        LOG_INFO("Script Editor dock created");
    }
    else
    {
        auto* dock = mDockManager->findDockWidget("Script Editor");
        if (dock)
        {
            dock->toggleView(dock->isClosed());
        }
    }
}

void MainWindow::on_actionDialogueEditor_triggered()
{
    LOG_DEBUG("Dialogue Editor toggle");
    
    if (!dialogueEditorWidget)
    {
        dialogueEditorWidget = new DialogueEditorWidget(mData, this);
        auto* dockWidget = new ads::CDockWidget("Dialogue Editor");
        dockWidget->setWidget(dialogueEditorWidget);
        mDockManager->addDockWidget(ads::RightDockWidgetArea, dockWidget);
        LOG_INFO("Dialogue Editor dock created");
    }
    else
    {
        auto* dock = mDockManager->findDockWidget("Dialogue Editor");
        if (dock)
        {
            dock->toggleView(dock->isClosed());
        }
    }
}

void MainWindow::on_actionData_triggered()
{
    emit actionData_triggered();
}

void MainWindow::on_actionOpenButton_triggered()
{
    emit actionData_triggered();
}

void MainWindow::on_actionNewPlugin_triggered()
{
    emit actionNewPlugin_triggered();
}

void MainWindow::on_actionNewStarterGameProject_triggered()
{
    NewGameTemplateDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const GameTemplateResult& res = dialog.result();
    if (!res.ok || res.pluginPath.isEmpty())
        return;

    const GameTemplateConfig cfg = dialog.config();
    const GameId gameId = gameIdFromFormat(cfg.schemaFormat);

    const QFileInfo fi(res.pluginPath);
    const QString dataDir = fi.absolutePath();
    const QString programDir = QFileInfo(dataDir).dir().absolutePath();
    const QString projectDir = (QFileInfo(dataDir).fileName().compare(QLatin1String("Data"), Qt::CaseInsensitive) == 0)
        ? programDir
        : dataDir;
    const QString manifestPath = GameProject::defaultManifestPath(projectDir);

    GameProject proj;
    if (QFileInfo::exists(manifestPath))
    {
        GameProject::loadFromFile(manifestPath, &proj);
    }
    else
    {
        proj.title = cfg.gameTitle;
        proj.slug = GameExporter::slugify(cfg.gameTitle);
        proj.author = cfg.author;
        proj.version = QStringLiteral("1.0.0");
        proj.schemaFormat = cfg.schemaFormat;
        proj.schemaName = GameFormat::gameName(cfg.schemaFormat);
        proj.genre = cfg.genre.trimmed().isEmpty() ? genreFromTemplateKind(cfg.kind) : cfg.genre.trimmed();
        proj.workspaceDataDir = dataDir;
        proj.pluginFileName = fi.fileName();
        proj.startCell = res.startCellEditorId;

        QString manifestErr;
        if (!proj.saveToFile(manifestPath, &manifestErr))
        {
            LOG_WARNING(QString("Failed to save project manifest '%1': %2").arg(manifestPath, manifestErr));
        }
    }

    mActiveProject = proj;
    mHasActiveProject = true;
    mActiveProjectPath = manifestPath;

    RecentProjectsStore::Entry recent;
    recent.title = proj.title.isEmpty() ? fi.completeBaseName() : proj.title;
    recent.projectJsonPath = manifestPath;
    recent.schemaName = proj.schemaName.isEmpty() ? GameFormat::gameName(proj.schemaFormat) : proj.schemaName;
    recent.genre = proj.genre;
    RecentProjectsStore().recordOpened(recent);
    refreshRecentProjectsList();

    if (assetBrowserWidget)
        assetBrowserWidget->setProjectRoot(projectDir);

    mPendingStartCellEditorId = res.startCellEditorId;
    updatePieActionState();
    emit openStarterPluginRequested(QStringList{ fi.fileName() },
                                    res.pluginPath,
                                    false,
                                    gameId,
                                    dataDir,
                                    programDir);
    updateStatus(tr("Created starter game project: %1").arg(fi.fileName()));
}

void MainWindow::on_actionBuildGameExecutable_triggered()
{
    const QString dataDir = mData ? mData->getPaths().dataDir.absolutePath() : QString();
    const QString pluginPath = resolveCurrentPluginPath();
    const QString startCell = activeCellEditorId();

    GameExporterDialog dialog(pluginPath, dataDir, mData, startCell, this);
    dialog.exec();
}

void MainWindow::on_actionTestPlay_triggered()
{
    if (mPieController && mPieController->isRunning())
    {
        updateStatus(tr("Stopping Play-in-Editor..."));
        mPieController->stop();
        return;
    }
    if (!mData)
    {
        QMessageBox::information(this, tr("Play in Editor"),
            tr("No plugin is currently loaded.\n\n"
               "Open a plugin file via File > Data or create one via File > New Starter Game Project..."));
        return;
    }

    QString startCell = activeCellEditorId();
    if (startCell.isEmpty() && mHasActiveProject)
        startCell = mActiveProject.startCell.trimmed();
    if (startCell.isEmpty())
    {
        QMessageBox::information(this, tr("Play in Editor"),
            tr("No active cell is loaded.\n\nDouble-click a cell in Cell View before starting Play-in-Editor."));
        return;
    }

    QString dataDir = mData->getPaths().dataDir.absolutePath();
    if (dataDir.isEmpty())
        dataDir = QDir::tempPath();

    QString gameManifestPath;
    if (mHasActiveProject && !mActiveProjectPath.isEmpty()
        && QFileInfo(mActiveProjectPath).fileName().compare(QStringLiteral("game.json"), Qt::CaseInsensitive) == 0)
        gameManifestPath = mActiveProjectPath;

    const QVector3D editorPos = nifViewportWidget ? nifViewportWidget->cameraPosition()
                                                  : QVector3D(0.0f, 0.0f, 0.0f);
    const float yawRadians = nifViewportWidget ? nifViewportWidget->freeCameraYawRadians() : 0.0f;
    const float pitchRadians = nifViewportWidget ? nifViewportWidget->freeCameraPitchRadians() : 0.0f;

    ensurePieController();

    mHasPieExitPose = false;
    mLastPieExitPose = PieExitPose{};
    QString error;
    appendPieConsoleLine(tr("=== Play-in-Editor started (%1) ===").arg(startCell));
    updateStatus(tr("Starting Play-in-Editor..."));
    if (!mPieController->startFromDocument(gameManifestPath, mDocument, mData, resolveCurrentPluginPath(),
                                           dataDir, startCell, editorPos, yawRadians, pitchRadians, false,
                                           &error))
    {
        LOG_WARNING(QStringLiteral("PIE launch failed: %1").arg(error));
        appendPieConsoleLine(QStringLiteral("PIE launch failed: ") + error);
        updateStatus(tr("Play-in-Editor failed: %1").arg(error));
        QMessageBox::warning(this, tr("Play-in-Editor Failed"), error);
        updatePieActionState();
        return;
    }
    updatePieActionState();
}

PieController* MainWindow::ensurePieController()
{
    if (!mPieController)
    {
        mPieController = new PieController(this);
        connect(mPieController, &PieController::started, this, [this]() {
            updateStatus(tr("Play-in-Editor running"));
            updatePieActionState();
        });
        connect(mPieController, &PieController::outputLine, this, [this](const QString& line) {
            LOG_INFO(QStringLiteral("PIE: %1").arg(line));
            appendPieConsoleLine(line);
        });
        connect(mPieController, &PieController::errorOccurred, this, [this](const QString& message) {
            LOG_WARNING(QStringLiteral("PIE: %1").arg(message));
            appendPieConsoleLine(QStringLiteral("PIE error: ") + message);
            updateStatus(QStringLiteral("Play-in-Editor: ") + message);
        });
        connect(mPieController, &PieController::exitPoseReady, this, [this](const PieExitPose& pose) {
            mLastPieExitPose = pose;
            mHasPieExitPose = true;
            if (nifViewportWidget && mReturnCameraOnStopAction && mReturnCameraOnStopAction->isChecked())
            {
                const QVector3D cameraGameUnits = PieController::engineMetersToEditorGameUnits(
                    QVector3D(pose.x, pose.y, pose.z));
                nifViewportWidget->setFreeCameraPose(cameraGameUnits, pose.yaw, pose.pitch);
                updateStatus(tr("Play-in-Editor stopped at %1; camera returned").arg(pose.cell));
            }
        });
        connect(mPieController, &PieController::finished, this,
                [this](int exitCode, QProcess::ExitStatus status) {
            if (status == QProcess::CrashExit)
                updateStatus(tr("Play-in-Editor crashed (exit code %1)").arg(exitCode));
            else if (exitCode != 0)
                updateStatus(tr("Play-in-Editor exited with code %1").arg(exitCode));
            else
                updateStatus(tr("Play-in-Editor finished"));
            updatePieActionState();
        });
    }
    return mPieController;
}

void MainWindow::playMigratedOutput(const QString& pluginPath, const QString& dataDir)
{
    if (pluginPath.trimmed().isEmpty() || !QFileInfo::exists(pluginPath)) {
        QMessageBox::warning(this, tr("Play in Engine"),
                             tr("The migrated plugin '%1' does not exist.").arg(pluginPath));
        return;
    }
    PieController* pie = ensurePieController();
    PieLaunchRequest request;
    request.gamePath = QFileInfo(pluginPath).absoluteFilePath();
    request.dataDir = dataDir;
    request.headlessLoad = false;
    request.playInEditor = true;
    request.hasSpawn = false;
    request.includeAim = false;
    QString error;
    updateStatus(tr("Starting migrated plugin in openck_engine..."));
    if (!pie->start(request, &error)) {
        LOG_WARNING(QStringLiteral("Engine play launch failed: %1").arg(error));
        appendPieConsoleLine(QStringLiteral("Engine launch failed: ") + error);
        updateStatus(tr("Play in Engine failed: %1").arg(error));
        QMessageBox::warning(this, tr("Play in Engine Failed"), error);
        return;
    }
    updatePieActionState();
}

bool MainWindow::canStartPlayInEditor() const
{
    if (!mData)
        return false;
    if (!activeCellEditorId().trimmed().isEmpty())
        return true;
    return mHasActiveProject && !mActiveProject.startCell.trimmed().isEmpty();
}

void MainWindow::updatePieActionState()
{
    const bool running = (mPieController && mPieController->isRunning());
    if (mPieStopBtn)
        mPieStopBtn->setEnabled(running);
    if (!ui || !ui->actionTestPlay)
        return;
    const QString shortcut = ui->actionTestPlay->shortcut().toString(QKeySequence::NativeText);
    if (running)
    {
        ui->actionTestPlay->setText(tr("Stop"));
        ui->actionTestPlay->setIcon(style()->standardIcon(QStyle::SP_MediaStop));
        ui->actionTestPlay->setToolTip(shortcut.isEmpty() ? tr("Stop Play-in-Editor")
                                                          : tr("Stop Play-in-Editor (%1)").arg(shortcut));
        ui->actionTestPlay->setEnabled(true);
        return;
    }
    const bool canPlay = canStartPlayInEditor();
    ui->actionTestPlay->setText(tr("Play"));
    ui->actionTestPlay->setIcon(openck::IconHelper::icon(QStringLiteral("play")));
    if (canPlay)
        ui->actionTestPlay->setToolTip(shortcut.isEmpty() ? tr("Play in Editor")
                                                          : tr("Play in Editor (%1)").arg(shortcut));
    else
        ui->actionTestPlay->setToolTip(tr("Play in Editor (unavailable: open a plugin and select a cell)"));
    ui->actionTestPlay->setEnabled(canPlay);
}

void MainWindow::ensurePieConsoleDock()
{
    if (!mDockManager || mPieConsoleDock)
        return;
    auto* container = new QWidget(this);
    auto* vbox = new QVBoxLayout(container);
    vbox->setContentsMargins(4, 4, 4, 4);
    vbox->setSpacing(4);

    auto* bar = new QHBoxLayout();
    auto* titleLabel = new QLabel(tr("openck_engine Live Output"), container);
    titleLabel->setProperty("role", "muted");
    bar->addWidget(titleLabel);
    bar->addStretch(1);

    mPieStopBtn = new QPushButton(tr("Stop PIE"), container);
    mPieStopBtn->setObjectName(QStringLiteral("pieConsoleStopBtn"));
    mPieStopBtn->setEnabled(mPieController && mPieController->isRunning());
    connect(mPieStopBtn, &QPushButton::clicked, this, [this]() {
        if (mPieController && mPieController->isRunning())
        {
            appendPieConsoleLine(tr("--- Stopping Play-in-Editor gracefully... ---"));
            mPieController->stop();
        }
    });
    bar->addWidget(mPieStopBtn);

    auto* clearBtn = new QPushButton(tr("Clear"), container);
    clearBtn->setObjectName(QStringLiteral("pieConsoleClearBtn"));
    bar->addWidget(clearBtn);
    vbox->addLayout(bar);

    mPieConsole = new QPlainTextEdit(container);
    mPieConsole->setObjectName(QStringLiteral("pieConsoleOutput"));
    mPieConsole->setReadOnly(true);
    mPieConsole->setMaximumBlockCount(5000);
    mPieConsole->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    connect(clearBtn, &QPushButton::clicked, mPieConsole, &QPlainTextEdit::clear);
    vbox->addWidget(mPieConsole, 1);

    mPieConsoleDock = new ads::CDockWidget(tr("PIE Console"));
    mPieConsoleDock->setObjectName(QStringLiteral("pieConsoleDock"));
    mPieConsoleDock->setWidget(container);
    mDockManager->addDockWidget(ads::BottomDockWidgetArea, mPieConsoleDock);
}

void MainWindow::appendPieConsoleLine(const QString& line)
{
    if (!mDockManager)
        return;
    ensurePieConsoleDock();
    if (mPieConsoleDock)
        mPieConsoleDock->toggleView(true);
    if (mPieConsole)
        mPieConsole->appendPlainText(line);
}

void MainWindow::on_actionMigrateTes3To5_triggered()
{
    Tes3To5MigrateDialog dialog(this);
    connect(&dialog, &Tes3To5MigrateDialog::openOutputRequested, this,
            [this](const QString& pluginPath, const QString& dataDir) {
        const QFileInfo pluginInfo(pluginPath);
        const QString programDir = QFileInfo(dataDir).dir().absolutePath();
        emit openStarterPluginRequested(QStringList{ pluginInfo.fileName() },
                                        pluginInfo.absoluteFilePath(), false,
                                        Game_Skyrim, dataDir, programDir);
    });
    connect(&dialog, &Tes3To5MigrateDialog::playOutputRequested, this,
            [this](const QString& pluginPath, const QString& dataDir) {
        playMigratedOutput(pluginPath, dataDir);
    });
    dialog.exec();
}

QString MainWindow::activeCellEditorId() const
{
    if (!mData || mLoadedCellFormId == 0)
        return QString();

    if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        if (const auto* cells = mData->tes3CollectionFor(NAME('CELL')))
        {
            for (int i = 0; i < cells->size(); ++i)
            {
                if (cells->getFormId(i) == mLoadedCellFormId)
                    return cells->getRecord(i).get().editorId;
            }
        }
        return QString();
    }

    if (const CellRecord* cell = mData->cellByFormId(mLoadedCellFormId))
        return cell->editorId;
    return QString();
}

QString MainWindow::resolveCurrentPluginPath() const
{
    const QString dataDir = mData ? mData->getPaths().dataDir.absolutePath() : QString();
    if (mDocument && !mDocument->getSavePath().isEmpty())
    {
        const QString sp = mDocument->getSavePath();
        if (QFileInfo(sp).isRelative() && !dataDir.isEmpty())
            return QDir(dataDir).filePath(sp);
        return sp;
    }
    if (mData && !mData->getContentFiles().isEmpty())
    {
        const QString last = mData->getContentFiles().last();
        if (QFileInfo(last).isRelative() && !dataDir.isEmpty())
            return QDir(dataDir).filePath(last);
        return last;
    }
    return QString();
}

bool MainWindow::writeTestPlaySnapshot(Data* data, const QString& destPath) const
{
    if (!data || destPath.isEmpty())
        return false;

    QFile out(destPath);
    if (!out.open(QIODevice::WriteOnly))
        return false;

    ESMWriter writer;
    const Header& hdr = data->getReaderHeader();
    writer.setVersion(hdr.version > 0.0f ? hdr.version : 1.7f);
    if (!hdr.author.isEmpty())
        writer.setAuthor(hdr.author);
    if (!hdr.description.isEmpty())
        writer.setDescription(hdr.description);
    writer.setNextObjectId(hdr.nextObjectID);
    for (const MasterData& master : hdr.masters)
        writer.addMaster(master.name, master.size);

    for (const QString& contentFile : data->getContentFiles())
    {
        const QString base = QFileInfo(contentFile).fileName();
        if (GameOwnershipGuard::isReservedRetailMasterName(base))
        {
            bool alreadyListed = false;
            for (const MasterData& master : hdr.masters)
            {
                if (master.name.compare(base, Qt::CaseInsensitive) == 0)
                {
                    alreadyListed = true;
                    break;
                }
            }
            if (!alreadyListed)
                writer.addMaster(base, 0);
        }
    }

    if (data->currentGame() == GameFormat::Game::Morrowind)
    {
        writer.setTes3(true);
        writer.setTes3FileType(hdr.tes3FileType);
        writer.save(out);
        data->saveTes3Records(writer);
    }
    else
    {
        writer.save(out);
    }
    writer.close();
    return QFile::exists(destPath);
}

void MainWindow::on_actionSaveAs_triggered()
{
    emit actionSaveAs_triggered();
}

void MainWindow::on_actionClosePlugin_triggered()
{
    emit actionClosePlugin_triggered();
}

void MainWindow::on_actionSave_triggered()
{
    emit actionSave_triggered();
}

void MainWindow::on_actionSaveButton_triggered()
{
    emit actionSave_triggered();
}

void MainWindow::on_actionSettings_triggered()
{
    emit actionSettings_triggered();
}

void MainWindow::runValidation()
{
    if (!mData)
    {
        QMessageBox::information(this, "Validation", "No document loaded.");
        return;
    }

    Messages messages(Message::Default);

    QVector<Validator*> validators = {
        new NpcValidator(),
        new WeaponValidator(),
        new QuestValidator(),
        new CoverageValidator()
    };

    for (auto* validator : validators)
    {
        validator->validate(*mData, messages);
    }

    for (auto* validator : validators)
    {
        delete validator;
    }

    QString dataDir = mData->getPaths().dataDir.absolutePath();
    AssetValidator::ValidationReport assetReport = AssetValidator::validateAll(*mData, dataDir);
    for (const auto& issue : assetReport.issues)
    {
        Message::Level level = Message::Info;
        if (issue.severity == AssetValidator::ValidationIssue::Error)
            level = Message::Error;
        else if (issue.severity == AssetValidator::ValidationIssue::Warning)
            level = Message::Warning;

        messages.append(CkId(), QString("[%1] %2").arg(issue.category, issue.message), issue.recordId, level);
    }

    if (mWarningsWidget)
    {
        mWarningsWidget->setMessages(messages);
        mWarningsDock->toggleView(true);
        updateWarningsBadge(mWarningsWidget->count());
    }
    int count = 0;
    for (auto it = messages.begin(); it != messages.end(); ++it)
        ++count;
    updateStatus(QString("Validation complete: %1 message(s)").arg(count));
}

void MainWindow::openAssetValidation()
{
    if (!mData)
    {
        QMessageBox::information(this, "Asset Validation",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
        return;
    }

    QString dataDir = mData->getPaths().dataDir.absolutePath();
    AssetValidator::ValidationReport report = AssetValidator::validateAll(*mData, dataDir);

    ValidationReportDialog dialog(report, this);
    connect(&dialog, &ValidationReportDialog::navigateToRecord, this, [this](const QString& recordId) {
        if (objectWindowDock)
        {
            objectWindowDock->selectRecord(recordId);
        }
    });
    dialog.exec();
}
void MainWindow::openAssetDependencyScanner()
{
    if (!mData)
    {
        QMessageBox::information(this, "Asset Dependency Scanner",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
        return;
    }

    QString dataDir = mData->getPaths().dataDir.absolutePath();
    AssetDependencyScanner::ScanResult result = AssetDependencyScanner::scanAll(*mData, dataDir);

    if (result.missingAssets.isEmpty())
    {
        QMessageBox::information(this, "Asset Dependency Scanner",
            QString("Scan complete. All %1 asset paths found.").arg(result.totalPathsScanned));
        return;
    }

    // Build report dialog
    QDialog dialog(this);
    dialog.setWindowTitle("Asset Dependency Scanner Results");
    dialog.setMinimumSize(700, 500);

    auto* layout = new QVBoxLayout(&dialog);

    auto* summaryLabel = new QLabel(
        QString("Scanned %1 paths. %2 missing assets found.")
            .arg(result.totalPathsScanned).arg(result.totalMissing));
    layout->addWidget(summaryLabel);

    auto* table = new QTableWidget(result.missingAssets.size(), 5, &dialog);
    table->setHorizontalHeaderLabels({"Record", "Type", "Missing Path", "Asset Type", "Suggestions"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);

    for (int i = 0; i < result.missingAssets.size(); i++)
    {
        const auto& missing = result.missingAssets[i];
        table->setItem(i, 0, new QTableWidgetItem(missing.recordId));
        table->setItem(i, 1, new QTableWidgetItem(AssetDependencyScanner::typeName(missing.recordType)));
        table->setItem(i, 2, new QTableWidgetItem(missing.assetPath));
        table->setItem(i, 3, new QTableWidgetItem(missing.assetType));
        table->setItem(i, 4, new QTableWidgetItem(missing.suggestions.join(", ")));
    }
    table->resizeColumnsToContents();
    layout->addWidget(table);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttonBox);

    dialog.exec();
}

void MainWindow::on_actionFormIdEditor_triggered()
{
    LOG_DEBUG("FormID Editor triggered");
    
    if (!formIdEditorWidget)
    {
        formIdEditorWidget = new FormIdEditorWidget(mData, this);
        auto* dockWidget = new ads::CDockWidget("FormID Editor");
        dockWidget->setWidget(formIdEditorWidget);
        mDockManager->addDockWidget(ads::BottomDockWidgetArea, dockWidget);
        LOG_INFO("FormID Editor dock created");
    }
    else
    {
        auto* dock = mDockManager->findDockWidget("FormID Editor");
        if (dock)
        {
            dock->toggleView(dock->isClosed());
        }
    }
}

void MainWindow::openAssetBrowser()
{
    LOG_DEBUG("Asset Browser triggered");
    
    if (!assetBrowserWidget)
    {
        assetBrowserWidget = new AssetBrowserWidget(this);
        if (mHasActiveProject && !mActiveProjectPath.isEmpty()) {
            assetBrowserWidget->setProjectRoot(QFileInfo(mActiveProjectPath).absolutePath());
        } else if (mData && !mData->getPaths().dataDir.path().isEmpty()) {
            assetBrowserWidget->setDataDirectories({mData->getPaths().dataDir.absolutePath()});
        }
        auto* dockWidget = new ads::CDockWidget(tr("Asset Browser"));
        dockWidget->setWidget(assetBrowserWidget);
        mDockManager->addDockWidget(ads::BottomDockWidgetArea, dockWidget);
        LOG_INFO("Asset Browser dock created");
    }
    else
    {
        auto* dock = mDockManager->findDockWidget("Asset Browser");
        if (dock)
        {
            dock->toggleView(dock->isClosed());
        }
    }
}

void MainWindow::on_actionPluginMerge_triggered()
{
    LOG_DEBUG("Plugin Merge triggered");
    if (mData)
    {
        PluginMergeDialog dialog(this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Plugin Merge",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionLoadOrderOptimizer_triggered()
{
    LOG_DEBUG("Load Order Optimizer triggered");
    if (mData)
    {
        LoadOrderOptimizerDialog dialog(mData, this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Load Order Optimizer",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionExternalTools_triggered()
{
    LOG_DEBUG("External Tools triggered");
    ExternalToolsDialog dialog(this);
    dialog.exec();
}

void MainWindow::on_actionBnetLogin_triggered()
{
    bool emailOk = false;
    const QString email = QInputDialog::getText(this, tr("Bethesda.net Login"),
        tr("Email address:"), QLineEdit::Normal, QString(), &emailOk);
    if (!emailOk || email.isEmpty())
        return;

    bool passwordOk = false;
    const QString password = QInputDialog::getText(this, tr("Bethesda.net Login"),
        tr("Password:"), QLineEdit::Password, QString(), &passwordOk);
    if (!passwordOk || password.isEmpty())
        return;

    BnetClient::Credentials creds;
    creds.email = email;
    creds.password = password;

    QProgressDialog* progress = new QProgressDialog(tr("Logging in to Bethesda.net..."), QString(), 0, 0, this);
    progress->setWindowTitle(tr("Bethesda.net Login"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setValue(0);
    progress->show();

    struct LoginHolder {
        BnetClient::LoginResult result;
    };
    auto* holder = new LoginHolder();

    QThread* thread = QThread::create([creds, holder]() {
        BnetClient client;
        holder->result = client.login(creds);
    });

    connect(thread, &QThread::finished, this, [this, thread, progress, holder]() {
        BnetClient::LoginResult result = holder->result;
        delete holder;
        thread->deleteLater();
        progress->close();
        progress->deleteLater();

        if (result.ok)
        {
            mBnetToken = result.token;
            QSettings settings;
            settings.setValue(QStringLiteral("bnet/displayName"), result.displayName);
            QMessageBox::information(this, tr("Bethesda.net Login"),
                tr("Logged in as %1.").arg(result.displayName));
        }
        else
        {
            QMessageBox::warning(this, tr("Bethesda.net Login"),
                tr("Login failed: %1").arg(result.error));
        }
    });

    thread->start();
}

void MainWindow::on_actionBnetLogout_triggered()
{
    if (mBnetToken.isEmpty())
    {
        QMessageBox::information(this, tr("Bethesda.net Logout"),
            tr("You are not logged in."));
        return;
    }

    const QString token = mBnetToken;
    mBnetToken.clear();

    QThread* thread = QThread::create([token]() {
        BnetClient client;
        client.logout(token);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();

    QMessageBox::information(this, tr("Bethesda.net Logout"),
        tr("You have been logged out."));
}

void MainWindow::on_actionBnetUpload_triggered()
{
    if (mBnetToken.isEmpty())
    {
        QMessageBox::information(this, tr("Upload to Bethesda.net"),
            tr("Please log in first via Plugins > Bethesda.net Login."));
        return;
    }

    const QString pluginPath = QFileDialog::getOpenFileName(this,
        tr("Select Plugin to Upload"), QString(),
        tr("Plugin files (*.esm *.esp *.esl)"));
    if (pluginPath.isEmpty())
        return;

    QFile file(pluginPath);
    if (!file.open(QIODevice::ReadOnly))
    {
        QMessageBox::warning(this, tr("Upload to Bethesda.net"),
            tr("Could not read %1.").arg(pluginPath));
        return;
    }
    const QByteArray data = file.readAll();
    file.close();

    bool titleOk = false;
    const QString title = QInputDialog::getText(this, tr("Upload to Bethesda.net"),
        tr("Mod title:"), QLineEdit::Normal, QString(), &titleOk);
    if (!titleOk || title.trimmed().isEmpty())
        return;

    BnetClient::Upload upload;
    upload.title = title.trimmed();
    upload.pluginPath = QFileInfo(pluginPath).fileName();
    upload.fileData = data;

    QProgressDialog* progress = new QProgressDialog(
        tr("Uploading %1 to Bethesda.net...").arg(upload.pluginPath), QString(), 0, 0, this);
    progress->setWindowTitle(tr("Upload to Bethesda.net"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->setValue(0);
    progress->show();

    struct UploadHolder {
        BnetClient::UploadResult result;
    };
    auto* holder = new UploadHolder();

    QThread* thread = QThread::create([upload, holder]() {
        BnetClient client;
        holder->result = client.upload(upload);
    });

    connect(thread, &QThread::finished, this, [this, thread, progress, holder]() {
        BnetClient::UploadResult result = holder->result;
        delete holder;
        thread->deleteLater();
        progress->close();
        progress->deleteLater();

        if (result.ok)
        {
            QMessageBox::information(this, tr("Upload to Bethesda.net"),
                tr("Upload successful (mod %1, file %2).")
                    .arg(result.modId, result.fileId));
        }
        else
        {
            QMessageBox::warning(this, tr("Upload to Bethesda.net"),
                tr("Upload failed: %1").arg(result.error));
        }
    });

    thread->start();
}

void MainWindow::on_actionSoundEditor_triggered()
{
    SoundEditor dialog(this);
    dialog.exec();
}

void MainWindow::on_actionArchiveBrowser_triggered()
{
    LOG_DEBUG("Archive Browser triggered");
    const QString dataDir = mData
        ? mData->getPaths().dataDir.absolutePath() : QString();

    // A modeless top-level window rather than exec(), so it can sit on a second
    // monitor beside the collection window while the user works. Triggering the
    // action again raises the existing one instead of opening a second, matching
    // how QtFormDialogManager behaves.
    if (mArchiveBrowser) {
        mArchiveBrowser->raise();
        mArchiveBrowser->activateWindow();
        return;
    }

    mArchiveBrowser = new ArchiveBrowserDialog(dataDir, this);
    // The provider is a closure over `this`, not a captured Data*, so a plugin
    // closed while the browser is open cannot leave it holding a freed pointer.
    mArchiveBrowser->setPluginProvider([this]() -> Data* { return mData; });

    // The tool INI path and the auto-collect preference come from Preferences,
    // not from a hardcoded location, so a relocated install can be pointed at.
    QString toolIniPath;
    bool autoCollect = false;
    {
        QSettings conf(FilePaths::configFilePath(), QSettings::IniFormat);
        conf.beginGroup("Archive");
        toolIniPath = conf.value("ToolIniPath").toString();
        autoCollect = conf.value("AutoCollectOnOpen", false).toBool();
        conf.endGroup();
    }
    if (!toolIniPath.isEmpty())
        mArchiveBrowser->setToolIniPath(toolIniPath);

    mArchiveBrowser->setAttribute(Qt::WA_DeleteOnClose, false);
    connect(mArchiveBrowser, &QObject::destroyed, this, [this]() { mArchiveBrowser = nullptr; });
    mArchiveBrowser->show();
    mArchiveBrowser->raise();
    mArchiveBrowser->activateWindow();

    // Observed Creation Kit behaviour: with the preference on, opening the
    // archive browser also opens the collection window. This no-ops when no
    // plugin is open, because collection reads a plugin's references.
    if (autoCollect)
        mArchiveBrowser->launchCollectionDialog();
}

void MainWindow::on_actionAnimationEditor_triggered()
{
    AnimationEditor dialog(this);
    dialog.exec();
}

void MainWindow::on_actionParticleEffectsEditor_triggered()
{
    ParticleEffectsEditor dialog(this);
    connect(&dialog, &ParticleEffectsEditor::particleSystemUpdated, this, [this](const ParticleSystemData* data) {
        if (nifViewportWidget) {
            nifViewportWidget->updateParticleSystem(data);
        }
    });
    dialog.exec();
}

void MainWindow::openSpellWizard()
{
    if (!mData) {
        LOG_INFO("Spell Wizard: No data loaded");
        return;
    }

    SpellWizard wizard(mData, this);
    if (wizard.exec() == QWizard::Accepted) {
        SpellRecord result = wizard.result();

        // Add the new spell to the collection
        auto& collection = mData->getSpellCollection();
        collection.add(result);

        LOG_INFO(QString("Spell '%1' created via wizard").arg(result.editorId));
    }
}

void MainWindow::on_actionNewWorldspace_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, tr("New Worldspace"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("New Worldspace"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();

    auto* editorIdEdit = new QLineEdit(&dialog);
    editorIdEdit->setPlaceholderText(QStringLiteral("M25_NewWorld"));
    form->addRow(tr("Editor ID:"), editorIdEdit);

    auto* displayNameEdit = new QLineEdit(&dialog);
    displayNameEdit->setPlaceholderText(tr("Display Name"));
    form->addRow(tr("Display Name:"), displayNameEdit);

    auto* formatCombo = new QComboBox(&dialog);
    formatCombo->addItem(tr("TES5 / Skyrim SE (33x33 LAND, 4096-unit cells)"),
                         static_cast<int>(WorldspaceFormat::Tes5SkyrimSe));
    formatCombo->addItem(tr("TES3 / Morrowind (65x65 LAND, 8192-unit cells)"),
                         static_cast<int>(WorldspaceFormat::Tes3Morrowind));
    if (mData->currentGame() == GameFormat::Game::Morrowind)
        formatCombo->setCurrentIndex(1);
    form->addRow(tr("Target Format:"), formatCombo);

    auto* gridSpin = new QSpinBox(&dialog);
    gridSpin->setRange(1, 5);
    gridSpin->setValue(3);
    form->addRow(tr("Grid Size (N x N):"), gridSpin);

    auto* baseHeightSpin = new QDoubleSpinBox(&dialog);
    baseHeightSpin->setRange(-100000.0, 100000.0);
    baseHeightSpin->setDecimals(2);
    baseHeightSpin->setValue(0.0);
    baseHeightSpin->setSuffix(tr(" game units"));
    form->addRow(tr("Base Ground Height:"), baseHeightSpin);

    auto* waterHeightSpin = new QDoubleSpinBox(&dialog);
    waterHeightSpin->setRange(-100000.0, 100000.0);
    waterHeightSpin->setDecimals(2);
    waterHeightSpin->setValue(0.0);
    waterHeightSpin->setSuffix(tr(" game units"));
    form->addRow(tr("Water Height:"), waterHeightSpin);

    auto* ltexEdit = new QLineEdit(&dialog);
    ltexEdit->setPlaceholderText(tr("Optional LTEX Editor ID (TES3: numeric LTEX index)"));
    form->addRow(tr("Default Ground LTEX:"), ltexEdit);

    auto* profileCombo = new QComboBox(&dialog);
    profileCombo->addItem(tr("Flat"), static_cast<int>(StarterHeightProfile::Flat));
    profileCombo->addItem(tr("Gentle hills"), static_cast<int>(StarterHeightProfile::GentleHills));
    form->addRow(tr("Starter Height Profile:"), profileCombo);

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;

    NewWorldspaceOptions options;
    options.editorId = editorIdEdit->text().trimmed();
    options.displayName = displayNameEdit->text().trimmed();
    options.format = static_cast<WorldspaceFormat>(formatCombo->currentData().toInt());
    options.gridSize = gridSpin->value();
    options.baseGroundHeight = static_cast<float>(baseHeightSpin->value());
    options.waterHeight = static_cast<float>(waterHeightSpin->value());
    options.defaultGroundLtex = ltexEdit->text().trimmed();
    options.profile = static_cast<StarterHeightProfile>(profileCombo->currentData().toInt());

    NewWorldspaceResult result;
    if (!WorldspaceBuilder::createWorldspace(*mData, options, &result))
    {
        QMessageBox::warning(this, tr("New Worldspace"),
            result.error.isEmpty() ? tr("Failed to create the worldspace.") : result.error);
        return;
    }
    updateStatus(tr("Created worldspace '%1': %2 x %2 exterior cells with LAND terrain")
                     .arg(options.editorId).arg(options.gridSize));
    LOG_INFO(QString("Created worldspace %1 (%2x%2 cells, format %3)")
                 .arg(options.editorId).arg(options.gridSize)
                 .arg(options.format == WorldspaceFormat::Tes5SkyrimSe ? QStringLiteral("TES5")
                                                                       : QStringLiteral("TES3")));
}

void MainWindow::on_actionGenerateProceduralLandscape_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, tr("Generate Procedural Landscape"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Generate Procedural Landscape"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();

    auto* editorIdEdit = new QLineEdit(&dialog);
    editorIdEdit->setText(QStringLiteral("ProcWorld"));
    form->addRow(tr("Worldspace Editor ID:"), editorIdEdit);

    auto* displayNameEdit = new QLineEdit(&dialog);
    displayNameEdit->setPlaceholderText(tr("Display Name (optional)"));
    form->addRow(tr("Display Name:"), displayNameEdit);

    auto* formatCombo = new QComboBox(&dialog);
    formatCombo->addItem(tr("TES5 / Skyrim SE (33x33 LAND, 4096-unit cells)"),
                         static_cast<int>(WorldspaceFormat::Tes5SkyrimSe));
    formatCombo->addItem(tr("TES3 / Morrowind (65x65 LAND, 8192-unit cells)"),
                         static_cast<int>(WorldspaceFormat::Tes3Morrowind));
    if (mData->currentGame() == GameFormat::Game::Morrowind)
        formatCombo->setCurrentIndex(1);
    form->addRow(tr("Target Format:"), formatCombo);

    auto* biomeCombo = new QComboBox(&dialog);
    biomeCombo->addItem(tr("Temperate Valley (hills + meandering river)"),
                        static_cast<int>(ProceduralBiome::TemperateValley));
    biomeCombo->addItem(tr("Alpine Peaks (ridged mountains + snow + valley pass)"),
                        static_cast<int>(ProceduralBiome::AlpinePeaks));
    biomeCombo->addItem(tr("Desert / Ashland (dunes + terraced mesas + arroyo)"),
                        static_cast<int>(ProceduralBiome::DesertAshland));
    biomeCombo->addItem(tr("Coastal Island (beaches + interior hills + ocean drop)"),
                        static_cast<int>(ProceduralBiome::CoastalIsland));
    form->addRow(tr("Biome Preset:"), biomeCombo);

    auto* seedRow = new QHBoxLayout();
    auto* seedSpin = new QSpinBox(&dialog);
    seedSpin->setRange(1, 9999999);
    seedSpin->setValue(42);
    auto* randomBtn = new QPushButton(tr("Randomize"), &dialog);
    connect(randomBtn, &QPushButton::clicked, &dialog, [seedSpin]() {
        seedSpin->setValue(static_cast<int>(QRandomGenerator::global()->bounded(1, 9999999)));
    });
    seedRow->addWidget(seedSpin, 1);
    seedRow->addWidget(randomBtn);
    form->addRow(tr("Seed:"), seedRow);

    auto* gridSpin = new QSpinBox(&dialog);
    gridSpin->setRange(1, 5);
    gridSpin->setValue(3);
    form->addRow(tr("Grid Size (N x N):"), gridSpin);

    auto* baseHeightSpin = new QDoubleSpinBox(&dialog);
    baseHeightSpin->setRange(-20000.0, 20000.0);
    baseHeightSpin->setDecimals(1);
    baseHeightSpin->setValue(160.0);
    baseHeightSpin->setSuffix(tr(" u"));
    form->addRow(tr("Base Ground Height:"), baseHeightSpin);

    auto* waterHeightSpin = new QDoubleSpinBox(&dialog);
    waterHeightSpin->setRange(-20000.0, 20000.0);
    waterHeightSpin->setDecimals(1);
    waterHeightSpin->setValue(0.0);
    waterHeightSpin->setSuffix(tr(" u"));
    form->addRow(tr("Water Height:"), waterHeightSpin);

    auto* elevScaleSpin = new QDoubleSpinBox(&dialog);
    elevScaleSpin->setRange(0.25, 2.50);
    elevScaleSpin->setSingleStep(0.1);
    elevScaleSpin->setDecimals(2);
    elevScaleSpin->setValue(1.00);
    elevScaleSpin->setSuffix(tr("x"));
    form->addRow(tr("Elevation Scale:"), elevScaleSpin);

    auto* erosionSpin = new QSpinBox(&dialog);
    erosionSpin->setRange(0, 24);
    erosionSpin->setValue(6);
    form->addRow(tr("Erosion Passes:"), erosionSpin);

    auto* riverCheck = new QCheckBox(tr("Carve river channel / coastal island drop-off"), &dialog);
    riverCheck->setChecked(true);
    form->addRow(QString(), riverCheck);

    auto* roadCheck = new QCheckBox(tr("Pick POIs and flatten auto-road between clearings"), &dialog);
    roadCheck->setChecked(true);
    form->addRow(QString(), roadCheck);

    auto* navMeshCheck = new QCheckBox(tr("Bake instant walkable NavMesh after generation"), &dialog);
    navMeshCheck->setChecked(true);
    form->addRow(QString(), navMeshCheck);

    auto* groundLtexEdit = new QLineEdit(&dialog);
    groundLtexEdit->setPlaceholderText(tr("Optional base LTEX (Editor ID or TES3 index)"));
    form->addRow(tr("Base Ground LTEX:"), groundLtexEdit);

    auto* roadLtexEdit = new QLineEdit(&dialog);
    roadLtexEdit->setPlaceholderText(tr("Optional road LTEX"));
    form->addRow(tr("Road LTEX:"), roadLtexEdit);

    auto* cliffLtexEdit = new QLineEdit(&dialog);
    cliffLtexEdit->setPlaceholderText(tr("Optional steep-cliff LTEX"));
    form->addRow(tr("Cliff LTEX:"), cliffLtexEdit);

    auto* accentLtexEdit = new QLineEdit(&dialog);
    accentLtexEdit->setPlaceholderText(tr("Optional peak-snow / shore-sand LTEX"));
    form->addRow(tr("Accent LTEX:"), accentLtexEdit);

    auto* scatterPropsEdit = new QLineEdit(&dialog);
    scatterPropsEdit->setPlaceholderText(tr("Optional comma-separated base Editor IDs (rocks, trees, grass)"));
    form->addRow(tr("Scatter Props:"), scatterPropsEdit);

    auto* scatterCountSpin = new QSpinBox(&dialog);
    scatterCountSpin->setRange(0, 500);
    scatterCountSpin->setValue(36);
    form->addRow(tr("Scatter Count:"), scatterCountSpin);

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;

    ProceduralLandscapeOptions options;
    options.worldspaceEditorId = editorIdEdit->text().trimmed();
    options.displayName = displayNameEdit->text().trimmed();
    options.format = static_cast<WorldspaceFormat>(formatCombo->currentData().toInt());
    options.biome = static_cast<ProceduralBiome>(biomeCombo->currentData().toInt());
    options.seed = static_cast<quint64>(seedSpin->value());
    options.gridSize = gridSpin->value();
    options.baseGroundHeight = static_cast<float>(baseHeightSpin->value());
    options.waterHeight = static_cast<float>(waterHeightSpin->value());
    options.elevationScale = static_cast<float>(elevScaleSpin->value());
    options.erosionIterations = erosionSpin->value();
    options.carveRiverOrCoast = riverCheck->isChecked();
    options.generateRoad = roadCheck->isChecked();
    options.bakeNavMesh = navMeshCheck->isChecked();
    options.defaultGroundLtex = groundLtexEdit->text().trimmed();
    options.roadLtex = roadLtexEdit->text().trimmed();
    options.cliffLtex = cliffLtexEdit->text().trimmed();
    options.accentLtex = accentLtexEdit->text().trimmed();
    options.scatterCount = scatterCountSpin->value();
    options.scatterFoliage = options.scatterCount > 0;

    const QStringList propTokens = scatterPropsEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& token : propTokens)
    {
        const QString trimmed = token.trimmed();
        if (!trimmed.isEmpty())
            options.scatterProps.append(BaseObjectRef{0, trimmed});
    }

    ProceduralLandscapeResult result;
    if (!ProceduralLandscapeGenerator::generate(*mData, options, mData->getUndoStack(), &result))
    {
        QMessageBox::warning(this, tr("Generate Procedural Landscape"),
            result.error.isEmpty() ? tr("Failed to generate procedural landscape.") : result.error);
        return;
    }

    updateUndoRedoActions();
    if (!result.cellFormIds.isEmpty())
        loadCellIntoViewport(result.cellFormIds.first());

    const QString summary = tr("Generated %1 '%2' (%3 cells, seed %4, heights %5..%6 u, %7 POIs, %8 props, %9 NavMesh tris)")
                                .arg(ProceduralLandscapeGenerator::biomeName(options.biome))
                                .arg(options.worldspaceEditorId)
                                .arg(result.cellsModified)
                                .arg(options.seed)
                                .arg(result.minHeight, 0, 'f', 0)
                                .arg(result.maxHeight, 0, 'f', 0)
                                .arg(result.poiLocations.size())
                                .arg(result.scatteredPropCount)
                                .arg(result.navMeshTriangleCount);
    updateStatus(summary);
    LOG_INFO(summary);
}

void MainWindow::on_actionImportHeightmap_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, tr("Import Heightmap"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }
    const IdCollection<WorldspaceRecord>& worlds = mData->getWorldspaceCollection();
    if (worlds.size() == 0)
    {
        QMessageBox::information(this, tr("Import Heightmap"),
            tr("The active plugin has no TES5 worldspace to import into.\n\n"
               "Create one with World > New Worldspace... first."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Import Heightmap"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();

    auto* worldCombo = new QComboBox(&dialog);
    for (int i = 0; i < worlds.size(); ++i) {
        const WorldspaceRecord& ws = worlds.getRecord(i).get();
        if (!ws.editorId.isEmpty())
            worldCombo->addItem(ws.editorId, ws.editorId);
    }
    if (worldCombo->count() == 0)
    {
        QMessageBox::information(this, tr("Import Heightmap"),
            tr("No named worldspaces are available to import into."));
        return;
    }
    form->addRow(tr("Target Worldspace:"), worldCombo);

    auto* modeCombo = new QComboBox(&dialog);
    modeCombo->addItem(tr("Image (PNG / BMP / grayscale)"), false);
    modeCombo->addItem(tr("16-bit RAW little-endian"), true);
    form->addRow(tr("Source Format:"), modeCombo);

    auto* pathEdit = new QLineEdit(&dialog);
    auto* pathRow = new QHBoxLayout();
    pathRow->addWidget(pathEdit);
    auto* browseButton = new QPushButton(tr("Browse..."), &dialog);
    pathRow->addWidget(browseButton);
    form->addRow(tr("Heightmap File:"), pathRow);
    connect(browseButton, &QPushButton::clicked, &dialog, [&dialog, pathEdit]() {
        const QString file = QFileDialog::getOpenFileName(&dialog, tr("Select Heightmap"),
            QString(), tr("Heightmap Images (*.png *.bmp *.jpg *.jpeg *.tif *.tiff);;"
                          "16-bit RAW (*.raw *.r16 *.bin);;All Files (*)"));
        if (!file.isEmpty())
            pathEdit->setText(file);
    });

    auto* rawWidthSpin = new QSpinBox(&dialog);
    rawWidthSpin->setRange(2, 16384);
    rawWidthSpin->setValue(64);
    auto* rawHeightSpin = new QSpinBox(&dialog);
    rawHeightSpin->setRange(2, 16384);
    rawHeightSpin->setValue(64);
    form->addRow(tr("RAW Width:"), rawWidthSpin);
    form->addRow(tr("RAW Height:"), rawHeightSpin);

    auto* minHeightSpin = new QDoubleSpinBox(&dialog);
    minHeightSpin->setRange(-100000.0, 100000.0);
    minHeightSpin->setDecimals(2);
    minHeightSpin->setValue(0.0);
    minHeightSpin->setSuffix(tr(" game units"));
    auto* maxHeightSpin = new QDoubleSpinBox(&dialog);
    maxHeightSpin->setRange(-100000.0, 100000.0);
    maxHeightSpin->setDecimals(2);
    maxHeightSpin->setValue(512.0);
    maxHeightSpin->setSuffix(tr(" game units"));
    form->addRow(tr("Min Height:"), minHeightSpin);
    form->addRow(tr("Max Height:"), maxHeightSpin);

    auto updateRawState = [modeCombo, rawWidthSpin, rawHeightSpin]() {
        const bool raw = modeCombo->currentData().toBool();
        rawWidthSpin->setEnabled(raw);
        rawHeightSpin->setEnabled(raw);
    };
    connect(modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [updateRawState](int) { updateRawState(); });
    updateRawState();

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString filePath = pathEdit->text().trimmed();
    if (filePath.isEmpty())
    {
        QMessageBox::warning(this, tr("Import Heightmap"), tr("Select a heightmap file first."));
        return;
    }
    const QString worldId = worldCombo->currentData().toString();
    const bool raw16 = modeCombo->currentData().toBool();
    const float minH = static_cast<float>(minHeightSpin->value());
    const float maxH = static_cast<float>(maxHeightSpin->value());
    QString error;
    if (!WorldspaceBuilder::importHeightmapFile(*mData, worldId, filePath, raw16, rawWidthSpin->value(),
                                                rawHeightSpin->value(), minH, maxH,
                                                mData->getUndoStack(), &error))
    {
        QMessageBox::warning(this, tr("Import Heightmap"),
            error.isEmpty() ? tr("Heightmap import failed.") : error);
        return;
    }
    updateStatus(tr("Imported heightmap into '%1' (seam-stitched across shared LAND borders)").arg(worldId));
    LOG_INFO(QString("Imported heightmap %1 into worldspace %2").arg(filePath, worldId));
}

void MainWindow::on_actionLinkDoors_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, tr("Link Two Doors"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }

    struct DoorChoice
    {
        quint32 cellFormId = 0;
        QString cellLabel;
        QString doorLabel;
        DoorRef ref;
    };
    QVector<DoorChoice> choices;

    if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        IdCollection<Tes3Record>* cells = mData->tes3CollectionFor(NAME('CELL'));
        IdCollection<Tes3Record>* doors = mData->tes3CollectionFor(NAME('DOOR'));
        QSet<QString> doorIds;
        if (doors)
        {
            for (int i = 0; i < doors->size(); ++i)
                doorIds.insert(doors->getRecord(i).get().editorId.toLower());
        }
        if (cells)
        {
            for (int i = 0; i < cells->size(); ++i)
            {
                const Tes3Record& cell = cells->getRecord(i).get();
                const QVector<Tes3CellRef> refs = mData->tes3CellRefs(cell.formId);
                for (int r = 0; r < refs.size(); ++r)
                {
                    if (!doorIds.contains(refs[r].baseEditorId.toLower()))
                        continue;
                    DoorChoice choice;
                    choice.cellFormId = cell.formId;
                    choice.cellLabel = cell.editorId;
                    choice.doorLabel = QStringLiteral("%1 #%2").arg(refs[r].baseEditorId).arg(r + 1);
                    choice.ref.cellFormId = cell.formId;
                    choice.ref.refIndex = r;
                    choice.ref.refEditorId = refs[r].baseEditorId;
                    choices.append(choice);
                }
            }
        }
    }
    else
    {
        QSet<quint32> doorIds;
        const IdCollection<DoorRecord>& doors = mData->getDoorCollection();
        for (int i = 0; i < doors.size(); ++i)
            if (!doors.getRecord(i).isDeleted())
                doorIds.insert(doors.getRecord(i).get().formId);
        const IdCollection<RefrRecord>& refrs = mData->getRefrCollection();
        for (int i = 0; i < refrs.size(); ++i)
        {
            const RefrRecord& rec = refrs.getRecord(i).get();
            if (!doorIds.contains(rec.baseId))
                continue;
            const quint32 cellId = mData->parentCellOfRefr(rec.formId);
            if (cellId == 0)
                continue;
            const CellRecord* cell = mData->cellByFormId(cellId);
            DoorChoice choice;
            choice.cellFormId = cellId;
            choice.cellLabel = cell ? cell->editorId : QStringLiteral("0x%1").arg(cellId, 8, 16, QChar('0'));
            choice.doorLabel = rec.editorId.isEmpty()
                ? QStringLiteral("0x%1").arg(rec.formId, 8, 16, QChar('0'))
                : rec.editorId;
            choice.ref.cellFormId = cellId;
            choice.ref.refFormId = rec.formId;
            choice.ref.refEditorId = rec.editorId;
            choices.append(choice);
        }
    }
    if (choices.isEmpty())
    {
        QMessageBox::information(this, tr("Link Two Doors"),
            tr("No placed DOOR references were found in loaded cells.\n\n"
               "Place a DOOR reference in a cell first."));
        return;
    }

    QVector<QPair<quint32, QString>> cells;
    for (const DoorChoice& choice : choices)
    {
        bool seen = false;
        for (const auto& cell : cells)
        {
            if (cell.first == choice.cellFormId)
            {
                seen = true;
                break;
            }
        }
        if (!seen)
            cells.append({ choice.cellFormId, choice.cellLabel });
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Link Two Doors"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();

    auto* sourceCellCombo = new QComboBox(&dialog);
    auto* sourceDoorCombo = new QComboBox(&dialog);
    auto* targetCellCombo = new QComboBox(&dialog);
    auto* targetDoorCombo = new QComboBox(&dialog);
    for (int i = 0; i < cells.size(); ++i)
    {
        sourceCellCombo->addItem(cells[i].second, i);
        targetCellCombo->addItem(cells[i].second, i);
    }
    auto fillDoors = [&choices, &cells](QComboBox* cellCombo, QComboBox* doorCombo) {
        doorCombo->clear();
        const int cellIndex = cellCombo->currentData().toInt();
        if (cellIndex < 0 || cellIndex >= cells.size())
            return;
        const quint32 cellId = cells[cellIndex].first;
        for (int i = 0; i < choices.size(); ++i)
        {
            if (choices[i].cellFormId == cellId)
                doorCombo->addItem(choices[i].doorLabel, i);
        }
    };
    connect(sourceCellCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [sourceCellCombo, sourceDoorCombo, fillDoors](int) { fillDoors(sourceCellCombo, sourceDoorCombo); });
    connect(targetCellCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
            [targetCellCombo, targetDoorCombo, fillDoors](int) { fillDoors(targetCellCombo, targetDoorCombo); });
    sourceCellCombo->setCurrentIndex(0);
    targetCellCombo->setCurrentIndex(cells.size() > 1 ? cells.size() - 1 : 0);
    fillDoors(sourceCellCombo, sourceDoorCombo);
    fillDoors(targetCellCombo, targetDoorCombo);

    form->addRow(tr("Source Cell:"), sourceCellCombo);
    form->addRow(tr("Source Door:"), sourceDoorCombo);
    form->addRow(tr("Target Cell:"), targetCellCombo);
    form->addRow(tr("Target Door:"), targetDoorCombo);

    auto* offsetSpin = new QDoubleSpinBox(&dialog);
    offsetSpin->setRange(-10000.0, 10000.0);
    offsetSpin->setDecimals(2);
    offsetSpin->setValue(96.0);
    offsetSpin->setSuffix(tr(" game units"));
    form->addRow(tr("Arrival Offset:"), offsetSpin);

    auto* bidirectionalCheck = new QCheckBox(tr("Bi-directional (link both doors)"), &dialog);
    bidirectionalCheck->setChecked(true);
    form->addRow(tr("Direction:"), bidirectionalCheck);

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;
    const int srcIndex = sourceDoorCombo->currentData().toInt();
    const int dstIndex = targetDoorCombo->currentData().toInt();
    if (srcIndex < 0 || srcIndex >= choices.size() || dstIndex < 0 || dstIndex >= choices.size())
    {
        QMessageBox::warning(this, tr("Link Two Doors"), tr("Select a source and target door."));
        return;
    }
    DoorLinkOptions options;
    options.arrivalOffset = static_cast<float>(offsetSpin->value());
    options.bidirectional = bidirectionalCheck->isChecked();
    DoorLinkResult result;
    if (!linkDoorsBidirectional(*mData, choices[srcIndex].ref, choices[dstIndex].ref, options,
                                mData->getUndoStack(), &result))
    {
        QMessageBox::warning(this, tr("Link Two Doors"),
            result.error.isEmpty() ? tr("Failed to link the selected doors.") : result.error);
        return;
    }
    updateStatus(tr("Linked door '%1' to '%2'%3")
                     .arg(choices[srcIndex].doorLabel, choices[dstIndex].doorLabel,
                          options.bidirectional ? tr(" (bi-directional)") : tr(" (one-way)")));
    LOG_INFO(QString("Linked doors %1 -> %2 (bidirectional=%3, offset=%4)")
                 .arg(choices[srcIndex].doorLabel, choices[dstIndex].doorLabel)
                 .arg(options.bidirectional ? 1 : 0).arg(options.arrivalOffset));
}

void MainWindow::on_actionScatterProps_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, tr("Scatter Foliage / Props"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }
    QStringList worlds;
    if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        QSet<QString> prefixes;
        IdCollection<Tes3Record>* cells = mData->tes3CollectionFor(NAME('CELL'));
        if (cells)
        {
            for (int i = 0; i < cells->size(); ++i)
            {
                const QString id = cells->getRecord(i).get().editorId;
                const int pos = id.indexOf(QStringLiteral("_Cell_"), 0, Qt::CaseInsensitive);
                if (pos > 0)
                    prefixes.insert(id.left(pos));
            }
        }
        worlds = QStringList(prefixes.begin(), prefixes.end());
        worlds.sort(Qt::CaseInsensitive);
    }
    else
    {
        const IdCollection<WorldspaceRecord>& ws = mData->getWorldspaceCollection();
        for (int i = 0; i < ws.size(); ++i)
            if (!ws.getRecord(i).isDeleted() && !ws.getRecord(i).get().editorId.isEmpty())
                worlds.append(ws.getRecord(i).get().editorId);
    }
    if (worlds.isEmpty())
    {
        QMessageBox::information(this, tr("Scatter Foliage / Props"),
            tr("No worldspace with exterior cells is available.\n\n"
               "Create one with World > New Worldspace... first."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Scatter Foliage / Props"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();
    auto* worldCombo = new QComboBox(&dialog);
    worldCombo->addItems(worlds);
    form->addRow(tr("Worldspace:"), worldCombo);
    auto* propsEdit = new QLineEdit(&dialog);
    propsEdit->setPlaceholderText(tr("TREE/FLOR/STAT Editor IDs or 0xFormIDs, comma-separated"));
    form->addRow(tr("Props:"), propsEdit);

    auto* centerXSpin = new QDoubleSpinBox(&dialog);
    centerXSpin->setRange(-10000000.0, 10000000.0);
    centerXSpin->setDecimals(2);
    form->addRow(tr("Center X:"), centerXSpin);
    auto* centerYSpin = new QDoubleSpinBox(&dialog);
    centerYSpin->setRange(-10000000.0, 10000000.0);
    centerYSpin->setDecimals(2);
    form->addRow(tr("Center Y:"), centerYSpin);
    auto* radiusSpin = new QDoubleSpinBox(&dialog);
    radiusSpin->setRange(1.0, 1000000.0);
    radiusSpin->setDecimals(2);
    radiusSpin->setValue(512.0);
    form->addRow(tr("Radius:"), radiusSpin);
    auto* countSpin = new QSpinBox(&dialog);
    countSpin->setRange(1, 100000);
    countSpin->setValue(16);
    form->addRow(tr("Count:"), countSpin);
    auto* seedEdit = new QLineEdit(QStringLiteral("1"), &dialog);
    form->addRow(tr("Seed:"), seedEdit);
    auto* spacingSpin = new QDoubleSpinBox(&dialog);
    spacingSpin->setRange(0.0, 100000.0);
    spacingSpin->setDecimals(2);
    spacingSpin->setValue(64.0);
    form->addRow(tr("Min Spacing:"), spacingSpin);
    auto* minScaleSpin = new QDoubleSpinBox(&dialog);
    minScaleSpin->setRange(0.01, 100.0);
    minScaleSpin->setDecimals(3);
    minScaleSpin->setValue(0.85);
    form->addRow(tr("Min Scale:"), minScaleSpin);
    auto* maxScaleSpin = new QDoubleSpinBox(&dialog);
    maxScaleSpin->setRange(0.01, 100.0);
    maxScaleSpin->setDecimals(3);
    maxScaleSpin->setValue(1.15);
    form->addRow(tr("Max Scale:"), maxScaleSpin);

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QVector<BaseObjectRef> props;
    const QRegularExpression separators(QStringLiteral("[,;\\s]+"));
    const QStringList tokens = propsEdit->text().split(separators, Qt::SkipEmptyParts);
    for (const QString& token : tokens)
    {
        BaseObjectRef ref;
        if (token.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        {
            bool ok = false;
            const uint value = token.mid(2).toUInt(&ok, 16);
            if (ok && value != 0)
                ref.formId = value;
        }
        if (ref.formId == 0)
            ref.editorId = token;
        props.append(ref);
    }
    if (props.isEmpty())
    {
        QMessageBox::warning(this, tr("Scatter Foliage / Props"),
            tr("Enter at least one TREE/FLOR/STAT/object Editor ID or 0xFormID."));
        return;
    }
    bool seedOk = false;
    const quint64 seed = seedEdit->text().trimmed().toULongLong(&seedOk, 0);
    if (!seedOk)
    {
        QMessageBox::warning(this, tr("Scatter Foliage / Props"), tr("Seed must be an unsigned integer."));
        return;
    }
    ScatterPropsOptions options;
    options.count = countSpin->value();
    options.seed = seed;
    options.radius = static_cast<float>(radiusSpin->value());
    options.minSpacing = static_cast<float>(spacingSpin->value());
    options.minScale = static_cast<float>(minScaleSpin->value());
    options.maxScale = static_cast<float>(maxScaleSpin->value());
    const QString worldId = worldCombo->currentText();
    ScatterPropsResult result;
    if (!scatterProps(*mData, worldId, static_cast<float>(centerXSpin->value()),
                      static_cast<float>(centerYSpin->value()), props, options,
                      mData->getUndoStack(), &result))
    {
        QMessageBox::warning(this, tr("Scatter Foliage / Props"),
            result.error.isEmpty() ? tr("Failed to scatter props.") : result.error);
        return;
    }
    updateStatus(tr("Scattered %1 props in '%2' onto terrain heights").arg(result.placedCount).arg(worldId));
    LOG_INFO(QString("Scattered %1 props in worldspace %2 (seed=%3)")
                 .arg(result.placedCount).arg(worldId).arg(seed));
}

void MainWindow::on_actionPaintRoadPath_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, tr("Paint Road Path"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }
    QStringList worlds;
    if (mData->currentGame() == GameFormat::Game::Morrowind)
    {
        QSet<QString> prefixes;
        IdCollection<Tes3Record>* cells = mData->tes3CollectionFor(NAME('CELL'));
        if (cells)
        {
            for (int i = 0; i < cells->size(); ++i)
            {
                const QString id = cells->getRecord(i).get().editorId;
                const int pos = id.indexOf(QStringLiteral("_Cell_"), 0, Qt::CaseInsensitive);
                if (pos > 0)
                    prefixes.insert(id.left(pos));
            }
        }
        worlds = QStringList(prefixes.begin(), prefixes.end());
        worlds.sort(Qt::CaseInsensitive);
    }
    else
    {
        const IdCollection<WorldspaceRecord>& ws = mData->getWorldspaceCollection();
        for (int i = 0; i < ws.size(); ++i)
            if (!ws.getRecord(i).isDeleted() && !ws.getRecord(i).get().editorId.isEmpty())
                worlds.append(ws.getRecord(i).get().editorId);
    }
    if (worlds.isEmpty())
    {
        QMessageBox::information(this, tr("Paint Road Path"),
            tr("No worldspace with exterior cells is available.\n\n"
               "Create one with World > New Worldspace... first."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Paint Road Path"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();
    auto* worldCombo = new QComboBox(&dialog);
    worldCombo->addItems(worlds);
    form->addRow(tr("Worldspace:"), worldCombo);
    auto* pointsEdit = new QLineEdit(&dialog);
    pointsEdit->setPlaceholderText(tr("x,y; x,y; x,y"));
    form->addRow(tr("Control Points:"), pointsEdit);
    auto* roadWidthSpin = new QDoubleSpinBox(&dialog);
    roadWidthSpin->setRange(0.0, 100000.0);
    roadWidthSpin->setDecimals(2);
    roadWidthSpin->setValue(192.0);
    form->addRow(tr("Road Width:"), roadWidthSpin);
    auto* falloffSpin = new QDoubleSpinBox(&dialog);
    falloffSpin->setRange(0.0, 100000.0);
    falloffSpin->setDecimals(2);
    falloffSpin->setValue(128.0);
    form->addRow(tr("Falloff Width:"), falloffSpin);
    auto* flattenCheck = new QCheckBox(tr("Flatten terrain along road"), &dialog);
    flattenCheck->setChecked(true);
    form->addRow(tr("Terrain:"), flattenCheck);
    auto* ltexEdit = new QLineEdit(&dialog);
    ltexEdit->setPlaceholderText(tr("Optional LTEX Editor ID / FormID / TES3 index"));
    form->addRow(tr("Road LTEX:"), ltexEdit);

    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QVector<QPointF> points;
    const QRegularExpression pairSep(QStringLiteral("[;\\n]+"));
    const QRegularExpression coordSep(QStringLiteral("[,\\s]+"));
    const QStringList pairs = pointsEdit->text().split(pairSep, Qt::SkipEmptyParts);
    for (const QString& pair : pairs)
    {
        const QStringList coords = pair.split(coordSep, Qt::SkipEmptyParts);
        if (coords.size() < 2)
            continue;
        bool okX = false;
        bool okY = false;
        const double x = coords[0].toDouble(&okX);
        const double y = coords[1].toDouble(&okY);
        if (!okX || !okY || !std::isfinite(x) || !std::isfinite(y))
        {
            QMessageBox::warning(this, tr("Paint Road Path"),
                tr("Each control point must be 'x,y' with finite numbers."));
            return;
        }
        points.append(QPointF(x, y));
    }
    if (points.size() < 2)
    {
        QMessageBox::warning(this, tr("Paint Road Path"),
            tr("Enter at least two 'x,y' control points separated by semicolons."));
        return;
    }
    const QString worldId = worldCombo->currentText();
    RoadPaintResult result;
    if (!paintRoadPath(*mData, worldId, points,
                       static_cast<float>(roadWidthSpin->value()),
                       static_cast<float>(falloffSpin->value()),
                       flattenCheck->isChecked(), ltexEdit->text().trimmed(),
                       mData->getUndoStack(), &result))
    {
        QMessageBox::warning(this, tr("Paint Road Path"),
            result.error.isEmpty() ? tr("Failed to paint road path.") : result.error);
        return;
    }
    updateStatus(tr("Painted road path in '%1': %2 cells, %3 texture vertices/tiles")
                     .arg(worldId).arg(result.editedCellCount).arg(result.paintedTileCount));
    LOG_INFO(QString("Painted road path in %1: cells=%2 textureTiles=%3")
                 .arg(worldId).arg(result.editedCellCount).arg(result.paintedTileCount));
}

void MainWindow::on_actionBakeNavMesh_triggered()
{
    if (!mData || !nifViewportWidget)
    {
        QMessageBox::information(this, tr("NavMesh Overlay"),
            tr("No document is currently loaded.\n\nOpen or create a plugin first."));
        return;
    }
    if (mLoadedCellFormId == 0)
    {
        updateStatus(tr("NavMesh: no active cell loaded. Open a cell in Cell View first."));
        LOG_WARNING(QStringLiteral("NavMesh bake requested with no active cell"));
        return;
    }

    auto overlaySummary = [this]() {
        const double areaM2 = mNavMeshWalkableArea * 0.0001; // game unit (cm) -> m^2
        return tr("%1 triangles, %2 u² (%3 m²), %4 NPC spawn marker(s)")
            .arg(mNavMeshTriangleCount)
            .arg(mNavMeshWalkableArea, 0, 'f', 0)
            .arg(areaM2, 0, 'f', 1)
            .arg(mNavMeshNpcMarkerCount);
    };

    if (mNavMeshOverlayBaked && mNavMeshCellFormId == mLoadedCellFormId)
    {
        if (mNavMeshOverlayVisible)
        {
            mNavMeshOverlayVisible = false;
            nifViewportWidget->setNavmeshOverlayVisible(false);
            const QString msg = tr("NavMesh overlay hidden: %1").arg(overlaySummary());
            updateStatus(msg);
            LOG_INFO(msg);
            return;
        }
        mNavMeshOverlayVisible = true;
        nifViewportWidget->setNavmeshOverlayVisible(true);
        const QString msg = tr("NavMesh overlay shown: %1").arg(overlaySummary());
        updateStatus(msg);
        LOG_INFO(msg);
        return;
    }

    updateStatus(tr("Baking NavMesh for active cell..."));
    const CellNavMeshBakeResult result = bakeCellNavMesh(*mData, mLoadedCellFormId);
    if (!result.ok)
    {
        updateStatus(tr("NavMesh bake failed: %1").arg(result.error));
        LOG_WARNING(QString("NavMesh bake failed for cell 0x%1: %2")
                        .arg(mLoadedCellFormId, 8, 16, QChar('0')).arg(result.error));
        return;
    }

    nifViewportWidget->setNavmeshData(result.triangles);
    nifViewportWidget->setNpcSpawnMarkers(result.npcMarkers);
    mNavMeshOverlayBaked = true;
    mNavMeshCellFormId = mLoadedCellFormId;
    mNavMeshTriangleCount = result.triangleCount;
    mNavMeshWalkableArea = result.walkableArea;
    mNavMeshNpcMarkerCount = result.npcMarkers.size();
    mNavMeshOverlayVisible = !result.triangles.isEmpty();
    nifViewportWidget->setNavmeshOverlayVisible(mNavMeshOverlayVisible);

    QString msg = tr("NavMesh baked & overlay shown: %1").arg(overlaySummary());
    if (result.staticBudgetTruncated)
        msg += tr(" [static geometry capped]");
    updateStatus(msg);
    LOG_INFO(QString("NavMesh overlay baked for cell 0x%1: triangles=%2 area_units2=%3 npc_markers=%4%5")
                 .arg(mLoadedCellFormId, 8, 16, QChar('0'))
                 .arg(result.triangleCount)
                 .arg(result.walkableArea, 0, 'f', 0)
                 .arg(result.npcMarkers.size())
                 .arg(result.staticBudgetTruncated ? QStringLiteral(" static_capped=1") : QString()));
}

void MainWindow::on_actionWorldspaces_triggered()
{
    if (mData)
    {
        auto* dialog = new WorldspacesDialog(mData, this);
        connect(dialog, &WorldspacesDialog::worldspaceSelected, this, [this](const QString& wsId) {
            if (mCellViewPanel)
            {
                mCellViewPanel->setCurrentWorldspace(wsId);
                if (mCellViewDock)
                {
                    mCellViewDock->toggleView(true);
                    mCellViewDock->setAsCurrentTab();
                }
            }
        });
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
    }
    else
    {
        QMessageBox::information(
            this,
            tr("Worldspaces"),
            tr("No document is currently loaded.\n\n"
               "Open a plugin file first via File > Data, then you can view and edit worldspaces.")
        );
    }
}


void MainWindow::on_actionCells_triggered()
{
    if (!mData)
    {
        LOG_INFO("Cells: No data loaded");
        return;
    }

    if (!mCellViewPanel)
    {
        mCellViewPanel = new CellViewPanel(mData, this);
        mCellViewDock = new ads::CDockWidget(QStringLiteral("Cell View"));
        mCellViewDock->setWidget(mCellViewPanel);
        ads::CDockAreaWidget* cellArea =
            mDockManager->addDockWidget(ads::BottomDockWidgetArea, mCellViewDock);
        if (cellArea)
        {
            const int totalH = qMax(height(), 800);
            const int bottomH = qBound(240, totalH / 3, 320);
            mDockManager->setSplitterSizes(cellArea, { qMax(450, totalH - bottomH), bottomH });
        }
    }
    else
    {
        mCellViewDock->toggleView(mCellViewDock->isClosed());
    }
}

void MainWindow::on_actionLandscapeEditing_triggered()
{
    if (landscapeEditor)
    {
        if (objectWindowDock)
        {
            if (CellRecord* cell = objectWindowDock->getSelectedCell())
            {
                landscapeEditor->loadCell(cell);
            }
        }
        landscapeDock->toggleView(true);
        landscapeEditor->raise();
        landscapeEditor->activateWindow();
    }
}

void MainWindow::on_actionObjectPalette_triggered()
{
    if (objectPalette)
    {
        if (objectWindowDock)
        {
            if (CellRecord* cell = objectWindowDock->getSelectedCell())
            {
                objectPalette->loadCell(cell);
            }
        }
        objectPalette->show();
        objectPalette->raise();
        objectPalette->activateWindow();
    }
}

void MainWindow::on_actionModManager_triggered()
{
    LOG_DEBUG("Mod Manager dialog triggered");
    ModManagerDialog dialog(this);
    dialog.exec();
}

void MainWindow::on_actionBashedPatch_triggered()
{
    LOG_DEBUG("Bashed Patch triggered");
    if (mData)
    {
        BashedPatchDialog dialog(mData, this);
        dialog.exec();
    }
    else
    {
        QMessageBox::information(this, "Bashed Patch",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
    }
}

void MainWindow::on_actionCopy_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Copy", "No document loaded.");
        return;
    }

    QModelIndex index = objectWindowDock ? objectWindowDock->currentIndex() : QModelIndex();
    if (!index.isValid())
    {
        QMessageBox::information(this, "Copy", "No record selected.");
        return;
    }

    objectWindowDock->copyRecord();
}

void MainWindow::on_actionCut_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Cut", "No document loaded.");
        return;
    }

    QModelIndex index = objectWindowDock ? objectWindowDock->currentIndex() : QModelIndex();
    if (!index.isValid())
    {
        QMessageBox::information(this, "Cut", "No record selected.");
        return;
    }

    objectWindowDock->cutRecord();
}

void MainWindow::on_actionPaste_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Paste", "No document loaded.");
        return;
    }

    objectWindowDock->pasteRecord();
}

void MainWindow::on_actionDelete_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Delete", "No document loaded.");
        return;
    }

    objectWindowDock->deleteSelected();
}

void MainWindow::on_actionSelectAll_triggered()
{
    if (objectWindowDock && objectWindowDock->getRecordTable())
    {
        objectWindowDock->getRecordTable()->selectAll();
    }
}

// Find Next/Previous: Editor ID substring search driven by the Object Window filter text.
static void findInObjectWindow(MainWindow* window, ObjectWindowDialog* dock, bool forward, const char* title)
{
    if (!dock || !dock->getFilterEdit())
        return;
    const QString searchText = dock->getFilterEdit()->text();
    if (searchText.isEmpty())
        return;
    if (!dock->findRecordText(searchText, forward))
        QMessageBox::information(window, title, QString("No more matches for '%1'.").arg(searchText));
}

void MainWindow::on_actionFindNext_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Find Next", "No document loaded.");
        return;
    }
    findInObjectWindow(this, objectWindowDock, true, "Find Next");
}

void MainWindow::on_actionFindPrevious_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Find Previous", "No document loaded.");
        return;
    }
    findInObjectWindow(this, objectWindowDock, false, "Find Previous");
}

// Record navigation moves through the record table (the tree holds categories only).
static void selectTableRow(ObjectWindowDialog* dock, int (*pick)(int current, int count))
{
    QTableView* table = dock ? dock->getRecordTable() : nullptr;
    if (!table || !table->model())
        return;
    const int count = table->model()->rowCount();
    const int row = pick(table->currentIndex().isValid() ? table->currentIndex().row() : -1, count);
    if (row < 0 || row >= count)
        return;
    const QModelIndex idx = table->model()->index(row, 0);
    table->setCurrentIndex(idx);
    table->scrollTo(idx);
}

void MainWindow::on_actionNextRecord_triggered()
{
    selectTableRow(objectWindowDock, [](int cur, int) { return cur + 1; });
}

void MainWindow::on_actionPreviousRecord_triggered()
{
    selectTableRow(objectWindowDock, [](int cur, int) { return cur < 0 ? -1 : cur - 1; });
}

void MainWindow::on_actionFirstRecord_triggered()
{
    selectTableRow(objectWindowDock, [](int, int) { return 0; });
}

void MainWindow::on_actionLastRecord_triggered()
{
    selectTableRow(objectWindowDock, [](int, int count) { return count - 1; });
}

void MainWindow::on_actionExpandAll_triggered()
{
    if (objectWindowDock && objectWindowDock->getTreeView())
    {
        objectWindowDock->getTreeView()->expandAll();
    }
}

void MainWindow::on_actionCollapseAll_triggered()
{
    if (objectWindowDock && objectWindowDock->getTreeView())
    {
        objectWindowDock->getTreeView()->collapseAll();
    }
}

void MainWindow::on_actionDuplicate_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Duplicate", "No document loaded.");
        return;
    }

    QModelIndex index = objectWindowDock ? objectWindowDock->currentIndex() : QModelIndex();
    if (!index.isValid())
    {
        QMessageBox::information(this, "Duplicate", "No record selected.");
        return;
    }

    objectWindowDock->cloneSelected();
}

void MainWindow::on_actionExportDialogue_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Export", "No document loaded.");
        return;
    }

    ExportDialog exportDialog(mData, this);
    exportDialog.exportDialogue();
    exportDialog.exec();
}

void MainWindow::on_actionExportScripts_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Export", "No document loaded.");
        return;
    }

    ExportDialog exportDialog(mData, this);
    exportDialog.exportScripts();
    exportDialog.exec();
}

void MainWindow::on_actionExportTextures_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Export", "No document loaded.");
        return;
    }

    ExportDialog exportDialog(mData, this);
    exportDialog.exportTextures();
    exportDialog.exec();
}

void MainWindow::openBatchExport()
{
    if (!mData)
    {
        QMessageBox::information(this, "Batch Export", "No document loaded.\n\nOpen a plugin via File > Data first.");
        return;
    }

    BatchExportDialog batchExport(mData, this);
    batchExport.exec();
}

void MainWindow::updateRecordCount(int count)
{
    if (mStatusRecordCount)
        mStatusRecordCount->setText(QString("Records: %1").arg(count));
}

void MainWindow::updatePluginInfo(const QString& pluginName)
{
    mCurrentPluginName = pluginName;
    updateWindowTitle();
    if (mStatusPluginInfo)
    {
        if (pluginName.isEmpty())
            mStatusPluginInfo->setText("No plugin loaded");
        else
            mStatusPluginInfo->setText(QString("Plugin: %1").arg(pluginName));
    }
}

void MainWindow::updateWindowTitle()
{
    QString title = QStringLiteral("OpenCK");
    if (!mCurrentPluginName.isEmpty())
    {
        title += QStringLiteral(" - %1").arg(mCurrentPluginName);
    }
    else if (mHasActiveProject && !mActiveProject.title.isEmpty())
    {
        title += QStringLiteral(" - %1").arg(mActiveProject.title);
    }
    if (mUndoStack && !mUndoStack->isClean())
    {
        title += QStringLiteral(" *");
    }
    setWindowTitle(title);
}

void MainWindow::showProgress(int value, int maximum)
{
    if (mStatusProgressBar)
    {
        mStatusProgressBar->setRange(0, maximum);
        mStatusProgressBar->setValue(value);
        mStatusProgressBar->setVisible(value < maximum);
    }
}

void MainWindow::hideProgress()
{
    if (mStatusProgressBar)
        mStatusProgressBar->setVisible(false);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (mUndoStack && !mUndoStack->isClean())
    {
        const QString docName = mCurrentPluginName.isEmpty() ? tr("the active plugin") : mCurrentPluginName;
        auto res = QMessageBox::question(
            this,
            tr("Save Changes"),
            tr("Save changes to %1 before closing?").arg(docName),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save
        );

        if (res == QMessageBox::Save)
        {
            emit actionSave_triggered();
            if (mUndoStack && !mUndoStack->isClean())
            {
                // Save failed or the Save As dialog was cancelled: keep the
                // window open so the edits are not lost.
                event->ignore();
                return;
            }
            stopActivePreview();
            saveUiState();
            event->accept();
            return;
        }
        else if (res == QMessageBox::Cancel)
        {
            event->ignore();
            return;
        }
        // Discard: proceed with closing
    }

    stopActivePreview();
    saveUiState();
    event->accept();
}
void MainWindow::saveUiState()
{
    const QString configPath =
        FilePaths::userConfigFilePath(QStringLiteral("QtCreationKitSavedSettings.ini"));
    QSettings conf(configPath, QSettings::IniFormat);
    conf.beginGroup("MainWindow");

    conf.setValue("geometry", saveGeometry());
    conf.setValue("windowState", saveState());
    conf.setValue("maximized", isMaximized());
    WindowLayout::saveLayout(this, conf);

    conf.endGroup();
    conf.sync();

    ToolbarCustomizationDialog::saveToolbarConfig(ui->mainToolBar);

    LOG_INFO("UI state saved");
}

void MainWindow::restoreUiState()
{
    const QString configPath =
        FilePaths::userConfigFilePath(QStringLiteral("QtCreationKitSavedSettings.ini"));
    QSettings conf(configPath, QSettings::IniFormat);
    conf.beginGroup("MainWindow");

    QByteArray geometry = conf.value("geometry").toByteArray();
    QByteArray state = conf.value("windowState").toByteArray();

    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    }
    if (!state.isEmpty()) {
        restoreState(state);
    }
    if (conf.value("maximized", false).toBool()) {
        showMaximized();
    }

    WindowLayout::restoreLayout(this, conf);

    conf.endGroup();

    LOG_INFO("UI state restored");
}

void MainWindow::on_actionShortcuts_triggered()
{
    ShortcutEditorDialog dlg(this);
    connect(&dlg, &ShortcutEditorDialog::shortcutsChanged, this, &MainWindow::applyShortcuts);
    dlg.exec();
}

void MainWindow::ensurePreviewWindowDock()
{
    if (previewWindowDock && mPreviewDock)
        return;

    configureViewportData();

    previewWindowDock = new PreviewWindowDock(this);
    if (mData)
        previewWindowDock->setDataDir(mData->getPaths().dataDir.absolutePath());

    mPreviewDock = new ads::CDockWidget(QStringLiteral("Preview"));
    mPreviewDock->setWidget(previewWindowDock);
    mPreviewDock->setFeature(ads::CDockWidget::DockWidgetClosable, true);

    if (mWarningsDock && !mWarningsDock->isClosed() && mWarningsDock->dockAreaWidget())
        mDockManager->addDockWidgetTabToArea(mPreviewDock, mWarningsDock->dockAreaWidget());
    else if (mInspectorDock && !mInspectorDock->isClosed() && mInspectorDock->dockAreaWidget())
        mDockManager->addDockWidgetTabToArea(mPreviewDock, mInspectorDock->dockAreaWidget());
    else
        mDockManager->addDockWidget(ads::BottomDockWidgetArea, mPreviewDock);

    mPreviewDock->toggleView(false);
}

void MainWindow::on_actionPreviewWindow_triggered()
{
    ensurePreviewWindowDock();
    if (mPreviewDock)
    {
        mPreviewDock->toggleView(mPreviewDock->isClosed());
        if (!mPreviewDock->isClosed())
        {
            mPreviewDock->setAsCurrentTab();
            // If a record is selected in the Object Window, frame and show it immediately
            if (objectWindowDock && previewWindowDock)
            {
                QModelIndex cur = objectWindowDock->currentIndex();
                if (cur.isValid())
                {
                    previewWindowDock->zoomToFit();
                }
            }
        }
    }
}

void MainWindow::createAndOpenRecord(CkId::Type type, const QString& recordTypeName,
                                     const QString& actionName)
{
    if (!mData)
    {
        QMessageBox::information(this, actionName, tr("Open a plugin file first."));
        return;
    }
    BaseCollection* blankCollection = mData->getCollectionByType(type);
    if (!BlankRecordFactory::supports(blankCollection))
    {
        QMessageBox::information(this, actionName,
            tr("Creating %1 records is not supported yet.").arg(recordTypeName));
        return;
    }

    bool ok = false;
    const QString editorId = QInputDialog::getText(this, actionName,
        tr("Editor ID for the new %1 record:").arg(recordTypeName),
        QLineEdit::Normal, "new", &ok).trimmed();
    if (!ok || editorId.isEmpty())
        return;

    BaseCollection* collection = mData->getCollectionByType(type);
    if (!collection || collection->searchId(editorId) >= 0)
    {
        QMessageBox::warning(this, actionName,
            tr("A %1 record with Editor ID '%2' already exists.")
                .arg(recordTypeName).arg(editorId));
        return;
    }

    quint32 formId = 0;
    try
    {
        formId = mData->createNewRecord(type, editorId);
    }
    catch (const std::exception& e)
    {
        QMessageBox::warning(this, actionName,
            tr("Could not allocate a form ID: %1").arg(QString::fromUtf8(e.what())));
        return;
    }

    auto record = BlankRecordFactory::create(blankCollection, editorId, formId);
    auto* table = qobject_cast<IdTable*>(mData->getTableModel(type));
    if (!record || !table || !mData->getUndoStack())
    {
        QMessageBox::warning(this, actionName, tr("The record could not be created."));
        return;
    }

    const int appendIndex = collection->getAppendIndex(editorId, type);
    mData->getUndoStack()->push(new AddRecordCommand(table, collection, appendIndex, *record,
        QString("Add %1: %2").arg(recordTypeName, editorId)));

    const int index = collection->searchId(editorId);
    if (index < 0)
        return;

    // Open the new record through a session so the dialog edits a working copy
    // and the first commit lands on the undo stack, instead of writing straight
    // into the record that AddRecordCommand just created.
    std::unique_ptr<openck::RecordEditSession> session;
    if (!resolveEditSession(collection, index, mData->getUndoStack(),
                            QStringLiteral("Edit %1").arg(recordTypeName), session))
        return;

    const QString formIdKey = QStringLiteral("0x%1").arg(collection->getFormId(index), 8, 16, QChar('0'));
    openck::QtFormDialogManager::instance().openOrFocus(
        formIdKey, recordTypeName, std::move(session), this, mData);
    LOG_INFO(QString("%1 record '%2' created and opened").arg(recordTypeName).arg(editorId));
}

void MainWindow::on_actionNpcEditor_triggered()
{
    createAndOpenRecord(CkId::Type_Npc_, QStringLiteral("NPC_"), tr("NPC Editor"));
}

void MainWindow::on_actionRaceEditor_triggered()
{
    createAndOpenRecord(CkId::Type_Race_, QStringLiteral("RACE"), tr("Race Editor"));
}

void MainWindow::on_actionClassEditor_triggered()
{
    createAndOpenRecord(CkId::Type_Class_, QStringLiteral("CLAS"), tr("Class Editor"));
}

void MainWindow::on_actionFactionEditor_triggered()
{
    createAndOpenRecord(CkId::Type_Fact_, QStringLiteral("FACT"), tr("Faction Editor"));
}

void MainWindow::on_actionCreateArchive_triggered()
{
    LOG_DEBUG("Create Archive triggered");

    QString dataDir;
    if (mData) {
        dataDir = mData->getPaths().dataDir.absolutePath();
    }

    QString outputDir = QFileDialog::getExistingDirectory(this, "Select Directory to Archive",
        dataDir.isEmpty() ? QString() : dataDir);
    if (outputDir.isEmpty()) return;

    QStringList filters;
    filters << "*.nif" << "*.dds" << "*.png" << "*.jpg" << "*.wav" << "*.ogg" << "*.fuz"
            << "*.txt" << "*.json" << "*.psc" << "*.pex" << "*.xml" << "*.hkx" << "*.tri"
            << "*.btr" << "*.byt";
    QStringList files;
    QDirIterator fileIterator(outputDir, filters,
        QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (fileIterator.hasNext()) {
        files.append(QDir(outputDir).relativeFilePath(fileIterator.next()));
    }

    if (files.isEmpty()) {
        QDirIterator allFileIterator(outputDir, QDir::Files | QDir::NoDotAndDotDot,
            QDirIterator::Subdirectories);
        while (allFileIterator.hasNext()) {
            files.append(QDir(outputDir).relativeFilePath(allFileIterator.next()));
        }
        if (files.isEmpty()) {
            QMessageBox::information(this, "Create Archive", "No files found in the selected directory.");
            return;
        }
    }

    QStringList fullPaths;
    for (const QString& f : files) {
        fullPaths.append(QDir(outputDir).absoluteFilePath(f));
    }

    // Offer only the archive formats the active document's game actually uses,
    // and for BSA offer that game's accepted versions rather than assuming
    // Skyrim SE. Morrowind uses MWSA and Starfield uses BA2.
    const GameFormat::Game game = mData ? mData->currentGame() : GameFormat::Game::Unknown;
    const QVector<BsaArchiveTarget> bsaTargets = BsaArchive::targetsForGame(game);
    const bool canBsa = !bsaTargets.isEmpty();
    const bool canBa2 = (game == GameFormat::Game::Starfield || game == GameFormat::Game::Fallout4);

    QStringList formats;
    if (canBa2) formats << (game == GameFormat::Game::Fallout4 ? tr("BA2 (Fallout 4 archive)") : tr("BA2 (Starfield archive)"));
    if (canBsa) {
        if (bsaTargets.size() == 1) {
            formats << tr("BSA (%1)").arg(bsaTargets.first().label);
        } else {
            for (const BsaArchiveTarget& target : bsaTargets)
                formats << tr("BSA (%1)").arg(target.label);
        }
    }
    if (formats.isEmpty()) {
        QMessageBox::information(this, tr("Create Archive"),
            game == GameFormat::Game::Unknown
                ? tr("Open a plugin first so the archive format can be chosen for its game.")
                : tr("OpenCK cannot write %1 archives.").arg(GameFormat::gameName(game)));
        return;
    }

    bool ok = false;
    const QString format = QInputDialog::getItem(this, tr("Create Archive"),
        tr("Archive format"), formats, 0, false, &ok);
    if (!ok || format.isEmpty()) return;

    int bsaChoice = -1;
    for (int i = 0; i < formats.size(); ++i)
        if (formats[i].startsWith("BSA")) { bsaChoice = i; break; }
    const bool createBsa = format.startsWith("BSA");
    const QString extension = createBsa ? ".bsa" : ".ba2";
    const QString defaultName = QDir(outputDir).dirName() + " - OpenCK" + extension;
    const QString outputPath = QFileDialog::getSaveFileName(this, tr("Save Archive As"),
        QFileInfo(outputDir).dir().absoluteFilePath(defaultName),
        createBsa ? "BSA Archive (*.bsa)" : "BA2 Archive (*.ba2)");
    if (outputPath.isEmpty()) return;

    const bool compress = QMessageBox::question(this, tr("Create Archive"),
        tr("Compress files in archive?"), QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes;

    if (createBsa) {
        // Map the chosen label back to its version, so a Skyrim LE user can
        // pick 0x68 instead of silently getting the SE format.
        quint32 version = BsaArchive::defaultVersionForGame(game);
        if (bsaTargets.size() > 1 && bsaChoice >= 0 && bsaChoice < formats.size()) {
            const QString& chosen = formats[bsaChoice];
            for (const BsaArchiveTarget& target : bsaTargets)
                if (chosen.contains(target.label)) { version = target.version; break; }
        }
        BsaArchive archive;
        if (archive.create(fullPaths, outputPath, compress, outputDir, version)) {
            QMessageBox::information(this, tr("Create Archive"),
                tr("Archive created successfully.\n\nFiles: %1\nPath: %2\nVersion: 0x%3")
                    .arg(fullPaths.size()).arg(outputPath)
                    .arg(version, 2, 16, QChar('0')));
        } else {
            QMessageBox::warning(this, tr("Create Archive"),
                tr("Failed to create BSA archive. Check the log for details."));
        }
        return;
    }

    QString archiveType = "GNRL";
    if (outputPath.contains("texture", Qt::CaseInsensitive) || outputPath.contains("mesh", Qt::CaseInsensitive)) {
        archiveType = "DX10";
    }

    Ba2Archive archive;
    quint32 ba2Version = (game == GameFormat::Game::Fallout4) ? 1 : 2;
    if (archive.create(fullPaths, outputPath, compress, archiveType, outputDir, ba2Version)) {
        QMessageBox::information(this, "Create Archive",
            QString("Archive created successfully.\n\nFiles: %1\nPath: %2\nType: %3")
                .arg(fullPaths.size()).arg(outputPath).arg(archiveType));
    } else {
        QMessageBox::warning(this, "Create Archive", "Failed to create archive. Check the log for details.");
    }
}

void MainWindow::on_actionCompilePapyrusScripts_triggered()
{
    LOG_DEBUG("Compile Papyrus Scripts triggered");

    QString scriptDir = QFileDialog::getExistingDirectory(this, "Select Script Source Directory",
        mData ? mData->getPaths().dataDir.absolutePath() : QString());
    if (scriptDir.isEmpty()) return;

    QDir dir(scriptDir);
    QStringList scriptFilters;
    scriptFilters << "*.psc";
    QStringList scripts = dir.entryList(scriptFilters, QDir::Files | QDir::NoDotAndDotDot);

    if (scripts.isEmpty()) {
        QMessageBox::information(this, "Compile Papyrus Scripts", "No .psc files found in the selected directory.");
        return;
    }

    QString compilerPath = PapyrusCompiler::detectCompilerPath();
    if (compilerPath.isEmpty()) {
        QString manualPath = QFileDialog::getOpenFileName(this, "Locate Papyrus Compiler (pp64.exe)",
            QString(), "Executable (*.exe)");
        if (manualPath.isEmpty()) return;
        compilerPath = manualPath;
    }

    QString outputDir = scriptDir;
    outputDir.replace("/Source", "", Qt::CaseInsensitive);
    outputDir.replace("/source", "", Qt::CaseInsensitive);
    outputDir += "/Scripts";
    QDir().mkpath(outputDir);

    PapyrusCompiler compiler(this);
    compiler.setCompilerPath(compilerPath);
    compiler.setOutputPath(outputDir);
    compiler.addIncludePath(scriptDir);

    if (mData) {
        compiler.setGameVersion(mData->getPaths().gameId);
    }

    QStringList statusMessages;
    int successCount = 0;
    int failCount = 0;

    for (const QString& script : scripts) {
        QString scriptPath = dir.absoluteFilePath(script);
        compiler.setScriptPath(scriptPath);
        if (compiler.compile()) {
            successCount++;
        } else {
            failCount++;
            statusMessages << QString("Failed: %1").arg(script);
        }
    }

    auto errors = compiler.getLastErrors();
    for (const auto& err : errors) {
        statusMessages << QString("%1 (%2:%3): %4")
            .arg(err.severity == CompilerError::Severity::Error ? "ERROR" :
                 err.severity == CompilerError::Severity::Fatal ? "FATAL" : "WARNING")
            .arg(err.file).arg(err.line).arg(err.message);
    }

    QString summary = QString("Compilation complete.\n\nScripts compiled: %1\nFailed: %2")
        .arg(successCount).arg(failCount);

    if (!statusMessages.isEmpty()) {
        summary += "\n\nDetails:\n" + statusMessages.join("\n");
    }

    if (failCount == 0) {
        QMessageBox::information(this, "Compile Papyrus Scripts", summary);
    } else {
        QMessageBox::warning(this, "Compile Papyrus Scripts", summary);
    }
}

void MainWindow::on_actionCompactSmallMaster_triggered()
{
    LOG_DEBUG("Compact Small Master triggered");

    if (!mData) {
        QMessageBox::information(this, "Compact Master",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
        return;
    }

    auto ret = QMessageBox::question(this, "Compact Small Master",
        "This will compact the loaded master file to reduce its size by\n"
        "removing deleted records and optimizing form ID allocation.\n\n"
        "This operation is irreversible. Make sure you have a backup.\n\n"
        "Continue?",
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (ret != QMessageBox::Yes) return;

    QString savePath = QFileDialog::getSaveFileName(this, "Save Compacted Master As",
        QString(), "Plugin (*.esm *.esp)");
    if (savePath.isEmpty()) return;

    showProgress(0, 100);

    // Build the renumbering map from every record's form ID.
    const QVector<IRecordCollection*> collections = mData->allCollections();
    QVector<const IRecordCollection*> constCollections;
    for (IRecordCollection* col : collections)
        constCollections.append(col);

    const QVector<quint32> formIds = PluginCompactor::collectFormIds(constCollections);
    const PluginCompactor::RenumberMap renumberMap = PluginCompactor::buildMap(formIds);

    PluginCompactor::Result result;
    result.totalRecords = static_cast<int>(formIds.size());

    showProgress(30, 100);

    // Phase 1: renumber each record's own form ID through the generic
    // collection interface (promotes base records to Modified so the new
    // IDs persist on save).
    for (IRecordCollection* col : collections)
    {
        for (int i = 0; i < col->count(); ++i)
        {
            const quint32 oldId = col->getFormId(i);
            if (oldId == 0)
                continue;
            const quint32 newId = PluginCompactor::remap(renumberMap, oldId);
            if (newId != oldId)
            {
                col->setFormId(i, newId);
                ++result.renumbered;
            }
        }
    }

    showProgress(60, 100);

    // Phase 2: re-point references that target renumbered records.
    // REFR records carry base-object / owner / script references.
    IdCollection<RefrRecord>& refrCol = mData->getRefrCollection();
    for (int i = 0; i < refrCol.size(); ++i)
    {
        Record<RefrRecord>& rec = refrCol.getRecord(i);
        if (rec.isErased() || rec.isDeleted())
            continue;
        PluginCompactor::repointRefr(rec.get(), renumberMap, result);
    }

    // CELL records carry an owner reference.
    IdCollection<CellRecord>& cellCol = mData->getCellCollection();
    for (int i = 0; i < cellCol.size(); ++i)
    {
        Record<CellRecord>& rec = cellCol.getRecord(i);
        if (rec.isErased() || rec.isDeleted())
            continue;
        PluginCompactor::repointCell(rec.get(), renumberMap, result);
    }

    showProgress(90, 100);

    // Records owned by other masters keep their IDs.
    result.skippedMasterOwned = result.totalRecords - result.renumbered;

    emit actionSaveAs_triggered();

    updateStatus(QString("Compacted: %1 records renumbered, %2 references re-pointed")
        .arg(result.renumbered).arg(result.repointedReferences));
    hideProgress();

    QMessageBox::information(this, "Compact Small Master",
        QString("Compaction complete.\n\n"
                "Form IDs renumbered: %1\n"
                "References re-pointed: %2\n"
                "Master-owned records left unchanged: %3\n\n"
                "The compacted plugin has been saved to the selected path.")
            .arg(result.renumbered)
            .arg(result.repointedReferences)
            .arg(result.skippedMasterOwned));
}

void MainWindow::on_actionConvertToESL_triggered()
{
    LOG_DEBUG("Convert to ESL triggered");

    if (!mData) {
        QMessageBox::information(this, "Convert to ESL",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
        return;
    }

    FormIdCompactor compactor(*mData);
    const int owned = compactor.ownedRecordCount();
    if (owned == 0) {
        QMessageBox::information(this, "Convert to ESL",
            "No owned (modified/new) records found.\n\n"
            "Add or modify records before converting to ESL.");
        return;
    }

    auto ret = QMessageBox::question(this, "Convert to ESL (Light Master)",
        QString("This will remap %1 owned record(s) into the ESL FormID range\n"
                "0x000-0xFFF so the plugin can be saved as a .esl (light master).\n\n"
                "Maximum: 4096 records. High master bits are preserved.\n\n"
                "Continue?").arg(owned),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ret != QMessageBox::Yes) return;

    const int result = compactor.compact();
    if (result == -1) {
        QMessageBox::critical(this, "Convert to ESL",
            QString("Plugin owns %1 records, exceeding the ESL ceiling of 4096.\n\n"
                    "Remove records or split the plugin before converting.").arg(owned));
        return;
    }
    if (result == -2) {
        QMessageBox::critical(this, "Convert to ESL",
            QString("Compaction refused — unhandled FormID reference detected.\n\n%1")
                .arg(compactor.refusalMessage()));
        return;
    }

    QString savePath = QFileDialog::getSaveFileName(this, "Save as ESL",
        QString(), "Light Master (*.esl)");
    if (savePath.isEmpty()) return;

    mData->getPaths().dataDir.setPath(QFileInfo(savePath).absolutePath());
    emit actionSaveAs_triggered();

    QMessageBox::information(this, "Convert to ESL",
        QString("Successfully remapped %1 record(s).\n"
                "References rewritten: %2\n\n"
                "Save the file as .esl to complete the conversion.")
            .arg(result)
            .arg(compactor.rewrittenReferences()));
}

void MainWindow::on_actionSaveAllButton_triggered()
{
    if (!mData) return;
    emit actionSave_triggered();
}

void MainWindow::on_actionCheckOut_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Check Out",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
        return;
    }

    const QStringList contentFiles = mData->getContentFiles();
    if (contentFiles.isEmpty())
    {
        QMessageBox::information(this, "Check Out",
            "The loaded document has no plugin files to check out.");
        return;
    }

    // Check Out = make sure the plugin is tracked so edits can be submitted
    // later. Perforce (p4 edit) is preferred when the plugin lives in a
    // workspace; otherwise we stage it in its local git repo.
    QString repoDir;
    for (const QString& file : contentFiles)
    {
        const QString dir = QFileInfo(file).absolutePath();
        if (PerforceRepository::isWorkspace(dir) || GitRepository::isRepository(dir))
        {
            repoDir = dir;
            break;
        }
    }

    if (repoDir.isEmpty())
    {
        QMessageBox::information(this, "Check Out",
            "The plugin is not inside a Perforce workspace or Git repository.\n\n"
            "For Git: initialize a repository in the plugin's folder (git init).\n"
            "For Perforce: ensure p4 is on PATH and a workspace maps the folder.");
        return;
    }

    QStringList relPaths;
    for (const QString& file : contentFiles)
    {
        relPaths << QDir(repoDir).relativeFilePath(file);
    }

    if (PerforceRepository::isWorkspace(repoDir))
    {
        const PerforceRepository::Result edited = PerforceRepository::checkOut(repoDir, relPaths);
        if (!edited.ok)
        {
            QMessageBox::warning(this, "Check Out",
                "p4 edit failed:\n" + edited.stderrText.trimmed());
            return;
        }
        QMessageBox::information(this, "Check Out",
            QString("Checked out %1 plugin file(s) for edit from Perforce "
                    "client %2.\n\nUse Check In to submit your changes.")
                .arg(relPaths.size())
                .arg(PerforceRepository::clientName(repoDir)));
        LOG_INFO(QString("Check Out: p4 edit %1 file(s) in %2")
            .arg(relPaths.size()).arg(repoDir));
        return;
    }

    const GitRepository::Result staged = GitRepository::stageFiles(repoDir, relPaths);
    if (!staged.ok)
    {
        QMessageBox::warning(this, "Check Out",
            "git add failed:\n" + staged.stderrText.trimmed());
        return;
    }

    QMessageBox::information(this, "Check Out",
        QString("Checked out %1 plugin file(s) from %2 (branch %3).\n\n"
                "Files are now staged. Use Check In to commit your changes.")
            .arg(relPaths.size())
            .arg(QDir(repoDir).absolutePath())
            .arg(GitRepository::currentBranch(repoDir)));
    LOG_INFO(QString("Check Out: staged %1 file(s) in %2")
        .arg(relPaths.size()).arg(repoDir));
}

void MainWindow::on_actionCheckIn_triggered()
{
    if (!mData)
    {
        QMessageBox::information(this, "Check In",
            "No document is currently loaded.\n\n"
            "Open a plugin file first via File > Data.");
        return;
    }

    const QStringList contentFiles = mData->getContentFiles();
    if (contentFiles.isEmpty())
    {
        QMessageBox::information(this, "Check In",
            "The loaded document has no plugin files to check in.");
        return;
    }

    QString repoDir;
    for (const QString& file : contentFiles)
    {
        const QString dir = QFileInfo(file).absolutePath();
        if (PerforceRepository::isWorkspace(dir) || GitRepository::isRepository(dir))
        {
            repoDir = dir;
            break;
        }
    }

    if (repoDir.isEmpty())
    {
        QMessageBox::information(this, "Check In",
            "The plugin is not inside a Perforce workspace or Git repository.\n\n"
            "Use Check Out first, or initialize a repository in the plugin's "
            "folder (git init).");
        return;
    }

    QStringList relPaths;
    for (const QString& file : contentFiles)
    {
        relPaths << QDir(repoDir).relativeFilePath(file);
    }

    bool ok = false;
    const QString message = QInputDialog::getText(this, "Check In",
        "Commit message:", QLineEdit::Normal,
        QString("Update %1").arg(relPaths.join(QStringLiteral(", "))), &ok);
    if (!ok)
        return;

    if (PerforceRepository::isWorkspace(repoDir))
    {
        const PerforceRepository::Result submitted = PerforceRepository::checkIn(
            repoDir, relPaths, message);
        if (!submitted.ok)
        {
            QMessageBox::warning(this, "Check In",
                "p4 submit failed:\n" + submitted.stderrText.trimmed());
            return;
        }
        QMessageBox::information(this, "Check In",
            QString("Checked in %1 file(s) to Perforce client %2.")
                .arg(relPaths.size())
                .arg(PerforceRepository::clientName(repoDir)));
        LOG_INFO(QString("Check In: p4 submit %1 file(s) in %2")
            .arg(relPaths.size()).arg(repoDir));
        return;
    }

    const GitRepository::Result staged = GitRepository::stageFiles(repoDir, relPaths);
    if (!staged.ok)
    {
        QMessageBox::warning(this, "Check In",
            "git add failed:\n" + staged.stderrText.trimmed());
        return;
    }

    const GitRepository::Result committed = GitRepository::commitFiles(
        repoDir, relPaths, message);
    if (!committed.ok)
    {
        QMessageBox::warning(this, "Check In",
            "git commit failed:\n" + committed.stderrText.trimmed());
        return;
    }

    QMessageBox::information(this, "Check In",
        QString("Checked in %1 file(s) to %2 (branch %3).\n\n%4")
            .arg(relPaths.size())
            .arg(QDir(repoDir).absolutePath())
            .arg(GitRepository::currentBranch(repoDir))
            .arg(committed.stdoutText.trimmed()));
    LOG_INFO(QString("Check In: committed %1 file(s) in %2")
        .arg(relPaths.size()).arg(repoDir));
}

void MainWindow::dropViewportSelectionToGround()
{
    if (!mData || !nifViewportWidget)
        return;

    QVector<int> indices = nifViewportWidget->selectedRefIndices();
    if (indices.isEmpty() && nifViewportWidget->selectedRefIndex() >= 0)
        indices.append(nifViewportWidget->selectedRefIndex());
    if (indices.isEmpty())
        return;

    auto& coll = mData->getRefrCollection();
    auto* macro = new MacroCommand(QStringLiteral("Drop to Ground"));
    bool anyChanged = false;

    // Find ground elevation: prefer terrain height (LAND), fallback to Z=0.
    auto sampleGroundZ = [this](float worldX, float worldY) -> float {
        const int cellX = static_cast<int>(std::floor(worldX / 4096.0f));
        const int cellY = static_cast<int>(std::floor(worldY / 4096.0f));
        const auto& landColl = mData->getLandCollection();
        for (int l = 0; l < landColl.size(); ++l)
        {
            const auto& land = landColl.getRecord(l).get();
            if (land.cellX == cellX && land.cellY == cellY)
            {
                float ground = land.baseHeight;
                if (land.hasHeightData)
                {
                    float relX = (worldX - cellX * 4096.0f) / 4096.0f;
                    float relY = (worldY - cellY * 4096.0f) / 4096.0f;
                    return land.sampleHeight(relX, relY);
                }
                return ground;
            }
        }
        return 0.0f;
    };

    for (int vpIdx : indices)
    {
        const int dataIdx = (vpIdx >= 0 && vpIdx < coll.size())
            ? mData->getRefrCollection().searchId(QString::number(coll.getRecord(vpIdx).get().formId, 16))
            : -1;
        const int targetIdx = (vpIdx >= 0 && vpIdx < coll.size()) ? vpIdx : dataIdx;
        if (targetIdx < 0 || targetIdx >= coll.size())
            continue;

        RefrRecord original = coll.getRecord(targetIdx).get();
        float groundZ = sampleGroundZ(original.posX, original.posY);
        if (qAbs(original.posZ - groundZ) < 0.01f)
            continue;

        RefrRecord edited = original;
        edited.posZ = groundZ;
        auto* cmd = new EditRecordCommand<RefrRecord>(
            &coll, targetIdx, original, edited,
            QStringLiteral("Drop to Ground 0x%1").arg(edited.formId, 8, 16, QChar('0')));
        macro->addCommand(cmd);
        anyChanged = true;
    }

    if (anyChanged && mUndoStack)
    {
        mUndoStack->push(macro);
        // Re-read references into viewport to update visual positions
        QVector<ViewportCellRef> refs;
        for (int i = 0; i < coll.size(); ++i)
        {
            const auto& rec = coll.getRecord(i).get();
            if (coll.getRecord(i).isDeleted()) continue;
            ViewportCellRef r;
            r.position = QVector3D(rec.posX, rec.posY, rec.posZ);
            r.enabled = !rec.initiallyDisabled;
            r.dataIndex = i;
            r.rotX = rec.rotX; r.rotY = rec.rotY; r.rotZ = rec.rotZ;
            r.scale = rec.scale;
            r.baseFormId = rec.baseId;
            r.modelPath = mData->getModelPathForFormId(rec.baseId);
            refs.append(r);
        }
        nifViewportWidget->setCellReferences(refs);
        updateStatus(tr("Dropped %1 object(s) to ground").arg(indices.size()));
    }
    else
    {
        delete macro;
    }
}

void MainWindow::duplicateViewportSelection()
{
    if (!mData || !nifViewportWidget)
        return;

    QVector<int> indices = nifViewportWidget->selectedRefIndices();
    if (indices.isEmpty() && nifViewportWidget->selectedRefIndex() >= 0)
        indices.append(nifViewportWidget->selectedRefIndex());
    if (indices.isEmpty())
        return;

    auto& coll = mData->getRefrCollection();
    auto* table = qobject_cast<IdTable*>(mData->getTableModel(CkId::Type_Refr_));
    auto* macro = new MacroCommand(QStringLiteral("Duplicate in Viewport"));
    bool anyAdded = false;
    QVector<int> newIndices;

    for (int vpIdx : indices)
    {
        if (vpIdx < 0 || vpIdx >= coll.size())
            continue;

        const RefrRecord& src = coll.getRecord(vpIdx).get();
        quint32 newFormId = 0;
        try {
            newFormId = mData->createNewRecord(CkId::Type_Refr_, QString());
        } catch (...) {
            continue;
        }
        if (newFormId == 0) continue;

        RefrRecord copy = src;
        copy.formId = newFormId;
        copy.editorId = QStringLiteral("REFR_%1").arg(newFormId, 8, 16, QChar('0')).toUpper();
        copy.posX += 64.0f;
        copy.posY += 64.0f;

        const int appendIdx = coll.getAppendIndex(copy.editorId, CkId::Type_Refr_);
        Record<RefrRecord> rec(State_ModifiedOnly, nullptr, &copy);
        if (table)
        {
            macro->addCommand(new AddRecordCommand(table, &coll, appendIdx, rec,
                QStringLiteral("Duplicate %1").arg(src.editorId)));
            anyAdded = true;
        }
        quint32 parentCell = mData->parentCellOfRefr(src.formId);
        if (parentCell != 0)
            mData->setRefrParentCell(newFormId, parentCell);
    }

    if (anyAdded && mUndoStack)
    {
        mUndoStack->push(macro);
        if (mLoadedCellFormId != 0)
        {
            loadCellIntoViewport(mLoadedCellFormId);
        }
        else
        {
            QVector<ViewportCellRef> refs;
            for (int i = 0; i < coll.size(); ++i)
            {
                const auto& rec = coll.getRecord(i).get();
                if (coll.getRecord(i).isDeleted()) continue;
                ViewportCellRef r;
                r.position = QVector3D(rec.posX, rec.posY, rec.posZ);
                r.enabled = !rec.initiallyDisabled;
                r.dataIndex = i;
                r.rotX = rec.rotX; r.rotY = rec.rotY; r.rotZ = rec.rotZ;
                r.scale = rec.scale;
                r.baseFormId = rec.baseId;
                r.modelPath = mData->getModelPathForFormId(rec.baseId);
                refs.append(r);
            }
            nifViewportWidget->setCellReferences(refs);
        }
        updateStatus(tr("Duplicated %1 object(s)").arg(indices.size()));
    }
    else
    {
        delete macro;
    }
}

QString MainWindow::resolveNifFilePath(const QString& relPath) const
{
    if (relPath.isEmpty() || !mData) return QString();
    const QString dataDir = mData->getPaths().dataDir.absolutePath();
    return AssetResolver::resolveOrExtract(relPath, dataDir);
}

// Points the viewport and the material reader at the active install. Both the
// cell path and the object-palette preview need this, and the preview runs
// first whenever a user clicks a record before loading a cell.
void MainWindow::configureViewportData()
{
    if (!mData || mViewportDataConfigured) return;
    const QString dataDir = mData->getPaths().dataDir.absolutePath();
    if (nifViewportWidget)
        nifViewportWidget->setDataDir(dataDir);
    if (previewWindowDock)
        previewWindowDock->setDataDir(dataDir);
    // Base-game materials ship as JSON in the Creation Kit's
    // Tools\ContentResources.zip; point the material reader at it so those
    // materials resolve like loose ones.
    MatFile::setContentResources(mData->getPaths().programDir.absolutePath()
                                 + QStringLiteral("/Tools/ContentResources.zip"));
    // Materials that ship in neither of those places are in the compiled
    // database inside the materials archive.
    MatFile::setMaterialDatabase(AssetResolver::resolveOrExtract(
        QStringLiteral("materials/materialsbeta.cdb"), dataDir));
    mViewportDataConfigured = true;
}

void MainWindow::loadCellIntoViewport(quint32 cellFormId)
{
    mLoadedCellFormId = cellFormId;
    // A new cell invalidates any baked NavMesh preview; it never touched the plugin.
    mNavMeshOverlayBaked = false;
    mNavMeshOverlayVisible = false;
    mNavMeshCellFormId = 0;
    mNavMeshTriangleCount = 0;
    mNavMeshWalkableArea = 0.0;
    mNavMeshNpcMarkerCount = 0;
    if (nifViewportWidget)
    {
        nifViewportWidget->setNavmeshOverlayVisible(false);
        nifViewportWidget->setNpcSpawnMarkers({});
    }
    updatePieActionState();
    if (!mData || !nifViewportWidget) return;
    configureViewportData();

    // TES3 cells nest their placed references inside the CELL record, so the
    // refs come straight from the parsed FRMR groups; rotations stay radians
    // like every other ViewportCellRef source.
    if (mData->currentGame() == GameFormat::Game::Morrowind) {
        auto* cellsColl = dynamic_cast<IdCollection<Tes3Record>*>(mData->getCollectionByType(CkId::Type_Cel_));
        const Tes3Record* cellRec = nullptr;
        if (cellsColl) {
            for (int i = 0; i < cellsColl->size(); ++i) {
                if (cellsColl->getFormId(i) == cellFormId) {
                    cellRec = &cellsColl->getRecord(i).get();
                    break;
                }
            }
        }
        qint32 gx = 0, gy = 0;
        bool hasGrid = false;
        if (cellRec) {
            for (const RawSubRecord& raw : cellRec->rawSubRecords) {
                if (raw.name == NAME('DATA') && raw.data.size() >= 12) {
                    memcpy(&gx, raw.data.constData() + 4, 4);
                    memcpy(&gy, raw.data.constData() + 8, 4);
                    hasGrid = true;
                    break;
                }
            }
        }
        const bool isInterior = !hasGrid || (gx < 0 && gy < 0);

        if (!isInterior) {
            nifViewportWidget->setWaterPlane(true, 0.0f, gx, gy, 8192.0f);
            auto* landColl = dynamic_cast<IdCollection<Tes3Record>*>(mData->getCollectionByType(CkId::Type_Land_));
            QVector<NifViewportWidget::TerrainTileInput> ring;
            if (landColl) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        qint32 tx = gx + dx;
                        qint32 ty = gy + dy;
                        for (int l = 0; l < landColl->size(); ++l) {
                            const auto& lr = landColl->getRecord(l).get();
                            qint32 lx = 0, ly = 0;
                            bool foundIntv = false;
                            QByteArray vhgtBytes;
                            for (const auto& raw : lr.rawSubRecords) {
                                if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                                    memcpy(&lx, raw.data.constData(), 4);
                                    memcpy(&ly, raw.data.constData() + 4, 4);
                                    foundIntv = true;
                                } else if (raw.name == NAME('VHGT') && raw.data.size() >= 4229) {
                                    vhgtBytes = raw.data;
                                }
                            }
                            if (foundIntv && lx == tx && ly == ty && !vhgtBytes.isEmpty()) {
                                float baseH = 0.0f;
                                memcpy(&baseH, vhgtBytes.constData(), 4);
                                const int8_t* d = reinterpret_cast<const int8_t*>(vhgtBytes.constData() + 4);
                                float h65[65][65] = {};
                                float rowOffset = baseH;
                                for (int r = 0; r < 65; ++r) {
                                    rowOffset += static_cast<float>(d[r * 65]);
                                    float colOffset = rowOffset;
                                    for (int c = 0; c < 65; ++c) {
                                        if (c > 0)
                                            colOffset += static_cast<float>(d[r * 65 + c]);
                                        h65[r][c] = colOffset * 8.0f;
                                    }
                                }
                                NifViewportWidget::TerrainTileInput inp;
                                inp.cellX = tx;
                                inp.cellY = ty;
                                inp.baseHeight = baseH * 8.0f;
                                inp.isDecoded = true;
                                for (int r = 0; r < 33; ++r)
                                    for (int c = 0; c < 33; ++c)
                                        inp.decodedHeights[r][c] = h65[r * 2][c * 2];
                                ring.append(inp);
                                break;
                            }
                        }
                    }
                }
            }
            if (!ring.isEmpty()) {
                nifViewportWidget->setTerrainRing(gx, gy, ring, 8192.0f);
                quint32 chosenIndex = 0;
                if (landColl) {
                    for (int l = 0; l < landColl->size(); ++l) {
                        const auto& lr = landColl->getRecord(l).get();
                        qint32 lx = 0, ly = 0;
                        bool matchIntv = false;
                        QByteArray vtexBytes;
                        for (const auto& raw : lr.rawSubRecords) {
                            if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                                memcpy(&lx, raw.data.constData(), 4);
                                memcpy(&ly, raw.data.constData() + 4, 4);
                                if (lx == gx && ly == gy) matchIntv = true;
                            } else if (raw.name == NAME('VTEX') && raw.data.size() >= 2) {
                                vtexBytes = raw.data;
                            }
                        }
                        if (matchIntv && !vtexBytes.isEmpty()) {
                            const quint16* pIdx = reinterpret_cast<const quint16*>(vtexBytes.constData());
                            int count = vtexBytes.size() / 2;
                            QHash<quint16, int> freq;
                            for (int k = 0; k < count; ++k) {
                                freq[pIdx[k]]++;
                            }
                            quint16 domRaw = 0;
                            int maxFreq = 0;
                            for (auto it = freq.constBegin(); it != freq.constEnd(); ++it) {
                                if (it.value() > maxFreq) {
                                    maxFreq = it.value();
                                    domRaw = it.key();
                                }
                            }
                            chosenIndex = (domRaw == 0) ? 0 : static_cast<quint32>(domRaw - 1);
                            break;
                        }
                    }
                }
                QString mwTexFile;
                auto* ltexColl = dynamic_cast<IdCollection<Tes3Record>*>(mData->getCollectionByType(CkId::Type_Ltex_));
                if (ltexColl) {
                    for (int i = 0; i < ltexColl->size(); ++i) {
                        const auto& rec = ltexColl->getRecord(i).get();
                        quint32 intvVal = 0;
                        QString texName;
                        for (const auto& raw : rec.rawSubRecords) {
                            if (raw.name == NAME('INTV') && raw.data.size() >= 4) {
                                memcpy(&intvVal, raw.data.constData(), 4);
                            } else if (raw.name == NAME('DATA')) {
                                texName = QString::fromUtf8(raw.data).trimmed();
                                if (texName.endsWith('\0')) texName.chop(1);
                            }
                        }
                        if (intvVal == chosenIndex && !texName.isEmpty()) {
                            mwTexFile = texName;
                            break;
                        }
                    }
                }
                const QString dataDir = mData->getPaths().dataDir.absolutePath();
                QString resolvedTex;
                if (!mwTexFile.isEmpty()) {
                    QString rel = mwTexFile.startsWith(QStringLiteral("textures/"), Qt::CaseInsensitive)
                        ? mwTexFile : (QStringLiteral("textures/") + mwTexFile);
                    resolvedTex = AssetResolver::resolveOrExtract(rel, dataDir);
                }
                nifViewportWidget->setTerrainTexture(resolvedTex);
            }
            else {
                nifViewportWidget->clearTerrain();
                nifViewportWidget->setTerrainTexture(QString());
            }
        } else {
            nifViewportWidget->clearTerrain();
            nifViewportWidget->setTerrainTexture(QString());
            nifViewportWidget->setWaterPlane(false, 0.f, 0, 0);
        }

        QVector<ViewportCellRef> tes3Refs;
        int unresolved = 0;
        for (const Tes3CellRef& r : mData->tes3CellRefs(cellFormId)) {
            ViewportCellRef v;
            v.position = QVector3D(r.posX, r.posY, r.posZ);
            v.rotX = r.rotX; v.rotY = r.rotY; v.rotZ = r.rotZ;
            v.scale = r.scale;
            v.modelPath = mData->tes3ModelPathForName(r.baseEditorId);
            if (v.modelPath.isEmpty()) {
                ++unresolved;
                continue;
            }
            tes3Refs.append(v);
            if (tes3Refs.size() >= 50) break;
        }
        if (unresolved)
            LOG_WARNING(QString("Morrowind cell %1: %2 placed refs without a model")
                            .arg(cellFormId).arg(unresolved));
        nifViewportWidget->setCellReferences(tes3Refs);
        if (!tes3Refs.isEmpty()) {
            QVector3D avg(0, 0, 0);
            for (const ViewportCellRef& v : tes3Refs)
                avg += v.position;
            avg /= static_cast<float>(tes3Refs.size());
            nifViewportWidget->focusOnReference(avg);
        } else if (!isInterior) {
            float gZ = nifViewportWidget->terrainHeightAt(gx * 8192.0f + 4096.0f, gy * 8192.0f + 4096.0f);
            nifViewportWidget->focusOnReference(QVector3D(gx * 8192.0f + 4096.0f, gy * 8192.0f + 4096.0f, gZ));
        }
        return;
    }
    mData->ensureCellRefsLoaded(cellFormId);
    QVector<ViewportCellRef> cellRefs;
    const auto& coll = mData->getRefrCollection();
    QVector3D avgPos(0, 0, 0);
    int matchCount = 0;

    // Find cell record to check interior vs exterior
    const CellRecord* cell = mData->cellByFormId(cellFormId);
    const bool isInterior = cell ? ((cell->flags & 1) != 0) : false;
    const qint32 cx = cell ? static_cast<qint32>(cell->cellX) : 0;
    const qint32 cy = cell ? static_cast<qint32>(cell->cellY) : 0;
    const bool isStarfield = (mData->currentGame() == GameFormat::Game::Starfield);
    const double kCellUnits = isStarfield ? 100.0 : 4096.0;

    // Load exterior terrain and water plane if present
    if (!isInterior && cell)
    {
        mData->ensureCellTerrainLoaded(cellFormId);
        const auto& lands = mData->getLandCollection();
        QVector<NifViewportWidget::TerrainTileInput> ring;
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                qint32 targetX = cx + dx;
                qint32 targetY = cy + dy;
                for (int l = 0; l < lands.size(); ++l)
                {
                    const auto& land = lands.getRecord(l).get();
                    if (land.cellX == targetX && land.cellY == targetY && land.hasHeightData)
                    {
                        ring.append({targetX, targetY, land.baseHeight, land.heightData});
                        break;
                    }
                }
            }
        }
        if (!ring.isEmpty())
        {
            nifViewportWidget->setTerrainRing(cx, cy, ring, static_cast<float>(kCellUnits));

            // Resolve landscape texture for exterior cell
            QString landscapeTexPath;
            const LandRecord* matchingLand = nullptr;
            for (int l = 0; l < lands.size(); ++l) {
                const auto& land = lands.getRecord(l).get();
                if (land.cellX == cx && land.cellY == cy) {
                    matchingLand = &land;
                    break;
                }
            }
            if (matchingLand) {
                QHash<quint32, int> ltexCounts;
                for (const auto& raw : matchingLand->rawSubRecords) {
                    if (raw.name == NAME('BTXT') && raw.data.size() >= 4) {
                        quint32 fid = 0;
                        std::memcpy(&fid, raw.data.constData(), 4);
                        if (fid != 0) ltexCounts[fid] += 2;
                    } else if (raw.name == NAME('ATXT') && raw.data.size() >= 4) {
                        quint32 fid = 0;
                        std::memcpy(&fid, raw.data.constData(), 4);
                        if (fid != 0) ltexCounts[fid] += 1;
                    }
                }
                for (int i = 0; i < 4; ++i) {
                    if (matchingLand->textureLayers[i].textureFormId != 0)
                        ltexCounts[matchingLand->textureLayers[i].textureFormId] += 2;
                }

                quint32 chosenLtexFid = 0;
                int maxCount = 0;
                for (auto it = ltexCounts.constBegin(); it != ltexCounts.constEnd(); ++it) {
                    if (it.value() > maxCount) {
                        maxCount = it.value();
                        chosenLtexFid = it.key();
                    }
                }

                if (chosenLtexFid != 0) {
                    mData->ensureTypeLoaded(static_cast<int>(CkId::Type_Ltex_));
                    const auto& ltexColl = mData->getLtexCollection();
                    const LtexRecord* ltexRec = nullptr;
                    for (int i = 0; i < ltexColl.size(); ++i) {
                        if (ltexColl.getFormId(i) == chosenLtexFid) {
                            ltexRec = &ltexColl.getRecord(i).get();
                            break;
                        }
                    }

                    if (ltexRec) {
                        if (!ltexRec->iconPath.isEmpty()) {
                            landscapeTexPath = ltexRec->iconPath;
                        }
                        if (landscapeTexPath.isEmpty()) {
                            quint32 txstFid = 0;
                            for (const auto& raw : ltexRec->rawSubRecords) {
                                if (raw.name == NAME('TNAM') && raw.data.size() >= 4) {
                                    std::memcpy(&txstFid, raw.data.constData(), 4);
                                    if (txstFid != 0) break;
                                }
                            }
                            if (txstFid != 0) {
                                mData->ensureTypeLoaded(static_cast<int>(CkId::Type_Txst_));
                                const auto& txstColl = mData->getTxstCollection();
                                for (int i = 0; i < txstColl.size(); ++i) {
                                    if (txstColl.getFormId(i) == txstFid) {
                                        const auto& txst = txstColl.getRecord(i).get();
                                        for (const auto& raw : txst.rawSubRecords) {
                                            if (raw.name == NAME('TX00')) {
                                                landscapeTexPath = QString::fromUtf8(raw.data).trimmed();
                                                if (landscapeTexPath.endsWith('\0')) landscapeTexPath.chop(1);
                                                break;
                                            }
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            const QString dataDir = mData->getPaths().dataDir.absolutePath();
            QString resolvedTex;
            if (!landscapeTexPath.isEmpty()) {
                resolvedTex = AssetResolver::resolveOrExtract(landscapeTexPath, dataDir);
                if (resolvedTex.isEmpty() && !landscapeTexPath.startsWith(QStringLiteral("textures/"), Qt::CaseInsensitive)) {
                    resolvedTex = AssetResolver::resolveOrExtract(QStringLiteral("textures/") + landscapeTexPath, dataDir);
                }
            }
            nifViewportWidget->setTerrainTexture(resolvedTex);
        }
        else if (isStarfield)
        {
            // Starfield exterior terrain lives in terrain/<Worldspace>.btd inside
            // Starfield - Terrain*.ba2 rather than per-cell LAND records.
            QVector<NifViewportWidget::TerrainTileInput> btdRing;
            const quint32 wsId = mData->parentWorldspaceOfCell(cellFormId);
            const WorldspaceRecord* ws = wsId ? mData->worldspaceByFormId(wsId) : nullptr;
            const QString dataDir = mData->getPaths().dataDir.absolutePath();
            if (ws && !ws->editorId.isEmpty() && !dataDir.isEmpty())
            {
                const QString btdRel = QStringLiteral("terrain/%1.btd").arg(ws->editorId.toLower());
                const QString btdPath = AssetResolver::resolveOrExtract(btdRel, dataDir);
                if (!btdPath.isEmpty())
                {
                    QFile bf(btdPath);
                    if (bf.open(QIODevice::ReadOnly))
                    {
                        const BtdTerrain btd = BtdTerrain::read(bf.readAll());
                        if (btd.ok && !btd.heightMapLOD4.isEmpty() && btd.nCellsX > 0 && btd.nCellsY > 0)
                        {
                            const float hRange = btd.worldHeightMax - btd.worldHeightMin;
                            const int mapW = static_cast<int>(btd.nCellsX * 8);
                            auto sampleLod4 = [&](int tx, int ty, int sx, int sy) -> float {
                                if (tx < btd.cellMinX || tx > btd.cellMaxX || ty < btd.cellMinY || ty > btd.cellMaxY)
                                    return btd.worldHeightMin;
                                const int gx = qBound(0, (tx - btd.cellMinX) * 8 + sx, mapW - 1);
                                const int gy = qBound(0, (ty - btd.cellMinY) * 8 + sy, static_cast<int>(btd.nCellsY * 8) - 1);
                                const quint16 rawH = btd.heightMapLOD4[gy * mapW + gx];
                                return btd.worldHeightMin + (static_cast<float>(rawH) / 65535.0f) * hRange;
                            };
                            for (int dy = -1; dy <= 1; ++dy)
                            {
                                for (int dx = -1; dx <= 1; ++dx)
                                {
                                    const int tx = cx + dx;
                                    const int ty = cy + dy;
                                    if (tx < btd.cellMinX || tx > btd.cellMaxX || ty < btd.cellMinY || ty > btd.cellMaxY)
                                        continue;
                                    NifViewportWidget::TerrainTileInput tile;
                                    tile.cellX = tx;
                                    tile.cellY = ty;
                                    tile.isDecoded = true;
                                    for (int r = 0; r < 33; ++r)
                                    {
                                        const float fy = static_cast<float>(r) * 7.0f / 32.0f;
                                        const int y0 = static_cast<int>(fy);
                                        const int y1 = qMin(7, y0 + 1);
                                        const float tyf = fy - y0;
                                        for (int c = 0; c < 33; ++c)
                                        {
                                            const float fx = static_cast<float>(c) * 7.0f / 32.0f;
                                            const int x0 = static_cast<int>(fx);
                                            const int x1 = qMin(7, x0 + 1);
                                            const float txf = fx - x0;
                                            const float h00 = sampleLod4(tx, ty, x0, y0);
                                            const float h10 = sampleLod4(tx, ty, x1, y0);
                                            const float h01 = sampleLod4(tx, ty, x0, y1);
                                            const float h11 = sampleLod4(tx, ty, x1, y1);
                                            const float h0 = h00 + (h10 - h00) * txf;
                                            const float h1 = h01 + (h11 - h01) * txf;
                                            tile.decodedHeights[r][c] = h0 + (h1 - h0) * tyf;
                                        }
                                    }
                                    tile.baseHeight = tile.decodedHeights[16][16];
                                    btdRing.append(tile);
                                }
                            }
                        }
                    }
                }
            }
            if (!btdRing.isEmpty())
            {
                nifViewportWidget->setTerrainRing(cx, cy, btdRing, static_cast<float>(kCellUnits));
                nifViewportWidget->setTerrainTexture(QString());
            }
            else
            {
                nifViewportWidget->clearTerrain();
                nifViewportWidget->setTerrainTexture(QString());
            }
        }
        else
        {
            nifViewportWidget->clearTerrain();
            nifViewportWidget->setTerrainTexture(QString());
        }

        bool hasWater = (cell->hasWaterHeight || cell->hasXclw || (cell->flags & 2));
        float waterHeight = cell->waterHeight;
        if (!hasWater || !cell->hasWaterHeight)
        {
            quint32 wsId = mData->parentWorldspaceOfCell(cellFormId);
            if (wsId != 0)
            {
                const WorldspaceRecord* ws = mData->worldspaceByFormId(wsId);
                if (ws && ws->dnamData.size() >= 8)
                {
                    float dnamWater = 0.0f;
                    std::memcpy(&dnamWater, ws->dnamData.constData() + 4, 4);
                    if (dnamWater != 0.0f)
                    {
                        hasWater = true;
                        waterHeight = dnamWater;
                    }
                }
            }
        }
        nifViewportWidget->setWaterPlane(hasWater, waterHeight, cx, cy, static_cast<float>(kCellUnits));
    }
    else
    {
        nifViewportWidget->clearTerrain();
        nifViewportWidget->setTerrainTexture(QString());
        bool hasWater = cell ? (cell->hasWaterHeight || cell->hasXclw || (cell->flags & 2)) : false;
        nifViewportWidget->setWaterPlane(hasWater, cell ? cell->waterHeight : 0.0f, cx, cy, static_cast<float>(kCellUnits));
    }

    // Load navmesh for cell if present
    QVector<QVector3D> navmTriangles;
    if (cellFormId != 0)
    {
        const auto& navms = mData->getNavmCollection();
        for (int i = 0; i < navms.size(); ++i)
        {
            const auto& navm = navms.getRecord(i).get();
            if (navm.cellFormId == cellFormId)
            {
                for (const auto& tri : navm.triangles)
                {
                    if (tri.v0 >= 0 && tri.v0 < navm.vertices.size() &&
                        tri.v1 >= 0 && tri.v1 < navm.vertices.size() &&
                        tri.v2 >= 0 && tri.v2 < navm.vertices.size())
                    {
                        navmTriangles.append(navm.vertices[tri.v0]);
                        navmTriangles.append(navm.vertices[tri.v1]);
                        navmTriangles.append(navm.vertices[tri.v2]);
                    }
                }
            }
        }
    }
    nifViewportWidget->setNavmeshData(navmTriangles);
    bool foundXcll = false;
    if (cell) {
        for (const auto& raw : cell->rawSubRecords) {
            if (raw.name == 'XCLL' && raw.data.size() >= 8) {
                const quint8* bytes = reinterpret_cast<const quint8*>(raw.data.constData());
                QVector3D ambient(bytes[0] / 255.0f, bytes[1] / 255.0f, bytes[2] / 255.0f);
                QVector3D dir(bytes[4] / 255.0f, bytes[5] / 255.0f, bytes[6] / 255.0f);
                QVector3D dirVec(0.4f, 1.0f, 0.3f);
                nifViewportWidget->setCellLighting(ambient, dir, dirVec);
                foundXcll = true;
                break;
            }
        }
    }
    if (!foundXcll) {
        nifViewportWidget->setDefaultLightingEnabled(true);
    }


    auto isEditorMarkerPath = [](const QString& mp) {
        if (mp.isEmpty())
            return true;
        static const QLatin1String kMarkerSubstrings[] = {
            QLatin1String("Markers/"),
            QLatin1String("Markers\\"),
            QLatin1String("InvisibleGeneric"),
            QLatin1String("Collision"),
            QLatin1String("marker_"),
            QLatin1String("_marker"),
            QLatin1String("fxemptynode"),
            QLatin1String("Primitives/"),
            QLatin1String("Primitives\\"),
            QLatin1String("AudioMarker"),
            QLatin1String("IdleMarker"),
            QLatin1String("NavCut"),
            QLatin1String("Occlusion"),
            QLatin1String("RoomBounds"),
            QLatin1String("PivotDummy"),
        };
        for (const QLatin1String& pat : kMarkerSubstrings) {
            if (mp.contains(pat, Qt::CaseInsensitive))
                return true;
        }
        return false;
    };

    const float cellCenterX = static_cast<float>(cx * kCellUnits + kCellUnits * 0.5);
    const float cellCenterY = static_cast<float>(cy * kCellUnits + kCellUnits * 0.5);
    const float nearLimit = static_cast<float>(kCellUnits * 1.6);
    constexpr int kMaxCellRefs = 350;
    QVector<ViewportCellRef> neighborRefs;

    for (int i = 0; i < coll.size(); ++i)
    {
        if (coll.getRecord(i).isDeleted()) continue;
        const auto& rec = coll.getRecord(i).get();

        bool isPrimary = false;
        bool isNeighbor = false;
        if (cellFormId == 0)
        {
            isPrimary = true;
        }
        else
        {
            const quint32 pCell = mData->parentCellOfRefr(rec.formId);
            if (pCell != 0 && pCell == cellFormId)
            {
                isPrimary = true;
            }
            else if (!isInterior && cell)
            {
                const qint32 gx = static_cast<qint32>(std::floor(rec.posX / kCellUnits));
                const qint32 gy = static_cast<qint32>(std::floor(rec.posY / kCellUnits));
                if (gx == cx && gy == cy)
                    isPrimary = true;
                else if (std::abs(gx - cx) <= 1 && std::abs(gy - cy) <= 1 && neighborRefs.size() < 150)
                    isNeighbor = true;
            }
        }
        if (isPrimary || isNeighbor)
        {
            const QString mp = mData->getModelPathForFormId(rec.baseId);
            if (isEditorMarkerPath(mp))
                continue;
            // On exterior cells, ignore far-off persistent worldspace refs when
            // centering the camera so one outlier ref can't orbit the viewport to emptiness.
            if (!isInterior && cell &&
                (std::abs(rec.posX - cellCenterX) > nearLimit || std::abs(rec.posY - cellCenterY) > nearLimit))
                continue;
            ViewportCellRef r;
            r.position = QVector3D(rec.posX, rec.posY, rec.posZ);
            r.enabled = !rec.initiallyDisabled;
            r.dataIndex = i;
            r.rotX = rec.rotX; r.rotY = rec.rotY; r.rotZ = rec.rotZ;
            r.scale = rec.scale;
            r.formId = rec.formId;
            r.baseFormId = rec.baseId;
            r.modelPath = mp;
            if (isPrimary)
            {
                cellRefs.append(r);
                avgPos += r.position;
                ++matchCount;
                if (cellRefs.size() >= kMaxCellRefs)
                    break;
            }
            else
            {
                neighborRefs.append(r);
            }
        }
    }
    for (int ni = 0; ni < neighborRefs.size() && cellRefs.size() < kMaxCellRefs; ++ni)
    {
        cellRefs.append(neighborRefs[ni]);
        if (matchCount == 0)
        {
            avgPos += neighborRefs[ni].position;
        }
    }
    if (matchCount == 0 && !cellRefs.isEmpty())
        matchCount = cellRefs.size();
    const auto& achrs = mData->getAchrCollection();
    for (int i = 0; i < achrs.size(); ++i)
    {
        if (achrs.getRecord(i).isDeleted()) continue;
        const auto& rec = achrs.getRecord(i).get();

        bool match = false;
        if (cellFormId == 0)
        {
            match = true;
        }
        else
        {
            const quint32 pCell = mData->parentCellOfRefr(rec.formId);
            if (pCell != 0 && pCell == cellFormId)
            {
                match = true;
            }
            else if (!isInterior && cell)
            {
                const qint32 gx = static_cast<qint32>(std::floor(rec.posX / kCellUnits));
                const qint32 gy = static_cast<qint32>(std::floor(rec.posY / kCellUnits));
                if (gx == cx && gy == cy)
                    match = true;
                else if (std::abs(gx - cx) <= 1 && std::abs(gy - cy) <= 1 && cellRefs.size() < 250)
                    match = true;
            }
        }
        if (match)
        {
            ViewportCellRef r;
            r.position = QVector3D(rec.posX, rec.posY, rec.posZ);
            r.enabled = !rec.initiallyDisabled;
            r.dataIndex = -2 - i;
            r.rotX = rec.rotX; r.rotY = rec.rotY; r.rotZ = rec.rotZ;
            r.scale = rec.scale;
            r.formId = rec.formId;
            r.baseFormId = rec.baseId;
            r.modelPath = mData->getModelPathForFormId(rec.baseId);
            cellRefs.append(r);
            avgPos += r.position;
            ++matchCount;
        }
    }

    nifViewportWidget->setCellReferences(cellRefs);
    if (!isInterior && cell)
    {
        const float cellGroundZ = nifViewportWidget->terrainHeightAt(cellCenterX, cellCenterY, -99999.0f);
        QVector3D surfaceAvg(0.0f, 0.0f, 0.0f);
        int surfaceCount = 0;
        for (const ViewportCellRef& r : cellRefs)
        {
            if (!r.enabled)
                continue;
            // Ignore submerged/under-terrain placeholders (e.g. z = -30000) so the
            // exterior overview camera stays framed on the surface above terrain.
            if (cellGroundZ > -99998.0f && std::abs(r.position.z() - cellGroundZ) > kCellUnits)
                continue;
            surfaceAvg += r.position;
            ++surfaceCount;
        }
        if (surfaceCount > 0)
            nifViewportWidget->focusOnReference(surfaceAvg / static_cast<float>(surfaceCount));
        else if (cellGroundZ > -99998.0f)
            nifViewportWidget->focusOnReference(QVector3D(cellCenterX, cellCenterY, cellGroundZ));
        else if (matchCount > 0)
            nifViewportWidget->focusOnReference(avgPos / static_cast<float>(matchCount));
    }
    else if (matchCount > 0)
    {
        avgPos /= static_cast<float>(matchCount);
        nifViewportWidget->focusOnReference(avgPos);
    }
    updateStatus(tr("Cell 0x%1: loaded %2 reference(s)")
        .arg(cellFormId, 8, 16, QChar('0')).arg(cellRefs.size()));
}

void MainWindow::deleteViewportSelection()
{
    if (!mData || !nifViewportWidget) return;
    QVector<int> indices = nifViewportWidget->selectedRefIndices();
    if (indices.isEmpty() && nifViewportWidget->selectedRefIndex() >= 0)
        indices.append(nifViewportWidget->selectedRefIndex());
    if (indices.isEmpty()) return;

    auto& coll = mData->getRefrCollection();
    auto& achrs = mData->getAchrCollection();
    const auto& cellRefs = nifViewportWidget->cellReferencesList();
    QStringList refrIds;
    QStringList achrIds;
    for (int idx : indices) {
        if (idx >= 0 && idx < cellRefs.size()) {
            int dIdx = cellRefs[idx].dataIndex;
            if (dIdx >= 0 && dIdx < coll.size()) {
                refrIds.append(coll.getRecord(dIdx).get().editorId);
            } else if (dIdx < -1) {
                int aIdx = -dIdx - 2;
                if (aIdx >= 0 && aIdx < achrs.size()) {
                    achrIds.append(achrs.getRecord(aIdx).get().editorId);
                }
            }
        }
    }
    if (refrIds.isEmpty() && achrIds.isEmpty()) return;

    for (const QString& eid : refrIds) {
        coll.removeRecordWithUndo(eid, mUndoStack);
    }
    for (const QString& eid : achrIds) {
        achrs.removeRecordWithUndo(eid, mUndoStack);
    }

    nifViewportWidget->clearSelection();
    if (mLoadedCellFormId != 0) {
        loadCellIntoViewport(mLoadedCellFormId);
    }
    updateStatus(tr("Deleted %1 reference(s)").arg(refrIds.size() + achrIds.size()));
}

void MainWindow::editReferenceByDataIndex(int dataIndex)
{
    if (!mData) return;
    if (dataIndex >= 0)
    {
        auto& refrs = mData->getRefrCollection();
        if (dataIndex >= refrs.size()) return;
        const auto& ref = refrs.getRecord(dataIndex).get();

        auto session = std::make_unique<openck::TypedRecordEditSession<RefrRecord>>(
            &refrs, dataIndex, mData->getUndoStack(), QStringLiteral("Edit Placed Reference"));
        openck::QtFormDialogManager::instance().openOrFocus(
            QStringLiteral("0x%1").arg(ref.formId, 8, 16, QChar('0')),
            QStringLiteral("REFR"),
            std::move(session),
            this,
            mData);
    }
    else if (dataIndex < -1)
    {
        const int achrIdx = -dataIndex - 2;
        auto& achrs = mData->getAchrCollection();
        if (achrIdx >= achrs.size()) return;
        const auto& ref = achrs.getRecord(achrIdx).get();

        auto session = std::make_unique<openck::TypedRecordEditSession<AchrRecord>>(
            &achrs, achrIdx, mData->getUndoStack(), QStringLiteral("Edit Actor Reference"));
        openck::QtFormDialogManager::instance().openOrFocus(
            QStringLiteral("0x%1").arg(ref.formId, 8, 16, QChar('0')),
            QStringLiteral("ACHR"),
            std::move(session),
            this,
            mData);
    }
}

void MainWindow::onObjectDroppedIntoCell(quint32 baseFormId, const QString& baseEditorId, const QVector3D& worldPos)
{
    if (!mData || !nifViewportWidget) return;
    if (mLoadedCellFormId == 0) {
        const auto& cells = mData->getCellCollection();
        if (cells.size() > 0) {
            mLoadedCellFormId = cells.getRecord(0).get().formId;
        } else {
            updateStatus(tr("Cannot drop object: No cell is currently loaded. Open a cell in Cell View first."));
            return;
        }
    }

    auto& coll = mData->getRefrCollection();
    auto* table = qobject_cast<IdTable*>(mData->getTableModel(CkId::Type_Refr_));

    quint32 newFormId = 0;
    try {
        newFormId = mData->createNewRecord(CkId::Type_Refr_, QString());
    } catch (...) {
        return;
    }
    if (newFormId == 0) return;

    RefrRecord newRef;
    newRef.blank();
    newRef.formId = newFormId;
    newRef.editorId = QStringLiteral("REFR_%1").arg(newFormId, 8, 16, QChar('0')).toUpper();
    newRef.baseId = baseFormId;
    // Sample terrain elevation if placed on landscape
    float groundZ = 0.0f;
    const auto& lands = mData->getLandCollection();
    int dropCellX = static_cast<int>(std::floor(worldPos.x() / 4096.0f));
    int dropCellY = static_cast<int>(std::floor(worldPos.y() / 4096.0f));
    for (int l = 0; l < lands.size(); ++l) {
        const auto& land = lands.getRecord(l).get();
        if (land.cellX == dropCellX && land.cellY == dropCellY && land.hasHeightData) {
            float relX = (worldPos.x() - dropCellX * 4096.0f) / 4096.0f;
            float relY = (worldPos.y() - dropCellY * 4096.0f) / 4096.0f;
            groundZ = land.sampleHeight(relX, relY);
            break;
        }
    }

    newRef.posX = worldPos.x();
    newRef.posY = worldPos.y();
    newRef.posZ = (worldPos.z() == 0.0f && groundZ != 0.0f) ? groundZ : worldPos.z();
    newRef.rotX = 0.0f;
    newRef.rotY = 0.0f;
    newRef.rotZ = 0.0f;
    newRef.scale = 1.0f;
    newRef.initiallyDisabled = false;

    const int appendIdx = coll.getAppendIndex(newRef.editorId, CkId::Type_Refr_);
    Record<RefrRecord> rec(State_ModifiedOnly, nullptr, &newRef);

    if (table && mUndoStack) {
        auto* cmd = new AddRecordCommand(table, &coll, appendIdx, rec,
            QStringLiteral("Place %1 in Cell").arg(baseEditorId.isEmpty() ? QStringLiteral("Object") : baseEditorId));
        mUndoStack->push(cmd);
    } else {
        coll.insertRecord(rec, appendIdx, CkId::Type_Refr_);
    }

    mData->setRefrParentCell(newFormId, mLoadedCellFormId);

    loadCellIntoViewport(mLoadedCellFormId);
    int newIdx = coll.searchId(newRef.editorId);
    if (newIdx >= 0) {
        nifViewportWidget->setSelectedRefByDataIndex(newIdx);
    }
    updateStatus(tr("Placed %1 (0x%2) in cell at (%3, %4, %5)")
        .arg(baseEditorId.isEmpty() ? QStringLiteral("Object") : baseEditorId)
        .arg(newFormId, 8, 16, QChar('0'))
        .arg(worldPos.x(), 0, 'f', 1)
        .arg(worldPos.y(), 0, 'f', 1)
        .arg(worldPos.z(), 0, 'f', 1));
}
