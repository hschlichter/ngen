# Editor

`ngen-editor`, the USD editor: its own process, which holds the scene as an OpenUSD stage, edits it with undo, and saves it. A view started with
`--editor=<the editor's port>` attaches to it and shows an edit once its layer is saved and repacked. ngen-view links no OpenUSD and edits
nothing of the scene (`src/view/README.md`); USD lives here. The program's `main` is `src/apps/editor.cpp`; it runs in the app shell
(`src/appshell/README.md`), which gives it the window, the panes and their layout, `--script`, screenshots and the `app.*` methods.

![ngen-editor on three_cubes: the Scene pane with the prim tree, Layers and History in the middle, the selected cube's Properties](../../screenshots/editor_hero.png)

```sh
./ngen-cli asset-server &                        # in the directory the scene is under; every tool runs there
./ngen-cli editor assets/three_cubes.usda        # the editor; its endpoint port is in .ngen-discovery/editor-<pid>.json
./ngen-cli view assets/three_cubes.usda --editor=<port> &    # a view that attaches to it
```

| File | What |
|---|---|
| `editorstage.*` | `EditorStage`: the stage, its layer stack and edit target, prims by path, local transforms and visibility authored into the edit target, a prim's specs in a layer captured and put back (for undo), saving. The only file that includes OpenUSD; it builds as C++20, as OpenUSD's headers require, and its header has no USD types |
| `editorsession.*` | `EditorSession`: the stage, the undo history, the selection, autosave. The panes and the RPC methods call the same functions |
| `editorcommands.*` | the RPC methods, console commands and the `editor` and `history` records |
| `editorviews.*` | `EditorViews`: the views attached, and the selection sent to them |
| `editorpanes.*` | `EditorPanes`: the toolbar and the Scene, Properties, Layers and History panes |
| `usddiagnostics.*` | OpenUSD's errors, warnings and status messages into the log (category `Editor`) |

## Where it sits

The editor is one of the processes of ADR 34: it owns the authoring state, the USD stage, and nothing it holds lives in a view. An edit goes
from the editor to the views through files and the asset server, not through a channel of its own:

1. the editor authors the edit into the edit target layer and, with autosave, saves the layer;
2. the asset server sees the file change, repacks the layer and tells its clients (`asset.changed`);
3. each view fetches the layer pack again and composes it (`ViewScene::refresh`), dropping the local opinions the layer now holds.

A view that crashes or closes takes nothing of the editor with it: the stage, the history and the selection stay, and the view detaches
(`ViewDetached`).

## The scene

The editor opens a USD file from its working directory with OpenUSD's default resolver: the path is the scene's asset id, as the view and the
asset server name it, and every tool of a scene runs in the same directory. It reads and writes files directly; nothing goes through the asset
server. The layers it shows and edits are the layer stack: the root layer and its sublayers, strongest first. Edits are authored into the edit
target, the root layer unless another is set (`layer.setEditTarget`, the Layers pane).

A scene that shouldn't be written to (a downloaded asset, a tracked test scene) is edited through a layer of its own: a small file that
sublayers it and is the edit target. Only that file is saved, so only it is repacked:

```usda
#usda 1.0
(
    subLayers = [@assets/main_sponza/NewSponza_Main_USD_Zup_003.usda@]
)
```

(with the sublayer's `upAxis` and `metersPerUnit`, which a stage takes from its root layer).

## Edits

An edit is one of:
- **a prim's local transform**: authored as translate, rotateXYZ and scale when the prim's ops allow it (`UsdGeomXformCommonAPI`) and they make
  the same matrix, read back to check; else as one matrix op;
- **a prim's visibility**: `inherited` or `invisible`.

Each is one entry in the history (100 deep): the prim, the layer it was authored into, the value before and after, and that layer's specs for
the prim (and everything under it) before and after the edit, copied into anonymous layers (`captureSpecs`). Undo puts the specs from before
back into that layer, whatever the edit target is now, and removes what the edit created: an opinion it added, and the `over`s it made above
the prim when the layer had none. Redo puts the specs from after back. So undo leaves the layer exactly as it was, byte for byte once saved, not
with the old value authored over it. A new edit clears the redo entries.

**Autosave** (on by default): an edit, undo or redo saves the layer it wrote at once, so every view shows it about 200 ms later, once the
layer is repacked. With autosave off (`scene.autosave`, File > Autosave) edits stay in memory until `scene.save`, and the views show them then.

Prims inside an instance (instance proxies) and the points of a point instancer can't be edited: a selection there selects the instance or the
instancer.

## Views

A view attaches when it is started with `--editor=<port>`, or asked with its `view.editor.attach {port}`: it connects to the editor's endpoint
and calls the editor's `view.editor.attach {port, pid}` with its own port. The editor connects back to that port to send the selection, and the
view calls the editor's methods on its own connection, as any client does. A closed connection detaches the view (`ViewDetached`), and the view
goes on with gizmo moves as local opinions.

- **Selection.** The editor owns it, by prim path. A selection made in a view (a click, a key, `view.select`) is sent to the editor
  (`selection.set`); the editor's selection goes to every attached view (`view.editor.select`), which takes it without sending it back. A prim a
  view doesn't draw deselects there. A view that attaches gets the editor's selection at once.
- **Gizmos.** A drag in a view moves the prim at once, as the view's local opinion; on release the view sends `prim.setTransform` with the
  matrix, and the editor authors it as any edit. When the saved layer arrives in the view, the local opinion is dropped in the same pass that
  composes the layer: the prim doesn't move, as the layer now holds what the opinion did (`src/view/README.md`, "Selection, picking and
  gizmos"). `view.translate` takes the same path.

## Methods, records and console commands

Every edit a person makes in the panes, an agent makes over RPC (`ngen-cli introspect describe editor`), and a `--script` line with a console
command:

| Method | Console command | What |
|---|---|---|
| `scene.open {path}` | `open <path>` | open a USD file; history and selection start empty |
| `scene.save` | `save` | save every dirty layer; answers the layers saved |
| `scene.autosave {on}` | `autosave on\|off` | save on every edit, or not |
| `layer.setEditTarget {layer}` | `edit-target <layer>` | the layer edits go into, by name or identifier |
| `prim.get {prim}`, `prim.children {prim}` | | a prim (type, visibility, instance, local transform), the prims under one (`/` for the root's) |
| `prim.setTransform {prim, translate?, rotate?, scale?, matrix?}` | `transform <prim> <x> <y> <z>` | author a local transform; rotate in degrees, X then Y then Z; the matrix column-major |
| `prim.setVisible {prim, visible}` | `visible <prim> on\|off` | author visibility |
| `selection.set {prim}` | `select <prim>` | select; answers what was selected |
| `edit.undo`, `edit.redo` | `undo`, `redo` | answer the edit undone or redone |
| `view.editor.attach {port, pid}` | | a view attaching: the editor connects to its port; answers the editor's pid |

The shell adds `app.window`, `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`, `app.history.forward` and
`introspect.record` (`record <name> <file>`), as every tool has them.

Records: `editor` (scene, layers with dirty and edit target, autosave, selection, history depth, saves, views attached) and `history` (each
entry's kind, prim, layer, before and after).

```sh
./ngen-cli introspect call editor prim.setTransform '{"prim": "/World/Cube", "translate": [0, 3, 0]}'
./ngen-cli introspect call editor edit.undo
./ngen-cli introspect get editor editor
```

The log (category `Editor`): `EditorSceneOpened`, `EditAuthored`, `EditUndone`, `EditRedone`, `LayerSaved` (with its time), `AutosaveChanged`,
`SelectionChanged`, `ViewAttached`, `ViewDetached`; warnings `EditFailed`, `ViewUnreachable`, `ViewSelectFailed`; errors `EditorSceneOpenFailed`,
`LayerSaveFailed`, and OpenUSD's own (`UsdError`, `UsdWarning`). The view's side (category `Engine`) is `EditorAttached`, `EditorDetached`,
`EditSent`, `EditFailed`, `EditorAttachFailed`, `EditorSelectFailed` and `LocalOpinionsDropped` (category `Scene`), and its `editorlink`
record.

## The panes

- **Toolbar**: back and forward through the selections (the shell's arrows, Alt+Left and Alt+Right), File (Save, Autosave, Quit), Edit (Undo,
  Redo, Deselect), the scene and its edit target, the views attached (hover for each), and the pane buttons. Ctrl+S, Ctrl+Z, Ctrl+Y and Esc
  work while no field has the keyboard.
- **Scene**: the prim tree, a visibility box per imageable prim. Only expanded prims are read from the stage, so a large scene costs what is
  open. A selection from a view or an agent opens the tree down to it.
- **Properties**: the selected prim's visibility, translate, rotate and scale; a field is authored as one edit when it is let go.
- **Layers**: the layer stack, the edit target, what is edited and not saved, Save.
- **History**: the edits, oldest first; undone ones greyed until a new edit drops them.

The layout is kept in `.ngen-editor/layout.ini` (or `--layout=PATH`; none for a `--script` or `--frames` run). Headless:
`SDL_VIDEODRIVER=offscreen ngen-editor <scene> --script=<file>` with `screenshot` and `record` lines.

## Known gaps

- Only transforms and visibility. Creating, removing and referencing prims, display colour, and muting and adding layers aren't there yet.
- Layers changed on disk by someone else while the editor has them open aren't reloaded.
- One editor per scene: a view keeps the link of the editor it attached to last.
- The editor doesn't start a view, and its 3D view isn't in the editor's window yet: a view runs in its own window beside it.
- A drag isn't shown in other views until it is released and saved.
