#include "ai/NavMesh.hpp"

#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace openck {
namespace {

constexpr int kMaxPolys = 1024;
constexpr int kMaxStraightPoints = 256;
constexpr int kMaxQueryNodes = 4096;
constexpr unsigned short kWalkPolyFlag = 1;

void SetError(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
}

bool Finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

float HorizontalDistance(Vec3 a, Vec3 b)
{
    const float dx = a.x - b.x;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

struct RecastResources {
    rcHeightfield *hf = nullptr;
    rcCompactHeightfield *chf = nullptr;
    rcContourSet *cset = nullptr;
    rcPolyMesh *pmesh = nullptr;
    rcPolyMeshDetail *dmesh = nullptr;

    ~RecastResources()
    {
        if (dmesh != nullptr)
            rcFreePolyMeshDetail(dmesh);
        if (pmesh != nullptr)
            rcFreePolyMesh(pmesh);
        if (cset != nullptr)
            rcFreeContourSet(cset);
        if (chf != nullptr)
            rcFreeCompactHeightfield(chf);
        if (hf != nullptr)
            rcFreeHeightField(hf);
    }
};

} // namespace

struct NavMesh::Impl {
    dtNavMesh *navMesh = nullptr;
    dtNavMeshQuery *query = nullptr;
};

NavMesh::NavMesh() : mImpl(std::make_unique<Impl>()) {}
NavMesh::~NavMesh() { Clear(); }

void NavMesh::Clear()
{
    if (!mImpl)
        return;
    if (mImpl->query != nullptr) {
        dtFreeNavMeshQuery(mImpl->query);
        mImpl->query = nullptr;
    }
    if (mImpl->navMesh != nullptr) {
        dtFreeNavMesh(mImpl->navMesh);
        mImpl->navMesh = nullptr;
    }
}

bool NavMesh::IsBaked() const { return mImpl && mImpl->navMesh != nullptr && mImpl->query != nullptr; }

bool NavMesh::Bake(const std::vector<Vec3> &vertices, const std::vector<uint32_t> &indices, const NavMeshConfig &config,
                   std::string *error)
{
    Clear();
    if (error != nullptr)
        error->clear();
    if (vertices.size() < 3 || indices.empty() || indices.size() % 3 != 0) {
        SetError(error, "navmesh bake needs vertices and a non-empty multiple of 3 indices");
        return false;
    }
    if (vertices.size() > 6000000 || indices.size() > 18000000) {
        SetError(error, "navmesh source geometry is too large");
        return false;
    }
    std::vector<float> verts3;
    verts3.reserve(vertices.size() * 3);
    for (size_t i = 0; i < vertices.size(); ++i) {
        if (!Finite(vertices[i])) {
            SetError(error, "navmesh input vertex " + std::to_string(i) + " is not finite");
            return false;
        }
        verts3.push_back(vertices[i].x);
        verts3.push_back(vertices[i].y);
        verts3.push_back(vertices[i].z);
    }
    std::vector<int> tris3(indices.size());
    for (size_t i = 0; i < indices.size(); ++i) {
        if (indices[i] >= vertices.size()) {
            SetError(error, "navmesh input index out of range");
            return false;
        }
        tris3[i] = static_cast<int>(indices[i]);
    }

    if (!(config.cellSize > 0.0f) || !(config.cellHeight > 0.0f) || !(config.agentHeight > 0.0f) ||
        config.agentRadius < 0.0f || config.agentMaxClimb < 0.0f || !(config.agentMaxSlopeDegrees > 0.0f) ||
        config.agentMaxSlopeDegrees >= 90.0f || !(config.maxEdgeLength > 0.0f) ||
        !(config.maxSimplificationError >= 0.0f) || config.maxVertsPerPoly < 3 || config.maxVertsPerPoly > 6 ||
        config.minRegionArea < 0 || config.mergeRegionArea < 0) {
        SetError(error, "invalid navmesh bake configuration");
        return false;
    }

    rcConfig cfg{};
    cfg.cs = config.cellSize;
    cfg.ch = config.cellHeight;
    cfg.walkableSlopeAngle = config.agentMaxSlopeDegrees;
    cfg.walkableHeight = std::max(1, static_cast<int>(std::ceil(config.agentHeight / cfg.ch)));
    cfg.walkableClimb = std::max(0, static_cast<int>(std::floor(config.agentMaxClimb / cfg.ch)));
    cfg.walkableRadius = std::max(0, static_cast<int>(std::ceil(config.agentRadius / cfg.cs)));
    cfg.maxEdgeLen = std::max(1, static_cast<int>(config.maxEdgeLength / cfg.cs));
    cfg.maxSimplificationError = config.maxSimplificationError;
    cfg.minRegionArea = config.minRegionArea;
    cfg.mergeRegionArea = config.mergeRegionArea;
    cfg.maxVertsPerPoly = config.maxVertsPerPoly;
    cfg.detailSampleDist = cfg.cs * 6.0f;
    cfg.detailSampleMaxError = cfg.ch * 1.0f;

    float bmin[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max()};
    float bmax[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                     -std::numeric_limits<float>::max()};
    for (const Vec3 &v : vertices) {
        bmin[0] = std::min(bmin[0], v.x);
        bmin[1] = std::min(bmin[1], v.y);
        bmin[2] = std::min(bmin[2], v.z);
        bmax[0] = std::max(bmax[0], v.x);
        bmax[1] = std::max(bmax[1], v.y);
        bmax[2] = std::max(bmax[2], v.z);
    }
    // Pad the volume so border floor spans and wall tops keep well-formed voxel columns.
    const float padXZ = cfg.cs * 2.0f;
    bmin[0] -= padXZ;
    bmin[2] -= padXZ;
    bmin[1] -= cfg.ch * 2.0f;
    bmax[0] += padXZ;
    bmax[2] += padXZ;
    bmax[1] += (cfg.walkableHeight + 2) * cfg.ch;
    std::memcpy(cfg.bmin, bmin, sizeof(bmin));
    std::memcpy(cfg.bmax, bmax, sizeof(bmax));
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);
    // Adapt voxel cell size automatically for large Starfield interiors/exteriors so
    // Recast never rejects valid cells or explodes memory.
    while ((cfg.width > 2048 || cfg.height > 2048) && cfg.cs < 4.0f) {
        cfg.cs *= 1.5f;
        cfg.walkableRadius = std::max(0, static_cast<int>(std::ceil(config.agentRadius / cfg.cs)));
        cfg.maxEdgeLen = std::max(1, static_cast<int>(config.maxEdgeLength / cfg.cs));
        cfg.detailSampleDist = cfg.cs * 6.0f;
        rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);
    }
    if (cfg.width <= 0 || cfg.height <= 0 || cfg.width > 4096 || cfg.height > 4096) {
        SetError(error, "navmesh voxel grid size is out of range");
        return false;
    }

    rcContext ctx(false);
    RecastResources res;
    res.hf = rcAllocHeightfield();
    if (res.hf == nullptr || !rcCreateHeightfield(&ctx, *res.hf, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs,
                                                   cfg.ch)) {
        SetError(error, "Recast failed to create heightfield");
        return false;
    }

    std::vector<unsigned char> triAreas(indices.size() / 3u, 0);
    // NIF meshes are authored without face culling, so floor triangles may be wound either way.
    // Mark both orientations by absolute normal Y instead of rcMarkWalkableTriangles' one-sided test.
    const float minUpCosine = std::cos(cfg.walkableSlopeAngle * 3.14159265f / 180.0f);
    for (size_t t = 0; t < triAreas.size(); ++t) {
        const int i0 = tris3[t * 3u], i1 = tris3[t * 3u + 1u], i2 = tris3[t * 3u + 2u];
        const float ax = verts3[size_t(i1) * 3u] - verts3[size_t(i0) * 3u];
        const float ay = verts3[size_t(i1) * 3u + 1u] - verts3[size_t(i0) * 3u + 1u];
        const float az = verts3[size_t(i1) * 3u + 2u] - verts3[size_t(i0) * 3u + 2u];
        const float bx = verts3[size_t(i2) * 3u] - verts3[size_t(i0) * 3u];
        const float by = verts3[size_t(i2) * 3u + 1u] - verts3[size_t(i0) * 3u + 1u];
        const float bz = verts3[size_t(i2) * 3u + 2u] - verts3[size_t(i0) * 3u + 2u];
        const float nx = ay * bz - az * by;
        const float ny = az * bx - ax * bz;
        const float nz = ax * by - ay * bx;
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len > 1.0e-8f && std::fabs(ny) / len >= minUpCosine)
            triAreas[t] = RC_WALKABLE_AREA;
    }
    if (!rcRasterizeTriangles(&ctx, verts3.data(), static_cast<int>(vertices.size()), tris3.data(), triAreas.data(),
                              static_cast<int>(triAreas.size()), *res.hf, cfg.walkableClimb)) {
        SetError(error, "Recast failed to rasterize triangles");
        return false;
    }
    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *res.hf);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *res.hf);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *res.hf);

    res.chf = rcAllocCompactHeightfield();
    if (res.chf == nullptr ||
        !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *res.hf, *res.chf)) {
        SetError(error, "Recast failed to build compact heightfield");
        return false;
    }
    if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *res.chf) || !rcBuildDistanceField(&ctx, *res.chf) ||
        !rcBuildRegions(&ctx, *res.chf, 0, cfg.minRegionArea, cfg.mergeRegionArea)) {
        SetError(error, "Recast failed to build walkable regions");
        return false;
    }
    res.cset = rcAllocContourSet();
    if (res.cset == nullptr ||
        !rcBuildContours(&ctx, *res.chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *res.cset) ||
        res.cset->nconts == 0) {
        SetError(error, "Recast produced no walkable contours");
        return false;
    }
    res.pmesh = rcAllocPolyMesh();
    if (res.pmesh == nullptr || !rcBuildPolyMesh(&ctx, *res.cset, cfg.maxVertsPerPoly, *res.pmesh) ||
        res.pmesh->npolys == 0) {
        SetError(error, "Recast produced no polygon mesh");
        return false;
    }
    res.dmesh = rcAllocPolyMeshDetail();
    if (res.dmesh == nullptr ||
        !rcBuildPolyMeshDetail(&ctx, *res.pmesh, *res.chf, cfg.detailSampleDist, cfg.detailSampleMaxError,
                               *res.dmesh)) {
        SetError(error, "Recast failed to build detail mesh");
        return false;
    }
    // RecastMeshDetail adds one extra cellHeight when converting detail verts to world space;
    // undo it so the navmesh surface matches the source floor height.
    for (int i = 0; i < res.dmesh->nverts; ++i)
        res.dmesh->verts[i * 3 + 1] -= cfg.ch;
    for (int i = 0; i < res.pmesh->npolys; ++i) {
        if (res.pmesh->areas[i] == RC_WALKABLE_AREA)
            res.pmesh->flags[i] = kWalkPolyFlag;
    }

    dtNavMeshCreateParams params{};
    params.verts = res.pmesh->verts;
    params.vertCount = res.pmesh->nverts;
    params.polys = res.pmesh->polys;
    params.polyAreas = res.pmesh->areas;
    params.polyFlags = res.pmesh->flags;
    params.polyCount = res.pmesh->npolys;
    params.nvp = res.pmesh->nvp;
    params.detailMeshes = res.dmesh->meshes;
    params.detailVerts = res.dmesh->verts;
    params.detailVertsCount = res.dmesh->nverts;
    params.detailTris = res.dmesh->tris;
    params.detailTriCount = res.dmesh->ntris;
    params.walkableHeight = config.agentHeight;
    params.walkableRadius = config.agentRadius;
    params.walkableClimb = config.agentMaxClimb;
    rcVcopy(params.bmin, res.pmesh->bmin);
    rcVcopy(params.bmax, res.pmesh->bmax);
    params.cs = cfg.cs;
    params.ch = cfg.ch;
    params.buildBvTree = true;

    unsigned char *navData = nullptr;
    int navDataSize = 0;
    if (!dtCreateNavMeshData(&params, &navData, &navDataSize) || navData == nullptr || navDataSize <= 0) {
        if (navData != nullptr)
            dtFree(navData);
        SetError(error, "Detour failed to create navmesh data");
        return false;
    }
    dtNavMesh *nav = dtAllocNavMesh();
    if (nav == nullptr) {
        dtFree(navData);
        SetError(error, "dtAllocNavMesh failed");
        return false;
    }
    const dtStatus initStatus = nav->init(navData, navDataSize, DT_TILE_FREE_DATA);
    if (dtStatusFailed(initStatus)) {
        dtFree(navData);
        dtFreeNavMesh(nav);
        SetError(error, "dtNavMesh::init failed");
        return false;
    }
    dtNavMeshQuery *query = dtAllocNavMeshQuery();
    if (query == nullptr) {
        dtFreeNavMesh(nav);
        SetError(error, "dtAllocNavMeshQuery failed");
        return false;
    }
    const dtStatus queryStatus = query->init(nav, kMaxQueryNodes);
    if (dtStatusFailed(queryStatus)) {
        dtFreeNavMeshQuery(query);
        dtFreeNavMesh(nav);
        SetError(error, "dtNavMeshQuery::init failed");
        return false;
    }
    mImpl->navMesh = nav;
    mImpl->query = query;
    mConfig = config;
    mConfig.cellSize = cfg.cs;
    std::fprintf(stderr,
                 "openck_engine: navmesh baked: polys=%d verts=%d cs=%.3f bmin=(%.1f,%.1f,%.1f) bmax=(%.1f,%.1f,%.1f)\n",
                 res.pmesh->npolys, res.pmesh->nverts, cfg.cs, cfg.bmin[0], cfg.bmin[1], cfg.bmin[2], cfg.bmax[0],
                 cfg.bmax[1], cfg.bmax[2]);
    return true;
}

