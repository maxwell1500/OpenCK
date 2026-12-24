#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVector3D>

#include <cmath>

#include "controller/piecontroller.hpp"
#include "model/doc/document.hpp"
#include "model/tools/addrecordcommand.hpp"
#include "model/tools/undostack.hpp"
#include "model/world/data.hpp"
#include "model/world/idtable.hpp"

namespace
{

QString argumentAfter(const QStringList& args, const QString& flag)
{
    const int index = args.indexOf(flag);
    if (index < 0 || index + 1 >= args.size())
        return QString();
    return args.at(index + 1);
}

int argumentCount(const QStringList& args, const QString& flag)
{
    return args.count(flag);
}

} // namespace

class TestPieController : public QObject
{
    Q_OBJECT

private slots:
    void testLocateEngineBinary();
    void testCoordinateConversion();
    void testBuildArguments();
    void testExitPoseParsing();
    void testDocumentSnapshotStaging();
    void testHeadlessSubprocess();
};

void TestPieController::testLocateEngineBinary()
{
    const QString engine = PieController::locateEngineBinary();
    QVERIFY2(!engine.isEmpty(), "openck_engine binary should be found beside the test executable or in build output");
    QVERIFY2(QFileInfo::exists(engine), qPrintable(engine));
    QVERIFY(engine.contains(QStringLiteral("openck_engine"), Qt::CaseInsensitive));
}

void TestPieController::testCoordinateConversion()
{
    // Editor coordinates are Z-up game units (cm); engine coordinates are Y-up metres.
    const QVector3D engine = PieController::editorGameUnitsToEngineMeters(QVector3D(400.0f, -600.0f, 200.0f));
    QCOMPARE(engine.x(), 4.0f);
    QCOMPARE(engine.y(), 2.0f);
    QCOMPARE(engine.z(), 6.0f);

    const QVector3D back = PieController::engineMetersToEditorGameUnits(engine);
    QVERIFY(std::fabs(back.x() - 400.0f) < 1.0e-4f);
    QVERIFY(std::fabs(back.y() + 600.0f) < 1.0e-4f);
    QVERIFY(std::fabs(back.z() - 200.0f) < 1.0e-4f);

    const QVector3D zero = PieController::editorGameUnitsToEngineMeters(QVector3D(0.0f, 0.0f, 0.0f));
    QCOMPARE(zero, QVector3D(0.0f, 0.0f, 0.0f));
}

