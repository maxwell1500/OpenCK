// OpenCK M47 Track C: Procedural tileable terrain DDS diffuse + normal maps.
// Verifies header layout, full mipmap chains, seamless edge wrap-around,
// Sobel Z-up tangent-space normal maps (including re-normalized mip levels),
// TES5 LTEX->TXST->TX00/TX01 and TES3 LTEX->DATA plugin links, and optional
// live openck_engine.exe --headless-load textured_terrain_shapes > 0.

#include <QtTest>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "src/model/doc/messages.hpp"
#include "src/model/game/gametemplate.hpp"
#include "src/model/tools/proceduraltextures.hpp"
#include "src/model/world/data.hpp"
#include "libs/files/esm/ltexrecord.hpp"
#include "libs/files/esm/texturesetrecord.hpp"
#include "libs/files/filepaths.hpp"

namespace
{

quint32 readLe32(const QByteArray& bytes, int offset)
{
    const auto* p = reinterpret_cast<const unsigned char*>(bytes.constData() + offset);
    return quint32(p[0])
         | (quint32(p[1]) << 8)
         | (quint32(p[2]) << 16)
         | (quint32(p[3]) << 24);
}

quint32 packRgba(quint8 r, quint8 g, quint8 b, quint8 a)
{
    return quint32(r) | (quint32(g) << 8) | (quint32(b) << 16) | (quint32(a) << 24);
}

QString decodeZBytes(const QByteArray& raw)
{
    int end = raw.indexOf('\0');
    if (end < 0)
        end = raw.size();
    return QString::fromUtf8(raw.constData(), end);
}

QByteArray readAllFile(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

bool loadPluginWithData(const QString& pluginPath, Data& dataOut)
{
    const QString fileName = QFileInfo(pluginPath).fileName();
    if (dataOut.preload(fileName, false) <= 0)
        return false;
    Messages messages(Message::Info);
    int guard = 0;
    while (!dataOut.continueLoading(messages))
    {
        if (++guard > 100000)
            return false;
    }
    return true;
}

struct EngineResult
{
    int exitCode = -1;
    QString output;
};

EngineResult runEngine(const QStringList& args)
{
    EngineResult res;
    const QString exe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(exe))
    {
        res.output = QStringLiteral("openck_engine.exe missing at %1").arg(exe);
        return res;
    }
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(exe, args);
    if (!proc.waitForStarted(30000))
    {
        res.output = QStringLiteral("failed to start openck_engine.exe: %1").arg(proc.errorString());
        return res;
    }
    if (!proc.waitForFinished(120000))
    {
        proc.kill();
        proc.waitForFinished(5000);
        res.output = QStringLiteral("openck_engine.exe timed out");
        return res;
    }
    res.exitCode = proc.exitCode();
    res.output = QString::fromUtf8(proc.readAll());
    return res;
}

int parseTexturedTerrainShapes(const QString& output)
{
    static const QRegularExpression re(QStringLiteral("textured_terrain_shapes=(\\d+)"));
    const QRegularExpressionMatch m = re.match(output);
    return m.hasMatch() ? m.captured(1).toInt() : -1;
}

float meanRgbDiff(const QByteArray& dds, int offset, int size, int ax, int ay, int bx, int by)
{
    const auto* pa = reinterpret_cast<const unsigned char*>(dds.constData() + offset + (ay * size + ax) * 4);
    const auto* pb = reinterpret_cast<const unsigned char*>(dds.constData() + offset + (by * size + bx) * 4);
    const float dr = std::fabs(float(pa[0]) - float(pb[0]));
    const float dg = std::fabs(float(pa[1]) - float(pb[1]));
    const float db = std::fabs(float(pa[2]) - float(pb[2]));
    return (dr + dg + db) / 3.0f;
}

} // namespace

class TestProceduralTextures : public QObject
{
    Q_OBJECT

private slots:
    void testGeneratesAllSixteenDdsFiles();
    void testSeamlessEdgeWrapAndNormalMaps();
    void testBuildRgbaDdsNormalMipRenormalization();
    void testStarterWorldsLinkTexturesTes5();
    void testStarterWorldsLinkTexturesTes3();
    void testLiveEngineHeadlessTerrainTextures();
};

