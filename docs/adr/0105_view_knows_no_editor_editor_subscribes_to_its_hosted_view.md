# 105. The view knows no editor: the editor subscribes to the view it hosts and drives it through the view's own methods

Date: 2026-12-23

## Status

Accepted

Supersedes the part of [ADR 98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md) where views attach with `--editor`.

## Context

ADR 98 had a view attach to an editor: started with `--editor=<port>`, the view connected to the editor and called its `view.editor.attach`;
the editor connected back. The view sent `selection.set` and `prim.setTransform`, and took `view.editor.select` and `view.editor.preview`.
That came before the editor hosted its view ([plan_editor_view_pixels.md](../plan_editor_view_pixels.md)). Since then every view of an editor
is its hosted 3D View, which it starts itself, and the view's editor feature was a relic: code in the view (`ViewEditorLink`) whose only
purpose was a process the view didn't need to know about. The RPC layer had no subscription but the log's, so a view could only tell an editor
of a change by calling it.

## Decision

Decided with Henrik on 2026-12-23 ([plan_view_editor_link_removal.md](../plan_view_editor_link_removal.md)).

- **The view has no editor feature.** `ViewEditorLink`, `--editor`, `view.editor.attach`, `view.editor.select` and `view.editor.preview` are
  gone; so is the editor's `view.editor.attach`. A view on its own shows and debugs; it starts on the Select tool, with no gizmo.
- **Every endpoint has topics** (`rpc.subscribe`, `rpc.unsubscribe`, `rpc.subscriptions`, answered on the I/O thread as `log.subscribe` is;
  `RpcEndpoint::publish`): a process tells the connections that asked what it changed by its own hand.
- **The view publishes `view.selection.changed` and `view.gizmo.released`.** A selection set with `view.select` isn't published: its caller
  set it, so a client setting the selection never hears it back, and two quick selections can't chase each other.
- **The editor finds its hosted view by pid** in the discovery files, connects, subscribes, and drives it through the view's generic methods:
  `view.select {prim, ifDrawn}`, `view.setLocalTransform` (the previews), `view.gizmo.tool`.
- Rejected:
  - the editor polling a view record each frame: two releases between polls merge, and it fills no documented gap;
  - the gizmos moving into the editor, drawn over the 3D View pane: the gizmos are the view's render extension, it is the largest change, and
    a gizmo edit starts in the view by an earlier decision;
  - keeping standalone views attachable: no one needs one beside the hosted view, and they would open the scene, not the editor's edits layer.

## Consequences

- Easier:
  - the view's code has no notion of an editor, and its two topics serve any client (an agent can subscribe to a view's selection);
  - the RPC layer has a subscription for anything a process wants to push, not only the log.
- Harder:
  - a second view of an editor needs a second 3D View pane, which doesn't exist yet;
  - a view's change reaches the editor a frame later than a call did (taken on the editor's main thread).

## Verification

- Sources: [plan_view_editor_link_removal.md](../plan_view_editor_link_removal.md); ADR 98.
- Code:
  - `src/rpc/rpctopics.*` (`RpcTopics`), `RpcEndpoint::publish`;
  - `src/view/viewnotices.*` (`ViewNotices`, held by `ViewFrame`); `view.select`, `view.setLocalTransform`, `view.translate` and the `notices`
    record in `src/view/scenecommands.cpp`; the gizmo release in `src/tools/toolshooks.cpp`;
  - `src/editor/editorviews.*` (`EditorViews::connect`, `update`); `ViewProcess::findEndpoint` (`src/editor/viewprocess.cpp`).
- Checked on `assets/layered` with the editor's hosted view: `rpc.subscriptions` on the view listed the editor's connection with both topics;
  `view.translate` on the view authored one transform edit in the editor's `history`, and undo restored `root.usda` byte for byte; `selection.set`
  in the editor selected in the view with `selectionsPublished` staying 0; a pick that hit nothing deselected in the editor
  (`selectionsReceived` 1). No warnings but one from a malformed call made by hand.