void TestPieController::testBuildArguments()
{
    PieLaunchRequest request;
    request.gamePath = QStringLiteral("C:/Temp/OpenCK_PIE/stage/pie_staged_plugin.esp");
    request.dataDir = QStringLiteral("C:/Games/Skyrim/Data");
    request.cellEditorId = QStringLiteral("Starter_SunforgeKeep");
    request.playInEditor = true;
    request.hasSpawn = true;
    request.editorPosition = QVector3D(100.0f, -200.0f, 300.0f); // engine: (1, 3, 2)
    request.includeAim = true;
    request.yawRadians = 0.5f;
    request.pitchRadians = -0.1f;
    request.masterPaths = { QStringLiteral("C:/Games/Skyrim/Data/Skyrim.esm"),
                            QStringLiteral("C:/Games/Skyrim/Data/Update.esm") };
    request.exitPoseFile = QStringLiteral("C:/Temp/OpenCK_PIE/exit_pose.json");

    const QStringList args = PieController::buildArguments(request);
    QVERIFY(args.size() >= 2);
    QCOMPARE(args.at(0), QStringLiteral("--game"));
    QCOMPARE(args.at(1), request.gamePath);
    QCOMPARE(argumentAfter(args, QStringLiteral("--cell")), request.cellEditorId);
    QVERIFY(args.contains(QStringLiteral("--play-in-editor")));
    QCOMPARE(argumentAfter(args, QStringLiteral("--data-dir")), request.dataDir);
    QCOMPARE(argumentAfter(args, QStringLiteral("--exit-pose-file")), request.exitPoseFile);
    QCOMPARE(argumentAfter(args, QStringLiteral("--lod-radius")), QStringLiteral("3"));
    QCOMPARE(argumentAfter(args, QStringLiteral("--view-distance")), QStringLiteral("200"));
    QCOMPARE(argumentAfter(args, QStringLiteral("--yaw")), QStringLiteral("0.5"));
    QCOMPARE(argumentAfter(args, QStringLiteral("--pitch")), QStringLiteral("-0.1"));
    QCOMPARE(argumentCount(args, QStringLiteral("--master")), 2);
    const int firstMaster = args.indexOf(QStringLiteral("--master"));
    QVERIFY(firstMaster >= 0 && firstMaster + 3 < args.size());
    QCOMPARE(args.at(firstMaster + 1), request.masterPaths.at(0));
    QCOMPARE(args.at(firstMaster + 3), request.masterPaths.at(1));

    const QString spawn = argumentAfter(args, QStringLiteral("--spawn"));
    const QStringList spawnParts = spawn.split(QLatin1Char(','));
    QCOMPARE(spawnParts.size(), 3);
    QVERIFY(std::fabs(spawnParts.at(0).toFloat() - 1.0f) < 1.0e-4f);
    QVERIFY(std::fabs(spawnParts.at(1).toFloat() - 3.0f) < 1.0e-4f);
    QVERIFY(std::fabs(spawnParts.at(2).toFloat() - 2.0f) < 1.0e-4f);

    PieLaunchRequest headless;
    headless.gamePath = QStringLiteral("C:/Projects/SunforgeTestGame/game.json");
    headless.headlessLoad = true;
    headless.playInEditor = true;
    headless.hasSpawn = false;
    headless.includeAim = false;
    headless.exitPoseFile = QStringLiteral("C:/Temp/exit.json");
    const QStringList headlessArgs = PieController::buildArguments(headless);
    QCOMPARE(headlessArgs.value(0), QStringLiteral("--headless-load"));
    QCOMPARE(headlessArgs.value(1), headless.gamePath);
    QVERIFY(headlessArgs.contains(QStringLiteral("--play-in-editor")));
    QVERIFY(!headlessArgs.contains(QStringLiteral("--game")));
    QVERIFY(!headlessArgs.contains(QStringLiteral("--spawn")));
    QVERIFY(!headlessArgs.contains(QStringLiteral("--yaw")));
    QVERIFY(!headlessArgs.contains(QStringLiteral("--pitch")));
    QCOMPARE(argumentAfter(headlessArgs, QStringLiteral("--exit-pose-file")), headless.exitPoseFile);
    PieLaunchRequest clampedView = request;
    clampedView.lodRadius = 12;
    clampedView.viewDistanceMeters = 999.0f;
    const QStringList clampedArgs = PieController::buildArguments(clampedView);
    QCOMPARE(argumentAfter(clampedArgs, QStringLiteral("--lod-radius")), QStringLiteral("8"));
    QCOMPARE(argumentAfter(clampedArgs, QStringLiteral("--view-distance")), QStringLiteral("600"));
}