void TestProceduralTextures::testGeneratesAllSixteenDdsFiles()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dataDir = tmp.path() + QStringLiteral("/Data");

    QStringList written;
    QString err;
    QVERIFY2(ProceduralTextureGenerator::generateStarterTerrainTextures(dataDir, &written, &err),
             qPrintable(err));

    const QStringList materials = ProceduralTextureGenerator::starterMaterialNames();
    QCOMPARE(materials.size(), 8);
    QCOMPARE(written.size(), 16);

    // Expected exact mip byte count for 256x256 RGBA8 (9 mips: 256 -> 128 -> ... -> 1).
    constexpr int kExpectedSize = 256;
    constexpr quint32 kExpectedMips = 9u;
    int expectedPayloadBytes = 0;
    for (int dim = kExpectedSize; dim >= 1; dim /= 2)
        expectedPayloadBytes += dim * dim * 4;
    QCOMPARE(expectedPayloadBytes, 349524);
    const int expectedFileBytes = 128 + expectedPayloadBytes;

    for (const QString& stem : materials)
    {
        for (const QString& suffix : { QStringLiteral(".dds"), QStringLiteral("_n.dds") })
        {
            const QString rel = QStringLiteral("textures/openck_starter/") + stem + suffix;
            QVERIFY2(written.contains(rel), qPrintable(rel));

            const QString abs = QDir(dataDir).filePath(rel);
            QVERIFY2(QFileInfo::exists(abs), qPrintable(abs));

            const QByteArray bytes = readAllFile(abs);
            QCOMPARE(bytes.size(), expectedFileBytes);
            QCOMPARE(bytes.left(4), QByteArray("DDS ", 4));
            QCOMPARE(readLe32(bytes, 4), 124u);           // dwSize
            QCOMPARE(readLe32(bytes, 12), quint32(kExpectedSize)); // dwHeight
            QCOMPARE(readLe32(bytes, 16), quint32(kExpectedSize)); // dwWidth
            QCOMPARE(readLe32(bytes, 20), quint32(kExpectedSize * 4)); // dwPitchOrLinearSize
            QCOMPARE(readLe32(bytes, 28), kExpectedMips); // dwMipMapCount
            QCOMPARE(readLe32(bytes, 76), 32u);           // ddspf.dwSize
            QCOMPARE(readLe32(bytes, 80), 0x41u);         // DDPF_ALPHAPIXELS | DDPF_RGB
            QCOMPARE(readLe32(bytes, 84), 0u);            // dwFourCC
            QCOMPARE(readLe32(bytes, 88), 32u);           // dwRGBBitCount
            QCOMPARE(readLe32(bytes, 92), 0x000000FFu);   // R mask
            QCOMPARE(readLe32(bytes, 96), 0x0000FF00u);   // G mask
            QCOMPARE(readLe32(bytes, 100), 0x00FF0000u);  // B mask
            QCOMPARE(readLe32(bytes, 104), 0xFF000000u);  // A mask
            const quint32 flags = readLe32(bytes, 8);
            QVERIFY((flags & 0x00020000u) != 0u);         // DDSD_MIPMAPCOUNT
            const quint32 caps = readLe32(bytes, 108);
            QVERIFY((caps & 0x00401008u) == 0x00401008u); // COMPLEX | MIPMAP | TEXTURE
        }
    }
}

