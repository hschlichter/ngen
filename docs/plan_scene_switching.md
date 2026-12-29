# Plan: scene switching

**Status. Landed.**

The first of four plans for automated tests of the engine, done on the `test-runner` branch: this one lets a running view open and close
scenes; [plan_asset_scanner.md](plan_asset_scanner.md) scans what is under the asset server's root into a catalog, [plan_test_runner.md](plan_test_runner.md)
runs a test scene's `expect.json` against a view, and [plan_editor_tests.md](plan_editor_tests.md) runs them from the editor through its
hosted view.

## Current state

- **The view starts with or without a scene.** No scene argument is an empty scene (`src/apps/view.cpp:534`); the scene argument goes to
  `ViewScene::open` once, at start-up (`view.cpp:546`).
- **The scene thread can already open a scene again.** `ViewScene::open` posts an `OpenRequest`; `ViewScene::applyOpen`
  (`src/view/viewscene.cpp:509`) starts a new `WorldComposer`, drops every placement (`resetPlacements`), clears the packs held, the streaming
  state and the counters, and for a different scene its session opinions (variants, load rules, local overrides). Nothing but start-up calls
  it: no method or console command reaches it, and opening a second scene has never been exercised. Inferred: what the renderer, the tools
  and the UI hold of the first scene (GPU scene entries, selection, LOD and streaming tool state, gizmo targets) isn't all released.
- **The editor starts without a scene** (`src/apps/editor.cpp:67`) and opens one with `scene.open`; its hosted view **restarts** with each scene
  it opens (`ViewProcess::update`, `src/editor/viewprocess.cpp:153`): a new process, a new device, the asset server connection made again.

## Scope

In:
- `view.scene.open {scene}` and `view.scene.close`, with console commands; any number of times, in any order, in a window, headless or hosted.
- Everything of a scene released when another opens or it closes: the renderer's GPU scene, the tools' and the UI's state of its prims.
- The editor switches its hosted view's scene instead of restarting it.
- Records and a window that say which scene is open, how many times one was, and how long the last open took.

Out:
- Two scenes open at once, or one composed over another.
- Keeping a closed scene's packs for a faster open again: the asset server's cache already holds them.
- What a test is: [plan_test_runner.md](plan_test_runner.md).

## Decisions

1. **`view.scene.open` answers when the scene opened is ready**, or with why it can't be (an id that isn't an asset, a scene that fails to
   open). Rejected: answering at once and leaving the wait to `view.waitReady`, which can't tell the scene before from the one asked for
   without a generation the caller must pass. I lean to answering late because every caller (the editor, the runner, an agent) waits anyway;
   pushback welcome. As built: it is an ordinary ready wait, and no generation is needed. `ViewScene::idle()` is false while a request posted
   isn't applied, and the frame runs the commands before it measures readiness, so the open's own frame is already not ready. A root layer
   that fails is reported as any failed asset, not by the answer.
2. **Closing is opening the empty scene.** `view.scene.close` is `view.scene.open` with no scene: one path, the start-up's.
3. **A scene's state goes with it; the view's settings stay.** Session opinions, selection, LOD hand levels, streaming and tool state of its
   prims go; cvars (purposes, occlusion, view mode), the camera and the windows stay. A caller that needs settings back uses `cvar.reset`.
   The camera stays where it is, as for an edit (locked: see Open questions).
4. **The editor's hosted view follows `scene.open` by `view.scene.open`.** A view that doesn't answer, or has ended, is restarted as today.

## Steps

1. **Packs of the scene before are dropped.** Each open has a generation; a pack, composer result or streaming answer of an earlier one that
   arrives late is dropped and counted (`staleDropped`), not placed (`src/view/viewscene.cpp`, `src/world/worldcomposer.cpp`).
2. **The renderer lets everything go.** The open's removals reach the renderer as `SceneChanges` removals of every mesh, material, texture and
   instance (`src/renderer/renderworld.h`); the GPU scene tables return to the empty scene's counts, and the pools free their ranges
   (`src/renderer/gpuscene*.cpp`).
3. **Tools and UI forget the scene's prims.** A `sceneOpened(id)` hook in `ViewHooks` (`src/view/viewhooks.h`) that `ToolsHooks` and `ViewUI`
   join: selection, the gizmo's target, the LOD and Streaming tools' roots, the instancers and payloads windows.
4. **The methods.** In `src/view/scenecommands.cpp`:
   ```cpp
   // view.scene.open {scene: string}: answers {scene, openMs} when ready, or an error naming why it can't be.
   // view.scene.close: the empty scene; answers when it is in place.
   ```
   Console `scene-open <path>` and `scene-close`; the World window gets the scene's id, Open (a path field) and Close.
5. **The editor switches.** `ViewProcess::update` calls `view.scene.open` on a change of scene and restarts only a view that fails it or has
   ended (`src/editor/viewprocess.cpp`); `ViewProcess` state gains `switching`.
6. **README.** `src/view/README.md` (where opening sits in the scene thread's flow, what an open keeps and drops) and `src/editor/README.md`
   (the hosted view switches).

## Visibility

- Records: `scene` gains `id`, `opens`, `openMs` (the last open, request to ready) and `staleDropped`; `scenethread` its open's generation.
  As built: `scene.scene` and `status.scene` are the open scene's id (they named the start-up's argument); nothing else, since there are no
  generations or stale answers to count.
- Methods and console: `view.scene.open` / `scene-open`, `view.scene.close` / `scene-close`.
- Windows: the World window shows the open scene and opens and closes one; the editor's View pane shows `switching` while its view opens a
  scene. As built: the World window's first line names the open scene, read only; the editor's pane shows the view's frames as they come, and
  the editor's log has `ViewSceneOpenAsked`.

## Verification

