#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "src/model/doc/document.hpp"
#include "src/model/tools/procedurallandscape.hpp"
#include "src/model/tools/terrainedit.hpp"
#include "src/model/tools/undostack.hpp"
#include "src/model/tools/worldauthoring.hpp"
#include "src/model/tools/worldspacebuilder.hpp"
#include "src/model/world/data.hpp"
#include "src/model/world/idcollection.hpp"
#include "src/model/world/record.hpp"

#include "libs/files/esm/cellrecord.hpp"
#include "libs/files/esm/landrecord.hpp"
#include "libs/files/esm/ltexrecord.hpp"
#include "libs/files/esm/refrecord.hpp"
#include "libs/files/esm/statrecord.hpp"
#include "libs/files/esm/tes3record.hpp"
#include "libs/files/esm/treerecord.hpp"
#include "libs/files/esm/worldspacerecord.hpp"
#include "logger.hpp"

namespace {

quint32 ReadU32(const QByteArray& bytes, int off)
{
    return quint32(quint8(bytes[off])) | (quint32(quint8(bytes[off + 1])) << 8) |
           (quint32(quint8(bytes[off + 2])) << 16) | (quint32(quint8(bytes[off + 3])) << 24);
}

float ReadF32(const QByteArray& bytes, int off)
{
    const quint32 bits = ReadU32(bytes, off);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

void WriteU32(QByteArray& bytes, int off, quint32 value)
{
    bytes[off] = static_cast<char>(value & 0xffu);
    bytes[off + 1] = static_cast<char>((value >> 8) & 0xffu);
    bytes[off + 2] = static_cast<char>((value >> 16) & 0xffu);
    bytes[off + 3] = static_cast<char>((value >> 24) & 0xffu);
}

QByteArray ZBytes(const QString& text)
{
    QByteArray b = text.toUtf8();
    b.append('\0');
    return b;
}

LandRecord* findTes5Land(Data& data, int gridX, int gridY)
{
    IdCollection<LandRecord>& coll = data.getLandCollection();
    for (int i = 0; i < coll.size(); ++i) {
        Record<LandRecord>& rec = coll.getRecord(i);
        if (!rec.isDeleted() && rec.get().cellX == gridX && rec.get().cellY == gridY)
            return &rec.get();
    }
    return nullptr;
}

QVector<float> tes5LandHeights(Data& data, int gridX, int gridY)
{
    QVector<float> out;
    if (LandRecord* land = findTes5Land(data, gridX, gridY))
        WorldTerrainEditor::decodeLandHeights(*land, out);
    return out;
}

bool verifyTes5SeamsExact(Data& data, const QVector<QPair<int, int>>& grids, QString* error)
{
    for (const auto& g : grids) {
        const QVector<float> center = tes5LandHeights(data, g.first, g.second);
        if (center.size() != 33 * 33)
            return false;
        if (grids.contains({g.first + 1, g.second})) {
            const QVector<float> right = tes5LandHeights(data, g.first + 1, g.second);
            for (int y = 0; y < 33; ++y) {
                if (center[y * 33 + 32] != right[y * 33 + 0]) {
                    if (error) {
                        *error = QStringLiteral("TES5 horizontal seam crack (%1,%2)->(%3,%2) row %4: %5 vs %6")
                                     .arg(g.first).arg(g.second).arg(g.first + 1).arg(y)
                                     .arg(center[y * 33 + 32]).arg(right[y * 33 + 0]);
                    }
                    return false;
                }
            }
        }
        if (grids.contains({g.first, g.second + 1})) {
            const QVector<float> below = tes5LandHeights(data, g.first, g.second + 1);
            for (int x = 0; x < 33; ++x) {
                if (center[32 * 33 + x] != below[0 * 33 + x]) {
                    if (error) {
                        *error = QStringLiteral("TES5 vertical seam crack (%1,%2)->(%1,%3) col %4: %5 vs %6")
                                     .arg(g.first).arg(g.second).arg(g.second + 1).arg(x)
                                     .arg(center[32 * 33 + x]).arg(below[0 * 33 + x]);
                    }
                    return false;
                }
            }
        }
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
    out.resize(65 * 65);
    float rowUnits = ReadF32(vhgt->data, 0);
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
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!lands)
        return false;
    QHash<quint64, Tes3Record> byGrid;
    for (int i = 0; i < lands->size(); ++i) {
        const Tes3Record& land = lands->getRecord(i).get();
        for (const RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                const int gx = static_cast<qint32>(ReadU32(raw.data, 0));
                const int gy = static_cast<qint32>(ReadU32(raw.data, 4));
                byGrid.insert(WorldTerrainEditor::gridKey(gx, gy), land);
                break;
            }
        }
    }
    for (const auto& g : grids) {
        QVector<float> center;
        if (!decodeTes3LandHeights(byGrid.value(WorldTerrainEditor::gridKey(g.first, g.second)), center))
            return false;
        if (grids.contains({g.first + 1, g.second})) {
            QVector<float> right;
            if (!decodeTes3LandHeights(byGrid.value(WorldTerrainEditor::gridKey(g.first + 1, g.second)), right))
                return false;
            for (int y = 0; y < 65; ++y) {
                if (center[y * 65 + 64] != right[y * 65]) {
                    if (error)
                        *error = QStringLiteral("TES3 horizontal seam crack row %1").arg(y);
                    return false;
                }
            }
        }
        if (grids.contains({g.first, g.second + 1})) {
            QVector<float> below;
            if (!decodeTes3LandHeights(byGrid.value(WorldTerrainEditor::gridKey(g.first, g.second + 1)), below))
                return false;
            for (int x = 0; x < 65; ++x) {
                if (center[64 * 65 + x] != below[x]) {
                    if (error)
                        *error = QStringLiteral("TES3 vertical seam crack col %1").arg(x);
                    return false;
                }
            }
        }
    }
    return true;
}

void addTes5Ltex(Data& data, const QString& editorId)
{
    LtexRecord ltex;
    ltex.blank();
    ltex.initComponents();
    ltex.editorId = editorId;
    ltex.formId = data.createNewRecord(CkId::Type_Ltex_, editorId);
    data.getLtexCollection().add(ltex);
}

quint32 addTes5Stat(Data& data, const QString& editorId)
{
    StatRecord stat;
    stat.blank();
    stat.initComponents();
    stat.editorId = editorId;
    stat.formId = data.createNewRecord(CkId::Type_Stat_, editorId);
    data.getStatCollection().add(stat);
    return stat.formId;
}

void addTes3Ltex(Data& data, const QString& editorId, int index, const QString& texPath)
{
    IdCollection<Tes3Record>* coll = data.tes3CollectionFor(NAME('LTEX'));
    Tes3Record rec;
    rec.code = NAME('LTEX');
    rec.formId = data.nextTes3FormId();
    rec.editorId = editorId;
    rec.nameIndex = 0;
    rec.nameRaw = ZBytes(editorId);
    rec.loadOrder = {NAME('NAME'), NAME('INTV'), NAME('DATA')};
    QByteArray intv(4, '\0');
    WriteU32(intv, 0, static_cast<quint32>(index));
    rec.rawSubRecords.append(RawSubRecord{NAME('INTV'), intv});
    rec.rawSubRecords.append(RawSubRecord{NAME('DATA'), ZBytes(texPath)});
    coll->add(rec);
}

void addTes3Stat(Data& data, const QString& editorId)
{
    IdCollection<Tes3Record>* coll = data.tes3CollectionFor(NAME('STAT'));
    Tes3Record rec;
    rec.code = NAME('STAT');
    rec.formId = data.nextTes3FormId();
    rec.editorId = editorId;
    rec.nameIndex = 0;
    rec.nameRaw = ZBytes(editorId);
    rec.loadOrder = {NAME('NAME'), NAME('MODL')};
    rec.rawSubRecords.append(RawSubRecord{NAME('MODL'), ZBytes(QStringLiteral("f\\furn_rock_01.nif"))});
    coll->add(rec);
}

struct EngineRunResult
{
    int exitCode = -1;
    QString output;
};

EngineRunResult runEngine(const QStringList& args)
{
    EngineRunResult res;
    const QString exe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(exe)) {
        res.output = QStringLiteral("openck_engine.exe not found at %1").arg(exe);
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

float DistanceToPolyline(const QVector<QPointF>& pts, double x, double y)
{
    double best2 = 1.0e30;
    for (int i = 0; i + 1 < pts.size(); ++i) {
        const double ax = pts[i].x(), ay = pts[i].y();
        const double dx = pts[i + 1].x() - ax, dy = pts[i + 1].y() - ay;
        const double len2 = dx * dx + dy * dy;
        double t = len2 > 1.0e-12 ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.0, 1.0) : 0.0;
        const double ex = x - (ax + dx * t), ey = y - (ay + dy * t);
        best2 = (std::min)(best2, ex * ex + ey * ey);
    }
    return static_cast<float>(std::sqrt(best2));
}

} // namespace

