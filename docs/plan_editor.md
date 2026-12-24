# ngen-editor: the USD editor in the app shell

**Status. Landed.** Decisions locked 2026-12-21: 1 by Henrik, the rest as proposed. [ADR 98](adr/0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md).

Vertical slice step 3 of [roadmap.md](roadmap.md). `ngen-editor` is its own process. It holds the USD stage, and shows the scene hierarchy, the
properties, the layers and the history. It selects, transforms, hides, undoes and saves; each edit is an RPC method an agent can call too. It runs
in the app shell ([plan_tool_ui.md](plan_tool_ui.md)) with docked panes. Two plans build on it: the 3D view inside the editor
([plan_editor_view.md](plan_editor_view.md)), and ngen-view's windows as editor panes ([plan_view_windows.md](plan_view_windows.md)).

The code comes from the prototype in the `editor` worktree (`../ngen-editor`, uncommitted on `e45ec74`), and its plan, `plan_editor_minimal.md`
there. That plan's decisions hold here unless this one says otherwise. [plan_editor_split.md](plan_editor_split.md) stays a draft. It keeps the
design for what comes after: deltas, a manifest, and unsaved edits shown live.

## Current state

- **`src/editor/`** holds the old in-view editor, unbuilt (`src/editor/README.md`). Its types are gone (`RenderWorld`, `MeshLibrary`,
  `USDRenderExtractor`).
- **The prototype** replaced it with:
  - `EditorStage` (`editorstage.{h,cpp}`): the stage with no pxr in its header, and exact undo by snapshotting the specs an edit touches;
  - `EditorSession`: history, selection, autosave;
  - `editorcommands`: methods and records;
  - `editorviews`: attaching to views by discovery, matching the view's label to the scene path;
  - one ImGui window, `editorwindow`, in an SDL-renderer shell of its own (`src/apps/tool/`).
  - On the view side, `vieweditorlink` (`view.editor.attach`, `view.editor.select`) and local opinions with a sequence number in `ViewScene`.
  - An edit reaches the view as follows: the editor saves the edit target layer, the asset server repacks it, and `ViewScene::refresh` takes it.
    This takes about 200 ms per edit, as the prototype measured.
- **The app shell** (`src/appshell/`, ADR 96) has panes, a kept layout, back and forward, `--script`, screenshots, and the `app.*` methods
  (ADR 97). It draws with SDL's renderer.
- **ngen-view** (`src/view/README.md`):
  - selection is a prim's full path, and picking is on the GPU;
  - a gizmo drag is a local opinion (`ViewScene::setLocalTransform`) that lasts until the view closes;
  - its Hierarchy window browses the World's prims through `ViewScene::queryPrim`.

## Scope

**In**

- `ngen-editor` (`src/apps/editor.cpp`) as an app shell tool, with the panes Scene, Properties, Layers and History, the menus File and Edit, and
  the endpoint `editor`.
- The prototype's `EditorStage`, `EditorSession` and `editorcommands`, brought up to date with this branch:
  - edits: a prim's local transform and its visibility; undo and redo; save; autosave; the edit target layer;
  - every edit is a method, and the panes call the same functions.
- **Selection** owned by the editor, by prim path, mirrored to the view and from it.
- **The view's link** (`vieweditorlink`, from the prototype): a gizmo release sends `prim.setTransform` to the editor. The local opinion is dropped
  when the changed layer arrives.
- `ngen-cli editor [scene]`.
- Visibility: records, log events, the panes, the Engine Map.

**Out**

- The 3D view inside the editor: [plan_editor_view.md](plan_editor_view.md). Until it lands, a view runs side by side and attaches (Decision 4).
- ngen-view's windows as panes: [plan_view_windows.md](plan_view_windows.md), superseded by [plan_editor_tuning.md](plan_editor_tuning.md): the
  windows stay in the hosted view's frame.
- Deltas, a manifest, unsaved edits shown live in the view: [plan_editor_split.md](plan_editor_split.md).
- Creating, removing and referencing prims; display colour; muting and adding layers. These are deferred.
- Reloading layers that changed on disk while they are open; several editors on one scene.

## Decisions

