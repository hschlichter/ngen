# The view takes a repacked layer without composing and placing everything again

**Status. Landed.** 2026-12-22. Recorded in [ADR 103](adr/0103_composer_keeps_what_a_changed_pack_does_not_reach.md). The editor's side is
[plan_editor_responsiveness.md](plan_editor_responsiveness.md).

## Current state

- When a layer pack arrives changed, `WorldComposer::addPack` calls `dropKept()`: "contents don't record the packs they read, so none is
  kept" (`src/world/worldcomposer.cpp`). Every prototype and level content is composed again with a new `WorldContent::version`.
- `ViewScene::place` then sees placed contents with a new version and takes a full pass (`fullPass`, "every placement looked at").
- Measured on the stream world, one transform edit of `/World/Regions/R_0_0` in `root.usda`: compose 124 ms, with 10,200 `ContentComposed`
  events, then placement 673 ms (26,025 slots updated); about 0.8 s before the edit shows.
- The stage itself is composed again on every compose; kept contents are found again by their key (`prototypeKey`, `nodeKey`), which a
  changed arc changes, so a structural change already makes new contents.

## Scope

**In**

- `addPack` of a changed pack keeps every content the change can't reach.
- Placement then rebuilds only what changed (no full pass when no placed content changed).
- A check that an incremental compose equals a fresh one.

**Out**

- Composing the stage incrementally (it is composed again each time; 28,395 prims on the stream world).
- The asset server's settle and repack time.

## Decisions

1. **A change is the set of prim paths whose specs differ** between the old and the new pack (`PackPrim` compared whole), with the parents of
   specs added or removed (their children changed). A change to the layer's own fields (sublayers, default prim, up axis, meters per unit)
   drops every kept content, as now.
2. **A content records the sites it read**: per layer stack, the path prefixes of the non-inert nodes of every prim it composed, a prefix
   covering the paths under it. A content is reached by a change when a layer of one of its stacks changed at or under one of its prefixes.
   - An ancestor's change doesn't reach it: what an ancestor's spec can change in a descendant's composition (arcs, variant selections)
     changes the descendant's key, so the stage, composed every time, finds a new content.
   - Inert nodes (an instance's opinions a prototype doesn't keep) are left out, so a prototype isn't composed again for an edit of one
     instance.
3. **A reached content is released in place** (`releaseUnreached`'s emptying: same index, new version), and so is every kept content that
   uses a released prototype, since a prototype is composed again only by the content composing its instance. A released level is composed
   again by `resolve`, which links every level each compose.
   - Rejected: recording the packs read without paths. The root layer is on every prim's index, so an edit of it would drop everything.

## Steps

1. `operator==` defaulted on `PackValue`, `PackAttribute`, `PackRelationship`, `PackPlacement`, `PackPrim` (`scenepacktypes.h`).
2. `WorldComposer`: `ContentInfo::sites` (stack id → prefixes), filled in `composePrim`; `addPack` diffs a changed pack (`changedPaths`) and
   calls `invalidate(assetId, paths)` in place of `dropKept()`, which releases what is reached and the users of released prototypes;
   `Stats::invalidated`.
3. `ViewScene`: `PacksComposed` says how many contents the refresh kept and composed; `ContentComposed` unchanged.
4. `ngen-worldcheck --swap <id>=<other id>`: compose, then add the other asset's pack as `<id>`, compose again, and print; `--replace
   <id>=<other id>` composes with the other pack from the start. The two outputs are compared.
5. READMEs (world, view).

## Visibility

- **Records**: the view's `scenethread` record gains the last compose's `invalidated` and `kept` contents.
- **Log**: `PacksComposed` gains `invalidated` and `kept`.
- **CLI**: `ngen-worldcheck --swap` and `--replace`.
- **UI**: none: the scene thread has no window of its own; the profiler's zones show the compose and placement times.

## Verification

- `ngen-worldcheck --swap root.usda=<edited copy>` prints the same as `--replace` with the same pair, on the stream world and on
  `assets/layered`, for an edit of a transform, of a prim inside a level, and of a referenced asset.
- One transform edit of `/World/Regions/R_0_0` in the editor: `PacksComposed` keeps every level content, no "every placement looked at",
  `SceneReady` under 400 ms after `LayerSaved`.
- An edit inside a referenced asset (the oak's thresholds) composes again only the contents that use the asset.
- No warnings or errors.

## Where the code differs

- The `scenethread` record's compose gains `invalidated` and `allDropped`, not a `kept` count: `held` already says what is kept.
  `PacksComposed` gains `composed` and `invalidated`.
- A prototype's kept nodes are noted as its sites too (`composePrototype`), since its root's children are read at them.

## Results

- `ngen-worldcheck --swap` printed the same as `--replace` for every edit tried: on the stream world's root layer (levels of two regions
  set), a region's transform (0 contents released of 5,100), the `full` level prim's visibility (1), a new `over` inside the level (1), a
  heuristic's thresholds (0); on the instanced oak scene, a level's transform and a heuristic's thresholds (the prototype, 1); on
  `assets/layered`, a transform and a new prim in the referenced, instanced `model.usda` (3 prototypes) and a transform and a variant
  selection in the stronger sublayer (0).
- In the view, a transform edit of `/World/Regions/R_0_0`: `PacksComposed` "0 contents composed, 0 released"; `PlacementsChanged` 3
  placements built in 16.4 ms (673 ms before, "every placement looked at"); `SceneReady` 355 ms after `LayerSaved` (1.1 s before). An edit
  inside a tile's level released and composed 2 contents, placed in 3.7 ms.
- No warnings or errors from the compose.

## Deferred / follow-ups

- Composing only the changed part of the stage: when the stage's compose time dominates an edit.
