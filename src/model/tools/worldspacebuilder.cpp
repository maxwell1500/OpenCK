#include "worldspacebuilder.hpp"

#include "../world/data.hpp"
#include "../world/idcollection.hpp"
#include "../world/record.hpp"
#include "editrecordcommand.hpp"
#include "macrocommand.hpp"
#include "terrainedit.hpp"
#include "undostack.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/tes3record.hpp"
#include "../../../libs/files/esm/worldspacerecord.hpp"

#include <QFile>
#include <QFileInfo>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr int kTes5Grid = 33;
constexpr int kTes5Quads = 32;
constexpr int kTes3Grid = 65;
constexpr int kTes3Quads = 64;
constexpr int kTes3Vertices = kTes3Grid * kTes3Grid;

bool Fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

float quantizeHeight(float h)
{
    return WorldTerrainEditor::quantizeHeight(h);
}

void PutU16(QByteArray& bytes, int offset, quint16 value)
{
    bytes[offset] = static_cast<char>(value & 0xffu);
    bytes[offset + 1] = static_cast<char>((value >> 8) & 0xffu);
}

void PutU32(QByteArray& bytes, int offset, quint32 value)
{
    bytes[offset] = static_cast<char>(value & 0xffu);
    bytes[offset + 1] = static_cast<char>((value >> 8) & 0xffu);
    bytes[offset + 2] = static_cast<char>((value >> 16) & 0xffu);
    bytes[offset + 3] = static_cast<char>((value >> 24) & 0xffu);
}

void PutI32(QByteArray& bytes, int offset, qint32 value) { PutU32(bytes, offset, static_cast<quint32>(value)); }

void PutF32(QByteArray& bytes, int offset, float value)
{
    quint32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(bytes, offset, bits);
}

void AppendU16(QByteArray& bytes, quint16 value)
{
    bytes.append(static_cast<char>(value & 0xffu));
    bytes.append(static_cast<char>((value >> 8) & 0xffu));
}

struct CellOrder
{
    int start = 0;
    int end = 0;
    QVector<QPair<int, int>> ordered;
};

CellOrder buildCellOrder(int gridSize)
{
    CellOrder out;
    out.start = -(gridSize / 2);
    out.end = out.start + gridSize - 1;
    const int center = out.start + (gridSize - 1) / 2;
    out.ordered.append({center, center});
    for (int gy = out.start; gy <= out.end; ++gy) {
        for (int gx = out.start; gx <= out.end; ++gx) {
            if (gx == center && gy == center)
                continue;
            out.ordered.append({gx, gy});
        }
    }
    return out;
}

QVector<float> buildGlobalStarterHeights(int gridSize, int quads, float baseHeight, StarterHeightProfile profile)
{
    const int columns = gridSize * quads + 1;
    const int startVertex = -(gridSize / 2) * quads;
    QVector<float> heights(columns * columns);
    for (int gy = 0; gy < columns; ++gy) {
        for (int gx = 0; gx < columns; ++gx) {
            float h = baseHeight;
            if (profile == StarterHeightProfile::GentleHills) {
                const float wx = static_cast<float>(startVertex + gx);
                const float wy = static_cast<float>(startVertex + gy);
                h += 140.0f * std::sin(wx * 0.045f) * std::cos(wy * 0.040f) +
                     60.0f * std::sin((wx + wy) * 0.025f);
            }
            heights[gy * columns + gx] = quantizeHeight(h);
        }
    }
    return heights;
}

QVector<float> extractCellGrid(const QVector<float>& global, int columns, int originGridX, int originGridY,
                               int gridX, int gridY, int quads)
{
    const int size = quads + 1;
    QVector<float> local(size * size, 0.0f);
    for (int ly = 0; ly < size; ++ly) {
        for (int lx = 0; lx < size; ++lx) {
            const int gx = (gridX - originGridX) * quads + lx;
            const int gy = (gridY - originGridY) * quads + ly;
            if (gx >= 0 && gy >= 0 && gx < columns && gy * columns + gx < global.size())
                local[ly * size + lx] = global[gy * columns + gx];
        }
    }
    return local;
}

void computeNormals(const QVector<float>& heights, int gridSize, QVector<qint8>& normals)
{
    const float step = 128.0f; // both 4096/32 and 8192/64 are 128 game units per vertex
    normals.resize(gridSize * gridSize * 3);
    for (int y = 0; y < gridSize; ++y) {
        for (int x = 0; x < gridSize; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(gridSize - 1, x + 1);
            const int ym = std::max(0, y - 1);
            const int yp = std::min(gridSize - 1, y + 1);
            const float dhdx = (heights[y * gridSize + xp] - heights[y * gridSize + xm]) /
                               (static_cast<float>(xp - xm) * step);
            const float dhdy = (heights[yp * gridSize + x] - heights[ym * gridSize + x]) /
                               (static_cast<float>(yp - ym) * step);
            const float nx = -dhdx;
            const float ny = -dhdy;
            const float nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            const float inv = len > 1.0e-8f ? 127.0f / len : 127.0f;
            const int idx = (y * gridSize + x) * 3;
            normals[idx + 0] = static_cast<qint8>(std::clamp(std::lround(nx * inv), -127L, 127L));
            normals[idx + 1] = static_cast<qint8>(std::clamp(std::lround(ny * inv), -127L, 127L));
            normals[idx + 2] = static_cast<qint8>(std::clamp(std::lround(nz * inv), 1L, 127L));
        }
    }
}