bool NavMesh::FindPath(Vec3 start, Vec3 goal, std::vector<Vec3> &outWaypoints, std::string *error) const
{
    outWaypoints.clear();
    if (error != nullptr)
        error->clear();
    if (!IsBaked()) {
        SetError(error, "navmesh is not baked");
        return false;
    }
    if (!Finite(start) || !Finite(goal)) {
        SetError(error, "path endpoints must be finite");
        return false;
    }
    const float startPos[3] = {start.x, start.y, start.z};
    const float goalPos[3] = {goal.x, goal.y, goal.z};
    const float extents[3] = {std::max(mConfig.cellSize * 4.0f, 1.0f), std::max(mConfig.cellHeight * 8.0f, 1.6f),
                              std::max(mConfig.cellSize * 4.0f, 1.0f)};
    dtQueryFilter filter;
    dtPolyRef startRef = 0, endRef = 0;
    float nearestStart[3] = {0, 0, 0};
    float nearestEnd[3] = {0, 0, 0};
    dtStatus status = mImpl->query->findNearestPoly(startPos, extents, &filter, &startRef, nearestStart);
    if (dtStatusFailed(status) || startRef == 0) {
        SetError(error, "start point is not near the navmesh");
        return false;
    }
    status = mImpl->query->findNearestPoly(goalPos, extents, &filter, &endRef, nearestEnd);
    if (dtStatusFailed(status) || endRef == 0) {
        SetError(error, "goal point is not near the navmesh");
        return false;
    }

    dtPolyRef polys[kMaxPolys];
    int polyCount = 0;
    status = mImpl->query->findPath(startRef, endRef, nearestStart, nearestEnd, &filter, polys, &polyCount, kMaxPolys);
    if (dtStatusFailed(status) || polyCount <= 0) {
        SetError(error, "Detour findPath failed");
        return false;
    }
    float straight[kMaxStraightPoints * 3];
    unsigned char straightFlags[kMaxStraightPoints];
    int straightCount = 0;
    status = mImpl->query->findStraightPath(nearestStart, nearestEnd, polys, polyCount, straight, straightFlags, nullptr,
                                            &straightCount, kMaxStraightPoints);
    if (dtStatusFailed(status) || straightCount <= 0) {
        SetError(error, "Detour findStraightPath failed");
        return false;
    }
    outWaypoints.reserve(static_cast<size_t>(straightCount));
    for (int i = 0; i < straightCount; ++i)
        outWaypoints.push_back({straight[i * 3], straight[i * 3 + 1], straight[i * 3 + 2]});
    return true;
}

