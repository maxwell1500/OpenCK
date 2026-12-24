#include <QtTest>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <limits>

#include "model/game/gameexporter.hpp"
#include "model/game/gameownershipguard.hpp"
#include "model/game/gametemplate.hpp"
#include "model/doc/messages.hpp"
#include "model/world/data.hpp"
#include "player/gameruntimestate.hpp"
#include "libs/components/tier1_components.hpp"
#include "esm/esmwriter.hpp"
#include "esm/gameformat.hpp"
#include "nif/nifparser.hpp"
#include "data/zipreader.hpp"
#include "filepaths.hpp"

Q_DECLARE_METATYPE(GameTemplateKind)
Q_DECLARE_METATYPE(GameFormat::Game)

namespace
{

bool writeBytes(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(bytes) == bytes.size();
}

QByteArray readAllBytes(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

void appendU16(QByteArray& bytes, quint16 value)
{
    bytes.append(static_cast<char>(value & 0xFF));
    bytes.append(static_cast<char>((value >> 8) & 0xFF));
}

void appendU32(QByteArray& bytes, quint32 value)
{
    bytes.append(static_cast<char>(value & 0xFF));
    bytes.append(static_cast<char>((value >> 8) & 0xFF));
    bytes.append(static_cast<char>((value >> 16) & 0xFF));
    bytes.append(static_cast<char>((value >> 24) & 0xFF));
}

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
    writer.setDescription(QStringLiteral("Minimal header fixture"));
    if (tes3)
        writer.setTes3FileType(1);
    for (const QString& m : masters)
        writer.addMaster(m, 1024);
    writer.save(f);
    writer.close();
    return QFile::exists(path);
}

void accumulateNodeBounds(const Nif::Node* node,
                          float& minX, float& minY, float& minZ,
                          float& maxX, float& maxY, float& maxZ,
                          int& totalVerts)
{
    if (!node)
        return;
    for (const Nif::TriShape& shape : node->shapes) {
        for (const Nif::Vector3& v : shape.vertices) {
            minX = qMin(minX, v.x);
            minY = qMin(minY, v.y);
            minZ = qMin(minZ, v.z);
            maxX = qMax(maxX, v.x);
            maxY = qMax(maxY, v.y);
            maxZ = qMax(maxZ, v.z);
            ++totalVerts;
        }
    }
    for (const Nif::Node* child : node->children)
        accumulateNodeBounds(child, minX, minY, minZ, maxX, maxY, maxZ, totalVerts);
}

bool loadPluginWithData(const QString& pluginPath, const QString& dataDir, Data& dataOut)
{
    const QString fileName = QFileInfo(pluginPath).fileName();
    if (dataOut.preload(fileName, false) <= 0)
        return false;

    Messages messages(Message::Info);
    int guard = 0;
    while (!dataOut.continueLoading(messages)) {
        if (++guard > 100000)
            return false;
    }
    Q_UNUSED(dataDir);
    return true;
}

template <typename RecordT>
bool hasSubrecord(const RecordT& rec, NAME subCode)
{
    for (const RawSubRecord& raw : rec.rawSubRecords) {
        if (raw.name == subCode)
            return true;
    }
    return false;
}

} // namespace

class TestGameExporter : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testSupportedSchemas();
    void testTemplatesAndRoundTrip_data();
    void testTemplatesAndRoundTrip();
    void testOwnershipGuardOriginalAndReservedNames();
    void testOwnershipGuardDisguisedMaster();
    void testOwnershipGuardScansHeaderBeyond64MB();
    void testExporterPreservesExistingQtFilesAndFails();
    void testExporterAllowsInPlaceOverwrite();
    void testExporterFantasyRpgAndBlocking();
    void testExporterRejectsUnownedRetailMod();
    void testGameplayRuntimeSimulation();
    void testSameCellQuickloadRestoresNpcState();
    void testRetailSmokeLoad();
    void testStandaloneExeAndGuardCli();
};

void TestGameExporter::initTestCase()
{
    qRegisterMetaType<GameTemplateKind>("GameTemplateKind");
    qRegisterMetaType<GameFormat::Game>("GameFormat::Game");
}

void TestGameExporter::testSupportedSchemas()
{
    const QStringList schemas = GameTemplate::supportedSchemaNames();
    QCOMPARE(schemas.size(), 5);
    QCOMPARE(GameTemplate::schemaFromIndex(0), GameFormat::Game::Morrowind);
    QCOMPARE(GameTemplate::schemaFromIndex(1), GameFormat::Game::Oblivion);
    QCOMPARE(GameTemplate::schemaFromIndex(2), GameFormat::Game::Skyrim);
    QCOMPARE(GameTemplate::schemaFromIndex(3), GameFormat::Game::Fallout4);
    QCOMPARE(GameTemplate::schemaFromIndex(4), GameFormat::Game::Starfield);
}

void TestGameExporter::testTemplatesAndRoundTrip_data()
{
    QTest::addColumn<GameTemplateKind>("kind");
    QTest::addColumn<GameFormat::Game>("schema");
    QTest::addColumn<QString>("title");

    struct SchemaEntry {
        const char* tag;
        GameFormat::Game schema;
    };
    const SchemaEntry schemas[] = {
        { "Skyrim", GameFormat::Game::Skyrim },
        { "Fallout4", GameFormat::Game::Fallout4 },
        { "Oblivion", GameFormat::Game::Oblivion },
        { "Starfield", GameFormat::Game::Starfield },
        { "Morrowind", GameFormat::Game::Morrowind },
    };

    for (const SchemaEntry& s : schemas) {
        QTest::newRow(qPrintable(QStringLiteral("Fantasy_%1").arg(s.tag)))
            << GameTemplateKind::FantasyRpgStarter << s.schema
            << QStringLiteral("Sunforge_%1").arg(s.tag);
        QTest::newRow(qPrintable(QStringLiteral("SciFi_%1").arg(s.tag)))
            << GameTemplateKind::SciFiShooterStarter << s.schema
            << QStringLiteral("Orbital_%1").arg(s.tag);
    }
}

