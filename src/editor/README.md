# Editor

`ngen-editor`, the USD editor: its own process, which holds the scene as an OpenUSD stage, edits it with undo, and saves it. The view it hosts shows an edit
once its layer is saved and repacked. ngen-view links no OpenUSD, edits nothing of the scene and knows nothing of an editor (`src/view/README.md`); USD lives
here. The program's `main` is `src/apps/editor.cpp`; it runs in the app shell (`src/appshell/README.md`), which gives it the window, the panes and their
layout, `--script`, screenshots and the `app.*` methods.

Its 3D View pane is an ngen-view running as a process of its own (`--host`), whose frames reach the editor as pixels in shared memory ("The
3D View", below). The editor starts it; like any view, it needs the asset server running in the directory ("The asset server", below). If
the view crashes, the editor stands: the pane keeps the last frame, dimmed, with the reason and *Reconnect*.

![ngen-editor on Eldermark: the Scene pane opened down to a castle tower, the 3D View pane with the hosted view's frame and the tower outlined in it, the tower's Properties with its transform rotated, the Changes pane listing the three opinions the edit made and the toolbar counting them as not applied, and the History pane with the edit](../../screenshots/editor_hero.png)

```sh
./ngen-cli editor assets/three_cubes.usda        # the editor and its 3D view; its endpoint port is in .ngen-discovery/editor-<pid>.json
```

`--validation` turns on the Vulkan validation layer in the view it starts; the editor itself has no Vulkan device.

| File | What |
|---|---|
| `editorstage.*` | `EditorStage`: the stage, opened and its payloads loaded on a thread of its own, its layer stack and edit target, prims by path, local transforms and visibility authored into the edit target, a prim's specs in a layer captured and put back (for undo), the edits layer (made, its opinions listed, applied and discarded), saving. With `usddiagnostics.cpp`, the only file that includes OpenUSD; both build as C++20, as OpenUSD's headers require, and their headers have no USD types |
| `editorsession.*` | `EditorSession`: the stage, the undo history (Apply and Discard among its edits), the selection, autosave, the pending opinions, the calls queued while the stage is busy, the previews for the views. The panes and the RPC methods call the same functions |
| `editorcommands.*` | the RPC methods, console commands and the `editor` and `history` records |
| `editorviews.*` | `EditorViews`: the views attached, and the selection and transform previews sent to them; calls to a view, with or without an answer |
| `editorpanes.*`, `editortoolpanes.cpp` | `EditorPanes`: the menu bar and toolbar, and the Scene, 3D View, Properties, Changes, Layers, History, LOD, Streaming, Camera, Assets, Asset Browser, Console, Processes and Tests panes |
| `editortests.*` | `EditorTests`: the Tests pane (the tests the asset catalog lists, their last results, runs in the hosted view) and `EditorTestLink`, a run's link to the hosted view; its methods `tests.*` and record |
| `editorassetbrowser.*` | `AssetBrowser`: the Asset Browser pane (the asset catalog as a tree, a file's facts, Open for a USD layer), its method `assetbrowser.view` and its record |
| `viewcontrols.*` | `ViewControls`: what the editor sets and reads of the hosted view: the gizmo tool, its windows, its status, the camera and the scene's cameras; calls answered on the main thread (`request`, for `camera.add`) |
| `editorassets.*` | `EditorAssets`: the link to the asset server the Assets pane shows (each asset's steps from `asset.activity`, the server's status, clients and cache), repacks, and the asset server started when the directory has none; the Asset Browser's calls and `asset.catalog.changed` go on it too |
| `editorconsole.*` | `EditorConsole`: the Console pane's log (the editor's ring, the hosted view's and the asset server's streams) and its command line |
| `editortext.h` | text the panes share: a size (`shortBytes`), a time of day and a date (`clockText`, `dateText`), a string into a text field's buffer (`copyText`) |
| `editorprocesses.*` | `EditorProcesses`: the processes the Processes pane lists, sampled from the OS (`procstat`) in a background job twice a second, and the `processes` record |
| `editortoolcommands.cpp` | the tools' methods (`editor.tool`, `assets.repack`, `assets.view`, `editor.debugWindow`, `editor.console`, `console.view`), console commands and records (`hostedview`, `assetserver`, `console`, `heuristics`, `processes`) |
| `viewpane.*` | `ViewPane`: the 3D View pane. It shows the newest frame as a texture, forwards input, keeps the camera a new view starts at, and has the `viewpane.*` methods and the `viewpane` record |
| `viewprocess.*` | `ViewProcess`: the hosted view's life. It makes the shared frames, starts the view, sees it attach and end, has it open the scene the editor opens, and stops it for a new one |
| `usddiagnostics.*` | OpenUSD's errors, warnings and status messages into the log (category `Editor`) |

## Where it sits

![The editor's processes: ngen-editor holds the OpenUSD stage (EditorStage), the edits and undo (EditorSession), the panes and the 3D View pane; it saves the edits layer and the scene's layers to disk; it calls the hosted ngen-view (view.select, view.setLocalTransform, view.host.input, cvar.set) and gets its notifications (view.selection.changed, view.gizmo.released); the view's offscreen frames reach the 3D View pane through shared frames, a memfd with a header and three slots; the asset server sees the layers change, repacks them and sends the packs to the view, and tells the editor each asset's steps](../../screenshots/editor_processes.svg)

The editor is a process of its own: it owns the authoring state, the USD stage, and nothing it holds lives in a view. An edit goes
from the editor to the views through files and the asset server, not through a channel of its own:

1. the editor authors the edit into the edits layer (below) and, with autosave, saves it: a small file, saved in under a millisecond;
2. the asset server sees the file change, repacks the layer and tells its clients (`asset.changed`);
3. each view fetches the layer pack again and composes it (`ViewScene::refresh`), dropping the local opinions the layer now holds. The
   composer composes again only the contents the change reaches (`src/world/README.md`, "A pack that changes"), so on the stream world a
   transform edit shows about 350 ms after it is saved: the asset server's settle (100 ms), the repack, the compose and a few frames.

A transform doesn't wait for that: the editor sends it to the views as it is edited (`view.setLocalTransform`), and each shows it at once as a
local opinion, which the repacked layer then replaces with the same value ("Views", below).

![The life of an edit, top to bottom: the edit starts in the editor or as a gizmo released in the view; EditorSession authors it into the edits layer; the editor sends the view a preview (view.setLocalTransform) and the prim moves at once; autosave writes the edits layer; the asset server sees the change, settles 100 ms and repacks it; it tells the view (asset.changed), which fetches the layer pack, composes it and drops the local opinion, about 350 ms after the save on the stream world; later, Apply moves each opinion into the scene's layer with the strongest opinion below the edits layer, and Save writes the scene's layers, which are repacked and shown the same way](../../screenshots/editor_edit_flow.svg)

A view that crashes or closes takes nothing of the editor with it: the stage, the history and the selection stay, and the view detaches
(`ViewDetached`).

## The 3D View

The 3D View pane shows an ngen-view that the editor started: the same program, renderer and UI as a window's view, in a process of its own.
The view renders offscreen and copies each frame into memory the two processes share; the editor shows the newest frame. Nothing on the GPU is
shared, so the editor draws with SDL's renderer and has no Vulkan device.

1. `ViewProcess` makes the shared frames (`src/sharedframes/README.md`): a memfd sized for frames of the largest display, at least 3840 by
   2160. It starts the view (`ChildProcess`) with the memfd as its fd 3: `ngen-view <scene> --host=3 [--camera=…]`.
2. `ViewProcess` looks for the view's discovery file by its pid (`.ngen-discovery/view-<pid>.json`, every 100 ms), and `EditorViews` connects
   to the port it names and subscribes to the view's topics ("Views", below); the pane is *Running* once the view answered, and the view's
   methods can be called.
3. Each editor frame, the pane writes the size it shows into the shared frames, takes the newest frame if there is one, and uploads it into
   its texture (`Shell::updateTexture`). The view keeps its own rate, paced as any view (`src/view/README.md`, "Pacing"): the editor shows the
   newest frame and skips those it didn't take.
4. The mouse over the image and the keys while the pane has focus go to the view as `view.host.input`, in the frame's pixels, and so do the
   pane's focus (while the editor's window has the keyboard: ImGui keeps a pane focused when the window loses it) and the mouse over the
   image (`focus`, `blur`, `enter`, `leave`), which keep the view active; with neither and nothing
   changing, it idles at a frame a second, and the pane's line says `idle`. Each frame says
   the mouse cursor the view's ImGui asks for and whether it wants typed text, and the pane follows.