void TestPieController::testExitPoseParsing()
{
    const QByteArray valid =
        "{\"cell\":\"Starter_SunforgeKeep\",\"gridX\":-2,\"gridY\":3,\"x\":1.25,\"y\":-0.5,\"z\":4.75,"
        "\"yaw\":0.5,\"pitch\":-0.1}";
    PieExitPose pose;
    QString error;
    QVERIFY2(PieController::parseExitPoseJson(valid, &pose, &error), qPrintable(error));
    QCOMPARE(pose.cell, QStringLiteral("Starter_SunforgeKeep"));
    QCOMPARE(pose.gridX, -2);
    QCOMPARE(pose.gridY, 3);
    QCOMPARE(pose.x, 1.25f);
    QCOMPARE(pose.y, -0.5f);
    QCOMPARE(pose.z, 4.75f);
    QCOMPARE(pose.yaw, 0.5f);
    QCOMPARE(pose.pitch, -0.1f);

    struct RejectCase
    {
        const char* name;
        QByteArray json;
    };
    const RejectCase rejects[] = {
        { "malformed", QByteArray("{not-json") },
        { "not_object", QByteArray("[1,2,3]") },
        { "missing_cell", QByteArray("{\"gridX\":0,\"gridY\":0,\"x\":0,\"y\":0,\"z\":0,\"yaw\":0,\"pitch\":0}") },
        { "missing_pitch", QByteArray("{\"cell\":\"C\",\"gridX\":0,\"gridY\":0,\"x\":0,\"y\":0,\"z\":0,\"yaw\":0}") },
        { "wrong_cell_type", QByteArray("{\"cell\":5,\"gridX\":0,\"gridY\":0,\"x\":0,\"y\":0,\"z\":0,\"yaw\":0,\"pitch\":0}") },
        { "wrong_x_type", QByteArray("{\"cell\":\"C\",\"gridX\":0,\"gridY\":0,\"x\":\"0\",\"y\":0,\"z\":0,\"yaw\":0,\"pitch\":0}") },
        { "fractional_grid", QByteArray("{\"cell\":\"C\",\"gridX\":1.5,\"gridY\":0,\"x\":0,\"y\":0,\"z\":0,\"yaw\":0,\"pitch\":0}") },
    };
    for (const RejectCase& rejectCase : rejects)
    {
        PieExitPose rejected;
        QString rejectError;
        QVERIFY2(!PieController::parseExitPoseJson(rejectCase.json, &rejected, &rejectError), rejectCase.name);
        QVERIFY2(!rejectError.isEmpty(), rejectCase.name);
    }

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString missingPath = dir.filePath(QStringLiteral("missing.json"));
    QVERIFY(!PieController::readExitPoseFile(missingPath, &pose, &error));
    QVERIFY(!error.isEmpty());

    const QString validPath = dir.filePath(QStringLiteral("pose.json"));
    QFile file(validPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(valid);
    file.close();
    error.clear();
    QVERIFY2(PieController::readExitPoseFile(validPath, &pose, &error), qPrintable(error));
    QCOMPARE(pose.cell, QStringLiteral("Starter_SunforgeKeep"));
    QCOMPARE(pose.gridY, 3);
}

void TestPieController::testDocumentSnapshotStaging()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(QDir().mkpath(temp.filePath(QStringLiteral("Data"))));

    FilePaths paths;
    paths.dataDir.setPath(temp.filePath(QStringLiteral("Data")));
    paths.programDir.setPath(temp.path());

    NewPluginOptions options;
    options.game = GameFormat::Game::Skyrim;
    options.author = QStringLiteral("PIE Test");
    options.masters = { MasterData(QStringLiteral("Skyrim.esm"), 123456) };

    const QString originalPath = temp.filePath(QStringLiteral("Data/unsaved_mod.esp"));
    Document document(QStringList(), originalPath, true, options, paths);
    Data& data = document.getData();

    GameSetting setting;
    setting.editorId = QStringLiteral("PIESnapshotGMST");
    setting.formId = data.createNewRecord(CkId::Type_Gmst, setting.editorId);
    auto& settings = data.getGameSettings();
    const int appendIndex = settings.getAppendIndex(setting.editorId, CkId::Type_Gmst);
    auto* table = qobject_cast<IdTable*>(data.getTableModel(CkId::Type_Gmst));
    QVERIFY(table != nullptr);
    Record<GameSetting> record(State_ModifiedOnly, nullptr, &setting);
    data.getUndoStack()->push(new AddRecordCommand(table, &settings, appendIndex, record, QStringLiteral("Add GMST")));
    QVERIFY(!data.getUndoStack()->isClean());

    const QString snapshotPath = temp.filePath(QStringLiteral("stage/pie_staged_plugin.esp"));
    QVERIFY(QDir().mkpath(QFileInfo(snapshotPath).absolutePath()));
    QString error;
    QVERIFY2(PieController::saveDocumentSnapshot(&document, snapshotPath, &error), qPrintable(error));
    QVERIFY(QFileInfo(snapshotPath).size() > 24);

    QFile snapshot(snapshotPath);
    QVERIFY(snapshot.open(QIODevice::ReadOnly));
    const QByteArray bytes = snapshot.readAll();
    QVERIFY(bytes.startsWith("TES4"));
    QVERIFY(bytes.contains("PIESnapshotGMST"));
    QVERIFY(bytes.contains("Skyrim.esm"));

    // Snapshotting must not mutate the document's save path, new-file flag or undo state.
    QCOMPARE(document.getSavePath(), originalPath);
    QVERIFY(document.isNewFile());
    QVERIFY(!data.getUndoStack()->isClean());
    QVERIFY(!QFileInfo::exists(originalPath));

    QVERIFY(!PieController::saveDocumentSnapshot(nullptr, snapshotPath, &error));
    QVERIFY(!error.isEmpty());
}