void TestGameExporter::testTemplatesAndRoundTrip()
{
    QFETCH(GameTemplateKind, kind);
    QFETCH(GameFormat::Game, schema);
    QFETCH(QString, title);

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dataDir = tmp.path() + QStringLiteral("/Data");

    GameTemplateConfig cfg;
    cfg.kind = kind;
    cfg.schemaFormat = schema;
    cfg.gameTitle = title;
    cfg.author = QStringLiteral("OpenCK Creator");
    cfg.outputDataDir = dataDir;

    const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
    QVERIFY2(res.ok, qPrintable(res.error));
    QVERIFY(QFile::exists(res.pluginPath));
    QVERIFY(!res.startCellEditorId.isEmpty());
    QVERIFY(!res.generatedMeshes.isEmpty());

    // 1. Verify every procedural .nif loads via NifParser with non-empty geometry & bounding box
    for (const QString& relMesh : res.generatedMeshes) {
        QVERIFY(relMesh.startsWith(QStringLiteral("meshes/openck_starter/")));
        const QString fullMesh = QDir(dataDir).filePath(relMesh);
        QVERIFY2(QFile::exists(fullMesh), qPrintable(fullMesh));

        Nif::NifParser parser;
        QVERIFY2(parser.load(fullMesh), qPrintable(parser.lastError()));
        QVERIFY(parser.shapeCount() > 0);
        QVERIFY(parser.totalVertexCount() > 0);

        float minX = std::numeric_limits<float>::max();
        float minY = std::numeric_limits<float>::max();
        float minZ = std::numeric_limits<float>::max();
        float maxX = std::numeric_limits<float>::lowest();
        float maxY = std::numeric_limits<float>::lowest();
        float maxZ = std::numeric_limits<float>::lowest();
        int countedVerts = 0;
        accumulateNodeBounds(parser.getRoot(), minX, minY, minZ, maxX, maxY, maxZ, countedVerts);
        QVERIFY(countedVerts > 0);
        QVERIFY(maxX > minX || maxY > minY || maxZ > minZ);
    }

    // 2. Reload saved .esm via Data and verify all expected record types survive round-trip
    FilePaths paths;
    paths.dataDir.setPath(dataDir);
    Data reloaded(QStringList{ QFileInfo(res.pluginPath).fileName() }, paths);
    QVERIFY(loadPluginWithData(res.pluginPath, dataDir, reloaded));

    if (schema == GameFormat::Game::Morrowind) {
        QCOMPARE(reloaded.currentGame(), GameFormat::Game::Morrowind);

        auto* cells = reloaded.tes3CollectionFor(NAME('CELL'));
        auto* doors = reloaded.tes3CollectionFor(NAME('DOOR'));
        auto* npcs = reloaded.tes3CollectionFor(NAME('NPC_'));
        auto* weaps = reloaded.tes3CollectionFor(NAME('WEAP'));
        auto* armos = reloaded.tes3CollectionFor(NAME('ARMO'));
        auto* alchs = reloaded.tes3CollectionFor(NAME('ALCH'));
        auto* spels = reloaded.tes3CollectionFor(NAME('SPEL'));
        auto* conts = reloaded.tes3CollectionFor(NAME('CONT'));
        auto* dials = reloaded.tes3CollectionFor(NAME('DIAL'));
        auto* infos = reloaded.tes3CollectionFor(NAME('INFO'));
        auto* scpts = reloaded.tes3CollectionFor(NAME('SCPT'));
        auto* globs = reloaded.tes3CollectionFor(NAME('GLOB'));

        QVERIFY(cells && cells->size() >= 2);
        QVERIFY(doors && doors->size() >= 2);
        QVERIFY(npcs && npcs->size() >= 3);
        QVERIFY(weaps && weaps->size() >= 2);
        QVERIFY(armos && armos->size() >= 1);
        QVERIFY(alchs && alchs->size() >= 1);
        QVERIFY(spels && spels->size() >= 1);
        QVERIFY(conts && conts->size() >= 1);
        QVERIFY(dials && dials->size() >= 1);
        QVERIFY(infos && infos->size() >= 1);
        QVERIFY(scpts && scpts->size() >= 1);
        QVERIFY(globs && globs->size() >= 1);

        bool foundDoorDest = false;
        for (int i = 0; i < cells->size(); ++i) {
            const Tes3Record& cell = cells->getRecord(i).get();
            if (hasSubrecord(cell, NAME('DODT')) && hasSubrecord(cell, NAME('DNAM')))
                foundDoorDest = true;
        }
        QVERIFY(foundDoorDest);

        bool foundContItem = false;
        for (int i = 0; i < conts->size(); ++i) {
            if (hasSubrecord(conts->getRecord(i).get(), NAME('NPCO')))
                foundContItem = true;
        }
        QVERIFY(foundContItem);

        bool foundInfoScript = false;
        for (int i = 0; i < infos->size(); ++i) {
            if (hasSubrecord(infos->getRecord(i).get(), NAME('BNAM')))
                foundInfoScript = true;
        }
        QVERIFY(foundInfoScript);
    } else {
        QVERIFY(reloaded.getCellCollection().size() >= 2);
        QVERIFY(reloaded.getDoorCollection().size() >= 2);
        QVERIFY(reloaded.getRefrCollection().size() >= 2);
        QVERIFY(reloaded.getNpcCollection().size() >= 3);
        QVERIFY(reloaded.getWeaponCollection().size() >= 2);
        QVERIFY(reloaded.getAmmoCollection().size() >= 1);
        QVERIFY(reloaded.getArmorCollection().size() >= 1);
        QVERIFY(reloaded.getAlchCollection().size() >= 1);
        QVERIFY(reloaded.getSpellCollection().size() >= 1);
        QVERIFY(reloaded.getContCollection().size() >= 1);
        QVERIFY(reloaded.getQuestCollection().size() >= 1);
        QVERIFY(reloaded.getDialCollection().size() >= 1);
        QVERIFY(reloaded.getInfoCollection().size() >= 1);
        QVERIFY(reloaded.getScptCollection().size() >= 1);
        QVERIFY(reloaded.getGlobCollection().size() >= 1);

        // Verify DOOR/REFR XTEL teleport subrecords survive
        int xtelCount = 0;
        const auto& refrs = reloaded.getRefrCollection();
        for (int i = 0; i < refrs.size(); ++i) {
            if (hasSubrecord(refrs.getRecord(i).get(), NAME('XTEL')))
                ++xtelCount;
        }
        QVERIFY(xtelCount >= 2);

        // Verify CONT/CNTO item entries survive
        bool foundCnto = false;
        const auto& conts = reloaded.getContCollection();
        for (int i = 0; i < conts.size(); ++i) {
            const ContRecord& cont = conts.getRecord(i).get();
            const auto* tc = static_cast<const tescomponents::TESContainer_Component*>(
                cont.components.findByName(QStringLiteral("TESContainer")));
            if ((tc && !tc->items.isEmpty()) || hasSubrecord(cont, NAME('CNTO')))
                foundCnto = true;
        }
        QVERIFY(foundCnto);

        // Verify DIAL -> INFO linkage, CTDA conditions, and SCTX fragments survive
        bool foundLinkedInfoWithCtdaAndSctx = false;
        const auto& dials = reloaded.getDialCollection();
        for (int i = 0; i < dials.size(); ++i) {
            const QVector<quint32> infoIds = reloaded.infosUnderDial(dials.getRecord(i).get().formId);
            for (quint32 infoFormId : infoIds) {
                const auto& infos = reloaded.getInfoCollection();
                for (int j = 0; j < infos.size(); ++j) {
                    const InfoRecord& info = infos.getRecord(j).get();
                    if (info.formId == infoFormId
                        && !info.conditions.isEmpty()
                        && !info.scriptFragment.isEmpty()) {
                        foundLinkedInfoWithCtdaAndSctx = true;
                    }
                }
            }
        }
        QVERIFY(foundLinkedInfoWithCtdaAndSctx);
    }
}

