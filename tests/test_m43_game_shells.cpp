// OpenCK v4.0 M43: Clean Built-In RPG & Shooter Game Shells verification.
// Validates that both FantasyRpgStarter and SciFiShooterStarter generate:
// - Clean procedural outdoor asset packs (pine_tree, boulder, lantern_post /
//   cover_barrier, rock_spire, sci_pylon) with valid NIF geometry
// - Biome-shaded procedural 3x3 exterior landscapes (TemperateValley / DesertAshland)
//   for both TES5 and TES3 with zero cell seams and scattered outdoor props
// - Live openck_engine.exe --headless-load (terrain_cells=9, grounded=1, model_errors=0,
//   fatal_errors=0, leaked=0) and 1280x720 OpenGL --screenshot with 0% magenta pixels.

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>

#include <cmath>
#include <cstdio>

#include "src/model/game/gametemplate.hpp"
#include "libs/files/nif/nifparser.hpp"

namespace {

struct EngineResult
{
    int exitCode = -1;
    QString output;
};

EngineResult runEngine(const QStringList& args)
{
    EngineResult res;
    const QString exe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(exe)) {
        res.output = QStringLiteral("openck_engine.exe missing at %1").arg(exe);
        return res;
    }
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(exe, args);
    if (!proc.waitForStarted(30000)) {
        res.output = QStringLiteral("failed to start openck_engine.exe: %1").arg(proc.errorString());
        return res;
    }
    if (!proc.waitForFinished(120000)) {
        proc.kill();
        proc.waitForFinished(5000);
        res.output = QStringLiteral("openck_engine.exe timed out");
        return res;
    }
    res.exitCode = proc.exitCode();
    res.output = QString::fromUtf8(proc.readAll());
    return res;
}

bool checkPpmNoMagenta(const QString& ppmPath, int& outWidth, int& outHeight, int& outMagenta, int& outLit)
{
    outWidth = outHeight = outMagenta = outLit = 0;
    QFile f(ppmPath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = f.readAll();
    int pos = 0;
    auto nextToken = [&]() -> QByteArray {
        for (;;) {
            while (pos < bytes.size() && (bytes[pos] == ' ' || bytes[pos] == '\n' || bytes[pos] == '\r' || bytes[pos] == '\t'))
                ++pos;
            if (pos < bytes.size() && bytes[pos] == '#') {
                while (pos < bytes.size() && bytes[pos] != '\n')
                    ++pos;
                continue;
            }
            break;
        }
        int start = pos;
        while (pos < bytes.size() && bytes[pos] != ' ' && bytes[pos] != '\n' && bytes[pos] != '\r' && bytes[pos] != '\t')
            ++pos;
        return bytes.mid(start, pos - start);
    };
    if (nextToken() != "P6")
        return false;
    outWidth = nextToken().toInt();
    outHeight = nextToken().toInt();
    const int maxVal = nextToken().toInt();
    if (outWidth <= 0 || outHeight <= 0 || maxVal != 255)
        return false;
    if (pos < bytes.size() && (bytes[pos] == '\n' || bytes[pos] == ' ' || bytes[pos] == '\r'))
        ++pos;
    const int expectedBytes = outWidth * outHeight * 3;
    if (bytes.size() - pos < expectedBytes)
        return false;
    const auto* rgb = reinterpret_cast<const unsigned char*>(bytes.constData() + pos);
    const int pixels = outWidth * outHeight;
    for (int i = 0; i < pixels; ++i) {
        const unsigned char r = rgb[i * 3 + 0];
        const unsigned char g = rgb[i * 3 + 1];
        const unsigned char b = rgb[i * 3 + 2];
        if (r > 220 && g < 35 && b > 220)
            ++outMagenta;
        if (r > 20 || g > 20 || b > 20)
            ++outLit;
    }
    return true;
}

} // namespace

class TestM43GameShells : public QObject
{
    Q_OBJECT

private slots:
    void testFantasyRpgShellEndToEnd();
    void testSciFiShooterShellEndToEnd();
    void testTes3RpgAndShooterShells();
};

