#include <QtTest>
#include <QCoreApplication>
#include <cstdio>
#include <cstring>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QProcess>
#include <QTemporaryDir>

#include "src/model/doc/document.hpp"
#include "src/model/tools/terrainedit.hpp"
#include "src/model/tools/worldspacebuilder.hpp"
#include "src/model/world/data.hpp"
#include "src/model/world/idcollection.hpp"
#include "src/model/world/record.hpp"
#include "src/model/tools/undostack.hpp"
#include "src/model/tools/macrocommand.hpp"

#include "libs/files/esm/cellrecord.hpp"
#include "libs/files/esm/landrecord.hpp"
#include "libs/files/esm/ltexrecord.hpp"
#include "libs/files/esm/tes3record.hpp"
#include "libs/files/esm/worldspacerecord.hpp"
#include "logger.hpp"

namespace {

QString tempPluginPath(const QString& name)
{
    return QDir::tempPath() + QLatin1Char('/') + name;
}

LandRecord* findLand(Data& data, int gridX, int gridY)
{
    IdCollection<LandRecord>& collection = data.getLandCollection();
    for (int i = 0; i < collection.size(); ++i) {
        Record<LandRecord>& rec = collection.getRecord(i);
        if (rec.isDeleted())
            continue;
        if (rec.get().cellX == gridX && rec.get().cellY == gridY)
            return &rec.get();
    }
    return nullptr;
}

QVector<float> landHeights(Data& data, int gridX, int gridY)
{
    QVector<float> out;
    if (LandRecord* land = findLand(data, gridX, gridY))
        WorldTerrainEditor::decodeLandHeights(*land, out);
    return out;
}

bool verifyGridSeamsExact(Data& data, const QVector<QPair<int, int>>& grids, QString* error)
{
    for (const auto& g : grids) {
        const QVector<float> center = landHeights(data, g.first, g.second);
        if (center.isEmpty())
            continue;
        // Horizontal neighbour: center right column x=32 vs right cell left column x=0.
        if (grids.contains({g.first + 1, g.second})) {
            const QVector<float> right = landHeights(data, g.first + 1, g.second);
            for (int y = 0; y < 33; ++y) {
                const float a = center[y * 33 + 32];
                const float b = right[y * 33 + 0];
                if (a != b) {
                    if (error) {
                        *error = QStringLiteral("horizontal seam crack between (%1,%2) and (%3,%2) row %4: %5 vs %6")
                                     .arg(g.first).arg(g.second).arg(g.first + 1).arg(y).arg(a).arg(b);
                    }
                    return false;
                }
            }
        }
        // Vertical neighbour: center bottom row y=32 vs below cell top row y=0.
        if (grids.contains({g.first, g.second + 1})) {
            const QVector<float> below = landHeights(data, g.first, g.second + 1);
            for (int x = 0; x < 33; ++x) {
                const float a = center[32 * 33 + x];
                const float b = below[0 * 33 + x];
                if (a != b) {
                    if (error) {
                        *error = QStringLiteral("vertical seam crack between (%1,%2) and (%1,%3) col %4: %5 vs %6")
                                     .arg(g.first).arg(g.second).arg(g.second + 1).arg(x).arg(a).arg(b);
                    }
                    return false;
                }
            }
        }
    }
    return true;
}

bool verifyEditorSeamsExact(const WorldTerrainEditor& editor, const QVector<QPair<int, int>>& grids, QString* error)
{
    for (const auto& g : grids) {
        bool ok = false;
        const QVector<float> center = editor.cellHeights(g.first, g.second, &ok);
        if (!ok)
            continue;
        if (grids.contains({g.first + 1, g.second})) {
            const QVector<float> right = editor.cellHeights(g.first + 1, g.second);
            for (int y = 0; y < 33; ++y) {
                if (center[y * 33 + 32] != right[y * 33]) {
                    if (error) {
                        *error = QStringLiteral("in-memory horizontal seam mismatch at row %1").arg(y);
                    }
                    return false;
                }
            }
        }
        if (grids.contains({g.first, g.second + 1})) {
            const QVector<float> below = editor.cellHeights(g.first, g.second + 1);
            for (int x = 0; x < 33; ++x) {
                if (center[32 * 33 + x] != below[x]) {
                    if (error) {
                        *error = QStringLiteral("in-memory vertical seam mismatch at col %1").arg(x);
                    }
                    return false;
                }
            }
        }
    }
    return true;
}

bool heightsEqual(const QVector<QVector<float>>& a, const QVector<QVector<float>>& b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        if (a[i] != b[i])
            return false;
    }
    return true;
}