void TestGameExporter::testOwnershipGuardOriginalAndReservedNames()
{
    QVERIFY(GameOwnershipGuard::isReservedRetailMasterName(QStringLiteral("Skyrim.esm")));
    QVERIFY(GameOwnershipGuard::isReservedRetailMasterName(QStringLiteral("C:/Games/Data/MORROWIND.ESM")));
    QVERIFY(GameOwnershipGuard::isReservedRetailMasterName(QStringLiteral("Fallout4.esm")));
    QVERIFY(GameOwnershipGuard::isReservedRetailMasterName(QStringLiteral("Starfield.esm")));
    QVERIFY(GameOwnershipGuard::isReservedRetailMasterName(QStringLiteral("Oblivion.esm")));
    QVERIFY(!GameOwnershipGuard::isReservedRetailMasterName(QStringLiteral("MyOriginalAdventure.esm")));

    QCOMPARE(GameOwnershipGuard::requiredGameForMaster(QStringLiteral("Skyrim.esm")), Game_Skyrim);
    QCOMPARE(GameOwnershipGuard::requiredGameForMaster(QStringLiteral("Morrowind.esm")), Game_Morrowind);
    QCOMPARE(GameOwnershipGuard::requiredGameForMaster(QStringLiteral("Starfield.esm")), Game_Starfield);
    QCOMPARE(GameOwnershipGuard::requiredGameForMaster(QStringLiteral("CustomStandalone.esm")), Game_None);

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };

    // 1. Original standalone plugin passes with zero retail installs
    const QString originalPath = tmp.path() + QStringLiteral("/OriginalChronicle.esm");
    QVERIFY(writeMinimalPlugin(originalPath, /*tes3=*/false));
    const auto origInspect = GameOwnershipGuard::inspectPluginDependencies(originalPath);
    QVERIFY(origInspect.readable);
    QVERIFY(origInspect.masterNames.isEmpty());

    const auto origRes = GameOwnershipGuard::verifyExecutionAllowed(originalPath, emptyScanner);
    QVERIFY(origRes.allowed);
    QCOMPARE(origRes.requirement, GameOwnershipGuard::OwnershipRequirement::OriginalStandalone);
    QCOMPARE(origRes.requiredGame, Game_None);

    // 2. Reserved retail Skyrim.esm blocks when unowned, passes when Skyrim SE/LE install is injected
    const QString skyrimPath = tmp.path() + QStringLiteral("/Skyrim.esm");
    QVERIFY(writeMinimalPlugin(skyrimPath, /*tes3=*/false));

    const auto skyrimBlocked = GameOwnershipGuard::verifyExecutionAllowed(skyrimPath, emptyScanner);
    QVERIFY(!skyrimBlocked.allowed);
    QCOMPARE(skyrimBlocked.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    QCOMPARE(skyrimBlocked.requiredGame, Game_Skyrim);
    QVERIFY(!skyrimBlocked.reason.isEmpty());

    const auto wrongGameScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return { { Game_Fallout4, QStringLiteral("D:/Games/FO4"), QStringLiteral("D:/Games/FO4/Data"),
                   QStringLiteral("Fallout 4"), QStringLiteral("Injected") } };
    };
    const auto skyrimWrongGame = GameOwnershipGuard::verifyExecutionAllowed(skyrimPath, wrongGameScanner);
    QVERIFY(!skyrimWrongGame.allowed);

    const auto skyrimScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return { { Game_SkyrimSpecialEdition, QStringLiteral("D:/Games/SSE"), QStringLiteral("D:/Games/SSE/Data"),
                   QStringLiteral("Skyrim Special Edition"), QStringLiteral("Injected") } };
    };
    const auto skyrimAllowed = GameOwnershipGuard::verifyExecutionAllowed(skyrimPath, skyrimScanner);
    QVERIFY(skyrimAllowed.allowed);
    QCOMPARE(skyrimAllowed.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    QCOMPARE(skyrimAllowed.requiredGame, Game_Skyrim);
    QCOMPARE(skyrimAllowed.verificationSource, QStringLiteral("Injected"));

    // 3. Reserved retail Morrowind.esm (TES3) blocks without install, passes with Morrowind install
    const QString mwPath = tmp.path() + QStringLiteral("/Morrowind.esm");
    QVERIFY(writeMinimalPlugin(mwPath, /*tes3=*/true));

    const auto mwBlocked = GameOwnershipGuard::verifyExecutionAllowed(mwPath, emptyScanner);
    QVERIFY(!mwBlocked.allowed);
    QCOMPARE(mwBlocked.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    QCOMPARE(mwBlocked.requiredGame, Game_Morrowind);

    const auto mwScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return { { Game_Morrowind, QStringLiteral("D:/Games/MW"), QStringLiteral("D:/Games/MW/Data Files"),
                   QStringLiteral("Morrowind"), QStringLiteral("Injected") } };
    };
    const auto mwAllowed = GameOwnershipGuard::verifyExecutionAllowed(mwPath, mwScanner);
    QVERIFY(mwAllowed.allowed);
    QCOMPARE(mwAllowed.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    QCOMPARE(mwAllowed.requiredGame, Game_Morrowind);
}

void TestGameExporter::testOwnershipGuardDisguisedMaster()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString modPath = tmp.path() + QStringLiteral("/MyTotalConversion.esm");
    QVERIFY(writeMinimalPlugin(modPath, /*tes3=*/false, { QStringLiteral("Skyrim.esm") }));

    const auto inspect = GameOwnershipGuard::inspectPluginDependencies(modPath);
    QVERIFY2(inspect.readable, qPrintable(inspect.error));
    QVERIFY(!inspect.isTes3);
    QVERIFY(inspect.masterNames.contains(QStringLiteral("Skyrim.esm"), Qt::CaseInsensitive));

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const auto blocked = GameOwnershipGuard::verifyExecutionAllowed(modPath, emptyScanner);
    QVERIFY(!blocked.allowed);
    QCOMPARE(blocked.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    QCOMPARE(blocked.requiredGame, Game_Skyrim);
    QCOMPARE(blocked.matchedRetailMaster.toLower(), QStringLiteral("skyrim.esm"));

    const auto skyrimScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return { { Game_Skyrim, QStringLiteral("D:/Games/Skyrim"), QStringLiteral("D:/Games/Skyrim/Data"),
                   QStringLiteral("Skyrim"), QStringLiteral("Injected") } };
    };
    const auto allowed = GameOwnershipGuard::verifyExecutionAllowed(modPath, skyrimScanner);
    QVERIFY(allowed.allowed);
    QCOMPARE(allowed.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);
    QCOMPARE(allowed.requiredGame, Game_Skyrim);

    // Regression: non-ASCII / non-uppercase subrecord tag before MAST inside TES4 header
    {
        auto appendU16 = [](QByteArray& buf, quint16 v) {
            buf.append(static_cast<char>(v & 0xFF));
            buf.append(static_cast<char>((v >> 8) & 0xFF));
        };
        auto appendU32 = [](QByteArray& buf, quint32 v) {
            buf.append(static_cast<char>(v & 0xFF));
            buf.append(static_cast<char>((v >> 8) & 0xFF));
            buf.append(static_cast<char>((v >> 16) & 0xFF));
            buf.append(static_cast<char>((v >> 24) & 0xFF));
        };

        QByteArray body;
        body.append("HEDR", 4);
        appendU16(body, 12);
        appendU32(body, 0x3FD9999Au); // 1.7f
        appendU32(body, 0);
        appendU32(body, 0x800u);

        body.append("\x01\x02\x03\x04", 4);
        appendU16(body, 4);
        appendU32(body, 0x12345678u);

        const QByteArray masterBytes("Skyrim.esm\0", 11);
        body.append("MAST", 4);
        appendU16(body, static_cast<quint16>(masterBytes.size()));
        body.append(masterBytes);

        body.append("DATA", 4);
        appendU16(body, 8);
        body.append(QByteArray(8, '\0'));

        QByteArray tes4Plugin;
        tes4Plugin.append("TES4", 4);
        appendU32(tes4Plugin, static_cast<quint32>(body.size()));
        tes4Plugin.append(QByteArray(16, '\0'));
        tes4Plugin.append(body);

        const QString weirdSubPath = tmp.path() + QStringLiteral("/NonAsciiHeaderSub.esm");
        QVERIFY(writeBytes(weirdSubPath, tes4Plugin));

        const auto weirdInspect = GameOwnershipGuard::inspectPluginDependencies(weirdSubPath);
        QVERIFY2(weirdInspect.readable, qPrintable(weirdInspect.error));
        QVERIFY(weirdInspect.masterNames.contains(QStringLiteral("Skyrim.esm"), Qt::CaseInsensitive));

        const auto weirdBlocked = GameOwnershipGuard::verifyExecutionAllowed(weirdSubPath, emptyScanner);
        QVERIFY(!weirdBlocked.allowed);
        QCOMPARE(weirdBlocked.requiredGame, Game_Skyrim);
    }
}

void TestGameExporter::testOwnershipGuardScansHeaderBeyond64MB()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString path = tmp.filePath(QStringLiteral("LargeHeader.esp"));
    const quint32 paddingSize = 65u * 1024u * 1024u;
    QByteArray masterBytes("Skyrim.esm");
    masterBytes.append('\0');
    const quint32 bodySize = 6u + 4u + 6u + paddingSize + 6u + static_cast<quint32>(masterBytes.size());

    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QByteArray header;
    header.append("TES4", 4);
    appendU32(header, bodySize);
    appendU32(header, 0);
    appendU32(header, 0);
    appendU32(header, 0);
    appendU32(header, 0);
    QCOMPARE(f.write(header), static_cast<qint64>(header.size()));

    QByteArray extended;
    extended.append("XXXX", 4);
    appendU16(extended, 4);
    appendU32(extended, paddingSize);
    QCOMPARE(f.write(extended), static_cast<qint64>(extended.size()));
    QByteArray dataHeader;
    dataHeader.append("DATA", 4);
    appendU16(dataHeader, 0);
    QCOMPARE(f.write(dataHeader), static_cast<qint64>(dataHeader.size()));

    const QByteArray zeros(1024 * 1024, '\0');
    quint32 remaining = paddingSize;
    while (remaining > 0)
    {
        const int n = static_cast<int>(qMin<quint32>(remaining, static_cast<quint32>(zeros.size())));
        QCOMPARE(f.write(zeros.constData(), n), static_cast<qint64>(n));
        remaining -= static_cast<quint32>(n);
    }

    QByteArray mast;
    mast.append("MAST", 4);
    appendU16(mast, static_cast<quint16>(masterBytes.size()));
    mast.append(masterBytes);
    QCOMPARE(f.write(mast), static_cast<qint64>(mast.size()));
    f.close();

    const auto inspection = GameOwnershipGuard::inspectPluginDependencies(path);
    QVERIFY2(inspection.readable, qPrintable(inspection.error));
    QVERIFY(inspection.masterNames.contains(QStringLiteral("Skyrim.esm"), Qt::CaseInsensitive));
    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const auto blocked = GameOwnershipGuard::verifyExecutionAllowed(path, emptyScanner);
    QVERIFY(!blocked.allowed);
    QCOMPARE(blocked.requiredGame, Game_Skyrim);
}

