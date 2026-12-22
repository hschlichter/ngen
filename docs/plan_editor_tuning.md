# Authoring the view's tuning through the editor

**Status. Landed.** 2026-12-22. Decisions 1–3 as proposed, decision 4 as (a) by Henrik. Recorded in
[ADR 101](adr/0101_editor_authors_attributes_where_their_strongest_opinion_is.md). Its decision 1 (author from the view's inspector) is
superseded by [plan_editor_tools.md](plan_editor_tools.md): the editor's own panes edit the values.

Supersedes [plan_view_windows.md](plan_view_windows.md). The hosted view already draws its windows in its frame
([ADR 99](adr/0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)), so they don't move into the editor. What moves is what changes
authored data: the view keeps showing what the runtime does, and the editor authors what the scene says.

## Current state

- LOD thresholds and streaming radii are tuned in the view as overrides that last until it closes (`LodTuning::overrides` in
  `src/view/viewscene.h`, set by the LOD and Streaming inspectors through `LodToolState::overrideRequests` and
  `StreamingToolState::radiiRequests`). An override is keyed by its authored root (`lodRootKey`: the content the root is composed in and its
  path there), so it covers every instance of an instanceable asset.
- [plan_lod_tool.md](plan_lod_tool.md) and [plan_streaming_tool.md](plan_streaming_tool.md) both defer writing tuned values back to USD, with
  the trigger "ngen-editor".
- The Hierarchy window's variant combo sets a session selection (`view.variant.*`, `src/view/hierarchycommands.cpp`); in an editor session it
  should be an edit.
- The editor edits a prim's transform and visibility, into the edit target layer of the stage's layer stack (`EditorStage::setLocalTransform`,
  `setVisible`), with exact undo by spec snapshots (`captureSpecs`, `restoreSpecs`). It saves and lists only the layer stack's layers.
- Gizmo edits start in the view: `ViewEditorLink::sendTransform` calls the editor's `prim.setTransform`, the editor authors and saves, and the
  changed layer pack drops the view's local opinion (`ViewScene::dropLocalOpinions`).
- A heuristic's `path` (`LodHeuristic::path`, `src/world/world.h`) is in its root's content: the stage, a prototype (relative, `/<name>`), or a
  LOD level. A prototype's `sourcePath` is its first instance's stage path.

## Scope

**In**

- An attribute edit in the editor: `prim.setAttribute` for the engine's attributes (floats, float arrays, ints, tokens), with undo.
- A variant selection as an edit: `prim.setVariant`.
- The editor's Properties pane lists the prim's engine attributes and its variant sets, editable.
- When the view is attached to an editor: an *Author* button in the LOD and Streaming inspectors sends the override to the editor, and the view
  drops the override once the changed layer pack arrives; the Hierarchy window's variant combo calls `prim.setVariant` instead of setting a
  session selection.

**Out**

- Payload load rules: they are the stage's load state, not authored data, and stay session state in the view.
- Camera bookmarks; the editor's Edit menu (selection already syncs).
- Moving any of the view's debug windows into the editor (see the superseded plan).

## Decisions

1. **Author from the view's inspector, not from an editor pane** (as proposed). It reuses the gizmo path: the view sends, the editor authors and
   saves, the changed layer replaces the override. The numbers are tuned where they are measured.
   - The alternative: an editor pane reading the `lodtool` and `streamingtool` records, with its own *Author*. A second copy of the inspector.
2. **One method for every attribute, `prim.setAttribute {prim, name, value}`** (as proposed), not one per kind. LOD, streaming and later edits
   share it, its undo and its History entry.
3. **Only the engine's attributes are editable** (as proposed): the names the USD packer keeps (`isEngineAttribute`, `src/asset/pack/usd/`),
   so the editor stays a tool for what the engine reads. The packer and the editor then share one list.
4. **An attribute edit goes where its strongest opinion is** (locked 2026-12-22, Henrik: option a). The view's override covers every instance
   of the authored root, so only an edit in the layer that authors the heuristic does the same. The editor then saves and undoes layers
   outside the layer stack, and lists them in Layers as assets.
   - Rejected: the edit target, as an `over` at the stage path. USD refuses it inside an instance, and outside one it covers one placement
     where the override covered all.

## Steps

1. `EditorStage::attribute(path, name)` and `setAttribute(path, name, value)` (the value as JSON: number, number array, string as a token);
   `EditorSession::setAttribute` with a spec snapshot for undo; `prim.setAttribute`, console `attr <prim> <name> <value>`; `prim.get` lists the
   prim's engine attributes. The engine attribute list moves to a header the packer and the editor share.
2. `EditorStage::variantSets(path)` and `setVariant(path, set, variant)`; `EditorSession::setVariant`; `prim.setVariant`, console
   `variant <prim> <set> <variant>`.
3. Properties: an Attributes section (each engine attribute, editable) and a Variants section (a combo per set).
4. View: `ViewEditorLink::sendAttribute` and `sendVariant`. The LOD inspector's *Author* (when attached) sends the heuristic's thresholds and
   blend thresholds; the Streaming inspector's sends its thresholds and `streaming:unloadThresholds`. The heuristic's stage path comes from its
   content: the path itself for the stage, the prototype's first instance's path joined with it for a prototype.
5. View: when a changed layer pack arrives and is placed, an override whose values the authored heuristic now holds is dropped
   (`ViewScene::dropAuthoredOverrides`, `LodOverridesDropped`). An override the layer doesn't hold stays until the view closes, as now.
6. View: when attached, the Hierarchy window's variant combo calls `prim.setVariant`; the session selection stays for a view on its own.
7. READMEs (editor, view, tools), `GLOSSARY.md` if a term appears, the plan index and roadmap; an ADR if decision 4 changes what the editor
   edits.

## Visibility

- **RPC methods**: on the editor, `prim.setAttribute` and `prim.setVariant`; `prim.get` gains `attributes` (each with the layer and path an
  edit goes to) and `variantSets`. On the view, `view.lod.author {root, heuristic?}`.
- **Console commands**: `attr`, `variant` on the editor; `lod-author` on the view.
- **Records**: the editor's `editor` record marks each layer `inLayerStack`; `history` entries carry the attribute or variant set, the layer
  and the path in it. The view's `editorlink` counts edits sent and failed, and `lodOverridesDropped`.
- **Log**: the editor's `EditAuthored`, `EditUndone`, `EditRedone` with `kind` `attribute` or `variant`; the view's `EditSent`, `EditFailed`,
  `LodOverridesDropped` and `OverrideAuthorFailed`.
- **UI**: Properties' attributes and variant sets; Layers' assets outside the stack; *Author* in the view's LOD and Streaming inspectors when
  attached; the Hierarchy window's variant tooltips say the editor authors the choice.

## Verification

- The oak (`oak_lod8.usda`) in the editor: change a distance threshold in the view's LOD inspector and press *Author*. The layer file holds the
  new thresholds; `lodtool` shows no override and the new value as authored; `LodOverridesDropped` is in the view's log. `edit.undo` restores
  the file's old value and the view follows.
- The same with streaming radii on a streaming root of the test world.
- A variant switch in the view's Hierarchy on a scene with variant sets authors the selection in the edit target, and a Reconnected view shows
  it.
- `prim.setAttribute` on a name the engine doesn't read is refused with a message; on a wrong type, likewise.
- No warnings in either log beyond those a check causes.

## Where the code differs

- Step 5: the override is dropped by comparing the authored heuristic with it after the layer is placed, not by a sequence noted when it was
  sent. That needs no state, and an edit the editor refused leaves the override standing.
- Step 4: the authoring is `authorLodOverrides` in `src/tools/lodtool.*`, which the LOD and Streaming windows and `view.lod.author` share; it
  finds the root's heuristics itself, not through the window's inspection. The heuristic's stage path joins the part of the root's stage path
  above its path in the content with the heuristic's path, which covers the stage, prototypes and levels alike.
- Floats are sent and shown by their shortest text (49.3, not 49.29999923706055), which converts back to the same float.
- The editor's events are `EditAuthored` and the rest with a `kind`, as the transform's are, not `AttributeSet` and `VariantSet`.

## Results

Checked headless on a copy of `oak_lod8.usda`, referenced by a test scene twice (`/World/OakA`, and `/World/OakB` instanceable) beside a cube
with a `size` variant set; the editor offscreen with its hosted view under validation:

- `prim.get` on `/World/OakA/LODHeuristics/imaging_distance` says an edit of `thresholds` goes to `assets/lodtest/oak_lod8.usda` at
  `/oak_lod8/LODHeuristics/imaging_distance`.
- `view.lod.override` then `view.lod.author` on `/World/OakA/Geom`: `diff` against the original file shows the one `thresholds` line changed;
  `editorlink` has `lodOverridesDropped` 1, and the inspector shows the authored values in force, not overridden. The log, in order:
  `LodTuningChanged`, `EditSent`, `EditAuthored`, `LayerSaved`, `AssetsRefreshRequested`, `LodOverridesDropped`.
- The same on the instanced `/World/OakB/Geom`, with thresholds and blend thresholds: both lines changed in the oak's file, and both oaks
  show them. Three `edit.undo`s restored the file byte for byte, and the view followed.
- `prim.setVariant /World/Box size big` authored the selection in the scene's file, and the view drew the cube at size 4; undo took it back.
- Refused: `size` (not an attribute a layer pack keeps), a string for a `float[]`.
- No warnings in either log beyond the oak's material library, which the test copy left out.

Not checked: the *Author* buttons and the Hierarchy window's variant combo by a click (the RPC path they share was); a streaming root's radii
(the same path, with `streaming:unloadThresholds`).

## Deferred / follow-ups

- Authoring the view's other session state (the LOD bias, preference and hysteresis are the view's, not the scene's): only if a scene should
  carry them.
- Editing any attribute, not only the engine's: when the editor is asked to author for other consumers.