void TestProceduralTextures::testSeamlessEdgeWrapAndNormalMaps()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString dataDir = tmp.path() + QStringLiteral("/Data");

    QString err;
    QVERIFY2(ProceduralTextureGenerator::generateStarterTerrainTextures(dataDir, nullptr, &err),
             qPrintable(err));

    const QStringList materials = ProceduralTextureGenerator::starterMaterialNames();
    constexpr int size = ProceduralTextureGenerator::kDefaultSize;

    for (int kind = 0; kind < materials.size(); ++kind)
    {
        // 1. Height-field wrap-around continuity
        const QVector<float> height = ProceduralTextureGenerator::synthesizeTileableHeight(
            size, kind, quint64(0x12345678ull) + quint64(kind));
        QCOMPARE(height.size(), size * size);

        float hWrapX = 0.0f, hWrapY = 0.0f, hIntX = 0.0f, hIntY = 0.0f;
        for (int i = 0; i < size; ++i)
        {
            hWrapX += std::fabs(height[i * size + 0] - height[i * size + (size - 1)]);
            hIntX  += std::fabs(height[i * size + 1] - height[i * size + 0]);
            hWrapY += std::fabs(height[0 * size + i] - height[(size - 1) * size + i]);
            hIntY  += std::fabs(height[1 * size + i] - height[0 * size + i]);
        }
        hWrapX /= float(size);
        hWrapY /= float(size);
        hIntX  /= float(size);
        hIntY  /= float(size);

        // Wrap step must be smooth and comparable to a normal 1-pixel interior step.
        QVERIFY2(hWrapX < (std::max)(0.08f, hIntX * 2.5f),
                 qPrintable(QStringLiteral("%1 height wrapX=%2 intX=%3").arg(materials[kind]).arg(hWrapX).arg(hIntX)));
        QVERIFY2(hWrapY < (std::max)(0.08f, hIntY * 2.5f),
                 qPrintable(QStringLiteral("%1 height wrapY=%2 intY=%3").arg(materials[kind]).arg(hWrapY).arg(hIntY)));

        // 2. Diffuse DDS edge wrap continuity
        const QByteArray diffDds = readAllFile(
            QDir(dataDir).filePath(QStringLiteral("textures/openck_starter/%1.dds").arg(materials[kind])));
        QCOMPARE(diffDds.size(), 128 + 349524);

        float wrapCol = 0.0f, wrapRow = 0.0f, intCol = 0.0f, intRow = 0.0f;
        for (int i = 0; i < size; ++i)
        {
            wrapCol += meanRgbDiff(diffDds, 128, size, 0, i, size - 1, i);
            intCol  += meanRgbDiff(diffDds, 128, size, 0, i, 1, i);
            wrapRow += meanRgbDiff(diffDds, 128, size, i, 0, i, size - 1);
            intRow  += meanRgbDiff(diffDds, 128, size, i, 0, i, 1);
        }
        wrapCol /= float(size);
        wrapRow /= float(size);
        intCol  /= float(size);
        intRow  /= float(size);
        QVERIFY2(wrapCol < (std::max)(18.0f, intCol * 2.5f),
                 qPrintable(QStringLiteral("%1 diff wrapCol=%2 intCol=%3").arg(materials[kind]).arg(wrapCol).arg(intCol)));
        QVERIFY2(wrapRow < (std::max)(18.0f, intRow * 2.5f),
                 qPrintable(QStringLiteral("%1 diff wrapRow=%2 intRow=%3").arg(materials[kind]).arg(wrapRow).arg(intRow)));

        // 3. Normal map Z-up dominance & unit length across mips 0, 1, 2
        const QByteArray normDds = readAllFile(
            QDir(dataDir).filePath(QStringLiteral("textures/openck_starter/%1_n.dds").arg(materials[kind])));
        QCOMPARE(normDds.size(), 128 + 349524);

        int mipOffset = 128;
        for (int mip = 0; mip < 3; ++mip)
        {
            const int dim = size >> mip;
            const int texels = dim * dim;
            int zUpCount = 0;
            double sumB = 0.0;
            double maxLenErr = 0.0;
            for (int i = 0; i < texels; ++i)
            {
                const auto* p = reinterpret_cast<const unsigned char*>(normDds.constData() + mipOffset + i * 4);
                const float nx = (float(p[0]) / 255.0f) * 2.0f - 1.0f;
                const float ny = (float(p[1]) / 255.0f) * 2.0f - 1.0f;
                const float nz = (float(p[2]) / 255.0f) * 2.0f - 1.0f;
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                maxLenErr = (std::max)(maxLenErr, double(std::fabs(len - 1.0f)));
                if (p[2] > 128)
                    ++zUpCount;
                sumB += double(p[2]);
            }
            const double meanB = sumB / double(texels);
            QVERIFY2(zUpCount >= int(texels * 0.99),
                     qPrintable(QStringLiteral("%1 mip %2 zUpCount=%3/%4").arg(materials[kind]).arg(mip).arg(zUpCount).arg(texels)));
            QVERIFY2(meanB > 180.0,
                     qPrintable(QStringLiteral("%1 mip %2 meanB=%3").arg(materials[kind]).arg(mip).arg(meanB)));
            QVERIFY2(maxLenErr < 0.04,
                     qPrintable(QStringLiteral("%1 mip %2 maxLenErr=%3").arg(materials[kind]).arg(mip).arg(maxLenErr)));
            mipOffset += texels * 4;
        }
    }
}

