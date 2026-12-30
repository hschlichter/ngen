# testrunner

The engine's tests. A test is an `expect.json` beside a test scene (`assets/tests/<name>/`): the steps to take and the expected record values and RPC replies. The `testrunner` library reads a test, runs it against a view through a `TestLink` and compares. The view has no test code: a test calls
the methods and reads the records any agent can, so what it checks is what an agent sees.

![ngen-test and the editor's Tests pane, two hosts of the testrunner library: ngen-test lists the tests from the asset catalog and runs them over an RpcTestLink in one headless view it starts, starting a new one after a test that times out or ends it, and writes test-results.json and .ngen-test/<run>/; the editor lists them the same way and runs them over an EditorTestLink, its calls and the view's log over an RpcTestLink of its own and the open through the editor's session and ViewProcess::open; it refuses a scene whose edits layer holds opinions or whose layers aren't saved, starts the view again with no scene after a timeout, keeps results.json and the screenshots beside the run before's, and has the tests methods, record and topic; both views render at 2560 by 1440 and get their packs from the asset server](../../screenshots/testrunner_hosts.svg)

## Running

```sh
./ngen-cli asset-server &                 # in the repository root, as for the view
./ngen-cli test                           # every test, in a headless view ngen-test starts
./ngen-cli test lod_groups material_failures --validation
./ngen-cli test --view=<pid>              # in a running view in this directory instead
./ngen-cli test --self-test               # the comparisons against known answers; no view, no server
```

`ngen-test [names...] [--view=<pid>] [--output=FILE] [--validation] [--self-test]` (`src/apps/test.cpp`) runs the `expect.json` files the asset
catalog lists (`asset.catalog {match: "expect.json"}`), or the named ones (a test's name is its folder's). It needs the asset server, as the view does.

- **Output**: a log line per test and per failed, known or fixed check; `test-results.json` (or `--output`) with every check's actual value;
  screenshots and each view's output under `.ngen-test/<run>/`.
- **Exit code**: 0 when no test failed or timed out (known counts as passing), 1 when one did, 2 when the tests couldn't run (no asset server, a
  named test not listed, a view that doesn't start), 3 on a usage error.
- **Size**: a headless view renders at 2560 by 1440. Occlusion and meshlet counts depend on it, so every host renders the tests at that size.

### In the editor

![The editor's Tests pane after Run all: 33 tests, 1 known, 32 passed, a row per test with its result, checks, failed, known and time; material_cutout selected, with its eight checks (result, where, expected, actual) and its front.png screenshot from this run beside the run before's](../../screenshots/editor_tests.png)

The editor's Tests pane runs the same tests in its 3D View's view, with the same verdicts: *Run all*, *Run* or a double click; each check in the
details, and each screenshot beside the run before's. An agent uses `tests.run` and the `tests` record (`src/editor/README.md`, "The Tests pane").

## expect.json

```json
{
    "scene": "scene.usda",
    "camera": "/Cameras/Near",
    "timeLimit": 60,
    "steps": [
        {"record": "lodgroups", "expect": {"groups.alive": {"eq": 5}, "gpu.drawingLevel[0]": {"eq": 1}}},
        {"record": "render", "known": "<the engine problem>", "expect": {"scene.materials": {"eq": 5}}},
        {"screenshot": "near"},
        {"call": "view.camera.use", "params": {"camera": "/Cameras/Far"}},
        {"call": "view.waitReady"},
        {"record": "lodgroups", "expect": {"gpu.drawingLevel[2]": {"eq": 5}}}
    ],
    "log": {"allow": [{"type": "SceneAssetFailed", "count": {"eq": 2}}, {"type": "GrowthBehind", "known": "<the engine problem>"}]}
}
```

| Key | What |
|---|---|
| `scene` | the scene to open, relative to the file; `scene.usda` when left out |
| `camera` | a camera the scene authors, opened at, so what streams in first doesn't depend on the test before |
| `timeLimit` | seconds for the whole test; 60 when left out |
| `known` | the engine problem that keeps the whole test from passing: failing reports *known*, passing *fixed* |
| `steps` | calls, checks and screenshots, in order |
| `log.allow` | the warnings and errors the test's log may hold, by event type, with an optional `count` comparison |

- **A call step** sends a view method with its params. An optional `expect` checks paths in the reply before the next step.
  A value mismatch lets later steps run. An RPC error stops the steps but the runner still checks the log.

- **A check step** reads a record (`introspect.get`) and compares each path's value; every comparison must hold.
- **A screenshot step** writes `<name>.png` through `view.screenshot`. Screenshots are kept and shown, not judged.
- **The log**: every warning and error between the test's start and end must be allowed, or the test fails once per type, naming the count and the
  first one's text.
- **A known problem is marked, not left out.** A check or allowance the engine fails today has `"known": "<the problem>"` and the correct value. It
  reports *known* while it fails and *fixed* once it passes, so the fix is seen.
- **Records answer after the change**: a call answers once its change is in (`view.waitReady`, `view.variant.set` once the scene is ready again),
  and the GPU-written records (`culling`, `lodgroups`, `render`) answer from a frame drawn after the request.
- **What stays between tests**: the view keeps its selection and settings across opens, so a test resets what it changes. Records that count
  since the view started (`assets`) hold earlier tests' entries: check them with `contains`. GPU capacities stay grown, so `GrowthBehind` is logged
  by the first test that needs more.

### Call results

```json
{"call": "view.pick", "params": {"x": 1280, "y": 720}, "expect": {"prim": {"eq": "/World/Near/Marker"}}}
```

A call uses the same comparisons and `known` rules as a record. The result names the step, method, and path, for example
`steps[2] view.pick prim`. A later record can show a different value because the editor can select the editable parent of an instance proxy.

For GPU samples, use `capture.request` with `pass: "+"` and a region of at most 64 pixels. Check `error` and `texels[0].value` in the reply.
The runner creates the screenshot directory before the first screenshot in either host.

### Paths

| Path | Gives |
|---|---|
| `camera.meshlets.coneCulled` | A key, then a key in that |
| `cascades[1].drawn` | An entry of a list by index |
| `draws[pass=GeometryPass].prim` | The entries of a list whose field has the value (a string as written, a number or `true` as JSON writes it), as a list |
| `cascades.drawn` | A key after a list: the key of every entry, as a list |
| `variants["/World/Shape"].shape` | A key with dots or brackets in it, quoted |

A path that doesn't resolve fails every comparison but `absent`, and its actual value names where it stopped (`groups has no nothere`).

### Comparisons

| Comparison | Holds when |
|---|---|
| `{"eq": v}`, `{"ne": v}` | Equal, or not, as JSON (numbers by value: 5 equals 5.0) |
| `{"lt": n}`, `{"le": n}`, `{"gt": n}`, `{"ge": n}` | A number less, at most, greater, at least |
| `{"between": [lo, hi]}` | A number in the closed range |
| `{"approx": {"value": v, "tolerance": t}}` | A number within `t` of `v`, or a list of numbers each within `t` |
| `{"contains": v}` | A list holds `v`, or each of a list of values; a string holds `v` as a substring |
| `{"same": [...]}` | A list equal to the values in any order |
| `{"count": {comparison}}` | The length of a list, object or string meets the comparison |
| `{"present": true}`, `{"absent": true}` | The path resolves, or doesn't |

## The run

![One test's run: TestRun, through its TestLink, sends log.mark with the test's start text, and the view's LogMark event comes back in the log stream; then view.scene.open with the scene and camera, answered once ready (the editor opens it in its session too); then each step of expect.json in order: a call such as view.camera.use or view.waitReady and its answer, a failed one ending the steps; a check, introspect.get, answered with the record from a frame drawn after the request, each path compared to passed, failed, known or fixed; a screenshot, view.screenshot, answered with the PNG's size, kept and not judged; then log.mark with the end text, and the log stream up to the end mark's event with no timed wait; every warning and error between the marks is checked against log.allow; the TestResult is passed, failed, known, fixed or timed out, past the time limit the answers still out going nowhere and the host starting the view again](../../screenshots/testrunner_run.svg)

A `TestRun` sends each call once the one before was answered:

1. `log.mark {text: "test <name> started (<n>)"}`: the view logs a `LogMark` event;
2. `view.scene.open {scene, camera}`, answered when the scene is ready;
3. each step;
4. `log.mark` with the end text;
5. once the end mark's event has arrived, the events between the marks are checked against `log.allow`.

The marks carry a number of the run's own, so the test's log window is exact with no timed wait (`log.mark`, `src/log/README.md`).
`TestRun::update()` never blocks: a host calls it each frame (the editor) or in a loop (`ngen-test`). Past its time limit a run ends as *timed
out*; the host decides what to do with the view.

**`TestLink`** is what a host gives a run: `call(method, params, answered)`, `openScene(scene, camera, answered)` and `takeLog()`, answered on
the host's thread.

- **`RpcTestLink`**, ngen-test's: a connection of its own to the view's endpoint, subscribed to its log; answers wait for `poll()`.
- **`EditorTestLink`**, the editor's: calls through an `RpcTestLink` of its own, and opens the scene through the editor so its stage and the view
  agree. `TestRun::opening()` tells it a stop would leave the view opening a scene that may never be ready.

`ngen-test` starts one headless view (`ChildProcess`, `src/process/`) and opens each test's scene in turn. After a test that times out or ends the
view, it starts another; a view named by `--view` isn't its to stop.

## Visibility

- **In the view**, a test is RPC calls on the main thread's queue and a `log.subscribe` stream; nothing else runs for it. The one method added is
  `log.mark {text?}`, which every endpoint answers (`src/log/README.md`).
- **`ngen-test`** has no endpoint: a run is read through the view it drives, its log lines and the results file. Its events: `TestsListed`,
  `ViewStarted`, `TestStarted`, `TestPassed`, `TestFailed`, `TestTimedOut`, `TestCheckFailed`, `TestCheckKnown`, `TestCheckFixed`, `ViewRestarted`,
  `ViewBroken`, `TestsRun`, and the errors that stop a run (`NoAssetServer`, `TestsNotListed`, `TestNotFound`, `ViewNotStarted`).
- **The editor's Tests pane** is where a run is watched live: its `tests` record, `tests.*` methods and topic `tests.changed` (`src/editor/README.md`).

## Files

| File | Holds |
|---|---|
| `testcase.*` | `TestCase`, `TestStep`, `LogAllowance`: an `expect.json` as read (`readTestCase`, `parseTestCase`) |
| `expectation.*` | paths into a record (`resolvePath`) and comparisons (`compareValue`) |
| `testrun.*` | `TestLink`; `TestRun`, one test's run as a state machine; `TestResult`, `CheckResult`; `testVerdict` and `logTestResult`, shared by every host |
| `rpctestlink.*` | `RpcTestLink` |
| `selftest.*` | the paths and comparisons against known answers: `ngen-test --self-test` |
