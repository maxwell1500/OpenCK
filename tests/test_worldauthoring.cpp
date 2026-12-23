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
#include <limits>

#include "src/model/doc/document.hpp"
#include "src/model/tools/worldauthoring.hpp"
#include "src/model/tools/worldspacebuilder.hpp"
#include "src/model/tools/terrainedit.hpp"
#include "src/model/tools/navmeshgenerator.hpp"
#include "src/model/tools/undostack.hpp"
#include "src/model/world/data.hpp"
#include "src/model/world/idcollection.hpp"
#include "src/model/world/record.hpp"

#include "libs/files/esm/cellrecord.hpp"
#include "libs/files/esm/doorrecord.hpp"
#include "libs/files/esm/florrecord.hpp"
#include "libs/files/esm/landrecord.hpp"
#include "libs/files/esm/ltexrecord.hpp"
#include "libs/files/esm/refrecord.hpp"
#include "libs/files/esm/statrecord.hpp"
#include "libs/files/esm/tes3record.hpp"
#include "libs/files/esm/treerecord.hpp"
#include "libs/files/esm/worldspacerecord.hpp"
#include "logger.hpp"

namespace {

bool Near(float a, float b, float eps = 1.0e-3f)
{
    return std::fabs(a - b) <= eps;
}

quint32 ReadU32(const QByteArray& bytes, int off)
{
    return quint32(quint8(bytes[off])) | (quint32(quint8(bytes[off + 1])) << 8) |
           (quint32(quint8(bytes[off + 2])) << 16) | (quint32(quint8(bytes[off + 3])) << 24);
}

float ReadF32(const QByteArray& bytes, int off)
{
    const quint32 bits = ReadU32(bytes, off);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void WriteU32(QByteArray& bytes, int off, quint32 value)
{
    bytes[off] = static_cast<char>(value & 0xffu);
    bytes[off + 1] = static_cast<char>((value >> 8) & 0xffu);
    bytes[off + 2] = static_cast<char>((value >> 16) & 0xffu);
    bytes[off + 3] = static_cast<char>((value >> 24) & 0xffu);
}

void WriteF32(QByteArray& bytes, int off, float value)
{
    quint32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    WriteU32(bytes, off, bits);
}

QByteArray ZBytes(const QString& text)
{
    QByteArray bytes = text.toUtf8();
    bytes.append('\0');
    return bytes;
}

QString ZString(const QByteArray& bytes)
{
    QByteArray trimmed = bytes;
    while (trimmed.endsWith('\0'))
        trimmed.chop(1);
    return QString::fromUtf8(trimmed);
}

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

bool sampleTerrainHeight(Data& data, float worldX, float worldY, float& outHeight)
{
    const int gx = static_cast<int>(std::floor(worldX / 4096.0f));
    const int gy = static_cast<int>(std::floor(worldY / 4096.0f));
    LandRecord* land = findLand(data, gx, gy);
    if (!land)
        return false;
    const float relX = (worldX - gx * 4096.0f) / 4096.0f;
    const float relY = (worldY - gy * 4096.0f) / 4096.0f;
    outHeight = land->sampleHeight(relX, relY);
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

float SampleLocalGridForTest(const QVector<float>& heights, int gridSize, float fx, float fy)
{
    fx = std::clamp(fx, 0.0f, static_cast<float>(gridSize - 1));
    fy = std::clamp(fy, 0.0f, static_cast<float>(gridSize - 1));
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const int x1 = (std::min)(x0 + 1, gridSize - 1);
    const int y1 = (std::min)(y0 + 1, gridSize - 1);
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const float top = heights[y0 * gridSize + x0] + (heights[y0 * gridSize + x1] - heights[y0 * gridSize + x0]) * tx;
    const float bottom = heights[y1 * gridSize + x0] + (heights[y1 * gridSize + x1] - heights[y1 * gridSize + x0]) * tx;
    return top + (bottom - top) * ty;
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
                byGrid.insert((quint64(quint32(gx)) << 32) | quint32(gy), land);
                break;
            }
        }
    }
    for (const auto& g : grids) {
        QVector<float> center;
        if (!decodeTes3LandHeights(byGrid.value((quint64(quint32(g.first)) << 32) | quint32(g.second)), center))
            continue;
        if (grids.contains({ g.first + 1, g.second })) {
            QVector<float> right;
            if (!decodeTes3LandHeights(byGrid.value((quint64(quint32(g.first + 1)) << 32) | quint32(g.second)), right))
                return false;
            for (int y = 0; y < 65; ++y) {
                if (center[y * 65 + 64] != right[y * 65]) {
                    if (error)
                        *error = QStringLiteral("TES3 horizontal seam mismatch row %1").arg(y);
                    return false;
                }
            }
        }
        if (grids.contains({ g.first, g.second + 1 })) {
            QVector<float> below;
            if (!decodeTes3LandHeights(byGrid.value((quint64(quint32(g.first)) << 32) | quint32(g.second + 1)), below))
                return false;
            for (int x = 0; x < 65; ++x) {
                if (center[64 * 65 + x] != below[x]) {
                    if (error)
                        *error = QStringLiteral("TES3 vertical seam mismatch col %1").arg(x);
                    return false;
                }
            }
        }
    }
    return true;
}

bool verifyGridSeamsExact(Data& data, const QVector<QPair<int, int>>& grids, QString* error)
{
    for (const auto& g : grids) {
        const QVector<float> center = landHeights(data, g.first, g.second);
        if (center.isEmpty())
            continue;
        if (grids.contains({ g.first + 1, g.second })) {
            const QVector<float> right = landHeights(data, g.first + 1, g.second);
            for (int y = 0; y < 33; ++y) {
                if (center[y * 33 + 32] != right[y * 33 + 0]) {
                    if (error) {
                        *error = QStringLiteral("horizontal seam mismatch between (%1,%2) and (%3,%2) row %4")
                                     .arg(g.first).arg(g.second).arg(g.first + 1).arg(y);
                    }
                    return false;
                }
            }
        }
        if (grids.contains({ g.first, g.second + 1 })) {
            const QVector<float> below = landHeights(data, g.first, g.second + 1);
            for (int x = 0; x < 33; ++x) {
                if (center[32 * 33 + x] != below[0 * 33 + x]) {
                    if (error) {
                        *error = QStringLiteral("vertical seam mismatch between (%1,%2) and (%1,%3) col %4")
                                     .arg(g.first).arg(g.second).arg(g.second + 1).arg(x);
                    }
                    return false;
                }
            }
        }
    }
    return true;
}

QVector<LandRecord> captureLands(Data& data, const QVector<QPair<int, int>>& grids)
{
    QVector<LandRecord> out;
    for (const auto& g : grids) {
        LandRecord* land = findLand(data, g.first, g.second);
        out.append(land ? *land : LandRecord());
    }
    return out;
}

const RawSubRecord* findRaw(const RefrRecord& ref, NAME name)
{
    for (const RawSubRecord& raw : ref.rawSubRecords)
        if (raw.name == name)
            return &raw;
    return nullptr;
}

