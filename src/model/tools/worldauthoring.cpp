#include "worldauthoring.hpp"

#include "../world/data.hpp"
#include "../world/idcollection.hpp"
#include "../world/record.hpp"
#include "editrecordcommand.hpp"
#include "macrocommand.hpp"
#include "terrainedit.hpp"
#include "undostack.hpp"
#include "../../../libs/files/esm/cellrecord.hpp"
#include "../../../libs/files/esm/doorrecord.hpp"
#include "../../../libs/files/esm/landrecord.hpp"
#include "../../../libs/files/esm/ltexrecord.hpp"
#include "../../../libs/files/esm/refrecord.hpp"
#include "../../../libs/files/esm/tes3record.hpp"
#include "../../../libs/files/esm/treerecord.hpp"
#include "../../../libs/files/esm/florrecord.hpp"
#include "../../../libs/files/esm/Statrecord.hpp"

#include <QAbstractItemModel>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>

namespace {

constexpr int kTes5Grid = 33;
constexpr int kTes5Quads = 32;
constexpr int kTes5CellSize = 4096;
constexpr int kTes3Grid = 65;
constexpr int kTes3Quads = 64;
constexpr int kTes3CellSize = 8192;
constexpr float kVertexStep = 128.0f;
constexpr float kPi = 3.14159265358979323846f;

bool Fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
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

quint32 GetU32(const QByteArray& bytes, int offset)
{
    return quint32(quint8(bytes[offset])) | (quint32(quint8(bytes[offset + 1])) << 8) |
           (quint32(quint8(bytes[offset + 2])) << 16) | (quint32(quint8(bytes[offset + 3])) << 24);
}

qint32 GetI32(const QByteArray& bytes, int offset) { return static_cast<qint32>(GetU32(bytes, offset)); }

void PutF32(QByteArray& bytes, int offset, float value)
{
    quint32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(bytes, offset, bits);
}

float GetF32(const QByteArray& bytes, int offset)
{
    const quint32 bits = GetU32(bytes, offset);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

QByteArray MakeZBytes(const QString& text)
{
    QByteArray bytes = text.toUtf8();
    bytes.append('\0');
    return bytes;
}

float SmoothFalloff(float distance, float roadWidth, float falloffWidth)
{
    if (distance <= roadWidth)
        return 1.0f;
    if (falloffWidth <= 0.0f)
        return 0.0f;
    const float t = 1.0f - (distance - roadWidth) / falloffWidth;
    if (t <= 0.0f)
        return 0.0f;
    return t * t * (3.0f - 2.0f * t);
}

struct DeterministicRng
{
    quint64 state = 0;

    explicit DeterministicRng(quint64 seed)
        : state(seed + 0x9e3779b97f4a7c15ull)
    {
    }

    quint64 next()
    {
        state += 0x9e3779b97f4a7c15ull;
        quint64 z = state;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }

    double unit()
    {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }
};

struct Tes3Entry
{
    NAME name = 0;
    QByteArray data;
    bool recordName = false;
};

QVector<Tes3Entry> readTes3Entries(const Tes3Record& record)
{
    QVector<Tes3Entry> out;
    int rawIndex = 0;
    for (int o = 0; o < record.loadOrder.size(); ++o) {
        if (o == record.nameIndex) {
            out.append({NAME('NAME'), record.nameRaw, true});
            continue;
        }
        if (rawIndex >= record.rawSubRecords.size())
            break;
        out.append({record.loadOrder[o], record.rawSubRecords[rawIndex++].data, false});
    }
    while (rawIndex < record.rawSubRecords.size())
        out.append({record.rawSubRecords[rawIndex].name, record.rawSubRecords[rawIndex++].data, false});
    return out;
}

void writeTes3Entries(Tes3Record& record, const QVector<Tes3Entry>& entries)
{
    record.loadOrder.clear();
    record.rawSubRecords.clear();
    record.nameIndex = -1;
    record.nameRaw.clear();
    for (const Tes3Entry& entry : entries) {
        record.loadOrder.append(entry.name);
        if (entry.recordName) {
            record.nameIndex = record.loadOrder.size() - 1;
            record.nameRaw = entry.data;
        } else {
            record.rawSubRecords.append(RawSubRecord{entry.name, entry.data});
        }
    }
}

bool DecodeTes3LandHeights(const Tes3Record& land, QVector<float>& out)
{
    const RawSubRecord* vhgt = nullptr;
    for (const RawSubRecord& raw : land.rawSubRecords) {
        if (raw.name == NAME('VHGT')) {
            vhgt = &raw;
            break;
        }
    }
    if (!vhgt || vhgt->data.size() < 4 + kTes3Grid * kTes3Grid)
        return false;
    out.resize(kTes3Grid * kTes3Grid);
    float rowUnits = GetF32(vhgt->data, 0);
    for (int y = 0; y < kTes3Grid; ++y) {
        rowUnits += static_cast<float>(static_cast<qint8>(vhgt->data[4 + y * kTes3Grid]));
        float colUnits = rowUnits;
        out[y * kTes3Grid] = colUnits * 8.0f;
        for (int x = 1; x < kTes3Grid; ++x) {
            colUnits += static_cast<float>(static_cast<qint8>(vhgt->data[4 + y * kTes3Grid + x]));
            out[y * kTes3Grid + x] = colUnits * 8.0f;
        }
    }
    return true;
}

void ComputeNormals(const QVector<float>& heights, int gridSize, QVector<qint8>& normals)
{
    normals.resize(gridSize * gridSize * 3);
    for (int y = 0; y < gridSize; ++y) {
        for (int x = 0; x < gridSize; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(gridSize - 1, x + 1);
            const int ym = std::max(0, y - 1);
            const int yp = std::min(gridSize - 1, y + 1);
            const float dhdx = (heights[y * gridSize + xp] - heights[y * gridSize + xm]) /
                               (static_cast<float>(xp - xm) * kVertexStep);
            const float dhdy = (heights[yp * gridSize + x] - heights[ym * gridSize + x]) /
                               (static_cast<float>(yp - ym) * kVertexStep);
            const float nx = -dhdx;
            const float ny = -dhdy;
            const float nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            const float inv = len > 1.0e-8f ? 127.0f / len : 127.0f;
            const int idx = (y * gridSize + x) * 3;
            normals[idx] = static_cast<qint8>(std::clamp(std::lround(nx * inv), -127L, 127L));
            normals[idx + 1] = static_cast<qint8>(std::clamp(std::lround(ny * inv), -127L, 127L));
            normals[idx + 2] = static_cast<qint8>(std::clamp(std::lround(nz * inv), 1L, 127L));
        }
    }
}

void UpdateTes3Geometry(Tes3Record& record, const QVector<float>& localHeights)
{
    QVector<float> quantized(kTes3Grid * kTes3Grid);
    for (int i = 0; i < quantized.size(); ++i)
        quantized[i] = WorldTerrainEditor::quantizeHeight(localHeights.value(i, 0.0f));

    QByteArray vhgt(4 + kTes3Grid * kTes3Grid, '\0');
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
    ComputeNormals(quantized, kTes3Grid, normals);
    QByteArray vnml(kTes3Grid * kTes3Grid * 3, '\0');
    for (int i = 0; i < normals.size(); ++i)
        vnml[i] = static_cast<char>(normals[i]);
    QByteArray vclr(kTes3Grid * kTes3Grid * 3, '\0');
    for (int i = 0; i < vclr.size(); ++i)
        vclr[i] = static_cast<char>(255);

    const auto store = [&record](NAME name, const QByteArray& data, bool append) {
        for (RawSubRecord& raw : record.rawSubRecords) {
            if (raw.name == name) {
                raw.data = data;
                return;
            }
        }
        if (append) {
            record.rawSubRecords.append(RawSubRecord{name, data});
            record.loadOrder.append(name);
        }
    };
    store(NAME('VHGT'), vhgt, true);
    store(NAME('VNML'), vnml, true);
    store(NAME('VCLR'), vclr, true);
}

struct Tes3CellTarget
{
    int cellIndex = -1;
    int landIndex = -1;
    int gridX = 0;
    int gridY = 0;
    quint32 cellFormId = 0;
};

int FindTes3LandIndex(Data& data, int gridX, int gridY)
{
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!lands)
        return -1;
    for (int i = 0; i < lands->size(); ++i) {
        if (lands->getRecord(i).isDeleted())
            continue;
        const Tes3Record& land = lands->getRecord(i).get();
        for (const RawSubRecord& raw : land.rawSubRecords) {
            if (raw.name == NAME('INTV') && raw.data.size() >= 8) {
                if (GetI32(raw.data, 0) == gridX && GetI32(raw.data, 4) == gridY)
                    return i;
                break;
            }
        }
    }
    return -1;
}

bool CollectTes3Targets(Data& data, const QString& worldspaceEditorId, QVector<Tes3CellTarget>& out,
                        QString* error)
{
    IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
    IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));
    if (!cells || !lands)
        return Fail(error, QStringLiteral("TES3 worldspace '%1' has no exterior cells").arg(worldspaceEditorId));
    const QString prefix = worldspaceEditorId + QStringLiteral("_Cell_");
    QVector<Tes3CellTarget> targets;
    for (int i = 0; i < cells->size(); ++i) {
        if (cells->getRecord(i).isDeleted())
            continue;
        const Tes3Record& cell = cells->getRecord(i).get();
        if (!cell.editorId.startsWith(prefix, Qt::CaseInsensitive))
            continue;
        bool foundData = false;
        for (const RawSubRecord& raw : cell.rawSubRecords) {
            if (raw.name != NAME('DATA') || raw.data.size() < 12)
                continue;
            const quint32 flags = GetU32(raw.data, 0);
            if ((flags & 1u) != 0)
                break;
            Tes3CellTarget target;
            target.cellIndex = i;
            target.cellFormId = cell.formId;
            target.gridX = GetI32(raw.data, 4);
            target.gridY = GetI32(raw.data, 8);
            target.landIndex = FindTes3LandIndex(data, target.gridX, target.gridY);
            if (target.landIndex < 0)
                return Fail(error, QStringLiteral("TES3 cell (%1,%2) has no LAND record")
                                       .arg(target.gridX).arg(target.gridY));
            targets.append(target);
            foundData = true;
            break;
        }
        Q_UNUSED(foundData);
    }
    if (targets.isEmpty())
        return Fail(error, QStringLiteral("TES3 worldspace '%1' not found (no matching exterior cells)")
                               .arg(worldspaceEditorId));
    out = targets;
    return true;
}

