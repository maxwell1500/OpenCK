#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUuid>

#include "esm/esmwriter.hpp"
#include "model/game/gameownershipguard.hpp"
#include "model/game/gameproject.hpp"

namespace
{

bool writeMinimalPlugin(const QString& path,
                        bool tes3,
                        const QStringList& masters = {})
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;

    ESMWriter writer;
    writer.setTes3(tes3);
    writer.setVersion(tes3 ? 1.2f : 1.7f);
    writer.setAuthor(QStringLiteral("OpenCK Tester"));
    writer.setDescription(QStringLiteral("Minimal test plugin"));
    if (tes3)
        writer.setTes3FileType(1);
    for (const QString& m : masters)
        writer.addMaster(m, 1024);
    writer.save(f);
    writer.close();
    return QFile::exists(path);
}

bool writeTextFile(const QString& path, const QByteArray& contents)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(contents) == contents.size();
}

bool hasIssue(const GameProjectValidator::ValidationReport& report,
              GameProjectValidator::ValidationIssue::Severity severity,
              const QString& code)
{
    for (const auto& issue : report.issues)
    {
        if (issue.severity == severity && issue.code == code)
            return true;
    }
    return false;
}

} // namespace

class TestGameProject : public QObject
{
    Q_OBJECT

private slots:
    void defaultManifestPath();
    void saveLoadRoundTrip();
    void loadErrors();
    void scriptRuntimeNotices();
    void recentProjectsDedupCapAndPrune();
    void recentProjectsRemoveAndClear();
    void validatorValidStandalone();
    void validatorMissingPaths();
    void validatorWarnings();
    void validatorUnownedRetailMasterBlocked();
    void validatorOwnedRetailMasterAllowed();
};

void TestGameProject::defaultManifestPath()
{
    QVERIFY(GameProject::defaultManifestPath(QString()).isEmpty());
    const QString path = GameProject::defaultManifestPath(QStringLiteral("C:/Games/MyGame"));
    QCOMPARE(path, QStringLiteral("C:/Games/MyGame/project.json"));
}

void TestGameProject::saveLoadRoundTrip()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    GameProject original;
    original.formatVersion = 1;
    original.title = QStringLiteral("Chronicles of Ironhold");
    original.slug = QStringLiteral("chronicles_of_ironhold");
    original.author = QStringLiteral("Jane Creator");
    original.version = QStringLiteral("2.3.1");
    original.schemaFormat = GameFormat::Game::Fallout4;
    original.schemaName = QStringLiteral("Fallout4");
    original.genre = QStringLiteral("hybrid");
    original.workspaceDataDir = tmp.filePath(QStringLiteral("Data"));
    original.pluginFileName = QStringLiteral("Ironhold.esm");
    original.startCell = QStringLiteral("IronholdStartCell");
    original.exportOutputDir = tmp.filePath(QStringLiteral("Dist"));
    original.customIconPath = tmp.filePath(QStringLiteral("art/icon.png"));
    original.customSplashPath = tmp.filePath(QStringLiteral("art/splash.png"));
    original.modPlugins = {
        QStringLiteral("IronholdQuests.esp"),
        QStringLiteral("IronholdWeapons.esp")
    };

    const QString manifestPath = GameProject::defaultManifestPath(tmp.path());
    QString err;
    QVERIFY2(original.saveToFile(manifestPath, &err), qPrintable(err));
    QVERIFY(QFileInfo::exists(manifestPath));

    GameProject loaded;
    QVERIFY2(GameProject::loadFromFile(manifestPath, &loaded, &err), qPrintable(err));

    QCOMPARE(loaded.formatVersion, original.formatVersion);
    QCOMPARE(loaded.title, original.title);
    QCOMPARE(loaded.slug, original.slug);
    QCOMPARE(loaded.author, original.author);
    QCOMPARE(loaded.version, original.version);
    QCOMPARE(loaded.schemaFormat, original.schemaFormat);
    QCOMPARE(loaded.schemaName, original.schemaName);
    QCOMPARE(loaded.genre, original.genre);
    QCOMPARE(loaded.workspaceDataDir, original.workspaceDataDir);
    QCOMPARE(loaded.pluginFileName, original.pluginFileName);
    QCOMPARE(loaded.startCell, original.startCell);
    QCOMPARE(loaded.exportOutputDir, original.exportOutputDir);
    QCOMPARE(loaded.customIconPath, original.customIconPath);
    QCOMPARE(loaded.customSplashPath, original.customSplashPath);
    QCOMPARE(loaded.modPlugins, original.modPlugins);
}

