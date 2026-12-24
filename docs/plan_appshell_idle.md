# Plan: the app shell idles when nothing happens

**Status. Landed.**

## Current state

Every tool in the app shell (`ngen-editor`, `ngen-code`, `ngen-introspect`; `src/appshell/README.md`) draws its whole UI every frame, held
only by vsync (`Shell::run`, `WindowBackendSdl`). The editor's frame costs 2.5 to 3.5 ms of CPU on the streamtest world after the Assets
pane's fix (commit 47e3878, its `zones` record), so an editor nobody touches uses 10 to 20% of a core at 60 fps. ngen-view already idles
([plan_view_frame_pacing.md](plan_view_frame_pacing.md), ADR 109): this plan does the same for the shell, the item that plan deferred.

## Scope

In:
- The shell's frame loop waits on SDL's queue when no reason holds it active, and draws `idleFps` frames a second (10) for live data.
- Reasons: input (an event, a mouse button held, for `idleAfter` after), typing (a text field active), a call that isn't a read, and the
  tool's own (`Tool::wantsFrame`).
- The editor holds its frame for a new frame from its view and while its stage is busy.
- Wakes: SDL's input, and the RPC endpoint queuing a call (drained in the wait; reads answered without a frame).
- Settings by method and console command; the state in `app.window`; the editor's Processes pane shows it.

Out:
- Wakes from the tools' background threads (the editor's console lines, asset steps): they show at the next idle frame, within 100 ms.
- Skipping a frame's work when nothing changed (drawing nothing): the frames still draw, only fewer.
- A cap on the active rate: vsync holds it.

## Decisions

1. **Idle at 10 frames a second, not 1.** The editor's panes show live data (console lines, process graphs at 2 Hz, asset steps, the view's
   frames); at 10 fps they keep up within 100 ms, at about 3% of a core. The view idles at 1 because nothing in it moves on its own.
2. **Input lingers, the rest holds one frame.** Input and typing keep the shell active for `idleAfter` (1 s), so hover, tooltips and a
   drag's end settle. A call and the tool's reason hold only the next frame: the editor holding for each new view frame would otherwise keep
   it active forever, since an idle view sends one a second.
3. **The tool says when it needs frames** (`virtual auto wantsFrame() const -> bool`, false by default), rather than the shell knowing
   tools' state.
4. **Calls drain in the wait**, as the view's: the endpoint's `setOnQueued` wakes the wait, which drains the calls; a read
   (`RpcMethodDesc::reads`, `introspect.get` among them) is answered without a frame, any other call draws one.
5. **A scripted run never idles** (`--script`, `--frames`): its frames are its clock.
6. **Settings are the shell's methods, not cvars**: the shell has no cvar registry. `app.pacing {idleFps?, idleAfter?}` sets and answers
   them, `pacing <idleFps> [<idleAfter>]` is its console word.

## Steps

1. `src/appshell/shellpacing.h/.cpp`: `ShellPacing` with `start(bool paced)`, `wake()` (any thread: pushes an SDL event of its own type),
   `isWake(uint32_t)`, `hold(ShellReason)`, `waitForFrame(const std::function<size_t()>& drain) -> bool`, `idle()`, `record()`, and
   `idleFps`, `idleAfterS` with setters. Reasons `Input`, `Typing`, `Call`, `Tool`. The wait is the view's: `SDL_WaitEventTimeout`, input
   ends it (SDL's poll sentinel left out), wakes are peeked off the queue and drain the calls. Zone `ShellIdle` (group Wait).
2. `Shell::run`: `pacing.start(!scripted())`; `endpoint.setOnQueued` wakes it; at the loop top `waitForFrame` with the drain; the poll loop
   drops wake events and holds `Input` for every other event; after drawing, `Typing` while `io.WantTextInput`, `Input` while a mouse
   button is held; `Call` when the frame's drain ran a call that isn't a read; `Tool` when `tool.wantsFrame()`.
3. `Tool::wantsFrame`; the editor's: a new view frame taken this frame (`ViewPane`), or the stage busy.
4. `app.pacing` and `pacing` in `shellcommands.cpp`; `app.window` gains `pacing` (the record of step 1).
5. The editor's Processes pane: the editor's row says `idle` beside `running` while the shell idles.
6. READMEs (appshell, editor), REFERENCE (`app.pacing`, `pacing`), GLOSSARY (*idle* for the shell).

## Visibility

- Records: `app.window.pacing` (state, reasons, idleFps, idleAfterS, frames active and idle, wakes by kind, calls answered while idle).
- Methods and console: `app.pacing`, `pacing`.
- UI: the editor's Processes pane marks its own row `idle`; the wait is a `ShellIdle` zone in the tools' profiler records.

## Verification

- The editor on the streamtest world in a real window, untouched for 2 s: `app.window.pacing.state` is `idle`, its CPU under 4%
  (`/proc` per thread), its frames 10 a second (`frames_drawn`).
- An input event (a pane opened over RPC is a call; the mouse is Henrik's check) makes it active within one frame.
- 20 `introspect.get` reads while idle add no frames beyond the 10 a second (`idleCalls` counted, `idleCallsRendered` 0).
- With the 3D View focused and the view active, the editor's frames follow the view's: `frame_ms` about 16.7.
- A `--frames` run of the editor is unchanged and its pacing `unpaced`.
- ngen-code and ngen-introspect start and idle the same way (their `app.window`).

## Deferred / follow-ups

- Wakes from the tools' I/O threads (the console's lines, the asset steps), if 100 ms proves too slow to read.
- An active-rate cap, if a tool without vsync (offscreen) needs one.

## Outcome

Landed as planned ([ADR 110](adr/0110_app_shell_tools_idle_without_input.md)), with these additions:
- `Shell::idle()` for the tool, which the Processes pane uses; it marks the view's row `idle` too, from `view.status`.
- `reasonFrames` and `sinceInputMs` in the record, as the view's has.

Verification (a windowed editor on `assets/layered` with Henrik's layout; the streamtest world was open in Henrik's editor, and one world
load at a time is the machine's limit):
- Untouched: `idle`, 11 frames a second (55 in 5 s), 2.8% CPU over all threads.
- 21 record reads while idle: `idleCalls` up by 21, `idleCallsRendered` 0, no extra frames; `app.pane` then drew one (`call`).
- The 3D View focused, the view active: the editor at 16.4 to 17.7 ms a frame for `tool`, 12% CPU; idle again when the view idled.
- A `--script --frames=60` run: `unpaced`, exit 0.
- ngen-introspect and ngen-code offscreen: idle at 100 ms a frame, 0 to 0.7% CPU (100% before, with no vsync offscreen).
- No warnings or errors in the log.
- Not checked: the streamtest world in Henrik's editor (Henrik restarts it); a mouse moved over the window (Henrik's check).