class TestProceduralLandscape : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testBiomesDeterministicAndDistinct();
    void testTes5GenerateSeamFreeRoadScatterUndoRedo();
    void testTes3GenerateSeamFreeRoadScatterUndoRedo();
    void testEngineHeadlessLoadTes5AndTes3();
};

void TestProceduralLandscape::initTestCase()
{
}

void TestProceduralLandscape::testBiomesDeterministicAndDistinct()
{
    const int cols = 97; // 3x3 TES5
    const int rows = 97;
    const float origin = -4096.0f;

    ProceduralLandscapeOptions valleyOpts;
    valleyOpts.biome = ProceduralBiome::TemperateValley;
    valleyOpts.seed = 12345;
    valleyOpts.baseGroundHeight = 160.0f;
    valleyOpts.waterHeight = 0.0f;
    valleyOpts.erosionIterations = 6;

    const ProceduralHeightfield valleyA =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, valleyOpts);
    const ProceduralHeightfield valleyB =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, valleyOpts);
    QCOMPARE(valleyA.heights.size(), cols * rows);
    QCOMPARE(valleyA.colorsRgb.size(), cols * rows * 3);
    QCOMPARE(valleyA.heights, valleyB.heights);
    QCOMPARE(valleyA.colorsRgb, valleyB.colorsRgb);
    QVERIFY(valleyA.poiLocations.size() >= 2);
    // River carved below waterHeight and hills above waterHeight.
    QVERIFY2(valleyA.minHeight < valleyOpts.waterHeight, "TemperateValley river should dip below waterHeight");
    QVERIFY2(valleyA.maxHeight > valleyOpts.baseGroundHeight + 80.0f, "TemperateValley should have hills");

    // Different seed produces distinct terrain.
    ProceduralLandscapeOptions valleySeed2 = valleyOpts;
    valleySeed2.seed = 67890;
    const ProceduralHeightfield valleyC =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, valleySeed2);
    QVERIFY(valleyA.heights != valleyC.heights);

    // Erosion passes actually change the heightfield compared to 0 passes.
    ProceduralLandscapeOptions noErosion = valleyOpts;
    noErosion.erosionIterations = 0;
    const ProceduralHeightfield rawField =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, noErosion);
    QVERIFY(valleyA.heights != rawField.heights);

    // AlpinePeaks produces taller peaks / greater relief than TemperateValley.
    ProceduralLandscapeOptions alpineOpts = valleyOpts;
    alpineOpts.biome = ProceduralBiome::AlpinePeaks;
    const ProceduralHeightfield alpine =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, alpineOpts);
    const float valleyRelief = valleyA.maxHeight - valleyA.minHeight;
    const float alpineRelief = alpine.maxHeight - alpine.minHeight;
    QVERIFY2(alpineRelief > valleyRelief,
             qPrintable(QStringLiteral("expected Alpine relief (%1) > Valley relief (%2)")
                            .arg(alpineRelief).arg(valleyRelief)));

    // DesertAshland produces warm sandy vertex shading (mean R > mean B).
    ProceduralLandscapeOptions desertOpts = valleyOpts;
    desertOpts.biome = ProceduralBiome::DesertAshland;
    const ProceduralHeightfield desert =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, desertOpts);
    double sumR = 0.0, sumB = 0.0;
    for (int i = 0; i < cols * rows; ++i) {
        sumR += desert.colorsRgb[i * 3 + 0];
        sumB += desert.colorsRgb[i * 3 + 2];
    }
    QVERIFY2(sumR > sumB, "DesertAshland vertex shading should be warmer (R > B)");

    // CoastalIsland drops corners below waterHeight while keeping island interior above waterHeight.
    ProceduralLandscapeOptions islandOpts = valleyOpts;
    islandOpts.biome = ProceduralBiome::CoastalIsland;
    const ProceduralHeightfield island =
        ProceduralLandscapeGenerator::synthesizeHeightfield(cols, rows, origin, origin, islandOpts);
    QVERIFY2(island.heights[0] < islandOpts.waterHeight, "CoastalIsland corner (0,0) should be submerged");
    QVERIFY2(island.heights[rows * cols - 1] < islandOpts.waterHeight, "CoastalIsland opposite corner should be submerged");
    const float centerH = island.heights[(rows / 2) * cols + (cols / 2)];
    QVERIFY2(centerH > islandOpts.waterHeight + 40.0f,
             qPrintable(QStringLiteral("CoastalIsland interior center (%1) should rise above water").arg(centerH)));

    // Instant NavMesh bake succeeds with walkable triangles on every biome.
    for (const ProceduralHeightfield* f : {&valleyA, &alpine, &desert, &island}) {
        int tris = 0;
        double area = 0.0;
        QVERIFY(ProceduralLandscapeGenerator::bakeWorldNavMesh(*f, 0.0f, &tris, &area));
        QVERIFY(tris > 50);
        QVERIFY(area > 10000.0);
    }

    std::printf("M42 biomes deterministic+distinct: valley=%.0f..%.0f alpine=%.0f..%.0f desert=%.0f..%.0f island=%.0f..%.0f\n",
                valleyA.minHeight, valleyA.maxHeight, alpine.minHeight, alpine.maxHeight,
                desert.minHeight, desert.maxHeight, island.minHeight, island.maxHeight);
    std::fflush(stdout);
}

