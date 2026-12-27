# 110. The app shell's tools idle without input: a few frames a second, woken by input and calls

Date: 2026-12-23

## Status

Accepted; superseded in part: the editor's view frames hold it active for 100 ms, not only the next frame, by
[112](0112_view_vsync_hosted_view_caps_at_editors_display_rate.md)

## Context

Every tool in the app shell (`ngen-editor`, `ngen-code`, `ngen-introspect`) drew its whole UI at the display's rate, held only by vsync.
After the Assets pane's fix, the editor's frame on the streamtest world cost 2.5 to 3.5 ms of CPU, so an editor nobody touched used 10 to 20%
of a core, and an offscreen tool with no vsync a whole one. [ADR 109](0109_view_paces_itself_idles_without_a_reason.md) had made ngen-view
idle when no reason holds it, and deferred the same for the editor.

## Decision

Decided with Henrik on 2026-12-23 ([plan_appshell_idle.md](../plan_appshell_idle.md)).

- **The shell idles, not each tool**: `ShellPacing` at the top of `Shell::run`'s loop, so every tool in the shell gets it.
- **Idle is 10 frames a second**, not ngen-view's 1: the tools' panes show live data (console lines, process graphs, asset steps), which
  keeps up within 100 ms at about 3% of a core.
- **Input and typing linger, the rest holds one frame.** Input (an event, a held mouse button) and typing keep the shell active for a
  second, so hover, tooltips and drags settle; a call and the tool's reason hold only the next frame, or a view sending a frame a second would
  keep the editor active for ever.
- **The tool says when it needs frames** (`Tool::wantsFrame`): the editor for each new frame from its view and while its stage works, so an
  active view is shown at the display's rate.
- **Calls are answered in the wait** and draw a frame only when they aren't reads (`RpcMethodDesc::reads`), as in ngen-view.
- **Settings are a method of the shell** (`app.pacing`), since the shell has no cvar registry; a scripted run isn't paced.
- Rejected:
  - trimming each frame's cost instead: a third of the cost at best, still paid 60 times a second;
  - 1 frame a second, as the view: live panes would lag by a second;
  - wakes from the tools' I/O threads for each console line or asset step: 100 ms is soon enough for now.

## Consequences

- Easier:
  - an untouched editor costs 2 to 3% of a core, an offscreen tool almost nothing;
  - an agent reading a tool's records costs it no frames.
- Harder:
  - a tool whose panes animate on their own (a fade, a progress line) moves at 10 frames a second unless it asks for frames;
  - a method that only reads must be marked, or each call costs a frame.

## Verification

- Sources: [plan_appshell_idle.md](../plan_appshell_idle.md); ADR 109.
- Code: `ShellPacing` (`src/appshell/shellpacing.*`); `Shell::run`, `Tool::wantsFrame`, `Shell::wake`, `Shell::idle`
  (`src/appshell/appshell.*`); `app.pacing` and `app.window`'s `pacing` (`src/appshell/shellcommands.cpp`); the editor's `wantsFrame`
  (`src/apps/editor.cpp`, `ViewPane::shownFrames`); the Processes pane's `idle` marks (`EditorPanes::drawProcesses`).
- Checked: the editor in a window on `assets/layered`, untouched, idle at 11 frames a second and 2.8% CPU; 21 record reads while idle drew
  no frame, `app.pane` drew one; with the view active the editor followed it at 16.4 ms a frame (`tool`), and idled again when the view
  did; a `--frames` run unpaced; ngen-code and ngen-introspect offscreen idle at 100 ms a frame, 0 to 0.7% CPU.