void TestGameExporter::testExporterPreservesExistingQtFilesAndFails()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString sourceDataDir = tmp.filePath(QStringLiteral("src_data"));
    const QString outputDir = tmp.filePath(QStringLiteral("export_out"));
    const QString pluginPath = sourceDataDir + QStringLiteral("/SafeMod.esp");
    QVERIFY(writeMinimalPlugin(pluginPath, false));
    const QString dummyEngine = tmp.filePath(QStringLiteral("player/openck_engine.exe"));
    QVERIFY(writeBytes(dummyEngine, QByteArray("MZ").repeated(64)));
    QVERIFY(writeBytes(outputDir + QStringLiteral("/Qt6Core.dll"), QByteArray("KEEP_QT")));
    QVERIFY(writeBytes(outputDir + QStringLiteral("/platforms/qwindows.dll"), QByteArray("KEEP_PLATFORM")));
    QVERIFY(writeBytes(outputDir + QStringLiteral("/keep.txt"), QByteArray("KEEP_TXT")));

    GameExportOptions opts;
    opts.pluginPath = pluginPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = QStringLiteral("Safe Export");
    opts.gameSlug = QStringLiteral("safe_export");
    opts.schemaName = QStringLiteral("Skyrim");
    opts.playerBinaryOverride = dummyEngine;
    opts.bundleAssets = false;
    opts.createPortableZip = false;
    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const GameExportResult res = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY(!res.ok);

    // Existing files in the user's chosen output folder must not be deleted.
    QCOMPARE(readAllBytes(outputDir + QStringLiteral("/Qt6Core.dll")), QByteArray("KEEP_QT"));
    QCOMPARE(readAllBytes(outputDir + QStringLiteral("/platforms/qwindows.dll")), QByteArray("KEEP_PLATFORM"));
    QCOMPARE(readAllBytes(outputDir + QStringLiteral("/keep.txt")), QByteArray("KEEP_TXT"));
}

void TestGameExporter::testExporterAllowsInPlaceOverwrite()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString outputDir = tmp.filePath(QStringLiteral("inplace"));
    const QString sourceDataDir = outputDir + QStringLiteral("/Data");
    const QString pluginPath = sourceDataDir + QStringLiteral("/InPlace.esp");
    QVERIFY(writeMinimalPlugin(pluginPath, false));
    const QByteArray originalPlugin = readAllBytes(pluginPath);
    const QString dummyEngine = tmp.filePath(QStringLiteral("player/openck_engine.exe"));
    QVERIFY(writeBytes(dummyEngine, QByteArray("MZ").repeated(64)));

    GameExportOptions opts;
    opts.pluginPath = pluginPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = QStringLiteral("In Place");
    opts.gameSlug = QStringLiteral("in_place");
    opts.schemaName = QStringLiteral("Skyrim");
    opts.playerBinaryOverride = dummyEngine;
    opts.bundleAssets = false;
    opts.createPortableZip = false;
    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };

    const GameExportResult first = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY2(first.ok, qPrintable(first.error));
    QVERIFY(QFile::exists(pluginPath));
    QCOMPARE(readAllBytes(pluginPath), originalPlugin);

    // Re-exporting over the same output folder must overwrite cleanly.
    const GameExportResult second = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY2(second.ok, qPrintable(second.error));
    QVERIFY(QFile::exists(second.exePath));
    QVERIFY(QFile::exists(pluginPath));
    QCOMPARE(readAllBytes(pluginPath), originalPlugin);
}

