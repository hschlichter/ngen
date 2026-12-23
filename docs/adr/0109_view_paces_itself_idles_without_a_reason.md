# 109. A view paces itself: no lockstep with the editor, and idle at a frame a second when no reason holds it active

Date: 2026-12-23

## Status

Accepted

Supersedes 99's pacing ("One frame per frame the editor takes"); the rest of 99 holds.

## Context

[ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md) made the hosted view wait, before each frame, until its render
thread had finished the last frame and the editor had taken it. The editor takes once per frame of its own, held to the display by vsync, so a
view frame of 17 to 33 ms took two refreshes: Henrik saw the view locked at 30 fps where it could show 50. The wait was a rule of the editor's
inside the view, and it kept the main thread from overlapping the render thread. Nothing slowed a view down when nobody looked at it either:
an editor in the background kept its view rendering, and copying each frame, at the full rate. Play and stop, for game loops, will come later.

## Decision

Decided with Henrik on 2026-12-23 ([plan_view_frame_pacing.md](../plan_view_frame_pacing.md)).

- **The lockstep goes.** A hosted view waits for neither the editor nor its render thread; it publishes each frame it renders, and the
  editor shows the newest and skips the rest (the shared frames' triple buffer). The view has as few of the editor's rules as it can.
- **One frame limiter for every view with a window or a host** (`FramePacing`, at the top of the main loop). Active, a frame starts at once,
  or at most `view.fps.max` a second (0, no cap); idle, `view.fps.idle` a second (1).
- **Idle is the absence of named reasons**: focus, hover, input, a call that isn't a read, the scene's work, a flight, a call waiting on
  frames, a script; for `view.fps.idleAfter` (1 s) after the last. Play will be one more reason.
- **Focus and hover are SDL's window events**; the editor sends its pane's as `view.host.input` events, so a hosted view hears them as a
  window's view does.
- **Methods say whether they only read** (`RpcMethodDesc::reads`). The idle wait wakes for a call and answers it at once, and renders only
  for a call that isn't a read.
- **The idle wait sleeps on SDL's queue**; the RPC endpoint, the scene thread and the asset client wake it by pushing an event of its own.
- **A headless view isn't paced**: it has no window or host, and its scripts count frames.
- **The time step starts over after an idle wait**, so time-driven work doesn't jump by it.
- Rejected:
  - allowing the view one frame ahead of the editor: it keeps an editor rule in the view;
  - idling on focus alone: edits from the editor's panes, repacks and streaming would show at a frame a second;
  - the editor capping its view: the editor would need to know the view's work, and play mode the editor's;
  - a condition variable of the view's own for the wait: SDL's input can't reach it.

## Consequences

- Easier:
  - a hosted view's rate is its own: 38 fps at 26 ms a frame, 45 under a 45 fps cap, where the lockstep gave 30;
  - an editor left alone costs its view nothing: 0% CPU and GPU while idle;
  - a game loop's play mode needs one more reason, not a new mechanism.
- Harder:
  - an active hosted view with no cap renders as fast as it can (about 340 fps on `assets/layered`), each frame copied to the editor, which
    shows 60; `view.fps.max` caps it, and the Processes pane shows what it costs;
  - every method has to be marked when it only reads; one left unmarked costs an idle view a frame, never a stale picture;
  - a change that reaches the view by none of the wakes shows at the next idle frame, up to a second later.

## Verification

- Sources: [plan_view_frame_pacing.md](../plan_view_frame_pacing.md); ADR 99.
- Code:
  - `FramePacing` (`src/view/framepacing.*`); the main loop and `pollInput` (`src/apps/view.cpp`); `ViewFrame::restartTime`;
  - `RpcMethodDesc::reads`, `RpcEndpoint::drain` (`RpcDrained`), `RpcEndpoint::setOnQueued` (`src/rpc/`);
  - `ViewScene::setPublishedCallback`, `AssetClient::setChangedCallback`, `ViewDumps::pending`;
  - `HostedView` without `waitForTurn`, `sharedframes::Writer` without `waitTaken`; `view.host.input`'s `focus`, `blur`, `enter`, `leave`;
  - `ViewPane::forwardInput` (`src/editor/viewpane.cpp`); `EditorPanes::drawViewStatus` (`idle`).
- Checked in the editor:
  - on Sponza, at 4K, 26.4 ms a frame gave 37.9 fps; `view.fps.max 45` gave 44.8 fps; no `HostWaitForTurn`;
  - on `assets/layered`, nothing focused or hovered: idle 1.0 s after the blur, 10 frames in 10 s, 0% CPU and GPU, 71 polling reads
    answered with no frame, `view.status` in 4 ms;
  - `prim.setTransform` while idle: a new frame 17 ms after the call, active through the repack, idle again a second after;
  - focusing the 3D View pane: active for `focus`; a headless `--script` run: unpaced, finished as before;
  - the editor's frame time unchanged (0.3 ms).
