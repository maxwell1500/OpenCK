#include "terrainedit.hpp"

#include "../world/data.hpp"
#include "../world/idcollection.hpp"
#include "../world/record.hpp"
#include "undostack.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr int kLandSize = WorldTerrainEditor::kLandSize;
constexpr int kQuads = WorldTerrainEditor::kCellQuads;
constexpr float kHeightStep = 8.0f;

int floorDiv(int value, int divisor)
{
    int q = value / divisor;
    int r = value % divisor;
    if (r != 0 && ((r < 0) != (divisor < 0)))
        --q;
    return q;
}

} // namespace

TerrainStrokeCommand::TerrainStrokeCommand(Data* data, QVector<TerrainCellEdit> edits, const QString& description)
    : mData(data), mEdits(std::move(edits)), mName(description.isEmpty() ? QStringLiteral("Sculpt Terrain") : description)
{
}

bool TerrainStrokeCommand::hasChanges() const
{
    for (const TerrainCellEdit& edit : mEdits) {
        if (edit.before != edit.after)
            return true;
    }
    return false;
}

void TerrainStrokeCommand::execute()
{
    if (!mData)
        return;
    IdCollection<LandRecord>& collection = mData->getLandCollection();
    for (const TerrainCellEdit& edit : mEdits) {
        if (edit.collectionIndex < 0 || edit.collectionIndex >= collection.size())
            continue;
        collection.getRecord(edit.collectionIndex).setModified(edit.after);
    }
}

void TerrainStrokeCommand::undo()
{
    if (!mData)
        return;
    IdCollection<LandRecord>& collection = mData->getLandCollection();
    for (const TerrainCellEdit& edit : mEdits) {
        if (edit.collectionIndex < 0 || edit.collectionIndex >= collection.size())
            continue;
        collection.getRecord(edit.collectionIndex).setModified(edit.before);
    }
}

QString TerrainStrokeCommand::name() const
{
    return mName;
}

WorldTerrainEditor::WorldTerrainEditor(Data& data, const QString& worldspaceEditorId)
{
    mData = &data;
    IdCollection<LandRecord>& landCollection = data.getLandCollection();

    auto addCell = [&](int gridX, int gridY) {
        const quint64 key = gridKey(gridX, gridY);
        if (mCellByGrid.contains(key))
            return;
        for (int i = 0; i < landCollection.size(); ++i) {
            const Record<LandRecord>& rec = landCollection.getRecord(i);
            if (rec.isDeleted())
                continue;
            const LandRecord& land = rec.get();
            if (land.cellX != gridX || land.cellY != gridY)
                continue;
            Cell cell;
            cell.collectionIndex = i;
            cell.gridX = gridX;
            cell.gridY = gridY;
            decodeLandHeights(land, cell.heights);
            cell.before = cell.heights;
            cell.beforeRecord = land;
            mCellByGrid.insert(key, mCells.size());
            mCells.append(std::move(cell));
            return;
        }
    };

    if (!worldspaceEditorId.isEmpty()) {
        const IdCollection<WorldspaceRecord>& worlds = data.getWorldspaceCollection();
        quint32 worldspaceId = 0;
        for (int i = 0; i < worlds.size(); ++i) {
            if (worlds.getRecord(i).get().editorId.compare(worldspaceEditorId, Qt::CaseInsensitive) == 0) {
                worldspaceId = worlds.getRecord(i).get().formId;
                break;
            }
        }
        if (worldspaceId != 0) {
            const QVector<quint32> cellIds = data.cellsInWorldspace(worldspaceId);
            for (quint32 cellId : cellIds) {
                const CellRecord* cell = data.cellByFormId(cellId);
                if (!cell || (cell->flags & 1u) != 0)
                    continue;
                addCell(static_cast<qint32>(cell->cellX), static_cast<qint32>(cell->cellY));
            }
        }
    } else {
        for (int i = 0; i < landCollection.size(); ++i) {
            const Record<LandRecord>& rec = landCollection.getRecord(i);
            if (rec.isDeleted())
                continue;
            addCell(rec.get().cellX, rec.get().cellY);
        }
    }
}

