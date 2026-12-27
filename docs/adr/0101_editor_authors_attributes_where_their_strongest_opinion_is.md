# 101. The editor authors an attribute where its strongest opinion is, a referenced asset's file included; a view's LOD tuning is authored through it

Date: 2026-12-22

## Status

Accepted; its view-side *Author* flow (the view's overrides authored through the editor) is superseded by
[104](0104_tools_that_change_the_scene_are_the_editors.md), where the editor's LOD and Streaming panes edit the values. The rule that an
attribute is authored where its strongest opinion is stays.

## Context

A view tunes LOD thresholds and streaming radii as overrides that last until it closes (`LodTuning`). An override is keyed by its authored
root (`lodRootKey`), so it covers every instance of an instanceable asset. The LOD and Streaming tools deferred writing it to USD to the
editor ([plan_lod_tool.md](../plan_lod_tool.md), [plan_streaming_tool.md](../plan_streaming_tool.md)).

The editor ([ADR 98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md)) authored transforms and visibility into the edit
target, a layer of the stage's layer stack. A heuristic is usually authored in an asset the scene references (`oak_lod8.usda`), not in the
layer stack. An `over` in the edit target can't reach it inside an instance, which USD refuses, and outside one it would cover one placement
where the override covered all.

The hosted view draws its own windows ([ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)), so the plan to move
them into the editor ([plan_view_windows.md](../plan_view_windows.md)) was superseded by moving only what edits authored data
([plan_editor_tuning.md](../plan_editor_tuning.md)).

## Decision

Decided by Henrik on 2026-12-22 (option a of the plan's open question; the rest as proposed).

- **An attribute edit goes where the attribute's strongest opinion is**, at the prim's path in that layer: a referenced asset's file for a
  prim the scene references, so every placement takes the value. The edit target when no layer authors it.
- **The editor edits, saves and undoes layers outside the layer stack.** One an attribute edit wrote to is listed in Layers as an asset; it is
  saved with autosave and undone by its specs, as any layer. It can't be the edit target.
- **One method for every attribute, `prim.setAttribute`**, limited to the attributes a layer pack keeps (`isEngineAttribute`, shared with the
  USD packer), the value as JSON in the attribute's type.
- **Tuning is authored from the view**, as gizmo edits are: *Author* in the LOD and Streaming inspectors and `view.lod.author` send each
  overridden value as `prim.setAttribute` on the heuristic's prim. The view drops an override once a changed layer pack, placed, holds its
  values, so nothing it draws changes.
- **A variant picked in an attached view is an edit** (`prim.setVariant`, in the edit target), not the view's session selection.
- Rejected:
  - authoring into the edit target as an `over`: refused inside an instance, and one placement where the override covered all;
  - an editor pane for the tuning reading the view's records: a second copy of the inspector, away from where the numbers are measured;
  - dropping an authored override by a sequence number noted at send time, as local opinions are: comparing the layer's values with the
    override's needs no state, and an edit the editor refused leaves the override standing;
  - moving the view's windows into the editor (plan_view_windows.md): the hosted view already shows them.

## Consequences

- Easier:
  - a tuning session ends in USD, with undo; the asset carries its LOD and streaming numbers to every scene that uses it;
  - an agent edits the engine's attributes of any prim, and `prim.get` says where an edit of each goes.
- Harder:
  - an edit can change a shared asset file, which every scene that uses it picks up; the Layers pane and the history name the file;
  - an override on a root reached through a plain reference covers that placement in the view, but its authored value reaches every
    placement of the asset.

## Verification

- Code:
  - `EditorStage::attributes`, `attribute`, `setAttribute`, `variantSets`, `setVariant`; `EditorLayer::inLayerStack`; `Impl::outside`;
  - `EditorSession::setAttribute`, `setVariant`; `prim.setAttribute`, `prim.setVariant` in `editorcommands.cpp`; `EditorPanes::drawAttributes`;
  - `src/asset/pack/usd/engineattributes.h`;
  - `authorLodOverrides` (`src/tools/lodtool.*`), `view.lod.author`; `ViewEditorLink::sendAttribute`, `sendVariant`;
  - `ViewScene::dropAuthoredOverrides`; `HierarchyWindowState::variantRequests`.
  - Since [ADR 104](0104_tools_that_change_the_scene_are_the_editors.md) and [ADR 105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md):
    `authorLodOverrides`, `view.lod.author`, `ViewEditorLink` with `sendAttribute` and `sendVariant`, `dropAuthoredOverrides` and
    `variantRequests` are gone; the editor's LOD and Streaming panes and Properties author through `setAttribute` and `setVariant`.
- Checked (the plan's "Results"): an override on an oak, authored, changed one line of the oak's file and dropped the override; the same
  through an instanced oak; undo restored the file byte for byte; a variant authored in the scene's layer reached the view.