QVector<float> bilinearSample(const QVector<float>& source, int srcW, int srcH, int outW, int outH)
{
    QVector<float> out(outW * outH, 0.0f);
    for (int y = 0; y < outH; ++y) {
        const float v = outH > 1 ? static_cast<float>(y) / static_cast<float>(outH - 1) : 0.0f;
        const float fy = v * static_cast<float>(srcH - 1);
        const int y0 = static_cast<int>(std::floor(fy));
        const int y1 = std::min(srcH - 1, y0 + 1);
        const float ty = fy - static_cast<float>(y0);
        for (int x = 0; x < outW; ++x) {
            const float u = outW > 1 ? static_cast<float>(x) / static_cast<float>(outW - 1) : 0.0f;
            const float fx = u * static_cast<float>(srcW - 1);
            const int x0 = static_cast<int>(std::floor(fx));
            const int x1 = std::min(srcW - 1, x0 + 1);
            const float tx = fx - static_cast<float>(x0);
            const float h00 = source[y0 * srcW + x0];
            const float h10 = source[y0 * srcW + x1];
            const float h01 = source[y1 * srcW + x0];
            const float h11 = source[y1 * srcW + x1];
            const float top = h00 + (h10 - h00) * tx;
            const float bottom = h01 + (h11 - h01) * tx;
            out[y * outW + x] = top + (bottom - top) * ty;
        }
    }
    return out;
}

bool findWorldspace(const Data& data, const QString& editorId, WorldspaceRecord* out)
{
    const IdCollection<WorldspaceRecord>& worlds = data.getWorldspaceCollection();
    for (int i = 0; i < worlds.size(); ++i) {
        const WorldspaceRecord& ws = worlds.getRecord(i).get();
        if (ws.editorId.compare(editorId, Qt::CaseInsensitive) == 0) {
            if (out)
                *out = ws;
            return true;
        }
    }
    return false;
}

bool addTes3Record(Data& data, NAME code, Tes3Record record)
{
    IdCollection<Tes3Record>* collection = data.tes3CollectionFor(code);
    if (!collection)
        return false;
    collection->add(record);
    return true;
}

bool buildTes5Land(Data& data, const QString& cellId, int gridX, int gridY, const QVector<float>& localHeights,
                   float baseHeight, quint32 ltexFormId, LandRecord* out)
{
    if (!out)
        return false;
    const QString landId = QStringLiteral("LAND_") + cellId;
    LandRecord land;
    land.blank();
    land.initComponents();
    land.editorId = landId;
    land.formId = data.createNewRecord(CkId::Type_Land_, landId);
    land.cellX = gridX;
    land.cellY = gridY;
    land.flags = 0;
    WorldTerrainEditor::encodeLandHeights(land, localHeights, baseHeight, true);
    land.heightExtra = QByteArray(3, '\0');
    land.hasColorData = true;
    land.colorChannels = 3;
    for (int z = 0; z < kTes5Grid; ++z)
        for (int x = 0; x < kTes5Grid; ++x)
            land.colorData[z][x] = LandRecord::Color{255, 255, 255, 0};
    land.loadOrder = {NAME('EDID'), NAME('VHGT'), NAME('VNML'), NAME('VCLR')};
    if (ltexFormId != 0) {
        for (int quadrant = 0; quadrant < 4; ++quadrant) {
            QByteArray body(8, '\0');
            PutU32(body, 0, ltexFormId);
            body[4] = static_cast<char>(quadrant);
            RawSubRecord raw;
            raw.name = NAME('BTXT');
            raw.data = body;
            land.rawSubRecords.append(raw);
            land.loadOrder.append(NAME('BTXT'));
        }
    }
    *out = land;
    return true;
}

bool buildTes3Land(int gridX, int gridY, const QVector<float>& localHeights, quint16 ltexValue, Tes3Record* out)
{
    if (!out || localHeights.size() != kTes3Vertices)
        return false;
    Tes3Record land;
    land.code = NAME('LAND');
    land.formId = 0;
    land.flags = 0;
    land.nameIndex = -1;
    land.loadOrder = {NAME('INTV'), NAME('VHGT'), NAME('VNML'), NAME('VCLR'), NAME('VTEX')};

    QByteArray intv(8, '\0');
    PutI32(intv, 0, gridX);
    PutI32(intv, 4, gridY);
    land.rawSubRecords.append(RawSubRecord{NAME('INTV'), intv});

    QByteArray vhgt(4 + kTes3Vertices, '\0');
    QVector<float> quantized(kTes3Vertices);
    for (int i = 0; i < kTes3Vertices; ++i)
        quantized[i] = quantizeHeight(localHeights[i]);
    // Engine/world format: decoded height = (offset + cumulative delta) * 8.
    const float offsetUnits = quantized[0] / 8.0f;
    PutF32(vhgt, 0, offsetUnits);
    float rowUnits = offsetUnits;
    for (int y = 0; y < kTes3Grid; ++y) {
        const float targetRow = quantized[y * kTes3Grid] / 8.0f;
        int deltaRow = static_cast<int>(std::lround(targetRow - rowUnits));
        deltaRow = std::clamp(deltaRow, -128, 127);
        vhgt[4 + y * kTes3Grid] = static_cast<char>(static_cast<qint8>(deltaRow));
        rowUnits += static_cast<float>(deltaRow);
        float colUnits = rowUnits;
        for (int x = 1; x < kTes3Grid; ++x) {
            const float target = quantized[y * kTes3Grid + x] / 8.0f;
            int delta = static_cast<int>(std::lround(target - colUnits));
            delta = std::clamp(delta, -128, 127);
            vhgt[4 + y * kTes3Grid + x] = static_cast<char>(static_cast<qint8>(delta));
            colUnits += static_cast<float>(delta);
        }
    }
    land.rawSubRecords.append(RawSubRecord{NAME('VHGT'), vhgt});

    QVector<qint8> normals;
    computeNormals(quantized, kTes3Grid, normals);
    QByteArray vnml(kTes3Vertices * 3, '\0');
    for (int i = 0; i < normals.size(); ++i)
        vnml[i] = static_cast<char>(normals[i]);
    land.rawSubRecords.append(RawSubRecord{NAME('VNML'), vnml});

    QByteArray vclr(kTes3Vertices * 3, '\0');
    for (int i = 0; i < vclr.size(); ++i)
        vclr[i] = static_cast<char>(255);
    land.rawSubRecords.append(RawSubRecord{NAME('VCLR'), vclr});

    QByteArray vtex(16 * 16 * 2, '\0');
    for (int i = 0; i < 16 * 16; ++i)
        PutU16(vtex, i * 2, ltexValue);
    land.rawSubRecords.append(RawSubRecord{NAME('VTEX'), vtex});
    *out = land;
    return true;
}