void TestGameExporter::testExporterFantasyRpgAndBlocking()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString sourceDataDir = tmp.path() + QStringLiteral("/src_data");
    const QString outputDir = tmp.path() + QStringLiteral("/export_out");
    const QString playerDir = tmp.path() + QStringLiteral("/player_bin");

    // 1. Generate standalone Fantasy RPG starter project
    GameTemplateConfig tplCfg;
    tplCfg.kind = GameTemplateKind::FantasyRpgStarter;
    tplCfg.schemaFormat = GameFormat::Game::Skyrim;
    tplCfg.gameTitle = QStringLiteral("Chronicles of the Sunforge");
    tplCfg.author = QStringLiteral("OpenCK Creator");
    tplCfg.outputDataDir = sourceDataDir;

    const GameTemplateResult tplRes = GameTemplate::createInDirectory(tplCfg);
    QVERIFY2(tplRes.ok, qPrintable(tplRes.error));

    // 2. Plant retail ESM/BSA/BA2 files in sourceDataDir that MUST be blocked
    QVERIFY(writeMinimalPlugin(sourceDataDir + QStringLiteral("/Skyrim.esm"), false));
    QVERIFY(writeBytes(sourceDataDir + QStringLiteral("/Data.bsa"), QByteArray("BSA\0", 4)));
    QVERIFY(writeBytes(sourceDataDir + QStringLiteral("/Textures.ba2"), QByteArray("BTDX", 4)));

    // 3. Create dummy release-like engine binary + side-by-side DLLs (Qt DLLs must be ignored, CRT/OpenAL kept)
    const QString dummyPlayerExe = playerDir + QStringLiteral("/openck_engine.exe");
    QByteArray fakeExe("MZ");
    fakeExe.append(QByteArray(128, '\0'));
    fakeExe.append("vcruntime140.dll\0", 16);
    QVERIFY(writeBytes(dummyPlayerExe, fakeExe));
    QVERIFY(writeBytes(playerDir + QStringLiteral("/Qt6Core.dll"), QByteArray("core")));
    QVERIFY(writeBytes(playerDir + QStringLiteral("/Qt6Test.dll"), QByteArray("test")));
    QVERIFY(writeBytes(playerDir + QStringLiteral("/Qt6Cored.dll"), QByteArray("debug")));
    QVERIFY(writeBytes(playerDir + QStringLiteral("/vcruntime140.dll"), QByteArray("crt")));
    QVERIFY(writeBytes(playerDir + QStringLiteral("/soft_oal.dll"), QByteArray("oal")));
    QVERIFY(writeBytes(sourceDataDir + QStringLiteral("/Scripts/hello.lua"),
                       QByteArray("show_message('hello from lua')\n")));

    // 4. Export game with portable zip enabled
    GameExportOptions opts;
    opts.pluginPath = tplRes.pluginPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = tplCfg.gameTitle;
    opts.gameSlug = GameExporter::slugify(tplCfg.gameTitle);
    opts.author = tplCfg.author;
    opts.version = QStringLiteral("1.0.0");
    opts.startCell = tplRes.startCellEditorId;
    opts.schemaName = QStringLiteral("Skyrim");
    opts.bundleAssets = true;
    opts.createPortableZip = true;
    opts.playerBinaryOverride = dummyPlayerExe;

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const GameExportResult res = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY2(res.ok, qPrintable(res.error));
    QVERIFY(res.ownershipCheck.allowed);
    QCOMPARE(res.ownershipCheck.requirement, GameOwnershipGuard::OwnershipRequirement::OriginalStandalone);

    // Verify expected exported files & dirs
    QVERIFY(QFile::exists(res.exePath));
    QCOMPARE(QFileInfo(res.exePath).fileName(), opts.gameSlug + QStringLiteral(".exe"));
    QVERIFY(QFile::exists(res.pluginDestPath));
    QVERIFY(QFile::exists(res.gameJsonPath));
    QVERIFY(QDir(outputDir + QStringLiteral("/Data/Saves")).exists());
    QVERIFY(res.assetsCopied > 0);
    QVERIFY(QFile::exists(outputDir + QStringLiteral("/Data/meshes/openck_starter/keep_floor.nif")));
    QVERIFY(QFile::exists(outputDir + QStringLiteral("/Data/Scripts/hello.lua")));

    // Zero-Qt packaging: Qt DLLs/plugin dirs are never copied; clean CRT/OpenAL sidecars are.
    QVERIFY(!QFile::exists(outputDir + QStringLiteral("/Qt6Core.dll")));
    QVERIFY(!QFile::exists(outputDir + QStringLiteral("/Qt6Test.dll")));
    QVERIFY(!QFile::exists(outputDir + QStringLiteral("/Qt6Cored.dll")));
    QVERIFY(QFile::exists(outputDir + QStringLiteral("/vcruntime140.dll")));
    QVERIFY(QFile::exists(outputDir + QStringLiteral("/soft_oal.dll")));
    QVERIFY(!QDir(outputDir + QStringLiteral("/platforms")).exists());
    QVERIFY(!QDir(outputDir + QStringLiteral("/styles")).exists());
    QVERIFY(!QDir(outputDir + QStringLiteral("/imageformats")).exists());
    QVERIFY(!QDir(outputDir + QStringLiteral("/tls")).exists());
    {
        QDirIterator qtIt(outputDir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (qtIt.hasNext())
        {
            qtIt.next();
            const QString lower = qtIt.fileName().toLower();
            QVERIFY2(!(lower.endsWith(QStringLiteral(".dll"))
                       && (lower.startsWith(QStringLiteral("qt6"))
                           || lower.startsWith(QStringLiteral("qtadvanceddocking")))),
                     qPrintable(QStringLiteral("Qt runtime leaked into export: %1").arg(qtIt.filePath())));
        }
    }

    // Verify game.json schema
    QFile jsonFile(res.gameJsonPath);
    QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const QJsonDocument doc = QJsonDocument::fromJson(jsonFile.readAll());
    QVERIFY(doc.isObject());
    const QJsonObject obj = doc.object();
    QCOMPARE(obj.value(QStringLiteral("formatVersion")).toInt(), 1);
    QCOMPARE(obj.value(QStringLiteral("title")).toString(), opts.gameTitle);
    QCOMPARE(obj.value(QStringLiteral("slug")).toString(), opts.gameSlug);
    QCOMPARE(obj.value(QStringLiteral("plugin")).toString(), QFileInfo(tplRes.pluginPath).fileName());
    QCOMPARE(obj.value(QStringLiteral("dataDir")).toString(), QStringLiteral("Data"));
    QCOMPARE(obj.value(QStringLiteral("startCell")).toString(), tplRes.startCellEditorId);
    QCOMPARE(obj.value(QStringLiteral("schema")).toString(), QStringLiteral("Skyrim"));
    QCOMPARE(obj.value(QStringLiteral("requiresRetailOwnership")).toBool(true), false);
    QCOMPARE(obj.value(QStringLiteral("requiredRetailMaster")).toString(), QString());

    // Verify strict blocking of retail files
    QVERIFY(res.retailFilesBlocked >= 3);
    QVERIFY(res.blockedFiles.contains(QStringLiteral("Skyrim.esm"), Qt::CaseInsensitive));
    QVERIFY(res.blockedFiles.contains(QStringLiteral("Data.bsa"), Qt::CaseInsensitive));
    QVERIFY(res.blockedFiles.contains(QStringLiteral("Textures.ba2"), Qt::CaseInsensitive));

    QDirIterator dataIt(outputDir + QStringLiteral("/Data"), QDir::Files, QDirIterator::Subdirectories);
    while (dataIt.hasNext()) {
        dataIt.next();
        const QString name = dataIt.fileName().toLower();
        QVERIFY2(!name.endsWith(QStringLiteral(".bsa")), qPrintable(dataIt.filePath()));
        QVERIFY2(!name.endsWith(QStringLiteral(".ba2")), qPrintable(dataIt.filePath()));
        QVERIFY2(!GameOwnershipGuard::isReservedRetailMasterName(name), qPrintable(dataIt.filePath()));
    }

    // Verify portable zip contents
    QVERIFY(!res.portableZipPath.isEmpty());
    QVERIFY(QFile::exists(res.portableZipPath));
    QVERIFY(res.portableZipPath.endsWith(QStringLiteral("_portable.zip")));

    ZipReader zip(res.portableZipPath);
    QVERIFY(zip.isValid());
    QVERIFY(zip.hasEntry(QStringLiteral("game.json")));
    QVERIFY(zip.hasEntry(opts.gameSlug + QStringLiteral(".exe")));
    QVERIFY(zip.hasEntry(QStringLiteral("Data/") + QFileInfo(tplRes.pluginPath).fileName()));
    QVERIFY(zip.hasEntry(QStringLiteral("Data/Scripts/hello.lua")));
    QVERIFY(!zip.hasEntry(QStringLiteral("Data/Skyrim.esm")));
    QVERIFY(!zip.hasEntry(QStringLiteral("Data/Data.bsa")));
    QVERIFY(!zip.hasEntry(QStringLiteral("Data/Textures.ba2")));
    QVERIFY(!zip.hasEntry(QStringLiteral("Qt6Core.dll")));
}

void TestGameExporter::testExporterRejectsUnownedRetailMod()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString sourceDataDir = tmp.path() + QStringLiteral("/src_data");
    const QString outputDir = tmp.path() + QStringLiteral("/export_out");
    const QString modPath = sourceDataDir + QStringLiteral("/UnlicensedMod.esm");
    QVERIFY(writeMinimalPlugin(modPath, /*tes3=*/false, { QStringLiteral("Skyrim.esm") }));

    const QString dummyPlayerExe = tmp.path() + QStringLiteral("/openck_engine.exe");
    QVERIFY(writeBytes(dummyPlayerExe, QByteArray("MZ")));

    GameExportOptions opts;
    opts.pluginPath = modPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = QStringLiteral("Unlicensed Retail Mod");
    opts.gameSlug = QStringLiteral("unlicensed_retail_mod");
    opts.playerBinaryOverride = dummyPlayerExe;

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const GameExportResult res = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY(!res.ok);
    QVERIFY(!res.ownershipCheck.allowed);
    QCOMPARE(res.ownershipCheck.requiredGame, Game_Skyrim);
    QVERIFY(!res.error.isEmpty());
    QVERIFY(!QFile::exists(outputDir + QStringLiteral("/unlicensed_retail_mod.exe")));
}

