// OpenCK v3.0 M28: full end-to-end creator acceptance test.
// Builds a brand-new standalone TES5 creator project from scratch using the real
// M25/M26 authoring tools, verifies NavMeshGenerator terrain baking, exports it
// via GameExporter, audits the zero-Qt exported folder and runs the exported
// executable with an isolated PATH. A second compact TES3 creator export smoke
// exercises the same zero-Qt export/run path for Morrowind-format projects.
#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "src/model/doc/document.hpp"
#include "src/model/game/gameexporter.hpp"
#include "src/model/game/gameownershipguard.hpp"
#include "src/model/game/gameproject.hpp"
#include "src/model/game/gametemplate.hpp"
#include "src/model/tools/navmeshgenerator.hpp"
#include "src/model/tools/terrainedit.hpp"
#include "src/model/tools/worldauthoring.hpp"
#include "src/model/tools/worldspacebuilder.hpp"
#include "src/model/world/data.hpp"
#include "src/model/world/idcollection.hpp"
#include "src/model/world/record.hpp"

#include "data/zipreader.hpp"
#include "libs/files/esm/cellrecord.hpp"
#include "libs/files/esm/doorrecord.hpp"
#include "libs/files/esm/landrecord.hpp"
#include "libs/files/esm/ltexrecord.hpp"
#include "libs/files/esm/refrecord.hpp"
#include "libs/files/esm/statrecord.hpp"
#include "libs/files/esm/tes3record.hpp"
#include "logger.hpp"

namespace {

struct E2eRoot
{
    QString path;

    E2eRoot()
    {
        path = QDir(QDir::tempPath()).filePath(QStringLiteral("openck_m28_e2e"));
        QDir(path).removeRecursively();
        QDir().mkpath(path);
    }
    ~E2eRoot() { QDir(path).removeRecursively(); }
};

struct ProcessResult
{
    int exitCode = -1;
    bool normalExit = false;
    QString out;
    QString err;
    QString error;
};

ProcessResult runIsolated(const QString& exePath, const QStringList& args, const QString& workDir, int timeoutMs)
{
    ProcessResult result;
    QProcessEnvironment env;
    env.insert(QStringLiteral("PATH"), QStringLiteral("C:\\Windows\\System32"));
    env.insert(QStringLiteral("SystemRoot"), QStringLiteral("C:\\Windows"));
    QProcess process;
    process.setWorkingDirectory(workDir);
    process.setProcessEnvironment(env);
    process.start(exePath, args);
    if (!process.waitForStarted(15000)) {
        result.error = QStringLiteral("failed to start '%1': %2").arg(exePath, process.errorString());
        return result;
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(5000);
        result.error = QStringLiteral("'%1' timed out").arg(exePath);
        result.out = QString::fromLocal8Bit(process.readAllStandardOutput());
        result.err = QString::fromLocal8Bit(process.readAllStandardError());
        return result;
    }
    result.normalExit = (process.exitStatus() == QProcess::NormalExit);
    result.exitCode = process.exitCode();
    result.out = QString::fromLocal8Bit(process.readAllStandardOutput());
    result.err = QString::fromLocal8Bit(process.readAllStandardError());
    return result;
}

bool isProhibitedExportFile(const QString& fileName)
{
    const QString lower = fileName.trimmed().toLower();
    if (lower == QLatin1String("opengl32sw.dll"))
        return true;
    if (!lower.endsWith(QLatin1String(".dll")))
        return false;
    return lower.startsWith(QLatin1String("qt6"))
        || lower.startsWith(QLatin1String("qt5"))
        || lower.startsWith(QLatin1String("qtadvanceddocking"));
}

bool isProhibitedExportDir(const QString& dirName)
{
    static const QStringList kDirs = {
        QStringLiteral("platforms"),
        QStringLiteral("styles"),
        QStringLiteral("imageformats"),
        QStringLiteral("tls"),
    };
    return kDirs.contains(dirName.trimmed().toLower());
}

QString verifyExportHygiene(const QString& exportDir, const QString& slug, const QString& pluginFileName,
                            bool expectPortableZip)
{
    const QDir root(exportDir);
    if (!root.exists())
        return QStringLiteral("export directory missing: %1").arg(exportDir);
    if (!QDir(root.filePath(QStringLiteral("Data"))).exists())
        return QStringLiteral("export Data directory missing");
    if (!QFileInfo::exists(root.filePath(QStringLiteral("Data/") + pluginFileName)))
        return QStringLiteral("exported plugin missing from Data: %1").arg(pluginFileName);
    if (!QFileInfo::exists(root.filePath(slug + QStringLiteral(".exe"))))
        return QStringLiteral("exported exe missing: %1.exe").arg(slug);
    if (!QFileInfo::exists(root.filePath(QStringLiteral("game.json"))))
        return QStringLiteral("exported game.json missing");
    if (expectPortableZip && !QFileInfo::exists(root.filePath(slug + QStringLiteral("_portable.zip"))))
        return QStringLiteral("portable zip missing");

    const QFileInfoList rootEntries =
        root.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo& entry : rootEntries) {
        const QString name = entry.fileName();
        if (entry.isDir()) {
            if (name.compare(QLatin1String("Data"), Qt::CaseInsensitive) != 0)
                return QStringLiteral("unexpected exported root directory: %1").arg(name);
            continue;
        }
        const QString lower = name.toLower();
        if (isProhibitedExportFile(name))
            return QStringLiteral("prohibited Qt/software GL file in export root: %1").arg(name);
        const bool allowed = lower == (slug + QStringLiteral(".exe")).toLower()
            || lower == QLatin1String("game.json")
            || (expectPortableZip && lower == (slug + QStringLiteral("_portable.zip")).toLower())
            || lower == QLatin1String("vcruntime140.dll")
            || lower == QLatin1String("vcruntime140_1.dll")
            || lower == QLatin1String("concrt140.dll")
            || lower == QLatin1String("soft_oal.dll")
            || (lower.startsWith(QLatin1String("msvcp140")) && lower.endsWith(QLatin1String(".dll")));
        if (!allowed)
            return QStringLiteral("unexpected file in exported root: %1").arg(name);
    }