bool decodeTes3LandHeights(const Tes3Record& land, QVector<float>& out)
{
    const RawSubRecord* vhgt = nullptr;
    for (const RawSubRecord& raw : land.rawSubRecords)
        if (raw.name == NAME('VHGT'))
            vhgt = &raw;
    if (!vhgt || vhgt->data.size() < 4 + 65 * 65)
        return false;
    auto f32 = [](const QByteArray& b, int off) {
        const quint32 bits = quint32(quint8(b[off])) | (quint32(quint8(b[off + 1])) << 8) |
                             (quint32(quint8(b[off + 2])) << 16) | (quint32(quint8(b[off + 3])) << 24);
        float v = 0.0f;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    };
    out.resize(65 * 65);
    float rowUnits = f32(vhgt->data, 0);
    for (int y = 0; y < 65; ++y) {
        rowUnits += static_cast<float>(static_cast<qint8>(vhgt->data[4 + y * 65]));
        float colUnits = rowUnits;
        out[y * 65] = colUnits * 8.0f;
        for (int x = 1; x < 65; ++x) {
            colUnits += static_cast<float>(static_cast<qint8>(vhgt->data[4 + y * 65 + x]));
            out[y * 65 + x] = colUnits * 8.0f;
        }
    }
    return true;
}

bool verifyTes3SeamsExact(Data& data, const QVector<QPair<int, int>>& grids, QString* error)
{
    QHash<quint64, Tes3Record> lands;
    IdCollection<Tes3Record>* collection = data.tes3CollectionFor(NAME('LAND'));
    if (!collection)
        return false;
    for (int i = 0; i < collection->size(); ++i) {
        const Tes3Record& land = collection->getRecord(i).get();
        for (const RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                const int gx = qint32(quint32(quint8(raw.data[0])) | (quint32(quint8(raw.data[1])) << 8) |
                                      (quint32(quint8(raw.data[2])) << 16) |
                                      (quint32(quint8(raw.data[3])) << 24));
                const int gy = qint32(quint32(quint8(raw.data[4])) | (quint32(quint8(raw.data[5])) << 8) |
                                      (quint32(quint8(raw.data[6])) << 16) |
                                      (quint32(quint8(raw.data[7])) << 24));
                lands.insert(WorldTerrainEditor::gridKey(gx, gy), land);
                break;
            }
        }
    }
    for (const auto& g : grids) {
        QVector<float> center;
        if (!decodeTes3LandHeights(lands.value(WorldTerrainEditor::gridKey(g.first, g.second)), center))
            return false;
        if (grids.contains({g.first + 1, g.second})) {
            QVector<float> right;
            if (!decodeTes3LandHeights(lands.value(WorldTerrainEditor::gridKey(g.first + 1, g.second)), right))
                return false;
            for (int y = 0; y < 65; ++y) {
                if (center[y * 65 + 64] != right[y * 65]) {
                    if (error)
                        *error = QStringLiteral("TES3 horizontal seam crack at row %1").arg(y);
                    return false;
                }
            }
        }
        if (grids.contains({g.first, g.second + 1})) {
            QVector<float> below;
            if (!decodeTes3LandHeights(lands.value(WorldTerrainEditor::gridKey(g.first, g.second + 1)), below))
                return false;
            for (int x = 0; x < 65; ++x) {
                if (center[64 * 65 + x] != below[x]) {
                    if (error)
                        *error = QStringLiteral("TES3 vertical seam crack at col %1").arg(x);
                    return false;
                }
            }
        }
    }
    return true;
}