- Headless with `--fail-on-validation`: from the empty scene, open each of the 33 test scenes in turn, then close, five times over. After each
  close the `gpuscene` record's tables are the empty scene's (meshes, materials, textures, instance slots), and the asset server's and the
  view's resident memory (the editor's Processes pane, `procstat`) are within 5% of the first round's after the first round. No warning or
  error but those the test scenes' docs name.
- A scene opened after another gives the same `render`, `culling` and `streaming` values its doc states as a fresh view does, for
  `composition_variants`, `lod_streaming_root`, `streaming_cells`, `culling_occlusion` and `material_failures`.
- `staleDropped` is above zero after opening `streaming_cells` and switching away before it is ready, and nothing of it is drawn.
- The editor opens three scenes in turn and its View pane's view keeps one pid; `viewpane.reconnect` still restarts it.

## Outcome

Built lean. A first build followed the steps and was about 550 lines: generations in the snapshot, readiness and waiters, stale answers
tracked and dropped, a `sceneOpened` hook for the tools and the UI, the frame forgetting the scene, the slot lists trimmed, the discovery
label rewritten, and the editor waiting for the open's answer. Most of it repeated what the view already does for an edit or a level that
unloads, so it was replaced by about 80 lines:
- **The methods** call the start-up's `ViewScene::open` and wait for ready as `view.waitReady` does (decision 1).
- **Steps 1 and 3 weren't needed.** An answer for the scene before arrives as a level's that unloaded before its answer came: no placement
  names it, so the renderer never gets it, and a mesh pack is released by the placement pass (`ReleaseUnusedPacks`); a material or texture pack
  stays held on the CPU until the next open clears the packs (read in the code). The new scene asking for the same id takes the answer, since
  the open leaves `inFlight` alone. The tools rebuild their rows and inspections from every snapshot, and the selection or a flight left behind is what an edit
  that removes their prims leaves too.
- **Session state per open.** The new composer has been told no level, so what the old one was told goes with every open (with the heuristic's
  levels, its choices and the prim counts, kept by content address, which a new World may reuse), and the levels set by hand with a different
  scene. Without it, a LOD root at the same path in the next scene
  isn't given its level (read in the code, not seen in a run).
- **The empty scene crashed.** A view started without a scene walked the empty stage's missing pseudo-root (`buildWalk`, `countPrims`); it had
  never run.
- **The editor** calls `view.scene.open` without waiting for the answer (`EditorViews::call`), as its pane's input is sent.

Verified headless with `--fail-on-validation`, the asset server running:
- Five rounds over the 32 test scenes in one view (`broken_outside_reference` left out: it hangs composition, problem 1 in
  [plan_test_scenes.md](plan_test_scenes.md)), each opened and closed through `view.scene.open` and `view.scene.close`. After every close the
  `gpuscene` tables' meshes, materials and textures and the geometry pool's use are 0; the instance slots stay at 502, the longest scene's. The
  GPU heaps' allocation is the same after every close from the first round's end (201.5 and 207.8 MiB). The view's resident memory went 162 to
  165 MiB over the five rounds, the asset server's stayed at 1951 MiB. The view's log has only the warnings the scenes' docs name, the buffers'
  growth and the error paths below; the view exited normally.
- Three pairs of opens back to back (`streaming_cells` then `material_base_colour`, `lod_streaming_root` then `material_failures`,
  `culling_many_draws` then `lod_groups`, the second 50 ms after the first): both answer, and the tables hold the same meshes, materials and
  textures as the second scene opened alone.
- From every camera of `composition_variants`, `culling_occlusion` and `material_failures`, the culling, render and streaming state after a round
  of switching equals a fresh view's. `lod_streaming_root` and `streaming_cells` differ: the camera stays, so each opens with its levels chosen
  from where the scene before left the camera, and the reload when the test's camera moves leaves a level reloaded and never placed (`loading 1`,
  `waiting.composing 1`), problem 2 in [plan_test_scenes.md](plan_test_scenes.md). A fresh view of `streaming_cells` whose camera is placed
  there first shows the same at the same cameras. Its `contentsHeld` is 22 against 31 or 22 in the switched view from run to run, not growing.
- `view.scene.open` with `/etc/passwd` answers invalid params; a missing file answers when ready, logged `SceneAssetFailed` and `its root layer
  can't be had`; a PNG answers when ready, with nothing drawn and nothing logged.
- The editor opened three scenes in turn and its hosted view kept pid 699068 (`viewpane` `starts` 1, the view's `status.scene` its edits
  layer); `viewpane.reconnect` started a new view (pid 700146) with the last scene, which took two more opens.

## Deferred / follow-ups

- **Opening without waiting**: a caller that wants to measure loading frame by frame; when a profiling tool needs it.
- **Slot lists don't shrink.** After an open, or an edit that removes prims, the instance and LOD-group slot lists keep their longest length:
  culling walks the dead slots, and `culling.instances` counts them. When a large scene followed by small ones matters. (`scene.meshInstances`
  counts the live instances since the test runner, whose tests open scenes one after another in one view, needed the count a fresh view gives.)
- **A root layer that packs as something else** (a PNG) opens as an empty scene and logs nothing; when a caller opens what the catalog doesn't
  call a scene.
- **The discovery file's label** stays the start-up's scene; `status.scene` names the open one. When `introspect list` is used to find a view by
  scene.
- **Prim indices don't shrink.** The prim index list (`primPaths`, CPU only) keeps its longest length across opens; the default light holds an
  index through them. When a scene's prim count matters to memory.
- **No `app.quit` method.** An agent ends the editor with a signal; the app shell has `quit` only as a script line.

## Open questions

- **Where the camera goes on an open.** Locked: it stays where it is, as for an edit; tests name their camera anyway.
