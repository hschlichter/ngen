#include "clusterlodbuild.h"

#include "meshoptimizer.h"
#include "profile.h"

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <chrono>
#include <cstddef>
#include <span>

// The one file that compiles clusterlod's implementation; it ships beside meshoptimizer's demo (build.cpp names it).
#define CLUSTERLOD_IMPLEMENTATION
#include "clusterlod.h"

namespace {

// Attribute-aware simplification reads PackVertex from its normal on: normal (3), colour (3), texture coordinate (2). The weights say how
// much a change in each counts against a collapse, beside the position error.
constexpr size_t attributeCount = 8;
constexpr float normalWeight = 0.5f;
constexpr float colorWeight = 0.5f;
constexpr float texCoordWeight = 1.0f;
// Every attribute is protected: in permissive simplification an edge may collapse across a seam only where no attribute is discontinuous,
// so UV seams and hard normals keep their place.
constexpr unsigned int attributeProtectMask = (1u << attributeCount) - 1u;

static_assert(offsetof(PackVertex, normal) + (attributeCount * sizeof(float)) == sizeof(PackVertex), "the attributes are PackVertex from its normal to its end");

// One cluster DAG's output: the groups' simplified bounds by the id the callback returns, and the meshlets appended to the mesh.
struct DagOutput {
    MeshPack* mesh = nullptr;
    std::vector<clodBounds> groups;
    std::vector<uint32_t> localVertices;
    std::vector<unsigned char> localTriangles;
    uint32_t originalClusters = 0;
    int maxDepth = 0;
    ClusterLodStats* stats = nullptr;
};

auto toLod(const clodBounds& bounds) -> std::array<float, 5> {
    return {bounds.center[0], bounds.center[1], bounds.center[2], bounds.radius, bounds.error};
}

auto outputGroup(DagOutput& out, clodGroup group, const clodCluster* clusters, size_t clusterCount) -> int {
    auto& mesh = *out.mesh;
    const auto* positions = mesh.vertices.front().position.data();
    auto groupId = (int) out.groups.size();
    out.groups.push_back(group.simplified);
    out.maxDepth = std::max(out.maxDepth, group.depth);
    out.stats->groups++;
    if (group.simplified.error == FLT_MAX) {
        out.stats->terminalGroups++;
    }
    auto depth = (uint32_t) group.depth;
    if (out.stats->clustersPerDepth.size() <= depth) {
        out.stats->clustersPerDepth.resize(depth + 1, 0);
        out.stats->trianglesPerDepth.resize(depth + 1, 0);
    }

    for (size_t c = 0; c < clusterCount; c++) {
        const auto& cluster = clusters[c];
        auto triangleCount = cluster.index_count / 3;
        out.localVertices.resize(cluster.index_count);
        out.localTriangles.resize(cluster.index_count);
        auto vertexCount = clodLocalIndices(out.localVertices.data(), out.localTriangles.data(), cluster.indices, cluster.index_count);
        meshopt_optimizeMeshlet(out.localVertices.data(), out.localTriangles.data(), triangleCount, vertexCount);
        auto bounds = meshopt_computeMeshletBounds(out.localVertices.data(), out.localTriangles.data(), triangleCount, positions, mesh.vertices.size(), sizeof(PackVertex));

        PackMeshlet meshlet;
        meshlet.vertexOffset = (uint32_t) mesh.meshletVertices.size();
        meshlet.triangleOffset = (uint32_t) mesh.meshletTriangles.size();
        meshlet.vertexCount = (uint32_t) vertexCount;
        meshlet.triangleCount = (uint32_t) triangleCount;
        meshlet.center = {bounds.center[0], bounds.center[1], bounds.center[2]};
        meshlet.radius = bounds.radius;
        meshlet.cone = {bounds.cone_axis_s8[0], bounds.cone_axis_s8[1], bounds.cone_axis_s8[2], bounds.cone_cutoff_s8};
        for (size_t v = 0; v < vertexCount; v++) {
            mesh.meshletVertices.push_back(out.localVertices[v]);
        }
        for (size_t t = 0; t < triangleCount; t++) {
            const auto* corner = &out.localTriangles[t * 3];
            mesh.meshletTriangles.push_back((uint32_t) corner[0] | ((uint32_t) corner[1] << 8) | ((uint32_t) corner[2] << 16));
        }
        mesh.meshlets.push_back(meshlet);

        // The cluster is replaced by this group's simplified version (its parent), and replaces the group it was simplified from (refined),
        // whose simplified bounds are its own. Original geometry replaces nothing: error 0, at its own bounds.
        auto parent = toLod(group.simplified);
        std::array<float, 5> self = {cluster.bounds.center[0], cluster.bounds.center[1], cluster.bounds.center[2], cluster.bounds.radius, 0.0f};
        if (cluster.refined >= 0) {
            self = toLod(out.groups[(size_t) cluster.refined]);
        } else {
            out.originalClusters++;
        }
        PackMeshletLod lod;
        lod.selfCenter = {self[0], self[1], self[2]};
        lod.selfRadius = self[3];
        lod.selfError = self[4];
        lod.parentCenter = {parent[0], parent[1], parent[2]};
        lod.parentRadius = parent[3];
        lod.parentError = parent[4];
        lod.depth = depth;
        mesh.meshletLods.push_back(lod);

        out.stats->clustersPerDepth[depth]++;
        out.stats->trianglesPerDepth[depth] += triangleCount;
    }
    return groupId;
}

// Locks every vertex whose position more than one submesh uses, so each submesh's DAG keeps the border between them in place.
auto submeshBorderLocks(const MeshPack& mesh) -> std::vector<unsigned char> {
    std::vector<unsigned char> locks(mesh.vertices.size(), 0);
    if (mesh.submeshes.size() < 2) {
        return locks;
    }
    std::vector<unsigned int> remap(mesh.vertices.size());
    meshopt_generatePositionRemap(remap.data(), mesh.vertices.front().position.data(), mesh.vertices.size(), sizeof(PackVertex));
    constexpr uint32_t unused = UINT32_MAX;
    constexpr uint32_t shared = UINT32_MAX - 1;
    std::vector<uint32_t> owner(mesh.vertices.size(), unused);
    for (uint32_t s = 0; s < (uint32_t) mesh.submeshes.size(); s++) {
        const auto& submesh = mesh.submeshes[s];
        for (uint32_t i = 0; i < submesh.indexCount; i++) {
            auto canonical = remap[mesh.indices[submesh.indexOffset + i]];
            if (owner[canonical] == unused) {
                owner[canonical] = s;
            } else if (owner[canonical] != s) {
                owner[canonical] = shared;
            }
        }
    }
    for (size_t v = 0; v < mesh.vertices.size(); v++) {
        if (owner[remap[v]] == shared) {
            locks[v] = meshopt_SimplifyVertex_Lock;
        }
    }
    return locks;
}

} // namespace

