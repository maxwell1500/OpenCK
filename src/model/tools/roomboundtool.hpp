#ifndef ROOMBOUNDTOOL_HPP
#define ROOMBOUNDTOOL_HPP

#include <QVector>
#include <QVector3D>
#include <QtGlobal>

// TES5 Room Bound (XPRM Box), Portal (PORT), and Occlusion Plane (XOCP) models.
struct RoomBoundBox
{
    QVector3D center;
    QVector3D halfExtents = QVector3D(256.0f, 256.0f, 128.0f);
    quint32 formId = 0;
};

struct RoomPortal
{
    QVector3D center;
    QVector3D normal = QVector3D(0.0f, 1.0f, 0.0f);
    float width = 128.0f;
    float height = 224.0f;
    quint32 roomA = 0;
    quint32 roomB = 0;
};

struct OcclusionPlane
{
    QVector3D center;
    QVector3D normal = QVector3D(0.0f, 1.0f, 0.0f);
    float width = 256.0f;
    float height = 256.0f;
};

struct RoomBoundTool
{
    static RoomBoundBox fitAroundPoints(const QVector<QVector3D>& points, float padding = 32.0f);
    static bool containsPoint(const RoomBoundBox& room, const QVector3D& point);
    static RoomPortal makePortalBetween(const RoomBoundBox& a, const RoomBoundBox& b,
                                        float width = 128.0f, float height = 224.0f);
    static OcclusionPlane makeOcclusionPlane(const QVector3D& center, const QVector3D& normal,
                                             float width = 256.0f, float height = 256.0f);
};

#endif // ROOMBOUNDTOOL_HPP