bool applyEdits(Data& data, const QVector<TerrainCellEdit>& edits, UndoStack* stack, const QString& description)
{
    if (edits.isEmpty())
        return false;
    auto* command = new TerrainStrokeCommand(&data, edits, description);
    if (stack) {
        stack->push(command);
    } else {
        command->execute();
        delete command;
    }
    return true;
}

quint32 GetU32(const QByteArray& bytes, int off)
{
    return quint32(quint8(bytes[off])) | (quint32(quint8(bytes[off + 1])) << 8) |
           (quint32(quint8(bytes[off + 2])) << 16) | (quint32(quint8(bytes[off + 3])) << 24);
}

qint32 GetI32(const QByteArray& bytes, int off) { return static_cast<qint32>(GetU32(bytes, off)); }

void buildTes3HeightPayloads(const QVector<float>& localHeights, QByteArray& vhgt, QByteArray& vnml,
                             QByteArray& vclr)
{
    QVector<float> quantized(kTes3Vertices);
    for (int i = 0; i < kTes3Vertices; ++i)
        quantized[i] = quantizeHeight(localHeights.value(i, 0.0f));
    vhgt = QByteArray(4 + kTes3Vertices, '\0');
    const float offsetUnits = quantized[0] / 8.0f;
    PutF32(vhgt, 0, offsetUnits);
    float rowUnits = offsetUnits;
    for (int y = 0; y < kTes3Grid; ++y) {
        const float targetRow = quantized[y * kTes3Grid] / 8.0f;
        int deltaRow = static_cast<int>(std::lround(targetRow - rowUnits));
        deltaRow = std::clamp(deltaRow, -128, 127);
        vhgt[4 + y * kTes3Grid] = static_cast<char>(static_cast<qint8>(deltaRow));
        rowUnits += static_cast<float>(deltaRow);
        float colUnits = rowUnits;
        for (int x = 1; x < kTes3Grid; ++x) {
            const float target = quantized[y * kTes3Grid + x] / 8.0f;
            int delta = static_cast<int>(std::lround(target - colUnits));
            delta = std::clamp(delta, -128, 127);
            vhgt[4 + y * kTes3Grid + x] = static_cast<char>(static_cast<qint8>(delta));
            colUnits += static_cast<float>(delta);
        }
    }
    QVector<qint8> normals;
    computeNormals(quantized, kTes3Grid, normals);
    vnml = QByteArray(kTes3Vertices * 3, '\0');
    for (int i = 0; i < normals.size(); ++i)
        vnml[i] = static_cast<char>(normals[i]);
    vclr = QByteArray(kTes3Vertices * 3, '\0');
    for (int i = 0; i < vclr.size(); ++i)
        vclr[i] = static_cast<char>(255);
}

void updateTes3LandPayloads(Tes3Record& record, const QVector<float>& localHeights)
{
    QByteArray vhgt, vnml, vclr;
    buildTes3HeightPayloads(localHeights, vhgt, vnml, vclr);
    bool hasVhgt = false, hasVnml = false, hasVclr = false;
    for (RawSubRecord& raw : record.rawSubRecords) {
        if (raw.name == NAME('VHGT')) {
            raw.data = vhgt;
            hasVhgt = true;
        } else if (raw.name == NAME('VNML')) {
            raw.data = vnml;
            hasVnml = true;
        } else if (raw.name == NAME('VCLR')) {
            raw.data = vclr;
            hasVclr = true;
        }
    }
    if (!hasVhgt) {
        record.rawSubRecords.append(RawSubRecord{NAME('VHGT'), vhgt});
        record.loadOrder.append(NAME('VHGT'));
    }
    if (!hasVnml) {
        record.rawSubRecords.append(RawSubRecord{NAME('VNML'), vnml});
        record.loadOrder.append(NAME('VNML'));
    }
    if (!hasVclr) {
        record.rawSubRecords.append(RawSubRecord{NAME('VCLR'), vclr});
        record.loadOrder.append(NAME('VCLR'));
    }
}

