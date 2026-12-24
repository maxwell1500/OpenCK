#include <QTest>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QFile>

#include "bsaarchive.hpp"
#include "ba2archive.hpp"
#include "fuzparser.hpp"
#include "logger.hpp"

// Validates the BsaArchive reader against the user's Skyrim SE install
// (requires the game; not registered with CTest by default).
// The game folders are on-demand installs: individual archives flip between
// resident and evicted between runs, and a plain QFile::exists or open can
// fail for a file that a moment later opens fine. Reading the head forces the
// rehydration, so warm before opening and retry a few times.
template <typename Fn>
static bool openWithWarmup(const QString& path, Fn&& open)
{
    for (int attempt = 0; attempt < 4; ++attempt) {
        QFile warm(path);
        if (warm.open(QIODevice::ReadOnly)) {
            warm.read(4096);
            warm.close();
        }
        if (open()) return true;
    }
    return false;
}
class TestBsaArchive : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testOpenVoicesArchive();
    void testOpenMeshesArchive();
    void testOpenMorrowindArchive();
    void testOpenStarfieldBtdx();
    void testStarfieldBtdxExtractsNif();
    void testOpenStarfieldDx10ArchiveExtractsValidDds();
    void testExtractFuzRoundTrip();
    void testFailedCreatePreservesExistingOutput();
};

void TestBsaArchive::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Debug);
    OpenCK::Logging::Logger::instance().init(QDir::tempPath() + QStringLiteral("/test_bsaarchive_log.txt"));
}

void TestBsaArchive::testOpenVoicesArchive()
{
    const QString path = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim - Voices_en0.bsa");
    if (!QFile::exists(path))
        QSKIP("Skyrim SE Voices archive not installed");
    BsaArchive archive;
    QVERIFY2(openWithWarmup(path, [&] { return archive.open(path); }),
             qPrintable(QStringLiteral("could not open ") + path));
    QVERIFY(archive.fileCount() > 1000);
    qDebug() << "version" << archive.version() << "flags" << archive.archiveFlags()
             << "files" << archive.fileCount();

    // Find a .fuz entry to confirm the structure is parsed.
    int fuzCount = 0;
    int firstFuz = -1;
    for (int i = 0; i < archive.fileCount(); ++i) {
        if (archive.entries()[i].fullPath.endsWith(QStringLiteral(".fuz"), Qt::CaseInsensitive)) {
            ++fuzCount;
            if (firstFuz < 0) firstFuz = i;
        }
    }
    qDebug() << "fuz entries:" << fuzCount;
    QVERIFY(fuzCount > 0);

    // Verify the first entry's path looks like a voice path.
    const auto& e = archive.entries()[firstFuz];
    qDebug() << "first fuz:" << e.fullPath << "size=" << e.rawSize();
    QVERIFY(e.fullPath.contains(QStringLiteral("voice"), Qt::CaseInsensitive));
}

void TestBsaArchive::testOpenMeshesArchive()
{
    const QString path = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim - Meshes0.bsa");
    if (!QFile::exists(path))
        QSKIP("Skyrim SE Meshes archive not installed");
    BsaArchive archive;
    QVERIFY2(openWithWarmup(path, [&] { return archive.open(path); }), qPrintable(path));
    QVERIFY(archive.fileCount() > 1000);

    // The meshes archive uses compression; verify a .nif entry reads back.
    int nifIndex = -1;
    for (int i = 0; i < archive.fileCount(); ++i) {
        if (archive.entries()[i].fullPath.endsWith(QStringLiteral(".nif"), Qt::CaseInsensitive)) {
            nifIndex = i;
            break;
        }
    }
    QVERIFY(nifIndex >= 0);
    QByteArray data;
    QVERIFY(archive.readData(nifIndex, data));
    qDebug() << "extracted nif:" << archive.entries()[nifIndex].fullPath << data.size() << "bytes";
    QVERIFY(data.size() > 16);
}

void TestBsaArchive::testOpenMorrowindArchive()
{
    const QString path = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files/Morrowind.bsa");
    if (!QFile::exists(path))
        QSKIP("Morrowind BSA archive not installed");
    BsaArchive archive;
    QVERIFY2(openWithWarmup(path, [&] { return archive.open(path); }), qPrintable(path));
    qDebug() << "morrowind entries:" << archive.fileCount();
    QVERIFY(archive.fileCount() > 1000);

    // Extract the first entry and verify it reads back.
    QByteArray data;
    QVERIFY(archive.readData(0, data));
    QVERIFY(data.size() > 0);
    qDebug() << "first entry:" << archive.entries()[0].fullPath << data.size() << "bytes";
}

