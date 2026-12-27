# The view loses its editor link: the editor drives the view it hosts

**Status. Landed.** Built on the branch `editor-tools`, merged into main with it (#26).

## Current state
- `ViewEditorLink` (`src/view/vieweditorlink.*`, held by `ViewFrame`): a view started with `--editor=<port>`, or asked with `view.editor.attach`,
  connects to the editor and calls its `view.editor.attach`; the editor (`EditorViews`) connects back. The view calls the editor's
  `selection.set` and `prim.setTransform`; the editor calls the view's `view.editor.select` and `view.editor.preview`.
- The gizmos are drawn only while an editor is attached (`ToolsHooks::gizmoTool`).
- The editor starts its hosted view with `--host=3 --editor=<port>` (`ViewProcess::spawn`) and sees it as `Running` once it attached.
- The link dates from before the editor hosted its view ([ADR 98](adr/0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md)).
  Now every view of an editor is its hosted 3D View, so the view needs no editor feature.

## Scope
- In: a generic subscription in `RpcEndpoint`; the view publishing its own selection changes and gizmo releases; the editor finding its
  hosted view by pid, subscribing, and driving it with generic view methods; removing the view's editor code and `--editor`.
- Out: standalone views attached to an editor (gone: a view on its own shows and debugs); several hosted views; the edits layer
  ([plan_editor_edits_layer.md](plan_editor_edits_layer.md), next).

## Decisions
- 2026-12-23, with Henrik: the view's changes reach the editor as notifications on a generic subscription (`rpc.subscribe`), as the log's
  are. Rejected: the editor polling a view record (two releases between polls merge), the gizmos moving into the editor (against the gizmos
  being the view's render extension, and the largest change).
- A view publishes only changes by its own hand: a pick, a key, the World window, a gizmo, `view.pick` and `view.translate` (stand-ins for a
  click and a drag). `view.select` isn't published: its caller set it. So the editor setting the view's selection never comes back as a change,
  and two quick selections can't chase each other.

## Steps
1. `src/rpc/rpcendpoint.*`: topics. The endpoint answers, on the I/O thread as `log.subscribe`:
   - `rpc.subscribe {topics: [string]}` → `{topics}` (this connection's topics after it);
   - `rpc.unsubscribe {topics?}` → `{topics}` (all when absent);
   - `rpc.subscriptions` → `{connections: [{connection, topics}], published: {topic: count}}`.
   `auto publish(const std::string& topic, const rpc::Json& params) -> size_t` sends the notification `topic` to every subscribed connection
   (any thread) and returns how many. A closed connection drops its topics.
2. `src/view/viewnotices.*` replaces `vieweditorlink.*` (`ViewFrame::notices`):
   - `setEndpoint(RpcEndpoint*)`; `update(selectedPath)` once a frame publishes `view.selection.changed {prim}` when the selection changed
     since it was last published or set by a call; `selectedByCall(path)`; `transformReleased(path, local)` publishes
     `view.gizmo.released {prim, matrix}`; `stats()`.
3. `src/view/scenecommands.cpp`: `view.select` gains `ifDrawn` (a prim that isn't drawn deselects instead of failing) and calls
   `selectedByCall`; `view.editor.preview` becomes `view.setLocalTransform {prim, matrix}`; `view.editor.attach` and `view.editor.select` go;
   `view.translate` and the gizmo release (`toolshooks.cpp`) call `transformReleased`. The `editorlink` record becomes `notices`.
4. `src/tools`: the gizmos are drawn while the tool isn't Select (`ToolsHooks::gizmoTool`); `view.gizmo.tool`'s `drawn` is that.
5. `src/apps/view.cpp`: `--editor` goes; the endpoint is handed to `ViewFrame::notices`.
6. `src/editor/editorviews.*`: `connect(pid, port)` replaces `attach`: it connects, subscribes to `view.selection.changed` and
   `view.gizmo.released`, and sends the selection (`view.select {prim, ifDrawn}`). Notifications are queued on the I/O thread; `update(session)`
   takes them on the main thread: a selection selects in the session (unless it is the session's), a release calls `session.setTransform`.
   Previews go out as `view.setLocalTransform`.
7. `src/editor/viewprocess.cpp`: no `--editor`; while `Starting` it looks for the view's discovery file (`view-<pid>.json`, every 100 ms) and
   calls `EditorViews::connect`; `Running` once subscribed. `src/editor/editorcommands.cpp`: the editor's `view.editor.attach` goes.
8. Docs: `src/rpc/README.md` (topics; the known gap "the log is the only subscription" closes), `src/view/README.md`, `src/tools/README.md`,
   `src/editor/README.md`, `REFERENCE.md`, `GLOSSARY.md` (Topic), `AGENTS.md`'s `ngen-cli editor` line.

## Visibility
- RPC: `rpc.subscribe`, `rpc.unsubscribe`, `rpc.subscriptions` on every endpoint; the view's `view.setLocalTransform`, `view.select`'s `ifDrawn`.
  Gone: `view.editor.attach` (view and editor), `view.editor.select`, `view.editor.preview`.
- Records: the view's `notices` (selections and releases published, subscribers, local opinions held and dropped, the gizmo tool) replaces
  `editorlink`; the editor record's `views` gain `selectionsReceived` and `releasesReceived`.
- Log: `ViewConnected`, `ViewSubscribed` in the editor; `NoticePublished` is not logged per notice (the record counts them).
- UI: none new; the toolbar's view status reads the same records.

## Verification
- The editor on `assets/layered` with its hosted view: the editor log shows `ViewConnected` and `ViewSubscribed`, the view's `rpc.subscriptions`
  lists the editor's connection with both topics.
- `view.translate` on the view authors one `prim.setTransform` edit in the editor's `history`; `view.pick` selects in the editor's record.
- `selection.set` in the editor selects in the view's `status`, and the view's `notices` shows no selection published for it.
- Selecting an undrawn prim (a Scope with nothing drawn) deselects in the view with no warning in either log.
- `rg -n 'editorLink|--editor|view\.editor' src` finds nothing; a standalone `ngen-view` draws no gizmo until `view.gizmo.tool` sets one.

## Deferred / follow-ups
- Several hosted views (a second 3D View pane): `EditorViews` already keeps a map by pid; triggers when a second pane is wanted.
- Records pushed through topics instead of polled (`ViewControls` polls the view's status twice a second): when polling shows in a profile.