struct Tes3ImportTarget
{
    int gridX = 0;
    int gridY = 0;
    int landIndex = -1;
};

bool collectTes3ImportTargets(Data& data, const QString& worldspaceEditorId, QVector<Tes3ImportTarget>& targets,
                              int& minX, int& maxX, int& minY, int& maxY, QString* error)
{
    IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!cells || !lands)
        return Fail(error, QStringLiteral("TES3 worldspace '%1' has no exterior cells").arg(worldspaceEditorId));
    const QString prefix = worldspaceEditorId + QStringLiteral("_Cell_");
    QVector<QPair<int, int>> grids;
    for (int i = 0; i < cells->size(); ++i) {
        const Tes3Record& cell = cells->getRecord(i).get();
        if (!cell.editorId.startsWith(prefix, Qt::CaseInsensitive))
            continue;
        for (const RawSubRecord& raw : cell.rawSubRecords) {
            if (raw.name == NAME('DATA') && raw.data.size() >= 12) {
                const quint32 flags = GetU32(raw.data, 0);
                if ((flags & 1u) == 0)
                    grids.append({GetI32(raw.data, 4), GetI32(raw.data, 8)});
                break;
            }
        }
    }
    if (grids.isEmpty())
        return Fail(error, QStringLiteral("worldspace '%1' not found (no TES5 WRLD or matching TES3 exterior cells)")
                               .arg(worldspaceEditorId));
    QHash<quint64, int> landByGrid;
    for (int i = 0; i < lands->size(); ++i) {
        const Tes3Record& land = lands->getRecord(i).get();
        for (const RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                const int gx = GetI32(raw.data, 0);
                const int gy = GetI32(raw.data, 4);
                landByGrid.insert(WorldTerrainEditor::gridKey(gx, gy), i);
                break;
            }
        }
    }
    minX = minY = std::numeric_limits<int>::max();
    maxX = maxY = std::numeric_limits<int>::min();
    for (const QPair<int, int>& g : grids) {
        const auto it = landByGrid.constFind(WorldTerrainEditor::gridKey(g.first, g.second));
        if (it == landByGrid.constEnd())
            return Fail(error, QStringLiteral("TES3 cell (%1,%2) has no LAND record").arg(g.first).arg(g.second));
        Tes3ImportTarget target;
        target.gridX = g.first;
        target.gridY = g.second;
        target.landIndex = it.value();
        targets.append(target);
        minX = std::min(minX, g.first);
        maxX = std::max(maxX, g.first);
        minY = std::min(minY, g.second);
        maxY = std::max(maxY, g.second);
    }
    return !targets.isEmpty();
}

bool applyGlobalHeightmapToTes3(Data& data, const QVector<Tes3ImportTarget>& targets,
                                const QVector<float>& normalized, int sampleWidth, int sampleHeight,
                                float minHeight, float maxHeight, int minX, int minY, int maxX, int maxY,
                                UndoStack* undoStack, QString* error)
{
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!lands)
        return Fail(error, QStringLiteral("TES3 LAND collection is unavailable"));
    const int outCols = (maxX - minX + 1) * kTes3Quads + 1;
    const int outRows = (maxY - minY + 1) * kTes3Quads + 1;
    const QVector<float> t = bilinearSample(normalized, sampleWidth, sampleHeight, outCols, outRows);
    const float range = maxHeight - minHeight;
    QVector<float> heights(outCols * outRows);
    for (int i = 0; i < t.size(); ++i)
        heights[i] = quantizeHeight(minHeight + std::clamp(t[i], 0.0f, 1.0f) * range);

    struct Edit
    {
        int index = -1;
        Tes3Record before;
        Tes3Record after;
    };
    QVector<Edit> edits;
    for (const Tes3ImportTarget& target : targets) {
        QVector<float> local(kTes3Grid * kTes3Grid, 0.0f);
        for (int ly = 0; ly < kTes3Grid; ++ly) {
            for (int lx = 0; lx < kTes3Grid; ++lx) {
                const int gx = (target.gridX - minX) * kTes3Quads + lx;
                const int gy = (target.gridY - minY) * kTes3Quads + ly;
                if (gx >= 0 && gy >= 0 && gx < outCols && gy * outCols + gx < heights.size())
                    local[ly * kTes3Grid + lx] = heights[gy * outCols + gx];
            }
        }
        if (target.landIndex < 0 || target.landIndex >= lands->size())
            continue;
        Edit edit;
        edit.index = target.landIndex;
        edit.before = lands->getRecord(edit.index).get();
        edit.after = edit.before;
        updateTes3LandPayloads(edit.after, local);
        if (edit.before != edit.after)
            edits.append(std::move(edit));
    }
    if (edits.isEmpty())
        return Fail(error, QStringLiteral("no TES3 land records were updated"));
    auto* macro = new MacroCommand(QStringLiteral("Import Heightmap"));
    for (const Edit& edit : edits)
        macro->addCommand(new EditRecordCommand<Tes3Record>(lands, edit.index, edit.before, edit.after,
                                                            QStringLiteral("Import Heightmap")));
    if (undoStack) {
        undoStack->push(macro);
    } else {
        macro->execute();
        delete macro;
    }
    return true;
}