void TestProceduralTextures::testBuildRgbaDdsNormalMipRenormalization()
{
    // 4x4 image with alternating +/-X tilted unit normals (0.8, 0, 0.6) and (-0.8, 0, 0.6).
    // Averaging cancels X, so a properly re-normalized mip must become (0, 0, 1) -> (128, 128, 255).
    const quint32 nPos = packRgba(230, 128, 204, 100);
    const quint32 nNeg = packRgba(26, 128, 204, 200);
    QVector<quint32> pixels(16);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            pixels[y * 4 + x] = ((x & 1) == 0) ? nPos : nNeg;

    const QByteArray dds = ProceduralTextureGenerator::buildRgbaDds(4, pixels, true);
    QCOMPARE(dds.size(), 128 + (16 + 4 + 1) * 4);
    QCOMPARE(readLe32(dds, 28), 3u);

    // Inspect mip 1 (2x2) first texel at offset 128 + 16*4 = 192.
    const auto* m1 = reinterpret_cast<const unsigned char*>(dds.constData() + 128 + 16 * 4);
    QVERIFY(std::abs(int(m1[0]) - 128) <= 2);
    QVERIFY(std::abs(int(m1[1]) - 128) <= 2);
    QVERIFY(m1[2] >= 253);
    QVERIFY(std::abs(int(m1[3]) - 150) <= 1);
}

void TestProceduralTextures::testStarterWorldsLinkTexturesTes5()
{
    const struct Case {
        GameTemplateKind kind;
        QString title;
        QString prefix;
        QStringList stems;
    } cases[] = {
        {
            GameTemplateKind::FantasyRpgStarter,
            QStringLiteral("TexTest Fantasy"),
            QStringLiteral("Starter_Sunforge"),
            { QStringLiteral("grass"), QStringLiteral("cobble_road"),
              QStringLiteral("rock_cliff"), QStringLiteral("snow") }
        },
        {
            GameTemplateKind::SciFiShooterStarter,
            QStringLiteral("TexTest Shooter"),
            QStringLiteral("Starter_Orbital"),
            { QStringLiteral("desert_sand"), QStringLiteral("desert_road"),
              QStringLiteral("basalt_cliff"), QStringLiteral("ochre_dune") }
        }
    };

    const QString suffixes[4] = {
        QStringLiteral("_GroundLtex"),
        QStringLiteral("_RoadLtex"),
        QStringLiteral("_CliffLtex"),
        QStringLiteral("_AccentLtex")
    };

    for (const Case& c : cases)
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dataDir = tmp.path() + QStringLiteral("/Data");

        GameTemplateConfig cfg;
        cfg.kind = c.kind;
        cfg.schemaFormat = GameFormat::Game::Skyrim;
        cfg.gameTitle = c.title;
        cfg.author = QStringLiteral("OpenCK_M47");
        cfg.outputDataDir = dataDir;

        const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
        QVERIFY2(res.ok, qPrintable(res.error));

        // generatedMeshes must remain strictly meshes/openck_starter/* (test_gameexporter invariant).
        QVERIFY(!res.generatedMeshes.isEmpty());
        for (const QString& rel : res.generatedMeshes)
            QVERIFY2(rel.startsWith(QStringLiteral("meshes/openck_starter/")), qPrintable(rel));

        // Reload saved .esm and verify LTEX -> TNAM -> TXST -> TX00/TX01.
        FilePaths paths(QStringLiteral("openck"));
        paths.dataDir.setPath(dataDir);
        Data reloaded({}, paths);
        QVERIFY2(loadPluginWithData(res.pluginPath, reloaded), qPrintable(res.pluginPath));

        const IdCollection<LtexRecord>& ltexes = reloaded.getLtexCollection();
        const IdCollection<TextureSetRecord>& txsts = reloaded.getTxstCollection();
        QVERIFY(ltexes.size() >= 4);
        QVERIFY(txsts.size() >= 4);

        for (int i = 0; i < 4; ++i)
        {
            const QString ltexId = c.prefix + suffixes[i];
            const int ltexIdx = ltexes.searchId(ltexId);
            QVERIFY2(ltexIdx >= 0, qPrintable(ltexId));
            const LtexRecord& ltex = ltexes.getRecord(ltexIdx).get();

            quint32 tnamFormId = 0;
            for (const RawSubRecord& raw : ltex.rawSubRecords)
            {
                if (raw.name == NAME('TNAM') && raw.data.size() >= 4)
                    std::memcpy(&tnamFormId, raw.data.constData(), 4);
            }
            QVERIFY2(tnamFormId != 0, qPrintable(ltexId + QStringLiteral(" missing TNAM")));

            const TextureSetRecord* matchedTxst = nullptr;
            for (int j = 0; j < txsts.size(); ++j)
            {
                const TextureSetRecord& cand = txsts.getRecord(j).get();
                if (cand.formId == tnamFormId)
                {
                    matchedTxst = &cand;
                    break;
                }
            }
            QVERIFY2(matchedTxst != nullptr, qPrintable(ltexId + QStringLiteral(" TNAM target TXST missing")));

            QString tx00, tx01;
            for (const RawSubRecord& raw : matchedTxst->rawSubRecords)
            {
                if (raw.name == NAME('TX00'))
                    tx00 = decodeZBytes(raw.data);
                else if (raw.name == NAME('TX01'))
                    tx01 = decodeZBytes(raw.data);
            }

            const QString expectedDiff = QStringLiteral("textures\\openck_starter\\%1.dds").arg(c.stems[i]);
            const QString expectedNorm = QStringLiteral("textures\\openck_starter\\%1_n.dds").arg(c.stems[i]);
            QCOMPARE(tx00, expectedDiff);
            QCOMPARE(tx01, expectedNorm);

            QVERIFY(QFileInfo::exists(QDir(dataDir).filePath(QStringLiteral("textures/openck_starter/%1.dds").arg(c.stems[i]))));
            QVERIFY(QFileInfo::exists(QDir(dataDir).filePath(QStringLiteral("textures/openck_starter/%1_n.dds").arg(c.stems[i]))));
        }
    }
}

