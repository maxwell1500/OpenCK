#ifndef PROCEDURALTEXTURES_HPP
#define PROCEDURALTEXTURES_HPP

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

/// Pure C++, zero-retail procedural generator for seamlessly tileable terrain
/// diffuse and Sobel tangent-space normal maps in uncompressed 32-bit RGBA8 DDS
/// format with full mipmap chains.
class ProceduralTextureGenerator
{
public:
    /// Default output dimension for starter terrain textures (256x256, 9 mips).
    static constexpr int kDefaultSize = 256;

    /// Total number of built-in starter terrain materials (8 diffuse + 8 normal = 16 DDS files).
    static constexpr int kStarterMaterialCount = 8;

    /// Relative subdirectory inside a plugin's Data directory where starter textures are written.
    static QString starterTextureSubdir();

    /// Returns the 8 material base names (without ".dds" / "_n.dds").
    static QStringList starterMaterialNames();

    /// Synthesizes a seamlessly tileable height field in [0.0, 1.0] of length size * size.
    /// kindIndex maps 0..7 to: grass, cobble_road, rock_cliff, snow,
    /// desert_sand, desert_road, basalt_cliff, ochre_dune.
    static QVector<float> synthesizeTileableHeight(int size, int kindIndex, quint64 seed);

    /// Encodes a square 32-bit RGBA8 image (packed little-endian R | (G<<8) | (B<<16) | (A<<24))
    /// into an uncompressed DDS file with a complete mipmap chain down to 1x1.
    /// When isNormalMap is true, each mip level averages and re-normalizes tangent-space XYZ normals.
    static QByteArray buildRgbaDds(int size, const QVector<quint32>& rgbaPixels, bool isNormalMap);

    /// Generates all 8 diffuse (.dds) and 8 tangent-space normal (_n.dds) maps under
    /// <dataDir>/textures/openck_starter/.
    /// If writtenRelPaths is non-null, it is populated with forward-slash relative paths
    /// (e.g. "textures/openck_starter/grass.dds").
    static bool generateStarterTerrainTextures(const QString& dataDir,
                                               QStringList* writtenRelPaths = nullptr,
                                               QString* errorOut = nullptr);
};

#endif // PROCEDURALTEXTURES_HPP