struct TestTes3Entry
{
    NAME name = 0;
    QByteArray data;
    bool recordName = false;
};

QVector<TestTes3Entry> scanTes3(const Tes3Record& record)
{
    QVector<TestTes3Entry> out;
    int rawIndex = 0;
    for (int o = 0; o < record.loadOrder.size(); ++o) {
        if (o == record.nameIndex) {
            out.append({ NAME('NAME'), record.nameRaw, true });
            continue;
        }
        if (rawIndex >= record.rawSubRecords.size())
            break;
        out.append({ record.loadOrder[o], record.rawSubRecords[rawIndex++].data, false });
    }
    return out;
}

quint32 FindTes3RefNum(const QByteArray& data)
{
    return data.size() >= 4 ? ReadU32(data, 0) : 0;
}

void AppendTes3Ref(Tes3Record& cell, quint32 refNum, const QString& baseId, float x, float y, float z,
                   float yaw)
{
    QByteArray frmr(4, '\0');
    WriteU32(frmr, 0, refNum);
    cell.rawSubRecords.append(RawSubRecord{ NAME('FRMR'), frmr });
    cell.loadOrder.append(NAME('FRMR'));
    cell.rawSubRecords.append(RawSubRecord{ NAME('NAME'), ZBytes(baseId) });
    cell.loadOrder.append(NAME('NAME'));
    QByteArray data(24, '\0');
    WriteF32(data, 0, x);
    WriteF32(data, 4, y);
    WriteF32(data, 8, z);
    WriteF32(data, 12, 0.0f);
    WriteF32(data, 16, 0.0f);
    WriteF32(data, 20, yaw);
    cell.rawSubRecords.append(RawSubRecord{ NAME('DATA'), data });
    cell.loadOrder.append(NAME('DATA'));
}

bool findRawInEntries(const QVector<TestTes3Entry>& entries, int& frmrStart, int& frmrEnd, NAME name,
                      QByteArray& out)
{
    QVector<int> starts;
    for (int i = 0; i < entries.size(); ++i)
        if (!entries[i].recordName && entries[i].name == NAME('FRMR'))
            starts.append(i);
    if (frmrStart < 0 || frmrStart >= starts.size())
        return false;
    const int begin = starts[frmrStart];
    const int end = frmrStart + 1 < starts.size() ? starts[frmrStart + 1] : entries.size();
    for (int i = begin + 1; i < end; ++i) {
        if (entries[i].name == name) {
            out = entries[i].data;
            frmrEnd = end;
            return true;
        }
    }
    frmrEnd = end;
    return false;
}

struct PathTarget
{
    float distance = 0.0f;
    float height = 0.0f;
};

PathTarget projectToPath(const QVector<QPointF>& points, const QVector<float>& heights, double x, double y)
{
    PathTarget out;
    double bestDist2 = 1.0e300;
    float bestHeight = heights.value(0, 0.0f);
    for (int i = 0; i + 1 < points.size(); ++i) {
        const double ax = points[i].x();
        const double ay = points[i].y();
        const double dx = points[i + 1].x() - ax;
        const double dy = points[i + 1].y() - ay;
        const double len2 = dx * dx + dy * dy;
        double t = 0.0;
        if (len2 > 1.0e-12)
            t = std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.0, 1.0);
        const double cx = ax + dx * t;
        const double cy = ay + dy * t;
        const double ex = x - cx;
        const double ey = y - cy;
        const double dist2 = ex * ex + ey * ey;
        if (dist2 < bestDist2) {
            bestDist2 = dist2;
            bestHeight = heights[i] + (heights[i + 1] - heights[i]) * static_cast<float>(t);
        }
    }
    out.distance = static_cast<float>(std::sqrt(bestDist2));
    out.height = bestHeight;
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

} // namespace

class TestWorldAuthoring : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testDoorLinkerTes5AndTes3();
    void testFoliageScatter();
    void testRoadPainter();
    void testTes3ScatterAndRoad();
    void testNavMeshFromLandGrid();
};

void TestWorldAuthoring::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Warning);
}