bool applyGlobalHeightmapToTes5(Data& data, const QString& worldspaceEditorId, const QVector<float>& normalized,
                                int sampleWidth, int sampleHeight, float minHeight, float maxHeight,
                                UndoStack* undoStack, QString* error)
{
    WorldspaceRecord ws;
    if (!findWorldspace(data, worldspaceEditorId, &ws))
        return Fail(error, QStringLiteral("worldspace '%1' not found").arg(worldspaceEditorId));
    WorldTerrainEditor editor(data, ws.editorId);
    if (!editor.isValid())
        return Fail(error, QStringLiteral("worldspace '%1' has no TES5 LAND cells to import into").arg(ws.editorId));
    const QVector<QPair<int, int>> grids = editor.cellGrids();
    int minX = std::numeric_limits<int>::max(), minY = std::numeric_limits<int>::max();
    int maxX = std::numeric_limits<int>::min(), maxY = std::numeric_limits<int>::min();
    for (const QPair<int, int>& grid : grids) {
        minX = std::min(minX, grid.first);
        minY = std::min(minY, grid.second);
        maxX = std::max(maxX, grid.first);
        maxY = std::max(maxY, grid.second);
    }
    const int cellCols = maxX - minX + 1;
    const int cellRows = maxY - minY + 1;
    if (cellCols <= 0 || cellRows <= 0)
        return Fail(error, QStringLiteral("worldspace has no exterior cells"));
    const int outCols = cellCols * kTes5Quads + 1;
    const int outRows = cellRows * kTes5Quads + 1;
    const QVector<float> t = bilinearSample(normalized, sampleWidth, sampleHeight, outCols, outRows);
    const float range = maxHeight - minHeight;
    QVector<float> heights(outCols * outRows);
    for (int i = 0; i < t.size(); ++i)
        heights[i] = quantizeHeight(minHeight + std::clamp(t[i], 0.0f, 1.0f) * range);
    const float baseHeight = quantizeHeight(minHeight + range * 0.5f);
    QVector<TerrainCellEdit> edits =
        WorldTerrainEditor::editsForGlobalHeightmap(data, grids, heights, outCols, minX, minY, baseHeight);
    if (edits.isEmpty())
        return Fail(error, QStringLiteral("no land records were updated"));
    applyEdits(data, edits, undoStack, QStringLiteral("Import Heightmap"));
    return true;
}

} // namespace

QVector<float> WorldspaceBuilder::starterGlobalHeights(const NewWorldspaceOptions& options, int columns)
{
    const int gridSize = std::max(1, options.gridSize);
    const int expected = gridSize * kTes5Quads + 1;
    if (columns != expected)
        return buildGlobalStarterHeights(gridSize, kTes5Quads, options.baseGroundHeight, options.profile);
    return buildGlobalStarterHeights(gridSize, kTes5Quads, options.baseGroundHeight, options.profile);
}

