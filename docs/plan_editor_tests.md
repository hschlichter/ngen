# Plan: editor tests

**Status. Landed.** Built on the `editor-tests` branch, from `test-runner-impl`; decisions 4 to 8 were made while building it. Recorded in
[ADR 116](adr/0116_the_editor_runs_tests_in_its_hosted_view_opening_each_scene.md).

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

Decided while building it, on 2026-12-28:

4. **`composition_layer_strength` checks its layers with `contains`** (Henrik's call). Through the edits layer the view's `scene.layerStack`
   starts with `.ngen-editor/edits/…`, so `eq` failed in the editor and passed in ngen-test; every other check is the same either way, as a
   scene with edits is refused. The order the layers compose in is still checked by what composes (the strong layer's variant, the prims it
   keeps). Rejected: an `endsWith` comparison (one more comparison for one check); the view opening the scene without its edits layer for a run
   (the plan's decision 1 rejects it).
5. **The link calls over a connection of its own** (`RpcTestLink`, as ngen-test's), not `EditorViews`': the view's log comes with it, and
   nothing in `EditorViews` routes a stream it has no other use for. The open goes through the editor: `ViewProcess::open` is now the one place
   the view is asked to open a scene, with a camera for a test's open, so the editor's own open and the test's never both go.
6. **A test that times out, ends the view, or is stopped before its scene is ready has the view started again with no scene**
   (`ViewPane::restartWithoutScene`): `broken_outside_reference` hangs the view's scene thread in its composer, so a view started again with the
   editor's scene, as Reconnect does, hung again. The editor keeps its scene; the view's `scene` is empty until the next open (the same scene
   again among them, counted by `EditorSession::openRevision`) or Reconnect.
7. **A run doesn't start while the scene open has layers not saved** (autosave off): opening a test's scene would drop them. Rejected: saving
   them for the user.
8. **A refusal is a test's verdict** (`refused`, its error naming the scene and how many opinions), not a failure; a stopped test is `stopped`.
   The pane's selection and details are reachable as the other panes' are (`tests.view`).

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
- Methods and console as in step 4, and `tests.view {select?, details?, detailsHeight?}` (`tests-view`) for the pane's selection and details; the
  topic `tests.changed` when a test's state changes and when a run starts and ends.
- The Tests pane.
- Built: the states are also fixed, stopped and refused; the record has each test's fixed count, `finishedNs` and error, and the run's
  `waitingFor`, view pid and counts. Events in the editor's log, category `Test`, as ngen-test's (`logTestResult`), and `TestsListed`,
  `TestStopped`, `TestRefused`, `ViewRestarted`; the zone `TestsUpdate`, the background job `TestScreenshotRead`.

## Verification

- Run all from the pane: the same result for every test as `ngen-test`, and the View pane's view keeps one pid through the run (but after a
  test that times out).
- With an edit in a test scene's edits layer, its Run is refused with a message naming the scene; after Discard it runs. An edit pending in
  the scene open before the run is still there after it.
- Stop during Run all ends the current test as stopped and runs no more.
- `tests.run` from `ngen-cli introspect call` runs, and the `tests` record shows the result; the pane shows the same.
- The view's size during the run is the runner's and the pane's after.

## Results

Run in the editor offscreen (`SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software`, `--validation`), in the repository root:

- Run all: 33 tests, 32 passed and `broken_outside_reference` known (timed out at 20 s), in 66 to 71 s, the same verdicts as `ngen-test`; the
  view kept its pid through the run but for one start after the timeout (`viewpane` record: `starts` 2), and the pane's size after.
- With an opinion in `editor_sandbox`'s edits layer (`prim.setVisible`), its run is refused: "assets/tests/editor_sandbox/scene.usda's edits layer
  holds 1 opinion: Apply or Discard them in the Changes pane before its test runs". After `scene.discard` it passes. An edit in the scene open
  before a run is in its edits layer after it.
- With autosave off and an edit not saved, `tests.run` is refused naming the layer.
- `tests.stop` during Run all, while `broken_outside_reference` composed: it ends as `stopped`, no other test runs, the view is started again with
  no scene, and the next run's first test passes in 3 s.
- `tests.run` and `tests.result` from `ngen-cli introspect call`, the `tests` record and the pane agree; the details show a test's checks and its
  screenshots, this run's beside the run before's.
- `ngen-test` after its log lines moved into the library (`logTestResult`): the same lines and results.

## Deferred / follow-ups

- **Accepting a screenshot** as the one to show beside the next run's: when screenshots are compared (plan_test_runner.md, deferred).

## Open questions

- None yet; decided in the plans this needs.
