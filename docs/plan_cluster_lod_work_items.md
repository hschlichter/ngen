# Cluster LOD work items: emit only the depths an instance can draw, size the buffer by the meshes' own meshlets

**Status. Landed.** The "Bounded work items" follow-up of [plan_cluster_lod.md](plan_cluster_lod.md). Decisions 1–3 locked 2026-12-06,
each as recommended; landed 2026-12-07 ([ADR 90](adr/0090_cluster_lod_depth_range.md), Results below).

## Current state

Cluster LOD ([ADR 89](adr/0089_cluster_lod_for_every_mesh.md)) makes every cluster of every DAG depth a meshlet in the pool and a work item: the
instance cull (`shaders/instancecull.comp`, modes cull, occlusion and scatter) writes all of a drawn instance's `meshletCount` meshlets into
`cull.workitems` for each draw list it is in, and the task shader (`shaders/meshlet.task`) rejects the clusters `clusterSelected` does not pick.
`Renderer` reserves the buffer for every live instance's meshlets twice (`drawLists.ensureWorkCapacity(drawLists.liveMeshlets() * 2, …)`), and
`liveMeshlets` counts every depth. Two costs follow:

- **Memory.** The test world's flight reserved 73.3 million work items (8 bytes each, one buffer per frame context) where off reserved 31.3
  million, and the GPU used 9.2 million at the flight's end (off: 7.0 million). The growth to 73.3 million once lost the device on this machine
  (plan_cluster_lod.md, Results 8).
- **Task shader work.** Sponza at the default camera tests 44,598 work items for 2,460 drawn; 42,114 are LOD-rejected. With
  `render.clusterLod.enabled` off, the coarser clusters are still work items (23,634 LOD-rejected), a deviation ADR 89 records.

A submesh's clusters lie in the pool ordered by DAG depth: `clodBuild` outputs its groups depth by depth, and `clusterlodbuild.cpp` appends each
group's clusters as it gets them. Every depth from 0 to the submesh's last has at least one cluster.

## Scope

In:
- A per-depth summary of each cluster-LOD submesh: its meshlet range, a sphere enclosing every cluster's error spheres at that depth, the
  smallest own error and the largest parent error there. Computed when the mesh is placed in the pool, from its `meshletLods`.
- The instance cull picks, per drawn cluster-LOD instance, the depths the per-cluster test could select, from the main camera, and emits only
  those depths' meshlets. The same range in cull, occlusion and scatter.
- The work-item reservation from the meshes' own meshlets (depth 0) instead of every depth.
- A counter of the work items the depth range left out, in the `culling` record and the Culling and LOD windows.

Out:
- Changing selection itself (`clusterSelected` stays the per-cluster test; the range only leaves out clusters it would reject).
- BVH traversal (`clodBuildHierarchy`): plan_cluster_lod.md Deferred, with its trigger.
- Sizing the work items from what the GPU emitted, for every mesh: the roadmap's "work items sized to the meshlets drawn rather than twice the
  live ones" ([plan_meshlet_performance.md](plan_meshlet_performance.md)), decision 2's option B.
- A pack format change: the summary is derived from what the pack already holds.

## Decisions

Locked 2026-12-06: 1 A, 2 A, 3 A.

### 1. Where clusters are left out

- **A. The instance cull, by depth range** (recommended). One test per drawn instance, not per view: selection has one eye. A depth is left
  out when no cluster there can be selected: *too fine* when even its largest parent error, at the nearest any of its spheres can be, projects
  at or under the threshold; *too coarse* when even its smallest own error, at the farthest, projects over it. The range kept runs from the
  first depth that isn't too fine to the last that isn't too coarse. Every cluster `clusterSelected` picks is inside it, so the image does not
  change. Costs a summary read per depth (at most 16) for each drawn cluster-LOD instance, in each of cull, occlusion and scatter.
- **B. BVH traversal**: exact and logarithmic, but a hierarchy in the pool, a traversal of its own, and a dispatch per level or a persistent
  queue. Deferred with its trigger in plan_cluster_lod.md.
- **C. Only resize the buffer** (decision 2), leaving the task shader's LOD-rejected work as it is.

I lean A: it is a contiguous range per instance in the shaders that already write the work items, no new pass, and it ends the
`enabled`-off deviation (with selection off the range is depth 0 alone). Pushback welcome.

### 2. How the work-item buffer is sized

- **A. Twice the live instances' depth-0 meshlets** (recommended): `liveOriginalMeshlets() * 2`, which with cluster LOD off is today's value,
  and the existing growth on overflow for a frame that needs more. Cluster LOD then reserves what off reserves. A near instance can still emit
  more than its depth-0 meshlets (its range may span depths 0 to 2): that is what the overflow growth is for, and what the factor 2 already
  stands for.
