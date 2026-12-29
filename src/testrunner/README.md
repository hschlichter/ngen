# testrunner

The engine's tests: a test is an `expect.json` beside a test scene (`assets/tests/<name>/`), the steps to take in a view and the record values a
correct run shows. The `testrunner` library reads a test, runs it against a view through a `TestLink`, and compares; `ngen-test`
(`src/apps/test.cpp`) runs every test the asset catalog lists in one headless view, and the editor's Tests pane runs them in its hosted view
(`src/editor/README.md`, "The Tests pane"). The view has no test code: a test calls the methods and reads the records any caller can.

![ngen-test and the editor's Tests pane, two hosts of the testrunner library: ngen-test lists the tests from the asset catalog and runs them over an RpcTestLink in one headless view it starts, starting a new one after a test that times out or ends it, and writes test-results.json and .ngen-test/<run>/; the editor lists them the same way and runs them over an EditorTestLink, its calls and the view's log over an RpcTestLink of its own and the open through the editor's session and ViewProcess::open; it refuses a scene whose edits layer holds opinions or whose layers aren't saved, starts the view again with no scene after a timeout, keeps results.json and the screenshots beside the run before's, and has the tests methods, record and topic; both views render at 2560 by 1440 and get their packs from the asset server](../../screenshots/testrunner_hosts.svg)

| File | Holds |
|---|---|
| `testcase.*` | `TestCase`, `TestStep`, `LogAllowance`: an `expect.json` as read, `readTestCase`, `parseTestCase` |
| `expectation.*` | Paths into a record (`resolvePath`) and comparisons (`compareValue`), with the errors that name a bad one |
| `testrun.*` | `TestLink`, what a host gives a run; `TestRun`, one test's run as a state machine; `TestResult`, `CheckResult`; `testVerdict` and `logTestResult`, what a finished test counts as and its log lines, for every host |
| `rpctestlink.*` | `RpcTestLink`: a `TestLink` over a connection of its own to a view's endpoint, ngen-test's |
| `selftest.*` | The paths, comparisons and reading against cases with known answers: `ngen-test --self-test` |

## Running

```sh
./ngen-cli asset-server &                 # in the repository root, as for the view
./ngen-cli test                           # every test, in a headless view ngen-test starts
./ngen-cli test lod_groups material_failures --validation
./ngen-cli test --view=<pid>              # in a running view instead (one in this directory)
./ngen-cli test --self-test               # the comparisons against known answers; no view, no server
```

`ngen-test [names...] [--view=<pid>] [--output=FILE] [--validation] [--self-test]`. The tests are the `expect.json` files the asset catalog lists
(`asset.catalog {match: "expect.json"}`), or the named ones (a test's name is its folder's). It needs the asset server running in its working
directory, as the view does. It logs a line per test and one per check that failed (its path, expected, actual), per known check and per fixed
one; writes the results to `test-results.json` (or `--output`), every check with its actual value; and writes each test's screenshots and each
view's output under `.ngen-test/<run>/`. Exit 0 when no test failed or timed out (known checks, and tests known to fail, count as passing), 1 when
one did, 2 when the tests couldn't run (no asset server, a named test the catalog doesn't list, a view that doesn't start), 3 on a usage error.

A headless view renders at 2560 by 1440, the window's default; occlusion and meshlet counts depend on the size, so each screenshot in the results
states it, and a host running the tests elsewhere (the editor's hosted view) renders at the same size.

**In the editor**, the Tests pane runs the same tests in the 3D View's view: *Run all*, *Run* or a double click, the results and each check
in its details, and each screenshot beside the run before's (`src/editor/README.md`, "The Tests pane"; `tests.run` and the `tests` record for
an agent).

![The editor's Tests pane after Run all: 33 tests, 1 known, 32 passed, a row per test with its result, checks, failed, known and time; material_cutout selected, with its eight checks (result, where, expected, actual) and its front.png screenshot from this run beside the run before's](../../screenshots/editor_tests.png)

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

- **`scene`**: the scene the test opens, relative to the file; `scene.usda` when left out. **`camera`**: a camera the scene authors, which the
  scene opens at (`view.scene.open {scene, camera}`): what streams in first is what it sees, whatever the test before left the camera at.
  **`timeLimit`**: seconds for the whole test, 60 when left out. **`known`**: the engine problem that keeps the whole test from passing (a
  scene that never opens): failing or timing out, the test reports *known* and counts as passing; passing, *fixed*.
- **A call step** sends the method with its params (an object, `{}` when left out) and waits for its answer. Any method of the view: the runner
  knows no feature. A call that fails ends the steps, as the ones after it count on it; the log is still checked.
- **A check step** reads the record (`introspect.get {name}`) and compares each path's value. Every comparison of a path must hold.
- **A screenshot step** writes `<name>.png` through `view.screenshot`. Screenshots are kept and shown, not judged.
- **`log.allow`**: the warnings and errors the test's log may hold, by event type. Every warning and error logged between the test's start and
  end must be allowed, or the test fails once per type, naming how many and the first one's text. `count` is a comparison the number logged
  must meet, any number when left out.
- **A known problem is marked, not left out.** A check (or an allowance) that today's engine fails because of a problem the test scenes plan
  lists has `"known": "<the problem>"` and the correct value: it reports *known* while it fails, and *fixed* once it passes, so the fix is seen.
  A known allowance reports known while the type is logged, fixed once it isn't.
- **What stays between tests**: the view keeps its selection and settings across scene opens (purposes, cvars, and the session's variant
  selections when the same scene opens again), so a test resets a setting it changes. Records that count since the view started (`assets`: what
  the view asked for and received) hold the earlier tests' entries too: check them with `contains`, or through the log, which is the test's
  own. The GPU scene's capacities stay grown, so a growth warning (`GrowthBehind`) is logged by the first test that needs more.
- **Records after a change**: a step's call answers once its change is in (`view.camera.use` at once, `view.waitReady`, `view.purposes` and
  `view.variant.set` once the scene is ready again), and the records the GPU writes (`culling`, `lodgroups`, `render`) answer from a frame drawn
  after the request, so a check holds what the calls before it did.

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