void TestProceduralLandscape::testTes5GenerateSeamFreeRoadScatterUndoRedo()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());

    NewPluginOptions pluginOpts;
    pluginOpts.game = GameFormat::Game::Skyrim;
    pluginOpts.author = QStringLiteral("OpenCK_M42_Test");
    Document doc(QStringList(), tempDir.filePath("m42_tes5.esp"), true, pluginOpts, paths);
    Data& data = doc.getData();

    addTes5Ltex(data, QStringLiteral("M42_Grass"));
    addTes5Ltex(data, QStringLiteral("M42_Road"));
    addTes5Ltex(data, QStringLiteral("M42_Cliff"));
    addTes5Ltex(data, QStringLiteral("M42_Snow"));
    const quint32 rockId = addTes5Stat(data, QStringLiteral("M42_Rock01"));
    const quint32 treeId = addTes5Stat(data, QStringLiteral("M42_Pine01"));

    ProceduralLandscapeOptions opts;
    opts.worldspaceEditorId = QStringLiteral("M42_ValleyWorld");
    opts.displayName = QStringLiteral("M42 Valley World");
    opts.format = WorldspaceFormat::Tes5SkyrimSe;
    opts.gridSize = 3;
    opts.biome = ProceduralBiome::TemperateValley;
    opts.seed = 1337;
    opts.baseGroundHeight = 160.0f;
    opts.waterHeight = 0.0f;
    opts.erosionIterations = 6;
    opts.generateRoad = true;
    opts.defaultGroundLtex = QStringLiteral("M42_Grass");
    opts.roadLtex = QStringLiteral("M42_Road");
    opts.cliffLtex = QStringLiteral("M42_Cliff");
    opts.accentLtex = QStringLiteral("M42_Snow");
    opts.scatterFoliage = true;
    opts.scatterCount = 24;
    opts.scatterMinSpacing = 192.0f;
    opts.scatterProps = {BaseObjectRef{rockId, {}}, BaseObjectRef{treeId, {}}};
    opts.bakeNavMesh = true;

    ProceduralLandscapeResult res1;
    QVERIFY2(ProceduralLandscapeGenerator::generate(data, opts, nullptr, &res1), qPrintable(res1.error));
    QVERIFY(res1.ok);
    QVERIFY(res1.createdWorldspace);
    QCOMPARE(res1.cellsModified, 9);
    QCOMPARE(res1.cellGrids.size(), 9);
    QVERIFY(res1.poiLocations.size() >= 2);
    QVERIFY(res1.roadControlPoints.size() >= 2);
    QVERIFY(res1.roadEditedCells >= 1);
    QVERIFY(res1.roadPaintedTiles > 0);
    QCOMPARE(res1.scatteredPropCount, 24);
    QCOMPARE(res1.scatteredRefFormIds.size(), 24);
    QVERIFY(res1.navMeshTriangleCount > 100);
    QVERIFY(res1.navMeshWalkableArea > 100000.0);

    // Exact zero-seam borders across all 9 cells.
    QString seamErr;
    QVERIFY2(verifyTes5SeamsExact(data, res1.cellGrids, &seamErr), qPrintable(seamErr));

    // Verify non-white biome vertex colors and ATXT/VTXT layers exist.
    bool sawColoredVertex = false;
    bool sawAtxt = false;
    for (const auto& g : res1.cellGrids) {
        LandRecord* land = findTes5Land(data, g.first, g.second);
        QVERIFY(land != nullptr);
        QVERIFY(land->hasColorData);
        for (int y = 0; y < 33 && !sawColoredVertex; ++y) {
            for (int x = 0; x < 33; ++x) {
                const auto& c = land->colorData[y][x];
                if (c.r != 255 || c.g != 255 || c.b != 255) {
                    sawColoredVertex = true;
                    break;
                }
            }
        }
        for (const RawSubRecord& raw : land->rawSubRecords) {
            if (raw.name == NAME('ATXT'))
                sawAtxt = true;
        }
    }
    QVERIFY2(sawColoredVertex, "Expected biome-shaded non-white VCLR vertex colors");
    QVERIFY2(sawAtxt, "Expected ATXT/VTXT layers for road/cliff/accent textures");

    // Every scattered prop must sit above water, outside the road keepout, and snapped to LAND height.
    const float roadKeepout = opts.roadWidth + opts.roadFalloff * 0.6f;
    const IdCollection<RefrRecord>& refrs = data.getRefrCollection();
    for (quint32 formId : res1.scatteredRefFormIds) {
        const RefrRecord* found = nullptr;
        for (int i = 0; i < refrs.size(); ++i) {
            if (!refrs.getRecord(i).isDeleted() && refrs.getRecord(i).get().formId == formId) {
                found = &refrs.getRecord(i).get();
                break;
            }
        }
        QVERIFY(found != nullptr);
        QVERIFY2(found->posZ >= opts.waterHeight + 24.0f - 1.0f, "Scattered prop placed underwater");
        QVERIFY2(DistanceToPolyline(res1.roadControlPoints, found->posX, found->posY) >= roadKeepout - 1.0f,
                 "Scattered prop encroached on auto-road corridor");
        const int gx = static_cast<int>(std::floor(found->posX / 4096.0f));
        const int gy = static_cast<int>(std::floor(found->posY / 4096.0f));
        LandRecord* owner = findTes5Land(data, gx, gy);
        QVERIFY(owner != nullptr);
        const float relX = (found->posX - gx * 4096.0f) / 4096.0f;
        const float relY = (found->posY - gy * 4096.0f) / 4096.0f;
        const float terrainZ = owner->sampleHeight(relX, relY);
        QVERIFY2(std::fabs(found->posZ - terrainZ) < 0.05f, "Scattered prop Z did not snap to LAND height");
    }

    // Snapshot cell heights & REFR count, then regenerate with a different biome + seed via UndoStack!
    QVector<QVector<float>> beforeHeights;
    for (const auto& g : res1.cellGrids)
        beforeHeights.append(tes5LandHeights(data, g.first, g.second));
    const int beforeRefrCount = refrs.size();

    UndoStack stack;
    ProceduralLandscapeOptions opts2 = opts;
    opts2.biome = ProceduralBiome::AlpinePeaks;
    opts2.seed = 9001;
    opts2.scatterCount = 12;
    ProceduralLandscapeResult res2;
    QVERIFY2(ProceduralLandscapeGenerator::generate(data, opts2, &stack, &res2), qPrintable(res2.error));
    QVERIFY(!res2.createdWorldspace);
    QCOMPARE(stack.undoCount(), 1);
    QCOMPARE(res2.scatteredPropCount, 12);
    QCOMPARE(data.getRefrCollection().size(), beforeRefrCount + 12);
    QVERIFY2(verifyTes5SeamsExact(data, res2.cellGrids, &seamErr), qPrintable(seamErr));

    QVector<QVector<float>> afterHeights;
    for (const auto& g : res1.cellGrids)
        afterHeights.append(tes5LandHeights(data, g.first, g.second));
    QVERIFY(afterHeights != beforeHeights);

    // Single Undo restores EVERY cell's LAND and removes all newly scattered REFRs.
    stack.undo();
    QVector<QVector<float>> undoneHeights;
    for (const auto& g : res1.cellGrids)
        undoneHeights.append(tes5LandHeights(data, g.first, g.second));
    QCOMPARE(undoneHeights, beforeHeights);
    QCOMPARE(data.getRefrCollection().size(), beforeRefrCount);
    QVERIFY2(verifyTes5SeamsExact(data, res1.cellGrids, &seamErr), qPrintable(seamErr));

    // Redo re-applies exact AlpinePeaks heights and 12 scattered REFRs.
    stack.redo();
    QVector<QVector<float>> redoneHeights;
    for (const auto& g : res1.cellGrids)
        redoneHeights.append(tes5LandHeights(data, g.first, g.second));
    QCOMPARE(redoneHeights, afterHeights);
    QCOMPARE(data.getRefrCollection().size(), beforeRefrCount + 12);
    QVERIFY2(verifyTes5SeamsExact(data, res1.cellGrids, &seamErr), qPrintable(seamErr));

    std::printf("M42 TES5 generate+undo+redo: cells=%d props=%d road_cells=%d nav_tris=%d seams=exact undo_redo=ok\n",
                res1.cellsModified, res1.scatteredPropCount, res1.roadEditedCells, res1.navMeshTriangleCount);
    std::fflush(stdout);
}

