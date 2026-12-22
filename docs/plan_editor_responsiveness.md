# The editor responsive on a large world

**Status. Landed.** 2026-12-22, as asked (items 1, 2(a) and 3 of the measurement). Recorded in
[ADR 102](adr/0102_editor_stage_loads_nothing_and_works_on_its_own_thread.md). Item 4, the view's side of an edit, is
[plan_view_incremental_repack.md](plan_view_incremental_repack.md).

## Current state

Measured on the stream world (`assets/streamtest-world/world/root.usda`, release, AMD Radeon 890M), 2026-12-22:

- `EditorStage::open` calls `UsdStage::Open(path)`, which loads every payload: 22,259 ms and 16.5 GB, in `EditorTool::start`, so the window
  shows nothing until it returns. Destroying that stage at exit takes seconds more.
- An edit costs the editor 0.8 ms to author with its undo snapshots, and 7.7 ms to save `root.usda`.
- The view shows it about 1.1 s later: the asset server's settle (100 ms), the repack (85 ms), the view's compose of every layer pack (124
  ms) and a placement pass over every placement (673 ms), because `WorldComposer::addPack` drops every kept content when a pack changes.
- The panes read the stage every frame: the Scene tree's expanded rows (`children`, with `ComputeVisibility` per row), and Properties'
  transform, attributes and variant sets.
- The view's own start is fine: `SceneReady` 4.3 s after start, drawing throughout.

## Scope

**In**

- The editor opens with no payload loaded, on a background thread.
- Payloads load and unload per prim from the Scene tree, on a background thread; a selection or edit aimed inside an unloaded payload loads it
  and is applied once loaded.
- The panes read the stage only when it changed.
- Transform edits show in the attached views at once, as a local opinion the repacked layer replaces.

**Out**

- The view's compose and placement after a repack: [plan_view_incremental_repack.md](plan_view_incremental_repack.md).
- A visibility preview: the view keeps no local visibility opinion; visibility arrives with the repack.
- The asset server's settle (100 ms): kept, so a file written in several steps is read once.

## Decisions

1. **The editor's stage opens with `UsdStage::LoadNone`** (asked for, 2026-12-22). What is inside a payload is loaded when asked for.
2. **Background work owns the stage while it runs** (open, load, unload): `EditorStage` hands its `UsdStage` to the worker and takes it back
   when the work is done, on the main thread. Every reader sees no stage meanwhile, so nothing can read it while USD changes it; the panes
   draw what they cached, disabled. No lock, because nothing reads concurrently.
3. **An edit addressed while the stage is busy or inside an unloaded payload is queued**, not refused: the RPC answers
   `{queued: true, loading}`, the edit runs when the load is done, and its result is logged (`EditAuthored` or `EditFailed`).
4. **Previews are the view's local opinions** (`view.editor.preview {prim, matrix}`), the same opinion a gizmo drag makes, dropped by the next
   changed layer pack. The saved layer stays the only authority: a view that misses a preview shows the edit when the layer arrives.

## Steps

1. `EditorStage`: `open` with `LoadNone`; `beginOpen(path)`, `beginLoad(path, load)`, `poll()` (on the main thread: takes the stage back, says
   what finished), `busy()` (what runs); `EditorPrim::payload` and `loaded`; `unloadedPayloadAt(path)`, the nearest prim at or above a path
   with an unloaded payload.
2. `EditorSession`: `open` begins; `update()` polls, logs `EditorSceneOpened` / `PayloadLoaded`, and runs the queued calls; `load(path,
   on)`; the edit methods and `select` queue when busy or inside an unloaded payload (`EditQueued`); `lastQueued()` for the RPC answer;
   `takePreviews()`, the transforms its edits, undos and redos set.
3. `EditorTool::update` returns `Starting` while the scene opens.
4. `EditorPanes`: a cache of the tree's children and the selected prim's properties, read again when `EditorStage::revision()` moves; a
   Load/Unload button on payload prims; "Opening …" / "Loading …" over disabled panes while busy; a dragged transform field sends previews.