QVector<QPair<int, int>> WorldTerrainEditor::cellGrids() const
{
    QVector<QPair<int, int>> out;
    out.reserve(mCells.size());
    for (const Cell& cell : mCells)
        out.append({cell.gridX, cell.gridY});
    return out;
}

QVector<float> WorldTerrainEditor::cellHeights(int gridX, int gridY, bool* ok) const
{
    if (ok)
        *ok = false;
    const auto it = mCellByGrid.constFind(gridKey(gridX, gridY));
    if (it == mCellByGrid.constEnd() || it.value() < 0 || it.value() >= mCells.size())
        return {};
    if (ok)
        *ok = true;
    return mCells[it.value()].heights;
}

void WorldTerrainEditor::beginStroke()
{
    if (!mData)
        return;
    const IdCollection<LandRecord>& collection = mData->getLandCollection();
    for (Cell& cell : mCells) {
        if (cell.collectionIndex < 0 || cell.collectionIndex >= collection.size())
            continue;
        const LandRecord& current = collection.getRecord(cell.collectionIndex).get();
        cell.beforeRecord = current;
        decodeLandHeights(current, cell.before);
        cell.heights = cell.before;
    }
    mInStroke = true;
}

void WorldTerrainEditor::cancelStroke()
{
    for (Cell& cell : mCells)
        cell.heights = cell.before;
    mInStroke = false;
}

int WorldTerrainEditor::findCellIndex(const QVector<Cell>& cells, const QHash<quint64, int>& byGrid, int gridX,
                                      int gridY)
{
    Q_UNUSED(cells);
    const auto it = byGrid.constFind(gridKey(gridX, gridY));
    return it == byGrid.constEnd() ? -1 : it.value();
}

bool WorldTerrainEditor::readGlobalHeight(const QVector<Cell>& cells, const QHash<quint64, int>& byGrid, int gx,
                                          int gy, float& out)
{
    const int baseCellX = floorDiv(gx, kQuads);
    const int baseCellY = floorDiv(gy, kQuads);
    const int candidatesX[2] = {baseCellX, baseCellX - 1};
    const int candidatesY[2] = {baseCellY, baseCellY - 1};
    for (int iy = 0; iy < 2; ++iy) {
        for (int ix = 0; ix < 2; ++ix) {
            const int cx = candidatesX[ix];
            const int cy = candidatesY[iy];
            const int index = findCellIndex(cells, byGrid, cx, cy);
            if (index < 0)
                continue;
            const int lx = gx - cx * kQuads;
            const int ly = gy - cy * kQuads;
            if (lx < 0 || lx > kQuads || ly < 0 || ly > kQuads)
                continue;
            const Cell& cell = cells[index];
            if (cell.heights.size() != kLandSize * kLandSize)
                continue;
            out = cell.heights[ly * kLandSize + lx];
            return true;
        }
    }
    return false;
}

void WorldTerrainEditor::writeGlobalHeight(QVector<Cell>& cells, const QHash<quint64, int>& byGrid, int gx, int gy,
                                           float value)
{
    const int baseCellX = floorDiv(gx, kQuads);
    const int baseCellY = floorDiv(gy, kQuads);
    const int candidatesX[2] = {baseCellX, baseCellX - 1};
    const int candidatesY[2] = {baseCellY, baseCellY - 1};
    for (int iy = 0; iy < 2; ++iy) {
        for (int ix = 0; ix < 2; ++ix) {
            const int cx = candidatesX[ix];
            const int cy = candidatesY[iy];
            const int index = findCellIndex(cells, byGrid, cx, cy);
            if (index < 0)
                continue;
            const int lx = gx - cx * kQuads;
            const int ly = gy - cy * kQuads;
            if (lx < 0 || lx > kQuads || ly < 0 || ly > kQuads)
                continue;
            Cell& cell = cells[index];
            if (cell.heights.size() != kLandSize * kLandSize)
                continue;
            cell.heights[ly * kLandSize + lx] = value;
        }
    }
}