void TestWorldAuthoring::testDoorLinkerTes5AndTes3()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    const QString savePath = tempPluginPath(QStringLiteral("test_m26_tes5.esp"));
    QFile::remove(savePath);

    QString exteriorCellEditorId;
    quint32 extDoorFormId = 0;
    quint32 intDoorFormId = 0;
    {
        NewPluginOptions pluginOptions;
        pluginOptions.game = GameFormat::Game::Skyrim;
        pluginOptions.author = QStringLiteral("OpenCK_M26_Test");
        Document document(QStringList(), tempDir.filePath(QStringLiteral("door_test.esp")), true, pluginOptions, paths);
        Data& data = document.getData();

        NewWorldspaceOptions worldOptions;
        worldOptions.editorId = QStringLiteral("M26_Door_World");
        worldOptions.displayName = QStringLiteral("M26 Door World");
        worldOptions.format = WorldspaceFormat::Tes5SkyrimSe;
        worldOptions.gridSize = 2;
        worldOptions.baseGroundHeight = 128.0f;
        worldOptions.profile = StarterHeightProfile::GentleHills;
        NewWorldspaceResult worldResult;
        QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
                 qPrintable(worldResult.error));
        QCOMPARE(worldResult.cellGrids.size(), 4);

        auto makeDoorBase = [&data](const QString& id) -> quint32 {
            DoorRecord door;
            door.blank();
            door.editorId = id;
            door.formId = data.createNewRecord(CkId::Type_Door_, id);
            door.hasEdid = true;
            data.getDoorCollection().add(door);
            return door.formId;
        };
        const quint32 baseA = makeDoorBase(QStringLiteral("M26_DoorBase_A"));
        const quint32 baseB = makeDoorBase(QStringLiteral("M26_DoorBase_B"));

        quint32 extCellId = 0;
        for (quint32 cellId : worldResult.cellFormIds) {
            const CellRecord* cell = data.cellByFormId(cellId);
            if (cell && cell->flags == 0) {
                extCellId = cellId;
                exteriorCellEditorId = cell->editorId;
                break;
            }
        }
        QVERIFY(extCellId != 0);

        CellRecord interior;
        interior.blank();
        interior.editorId = QStringLiteral("M26_Interior_Cell");
        interior.formId = data.createNewRecord(CkId::Type_Cel_, interior.editorId);
        interior.cellName = QStringLiteral("M26 Interior Cell");
        interior.hasFull = true;
        interior.hasData = true;
        interior.flags = 1; // interior
        QVERIFY(data.addCell(interior));
        const quint32 intCellId = interior.formId;

        RefrRecord extDoor;
        extDoor.blank();
        extDoor.formId = data.createNewRecord(CkId::Type_Refr_, QString());
        extDoor.editorId = QStringLiteral("M26_ExteriorDoorRef");
        extDoor.baseId = baseA;
        extDoor.posX = 1200.0f;
        extDoor.posY = -400.0f;
        extDoor.posZ = 256.0f;
        extDoor.rotZ = 0.5f;
        QVERIFY(data.addRef(extDoor));
        data.setRefrParentCell(extDoor.formId, extCellId);

        RefrRecord intDoor;
        intDoor.blank();
        intDoor.formId = data.createNewRecord(CkId::Type_Refr_, QString());
        intDoor.editorId = QStringLiteral("M26_InteriorDoorRef");
        intDoor.baseId = baseB;
        intDoor.posX = 100.0f;
        intDoor.posY = 200.0f;
        intDoor.posZ = 16.0f;
        intDoor.rotZ = 0.7f;
        QVERIFY(data.addRef(intDoor));
        data.setRefrParentCell(intDoor.formId, intCellId);

        extDoorFormId = extDoor.formId;
        intDoorFormId = intDoor.formId;
        UndoStack stack;
        DoorLinkOptions options;
        options.arrivalOffset = 128.0f;
        options.bidirectional = true;
        DoorLinkResult link;
        QVERIFY2(linkDoorsBidirectional(data, { extCellId, extDoor.formId, {}, -1 },
                                        { intCellId, intDoor.formId, {}, -1 }, options, &stack, &link),
                 qPrintable(link.error));
        QVERIFY(link.ok);
        QCOMPARE(link.aToB.targetRefFormId, intDoor.formId);
        QCOMPARE(link.bToA.targetRefFormId, extDoor.formId);
        QVERIFY(Near(link.aToB.posX, 100.0f + std::sin(0.7f) * 128.0f));
        QVERIFY(Near(link.aToB.posY, 200.0f + std::cos(0.7f) * 128.0f));
        QVERIFY(Near(link.aToB.posZ, 16.0f));
        QVERIFY(Near(link.aToB.rotZ, 0.7f));
        QVERIFY(Near(link.bToA.posX, 1200.0f + std::sin(0.5f) * 128.0f));
        QVERIFY(Near(link.bToA.posY, -400.0f + std::cos(0.5f) * 128.0f));

        auto verifyXtel = [&](const RefrRecord& ref, quint32 target, float px, float py, float pz, float rz) {
            const RawSubRecord* raw = findRaw(ref, NAME('XTEL'));
            QVERIFY(raw != nullptr);
            QCOMPARE(raw->data.size(), 32);
            QCOMPARE(ReadU32(raw->data, 0), target);
            QVERIFY(Near(ReadF32(raw->data, 4), px));
            QVERIFY(Near(ReadF32(raw->data, 8), py));
            QVERIFY(Near(ReadF32(raw->data, 12), pz));
            QVERIFY(Near(ReadF32(raw->data, 24), rz));
            QCOMPARE(ReadU32(raw->data, 28), 0u);
        };
        verifyXtel(data.getRefrCollection()
                       .getRecord(data.getRefrCollection().searchId(extDoor.editorId))
                       .get(),
                   intDoor.formId, link.aToB.posX, link.aToB.posY, link.aToB.posZ, link.aToB.rotZ);
        verifyXtel(data.getRefrCollection()
                       .getRecord(data.getRefrCollection().searchId(intDoor.editorId))
                       .get(),
                   extDoor.formId, link.bToA.posX, link.bToA.posY, link.bToA.posZ, link.bToA.rotZ);
        QCOMPARE(stack.undoCount(), 1);

        // Undo removes both XTEL subrecords, redo restores bi-directional links.
        stack.undo();
        QVERIFY(findRaw(data.getRefrCollection().getRecord(data.getRefrCollection().searchId(extDoor.editorId)).get(),
                        NAME('XTEL')) == nullptr);
        QVERIFY(findRaw(data.getRefrCollection().getRecord(data.getRefrCollection().searchId(intDoor.editorId)).get(),
                        NAME('XTEL')) == nullptr);
        stack.redo();
        QVERIFY(findRaw(data.getRefrCollection().getRecord(data.getRefrCollection().searchId(extDoor.editorId)).get(),
                        NAME('XTEL')) != nullptr);
        QVERIFY(findRaw(data.getRefrCollection().getRecord(data.getRefrCollection().searchId(intDoor.editorId)).get(),
                        NAME('XTEL')) != nullptr);

        // One-way mode writes only the source door.
        stack.undo();
        options.bidirectional = false;
        QVERIFY2(linkDoorsBidirectional(data, { extCellId, extDoor.formId, {}, -1 },
                                        { intCellId, intDoor.formId, {}, -1 }, options, &stack, &link),
                 qPrintable(link.error));
        QVERIFY(findRaw(data.getRefrCollection().getRecord(data.getRefrCollection().searchId(extDoor.editorId)).get(),
                        NAME('XTEL')) != nullptr);
        QVERIFY(findRaw(data.getRefrCollection().getRecord(data.getRefrCollection().searchId(intDoor.editorId)).get(),
                        NAME('XTEL')) == nullptr);
        stack.undo();

        options.bidirectional = true;
        QVERIFY2(linkDoorsBidirectional(data, { extCellId, extDoor.formId, {}, -1 },
                                        { intCellId, intDoor.formId, {}, -1 }, options, &stack, &link),
                 qPrintable(link.error));
        QVERIFY(link.ok);
        QVERIFY(Near(link.aToB.posX, 100.0f + std::sin(0.7f) * 128.0f));
        QCOMPARE(stack.undoCount(), 1);

        document.save(savePath);
        QVERIFY(QFileInfo::exists(savePath));
        QFile file(savePath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith("TES4"));
        QVERIFY(bytes.contains("XTEL"));
        QVERIFY(bytes.contains("M26_Interior_Cell"));
    }

    const EngineResult engine = runEngine({ QStringLiteral("--headless-load"), savePath,
                                            QStringLiteral("--cell"), exteriorCellEditorId,
                                            QStringLiteral("--play-in-editor") });
    if (engine.exitCode != 0 || !engine.output.contains("fatal_errors=0") ||
        !engine.output.contains("leaked=0")) {
        qWarning().noquote() << "openck_engine M26 door output:\n" << engine.output;
    }
    QCOMPARE(engine.exitCode, 0);
    QVERIFY(engine.output.contains("fatal_errors=0 leaked=0"));
    QVERIFY(engine.output.contains("zero fatal errors, 0 leaked bodies"));
    QFile::remove(savePath);

    // TES3/Morrowind equivalent: DODT (24-byte pos+rot) + DNAM (destination cell).
    {
        const QString tes3Path = tempDir.filePath(QStringLiteral("door_tes3.esp"));
        NewPluginOptions mwOptions;
        mwOptions.game = GameFormat::Game::Morrowind;
        mwOptions.author = QStringLiteral("OpenCK_M26_Test");
        Document mwDocument(QStringList(), tes3Path, true, mwOptions, paths);
        Data& data = mwDocument.getData();

        NewWorldspaceOptions worldOptions;
        worldOptions.editorId = QStringLiteral("M26_TES3_Door");
        worldOptions.displayName = QStringLiteral("M26 TES3 Door");
        worldOptions.format = WorldspaceFormat::Tes3Morrowind;
        worldOptions.gridSize = 1;
        worldOptions.baseGroundHeight = 64.0f;
        worldOptions.profile = StarterHeightProfile::Flat;
        NewWorldspaceResult worldResult;
        QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
                 qPrintable(worldResult.error));
        QCOMPARE(worldResult.cellFormIds.size(), 1);
        const quint32 extCellId = worldResult.cellFormIds.first();

        IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
        IdCollection<Tes3Record>* doors = data.tes3CollectionFor(NAME('DOOR'));
        QVERIFY(cells != nullptr && doors != nullptr);

        Tes3Record doorBase;
        doorBase.blank();
        doorBase.code = NAME('DOOR');
        doorBase.formId = data.nextTes3FormId();
        doorBase.editorId = QStringLiteral("M26_TES3_DoorBase");
        doorBase.nameIndex = 0;
        doorBase.nameRaw = ZBytes(doorBase.editorId);
        doorBase.loadOrder = { NAME('NAME') };
        doors->add(doorBase);

        int extCellIndex = -1;
        for (int i = 0; i < cells->size(); ++i) {
            if (cells->getFormId(i) == extCellId) {
                extCellIndex = i;
                break;
            }
        }
        QVERIFY(extCellIndex >= 0);
        Tes3Record& extCell = cells->getRecord(extCellIndex).get();
        const QString extCellEditorId = extCell.editorId;
        AppendTes3Ref(extCell, 1, QStringLiteral("M26_TES3_DoorBase"), 300.0f, 200.0f, 96.0f, 1.2f);

        Tes3Record interior;
        interior.blank();
        interior.code = NAME('CELL');
        interior.formId = data.nextTes3FormId();
        interior.editorId = QStringLiteral("M26_TES3_Interior");
        interior.nameIndex = 0;
        interior.nameRaw = ZBytes(interior.editorId);
        interior.loadOrder = { NAME('NAME'), NAME('DATA') };
        QByteArray interiorData(12, '\0');
        WriteU32(interiorData, 0, 1); // interior flag
        interior.rawSubRecords.append(RawSubRecord{ NAME('DATA'), interiorData });
        AppendTes3Ref(interior, 1, QStringLiteral("M26_TES3_DoorBase"), -120.0f, 64.0f, 32.0f, 0.2f);
        cells->add(interior);
        const quint32 intCellId = interior.formId;

        QVERIFY(data.tes3CellRefs(extCellId).size() == 1);
        QVERIFY(data.tes3CellRefs(intCellId).size() == 1);

        UndoStack stack;
        DoorLinkOptions options;
        options.arrivalOffset = 64.0f;
        options.bidirectional = true;
        DoorLinkResult link;
        QVERIFY2(linkDoorsBidirectional(data, { extCellId, 0, {}, 0 },
                                        { intCellId, 0, {}, 0 }, options, &stack, &link),
                 qPrintable(link.error));
        QVERIFY(link.ok);
        QCOMPARE(link.aToB.targetCellEditorId, interior.editorId);
        QCOMPARE(link.bToA.targetCellEditorId, extCellEditorId);
        QVERIFY(Near(link.aToB.posX, -120.0f + std::sin(0.2f) * 64.0f));
        QVERIFY(Near(link.aToB.posY, 64.0f + std::cos(0.2f) * 64.0f));

        auto verifyTes3Link = [&](quint32 cellFormId, int refIndex, const QString& expectedCell,
                                  float px, float py, float pz, float rz) {
            int cellIndex = -1;
            for (int i = 0; i < cells->size(); ++i)
                if (cells->getFormId(i) == cellFormId)
                    cellIndex = i;
            QVERIFY(cellIndex >= 0);
            const QVector<TestTes3Entry> entries = scanTes3(cells->getRecord(cellIndex).get());
            QVector<int> starts;
            for (int i = 0; i < entries.size(); ++i)
                if (!entries[i].recordName && entries[i].name == NAME('FRMR'))
                    starts.append(i);
            QVERIFY(refIndex < starts.size());
            const int begin = starts[refIndex];
            const int end = refIndex + 1 < starts.size() ? starts[refIndex + 1] : entries.size();
            QByteArray dodt;
            QByteArray dnam;
            for (int i = begin + 1; i < end; ++i) {
                if (entries[i].name == NAME('DODT'))
                    dodt = entries[i].data;
                else if (entries[i].name == NAME('DNAM'))
                    dnam = entries[i].data;
            }
            QCOMPARE(dodt.size(), 24);
            QVERIFY(Near(ReadF32(dodt, 0), px));
            QVERIFY(Near(ReadF32(dodt, 4), py));
            QVERIFY(Near(ReadF32(dodt, 8), pz));
            QVERIFY(Near(ReadF32(dodt, 20), rz));
            QCOMPARE(ZString(dnam), expectedCell);
        };
        verifyTes3Link(extCellId, 0, interior.editorId, link.aToB.posX, link.aToB.posY, link.aToB.posZ,
                       link.aToB.rotZ);
        verifyTes3Link(intCellId, 0, extCellEditorId, link.bToA.posX, link.bToA.posY, link.bToA.posZ,
                       link.bToA.rotZ);
        QCOMPARE(stack.undoCount(), 1);
        stack.undo();
        {
            const QVector<TestTes3Entry> entries = scanTes3(cells->getRecord(extCellIndex).get());
            for (const TestTes3Entry& entry : entries)
                QVERIFY(entry.name != NAME('DODT') && entry.name != NAME('DNAM'));
        }
        stack.redo();
        verifyTes3Link(extCellId, 0, interior.editorId, link.aToB.posX, link.aToB.posY, link.aToB.posZ,
                       link.aToB.rotZ);
        mwDocument.save(tes3Path);
        QFile tes3File(tes3Path);
        QVERIFY(tes3File.open(QIODevice::ReadOnly));
        const QByteArray tes3Bytes = tes3File.readAll();
        QVERIFY(tes3Bytes.startsWith("TES3"));
        QVERIFY(tes3Bytes.contains("DODT"));
        QVERIFY(tes3Bytes.contains("DNAM"));
    }

    std::printf("M26 door link: TES5 XTEL bi-directional + engine load clean; TES3 DODT/DNAM exact + undo\n");
    std::fflush(stdout);
}