void TestProceduralLandscape::testTes3GenerateSeamFreeRoadScatterUndoRedo()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());

    NewPluginOptions pluginOpts;
    pluginOpts.game = GameFormat::Game::Morrowind;
    pluginOpts.author = QStringLiteral("OpenCK_M42_Test");
    Document doc(QStringList(), tempDir.filePath("m42_tes3.esp"), true, pluginOpts, paths);
    Data& data = doc.getData();

    addTes3Ltex(data, QStringLiteral("tx_grass"), 0, QStringLiteral("tx_grass_01.dds"));
    addTes3Ltex(data, QStringLiteral("tx_road"), 1, QStringLiteral("tx_road_01.dds"));
    addTes3Ltex(data, QStringLiteral("tx_rock"), 2, QStringLiteral("tx_rock_01.dds"));
    addTes3Ltex(data, QStringLiteral("tx_sand"), 3, QStringLiteral("tx_sand_01.dds"));
    addTes3Stat(data, QStringLiteral("m42_mw_boulder"));

    ProceduralLandscapeOptions opts;
    opts.worldspaceEditorId = QStringLiteral("M42_IslandMW");
    opts.displayName = QStringLiteral("M42 Island MW");
    opts.format = WorldspaceFormat::Tes3Morrowind;
    opts.gridSize = 2;
    opts.biome = ProceduralBiome::CoastalIsland;
    opts.seed = 2026;
    opts.baseGroundHeight = 192.0f;
    opts.waterHeight = 0.0f;
    opts.erosionIterations = 4;
    opts.generateRoad = true;
    opts.defaultGroundLtex = QStringLiteral("0");
    opts.roadLtex = QStringLiteral("1");
    opts.cliffLtex = QStringLiteral("2");
    opts.accentLtex = QStringLiteral("3");
    opts.scatterFoliage = true;
    opts.scatterCount = 16;
    opts.scatterMinSpacing = 256.0f;
    opts.scatterProps = {BaseObjectRef{0, QStringLiteral("m42_mw_boulder")}};
    opts.bakeNavMesh = true;

    ProceduralLandscapeResult res1;
    QVERIFY2(ProceduralLandscapeGenerator::generate(data, opts, nullptr, &res1), qPrintable(res1.error));
    QVERIFY(res1.ok);
    QVERIFY(res1.createdWorldspace);
    QCOMPARE(res1.cellsModified, 4);
    QVERIFY(res1.scatteredPropCount > 0);
    QVERIFY(res1.navMeshTriangleCount > 50);

    QString seamErr;
    QVERIFY2(verifyTes3SeamsExact(data, res1.cellGrids, &seamErr), qPrintable(seamErr));

    // Count placed TES3 refs before undoable regeneration.
    int beforeTotalRefs = 0;
    for (quint32 cellId : res1.cellFormIds)
        beforeTotalRefs += data.tes3CellRefs(cellId).size();
    QCOMPARE(beforeTotalRefs, res1.scatteredPropCount);

    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    QVector<QVector<float>> beforeHeights;
    for (int i = 0; i < lands->size(); ++i) {
        QVector<float> h;
        QVERIFY(decodeTes3LandHeights(lands->getRecord(i).get(), h));
        beforeHeights.append(h);
    }

    // Regenerate as DesertAshland with UndoStack, then Undo + Redo.
    UndoStack stack;
    ProceduralLandscapeOptions opts2 = opts;
    opts2.biome = ProceduralBiome::DesertAshland;
    opts2.seed = 777;
    opts2.scatterCount = 8;
    ProceduralLandscapeResult res2;
    QVERIFY2(ProceduralLandscapeGenerator::generate(data, opts2, &stack, &res2), qPrintable(res2.error));
    QCOMPARE(stack.undoCount(), 1);
    QVERIFY2(verifyTes3SeamsExact(data, res2.cellGrids, &seamErr), qPrintable(seamErr));

    QVector<QVector<float>> afterHeights;
    for (int i = 0; i < lands->size(); ++i) {
        QVector<float> h;
        QVERIFY(decodeTes3LandHeights(lands->getRecord(i).get(), h));
        afterHeights.append(h);
    }
    QVERIFY(afterHeights != beforeHeights);

    stack.undo();
    QVector<QVector<float>> undoneHeights;
    for (int i = 0; i < lands->size(); ++i) {
        QVector<float> h;
        QVERIFY(decodeTes3LandHeights(lands->getRecord(i).get(), h));
        undoneHeights.append(h);
    }
    QCOMPARE(undoneHeights, beforeHeights);
    int undoneTotalRefs = 0;
    for (quint32 cellId : res1.cellFormIds)
        undoneTotalRefs += data.tes3CellRefs(cellId).size();
    QCOMPARE(undoneTotalRefs, beforeTotalRefs);

    stack.redo();
    QVector<QVector<float>> redoneHeights;
    for (int i = 0; i < lands->size(); ++i) {
        QVector<float> h;
        QVERIFY(decodeTes3LandHeights(lands->getRecord(i).get(), h));
        redoneHeights.append(h);
    }
    QCOMPARE(redoneHeights, afterHeights);

    std::printf("M42 TES3 generate+undo+redo: cells=%d props=%d nav_tris=%d seams=exact undo_redo=ok\n",
                res1.cellsModified, res1.scatteredPropCount, res1.navMeshTriangleCount);
    std::fflush(stdout);
}

