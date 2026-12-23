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
| `editorstage.*` | `EditorStage`: the stage, opened and its payloads loaded on a thread of its own, its layer stack and edit target, prims by path, local transforms and visibility authored into the edit target, a prim's specs in a layer captured and put back (for undo), saving. The only file that includes OpenUSD; it builds as C++20, as OpenUSD's headers require, and its header has no USD types |
| `editorsession.*` | `EditorSession`: the stage, the undo history, the selection, autosave, the calls queued while the stage is busy, the previews for the views. The panes and the RPC methods call the same functions |
| `editorcommands.*` | the RPC methods, console commands and the `editor` and `history` records |
| `editorviews.*` | `EditorViews`: the views attached, and the selection and transform previews sent to them; calls to a view, with or without an answer |
| `editorpanes.*`, `editortoolpanes.cpp` | `EditorPanes`: the menu bar, toolbar and status line, and the Scene, 3D View, Properties, Layers, History, LOD, Streaming, Camera and Assets panes |
| `viewcontrols.*` | `ViewControls`: what the editor sets and reads of the hosted view: the gizmo tool, its windows, its status, the camera and bookmarks |
| `editorassets.*` | `EditorAssets`: the link to the asset server (its records) the Assets pane shows, and repacks |
| `editorconsole.*` | `EditorConsole`: the Console pane's log (the editor's ring, the hosted view's and the asset server's streams) and its command line |
| `editortoolcommands.cpp` | the tools' methods (`editor.tool`, `assets.repack`, `editor.debugWindow`, `editor.console`), console commands and records (`hostedview`, `assetserver`, `console`, `heuristics`) |
| `viewpane.*` | `ViewPane`: the 3D View pane. It shows the newest frame as a texture, forwards input, keeps the camera a new view starts at, and has the `viewpane.*` methods and the `viewpane` record |
| `viewprocess.*` | `ViewProcess`: the hosted view's life. It makes the shared frames, starts the view, sees it attach and end, and stops it for a new one |
| `childprocess.*` | `ChildProcess`: a process started in its own session (`posix_spawn`), its output in a file, one fd passed as fd 3, and its end seen through a pidfd |
| `usddiagnostics.*` | OpenUSD's errors, warnings and status messages into the log (category `Editor`) |

## Where it sits

The editor is one of the processes of ADR 34: it owns the authoring state, the USD stage, and nothing it holds lives in a view. An edit goes
from the editor to the views through files and the asset server, not through a channel of its own:

1. the editor authors the edit into the edit target layer and, with autosave, saves the layer;
2. the asset server sees the file change, repacks the layer and tells its clients (`asset.changed`);
3. each view fetches the layer pack again and composes it (`ViewScene::refresh`), dropping the local opinions the layer now holds. The
   composer composes again only the contents the change reaches (`src/world/README.md`, "A pack that changes"), so on the stream world a
   transform edit shows about 350 ms after it is saved: the asset server's settle (100 ms), the repack, the compose and a few frames.

A transform doesn't wait for that: the editor sends it to the views as it is edited (`view.editor.preview`), and each shows it at once as a
local opinion, which the repacked layer then replaces with the same value ("Views", below).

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

**No payload is loaded when a scene opens** (`UsdStage::LoadNone`): the stream world's 200 region levels hold about 16 GB composed, and
opening them all took 22 s. A prim with payloads shows *load* in the Scene tree (`prim.load`); its payloads, and those under it, load then.

**Work on the stage runs on a thread of its own**: opening a scene, loading and unloading payloads (`EditorStage::beginOpen`, `beginLoad`). The
thread holds the stage while it works, and the main thread sees none meanwhile; `EditorSession::update` takes it back each frame once the work
is done (`EditorSceneOpened`, `PayloadLoaded`, `PayloadUnloaded`, each with its time). So the window draws from its first frame, the tool is
Starting until the scene is open (a `--script` waits for it), and the panes, which keep what they last read, draw it disabled under a line
saying what runs. A call that needs the stage meanwhile is queued, not refused: an edit, an undo or a selection waits and is made when the
stage is back (`EditQueued`), and its RPC answers `{queued: true, loading}`. So is one aimed at a prim inside a payload that isn't loaded:
the payload starts loading, and the call is made after it. A selection made in a view inside a region loads that region in the editor, so
the editor's stage grows with what is selected and edited.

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
- **Previews.** The other way round: every transform the editor edits, undoes or redoes, and a Properties field while it is dragged, goes to
  every attached view as `view.editor.preview {prim, matrix}`, which the view holds as the same local opinion. The prim moves in the views
  at once (about 75 ms on the stream world, a frame of each), and the saved layer replaces the opinion without a move. Visibility, attributes
  and variants have no preview: the view keeps no local opinion of them, and they show when the layer arrives.
