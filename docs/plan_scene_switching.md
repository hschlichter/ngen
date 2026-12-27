# Plan: scene switching

**Status. Draft.**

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
   pushback welcome.
2. **Closing is opening the empty scene.** `view.scene.close` is `view.scene.open` with no scene: one path, the start-up's.
3. **A scene's state goes with it; the view's settings stay.** Session opinions, selection, LOD hand levels, streaming and tool state of its
   prims go; cvars (purposes, occlusion, view mode), the camera and the windows stay. A caller that needs settings back uses `cvar.reset`.
   The camera moves as at start-up (to the scene's first camera when the open says so; see Open questions).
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
- Methods and console: `view.scene.open` / `scene-open`, `view.scene.close` / `scene-close`.
- Windows: the World window shows the open scene and opens and closes one; the editor's View pane shows `switching` while its view opens a
  scene.

## Verification

- Headless with `--fail-on-validation`: from the empty scene, open each of the 33 test scenes in turn, then close, five times over. After each
  close the `gpuscene` record's tables are the empty scene's (meshes, materials, textures, instance slots), and the asset server's and the
  view's resident memory (the editor's Processes pane, `procstat`) are within 5% of the first round's after the first round. No warning or
  error but those the test scenes' docs name.
- A scene opened after another gives the same `render`, `culling` and `streaming` values its doc states as a fresh view does, for
  `composition_variants`, `lod_streaming_root`, `streaming_cells`, `culling_occlusion` and `material_failures`.
- `staleDropped` is above zero after opening `streaming_cells` and switching away before it is ready, and nothing of it is drawn.
- The editor opens three scenes in turn and its View pane's view keeps one pid; `viewpane.reconnect` still restarts it.

## Deferred / follow-ups

- **Opening without waiting**: a caller that wants to measure loading frame by frame; when a profiling tool needs it.

## Open questions

- **Where the camera goes on an open.** At start-up the view takes `--camera` or frames the scene. For a switch: frame the new scene, keep the
  camera, or take the scene's first `/Cameras` prim? I lean to framing, as at start-up, since tests name their camera anyway.