bool WorldTerrainEditor::applyBrush(int gridX, int gridY, float localX, float localY, TerrainBrushOperation op,
                                    int radius, float strength, float flattenTarget)
{
    if (!mInStroke || mCells.isEmpty() || radius <= 0)
        return false;
    if (findCellIndex(mCells, mCellByGrid, gridX, gridY) < 0)
        return false;
    if (!std::isfinite(localX) || !std::isfinite(localY) || !std::isfinite(strength) ||
        !std::isfinite(flattenTarget))
        return false;

    const float centerX = static_cast<float>(gridX * kQuads) + localX;
    const float centerY = static_cast<float>(gridY * kQuads) + localY;
    const int minGx = static_cast<int>(std::floor(centerX - radius));
    const int maxGx = static_cast<int>(std::ceil(centerX + radius));
    const int minGy = static_cast<int>(std::floor(centerY - radius));
    const int maxGy = static_cast<int>(std::ceil(centerY + radius));

    struct Pending {
        int gx;
        int gy;
        float height;
    };
    QVector<Pending> pending;
    bool changed = false;

    for (int gy = minGy; gy <= maxGy; ++gy) {
        for (int gx = minGx; gx <= maxGx; ++gx) {
            float current = 0.0f;
            if (!readGlobalHeight(mCells, mCellByGrid, gx, gy, current))
                continue;
            const float dx = static_cast<float>(gx) - centerX;
            const float dy = static_cast<float>(gy) - centerY;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist > static_cast<float>(radius))
                continue;
            float factor = 1.0f - dist / static_cast<float>(radius);
            factor = factor * factor;
            if (factor <= 0.0f)
                continue;

            float next = current;
            switch (op) {
            case TerrainBrushOperation::Raise:
                next = current + strength * factor * 0.1f;
                break;
            case TerrainBrushOperation::Lower:
                next = current - strength * factor * 0.1f;
                break;
            case TerrainBrushOperation::Flatten:
                next = current + (flattenTarget - current) * factor;
                break;
            case TerrainBrushOperation::Smooth: {
                float sum = 0.0f;
                int count = 0;
                for (int sy = -1; sy <= 1; ++sy) {
                    for (int sx = -1; sx <= 1; ++sx) {
                        float sample = current;
                        if (readGlobalHeight(mCells, mCellByGrid, gx + sx, gy + sy, sample)) {
                            sum += sample;
                            ++count;
                        }
                    }
                }
                const float average = count > 0 ? sum / static_cast<float>(count) : current;
                next = current + (average - current) * factor * 0.5f;
                break;
            }
            }
            if (next != current) {
                pending.append({gx, gy, next});
                changed = true;
            }
        }
    }

    for (const Pending& item : pending)
        writeGlobalHeight(mCells, mCellByGrid, item.gx, item.gy, item.height);
    return changed;
}

bool WorldTerrainEditor::commitStroke(UndoStack* stack, const QString& description)
{
    if (!mInStroke || !mData)
        return false;
    QVector<TerrainCellEdit> edits;
    for (const Cell& cell : mCells) {
        if (cell.heights == cell.before || cell.heights.size() != kLandSize * kLandSize)
            continue;
        TerrainCellEdit edit;
        edit.collectionIndex = cell.collectionIndex;
        edit.gridX = cell.gridX;
        edit.gridY = cell.gridY;
        edit.before = cell.beforeRecord;
        edit.after = cell.beforeRecord;
        encodeLandHeights(edit.after, cell.heights, cell.beforeRecord.baseHeight, true);
        edits.append(std::move(edit));
    }
    mInStroke = false;
    if (edits.isEmpty())
        return false;
    auto* command = new TerrainStrokeCommand(mData, edits, description);
    if (stack) {
        stack->push(command);
    } else {
        command->execute();
        delete command;
    }
    return true;
}

float WorldTerrainEditor::quantizeHeight(float height)
{
    if (!std::isfinite(height))
        return 0.0f;
    return std::round(height / kHeightStep) * kHeightStep;
}

void WorldTerrainEditor::decodeLandHeights(const LandRecord& land, QVector<float>& out)
{
    out.resize(kLandSize * kLandSize);
    if (!land.hasHeightData) {
        out.fill(land.baseHeight);
        return;
    }
    float decoded[kLandSize][kLandSize];
    land.getDecodedHeights(decoded);
    for (int y = 0; y < kLandSize; ++y)
        for (int x = 0; x < kLandSize; ++x)
            out[y * kLandSize + x] = decoded[y][x];
}

