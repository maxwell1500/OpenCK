// OpenCK v3.0: real Recast & Detour navmesh wrapper (zero Qt).
#pragma once

#include "PhysicsWorld.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openck {

struct NavMeshConfig {
    float cellSize = 0.25f;
    float cellHeight = 0.2f;
    float agentHeight = 1.8f;
    float agentRadius = 0.4f;
    float agentMaxClimb = 0.4f;
    float agentMaxSlopeDegrees = 45.0f;
    float maxEdgeLength = 12.0f;
    float maxSimplificationError = 1.3f;
    int minRegionArea = 64;
    int mergeRegionArea = 400;
    int maxVertsPerPoly = 6;
};

struct NavRaycastHit {
    bool blocked = false; // true when the navmesh wall/boundary is hit before the end
    Vec3 point{};
    Vec3 normal{};
    float t = 1.0f; // fraction of start->end traversed before stopping (1 = reached end)
};

class NavMesh {
public:
    NavMesh();
    ~NavMesh();
    NavMesh(const NavMesh &) = delete;
    NavMesh &operator=(const NavMesh &) = delete;

    // Bakes a real Recast heightfield/region/contour/poly mesh and builds a Detour
    // dtNavMesh + dtNavMeshQuery from triangle soup (Y-up metres).
    bool Bake(const std::vector<Vec3> &vertices, const std::vector<uint32_t> &indices, const NavMeshConfig &config,
              std::string *error = nullptr);
    // Builds a Detour dtNavMesh + dtNavMeshQuery directly from pre-authored navmesh triangles
    // (e.g. Starfield NVNM), welding seams and stitching adjacency without Recast voxelization.
    bool BuildDirect(const std::vector<Vec3> &vertices, const std::vector<uint32_t> &indices,
                     const NavMeshConfig &config, std::string *error = nullptr);
    void Clear();
    bool IsBaked() const;

    // Detour corridor + findStraightPath waypoints (includes start and end when reachable).
    bool FindPath(Vec3 start, Vec3 goal, std::vector<Vec3> &outWaypoints, std::string *error = nullptr) const;
    // Detour navmesh raycast. Returns false only when the query cannot run.
    bool Raycast(Vec3 start, Vec3 end, NavRaycastHit &hitOut) const;
    bool IsPointWalkable(Vec3 position, float tolerance = 0.35f) const;
    bool FindNearestPoint(Vec3 position, Vec3 &outPoint, float tolerance = 1.5f) const;

    const NavMeshConfig &Config() const { return mConfig; }

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
    NavMeshConfig mConfig;
};

} // namespace openck
