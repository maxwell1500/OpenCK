#ifndef OPENCK_PROCEDURALLANDSCAPE_HPP
#define OPENCK_PROCEDURALLANDSCAPE_HPP

// OpenCK v4.0 M42: Procedural Landscape Generator.
// Pure model layer (zero UI widgets): seeded multi-octave fBm + ridged
// multifractal heightfield synthesis, hydraulic-lite & thermal erosion,
// auto-river / coastal-island shaping, biome vertex-color & slope/elevation
// ground-texture painting, auto-POI selection + road carving, filtered
// foliage/prop scattering, and instant walkable NavMesh baking.
// Supports both TES5/Skyrim SE (33x33 LAND, 4096-unit cells) and
// TES3/Morrowind (65x65 LAND, 8192-unit cells) with exact seam-free borders
// and atomic UndoStack support.

#include "worldauthoring.hpp"
#include "worldspacebuilder.hpp"

#include <QPointF>
#include <QString>
#include <QVector>

class Data;
class UndoStack;

enum class ProceduralBiome
{
    TemperateValley,
    AlpinePeaks,
    DesertAshland,
    CoastalIsland,
};

struct ProceduralLandscapeOptions
{
    QString worldspaceEditorId;
    QString displayName;
    WorldspaceFormat format = WorldspaceFormat::Tes5SkyrimSe;
    int gridSize = 3; // N x N, 1..5 (used when creating a new worldspace)
    bool createWorldspaceIfMissing = true;

    ProceduralBiome biome = ProceduralBiome::TemperateValley;
    quint64 seed = 42;
    float baseGroundHeight = 160.0f; // game units
    float waterHeight = 0.0f;        // game units
    float elevationScale = 1.0f;     // multiplier on biome relief (0.25..2.5)
    int erosionIterations = 6;       // 0..24 hydraulic-lite + thermal passes
    bool carveRiverOrCoast = true;

    // Auto-POI & road generation between clearings.
    bool generateRoad = true;
    float roadWidth = 224.0f;
    float roadFalloff = 192.0f;

    // Optional terrain textures (TES5: LTEX Editor ID or FormID; TES3: LTEX index or Editor ID).
    QString defaultGroundLtex;
    QString roadLtex;
    QString cliffLtex;
    QString accentLtex; // snow on high peaks / sand along shores

    // Optional filtered prop/foliage scatter (avoids water, cliffs, road, and POI pads).
    bool scatterFoliage = true;
    int scatterCount = 36;
    float scatterMinSpacing = 192.0f;
    float scatterMinScale = 0.85f;
    float scatterMaxScale = 1.20f;
    QVector<BaseObjectRef> scatterProps;

    // Instant walkable NavMesh bake over the generated terrain.
    bool bakeNavMesh = true;
};

struct ProceduralHeightfield
{
    int columns = 0;
    int rows = 0;
    float originWorldX = 0.0f;
    float originWorldY = 0.0f;
    float vertexStep = 128.0f; // both TES5 (4096/32) and TES3 (8192/64) are 128 game units
    QVector<float> heights;    // columns * rows, quantized to 8-unit VHGT steps
    QVector<quint8> colorsRgb; // columns * rows * 3 (biome-shaded VCLR)
    QVector<float> slopes;     // columns * rows (rise/run gradient magnitude)
    QVector<float> riverMask;  // columns * rows (0..1, 1 = riverbed / submerged coast)
    QVector<QPointF> poiLocations;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
};

struct ProceduralLandscapeResult
{
    bool ok = false;
    QString error;
    bool createdWorldspace = false;
    quint32 worldspaceFormId = 0;
    int gridSize = 0;
    int cellsModified = 0;
    float minHeight = 0.0f;
    float maxHeight = 0.0f;
    QVector<QPair<int, int>> cellGrids;
    QVector<quint32> cellFormIds;
    QVector<QPointF> poiLocations;
    QVector<QPointF> roadControlPoints;
    int roadEditedCells = 0;
    int roadPaintedTiles = 0;
    int scatteredPropCount = 0;
    QVector<quint32> scatteredRefFormIds;
    int navMeshTriangleCount = 0;
    double navMeshWalkableArea = 0.0;
};

class ProceduralLandscapeGenerator
{
public:
    static QString biomeName(ProceduralBiome biome);

    // Pure deterministic heightfield synthesis (no Data mutation).
    static ProceduralHeightfield synthesizeHeightfield(int columns, int rows, float originWorldX,
                                                       float originWorldY,
                                                       const ProceduralLandscapeOptions& options);

    // Generate or overwrite a TES5/TES3 worldspace with procedural terrain,
    // vertex colors, optional slope/elevation textures, auto-POIs, auto-road,
    // filtered prop scatter, and optional instant NavMesh bake.
    static bool generate(Data& data, const ProceduralLandscapeOptions& options,
                         UndoStack* undoStack = nullptr,
                         ProceduralLandscapeResult* result = nullptr);

    // Instant walkable NavMesh bake over a synthesized heightfield (excluding
    // triangles submerged below waterHeight).
    static bool bakeWorldNavMesh(const ProceduralHeightfield& field, float waterHeight,
                                 int* outTriangleCount, double* outWalkableArea);
};

#endif // OPENCK_PROCEDURALLANDSCAPE_HPP