5. The view ends: `ChildProcess` sees it through its pidfd, and the pane shows the last frame it took, dimmed, with the exit status or signal.
   *Reconnect* starts a new view at the camera of that frame. While a view runs, the button is *Disconnect* instead: the view is asked to
   quit (`view.quit`, `SIGTERM` to a view the editor isn't connected to yet), `SIGKILL` follows if it still runs 2 s later, and none starts
   until Reconnect (`viewpane.reconnect` still restarts a running view in one step).

**A scene opened in the editor** opens in the view that runs: the editor calls `view.scene.open` with its edits layer (`view.scene.close` for
none, `ViewSceneOpenAsked`), and the view keeps its process, its device and its connection to the asset server (`src/view/README.md`, "Opening
another scene"). The camera stays where it is, or for a test's run goes to the test's camera (`ViewProcess::open`, the one place the view is
asked to open a scene). A view not attached yet can't be asked, and starts again with the scene.

When the editor ends, the view sees its parent change and quits by itself (`HostClosed`). The editor and the view run in separate sessions
(`POSIX_SPAWN_SETSID`), so a signal to one doesn't reach the other. The view's output is in `.ngen-editor/view.log`. An agent drives the hosted
view by its own methods, as any view (`view:<pid>`, the pid in the `viewpane` record).

### The asset server

The editor works with the asset server of its working directory, found in `.ngen-discovery/` as every tool finds it. **At its start, when
none is listed there, the editor starts one** (`EditorAssets::startServerIfNone`): the `ngen-asset-server` beside the editor's own binary,
in the editor's working directory, its output in `.ngen-editor/asset-server.log`, logged as `AssetServerStarted`.

- **It outlives the editor.** It runs in a session of its own (`ChildProcess`), and the editor never stops it: when the editor ends it runs
  on, as one started by hand does, and the next editor or view in the directory uses it.
- **The view waits for it.** A view exits without an asset server, so the hosted view starts once the editor is connected to the server
  it started (`EditorAssets::serverStarting`), a few seconds after the editor's start. The wait ends when the server ends (`AssetServerEnded`,
  with its exit status) or after 60 s (`AssetServerStartTimeout`); the Processes pane's row then says why.
- **Only at the editor's start.** A server that stops while the editor runs is not started again: its row says *not running*, the editor
  connects when one is started by hand, and the view is brought back with *Reconnect*.

The `assetserver` record has `startedPid` when the editor started the server it is connected to, and `startError` when the start failed or
that server ended; the toolbar chip's tooltip says "started by the editor".

**A call the server fails is not asked again in a loop.** It waits 30 s, or, for the cache, until the pane wants another page or entry;
connecting to another server (a new pid) forgets the failures. A record or page that keeps failing (too large to answer, a server that drops
the connection when asked, one older than `asset.cache`) is logged once (`AssetServerCallFailed`), listed in the record's `callErrors`, and
shown in the pane.

## The scene

The editor opens a USD file from its working directory with OpenUSD's default resolver: the path is the scene's asset id, as the view and the
asset server name it, and every tool of a scene runs in the same directory. It reads and writes files directly; nothing goes through the asset
server. The layers it shows and edits are the layer stack: the root layer and its sublayers, strongest first. Edits are authored into the edit
target, the edits layer unless another is set (`layer.setEditTarget`, the Layers pane).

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

### The edits layer

**Every scene is opened through an edits layer**: `.ngen-editor/edits/<the scene's id>`, a small file in the editor's own state that sublayers
the scene, so it is the strongest layer of the stage, and the edit target. The sublayer names the scene from the edits layer's folder by the
two paths alone, as the asset server names files: a scene reached through a link (`assets/main_sponza`) is named through it, so the asset
server, started where the editor runs, reaches both. The scene's id is its path made normal and relative to the working directory
(`EditorSession::sceneIdFor`: `./assets/a.usda` is `assets/a.usda`); a path outside the working directory, or an absolute one, is refused.
The layers are named the same way, by the paths alone (`layerName`), as OpenUSD makes their identifiers, so the scene's name and its layer's
agree through a link. The editor makes the edits layer when it isn't there (`EditsLayerMade`), from
the scene's metadata alone, before the scene opens; every open sets its sublayer and copies the scene's stage metadata into it again (`upAxis`,
`metersPerUnit`, `defaultPrim` and the rest a stage takes from its root layer), keeping the opinions in it. The hosted view opens the edits
layer, not the scene (`EditorSession::viewSceneId`), so it shows the edits as the asset server repacks this small file: on Sponza a hide shows
about 100 ms after it is made, and the scene's 437 MB file is neither saved, hashed nor repacked.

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

**Saving applies it.** `scene.save` (Save, Ctrl+S) first applies the edits layer, then saves every edited layer on the stage's thread
(`LayersSaved`, with its time: Sponza's file takes 3 s). Apply (`scene.apply`, the Changes pane's *Apply*) moves each opinion into the layer of
the scene's layer stack that holds the strongest opinion below the edits layer, at the same path; an opinion no layer below holds goes to the
scene's root layer. It creates the `over`s the destination lacks, keeps the destination's specifiers (a prim the edits layer defines, a camera
added, is defined in the destination), removes what it moved and the prims left empty in the edits layer, and then checks
that every field it moved composes to the value it had: if one doesn't, nothing is kept (`ApplyFailed`). Apply is one edit in the history:
undo puts every layer it wrote back as it was (byte for byte once saved) and the opinions back in the edits layer; redo applies again.
Discard (`scene.discard`) drops every opinion in the edits layer, or a prim's, or one field's, also as one undoable edit; a prim the edits
layer defines that is left empty goes too, so discarding an added camera's edits removes it. "Saved" therefore means *in the scene's layers*:
until then the views show an edit (the edits layer is saved with autosave) and the toolbar counts it as not applied.