void TestWorldAuthoring::testFoliageScatter()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M26_Test");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("scatter.esp")), true, pluginOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M26_Scatter_World");
    worldOptions.displayName = QStringLiteral("M26 Scatter World");
    worldOptions.format = WorldspaceFormat::Tes5SkyrimSe;
    worldOptions.gridSize = 2;
    worldOptions.baseGroundHeight = 192.0f;
    worldOptions.profile = StarterHeightProfile::GentleHills;
    NewWorldspaceResult worldResult;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
             qPrintable(worldResult.error));
    const QVector<QPair<int, int>> grids = worldResult.cellGrids;
    QCOMPARE(grids.size(), 4);

    TreeRecord tree;
    tree.blank();
    tree.initComponents();
    tree.editorId = QStringLiteral("M26_ScatterTree");
    tree.formId = data.createNewRecord(CkId::Type_Tree_, tree.editorId);
    tree.modelPath = QStringLiteral("test\\scatter_tree.nif");
    QVERIFY(data.addTree(tree));

    StatRecord rock;
    rock.blank();
    rock.editorId = QStringLiteral("M26_ScatterRock");
    rock.formId = data.createNewRecord(CkId::Type_Stat_, rock.editorId);
    rock.modelPath = QStringLiteral("test\\scatter_rock.nif");
    QVERIFY(data.addStat(rock));

    FlorRecord flower;
    flower.blank();
    flower.editorId = QStringLiteral("M26_ScatterFlower");
    flower.formId = data.createNewRecord(CkId::Type_Flor_, flower.editorId);
    flower.modelPath = QStringLiteral("test\\scatter_flower.nif");
    data.getFlorCollection().add(flower);

    const quint32 treeId = tree.formId;
    const quint32 rockId = rock.formId;
    const quint32 flowerId = flower.formId;
    QVector<BaseObjectRef> props;
    props.append(BaseObjectRef{ 0, QStringLiteral("M26_ScatterTree") });
    props.append(BaseObjectRef{ rockId, {} });
    props.append(BaseObjectRef{ 0, QStringLiteral("M26_ScatterFlower") });

    ScatterPropsOptions options;
    options.count = 24;
    options.seed = 0xC0FFEE1234ull;
    options.radius = 1200.0f;
    options.minSpacing = 96.0f;
    options.minScale = 0.75f;
    options.maxScale = 1.35f;
    UndoStack stack;
    ScatterPropsResult result;
    QVERIFY2(scatterProps(data, worldOptions.editorId, 0.0f, 0.0f, props, options, &stack, &result),
             qPrintable(result.error));
    QVERIFY(result.ok);
    QCOMPARE(result.placedCount, options.count);
    QCOMPARE(result.refFormIds.size(), options.count);
    QCOMPARE(result.positions.size(), options.count);
    QCOMPARE(result.heights.size(), options.count);
    QCOMPARE(data.getRefrCollection().size(), options.count);
    QCOMPARE(stack.undoCount(), 1);

    for (int i = 0; i < result.placedCount; ++i) {
        RefrRecord* ref = nullptr;
        for (int r = 0; r < data.getRefrCollection().size(); ++r)
            if (data.getRefrCollection().getRecord(r).get().formId == result.refFormIds[i])
                ref = &data.getRefrCollection().getRecord(r).get();
        QVERIFY2(ref != nullptr, "scattered REFR missing");
        QVERIFY(ref->baseId == treeId || ref->baseId == rockId || ref->baseId == flowerId);
        QVERIFY(Near(ref->posX, static_cast<float>(result.positions[i].x()), 1.0e-4f));
        QVERIFY(Near(ref->posY, static_cast<float>(result.positions[i].y()), 1.0e-4f));
        QVERIFY(ref->rotZ >= 0.0f && ref->rotZ < 2.0f * 3.14159265358979323846f);
        QVERIFY(ref->scale >= options.minScale - 1.0e-6f && ref->scale <= options.maxScale + 1.0e-6f);

        float expectedHeight = 0.0f;
        QVERIFY(sampleTerrainHeight(data, ref->posX, ref->posY, expectedHeight));
        QVERIFY2(Near(ref->posZ, expectedHeight, 1.0e-3f),
                 qPrintable(QStringLiteral("ref %1 Z %2 != terrain %3")
                                .arg(i).arg(ref->posZ).arg(expectedHeight)));
        QVERIFY(Near(ref->posZ, result.heights[i], 1.0e-3f));

        const quint32 owner = data.parentCellOfRefr(ref->formId);
        const CellRecord* cell = data.cellByFormId(owner);
        QVERIFY(cell != nullptr);
        QCOMPARE(static_cast<int>(static_cast<qint32>(cell->cellX)),
                 static_cast<int>(std::floor(ref->posX / 4096.0f)));
        QCOMPARE(static_cast<int>(static_cast<qint32>(cell->cellY)),
                 static_cast<int>(std::floor(ref->posY / 4096.0f)));
    }
    for (int i = 0; i < result.positions.size(); ++i) {
        for (int j = i + 1; j < result.positions.size(); ++j) {
            const float dx = static_cast<float>(result.positions[i].x() - result.positions[j].x());
            const float dy = static_cast<float>(result.positions[i].y() - result.positions[j].y());
            const float dist = std::sqrt(dx * dx + dy * dy);
            QVERIFY2(dist + 1.0e-3f >= options.minSpacing,
                     qPrintable(QStringLiteral("spacing violated: %1 < %2").arg(dist).arg(options.minSpacing)));
        }
    }
    const QVector<quint32> spawned = result.refFormIds;

    // A single command removes every scattered reference and its cell parent.
    stack.undo();
    QCOMPARE(data.getRefrCollection().size(), 0);
    for (quint32 formId : spawned) {
        QCOMPARE(data.parentCellOfRefr(formId), 0u);
        for (const auto& grid : grids) {
            const CellRecord* cell = nullptr;
            for (int c = 0; c < data.getCellCollection().size(); ++c) {
                const CellRecord& rec = data.getCellCollection().getRecord(c).get();
                if (static_cast<int>(static_cast<qint32>(rec.cellX)) == grid.first &&
                    static_cast<int>(static_cast<qint32>(rec.cellY)) == grid.second) {
                    cell = &rec;
                    break;
                }
            }
            if (cell) {
                for (const auto& child : data.childrenOfCell(cell->formId))
                    QVERIFY(child.formId != formId);
            }
        }
    }
    stack.redo();
    QCOMPARE(data.getRefrCollection().size(), options.count);
    for (quint32 formId : spawned)
        QVERIFY(data.parentCellOfRefr(formId) != 0);

    std::printf("M26 foliage scatter: 24 refs bilinear terrain Z exact, spacing/yaw/scale bounded, undo removed all\n");
    std::fflush(stdout);
}

