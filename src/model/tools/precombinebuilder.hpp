#ifndef OPENCK_PRECOMBINEBUILDER_HPP
#define OPENCK_PRECOMBINEBUILDER_HPP

#include <QJsonObject>
#include <QPair>
#include <QString>
#include <QVector>
#include <QVector3D>
#include <QtGlobal>

// FO4 / Starfield Precombine & Previs manifest builder.
// Groups placed static references per exterior cell into combined clusters
// with tight AABBs and deterministic cell-neighborhood visibility sets.
struct PrecombineInputRef
{
    quint32 formId = 0;
    int cellX = 0;
    int cellY = 0;
    QVector3D position;
    float radius = 64.0f;
    QString modelPath;
    bool isStatic = true;
};

struct PrecombineCluster
{
    int cellX = 0;
    int cellY = 0;
    QVector<quint32> refFormIds;
    QVector3D boundsMin;
    QVector3D boundsMax;
    QVector<QPair<int, int>> visibleCells;
};

struct PrecombineManifest
{
    QString worldspaceEditorId;
    QString targetFormat; // "Fallout4" or "Starfield"
    int visRadiusCells = 1;
    QVector<PrecombineCluster> clusters;
    int skippedNonStatic = 0;

    QJsonObject toJson() const;
};

class PrecombineBuilder
{
public:
    static PrecombineManifest build(const QString& worldspaceEditorId,
                                    const QString& targetFormat,
                                    const QVector<PrecombineInputRef>& refs,
                                    int visRadiusCells = 1);
};

#endif // OPENCK_PRECOMBINEBUILDER_HPP
