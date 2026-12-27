#include "facegenexporter.hpp"

#include "../../../libs/files/nif/nifblockfile.hpp"
#include "../../../libs/files/nif/nifparser.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QVector>
#include <QtMath>
#include <cstring>

namespace {

void writeU32LE(QByteArray& buf, int offset, quint32 v)
{
    std::memcpy(buf.data() + offset, &v, sizeof(v));
}

QByteArray buildFaceTintDds(int size, const QColor& baseTint)
{
    const int dim = qBound(16, size, 512);
    QByteArray out(128 + dim * dim * 4, '\0');
    out[0] = 'D'; out[1] = 'D'; out[2] = 'S'; out[3] = ' ';
    writeU32LE(out, 4, 124u);                    // dwSize
    writeU32LE(out, 8, 0x0002100Fu);             // CAPS|HEIGHT|WIDTH|PITCH|PIXELFORMAT
    writeU32LE(out, 12, static_cast<quint32>(dim));
    writeU32LE(out, 16, static_cast<quint32>(dim));
    writeU32LE(out, 20, static_cast<quint32>(dim * 4));
    writeU32LE(out, 28, 1u);                     // mip count
    writeU32LE(out, 76, 32u);                    // pf.dwSize
    writeU32LE(out, 80, 0x41u);                  // DDPF_RGB | DDPF_ALPHAPIXELS
    writeU32LE(out, 88, 32u);                    // RGBBitCount
    writeU32LE(out, 92, 0x00FF0000u);            // R mask
    writeU32LE(out, 96, 0x0000FF00u);            // G mask
    writeU32LE(out, 100, 0x000000FFu);           // B mask
    writeU32LE(out, 104, 0xFF000000u);           // A mask
    writeU32LE(out, 108, 0x1000u);               // DDSCAPS_TEXTURE

    char* px = out.data() + 128;
    for (int y = 0; y < dim; ++y)
    {
        const float v = float(y) / float(dim - 1);
        for (int x = 0; x < dim; ++x)
        {
            const float u = float(x) / float(dim - 1);
            const float dx = u - 0.5f;
            const float dy = v - 0.45f;
            const float radial = qBound(0.0f, 1.0f - qSqrt(dx * dx + dy * dy) * 0.9f, 1.0f);
            const int idx = (y * dim + x) * 4;
            const int r = qBound(0, qRound(baseTint.red() * (0.85f + 0.15f * radial)), 255);
            const int g = qBound(0, qRound(baseTint.green() * (0.85f + 0.15f * radial)), 255);
            const int b = qBound(0, qRound(baseTint.blue() * (0.85f + 0.15f * radial)), 255);
            px[idx + 0] = static_cast<char>(b);
            px[idx + 1] = static_cast<char>(g);
            px[idx + 2] = static_cast<char>(r);
            px[idx + 3] = static_cast<char>(255);
        }
    }
    return out;
}

Nif::TriShape buildHeadProxyShape(const QString& name, const QString& tintPath)
{
    Nif::TriShape s;
    s.name = name;
    s.texture = tintPath;

    // Simple low-poly octahedron head proxy centered at local origin.
    const float pts[6][3] = {
        { 0.0f,  0.0f,  12.0f},
        { 0.0f,  0.0f, -12.0f},
        { 9.0f,  0.0f,   0.0f},
        {-9.0f,  0.0f,   0.0f},
        { 0.0f, 10.0f,   0.0f},
        { 0.0f, -10.0f,  0.0f},
    };
    const int tris[8][3] = {
        {0, 2, 4}, {0, 4, 3}, {0, 3, 5}, {0, 5, 2},
        {1, 4, 2}, {1, 3, 4}, {1, 5, 3}, {1, 2, 5},
    };
    for (int i = 0; i < 6; ++i)
    {
        const float x = pts[i][0], y = pts[i][1], z = pts[i][2];
        const float len = qMax(1e-6f, qSqrt(x * x + y * y + z * z));
        s.vertices.append(Nif::Vector3{x, y, z});
        s.normals.append(Nif::Vector3{x / len, y / len, z / len});
        s.uvs.append(Nif::Vector2{0.5f + x / 20.0f, 0.5f + z / 24.0f});
    }
    for (int t = 0; t < 8; ++t)
    {
        s.indices.append(static_cast<quint16>(tris[t][0]));
        s.indices.append(static_cast<quint16>(tris[t][1]));
        s.indices.append(static_cast<quint16>(tris[t][2]));
    }
    return s;
}

} // namespace

bool FaceGenExporter::isUnsafeRetailDirectory(const QString& dir)
{
    const QString low = QDir::cleanPath(dir).toLower();
    if (low.contains(QStringLiteral("steamapps/common/")))
        return true;
    if (low.contains(QStringLiteral("xboxgames/")))
        return true;
    if (low.contains(QStringLiteral("gog galaxy/games/")))
        return true;
    return false;
}

FaceGenResult FaceGenExporter::exportNpc(const FaceGenRequest& request)
{
    FaceGenResult res;
    if (request.outputDataDir.trimmed().isEmpty())
    {
        res.error = QStringLiteral("Output Data directory is empty.");
        return res;
    }
    if (request.pluginFilename.trimmed().isEmpty())
    {
        res.error = QStringLiteral("Plugin filename is empty.");
        return res;
    }
    if (isUnsafeRetailDirectory(request.outputDataDir))
    {
        res.error = QStringLiteral("Refusing to write FaceGen directly into a retail game directory.");
        return res;
    }

    const QString pluginFile = QFileInfo(request.pluginFilename).fileName();
    const QString hexId = QStringLiteral("%1").arg(request.npcFormId, 8, 16, QLatin1Char('0')).toUpper();

    const QString geomRel = QStringLiteral("Meshes/Actors/Character/FaceGenData/FaceGeom/%1/%2.nif")
        .arg(pluginFile, hexId);
    const QString tintRel = QStringLiteral("Textures/Actors/Character/FaceGenData/FaceTint/%1/%2.dds")
        .arg(pluginFile, hexId);

    const QString geomAbs = QDir(request.outputDataDir).filePath(geomRel);
    const QString tintAbs = QDir(request.outputDataDir).filePath(tintRel);

    QDir().mkpath(QFileInfo(geomAbs).absolutePath());
    QDir().mkpath(QFileInfo(tintAbs).absolutePath());

    // Write FaceTint DDS first.
    const QByteArray dds = buildFaceTintDds(request.tintTextureSize, request.skinTint);
    QFile tf(tintAbs);
    if (!tf.open(QIODevice::WriteOnly | QIODevice::Truncate) || tf.write(dds) != dds.size())
    {
        res.error = QStringLiteral("Failed to write FaceTint DDS: %1").arg(tintAbs);
        return res;
    }
    tf.close();

    // Write FaceGeom NIF proxy referencing the tint texture.
    QVector<Nif::TriShape> shapes;
    shapes.append(buildHeadProxyShape(
        request.npcEditorId.isEmpty() ? QStringLiteral("FaceGenHead_%1").arg(hexId) : request.npcEditorId,
        tintRel));
    QString nifErr;
    if (!NifBlockFile::saveGamebryoStaticMesh(geomAbs, shapes, QStringLiteral("BSFaceGenNiNodeSkinned"), &nifErr))
    {
        res.error = QStringLiteral("Failed to write FaceGeom NIF: %1").arg(nifErr);
        return res;
    }

    res.ok = true;
    res.faceGeomPath = geomAbs;
    res.faceTintPath = tintAbs;
    return res;
}
