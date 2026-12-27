#include "precombinebuilder.hpp"

#include <QHash>
#include <QJsonArray>
#include <QtMath>
#include <algorithm>

namespace {

QPair<int, int> makeCellKey(int cx, int cy)
{
    return qMakePair(cx, cy);
}

QJsonArray vecToJson(const QVector3D& v)
{
    return QJsonArray{v.x(), v.y(), v.z()};
}

} // namespace

PrecombineManifest PrecombineBuilder::build(const QString& worldspaceEditorId,
                                            const QString& targetFormat,
                                            const QVector<PrecombineInputRef>& refs,
                                            int visRadiusCells)
{
    PrecombineManifest out;
    out.worldspaceEditorId = worldspaceEditorId;
    out.targetFormat = targetFormat;
    out.visRadiusCells = qMax(0, visRadiusCells);

    QHash<QPair<int, int>, PrecombineCluster> byCell;
    for (const PrecombineInputRef& ref : refs)
    {
        if (!ref.isStatic)
        {
            ++out.skippedNonStatic;
            continue;
        }
        const float r = qMax(0.0f, ref.radius);
        const QVector3D rMin = ref.position - QVector3D(r, r, r);
        const QVector3D rMax = ref.position + QVector3D(r, r, r);
        const auto key = makeCellKey(ref.cellX, ref.cellY);
        auto it = byCell.find(key);
        if (it == byCell.end())
        {
            PrecombineCluster c;
            c.cellX = ref.cellX;
            c.cellY = ref.cellY;
            c.boundsMin = rMin;
            c.boundsMax = rMax;
            c.refFormIds.append(ref.formId);
            byCell.insert(key, c);
        }
        else
        {
            it->refFormIds.append(ref.formId);
            it->boundsMin.setX(qMin(it->boundsMin.x(), rMin.x()));
            it->boundsMin.setY(qMin(it->boundsMin.y(), rMin.y()));
            it->boundsMin.setZ(qMin(it->boundsMin.z(), rMin.z()));
            it->boundsMax.setX(qMax(it->boundsMax.x(), rMax.x()));
            it->boundsMax.setY(qMax(it->boundsMax.y(), rMax.y()));
            it->boundsMax.setZ(qMax(it->boundsMax.z(), rMax.z()));
        }
    }

    QList<QPair<int, int>> keys = byCell.keys();
    std::sort(keys.begin(), keys.end(), [](const QPair<int, int>& a, const QPair<int, int>& b) {
        return a.first != b.first ? a.first < b.first : a.second < b.second;
    });

    for (const auto& k : keys)
    {
        PrecombineCluster c = byCell.value(k);
        std::sort(c.refFormIds.begin(), c.refFormIds.end());
        for (const auto& other : keys)
        {
            if (qAbs(other.first - k.first) <= out.visRadiusCells &&
                qAbs(other.second - k.second) <= out.visRadiusCells)
            {
                c.visibleCells.append(other);
            }
        }
        out.clusters.append(c);
    }
    return out;
}

QJsonObject PrecombineManifest::toJson() const
{
    QJsonObject root;
    root.insert(QStringLiteral("worldspace"), worldspaceEditorId);
    root.insert(QStringLiteral("targetFormat"), targetFormat);
    root.insert(QStringLiteral("visRadiusCells"), visRadiusCells);
    root.insert(QStringLiteral("skippedNonStatic"), skippedNonStatic);

    QJsonArray arr;
    for (const PrecombineCluster& c : clusters)
    {
        QJsonObject obj;
        obj.insert(QStringLiteral("cellX"), c.cellX);
        obj.insert(QStringLiteral("cellY"), c.cellY);
        obj.insert(QStringLiteral("boundsMin"), vecToJson(c.boundsMin));
        obj.insert(QStringLiteral("boundsMax"), vecToJson(c.boundsMax));

        QJsonArray refs;
        for (quint32 fid : c.refFormIds)
            refs.append(QStringLiteral("%1").arg(fid, 8, 16, QLatin1Char('0')).toUpper());
        obj.insert(QStringLiteral("refs"), refs);

        QJsonArray vis;
        for (const auto& vc : c.visibleCells)
            vis.append(QJsonArray{vc.first, vc.second});
        obj.insert(QStringLiteral("visibleCells"), vis);
        arr.append(obj);
    }
    root.insert(QStringLiteral("clusters"), arr);
    return root;
}