void TestProceduralLandscape::testEngineHeadlessLoadTes5AndTes3()
{
    const QString engineExe = QCoreApplication::applicationDirPath() + QStringLiteral("/openck_engine.exe");
    if (!QFileInfo::exists(engineExe))
        QSKIP("openck_engine.exe not built next to test executable");

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());

    // 1) TES5 procedural 3x3 worldspace -> save -> engine --headless-load + GL screenshot.
    const QString tes5Path = tempDir.filePath(QStringLiteral("m42_proc_tes5.esp"));
    {
        NewPluginOptions pluginOpts;
        pluginOpts.game = GameFormat::Game::Skyrim;
        pluginOpts.author = QStringLiteral("OpenCK_M42_Test");
        Document doc(QStringList(), tes5Path, true, pluginOpts, paths);
        Data& data = doc.getData();

        ProceduralLandscapeOptions opts;
        opts.worldspaceEditorId = QStringLiteral("M42_EngineTES5");
        opts.displayName = QStringLiteral("M42 Engine TES5");
        opts.format = WorldspaceFormat::Tes5SkyrimSe;
        opts.gridSize = 3;
        opts.biome = ProceduralBiome::TemperateValley;
        opts.seed = 4242;
        opts.baseGroundHeight = 200.0f;
        opts.waterHeight = 0.0f;
        opts.erosionIterations = 6;
        opts.generateRoad = true;
        opts.scatterFoliage = false;
        opts.bakeNavMesh = true;

        ProceduralLandscapeResult res;
        QVERIFY2(ProceduralLandscapeGenerator::generate(data, opts, nullptr, &res), qPrintable(res.error));
        QVERIFY2(doc.save(tes5Path), qPrintable(doc.lastSaveError()));
    }

    const EngineRunResult tes5Headless = runEngine({
        QStringLiteral("--headless-load"), tes5Path,
        QStringLiteral("--cell"), QStringLiteral("M42_EngineTES5_Cell_0_0")
    });
    QVERIFY2(tes5Headless.exitCode == 0, qPrintable(tes5Headless.output));
    QVERIFY2(tes5Headless.output.contains(QStringLiteral("terrain_cells=9")), qPrintable(tes5Headless.output));
    QVERIFY2(tes5Headless.output.contains(QStringLiteral("grounded=1")), qPrintable(tes5Headless.output));
    QVERIFY2(tes5Headless.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(tes5Headless.output));
    QVERIFY2(tes5Headless.output.contains(QStringLiteral("leaked=0")), qPrintable(tes5Headless.output));

    // Also render a real 1280x720 screenshot to prove GPU upload & shading work on procedural VCLR/VHGT!
    const QString shotPath = tempDir.filePath(QStringLiteral("m42_proc_tes5.ppm"));
    const EngineRunResult tes5Shot = runEngine({
        QStringLiteral("--game"), tes5Path,
        QStringLiteral("--cell"), QStringLiteral("M42_EngineTES5_Cell_0_0"),
        QStringLiteral("--screenshot"), shotPath
    });
    QVERIFY2(tes5Shot.exitCode == 0, qPrintable(tes5Shot.output));
    QVERIFY2(QFileInfo::exists(shotPath) && QFileInfo(shotPath).size() > 100000,
             "Expected valid PPM screenshot from procedural TES5 worldspace");

    // 2) TES3 procedural 2x2 worldspace -> save -> engine --headless-load.
    const QString tes3Path = tempDir.filePath(QStringLiteral("m42_proc_tes3.esp"));
    {
        NewPluginOptions pluginOpts;
        pluginOpts.game = GameFormat::Game::Morrowind;
        pluginOpts.author = QStringLiteral("OpenCK_M42_Test");
        Document doc(QStringList(), tes3Path, true, pluginOpts, paths);
        Data& data = doc.getData();

        ProceduralLandscapeOptions opts;
        opts.worldspaceEditorId = QStringLiteral("M42_EngineTES3");
        opts.displayName = QStringLiteral("M42 Engine TES3");
        opts.format = WorldspaceFormat::Tes3Morrowind;
        opts.gridSize = 2;
        opts.biome = ProceduralBiome::CoastalIsland;
        opts.seed = 31415;
        opts.baseGroundHeight = 200.0f;
        opts.waterHeight = 0.0f;
        opts.erosionIterations = 4;
        opts.generateRoad = true;
        opts.scatterFoliage = false;
        opts.bakeNavMesh = true;

        ProceduralLandscapeResult res;
        QVERIFY2(ProceduralLandscapeGenerator::generate(data, opts, nullptr, &res), qPrintable(res.error));
        QVERIFY2(doc.save(tes3Path), qPrintable(doc.lastSaveError()));
    }

    const EngineRunResult tes3Headless = runEngine({
        QStringLiteral("--headless-load"), tes3Path,
        QStringLiteral("--cell"), QStringLiteral("M42_EngineTES3_Cell_0_0")
    });
    QVERIFY2(tes3Headless.exitCode == 0, qPrintable(tes3Headless.output));
    QVERIFY2(tes3Headless.output.contains(QStringLiteral("grounded=1")), qPrintable(tes3Headless.output));
    QVERIFY2(tes3Headless.output.contains(QStringLiteral("fatal_errors=0")), qPrintable(tes3Headless.output));
    QVERIFY2(tes3Headless.output.contains(QStringLiteral("leaked=0")), qPrintable(tes3Headless.output));

    std::printf("M42 engine verification: TES5(terrain_cells=9, grounded=1, screenshot=ok) + TES3(grounded=1, leaked=0) PASS\n");
    std::fflush(stdout);
}

QTEST_MAIN(TestProceduralLandscape)
#include "test_procedurallandscape.moc"