void TestProceduralTextures::testStarterWorldsLinkTexturesTes3()
{
    const struct Case {
        GameTemplateKind kind;
        QString title;
        QString prefix;
        QStringList stems;
    } cases[] = {
        {
            GameTemplateKind::FantasyRpgStarter,
            QStringLiteral("TexTest MW Fantasy"),
            QStringLiteral("Starter_Sunforge"),
            { QStringLiteral("grass"), QStringLiteral("cobble_road"),
              QStringLiteral("rock_cliff"), QStringLiteral("snow") }
        },
        {
            GameTemplateKind::SciFiShooterStarter,
            QStringLiteral("TexTest MW Shooter"),
            QStringLiteral("Starter_Orbital"),
            { QStringLiteral("desert_sand"), QStringLiteral("desert_road"),
              QStringLiteral("basalt_cliff"), QStringLiteral("ochre_dune") }
        }
    };

    const QString suffixes[4] = {
        QStringLiteral("_GroundLtex"),
        QStringLiteral("_RoadLtex"),
        QStringLiteral("_CliffLtex"),
        QStringLiteral("_AccentLtex")
    };

    for (const Case& c : cases)
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dataDir = tmp.path() + QStringLiteral("/Data");

        GameTemplateConfig cfg;
        cfg.kind = c.kind;
        cfg.schemaFormat = GameFormat::Game::Morrowind;
        cfg.gameTitle = c.title;
        cfg.author = QStringLiteral("OpenCK_M47");
        cfg.outputDataDir = dataDir;

        const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
        QVERIFY2(res.ok, qPrintable(res.error));

        FilePaths paths(QStringLiteral("openck"));
        paths.dataDir.setPath(dataDir);
        Data reloaded({}, paths);
        QVERIFY2(loadPluginWithData(res.pluginPath, reloaded), qPrintable(res.pluginPath));

        IdCollection<Tes3Record>* ltexes = reloaded.tes3CollectionFor(NAME('LTEX'));
        QVERIFY(ltexes != nullptr);
        QVERIFY(ltexes->size() >= 4);

        for (int i = 0; i < 4; ++i)
        {
            const QString ltexId = c.prefix + suffixes[i];
            int idx = -1;
            for (int j = 0; j < ltexes->size(); ++j)
            {
                if (ltexes->getRecord(j).get().editorId == ltexId)
                {
                    idx = j;
                    break;
                }
            }
            QVERIFY2(idx >= 0, qPrintable(ltexId));
            const Tes3Record& rec = ltexes->getRecord(idx).get();

            int intv = -1;
            QString dataPath;
            for (const RawSubRecord& raw : rec.rawSubRecords)
            {
                if (raw.name == NAME('INTV') && raw.data.size() >= 4)
                    std::memcpy(&intv, raw.data.constData(), 4);
                else if (raw.name == NAME('DATA'))
                    dataPath = decodeZBytes(raw.data);
            }
            QCOMPARE(intv, i + 1);
            QCOMPARE(dataPath, QStringLiteral("textures\\openck_starter\\%1.dds").arg(c.stems[i]));
            QVERIFY(QFileInfo::exists(QDir(dataDir).filePath(QStringLiteral("textures/openck_starter/%1.dds").arg(c.stems[i]))));
            QVERIFY(QFileInfo::exists(QDir(dataDir).filePath(QStringLiteral("textures/openck_starter/%1_n.dds").arg(c.stems[i]))));
        }
    }
}