struct Tes3RefBlock
{
    int start = -1;
    int end = -1;
};

QVector<Tes3RefBlock> Tes3RefBlocks(const QVector<Tes3Entry>& entries, QVector<int>& startIndices)
{
    QVector<Tes3RefBlock> blocks;
    for (int i = 0; i < entries.size(); ++i) {
        if (!entries[i].recordName && entries[i].name == NAME('FRMR')) {
            if (!blocks.isEmpty())
                blocks.last().end = i;
            blocks.append({ i, static_cast<int>(entries.size()) });
            startIndices.append(i);
        }
    }
    if (!blocks.isEmpty())
        blocks.last().end = static_cast<int>(entries.size());
    return blocks;
}

bool UpdateTes3DoorLink(Tes3Record& cell, int refIndex, const TeleportDestination& destination, QString* error)
{
    QVector<Tes3Entry> entries = readTes3Entries(cell);
    QVector<int> starts;
    QVector<Tes3RefBlock> blocks = Tes3RefBlocks(entries, starts);
    if (refIndex < 0 || refIndex >= blocks.size())
        return Fail(error, QStringLiteral("TES3 door reference index %1 is out of range").arg(refIndex));
    const Tes3RefBlock block = blocks[refIndex];

    QByteArray dodt(24, '\0');
    PutF32(dodt, 0, destination.posX);
    PutF32(dodt, 4, destination.posY);
    PutF32(dodt, 8, destination.posZ);
    PutF32(dodt, 12, destination.rotX);
    PutF32(dodt, 16, destination.rotY);
    PutF32(dodt, 20, destination.rotZ);
    const QByteArray dnam = MakeZBytes(destination.targetCellEditorId);

    int dodtAt = -1;
    int dnamAt = -1;
    for (int i = block.start + 1; i < block.end; ++i) {
        if (entries[i].recordName)
            continue;
        if (entries[i].name == NAME('DODT') && dodtAt < 0)
            dodtAt = i;
        else if (entries[i].name == NAME('DNAM') && dnamAt < 0)
            dnamAt = i;
    }
    if (dodtAt >= 0) {
        entries[dodtAt].data = dodt;
    } else {
        entries.insert(block.end, Tes3Entry{NAME('DODT'), dodt, false});
    }
    if (dnamAt >= 0) {
        entries[dnamAt].data = dnam;
    } else {
        int insertAt = block.end;
        if (dodtAt < 0)
            insertAt = block.end + 1;
        entries.insert(insertAt, Tes3Entry{NAME('DNAM'), dnam, false});
    }
    writeTes3Entries(cell, entries);
    return true;
}

quint32 NextTes3RefNum(const Tes3Record& cell)
{
    quint32 maxRef = 0;
    bool any = false;
    const QVector<Tes3Entry> entries = readTes3Entries(cell);
    for (const Tes3Entry& entry : entries) {
        if (!entry.recordName && entry.name == NAME('FRMR') && entry.data.size() >= 4) {
            maxRef = std::max(maxRef, GetU32(entry.data, 0));
            any = true;
        }
    }
    return any ? maxRef + 1 : 1;
}

void AppendTes3Ref(Tes3Record& cell, quint32 refNum, const QString& baseEditorId, float x, float y, float z,
                   float yaw, float scale)
{
    const auto append = [&cell](NAME name, const QByteArray& data) {
        cell.rawSubRecords.append(RawSubRecord{name, data});
        cell.loadOrder.append(name);
    };
    QByteArray frmr(4, '\0');
    PutU32(frmr, 0, refNum);
    append(NAME('FRMR'), frmr);
    append(NAME('NAME'), MakeZBytes(baseEditorId));
    if (std::fabs(scale - 1.0f) > 1.0e-6f) {
        QByteArray xscl(4, '\0');
        PutF32(xscl, 0, scale);
        append(NAME('XSCL'), xscl);
    }
    QByteArray data(24, '\0');
    PutF32(data, 0, x);
    PutF32(data, 4, y);
    PutF32(data, 8, z);
    PutF32(data, 12, 0.0f);
    PutF32(data, 16, 0.0f);
    PutF32(data, 20, yaw);
    append(NAME('DATA'), data);
}

struct Tes5TerrainCell
{
    int landIndex = -1;
    int cellIndex = -1;
    int gridX = 0;
    int gridY = 0;
    quint32 cellFormId = 0;
};

int FindTes5LandIndex(Data& data, int gridX, int gridY)
{
    IdCollection<LandRecord>& lands = data.getLandCollection();
    for (int i = 0; i < lands.size(); ++i) {
        if (lands.getRecord(i).isDeleted())
            continue;
        const LandRecord& land = lands.getRecord(i).get();
        if (land.cellX == gridX && land.cellY == gridY)
            return i;
    }
    return -1;
}

QVector<Tes5TerrainCell> CollectTes5Terrain(Data& data, const QString& worldspaceEditorId, QString* error)
{
    const IdCollection<WorldspaceRecord>& worlds = data.getWorldspaceCollection();
    quint32 worldspaceId = 0;
    for (int i = 0; i < worlds.size(); ++i) {
        if (worlds.getRecord(i).isDeleted())
            continue;
        const WorldspaceRecord& ws = worlds.getRecord(i).get();
        if (ws.editorId.compare(worldspaceEditorId, Qt::CaseInsensitive) == 0) {
            worldspaceId = ws.formId;
            break;
        }
    }
    if (worldspaceId == 0) {
        Fail(error, QStringLiteral("TES5 worldspace '%1' not found").arg(worldspaceEditorId));
        return {};
    }
    QVector<Tes5TerrainCell> out;
    const QVector<quint32> cellIds = data.cellsInWorldspace(worldspaceId);
    for (quint32 cellId : cellIds) {
        const int cellIndex = data.cellIndexByFormId(cellId);
        const CellRecord* cell = data.cellByFormId(cellId);
        if (!cell || cellIndex < 0 || (cell->flags & 1u) != 0)
            continue;
        const int gx = static_cast<qint32>(cell->cellX);
        const int gy = static_cast<qint32>(cell->cellY);
        const int landIndex = FindTes5LandIndex(data, gx, gy);
        if (landIndex < 0)
            continue;
        Tes5TerrainCell info;
        info.landIndex = landIndex;
        info.cellIndex = cellIndex;
        info.gridX = gx;
        info.gridY = gy;
        info.cellFormId = cellId;
        out.append(info);
    }
    if (out.isEmpty())
        Fail(error, QStringLiteral("worldspace '%1' has no exterior cells with LAND terrain").arg(worldspaceEditorId));
    return out;
}

float SampleLocalGrid(const QVector<float>& heights, int gridSize, float fx, float fy)
{
    const float maxCoord = static_cast<float>(gridSize - 1);
    fx = std::clamp(fx, 0.0f, maxCoord);
    fy = std::clamp(fy, 0.0f, maxCoord);
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const int x1 = std::min(x0 + 1, gridSize - 1);
    const int y1 = std::min(y0 + 1, gridSize - 1);
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const float h00 = heights[y0 * gridSize + x0];
    const float h10 = heights[y0 * gridSize + x1];
    const float h01 = heights[y1 * gridSize + x0];
    const float h11 = heights[y1 * gridSize + x1];
    const float top = h00 + (h10 - h00) * tx;
    const float bottom = h01 + (h11 - h01) * tx;
    return top + (bottom - top) * ty;
}

struct Tes3TerrainCache
{
    const Tes3CellTarget* target = nullptr;
    QVector<float> heights;
};