void TestGameProject::loadErrors()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    GameProject out;
    QString err;

    QVERIFY(!GameProject::loadFromFile(QString(), &out, &err));
    QVERIFY(!err.isEmpty());

    err.clear();
    QVERIFY(!GameProject::loadFromFile(tmp.filePath(QStringLiteral("missing.json")), &out, &err));
    QVERIFY(!err.isEmpty());

    const QString badJson = tmp.filePath(QStringLiteral("bad.json"));
    QVERIFY(writeTextFile(badJson, "{ not valid json"));
    err.clear();
    QVERIFY(!GameProject::loadFromFile(badJson, &out, &err));
    QVERIFY(!err.isEmpty());

    const QString arrayJson = tmp.filePath(QStringLiteral("array.json"));
    QVERIFY(writeTextFile(arrayJson, "[1, 2, 3]"));
    err.clear();
    QVERIFY(!GameProject::loadFromFile(arrayJson, &out, &err));
    QVERIFY(!err.isEmpty());

    const QString badVersion = tmp.filePath(QStringLiteral("badver.json"));
    QVERIFY(writeTextFile(badVersion, R"({"formatVersion": 0, "title": "Nope"})"));
    err.clear();
    QVERIFY(!GameProject::loadFromFile(badVersion, &out, &err));
    QVERIFY(!err.isEmpty());
}

void TestGameProject::scriptRuntimeNotices()
{
    const QString mw = GameProject::scriptRuntimeNotice(GameFormat::Game::Morrowind);
    const QString ob = GameProject::scriptRuntimeNotice(GameFormat::Game::Oblivion);
    const QString sk = GameProject::scriptRuntimeNotice(GameFormat::Game::Skyrim);
    const QString fo4 = GameProject::scriptRuntimeNotice(GameFormat::Game::Fallout4);
    const QString sf = GameProject::scriptRuntimeNotice(GameFormat::Game::Starfield);
    const QString unk = GameProject::scriptRuntimeNotice(GameFormat::Game::Unknown);

    QVERIFY(mw.contains(QStringLiteral("ObScript::VM")));
    QVERIFY(ob.contains(QStringLiteral("ObScript::VM")));
    QVERIFY(sk.contains(QStringLiteral("Papyrus::VM")));
    QVERIFY(sk.contains(QStringLiteral("ObScript::VM")));
    QVERIFY(fo4.contains(QStringLiteral("Papyrus::VM")));
    QVERIFY(sf.contains(QStringLiteral("Papyrus::VM")));
    QVERIFY(!unk.isEmpty());
}

void TestGameProject::recentProjectsDedupCapAndPrune()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString testOrg = QStringLiteral("OpenCKTests");
    const QString testApp = QStringLiteral("RecentStore_")
        + QUuid::createUuid().toString(QUuid::Id128);
    RecentProjectsStore store(testOrg, testApp);
    store.clear();

    // Create more than kMaxEntries manifest files so we can verify capping & pruning.
    QStringList createdPaths;
    const int total = RecentProjectsStore::kMaxEntries + 4;
    for (int i = 0; i < total; ++i)
    {
        const QString p = tmp.filePath(QStringLiteral("proj_%1/project.json").arg(i));
        QVERIFY(writeTextFile(p, "{}"));
        createdPaths.append(p);

        RecentProjectsStore::Entry e;
        e.title = QStringLiteral("Project %1").arg(i);
        e.projectJsonPath = p;
        e.schemaName = QStringLiteral("Skyrim");
        e.genre = QStringLiteral("rpg");
        store.recordOpened(e);
    }

    auto entries = store.list();
    QCOMPARE(entries.size(), RecentProjectsStore::kMaxEntries);
    QCOMPARE(entries.first().title, QStringLiteral("Project %1").arg(total - 1));
    QVERIFY(!entries.first().lastOpenedIso.isEmpty());

    // Re-open an existing entry with different slash/casing: must dedup and move to front.
    const QString existing = createdPaths.at(total - 3);
    RecentProjectsStore::Entry reopen;
    reopen.title = QStringLiteral("Reopened Project");
    reopen.projectJsonPath = QDir::toNativeSeparators(existing).toUpper();
    reopen.schemaName = QStringLiteral("Starfield");
    reopen.genre = QStringLiteral("shooter");
    store.recordOpened(reopen);

    entries = store.list();
    QCOMPARE(entries.size(), RecentProjectsStore::kMaxEntries);
    QCOMPARE(entries.first().title, QStringLiteral("Reopened Project"));
    QCOMPARE(entries.first().schemaName, QStringLiteral("Starfield"));

    // Delete 2 files and verify pruneMissing removes exactly those 2.
    QVERIFY(QFile::remove(createdPaths.at(total - 1)));
    QVERIFY(QFile::remove(createdPaths.at(total - 2)));
    const int removed = store.pruneMissing();
    QCOMPARE(removed, 2);
    QCOMPARE(store.list().size(), RecentProjectsStore::kMaxEntries - 2);

    store.clear();
    QVERIFY(store.list().isEmpty());
}