void TestGameExporter::testGameplayRuntimeSimulation()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString sourceDataDir = tmp.path() + QStringLiteral("/src_data");
    const QString outputDir = tmp.path() + QStringLiteral("/export_out");

    GameTemplateConfig tplCfg;
    tplCfg.kind = GameTemplateKind::FantasyRpgStarter;
    tplCfg.schemaFormat = GameFormat::Game::Skyrim;
    tplCfg.gameTitle = QStringLiteral("Chronicles of the Sunforge");
    tplCfg.author = QStringLiteral("OpenCK Creator");
    tplCfg.outputDataDir = sourceDataDir;

    const GameTemplateResult tplRes = GameTemplate::createInDirectory(tplCfg);
    QVERIFY2(tplRes.ok, qPrintable(tplRes.error));

    QString playerBinary = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("openck_engine.exe"));
    if (!QFile::exists(playerBinary)) {
        playerBinary = tmp.path() + QStringLiteral("/stub_player/openck_engine.exe");
        QByteArray fakeExe("MZ");
        fakeExe.append(QByteArray(128, '\0'));
        fakeExe.append("vcruntime140.dll\0", 16);
        QVERIFY(writeBytes(playerBinary, fakeExe));
    }

    GameExportOptions opts;
    opts.pluginPath = tplRes.pluginPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = tplCfg.gameTitle;
    opts.gameSlug = GameExporter::slugify(tplCfg.gameTitle);
    opts.author = tplCfg.author;
    opts.version = QStringLiteral("2.0.0");
    opts.startCell = tplRes.startCellEditorId;
    opts.schemaName = QStringLiteral("Skyrim");
    opts.bundleAssets = true;
    opts.createPortableZip = false;
    opts.playerBinaryOverride = playerBinary;

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const GameExportResult exportRes = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY2(exportRes.ok, qPrintable(exportRes.error));

    // 1. Load exported game.json into headless GameRuntimeState and tick at 60 Hz
    GameRuntimeState runtime;
    QString err;
    QVERIFY2(runtime.loadFromGameJson(exportRes.gameJsonPath, &err, emptyScanner), qPrintable(err));
    QVERIFY(runtime.isLoaded());
    QCOMPARE(runtime.currentCellEditorId(), QStringLiteral("Starter_SunforgeKeep"));

    runtime.tick(1.0f / 60.0f);

    // 2. Approach Starter_ElderAlaric, start dialogue, select topic -> quest stage 10 + Sunsteel Blade
    runtime.setPlayerPose(QVector3D(0.0f, 160.0f, 0.0f), 0.0f, 0.0f);
    const GameRuntimeState::ActionResult talkRes = runtime.activateNearest();
    QVERIFY2(talkRes.ok, qPrintable(talkRes.message));
    QVERIFY(talkRes.dialogueStarted);
    QVERIFY(runtime.isInDialogue());

    const QVector<GameRuntimeState::DialogueTopicView> topics = runtime.availableDialogueTopics();
    QVERIFY(!topics.isEmpty());
    const GameRuntimeState::DialogueResponseView resp = runtime.selectDialogueTopic(0);
    QVERIFY(resp.ok);
    QCOMPARE(runtime.getQuestStage(QStringLiteral("Starter_SunforgeTrial")), 10);
    QVERIFY(runtime.getItemCount(QStringLiteral("Starter_SunsteelBlade")) >= 1);
    runtime.closeDialogue();
    QVERIFY(!runtime.isInDialogue());

    // 3. Equip Sunsteel Blade, test attackPrimary(), test castEquippedSpell(), loot Armory Chest
    QVERIFY(runtime.equipItem(QStringLiteral("Starter_SunsteelBlade")));
    QCOMPARE(runtime.equippedWeaponId(), QStringLiteral("Starter_SunsteelBlade"));

    const GameRuntimeState::ActionResult swingRes = runtime.attackPrimary();
    QVERIFY2(swingRes.ok, qPrintable(swingRes.message));
    QVERIFY(!runtime.activeTracerBeams().isEmpty());

    const float magickaBefore = runtime.playerStats().magicka;
    const GameRuntimeState::ActionResult spellRes = runtime.castEquippedSpell();
    QVERIFY2(spellRes.ok, qPrintable(spellRes.message));
    QVERIFY(runtime.playerStats().magicka < magickaBefore);

    // Move right beside Starter_ArmoryChest (240, 200, 0) and loot it
    runtime.setPlayerPose(QVector3D(240.0f, 220.0f, 0.0f), 180.0f, 0.0f);
    const GameRuntimeState::ActionResult lootRes = runtime.activateNearest();
    QVERIFY2(lootRes.ok, qPrintable(lootRes.message));
    QCOMPARE(lootRes.actionType, QStringLiteral("container"));
    QVERIFY(runtime.getItemCount(QStringLiteral("Starter_SunwardCuirass")) >= 1);
    QVERIFY(runtime.getItemCount(QStringLiteral("Starter_VitalityDraught")) >= 2);
    QVERIFY(runtime.getItemCount(QStringLiteral("Starter_SunsteelBlade")) >= 2);

    // 4. Move near XTEL door (0, 560, 0) and transition into Starter_IronvaultCatacomb
    QSignalSpy cellSpy(&runtime, &GameRuntimeState::cellChanged);
    runtime.setPlayerPose(QVector3D(0.0f, 520.0f, 0.0f), 0.0f, 0.0f);
    const GameRuntimeState::ActionResult doorRes = runtime.activateNearest();
    QVERIFY2(doorRes.ok, qPrintable(doorRes.message));
    QVERIFY(doorRes.cellChanged);
    QCOMPARE(cellSpy.count(), 1);
    QCOMPARE(runtime.currentCellEditorId(), QStringLiteral("Starter_IronvaultCatacomb"));

    // 5. Locate Starter_AshbladeRaider, defeat via combat in range, and tick GameMode SCPT
    auto findBoss = [&]() -> const GameRuntimeState::LiveNpc* {
        for (const GameRuntimeState::LiveNpc& npc : runtime.liveNpcs()) {
            if (npc.editorId.compare(QStringLiteral("Starter_AshbladeRaider"), Qt::CaseInsensitive) == 0)
                return &npc;
        }
        return nullptr;
    };

    const GameRuntimeState::LiveNpc* boss = findBoss();
    QVERIFY(boss != nullptr);
    QVERIFY(!boss->dead);

    // Clear any prior attack cooldown and position within melee range facing boss
    for (int t = 0; t < 25; ++t)
        runtime.tick(1.0f / 60.0f);

    for (int attempt = 0; attempt < 25; ++attempt) {
        boss = findBoss();
        QVERIFY(boss != nullptr);
        if (boss->dead)
            break;
        const QVector3D bossPos = boss->position;
        runtime.setPlayerPose(bossPos + QVector3D(0.0f, -80.0f, 0.0f), 0.0f, 0.0f);
        const GameRuntimeState::ActionResult atk = runtime.attackPrimary();
        QVERIFY2(atk.ok, qPrintable(atk.message));
        for (int t = 0; t < 22; ++t)
            runtime.tick(1.0f / 60.0f);
    }

    boss = findBoss();
    QVERIFY(boss != nullptr);
    QVERIFY(boss->dead);
    QVERIFY(runtime.isActorDead(QStringLiteral("Starter_AshbladeRaider")));

    runtime.tick(1.0f / 60.0f);
    QCOMPARE(runtime.getQuestStage(QStringLiteral("Starter_SunforgeTrial")), 20);

    // 6. Quicksave (F5) and reload (F9) into a fresh GameRuntimeState
    const QString savePath = outputDir + QStringLiteral("/Data/Saves/quicksave.json");
    QVERIFY2(runtime.saveToJson(savePath, &err), qPrintable(err));
    QVERIFY(QFile::exists(savePath));

    const QVector3D savedPos = runtime.playerPosition();
    const int savedBladeCount = runtime.getItemCount(QStringLiteral("Starter_SunsteelBlade"));

    GameRuntimeState restored;
    QVERIFY2(restored.loadFromGameJson(exportRes.gameJsonPath, &err, emptyScanner), qPrintable(err));
    QVERIFY2(restored.loadFromJson(savePath, &err), qPrintable(err));

    QCOMPARE(restored.currentCellEditorId(), QStringLiteral("Starter_IronvaultCatacomb"));
    QVERIFY((restored.playerPosition() - savedPos).length() < 0.01f);
    QCOMPARE(restored.getItemCount(QStringLiteral("Starter_SunsteelBlade")), savedBladeCount);
    QVERIFY(restored.isActorDead(QStringLiteral("Starter_AshbladeRaider")));
    QCOMPARE(restored.getQuestStage(QStringLiteral("Starter_SunforgeTrial")), 20);
}