- **B. From what the GPU emitted** (the totals readback), with headroom: the smallest buffer, for off too, but a frame whose need jumps (a turn
  or a cut) draws without the meshlets that don't fit until the growth is ready, a frame or more of missing geometry. It is the roadmap's
  separate item, with its own trigger.
- **C. Keep every depth twice.** The memory cost stays.

I lean A: it bounds cluster LOD to off's reservation without changing what off does.

### 3. Where the summary lives

- **A. A parallel table at the meshlet pool's positions** (recommended), as `GpuMeshletLod` is: the submesh's depth *d* at its first meshlet's
  position + *d* (each depth has a cluster, so the submesh has room). `GpuClusterDepth`, 32 bytes, one more `Pool::Meshlets` target
  (`gpuscene.pool.clusterdepths`). The instance cull finds it from what it already reads (the mesh entry and the instance's meshlet offset); no
  field is added to the 48-byte `GpuCullRecord`. Most entries are unused: 32 bytes per pool meshlet, about 8.5 MB at the test world's pool.
- **B. Records of their own** per submesh, with an offset: `GpuCullRecord` has no room for it, so it grows past 48 bytes or the offset goes
  through the mesh table per submesh.
- **C. In the pack** (format version 7): computed once at pack time, but every pack is repacked, for data the loader derives in one pass.

I lean A, computed in `GpuScene::placeMesh` from `MeshDesc::meshletLods`.

## Steps

1. **The summary.** `src/renderer/gpuscene.h`:

   ```cpp
   // One DAG depth of a cluster-LOD submesh, at the meshlet pool position of the submesh's first meshlet plus the depth: a sphere around
   // every error sphere of the depth's clusters (their own and their parent group's), the smallest own error and the largest parent error
   // there (FLT_MAX with a terminal group), and where the depth's meshlets end, from the submesh's first. depthCount is the submesh's.
   struct GpuClusterDepth {
       glm::vec3 center = glm::vec3(0.0f);
       float radius = 0.0f;
       float minSelfError = 0.0f;
       float maxParentError = 0.0f;
       uint32_t meshletEnd = 0;
       uint32_t depthCount = 0;
   };
   static_assert(sizeof(GpuClusterDepth) == 32);
   ```

   `GpuScene` gains `GrowableBuffer clusterDepths` beside `meshletLods`, a `Pool::Meshlets` target, `Upload::Kind::MeshClusterDepths`, the
   `GeometryPoolStats::clusterDepths` use, and `clusterDepthBuffer()`. `placeMesh` builds the records per submesh from `meshletLods` (a
   submesh whose meshlets are not ordered by depth gets none, and its instance is not flagged: a `ClusterDepthsUnordered` warning).
2. **The instance flag.** `gpuInstanceClusterLod` is set only for a submesh with records (`placement.cpp` and `GpuScene`'s instance record).
3. **The range.** `shaders/instancecull.comp`: the cull descriptor set gains the instance records (the model, for the scale and the position)
   and the depth records. `meshletRangeIn(inst, mesh) -> uvec2` replaces `meshletsIn`: for a flagged instance it reads the depth records and
   returns the first meshlet and the count of the depths kept (decision 1 A, with a small margin on the threshold so float rounding never
   leaves out a cluster the task shader would select); otherwise the whole submesh. Cull and occlusion count it, scatter writes it, and the draw
   record's `meshletCount` and `firstItem` follow. The projection is `meshlet.glsl`'s, shared: `projectedError` moves to a file both include.
4. **The counter.** `counterDepthSkipped` in the instance cull's counters (work items left out, every draw list); `CullResult::depthSkipped`;
   the `culling` record's `meshlets.depthSkipped`.
5. **The reservation.** `Renderer` reserves `drawLists.liveOriginalMeshlets() * 2`; the growth status `DrawLists` reports (`workGrowth.statusOf`) uses the same need.
6. **Docs.** `src/renderer/README.md` ("Cluster LOD" and "Work items"), ADR 89's deviation on `enabled` off answered, `GLOSSARY.md` (*depth
   range*).

## Visibility

- `culling` record: `depthSkipped`, the work items the depth range left out this frame. `tested` and `lodRejected` keep their meaning, over
  the work items that are written.
- `gpuscene` record: `geometryPool.clusterDepths` and the `cull.workitems` growth, whose need is now the depth-0 meshlets twice.
- Culling window: the "Cluster LOD selected" row shows the depth-range skips beside LOD-rejected. LOD window's Cluster LOD section: the same
  count.
- One cvar, added while building it: `render.clusterLod.depthRange` (on by default; off gives the task shaders every depth again), so one build
  compares the range against every depth, and a range problem can be told from a selection problem. Also in the LOD window's Cluster LOD
  section. No new RPC method or console command.
- The render debugger: `gpuscene.clusterdepths` (`GpuClusterDepth`) and the counters' `depthSkipped.view*`.

## Verification

1. **The image is unchanged.** Sponza at the default camera, at 1 and 8 pixels, and the sphere at 1, 8, 32 and 128 pixels: screenshots
   byte-identical to the ones before the change, and the camera's `meshlets.drawn`, `triangles` and `drawnByDepth` equal.
2. **Fewer work items.** Sponza at the default camera, 1 pixel: `tested` falls from 44,598, and `tested + depthSkipped` equals 44,598.
3. **Off draws depth 0 alone.** `render.clusterLod.enabled` off: `lodRejected` is 0.
4. **The reservation.** On the test world, `cull.workitems` capacity at `flight_10` and at the flight's end is no more than off's (31.3
   million), with no `MeshletWorkFull`; the flight completes with no `GeometryPoolFull` and no errors.
5. **Cost.** Recorded, not pass or fail: the instance cull passes' GPU time and the frame's, at `flight_10`, before and after.
6. **Visibility.** The records and windows above answer, through `./ngen-cli introspect` and a `--show-ui` screenshot.

## Results

Measured 2026-12-06 and 07, release build, on the APU this machine has. Before the code, every submesh of Sponza's packs (407) and of every
20th of the test world's (2,071) was checked: all in depth order, and each with one terminal group, at its last depth, so no depth below the
last is kept at every distance by a stuck group.

1. **The image is unchanged: passed.** With `render.clusterLod.depthRange` on and off in the same run: Sponza at 1 and 8 pixels and with
   selection off, and the sphere at 1, 8, 32 and 128 pixels, byte-identical screenshots, and equal `drawn`, `triangles` and `drawnByDepth`
   (Sponza at 1 pixel 2,460 meshlets, 178,507 triangles; the sphere 9,522, 3,264, 1,523 and 1,144 triangles, as in plan_cluster_lod.md).
2. **Fewer work items: passed.** Sponza at 1 pixel: `tested` 5,053 and `depthSkipped` 39,545, together 44,598; LOD-rejected 2,569 (42,114 with
   every depth). At 8 pixels 1,229 tested and 43,369 skipped. The cascades add up the same way (cascade 2: 6,519 and 82,290 of 88,809).
3. **Off draws depth 0 alone: passed.** Selection off: `lodRejected` 0, with 23,634 depth-skipped and 20,964 tested.
4. **The reservation: passed on the need, 1.3% over on the capacity.** The test world's flight (59 cameras, 26,845 m) completed with no
   `MeshletWorkFull`, no `GeometryPoolFull` and no errors (32 `GrowthBehind` warnings, off has 30). The work items' largest need was 16.25
   million (off: 16.84 million; every depth: 41.6 million), and the buffer grew to 31.7 million (off: 31.3 million, every depth: 73.3
   million): the growth steps landed differently, not the need. The device heap ends at 8.4 GB (every depth: 10.0 GB; off: 7.05 GB); what is
   left over off is the larger meshlet pool and the instance and draw-record buffers taking one growth step more for the same 3.7 million
   instances, as in plan_cluster_lod.md's flight. Available memory fell to 1.5 GB once, with other worktrees' servers running.
5. **Cost: none measured.** At `flight_10`, range on against off in the same run: the instance cull passes 3.44 ms against 3.50 ms (one frame
   each), the GPU frame's median over 120 frames 15.9 ms against 15.7 ms, within the run-to-run spread. The camera there: 22,043 skipped,
   251,315 tested, 6,460 LOD-rejected (with every depth 273,358 tested, 28,503 LOD-rejected); the test world's meshes are mostly near, so the
   range saves less there than on Sponza.
6. **Visibility: passed.** The `culling` record's `depthSkipped` per view, the `gpuscene` record's `geometryPool.clusterDepths` (7,696 records
   at `flight_10`) and the cvar answer. A `--show-ui` screenshot on Sponza: the LOD window's checkbox and "39545 left out by depth, 2569
   LOD-rejected", the Culling window's "Instance culling kept … 5053" and its cascades' depth-skipped column (4,741 for cascade 1). The Culling
   window's default width cuts its "Cluster LOD selected" row after the LOD-rejected count, as it cut that row before.

Deviations: the `render.clusterLod.depthRange` cvar (Visibility); the depth order made a pack rule (`readMeshPack`) rather than a per-mesh
fallback with a warning, because the flag is set at placement, before the mesh is in the pool, so a flag that depends on GPU state could not be
trusted; the depth records are written whenever the LOD records are, for a one-depth mesh too.

## Open questions

- ~~The threshold margin.~~ 1% held: every comparison in Results 1 is byte-identical.

## Deferred / follow-ups

- **The range kept per slot**, so occlusion and scatter read it instead of computing it again. Trigger: the instance cull passes cost more than
  0.3 ms more with the range than without.
