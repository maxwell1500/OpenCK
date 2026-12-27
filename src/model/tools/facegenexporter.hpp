#ifndef FACEGENEXPORTER_HPP
#define FACEGENEXPORTER_HPP

#include <QColor>
#include <QString>
#include <QtGlobal>

// Exports Skyrim SE FaceGen outputs for an NPC_ record (CK Ctrl+F4 equivalent):
//   <outputDataDir>/Meshes/Actors/Character/FaceGenData/FaceGeom/<plugin>/<8hex>.nif
//   <outputDataDir>/Textures/Actors/Character/FaceGenData/FaceTint/<plugin>/<8hex>.dds
struct FaceGenRequest
{
    QString outputDataDir;
    QString pluginFilename; // e.g. "MyMod.esp"
    quint32 npcFormId = 0;
    QString npcEditorId;
    QColor skinTint = QColor(214, 178, 152);
    int tintTextureSize = 128; // square uncompressed RGBA8 DDS
};

struct FaceGenResult
{
    bool ok = false;
    QString faceGeomPath;
    QString faceTintPath;
    QString error;
};

class FaceGenExporter
{
public:
    static bool isUnsafeRetailDirectory(const QString& dir);
    static FaceGenResult exportNpc(const FaceGenRequest& request);
};

#endif // FACEGENEXPORTER_HPP