void TestGameExporter::testSameCellQuickloadRestoresNpcState()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString sourceDataDir = tmp.path() + QStringLiteral("/src_data");
    const QString outputDir = tmp.path() + QStringLiteral("/export_out");

    GameTemplateConfig tplCfg;
    tplCfg.kind = GameTemplateKind::FantasyRpgStarter;
    tplCfg.schemaFormat = GameFormat::Game::Skyrim;
    tplCfg.gameTitle = QStringLiteral("Chronicles of the Sunforge");
    tplCfg.author = QStringLiteral("OpenCK Creator");
    tplCfg.outputDataDir = sourceDataDir;

    const GameTemplateResult tplRes = GameTemplate::createInDirectory(tplCfg);
    QVERIFY2(tplRes.ok, qPrintable(tplRes.error));

    QString playerBinary = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("openck_engine.exe"));
    if (!QFile::exists(playerBinary)) {
        playerBinary = tmp.path() + QStringLiteral("/stub_player/openck_engine.exe");
        QByteArray fakeExe("MZ");
        fakeExe.append(QByteArray(128, '\0'));
        fakeExe.append("vcruntime140.dll\0", 16);
        QVERIFY(writeBytes(playerBinary, fakeExe));
    }

    GameExportOptions opts;
    opts.pluginPath = tplRes.pluginPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = tplCfg.gameTitle;
    opts.gameSlug = GameExporter::slugify(tplCfg.gameTitle);
    opts.author = tplCfg.author;
    opts.version = QStringLiteral("2.0.0");
    opts.startCell = tplRes.startCellEditorId;
    opts.schemaName = QStringLiteral("Skyrim");
    opts.bundleAssets = true;
    opts.createPortableZip = false;
    opts.playerBinaryOverride = playerBinary;

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const GameExportResult exportRes = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY2(exportRes.ok, qPrintable(exportRes.error));

    GameRuntimeState runtime;
    QString err;
    QVERIFY2(runtime.loadFromGameJson(exportRes.gameJsonPath, &err, emptyScanner), qPrintable(err));

    // Transition into Starter_IronvaultCatacomb where Starter_AshbladeRaider is alive
    runtime.setPlayerPose(QVector3D(0.0f, 520.0f, 0.0f), 0.0f, 0.0f);
    const GameRuntimeState::ActionResult doorRes = runtime.activateNearest();
    QVERIFY2(doorRes.ok, qPrintable(doorRes.message));
    QCOMPARE(runtime.currentCellEditorId(), QStringLiteral("Starter_IronvaultCatacomb"));

    auto findBoss = [&]() -> const GameRuntimeState::LiveNpc* {
        for (const GameRuntimeState::LiveNpc& npc : runtime.liveNpcs()) {
            if (npc.editorId.compare(QStringLiteral("Starter_AshbladeRaider"), Qt::CaseInsensitive) == 0)
                return &npc;
        }
        return nullptr;
    };

    const GameRuntimeState::LiveNpc* boss = findBoss();
    QVERIFY(boss != nullptr);
    QVERIFY(!boss->dead);
    QVERIFY(boss->health > 0.0f);

    // Save (F5) while boss is alive in Starter_IronvaultCatacomb
    const QString quicksaveAlivePath = outputDir + QStringLiteral("/Data/Saves/quicksave_alive.json");
    QVERIFY2(runtime.saveToJson(quicksaveAlivePath, &err), qPrintable(err));

    // Defeat boss in the same cell
    runtime.killActor(QStringLiteral("Starter_AshbladeRaider"));
    boss = findBoss();
    QVERIFY(boss != nullptr);
    QVERIFY(boss->dead);
    QCOMPARE(boss->health, 0.0f);
    QVERIFY(runtime.isActorDead(QStringLiteral("Starter_AshbladeRaider")));

    // Quickload (F9) while still in Starter_IronvaultCatacomb -> boss must restore alive
    QVERIFY2(runtime.loadFromJson(quicksaveAlivePath, &err), qPrintable(err));
    QCOMPARE(runtime.currentCellEditorId(), QStringLiteral("Starter_IronvaultCatacomb"));
    boss = findBoss();
    QVERIFY(boss != nullptr);
    QVERIFY(!boss->dead);
    QVERIFY(boss->health > 0.0f);
    QVERIFY(!runtime.isActorDead(QStringLiteral("Starter_AshbladeRaider")));
}

void TestGameExporter::testRetailSmokeLoad()
{
    const QVector<GameOwnershipGuard::DetectedRetailInstall> installs =
        GameOwnershipGuard::scanLicensedInstalls();

    const GameOwnershipGuard::DetectedRetailInstall* chosen = nullptr;
    QString primaryMaster;
    for (const auto& inst : installs) {
        if (inst.gameId == Game_Morrowind) {
            chosen = &inst;
            primaryMaster = QStringLiteral("Morrowind.esm");
            break;
        }
        if ((inst.gameId == Game_SkyrimSpecialEdition
             || inst.gameId == Game_SkyrimAnniversaryEdition
             || inst.gameId == Game_Skyrim)
            && chosen == nullptr) {
            chosen = &inst;
            primaryMaster = QStringLiteral("Skyrim.esm");
        }
    }

    if (!chosen)
        QSKIP("No licensed Morrowind or Skyrim SE install found on host");

    QString esmPath = QDir(chosen->dataPath).filePath(primaryMaster);
    if (!QFileInfo::exists(esmPath)) {
        const QFileInfoList entries = QDir(chosen->dataPath).entryInfoList(
            { QStringLiteral("*.esm") }, QDir::Files | QDir::NoDotAndDotDot);
        for (const QFileInfo& fi : entries) {
            if (fi.fileName().compare(primaryMaster, Qt::CaseInsensitive) == 0) {
                esmPath = fi.absoluteFilePath();
                break;
            }
        }
    }
    QVERIFY2(QFileInfo::exists(esmPath), qPrintable(esmPath));

    const auto ownership = GameOwnershipGuard::verifyExecutionAllowed(esmPath);
    QVERIFY2(ownership.allowed, qPrintable(ownership.reason));
    QCOMPARE(ownership.requirement, GameOwnershipGuard::OwnershipRequirement::RetailBaseRequired);

    GameRuntimeState retailState;
    QString err;
    QVERIFY2(retailState.loadPlugin(esmPath, chosen->dataPath, QString(), &err), qPrintable(err));
    QVERIFY(retailState.isLoaded());
    QVERIFY(!retailState.currentCellEditorId().isEmpty() || retailState.currentCellFormId() != 0);
    QVERIFY(!retailState.currentCellRefs().isEmpty() || !retailState.worldAabbs().isEmpty());
}

