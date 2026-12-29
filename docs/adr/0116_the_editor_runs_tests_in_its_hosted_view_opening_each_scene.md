# 116. The editor runs the tests in its hosted view, opening each test's scene in the editor

Date: 2026-12-28

## Status

Accepted

## Context

[ADR 115](0115_tests_are_expect_json_run_through_a_view_s_methods_and_records.md) made a test data run against a view through a `TestLink`,
never blocking, so a host other than `ngen-test` can run it in its frame. A person working in the editor wants to run the tests and see each
one's checks and screenshots without leaving it. The editor hosts one view, which opens the editor's scene through the scene's edits layer
(`.ngen-editor/edits/<scene>`); what the editor shows of a scene, and what its view draws, include the opinions that layer holds.

## Decision

Decided with Henrik on 2026-12-27 and 2026-12-28 ([plan_editor_tests.md](../plan_editor_tests.md)).

- **The hosted view runs the tests**, one `TestRun` at a time in the editor's frame (`EditorTests`), no second view.
- **Running a test opens its scene in the editor**, and the view opens it through its edits layer at the test's camera: the stage and the view
  agree, and the scene open after a run is the last test's. `ViewProcess::open` is the one place the view is asked to open a scene.
- **A test scene whose edits layer holds opinions is refused**, as they would change what the test sees; and a run doesn't start while the scene
  open has layers not saved, which opening a test's scene would drop.
- **A run renders at `ngen-test`'s size** (2560 by 1440), so counts that depend on it agree, and the pane's size after.
- **A test that times out, ends the view or is stopped before its scene is ready has the view started again with no scene**: a scene that hangs
  the view's scene thread would hang the next view started with it. The editor keeps its scene, and its next open of any scene (the same one
  again among them, `EditorSession::openRevision`) or Reconnect brings one back to the view.
- **The link calls over a connection of its own** to the view (`RpcTestLink`), which brings the view's log; only the open goes through the editor.
- Rejected:
  - a second view for the tests: a second device and its memory beside the hosted view, and its pictures nowhere in the editor;
  - running a scene with edits, discarding them, or opening it without its edits layer: the test would see the edits, the user would lose them, or
    the view would draw what the editor doesn't show;
  - the test link over `EditorViews`' connection: a log stream routed through what only sends selections and previews;
  - an `endsWith` comparison for `composition_layer_strength`'s layer stack, which the edits layer heads in the editor: `contains`, the order
    checked by what composes.

## Consequences

- Easier: the tests run from the editor's Tests pane, or `tests.run` from an agent, with the same verdicts as `ngen-test`; each test's checks and
  screenshots, beside its run before's, are in the pane.
- Harder: a run replaces the editor's open scene, and is refused while it has edits not saved; a check that names the scene's own layer stack in
  order can't hold in both hosts.
- Harder: a hung scene costs a view start (about 2 s) after it times out or is stopped.

## Verification

- Sources: [plan_editor_tests.md](../plan_editor_tests.md); [ADR 115](0115_tests_are_expect_json_run_through_a_view_s_methods_and_records.md).
- Code: `EditorTests`, `EditorTestLink`, `registerTestsCommands` (`src/editor/editortests.*`); `ViewProcess::open` and `forgetScene`
  (`src/editor/viewprocess.*`); `EditorSession::openRevision`; `ViewPane::openScene`, `restartWithoutScene`, `shownSize` (`src/editor/viewpane.*`); `TestRun::opening`,
  `testVerdict`, `logTestResult` (`src/testrunner/testrun.*`); `EditorAssets::catalogChanges`; `Shell::publish` (`src/appshell/appshell.h`).
- Differs from plan: the link has a connection of its own rather than `EditorViews`'; the view started again with no scene after a timeout or a
  stop while opening, a run refused while layers aren't saved, the verdicts `refused` and `stopped`, and `tests.view` were added while building it.
- Documented in `src/editor/README.md` ("The tools", Tests) and `src/testrunner/README.md`.
