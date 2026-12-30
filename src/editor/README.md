# Editor

`ngen-editor`, the USD editor. It holds the scene as an OpenUSD stage, edits it with undo and saves it; USD lives here, and ngen-view links none
(`src/view/README.md`). Its 3D View pane is an ngen-view it starts as a process of its own (`--host`), showing edits once their layer is saved and
repacked by the asset server. `main` is `src/apps/editor.cpp`; it runs in the app shell (`src/appshell/README.md`): window, panes and layout,
`--script`, screenshots, `app.*`.

![ngen-editor on Eldermark: the Scene pane opened down to a castle tower, the 3D View pane with the hosted view's frame and the tower outlined in it, the tower's Properties with its transform rotated, the Changes pane listing the three opinions the edit made and the toolbar counting them as not applied, and the History pane with the edit](../../screenshots/editor_hero.png)

```sh
./ngen-cli editor assets/three_cubes.usda        # its endpoint port is in .ngen-discovery/editor-<pid>.json
```

`--validation` turns on Vulkan validation in the hosted view; the editor itself has no Vulkan device.

The pane screenshots below are of `assets/tests/editor_sandbox` with three edits not applied (the Box moved and turned, the Lamp's shape set to
sphere, the Ball hidden), except LOD and Streaming, of `assets/tests/lod_authoring_errors`.

## The window

**Inside the 3D View's frame is the engine; everything outside is the editor.** The frame and the 3D View pane's line are in the view's colour
(teal). The hosted view draws its debugging windows but no menu bar or shortcuts; it keeps what acts on the picture (flying, picking, gizmo drags,
debug views 1 to 5). Every tool that changes the scene or manages the project is an editor pane.

![The menu bar (File, Edit, Window) and the toolbar: back and forward, the gizmo tools with Move pressed, Undo, Redo dim, Save, the chip 6 edits not applied, the scene assets/tests/editor_sandbox/scene.usda with autosave, 1 view attached, and at the right the asset server's chip, dim while idle](../../screenshots/editor_pane_toolbar.png)

The menu bar has File, Edit and Window (every pane, Reset Layout). The toolbar: back and forward through selections (Alt+Left, Alt+Right), the gizmo
tool, Undo, Redo, Save, a chip counting the edits not applied (opens Changes), the scene, the views attached, and the asset server's chip (opens
Assets). The layout is kept in `.ngen-editor/layout.ini` (or `--layout=PATH`). Headless: `SDL_VIDEODRIVER=offscreen ngen-editor <scene>
--script=<file>`.

## The scene

![The Scene pane: the filter line, then World with an over chip, Ground, Box with over (selected), Lamp with 1 child and the var and over chips, Ball dimmed with over and a closed eye, and Cameras with 1 child closed; an open eye on each shown prim](../../screenshots/editor_pane_scene.png)

The **Scene** pane is the prim tree with a filter (`scene.filter`). Each row has the kind's icon, the name, a children count, composition chips
(`inst`, `ref`, `var`, `over` when the edit target overrides it), and buttons for payloads (load or unload) and visibility. Only expanded prims are
read from the stage, so a large scene costs what is open.

The editor opens a USD file from its working directory: the path is the scene's asset id, as the view and the asset server name it. It reads and
writes files directly, not through the asset server.

- **No payload loads at open** (`UsdStage::LoadNone`): the stream world composed whole is about 16 GB. A prim's payloads load from the Scene tree
  (`prim.load`).
- **Opening and loading run on the stage's thread** (`EditorStage::beginOpen`, `beginLoad`). The window draws throughout; the panes show what they
  last read, disabled. A call that needs the stage meanwhile is queued (`EditQueued`, answered `{queued: true, loading}`), as is one on a prim
  inside an unloaded payload, which loads it first.

## Edits