bool SampleTes3World(const QVector<Tes3TerrainCache>& terrain, float worldX, float worldY, float& height,
                     const Tes3CellTarget** cellOut = nullptr)
{
    const int gx = static_cast<int>(std::floor(worldX / static_cast<float>(kTes3CellSize)));
    const int gy = static_cast<int>(std::floor(worldY / static_cast<float>(kTes3CellSize)));
    for (const Tes3TerrainCache& cache : terrain) {
        if (!cache.target || cache.target->gridX != gx || cache.target->gridY != gy)
            continue;
        const float fx = (worldX - static_cast<float>(gx * kTes3CellSize)) / kVertexStep;
        const float fy = (worldY - static_cast<float>(gy * kTes3CellSize)) / kVertexStep;
        height = SampleLocalGrid(cache.heights, kTes3Grid, fx, fy);
        if (cellOut)
            *cellOut = cache.target;
        return true;
    }
    return false;
}

bool SampleTes5World(Data& data, const QVector<Tes5TerrainCell>& terrain, float worldX, float worldY,
                     float& height, const Tes5TerrainCell** cellOut = nullptr)
{
    const int gx = static_cast<int>(std::floor(worldX / static_cast<float>(kTes5CellSize)));
    const int gy = static_cast<int>(std::floor(worldY / static_cast<float>(kTes5CellSize)));
    for (const Tes5TerrainCell& info : terrain) {
        if (info.gridX != gx || info.gridY != gy)
            continue;
        const LandRecord& land = data.getLandCollection().getRecord(info.landIndex).get();
        QVector<float> heights;
        WorldTerrainEditor::decodeLandHeights(land, heights);
        const float fx = (worldX - static_cast<float>(gx * kTes5CellSize)) / kVertexStep;
        const float fy = (worldY - static_cast<float>(gy * kTes5CellSize)) / kVertexStep;
        height = SampleLocalGrid(heights, kTes5Grid, fx, fy);
        if (cellOut)
            *cellOut = &info;
        return true;
    }
    return false;
}

bool ResolveBaseObject(Data& data, const BaseObjectRef& ref, quint32& outFormId, QString& outEditorId,
                       QString* error)
{
    if (ref.formId == 0 && ref.editorId.trimmed().isEmpty())
        return Fail(error, QStringLiteral("scatter base object must specify a FormID or Editor ID"));
    if (data.currentGame() == GameFormat::Game::Morrowind) {
        IdCollection<Tes3Record>* found = nullptr;
        int foundIndex = -1;
        for (NAME code : data.tes3CollectionCodes()) {
            if (code == NAME('CELL') || code == NAME('LAND') || code == NAME('WRLD'))
                continue;
            IdCollection<Tes3Record>* coll = data.tes3CollectionFor(code);
            for (int i = 0; i < coll->size(); ++i) {
                if (coll->getRecord(i).isDeleted())
                    continue;
                const Tes3Record& rec = coll->getRecord(i).get();
                const bool match = ref.formId != 0 ? (rec.formId == ref.formId)
                                                   : (rec.editorId.compare(ref.editorId.trimmed(), Qt::CaseInsensitive) == 0);
                if (match) {
                    found = coll;
                    foundIndex = i;
                    break;
                }
            }
            if (found)
                break;
        }
        if (!found)
            return Fail(error, QStringLiteral("TES3 scatter base object '%1' not found")
                                   .arg(ref.editorId.isEmpty() ? QString::number(ref.formId) : ref.editorId));
        const Tes3Record& rec = found->getRecord(foundIndex).get();
        if (rec.editorId.isEmpty())
            return Fail(error, QStringLiteral("TES3 scatter base object has no NAME editor id"));
        outFormId = rec.formId;
        outEditorId = rec.editorId;
        return true;
    }

    const auto structural = [](CkId::Type type) {
        return type == CkId::Type_Cel_ || type == CkId::Type_Refr_ || type == CkId::Type_Achr_
            || type == CkId::Type_Land_ || type == CkId::Type_WRLD_ || type == CkId::Type_Ltex_
            || type == CkId::Type_Glob_ || type == CkId::Type_Scpt_ || type == CkId::Type_Txst_
            || type == CkId::Type_None;
    };
    {
        QSet<QString> activeIds;
        for (const Data::TypedCollection& tc : data.allCollectionsWithTypes()) {
            if (!tc.collection || structural(tc.type))
                continue;
            IRecordCollection* coll = tc.collection;
            activeIds.clear();
            for (const QString& id : coll->getAllIds(false))
                activeIds.insert(id);
            for (int i = 0; i < coll->count(); ++i) {
                if (!activeIds.isEmpty() && !activeIds.contains(coll->getEditorId(i)))
                    continue;
                const bool match = ref.formId != 0
                    ? (coll->getFormId(i) == ref.formId)
                    : (coll->getEditorId(i).compare(ref.editorId.trimmed(), Qt::CaseInsensitive) == 0);
                if (!match)
                    continue;
                outFormId = coll->getFormId(i);
                if (outFormId == 0)
                    return Fail(error, QStringLiteral("scatter base object '%1' has no FormID")
                                           .arg(ref.editorId.isEmpty() ? QString::number(ref.formId) : ref.editorId));
                outEditorId = coll->getEditorId(i);
                return true;
            }
        }
    }
    return Fail(error, QStringLiteral("scatter base object '%1' not found")
                           .arg(ref.editorId.isEmpty() ? QString::number(ref.formId) : ref.editorId));
}

void SetRefrXtel(RefrRecord& ref, const QByteArray& payload)
{
    bool replaced = false;
    for (RawSubRecord& raw : ref.rawSubRecords) {
        if (raw.name == NAME('XTEL')) {
            raw.data = payload;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        ref.rawSubRecords.append(RawSubRecord{NAME('XTEL'), payload});
        if (!ref.loadOrder.isEmpty() && !ref.loadOrder.contains(NAME('XTEL')))
            ref.loadOrder.append(NAME('XTEL'));
    }
}

QByteArray MakeXtel(const TeleportDestination& destination)
{
    QByteArray payload(32, '\0');
    PutU32(payload, 0, destination.targetRefFormId);
    PutF32(payload, 4, destination.posX);
    PutF32(payload, 8, destination.posY);
    PutF32(payload, 12, destination.posZ);
    PutF32(payload, 16, destination.rotX);
    PutF32(payload, 20, destination.rotY);
    PutF32(payload, 24, destination.rotZ);
    PutU32(payload, 28, 0); // teleport flags
    return payload;
}

TeleportDestination MakeDestination(const TeleportDestination& targetDoor, float arrivalOffset)
{
    TeleportDestination out;
    out.posX = targetDoor.posX + std::sin(targetDoor.rotZ) * arrivalOffset;
    out.posY = targetDoor.posY + std::cos(targetDoor.rotZ) * arrivalOffset;
    out.posZ = targetDoor.posZ;
    out.rotX = targetDoor.rotX;
    out.rotY = targetDoor.rotY;
    out.rotZ = targetDoor.rotZ;
    out.targetRefFormId = targetDoor.targetRefFormId;
    out.targetCellEditorId = targetDoor.targetCellEditorId;
    return out;
}

struct ScatterRefEntry
{
    RefrRecord record;
    quint32 cellFormId = 0;
};

class ScatterRefsCommand : public Command
{
public:
    ScatterRefsCommand(Data* data, QVector<ScatterRefEntry> entries, const QString& description)
        : mData(data), mEntries(std::move(entries)), mName(description)
    {
    }

    void execute() override
    {
        if (!mData)
            return;
        IdCollection<RefrRecord>& collection = mData->getRefrCollection();
        for (const ScatterRefEntry& entry : mEntries) {
            Record<RefrRecord> record(State_ModifiedOnly, nullptr, &entry.record);
            collection.appendRecord(record, CkId::Type_Refr_);
            mData->setRefrParentCell(entry.record.formId, entry.cellFormId);
        }
        if (QAbstractItemModel* model = mData->getTableModel(CkId::Type_Refr_))
            model->dataChanged(model->index(0, 0), model->index(model->rowCount() - 1, model->columnCount() - 1));
    }

    void undo() override
    {
        if (!mData)
            return;
        IdCollection<RefrRecord>& collection = mData->getRefrCollection();
        for (int i = mEntries.size() - 1; i >= 0; --i) {
            const ScatterRefEntry& entry = mEntries[i];
            mData->setRecordParentCell(NAME('REFR'), entry.record.formId, 0);
            const int index = collection.searchId(entry.record.editorId);
            if (index >= 0)
                collection.removeRows(index, 1);
        }
        if (QAbstractItemModel* model = mData->getTableModel(CkId::Type_Refr_))
            model->dataChanged(model->index(0, 0), model->index(model->rowCount() - 1, model->columnCount() - 1));
    }

    QString name() const override { return mName; }

private:
    Data* mData = nullptr;
    QVector<ScatterRefEntry> mEntries;
    QString mName;
};

bool ProjectToPolyline(const QVector<QPointF>& points, const QVector<float>& pointHeights, double x, double y,
                       float& outDistance, float& outHeight)
{
    if (points.size() < 2)
        return false;
    double bestDist2 = std::numeric_limits<double>::max();
    float bestHeight = pointHeights.value(0, 0.0f);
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
            bestHeight = pointHeights[i] + (pointHeights[i + 1] - pointHeights[i]) * static_cast<float>(t);
        }
    }
    outDistance = static_cast<float>(std::sqrt(bestDist2));
    outHeight = bestHeight;
    return true;
}