QVector<QVector<float>> captureGrid(Data& data, const QVector<QPair<int, int>>& grids)
{
    QVector<QVector<float>> out;
    out.reserve(grids.size());
    for (const auto& g : grids)
        out.append(landHeights(data, g.first, g.second));
    return out;
}

struct EngineResult
{
    int exitCode = -1;
    QString output;
};

EngineResult runEngine(const QStringList& args)
{
    EngineResult result;
    const QString exe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(exe)) {
        result.output = QStringLiteral("openck_engine.exe not found next to test executable");
        return result;
    }
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(exe, args);
    if (!process.waitForStarted(30000)) {
        result.output = QStringLiteral("failed to start openck_engine.exe: %1").arg(process.errorString());
        return result;
    }
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(5000);
        result.output = QStringLiteral("openck_engine.exe timed out\n") + QString::fromLocal8Bit(process.readAll());
        return result;
    }
    result.exitCode = process.exitCode();
    result.output = QString::fromLocal8Bit(process.readAll());
    return result;
}

QVector<QPair<int, int>> gridList(const NewWorldspaceResult& result)
{
    return result.cellGrids;
}

} // namespace

class TestWorldspaceBuilder : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testTes5NewWorldspaceAndEngineLoad();
    void testTes3NewWorldspaceAndEngineLoad();
    void testHeightmapImportSeams();
    void testBrushSeamStitchAndUndoRedo();
};

void TestWorldspaceBuilder::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
}

