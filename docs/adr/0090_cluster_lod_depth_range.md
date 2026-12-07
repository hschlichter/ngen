# 90. Cluster LOD's depth range in the instance cull

Date: 2026-12-07

## Status

Accepted

Amends [ADR 89](0089_cluster_lod_for_every_mesh.md). Implemented by [plan_cluster_lod_work_items.md](../plan_cluster_lod_work_items.md).

## Context

ADR 89 made every cluster of every DAG depth a work item and left selection to a flat test per cluster in the task shader. The work-item
buffer was reserved for every live instance's meshlets twice, every depth counted: the test world's flight reserved 73.3 million work items
against 31.3 million without cluster LOD, and that growth once lost the device on this machine, whose GPU memory is system memory. Sponza at
the default camera tested 44,598 work items to draw 2,460. A submesh's clusters lie in the pool in depth order, and a depth's clusters can be
bounded together: one sphere around their error spheres, their smallest own error and their largest parent error.

## Decision

Locked with Henrik on 2026-12-06 (the plan's decisions 1–3, each as recommended):

- **Instance culling keeps a depth range.** For each drawn cluster-LOD instance, once for every view (selection has one eye), the instance cull
  keeps the DAG depths whose clusters the task shader's selection could pick, as one range of the submesh's meshlets, and writes only those as
  work items. A depth is left out when even its bounds show its clusters can't be picked: too fine (its largest parent error, at the nearest,
  shows no more than the threshold) or too coarse (its smallest own error, at the farthest, shows more), with a 1% margin for rounding. The
  range holds every cluster selection picks, so the image doesn't change. Selection in the task shader stays as ADR 89 has it.
- **The work-item buffer is reserved for the depth-0 meshlets twice**, as without cluster LOD; a frame that needs more grows it, as before.
- **The depth records are a parallel table at the meshlet pool's positions** (`GpuClusterDepth`, 32 bytes, `gpuscene.pool.clusterdepths`): a
  submesh's depth d at its first meshlet's position plus d, derived from the LOD records when the mesh is uploaded. No pack change, and no
  field added to `GpuCullRecord`.
- **Depth order is a pack rule**: `readMeshPack` rejects a mesh pack whose submesh's clusters aren't in depth order from 0, every depth up
  to the last present.

ADR 89 is amended: a cluster is a work item only inside its instance's depth range; "every cluster is a work item" no longer holds, and with
`render.clusterLod.enabled` off the coarser clusters are no longer work items (ADR 89's deviation on that is answered).

Rejected (the plan keeps the reasons): BVH traversal (`clodBuildHierarchy`; plan_cluster_lod.md Deferred); only resizing the buffer; sizing the
work items from what the GPU emitted (the roadmap's separate culling item); records of their own per submesh; the records in the pack.

## Consequences

- The work-item need falls to what cluster LOD off has: the test world's flight needed at most 16.25 million (off 16.84, every depth 41.6) and
  reserved 31.7 million (off 31.3, every depth 73.3). Its device heap ends at 8.4 GB against 10.0 GB.
- The task shaders test fewer work items: Sponza at 1 pixel 5,053 of 44,598 (2,569 LOD-rejected against 42,114); the test world at
  `flight_10`, whose meshes are mostly near, 251,315 of 273,358.
- No measured cost: the instance cull passes and the GPU frame at `flight_10` within run-to-run spread with the range on and off.
- The instance cull reads the draw records' models (culling binding 17) and the depth records (binding 18) for drawn cluster-LOD instances, in
  each of cull, occlusion and scatter: the range is computed again in each rather than stored per slot.
- The depth records take 32 bytes per pool meshlet, most of them unused.
- `render.clusterLod.depthRange` gives the task shaders every depth again, to tell a range problem from a selection problem.

## Verification

Code: `shaders/instancecull.comp` (`meshletRangeIn`, `counterDepthSkipped`), `shaders/clusterlod.glsl` (the error formula, shared with
`meshlet.glsl`), `src/renderer/gpuscene.{h,cpp}` (`GpuClusterDepth`, `clusterDepthsOf`), `src/renderer/passes/instancecullpass.cpp` (bindings 17
and 18), `src/renderer/drawlists.{h,cpp}` (`counterDepthSkipped`, `MeshletCounts::depthSkipped`), `src/renderer/renderer.cpp` (the reservation),
`src/asset/pack/scenepack.cpp` (the depth order rule).

Where the code differs from the plan:
- `render.clusterLod.depthRange` was added: the plan had no cvar.
- The depth order is a pack rule rather than a per-mesh fallback with a `ClusterDepthsUnordered` warning: the instance flag is set at
  placement, before the mesh is in the pool, so a flag that depends on the GPU's copy could not be trusted.
- The flight's reserved work items came out at 31.7 million, 1.3% over off's 31.3 million, from where the growth steps landed; the need was
  below off's.
