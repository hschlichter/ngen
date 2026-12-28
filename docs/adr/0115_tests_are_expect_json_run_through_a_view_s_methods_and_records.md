# 115. A test is an expect.json beside a test scene, run against a view through the methods and records any caller uses

Date: 2026-12-28

## Status

Accepted

## Context

The test scenes ([ADR 113](0113_viewpoints_are_camera_prims_the_editor_authors.md)'s cameras, `assets/tests/`) say in their layer docs what a
correct run shows in the view's records, and a person or an agent compared by hand. Everything a check reads was already reachable over RPC
(records by `introspect.get`, the log by `log.subscribe`, screenshots by `view.screenshot`), a running view opens scenes one after another
(`view.scene.open`), and the asset catalog lists every file under the server's roots
([ADR 114](0114_asset_catalog_in_the_asset_server_usd_facts_read_not_packed.md)). What was missing: a form for what a test expects, a runner that
compares without blocking (so the editor can run it in its frame), and a way for the comparisons to hold whatever ran in the view before.

## Decision

Decided with Henrik on 2026-12-27 and 2026-12-28 ([plan_test_runner.md](../plan_test_runner.md)).

- **A test is data**: an `expect.json` beside the scene, its steps method calls any caller makes, its checks a record path and a comparison
  (`eq` … `absent`), its log's warnings allowed by type. A new feature's test needs no runner change.
- **No test code in the view.** What the tests needed was added as methods and records for every caller: `log.mark` in every endpoint,
  `view.scene.open {camera}`, and the `culling` record answering from a frame drawn after the request.
- **A known problem is marked, not left out**: a check, an allowance or a whole test names the problem and states the correct value; it reports
  known while it fails and fixed once it passes.
- **The runner is a state machine over a link** (`TestRun`, `TestLink`): it never waits, so `ngen-test` runs it in a loop over a connection of
  its own (`RpcTestLink`) and the editor can run it in its frame over its hosted view's.
- **A test's log is bounded by marks it writes** (`log.mark`), checked once the end mark has arrived: exact, without timed waits.
- **One view for every test**, started again only after a test that times out or ends it; a test opens its scene at its camera, so what streams
  in first doesn't depend on where the test before left the camera.
- **The comparisons wait for the engine, never for time**: a call answers once its change is in, and the records the GPU writes answer from a
  frame drawn after the request (`ReadbackRequest`, counted in frames submitted, which the renderer's readbacks count too).
- Rejected:
  - a fixed set of runner verbs: each new action runner code;
  - stating today's wrong value for a known problem: its fix then fails the test;
  - a view per test: seconds of start-up each, and scene switching untested;
  - a log window by time, or a `view.waitFrames {count}` step before a culling check: a guess at a latency;
  - `view.waitReady` waiting for a culling readback: every caller pays for what few read;
  - judging screenshots: they are kept and shown; a plan of its own when wanted.

## Consequences

- Easier: a change that touches what a test scene shows is checked with `./ngen-cli test`, 33 tests in about a minute, the results file holding
  every check's actual value; a fixed engine problem shows as *fixed*.
- Easier: every caller reads the `culling` and `lodgroups` records after its own changes, and opens a scene at a camera, as tests do.
- Harder: what the view keeps across opens (settings, the GPU scene's grown capacities, the `assets` record) is shared by the tests; a test
  resets what it changes, and a check of a view-lifetime record uses `contains`.
- Harder: what only pixels show and a warning that should be logged but isn't can't be checked yet: the problems "What some scenes show is in
  no record" and the "without a word" ones in the test scenes plan.

## Verification

- Sources: [plan_test_runner.md](../plan_test_runner.md), [plan_test_scenes.md](../plan_test_scenes.md),
  [plan_scene_switching.md](../plan_scene_switching.md); [ADR 113](0113_viewpoints_are_camera_prims_the_editor_authors.md),
  [ADR 114](0114_asset_catalog_in_the_asset_server_usd_facts_read_not_packed.md).
- Code: `TestCase`, `readTestCase` (`src/testrunner/testcase.*`); `resolvePath`, `compareValue` (`expectation.*`); `TestRun`, `TestLink`
  (`testrun.*`); `RpcTestLink` (`rpctestlink.*`); `ngen-test` (`src/apps/test.cpp`); `log.mark` in `LogStream::handle`
  (`src/log/logstream.cpp`); `ViewFrame::openScene` and `ViewScene::open`'s `forgetCamera` (`src/view/viewframe.cpp`, `viewscene.cpp`);
  `ReadbackRequest` and `serviceReadbackRequests` (`src/view/viewcommands.h`, `lodcommands.cpp`), the `culling` record
  (`src/view/displaycommands.cpp`); `ChildProcess` (`src/process/`).
- Differs from plan: the plan's `LogExpectation` is `LogAllowance` in `TestCase::allowed`; a test whose `expect.json` can't be read fails alone
  rather than stopping the run; the open-at-camera, the waiting `culling` record and the test-level `known` were added while writing the tests.
- Documented in `src/testrunner/README.md`, `assets/tests/README.md` ("Tests") and `src/view/README.md` ("Commands", scene switching).