// Starfield's 'BTDX' container is a different layout from the classic BSA
// family: a 32-byte header, fixed 36-byte file declarations, the data, then a
// trailing u16-length name table. Version 2 is zlib, version 3 a raw LZ4 block.
static QString starfieldDataDir()
{
    return qEnvironmentVariable("OPENCK_DATA_DIR",
            QStringLiteral("C:/XboxGames/Starfield/Content/Data"))
        + QLatin1Char('/');
}
static const char* kStarfieldArchive = "Starfield - LODMeshes.ba2";

static bool starfieldInstalled()
{
    return QFile::exists(starfieldDataDir() + QLatin1String(kStarfieldArchive));
}

static bool textureArchivesInstalled()
{
    return QFile::exists(starfieldDataDir() + QStringLiteral("Starfield - Textures01.ba2"));
}

void TestBsaArchive::testOpenStarfieldDx10ArchiveExtractsValidDds()
{
    if (!textureArchivesInstalled())
        QSKIP("Starfield - Textures01.ba2 not found; set OPENCK_DATA_DIR to the local Content/Data");
    Ba2Archive archive;
    const QString sfPath = starfieldDataDir() + QStringLiteral("Starfield - Textures01.ba2");
    QVERIFY2(archive.open(sfPath), qPrintable(sfPath));
    QVERIFY(archive.isTexture());
    QVERIFY(archive.fileCount() > 0);

    const auto& textures = archive.textureEntries();
    QVERIFY(!textures.isEmpty());
    for (int i = 0; i < qMin(4, textures.size()); ++i)
    {
        const Ba2Dx10Entry& e = textures[i];
        QByteArray dds;
        QVERIFY2(archive.extractTextureToBytes(static_cast<quint32>(i), dds),
                 qPrintable(e.relativePath));
        QCOMPARE(dds.mid(0, 4), QByteArray("DDS ", 4));
        // The DDS payload is exactly the 148-byte reconstructed header plus
        // the decompressed bytes of every chunk in e.chunks.
        quint64 expected = 148u;
        for (const auto& chunk : e.chunks) expected += chunk.unpackedSize;
        QCOMPARE(static_cast<quint64>(dds.size()), expected);
        QVERIFY(dds.size() > 148);
    }
}


void TestBsaArchive::testOpenStarfieldBtdx()
{
    if (!starfieldInstalled())
        QSKIP("Starfield - LODMeshes.ba2 not found; set OPENCK_DATA_DIR to the local Content/Data");
    BsaArchive archive;
    const QString sfPath = starfieldDataDir() + QLatin1String(kStarfieldArchive);
    QVERIFY2(openWithWarmup(sfPath, [&] { return archive.open(sfPath); }), qPrintable(sfPath));
    QVERIFY(archive.fileCount() > 1000);

    // Names come from the trailing name table and use forward slashes, so the
    // stored paths are archive-relative, not Windows paths.
    int withNifs = 0;
    for (int i = 0; i < archive.fileCount(); ++i)
        if (archive.entries()[i].fullPath.endsWith(".nif", Qt::CaseInsensitive))
            ++withNifs;
    QVERIFY2(withNifs > 0, "no NIF entries in the Starfield archive");

    // Every declaration carries the 0xBAADF00D marker and a name; a parse that
    // drifted would produce empty or absurd paths.
    for (int i = 0; i < qMin(archive.fileCount(), 500); ++i) {
        QVERIFY(!archive.entries()[i].fullPath.isEmpty());
        QVERIFY(archive.entries()[i].size > 0);
    }
}

void TestBsaArchive::testStarfieldBtdxExtractsNif()
{
    if (!starfieldInstalled())
        QSKIP("Starfield - LODMeshes.ba2 not found; set OPENCK_DATA_DIR to the local Content/Data");
    BsaArchive archive;
    const QString sfPath = starfieldDataDir() + QLatin1String(kStarfieldArchive);
    QVERIFY2(openWithWarmup(sfPath, [&] { return archive.open(sfPath); }), qPrintable(sfPath));

    int checked = 0;
    for (int i = 0; i < archive.fileCount() && checked < 5; ++i) {
        const BsaFileEntry& entry = archive.entries()[i];
        if (!entry.fullPath.endsWith(".nif", Qt::CaseInsensitive)) continue;
        QByteArray data;
        QVERIFY2(archive.readData(static_cast<quint32>(i), data),
                 qPrintable(entry.fullPath));
        // A NIF always starts with its version line; anything else means the
        // payload was mis-sliced or mis-decompressed.
        QVERIFY2(data.startsWith("Gamebryo"),
                 qPrintable(entry.fullPath + QStringLiteral(": starts with '")
                            + QString::fromLatin1(data.left(12)) + QStringLiteral("'")));
        QVERIFY(data.size() > 100);
        ++checked;
    }
    QVERIFY(checked > 0);
}