void TestGameExporter::testStandaloneExeAndGuardCli()
{
    const QString openckEnginePath = QDir(QCoreApplication::applicationDirPath())
                                         .filePath(QStringLiteral("openck_engine.exe"));
    QVERIFY2(QFile::exists(openckEnginePath),
             qPrintable(QStringLiteral("openck_engine.exe not found at %1").arg(openckEnginePath)));

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    const QString sourceDataDir = tmp.path() + QStringLiteral("/src_data");
    const QString outputDir = tmp.path() + QStringLiteral("/standalone_export");

    // 1. Export Fantasy RPG into isolated QTemporaryDir using default openck_engine.exe resolution.
    GameTemplateConfig tplCfg;
    tplCfg.kind = GameTemplateKind::FantasyRpgStarter;
    tplCfg.schemaFormat = GameFormat::Game::Skyrim;
    tplCfg.gameTitle = QStringLiteral("Chronicles of the Sunforge");
    tplCfg.author = QStringLiteral("OpenCK Creator");
    tplCfg.outputDataDir = sourceDataDir;

    const GameTemplateResult tplRes = GameTemplate::createInDirectory(tplCfg);
    QVERIFY2(tplRes.ok, qPrintable(tplRes.error));
    QVERIFY(writeBytes(sourceDataDir + QStringLiteral("/Scripts/hello.lua"),
                       QByteArray("show_message('hello from lua')\n")));

    GameExportOptions opts;
    opts.pluginPath = tplRes.pluginPath;
    opts.sourceDataDir = sourceDataDir;
    opts.outputDir = outputDir;
    opts.gameTitle = tplCfg.gameTitle;
    opts.gameSlug = GameExporter::slugify(tplCfg.gameTitle);
    opts.author = tplCfg.author;
    opts.version = QStringLiteral("1.0.0");
    opts.startCell = tplRes.startCellEditorId;
    opts.schemaName = QStringLiteral("Skyrim");
    opts.bundleAssets = true;
    opts.createPortableZip = false;

    const auto emptyScanner = []() -> QVector<GameOwnershipGuard::DetectedRetailInstall> {
        return {};
    };
    const GameExportResult exportRes = GameExporter::exportGame(opts, emptyScanner);
    QVERIFY2(exportRes.ok, qPrintable(exportRes.error));
    QVERIFY(QFile::exists(exportRes.exePath));
    QCOMPARE(QFileInfo(exportRes.exePath).size(), QFileInfo(openckEnginePath).size());
    QVERIFY(QFile::exists(outputDir + QStringLiteral("/Data/Scripts/hello.lua")));

    // 2. Verify zero Qt6 runtime DLLs/plugin dirs anywhere in the exported folder.
    {
        QDirIterator it(outputDir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QString lower = it.fileName().toLower();
            QVERIFY2(!(lower.endsWith(QStringLiteral(".dll"))
                       && (lower.startsWith(QStringLiteral("qt6"))
                           || lower.startsWith(QStringLiteral("qtadvanceddocking")))),
                     qPrintable(QStringLiteral("Qt runtime leaked into export: %1").arg(it.filePath())));
        }
    }
    const QStringList qtPluginDirs = {
        QStringLiteral("platforms"),
        QStringLiteral("styles"),
        QStringLiteral("imageformats"),
        QStringLiteral("tls"),
    };
    for (const QString& qtDir : qtPluginDirs)
        QVERIFY2(!QDir(outputDir + QLatin1Char('/') + qtDir).exists(), qPrintable(qtDir));

    QProcessEnvironment isolatedEnv;
    isolatedEnv.insert(QStringLiteral("PATH"), QStringLiteral("C:\\Windows\\System32"));
    isolatedEnv.insert(QStringLiteral("SystemRoot"), QStringLiteral("C:\\Windows"));

    // 3. Verify <GameSlug>.exe --version runs standalone with restricted PATH.
    {
        QProcess proc;
        proc.setWorkingDirectory(outputDir);
        proc.setProcessEnvironment(isolatedEnv);
        proc.start(exportRes.exePath, { QStringLiteral("--version") });
        QVERIFY2(proc.waitForStarted(5000), qPrintable(proc.errorString()));
        QVERIFY2(proc.waitForFinished(10000), qPrintable(proc.errorString()));
        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(proc.exitCode(), 0);
        const QString stdOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        const QString expectedVersion = QStringLiteral("openck_engine 3.0.0");
        QVERIFY2(stdOut == expectedVersion,
                 qPrintable(QStringLiteral("Unexpected --version output: '%1' (expected '%2')")
                                .arg(stdOut, expectedVersion)));
    }

    // 4. Verify --headless-load passes with restricted PATH.
    {
        QProcess proc;
        proc.setWorkingDirectory(outputDir);
        proc.setProcessEnvironment(isolatedEnv);
        proc.start(exportRes.exePath, { QStringLiteral("--headless-load"), exportRes.gameJsonPath });
        QVERIFY2(proc.waitForStarted(5000), qPrintable(proc.errorString()));
        QVERIFY2(proc.waitForFinished(15000), qPrintable(proc.errorString()));
        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        const QString stdOut = QString::fromUtf8(proc.readAllStandardOutput());
        const QString stdErr = QString::fromUtf8(proc.readAllStandardError());
        QVERIFY2(proc.exitCode() == 0,
                 qPrintable(QStringLiteral("headless-load failed (code %1): %2\n%3")
                                .arg(proc.exitCode())
                                .arg(stdOut, stdErr)));
        QVERIFY2(stdOut.contains(QStringLiteral("PASS: ESM + NIFs + Jolt collision loaded with zero errors")),
                 qPrintable(stdOut));
        QVERIFY2(stdOut.contains(QStringLiteral("openck_engine 3.0.0 --headless-load")),
                 qPrintable(stdOut));
    }

    // 5. Verify CLI ownership rejection (exit 2) on unowned reserved retail master + MAST mod
    //    through --game, --headless-load and positional game.json.
    const QVector<GameOwnershipGuard::DetectedRetailInstall> hostInstalls =
        GameOwnershipGuard::scanLicensedInstalls();
    auto isGameInstalled = [&](GameId required) -> bool {
        for (const auto& inst : hostInstalls) {
            if (inst.gameId == required)
                return true;
            if (required == Game_Skyrim
                && (inst.gameId == Game_SkyrimSpecialEdition
                    || inst.gameId == Game_SkyrimAnniversaryEdition)) {
                return true;
            }
        }
        return false;
    };

    const QStringList candidates = {
        QStringLiteral("Fallout3.esm"),
        QStringLiteral("FalloutNV.esm"),
        QStringLiteral("Oblivion.esm"),
        QStringLiteral("Fallout4.esm"),
        QStringLiteral("Skyrim.esm"),
        QStringLiteral("Morrowind.esm"),
        QStringLiteral("Starfield.esm")
    };
    QString unownedMaster;
    for (const QString& cand : candidates) {
        const GameId req = GameOwnershipGuard::requiredGameForMaster(cand);
        if (req != Game_None && !isGameInstalled(req)) {
            unownedMaster = cand;
            break;
        }
    }
    if (unownedMaster.isEmpty())
        QSKIP("All 7 retail base games are installed on this host");

    const QString guardDir = tmp.path() + QStringLiteral("/guard_cli");
    const bool isTes3 = (unownedMaster.compare(QStringLiteral("Morrowind.esm"), Qt::CaseInsensitive) == 0);
    const QString retailEsmPath = guardDir + QLatin1Char('/') + unownedMaster;
    const QString dependentModPath = guardDir + QStringLiteral("/UnownedDependentMod.esm");
    QVERIFY(writeMinimalPlugin(retailEsmPath, isTes3));
    QVERIFY(writeMinimalPlugin(dependentModPath, isTes3, { unownedMaster }));

    auto writeGuardManifest = [&](const QString& manifestName, const QString& pluginFileName) -> QString {
        const QString manifestPath = guardDir + QLatin1Char('/') + manifestName;
        QJsonObject obj;
        obj.insert(QStringLiteral("formatVersion"), 1);
        obj.insert(QStringLiteral("title"), QStringLiteral("Guard CLI"));
        obj.insert(QStringLiteral("plugin"), pluginFileName);
        obj.insert(QStringLiteral("dataDir"), QStringLiteral("."));
        obj.insert(QStringLiteral("startCell"), QStringLiteral("GuardCell"));
        if (!writeBytes(manifestPath, QJsonDocument(obj).toJson(QJsonDocument::Compact)))
            return QString();
        return manifestPath;
    };

    struct GuardCase {
        const char* label;
        QString pluginPath;
    };
    const GuardCase guardCases[] = {
        { "reserved_master", retailEsmPath },
        { "dependent_mod", dependentModPath },
    };
    for (const GuardCase& gc : guardCases) {
        const QString jsonPath = writeGuardManifest(QStringLiteral("guard_") + QLatin1String(gc.label) + QStringLiteral(".json"),
                                                    QFileInfo(gc.pluginPath).fileName());
        QVERIFY(!jsonPath.isEmpty());
        const QVector<QStringList> invocations = {
            { QStringLiteral("--game"), jsonPath },
            { QStringLiteral("--headless-load"), jsonPath },
            { jsonPath },
        };
        for (const QStringList& args : invocations) {
            QProcess proc;
            proc.setWorkingDirectory(outputDir);
            proc.setProcessEnvironment(isolatedEnv);
            proc.start(exportRes.exePath, args);
            QVERIFY2(proc.waitForStarted(5000), qPrintable(proc.errorString()));
            QVERIFY2(proc.waitForFinished(10000), qPrintable(proc.errorString()));
            QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
            const QString stdErr = QString::fromUtf8(proc.readAllStandardError());
            QVERIFY2(proc.exitCode() == 2,
                     qPrintable(QStringLiteral("Expected exit 2 for %1 (%2), got %3; stderr=%4")
                                    .arg(QLatin1String(gc.label), args.join(QLatin1Char(' ')))
                                    .arg(proc.exitCode())
                                    .arg(stdErr)));
            QVERIFY2(stdErr.contains(QStringLiteral("Ownership"), Qt::CaseInsensitive)
                         || stdErr.contains(QStringLiteral("owned"), Qt::CaseInsensitive)
                         || stdErr.contains(QStringLiteral("verify"), Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("Unexpected stderr for %1: %2").arg(QLatin1String(gc.label), stdErr)));
        }
    }
}

QTEST_MAIN(TestGameExporter)
#include "test_gameexporter.moc"
