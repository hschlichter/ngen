# 89. Cluster LOD for every mesh

Date: 2026-11-19

## Status

Accepted

Amended by [ADR 90](0090_cluster_lod_depth_range.md): a cluster is a work item only inside its instance's depth range.

Amends [ADR 50](0050_usdlod_only_lod_convention.md) and [ADR 64](0064_meshlets_on_mesh_shaders.md). Implemented by
[plan_cluster_lod.md](../plan_cluster_lod.md), a prototype run built ahead of the roadmap's trigger for cluster LOD.

## Context

A mesh drew all its triangles at any distance, unless meshlet culling removed them. Detail fell only where an author made UsdLod levels, and
a level switch is a pop or a dither fade over a band ([ADR 69](0069_lod_heuristics_and_dither_fade.md)). ADR 50 recorded "there is no
automatic LOD generation" as a consequence of UsdLod being the only LOD convention. The vendored meshoptimizer (v1.3) ships a cluster DAG
builder, `clusterlod.h`, beside its demo, and the renderer already draws meshlets with task and mesh shaders (ADR 64), which is the unit a
cluster DAG selects in.

## Decision

Locked with Henrik on 2026-11-19 (the plan's decisions 1–7):

- **A cluster DAG for every mesh, at pack time** (Nanite style): each submesh's meshlets are grouped, each group simplified with its border
  locked and split into new meshlets, depth after depth, until the submesh stops reducing. Built with `clusterlod.h` as it ships, included
  from `external/meshoptimizer/demo/` by `ngen-packer-usd` alone and named in `build.cpp`. Every mesh, with no per-mesh opt-in: one path.
- **A switch per project**, the `usd` rule's parameter `clusterLod=on|off` in `pack.cpp`, on by default. Off packs flat meshlets as before: the
  baseline, and the only way to tell a DAG problem from a meshlet problem, so it stays.
- **The whole DAG is resident** whenever its mesh is: no cluster streaming. Residency stays authored and positional
  ([plan_streaming_lod.md](../plan_streaming_lod.md) decision 3).
- **Selection is a flat test per cluster in the task shader**, before the frustum test: a cluster draws where its parent group's projected
  error is over the threshold and its own is not. Every cluster is a work item. No hierarchy traversal.
- **One eye**: every view, the cascades included, selects from the main camera (`RenderSnapshot::lodEye`), as LOD groups pick
  ([ADR 72](0072_main_camera_decides.md)).
- **The threshold is in pixels**, a cvar (`render.clusterLod.threshold`, 1), with `render.clusterLod.enabled` to draw depth 0 alone.
- **The LOD records are a parallel table** at the meshlet pool's positions (`GpuMeshletLod`, 48 bytes, full floats), read only for instances
  flagged `gpuInstanceClusterLod` (a mesh of more than one depth).

ADR 50 is amended: UsdLod stays the only *authored* LOD convention, and "there is no automatic LOD generation" no longer holds: cluster LOD is
computed for every mesh. UsdLod keeps what a DAG can't do: payload levels (memory), proxies and impostors, empty levels, cheaper materials,
and the physics and audio domains. ADR 64 is amended: a mesh's meshlets are its DAG's clusters, every depth, and the task shader selects
among them before it culls.

Rejected (the plan keeps the reasons): an own builder on meshoptimizer's primitives; opting in per mesh by an `ngen:` attribute or by
triangle count; BVH traversal (`clodBuildHierarchy`); selecting per view for the cascades; merging the LOD record into `GpuMeshlet`, or a
separate pool behind the mesh table; half-float errors.

## Consequences

- Detail falls with distance inside every mesh, with no pops: Sponza at the default camera draws 178,507 triangles at 1 pixel against
  1,755,422 at full detail, and 36,492 at 8 pixels; 0.29% of its pixels differ from full detail by more than 8 levels at 1 pixel.
- Memory: about 1.2 to 1.3 times a mesh's flat meshlets with the LOD records (Sponza: 1.27 over 115 meshes). Even a mesh of a few meshlets
  builds a few depths: the inference that small meshes stop at one depth was wrong, though their cost is small in bytes.
- Pack time: about 1.5 to 1.8 times on a cold cache (Sponza: 10.0 s against 5.6 s off; the test world: 807 s of USD packing over 2,421
  files against 526 s over 2,415).
- Work items: every cluster is one, about twice the depth-0 meshlets; the work-item buffer is sized from them.
- The test world, at `flight_10`: the camera draws 4,200,643 triangles against 4,945,131 off, the GPU frame takes 14.9 ms against 15.3 ms, and
  the meshlet pool holds 155,319 meshlets against 73,673. Over the whole flight no `GeometryPoolFull`, but the device heap ends at 10.0 GB
  against 7.05 GB off. The part cluster LOD causes is mostly the work-item buffer: at its peak the flight needed 41.6 million work items, and
  the buffer grew to 73.3 million, 8 bytes each, per frame context (off's stopped at 31.3 million). The rest is the instance and draw-record
  buffers taking one growth step more in the same growth, for about the same 3.7 million instances. On this machine, whose GPU memory is system
  memory, that growth once ran out of memory while other processes held most of it, and the device was lost.
- Authored decimation chains (an asset's `lod0`–`lod2` of one mesh) are redundant: content made for the engine needs only `lod0`
  (`src/world/README.md`).
- A packer can now say what it did as a log event: a stdout line that is a JSON object with an `event` key is logged by the server as that
  event (`ClusterLodBuilt`), any other line stays a warning.

## Verification

Sources: Brian Karis, *Nanite: A Deep Dive* (2021); meshoptimizer's `demo/clusterlod.h` and its `nanite.cpp` demo.

Code: `src/asset/pack/clusterlodbuild.{h,cpp}` (the DAG), `src/asset/pack/scenepacktypes.h` (`PackMeshletLod`, format version 6),
`pack.cpp` (`clusterLod`, the `usd` rule's version 12), `src/apps/packerusd.cpp` (the `ClusterLodBuilt` line), `src/asset/server/assetserver.cpp`
(`logPackerLine`), `src/renderer/gpuscene.{h,cpp}` (`GpuMeshletLod`, the pool's `meshletLods` buffer), `shaders/meshlet.glsl`
(`clusterSelected`), `shaders/meshlet.task`, `src/renderer/drawlists.{h,cpp}` (`CullParams::clusterLodEye`, the counters), the `clusterlod`
debug view (`shaders/debugview.*`), `src/ui/lodwindow.cpp` and `cullingwindow.cpp`.

Where the code differs from the plan:
- `buildClusterLod` returns its statistics (`ClusterLodStats`) for the event; the plan's signature returned nothing.
- `ClusterLodBuilt` is printed by the packer as an event line and logged by the server: a packer has no log ring of its own.
- With `render.clusterLod.enabled` off, a mesh's coarser clusters are still work items and count as LOD-rejected; the plan's Verification 5
  expected 0 there. They are the work items cluster LOD does not draw, and the counts add up only with them.
- The work-item buffer's capacity was already in the `gpuscene` record (`growth`, `cull.workitems`): no `workItemCapacity` was added.
- The simplification weighs the vertex colour beside the normal and texture coordinate, and protects every attribute's seams
  (`clodDefaultConfig`'s permissive mode needs a protect mask).
- The plan expected a mesh of a few clusters to stop at one depth; `clusterlod.h` keeps simplifying such meshes down to one cluster.