    QDirIterator files(exportDir, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        files.next();
        if (isProhibitedExportFile(files.fileName()))
            return QStringLiteral("prohibited Qt/software GL file in export: %1").arg(files.filePath());
    }
    QDirIterator dirs(exportDir, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                      QDirIterator::Subdirectories);
    while (dirs.hasNext()) {
        dirs.next();
        if (isProhibitedExportDir(dirs.fileName()))
            return QStringLiteral("prohibited Qt plugin directory in export: %1").arg(dirs.filePath());
    }
    return QString();
}

bool readGameJson(const QString& path, QJsonObject* out, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("cannot open %1").arg(path);
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        *error = QStringLiteral("invalid game.json: %1").arg(parseError.errorString());
        return false;
    }
    *out = doc.object();
    return true;
}

bool validateExitPose(const QString& path, const QString& expectedCell, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("exit pose file missing: %1").arg(path);
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        *error = QStringLiteral("invalid exit pose JSON: %1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("cell")).toString() != expectedCell) {
        *error = QStringLiteral("exit pose cell '%1' != '%2'")
                     .arg(obj.value(QStringLiteral("cell")).toString(), expectedCell);
        return false;
    }
    if (!obj.value(QStringLiteral("gridX")).isDouble() || !obj.value(QStringLiteral("gridY")).isDouble()) {
        *error = QStringLiteral("exit pose missing grid coordinates");
        return false;
    }
    for (const QString& key : { QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z"),
                                QStringLiteral("yaw"), QStringLiteral("pitch") }) {
        const QJsonValue val = obj.value(key);
        if (!val.isDouble() || !std::isfinite(val.toDouble())) {
            *error = QStringLiteral("exit pose field '%1' is missing or non-finite").arg(key);
            return false;
        }
    }
    return true;
}

const RawSubRecord* findRawSub(const RefrRecord& ref, NAME name)
{
    for (const RawSubRecord& raw : ref.rawSubRecords)
        if (raw.name == name)
            return &raw;
    return nullptr;
}

const RefrRecord* findRefrByFormId(const Data& data, quint32 formId)
{
    const IdCollection<RefrRecord>& refs = data.getRefrCollection();
    for (int i = 0; i < refs.size(); ++i) {
        if (!refs.getRecord(i).isDeleted() && refs.getRecord(i).get().formId == formId)
            return &refs.getRecord(i).get();
    }
    return nullptr;
}