void SetLandRawData(LandRecord& land, NAME name, const QByteArray& data, int occurrence = 0)
{
    int seen = 0;
    for (RawSubRecord& raw : land.rawSubRecords) {
        if (raw.name != name)
            continue;
        if (seen == occurrence) {
            raw.data = data;
            return;
        }
        ++seen;
    }
    land.rawSubRecords.append(RawSubRecord{name, data});
    land.loadOrder.append(name);
}

bool HasLandBaseTexture(const LandRecord& land, int quadrant)
{
    for (const RawSubRecord& raw : land.rawSubRecords) {
        if (raw.name == NAME('BTXT') && raw.data.size() >= 8 && static_cast<quint8>(raw.data[4]) == quadrant)
            return true;
    }
    return false;
}

void PaintTes5RoadLayer(LandRecord& land, int quadrant, quint32 roadFormId,
                        const QVector<QPair<quint16, float>>& samples, int& paintedVertices)
{
    if (samples.isEmpty())
        return;

    struct Entry
    {
        NAME name = 0;
        QByteArray data;
        bool raw = false;
    };
    QHash<NAME, QVector<QByteArray>> rawByName;
    for (const RawSubRecord& raw : land.rawSubRecords)
        rawByName[raw.name].append(raw.data);
    QHash<NAME, int> rawCursor;
    QVector<Entry> entries;
    for (NAME name : land.loadOrder) {
        const QVector<QByteArray>& candidates = rawByName[name];
        int& cursor = rawCursor[name];
        if (cursor < candidates.size()) {
            entries.append(Entry{name, candidates[cursor++], true});
        } else {
            entries.append(Entry{name, QByteArray(), false});
        }
    }
    for (auto it = rawByName.constBegin(); it != rawByName.constEnd(); ++it) {
        int& cursor = rawCursor[it.key()];
        while (cursor < it.value().size())
            entries.append(Entry{it.key(), it.value()[cursor++], true});
    }

    for (int i = 0; i < entries.size(); ++i) {
        const Entry& entry = entries[i];
        if (!entry.raw || entry.name != NAME('ATXT') || entry.data.size() < 8)
            continue;
        if (GetU32(entry.data, 0) != roadFormId || static_cast<quint8>(entry.data[4]) != quadrant)
            continue;
        entries.removeAt(i);
        while (i < entries.size() && entries[i].raw && entries[i].name == NAME('VTXT')) {
            entries.removeAt(i);
        }
        --i;
    }

    Entry* baseEntry = nullptr;
    for (Entry& entry : entries) {
        if (entry.raw && entry.name == NAME('BTXT') && entry.data.size() >= 8 &&
            static_cast<quint8>(entry.data[4]) == quadrant) {
            baseEntry = &entry;
            break;
        }
    }
    if (!baseEntry) {
        QByteArray base(8, '\0');
        PutU32(base, 0, roadFormId);
        base[4] = static_cast<char>(static_cast<quint8>(quadrant));
        base[5] = static_cast<char>(0xff);
        base[6] = static_cast<char>(0xff);
        base[7] = static_cast<char>(0xff);
        entries.append(Entry{NAME('BTXT'), base, true});
    }

    int nextLayer = 1;
    for (const Entry& entry : entries) {
        if (entry.raw && entry.name == NAME('ATXT') && entry.data.size() >= 8 &&
            static_cast<quint8>(entry.data[4]) == quadrant) {
            nextLayer = std::max(nextLayer, static_cast<int>(static_cast<quint8>(entry.data[6])) + 1);
        }
    }
    QByteArray atxt(8, '\0');
    PutU32(atxt, 0, roadFormId);
    atxt[4] = static_cast<char>(static_cast<quint8>(quadrant));
    atxt[5] = static_cast<char>(0x86);
    atxt[6] = static_cast<char>(static_cast<quint8>(std::min(nextLayer, 255)));
    atxt[7] = '\0';
    entries.append(Entry{NAME('ATXT'), atxt, true});

    QByteArray vtxt(samples.size() * 8, '\0');
    for (int i = 0; i < samples.size(); ++i) {
        const int off = i * 8;
        PutU16(vtxt, off, samples[i].first);
        PutU16(vtxt, off + 2, 0);
        PutF32(vtxt, off + 4, samples[i].second);
        ++paintedVertices;
    }
    entries.append(Entry{NAME('VTXT'), vtxt, true});

    land.loadOrder.clear();
    land.rawSubRecords.clear();
    for (const Entry& entry : entries) {
        land.loadOrder.append(entry.name);
        if (entry.raw)
            land.rawSubRecords.append(RawSubRecord{entry.name, entry.data});
    }
}

bool ResolveTes5RoadLtex(Data& data, const QString& spec, quint32& outFormId, QString* error)
{
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        outFormId = 0;
        return true;
    }
    const IdCollection<LtexRecord>& ltexes = data.getLtexCollection();
    for (int i = 0; i < ltexes.size(); ++i) {
        if (ltexes.getRecord(i).isDeleted())
            continue;
        if (ltexes.getRecord(i).get().editorId.compare(trimmed, Qt::CaseInsensitive) == 0) {
            outFormId = ltexes.getRecord(i).get().formId;
            if (outFormId == 0)
                return Fail(error, QStringLiteral("road LTEX '%1' has no FormID").arg(trimmed));
            return true;
        }
    }
    bool ok = false;
    const uint numeric = trimmed.toUInt(&ok, 0);
    if (ok && numeric != 0) {
        for (int i = 0; i < ltexes.size(); ++i) {
            if (!ltexes.getRecord(i).isDeleted() && ltexes.getRecord(i).get().formId == numeric) {
                outFormId = numeric;
                return true;
            }
        }
        outFormId = numeric;
        return true;
    }
    return Fail(error, QStringLiteral("road LTEX '%1' not found").arg(trimmed));
}

bool ResolveTes3RoadLtex(Data& data, const QString& spec, int& outIndex, QString* error)
{
    const QString trimmed = spec.trimmed();
    if (trimmed.isEmpty()) {
        outIndex = -1;
        return true;
    }
    IdCollection<Tes3Record>* ltexes = data.tes3CollectionFor(NAME('LTEX'));
    if (ltexes) {
        for (int i = 0; i < ltexes->size(); ++i) {
            if (ltexes->getRecord(i).isDeleted())
                continue;
            const Tes3Record& rec = ltexes->getRecord(i).get();
            if (rec.editorId.compare(trimmed, Qt::CaseInsensitive) != 0)
                continue;
            for (const RawSubRecord& raw : rec.rawSubRecords) {
                if (raw.name == NAME('INTV') && raw.data.size() >= 4) {
                    outIndex = GetI32(raw.data, 0);
                    return true;
                }
            }
        }
    }
    bool ok = false;
    const int numeric = trimmed.toInt(&ok, 10);
    if (ok && numeric >= 0) {
        outIndex = numeric;
        return true;
    }
    return Fail(error, QStringLiteral("TES3 road LTEX '%1' not found (use numeric LTEX index or editor id)")
                           .arg(trimmed));
}

QVector<float> ExtractLandCellGrid(const QVector<float>& global, int columns, int originGridX, int originGridY,
                                   int gridX, int gridY, int quads)
{
    const int size = quads + 1;
    QVector<float> local(size * size, 0.0f);
    for (int ly = 0; ly < size; ++ly) {
        for (int lx = 0; lx < size; ++lx) {
            const int gx = (gridX - originGridX) * quads + lx;
            const int gy = (gridY - originGridY) * quads + ly;
            if (gx >= 0 && gy >= 0 && gx < columns && gy * columns + gx < global.size())
                local[ly * size + lx] = WorldTerrainEditor::quantizeHeight(global[gy * columns + gx]);
        }
    }
    return local;
}

} // namespace

