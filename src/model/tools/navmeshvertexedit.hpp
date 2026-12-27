#ifndef NAVMESHVERTEXEDIT_HPP
#define NAVMESHVERTEXEDIT_HPP

#include <QVector>
#include <QVector3D>
#include <functional>

struct NavMeshVertexTriangle
{
    int v0 = 0;
    int v1 = 0;
    int v2 = 0;
};

// Pure 3D navmesh vertex editing utilities for interactive viewport editing.
struct NavMeshVertexEdit
{
    // Returns index of the vertex closest to the ray within maxDistance, or -1.
    static int pickNearestVertex(const QVector<QVector3D>& vertices,
                                 const QVector3D& rayOrigin,
                                 const QVector3D& rayDir,
                                 float maxDistance = 24.0f);

    static bool moveVertex(QVector<QVector3D>& vertices, int index, const QVector3D& newPos);
    static bool nudgeVertex(QVector<QVector3D>& vertices, int index, const QVector3D& delta);

    // Snaps vertex Z to heightFunc(x, y).
    static bool snapVertexToHeight(QVector<QVector3D>& vertices, int index,
                                   const std::function<float(float, float)>& heightFunc);

    static QVector<int> findConnectedTriangles(const QVector<NavMeshVertexTriangle>& triangles,
                                               int vertexIndex);
};

#endif // NAVMESHVERTEXEDIT_HPP