bool NavMesh::Raycast(Vec3 start, Vec3 end, NavRaycastHit &hitOut) const
{
    hitOut = NavRaycastHit{};
    if (!IsBaked() || !Finite(start) || !Finite(end))
        return false;
    const float startPos[3] = {start.x, start.y, start.z};
    const float endPos[3] = {end.x, end.y, end.z};
    const float extents[3] = {std::max(mConfig.cellSize * 4.0f, 1.0f), std::max(mConfig.cellHeight * 8.0f, 1.6f),
                              std::max(mConfig.cellSize * 4.0f, 1.0f)};
    dtQueryFilter filter;
    dtPolyRef startRef = 0;
    float nearestStart[3] = {0, 0, 0};
    const dtStatus status = mImpl->query->findNearestPoly(startPos, extents, &filter, &startRef, nearestStart);
    if (dtStatusFailed(status) || startRef == 0)
        return false;
    dtRaycastHit hit{};
    const dtStatus rayStatus = mImpl->query->raycast(startRef, nearestStart, endPos, &filter, 0, &hit);
    if (dtStatusFailed(rayStatus))
        return false;
    const bool reachedEnd = hit.t == FLT_MAX || hit.t >= 1.0f;
    hitOut.blocked = !reachedEnd;
    hitOut.t = reachedEnd ? 1.0f : std::max(0.0f, std::min(1.0f, hit.t));
    if (hitOut.blocked) {
        hitOut.point = {start.x + (end.x - start.x) * hitOut.t, start.y + (end.y - start.y) * hitOut.t,
                        start.z + (end.z - start.z) * hitOut.t};
        Vec3 n{hit.hitNormal[0], hit.hitNormal[1], hit.hitNormal[2]};
        const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        hitOut.normal = len > 1.0e-6f ? Vec3{n.x / len, n.y / len, n.z / len} : Vec3{0.0f, 0.0f, 0.0f};
    } else {
        hitOut.point = end;
        hitOut.normal = {0.0f, 0.0f, 0.0f};
    }
    return true;
}

