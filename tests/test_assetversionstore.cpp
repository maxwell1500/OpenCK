#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include "libs/files/log/logger.hpp"
#include "libs/files/nif/nifparser.hpp"
#include "src/model/tools/assetversionstore.hpp"

namespace {

void writeMeshWithVerts(const QString& path, const QString& name, int vertexCount)
{
    Nif::NifParser parser;
    auto* root = new Nif::Node();
    root->name = name;
    Nif::TriShape shape;
    shape.name = name;
    for (int i = 0; i < vertexCount; ++i)
    {
        shape.vertices.append({ static_cast<float>(i), 0.0f, 0.0f });
        shape.uvs.append({ 0.0f, 0.0f });
    }
    if (vertexCount >= 3)
        shape.indices = { 0, 1, 2 };
    root->shapes.append(shape);
    parser.setRoot(root);
    QVERIFY2(parser.save(path), qPrintable(path));
}

QByteArray readAll(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

} // namespace

class TestAssetVersionStore : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testSnapshotDeduplicatesAndTracksBlendSidecar();
    void testRevertCreatesPreRevertBackupAndRestoresBytesAndBlend();
    void testRevertFailsWhenBackupCannotBeWritten();
    void testPrunePreservesPinnedBaseline();
};

void TestAssetVersionStore::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
    OpenCK::Logging::Logger::instance().init(
        QStringLiteral("C:/Users/max/AppData/Local/Temp/opencode/test_assetversionstore_log.txt"));
}

void TestAssetVersionStore::testSnapshotDeduplicatesAndTracksBlendSidecar()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString historyRoot = dir.filePath(QStringLiteral("vault"));
    const QString mesh = dir.filePath(QStringLiteral("rifle.nif"));
    const QString blend = dir.filePath(QStringLiteral("rifle.blend"));

    writeMeshWithVerts(mesh, QStringLiteral("v1"), 3);

    const QString rev1 = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Baseline"), QString(), QString(), true, historyRoot);
    QCOMPARE(rev1, QStringLiteral("rev_0001"));

    // Identical bytes without a new note or .blend deduplicate cleanly.
    const QString dup = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Repeat"), QString(), QString(), false, historyRoot);
    QCOMPARE(dup, rev1);
    QCOMPARE(AssetVersionStore::listRevisions(mesh, historyRoot).size(), 1);

    // Writing a sidecar .blend and new mesh creates rev_0002 pairing both files.
    {
        QFile bf(blend);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        bf.write("BLENDER-v425-MOCK-SCENE");
    }
    writeMeshWithVerts(mesh, QStringLiteral("v2"), 5);
    const QString rev2 = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Blender Live-Sync"), QStringLiteral("Added scope"), blend, false, historyRoot);
    QCOMPARE(rev2, QStringLiteral("rev_0002"));

    const auto revs = AssetVersionStore::listRevisions(mesh, historyRoot);
    QCOMPARE(revs.size(), 2);
    QVERIFY(revs[0].pinned);
    QCOMPARE(revs[0].vertexCount, 3);
    QCOMPARE(revs[0].triangleCount, 1);
    QCOMPARE(revs[1].vertexCount, 5);
    QVERIFY(!revs[1].blendBlobPath.isEmpty());
    QVERIFY(QFileInfo::exists(revs[1].blendBlobPath));
}