bool WorldspaceBuilder::createWorldspace(Data& data, const NewWorldspaceOptions& options,
                                         NewWorldspaceResult* result)
{
    NewWorldspaceResult localResult;
    if (result)
        *result = localResult;
    auto fail = [&](const QString& message) {
        localResult.ok = false;
        localResult.error = message;
        if (result)
            *result = localResult;
        return false;
    };

    const QString editorId = options.editorId.trimmed();
    if (editorId.isEmpty())
        return fail(QStringLiteral("Editor ID is required"));
    const int gridSize = options.gridSize;
    if (gridSize < 1 || gridSize > 5)
        return fail(QStringLiteral("Grid Size must be between 1x1 and 5x5"));
    if (!std::isfinite(options.baseGroundHeight) || !std::isfinite(options.waterHeight))
        return fail(QStringLiteral("Base ground height and water height must be finite"));
    const QString displayName = options.displayName.trimmed().isEmpty() ? editorId : options.displayName.trimmed();
    localResult.gridSize = gridSize;
    localResult.firstGridX = -(gridSize / 2);
    localResult.firstGridY = -(gridSize / 2);

    const GameFormat::Game game = data.currentGame();
    if (options.format == WorldspaceFormat::Tes3Morrowind) {
        if (game != GameFormat::Game::Morrowind)
            return fail(QStringLiteral("TES3/Morrowind worldspace requires an active Morrowind plugin"));
    } else {
        if (game == GameFormat::Game::Morrowind)
            return fail(QStringLiteral("TES5/Skyrim SE worldspace requires an active TES4/TES5 plugin"));
    }

    const CellOrder order = buildCellOrder(gridSize);

    const bool isTes4FamilyWorldspace = (options.format == WorldspaceFormat::Tes5SkyrimSe ||
                                         options.format == WorldspaceFormat::Fallout4 ||
                                         options.format == WorldspaceFormat::Starfield);
    if (isTes4FamilyWorldspace) {
        const IdCollection<WorldspaceRecord>& worlds = data.getWorldspaceCollection();
        for (int i = 0; i < worlds.size(); ++i) {
            if (worlds.getRecord(i).get().editorId.compare(editorId, Qt::CaseInsensitive) == 0)
                return fail(QStringLiteral("worldspace '%1' already exists").arg(editorId));
        }
        quint32 ltexFormId = 0;
        const QString ltexText = options.defaultGroundLtex.trimmed();
        if (!ltexText.isEmpty()) {
            const IdCollection<LtexRecord>& ltexes = data.getLtexCollection();
            for (int i = 0; i < ltexes.size(); ++i) {
                if (ltexes.getRecord(i).get().editorId.compare(ltexText, Qt::CaseInsensitive) == 0) {
                    ltexFormId = ltexes.getRecord(i).get().formId;
                    break;
                }
            }
            if (ltexFormId == 0) {
                bool ok = false;
                const uint numeric = ltexText.toUInt(&ok, 0);
                if (ok && numeric != 0)
                    ltexFormId = numeric;
            }
            if (ltexFormId == 0)
                return fail(QStringLiteral("default ground LTEX '%1' was not found").arg(ltexText));
        }

        const float baseHeight = quantizeHeight(options.baseGroundHeight);
        const QVector<float> globalHeights =
            buildGlobalStarterHeights(gridSize, kTes5Quads, options.baseGroundHeight, options.profile);
        const int columns = gridSize * kTes5Quads + 1;

        WorldspaceRecord ws;
        ws.blank();
        ws.initComponents();
        ws.editorId = editorId;
        ws.name = displayName;
        ws.formId = data.createNewRecord(CkId::Type_WRLD_, editorId);
        ws.flags = 0;
        ws.mapWidth = static_cast<quint32>(gridSize);
        ws.mapHeight = static_cast<quint32>(gridSize);
        ws.mapNwX = order.start;
        ws.mapNwY = order.start;
        ws.mapSeX = order.end;
        ws.mapSeY = order.end;
        ws.dataMinX = order.start;
        ws.dataMinY = order.start;
        ws.mapSize = static_cast<quint32>(gridSize);
        ws.mapLodBias = 1.0f;
        ws.setMapScale(1.0f);
        ws.dataFlags = QByteArray(1, '\0');
        QByteArray dnam(8, '\0');
        PutF32(dnam, 0, options.baseGroundHeight);
        PutF32(dnam, 4, options.waterHeight);
        ws.dnamData = dnam;
        ws.mOrder = {NAME('EDID'), NAME('FULL'), NAME('MNAM'), NAME('NAM2'), NAME('NAM3'),
                     NAME('NAMA'), NAME('ONAM'), NAME('DNAM'), NAME('DATA')};
        ws.typedOrderPos = {0, 1, 2, 3, 4, 5, 6, 7, 8};
        if (!data.addWorldspace(ws))
            return fail(QStringLiteral("failed to register worldspace '%1'").arg(editorId));

        for (const QPair<int, int>& grid : order.ordered) {
            const int gx = grid.first;
            const int gy = grid.second;
            const QString cellId = QStringLiteral("%1_Cell_%2_%3").arg(editorId).arg(gx).arg(gy);
            const QString cellName = QStringLiteral("%1 (%2, %3)").arg(displayName).arg(gx).arg(gy);

            CellRecord cell;
            cell.blank();
            cell.initComponents();
            cell.editorId = cellId;
            cell.formId = data.createNewRecord(CkId::Type_Cel_, cellId);
            cell.flags = 0; // exterior
            cell.dataWidth = 1;
            cell.hasData = true;
            cell.hasFull = true;
            cell.cellName = cellName;
            cell.hasXclc = true;
            cell.cellX = static_cast<quint32>(static_cast<qint32>(gx));
            cell.cellY = static_cast<quint32>(static_cast<qint32>(gy));
            cell.hasWaterHeight = true;
            cell.waterHeight = options.waterHeight;
            if (!data.addCell(cell))
                return fail(QStringLiteral("failed to register exterior cell '%1'").arg(cellId));
            data.setCellParentWorldspace(cell.formId, ws.formId);

            const QVector<float> local =
                extractCellGrid(globalHeights, columns, order.start, order.start, gx, gy, kTes5Quads);
            LandRecord land;
            if (!buildTes5Land(data, cellId, gx, gy, local, baseHeight, ltexFormId, &land))
                return fail(QStringLiteral("failed to build LAND for cell '%1'").arg(cellId));
            if (!data.addLand(land))
                return fail(QStringLiteral("failed to register LAND for cell '%1'").arg(cellId));
            data.setRecordParentCell(NAME('LAND'), land.formId, cell.formId);
            localResult.cellFormIds.append(cell.formId);
            localResult.landFormIds.append(land.formId);
            localResult.cellGrids.append(grid);
        }
        localResult.worldspaceFormId = ws.formId;
        localResult.ok = true;
        localResult.error.clear();
        if (result)
            *result = localResult;
        return true;
    }

    // TES3/Morrowind exterior cells + 65x65 LAND records.
    quint16 ltexValue = 0;
    const QString ltexText = options.defaultGroundLtex.trimmed();
    if (!ltexText.isEmpty()) {
        bool ok = false;
        const uint idx = ltexText.toUInt(&ok, 10);
        if (!ok)
            return fail(QStringLiteral("TES3 default ground LTEX must be a numeric LTEX index"));
        ltexValue = static_cast<quint16>(std::min<uint>(idx + 1, 65535));
    }
    IdCollection<Tes3Record>* cellCollection = data.tes3CollectionFor(NAME('CELL'));
    IdCollection<Tes3Record>* landCollection = data.tes3CollectionFor(NAME('LAND'));
    if (!cellCollection || !landCollection)
        return fail(QStringLiteral("failed to create TES3 collections"));
    for (int i = 0; i < cellCollection->size(); ++i) {
        if (cellCollection->getRecord(i).get().editorId.compare(editorId, Qt::CaseInsensitive) == 0)
            return fail(QStringLiteral("TES3 cell '%1' already exists").arg(editorId));
    }

    const float baseHeight = quantizeHeight(options.baseGroundHeight);
    const QVector<float> globalHeights =
        buildGlobalStarterHeights(gridSize, kTes3Quads, options.baseGroundHeight, options.profile);
    const int columns = gridSize * kTes3Quads + 1;

    for (const QPair<int, int>& grid : order.ordered) {
        const int gx = grid.first;
        const int gy = grid.second;
        const QString cellId = QStringLiteral("%1_Cell_%2_%3").arg(editorId).arg(gx).arg(gy);
        Tes3Record cell;
        cell.code = NAME('CELL');
        cell.formId = data.nextTes3FormId();
        cell.editorId = cellId;
        cell.nameIndex = 0;
        cell.nameRaw = cellId.toLatin1();
        cell.nameRaw.append('\0');
        cell.flags = 0;
        cell.loadOrder = {NAME('NAME'), NAME('DATA')};
        QByteArray cellData(12, '\0');
        PutU32(cellData, 0, 0); // exterior cell flags
        PutI32(cellData, 4, gx);
        PutI32(cellData, 8, gy);
        cell.rawSubRecords.append(RawSubRecord{NAME('DATA'), cellData});
        if (!addTes3Record(data, NAME('CELL'), cell))
            return fail(QStringLiteral("failed to register TES3 exterior cell '%1'").arg(cellId));
        const quint32 cellFormId = cell.formId;

        const QVector<float> local =
            extractCellGrid(globalHeights, columns, order.start, order.start, gx, gy, kTes3Quads);
        Tes3Record land;
        if (!buildTes3Land(gx, gy, local, ltexValue, &land))
            return fail(QStringLiteral("failed to build TES3 LAND for cell '%1'").arg(cellId));
        land.formId = data.nextTes3FormId();
        if (!addTes3Record(data, NAME('LAND'), land))
            return fail(QStringLiteral("failed to register TES3 LAND for cell '%1'").arg(cellId));
        localResult.cellFormIds.append(cellFormId);
        localResult.landFormIds.append(land.formId);
        localResult.cellGrids.append(grid);
    }
    localResult.worldspaceFormId = 0;
    localResult.ok = true;
    localResult.error.clear();
    if (result)
        *result = localResult;
    return true;
}