bool linkDoorsBidirectional(Data& data, const DoorRef& doorA, const DoorRef& doorB,
                            const DoorLinkOptions& options, UndoStack* undoStack, DoorLinkResult* result)
{
    DoorLinkResult local;
    if (result)
        *result = local;
    auto fail = [&](const QString& message) {
        local.ok = false;
        local.error = message;
        if (result)
            *result = local;
        return false;
    };
    if (!std::isfinite(options.arrivalOffset))
        return fail(QStringLiteral("arrival offset must be finite"));
    if (doorA.cellFormId == 0 && doorA.refFormId == 0 && doorA.refEditorId.isEmpty() && doorA.refIndex < 0)
        return fail(QStringLiteral("source door reference is empty"));
    if (doorB.cellFormId == 0 && doorB.refFormId == 0 && doorB.refEditorId.isEmpty() && doorB.refIndex < 0)
        return fail(QStringLiteral("target door reference is empty"));

    if (data.currentGame() == GameFormat::Game::Morrowind) {
        IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
        IdCollection<Tes3Record>* doors = data.tes3CollectionFor(NAME('DOOR'));
        if (!cells || !doors)
            return fail(QStringLiteral("TES3 CELL/DOOR collections are unavailable"));

        struct ResolvedTes3Door
        {
            int cellIndex = -1;
            int refIndex = -1;
            Tes3Record cellBefore;
            Tes3Record cellAfter;
            Tes3CellRef ref;
            QString cellEditorId;
        };
        auto resolveDoor = [&](const DoorRef& ref, ResolvedTes3Door& out, QString* error) -> bool {
            if (ref.cellFormId == 0) {
                *error = QStringLiteral("TES3 door requires owning cellFormId");
                return false;
            }
            int cellIndex = -1;
            for (int i = 0; i < cells->size(); ++i) {
                if (cells->getFormId(i) == ref.cellFormId) {
                    cellIndex = i;
                    break;
                }
            }
            if (cellIndex < 0) {
                *error = QStringLiteral("TES3 door cell 0x%1 not found")
                             .arg(ref.cellFormId, 8, 16, QChar('0'));
                return false;
            }
            const Tes3Record& cell = cells->getRecord(cellIndex).get();
            const QVector<Tes3CellRef> refs = data.tes3CellRefs(ref.cellFormId);
            int refIndex = -1;
            if (ref.refIndex >= 0) {
                if (ref.refIndex >= refs.size()) {
                    *error = QStringLiteral("TES3 door reference index %1 out of range in cell '%2'")
                                 .arg(ref.refIndex).arg(cell.editorId);
                    return false;
                }
                refIndex = ref.refIndex;
            } else {
                for (int i = 0; i < refs.size(); ++i) {
                    if (refs[i].baseEditorId.compare(ref.refEditorId, Qt::CaseInsensitive) == 0) {
                        refIndex = i;
                        break;
                    }
                }
            }
            if (refIndex < 0) {
                *error = QStringLiteral("TES3 door reference not found in cell '%1'").arg(cell.editorId);
                return false;
            }
            const QString baseId = refs[refIndex].baseEditorId;
            bool isDoor = false;
            for (int i = 0; i < doors->size(); ++i) {
                if (!doors->getRecord(i).isDeleted() &&
                    doors->getRecord(i).get().editorId.compare(baseId, Qt::CaseInsensitive) == 0) {
                    isDoor = true;
                    break;
                }
            }
            if (!isDoor) {
                *error = QStringLiteral("TES3 reference '%1' does not use a DOOR base object").arg(baseId);
                return false;
            }
            out.cellIndex = cellIndex;
            out.refIndex = refIndex;
            out.cellBefore = cell;
            out.cellAfter = cell;
            out.ref = refs[refIndex];
            out.cellEditorId = cell.editorId;
            return true;
        };

        ResolvedTes3Door a;
        ResolvedTes3Door b;
        QString error;
        if (!resolveDoor(doorA, a, &error))
            return fail(error);
        if (!resolveDoor(doorB, b, &error))
            return fail(error);
        if (a.cellIndex == b.cellIndex && a.refIndex == b.refIndex)
            return fail(QStringLiteral("source and target doors must be different references"));

        TeleportDestination targetA;
        targetA.posX = a.ref.posX;
        targetA.posY = a.ref.posY;
        targetA.posZ = a.ref.posZ;
        targetA.rotX = a.ref.rotX;
        targetA.rotY = a.ref.rotY;
        targetA.rotZ = a.ref.rotZ;
        targetA.targetCellEditorId = a.cellEditorId;
        TeleportDestination targetB = targetA;
        targetB.posX = b.ref.posX;
        targetB.posY = b.ref.posY;
        targetB.posZ = b.ref.posZ;
        targetB.rotX = b.ref.rotX;
        targetB.rotY = b.ref.rotY;
        targetB.rotZ = b.ref.rotZ;
        targetB.targetCellEditorId = b.cellEditorId;

        local.aToB = MakeDestination(targetB, options.arrivalOffset);
        local.bToA = MakeDestination(targetA, options.arrivalOffset);
        local.aToB.targetCellEditorId = b.cellEditorId;
        local.bToA.targetCellEditorId = a.cellEditorId;
        local.aToB.targetRefFormId = 0;
        local.bToA.targetRefFormId = 0;

        QMap<int, QPair<Tes3Record, Tes3Record>> edits;
        auto applyLink = [&](const ResolvedTes3Door& source, const TeleportDestination& destination) -> bool {
            auto it = edits.find(source.cellIndex);
            Tes3Record before = it != edits.end() ? it.value().first : source.cellBefore;
            Tes3Record after = it != edits.end() ? it.value().second : source.cellBefore;
            if (!UpdateTes3DoorLink(after, source.refIndex, destination, &error))
                return false;
            edits.insert(source.cellIndex, {before, after});
            return true;
        };
        if (!applyLink(a, local.aToB))
            return fail(error);
        if (options.bidirectional && !applyLink(b, local.bToA))
            return fail(error);

        auto* macro = new MacroCommand(QStringLiteral("Link Doors"));
        int editCount = 0;
        for (auto it = edits.constBegin(); it != edits.constEnd(); ++it) {
            if (it.value().first == it.value().second)
                continue;
            macro->addCommand(new EditRecordCommand<Tes3Record>(cells, it.key(), it.value().first,
                                                                it.value().second, QStringLiteral("Link Doors")));
            ++editCount;
        }
        if (editCount == 0) {
            delete macro;
            return fail(QStringLiteral("no TES3 door link changes were written"));
        }
        if (undoStack)
            undoStack->push(macro);
        else {
            macro->execute();
            delete macro;
        }
        local.ok = true;
        local.error.clear();
        if (result)
            *result = local;
        return true;
    }

    IdCollection<RefrRecord>& refs = data.getRefrCollection();
    struct ResolvedDoor
    {
        int index = -1;
        RefrRecord record;
        quint32 cellFormId = 0;
        QString cellEditorId;
    };
    auto resolveDoor = [&](const DoorRef& ref, ResolvedDoor& out, QString* error) -> bool {
        int index = -1;
        if (ref.refFormId != 0) {
            for (int i = 0; i < refs.size(); ++i) {
                if (refs.getRecord(i).get().formId == ref.refFormId) {
                    index = i;
                    break;
                }
            }
        } else if (!ref.refEditorId.isEmpty()) {
            for (int i = 0; i < refs.size(); ++i) {
                if (refs.getRecord(i).get().editorId.compare(ref.refEditorId, Qt::CaseInsensitive) == 0) {
                    index = i;
                    break;
                }
            }
        }
        if (index < 0) {
            *error = QStringLiteral("door reference not found");
            return false;
        }
        const RefrRecord& record = refs.getRecord(index).get();
        const quint32 parent = data.parentCellOfRefr(record.formId);
        const quint32 expectedCell = ref.cellFormId != 0 ? ref.cellFormId : parent;
        if (expectedCell == 0 || parent != expectedCell) {
            *error = QStringLiteral("door reference 0x%1 is not in cell 0x%2")
                         .arg(record.formId, 8, 16, QChar('0'))
                         .arg(expectedCell, 8, 16, QChar('0'));
            return false;
        }
        const CellRecord* cell = data.cellByFormId(expectedCell);
        if (!cell) {
            *error = QStringLiteral("owning cell 0x%1 not found")
                         .arg(expectedCell, 8, 16, QChar('0'));
            return false;
        }
        const IdCollection<DoorRecord>& doorBases = data.getDoorCollection();
        bool isDoor = false;
        for (int i = 0; i < doorBases.size(); ++i) {
            if (!doorBases.getRecord(i).isDeleted() &&
                doorBases.getRecord(i).get().formId == record.baseId) {
                isDoor = true;
                break;
            }
        }
        if (!isDoor) {
            *error = QStringLiteral("reference 0x%1 does not use a DOOR base object")
                         .arg(record.formId, 8, 16, QChar('0'));
            return false;
        }
        out.index = index;
        out.record = record;
        out.cellFormId = expectedCell;
        out.cellEditorId = cell->editorId;
        return true;
    };

    ResolvedDoor a;
    ResolvedDoor b;
    QString error;
    if (!resolveDoor(doorA, a, &error))
        return fail(error);
    if (!resolveDoor(doorB, b, &error))
        return fail(error);
    if (a.record.formId == b.record.formId)
        return fail(QStringLiteral("source and target doors must be different references"));

    TeleportDestination targetA;
    targetA.posX = a.record.posX;
    targetA.posY = a.record.posY;
    targetA.posZ = a.record.posZ;
    targetA.rotX = a.record.rotX;
    targetA.rotY = a.record.rotY;
    targetA.rotZ = a.record.rotZ;
    targetA.targetRefFormId = a.record.formId;
    targetA.targetCellEditorId = a.cellEditorId;
    TeleportDestination targetB = targetA;
    targetB.posX = b.record.posX;
    targetB.posY = b.record.posY;
    targetB.posZ = b.record.posZ;
    targetB.rotX = b.record.rotX;
    targetB.rotY = b.record.rotY;
    targetB.rotZ = b.record.rotZ;
    targetB.targetRefFormId = b.record.formId;
    targetB.targetCellEditorId = b.cellEditorId;

    local.doorAFormId = a.record.formId;
    local.doorBFormId = b.record.formId;
    local.aToB = MakeDestination(targetB, options.arrivalOffset);
    local.aToB.targetRefFormId = b.record.formId;
    local.bToA = MakeDestination(targetA, options.arrivalOffset);
    local.bToA.targetRefFormId = a.record.formId;

    auto* macro = new MacroCommand(QStringLiteral("Link Doors"));
    int editCount = 0;
    RefrRecord afterA = a.record;
    SetRefrXtel(afterA, MakeXtel(local.aToB));
    if (afterA != a.record) {
        macro->addCommand(new EditRecordCommand<RefrRecord>(&refs, a.index, a.record, afterA,
                                                            QStringLiteral("Link Doors")));
        ++editCount;
    }
    if (options.bidirectional) {
        RefrRecord afterB = b.record;
        SetRefrXtel(afterB, MakeXtel(local.bToA));
        if (afterB != b.record) {
            macro->addCommand(new EditRecordCommand<RefrRecord>(&refs, b.index, b.record, afterB,
                                                                QStringLiteral("Link Doors")));
            ++editCount;
        }
    }
    if (editCount == 0) {
        delete macro;
        local.ok = true;
        local.error.clear();
        if (result)
            *result = local;
        return true;
    }
    if (undoStack)
        undoStack->push(macro);
    else {
        macro->execute();
        delete macro;
    }
    local.ok = true;
    local.error.clear();
    if (result)
        *result = local;
    return true;
}

