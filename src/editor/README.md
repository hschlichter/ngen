# Editor

`ngen-editor`, the USD editor: its own process, which holds the scene as an OpenUSD stage, edits it with undo, and saves it. A view started with
`--editor=<the editor's port>` attaches to it and shows an edit once its layer is saved and repacked. ngen-view links no OpenUSD and edits
nothing of the scene (`src/view/README.md`); USD lives here. The program's `main` is `src/apps/editor.cpp`; it runs in the app shell
(`src/appshell/README.md`), which gives it the window, the panes and their layout, `--script`, screenshots and the `app.*` methods.

Its 3D View pane is an ngen-view running as a process of its own (`--host`), whose frames reach the editor as pixels in shared memory ("The
3D View", below). The editor starts it; like any view, it needs the asset server running in the directory. If the view crashes, the editor
stands: the pane keeps the last frame, dimmed, with the reason and *Reconnect*.

![ngen-editor on three_cubes: the Scene pane with the prim tree and Layers under it, the 3D View with the hosted view's frame, its own menu bar and status bar, and the selected cube outlined, the selected cube's Properties and History under them](../../screenshots/editor_hero.png)

```sh
./ngen-cli editor assets/three_cubes.usda        # the editor and its 3D view; its endpoint port is in .ngen-discovery/editor-<pid>.json
./ngen-cli view assets/three_cubes.usda --editor=<port> &    # another view, in its own window, that attaches to it
```

`--validation` turns on the Vulkan validation layer in the view it starts; the editor itself has no Vulkan device.

| File | What |
|---|---|
| `editorstage.*` | `EditorStage`: the stage, its layer stack and edit target, prims by path, local transforms and visibility authored into the edit target, a prim's specs in a layer captured and put back (for undo), saving. The only file that includes OpenUSD; it builds as C++20, as OpenUSD's headers require, and its header has no USD types |
| `editorsession.*` | `EditorSession`: the stage, the undo history, the selection, autosave. The panes and the RPC methods call the same functions |
| `editorcommands.*` | the RPC methods, console commands and the `editor` and `history` records |
| `editorviews.*` | `EditorViews`: the views attached, and the selection sent to them |
| `editorpanes.*` | `EditorPanes`: the toolbar and the Scene, 3D View, Properties, Layers and History panes |
| `viewpane.*` | `ViewPane`: the 3D View pane. It shows the newest frame as a texture, forwards input, keeps the camera a new view starts at, and has the `viewpane.*` methods and the `viewpane` record |
| `viewprocess.*` | `ViewProcess`: the hosted view's life. It makes the shared frames, starts the view, sees it attach and end, and stops it for a new one |
| `childprocess.*` | `ChildProcess`: a process started in its own session (`posix_spawn`), its output in a file, one fd passed as fd 3, and its end seen through a pidfd |
| `usddiagnostics.*` | OpenUSD's errors, warnings and status messages into the log (category `Editor`) |

## Where it sits

The editor is one of the processes of ADR 34: it owns the authoring state, the USD stage, and nothing it holds lives in a view. An edit goes
from the editor to the views through files and the asset server, not through a channel of its own:

1. the editor authors the edit into the edit target layer and, with autosave, saves the layer;
2. the asset server sees the file change, repacks the layer and tells its clients (`asset.changed`);
3. each view fetches the layer pack again and composes it (`ViewScene::refresh`), dropping the local opinions the layer now holds.

A view that crashes or closes takes nothing of the editor with it: the stage, the history and the selection stay, and the view detaches
(`ViewDetached`).

## The 3D View

The 3D View pane shows an ngen-view that the editor started: the same program, renderer and UI as a window's view, in a process of its own.
The view renders offscreen and copies each frame into memory the two processes share; the editor shows the newest frame. Nothing on the GPU is
shared, so the editor draws with SDL's renderer and has no Vulkan device.

1. `ViewProcess` makes the shared frames (`src/sharedframes/README.md`): a memfd sized for frames of the largest display, at least 3840 by
   2160. It starts the view (`ChildProcess`) with the memfd as its fd 3: `ngen-view <scene> --host=3 --editor=<port> [--camera=…]`.
2. The view attaches as any view does (`view.editor.attach`); the pane is *Running* from then on, and the view's methods can be called.
3. Each editor frame, the pane writes the size it shows into the shared frames, takes the newest frame if there is one, and uploads it into
   its texture (`Shell::updateTexture`). Taking it lets the view start its next frame, so the view renders one frame per frame the editor shows.
4. The mouse over the image and the keys while the pane has focus go to the view as `view.host.input`, in the frame's pixels. Each frame says
   the mouse cursor the view's ImGui asks for and whether it wants typed text, and the pane follows.
5. The view ends: `ChildProcess` sees it through its pidfd, and the pane shows the last frame it took, dimmed, with the exit status or signal.
   *Reconnect* starts a new view at the camera of that frame. A view still running is asked to quit first (`view.quit`, `SIGTERM` to a view
   not attached yet), and `SIGKILL` follows if it still runs 2 s later.

When the editor ends, the view sees its parent change and quits by itself (`HostClosed`). The editor and the view run in separate sessions
(`POSIX_SPAWN_SETSID`), so a signal to one doesn't reach the other. The view's output is in `.ngen-editor/view.log`. An agent drives the hosted
view by its own methods, as any view (`view:<pid>`, the pid in the `viewpane` record).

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
| `viewpane.reconnect` | `view-reconnect` | start a new view in the 3D View pane, stopping the one there is, at the camera of the last frame |
| `viewpane.resize {width, height}` | `view-resize <w> <h>` | the size the view renders at, in pixels, for a script; `0 0` follows the pane again |

The shell adds `app.window`, `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`, `app.history.forward` and
`introspect.record` (`record <name> <file>`), as every tool has them.

Records: `editor` (scene, layers with dirty and edit target, autosave, selection, history depth, saves, views attached), `history` (each
entry's kind, prim, layer, before and after), and `viewpane`: the pane's view (state, pid, how the last one ended, its last line if it never
attached, the starts, its log), the shared frames (generation, bytes, largest size), the frame shown (its seq, frame, size, camera, the input
it took, the mouse cursor the view's ImGui asks for and whether it wants text), frames shown and skipped, input events sent, the pane's size
and a size fixed by `viewpane.resize`, and the camera a new view starts at. How the pane keeps up is in the profiler's records (`zones`,
`plots`): the zone `ViewUpload`, and the plots `3D View frame interval ms` and `3D View input to frame ms`.

```sh
./ngen-cli introspect call editor prim.setTransform '{"prim": "/World/Cube", "translate": [0, 3, 0]}'
./ngen-cli introspect call editor edit.undo
./ngen-cli introspect get editor editor
```

The log (category `Editor`): `EditorSceneOpened`, `EditAuthored`, `EditUndone`, `EditRedone`, `LayerSaved` (with its time), `AutosaveChanged`,
`SelectionChanged`, `ViewAttached`, `ViewDetached`; warnings `EditFailed`, `ViewUnreachable`, `ViewSelectFailed`; errors `EditorSceneOpenFailed`,
`LayerSaveFailed`, and OpenUSD's own (`UsdError`, `UsdWarning`). The 3D View pane adds `ViewStarted`, `HostedViewAttached`, `ViewStopRequested`,
`ViewKilled`, `ViewStopped` (a warning when the view ended badly), the warning `ViewCallFailed` (a call to a view failed), and the errors
`ViewStartFailed` and `ViewTextureFailed`. The view's side (category `Engine`) is `EditorAttached`, `EditorDetached`,
`EditSent`, `EditFailed`, `EditorAttachFailed`, `EditorSelectFailed` and `LocalOpinionsDropped` (category `Scene`), and its `editorlink`
record.

## The panes

- **Toolbar**: back and forward through the selections (the shell's arrows, Alt+Left and Alt+Right), File (Save, Autosave, Quit), Edit (Undo,
  Redo, Deselect), the scene and its edit target, the views attached (hover for each), and the pane buttons. Ctrl+S, Ctrl+Z, Ctrl+Y and Esc
  work while no field has the keyboard.
- **3D View**: the hosted view's newest frame, its state, *Reconnect*. The mouse over the image and the keys while the pane has
  focus go to the view, which takes them as its window's: fly with the right button and WASD, click to pick, the gizmos. A size fixed by
  `viewpane.resize` is fitted into the pane, its aspect kept.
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
- The stage opens with every payload loaded, so the editor holds a large world in memory as a whole, besides the view's streamed copy.
- A GPU reset takes the editor's device too: the editor saves its edited layers and quits (`EditorDeviceLost`).
- A drag isn't shown in other views until it is released and saved.