void TestWorldspaceBuilder::testTes5NewWorldspaceAndEngineLoad()
{
    const QString savePath = tempPluginPath(QStringLiteral("test_m25_tes5.esp"));
    QFile::remove(savePath);
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M25_Test");

    {
        Document document(QStringList(), savePath, true, pluginOptions);
        Data& data = document.getData();

        // Exercise optional Default Ground LTEX (BTXT layers on every LAND).
        LtexRecord ltex;
        ltex.blank();
        ltex.editorId = QStringLiteral("M25Ground");
        ltex.iconPath = QStringLiteral("textures\\m25\\ground.dds");
        ltex.formId = data.createNewRecord(CkId::Type_Ltex_, ltex.editorId);
        QVERIFY(data.addLtex(ltex));
        QCOMPARE(data.getLtexCollection().size(), 1);

        NewWorldspaceOptions options;
        options.editorId = QStringLiteral("M25_TES5_World");
        options.displayName = QStringLiteral("M25 TES5 World");
        options.format = WorldspaceFormat::Tes5SkyrimSe;
        options.gridSize = 3;
        options.baseGroundHeight = 256.0f;
        options.waterHeight = 128.0f;
        options.defaultGroundLtex = QStringLiteral("M25Ground");
        options.profile = StarterHeightProfile::GentleHills;

        NewWorldspaceResult result;
        QVERIFY2(WorldspaceBuilder::createWorldspace(data, options, &result), qPrintable(result.error));
        QVERIFY(result.ok);
        QVERIFY(result.worldspaceFormId != 0);
        QCOMPARE(result.gridSize, 3);
        QCOMPARE(result.cellGrids.size(), 9);
        QCOMPARE(result.cellFormIds.size(), 9);
        QCOMPARE(result.landFormIds.size(), 9);
        QCOMPARE(gridList(result).first(), qMakePair(0, 0)); // centre cell saved first

        QCOMPARE(data.getWorldspaceCollection().size(), 1);
        QCOMPARE(data.getCellCollection().size(), 9);
        QCOMPARE(data.getLandCollection().size(), 9);
        const WorldspaceRecord& ws = data.getWorldspaceCollection().getRecord(0).get();
        QCOMPARE(ws.editorId, QStringLiteral("M25_TES5_World"));
        QCOMPARE(ws.name, QStringLiteral("M25 TES5 World"));
        QCOMPARE(ws.formId, result.worldspaceFormId);
        QCOMPARE(data.cellsInWorldspace(ws.formId).size(), 9);

        for (int i = 0; i < data.getCellCollection().size(); ++i) {
            const CellRecord& cell = data.getCellCollection().getRecord(i).get();
            QVERIFY((cell.flags & 1u) == 0); // exterior
            QVERIFY(cell.hasXclc);
            QVERIFY(cell.hasWaterHeight);
            QVERIFY(qAbs(cell.waterHeight - 128.0f) < 1e-4f);
            const WorldspaceRecord* parent = data.worldspaceByFormId(data.parentWorldspaceOfCell(cell.formId));
            QVERIFY(parent != nullptr && parent->formId == ws.formId);
        }
        for (int i = 0; i < data.getLandCollection().size(); ++i) {
            const LandRecord& land = data.getLandCollection().getRecord(i).get();
            QVERIFY(land.hasHeightData);
            QVERIFY(land.hasNormalData);
            QVERIFY(land.hasColorData);
            QVERIFY(land.heightExtra.size() == 3); // required VHGT padding for the engine
            QCOMPARE(land.rawSubRecords.size(), 4); // four BTXT quadrants
            for (const RawSubRecord& raw : land.rawSubRecords)
                QCOMPARE(raw.name, NAME('BTXT'));
            QVERIFY(data.parentCellOfRecord(land.formId) != 0);
        }

        // Every 3x3 cell's borders must match its neighbours exactly.
        QString seamError;
        QVERIFY2(verifyGridSeamsExact(data, result.cellGrids, &seamError), qPrintable(seamError));

        document.save(savePath);
        QVERIFY(QFileInfo::exists(savePath));
        QFile file(savePath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith("TES4"));
        QVERIFY(bytes.contains("M25_TES5_World"));
        QVERIFY(bytes.contains("WRLD"));
        QVERIFY(bytes.contains("LAND"));
    }

    const QByteArray saved = [&]() {
        QFile f(savePath);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }();
    QVERIFY(saved.contains("LAND"));
    QVERIFY(saved.contains("BTXT"));

    const EngineResult res = runEngine({QStringLiteral("--headless-load"), savePath,
                                        QStringLiteral("--cell"), QStringLiteral("M25_TES5_World_Cell_0_0"),
                                        QStringLiteral("--play-in-editor")});
    if (res.exitCode != 0 || !res.output.contains("terrain_cells=9") ||
        !res.output.contains("grounded=1") || !res.output.contains("fatal_errors=0") ||
        !res.output.contains("leaked=0")) {
        qWarning().noquote() << "openck_engine output:\n" << res.output;
    }
    QCOMPARE(res.exitCode, 0);
    QVERIFY(res.output.contains("terrain_cells=9"));
    QVERIFY(res.output.contains("cells=9 terrain_cells=9"));
    QVERIFY(res.output.contains("grounded=1"));
    QVERIFY(res.output.contains("zero fatal errors"));
    QVERIFY(res.output.contains("fatal_errors=0 leaked=0"));
    QVERIFY(res.output.contains("0 leaked bodies"));
    std::printf("M25 TES5 New Worldspace: cells=9 terrain_cells=9 grounded=1 fatal_errors=0 leaked_bodies=0\n");
    std::fflush(stdout);
    QFile::remove(savePath);
}