- **The gizmo tool.** The editor's toolbar picks Select, Move, Rotate or Scale and sets it in the hosted view (`view.gizmo.tool`); a view
  draws gizmos only while it is attached to an editor. Its LOD and Streaming windows show the runtime's levels and residency and tune
  nothing: thresholds and radii are edited in the editor's LOD and Streaming panes ("The tools", below), and variants in Properties.

## Attributes and variants

`prim.setAttribute` edits the attributes the engine reads, the names a layer pack keeps (`isEngineAttribute`,
`src/asset/pack/usd/engineattributes.h`): a LOD heuristic's `thresholds` and `blendThresholds`, `streaming:unloadThresholds`, `purpose`,
`extent`, a material's `inputs:*`. Any other name is refused. The value is JSON in the attribute's type: a number, a string (a token, an asset path), a bool, a
vector as an array, or an array of them; the editor converts it, and refuses a value that doesn't fit.

**An attribute is authored where its strongest opinion is**, at the prim's path in that layer: for a prim the scene references, that is the
referenced asset's file, so every placement of the asset takes the value, as the view's override did. An attribute no layer authors goes to
the edit target. The layer may be outside the layer stack: the editor then lists it in Layers as an asset, saves it with autosave, and undoes
it as any layer, by its specs. `prim.get` says, per attribute, the layer and path an edit goes to.

`prim.setVariant` selects a variant in the edit target layer, as `prim.setTransform` authors a transform. Both are edits in the history,
with undo.

## Methods, records and console commands

Every edit a person makes in the panes, an agent makes over RPC (`ngen-cli introspect describe editor`), and a `--script` line with a console
command:

| Method | Console command | What |
|---|---|---|
| `scene.open {path}` | `open <path>` | open a USD file with no payload loaded, on the stage's thread: answers at once, the `editor` record says when it is open; history and selection start empty |
| `prim.load {prim, load}` | `load <prim> on\|off` | load or unload the payloads at and under a prim, on the stage's thread |
| `scene.save` | `save` | save every dirty layer; answers the layers saved |
| `scene.autosave {on}` | `autosave on\|off` | save on every edit, or not |
| `layer.setEditTarget {layer}` | `edit-target <layer>` | the layer edits go into, by name or identifier |
| `prim.get {prim}`, `prim.children {prim}` | | a prim (type, visibility, instance, its children's count, whether it has payloads and they are loaded, references, variant sets, an over in the edit target, local transform, the engine's attributes with where an edit of each goes, their role and allowed tokens, its variant sets, the layers holding an opinion on it strongest first), the prims under one (`/` for the root's, prims whose payloads aren't loaded among them) |
| `prim.setTransform {prim, translate?, rotate?, scale?, matrix?}` | `transform <prim> <x> <y> <z>` | author a local transform; rotate in degrees, X then Y then Z; the matrix column-major |
| `prim.setVisible {prim, visible}` | `visible <prim> on\|off` | author visibility |
| `prim.setAttribute {prim, name, value}` | `attr <prim> <name> <value>` | author an attribute the engine reads where its strongest opinion is; the console's value is JSON, or a string |
| `prim.clearAttribute {prim, name}` | `clear <prim> <name>` | remove an attribute's strongest opinion from the layer holding it, so the next weaker one or the schema's fallback shows; refused when none authors it |
| `prim.setVariant {prim, set, variant}` | `variant <prim> <set> <variant>` | select a variant, in the edit target |
| `scene.find {text, limit?}` | `find <text>` | the loaded prims whose name or type holds the text, case ignored: `{paths, total}`; no payload is opened, an instance's children aren't searched |
| `scene.filter {text}` | `filter <text>` | set the Scene pane's filter to what `scene.find` finds; empty shows the whole tree. The `editor` record has `filter` and `filterMatches` |
| `selection.set {prim}` | `select <prim>` | select; answers what was selected |
| `edit.undo`, `edit.redo` | `undo`, `redo` | answer the edit undone or redone |

