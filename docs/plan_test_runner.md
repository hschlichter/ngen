# Plan: test runner

**Status. Landed.** Built on the `test-runner-impl` branch in two commits: the runner, `ngen-test` and four tests, then the other scenes'
tests with what writing them needed (decisions 13 to 15). Recorded in [ADR 115](adr/0115_tests_are_expect_json_run_through_a_view_s_methods_and_records.md).

The third of four plans for automated tests, on the `test-runner` branch. It needs a view that opens scenes one after another
([plan_scene_switching.md](plan_scene_switching.md)) and finds its tests in the asset catalog ([plan_asset_scanner.md](plan_asset_scanner.md));
[plan_editor_tests.md](plan_editor_tests.md) runs the same tests from the editor.

## Current state

- **The test scenes** ([plan_test_scenes.md](plan_test_scenes.md), `assets/tests/`) say in their layer docs what a correct run shows in the
  view's records. A person or an agent reads the doc, runs the view with a script and compares; nothing compares on its own.
- **Everything a check reads is reachable over RPC**: records by `introspect.get {name}` (`src/rpc/rpcregistry.cpp:172`), the log by
  `log.subscribe` (`src/rpc/README.md`, "Log"), screenshots by `view.screenshot {path}`, and the actions the scenes need by the view's methods
  (`view.camera.use`, `view.camera.fly`, `view.waitReady`, `view.variant.set`, `view.purposes`, `cvar.set`, `cvar.reset`).
- **Talking to a process without blocking** is `RpcServer`'s, as `IntrospectSession` and `EditorViews` do (`src/introspect/`,
  `src/editor/editorviews.h`); `RpcClient` (`src/rpc/core/rpcclient.h`) blocks and drops notifications, so it can't follow the log.
- **Starting a program** is `ChildProcess` (`src/editor/childprocess.h`): its own session, its output to a file, its end read from a pidfd.
- Some outcomes are in no record yet, only in pixels: the plan_test_scenes.md problem "What some scenes show is in no record".

## Scope

In:
- **`expect.json`** beside a test scene's `scene.usda`: the steps to take, each an existing method call, and the record values expected
  after them, with comparisons; the log's expected warnings; a time limit.
- **The `testrunner` library** (`src/testrunner/`): reads an `expect.json`, runs it against a view through a link, compares, and gives a
  result; no blocking call, so the editor can run it in its frame.
- **`ngen-test`** (`src/apps/test.cpp`): runs the tests in `assets/tests/` against one headless view it starts, prints and writes the results,
  exits nonzero on a failure.
- **An `expect.json` for each test scene** whose results are in records.

Out:
- Code in the view for tests: the runner uses methods and records any caller can.
- Judging screenshots: they are taken and shown, not compared (decided 2026-12-27); a plan of its own when wanted.
- The editor's pane: [plan_editor_tests.md](plan_editor_tests.md).

## Decisions

Locked with Henrik on 2026-12-27: no testing code in the view; records and screenshots; an `expect.json` per scene; steps are generic method
calls; screenshots are shown, not judged.

1. **A step is a method call.** `{"call": "view.camera.use", "params": {"path": "/Cameras/Front"}}` sends that request and waits for its
   answer; the runner knows no feature, and a new feature's test needs no runner change. Rejected: a fixed set of verbs (each new action is
   runner code).
2. **A check is a record read and compared.** `{"record": "culling", "expect": {...}}` reads `introspect.get` and compares each path.
3. **Comparisons**: `eq`, `ne`, `lt`, `le`, `gt`, `ge`, `between: [lo, hi]`, `approx: {value, tolerance}` (numbers, and vectors element by
   element), `contains` (a list holds the value or values), `same` (a list equal to the values in any order), `count` (a comparison of a list's
   length), `present`, `absent`. Several in one object must all hold.
4. **Paths** into a record: keys by dots (`camera.meshlets.coneCulled`), an index (`cascades[0].drawn`), a filter that keeps a list's entries
   whose field has a value (`draws[pass=GeometryPass].prim`), and a field of every entry of a list giving a list.
5. **A known problem is marked, not left out.** A check that today's engine fails because of a problem in plan_test_scenes.md states the correct
   value and `"known": "<the problem's title>"`; it reports as *known*, not as failed, and as *fixed* when it passes, so the fix is seen.
   Rejected: stating today's wrong value (a fix then fails the test); leaving the check out (the problem is in no test).
6. **The log is checked as a whole.** `"log": {"allow": [{"type": "GrowthBehind", "count": {"le": 8}}]}`: every warning and error of the run
   must be allowed, and each allowed one's count must hold. The default allows none.
