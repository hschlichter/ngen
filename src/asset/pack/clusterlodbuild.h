#pragma once

#include "scenepacktypes.h"

#include <cstdint>
#include <vector>

// Cluster LOD at pack time: each submesh becomes a cluster DAG (meshoptimizer's clusterlod), Nanite style. Its meshlets are grouped,
// each group simplified with its border locked and split into new meshlets, until the submesh stops reducing. Every cluster of every depth
// is a meshlet of the mesh, with LOD bounds that let the renderer pick a crack-free cut per frame. Deterministic, as buildMeshlets is.

// What one mesh's DAG came to: the packer's ClusterLodBuilt event reports it.
struct ClusterLodStats {
    uint32_t submeshes = 0;
    uint32_t depths = 0;
    std::vector<uint32_t> clustersPerDepth;
    std::vector<uint64_t> trianglesPerDepth;
    uint32_t groups = 0;
    uint32_t terminalGroups = 0; // groups that stopped reducing: their clusters draw at any distance
    double milliseconds = 0.0;
};

// Builds each submesh's cluster DAG and fills the mesh's meshlets with every cluster of every depth, finest first, and meshletLods in
// parallel. A submesh's depth-0 clusters (its original geometry) come first in its range, originalMeshletCount of them. Vertices that two
// submeshes share (by position) are locked, so the border between materials stays closed at every depth. The mesh must be welded.
auto buildClusterLod(MeshPack& mesh) -> ClusterLodStats;