bool scatterProps(Data& data, const QString& worldspaceEditorId, float centerX, float centerY,
                  const QVector<BaseObjectRef>& props, const ScatterPropsOptions& options,
                  UndoStack* undoStack, ScatterPropsResult* result)
{
    ScatterPropsResult local;
    if (result)
        *result = local;
    auto fail = [&](const QString& message) {
        local.ok = false;
        local.error = message;
        if (result)
            *result = local;
        return false;
    };
    if (!std::isfinite(centerX) || !std::isfinite(centerY))
        return fail(QStringLiteral("scatter center must be finite"));
    if (props.isEmpty())
        return fail(QStringLiteral("at least one scatter prop base object is required"));
    if (options.count <= 0)
        return fail(QStringLiteral("scatter count must be positive"));
    if (!std::isfinite(options.radius) || options.radius <= 0.0f)
        return fail(QStringLiteral("scatter radius must be positive and finite"));
    if (!std::isfinite(options.minSpacing) || options.minSpacing < 0.0f)
        return fail(QStringLiteral("minimum spacing must be finite and non-negative"));
    if (!std::isfinite(options.minScale) || !std::isfinite(options.maxScale) || options.minScale <= 0.0f ||
        options.maxScale < options.minScale)
        return fail(QStringLiteral("scale range must be finite with 0 < min <= max"));
    if (worldspaceEditorId.trimmed().isEmpty())
        return fail(QStringLiteral("worldspace editor id is required"));

    struct ResolvedProp
    {
        quint32 formId = 0;
        QString editorId;
    };
    QVector<ResolvedProp> resolvedProps;
    for (const BaseObjectRef& ref : props) {
        ResolvedProp resolved;
        QString error;
        if (!ResolveBaseObject(data, ref, resolved.formId, resolved.editorId, &error))
            return fail(error);
        resolvedProps.append(resolved);
    }

    struct Candidate
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float yaw = 0.0f;
        float scale = 1.0f;
        int propIndex = 0;
        int cellIndex = -1; // TES5 terrain index or TES3 target index
    };

    DeterministicRng rng(options.seed);
    QVector<Candidate> candidates;
    candidates.reserve(options.count);

    if (data.currentGame() == GameFormat::Game::Morrowind) {
        QVector<Tes3CellTarget> targets;
        QString error;
        if (!CollectTes3Targets(data, worldspaceEditorId, targets, &error))
            return fail(error);
        QVector<Tes3TerrainCache> terrain;
        terrain.reserve(targets.size());
        for (const Tes3CellTarget& target : targets) {
            Tes3TerrainCache cache;
            cache.target = &target;
            if (!DecodeTes3LandHeights(data.tes3CollectionFor(NAME('LAND'))->getRecord(target.landIndex).get(),
                                       cache.heights))
                return fail(QStringLiteral("failed to decode TES3 LAND heights"));
            terrain.append(cache);
        }
        const int maxAttempts = options.count * 2000;
        int attempts = 0;
        while (candidates.size() < options.count && attempts++ < maxAttempts) {
            const double angle = rng.unit() * 2.0 * kPi;
            const float r = static_cast<float>(std::sqrt(rng.unit())) * options.radius;
            const float x = centerX + static_cast<float>(std::cos(angle)) * r;
            const float y = centerY + static_cast<float>(std::sin(angle)) * r;
            bool tooClose = false;
            for (const Candidate& existing : candidates) {
                const float dx = existing.x - x;
                const float dy = existing.y - y;
                if (options.minSpacing > 0.0f && dx * dx + dy * dy < options.minSpacing * options.minSpacing) {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose)
                continue;
            float z = 0.0f;
            const Tes3CellTarget* owner = nullptr;
            if (!SampleTes3World(terrain, x, y, z, &owner) || !owner)
                continue;
            Candidate c;
            c.x = x;
            c.y = y;
            c.z = z;
            c.yaw = static_cast<float>(rng.unit() * 2.0 * kPi);
            c.scale = options.minScale + static_cast<float>(rng.unit()) * (options.maxScale - options.minScale);
            c.propIndex = static_cast<int>(rng.next() % static_cast<quint64>(resolvedProps.size()));
            c.cellIndex = static_cast<int>(owner - targets.constData());
            candidates.append(c);
        }
        if (candidates.size() != options.count)
            return fail(QStringLiteral("could only place %1 of %2 props within radius/spacing constraints")
                            .arg(candidates.size()).arg(options.count));

        IdCollection<Tes3Record>* cells = data.tes3CollectionFor(NAME('CELL'));
        QMap<int, QPair<Tes3Record, Tes3Record>> edits;
        QVector<quint32> nextRefNums;
        nextRefNums.reserve(targets.size());
        for (const Tes3CellTarget& target : targets)
            nextRefNums.append(NextTes3RefNum(cells->getRecord(target.cellIndex).get()));
        for (const Candidate& c : candidates) {
            const Tes3CellTarget& target = targets[c.cellIndex];
            Tes3Record before = edits.contains(target.cellIndex) ? edits.value(target.cellIndex).first
                                                                 : cells->getRecord(target.cellIndex).get();
            Tes3Record after = edits.contains(target.cellIndex) ? edits.value(target.cellIndex).second : before;
            const ResolvedProp& prop = resolvedProps[c.propIndex];
            AppendTes3Ref(after, nextRefNums[c.cellIndex]++, prop.editorId, c.x, c.y, c.z, c.yaw, c.scale);
            edits.insert(target.cellIndex, {before, after});
        }
        auto* macro = new MacroCommand(QStringLiteral("Scatter Foliage / Props"));
        for (auto it = edits.constBegin(); it != edits.constEnd(); ++it) {
            macro->addCommand(new EditRecordCommand<Tes3Record>(
                cells, it.key(), it.value().first, it.value().second,
                QStringLiteral("Scatter Foliage / Props")));
        }
        // Recompute positions/heights from candidates for the result payload.
        for (const Candidate& c : candidates) {
            local.positions.append(QPointF(c.x, c.y));
            local.heights.append(c.z);
        }
        local.placedCount = candidates.size();
        if (undoStack)
            undoStack->push(macro);
        else {
            macro->execute();
            delete macro;
        }
        local.ok = true;
        local.error.clear();
        if (result)
            *result = local;
        return true;
    }

    QString error;
    const QVector<Tes5TerrainCell> terrain = CollectTes5Terrain(data, worldspaceEditorId, &error);
    if (terrain.isEmpty())
        return fail(error);
    const int maxAttempts = options.count * 2000;
    int attempts = 0;
    while (candidates.size() < options.count && attempts++ < maxAttempts) {
        const double angle = rng.unit() * 2.0 * kPi;
        const float r = static_cast<float>(std::sqrt(rng.unit())) * options.radius;
        const float x = centerX + static_cast<float>(std::cos(angle)) * r;
        const float y = centerY + static_cast<float>(std::sin(angle)) * r;
        bool tooClose = false;
        for (const Candidate& existing : candidates) {
            const float dx = existing.x - x;
            const float dy = existing.y - y;
            if (options.minSpacing > 0.0f && dx * dx + dy * dy < options.minSpacing * options.minSpacing) {
                tooClose = true;
                break;
            }
        }
        if (tooClose)
            continue;
        float z = 0.0f;
        const Tes5TerrainCell* owner = nullptr;
        if (!SampleTes5World(data, terrain, x, y, z, &owner) || !owner)
            continue;
        Candidate c;
        c.x = x;
        c.y = y;
        c.z = z;
        c.yaw = static_cast<float>(rng.unit() * 2.0 * kPi);
        c.scale = options.minScale + static_cast<float>(rng.unit()) * (options.maxScale - options.minScale);
        c.propIndex = static_cast<int>(rng.next() % static_cast<quint64>(resolvedProps.size()));
        c.cellIndex = static_cast<int>(owner - terrain.constData());
        candidates.append(c);
    }
    if (candidates.size() != options.count)
        return fail(QStringLiteral("could only place %1 of %2 props within radius/spacing constraints")
                        .arg(candidates.size()).arg(options.count));

    QVector<ScatterRefEntry> entries;
    entries.reserve(candidates.size());
    for (const Candidate& c : candidates) {
        const ResolvedProp& prop = resolvedProps[c.propIndex];
        const Tes5TerrainCell& cell = terrain[c.cellIndex];
        RefrRecord ref;
        ref.blank();
        try {
            ref.formId = data.createNewRecord(CkId::Type_Refr_, QString());
        } catch (const std::exception& e) {
            return fail(QStringLiteral("failed to allocate REFR FormID: %1").arg(QString::fromLatin1(e.what())));
        }
        ref.editorId = QStringLiteral("REFR_%1").arg(ref.formId, 8, 16, QChar('0')).toUpper();
        ref.baseId = prop.formId;
        ref.posX = c.x;
        ref.posY = c.y;
        ref.posZ = c.z;
        ref.rotX = 0.0f;
        ref.rotY = 0.0f;
        ref.rotZ = c.yaw;
        ref.scale = c.scale;
        ref.initiallyDisabled = false;
        entries.append(ScatterRefEntry{ref, cell.cellFormId});
        local.refFormIds.append(ref.formId);
        local.positions.append(QPointF(c.x, c.y));
        local.heights.append(c.z);
    }
    local.placedCount = entries.size();
    auto* command = new ScatterRefsCommand(&data, entries, QStringLiteral("Scatter Foliage / Props"));
    if (undoStack)
        undoStack->push(command);
    else {
        command->execute();
        delete command;
    }
    local.ok = true;
    local.error.clear();
    if (result)
        *result = local;
    return true;
}