int navMeshTriangleCountForCenterLand(Data& data)
{
    const IdCollection<LandRecord>& lands = data.getLandCollection();
    const LandRecord* center = nullptr;
    for (int i = 0; i < lands.size(); ++i) {
        const LandRecord& land = lands.getRecord(i).get();
        if (!lands.getRecord(i).isDeleted() && land.cellX == 0 && land.cellY == 0 && land.hasHeightData) {
            center = &land;
            break;
        }
    }
    if (center == nullptr)
        return 0;
    QVector<float> heights;
    WorldTerrainEditor::decodeLandHeights(*center, heights);
    if (heights.size() != 33 * 33)
        return 0;
    QVector<QVector3D> verts;
    verts.reserve(33 * 33);
    const float step = 4096.0f / 32.0f;
    for (int y = 0; y < 33; ++y) {
        for (int x = 0; x < 33; ++x) {
            verts.append(QVector3D(x * step, heights[y * 33 + x], -y * step));
        }
    }
    QVector<unsigned int> indices;
    indices.reserve(32 * 32 * 6);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            const unsigned int v00 = static_cast<unsigned int>(y * 33 + x);
            const unsigned int v10 = v00 + 1u;
            const unsigned int v01 = v00 + 33u;
            const unsigned int v11 = v01 + 1u;
            indices << v00 << v10 << v01 << v10 << v11 << v01;
        }
    }
    NavMeshGenerator generator;
    const NavMeshGenerator::NavMesh mesh = generator.generateFromVertices(verts, indices);
    return mesh.triangles.size();
}

} // namespace

class TestCreatorE2E : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testCreatorAcceptance();
};

void TestCreatorE2E::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
}