void TestGameProject::recentProjectsRemoveAndClear()
{
    const QString testOrg = QStringLiteral("OpenCKTests");
    const QString testApp = QStringLiteral("RecentStoreRemove_")
        + QUuid::createUuid().toString(QUuid::Id128);
    RecentProjectsStore store(testOrg, testApp);
    store.clear();

    RecentProjectsStore::Entry a;
    a.title = QStringLiteral("Alpha");
    a.projectJsonPath = QStringLiteral("C:/Projects/Alpha/project.json");
    store.recordOpened(a);

    RecentProjectsStore::Entry b;
    b.title = QStringLiteral("Beta");
    b.projectJsonPath = QStringLiteral("C:/Projects/Beta/project.json");
    store.recordOpened(b);

    // Ignore empty path
    RecentProjectsStore::Entry empty;
    empty.title = QStringLiteral("Empty");
    store.recordOpened(empty);
    QCOMPARE(store.list().size(), 2);

    // Case-insensitive remove with native separators
    store.remove(QStringLiteral("c:\\projects\\alpha\\project.json"));
    const auto remaining = store.list();
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining.first().title, QStringLiteral("Beta"));

    store.clear();
    QVERIFY(store.list().isEmpty());
}

void TestGameProject::validatorValidStandalone()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString dataDir = tmp.filePath(QStringLiteral("Data"));
    const QString pluginPath = QDir(dataDir).filePath(QStringLiteral("MyGame.esm"));
    const QString modPath = QDir(dataDir).filePath(QStringLiteral("MyMod.esp"));
    const QString iconPath = tmp.filePath(QStringLiteral("icon.png"));
    const QString splashPath = tmp.filePath(QStringLiteral("splash.png"));

    QVERIFY(writeMinimalPlugin(pluginPath, false));
    QVERIFY(writeMinimalPlugin(modPath, false));
    QVERIFY(writeTextFile(iconPath, "png"));
    QVERIFY(writeTextFile(splashPath, "png"));

    GameProject proj;
    proj.title = QStringLiteral("My Standalone Game");
    proj.workspaceDataDir = dataDir;
    proj.pluginFileName = QStringLiteral("MyGame.esm");
    proj.startCell = QStringLiteral("StartCell");
    proj.customIconPath = iconPath;
    proj.customSplashPath = splashPath;
    proj.modPlugins = { QStringLiteral("MyMod.esp") };

    const auto report = GameProjectValidator::validate(proj, []() {
        return QVector<GameOwnershipGuard::DetectedRetailInstall>{};
    });

    QVERIFY(report.readyForPlay);
    QVERIFY(report.readyForExport);
    QVERIFY(!report.hasErrors());
    QVERIFY(!report.hasWarnings());
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Info,
                     QStringLiteral("standalone_verified")));
}

void TestGameProject::validatorMissingPaths()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    GameProject emptyProj;
    const auto r1 = GameProjectValidator::validate(emptyProj);
    QVERIFY(!r1.readyForPlay);
    QVERIFY(!r1.readyForExport);
    QVERIFY(hasIssue(r1,
                     GameProjectValidator::ValidationIssue::Severity::Error,
                     QStringLiteral("missing_data_dir")));
    QVERIFY(hasIssue(r1,
                     GameProjectValidator::ValidationIssue::Severity::Error,
                     QStringLiteral("missing_plugin_name")));

    GameProject missingDir;
    missingDir.workspaceDataDir = tmp.filePath(QStringLiteral("DoesNotExist"));
    missingDir.pluginFileName = QStringLiteral("Game.esm");
    const auto r2 = GameProjectValidator::validate(missingDir);
    QVERIFY(!r2.readyForPlay);
    QVERIFY(!r2.readyForExport);
    QVERIFY(hasIssue(r2,
                     GameProjectValidator::ValidationIssue::Severity::Error,
                     QStringLiteral("data_dir_not_found")));
    QVERIFY(hasIssue(r2,
                     GameProjectValidator::ValidationIssue::Severity::Error,
                     QStringLiteral("missing_plugin_file")));
}