bool paintRoadPath(Data& data, const QString& worldspaceEditorId, const QVector<QPointF>& controlPoints,
                   float roadWidth, float falloffWidth, bool flattenTerrain, const QString& roadLtex,
                   UndoStack* undoStack, RoadPaintResult* result)
{
    RoadPaintResult local;
    if (result)
        *result = local;
    auto fail = [&](const QString& message) {
        local.ok = false;
        local.error = message;
        if (result)
            *result = local;
        return false;
    };
    if (controlPoints.size() < 2)
        return fail(QStringLiteral("road path needs at least two control points"));
    for (const QPointF& point : controlPoints) {
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()))
            return fail(QStringLiteral("road control points must be finite"));
    }
    if (!std::isfinite(roadWidth) || !std::isfinite(falloffWidth) || roadWidth < 0.0f || falloffWidth < 0.0f)
        return fail(QStringLiteral("roadWidth and falloffWidth must be finite and non-negative"));
    if (roadWidth == 0.0f && falloffWidth == 0.0f)
        return fail(QStringLiteral("roadWidth or falloffWidth must be greater than zero"));
    if (worldspaceEditorId.trimmed().isEmpty())
        return fail(QStringLiteral("worldspace editor id is required"));

    if (data.currentGame() == GameFormat::Game::Morrowind) {
        QVector<Tes3CellTarget> targets;
        QString error;
        if (!CollectTes3Targets(data, worldspaceEditorId, targets, &error))
            return fail(error);
        int tes3RoadIndex = -1;
        if (!ResolveTes3RoadLtex(data, roadLtex, tes3RoadIndex, &error))
            return fail(error);
        IdCollection<Tes3Record>* lands = data.tes3CollectionFor(NAME('LAND'));

        int minX = std::numeric_limits<int>::max();
        int minY = std::numeric_limits<int>::max();
        int maxX = std::numeric_limits<int>::min();
        int maxY = std::numeric_limits<int>::min();
        for (const Tes3CellTarget& target : targets) {
            minX = std::min(minX, target.gridX);
            minY = std::min(minY, target.gridY);
            maxX = std::max(maxX, target.gridX);
            maxY = std::max(maxY, target.gridY);
        }
        const int cols = (maxX - minX + 1) * kTes3Quads + 1;
        const int rows = (maxY - minY + 1) * kTes3Quads + 1;
        QVector<float> global(cols * rows, 0.0f);
        QVector<QVector<float>> originalLocal;
        originalLocal.reserve(targets.size());
        for (const Tes3CellTarget& target : targets) {
            QVector<float> heights;
            if (!DecodeTes3LandHeights(lands->getRecord(target.landIndex).get(), heights))
                return fail(QStringLiteral("failed to decode TES3 LAND heights"));
            originalLocal.append(heights);
            for (int ly = 0; ly < kTes3Grid; ++ly) {
                for (int lx = 0; lx < kTes3Grid; ++lx) {
                    const int gx = (target.gridX - minX) * kTes3Quads + lx;
                    const int gy = (target.gridY - minY) * kTes3Quads + ly;
                    global[gy * cols + gx] = WorldTerrainEditor::quantizeHeight(heights[ly * kTes3Grid + lx]);
                }
            }
        }
        const auto sampleGlobal = [&](double wx, double wy, float& outHeight) -> bool {
            const double fx = (wx / kVertexStep) - static_cast<double>(minX * kTes3Quads);
            const double fy = (wy / kVertexStep) - static_cast<double>(minY * kTes3Quads);
            if (fx < 0.0 || fy < 0.0 || fx > cols - 1 || fy > rows - 1)
                return false;
            const int x0 = static_cast<int>(std::floor(fx));
            const int y0 = static_cast<int>(std::floor(fy));
            const int x1 = std::min(x0 + 1, cols - 1);
            const int y1 = std::min(y0 + 1, rows - 1);
            const float tx = static_cast<float>(fx - x0);
            const float ty = static_cast<float>(fy - y0);
            const float h00 = global[y0 * cols + x0];
            const float h10 = global[y0 * cols + x1];
            const float h01 = global[y1 * cols + x0];
            const float h11 = global[y1 * cols + x1];
            const float top = h00 + (h10 - h00) * tx;
            const float bottom = h01 + (h11 - h01) * tx;
            outHeight = top + (bottom - top) * ty;
            return true;
        };
        QVector<float> pathHeights;
        pathHeights.reserve(controlPoints.size());
        for (const QPointF& point : controlPoints) {
            float h = 0.0f;
            if (!sampleGlobal(point.x(), point.y(), h))
                return fail(QStringLiteral("road control point (%1, %2) is outside the worldspace terrain")
                                .arg(point.x()).arg(point.y()));
            pathHeights.append(h);
        }
        QVector<float> weights(cols * rows, 0.0f);
        QVector<float> targetHeights(cols * rows, 0.0f);
        for (int gy = 0; gy < rows; ++gy) {
            for (int gx = 0; gx < cols; ++gx) {
                const double wx = static_cast<double>(minX * kTes3Quads + gx) * kVertexStep;
                const double wy = static_cast<double>(minY * kTes3Quads + gy) * kVertexStep;
                float dist = 0.0f;
                float target = 0.0f;
                ProjectToPolyline(controlPoints, pathHeights, wx, wy, dist, target);
                weights[gy * cols + gx] = SmoothFalloff(dist, roadWidth, falloffWidth);
                targetHeights[gy * cols + gx] = target;
            }
        }
        QVector<float> newGlobal = global;
        if (flattenTerrain) {
            for (int i = 0; i < newGlobal.size(); ++i) {
                const float w = weights[i];
                if (w > 0.0f)
                    newGlobal[i] = global[i] + (targetHeights[i] - global[i]) * w;
                newGlobal[i] = WorldTerrainEditor::quantizeHeight(newGlobal[i]);
            }
        }

        auto* macro = new MacroCommand(QStringLiteral("Paint Road Path"));
        for (int ti = 0; ti < targets.size(); ++ti) {
            const Tes3CellTarget& target = targets[ti];
            Tes3Record before = lands->getRecord(target.landIndex).get();
            Tes3Record after = before;
            bool geometryChanged = false;
            if (flattenTerrain) {
                QVector<float> local(kTes3Grid * kTes3Grid, 0.0f);
                for (int ly = 0; ly < kTes3Grid; ++ly) {
                    for (int lx = 0; lx < kTes3Grid; ++lx) {
                        const int gx = (target.gridX - minX) * kTes3Quads + lx;
                        const int gy = (target.gridY - minY) * kTes3Quads + ly;
                        local[ly * kTes3Grid + lx] = newGlobal[gy * cols + gx];
                    }
                }
                bool changed = false;
                const QVector<float>& original = originalLocal[ti];
                for (int i = 0; i < local.size(); ++i) {
                    if (local[i] != original[i]) {
                        changed = true;
                        break;
                    }
                }
                if (changed) {
                    UpdateTes3Geometry(after, local);
                    geometryChanged = true;
                }
            }
            bool textureChanged = false;
            if (tes3RoadIndex >= 0) {
                const quint16 tileValue = static_cast<quint16>(std::min(tes3RoadIndex + 1, 65535));
                QByteArray existing;
                bool foundVtex = false;
                for (const RawSubRecord& raw : after.rawSubRecords) {
                    if (raw.name == NAME('VTEX') && raw.data.size() >= 16 * 16 * 2) {
                        existing = raw.data;
                        foundVtex = true;
                        break;
                    }
                }
                if (!foundVtex)
                    existing = QByteArray(16 * 16 * 2, '\0');
                for (int ty = 0; ty < 16; ++ty) {
                    for (int tx = 0; tx < 16; ++tx) {
                        const double worldX = static_cast<double>(target.gridX * kTes3CellSize) + tx * 512.0 + 256.0;
                        const double worldY = static_cast<double>(target.gridY * kTes3CellSize) + ty * 512.0 + 256.0;
                        float dist = 0.0f;
                        float targetH = 0.0f;
                        ProjectToPolyline(controlPoints, pathHeights, worldX, worldY, dist, targetH);
                        const float weight = SmoothFalloff(dist, roadWidth, falloffWidth);
                        if (weight <= 0.0f)
                            continue;
                        const int off = (ty * 16 + tx) * 2;
                        const quint16 old = static_cast<quint16>(quint8(existing[off])) |
                                            (static_cast<quint16>(quint8(existing[off + 1])) << 8);
                        if (old != tileValue) {
                            PutU16(existing, off, tileValue);
                            textureChanged = true;
                            ++local.paintedTileCount;
                        }
                    }
                }
                if (textureChanged) {
                    bool replaced = false;
                    for (RawSubRecord& raw : after.rawSubRecords) {
                        if (raw.name == NAME('VTEX')) {
                            raw.data = existing;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) {
                        after.rawSubRecords.append(RawSubRecord{NAME('VTEX'), existing});
                        after.loadOrder.append(NAME('VTEX'));
                    }
                }
            }
            if (!geometryChanged && !textureChanged)
                continue;
            macro->addCommand(new EditRecordCommand<Tes3Record>(
                lands, target.landIndex, before, after, QStringLiteral("Paint Road Path")));
            local.editedLandFormIds.append(before.formId);
            ++local.editedCellCount;
        }
        if (local.editedCellCount == 0) {
            delete macro;
            return fail(QStringLiteral("road path did not affect any TES3 terrain cells"));
        }
        if (undoStack)
            undoStack->push(macro);
        else {
            macro->execute();
            delete macro;
        }
        local.ok = true;
        local.error.clear();
        if (result)
            *result = local;
        return true;
    }

    QString error;
    const QVector<Tes5TerrainCell> terrain = CollectTes5Terrain(data, worldspaceEditorId, &error);
    if (terrain.isEmpty())
        return fail(error);
    quint32 roadFormId = 0;
    if (!ResolveTes5RoadLtex(data, roadLtex, roadFormId, &error))
        return fail(error);

    int minX = std::numeric_limits<int>::max();
    int minY = std::numeric_limits<int>::max();
    int maxX = std::numeric_limits<int>::min();
    int maxY = std::numeric_limits<int>::min();
    for (const Tes5TerrainCell& info : terrain) {
        minX = std::min(minX, info.gridX);
        minY = std::min(minY, info.gridY);
        maxX = std::max(maxX, info.gridX);
        maxY = std::max(maxY, info.gridY);
    }
    const int cols = (maxX - minX + 1) * kTes5Quads + 1;
    const int rows = (maxY - minY + 1) * kTes5Quads + 1;
    QVector<float> global(cols * rows, 0.0f);
    QVector<QVector<float>> originalLocal;
    originalLocal.reserve(terrain.size());
    IdCollection<LandRecord>& lands = data.getLandCollection();
    for (const Tes5TerrainCell& info : terrain) {
        QVector<float> local;
        WorldTerrainEditor::decodeLandHeights(lands.getRecord(info.landIndex).get(), local);
        originalLocal.append(local);
        for (int ly = 0; ly < kTes5Grid; ++ly) {
            for (int lx = 0; lx < kTes5Grid; ++lx) {
                const int gx = (info.gridX - minX) * kTes5Quads + lx;
                const int gy = (info.gridY - minY) * kTes5Quads + ly;
                global[gy * cols + gx] = WorldTerrainEditor::quantizeHeight(local[ly * kTes5Grid + lx]);
            }
        }
    }
    const auto sampleGlobal = [&](double wx, double wy, float& outHeight) -> bool {
        const double fx = (wx / kVertexStep) - static_cast<double>(minX * kTes5Quads);
        const double fy = (wy / kVertexStep) - static_cast<double>(minY * kTes5Quads);
        if (fx < 0.0 || fy < 0.0 || fx > cols - 1 || fy > rows - 1)
            return false;
        const int x0 = static_cast<int>(std::floor(fx));
        const int y0 = static_cast<int>(std::floor(fy));
        const int x1 = std::min(x0 + 1, cols - 1);
        const int y1 = std::min(y0 + 1, rows - 1);
        const float tx = static_cast<float>(fx - x0);
        const float ty = static_cast<float>(fy - y0);
        const float h00 = global[y0 * cols + x0];
        const float h10 = global[y0 * cols + x1];
        const float h01 = global[y1 * cols + x0];
        const float h11 = global[y1 * cols + x1];
        const float top = h00 + (h10 - h00) * tx;
        const float bottom = h01 + (h11 - h01) * tx;
        outHeight = top + (bottom - top) * ty;
        return true;
    };
    QVector<float> pathHeights;
    pathHeights.reserve(controlPoints.size());
    for (const QPointF& point : controlPoints) {
        float h = 0.0f;
        if (!sampleGlobal(point.x(), point.y(), h))
            return fail(QStringLiteral("road control point (%1, %2) is outside the worldspace terrain")
                            .arg(point.x()).arg(point.y()));
        pathHeights.append(h);
    }
    QVector<float> weights(cols * rows, 0.0f);
    QVector<float> targetHeights(cols * rows, 0.0f);
    for (int gy = 0; gy < rows; ++gy) {
        for (int gx = 0; gx < cols; ++gx) {
            const double wx = static_cast<double>(minX * kTes5Quads + gx) * kVertexStep;
            const double wy = static_cast<double>(minY * kTes5Quads + gy) * kVertexStep;
            float dist = 0.0f;
            float target = 0.0f;
            ProjectToPolyline(controlPoints, pathHeights, wx, wy, dist, target);
            weights[gy * cols + gx] = SmoothFalloff(dist, roadWidth, falloffWidth);
            targetHeights[gy * cols + gx] = target;
        }
    }
    QVector<float> newGlobal = global;
    if (flattenTerrain) {
        for (int i = 0; i < newGlobal.size(); ++i) {
            const float w = weights[i];
            if (w > 0.0f)
                newGlobal[i] = global[i] + (targetHeights[i] - global[i]) * w;
            newGlobal[i] = WorldTerrainEditor::quantizeHeight(newGlobal[i]);
        }
    }

    QVector<TerrainCellEdit> edits;
    for (int ti = 0; ti < terrain.size(); ++ti) {
        const Tes5TerrainCell& info = terrain[ti];
        const LandRecord& before = lands.getRecord(info.landIndex).get();
        LandRecord after = before;
        bool heightChanged = false;
        if (flattenTerrain) {
            QVector<float> local = ExtractLandCellGrid(newGlobal, cols, minX, minY, info.gridX, info.gridY,
                                                       kTes5Quads);
            heightChanged = local != originalLocal[ti];
            if (heightChanged)
                WorldTerrainEditor::encodeLandHeights(after, local, before.baseHeight, true);
        }
        bool textureChanged = false;
        if (roadFormId != 0) {
            for (int quadrant = 0; quadrant < 4; ++quadrant) {
                const int qx = (quadrant & 1) ? 16 : 0;
                const int qy = (quadrant & 2) ? 16 : 0;
                QVector<QPair<quint16, float>> samples;
                for (int ly = 0; ly < 17; ++ly) {
                    for (int lx = 0; lx < 17; ++lx) {
                        const int gx = (info.gridX - minX) * kTes5Quads + qx + lx;
                        const int gy = (info.gridY - minY) * kTes5Quads + qy + ly;
                        const float w = weights[gy * cols + gx];
                        if (w > 1.0e-4f) {
                            const quint16 pos = static_cast<quint16>(ly * 17 + lx);
                            samples.append({pos, w});
                        }
                    }
                }
                if (samples.isEmpty())
                    continue;
                const bool hadBase = HasLandBaseTexture(after, quadrant);
                const int beforePainted = local.paintedTileCount;
                PaintTes5RoadLayer(after, quadrant, roadFormId, samples, local.paintedTileCount);
                if (local.paintedTileCount != beforePainted || !hadBase)
                    textureChanged = true;
            }
        }
        if (!heightChanged && !textureChanged)
            continue;
        TerrainCellEdit edit;
        edit.collectionIndex = info.landIndex;
        edit.gridX = info.gridX;
        edit.gridY = info.gridY;
        edit.before = before;
        edit.after = after;
        if (edit.before != edit.after)
            edits.append(std::move(edit));
    }
    if (edits.isEmpty())
        return fail(QStringLiteral("road path did not affect any terrain cells"));
    for (const TerrainCellEdit& edit : edits)
        local.editedLandFormIds.append(edit.before.formId);
    local.editedCellCount = edits.size();
    auto* command = new TerrainStrokeCommand(&data, edits, QStringLiteral("Paint Road Path"));
    if (undoStack)
        undoStack->push(command);
    else {
        command->execute();
        delete command;
    }
    local.ok = true;
    local.error.clear();
    if (result)
        *result = local;
    return true;
}