void TestAssetVersionStore::testRevertCreatesPreRevertBackupAndRestoresBytesAndBlend()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString historyRoot = dir.filePath(QStringLiteral("vault"));
    const QString mesh = dir.filePath(QStringLiteral("shield.nif"));
    const QString blend = dir.filePath(QStringLiteral("shield.blend"));

    writeMeshWithVerts(mesh, QStringLiteral("good"), 4);
    {
        QFile bf(blend);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        bf.write("BLEND_GOOD_STATE");
    }
    const QByteArray goodNifBytes = readAll(mesh);
    const QString goodRev = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Good Edit"), QString(), blend, false, historyRoot);
    QVERIFY(!goodRev.isEmpty());

    // Simulate a broken subsequent edit in Blender.
    {
        QFile bf(blend);
        QVERIFY(bf.open(QIODevice::WriteOnly));
        bf.write("BLEND_BROKEN_STATE");
    }
    writeMeshWithVerts(mesh, QStringLiteral("broken"), 3);
    const QByteArray brokenNifBytes = readAll(mesh);
    QVERIFY(brokenNifBytes != goodNifBytes);

    QString err;
    QVERIFY2(AssetVersionStore::revertToRevision(mesh, goodRev, &err, historyRoot), qPrintable(err));

    // Exact NIF bytes and paired .blend bytes must be restored.
    QCOMPARE(readAll(mesh), goodNifBytes);
    QCOMPARE(readAll(blend), QByteArray("BLEND_GOOD_STATE"));

    // Pre-Revert Backup must preserve the broken state in case the user wants it back.
    const auto revs = AssetVersionStore::listRevisions(mesh, historyRoot);
    QCOMPARE(revs.size(), 2);
    QCOMPARE(revs.last().source, QStringLiteral("Pre-Revert Backup"));
    QCOMPARE(readAll(revs.last().nifBlobPath), brokenNifBytes);
}

void TestAssetVersionStore::testRevertFailsWhenBackupCannotBeWritten()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString historyRoot = dir.filePath(QStringLiteral("vault"));
    const QString mesh = dir.filePath(QStringLiteral("armor.nif"));

    writeMeshWithVerts(mesh, QStringLiteral("v1"), 3);
    const QString goodRev = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Good"), QString(), QString(), true, historyRoot);
    QVERIFY(!goodRev.isEmpty());

    writeMeshWithVerts(mesh, QStringLiteral("v2_broken"), 4);
    const QByteArray brokenBytes = readAll(mesh);

    // Block the next snapshot blob path with a directory so the pre-revert
    // backup cannot be written.
    const QString blocker = QDir(AssetVersionStore::vaultDirFor(mesh, historyRoot))
        .filePath(QStringLiteral("rev_0002_pre_revert_backup.nif"));
    QVERIFY(QDir().mkpath(blocker));

    QString err;
    QVERIFY(!AssetVersionStore::revertToRevision(mesh, goodRev, &err, historyRoot));
    QVERIFY(!err.isEmpty());
    QCOMPARE(readAll(mesh), brokenBytes);
}

void TestAssetVersionStore::testPrunePreservesPinnedBaseline()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString historyRoot = dir.filePath(QStringLiteral("vault"));
    const QString mesh = dir.filePath(QStringLiteral("helmet.nif"));

    writeMeshWithVerts(mesh, QStringLiteral("base"), 3);
    const QString baseRev = AssetVersionStore::captureSnapshot(
        mesh, QStringLiteral("Archive Baseline"), QString(), QString(), true, historyRoot);
    QCOMPARE(baseRev, QStringLiteral("rev_0001"));

    for (int i = 0; i < 4; ++i)
    {
        writeMeshWithVerts(mesh, QStringLiteral("iter_%1").arg(i), 4 + i);
        QVERIFY(!AssetVersionStore::captureSnapshot(
            mesh, QStringLiteral("Edit %1").arg(i), QString(), QString(), false, historyRoot).isEmpty());
    }

    const int removed = AssetVersionStore::pruneOldRevisions(mesh, 2, historyRoot);
    QCOMPARE(removed, 2);

    const auto remaining = AssetVersionStore::listRevisions(mesh, historyRoot);
    QCOMPARE(remaining.size(), 3); // Pinned baseline + 2 newest unpinned
    QCOMPARE(remaining.first().id, baseRev);
    QVERIFY(remaining.first().pinned);
}

QTEST_MAIN(TestAssetVersionStore)
#include "test_assetversionstore.moc"
