# 102. The editor's stage opens with no payload loaded and works on a thread of its own; calls wait in a queue; transforms preview in the views

Date: 2026-12-22

## Status

Accepted

Builds on [ADR 98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md): the saved layer stays the only authority over what a
view shows.

## Context

On the stream world (`assets/streamtest-world/world/root.usda`) the editor was unusable. `UsdStage::Open` loaded every payload: 22.3 s and
16.5 GB in `EditorTool::start`, before the window drew anything, and seconds more to let the stage go at exit. An edit cost the editor 8 ms,
but the view showed it about 1.1 s later, after the save, the repack, a compose of every content and a placement pass over every placement
([ADR 103](0103_composer_keeps_what_a_changed_pack_does_not_reach.md) takes the view's part). The panes read the stage every frame. Henrik
asked for everything to be instant or at least asynchronous ([plan_editor_responsiveness.md](../plan_editor_responsiveness.md)).

## Decision

Decided by Henrik on 2026-12-22 (the options presented after the measurement: 1, 2(a) and 3).

- **The stage opens with `UsdStage::LoadNone`**: what is inside a payload is loaded when asked for, from the Scene tree or `prim.load`.
  An editor needs the scene's structure, not every region's geometry.
- **Opening and loading run on a thread that holds the stage**: `EditorStage` hands its `UsdStage` to the worker and takes it back on the main
  thread when the work is done. Nothing on the main thread can read the stage while USD changes it, so no lock is needed and no reader can
  see a stage half loaded; the panes draw what they kept, disabled.
- **A call made while the stage is busy, or aimed inside a payload not loaded, is queued**: the payload starts loading, the call is made when
  the stage is back, and the RPC answers `{queued: true, loading}`. A view's gizmo edit or selection inside a region is then never refused.
- **The panes read the stage only when its revision moves** or the selection changes.
- **Transforms are previewed in the views**: every transform the editor edits, undoes or redoes, and a Properties field while dragged, goes to
  the attached views as `view.editor.preview`, a local opinion as a gizmo drag's, which the changed layer pack drops.
- Rejected:
  - opening with every payload loaded, but asynchronously: 16.5 GB is more than the machine can hold beside a view;
  - a lock around the stage: every reader would wait on a load, or need a try-lock path of its own;
  - refusing calls while busy: a view's edit or selection would be lost, and every client would have to retry;
  - selecting the payload's prim at once while its payload loads: the view's selection would jump to the region and back;
  - a preview of visibility, attributes and variants: the view keeps no local opinion of them; they arrive with the layer.

## Consequences

- Easier:
  - the editor's main loop starts 47 ms after launch on the stream world, the scene is open at 73 ms, at about 200 MB;
  - loading a region's payloads takes about 265 ms, a tile's 40 ms, while the editor keeps drawing;
  - a transform shows in the views about 75 ms after it is authored, before the repack.
- Harder:
  - the editor's stage grows with what is selected and edited inside payloads, as each such call loads its payload; nothing unloads it but
    the user;
  - an RPC call can succeed without having been made yet; its outcome is in the log (`EditAuthored`, `QueuedCallFailed`);
  - a view that misses a preview shows the edit when the layer arrives, as before.

## Verification

- Code: `EditorStage::beginOpen`, `beginLoad`, `poll`, `busy`, `unloadedPayloadAbove` and `Impl::run` (`src/editor/editorstage.cpp`);
  `EditorSession::update`, `load`, `deferred`, `preview`, `takePreviews`; `EditorPanes::refresh`, `childrenOf`; `EditorViews::update`;
  `prim.load` and `answerQueued` (`editorcommands.cpp`); the view's `view.setLocalTransform` (`src/view/scenecommands.cpp`), called
  `view.editor.preview` until [ADR 105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md).
- Checked on the stream world: `MainLoopStarted` 32–47 ms, `EditorSceneOpened` 73 ms, RSS 196 MB; `prim.load` of `/World/Regions/R_0_0` in 265
  ms with the editor's frames going on; a transform inside an unloaded tile answered `queued`, then `PayloadLoaded`, `EditAuthored`,
  `LayerSaved`; a transform of `/World/Regions/R_0_1` moved in the view 76 ms after `EditAuthored`, and the repack dropped the opinion without
  a move.
- Differs from the plan: `prim.load` takes any prim (its payloads and those under it), not only one with payloads.
