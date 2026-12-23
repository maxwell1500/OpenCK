#ifndef OPENCK_TERRAINEDIT_HPP
#define OPENCK_TERRAINEDIT_HPP

// OpenCK v3.0 M25: seam-aware world terrain sculpting, border stitching and
// undo/redo for TES4/TES5 LAND records. Pure model layer (no UI widgets).

#include "command.hpp"
#include "../../../libs/files/esm/landrecord.hpp"

#include <QHash>
#include <QString>
#include <QVector>

class Data;
class UndoStack;

enum class TerrainBrushOperation
{
    Raise,
    Lower,
    Flatten,
    Smooth,
};

// Before/after snapshot for one edited LAND record. collectionIndex points into
// Data::getLandCollection(); undo restores full record state, not just heights.
struct TerrainCellEdit
{
    int collectionIndex = -1;
    int gridX = 0;
    int gridY = 0;
    LandRecord before;
    LandRecord after;
};

// Undoable stroke covering the sculpted cell and every neighbour whose shared
// border/corner vertices were stitched to match.
class TerrainStrokeCommand : public Command
{
public:
    TerrainStrokeCommand(Data* data, QVector<TerrainCellEdit> edits,
                         const QString& description = QStringLiteral("Sculpt Terrain"));
    bool hasChanges() const;
    void execute() override;
    void undo() override;
    QString name() const override;

private:
    Data* mData = nullptr;
    QVector<TerrainCellEdit> mEdits;
    QString mName;
};

// World-space terrain editor over the LAND records belonging to one TES4/TES5
// worldspace. It samples a shared global vertex grid so brushes crossing cell
// borders update every owning cell at once and shared edges stay identical.
class WorldTerrainEditor
{
public:
    static constexpr int kLandSize = 33;
    static constexpr int kCellQuads = 32;
    static constexpr float kVertexStepGameUnits = 128.0f; // 4096 / 32

    explicit WorldTerrainEditor(Data& data, const QString& worldspaceEditorId = QString());

    bool isValid() const { return !mCells.isEmpty(); }
    int cellCount() const { return mCells.size(); }
    bool isStroking() const { return mInStroke; }
    QVector<QPair<int, int>> cellGrids() const;
    QVector<float> cellHeights(int gridX, int gridY, bool* ok = nullptr) const;

    void beginStroke();
    bool applyBrush(int gridX, int gridY, float localX, float localY, TerrainBrushOperation op,
                    int radius, float strength, float flattenTarget = 0.0f);
    bool commitStroke(UndoStack* stack = nullptr,
                      const QString& description = QStringLiteral("Sculpt Terrain"));
    void cancelStroke();

    // Shared codec helpers (quantise to 8-unit VHGT step before encoding).
    static float quantizeHeight(float height);
    static void decodeLandHeights(const LandRecord& land, QVector<float>& out);
    static void recomputeNormals(LandRecord& land, const QVector<float>& heights);
    static void encodeLandHeights(LandRecord& land, const QVector<float>& heights, float baseHeight,
                                  bool updateNormals = true);

    static quint64 gridKey(int gridX, int gridY)
    {
        return (quint64(quint32(gridX)) << 32) | quint32(gridY);
    }
    static QHash<quint64, LandRecord> snapshotNeighborhood(Data& data, int gridX, int gridY, int margin = 1);
    // Computes before/after edits for the edited cell plus adjacent cells whose
    // shared edges/corners must be rewritten; does not mutate Data itself.
    static QVector<TerrainCellEdit> stitchCellToNeighbors(Data& data, const LandRecord& editedCell,
                                                          int gridX, int gridY,
                                                          const QHash<quint64, LandRecord>& beforeStates);
    static QVector<TerrainCellEdit> editsForGlobalHeightmap(Data& data, const QVector<QPair<int, int>>& grids,
                                                            const QVector<float>& globalHeights,
                                                            int globalColumns, int originGridX, int originGridY,
                                                            float baseHeight);

private:
    struct Cell
    {
        int collectionIndex = -1;
        int gridX = 0;
        int gridY = 0;
        QVector<float> before;
        QVector<float> heights;
        LandRecord beforeRecord;
    };

    static int findCellIndex(const QVector<Cell>& cells, const QHash<quint64, int>& byGrid, int gridX, int gridY);
    static bool readGlobalHeight(const QVector<Cell>& cells, const QHash<quint64, int>& byGrid, int gx, int gy,
                                 float& out);
    static void writeGlobalHeight(QVector<Cell>& cells, const QHash<quint64, int>& byGrid, int gx, int gy, float value);

    Data* mData = nullptr;
    QVector<Cell> mCells;
    QHash<quint64, int> mCellByGrid;
    bool mInStroke = false;
};

#endif // OPENCK_TERRAINEDIT_HPP
