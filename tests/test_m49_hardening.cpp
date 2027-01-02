// OpenCK v4.0 M49: Hardening, save schema v2 migration, Unicode path safety,
// Win32 CrashHandler formatter, and conditional Blender NIF round-trip audit.

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "game/GameSession.hpp"
#include "engine/src/CrashHandler.hpp"
#include "src/model/game/gametemplate.hpp"

namespace {

using openck::GameSession;
using openck::PhysicsWorld;
using openck::Vec3;

struct Bytes {
    std::vector<uint8_t> b;

    void U8(uint8_t v) { b.push_back(v); }
    void U16(uint16_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    }
    void U32(uint32_t v)
    {
        b.push_back(static_cast<uint8_t>(v & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
        b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
    }
    void I32(int32_t v) { U32(static_cast<uint32_t>(v)); }
    void F32(float v)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Raw(const void *data, size_t size)
    {
        const auto *p = static_cast<const uint8_t *>(data);
        b.insert(b.end(), p, p + size);
    }
    void Str(const std::string &s) { Raw(s.data(), s.size()); }
    void Append(const Bytes &other) { b.insert(b.end(), other.b.begin(), other.b.end()); }
};

void AddTes3Sub(Bytes &record, const char *tag, const Bytes &payload)
{
    record.Str(std::string(tag, 4));
    record.U32(static_cast<uint32_t>(payload.b.size()));
    record.Append(payload);
}

void AddTes3Record(Bytes &out, const char *tag, const Bytes &payload)
{
    out.Str(std::string(tag, 4));
    out.U32(static_cast<uint32_t>(payload.b.size()));
    out.U32(0);
    out.U32(0);
    out.Append(payload);
}

void AppendTes3Header(Bytes &out)
{
    Bytes payload;
    Bytes hedr;
    hedr.F32(1.2f);
    hedr.U32(1);
    hedr.U32(0);
    AddTes3Sub(payload, "HEDR", hedr);
    AddTes3Record(out, "TES3", payload);
}

void AddTes3Object(Bytes &out, const char *type, const char *editorId, const char *fullName, const char *modelPath)
{
    Bytes payload;
    Bytes name;
    name.Str(editorId);
    name.U8(0);
    AddTes3Sub(payload, "NAME", name);
    if (fullName != nullptr && fullName[0] != '\0') {
        Bytes fnam;
        fnam.Str(fullName);
        fnam.U8(0);
        AddTes3Sub(payload, "FNAM", fnam);
    }
    if (modelPath != nullptr && modelPath[0] != '\0') {
        Bytes modl;
        modl.Str(modelPath);
        modl.U8(0);
        AddTes3Sub(payload, "MODL", modl);
    }
    AddTes3Record(out, type, payload);
}

void AddTes3CellRecord(Bytes &out, const char *editorId, uint32_t flags, int32_t gridX, int32_t gridY,
                       const std::vector<Bytes> &refs)
{
    Bytes cell;
    Bytes name;
    name.Str(editorId);
    name.U8(0);
    AddTes3Sub(cell, "NAME", name);
    Bytes data;
    data.U32(flags);
    data.I32(gridX);
    data.I32(gridY);
    AddTes3Sub(cell, "DATA", data);
    for (const Bytes &ref : refs)
        cell.Append(ref);
    AddTes3Record(out, "CELL", cell);
}

Bytes MakeTes3Ref(uint32_t refNum, const char *base, float x, float y, float z)
{
    Bytes ref;
    Bytes frmr;
    frmr.U32(refNum);
    AddTes3Sub(ref, "FRMR", frmr);
    Bytes name;
    name.Str(base);
    name.U8(0);
    AddTes3Sub(ref, "NAME", name);
    Bytes data;
    data.F32(x);
    data.F32(y);
    data.F32(z);
    data.F32(0.0f);
    data.F32(0.0f);
    data.F32(0.0f);
    AddTes3Sub(ref, "DATA", data);
    return ref;
}

void AddNif4String(Bytes &out, const std::string &s)
{
    out.U32(static_cast<uint32_t>(s.size()));
    out.Str(s);
}

std::vector<uint8_t> BuildQuadNif4()
{
    Bytes out;
    out.Str("NetImmerse File Format, Version 4.0.0.2\n");
    out.U32(0x04000002u);
    out.U32(3);
    {
        Bytes data;
        data.U16(4);
        data.I32(1);
        const float verts[12] = {-100, -100, 0, 100, -100, 0, 100, 100, 0, -100, 100, 0};
        for (float v : verts)
            data.F32(v);
        data.I32(1);
        const float normals[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        for (float v : normals)
            data.F32(v);
        data.F32(0);
        data.F32(0);
        data.F32(0);
        data.F32(10.0f);
        data.I32(0);
        data.U16(1);
        data.I32(1);
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        for (float v : uvs)
            data.F32(v);
        data.U16(2);
        data.U32(6);
        const uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
        for (uint16_t i : idx)
            data.U16(i);
        data.U16(0);
        AddNif4String(out, "NiTriShapeData");
        out.Append(data);
    }
    {
        Bytes node;
        AddNif4String(node, "TestRoot");
        node.I32(-1);
        node.I32(-1);
        node.U16(0);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            node.F32(v);
        node.F32(1.0f);
        node.F32(0);
        node.F32(0);
        node.F32(0);
        node.U32(0);
        node.I32(0);
        node.U32(1);
        node.I32(2);
        node.U32(0);
        AddNif4String(out, "NiNode");
        out.Append(node);
    }
    {
        Bytes shape;
        AddNif4String(shape, "TestShape");
        shape.I32(-1);
        shape.I32(-1);
        shape.U16(0);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (float v : identity)
            shape.F32(v);
        shape.F32(1.0f);
        shape.F32(0);
        shape.F32(0);
        shape.F32(0);
        shape.U32(0);
        shape.I32(0);
        shape.I32(0);
        shape.I32(-1);
        AddNif4String(out, "NiTriShape");
        out.Append(shape);
    }
    out.U32(1);
    out.I32(1);
    return out.b;
}

bool WriteBytesUtf8(const std::string &utf8Path, const std::vector<uint8_t> &bytes)
{
    const std::filesystem::path p = std::filesystem::u8path(utf8Path);
    std::error_code ec;
    if (!p.parent_path().empty())
        std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

std::string ReadTextUtf8(const std::string &utf8Path)
{
    std::ifstream in(std::filesystem::u8path(utf8Path), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string BuildSyntheticTes3Plugin(const QString &baseDir)
{
    const std::string dataDir = baseDir.toStdString();
    const std::string nifPath = dataDir + "/meshes/test/floor.nif";
    if (!WriteBytesUtf8(nifPath, BuildQuadNif4()))
        return {};

    Bytes esm;
    AppendTes3Header(esm);
    AddTes3Object(esm, "STAT", "FloorStat", "Floor", "meshes\\test\\floor.nif");
    AddTes3CellRecord(esm, "TestHall", 0x1, 0, 0, {MakeTes3Ref(1, "FloorStat", 0, 0, 0)});
    const std::string esmPath = dataDir + "/hardening_test.esm";
    if (!WriteBytesUtf8(esmPath, esm.b))
        return {};
    return esmPath;
}

QString FindAuditScript()
{
#ifdef OPENCK_SOURCE_DIR
    const QString macroPath = QString::fromUtf8(OPENCK_SOURCE_DIR) + QStringLiteral("/tools/audit_blender_roundtrip.py");
    if (QFileInfo::exists(macroPath))
        return macroPath;
#endif
    const QStringList roots = {QCoreApplication::applicationDirPath(), QDir::currentPath()};
    for (const QString &root : roots) {
        QDir dir(root);
        for (int depth = 0; depth < 6; ++depth) {
            const QString candidate = dir.filePath(QStringLiteral("tools/audit_blender_roundtrip.py"));
            if (QFileInfo::exists(candidate))
                return candidate;
            if (!dir.cdUp())
                break;
        }
    }
    return {};
}

} // namespace

class TestM49Hardening : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void testUnicodePathSaveLoad();
    void testSaveSchemaMigrationAndRejection();
    void testCrashHandlerFormatReport();
    void testBlenderRoundTripAudit();
};

void TestM49Hardening::initTestCase()
{
    PhysicsWorld::InitializeJolt();
}

void TestM49Hardening::cleanupTestCase()
{
    PhysicsWorld::ShutdownJolt();
}

void TestM49Hardening::testUnicodePathSaveLoad()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString unicodeDir = tempDir.filePath(QStringLiteral("Caf\u00e9_\u4e16\u754c_Test"));
    QVERIFY(QDir().mkpath(unicodeDir));

    const std::string esmPath = BuildSyntheticTes3Plugin(unicodeDir);
    QVERIFY(!esmPath.empty());

    const std::string savePath = (unicodeDir + QStringLiteral("/save.json")).toStdString();

    {
        GameSession session;
        std::string error;
        QVERIFY2(session.Initialize(esmPath, &error, "TestHall"), error.c_str());
        session.SetPlayerPosition({1.25f, 0.5f, -2.75f});
        session.SetPlayerAim(0.4f, -0.1f);
        session.Stats().health = 77.5f;
        session.SetQuestStage("M49_TestQuest", 20);
        session.AddItem("TestPotion", 3, "ALCH");

        error.clear();
        QVERIFY2(session.Save(savePath, &error), error.c_str());

        const std::string jsonText = ReadTextUtf8(savePath);
        QVERIFY(!jsonText.empty());
        QVERIFY2(jsonText.find("\"saveSchemaVersion\": 3") != std::string::npos,
                 "Saved JSON must contain saveSchemaVersion: 3");
    }

    {
        GameSession loader;
        std::string error;
        QVERIFY2(loader.Initialize(esmPath, &error, "TestHall"), error.c_str());
        error.clear();
        QVERIFY2(loader.Load(savePath, &error), error.c_str());
        QCOMPARE(loader.LastLoadedSaveSchemaVersion(), GameSession::kCurrentSaveSchemaVersion);
        QCOMPARE(loader.CellEditorId(), std::string("TestHall"));
        QVERIFY(std::fabs(loader.PlayerPosition().x - 1.25f) < 0.05f);
        QVERIFY(std::fabs(loader.PlayerPosition().z - (-2.75f)) < 0.05f);
        QVERIFY(std::fabs(loader.Stats().health - 77.5f) < 0.05f);
        QCOMPARE(loader.GetQuestStage("M49_TestQuest"), 20);
        QCOMPARE(loader.ItemCount("TestPotion"), 3);
    }
}

void TestM49Hardening::testSaveSchemaMigrationAndRejection()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const std::string esmPath = BuildSyntheticTes3Plugin(tempDir.path());
    QVERIFY(!esmPath.empty());

    // Legacy v1 save JSON without saveSchemaVersion and omitting optional v2 maps/arrays.
    const std::string legacyPath = tempDir.filePath(QStringLiteral("legacy_v1.json")).toStdString();
    const std::string legacyJson =
        "{\n"
        "  \"version\": 1,\n"
        "  \"cell\": \"TestHall\",\n"
        "  \"player\": {\"x\": 2.5, \"y\": 0.5, \"z\": -1.5, \"yaw\": 0.25, \"pitch\": 0.0},\n"
        "  \"stats\": {\"health\": 85, \"maxHealth\": 100, \"magicka\": 40, \"maxMagicka\": 50, "
        "\"stamina\": 90, \"maxStamina\": 100, \"level\": 3, \"xp\": 150, \"dead\": false},\n"
        "  \"inventory\": {\"MISC\": {\"AncientCoin\": 7}},\n"
        "  \"quests\": {\"LegacyQuest\": 10}\n"
        "}\n";
    QVERIFY(WriteBytesUtf8(legacyPath, std::vector<uint8_t>(legacyJson.begin(), legacyJson.end())));

    GameSession session;
    std::string error;
    QVERIFY2(session.Initialize(esmPath, &error, "TestHall"), error.c_str());

    // 1. v1 forward-migration succeeds and preserves all v1 data.
    error.clear();
    QVERIFY2(session.Load(legacyPath, &error), error.c_str());
    QCOMPARE(session.LastLoadedSaveSchemaVersion(), 1);
    QCOMPARE(session.CellEditorId(), std::string("TestHall"));
    QVERIFY(std::fabs(session.PlayerPosition().x - 2.5f) < 0.05f);
    QVERIFY(std::fabs(session.PlayerPosition().z - (-1.5f)) < 0.05f);
    QVERIFY(std::fabs(session.Stats().health - 85.0f) < 0.05f);
    QCOMPARE(session.Stats().level, 3);
    QCOMPARE(session.Stats().xp, 150);
    QCOMPARE(session.ItemCount("AncientCoin"), 7);
    QCOMPARE(session.GetQuestStage("LegacyQuest"), 10);

    // Re-saving upgrades on-disk JSON to schema v3.
    const std::string upgradedPath = tempDir.filePath(QStringLiteral("upgraded_v3.json")).toStdString();
    error.clear();
    QVERIFY2(session.Save(upgradedPath, &error), error.c_str());
    const std::string upgradedText = ReadTextUtf8(upgradedPath);
    QVERIFY(upgradedText.find("\"saveSchemaVersion\": 3") != std::string::npos);

    error.clear();
    QVERIFY2(session.Load(upgradedPath, &error), error.c_str());
    QCOMPARE(session.LastLoadedSaveSchemaVersion(), GameSession::kCurrentSaveSchemaVersion);

    // 2. Reject unsupported future schema version (99) without clobbering lastLoadedSaveSchemaVersion.
    const std::string futurePath = tempDir.filePath(QStringLiteral("future_v99.json")).toStdString();
    const std::string futureJson =
        "{\n"
        "  \"saveSchemaVersion\": 99,\n"
        "  \"cell\": \"TestHall\",\n"
        "  \"player\": {\"x\": 0, \"y\": 0, \"z\": 0, \"yaw\": 0, \"pitch\": 0},\n"
        "  \"stats\": {\"health\": 100, \"maxHealth\": 100, \"magicka\": 50, \"maxMagicka\": 50, "
        "\"stamina\": 100, \"maxStamina\": 100, \"level\": 1, \"xp\": 0, \"dead\": false},\n"
        "  \"inventory\": {}, \"quests\": {}\n"
        "}\n";
    QVERIFY(WriteBytesUtf8(futurePath, std::vector<uint8_t>(futureJson.begin(), futureJson.end())));
    error.clear();
    QVERIFY(!session.Load(futurePath, &error));
    QVERIFY2(error.find("unsupported save schema version 99") != std::string::npos, error.c_str());
    QCOMPARE(session.LastLoadedSaveSchemaVersion(), GameSession::kCurrentSaveSchemaVersion);

    // 3. Reject non-positive schema version (0).
    const std::string zeroPath = tempDir.filePath(QStringLiteral("zero_v0.json")).toStdString();
    const std::string zeroJson =
        "{\n"
        "  \"saveSchemaVersion\": 0,\n"
        "  \"cell\": \"TestHall\"\n"
        "}\n";
    QVERIFY(WriteBytesUtf8(zeroPath, std::vector<uint8_t>(zeroJson.begin(), zeroJson.end())));
    error.clear();
    QVERIFY(!session.Load(zeroPath, &error));
    QVERIFY2(error.find("unsupported save schema version 0") != std::string::npos, error.c_str());
}

void TestM49Hardening::testCrashHandlerFormatReport()
{
    openck::CrashHandler::SetContext("TestPlugin.esm", "TestHall", "NVIDIA Test GPU");

    const std::string report = openck::CrashHandler::FormatCrashReport(
        0xC0000005UL, reinterpret_cast<const void *>(static_cast<std::uintptr_t>(0x140001234ULL)),
        "TestPlugin.esm", "TestHall", "NVIDIA Test GPU", "2026-12-26T18:35:00Z");

    QVERIFY(!report.empty());
    QVERIFY(report.find("2026-12-26T18:35:00Z") != std::string::npos);
    QVERIFY(report.find("ACCESS_VIOLATION") != std::string::npos);
    QVERIFY(report.find("0xC0000005") != std::string::npos);
    QVERIFY(report.find("0x0000000140001234") != std::string::npos);
    QVERIFY(report.find("TestPlugin.esm") != std::string::npos);
    QVERIFY(report.find("TestHall") != std::string::npos);
    QVERIFY(report.find("NVIDIA Test GPU") != std::string::npos);

    const std::string stackReport = openck::CrashHandler::FormatCrashReport(
        0xC00000FDUL, nullptr, "", "", "", "");
    QVERIFY(stackReport.find("STACK_OVERFLOW") != std::string::npos);
    QVERIFY(stackReport.find("(none)") != std::string::npos);
    QVERIFY(stackReport.find("(unknown)") != std::string::npos);
}

void TestM49Hardening::testBlenderRoundTripAudit()
{
    const QString blenderExe = QStringLiteral("C:/Users/max/Projects/OpenCK/build/blender/blender.exe");
    if (!QFileInfo::exists(blenderExe))
        QSKIP("Bundled blender.exe not found at C:/Users/max/Projects/OpenCK/build/blender/blender.exe");

    const QString scriptPath = FindAuditScript();
    if (scriptPath.isEmpty())
        QSKIP("tools/audit_blender_roundtrip.py not found");

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    QString meshError;
    const QString dataDir = tempDir.filePath(QStringLiteral("Data"));
    const QStringList meshes = GameTemplate::ensureStarterMeshes(dataDir, GameTemplateKind::FantasyRpgStarter, &meshError);
    QVERIFY2(!meshes.isEmpty(), qPrintable(meshError));

    const QString nifPath = QDir(dataDir).filePath(meshes.first());
    QVERIFY(QFileInfo::exists(nifPath));

    const QString reportPath = tempDir.filePath(QStringLiteral("blender_audit_report.json"));
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(blenderExe, {
                               QStringLiteral("--background"),
                               QStringLiteral("--python"),
                               scriptPath,
                               QStringLiteral("--"),
                               QStringLiteral("--input"),
                               nifPath,
                               QStringLiteral("--output"),
                               reportPath,
                           });
    QVERIFY2(proc.waitForStarted(30000), qPrintable(proc.errorString()));
    QVERIFY2(proc.waitForFinished(120000), "Blender audit timed out");

    const QByteArray output = proc.readAll();
    QVERIFY2(QFileInfo::exists(reportPath), qPrintable(QString::fromUtf8(output)));

    QFile reportFile(reportPath);
    QVERIFY(reportFile.open(QIODevice::ReadOnly));
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(reportFile.readAll(), &parseError);
    QVERIFY2(parseError.error == QJsonParseError::NoError && doc.isObject(), qPrintable(parseError.errorString()));

    const QJsonObject obj = doc.object();
    const QStringList requiredKeys = {
        QStringLiteral("blender_version"), QStringLiteral("niftools_present"), QStringLiteral("niftools_version"),
        QStringLiteral("import_ok"),       QStringLiteral("export_ok"),        QStringLiteral("mesh_count"),
        QStringLiteral("vertex_count"),    QStringLiteral("errors"),           QStringLiteral("warnings"),
    };
    for (const QString &key : requiredKeys)
        QVERIFY2(obj.contains(key), qPrintable(QStringLiteral("Missing key in report: %1").arg(key)));

    QVERIFY(!obj.value(QStringLiteral("blender_version")).toString().isEmpty());
    QVERIFY(obj.value(QStringLiteral("errors")).isArray());
    QVERIFY(obj.value(QStringLiteral("warnings")).isArray());

    qInfo().noquote() << QStringLiteral("Blender audit: version=%1 niftools=%2 (%3) import_ok=%4 export_ok=%5 meshes=%6 verts=%7 errors=%8")
                             .arg(obj.value(QStringLiteral("blender_version")).toString())
                             .arg(obj.value(QStringLiteral("niftools_present")).toBool())
                             .arg(obj.value(QStringLiteral("niftools_version")).toString())
                             .arg(obj.value(QStringLiteral("import_ok")).toBool())
                             .arg(obj.value(QStringLiteral("export_ok")).toBool())
                             .arg(obj.value(QStringLiteral("mesh_count")).toInt())
                             .arg(obj.value(QStringLiteral("vertex_count")).toInt())
                             .arg(obj.value(QStringLiteral("errors")).toArray().size());
    qInfo().noquote() << "Blender audit nif:" << nifPath;
    for (const QJsonValue &e : obj.value(QStringLiteral("errors")).toArray())
        qInfo().noquote() << "Blender audit error:" << e.toString();
    for (const QJsonValue &w : obj.value(QStringLiteral("warnings")).toArray())
        qInfo().noquote() << "Blender audit warning:" << w.toString();
    if (obj.value(QStringLiteral("niftools_present")).toBool()) {
        QVERIFY2(obj.value(QStringLiteral("import_ok")).toBool(), "NifTools import failed on starter NIF");
        QVERIFY2(obj.value(QStringLiteral("export_ok")).toBool(), "NifTools export failed on starter NIF");
    }
}

QTEST_MAIN(TestM49Hardening)
#include "test_m49_hardening.moc"