void TestWorldAuthoring::testRoadPainter()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M26_Test");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("road.esp")), true, pluginOptions, paths);
    Data& data = document.getData();

    LtexRecord groundTex;
    groundTex.blank();
    groundTex.editorId = QStringLiteral("M26_GroundTex");
    groundTex.iconPath = QStringLiteral("textures\\m26\\ground.dds");
    groundTex.formId = data.createNewRecord(CkId::Type_Ltex_, groundTex.editorId);
    QVERIFY(data.addLtex(groundTex));

    LtexRecord roadTex;
    roadTex.blank();
    roadTex.editorId = QStringLiteral("M26_RoadTex");
    roadTex.iconPath = QStringLiteral("textures\\m26\\road.dds");
    roadTex.formId = data.createNewRecord(CkId::Type_Ltex_, roadTex.editorId);
    QVERIFY(data.addLtex(roadTex));
    const quint32 roadFormId = roadTex.formId;

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M26_Road_World");
    worldOptions.displayName = QStringLiteral("M26 Road World");
    worldOptions.format = WorldspaceFormat::Tes5SkyrimSe;
    worldOptions.gridSize = 2;
    worldOptions.baseGroundHeight = 256.0f;
    worldOptions.profile = StarterHeightProfile::GentleHills;
    worldOptions.defaultGroundLtex = QStringLiteral("M26_GroundTex");
    NewWorldspaceResult worldResult;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
             qPrintable(worldResult.error));
    const QVector<QPair<int, int>> grids = worldResult.cellGrids;
    QCOMPARE(grids.size(), 4);

    const QVector<LandRecord> originalLands = captureLands(data, grids);
    const float roadWidth = 220.0f;
    const float falloffWidth = 180.0f;
    const QVector<QPointF> points = {
        QPointF(-1500.0, -1200.0),
        QPointF(-600.0, 600.0),
        QPointF(700.0, 700.0),
        QPointF(1500.0, -700.0),
    };
    QVector<float> controlHeights;
    for (const QPointF& point : points) {
        float h = 0.0f;
        QVERIFY(sampleTerrainHeight(data, static_cast<float>(point.x()), static_cast<float>(point.y()), h));
        controlHeights.append(h);
    }

    UndoStack stack;
    RoadPaintResult result;
    QVERIFY2(paintRoadPath(data, worldOptions.editorId, points, roadWidth, falloffWidth, true,
                           QStringLiteral("M26_RoadTex"), &stack, &result),
             qPrintable(result.error));
    QVERIFY(result.ok);
    QVERIFY(result.editedCellCount >= 2);
    QCOMPARE(result.editedCellCount, result.editedLandFormIds.size());
    QVERIFY(result.paintedTileCount > 0);
    QCOMPARE(stack.undoCount(), 1);

    QString seamError;
    QVERIFY2(verifyGridSeamsExact(data, grids, &seamError), qPrintable(seamError));

    int flattenedSamples = 0;
    int untouchedSamples = 0;
    for (int gi = 0; gi < grids.size(); ++gi) {
        const auto& grid = grids[gi];
        const QVector<float> before = landHeights(data, grid.first, grid.second);
        const QVector<float> after = landHeights(data, grid.first, grid.second);
        const QVector<float> original = [&]() {
            QVector<float> out;
            WorldTerrainEditor::decodeLandHeights(originalLands[gi], out);
            return out;
        }();
        QVERIFY(before.isEmpty() == false);
        QCOMPARE(original.size(), 33 * 33);
        QCOMPARE(after.size(), 33 * 33);
        for (int ly = 0; ly < 33; ++ly) {
            for (int lx = 0; lx < 33; ++lx) {
                const float wx = grid.first * 4096.0f + lx * 128.0f;
                const float wy = grid.second * 4096.0f + ly * 128.0f;
                const PathTarget target = projectToPath(points, controlHeights, wx, wy);
                const int idx = ly * 33 + lx;
                if (target.distance <= roadWidth - 0.5f) {
                    QVERIFY2(std::fabs(after[idx] - target.height) <= 8.01f,
                             qPrintable(QStringLiteral("road center vertex (%1,%2) at %3,%4: %5 vs target %6")
                                            .arg(lx).arg(ly).arg(wx).arg(wy).arg(after[idx]).arg(target.height)));
                    ++flattenedSamples;
                } else if (target.distance > roadWidth + falloffWidth + 2.0f) {
                    QCOMPARE(after[idx], original[idx]);
                    ++untouchedSamples;
                }
            }
        }
    }
    QVERIFY(flattenedSamples > 20);
    QVERIFY(untouchedSamples > 100);

    int roadAtxt = 0;
    int roadVtxtEntries = 0;
    int highOpacityVtxt = 0;
    bool foundRoadTexture = false;
    bool foundBaseTexture = false;
    for (const auto& grid : grids) {
        LandRecord* land = findLand(data, grid.first, grid.second);
        QVERIFY(land != nullptr);
        for (int i = 0; i < land->rawSubRecords.size(); ++i) {
            const RawSubRecord& raw = land->rawSubRecords[i];
            if (raw.name == NAME('BTXT') && raw.data.size() >= 8) {
                if (ReadU32(raw.data, 0) == roadFormId)
                    foundRoadTexture = true;
                if (ReadU32(raw.data, 0) != 0)
                    foundBaseTexture = true;
            }
            if (raw.name == NAME('ATXT') && raw.data.size() >= 8 && ReadU32(raw.data, 0) == roadFormId) {
                foundRoadTexture = true;
                ++roadAtxt;
                QVERIFY(i + 1 < land->rawSubRecords.size());
                const RawSubRecord& vtxt = land->rawSubRecords.at(i + 1);
                QCOMPARE(vtxt.name, NAME('VTXT'));
                QCOMPARE(vtxt.data.size() % 8, 0);
                QVERIFY(vtxt.data.size() > 0);
                for (int off = 0; off < vtxt.data.size(); off += 8) {
                    const quint16 pos = static_cast<quint16>(quint8(vtxt.data[off])) |
                                        (static_cast<quint16>(quint8(vtxt.data[off + 1])) << 8);
                    QVERIFY(pos <= 288);
                    const float opacity = ReadF32(vtxt.data, off + 4);
                    QVERIFY(opacity > 0.0f && opacity <= 1.0001f);
                    ++roadVtxtEntries;
                    if (opacity >= 0.999f)
                        ++highOpacityVtxt;
                }
            }
        }
    }
    QVERIFY(foundRoadTexture);
    QVERIFY(foundBaseTexture);
    QVERIFY(roadAtxt >= 2);
    QVERIFY(roadVtxtEntries > 0);
    QVERIFY(highOpacityVtxt > 0);
    QCOMPARE(result.paintedTileCount, roadVtxtEntries);

    const QVector<LandRecord> paintedLands = captureLands(data, grids);
    stack.undo();
    QVERIFY(captureLands(data, grids) == originalLands);
    QCOMPARE(data.getLandCollection().size(), grids.size());
    stack.redo();
    QVERIFY(captureLands(data, grids) == paintedLands);
    const QString savePath = tempDir.filePath(QStringLiteral("m26_road.esp"));
    document.save(savePath);
    QVERIFY(QFileInfo::exists(savePath));
    const EngineResult engine = runEngine({ QStringLiteral("--headless-load"), savePath,
                                            QStringLiteral("--cell"), QStringLiteral("M26_Road_World_Cell_0_0"),
                                            QStringLiteral("--play-in-editor") });
    if (engine.exitCode != 0 || !engine.output.contains("fatal_errors=0") ||
        !engine.output.contains("leaked=0") || !engine.output.contains("terrain_cells=")) {
        qWarning().noquote() << "openck_engine M26 road output:\n" << engine.output;
    }
    QCOMPARE(engine.exitCode, 0);
    QVERIFY(engine.output.contains("fatal_errors=0 leaked=0"));
    QVERIFY(engine.output.contains("terrain_cells="));
    QVERIFY(!engine.output.contains("terrain_cells=0"));
    stack.undo();
    QVERIFY(captureLands(data, grids) == originalLands);
    QCOMPARE(stack.undoCount(), 0);
    QCOMPARE(stack.redoCount(), 1);

    std::printf("M26 road painter: curved path across 2x2 border flattened+VTXT/ATXT painted, seams exact, undo restored all\n");
    std::fflush(stdout);
}