`scene.pending` lists the edits layer's opinions as Apply would move them: the prim, the field (an attribute, `visibility`,
`variantSelection:<set>`, a prim's metadata), the value and the one it hides (`before`: the next weaker opinion's, or the schema's
fallback), whether it is a clear, and its destination. An opinion on a path the scene no longer
has a prim at (the scene changed on disk) is **stale**: Apply leaves it in the edits layer, listed, and Discard drops it.

An opinion whose strongest layer is a referenced asset's file isn't in the layer stack: its edit goes to that file directly, as before, and
not through the edits layer ("Attributes and variants").

## Edits

An edit is one of:
- **a prim's local transform**: authored as translate, rotateXYZ and scale when the prim's ops allow it (`UsdGeomXformCommonAPI`) and they make
  the same matrix, read back to check; else as one matrix op;
- **a prim's visibility**: `inherited` or `invisible`;
- **a camera added**: `/Cameras/<name>`, a `Camera` under a `Scope` at the root (beside the default prim, so a scene placed elsewhere
  doesn't bring its viewpoints along, and with no transform above it), defined in the edit target with one `xformOp:transform`: the 3D View's
  camera (`view.camera.get`'s `transform`, in the stage's frame and units) or one given. Its undo puts back `/Cameras` as the layer had it;
- **a camera removed**: from every layer of the scene's own layer stack that holds it (the edits layer, the scene's, its sublayers), each
  layer's specs captured so undo puts them back; refused for a camera a reference or payload brings (naming that file), as the scene's own
  layers are what the editor changes. A camera Apply moved into the scene's layer is removed from there.

Cameras are a scene's viewpoints, the one way it says where to look: the views list them and go to them (`src/view/README.md`, "Cameras").

Each is one entry in the history (100 deep), as are Apply and Discard (each with the opinions it moved or dropped and the layers it wrote): the prim, the
layer it was authored into, the value before and after, and that layer's specs for the prim (and everything under it) before and after the edit, copied into
anonymous layers (`captureSpecs`). Undo puts the specs from before back into that layer, whatever the edit target is now, and removes what the edit created:
an opinion it added, and the `over`s it made above the prim when the layer had none. Redo puts the specs from after back. So undo leaves the layer exactly as
it was, byte for byte once saved, not with the old value authored over it. A new edit clears the redo entries.

**Autosave** (on by default): an edit, undo or redo saves the layer it wrote at once (the edits layer on the main thread, any other on the
stage's thread), so every view shows it about 100 ms later, once the layer is repacked. Autosave never applies: the edits stay in the edits
layer until Save or Apply. With autosave off (`scene.autosave`, File > Autosave) edits stay in memory until `scene.save`, and the views show
them then.

Prims inside an instance (instance proxies) and the points of a point instancer can't be edited: a selection there selects the instance or the
instancer.

## Views

The editor drives the views it hosts; a view knows nothing of an editor (`src/view/README.md`, "Notices"). `EditorViews` connects to the
view's endpoint (`ViewConnected`) and subscribes to its topics, `view.selection.changed` and `view.gizmo.released` (`rpc.subscribe`,
`ViewSubscribed`); the view's notifications arrive on the editor's connection and are taken on the main thread each frame. The editor calls the
view's own methods on the same connection. A closed connection drops the view (`ViewDetached`). A view on its own, not started by an editor,
only shows and debugs: it draws no gizmo and nothing it does is authored.