void TestWorldspaceBuilder::testTes3NewWorldspaceAndEngineLoad()
{
    const QString savePath = tempPluginPath(QStringLiteral("test_m25_tes3.esp"));
    QFile::remove(savePath);
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Morrowind;
    pluginOptions.author = QStringLiteral("OpenCK_M25_Test");

    QString centerCellId;
    {
        Document document(QStringList(), savePath, true, pluginOptions);
        Data& data = document.getData();
        NewWorldspaceOptions options;
        options.editorId = QStringLiteral("M25_TES3_World");
        options.displayName = QStringLiteral("M25 TES3 World");
        options.format = WorldspaceFormat::Tes3Morrowind;
        options.gridSize = 3;
        options.baseGroundHeight = 128.0f;
        options.waterHeight = 64.0f;
        options.profile = StarterHeightProfile::GentleHills;
        NewWorldspaceResult result;
        QVERIFY2(WorldspaceBuilder::createWorldspace(data, options, &result), qPrintable(result.error));
        QVERIFY(result.ok);
        QCOMPARE(result.worldspaceFormId, 0u);
        QCOMPARE(result.cellGrids.size(), 9);
        QCOMPARE(result.cellFormIds.size(), 9);
        QCOMPARE(result.landFormIds.size(), 9);
        centerCellId = QStringLiteral("M25_TES3_World_Cell_0_0");
        IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
        IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
        QVERIFY(cells != nullptr && lands != nullptr);
        QCOMPARE(cells->size(), 9);
        QCOMPARE(lands->size(), 9);
        bool foundCenter = false;
        for (int i = 0; i < cells->size(); ++i) {
            const Tes3Record& cell = cells->getRecord(i).get();
            if (cell.editorId == centerCellId)
                foundCenter = true;
            QCOMPARE(cell.code, NAME('CELL'));
            QCOMPARE(cell.loadOrder, QVector<NAME>({NAME('NAME'), NAME('DATA')}));
        }
        QVERIFY(foundCenter);
        for (int i = 0; i < lands->size(); ++i) {
            const Tes3Record& land = lands->getRecord(i).get();
            QCOMPARE(land.code, NAME('LAND'));
            QCOMPARE(land.rawSubRecords.size(), 5);
            for (const RawSubRecord& raw : land.rawSubRecords)
                QVERIFY(raw.data.size() > 0);
            // VHGT is 4 + 65*65 bytes for TES3.
            const RawSubRecord* vhgt = nullptr;
            for (const RawSubRecord& raw : land.rawSubRecords)
                if (raw.name == NAME('VHGT'))
                    vhgt = &raw;
            QVERIFY(vhgt != nullptr && vhgt->data.size() == 4 + 65 * 65);
        }
        document.save(savePath);
        QVERIFY(QFileInfo::exists(savePath));
        QFile file(savePath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith("TES3"));
        QVERIFY(bytes.contains("M25_TES3_World_Cell_0_0"));
        QVERIFY(bytes.contains("LAND"));
    }

    const EngineResult res = runEngine({QStringLiteral("--headless-load"), savePath,
                                        QStringLiteral("--cell"), centerCellId,
                                        QStringLiteral("--play-in-editor")});
    if (res.exitCode != 0 || !res.output.contains("terrain_cells=9") ||
        !res.output.contains("grounded=1") || !res.output.contains("fatal_errors=0") ||
        !res.output.contains("leaked=0")) {
        qWarning().noquote() << "openck_engine TES3 output:\n" << res.output;
    }
    QCOMPARE(res.exitCode, 0);
    QVERIFY(res.output.contains("terrain_cells=9"));
    QVERIFY(res.output.contains("grounded=1"));
    QVERIFY(res.output.contains("zero fatal errors"));
    QVERIFY(res.output.contains("fatal_errors=0 leaked=0"));
    QVERIFY(res.output.contains("0 leaked bodies"));
    std::printf("M25 TES3 New Worldspace: cells=9 terrain_cells=9 grounded=1 fatal_errors=0 leaked_bodies=0\n");
    std::fflush(stdout);
    QFile::remove(savePath);
}