void TestCreatorE2E::testCreatorAcceptance()
{
    E2eRoot root;
    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };

    // ---------------------------------------------------------------------
    // Part 1: brand-new standalone TES5 creator project built from scratch
    // with the M25/M26 authoring tools, NavMesh bake, export and isolated run.
    // ---------------------------------------------------------------------
    const QString tes5Root = root.path + QStringLiteral("/tes5");
    const QString tes5DataDir = tes5Root + QStringLiteral("/Data");
    const QString tes5ExportDir = root.path + QStringLiteral("/tes5_export");
    const QString tes5PluginPath = tes5DataDir + QStringLiteral("/M28_TES5_E2E.esm");
    QVERIFY(QDir().mkpath(tes5DataDir));

    QString roadCellsInfo;
    int scatterCount = 0;
    int navTriangles = 0;
    int exportedAssets = 0;
    qint64 exportedExeBytes = 0;
    QString tes5ExteriorCellEditorId;

    {
        FilePaths paths;
        paths.dataDir.setPath(tes5DataDir);
        paths.programDir.setPath(tes5Root);
        NewPluginOptions pluginOptions;
        pluginOptions.game = GameFormat::Game::Skyrim;
        pluginOptions.author = QStringLiteral("OpenCK M28 E2E");
        Document document(QStringList(), tes5PluginPath, true, pluginOptions, paths);
        Data& data = document.getData();

        QString meshError;
        const QStringList generatedMeshes =
            GameTemplate::ensureStarterMeshes(tes5DataDir, GameTemplateKind::FantasyRpgStarter, &meshError);
        QVERIFY2(!generatedMeshes.isEmpty(), qPrintable(meshError));

        auto addLtex = [&](const QString& editorId) -> bool {
            LtexRecord ltex;
            ltex.blank();
            ltex.editorId = editorId;
            ltex.formId = data.createNewRecord(CkId::Type_Ltex_, editorId);
            ltex.iconPath.clear();
            return data.addLtex(ltex);
        };
        QVERIFY(addLtex(QStringLiteral("M28_GroundLtex")));
        QVERIFY(addLtex(QStringLiteral("M28_RoadLtex")));

        NewWorldspaceOptions wsOptions;
        wsOptions.editorId = QStringLiteral("M28_TES5_World");
        wsOptions.displayName = QStringLiteral("M28 TES5 World");
        wsOptions.format = WorldspaceFormat::Tes5SkyrimSe;
        wsOptions.gridSize = 3;
        wsOptions.baseGroundHeight = 256.0f;
        wsOptions.waterHeight = 0.0f;
        wsOptions.defaultGroundLtex = QStringLiteral("M28_GroundLtex");
        wsOptions.profile = StarterHeightProfile::GentleHills;
        NewWorldspaceResult wsResult;
        QVERIFY2(WorldspaceBuilder::createWorldspace(data, wsOptions, &wsResult),
                 qPrintable(wsResult.error));
        QCOMPARE(wsResult.cellGrids.size(), 9);
        QCOMPARE(wsResult.cellFormIds.size(), 9);
        QCOMPARE(wsResult.landFormIds.size(), 9);
        quint32 centerCellFormId = 0;
        for (int i = 0; i < wsResult.cellGrids.size(); ++i) {
            if (wsResult.cellGrids.at(i).first == 0 && wsResult.cellGrids.at(i).second == 0) {
                centerCellFormId = wsResult.cellFormIds.at(i);
                break;
            }
        }
        QVERIFY(centerCellFormId != 0);
        tes5ExteriorCellEditorId = QStringLiteral("M28_TES5_World_Cell_0_0");
        QCOMPARE(data.cellsInWorldspace(wsResult.worldspaceFormId).size(), 9);

        // Paint a curved road crossing cell borders (negative X/Y into positive cells).
        const QVector<QPointF> roadPoints = {
            QPointF(-1800.0, -1400.0),
            QPointF(-300.0, 700.0),
            QPointF(1700.0, 1500.0),
            QPointF(3500.0, -600.0),
            QPointF(5600.0, 1200.0),
        };
        RoadPaintResult roadResult;
        QVERIFY2(paintRoadPath(data, wsOptions.editorId, roadPoints, 220.0f, 170.0f, true,
                               QStringLiteral("M28_RoadLtex"), nullptr, &roadResult),
                 qPrintable(roadResult.error));
        QVERIFY(roadResult.ok);
        QVERIFY(roadResult.editedCellCount >= 2);
        QVERIFY(roadResult.paintedTileCount > 0);

        // Scatter real props onto the terrain.
        StatRecord propBase;
        propBase.blank();
        propBase.editorId = QStringLiteral("M28_ScatterPillar");
        propBase.formId = data.createNewRecord(CkId::Type_Stat_, propBase.editorId);
        propBase.modelPath = QStringLiteral("meshes/openck_starter/pillar.nif");
        QVERIFY(data.addStat(propBase));
        QVector<BaseObjectRef> scatterBases;
        scatterBases.append(BaseObjectRef{ 0, QStringLiteral("M28_ScatterPillar") });
        ScatterPropsOptions scatterOptions;
        scatterOptions.count = 12;
        scatterOptions.seed = 0x28E2Eull;
        scatterOptions.radius = 1300.0f;
        scatterOptions.minSpacing = 180.0f;
        scatterOptions.minScale = 0.8f;
        scatterOptions.maxScale = 1.2f;
        ScatterPropsResult scatterResult;
        QVERIFY2(scatterProps(data, wsOptions.editorId, 700.0f, 700.0f, scatterBases, scatterOptions,
                              nullptr, &scatterResult),
                 qPrintable(scatterResult.error));
        QCOMPARE(scatterResult.placedCount, 12);
        scatterCount = scatterResult.placedCount;

        // Interior cell + floor ref + door base + exterior/interior door refs.
        StatRecord floorBase;
        floorBase.blank();
        floorBase.editorId = QStringLiteral("M28_InteriorFloor");
        floorBase.formId = data.createNewRecord(CkId::Type_Stat_, floorBase.editorId);
        floorBase.modelPath = QStringLiteral("meshes/openck_starter/keep_floor.nif");
        QVERIFY(data.addStat(floorBase));

        CellRecord interiorCell;
        interiorCell.blank();
        interiorCell.editorId = QStringLiteral("M28_TES5_Interior");
        interiorCell.formId = data.createNewRecord(CkId::Type_Cel_, interiorCell.editorId);
        interiorCell.cellName = QStringLiteral("M28 TES5 Interior");
        interiorCell.hasFull = true;
        interiorCell.hasData = true;
        interiorCell.flags = 1;
        QVERIFY(data.addCell(interiorCell));
        const quint32 interiorCellFormId = interiorCell.formId;

        RefrRecord floorRef;
        floorRef.blank();
        floorRef.formId = data.createNewRecord(CkId::Type_Refr_, QString());
        floorRef.editorId = QStringLiteral("M28_InteriorFloorRef");
        floorRef.baseId = floorBase.formId;
        floorRef.scale = 1.0f;
        QVERIFY(data.addRef(floorRef));
        data.setRefrParentCell(floorRef.formId, interiorCellFormId);

        DoorRecord doorBase;
        doorBase.blank();
        doorBase.editorId = QStringLiteral("M28_TES5_Door");
        doorBase.formId = data.createNewRecord(CkId::Type_Door_, doorBase.editorId);
        doorBase.modelPath = QStringLiteral("meshes/openck_starter/door_arch.nif");
        doorBase.hasEdid = true;
        data.getDoorCollection().add(doorBase);

        float gateZ = 256.0f;
        const IdCollection<LandRecord>& lands = data.getLandCollection();
        for (int i = 0; i < lands.size(); ++i) {
            const LandRecord& land = lands.getRecord(i).get();
            if (land.cellX == 0 && land.cellY == 0 && land.hasHeightData) {
                gateZ = land.sampleHeight(2600.0f / 4096.0f, 900.0f / 4096.0f);
                break;
            }
        }
        RefrRecord exteriorDoor;
        exteriorDoor.blank();
        exteriorDoor.formId = data.createNewRecord(CkId::Type_Refr_, QString());
        exteriorDoor.editorId = QStringLiteral("M28_ExteriorDoorRef");
        exteriorDoor.baseId = doorBase.formId;
        exteriorDoor.posX = 2600.0f;
        exteriorDoor.posY = 900.0f;
        exteriorDoor.posZ = gateZ;
        exteriorDoor.scale = 1.0f;
        QVERIFY(data.addRef(exteriorDoor));
        data.setRefrParentCell(exteriorDoor.formId, centerCellFormId);

        RefrRecord interiorDoor;
        interiorDoor.blank();
        interiorDoor.formId = data.createNewRecord(CkId::Type_Refr_, QString());
        interiorDoor.editorId = QStringLiteral("M28_InteriorDoorRef");
        interiorDoor.baseId = doorBase.formId;
        interiorDoor.posX = 0.0f;
        interiorDoor.posY = 200.0f;
        interiorDoor.posZ = 0.0f;
        interiorDoor.scale = 1.0f;
        QVERIFY(data.addRef(interiorDoor));
        data.setRefrParentCell(interiorDoor.formId, interiorCellFormId);

        DoorLinkOptions linkOptions;
        linkOptions.arrivalOffset = 128.0f;
        linkOptions.bidirectional = true;
        DoorLinkResult linkResult;
        QVERIFY2(linkDoorsBidirectional(data,
                                        DoorRef{ centerCellFormId, exteriorDoor.formId, {}, -1 },
                                        DoorRef{ interiorCellFormId, interiorDoor.formId, {}, -1 },
                                        linkOptions, nullptr, &linkResult),
                 qPrintable(linkResult.error));
        QVERIFY(linkResult.ok);
        QCOMPARE(linkResult.aToB.targetRefFormId, interiorDoor.formId);
        QCOMPARE(linkResult.bToA.targetRefFormId, exteriorDoor.formId);
        const RefrRecord* extDoorRec = findRefrByFormId(data, exteriorDoor.formId);
        const RefrRecord* intDoorRec = findRefrByFormId(data, interiorDoor.formId);
        QVERIFY(extDoorRec != nullptr && intDoorRec != nullptr);
        QVERIFY(findRawSub(*extDoorRec, NAME('XTEL')) != nullptr);
        QVERIFY(findRawSub(*intDoorRec, NAME('XTEL')) != nullptr);
        QCOMPARE(findRawSub(*extDoorRec, NAME('XTEL'))->data.size(), 32);
        QCOMPARE(findRawSub(*intDoorRec, NAME('XTEL'))->data.size(), 32);

        // NavMeshGenerator must bake walkable triangles from the created LAND terrain.
        navTriangles = navMeshTriangleCountForCenterLand(data);
        QVERIFY(navTriangles > 0);
        roadCellsInfo = QStringLiteral("%1 cells/%2 texverts")
                            .arg(roadResult.editedCellCount)
                            .arg(roadResult.paintedTileCount);

        // Persist the standalone plugin.
        document.save(tes5PluginPath);
        QVERIFY(QFileInfo::exists(tes5PluginPath));
        QVERIFY(QFileInfo(tes5PluginPath).size() > 0);
    }

    GameProject project;
    project.title = QStringLiteral("M28 Creator E2E");
    project.slug = GameExporter::slugify(project.title);
    project.author = QStringLiteral("OpenCK M28 E2E");
    project.version = QStringLiteral("1.0.0");
    project.schemaFormat = GameFormat::Game::Skyrim;
    project.schemaName = QStringLiteral("Skyrim");
    project.genre = QStringLiteral("hybrid");
    project.workspaceDataDir = tes5DataDir;
    project.pluginFileName = QFileInfo(tes5PluginPath).fileName();
    project.startCell = tes5ExteriorCellEditorId;
    project.exportOutputDir = tes5ExportDir;
    QString saveError;
    QVERIFY2(project.saveToFile(GameProject::defaultManifestPath(tes5Root), &saveError), qPrintable(saveError));

    GameExportOptions exportOptions;
    exportOptions.pluginPath = tes5PluginPath;
    exportOptions.sourceDataDir = tes5DataDir;
    exportOptions.outputDir = tes5ExportDir;
    exportOptions.gameTitle = project.title;
    exportOptions.gameSlug = project.slug;
    exportOptions.author = project.author;
    exportOptions.version = project.version;
    exportOptions.startCell = tes5ExteriorCellEditorId;
    exportOptions.schemaName = QStringLiteral("TES5 / Skyrim SE"); // canonicalized to Skyrim
    exportOptions.genre = project.genre;
    exportOptions.bundleAssets = true;
    exportOptions.createPortableZip = true;
    const GameExportResult exportResult = GameExporter::exportGame(exportOptions, emptyScanner);
    QVERIFY2(exportResult.ok, qPrintable(exportResult.error));
    QVERIFY(exportResult.ownershipCheck.allowed);
    QCOMPARE(exportResult.ownershipCheck.requirement,
             GameOwnershipGuard::OwnershipRequirement::OriginalStandalone);
    QVERIFY(QFileInfo::exists(exportResult.exePath));
    QCOMPARE(QFileInfo(exportResult.exePath).fileName(), project.slug + QStringLiteral(".exe"));
    QVERIFY(QFileInfo::exists(exportResult.portableZipPath));
    exportedAssets = exportResult.assetsCopied;
    exportedExeBytes = QFileInfo(exportResult.exePath).size();

    const QString hygieneError =
        verifyExportHygiene(tes5ExportDir, project.slug, project.pluginFileName, true);
    QVERIFY2(hygieneError.isEmpty(), qPrintable(hygieneError));

    QJsonObject gameJson;
    QString jsonError;
    QVERIFY2(readGameJson(exportResult.gameJsonPath, &gameJson, &jsonError), qPrintable(jsonError));
    QCOMPARE(gameJson.value(QStringLiteral("formatVersion")).toInt(), 1);
    QCOMPARE(gameJson.value(QStringLiteral("title")).toString(), project.title);
    QCOMPARE(gameJson.value(QStringLiteral("slug")).toString(), project.slug);
    QCOMPARE(gameJson.value(QStringLiteral("plugin")).toString(), project.pluginFileName);
    QCOMPARE(gameJson.value(QStringLiteral("dataDir")).toString(), QStringLiteral("Data"));
    QCOMPARE(gameJson.value(QStringLiteral("startCell")).toString(), tes5ExteriorCellEditorId);
    QCOMPARE(gameJson.value(QStringLiteral("schema")).toString(), QStringLiteral("Skyrim"));
    QCOMPARE(gameJson.value(QStringLiteral("genre")).toString(), QStringLiteral("hybrid"));
    QVERIFY(!gameJson.value(QStringLiteral("requiresRetailOwnership")).toBool(true));
    QVERIFY(gameJson.value(QStringLiteral("requiredRetailMaster")).toString().isEmpty());

    // Portable zip contains the runnable game and zero prohibited files.
    {
        ZipReader zip(exportResult.portableZipPath);
        QVERIFY(zip.isValid());
        QVERIFY(zip.hasEntry(QStringLiteral("game.json")));
        QVERIFY(zip.hasEntry(project.slug + QStringLiteral(".exe")));
        QVERIFY(zip.hasEntry(QStringLiteral("Data/") + project.pluginFileName));
        QVERIFY(!zip.hasEntry(QStringLiteral("opengl32sw.dll")));
        QVERIFY(!zip.hasEntry(QStringLiteral("Qt6Core.dll")));
    }

    // Run the exported executable with an isolated PATH (System32 only).
    const QString exportedExe = exportResult.exePath;
    {
        const ProcessResult versionRes =
            runIsolated(exportedExe, { QStringLiteral("--version") }, tes5ExportDir, 15000);
        QVERIFY2(versionRes.error.isEmpty(), qPrintable(versionRes.error));
        QVERIFY2(versionRes.normalExit && versionRes.exitCode == 0,
                 qPrintable(QStringLiteral("--version failed code=%1 out=%2 err=%3")
                                .arg(versionRes.exitCode)
                                .arg(versionRes.out, versionRes.err)));
        QCOMPARE(versionRes.out.trimmed(), QStringLiteral("openck_engine 3.0.0"));
    }
    {
        const QString poseRel = QStringLiteral("exit_pose.json");
        const ProcessResult runRes = runIsolated(
            exportedExe,
            { QStringLiteral("--headless-load"), QStringLiteral("game.json"),
              QStringLiteral("--play-in-editor"), QStringLiteral("--exit-pose-file"), poseRel },
            tes5ExportDir, 120000);
        QVERIFY2(runRes.error.isEmpty(), qPrintable(runRes.error));
        if (runRes.exitCode != 0 || !runRes.out.contains(QStringLiteral("terrain_cells=9"))
            || !runRes.out.contains(QStringLiteral("grounded=1"))
            || !runRes.out.contains(QStringLiteral("fatal_errors=0 leaked=0"))) {
            qWarning().noquote() << "M28 TES5 exported game output:\n" << runRes.out << "\nstderr:\n" << runRes.err;
        }
        QVERIFY2(runRes.normalExit && runRes.exitCode == 0,
                 qPrintable(QStringLiteral("exported TES5 headless-load failed code=%1").arg(runRes.exitCode)));
        QVERIFY2(runRes.out.contains(QStringLiteral("openck_engine 3.0.0 --headless-load")),
                 qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("terrain_cells=9")), qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("grounded=1")), qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("fatal_errors=0 leaked=0")), qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("0 leaked bodies")), qPrintable(runRes.out));
        QString poseError;
        QVERIFY2(validateExitPose(QDir(tes5ExportDir).filePath(poseRel), tes5ExteriorCellEditorId, &poseError),
                 qPrintable(poseError));
    }

    std::printf("M28 TES5 creator e2e: cells=9/lands=9 road=%s scatter=%d nav_tris=%d export_assets=%d "
                "exe_bytes=%lld isolated_run=0 terrain_cells=9 grounded=1 fatal_errors=0 leaked_bodies=0 "
                "pose=valid qt_dlls=0 qt_plugin_dirs=0\n",
                roadCellsInfo.toLatin1().constData(), scatterCount, navTriangles, exportedAssets,
                static_cast<long long>(exportedExeBytes));
    std::fflush(stdout);

    // ---------------------------------------------------------------------
    // Part 2: compact TES3 / Morrowind creator template export + isolated run.
    // ---------------------------------------------------------------------
    {
        const QString tes3Root = root.path + QStringLiteral("/tes3");
        const QString tes3DataDir = tes3Root + QStringLiteral("/Data");
        const QString tes3ExportDir = root.path + QStringLiteral("/tes3_export");

        GameTemplateConfig templateCfg;
        templateCfg.kind = GameTemplateKind::FantasyRpgStarter;
        templateCfg.schemaFormat = GameFormat::Game::Morrowind;
        templateCfg.genre = QStringLiteral("rpg");
        templateCfg.gameTitle = QStringLiteral("M28 TES3 Smoke");
        templateCfg.author = QStringLiteral("OpenCK M28 E2E");
        templateCfg.outputDataDir = tes3DataDir;
        const GameTemplateResult templateRes = GameTemplate::createInDirectory(templateCfg);
        QVERIFY2(templateRes.ok, qPrintable(templateRes.error));
        QVERIFY(QFileInfo::exists(templateRes.pluginPath));
        QVERIFY(!templateRes.exteriorStartCellEditorId.isEmpty());
        QVERIFY(!templateRes.exteriorWorldEditorId.isEmpty());
        {
            QFile pluginFile(templateRes.pluginPath);
            QVERIFY(pluginFile.open(QIODevice::ReadOnly));
            const QByteArray bytes = pluginFile.readAll();
            QVERIFY(bytes.startsWith("TES3"));
            QVERIFY(bytes.contains(templateRes.exteriorStartCellEditorId.toLatin1()));
            QVERIFY(bytes.contains("DODT"));
            QVERIFY(bytes.contains("DNAM"));
            QVERIFY(bytes.contains("VHGT"));
        }

        GameExportOptions opts;
        opts.pluginPath = templateRes.pluginPath;
        opts.sourceDataDir = tes3DataDir;
        opts.outputDir = tes3ExportDir;
        opts.gameTitle = templateCfg.gameTitle;
        opts.gameSlug = GameExporter::slugify(templateCfg.gameTitle);
        opts.author = templateCfg.author;
        opts.version = QStringLiteral("1.0.0");
        opts.startCell = templateRes.exteriorStartCellEditorId;
        opts.schemaName = QStringLiteral("TES3 / Morrowind"); // canonicalized to Morrowind
        opts.genre = templateCfg.genre;
        opts.bundleAssets = true;
        opts.createPortableZip = false;
        const GameExportResult exp = GameExporter::exportGame(opts, emptyScanner);
        QVERIFY2(exp.ok, qPrintable(exp.error));
        QVERIFY(exp.ownershipCheck.allowed);
        QCOMPARE(exp.ownershipCheck.requirement,
                 GameOwnershipGuard::OwnershipRequirement::OriginalStandalone);

        const QString tes3HygieneError = verifyExportHygiene(
            tes3ExportDir, opts.gameSlug, QFileInfo(templateRes.pluginPath).fileName(), false);
        QVERIFY2(tes3HygieneError.isEmpty(), qPrintable(tes3HygieneError));

        QJsonObject tes3GameJson;
        QString tes3JsonError;
        QVERIFY2(readGameJson(exp.gameJsonPath, &tes3GameJson, &tes3JsonError), qPrintable(tes3JsonError));
        QCOMPARE(tes3GameJson.value(QStringLiteral("schema")).toString(), QStringLiteral("Morrowind"));
        QCOMPARE(tes3GameJson.value(QStringLiteral("plugin")).toString(),
                 QFileInfo(templateRes.pluginPath).fileName());
        QCOMPARE(tes3GameJson.value(QStringLiteral("startCell")).toString(),
                 templateRes.exteriorStartCellEditorId);
        QCOMPARE(tes3GameJson.value(QStringLiteral("genre")).toString(), QStringLiteral("rpg"));

        const ProcessResult versionRes =
            runIsolated(exp.exePath, { QStringLiteral("--version") }, tes3ExportDir, 15000);
        QVERIFY2(versionRes.error.isEmpty(), qPrintable(versionRes.error));
        QVERIFY2(versionRes.normalExit && versionRes.exitCode == 0,
                 qPrintable(QStringLiteral("TES3 --version failed code=%1 out=%2 err=%3")
                                .arg(versionRes.exitCode)
                                .arg(versionRes.out, versionRes.err)));
        QCOMPARE(versionRes.out.trimmed(), QStringLiteral("openck_engine 3.0.0"));

        const QString poseRel = QStringLiteral("exit_pose_tes3.json");
        const ProcessResult runRes = runIsolated(
            exp.exePath,
            { QStringLiteral("--headless-load"), QStringLiteral("game.json"),
              QStringLiteral("--play-in-editor"), QStringLiteral("--exit-pose-file"), poseRel },
            tes3ExportDir, 120000);
        if (runRes.error.size() || runRes.exitCode != 0 || !runRes.out.contains(QStringLiteral("terrain_cells=9"))
            || !runRes.out.contains(QStringLiteral("grounded=1"))
            || !runRes.out.contains(QStringLiteral("fatal_errors=0 leaked=0"))) {
            qWarning().noquote() << "M28 TES3 exported game output:\n"
                                 << runRes.out << "\nerror:" << runRes.error << "\nstderr:\n" << runRes.err;
        }
        QVERIFY2(runRes.error.isEmpty(), qPrintable(runRes.error));
        QVERIFY2(runRes.normalExit && runRes.exitCode == 0,
                 qPrintable(QStringLiteral("exported TES3 headless-load failed code=%1").arg(runRes.exitCode)));
        QVERIFY2(runRes.out.contains(QStringLiteral("terrain_cells=9")), qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("grounded=1")), qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("fatal_errors=0 leaked=0")), qPrintable(runRes.out));
        QVERIFY2(runRes.out.contains(QStringLiteral("0 leaked bodies")), qPrintable(runRes.out));
        QString poseError;
        QVERIFY2(validateExitPose(QDir(tes3ExportDir).filePath(poseRel),
                                  templateRes.exteriorStartCellEditorId, &poseError),
                 qPrintable(poseError));

        std::printf("M28 TES3 creator export smoke: schema=Morrowind cells=9/lands=9 assets=%d "
                    "isolated_run=0 terrain_cells=9 grounded=1 fatal_errors=0 leaked_bodies=0 pose=valid "
                    "qt_dlls=0 qt_plugin_dirs=0\n",
                    exp.assetsCopied);
        std::fflush(stdout);
    }
}

QTEST_MAIN(TestCreatorE2E)
#include "test_creator_e2e.moc"