void TestBsaArchive::testExtractFuzRoundTrip()
{
    const QString path = QStringLiteral(
        "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data/Skyrim - Voices_en0.bsa");
    if (!QFile::exists(path))
        QSKIP("Skyrim SE Voices archive not installed");
    BsaArchive archive;
    QVERIFY2(openWithWarmup(path, [&] { return archive.open(path); }), qPrintable(path));

    int index = -1;
    for (int i = 0; i < archive.fileCount(); ++i) {
        if (archive.entries()[i].fullPath.endsWith(QStringLiteral(".fuz"), Qt::CaseInsensitive)) {
            index = i;
            break;
        }
    }
    QVERIFY(index >= 0);

    // Read the raw bytes.
    QByteArray raw;
    QVERIFY(archive.readData(index, raw));
    qDebug() << "extracted" << raw.size() << "bytes";
    QVERIFY(raw.size() >= 4);
    qDebug() << "magic:" << QString::fromLatin1(raw.left(4));

    // It should be a FUZ container.
    FuzParser parser;
    if (FuzParser::parse(raw, parser)) {
        qDebug() << "audio fourcc:" << parser.audioFourCC
                 << "lip:" << parser.lipData.size()
                 << "audio:" << parser.audioData.size();
        QVERIFY(parser.hasLip() || parser.hasAudio());
    } else {
        // Some entries may not be FUZ (e.g. header-only); find one that is.
        bool foundGood = false;
        for (int i = 0; i < archive.fileCount(); ++i) {
            if (!archive.entries()[i].fullPath.endsWith(QStringLiteral(".fuz"), Qt::CaseInsensitive))
                continue;
            QByteArray probe;
            if (!archive.readData(i, probe)) continue;
            FuzParser p;
            if (FuzParser::parse(probe, p) && (p.hasLip() || p.hasAudio())) {
                foundGood = true;
                qDebug() << "found valid fuz at" << i << ":" << archive.entries()[i].fullPath
                         << "fourcc:" << p.audioFourCC;
                break;
            }
        }
        QVERIFY(foundGood);
    }

    // Extract to a temp dir and confirm byte-identical read-back.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString outPath = tmpDir.filePath(QStringLiteral("extracted.fuz"));

    QVERIFY(archive.extract(index, outPath));
    QFile check(outPath);
    QVERIFY(check.open(QIODevice::ReadOnly));
    const QByteArray reread = check.readAll();
    check.close();
    QCOMPARE(reread, raw);
}

void TestBsaArchive::testFailedCreatePreservesExistingOutput()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString missingInput = tmp.filePath(QStringLiteral("missing.nif"));
    const QString bsaTarget = tmp.filePath(QStringLiteral("existing.bsa"));
    const QString ba2Target = tmp.filePath(QStringLiteral("existing.ba2"));
    {
        QFile bsa(bsaTarget);
        QVERIFY(bsa.open(QIODevice::WriteOnly));
        bsa.write("KEEP_BSA");
    }
    {
        QFile ba2(ba2Target);
        QVERIFY(ba2.open(QIODevice::WriteOnly));
        ba2.write("KEEP_BA2");
    }

    BsaArchive bsaWriter;
    Ba2Archive ba2Writer;
    QVERIFY(!bsaWriter.create(QStringList{ missingInput }, bsaTarget, false, QString(), 0x67));
    QVERIFY(!ba2Writer.create(QStringList{ missingInput }, ba2Target, false, QStringLiteral("GNRL")));
    QFile bsaCheck(bsaTarget);
    QVERIFY(bsaCheck.open(QIODevice::ReadOnly));
    QCOMPARE(bsaCheck.readAll(), QByteArray("KEEP_BSA"));
    QFile ba2Check(ba2Target);
    QVERIFY(ba2Check.open(QIODevice::ReadOnly));
    QCOMPARE(ba2Check.readAll(), QByteArray("KEEP_BA2"));
}

QTEST_MAIN(TestBsaArchive)
#include "test_bsaarchive.moc"