void TestWorldspaceBuilder::testHeightmapImportSeams()
{
    const QString pngPath = tempPluginPath(QStringLiteral("test_m25_heightmap.png"));
    const QString rawPath = tempPluginPath(QStringLiteral("test_m25_heightmap.raw"));
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M25_Test");
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());

    // Synthetic sloped + hill grayscale image.
    const int imgW = 96;
    const int imgH = 72;
    QImage image(imgW, imgH, QImage::Format_Grayscale8);
    for (int y = 0; y < imgH; ++y) {
        uchar* line = image.scanLine(y);
        for (int x = 0; x < imgW; ++x) {
            const double u = double(x) / double(imgW - 1);
            const double v = double(y) / double(imgH - 1);
            const double hill = 0.18 * std::sin(u * 5.2) * std::cos(v * 4.1);
            const double slope = 0.15 + 0.55 * u + 0.25 * v + hill;
            line[x] = static_cast<uchar>(std::clamp(slope, 0.0, 1.0) * 255.0);
        }
    }
    QVERIFY(image.save(pngPath, "PNG"));

    // 16-bit little-endian raw: 32x32 sloped/hill samples.
    const int rawW = 32;
    const int rawH = 32;
    QByteArray raw(rawW * rawH * 2, '\0');
    for (int y = 0; y < rawH; ++y) {
        for (int x = 0; x < rawW; ++x) {
            const double u = double(x) / double(rawW - 1);
            const double v = double(y) / double(rawH - 1);
            const double hill = 0.12 * std::sin((u + v) * 9.0);
            const double value = std::clamp(0.1 + 0.65 * u + 0.2 * v + hill, 0.0, 1.0);
            const quint16 sample = static_cast<quint16>(std::lround(value * 65535.0));
            raw[y * rawW * 2 + x * 2] = static_cast<char>(sample & 0xff);
            raw[y * rawW * 2 + x * 2 + 1] = static_cast<char>((sample >> 8) & 0xff);
        }
    }
    {
        QFile rawFile(rawPath);
        QVERIFY(rawFile.open(QIODevice::WriteOnly));
        QCOMPARE(rawFile.write(raw), qint64(raw.size()));
    }

    Document document(QStringList(), tempDir.filePath("heightmap.esp"), true, pluginOptions, paths);
    Data& data = document.getData();
    NewWorldspaceOptions options;
    options.editorId = QStringLiteral("M25_Heightmap_World");
    options.displayName = QStringLiteral("M25 Heightmap World");
    options.format = WorldspaceFormat::Tes5SkyrimSe;
    options.gridSize = 2;
    options.baseGroundHeight = 0.0f;
    options.profile = StarterHeightProfile::Flat;
    NewWorldspaceResult result;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, options, &result), qPrintable(result.error));
    QCOMPARE(result.cellGrids.size(), 4);
    const QVector<QPair<int, int>> grids = result.cellGrids;

    // PNG import.
    QVERIFY2(WorldspaceBuilder::importHeightmapFile(data, options.editorId, pngPath, false, 0, 0, -200.0f, 1000.0f,
                                                    nullptr, nullptr),
             "PNG heightmap import failed");
    QString seamError;
    QVERIFY2(verifyGridSeamsExact(data, grids, &seamError), qPrintable(seamError));
    QVector<float> beforeRaw = landHeights(data, grids.first().first, grids.first().second);
    QVERIFY(!beforeRaw.isEmpty());

    // 16-bit RAW import into the same 2x2 grid must also leave zero seams.
    QVERIFY2(WorldspaceBuilder::importHeightmapFile(data, options.editorId, rawPath, true, rawW, rawH, -64.0f,
                                                    512.0f, nullptr, nullptr),
             "16-bit RAW heightmap import failed");
    QVERIFY2(verifyGridSeamsExact(data, grids, &seamError), qPrintable(seamError));
    const QVector<float> rawHeights = landHeights(data, grids.first().first, grids.first().second);
    QVERIFY(rawHeights != beforeRaw);
    float lo = rawHeights.first();
    float hi = rawHeights.first();
    for (float h : rawHeights) {
        lo = qMin(lo, h);
        hi = qMax(hi, h);
    }
    QVERIFY(lo >= -64.0f - 8.0f);
    QVERIFY(hi <= 512.0f + 8.0f);
    QVERIFY(hi > lo);

    // Direct image import path too (QImage, no file).
    QVERIFY2(WorldspaceBuilder::importHeightmapImage(data, options.editorId, image, 0.0f, 768.0f, nullptr,
                                                     nullptr),
             "direct QImage import failed");
    QVERIFY2(verifyGridSeamsExact(data, grids, &seamError), qPrintable(seamError));

    // TES3/Morrowind 65x65 LAND heightmap import with the same zero-seam guarantee.
    {
        NewPluginOptions mwOptions;
        mwOptions.game = GameFormat::Game::Morrowind;
        mwOptions.author = QStringLiteral("OpenCK_M25_Test");
        Document mwDocument(QStringList(), tempDir.filePath("heightmap_tes3.esp"), true, mwOptions, paths);
        Data& mwData = mwDocument.getData();
        NewWorldspaceOptions mwWorld;
        mwWorld.editorId = QStringLiteral("M25_Heightmap_TES3");
        mwWorld.displayName = QStringLiteral("M25 Heightmap TES3");
        mwWorld.format = WorldspaceFormat::Tes3Morrowind;
        mwWorld.gridSize = 2;
        mwWorld.baseGroundHeight = 0.0f;
        mwWorld.profile = StarterHeightProfile::Flat;
        NewWorldspaceResult mwResult;
        QVERIFY2(WorldspaceBuilder::createWorldspace(mwData, mwWorld, &mwResult), qPrintable(mwResult.error));
        QVERIFY2(WorldspaceBuilder::importHeightmapImage(mwData, mwWorld.editorId, image, -100.0f, 400.0f, nullptr,
                                                         nullptr),
                 "TES3 image heightmap import failed");
        QVERIFY2(verifyTes3SeamsExact(mwData, mwResult.cellGrids, &seamError), qPrintable(seamError));
    }
    std::printf("M25 heightmap import seams: 2x2 cells, PNG + 16-bit RAW + TES3 65x65 borders exact\n");
    std::fflush(stdout);
    QFile::remove(pngPath);
    QFile::remove(rawPath);
}

