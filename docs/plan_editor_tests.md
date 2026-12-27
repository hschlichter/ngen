# Plan: editor tests

**Status. Draft.**

The last of four plans for automated tests, on the `test-runner` branch: the editor lists the test scenes' tests and runs them through its
hosted view, with the runner of [plan_test_runner.md](plan_test_runner.md), the scene switching of
[plan_scene_switching.md](plan_scene_switching.md), and the tests the asset catalog lists ([plan_asset_scanner.md](plan_asset_scanner.md)).

## Current state

- **The editor hosts one view** (`ViewProcess`, `EditorViews`, `src/editor/`): it connects over its own `RpcServer` connection, sends selection
  and transforms, and resizes it (`viewpane.resize`, `src/editor/viewpane.cpp:82`). Opening a scene (`scene.open`, `EditorSession::open`)
  restarts that view today; after plan_scene_switching.md it switches the view's scene.
- **Every scene opens through an edits layer of its own** (`.ngen-editor/edits/<scene id>`, `src/editor/README.md`, "Every scene is opened
  through an edits layer"), the strongest layer of the stage; the hosted view opens that layer (`viewScene` in the `editor` record). Opening
  another scene loses nothing: the edits stay in their file for when the scene opens again. A test scene opened with edits in its edits layer
  shows them, to the view too.
- **The runner** (plan_test_runner.md) runs an `expect.json` through a `TestLink` without blocking.

## Scope

In:
- A **Tests pane**: every `expect.json` the asset catalog lists, kept current by `asset.catalog.changed`, its last result, Run one, Run all, Stop; a
  test's checks (path, comparison, expected, actual, result), its log allowances and what came, and its screenshots.
- **Running opens the test's scene in the editor**, and the hosted view switches with it (decided 2026-12-27), refused for a test scene
  whose edits layer holds edits.
- Methods, console commands and a record for the pane's state and runs.

Out:
- Editing `expect.json` in the pane: it is a file in the scene's folder, edited as a file.
- Judging screenshots (plan_test_runner.md, out).
- A second view for tests: the hosted view runs them.

## Decisions

Locked with Henrik on 2026-12-27: the editor opens the test's scene (the stage and the view agree); screenshots are shown, not judged.

1. **A test scene with edits refuses its run**, naming the scene and how many opinions its edits layer holds; Apply or Discard them first.
   The scene open before the run keeps its edits in their file and is unaffected. Rejected: discarding them (loses work); running anyway (the
   edits change what the test sees); running on the scene without its edits layer (the stage and the view would then differ from what the
   editor shows for that scene).
2. **The run's size is the runner's.** For the run the hosted view renders at the size `ngen-test` runs at (`viewpane.resize`), and the pane's
   size again after (`viewpane.resize 0 0`), so a count that depends on the size is the same from both.
3. **The scene open after a run is the last test's.** Rejected: opening the scene before the run again (it was closed with nothing pending, and
   a user who ran tests is looking at them).

## Steps

1. **`EditorTests`** (`src/editor/editortests.h/.cpp`): lists the tests from the asset catalog (through `EditorAssets`' connection), holds their last
   results (in memory and in
   `.ngen-editor/tests/results.json`), runs one or all with a `TestRun` per test, stops.
2. **Its `TestLink`** over `EditorViews`' connection to the hosted view: calls with callbacks, the log by `log.subscribe`, and the open as
   `EditorSession::open` followed by the view's answer that the scene is ready.
3. **The pane** (`src/editor/editorpanes.cpp`): a table of tests (name, result, checks failed and known, time), Run, Run all, Stop; for the
   selected test its checks, its log, and its screenshots side by side with the previous run's.
4. **Methods and console** (`src/editor/editorcommands.cpp`): `tests.list`, `tests.run {names?}`, `tests.stop`, `tests.result {name}`; console
   `tests`, `test-run [names]`, `test-stop`.
5. **README**: `src/editor/README.md` (the pane, the methods, where a run sits in the editor's frame).

## Visibility

- Record `tests`: each test's name, state (idle, queued, running, passed, failed, known, timed out), checks failed and known, last run time; the
  run's queue and the size it runs at.
- Methods and console as in step 4; the topic `tests.changed` when a result comes in.
- The Tests pane.

## Verification

- Run all from the pane: the same result for every test as `ngen-test`, and the View pane's view keeps one pid through the run (but after a
  test that times out).
- With an edit in a test scene's edits layer, its Run is refused with a message naming the scene; after Discard it runs. An edit pending in
  the scene open before the run is still there after it.
- Stop during Run all ends the current test as stopped and runs no more.
- `tests.run` from `ngen-cli introspect call` runs, and the `tests` record shows the result; the pane shows the same.
- The view's size during the run is the runner's and the pane's after.

## Deferred / follow-ups

- **Accepting a screenshot** as the one to show beside the next run's: when screenshots are compared (plan_test_runner.md, deferred).

## Open questions

- None yet; decided in the plans this needs.