The edits, `selection.set`, `prim.load` and undo and redo answer `{queued: true, loading}` instead when the stage is busy or the prim is inside
a payload not loaded: the call is made once the stage is back, and the log says how it went.
| `view.editor.attach {port, pid}` | | a view attaching: the editor connects to its port; answers the editor's pid |
| `viewpane.reconnect` | `view-reconnect` | start a new view in the 3D View pane, stopping the one there is, at the camera of the last frame |
| `viewpane.resize {width, height}` | `view-resize <w> <h>` | the size the view renders at, in pixels, for a script; `0 0` follows the pane again |
| `editor.tool {tool?}` | `tool [select\|translate\|rotate\|scale]` | the gizmo tool the 3D View draws; without one answers it |
| `assets.repack {ids}` | `repack <asset>...` | has the asset server pack the assets again, though their cache is up to date |
| `editor.debugWindow {name, open}` | | opens or closes one of the 3D View's debugging windows, as its Windows button does |
| `editor.console {line}` | | runs a console line as the Console pane's command line does; its answer is logged (`ConsoleAnswered`), not returned |

The shell adds `app.window`, `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`, `app.history.forward` and
`introspect.record` (`record <name> <file>`), as every tool has them.

Records: `editor` (scene, open, what runs on the stage's thread and for how long (`busy`, `busyMs`), the calls queued, layers with dirty, edit
target and whether each is in the layer stack, autosave, selection, history depth, saves, views attached with the selections and previews
sent), `history` (each entry's kind, prim, layer and path in it, the attribute or variant set, before and after), and `viewpane`: the pane's view (state, pid, how the last one ended, its last line if it never
attached, the starts, its log), the shared frames (generation, bytes, largest size), the frame shown (its seq, frame, size, camera, the input
it took, the mouse cursor the view's ImGui asks for and whether it wants text), frames shown and skipped, input events sent, the pane's size
and a size fixed by `viewpane.resize`, and the camera a new view starts at; `hostedview` (what the editor sets and reads of the 3D View's view:
its pid, the tool and whether the view draws it, its windows open, its status, the calls sent and failed), `assetserver` (the link to the
asset server: connected, pid, tasks running and queued, packed, failed and answered from the cache, repacks asked for), `console` (the
Console pane's lines kept, the editor's events it missed, the commands run, and its subscriptions to the hosted view and the asset server) and
`heuristics` (the scene's LOD heuristics as the LOD and Streaming panes list them, and how long reading them took). How the pane keeps up is in the profiler's records (`zones`,
`plots`): the zone `ViewUpload`, and the plots `3D View frame interval ms` and `3D View input to frame ms`.

```sh
./ngen-cli introspect call editor prim.setTransform '{"prim": "/World/Cube", "translate": [0, 3, 0]}'
./ngen-cli introspect call editor edit.undo
./ngen-cli introspect get editor editor
```

The log (category `Editor`): `EditorSceneOpened`, `PayloadLoaded` and `PayloadUnloaded` (each with its time), `EditQueued`, `EditAuthored`,
`EditUndone`, `EditRedone` (each with its kind and its time, `ms`, of which `captureMs` the undo snapshots), `LayerSaved` (with its time),
`AutosaveChanged`, `SelectionChanged`, `ViewAttached`, `ViewDetached`, `ToolChanged`, `AssetServerConnected`, `RepackRequested`,
`ConsoleCommand` (a line run from the Console, `> line`), `ConsoleAnswered` (its answer; an error when it failed); warnings
`EditFailed`, `QueuedCallFailed`, `ViewUnreachable`, `ViewSelectFailed`, `ViewPreviewFailed`, `AssetServerLost`, `RepackFailed`; errors `EditorSceneOpenFailed`,
`LayerSaveFailed`, and OpenUSD's own (`UsdError`, `UsdWarning`). The 3D View pane adds `ViewStarted`, `HostedViewAttached`, `ViewStopRequested`,
`ViewKilled`, `ViewStopped` (a warning when the view ended badly), the warning `ViewCallFailed` (a call to a view failed), and the errors
`ViewStartFailed` and `ViewTextureFailed`. The view's side (category `Engine`) is `EditorAttached`, `EditorDetached`,
`EditSent`, `EditFailed`, `EditorAttachFailed`, `EditorSelectFailed` and `LocalOpinionsDropped` (category `Scene`), and its `editorlink`
record.

## The panes

**Where the editor stops and the view starts.** Inside the 3D View's frame is the running engine, for debugging; everything outside it is the
editor, which edits the scene and manages the project. The frame and the view's line in the pane are in the view's colour (teal), and the
hosted view draws its windows in a darker style of its own; it draws no menu bar or status bar, and takes no window shortcut: what acts on the
view is on the 3D View pane's own line (its windows, overlays and view mode), its status is in the editor's status line, and the editor owns
the shortcuts. The view keeps what acts on the picture: flying, picking, the gizmos' drags and the debug views (1 to 5).

- **Menu bar**: File (Open, Save, Autosave, Quit), Edit (Undo, Redo, Deselect, Frame Selected, Frame Scene), Window (every pane, and Reset
  Layout). It holds what the editor does; what the view does is on the 3D View's line.
- **Toolbar**: back and forward through the selections (the shell's arrows, Alt+Left and Alt+Right), the gizmo tool (Select, Move, Rotate,
  Scale, as icon buttons with their names as tooltips; the tool in use drawn pressed), Undo, Redo, Save, the scene and its edit target (or what runs on the stage's thread), and the views attached (hover for each). The
  panes open and close from the Window menu. Ctrl+S, Ctrl+Z, Ctrl+Y and Esc work while no field has the keyboard.
- **Status line**: the hosted view's status (`view.status`: frame time, the scene's state) and the asset server's (packing, queued, packer
  runs).
- **3D View**: the hosted view's newest frame, framed in its colour. Its line, the view's toolbar: three icon buttons, each a popup, then the
  view's pid and frame and, at the right, *Reconnect* (a circular arrow). **Windows** (two windows): the view's debugging windows by the menu
  they are in there (`view.ui.windows`), ticked while open, drawn in its frame. **Overlays** (stacked layers): the cvars that switch what the
  view draws over the picture, under Scene (guides, proxies), Helpers (grid, origin, gizmos, bounds, cull results, cascade frusta), LOD and
  Streaming (the tools' labels, heuristics and radii) and Frame (the budget, the G-buffer and shadow strips), each with its description as
  the tooltip, and *Defaults*. **View Mode** (a half-lit sphere): `render.view.mode` and `render.view.debug` by their choices' labels (the
  `labels` `cvar.get` gives an enum cvar), anti-aliasing and the depth prepass. A button is drawn pressed while a window is open, or an overlay or the shading is not its default. The editor reads
  every cvar of the view twice a second (`cvar.get`) and sets them with `cvar.set`; the icons are `uiwidgets::Icon`, drawn as shapes. The mouse over the image and the keys while the
  pane has focus go to the view: fly with the right button and WASD, click to pick, the gizmos. A size fixed by `viewpane.resize` is fitted
  into the pane, its aspect kept.
- **Scene**: a filter line over the prim tree (`scene.filter`: the matches and the prims above them, opened down to them, those above
  dimmed). The tree is a table, a prim a row: its kind's icon in its kind's colour (groups, geometry, point instancers, shading, lights,
  cameras, LOD heuristics), its name, its children's count while closed, and chips for its composition: `inst` (an instance), `ref`
  (references), `var` (variant sets), `over` (the edit target overrides it). On the right, a payload icon on a prim with payloads (dim until
  they are loaded; a click loads or unloads them) and an eye on an imageable prim (closed while hidden; a click shows or hides it). A prim not
  shown is dimmed. The Type column is hidden at first; the header's right-click menu shows it, and a row's tooltip has its path and type. A
  row's right-click menu: Select, Frame, Select Parent, Hide or Show, Load or Unload Payloads, Copy Path. Only expanded prims are read from
  the stage, and only again when it changed, so a large scene costs what is open, and a frame with nothing changed reads nothing from USD. A
  selection from a view or an agent opens the tree down to it.
- **Properties**: a header (the kind's icon, the name, the path as links selecting each prim above it, the type, the children's count, the
  composition's chips), then sections that fold: Transform (translate, rotate and scale as X, Y and Z fields marked in the gizmo's axis
  colours; a field is authored as one edit when it is let go, and the views show it as it is dragged), Display (visibility), Variants (a list
  per variant set), a section per namespace of the attributes the engine reads (`inputs:`, `lod:`, `streaming:`, the rest as Attributes,
  each row named without it), and Composition (the layers holding an opinion on the prim, strongest first, the edit target marked). An
  attribute's value is bright when authored and dim when it is the schema's fallback (a `fallback` chip); a chip names the layer when it is
  authored somewhere other than the edit target, where an edit goes; a button removes the opinion (`prim.clearAttribute`). Numbers and vectors
  are drag fields, a colour a swatch with its numbers, a token with allowed values a list, a bool a checkbox, anything else text (JSON; a
  string bare) authored on Enter; a long array is shown by its length. A drag or a pick is authored once it is let go, as one edit.
- **Layers**: the layer stack, the edit target, what is edited and not saved, Save; and the assets outside the stack an attribute edit
  wrote to.
- **History**: the edits, oldest first; undone ones greyed until a new edit drops them.

### The tools

Every tool that changes the scene or manages the project is a pane of the editor; the view keeps the windows that show what the runtime does.

- **LOD** and **Streaming**: the scene's LOD heuristics in what is loaded (`EditorStage::heuristics`), the streaming domain's in Streaming,
  the rest in LOD. One row per place a heuristic is authored, however many placements reach it (an instanced asset's is one row, `xN`): the
  root naming it (a click selects it), its type, its values (thresholds, blend thresholds, a streaming heuristic's load and unload radii, the
  projection) and the file it is authored in. A value is authored on Enter, where the heuristic is authored, as `prim.setAttribute`: one edit
  in the history, and every placement of the asset takes it once the layer is repacked (no preview). Heuristics inside payloads not loaded
  are listed once the Scene pane loads them. The list is read on the stage's thread after an open or a load (250 ms on the stream world, so
  the main thread never reads every prim); an edit reads again only the values at or under its prim, and a variant selection, which may change
  which heuristics there are, the whole list when it is next shown.
- **Camera**: the 3D View's main camera (its pose, edited when a field is let go; Copy as flag), Frame scene and Frame selected, follow
  ground and the debug camera (their cvars), the scene's cameras (*Use*), and the bookmarks the view keeps (*Go*, remove, *Add current*):
  `view.camera.*` and `cvar.*` on the hosted view (`ViewControls`). The view's own Camera window does the same.
- **Assets**: the asset server in the editor's directory (`EditorAssets`, found in `.ngen-discovery`, connected again when it restarts):
  Packing (the tasks running and queued, and the last 200 that ran a packer or failed, newest first, with *Repack*: the server's `packs`
  record), Requests (every client's, in flight and finished) and Cache (the packed assets, their inputs, *Repack*); the server's log is in the
  Console. A repack is a forced `asset.request` holding the cached hash, so no bytes come back to the editor; every client holding the
  asset is sent it if it changed. The view keeps its Assets window, on its own client's requests.
- **Console**: the log of the editor (read from its ring), the hosted view and the asset server (each subscribed to with `log.subscribe`, again
  after a restart from the last event received) as one list in the order the events arrive, each line with its time, process, category and
  type; filtered by process, severity and text, and followed while scrolled to the bottom (`EditorConsole`, 20,000 lines kept). Under it a
  command line runs the editor's console commands, as a `--script` line does (`help` lists them; Up and Down go through those run); the line
  and its answer are logged, so they are in the list and in `ngen-cli introspect log`. The view's console commands are not reachable from it:
  the view has no method that runs one.

The layout is kept in `.ngen-editor/layout.ini` (or `--layout=PATH`; none for a `--script` or `--frames` run). Headless:
`SDL_VIDEODRIVER=offscreen ngen-editor <scene> --script=<file>` with `screenshot` and `record` lines.

## Known gaps

- Transforms, visibility, the engine's attributes and variant selections only. Creating, removing and referencing prims, display colour, and
  muting and adding layers aren't there yet.
- Layers changed on disk by someone else while the editor has them open aren't reloaded.
- One editor per scene: a view keeps the link of the editor it attached to last.
- The LOD and Streaming panes list the heuristics in what the editor has loaded, not in what the view streams.
- File > Open takes a typed path; there is no file browser.
- A GPU reset takes the editor's device too: the editor saves its edited layers and quits (`EditorDeviceLost`).
- A drag isn't shown in other views until it is released and saved.