void TestWorldAuthoring::testTes3ScatterAndRoad()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions mwOptions;
    mwOptions.game = GameFormat::Game::Morrowind;
    mwOptions.author = QStringLiteral("OpenCK_M26_Test");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("tes3_road.esp")), true, mwOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M26_TES3_Road_World");
    worldOptions.displayName = QStringLiteral("M26 TES3 Road World");
    worldOptions.format = WorldspaceFormat::Tes3Morrowind;
    worldOptions.gridSize = 2;
    worldOptions.baseGroundHeight = 192.0f;
    worldOptions.profile = StarterHeightProfile::GentleHills;
    NewWorldspaceResult worldResult;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
             qPrintable(worldResult.error));
    const QVector<QPair<int, int>> grids = worldResult.cellGrids;
    QCOMPARE(grids.size(), 4);

    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
    QVERIFY(lands != nullptr && cells != nullptr);

    // TES3 LTEX record with numeric index 1 (VTEX stores index+1).
    Tes3Record ltex;
    ltex.blank();
    ltex.code = NAME('LTEX');
    ltex.formId = data.nextTes3FormId();
    ltex.editorId = QStringLiteral("M26_TES3_RoadTex");
    ltex.nameIndex = 0;
    ltex.nameRaw = ZBytes(ltex.editorId);
    ltex.loadOrder = { NAME('NAME'), NAME('INTV') };
    QByteArray intv(4, '\0');
    WriteU32(intv, 0, 1);
    ltex.rawSubRecords.append(RawSubRecord{ NAME('INTV'), intv });
    data.tes3CollectionFor(NAME('LTEX'))->add(ltex);

    QVector<Tes3Record> originalLands;
    for (int i = 0; i < lands->size(); ++i)
        originalLands.append(lands->getRecord(i).get());
    QVector<Tes3Record> originalCells;
    for (int i = 0; i < cells->size(); ++i)
        originalCells.append(cells->getRecord(i).get());

    // TES3 scatter samples the 65x65 LAND grid and embeds FRMR groups.
    Tes3Record statBase;
    statBase.blank();
    statBase.code = NAME('STAT');
    statBase.formId = data.nextTes3FormId();
    statBase.editorId = QStringLiteral("M26_TES3_TreeStat");
    statBase.nameIndex = 0;
    statBase.nameRaw = ZBytes(statBase.editorId);
    statBase.loadOrder = { NAME('NAME') };
    data.tes3CollectionFor(NAME('STAT'))->add(statBase);

    ScatterPropsOptions scatterOptions;
    scatterOptions.count = 6;
    scatterOptions.seed = 77;
    scatterOptions.radius = 900.0f;
    scatterOptions.minSpacing = 120.0f;
    scatterOptions.minScale = 0.8f;
    scatterOptions.maxScale = 1.2f;
    UndoStack scatterStack;
    ScatterPropsResult scatterResult;
    QVERIFY2(scatterProps(data, worldOptions.editorId, 0.0f, 0.0f,
                          { BaseObjectRef{ 0, statBase.editorId } }, scatterOptions, &scatterStack,
                          &scatterResult),
             qPrintable(scatterResult.error));
    QCOMPARE(scatterResult.placedCount, 6);
    QCOMPARE(scatterResult.positions.size(), 6);
    QCOMPARE(scatterResult.heights.size(), 6);
    auto sampleTes3Terrain = [&](float wx, float wy, float& outHeight) -> bool {
        const int gx = static_cast<int>(std::floor(wx / 8192.0f));
        const int gy = static_cast<int>(std::floor(wy / 8192.0f));
        for (int i = 0; i < lands->size(); ++i) {
            const Tes3Record& land = lands->getRecord(i).get();
            for (const RawSubRecord& raw : land.rawSubRecords) {
                if (raw.name == NAME('INTV') && raw.data.size() >= 8 &&
                    static_cast<qint32>(ReadU32(raw.data, 0)) == gx &&
                    static_cast<qint32>(ReadU32(raw.data, 4)) == gy) {
                    QVector<float> heights;
                    if (!decodeTes3LandHeights(land, heights))
                        return false;
                    outHeight = SampleLocalGridForTest(heights, 65,
                                                       (wx - gx * 8192.0f) / 128.0f,
                                                       (wy - gy * 8192.0f) / 128.0f);
                    return true;
                }
            }
        }
        return false;
    };
    QVector<QPointF> embeddedPositions;
    QVector<float> embeddedHeights;
    int embeddedRefs = 0;
    for (int i = 0; i < cells->size(); ++i) {
        const QVector<Tes3CellRef> refs = data.tes3CellRefs(cells->getFormId(i));
        for (const Tes3CellRef& ref : refs) {
            QCOMPARE(ref.baseEditorId, statBase.editorId);
            QVERIFY(ref.scale >= scatterOptions.minScale - 1.0e-6f);
            QVERIFY(ref.scale <= scatterOptions.maxScale + 1.0e-6f);
            QVERIFY(ref.rotZ >= 0.0f && ref.rotZ < 6.2831854f);
            float expectedHeight = 0.0f;
            QVERIFY(sampleTes3Terrain(ref.posX, ref.posY, expectedHeight));
            QVERIFY2(Near(ref.posZ, expectedHeight, 1.0e-3f),
                     qPrintable(QStringLiteral("TES3 scatter ref Z %1 != terrain %2")
                                    .arg(ref.posZ).arg(expectedHeight)));
            embeddedPositions.append(QPointF(ref.posX, ref.posY));
            embeddedHeights.append(ref.posZ);
            ++embeddedRefs;
        }
    }
    QCOMPARE(embeddedRefs, 6);
    for (int i = 0; i < scatterResult.positions.size(); ++i) {
        bool matched = false;
        for (int j = 0; j < embeddedPositions.size(); ++j) {
            if (Near(static_cast<float>(scatterResult.positions[i].x()),
                     static_cast<float>(embeddedPositions[j].x()), 1.0e-3f) &&
                Near(static_cast<float>(scatterResult.positions[i].y()),
                     static_cast<float>(embeddedPositions[j].y()), 1.0e-3f)) {
                QVERIFY(Near(scatterResult.heights[i], embeddedHeights[j], 1.0e-3f));
                matched = true;
                break;
            }
        }
        QVERIFY(matched);
    }
    QCOMPARE(scatterStack.undoCount(), 1);
    scatterStack.undo();
    embeddedRefs = 0;
    for (int i = 0; i < cells->size(); ++i)
        embeddedRefs += data.tes3CellRefs(cells->getFormId(i)).size();
    QCOMPARE(embeddedRefs, 0);
    QVERIFY(scatterStack.redoCount() == 1);
    scatterStack.redo();
    embeddedRefs = 0;
    for (int i = 0; i < cells->size(); ++i)
        embeddedRefs += data.tes3CellRefs(cells->getFormId(i)).size();
    QCOMPARE(embeddedRefs, 6);
    scatterStack.undo();

    // Reset cells exactly, then paint a TES3 road with VTEX texture updates.
    for (int i = 0; i < cells->size() && i < originalCells.size(); ++i)
        cells->getRecord(i).setModified(originalCells[i]);

    const QVector<QPointF> points = {
        QPointF(-1500.0, -1200.0),
        QPointF(-600.0, 600.0),
        QPointF(700.0, 700.0),
        QPointF(1500.0, -700.0),
    };
    UndoStack roadStack;
    RoadPaintResult roadResult;
    QVERIFY2(paintRoadPath(data, worldOptions.editorId, points, 300.0f, 220.0f, true,
                           QStringLiteral("M26_TES3_RoadTex"), &roadStack, &roadResult),
             qPrintable(roadResult.error));
    QVERIFY(roadResult.ok);
    QVERIFY(roadResult.editedCellCount >= 2);
    QVERIFY(roadResult.paintedTileCount > 0);
    QCOMPARE(roadStack.undoCount(), 1);
    QString seamError;
    QVERIFY2(verifyTes3SeamsExact(data, grids, &seamError), qPrintable(seamError));

    int roadTiles = 0;
    for (int i = 0; i < lands->size(); ++i) {
        const Tes3Record& land = lands->getRecord(i).get();
        for (const RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name != NAME('VTEX') || raw.data.size() < 16 * 16 * 2)
                continue;
            for (int t = 0; t < 16 * 16; ++t) {
                const quint16 value = static_cast<quint16>(quint8(raw.data[t * 2])) |
                                      (static_cast<quint16>(quint8(raw.data[t * 2 + 1])) << 8);
                if (value == 2)
                    ++roadTiles;
            }
        }
    }
    QVERIFY(roadTiles > 0);
    QCOMPARE(roadResult.paintedTileCount, roadTiles);

    roadStack.undo();
    for (int i = 0; i < lands->size() && i < originalLands.size(); ++i)
        QVERIFY(lands->getRecord(i).get() == originalLands[i]);
    roadStack.redo();
    QVERIFY(roadStack.undoCount() == 1);
    roadStack.undo();
    QVERIFY(roadStack.undoCount() == 0);
    QVERIFY(roadStack.redoCount() == 1);

    std::printf("M26 TES3 scatter+road: 65x65 terrain refs exact, VTEX tiles painted, seams exact, undo restored\n");
    std::fflush(stdout);
}