QVector<float> WorldspaceBuilder::sampleImageNormalized(const QImage& image, int outWidth, int outHeight,
                                                        QString* error)
{
    if (image.isNull()) {
        Fail(error, QStringLiteral("heightmap image is empty"));
        return {};
    }
    if (outWidth < 2 || outHeight < 2) {
        Fail(error, QStringLiteral("heightmap sample grid is too small"));
        return {};
    }
    const int srcW = image.width();
    const int srcH = image.height();
    QVector<float> source(srcW * srcH, 0.0f);
    if (image.format() == QImage::Format_Grayscale16) {
        for (int y = 0; y < srcH; ++y) {
            const quint16* line = reinterpret_cast<const quint16*>(image.constScanLine(y));
            for (int x = 0; x < srcW; ++x)
                source[y * srcW + x] = static_cast<float>(line[x]) / 65535.0f;
        }
    } else {
        const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
        if (gray.isNull()) {
            Fail(error, QStringLiteral("unsupported heightmap image format"));
            return {};
        }
        for (int y = 0; y < srcH; ++y) {
            const uchar* line = gray.constScanLine(y);
            for (int x = 0; x < srcW; ++x)
                source[y * srcW + x] = static_cast<float>(line[x]) / 255.0f;
        }
    }
    if (error)
        error->clear();
    return bilinearSample(source, srcW, srcH, outWidth, outHeight);
}

QVector<float> WorldspaceBuilder::sampleRaw16Normalized(const QByteArray& raw, int width, int height, int outWidth,
                                                        int outHeight, QString* error)
{
    if (width < 2 || height < 2) {
        Fail(error, QStringLiteral("raw heightmap dimensions must be at least 2x2"));
        return {};
    }
    if (raw.size() < width * height * 2) {
        Fail(error, QStringLiteral("raw 16-bit heightmap is truncated"));
        return {};
    }
    if (outWidth < 2 || outHeight < 2) {
        Fail(error, QStringLiteral("heightmap sample grid is too small"));
        return {};
    }
    const auto* bytes = reinterpret_cast<const uchar*>(raw.constData());
    QVector<float> source(width * height);
    for (int i = 0; i < width * height; ++i) {
        const quint16 value = static_cast<quint16>(bytes[i * 2]) |
                              (static_cast<quint16>(bytes[i * 2 + 1]) << 8);
        source[i] = static_cast<float>(value) / 65535.0f;
    }
    if (error)
        error->clear();
    return bilinearSample(source, width, height, outWidth, outHeight);
}

