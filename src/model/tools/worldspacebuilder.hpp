#ifndef OPENCK_WORLDSPACEBUILDER_HPP
#define OPENCK_WORLDSPACEBUILDER_HPP

// OpenCK v3.0 M25: testable New Worldspace builder and multi-cell heightmap
// importer for TES5/Skyrim SE (33x33 LAND, 4096-unit exterior cells) and
// TES3/Morrowind (65x65 LAND, 8192-unit exterior cells).

#include <QByteArray>
#include <QImage>
#include <QPair>
#include <QString>
#include <QVector>

class Data;
class UndoStack;

enum class WorldspaceFormat
{
    Tes5SkyrimSe,
    Tes3Morrowind,
    Fallout4,   // 33x33 LAND, 4096-unit exterior cells (FO4 WRLD/CELL)
    Starfield,  // 4096-unit exterior cell grid (CE2 worldspace authoring)
};

enum class StarterHeightProfile
{
    Flat,
    GentleHills,
};

struct NewWorldspaceOptions
{
    QString editorId;
    QString displayName;
    WorldspaceFormat format = WorldspaceFormat::Tes5SkyrimSe;
    int gridSize = 3; // N x N, 1..5
    float baseGroundHeight = 0.0f; // game units
    float waterHeight = 0.0f;      // game units
    QString defaultGroundLtex;     // TES5: LTEX editor id; TES3: numeric LTEX index
    StarterHeightProfile profile = StarterHeightProfile::Flat;
};

struct NewWorldspaceResult
{
    bool ok = false;
    QString error;
    quint32 worldspaceFormId = 0; // 0 for TES3 (no WRLD record)
    int gridSize = 0;
    int firstGridX = 0;
    int firstGridY = 0;
    QVector<quint32> cellFormIds;
    QVector<quint32> landFormIds;
    QVector<QPair<int, int>> cellGrids;
};

class WorldspaceBuilder
{
public:
    static bool createWorldspace(Data& data, const NewWorldspaceOptions& options,
                                 NewWorldspaceResult* result = nullptr);

    // Import a grayscale/RGB image (PNG/BMP/gray via QImage) or a 16-bit
    // little-endian raw heightmap across the worldspace's exterior LAND grid.
    // Heights are bilinearly sampled on the shared global vertex grid and
    // quantised to the VHGT 8-unit step, so adjacent LAND borders are identical.
    static bool importHeightmapImage(Data& data, const QString& worldspaceEditorId, const QImage& image,
                                     float minHeight, float maxHeight, UndoStack* undoStack = nullptr,
                                     QString* error = nullptr);
    static bool importHeightmapRaw16(Data& data, const QString& worldspaceEditorId,
                                     const QByteArray& rawLittleEndian, int width, int height,
                                     float minHeight, float maxHeight, UndoStack* undoStack = nullptr,
                                     QString* error = nullptr);
    static bool importHeightmapFile(Data& data, const QString& worldspaceEditorId, const QString& filePath,
                                    bool raw16, int rawWidth, int rawHeight, float minHeight, float maxHeight,
                                    UndoStack* undoStack = nullptr, QString* error = nullptr);

    static QVector<float> sampleImageNormalized(const QImage& image, int outWidth, int outHeight,
                                                QString* error = nullptr);
    static QVector<float> sampleRaw16Normalized(const QByteArray& raw, int width, int height, int outWidth,
                                                int outHeight, QString* error = nullptr);
    static QVector<float> starterGlobalHeights(const NewWorldspaceOptions& options, int columns);
};

#endif // OPENCK_WORLDSPACEBUILDER_HPP