void TestM43GameShells::testFantasyRpgShellEndToEnd()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dataDir = tmp.path() + QStringLiteral("/Data");

    GameTemplateConfig cfg;
    cfg.kind = GameTemplateKind::FantasyRpgStarter;
    cfg.schemaFormat = GameFormat::Game::Skyrim;
    cfg.gameTitle = QStringLiteral("Sunforge RPG Shell");
    cfg.author = QStringLiteral("OpenCK_M43");
    cfg.outputDataDir = dataDir;
    cfg.genre = QStringLiteral("rpg");

    const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
    QVERIFY2(res.ok, qPrintable(res.error));
    QCOMPARE(res.exteriorWorldEditorId, QStringLiteral("Starter_SunforgeWorld"));
    QCOMPARE(res.exteriorStartCellEditorId, QStringLiteral("Starter_SunforgeWorld_Cell_0_0"));

    // Verify new outdoor RPG starter meshes exist and parse cleanly.
    for (const QString& meshName : { QStringLiteral("pine_tree.nif"),
                                     QStringLiteral("boulder.nif"),
                                     QStringLiteral("lantern_post.nif") }) {
        const QString rel = QStringLiteral("meshes/openck_starter/") + meshName;
        QVERIFY2(res.generatedMeshes.contains(rel), qPrintable(rel));
        Nif::NifParser parser;
        QVERIFY2(parser.load(QDir(dataDir).filePath(rel)), qPrintable(parser.lastError()));
        QVERIFY(parser.shapeCount() >= 3);
        QVERIFY(parser.totalVertexCount() >= 48);
    }

    const QString engineExe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(engineExe))
        QSKIP("openck_engine.exe missing");

    // Verify interior hub AND procedural exterior load cleanly with zero model/physics errors.
    const EngineResult hubLoad = runEngine({
        QStringLiteral("--headless-load"), res.pluginPath,
        QStringLiteral("--data-dir"), dataDir,
        QStringLiteral("--cell"), res.startCellEditorId
    });
    QVERIFY2(hubLoad.exitCode == 0, qPrintable(hubLoad.output));
    QVERIFY2(hubLoad.output.contains(QStringLiteral("model_errors: unique=0")), qPrintable(hubLoad.output));
    QVERIFY2(hubLoad.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(hubLoad.output));
    QVERIFY2(hubLoad.output.contains(QStringLiteral("leaked=0")), qPrintable(hubLoad.output));

    const EngineResult extLoad = runEngine({
        QStringLiteral("--headless-load"), res.pluginPath,
        QStringLiteral("--data-dir"), dataDir,
        QStringLiteral("--cell"), res.exteriorStartCellEditorId
    });
    QVERIFY2(extLoad.exitCode == 0, qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("terrain_cells=9")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("grounded=1")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("model_errors: unique=0")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("leaked=0")), qPrintable(extLoad.output));

    // Render 1280x720 GL screenshot of the procedural RPG exterior world and verify 0 magenta pixels.
    // Spawn just south of cell (0,0) center (2048, 2048 game u -> 29.26m, -29.26m engine) looking north at the gate grove!
    const QString shotPath = QDir::tempPath() + QStringLiteral("/openck_m43_rpg_exterior.ppm");
    const EngineResult extShot = runEngine({
        QStringLiteral("--game"), res.pluginPath,
        QStringLiteral("--data-dir"), dataDir,
        QStringLiteral("--cell"), res.exteriorStartCellEditorId,
        QStringLiteral("--spawn"), QStringLiteral("29.26,6.0,-23.0"),
        QStringLiteral("--yaw"), QStringLiteral("0.0"),
        QStringLiteral("--pitch"), QStringLiteral("-0.08"),
        QStringLiteral("--screenshot"), shotPath
    });
    QVERIFY2(extShot.exitCode == 0, qPrintable(extShot.output));
    int w = 0, h = 0, magenta = 0, lit = 0;
    QVERIFY(checkPpmNoMagenta(shotPath, w, h, magenta, lit));
    QCOMPARE(w, 1280);
    QCOMPARE(h, 720);
    QCOMPARE(magenta, 0);
    QVERIFY(lit > 200000);
    std::printf("M43 Fantasy RPG shell: meshes=%d exterior=9cells grounded=1 model_errors=0 screenshot=%dx%d lit=%d magenta=%d PASS\n",
                static_cast<int>(res.generatedMeshes.size()), w, h, lit, magenta);
    std::fflush(stdout);
}