void WorldTerrainEditor::recomputeNormals(LandRecord& land, const QVector<float>& heights)
{
    if (heights.size() != kLandSize * kLandSize)
        return;
    for (int y = 0; y < kLandSize; ++y) {
        for (int x = 0; x < kLandSize; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(kLandSize - 1, x + 1);
            const int ym = std::max(0, y - 1);
            const int yp = std::min(kLandSize - 1, y + 1);
            const float dhdx = (heights[y * kLandSize + xp] - heights[y * kLandSize + xm]) /
                               (static_cast<float>(xp - xm) * kVertexStepGameUnits);
            const float dhdy = (heights[yp * kLandSize + x] - heights[ym * kLandSize + x]) /
                               (static_cast<float>(yp - ym) * kVertexStepGameUnits);
            const float nx = -dhdx;
            const float ny = -dhdy;
            const float nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            const float inv = len > 1.0e-8f ? 127.0f / len : 127.0f;
            land.normalData[y][x].nx = static_cast<qint8>(std::clamp(std::lround(nx * inv), -127L, 127L));
            land.normalData[y][x].ny = static_cast<qint8>(std::clamp(std::lround(ny * inv), -127L, 127L));
            land.normalData[y][x].nz = static_cast<qint8>(std::clamp(std::lround(nz * inv), 1L, 127L));
        }
    }
    land.hasNormalData = true;
}

void WorldTerrainEditor::encodeLandHeights(LandRecord& land, const QVector<float>& heights, float baseHeight,
                                           bool updateNormals)
{
    if (heights.size() != kLandSize * kLandSize)
        return;
    QVector<float> quantized(heights.size());
    for (int i = 0; i < heights.size(); ++i)
        quantized[i] = quantizeHeight(heights[i]);
    float array[kLandSize][kLandSize];
    for (int y = 0; y < kLandSize; ++y)
        for (int x = 0; x < kLandSize; ++x)
            array[y][x] = quantized[y * kLandSize + x];
    const float base = quantizeHeight(baseHeight);
    land.baseHeight = base;
    land.setFromDecodedHeights(base, array);
    land.hasHeightData = true;
    if (land.heightExtra.isEmpty())
        land.heightExtra = QByteArray(3, '\0');
    if (updateNormals)
        recomputeNormals(land, quantized);
}

QHash<quint64, LandRecord> WorldTerrainEditor::snapshotNeighborhood(Data& data, int gridX, int gridY, int margin)
{
    QHash<quint64, LandRecord> out;
    IdCollection<LandRecord>& collection = data.getLandCollection();
    for (int i = 0; i < collection.size(); ++i) {
        const Record<LandRecord>& rec = collection.getRecord(i);
        if (rec.isDeleted())
            continue;
        const LandRecord& land = rec.get();
        if (std::abs(land.cellX - gridX) <= margin && std::abs(land.cellY - gridY) <= margin)
            out.insert(gridKey(land.cellX, land.cellY), land);
    }
    return out;
}