- **Selection.** The editor owns it, by prim path. A selection the view makes by its own hand (a click, a key, its World window) arrives as
  `view.selection.changed` and selects in the session (`selection.set`'s path). The editor's selection goes to the view as `view.select {prim,
  ifDrawn: true}`, which the view doesn't tell back; a prim the view doesn't draw deselects there. A view the editor connects to gets the
  selection with the next frame.
- **Gizmos.** A drag in the view moves the prim at once, as the view's local opinion; on release the view tells `view.gizmo.released {prim,
  matrix}`, and the editor authors it as any edit (`EditorSession::setTransform`). When the saved layer arrives in the view, the local opinion
  on that prim is dropped in the same pass that composes the layer: the prim doesn't move, as the layer now holds what the opinion did (`src/view/README.md`,
  "Selection, picking and gizmos"). The view's `view.translate` takes the same path.
- **Previews.** The other way round: every transform the editor edits, undoes or redoes, and a Properties field while it is dragged, goes to
  the view as `view.setLocalTransform {prim, matrix}`, which the view holds as the same local opinion. The prim moves in the view at once
  (about 75 ms on the stream world, a frame of each), and the saved layer replaces the opinion without a move. Visibility, attributes and
  variants have no preview: the view keeps no local opinion of them, and they show when the layer arrives.
- **The gizmo tool.** The editor's toolbar picks Select, Move, Rotate or Scale and sets it in the hosted view (`view.gizmo.tool`); a view
  starts on Select, with no gizmo. Its LOD and Streaming windows show the runtime's levels and residency and tune
  nothing: thresholds and radii are edited in the editor's LOD and Streaming panes ("The tools", below), and variants in Properties.

## Attributes and variants

`prim.setAttribute` edits the attributes the engine reads, the names a layer pack keeps (`isEngineAttribute`,
`src/asset/pack/usd/engineattributes.h`): a LOD heuristic's `thresholds` and `blendThresholds`, `streaming:unloadThresholds`, `purpose`,
`extent`, a material's `inputs:*`. Any other name is refused. The value is JSON in the attribute's type: a number, a string (a token, an asset path), a bool, a
vector as an array, or an array of them; the editor converts it, and refuses a value that doesn't fit.

**An attribute is authored where its strongest opinion is**, at the prim's path in that layer: for a prim the scene references, that is the
referenced asset's file, so every placement of the asset takes the value, as the view's override did. An attribute whose strongest opinion is
in the scene's layer stack goes to the edits layer at the prim's path, and Apply moves it into that opinion's layer. An attribute no layer
authors goes to the edit target. `prim.get` gives each attribute's `layer` (where an edit goes) and `source` (where its value comes from).

`prim.clearAttribute` removes the strongest opinion. One in the edits layer is removed from it; one in a referenced asset's file from that
file. One below the edits layer in the layer stack is cleared through the edits layer: it authors there the value that shows once the opinion
is gone (the next weaker opinion's, else the schema's fallback, else a value block), marked `customData = {ngen = {clear = 1}}`, and Apply
removes the opinion from its layer and the marked one from the edits layer. Removing an opinion clears the attribute's value; its spec goes
only when nothing else of it is left there, so its metadata (`colorSpace`, `doc`, `customData`), time samples and connections stay. The
layer may be outside the layer stack: the editor then lists it in Layers as an asset, saves it with autosave, and undoes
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
| `scene.save` | `save` | apply the edits layer, then save every dirty layer on the stage's thread; answers the layers being saved |
| `scene.apply` | `apply` | move the edits layer's opinions into the scene's layers, one undoable edit; answers it with its opinions and the layers written |
| `scene.discard {prim?, field?}` | `discard [<prim> [<field>]]` | drop the edits layer's opinions, a prim's, or one of its fields; one undoable edit |
| `scene.pending` | `pending` | the edits layer's opinions: prim, field, value and the value before, clear, destination layer, stale |
| `scene.autosave {on}` | `autosave on\|off` | save on every edit, or not |
| `layer.setEditTarget {layer}` | `edit-target <layer>` | the layer edits go into, by name or identifier |
| `prim.get {prim}`, `prim.children {prim}` | | a prim (type, visibility, instance, its children's count, whether it has payloads and they are loaded, references, variant sets, an over in the edit target, local transform, the engine's attributes with where an edit of each goes, their role and allowed tokens, its variant sets, the layers holding an opinion on it strongest first), the prims under one (`/` for the root's, prims whose payloads aren't loaded among them) |
| `prim.setTransform {prim, translate?, rotate?, scale?, matrix?}` | `transform <prim> <x> <y> <z>` | author a local transform; rotate in degrees, X then Y then Z; the matrix column-major |
| `prim.setVisible {prim, visible}` | `visible <prim> on\|off` | author visibility |
| `prim.setAttribute {prim, name, value}` | `attr <prim> <name> <value>` | author an attribute the engine reads where its strongest opinion is; the console's value is JSON, or a string |
| `prim.clearAttribute {prim, name}` | `clear <prim> <name>` | remove an attribute's strongest opinion, so the next weaker one or the schema's fallback shows: from the edits layer or a referenced file, or, below the edits layer, as a clear there that Apply carries out; refused when none authors it |
| `prim.setVariant {prim, set, variant}` | `variant <prim> <set> <variant>` | select a variant, in the edit target |
| `scene.find {text, limit?}` | `find <text>` | the loaded prims whose name or type holds the text, case ignored: `{paths, total}`; no payload is opened, an instance's children aren't searched |
| `scene.filter {text}` | `filter <text>` | set the Scene pane's filter to what `scene.find` finds; empty shows the whole tree. The `editor` record has `filter` and `filterMatches` |
| `camera.add {name, transform?}` | `camera-add <name>` | add `/Cameras/<name>` (a name made a USD identifier) where the 3D View's camera is, or at `transform` (4 rows of 4, as USD writes a matrix, the stage's frame and units); a camera of that name gets the new transform; answers `{path}` |
| `camera.remove {camera}` | `camera-remove <camera>` | remove a camera, by path or by its name under `/Cameras`, from the scene's own layers; refused for one a reference or payload brings |
| `selection.set {prim}` | `select <prim>` | select; answers what was selected |
| `edit.undo`, `edit.redo` | `undo`, `redo` | answer the edit undone or redone |
| `viewpane.reconnect` | `view-reconnect` | start a new view in the 3D View pane, stopping the one there is, at the camera of the last frame |
| `viewpane.disconnect` | `view-disconnect` | stop the 3D View pane's view and start none until `viewpane.reconnect`; the last frame stays, dimmed |
| `viewpane.resize {width, height}` | `view-resize <w> <h>` | the size the view renders at, in pixels, for a script; `0 0` follows the pane again |
| `editor.tool {tool?}` | `tool [select\|translate\|rotate\|scale]` | the gizmo tool the 3D View draws; without one answers it |
| `assets.repack {ids}` | `repack <asset>...` | has the asset server pack the assets again, though their cache is up to date |
| `assets.view {active?, failed?, changed?, packed?, cached?, text?, tab?, select?, details?, detailsHeight?, cacheOffset?}` | `assets-view key=value,...` | sets what the Assets pane shows as its tabs, chips, filter, details button and splitter do, and selects an asset for its steps (an id the editor has heard of; empty clears); answers the `assetserver` record |
| `assetbrowser.view {select?, filter?, types?, details?, detailsHeight?}` | `assetbrowser-view key=value,...` | sets what the Asset Browser shows: selects a file, its folders opened (empty clears), filters by name (`*` any run, a slash matches the whole path), shows only some types (`[]` all), opens or closes the details, their height as the splitter sets it (0 their first); answers the `assetbrowser` record |
| `editor.debugWindow {name, open}` | | opens or closes one of the 3D View's debugging windows, as its Windows button does |
| `tests.list` | `tests` | the tests the asset catalog lists, each with its state (idle, queued, running, or its last result's) |
| `tests.run {names?}` | `test-run [name...]` | runs tests in the 3D View's view, one after another, every one listed without names; answers once they are queued. Refused while a run is under way or the scene open has layers not saved |
| `tests.stop` | `test-stop` | ends the run: the test running ends as stopped, no more run |
| `tests.result {name}` | | a test's last result: its verdict, every check with its expected and actual value, its screenshots, when it finished |
| `tests.view {select?, details?, detailsHeight?}` | `tests-view <name>\|none` | sets what the Tests pane shows: the test selected, the details under the list and their height; answers the `tests` record |
| `editor.console {line}` | | runs a console line as the Console pane's command line does; its answer is logged (`ConsoleAnswered`), not returned |
| `console.view {editor?, view?, asset?, info?, warnings?, errors?, connections?, text?, follow?, details?, detailsHeight?, select?, copy?}` | `console-view key=value,...` | sets what the Console pane shows as its chips, filter, details button and splitter do, selects rows (`[first, last]`, negative from the last) and copies them (`lines`, `json`); the pane does it at its next frame |

The edits, `selection.set`, `prim.load` and undo and redo answer `{queued: true, loading}` instead when the stage is busy or the prim is inside
a payload not loaded: the call is made once the stage is back, and the log says how it went. While the stage is busy, `prim.get`,
`prim.children` and `scene.find` fail saying so, and `scene.pending` answers the opinions as the editor last read them. An edit's autosave of a
scene's own layer starts on the stage's thread once the frame's calls are answered, so an edit's answer reads the stage as the edit left it.

The shell adds `app.window`, `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`, `app.history.forward` and
`introspect.record` (`record <name> <file>`), as every tool has them.

Records: `editor` (scene, its edits layer and the scene the views open (`editsLayer`, `viewScene`), the opinions not applied (`pending`) and stale (`stale`),
open, what runs on the stage's thread and for how long (`busy`, `busyMs`), the calls queued, layers with dirty, edit target, whether each is in the layer
stack and which is the edits layer (`edits`), its nesting (`depth`, `parent`) and the opinions Apply moves into it (`pending`), autosave, selection, history
depth, saves, views attached with the selections and previews sent and the selections and gizmo releases received), `history` (each entry's kind, prim, layer
and path in it, the attribute or variant set, before and after; an apply's or a discard's opinions and layers written), and `viewpane`: the pane's view
(state, pid, how the last one ended, its last line if it never attached, the starts, its log), the shared frames (generation, bytes, largest size), the frame
shown (its seq, frame, size, camera, the input it took, the mouse cursor the view's ImGui asks for and whether it wants text), frames shown, skipped and
refused (a size that doesn't fit the shared frames, logged once as `ViewFrameRefused`), `displayRate` (the refresh rate of the pane's
display, which the view caps its frames at with `view.vsync` on), input events sent, the pane's size and a size fixed by
`viewpane.resize`, and the camera a new view starts at; `hostedview` (what the editor sets and reads of the 3D View's view: its pid, the tool, its windows
open, the scene's cameras it lists (`cameras`, while the Camera pane is shown), its status, the calls sent and failed), `assetbrowser` (the Asset Browser:
`connected`, the catalog's `generation` heard of, `walked`, `changesHeard`, the `roots` with their files, the folders `open` and whether each listing is
`current`, the `selected` file and its `entry` (type, state, default prim, kind), the `filter` and its `matches`, `typesSeen` and `typesShown`, `details`, `detailsHeight` and
`error`), `assetserver` (the link to the asset server: connected, pid, `startedPid` when the editor started it and
`startError` when that failed, tasks running and queued, packer runs, repacks asked for; the assets heard of by kind (`byKind`: active, failed, changed,
packed, cached), the steps received on `asset.activity`, the newest `seq` and the record's; `pane`: the tab, the kinds shown, the filter, the selected asset,
the details and their height, the rows shown, `cacheOffset`; `cachePage`: the Cache tab's page as last answered, total, matched, offset,
entries and generation; `cacheEntry`: the selected asset's file and whether the cache has it; `callErrors`: the calls the server failed, by
call (a record's name, `cache page`, `cache entry`), each asked again after 30 s), `console` (the Console pane's lines kept, the editor's events it missed, the commands run, its subscriptions to
the hosted view and the asset server, and `pane`: the chips and filter, follow, whether the details are open and their height, the rows shown and selected,
the selected events and the last copy), `heuristics` (the scene's LOD heuristics as the LOD and Streaming panes list them, and how long reading them took) and
`tests` (the Tests pane: whether the catalog's tests are `listed`, each test's `state` and its last result's checks, failed, known, fixed, time and
`finishedNs`; `run`: whether one is `active`, the `queue`, the test running and its step, what the next waits for (`waitingFor`), the `size` it renders
at, the view's pid, its `counts`; the `selected` test, `details` and `detailsHeight`; the topic `tests.changed` tells a subscriber `{name, state}` as a
test starts and finishes, `{running: true, queued}` as a run starts and `{running: false}` as it ends, the tests left queued back at their last
verdict), `processes` (the Processes pane's rows: each process's kind, pid, label, state and why it doesn't run, name, uptime, `cpuPercent`, `residentBytes`,
`gpuPercent`, `vramBytes`, `gttBytes`, a packer's `parent`, `program` and `runningMs`; the machine's; how many samples were taken and the last one's time,
`sampleMs`). How the pane keeps up is in the profiler's records (`zones`, `plots`): the zone `ViewUpload`, and the plots `3D View frame interval ms` and
`3D View input to frame ms`. The editor's frame is zones too: `EditorUpdate` with a zone per thing it polls (`SessionUpdate`, `ViewsUpdate`, `ViewPaneUpdate`,
`TestsUpdate`, `ControlsUpdate`, `AssetsUpdate` (the Asset Browser's update in it), `ConsoleUpdate`, `ProcessesUpdate`), and `EditorDraw` with `EditorToolbar` and a zone
per pane (`PaneScene`, `PaneAssets`, `PaneAssetBrowser`,
…), inside the shell's (`src/appshell/README.md`). The editor idles as every tool in the shell does (`src/appshell/README.md`, "Idle"); it asks for frames at
the display's rate for 100 ms after each new frame from its view and while the stage works (`Tool::wantsFrame`), so a view rendering 10 frames a second or
more is shown at the display's rate, a view capped at that rate (`view.vsync`) included, and an idle one costs the editor a few frames a second. The Processes pane marks the editor's row and the view's `idle` while they idle.

```sh
./ngen-cli introspect call editor prim.setTransform '{"prim": "/World/Cube", "translate": [0, 3, 0]}'
./ngen-cli introspect call editor edit.undo
./ngen-cli introspect get editor editor
```

The log (category `Editor`): `EditsLayerMade`, `EditorSceneOpened` (with its edits layer), `PayloadLoaded` and `PayloadUnloaded` (each with its time),
`EditQueued`, `EditAuthored`, `EditUndone`, `EditRedone` (each with its kind and its time, `ms`, of which `captureMs` the undo snapshots), `LayerSaved` (with
its time), `EditsApplied` and `EditsDiscarded` (the opinions, the layers written, the time), `LayersSaved` (saved on the stage's thread, with its time),
`AutosaveChanged`, `SelectionChanged`, `ViewConnected`, `ViewSubscribed`, `ViewDetached`, `ToolChanged`, `AssetServerConnected`, `RepackRequested`,
`ConsoleCommand` (a line run from the Console, `> line`), `ConsoleAnswered` (its answer; an error when it failed; both with the command's number, `command`);
warnings `EditFailed`, `ApplyFailed` (the field that would compose differently, or the opinion that can't move), `DiscardFailed`, `SaveFailed`,
`QueuedCallFailed`, `ViewUnreachable`, `ViewSubscribeFailed`, `ViewSelectFailed`, `ViewSelectionRefused`, `ViewReleaseInvalid`, `ViewReleaseRefused`,
`ViewPreviewFailed`, `AssetServerLost` (with its `reason`: the server closed the connection, or the editor did and why),
`AssetServerCallFailed` (a call to the asset server failed: logged once until it answers again,
`AssetServerCallAnswered`, and asked again after 30 s), `RepackFailed`; errors `EditorSceneOpenFailed`, `LayerSaveFailed`, `AssetServerStartFailed` (no asset server runs in
the directory and the editor can't start one), and OpenUSD's own (`UsdError`, `UsdWarning`, `UsdFatalError`, and `UsdStatus`, its status messages); the
warning `AssetActivityRefused` (the asset server refused `asset.activity` and `asset.catalog.changed`). The 3D View pane adds `ViewStarted`, `HostedViewAttached`, `ViewStopRequested`,
`ViewKilled`, `ViewStopped` (a warning when the view ended badly), the warning `ViewCallFailed` (a call to a view failed), and the errors `ViewStartFailed`
and `ViewTextureFailed`. The view's side is `RpcSubscribed` (category `Engine`) and `LocalOpinionsDropped` (category `Scene`), its `notices` record and
`rpc.subscriptions`.

## The panes

![Three of the editor's panes: the Console with the editor's, the view's and the asset server's log lines merged by time, filtered to a castle tile, and one line's fields below; the Assets pane with the asset server's assets, newest first, each with its state, last pack and client; and the Processes pane with the editor, its view and the asset server, each with its CPU, memory and GPU](../../screenshots/editor_panes.png)

**Where the editor stops and the view starts.** Inside the 3D View's frame is the running engine, for debugging; everything outside it is the
editor, which edits the scene and manages the project. The frame and the view's line in the pane are in the view's colour (teal), and the
hosted view draws its windows in a darker style of its own; it draws no menu bar or status bar, and takes no window shortcut: what acts on the
view is on the 3D View pane's own line (its windows, overlays and view mode), its status is on that line, and the editor owns
the shortcuts. The view keeps what acts on the picture: flying, picking, the gizmos' drags and the debug views (1 to 5).

- **Menu bar**: File (Open, Save, Apply edits, Discard edits, Autosave, Quit), Edit (Undo, Redo, Deselect, Frame Selected, Frame Scene), Window (every pane, and Reset
  Layout). It holds what the editor does; what the view does is on the 3D View's line.
- **Toolbar**: back and forward through the selections (the shell's arrows, Alt+Left and Alt+Right), the gizmo tool (Select, Move, Rotate, Scale, as icon
  buttons with their names as tooltips; the tool in use drawn pressed), Undo, Redo, Save, a chip counting the edits not applied (a click opens Changes), the
  scene and its edit target when that isn't the edits layer (or what runs on the stage's thread), and the views attached (hover for each); at the right, the
  asset server: a dim chip while idle, `packing N · M queued` in the changed colour while it packs, red while the editor isn't connected (hover for its pid,
  port and packer runs; a click opens Assets). The panes open and close from the Window menu. Ctrl+S, Ctrl+Z, Ctrl+Y and Esc work while no field has the
  keyboard.
- **3D View**: the hosted view's newest frame, framed in its colour. Its line, the view's toolbar: three icon buttons, each a popup, then the view's pid
  (hover for the frame's size and number), its numbers as its own status bar has them (`view.status`: frame rate and time, GPU time, triangles drawn of the
  scene's, the camera's speed, CPU and GPU memory, its assets with those in flight and failed), each opening the view's window that shows it in full
  (Performance, Culling, Camera, Memory, Assets) and dropped from the right behind `...` when the pane is narrow, and, at the right, *Disconnect* (a plug
  pulled from its socket) while a view runs or starts, *Reconnect* (a circular arrow) once none does. **Windows** (two windows): the view's debugging windows
  by the menu they are in there (`view.ui.windows`), ticked while open, drawn in its frame. **Overlays** (stacked layers): the cvars that switch what the view
  draws over the picture, under Scene (guides, proxies), Helpers (grid, origin, gizmos, bounds, cull results, cascade frusta), LOD and Streaming (the tools'
  labels, heuristics and radii) and Frame (the budget, the G-buffer and shadow strips), each with its description as the tooltip, and *Defaults*. **View
  Mode** (a half-lit sphere): `render.view.mode` and `render.view.debug` by their choices' labels (the `labels` `cvar.get` gives an enum cvar), anti-aliasing
  and the depth prepass. A button is drawn pressed while a window is open, or an overlay or the shading is not its default. The editor reads every cvar of the
  view twice a second (`cvar.get`) and sets them with `cvar.set`; the icons are `uiwidgets::Icon`, drawn as shapes. The mouse over the image and the keys
  while the pane has focus go to the view: fly with the right button and WASD, click to pick, the gizmos. A size fixed by `viewpane.resize` is fitted into the
  pane, its aspect kept.
- **Scene**: a filter line over the prim tree (`scene.filter`: the matches and the prims above them, opened down to them, those above
  dimmed). The tree is a table, a prim a row: its kind's icon in its kind's colour (groups, geometry, point instancers, shading, lights,
  cameras, LOD heuristics), its name, its children's count while closed, and chips for its composition: `inst` (an instance), `ref`
  (references), `var` (variant sets), `over` (the edit target overrides it). On the right, a payload icon on a prim with payloads (dim until
  they are loaded; a click loads or unloads them) and an eye on an imageable prim (closed while hidden; a click shows or hides it). A prim not
  shown is dimmed. The Type column is hidden at first; the header's right-click menu shows it, and a row's tooltip has its path and type. A
  row's right-click menu: Select, Frame, Select Parent, Hide or Show, Load or Unload Payloads, Copy Path. Only expanded prims are read from
  the stage, and only again when it changed, so a large scene costs what is open, and a frame with nothing changed reads nothing from USD. A
  selection from a view or an agent opens the tree down to it. A run of 64 or more closed siblings is drawn only where it is in sight
  (`ImGuiListClipper`, a clipper per run; open nodes are drawn whole, so the tree keeps its lines), so a prim with thousands of children
  costs what a screenful does; a new selection's row is drawn wherever it is, so the tree scrolls to it.
- **Properties**: a header (the kind's icon, the name, the path as links selecting each prim above it, the type, the children's count, the
  composition's chips), then sections that fold: Transform (translate, rotate and scale as X, Y and Z fields marked in the gizmo's axis
  colours; a field is authored as one edit when it is let go, and the views show it as it is dragged), Display (visibility), Variants (a list
  per variant set), a section per namespace of the attributes the engine reads (`inputs:`, `lod:`, `streaming:`, the rest as Attributes,
  each row named without it), and Composition (the layers holding an opinion on the prim, strongest first, the edit target marked). An
  attribute's value is bright when authored and dim when it is the schema's fallback (a `fallback` chip); a chip names where the value comes
  from: `edit` (the edits layer: not applied yet), the layer's file name (an edit goes to the edits layer), or a referenced file's (an edit
  goes there); a button removes the opinion (`prim.clearAttribute`). Numbers and vectors
  are drag fields, a colour a swatch with its numbers, a token with allowed values a list, a bool a checkbox, anything else text (JSON; a
  string bare) authored on Enter; a long array is shown by its length. A drag or a pick is authored once it is let go, as one edit.
- **Changes**: the edits not applied. A header with their count, *Apply* (in the accent) and *Discard*, and the files Apply writes; then a
  row per prim, its kind's icon, its name (a click selects it, right-click for Select, Discard its changes, Copy path), and under it a row
  per change: the field as Properties names it (`variant shape`), and under that the value it hides, an arrow and the new value, formatted
  as Properties shows values; a `cleared` chip for a clear, the destination file as a chip, and a button discarding the change (the prim's
  row has one for all of its). Changes on prims the scene no longer has are in a folded *Stale* section with a broken-link icon. Empty, the
  pane says where edits land. They stay across runs: the edits layer is a file, so an editor that quit before saving opens with them,
  though its history starts empty. A tab beside Layers.
- **Layers**: the layer stack strongest first, nested as the layers sublayer each other (a guide to the parent; the scene's root at the
  edits layer's depth), a row per layer: its icon (the edits layer's a sheet with a pencil, in the changed colour), its file name, a dot
  while unsaved, chips `scene` (the scene's root) and `N pending` (the changes Apply moves into it; a click shows only those in Changes),
  the edit target's icon, and a save button on an unsaved layer that saves that file only. The row's tooltip has its identifier, its parent
  and what it is; right-click for Set as edit target, Save, Show its changes and Copy path. Files outside the stack an attribute edit wrote
  to are under *Referenced files edited*. Composition names the edits layer *edits layer*.
- **History**: the edits, oldest first; undone ones greyed until a new edit drops them.

### The tools

Every tool that changes the scene or manages the project is a pane of the editor; the view keeps the windows that show what the runtime does.

- **LOD** and **Streaming**: the scene's LOD heuristics in what is loaded (`EditorStage::heuristics`), the streaming domain's in Streaming,
  the rest in LOD. One row per place a heuristic is authored, however many placements reach it (an instanced asset's is one row, `xN`): the
  root naming it (a click selects it), its type, its values side by side (thresholds, blend thresholds, a streaming heuristic's load and
  unload radii, the projection) and the file it is authored in. Only the rows in sight are drawn (`ImGuiListClipper`, rows of one line), so
  a world's thousands cost what a screenful does. A value is authored on Enter, where the heuristic is authored, as `prim.setAttribute`: one edit
  in the history, and every placement of the asset takes it once the layer is repacked (no preview). Heuristics inside payloads not loaded
  are listed once the Scene pane loads them. The list is read on the stage's thread after an open or a load (250 ms on the stream world, so
  the main thread never reads every prim); an edit reads again only the values at or under its prim, and a variant selection, which may change
  which heuristics there are, the whole list when it is next shown.
- **Camera**: the 3D View's main camera (its pose, edited when a field is let go; Copy as flag), Frame scene and Frame selected, follow
  ground and the debug camera (their cvars): `view.camera.*` and `cvar.*` on the hosted view (`ViewControls`), as the view's own Camera
  window does. Then the scene's cameras, as the view lists them (`view.camera.list`, every 2 s while the pane is shown): *Use* goes to one,
  *x* removes it (`camera.remove`, the error shown under the list when refused), and a name with *Add current* adds the 3D View's camera
  (`camera.add`).
- **Assets**: the asset server in the editor's directory (`EditorAssets`, found in `.ngen-discovery`, connected again when it restarts), as it
  works. The editor names itself (`asset.hello`), subscribes to `asset.activity`, then reads the server's `assets` record once; from then on
  each step an asset takes there reaches the pane as it happens (`src/asset/README.md`, "Each asset's steps"). Its line: the server (pid,
  port, packing or idle, the USD files the catalog has still to read, packer runs: its `status`) and a chip per connected client that named itself, with the assets it received and those
  waiting to stream to it (its `clients`, both read twice a second). Two tabs:
  - **Activity**: every asset the server has been asked for since it started, one row each, newest step first: its id (a sub-asset's file dim before its
    `#path`), its state as a chip (in progress in blue, sent and packed green, from the cache and held grey, failed red, changed amber), its last pack
    (`packed 62 ms`, `from cache`, `failed`), its client, its size and how long ago. A row that took a step in the last second is tinted, fading; the order
    holds while the mouse is over the list, so a row doesn't move from under a click, and assets new since go on top. The order, the counts and the rows are
    made again only when an asset takes a step or the filters change (`EditorAssets::generation`), not each frame. Chips with counts show or hide each kind
    (in progress, failed, changed, packed, from the cache); a filter matches ids, case ignored. A right click repacks an asset or copies its id.
  - **Cache**: the packed files, 500 a page sorted by id (`asset.cache`, the server filtering by the pane's text; *Previous* and *Next* move
    a page, `assets.view`'s `cacheOffset` too), each with its packer, size, inputs and sub-assets, and how many the text lets through of
    how many there are. The page is asked for again every two seconds while shown, and at once when the text or the page changes; the
    server answers `unchanged` when its cache didn't change. A cache of a large world holds over a hundred thousand files, too many to
    read whole: the editor asked for all of them every two seconds once, which took the server seconds a time and dropped the connection.

  A selected asset's details sit under a splitter, as the Console's: its state and packer, *Repack* and *Copy id*, its packed file's size and
  the files it was packed from (its file's cache entry, `asset.cache` by id), and its last 32 steps, newest first, each with its time, client, request and what it says
  (the packer, the time and hash, the bytes, the error, the files changed). The server's log is in the Console. A repack is a forced
  `asset.request` holding the asset's last hash, so no bytes come back to the editor; every client holding the asset is sent it if it changed.
  The view keeps its Assets window, on its own client's requests.
- **Asset Browser**: the asset catalog the asset server keeps (`src/asset/README.md`, "The asset catalog"): every file under the roots `pack.cpp` names,
  before anything asks for it (`AssetBrowser`). A tree of the roots, each folder with the files under it, each file with its type as a chip (a pack rule's
  name, or `none`), a USD file's state (`reading` until `ngen-scanner-usd` has read it, `unreadable` with why) and its size. A folder is asked for
  (`asset.catalog.dir`) when it is opened; a filter (`*` any run; with a slash the whole path) lists the first 500 matches (`asset.catalog`) in place of the
  tree; a chip per type seen shows or hides its files. The selected file's details sit under the tree, below a splitter as the Console's (dragged to resize them, a double click for their first height;
  the toolbar's details button opens and closes them, their cross closes them; selecting a file leaves them as they are, and whether they are shown is kept in the layout file, as the Assets and Console panes' are): its type, size and time, and a USD layer's doc,
  default prim, the kind it authors on it, up axis, units, and the sublayers, references and payloads it names, each a link that selects that file (its
  folders opened, the tree scrolled to it; a click in the tree leaves the tree where it is). *Open*, or a double click on a USD file's row, opens it as the editor's scene (`EditorSession::open`, as `scene.open` and File > Open);
  another file is only shown. It reads on `EditorAssets`' connection (`EditorAssets::call`, its answers given on the main thread) and subscribes to
  `asset.catalog.changed`: at any change, everything shown (the folders open, the selection, the filter's matches) is asked for again while the
  pane is shown, an answer counting only when its generation is the change's or later, and everything at a new connection. While the server
  reads USD files, a change comes a few times a second, and each folder's listing is a range of the server's sorted catalog. The answers are
  read into rows once, and only the rows in view are drawn, so a folder of thousands of files costs what a screenful does. Selecting a USD file the server hasn't read yet has it read next.
- **Console**: the log of the editor (read from its ring), the hosted view and the asset server (each subscribed to with `log.subscribe`, again after a
  restart from the last event received) as one list in time order (`EditorConsole`, 20,000 lines kept). The toolbar's chips show or hide a process's lines
  (each in its colour, with its pid, dim while not connected), each severity's (with their counts), and the connection events (`RpcConnected`,
  `RpcDisconnected`: hidden unless on, since every call an agent makes adds a pair); a filter matches text, category, type, name and a command's answer, case
  ignored; Follow keeps to the newest line (scrolling up or a click on a row stops it, scrolling back to the bottom starts it again, and a button over the
  list's bottom counts the lines that came since), Details opens or closes the details under the list, Clear empties the list. The lines are monospace rows
  with aligned columns: the time, the process in its colour, a mark for a warning or an error, the type, the text. A command is `> line` in the accent with
  its answer under it (a long JSON answer indented over up to 20 rows, an error in red), marked as its answer is. Rows select as in a text view (drag,
  Shift-click; Ctrl+C or the right click's menu copies them as shown, or the events as JSON); the details under the list, in a framed panel below a splitter,
  show one selected line's time with the date, process, severity, category and type, name and fields (with a hint while nothing is selected, so a click never
  moves the list); dragging the splitter resizes the panel (the list keeps four rows), a double click gives it its first height, its cross closes it. Under
  that a command line (`>`) runs the editor's console commands, as a `--script` line does: Tab completes a command's name, a list over the line names those
  that match and the method each calls, Up and Down go through those run, Escape clears it; the line and its answer are logged, so they are in the list and in
  `ngen-cli introspect log`. `console.view` sets the chips and the filter, selects rows and copies them, for an agent. The view's console commands are not
  reachable from it: the view has no method that runs one.
- **Processes**: what runs of ngen around the editor, and what each costs (`EditorProcesses`). Its line is the machine's: CPU as cores' worth busy of the
  cores there are, memory in use, the GPU's busy percentage, VRAM and GTT used of their size. Then a row per process: the program in its kind's colour (the
  view teal, the asset server and its packers violet) with its label (the view's scene, the server's variant, a packer's asset; in full in the tooltip, with
  the server's packer runs and their CPU time), pid, state as a chip (running, starting, not running, disconnected, restarting, exited, failed to start, not
  started; a packer's time so far), uptime, CPU % and GPU % each with a minute of history as a graph, resident memory, and GPU memory (VRAM and GTT, split in
  the tooltip). The editor, its 3D View's view and the asset server are listed when they don't run, dimmed, with why: the view's exit (a crash's signal),
  *disconnected by the editor*, its start's error or the asset server it waits for, the asset server's connection error. The processes the asset server runs (its
  packers, a run of `ngen-scanner-usd`) sit under it while they are alive at a sample: the OS lists the server's children as the sample is taken
  (`procstat::children`), each named by its program and labelled by the server's `status` record's `packers` when that has heard of it; one
  that lives less than half a second shows in one sample or none, its CPU since it started (`src/procstat/README.md`). Every other process with an endpoint in the directory's `.ngen-discovery` (ngen-code, ngen-introspect)
  is listed while it runs. A click on the view's row focuses the 3D View, on the asset server's opens Assets; a right click copies a pid.

  The numbers are read from outside, by pid (`src/procstat/README.md`): a process does nothing for them, so one that hangs is measured the
  same. CPU % is per core (one core busy is 100%). The editor's main thread gathers what it knows (the view's process, the asset server's
  status) and a background job (`ProcessSample`, on one of the editor's two job workers) lists the endpoints and samples, about a
  millisecond every half second; the pane shows the last sample.
- **Tests**: the engine's tests (`src/testrunner/README.md`), each `expect.json` the asset catalog lists (`asset.catalog {match: "expect.json"}` on
  `EditorAssets`' connection, asked again at most once a second after `asset.catalog.changed`), with each one's last result: its verdict in its colour, its
  checks, those failed and known, its time (`EditorTests`). *Run all*, *Run* for the selected test or a double click on its row run them in the 3D View's
  view, as `ngen-test` runs them in a headless one: a `TestRun` at a time, moved on in the editor's frame (`TestsUpdate`, after the 3D View's update),
  over an `EditorTestLink`. The link's calls and the view's log go over a connection of its own to the view (`RpcTestLink`); the open goes through the
  editor, so the stage and the view agree: the session opens the test's scene (`EditorSession::open`), and the view opens it through its edits layer at
  the test's camera (`ViewPane::openScene`). A test scene whose edits layer holds opinions is refused, naming the scene and how many: Apply or Discard
  them first (they would change what the test sees); and a run doesn't start while the scene open has layers not saved, which opening a test's scene
  would drop. The edits of the scene open before stay in its edits layer's file. For the run the view renders at `ngen-test`'s size, 2560 by 1440
  (`viewpane.resize`), the first test starting once a frame of that size is shown, and at the size it had after. A test that times out, ends the view or is
  stopped before its scene was ready has the view started again without a scene (`ViewPane::restartWithoutScene`): `broken_outside_reference` hangs the
  view's scene thread, and would hang the next view started with it. The editor keeps its scene: opening it again, or *Reconnect*, brings it back to the
view (each open is a new one, counted by `EditorSession::openRevision`, the same scene again among them). *Stop* ends the test running as stopped and runs no more. The scene open after a run
  is the last test's. The results are kept in `.ngen-editor/tests/results.json` and read at the start; each test's screenshots in
  `.ngen-editor/tests/<name>/`, the one a screenshot replaces moved to `previous/` under it as the screenshot is asked for. The details under the list (a splitter, a cross and the
  toolbar's button, kept in the layout file as the other panes' details) show the selected test's scene, time, known problem and error, its checks (result,
  where, expected, actual, a known check's problem in its tooltip) and its screenshots, this run's beside the run before's, each PNG read by a background
  job (`TestScreenshotRead`) when the details first show it. The editor's log has a test's events (category `Test`: `TestsListed` as a run starts,
  `TestStarted`, `TestPassed`, `TestFailed`, `TestTimedOut`, `TestKnown`, `TestFixed`, each check's `TestCheckFailed`, `TestCheckKnown` and
  `TestCheckFixed`, `TestStopped`, `TestRefused`, `ViewRestarted`, `TestsRun` at the end); the view's are the view's.

The layout is kept in `.ngen-editor/layout.ini` (or `--layout=PATH`; none for a `--script` or `--frames` run). Headless:
`SDL_VIDEODRIVER=offscreen ngen-editor <scene> --script=<file>` with `screenshot` and `record` lines.

## Known gaps

- The Processes pane lists the processes of the editor's directory; another directory's asset server or editor isn't there. GPU numbers
  come from the amdgpu and other DRM drivers' per-client counters (`fdinfo`); on a driver without them the GPU columns say `no GPU`.

- Transforms, visibility, the engine's attributes and variant selections only. Creating, removing and referencing prims, display colour, and
  muting and adding layers aren't there yet.
- Layers changed on disk by someone else while the editor has them open aren't reloaded.
- One editor per scene: two editors on one scene share its edits layer and write over each other's.
- Apply moves properties (every field of them), prim fields and variant selections; variant sets authored in the edits layer are refused
  (the editor makes none).
- The LOD and Streaming panes list the heuristics in what the editor has loaded, not in what the view streams.
- File > Open takes a typed path; the Asset Browser opens a USD layer from the asset catalog, and only what is under its roots.
- A drag isn't shown in other views until it is released and saved.