5. `EditorViews::update` sends previews (`view.editor.preview`) to every attached view; `ViewScene::setLocalTransform` takes them in the view.
6. RPC: `prim.load {prim, load}` and console `load <prim> on|off`; the `editor` record gains `busy`, `queued`; `prim.get` and
   `prim.children` gain `payload`, `loaded`.
7. READMEs (editor, view), REFERENCE.md, GLOSSARY.md if a term appears.

## Visibility

- **RPC**: `prim.load`; `scene.open` answers at once and the `editor` record says when it is open; edits answer `{queued, loading}` when
  queued. On the view, `view.editor.preview`.
- **Console**: `load`.
- **Records**: `editor` gains `busy` (what runs, for how long) and `queued`; prims gain `payload` and `loaded`; the view's `editorlink`
  counts `previewsReceived`.
- **Log**: `EditorSceneOpened` (with `ms`), `PayloadLoaded` / `PayloadUnloaded` (with `ms`), `EditQueued`; `EditAuthored` with `ms`.
- **UI**: the Load/Unload button and its tooltip; the busy line over the panes; the 3D View moves while a Properties field is dragged.

## Verification

- Stream world: the editor's `MainLoopStarted` under 300 ms after start, `EditorSceneOpened` under 500 ms, RSS under 1 GB.
- Loading `/World/Regions/R_0_0` from the Scene tree: the editor's frames go on (`app.window` frame time stays under 50 ms during it),
  `PayloadLoaded` names it, its children list.
- `prim.setTransform` on a prim inside an unloaded region answers `queued`, then `PayloadLoaded`, `EditAuthored`, `LayerSaved` follow.
- A transform edit: the view's `editorlink` counts a preview, and its `LocalOpinionsDropped` follows the repack.
- No warnings or errors in either log.

## Where the code differs

- `EditorStage::unloadedPayloadAbove`, not `unloadedPayloadAt`: it answers only for a path with no prim on the stage.
- `prim.load` takes any prim: `UsdStage::Load` loads the payloads at and under it, so a whole region loads at once. The tree's button is on
  prims with payloads.
- Undo and redo are queued too, and a queued selection keeps the selection as it is until it is made, so a view's selection doesn't jump to
  the payload's prim and back.
- USD's default children filter leaves out prims whose payloads aren't loaded; the editor lists them (`childPredicate`), so they can be
  loaded from the tree.
- The stage is let go on the worker when a new scene opens; at exit it is still let go on the main thread.

## Results

On the stream world, release, offscreen (`SDL_VIDEODRIVER=offscreen`, software renderer), 2026-12-22:

- `MainLoopStarted` 32–47 ms after start (22,423 ms before); `EditorSceneOpened` 73 ms, "with no payload loaded"; RSS 196 MB (16.5 GB).
- `prim.load /World/Regions/R_0_0`: `busy` said "loading /World/Regions/R_0_0" while the editor drew frames (134 to 157 over a second, one
  of 102 ms); `PayloadLoaded` in 265 ms; RSS 506 MB after. A tile's level (`.../T_0_0/full`) in 40–49 ms, its 32 children listed after.
- `prim.setTransform` on `.../T_0_0/full/G_0_0` with the tile unloaded answered `{queued: true, loading}`; the log: `EditQueued`,
  `PayloadLoaded` (40 ms), `EditAuthored`, `LayerSaved`.
- A transform of `/World/Regions/R_0_1`: the view's `PlacementsChanged` (11,969 slots moved) 76 ms after `EditAuthored`, from the preview;
  the repack 200 ms later dropped the opinion (`LocalOpinionsDropped`) with 0 slots updated. Undo the same. `editorlink`:
  `previewsReceived` 3, `localOpinionsDropped` 2.
- No warning or error from the editor. The view's `GrowthBehind` warnings at start are its own, as before.

Not checked: the Scene tree's *load* button, the busy line and a dragged Properties field previewing, by a click (the session calls they make
were); the editor's frame time with SDL's GPU renderer (offscreen it is the software renderer's 56 ms).

## Deferred / follow-ups

- A local visibility opinion in the view, for a visibility preview: when visibility edits are frequent enough to need it.
- Telling the asset server of a save directly instead of its file watch: if the 100 ms settle shows up once the view's side is fast.