QVector<TerrainCellEdit> WorldTerrainEditor::stitchCellToNeighbors(Data& data, const LandRecord& editedCell,
                                                                  int gridX, int gridY,
                                                                  const QHash<quint64, LandRecord>& beforeStates)
{
    QVector<TerrainCellEdit> edits;
    IdCollection<LandRecord>& collection = data.getLandCollection();

    auto findLandIndex = [&](int cx, int cy) -> int {
        for (int i = 0; i < collection.size(); ++i) {
            const Record<LandRecord>& rec = collection.getRecord(i);
            if (rec.isDeleted())
                continue;
            const LandRecord& land = rec.get();
            if (land.cellX == cx && land.cellY == cy)
                return i;
        }
        return -1;
    };

    QVector<float> editedHeights;
    decodeLandHeights(editedCell, editedHeights);
    for (float& h : editedHeights)
        h = quantizeHeight(h);
    LandRecord editedAfter = editedCell;
    encodeLandHeights(editedAfter, editedHeights, editedCell.baseHeight, true);
    editedAfter.cellX = gridX;
    editedAfter.cellY = gridY;

    const int editedIndex = findLandIndex(gridX, gridY);
    if (editedIndex >= 0) {
        const quint64 editedKey = gridKey(gridX, gridY);
        const auto beforeIt = beforeStates.constFind(editedKey);
        const LandRecord before = beforeIt != beforeStates.constEnd() ? beforeIt.value()
                                                                      : collection.getRecord(editedIndex).get();
        TerrainCellEdit edit;
        edit.collectionIndex = editedIndex;
        edit.gridX = gridX;
        edit.gridY = gridY;
        edit.before = before;
        edit.after = editedAfter;
        edits.append(std::move(edit));
    }

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0)
                continue;
            const int nx = gridX + dx;
            const int ny = gridY + dy;
            const quint64 neighborKey = gridKey(nx, ny);
            const auto beforeIt = beforeStates.constFind(neighborKey);
            if (beforeIt == beforeStates.constEnd())
                continue;
            const int neighborIndex = findLandIndex(nx, ny);
            if (neighborIndex < 0)
                continue;
            LandRecord after = beforeIt.value();
            QVector<float> neighborHeights;
            decodeLandHeights(after, neighborHeights);
            bool changed = false;
            for (int ly = 0; ly < kLandSize; ++ly) {
                for (int lx = 0; lx < kLandSize; ++lx) {
                    const int gx = nx * kQuads + lx;
                    const int gy = ny * kQuads + ly;
                    const int ex = gx - gridX * kQuads;
                    const int ey = gy - gridY * kQuads;
                    if (ex < 0 || ex > kQuads || ey < 0 || ey > kQuads)
                        continue;
                    const float target = editedHeights[ey * kLandSize + ex];
                    if (neighborHeights[ly * kLandSize + lx] != target) {
                        neighborHeights[ly * kLandSize + lx] = target;
                        changed = true;
                    }
                }
            }
            if (!changed)
                continue;
            encodeLandHeights(after, neighborHeights, after.baseHeight, true);
            TerrainCellEdit edit;
            edit.collectionIndex = neighborIndex;
            edit.gridX = nx;
            edit.gridY = ny;
            edit.before = beforeIt.value();
            edit.after = after;
            edits.append(std::move(edit));
        }
    }
    return edits;
}

QVector<TerrainCellEdit> WorldTerrainEditor::editsForGlobalHeightmap(
    Data& data, const QVector<QPair<int, int>>& grids, const QVector<float>& globalHeights, int globalColumns,
    int originGridX, int originGridY, float baseHeight)
{
    QVector<TerrainCellEdit> edits;
    IdCollection<LandRecord>& collection = data.getLandCollection();
    const float base = quantizeHeight(baseHeight);
    for (const QPair<int, int>& grid : grids) {
        int collectionIndex = -1;
        for (int i = 0; i < collection.size(); ++i) {
            const Record<LandRecord>& rec = collection.getRecord(i);
            if (rec.isDeleted())
                continue;
            if (rec.get().cellX == grid.first && rec.get().cellY == grid.second) {
                collectionIndex = i;
                break;
            }
        }
        if (collectionIndex < 0)
            continue;
        const LandRecord& before = collection.getRecord(collectionIndex).get();
        TerrainCellEdit edit;
        edit.collectionIndex = collectionIndex;
        edit.gridX = grid.first;
        edit.gridY = grid.second;
        edit.before = before;
        edit.after = before;
        QVector<float> local(kLandSize * kLandSize, 0.0f);
        for (int ly = 0; ly < kLandSize; ++ly) {
            for (int lx = 0; lx < kLandSize; ++lx) {
                const int gx = (grid.first - originGridX) * kQuads + lx;
                const int gy = (grid.second - originGridY) * kQuads + ly;
                if (gx >= 0 && gy >= 0 && gx < globalColumns && gy * globalColumns + gx < globalHeights.size())
                    local[ly * kLandSize + lx] = quantizeHeight(globalHeights[gy * globalColumns + gx]);
            }
        }
        encodeLandHeights(edit.after, local, base, true);
        edits.append(std::move(edit));
    }
    return edits;
}