void TestPieController::testHeadlessSubprocess()
{
    QString gameJson = QStringLiteral("C:/Users/max/Projects/SunforgeTestGame/game.json");
    const QString envGame = qEnvironmentVariable("OPENCK_TEST_SUNFORGE_GAME");
    if (!envGame.isEmpty() && QFileInfo::exists(envGame))
        gameJson = envGame;
    if (!QFileInfo::exists(gameJson))
        QSKIP("SunforgeTestGame/game.json not found; skipping live PIE subprocess test");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString exitPosePath = dir.filePath(QStringLiteral("sunforge_exit_pose.json"));

    PieController controller;
    QStringList outputLines;
    connect(&controller, &PieController::outputLine, this, [&outputLines](const QString& line) {
        outputLines << line;
    });
    int exitCode = -99;
    QProcess::ExitStatus exitStatus = QProcess::CrashExit;
    bool finished = false;
    connect(&controller, &PieController::finished, this,
            [&exitCode, &exitStatus, &finished](int code, QProcess::ExitStatus status) {
        exitCode = code;
        exitStatus = status;
        finished = true;
    });
    PieExitPose emittedPose;
    bool poseEmitted = false;
    connect(&controller, &PieController::exitPoseReady, this, [&emittedPose, &poseEmitted](const PieExitPose& pose) {
        emittedPose = pose;
        poseEmitted = true;
    });

    PieLaunchRequest request;
    request.gamePath = gameJson;
    request.headlessLoad = true;
    request.playInEditor = true;
    request.hasSpawn = false;
    request.includeAim = false;
    request.exitPoseFile = exitPosePath;

    QString error;
    QVERIFY2(controller.start(request, &error), qPrintable(error));
    QTRY_VERIFY_WITH_TIMEOUT(finished, 120000);
    QVERIFY(exitStatus == QProcess::NormalExit);
    QCOMPARE(exitCode, 0);

    const QString captured = controller.capturedOutput();
    QVERIFY2(captured.contains(QStringLiteral("openck_engine")), qPrintable(captured));
    QVERIFY2(captured.contains(QStringLiteral("PASS")), qPrintable(captured));
    QVERIFY(!outputLines.isEmpty());
    QVERIFY(outputLines.join(QLatin1Char('\n')).contains(QStringLiteral("headless-load")));

    QVERIFY2(poseEmitted, "exitPoseReady signal was not emitted");
    QCOMPARE(emittedPose.cell, QStringLiteral("Starter_SunforgeKeep"));
    QCOMPARE(emittedPose.gridX, 0);
    QCOMPARE(emittedPose.gridY, 0);
    QVERIFY(std::isfinite(emittedPose.x));
    QVERIFY(std::isfinite(emittedPose.y));
    QVERIFY(std::isfinite(emittedPose.z));
    QVERIFY(std::isfinite(emittedPose.yaw));
    QVERIFY(std::isfinite(emittedPose.pitch));

    PieExitPose fromFile;
    error.clear();
    QVERIFY2(PieController::readExitPoseFile(exitPosePath, &fromFile, &error), qPrintable(error));
    QCOMPARE(fromFile.cell, emittedPose.cell);
    QCOMPARE(fromFile.x, emittedPose.x);
    QCOMPARE(fromFile.y, emittedPose.y);
    QCOMPARE(fromFile.z, emittedPose.z);
    QCOMPARE(fromFile.yaw, emittedPose.yaw);
    QCOMPARE(fromFile.pitch, emittedPose.pitch);
    QCOMPARE(controller.lastExitPose().cell, emittedPose.cell);
}

QTEST_GUILESS_MAIN(TestPieController)
#include "test_piecontroller.moc"
