# 98. `ngen-editor` owns the stage in the app shell; edits reach views as saved layers; views attach with `--editor`

Date: 2026-12-21

## Status

Accepted; views attaching with `--editor` superseded by [ADR 105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md); the edit target is an edits layer over the scene, applied on save, by [ADR 106](0106_edits_go_to_an_edits_layer_save_applies_it.md)

Accepts the part of [ADR 58](0058_editor_process_owns_usd.md) that is built: the editor owns USD and the selection, and views apply gizmo
edits as local opinions. ADR 58's deltas stay proposed.

## Context

ngen-view renders from layer packs and links no OpenUSD ([ADR 52](0052_view_renders_layer_packs.md)), so nothing edited the scene. The
process split ([ADR 34](0034_process_split.md)) names the owner, `ngen-editor`, and ADR 58 its design: deltas against a manifest. How an
unsaved edit becomes packed data was left open. The roadmap's vertical slice step 3 (2026-10-14) asked for the thinnest editor that works end to
end first. A prototype in the `editor` worktree built it in a shell of its own, attaching to views by matching their label to the scene path.
The app shell ([ADR 96](0096_tools_in_an_app_shell_with_shared_widgets.md)) now gives every tool its window, panes and `app.*` names
([ADR 97](0097_app_names_every_tool_answers.md)). The editor is about to host the 3D view
([plan_editor_view.md](../plan_editor_view.md)), so the editor must keep its state when a view dies.

## Decision

Decided with Henrik on 2026-12-21 ([plan_editor.md](../plan_editor.md)).

- **The editor owns the authoring state: the stage, the history, the selection.** The Scene pane is the stage's prim tree, not a view's. It
  stays when a view crashes or isn't started. Henrik chose it over the view's runtime hierarchy for that reason.
- **An edit reaches the views as a saved layer.** With autosave (on by default) each edit, undo and redo saves the edit target layer. The asset
  server repacks it, and the views fetch it (`asset.changed`). Undo snapshots the layer's specs for the prim, so it leaves the file byte for byte
  as it was.
- **A view drops its local opinion when a changed layer arrives.** Each opinion carries a sequence number, and a refresh notes the sequence
  when it is asked for. So a gizmo edit doesn't jump back while its layer repacks, and needs no RPC to end.
- **Views attach with `--editor=<port>`** (or `view.editor.attach {port}` on the view):
  - the view connects to the editor and calls the editor's `view.editor.attach {port, pid}`;
  - the editor connects back to send the selection (`view.editor.select`);
  - the view sends `selection.set` and `prim.setTransform` on its own connection.
- **The editor runs in the app shell**, with the panes Scene, Properties, Layers and History, and File and Edit as toolbar menus. Every edit is
  a method and a console command.
- **OpenUSD is linked by the editor only**, through `EditorStage`, whose header has no USD types. Only `editorstage.cpp` and
  `usddiagnostics.cpp` build as C++20.
- Rejected:
  - attaching by discovery and the view's label (the prototype's way): two views of one scene, or a path spelled differently, attach wrongly
    or not at all;
  - the view's runtime hierarchy as the editor's tree: it is gone while the view is down;
  - deltas now (ADR 58): a protocol and a manifest to keep in step with the World, before the thinnest editor exists;
  - the prototype's own SDL-renderer shell in `src/apps/tool/`: the app shell is that shell.

## Consequences

- Easier:
  - an agent edits through the same methods a person's panes call, with undo;
  - a view crash costs nothing of the editor's;
  - several views attach to one editor.
- Harder:
  - every edit costs a repack of its layer, about 200 ms before views show it;
  - unsaved edits (autosave off) aren't shown until saved;
  - a scene that mustn't be written is edited through a layer that sublayers it.
- The old in-view editor code in `src/editor/scene/` and `src/editor/ui/` is gone. Git keeps it.

## Verification

- Sources: [plan_editor.md](../plan_editor.md); the prototype's `plan_editor_minimal.md` in the `editor` worktree; ADR 34, ADR 58.
- Code:
  - `src/editor/editorstage.*` (`EditorStage`, `captureSpecs`, `restoreSpecs`);
  - `src/editor/editorsession.*` (`EditorSession`, autosave);
  - `src/editor/editorviews.*` (`EditorViews::attach`);
  - `src/editor/editorcommands.*` (methods, console commands, the `editor` and `history` records);
  - `src/editor/editorpanes.*`;
  - `src/apps/editor.cpp` (`EditorTool`);
  - `src/view/vieweditorlink.*` (`ViewEditorLink`);
  - `ViewScene::dropLocalOpinions`;
  - `view.editor.attach`, `view.editor.select` and the `editorlink` record in `src/view/scenecommands.cpp`;
  - the gizmo release in `src/tools/toolshooks.cpp`.
  - `build.cpp`: the `editor` library and `ngen-editor`.
  - Since [ADR 105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md): `ViewEditorLink`, `view.editor.attach`,
    `view.editor.select`, the `editorlink` record and `EditorViews::attach` are gone; `EditorViews::connect` connects to the view the editor
    hosts.
- Checked headless:
  - an edit in the editor shows in the view's `view.transform`;
  - `view.translate` in the view authors in the editor, and the view's opinion is dropped after the repack;
  - selection travels both ways;
  - `kill -9` of the view leaves the `editor` record unchanged apart from its views;
  - undo restores the file byte for byte.