7. **One view for every test.** `ngen-test` starts one headless view (or uses `--view=<pid>`), opens each test's scene in it in turn, and
   restarts it only after a test that ends it or runs past its time limit (`broken_outside_reference` hangs composing today). Rejected: a view
   per test (seconds of start-up each, and scene switching untested).
8. **The runner is a state machine over a link.** `TestLink` is what a host gives: send a call with a callback, deliver log events, open a
   scene. `ngen-test` implements it over its own `RpcServer` connection; the editor over its hosted view's (plan_editor_tests.md).

Decided while building (2026-12-28), pushback welcome:

9. **A test's log is bounded by marks it writes.** A new method every endpoint answers, `log.mark {text?}`, logs an info `LogMark` event with
   the text and answers `{seq}`. A run marks its start and its end with text carrying a number of its own, and checks the events between the
   two once the end mark has arrived in the log stream. The window is exact with no timed wait, and the same test twice in one view finds its
   own. Rejected: a window by time (events from another test's tail, or a wait to guess when the last one arrived); the open's answer as the
   start (what the open itself logs would fall outside).
10. **ngen-test's link is its own.** `RpcTestLink` in the testrunner library: an `RpcServer` started without listening, as `IntrospectSession`
    does, not `IntrospectSession` itself, whose library links the app shell, ImGui and FreeType. The catalog is read once at start with the
    blocking `RpcClient`.
11. **A test that can't be read fails, the rest run.** Its error names the line (a JSON parse error) or the field (`steps[0].expect.groups.alive:
    equals isn't a comparison`). Exit 2 stays for a run that can't start: no asset server, a named test the catalog doesn't list, a view that
    doesn't start.
12. **`scene.meshInstances` counts live instances.** The scene switching follow-up "slot lists don't shrink" counted dead slots in it, so a
    scene's count depended on the scenes opened before it in the view; the tests open scenes one after another, and need the count a fresh view
    gives. `culling.instances` still counts slots.

Decided with Henrik on 2026-12-28, while writing the other tests:

13. **The `culling` record answers from a frame drawn after the request.** It answered with the latest readback at once, so right after
    `view.camera.use` and `view.waitReady` it held the camera before (8 drawn from `culling_frustum`'s Outside, 37 correct). Like the `lodgroups`
    record it now waits (`ReadbackRequest`, which `LodGroupRequest` became), and both count from the frames submitted when asked, which the
    renderer's readbacks count too: a readback of a later frame was drawn after the calls before the request. Rejected: a `view.waitFrames`
    step (a guess at the latency); `view.waitReady` waiting for a readback (every caller pays).
14. **`view.scene.open` takes a `camera`**, and a test's `camera` opens its scene there. A test opened its scene where the test before had left
    the camera: `streaming_cells` opened near the origin, loaded a cell's lod0 there, dropped it at Overview and loaded it again at P0, which
    is the known problem's trigger, so its first round failed by the order of the tests. As `--camera` at start-up, the scene thread forgets the
    camera it had, the new scene is evaluated without one, and the view places the camera from the new scene's first snapshot that names it
    (`ViewFrame::openScene`). With it the first round passed in every run (6 of 6 alone, every full run).
15. **A whole test can be known.** `broken_outside_reference` hangs composing, so its test times out; `"known"` on the test makes it report
    known and count as passing, fixed once it passes. The view is still restarted after it. Rejected: leaving it to fail every run; leaving the
    scene without a test.

## Steps

1. **`ChildProcess` moves to a library of its own**, `src/process/` (standard library only, `childprocesslinux.cpp`), used by the editor and
   `ngen-test`; `src/editor/README.md` and the root `AGENTS.md` folder list follow.
2. **The format and its reader** (`src/testrunner/testcase.h`):
   ```cpp
   struct TestStep {
       enum class Kind { Call, Check, Screenshot };
       Kind kind = Kind::Call;
       std::string method;      // Call
       Json params;             // Call
       std::string record;      // Check
       std::vector<Expectation> expectations; // Check: a path and its comparisons
       std::string known;       // Check: the problem a failure is known to be
       std::string name;        // Screenshot
   };
   struct TestCase {
       std::string sceneId;     // the scene beside expect.json unless "scene" names another
       std::chrono::seconds timeLimit{60};
       std::vector<TestStep> steps;
       LogExpectation log;
   };
   auto readTestCase(const std::filesystem::path& expectJson) -> std::expected<TestCase, std::string>;
   ```
   An `expect.json` it can't read is an error naming the line and the field.
3. **Comparisons and paths** (`src/testrunner/expectation.cpp`): `resolve(record, path) -> std::expected<Json, std::string>` and
   `compare(actual, comparison) -> CheckResult {bool passed; std::string expected; Json actual;}`; unit tested in `ngen-test --self-test`.
4. **The run** (`src/testrunner/testrun.cpp`): open the scene through the link (it answers when ready), take each step, read the log from the
   open on, stop at the time limit; a result per check (passed, failed, known, fixed), per screenshot (its path) and for the log.
   ```cpp
   class TestRun {
   public:
       TestRun(TestCase test, TestLink& link);
       auto update() -> void;                   // advances on answers; never waits
       auto done() const -> bool;
       auto result() const -> const TestResult&;
   };
   ```
5. **`ngen-test`** (`src/apps/test.cpp`): `ngen-test [names...] [--view=<pid>] [--output=FILE] [--validation]`; no names runs every test the asset
   catalog lists (`asset.catalog {match: "expect.json"}`: each `expect.json` is a test, its folder's name the test's). It needs the asset server
   running in its directory, as the view does, and says so if none is. It prints a line per test and its failed checks (path, expected, actual),
   writes the results as JSON (default `test-results.json`) and screenshots under `.ngen-test/<run>/<test>/`, and exits 0 when nothing failed (known
   counts as passing), 1 otherwise, 2 when it couldn't run.
6. **`expect.json` for the test scenes**, from each doc: every value the doc states that a record holds, its log allowances, and its cameras'
   screenshots. Pixel-only results wait for their records.
7. **README**: `src/testrunner/README.md` (the format, the comparisons, the run's flow, the link), `assets/tests/README.md` (adding a test),
   and the run-headless skill (`ngen-test` as the check for a change that touches what a test scene shows).

## Visibility

- `ngen-test` runs and ends; it has no endpoint. Its log events (category `Test`: `TestStarted`, `TestPassed`, `TestFailed`, `TestTimedOut`,
  per check `TestCheckFailed`, `TestCheckKnown`, `TestCheckFixed`, and `ViewStarted`, `ViewRestarted`) go to its log and its results file holds
  every check.
- Every endpoint answers `log.mark {text?}` (decision 9). Gap, stated: a run can't be watched live by an agent
  except through the view's records and the log; the editor's pane is where a run is watched (plan_editor_tests.md).
- For every caller, not tests alone: `view.scene.open {scene, camera?}` (console `scene-open <path> [camera]`), and the `culling` record
  answering from a frame drawn after the request (decisions 13, 14). No window is added.

## Results

Every test scene has an `expect.json`, written from its doc. Run in the repository root with `--validation` against a cold cache: 33 tests,
32 passed and `broken_outside_reference` known (timed out at 20 s, the view stopped and another started), exit 0, in 67 s; of 264 checks, eight known
across six tests (TypeOverride drawn, `displayColor` not composed, the GPU scene's growth warnings, raw textures as sRGB, the reloaded
streaming level). The two views' logs hold only warnings a test allows, and no validation message.

What the tests can't check yet, each a problem in plan_test_scenes.md: what only pixels show (the mirrored wedge, the hole, flat against smooth
normals, the cutout's missing shadow, the precision scene's jitter; screenshots are kept for them), and a warning that should be logged but
isn't (BadType's dropped translate, the dropped PBR inputs and local lights, a layer pack's warnings): `log.allow` allows warnings, it can't
require one. `material_instances` can't say two draws share a material (only that the scene has four), as a check compares a value, not two.

## Verification

- `ngen-test` over `assets/tests/` with `--validation`: every test passes or is known; the run's results file lists each check with its actual
  value; the view starts once (one `ViewStarted`) unless a test times out.
- An `expect.json` with a wrong value fails, printing the path, the expected and the actual; one with a bad path fails naming the path.
- `broken_outside_reference` ends as timed out within its limit, the view is restarted, and the next test runs.
- A known check that passes reports fixed.
- The same test run twice gives the same results file but for times and paths.

## Deferred / follow-ups

- **Judging screenshots** (reference images or pixel probes): when a result exists only in pixels and a record can't say it.
- **A required warning**: a log entry that must be logged (`"require"` beside `"allow"`), known while it isn't; when the first of the "without
  a word" problems is fixed, as its test then needs to see the warning.
- **Comparing two values of a record** (two draws' materials equal): when a scene's doc states a relation a value can't.
- **Tests in CI**: when there is a machine to run them on.

## Open questions

None open. Resolved with Henrik on 2026-12-28:

- **`./ngen-cli test`**: added, a pass-through to `ngen-test` like `view`.
- **The output size**: one fixed size, the headless view's 2560 by 1440, stated with each screenshot in the results; the editor's run matches it
  (plan_editor_tests.md).