void TestWorldAuthoring::testNavMeshFromLandGrid()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    FilePaths paths;
    paths.dataDir.setPath(tempDir.path());
    paths.programDir.setPath(tempDir.path());
    NewPluginOptions pluginOptions;
    pluginOptions.game = GameFormat::Game::Skyrim;
    pluginOptions.author = QStringLiteral("OpenCK_M27_Test");
    Document document(QStringList(), tempDir.filePath(QStringLiteral("m27_navmesh.esp")), true, pluginOptions, paths);
    Data& data = document.getData();

    NewWorldspaceOptions worldOptions;
    worldOptions.editorId = QStringLiteral("M27_NavMesh_World");
    worldOptions.displayName = QStringLiteral("M27 NavMesh World");
    worldOptions.format = WorldspaceFormat::Tes5SkyrimSe;
    worldOptions.gridSize = 1;
    worldOptions.baseGroundHeight = 128.0f;
    worldOptions.profile = StarterHeightProfile::Flat;
    NewWorldspaceResult worldResult;
    QVERIFY2(WorldspaceBuilder::createWorldspace(data, worldOptions, &worldResult),
             qPrintable(worldResult.error));
    QVERIFY(!worldResult.cellGrids.isEmpty());
    const QPair<int, int> grid = worldResult.cellGrids.first();

    const LandRecord* land = nullptr;
    const IdCollection<LandRecord>& lands = data.getLandCollection();
    for (int i = 0; i < lands.size(); ++i)
    {
        const LandRecord& rec = lands.getRecord(i).get();
        if (rec.cellX == grid.first && rec.cellY == grid.second)
        {
            land = &rec;
            break;
        }
    }
    QVERIFY(land != nullptr);
    QVector<float> heights;
    WorldTerrainEditor::decodeLandHeights(*land, heights);
    QCOMPARE(heights.size(), 33 * 33);

    // Convert the M25 Z-up LAND grid to NavMeshGenerator's Y-up frame.
    QVector<QVector3D> verts;
    verts.reserve(33 * 33);
    const float cellUnits = 4096.0f;
    const float step = cellUnits / 32.0f;
    for (int y = 0; y < 33; ++y)
    {
        for (int x = 0; x < 33; ++x)
        {
            verts.append(QVector3D(grid.first * cellUnits + x * step,
                                   heights[y * 33 + x],
                                   -(grid.second * cellUnits + y * step)));
        }
    }
    QVector<unsigned int> indices;
    indices.reserve(32 * 32 * 6);
    for (int y = 0; y < 32; ++y)
    {
        for (int x = 0; x < 32; ++x)
        {
            const unsigned int v00 = static_cast<unsigned int>(y * 33 + x);
            const unsigned int v10 = v00 + 1u;
            const unsigned int v01 = v00 + 33u;
            const unsigned int v11 = v01 + 1u;
            indices << v00 << v10 << v01 << v10 << v11 << v01;
        }
    }

    NavMeshGenerator generator;
    const NavMeshGenerator::NavMesh mesh = generator.generateFromVertices(verts, indices);
    QVERIFY(!mesh.triangles.isEmpty());
    QVERIFY(mesh.triangles.size() <= 32 * 32 * 2);
    QVERIFY(mesh.componentCount >= 1);
    double area = 0.0;
    bool finite = true;
    for (const NavMeshGenerator::NavTriangle& tri : mesh.triangles)
    {
        finite = finite && std::isfinite(tri.v0.x()) && std::isfinite(tri.v0.y()) && std::isfinite(tri.v0.z())
            && std::isfinite(tri.v1.x()) && std::isfinite(tri.v1.y()) && std::isfinite(tri.v1.z())
            && std::isfinite(tri.v2.x()) && std::isfinite(tri.v2.y()) && std::isfinite(tri.v2.z());
        area += 0.5 * QVector3D::crossProduct(tri.v1 - tri.v0, tri.v2 - tri.v0).length();
        QVERIFY(tri.normal.y() > 0.5f);
    }
    QVERIFY(finite);
    QVERIFY(area > 0.0);

    std::printf("M27 navmesh from M25 LAND grid: verts=%d tris=%d/%d area=%.0f components=%d\n",
                static_cast<int>(verts.size()), static_cast<int>(mesh.triangles.size()), 32 * 32 * 2,
                area, mesh.componentCount);
    std::fflush(stdout);
}

QTEST_MAIN(TestWorldAuthoring)
#include "test_worldauthoring.moc"
