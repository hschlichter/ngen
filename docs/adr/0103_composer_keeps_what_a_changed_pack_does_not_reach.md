# 103. The composer keeps the contents a changed layer pack doesn't reach, by the sites each content read

Date: 2026-12-22

## Status

Accepted

## Context

`WorldComposer` keeps prototypes and level contents across composes ([ADR 53](0053_worldcomposer_composes_as_pcp.md), "Composed content is
kept across composes" in `src/world/README.md`), and ngen-view places each by its version ([ADR 67](0067_placement_tree.md)). But a pack
that arrived changed dropped every kept content, as contents didn't record what they read. On the stream world one transform edit in
`root.usda` composed 10,200 contents again (124 ms) and placed every placement again (673 ms): about 1.1 s before an editor's edit showed.
The editor's side of the same request is [ADR 102](0102_editor_stage_loads_nothing_and_works_on_its_own_thread.md);
[plan_view_incremental_repack.md](../plan_view_incremental_repack.md) is the plan.

## Decision

Decided by Henrik on 2026-12-22 (item 4 of the options, its plan drafted and carried out at his request).

- **A change is the set of prim paths whose specs differ** between the old and the new pack, `PackPrim` compared whole, with the parents of the
  specs added or removed. A change to the layer's own fields drops every kept content, as before.
- **A content records the sites it read**: per layer stack, the paths of the non-inert nodes of every prim it composed, each covering what is
  under it. A content is reached when a layer of one of its stacks changed at or under one of its sites.
- **A reached content is released in place**, and so is every content using a released prototype; the rest keep their version, so placement
  rebuilds only what changed.
- An ancestor's change reaches nothing below it: what it can change there changes the descendants' keys, and the stage, composed every time,
  finds new contents.
- Rejected:
  - recording the packs a content read, without paths: the root layer is on every prim's index, so an edit of it would drop everything;
  - composing the stage incrementally too: the stage is composed every time (28,395 prims, ~100 ms on the stream world), left for when it
    dominates.

## Consequences

- Easier: an edit of the root layer outside any level keeps every content; an edit inside a level composes that level; an edit of a
  referenced asset composes its prototypes and the contents holding their instances. On the stream world a transform edit shows 355 ms after
  it is saved, placement 16 ms instead of 673.
- Harder: correctness rests on the sites covering everything a content reads; a miss would leave a stale content. `ngen-worldcheck --swap`
  against `--replace` is the check, and is run on the stream world, the layered scene and an instanced asset.

## Verification

- Code: `changedPaths`, `siteCovers`, `ContentInfo::sites`, `Impl::noteSites`, `invalidate`, `release` (`src/world/worldcomposer.cpp`);
  `WorldComposer::Stats::invalidated`, `allDropped`; `operator==` on the pack types (`src/asset/pack/scenepacktypes.h`); `PacksComposed` and
  the `scenethread` record in the view; `--swap` and `--replace` in `src/apps/worldcheck.cpp`.
- Checked: `--swap` printed the same as `--replace` for 10 edits: four of the stream world's root layer (a region's transform, a level
  prim's visibility, a new spec inside a level, a heuristic's thresholds; 0, 1, 1 and 0 contents released of 5,100), two of the instanced oak
  (a level's transform, a heuristic's thresholds; its prototype released), four of the layered scene (two of a referenced and instanced
  model, three prototypes released; two of the stronger sublayer, none), each with and without levels set.