![The Properties pane on the Box: its icon and name, World / Box as links, Cube with an over chip; Transform with translate -2.5, 0.5, 1, rotate 0, 30, 0 and scale 1, 1, 1 in the axis colours; Display with Visible ticked; Attributes with extent and purpose dim with fallback chips; Composition with the edits layer, marked edit target, holding an over and scene.usda the def](../../screenshots/editor_pane_properties.png)

The **Properties** pane edits the selected prim: a header (path as links, type, composition chips), then folding sections: Transform, Display,
Variants, the engine's attributes by namespace, and Composition (the layers with an opinion, strongest first). A chip says where a value comes from:
`edit` (the edits layer), a layer's file, or `fallback`; a button clears the opinion. A drag is one edit when let go.

An edit is one of:

- **a local transform**: translate, rotateXYZ and scale when the prim's ops allow it (`UsdGeomXformCommonAPI`), else one matrix op;
- **visibility**: `inherited` or `invisible`;
- **an attribute the engine reads** or **a variant selection** ("Attributes and variants", below);
- **a camera added** or **removed** (the Camera pane, "The 3D View").

Edits go to the edit target: the edits layer unless another is set (`layer.setEditTarget`). Instance proxies and a point instancer's points can't be
edited: selecting one selects the instance or instancer.

![The History pane: Transform /World/Box, Variant shape = sphere on /World/Lamp, Hide /World/Ball](../../screenshots/editor_pane_history.png)

**Undo** restores specs, not values. Each **History** entry (100 deep) keeps the layer's specs for the prim before and after (`captureSpecs`). Undo
puts the before specs back and removes the `over`s the edit created, so the layer is byte for byte as it was. A new edit clears redo.

**Autosave** (on by default) saves the layer an edit wrote at once, so views show it about 100 ms later. It never applies. Off (`scene.autosave`),
edits stay in memory until `scene.save`.

### The edits layer

![The Changes pane: 6 changes, Apply in the accent and Discard, Apply writes scene.usda; under Box the translate from (-3, 0.5, 0) to (-2.5, 0.5, 1), rotateXYZ from none to (0, 30, 0), xformOpOrder and scale; under Lamp variant shape from cube to sphere; under Ball visibility from inherited to invisible; each change with a scene.usda chip and a button that discards it](../../screenshots/editor_pane_changes.png)

Every scene opens through an edits layer, `.ngen-editor/edits/<scene id>`: a small file that sublayers the scene, the strongest layer and the edit
target. The hosted view opens it, not the scene (`EditorSession::viewSceneId`), so an edit repacks this file only: on Sponza a hide shows in about
100 ms, and the 437 MB scene file is not touched. The scene id is the path made relative to the working directory (`EditorSession::sceneIdFor`);
paths outside it are refused. Each open rewrites its sublayer and copies the scene's stage metadata into it, keeping its opinions.

```usda
#usda 1.0
(
    defaultPrim = "root"
    metersPerUnit = 0.01
    subLayers = [@../../../../assets/sponzacopy/sponza.usda@]
    upAxis = "Z"
)

over "root"
{
    over "_st_floor"
    {
        over "lionhead"
        {
            token visibility = "invisible"
        }
    }
}
```

The **Changes** pane lists the edits not applied, per prim and field, each with the value it hides, the new one, its destination file and a button
that discards it:

- **Apply** (`scene.apply`) moves each opinion into the scene's layer that holds the strongest opinion below it (else the root layer), creating the
  `over`s needed and keeping specifiers. It then checks every moved field composes to the same value; if one doesn't, nothing is kept
  (`ApplyFailed`).
- **Save** (`scene.save`, Ctrl+S) applies, then saves the edited layers on the stage's thread. "Saved" means in the scene's layers; until then the
  toolbar counts the edits as not applied.
- **Discard** (`scene.discard`) drops every opinion, a prim's or one field's. A prim the edits layer defines and leaves empty goes too.
- **Pending** (`scene.pending`) lists the opinions as Apply would move them. An opinion on a path the scene no longer has is **stale**, under
  *Stale* in the pane: Apply leaves it, Discard drops it.