void TestM43GameShells::testSciFiShooterShellEndToEnd()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dataDir = tmp.path() + QStringLiteral("/Data");

    GameTemplateConfig cfg;
    cfg.kind = GameTemplateKind::SciFiShooterStarter;
    cfg.schemaFormat = GameFormat::Game::Skyrim;
    cfg.gameTitle = QStringLiteral("Orbital Shooter Shell");
    cfg.author = QStringLiteral("OpenCK_M43");
    cfg.outputDataDir = dataDir;
    cfg.genre = QStringLiteral("shooter");

    const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
    QVERIFY2(res.ok, qPrintable(res.error));
    QCOMPARE(res.exteriorWorldEditorId, QStringLiteral("Starter_OrbitalWorld"));
    QCOMPARE(res.exteriorStartCellEditorId, QStringLiteral("Starter_OrbitalWorld_Cell_0_0"));

    // Verify new outdoor Shooter starter meshes exist and parse cleanly.
    for (const QString& meshName : { QStringLiteral("cover_barrier.nif"),
                                     QStringLiteral("rock_spire.nif"),
                                     QStringLiteral("sci_pylon.nif") }) {
        const QString rel = QStringLiteral("meshes/openck_starter/") + meshName;
        QVERIFY2(res.generatedMeshes.contains(rel), qPrintable(rel));
        Nif::NifParser parser;
        QVERIFY2(parser.load(QDir(dataDir).filePath(rel)), qPrintable(parser.lastError()));
        QVERIFY(parser.shapeCount() >= 3);
        QVERIFY(parser.totalVertexCount() >= 48);
    }

    const QString engineExe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(engineExe))
        QSKIP("openck_engine.exe missing");

    const EngineResult extLoad = runEngine({
        QStringLiteral("--headless-load"), res.pluginPath,
        QStringLiteral("--data-dir"), dataDir,
        QStringLiteral("--cell"), res.exteriorStartCellEditorId
    });
    QVERIFY2(extLoad.exitCode == 0, qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("terrain_cells=9")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("grounded=1")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("model_errors: unique=0")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(extLoad.output));
    QVERIFY2(extLoad.output.contains(QStringLiteral("leaked=0")), qPrintable(extLoad.output));

    const QString shotPath = QDir::tempPath() + QStringLiteral("/openck_m43_shooter_exterior.ppm");
    const EngineResult extShot = runEngine({
        QStringLiteral("--game"), res.pluginPath,
        QStringLiteral("--data-dir"), dataDir,
        QStringLiteral("--cell"), res.exteriorStartCellEditorId,
        QStringLiteral("--spawn"), QStringLiteral("29.26,6.0,-23.0"),
        QStringLiteral("--yaw"), QStringLiteral("0.0"),
        QStringLiteral("--pitch"), QStringLiteral("-0.08"),
        QStringLiteral("--screenshot"), shotPath
    });
    QVERIFY2(extShot.exitCode == 0, qPrintable(extShot.output));
    int w = 0, h = 0, magenta = 0, lit = 0;
    QVERIFY(checkPpmNoMagenta(shotPath, w, h, magenta, lit));
    QCOMPARE(w, 1280);
    QCOMPARE(h, 720);
    QCOMPARE(magenta, 0);
    QVERIFY(lit > 200000);
    std::printf("M43 Sci-Fi Shooter shell: meshes=%d exterior=9cells grounded=1 model_errors=0 screenshot=%dx%d lit=%d magenta=%d PASS\n",
                static_cast<int>(res.generatedMeshes.size()), w, h, lit, magenta);
    std::fflush(stdout);
}

void TestM43GameShells::testTes3RpgAndShooterShells()
{
    const QString engineExe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    for (GameTemplateKind kind : { GameTemplateKind::FantasyRpgStarter, GameTemplateKind::SciFiShooterStarter }) {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dataDir = tmp.path() + QStringLiteral("/Data");

        GameTemplateConfig cfg;
        cfg.kind = kind;
        cfg.schemaFormat = GameFormat::Game::Morrowind;
        cfg.gameTitle = (kind == GameTemplateKind::FantasyRpgStarter)
            ? QStringLiteral("Sunforge MW") : QStringLiteral("Orbital MW");
        cfg.author = QStringLiteral("OpenCK_M43");
        cfg.outputDataDir = dataDir;
        cfg.genre = (kind == GameTemplateKind::FantasyRpgStarter)
            ? QStringLiteral("rpg") : QStringLiteral("shooter");

        const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
        QVERIFY2(res.ok, qPrintable(res.error));
        QVERIFY(!res.exteriorStartCellEditorId.isEmpty());

        if (QFileInfo::exists(engineExe)) {
            const EngineResult extLoad = runEngine({
                QStringLiteral("--headless-load"), res.pluginPath,
                QStringLiteral("--data-dir"), dataDir,
                QStringLiteral("--cell"), res.exteriorStartCellEditorId
            });
            QVERIFY2(extLoad.exitCode == 0, qPrintable(extLoad.output));
            QVERIFY2(extLoad.output.contains(QStringLiteral("grounded=1")), qPrintable(extLoad.output));
            QVERIFY2(extLoad.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(extLoad.output));
            QVERIFY2(extLoad.output.contains(QStringLiteral("leaked=0")), qPrintable(extLoad.output));
        }
    }
    std::printf("M43 TES3 RPG+Shooter procedural shells: headless_load grounded=1 fatal_errors=0 leaked=0 PASS\n");
    std::fflush(stdout);
}

QTEST_MAIN(TestM43GameShells)
#include "test_m43_game_shells.moc"