void TestProceduralTextures::testLiveEngineHeadlessTerrainTextures()
{
    const QString engineExe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(engineExe))
        QSKIP("openck_engine.exe not present beside test binary");

    for (GameTemplateKind kind : { GameTemplateKind::FantasyRpgStarter, GameTemplateKind::SciFiShooterStarter })
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dataDir = tmp.path() + QStringLiteral("/Data");

        GameTemplateConfig cfg;
        cfg.kind = kind;
        cfg.schemaFormat = GameFormat::Game::Skyrim;
        cfg.gameTitle = (kind == GameTemplateKind::FantasyRpgStarter)
            ? QStringLiteral("Live Tex Fantasy") : QStringLiteral("Live Tex Shooter");
        cfg.author = QStringLiteral("OpenCK_M47");
        cfg.outputDataDir = dataDir;

        const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
        QVERIFY2(res.ok, qPrintable(res.error));

        const EngineResult load = runEngine({
            QStringLiteral("--headless-load"), res.pluginPath,
            QStringLiteral("--data-dir"), dataDir,
            QStringLiteral("--cell"), res.exteriorStartCellEditorId
        });
        QVERIFY2(load.exitCode == 0, qPrintable(load.output));
        const int texturedShapes = parseTexturedTerrainShapes(load.output);
        QVERIFY2(texturedShapes > 0, qPrintable(load.output));
        QVERIFY2(load.output.contains(QStringLiteral("model_errors: unique=0")), qPrintable(load.output));
        QVERIFY2(load.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(load.output));
        QVERIFY2(load.output.contains(QStringLiteral("leaked=0")), qPrintable(load.output));
    }

    // Also confirm TES3 terrain textures resolve cleanly in headless-load.
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dataDir = tmp.path() + QStringLiteral("/Data");

        GameTemplateConfig cfg;
        cfg.kind = GameTemplateKind::FantasyRpgStarter;
        cfg.schemaFormat = GameFormat::Game::Morrowind;
        cfg.gameTitle = QStringLiteral("Live Tex MW Fantasy");
        cfg.author = QStringLiteral("OpenCK_M47");
        cfg.outputDataDir = dataDir;

        const GameTemplateResult res = GameTemplate::createInDirectory(cfg);
        QVERIFY2(res.ok, qPrintable(res.error));

        const EngineResult load = runEngine({
            QStringLiteral("--headless-load"), res.pluginPath,
            QStringLiteral("--data-dir"), dataDir,
            QStringLiteral("--cell"), res.exteriorStartCellEditorId
        });
        QVERIFY2(load.exitCode == 0, qPrintable(load.output));
        const int texturedShapes = parseTexturedTerrainShapes(load.output);
        QVERIFY2(texturedShapes > 0, qPrintable(load.output));
        QVERIFY2(load.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(load.output));
        QVERIFY2(load.output.contains(QStringLiteral("leaked=0")), qPrintable(load.output));
    }
}

QTEST_MAIN(TestProceduralTextures)
#include "test_proceduraltextures.moc"