auto buildClusterLod(MeshPack& mesh) -> ClusterLodStats {
    PROFILE_ZONE_DETAIL("BuildClusterLod", Assets);
    auto started = std::chrono::steady_clock::now();
    ClusterLodStats stats;
    stats.submeshes = (uint32_t) mesh.submeshes.size();
    mesh.meshlets.clear();
    mesh.meshletVertices.clear();
    mesh.meshletTriangles.clear();
    mesh.meshletLods.clear();
    mesh.clusterLodDepths = 0;
    if (mesh.vertices.empty()) {
        for (auto& submesh : mesh.submeshes) {
            submesh.meshletOffset = 0;
            submesh.meshletCount = 0;
            submesh.originalMeshletCount = 0;
        }
        return stats;
    }

    auto config = clodDefaultConfig(meshletMaxTriangles);
    config.max_vertices = meshletMaxVertices;
    const std::array<float, attributeCount> weights = {
        normalWeight,
        normalWeight,
        normalWeight,
        colorWeight,
        colorWeight,
        colorWeight,
        texCoordWeight,
        texCoordWeight,
    };
    auto locks = submeshBorderLocks(mesh);

    int maxDepth = 0;
    for (auto& submesh : mesh.submeshes) {
        submesh.meshletOffset = (uint32_t) mesh.meshlets.size();
        submesh.meshletCount = 0;
        submesh.originalMeshletCount = 0;
        if (submesh.indexCount < 3) {
            continue;
        }
        std::span<uint32_t> indices(mesh.indices.data() + submesh.indexOffset, submesh.indexCount);
        meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), mesh.vertices.size());

        clodMesh input = {};
        input.indices = indices.data();
        input.index_count = indices.size();
        input.vertex_count = mesh.vertices.size();
        input.vertex_positions = mesh.vertices.front().position.data();
        input.vertex_positions_stride = sizeof(PackVertex);
        input.vertex_attributes = mesh.vertices.front().normal.data();
        input.vertex_attributes_stride = sizeof(PackVertex);
        input.vertex_lock = locks.data();
        input.attribute_weights = weights.data();
        input.attribute_count = attributeCount;
        input.attribute_protect_mask = attributeProtectMask;

        DagOutput out;
        out.mesh = &mesh;
        out.stats = &stats;
        clodBuild(config, input, [&out](clodGroup group, const clodCluster* clusters, size_t clusterCount) -> int { return outputGroup(out, group, clusters, clusterCount); });

        submesh.meshletCount = (uint32_t) mesh.meshlets.size() - submesh.meshletOffset;
        submesh.originalMeshletCount = out.originalClusters;
        maxDepth = std::max(maxDepth, out.maxDepth);
    }
    mesh.clusterLodDepths = mesh.meshlets.empty() ? 0 : (uint32_t) maxDepth + 1;
    stats.depths = mesh.clusterLodDepths;
    stats.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return stats;
}