void TestGameProject::validatorWarnings()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString dataDir = tmp.filePath(QStringLiteral("Data"));
    const QString pluginPath = QDir(dataDir).filePath(QStringLiteral("MyGame.esm"));
    QVERIFY(writeMinimalPlugin(pluginPath, false));

    GameProject proj;
    proj.workspaceDataDir = dataDir;
    proj.pluginFileName = QStringLiteral("MyGame.esm");
    proj.startCell.clear();
    proj.customIconPath = tmp.filePath(QStringLiteral("missing_icon.png"));
    proj.customSplashPath = tmp.filePath(QStringLiteral("missing_splash.png"));
    proj.modPlugins = { QStringLiteral("MissingMod.esp") };

    const auto report = GameProjectValidator::validate(proj, []() {
        return QVector<GameOwnershipGuard::DetectedRetailInstall>{};
    });

    QVERIFY(report.readyForPlay);
    QVERIFY(report.readyForExport);
    QVERIFY(!report.hasErrors());
    QVERIFY(report.hasWarnings());
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Warning,
                     QStringLiteral("missing_start_cell")));
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Warning,
                     QStringLiteral("missing_custom_icon")));
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Warning,
                     QStringLiteral("missing_custom_splash")));
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Warning,
                     QStringLiteral("missing_mod_plugin")));
}

void TestGameProject::validatorUnownedRetailMasterBlocked()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString dataDir = tmp.filePath(QStringLiteral("Data"));
    const QString pluginPath = QDir(dataDir).filePath(QStringLiteral("RetailMod.esp"));
    QVERIFY(writeMinimalPlugin(pluginPath, false, { QStringLiteral("Skyrim.esm") }));

    GameProject proj;
    proj.workspaceDataDir = dataDir;
    proj.pluginFileName = QStringLiteral("RetailMod.esp");
    proj.startCell = QStringLiteral("WhiterunOrigin");

    const auto report = GameProjectValidator::validate(proj, []() {
        return QVector<GameOwnershipGuard::DetectedRetailInstall>{};
    });

    QVERIFY(!report.readyForPlay);
    QVERIFY(!report.readyForExport);
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Error,
                     QStringLiteral("ownership_blocked")));
}

void TestGameProject::validatorOwnedRetailMasterAllowed()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString dataDir = tmp.filePath(QStringLiteral("Data"));
    const QString pluginPath = QDir(dataDir).filePath(QStringLiteral("RetailMod.esp"));
    QVERIFY(writeMinimalPlugin(pluginPath, false, { QStringLiteral("Skyrim.esm") }));

    GameProject proj;
    proj.workspaceDataDir = dataDir;
    proj.pluginFileName = QStringLiteral("RetailMod.esp");
    proj.startCell = QStringLiteral("WhiterunOrigin");

    const auto report = GameProjectValidator::validate(proj, [&]() {
        GameOwnershipGuard::DetectedRetailInstall install;
        install.gameId = Game_SkyrimSpecialEdition;
        install.programDir = tmp.filePath(QStringLiteral("SkyrimSE"));
        install.dataPath = tmp.filePath(QStringLiteral("SkyrimSE/Data"));
        install.displayName = QStringLiteral("Skyrim Special Edition");
        install.verificationSource = QStringLiteral("Injected");
        return QVector<GameOwnershipGuard::DetectedRetailInstall>{ install };
    });

    QVERIFY(report.readyForPlay);
    QVERIFY(report.readyForExport);
    QVERIFY(!report.hasErrors());
    QVERIFY(hasIssue(report,
                     GameProjectValidator::ValidationIssue::Severity::Info,
                     QStringLiteral("retail_base_verified")));
}

QTEST_GUILESS_MAIN(TestGameProject)
#include "test_gameproject.moc"
