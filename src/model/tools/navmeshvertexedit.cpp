#include "navmeshvertexedit.hpp"

#include <limits>

int NavMeshVertexEdit::pickNearestVertex(const QVector<QVector3D>& vertices,
                                         const QVector3D& rayOrigin,
                                         const QVector3D& rayDir,
                                         float maxDistance)
{
    const float dirLen = rayDir.length();
    if (dirLen < 1e-6f)
        return -1;
    const QVector3D d = rayDir / dirLen;

    int bestIdx = -1;
    float bestDist = maxDistance;
    for (int i = 0; i < vertices.size(); ++i)
    {
        const QVector3D toV = vertices[i] - rayOrigin;
        const float proj = QVector3D::dotProduct(toV, d);
        if (proj < 0.0f)
            continue;
        const QVector3D closest = rayOrigin + d * proj;
        const float dist = (vertices[i] - closest).length();
        if (dist <= bestDist)
        {
            bestDist = dist;
            bestIdx = i;
        }
    }
    return bestIdx;
}

bool NavMeshVertexEdit::moveVertex(QVector<QVector3D>& vertices, int index, const QVector3D& newPos)
{
    if (index < 0 || index >= vertices.size())
        return false;
    vertices[index] = newPos;
    return true;
}

bool NavMeshVertexEdit::nudgeVertex(QVector<QVector3D>& vertices, int index, const QVector3D& delta)
{
    if (index < 0 || index >= vertices.size())
        return false;
    vertices[index] += delta;
    return true;
}

bool NavMeshVertexEdit::snapVertexToHeight(QVector<QVector3D>& vertices, int index,
                                           const std::function<float(float, float)>& heightFunc)
{
    if (index < 0 || index >= vertices.size() || !heightFunc)
        return false;
    vertices[index].setZ(heightFunc(vertices[index].x(), vertices[index].y()));
    return true;
}

QVector<int> NavMeshVertexEdit::findConnectedTriangles(const QVector<NavMeshVertexTriangle>& triangles,
                                                       int vertexIndex)
{
    QVector<int> out;
    if (vertexIndex < 0)
        return out;
    for (int i = 0; i < triangles.size(); ++i)
    {
        if (triangles[i].v0 == vertexIndex ||
            triangles[i].v1 == vertexIndex ||
            triangles[i].v2 == vertexIndex)
            out.append(i);
    }
    return out;
}