Apply and Discard are each one undoable edit.

![The Layers pane: 3 layers, strongest first; the edits layer with its pencil icon and the edit target's mark, scene.usda with the scene and 6 pending chips, and override.usda nested under it as its sublayer](../../screenshots/editor_pane_layers.png)

The **Layers** pane shows the layer stack, strongest first, nested by sublayer: an unsaved dot, `scene` and `N pending` chips, the edit target's
mark, and a save button. Right-click sets the edit target.

### Attributes and variants

`prim.setAttribute` edits only the attributes the engine reads (`isEngineAttribute`, `src/asset/pack/usd/engineattributes.h`): LOD and streaming
thresholds, `purpose`, `extent`, a material's and a light's `inputs:*`, a SphereLight's `treatAsPoint`. The value is JSON in the attribute's type; a value that doesn't fit is refused.

**An attribute is authored where its strongest opinion is.** For a referenced asset that is the asset's file, so every placement takes the value; it
is not in the layer stack and doesn't go through the edits layer. In the scene's own stack it goes to the edits layer and Apply moves it. An
unauthored one goes to the edit target. `prim.get` gives each attribute's `layer` (where an edit goes) and `source` (where its value comes from).

`prim.clearAttribute` removes the strongest opinion. Below the edits layer it authors the next weaker value there, marked
`customData = {ngen = {clear = 1}}`, and Apply removes the opinion. Metadata, time samples and connections stay.

`prim.setVariant` selects a variant in the edit target.

## The 3D View

![The 3D View pane: its line with the Windows, Overlays and View Mode buttons, ngen-view and its pid, idle, GPU 0.50 ms, 951 of 1.0K triangles, 5.0 m/s, CPU 108 MB, GPU 242 MB, 29 assets, and Disconnect at the right; under it the view's frame in its teal border at the scene's Front camera: the Box moved and turned with the Move gizmo on it, the Lamp a sphere, the ground and the grid, the axes at the top right](../../screenshots/editor_pane_3dview.png)

The **3D View** pane shows an ngen-view the editor started, the same program as a window's view. Its line has three popups (**Windows**: the view's
debugging windows; **Overlays**: the cvars for what it draws over the picture; **View Mode**: shading and debug views; the light button: preview lighting in place of the scene's lights,
`render.lightingMode` of this view only and no edit, `lightingMode` in the `hostedview` record), then the view's pid and
status numbers (each opens the view's window for it) and *Disconnect* or *Reconnect*.

The view renders offscreen into shared frames (`src/sharedframes/README.md`), a memfd passed as fd 3 (`ngen-view <scene> --host=3`); the pane
uploads the newest frame each editor frame and skips the rest. Nothing on the GPU is shared.

- **Attach**: `ViewProcess` finds the view's discovery file by pid; `EditorViews` connects and subscribes to its topics.
- **Input**: mouse and keys over the pane go to the view as `view.host.input`, with focus and hover. With neither and nothing changing, the view idles
  at a frame a second (`idle` on the pane's line).
- **End**: if the view crashes or quits, the editor stands. The pane keeps the last frame, dimmed, with the exit status. *Reconnect* starts a new view
  at that frame's camera; *Disconnect* asks a running one to quit (`view.quit`, `SIGKILL` after 2 s).
- **A scene opened in the editor** opens in the running view (`view.scene.open` with the edits layer, `ViewProcess::open`): same process, device and
  asset server connection, camera kept (a test's run sets its own).
- **Separate sessions**: the view quits when its parent ends (`HostClosed`), and a signal to one doesn't reach the other. Its output is in
  `.ngen-editor/view.log`. An agent drives it by its own methods (`view:<pid>`, the pid in the `viewpane` record).

### Views

`EditorViews` subscribes to the view's `view.selection.changed` and `view.gizmo.released` and calls its methods on the same connection. A view knows
nothing of an editor (`src/view/README.md`, "Notices"); one not started by an editor draws no gizmo and authors nothing.

- **Selection**: the editor owns it, by prim path. A view's pick arrives as `view.selection.changed`; the editor's goes out as
  `view.select {prim, ifDrawn: true}`.
- **Gizmos**: a drag moves the prim in the view at once, as a local opinion. On release (`view.gizmo.released`) the editor authors it; when the
  saved layer arrives, the view drops the local opinion without a move.
- **Previews**: every transform the editor edits, undoes or redoes, and a Properties field while dragged, goes out as `view.setLocalTransform`.
  Visibility, attributes and variants have no preview; they show when the layer arrives.
- **Gizmo tool**: the toolbar's Select, Move, Rotate or Scale is set in the view (`view.gizmo.tool`).

### Cameras

![The Camera pane: the 3D View's camera with position 0, 2, 8 and yaw -90, pitch -10, Follow ground and Debug camera off, Copy as flag with its --camera flag, Frame scene and Frame selected; then the scene's cameras, /Cameras/Front with Use and x, and a name field with Add current](../../screenshots/editor_pane_camera.png)

The **Camera** pane has the 3D View's camera pose, Copy as flag, Frame scene and Frame selected, follow ground and the debug camera, then the
scene's cameras: *Use*, *x* to remove, *Add current*. Cameras are the scene's viewpoints (`src/view/README.md`, "Cameras"):

- **added**: `/Cameras/<name>`, a `Camera` under a root `Scope`, at the 3D View's camera or a given transform (`camera.add`);
- **removed**: from every layer of the scene's own stack that holds it (`camera.remove`); refused for one a reference or payload brings.

## The tools

### LOD and Streaming

![The LOD pane on lod_authoring_errors: 5 LOD heuristics read on the stage's thread in 0.3 ms, a row per root (Correct, MissingBoundary, ImagingPastLoad, LoadPastUnload, OutOfOrder), each a distance heuristic with its thresholds ([10, 30], [10], [10, 45], [10, 30], [30, 10]) and blend thresholds as fields, and the edits layer, where an edit to the scene's own layers goes](../../screenshots/editor_pane_lod.png)

![The Streaming pane on the same scene: its 5 streaming heuristics, each with load radii, blend thresholds and unload radii as fields (LoadPastUnload's unload radii [12, 50] under its load radii [15, 40]) and the edits layer](../../screenshots/editor_pane_streaming.png)

The LOD heuristics in what is loaded, the streaming domain's in **Streaming**, the rest in **LOD** (`EditorStage::heuristics`, read on the stage's
thread). One row per authored heuristic (`xN` for its placements): root, type, values as fields, and the layer an edit goes to: the edits layer for
one in the scene's own layers, else the referenced file that authors it. Enter authors a value there (`prim.setAttribute`); every placement takes
it once the layer is repacked.

### Assets

![The Assets pane: the asset server's line (pid, port, idle, 6 packer runs) and a chip per client; the Activity tab with the in progress, failed, changed, packed and from cache chips and a filter; the editor_sandbox edits layer selected among the assets sent from the cache; its details under the splitter: sent by ngen-packer-usd, 1 KB packed from the edits layer's file, Repack and Copy id, and its steps newest first (sent, streaming, packed in 239 ms, packing, checking)](../../screenshots/editor_pane_assets.png)

The **Assets** pane shows the asset server's work (`EditorAssets`). Its line has the server's status and its clients. *Activity* lists every asset
asked for, newest step first, with chips to filter by state; *Cache* pages through the packed files.
The editor requests the full ID through `asset.cache`. The Assets pane shows each texture form separately.
For a USD sub-asset, the server returns the entry for its layer.
A selected asset's details show its packer,
inputs and last steps, with *Repack* (`src/asset/README.md`, "Each asset's steps").

#### The asset server

The editor uses its directory's asset server (`.ngen-discovery/`). **If none runs at its start, it starts one** (`EditorAssets::startServerIfNone`,
`AssetServerStarted`, output in `.ngen-editor/asset-server.log`):

- it outlives the editor, in its own session, and later editors and views use it;
- the hosted view starts once the editor is connected to it (a view exits without one); the wait ends if the server exits or after 60 s;
- a server that stops later isn't started again: start one by hand, then *Reconnect*.

A call the server fails is asked again after 30 s, not in a loop, logged once (`AssetServerCallFailed`) and listed in the `assetserver` record's
`callErrors`.

### The Asset Browser

![The Asset Browser beside the 3D View: the catalog's tree opened to assets/tests/composition_references_payloads, each file with its type as a chip (usd, none) and its size, scene.usda selected; under the splitter its details: the usd chip, size and time, Open, the layer's doc, and its default prim World, kind not authored, up axis Y, meters per unit 1, the crate.usda it references and the tower.usda payload; the 3D View shows the scene's crates and tower](../../screenshots/editor_asset_browser.png)

The asset catalog (`src/asset/README.md`, "The asset catalog"): every file under the roots `pack.cpp` names. Browsing packs nothing.

- **Tree**: roots and folders, each file with its type chip, a USD file's read state and its size. A filter (`*` any run, a slash matches the path)
  lists matches in place of the tree; type chips show or hide files.
- **Details** under a splitter: type, size, time; a USD layer's doc, default prim, kind, up axis, units, and its sublayers, references and payloads
  as links.
- **Open** (or a double click on the row) opens a USD file as the editor's scene.
- It is kept current by `asset.catalog.changed`; only the rows in view are drawn.

### Console

![The Console pane: the editor, view and asset server chips with their pids, the info, warnings, errors and connections counts, the filter editor_sandbox; the matching lines of the three processes in time order, monospace, PlacementsChanged selected; its details under the splitter (time, view and its pid, info, Scene/PlacementsChanged, the layer, and its fields added 1, built 1, drawn 1) with Copy lines and Copy as JSON; the command line under it](../../screenshots/editor_pane_console.png)

The editor's, the hosted view's and the asset server's logs merged in time order (`EditorConsole`): chips per process and severity, a text filter,
Follow, a selected line's fields below a splitter, and a command line for the editor's console commands (Tab completes). The view's console
commands aren't reachable from it.

### Processes

The Processes pane shows the asset server's active and peak pack bytes, pending file sizes, shared limits and per-client limits.
The `clients` record supplies these values. They cover the step between packing and the RPC queue, not total process memory.

![The Processes pane: the machine's line (CPU 1.3 of 24 cores, memory, GPU 3%, VRAM, GTT), then ngen-editor, ngen-view with its scene and an idle chip, and ngen-asset-server with its variant, each with its pid, running, uptime, CPU and GPU with a minute's graph, memory and GPU memory](../../screenshots/editor_pane_processes.png)

The editor, its view, the asset server and the server's children while alive (packers, `ngen-scanner-usd`), plus any other ngen process in
`.ngen-discovery`. Each shows CPU, GPU and memory with a minute's history, read from outside by pid (`src/procstat/README.md`). A process not
running is listed, dimmed, with why.

### The Tests pane

![The Tests pane beside the 3D View after Run all: 33 tests, 1 known, 32 passed, a row per test with its result, checks, failed, known and time; material_cutout selected, and under the splitter its eight checks (result, where, expected, actual, all passed) and its front.png screenshot from this run beside the run before's: three leaf cards, the opaque one a leaf on a black square, the two cut out leaves only; the 3D View shows the scene at the test's camera](../../screenshots/editor_tests.png)

The engine's tests (`src/testrunner/README.md`): each `expect.json` the catalog lists, run in the 3D View's view with the same verdicts as
`ngen-test`.

![ngen-test and the editor's Tests pane, two hosts of the testrunner library: ngen-test lists the tests from the asset catalog and runs them over an RpcTestLink in one headless view it starts, starting a new one after a test that times out or ends it, and writes test-results.json and .ngen-test/<run>/; the editor lists them the same way and runs them over an EditorTestLink, its calls and the view's log over an RpcTestLink of its own and the open through the editor's session and ViewProcess::open; it refuses a scene whose edits layer holds opinions or whose layers aren't saved, starts the view again with no scene after a timeout, keeps results.json and the screenshots beside the run before's, and has the tests methods, record and topic; both views render at 2560 by 1440 and get their packs from the asset server](../../screenshots/testrunner_hosts.svg)

- **A run** goes over an `EditorTestLink`: calls and log on a connection of its own (`RpcTestLink`), the scene opened through the editor so the stage
  and the view agree. The view renders at `ngen-test`'s 2560 by 1440 for the run.
- **Refused**: a test whose scene's edits layer holds opinions, and a run while the open scene has unsaved layers.
- **A hung or stopped open** restarts the view with no scene (`ViewPane::restartWithoutScene`); reopening or *Reconnect* brings the editor's
  scene back.
- **Results** are kept in `.ngen-editor/tests/results.json`; screenshots in `.ngen-editor/tests/<name>/`, with the run before's in `previous/`.
  The details show a test's checks and screenshots side by side with the run before's.
- **Log** (category `Test`): `TestStarted`, `TestPassed`, `TestFailed`, `TestKnown`, `TestStopped`, `TestRefused`, `ViewRestarted`, ….

## Where it sits

![The editor's processes: ngen-editor holds the OpenUSD stage (EditorStage), the edits and undo (EditorSession), the panes and the 3D View pane; it saves the edits layer and the scene's layers to disk; it calls the hosted ngen-view (view.select, view.setLocalTransform, view.host.input, cvar.set, view.scene.open) and gets its notifications (view.selection.changed, view.gizmo.released); the view's offscreen frames reach the 3D View pane through shared frames, a memfd with a header and three slots; the asset server sees the layers change, repacks them and sends the packs to the view, and tells the editor each asset's steps; the Asset Browser and Tests panes read the asset catalog, kept with ngen-scanner-usd beside the packers](../../screenshots/editor_processes.svg)

The editor owns the authoring state; nothing of it lives in a view. An edit reaches the views through files and the asset server:

1. the editor authors it into the edits layer and autosave writes that small file;
2. the asset server sees the change, repacks the layer and tells its clients (`asset.changed`);
3. each view fetches the pack and composes again only what it reaches (`src/world/README.md`, "A pack that changes"): about 350 ms after the save
   on the stream world.

A transform doesn't wait: the editor sends it as a preview (`view.setLocalTransform`), which the repacked layer then replaces with the same value.

![The life of an edit, top to bottom: the edit starts in the editor or as a gizmo released in the view; EditorSession authors it into the edits layer; the editor sends the view a preview (view.setLocalTransform) and the prim moves at once; autosave writes the edits layer; the asset server sees the change, settles 100 ms and repacks it; it tells the view (asset.changed), which fetches the layer pack, composes it and drops the local opinion, about 350 ms after the save on the stream world; later, Apply moves each opinion into the scene's layer with the strongest opinion below the edits layer, and Save writes the scene's layers, which are repacked and shown the same way](../../screenshots/editor_edit_flow.svg)

## Methods, records and console commands

Every edit in the panes is a method an agent calls (`ngen-cli introspect describe editor`) and a console command a `--script` runs:

| Method | Console command | What |
|---|---|---|
| `scene.open {path}` | `open <path>` | open a USD file, no payloads loaded; the `editor` record says when it is open |
| `scene.save` | `save` | apply, then save the dirty layers |
| `scene.apply` | `apply` | move the edits layer's opinions into the scene's layers |
| `scene.discard {prim?, field?}` | `discard [<prim> [<field>]]` | drop the edits layer's opinions, a prim's or a field's |
| `scene.pending` | `pending` | the opinions not applied |
| `scene.autosave {on}` | `autosave on\|off` | save on every edit, or not |
| `scene.find {text, limit?}` | `find <text>` | loaded prims whose name or type holds the text |
| `scene.filter {text}` | `filter <text>` | the Scene pane's filter |
| `layer.setEditTarget {layer}` | `edit-target <layer>` | the layer edits go into |
| `prim.get {prim}`, `prim.children {prim}` | | a prim with its attributes and where each edit goes; the prims under one |
| `prim.load {prim, load}` | `load <prim> on\|off` | load or unload payloads at and under a prim |
| `prim.setTransform {prim, translate?, rotate?, scale?, matrix?}` | `transform <prim> <x> <y> <z>` | author a local transform |
| `prim.setVisible {prim, visible}` | `visible <prim> on\|off` | author visibility |
| `prim.setAttribute {prim, name, value}` | `attr <prim> <name> <value>` | author an engine attribute |
| `prim.clearAttribute {prim, name}` | `clear <prim> <name>` | remove an attribute's strongest opinion |
| `prim.setVariant {prim, set, variant}` | `variant <prim> <set> <variant>` | select a variant |
| `camera.add {name, transform?}`, `camera.remove {camera}` | `camera-add <name>`, `camera-remove <camera>` | add or remove a scene camera |
| `selection.set {prim}` | `select <prim>` | select |
| `edit.undo`, `edit.redo` | `undo`, `redo` | undo or redo |
| `viewpane.reconnect`, `viewpane.disconnect` | `view-reconnect`, `view-disconnect` | restart or stop the hosted view |
| `viewpane.resize {width, height}` | `view-resize <w> <h>` | fix the view's render size; `0 0` follows the pane |
| `editor.tool {tool?}` | `tool [select\|translate\|rotate\|scale]` | the gizmo tool |
| `editor.debugWindow {name, open}` | | open or close a view debugging window |
| `assets.repack {ids}` | `repack <asset>...` | pack assets again |
| `tests.list`, `tests.run {names?}`, `tests.stop`, `tests.result {name}` | `tests`, `test-run [name...]`, `test-stop` | the Tests pane's list, runs and results |
| `editor.console {line}` | | run a console line; its answer is logged |
| `assets.view`, `assetbrowser.view`, `console.view`, `tests.view` | `assets-view`, `assetbrowser-view`, `console-view`, `tests-view` | set what a pane shows (filters, selection, details), as its controls do |

While the stage is busy, edits, `selection.set`, `prim.load`, undo and redo answer `{queued: true, loading}` and run later; `prim.get`,
`prim.children` and `scene.find` fail saying so.

| Record | What |
|---|---|
| `editor` | scene, edits layer, layers and edit target, pending and stale opinions, what the stage's thread runs, queued calls, selection, views attached |
| `history` | each undo entry: kind, prim, layer, before and after |
| `viewpane` | the hosted view's state and pid, the shared frames, the frame shown, frames skipped, input sent, sizes |
| `hostedview` | what the editor sets and reads of the view: tool, windows, cameras, status |
| `assetserver` | the link to the asset server, assets by kind, the Assets pane's state, `callErrors` |
| `assetbrowser` | the Asset Browser's roots, open folders, selection, filter and types |
| `console` | the Console's lines, subscriptions and pane state |
| `heuristics` | the LOD and Streaming panes' rows |
| `tests` | each test's state and last result; the run in progress |
| `processes` | the Processes pane's rows and the machine's numbers |

The topic `tests.changed` reports a test starting and finishing and a run starting and ending.

**Log** (category `Editor`): the flow (`EditorSceneOpened`, `EditAuthored`, `EditUndone`, `EditsApplied`, `LayersSaved`, `ViewStarted`,
`HostedViewAttached`, …), warnings when a call or edit fails (`EditFailed`, `ApplyFailed`, `ViewCallFailed`, `AssetServerLost`, …), errors
(`EditorSceneOpenFailed`, `LayerSaveFailed`, `ViewStartFailed`, `AssetServerStartFailed`), and OpenUSD's own (`UsdError`, `UsdWarning`).

**Profiling**: `EditorUpdate` with a zone per poll (`SessionUpdate`, `ViewPaneUpdate`, `TestsUpdate`, …), `EditorDraw` with a zone per pane, `ViewUpload`,
and the plots `3D View frame interval ms` and `3D View input to frame ms`. The editor idles as every shell tool does (`src/appshell/README.md`,
"Idle"), drawing at the display's rate for 100 ms after each new view frame.

```sh
./ngen-cli introspect call editor prim.setTransform '{"prim": "/World/Cube", "translate": [0, 3, 0]}'
./ngen-cli introspect call editor edit.undo
./ngen-cli introspect get editor editor
```

## Files

| File | What |
|---|---|
| `editorstage.*` | `EditorStage`: the stage, opened and loaded on a thread of its own; authoring, specs captured for undo, the edits layer, saving. With `usddiagnostics.*` the only OpenUSD code (C++20; no USD types in the headers) |
| `editorsession.*` | `EditorSession`: the stage, undo history, selection, autosave, pending opinions, calls queued while the stage is busy. Panes and RPC call the same functions |
| `editorcommands.*` | the edit methods, console commands, the `editor` and `history` records |
| `editorviews.*` | `EditorViews`: the views attached; selection and transform previews sent to them |
| `viewpane.*`, `viewprocess.*` | `ViewPane`, the 3D View pane; `ViewProcess`, the hosted view's life (shared frames, start, attach, end, opening a scene) |
| `viewcontrols.*` | `ViewControls`: what the editor sets and reads of the hosted view (gizmo tool, windows, status, cameras) |
| `editorpanes.*`, `editortoolpanes.cpp` | `EditorPanes`: menu bar, toolbar and the panes |
| `editortoolcommands.cpp` | the tools' methods, console commands and records |
| `editorassets.*` | `EditorAssets`: the link to the asset server (activity, status, cache, catalog), repacks, starting a server when none runs |
| `editorassetbrowser.*` | `AssetBrowser`: the Asset Browser pane |
| `editortests.*` | `EditorTests` and `EditorTestLink`: the Tests pane and its runs in the hosted view |
| `editorconsole.*` | `EditorConsole`: the Console pane's merged log and command line |
| `editorprocesses.*` | `EditorProcesses`: the Processes pane, sampled with `procstat` in a background job |
| `editortext.h` | text helpers the panes share |
| `usddiagnostics.*` | OpenUSD's errors, warnings and status messages into the log |

## Known gaps

- Transforms, visibility, engine attributes and variant selections only. Creating, removing and referencing prims, display colour, and muting and
  adding layers aren't there yet.
- Layers changed on disk by someone else while open aren't reloaded.
- Two editors on one scene share its edits layer and write over each other's.
- Apply refuses variant sets authored in the edits layer (the editor makes none).
- The LOD and Streaming panes list the heuristics in what the editor has loaded, not in what the view streams.
- File > Open takes a typed path; the Asset Browser opens only what is under the catalog's roots.
- A drag isn't shown in other views until released and saved.
- The Processes pane lists only the editor's directory. GPU numbers need the DRM driver's per-client counters (`fdinfo`); without them it says
  `no GPU`.
- Nothing stops a scene being opened during a test run: that test fails, and with autosave off its edits are dropped by the next test's open.
- `.ngen-editor/view.log` holds only the newest view's output.
- `tests.view` can't scroll the details.