bool NavMesh::IsPointWalkable(Vec3 position, float tolerance) const
{
    if (!IsBaked() || !Finite(position))
        return false;
    const float horiz = std::max(tolerance, mConfig.cellSize);
    const float vert = std::max(tolerance, mConfig.cellHeight * 2.0f);
    const float extents[3] = {horiz, vert, horiz};
    const float pos[3] = {position.x, position.y, position.z};
    float nearest[3] = {0, 0, 0};
    dtPolyRef ref = 0;
    bool isOverPoly = false;
    dtQueryFilter filter;
    const dtStatus status = mImpl->query->findNearestPoly(pos, extents, &filter, &ref, nearest, &isOverPoly);
    if (dtStatusFailed(status) || ref == 0)
        return false;
    return isOverPoly && std::fabs(nearest[1] - position.y) <= vert;
}

bool NavMesh::FindNearestPoint(Vec3 position, Vec3 &outPoint, float tolerance) const
{
    outPoint = Vec3{};
    if (!IsBaked() || !Finite(position) || !(tolerance > 0.0f))
        return false;
    const float pos[3] = {position.x, position.y, position.z};
    const float extents[3] = {tolerance, tolerance, tolerance};
    float nearest[3] = {0, 0, 0};
    dtPolyRef ref = 0;
    dtQueryFilter filter;
    const dtStatus status = mImpl->query->findNearestPoly(pos, extents, &filter, &ref, nearest);
    if (dtStatusFailed(status) || ref == 0)
        return false;
    outPoint = {nearest[0], nearest[1], nearest[2]};
    return true;
}

} // namespace openck