1. **The hierarchy is the editor's USD stage, with edits** (locked 2026-12-21, Henrik). The editor owns the authoring state (ADR 34, ADR 58). So
   the Scene pane stays when the view crashes or is not started. The view's own Hierarchy window, the composed World, becomes a pane too
   ([plan_view_windows.md](plan_view_windows.md)). The two answer different questions: what is authored, and what the view drew.
2. **The prototype's decisions 2–9 carry over unchanged**:
   - autosave is on by default;
   - the view drops a local opinion when a changed layer pack arrives;
   - the prim path is the selection id;
   - files are read and written directly, with OpenUSD's default resolver;
   - the old code is replaced, not ported;
   - transforms are authored through `UsdGeomXformCommonAPI`, or as a matrix op when the read-back differs;
   - USD code builds as C++20 in `editorstage.cpp` only.
3. **The editor draws its panes in the app shell, not its own shell.** The prototype's `src/apps/tool/` is dropped:
   - **Scene**: the tree, with a visibility toggle per row;
   - **Properties**: translate, rotate, scale and visibility, with an edit authored when a field is released;
   - **Layers**: dirty state, edit target, save;
   - **History**: undo and redo.
   The shell's back and forward walk the selection (`appshell::SelectionHistory<std::string>`).
4. **Attaching by `--editor`, not by label** (locked 2026-12-21). A view connects when started with `ngen-view --editor=<port>`, and the editor answers
   `view.editor.attach` on its own endpoint. The prototype matched a view's label to the scene path, which breaks when two views show the same
   scene or the path is spelled differently. [plan_editor_view.md](plan_editor_view.md) starts views with this flag itself. Until then, a human
   or a script passes it.
   - Rejected: discovery with label matching (the prototype's way): no flag is needed, but it is fragile as described.
5. **The window backend stays SDL's renderer in this plan.** The Vulkan backend comes with the 3D view, the first pane that needs it
   ([plan_editor_view.md](plan_editor_view.md) Decision 2).

## Steps

1. **Bring the prototype's code over.**
   - From `../ngen-editor`, add `src/editor/editorstage.*`, `editorsession.*`, `editorcommands.*` and `usddiagnostics.*`.
   - Delete the old `src/editor/scene/` and `src/editor/ui/`; git keeps them.
   - Build it against this branch's `log` (the prototype used `trace`), `rpc` and `uistyle`.
2. **Panes**, in `src/editor/editorpanes.{h,cpp}`:

   ```cpp
   class EditorPanes {
   public:
       auto declare(appshell::Shell& shell) -> void;          // Scene, Properties, Layers, History
       auto draw(appshell::Shell& shell, EditorSession& session) -> void;
   };
   ```

   The prototype's `editorwindow.cpp` is split into the four panes. Each pane draws through `uistyle` (`beginPanel`, the property grid,
   number fields).
3. **`ngen-editor`**, in `src/apps/editor.cpp`:
   - `struct EditorTool : appshell::Tool, appshell::History`, whose `start` opens the scene argument and registers the methods;
   - the endpoint kind `editor`, the default layout file `.ngen-editor/layout.ini`, and `.ngen-editor/` added to `.gitignore`.
   - `build.cpp`:
     - an `editor` library: OpenUSD include path, `editorstage.cpp` and `usddiagnostics.cpp` as C++20;
     - the program, linking the `usd_*` libraries and tbb with an rpath, as `ngen-packer-usd` does, plus `appshell`, `uiwidgets` and `rpc`.
4. **Views**, in `src/editor/editorviews.{h,cpp}`:
   - `view.editor.attach {port, pid}` on the editor's endpoint;
   - the selection pushed to every attached view with `view.editor.select`;
   - a view dropped when its connection closes.
5. **The view's link**, in `src/view/vieweditorlink.{h,cpp}`:
   - from the prototype, `--editor=<port>`, `view.editor.attach`, `view.editor.select`;
   - `ViewScene`'s local opinions with a sequence number, dropped when a changed layer pack arrives (`LocalOpinionsDropped`).
   - Merged with this branch's `ViewScene` and `ViewFrame`.