A `TestRun` takes these in order, each call sent once the one before was answered:

1. `log.mark {text: "test <name> started (<n>)"}`: the view logs a `LogMark` event.
2. `view.scene.open {scene, camera}`, answered when the scene is ready.
3. Each step: its call, `introspect.get` for a check, `view.screenshot` for a screenshot.
4. `log.mark {text: "test <name> ended (<n>)"}`.
5. It waits until the end mark's event has arrived in the log stream, then checks the events between the two marks against `log.allow`.

`TestRun::update()` never waits: it takes what the link has received, and sends the next call once the last was answered, so a host calls it
each frame (the editor) or in a loop (`ngen-test`). The test's log is the view's events between its two marks (`log.mark`, `src/log/README.md`),
found by their text, which carries a number of the run's own: the window is exact, whatever the view logged before or after, with no timed wait.
Past its time limit a run ends as *timed out*, answers still out going nowhere; the host decides what to do with the view.

`TestLink` is what a host gives: `call(method, params, answered)`, `openScene(scene, camera, answered)` and `takeLog()`, with answers given on the
host's thread. `RpcTestLink` is ngen-test's: an `RpcServer` that only connects out, subscribed to the view's log (`log.subscribe` from the connection
on); answers and log batches wait for `poll()` on the thread that runs the tests. The editor's `EditorTestLink` calls through an `RpcTestLink` of its
own to the hosted view, and opens the scene through the editor, so its stage and the view agree. `TestRun::opening()` says a run's scene open was
sent and not answered yet: a host that stops it then leaves the view with a scene that may never be ready.

`ngen-test` starts one headless view (`ChildProcess`, `src/process/`) and opens each test's scene in it in turn. After a test that times out or ends
the view, it stops that view and starts another for the next test; a view named by `--view` isn't its to stop, and the tests after go on in it.

## Where it sits

Outside the engine's frame: a test drives a running view through the methods and records any agent uses, so what it checks is what an agent sees.
In the view, a test is RPC calls on the main thread's call queue and a `log.subscribe` stream; nothing else runs for it.

## Runtime access and visibility

- `ngen-test` runs and ends; it has no endpoint, so a run can't be read live but through the view it drives (its records and log) and ngen-test's
  own log lines. Its events: `TestsListed`, `ViewStarted`, `TestStarted`, `TestPassed`, `TestFailed`, `TestTimedOut`, `TestCheckFailed`,
  `TestCheckKnown`, `TestCheckFixed`, `ViewRestarted`, `ViewBroken`, `TestsRun`, and the errors that stop a run (`NoAssetServer`,
  `TestsNotListed`, `TestNotFound`, `ViewNotStarted`). The results file holds every check.
- One method is added, which every endpoint answers for any caller: `log.mark {text?}` (`src/log/README.md`). No view method, record or
  window is added for tests. The editor's Tests pane is where a run is watched: its `tests` record, `tests.*` methods and topic `tests.changed`
  (`src/editor/README.md`).