void TestWorldspaceBuilder::testBrushSeamStitchAndUndoRedo()
{
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M25_Test");
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    Document document(QStringList(), tempDir.filePath("brush.esp"), true, pluginOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions options;
    options.editorId = QStringLiteral("M25_Brush_World");
    options.displayName = QStringLiteral("M25 Brush World");
    options.format = WorldspaceFormat::Tes5SkyrimSe;
    options.gridSize = 2;
    options.baseGroundHeight = 0.0f;
    options.profile = StarterHeightProfile::Flat;
    NewWorldspaceResult result;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, options, &result), qPrintable(result.error));
    const QVector<QPair<int, int>> grids = result.cellGrids;
    QCOMPARE(grids.size(), 4);

    WorldTerrainEditor editor(data, options.editorId);
    QVERIFY(editor.isValid());
    QCOMPARE(editor.cellCount(), 4);
    QCOMPARE(editor.cellGrids().size(), 4);

    const QVector<QVector<float>> original = captureGrid(data, grids);
    UndoStack stack;

    // 1) Raise across the shared border between cells (-1,0) and (0,0): vertex x=0 is
    // the left edge of (0,0) and the right edge of (-1,0).
    editor.beginStroke();
    QVERIFY(editor.applyBrush(0, 0, 0.0f, 16.0f, TerrainBrushOperation::Raise, 3, 200.0f));
    QString error;
    QVERIFY2(verifyEditorSeamsExact(editor, grids, &error), qPrintable(error));
    const QVector<float> centerAfterRaise = editor.cellHeights(0, 0);
    const QVector<float> leftAfterRaise = editor.cellHeights(-1, 0);
    const QVector<float> centerOriginal = landHeights(data, 0, 0);
    const QVector<float> leftOriginal = landHeights(data, -1, 0);
    QVERIFY(centerAfterRaise != centerOriginal);
    QVERIFY(leftAfterRaise != leftOriginal);
    QVERIFY(centerAfterRaise[16 * 33 + 0] > centerOriginal[16 * 33 + 0]);
    QCOMPARE(leftAfterRaise[16 * 33 + 32], centerAfterRaise[16 * 33 + 0]);

    QVERIFY(editor.commitStroke(&stack, QStringLiteral("Raise across border")));
    QCOMPARE(stack.undoCount(), 1);
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));
    QVERIFY(landHeights(data, 0, 0) != centerOriginal);
    QVERIFY(landHeights(data, -1, 0) != leftOriginal);
    const QVector<QVector<float>> raised = captureGrid(data, grids);

    // Undo restores both the sculpted cell and the stitched neighbour identically.
    stack.undo();
    QVERIFY(heightsEqual(captureGrid(data, grids), original));
    QCOMPARE(stack.undoCount(), 0);
    QCOMPARE(stack.redoCount(), 1);

    // Redo re-applies the raised, still seam-free state.
    stack.redo();
    QVERIFY(heightsEqual(captureGrid(data, grids), raised));
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));

    // 2) Smooth across the same border, then undo to the raised state and undo to original.
    editor.beginStroke();
    QVERIFY(editor.applyBrush(0, 0, 0.0f, 16.0f, TerrainBrushOperation::Smooth, 4, 100.0f));
    QVERIFY2(verifyEditorSeamsExact(editor, grids, &error), qPrintable(error));
    QVERIFY(editor.commitStroke(&stack, QStringLiteral("Smooth across border")));
    QCOMPARE(stack.undoCount(), 2);
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));
    const QVector<QVector<float>> smoothed = captureGrid(data, grids);
    QVERIFY(!heightsEqual(smoothed, raised));

    stack.undo();
    QVERIFY(heightsEqual(captureGrid(data, grids), raised));
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));
    stack.undo();
    QVERIFY(heightsEqual(captureGrid(data, grids), original));
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));

    // 3) Lower/Flatten path used by the UI's single-cell stitch helper.
    const int gx = 0;
    const int gy = 0;
    QHash<quint64, LandRecord> beforeStates = WorldTerrainEditor::snapshotNeighborhood(data, gx, gy, 1);
    QVERIFY(beforeStates.contains(WorldTerrainEditor::gridKey(gx, gy)));
    QVERIFY(beforeStates.contains(WorldTerrainEditor::gridKey(-1, 0)));
    LandRecord* edited = findLand(data, gx, gy);
    QVERIFY(edited != nullptr);
    QVector<float> editedHeights;
    WorldTerrainEditor::decodeLandHeights(*edited, editedHeights);
    for (int y = 0; y < 33; ++y)
        editedHeights[y * 33 + 0] -= 64.0f; // lower the shared left border
    WorldTerrainEditor::encodeLandHeights(*edited, editedHeights, edited->baseHeight, true);
    const QVector<TerrainCellEdit> cellEdits =
        WorldTerrainEditor::stitchCellToNeighbors(data, *edited, gx, gy, beforeStates);
    QVERIFY(cellEdits.size() >= 2);
    TerrainStrokeCommand stitchCommand(&data, cellEdits, QStringLiteral("Lower border"));
    QVERIFY(stitchCommand.hasChanges());
    UndoStack localStack;
    localStack.push(new TerrainStrokeCommand(&data, cellEdits, QStringLiteral("Lower border")));
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));
    QVector<float> neighbor = landHeights(data, -1, 0);
    QVERIFY(neighbor[16 * 33 + 32] < leftOriginal[16 * 33 + 32]);
    localStack.undo();
    QVERIFY(heightsEqual(captureGrid(data, grids), original));
    QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));

    // 4) Lower and Flatten brushes also stitch both sides and undo cleanly.
    for (TerrainBrushOperation op : {TerrainBrushOperation::Lower, TerrainBrushOperation::Flatten}) {
        editor.beginStroke();
        QVERIFY(editor.applyBrush(0, 0, 0.0f, 16.0f, op, 3, 200.0f, 64.0f));
        QVERIFY2(verifyEditorSeamsExact(editor, grids, &error), qPrintable(error));
        UndoStack opStack;
        QVERIFY(editor.commitStroke(&opStack, QStringLiteral("Border brush")));
        QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));
        QVERIFY(!heightsEqual(captureGrid(data, grids), original));
        opStack.undo();
        QVERIFY(heightsEqual(captureGrid(data, grids), original));
        QVERIFY2(verifyGridSeamsExact(data, grids, &error), qPrintable(error));
    }
    std::printf("M25 brush seam stitch undo/redo: raise+smooth+lower+flatten across border stitched, undo restored exact\n");
    std::fflush(stdout);
}

QTEST_MAIN(TestWorldspaceBuilder)
#include "test_worldspace_builder.moc"
