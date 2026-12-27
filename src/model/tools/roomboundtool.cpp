#include "roomboundtool.hpp"

#include <QtMath>

RoomBoundBox RoomBoundTool::fitAroundPoints(const QVector<QVector3D>& points, float padding)
{
    RoomBoundBox box;
    if (points.isEmpty())
        return box;

    QVector3D lo = points[0];
    QVector3D hi = points[0];
    for (int i = 1; i < points.size(); ++i)
    {
        lo.setX(qMin(lo.x(), points[i].x()));
        lo.setY(qMin(lo.y(), points[i].y()));
        lo.setZ(qMin(lo.z(), points[i].z()));
        hi.setX(qMax(hi.x(), points[i].x()));
        hi.setY(qMax(hi.y(), points[i].y()));
        hi.setZ(qMax(hi.z(), points[i].z()));
    }
    box.center = (lo + hi) * 0.5f;
    box.halfExtents = (hi - lo) * 0.5f + QVector3D(padding, padding, padding);
    return box;
}

bool RoomBoundTool::containsPoint(const RoomBoundBox& room, const QVector3D& point)
{
    const QVector3D d = point - room.center;
    return qAbs(d.x()) <= room.halfExtents.x()
        && qAbs(d.y()) <= room.halfExtents.y()
        && qAbs(d.z()) <= room.halfExtents.z();
}

RoomPortal RoomBoundTool::makePortalBetween(const RoomBoundBox& a, const RoomBoundBox& b,
                                            float width, float height)
{
    RoomPortal p;
    p.center = (a.center + b.center) * 0.5f;
    const QVector3D delta = b.center - a.center;
    p.normal = delta.lengthSquared() > 1e-6f ? delta.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    p.width = width;
    p.height = height;
    p.roomA = a.formId;
    p.roomB = b.formId;
    return p;
}

OcclusionPlane RoomBoundTool::makeOcclusionPlane(const QVector3D& center, const QVector3D& normal,
                                                 float width, float height)
{
    OcclusionPlane op;
    op.center = center;
    op.normal = normal.lengthSquared() > 1e-6f ? normal.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    op.width = width;
    op.height = height;
    return op;
}