bool WorldspaceBuilder::importHeightmapImage(Data& data, const QString& worldspaceEditorId, const QImage& image,
                                             float minHeight, float maxHeight, UndoStack* undoStack,
                                             QString* error)
{
    if (!std::isfinite(minHeight) || !std::isfinite(maxHeight) || maxHeight < minHeight)
        return Fail(error, QStringLiteral("height range must be finite with max >= min"));
    WorldspaceRecord ws;
    if (findWorldspace(data, worldspaceEditorId, &ws)) {
        WorldTerrainEditor editor(data, ws.editorId);
        if (!editor.isValid())
            return Fail(error, QStringLiteral("worldspace '%1' has no TES5 LAND cells to import into").arg(ws.editorId));
        int minX = std::numeric_limits<int>::max(), minY = std::numeric_limits<int>::max();
        int maxX = std::numeric_limits<int>::min(), maxY = std::numeric_limits<int>::min();
        for (const QPair<int, int>& grid : editor.cellGrids()) {
            minX = std::min(minX, grid.first);
            minY = std::min(minY, grid.second);
            maxX = std::max(maxX, grid.first);
            maxY = std::max(maxY, grid.second);
        }
        const int outCols = (maxX - minX + 1) * kTes5Quads + 1;
        const int outRows = (maxY - minY + 1) * kTes5Quads + 1;
        QString sampleError;
        const QVector<float> normalized = sampleImageNormalized(image, outCols, outRows, &sampleError);
        if (normalized.isEmpty())
            return Fail(error, sampleError.isEmpty() ? QStringLiteral("failed to sample heightmap image") : sampleError);
        return applyGlobalHeightmapToTes5(data, ws.editorId, normalized, outCols, outRows, minHeight, maxHeight,
                                          undoStack, error);
    }
    QVector<Tes3ImportTarget> targets;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    if (!collectTes3ImportTargets(data, worldspaceEditorId, targets, minX, maxX, minY, maxY, error))
        return false;
    const int outCols = (maxX - minX + 1) * kTes3Quads + 1;
    const int outRows = (maxY - minY + 1) * kTes3Quads + 1;
    QString sampleError;
    const QVector<float> normalized = sampleImageNormalized(image, outCols, outRows, &sampleError);
    if (normalized.isEmpty())
        return Fail(error, sampleError.isEmpty() ? QStringLiteral("failed to sample heightmap image") : sampleError);
    return applyGlobalHeightmapToTes3(data, targets, normalized, outCols, outRows, minHeight, maxHeight, minX,
                                      minY, maxX, maxY, undoStack, error);
}

bool WorldspaceBuilder::importHeightmapRaw16(Data& data, const QString& worldspaceEditorId,
                                             const QByteArray& rawLittleEndian, int width, int height,
                                             float minHeight, float maxHeight, UndoStack* undoStack,
                                             QString* error)
{
    if (!std::isfinite(minHeight) || !std::isfinite(maxHeight) || maxHeight < minHeight)
        return Fail(error, QStringLiteral("height range must be finite with max >= min"));
    WorldspaceRecord ws;
    if (findWorldspace(data, worldspaceEditorId, &ws)) {
        WorldTerrainEditor editor(data, ws.editorId);
        if (!editor.isValid())
            return Fail(error, QStringLiteral("worldspace '%1' has no TES5 LAND cells to import into").arg(ws.editorId));
        int minX = std::numeric_limits<int>::max(), minY = std::numeric_limits<int>::max();
        int maxX = std::numeric_limits<int>::min(), maxY = std::numeric_limits<int>::min();
        for (const QPair<int, int>& grid : editor.cellGrids()) {
            minX = std::min(minX, grid.first);
            minY = std::min(minY, grid.second);
            maxX = std::max(maxX, grid.first);
            maxY = std::max(maxY, grid.second);
        }
        const int outCols = (maxX - minX + 1) * kTes5Quads + 1;
        const int outRows = (maxY - minY + 1) * kTes5Quads + 1;
        QString sampleError;
        const QVector<float> normalized =
            sampleRaw16Normalized(rawLittleEndian, width, height, outCols, outRows, &sampleError);
        if (normalized.isEmpty())
            return Fail(error, sampleError.isEmpty() ? QStringLiteral("failed to sample raw heightmap") : sampleError);
        return applyGlobalHeightmapToTes5(data, ws.editorId, normalized, outCols, outRows, minHeight, maxHeight,
                                          undoStack, error);
    }
    QVector<Tes3ImportTarget> targets;
    int minX = 0, maxX = 0, minY = 0, maxY = 0;
    if (!collectTes3ImportTargets(data, worldspaceEditorId, targets, minX, maxX, minY, maxY, error))
        return false;
    const int outCols = (maxX - minX + 1) * kTes3Quads + 1;
    const int outRows = (maxY - minY + 1) * kTes3Quads + 1;
    QString sampleError;
    const QVector<float> normalized =
        sampleRaw16Normalized(rawLittleEndian, width, height, outCols, outRows, &sampleError);
    if (normalized.isEmpty())
        return Fail(error, sampleError.isEmpty() ? QStringLiteral("failed to sample raw heightmap") : sampleError);
    return applyGlobalHeightmapToTes3(data, targets, normalized, outCols, outRows, minHeight, maxHeight, minX,
                                      minY, maxX, maxY, undoStack, error);
}

bool WorldspaceBuilder::importHeightmapFile(Data& data, const QString& worldspaceEditorId,
                                            const QString& filePath, bool raw16, int rawWidth, int rawHeight,
                                            float minHeight, float maxHeight, UndoStack* undoStack,
                                            QString* error)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return Fail(error, QStringLiteral("cannot open heightmap '%1'").arg(filePath));
    if (raw16) {
        const QByteArray raw = file.readAll();
        return importHeightmapRaw16(data, worldspaceEditorId, raw, rawWidth, rawHeight, minHeight, maxHeight,
                                    undoStack, error);
    }
    QImage image;
    if (!image.loadFromData(file.readAll()))
        return Fail(error, QStringLiteral("failed to decode heightmap image '%1'").arg(filePath));
    return importHeightmapImage(data, worldspaceEditorId, image, minHeight, maxHeight, undoStack, error);
}