6. **`ngen-cli editor [scene]`**: a row in the tool table.
7. **Docs**:
   - `src/editor/README.md`, rewritten: the process, panes, methods, how an edit reaches the view, autosave and selection;
   - `src/view/README.md`: local opinions and the link;
   - `AGENTS.md`, root `README.md`, `REFERENCE.md`, `GLOSSARY.md` (Editor, Edit target, Autosave);
   - the run-headless skill: editing from a script;
   - an ADR for the editor process as built, which accepts the parts of ADR 58 it builds;
   - `docs/README.md` and the roadmap.

## Visibility

- **Editor methods**:
  - `scene.open {path}`, `scene.save`, `scene.autosave {on}`;
  - `layer.setEditTarget {layer}`;
  - `prim.get {prim}`, `prim.children {prim}`;
  - `prim.setTransform {prim, translate?, rotate?, scale?, matrix?}`, `prim.setVisible {prim, visible}`;
  - `selection.set {prim}`;
  - `edit.undo`, `edit.redo`;
  - `view.editor.attach {port, pid}`.
  - Every tool also has the shell's `app.*` methods.
- **Records**:
  - `editor`: scene, layers, edit target, autosave, selection, attached views;
  - `history`: entries, position;
  - and the shell's `app.window`.
- **Console commands**: `open`, `save`, `autosave`, `select`, `undo`, `redo`, `transform`, `visible`, for `--script`.
- **ngen-view**:
  - methods `view.editor.attach` and `view.editor.select`;
  - the record `editorlink` (editor port, connected, opinions pending);
  - the log events `EditorAttached`, `EditorDetached` and `LocalOpinionsDropped`.
- **Log events in the editor**:
  - `SceneOpened`, `PrimTransformed`, `PrimVisibilityChanged`, `EditUndone`, `EditRedone`, `LayerSaved`;
  - `ViewAttached`, `ViewDetached`.
- **Windows**:
  - the editor's four panes;
  - the Engine Map in ngen-view gains an editor lane: the link, attached or not.

## Verification

- **Opening and the hierarchy**: `ngen-editor assets/three_cubes.usda --script` with a `record` line.
  - The `editor` record lists the layers, and `prim.children /World` lists the three cubes.
  - A screenshot shows the Scene pane with the tree.
- **Edits without a view**:
  - `prim.setTransform /World/Cube {translate: [1,0,0]}` writes the layer;
  - `edit.undo` restores the file byte for byte;
  - `edit.redo` writes it again.
- **With a view** started as `ngen-view --editor=<port> assets/three_cubes.usda`:
  - an edit in the editor reaches the view's `scene` record after the repack, with `LayerChanged`, then `ViewScene` refreshing;
  - `view.translate` in the view authors in the editor, and the view's `editorlink` record shows no opinion pending after the repack;
  - selecting in the Scene pane shows in the view's `status` record, and `view.select` in the view shows in the `editor` record.
- **The view crashing** leaves the editor's state unchanged: `kill -9` the view, and the `editor` record (selection, history) is unchanged.
  The log has `ViewDetached`.
- **Logs**: no warnings or errors on these runs.

## Where the code differs

- **Log event names** are the prototype's: `EditorSceneOpened`, `EditAuthored` (for transforms and visibility alike, with the kind as a
  field), `EditUndone`, `EditRedone`, `LayerSaved`. The view's side adds `EditSent`, `EditFailed`, `EditorAttachFailed` and
  `EditorSelectFailed`.
- **The `editorlink` record** has the editor's pid and port, `attached`, edits and selections sent and received, and the local opinions held
  and dropped, in place of "opinions pending".
- **No Engine Map lane**: this branch has no Engine Map in ngen-view. The link shows in the `editorlink` record and in the editor's toolbar
  (the views attached).
- **The view's `scene` record** isn't where an edit shows: the check reads `view.transform` and the log's "assets changed at their source"
  and "placements built … 1 updated" lines.
- **An old editor connection** stays open when a view attaches to another editor, as `RpcServer` has no public close; it is unused.

## Open questions

None.

## Deferred / follow-ups

- **More edit kinds** (create, remove, reference, display colour, layer mute and add). Trigger: the first game (roadmap step 8) needs them.
- **Deltas and unsaved edits shown live** ([plan_editor_split.md](plan_editor_split.md)). Trigger: the 200 ms per edit gets in the way.
- **Reloading layers changed on disk.** Trigger: editing the same files outside the editor.
- **An asset browser** that lists from the asset server. Trigger: adding references (above).
