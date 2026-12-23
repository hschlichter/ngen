# View frame pacing: no lockstep with the editor, 1 fps when nothing happens

**Status. Landed.**

## Current state
- **A hosted view runs in lockstep with the editor** ([ADR 99](adr/0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md),
  "One frame per frame the editor takes"). At the top of each frame, `HostedView::waitForTurn` (`src/view/hostedview.cpp`) waits until:
  - its render thread has finished the last frame (`renderedToken >= submittedToken`);
  - the editor has taken it (`Writer::waitTaken`).

  The editor takes once per frame of its own, and its frames are held to the display by vsync (`SDL_SetRenderVSync`,
  `src/appshell/windowbackendsdl.cpp`). As a result, a view frame of 17 to 33 ms takes two refreshes: the view shows 30 fps where it could
  show 50. The wait also stops the main thread from overlapping the render thread, which a windowed view does through the render thread's
  one snapshot slot (`RenderThread::submitSnapshot`).
- **A windowed view** is paced by its FIFO swapchain (`rhiswapchainvulkan.cpp`). A headless view (`--headless`) runs as fast as it can.
- **No view ever slows down when nothing happens.** An editor whose 3D View nobody looks at still renders the view at the full rate, and
  each hosted frame ends with a GPU-to-CPU copy into the shared frames.
- **Calls are answered once a frame.** `runFrameCommands` drains the RPC endpoint (`RpcEndpoint::drain`) at its place in the frame. The
  editor reads the view's cvars and `view.status` twice a second; agents and `ngen-introspect` call it at any time.
- **What changes the picture without input** reaches the main loop by itself:
  - the scene thread publishes snapshots, which `ViewFrame::updateScene` takes; `ViewScene::idle()` says when it has nothing left to do;
  - calls run in the drain;
  - camera flight advances in `ViewFrame::advanceTime`.

## Scope
- In:
  - The hosted view's lockstep removed entirely: the view runs its loop as a windowed view does, and the editor shows the newest frame.
  - A frame limiter in the view's main loop, for every view with a window or a host, with two rates:
    - a cap while active (`view.fps.max`, 0 for none);
    - a rate while idle (`view.fps.idle`, 1 fps), after a quiet time (`view.fps.idleAfter`, 1 s).
  - Activity as a set of named reasons: input, focus, hover, a call that changes something, the scene working, flight, calls waiting on
    frames, a script.
  - The idle wait woken at once by input, a call, or the scene publishing; calls answered while idle without rendering a frame for a read.
  - Methods marked as reads in the RPC registry.
  - The editor forwarding focus and hover to its hosted view as SDL window events.
  - The time base restarted when the view wakes.
- Out:
  - Play and stop. The reasons leave room for a *playing* reason that keeps the view active (see Deferred).
  - Skipping the GPU work of an idle frame: an idle frame is a whole frame, once a second.
  - The editor's own frame rate when it is idle.
  - Pacing a headless view (decision 3).

## Decisions
1. **The lockstep goes entirely** (decided with Henrik). `waitForTurn` waits for neither the editor nor the render thread; the shared frames'
   triple buffer means the writer never waits, and the editor shows the newest frame and skips the rest. The view knows nothing of the
   editor's rate. Rejected: allowing one frame ahead of the editor, which keeps an editor-specific wait in the view.
2. **Idle is the absence of named reasons** (decided with Henrik). The view is active while any reason holds, and for `view.fps.idleAfter`
   after the last one ended; otherwise it renders `view.fps.idle` frames a second. The reasons:

   | Reason | Holds while |
   |---|---|
   | `focus` | the window (or the host's pane) has the keyboard focus |
   | `hover` | the mouse is over the window (or the host's image) |
   | `input` | an input event arrived this frame |
   | `call` | a call that isn't a read ran this frame |
   | `scene` | the scene thread has work or published a snapshot this frame (`ViewScene::idle()` false) |
   | `flight` | the camera flies to a target |
   | `waiting` | a call waits on frames: ready waiters, LOD group requests, screenshots, dumps |
   | `script` | a `--script` has commands left |

   Rejected: focus alone. Edits from the editor's Properties pane, repacks and streaming would show at 1 fps whenever the view lacks focus.
   Play will be one more reason, so idling needs no change when a game loop comes.
3. **A headless view is never idle.** It has no window and no host, so it never gets focus; its users are scripts and checks that count
   frames. I lean this way; the alternative, idling it like the others, would make every headless run without a script crawl at 1 fps.
   Pushback welcome.
4. **A windowed view idles by the same rule.** An unfocused ngen-view window with nothing changing drops to 1 fps. The rule is the view's,
   not the editor's, so it holds wherever the view runs. `view.fps.idle 0` turns idling off.
5. **Reads are marked in the registry.** `RpcMethodDesc` gains `bool reads = false`, set on the methods that only read: `introspect.*`,
   `cvar.get`, `view.status`, and the `*.get` and `*.list` methods. A call to an unmarked method counts as a change, so a method left unmarked
   costs one frame, never a stale picture. `introspect.describe` shows the flag.
6. **The idle wait sleeps on SDL's queue.** `SDL_WaitEventTimeout` until the next frame is due. Other threads wake it with
   `SDL_PushEvent` of an event type of the view's own (thread-safe in SDL):
   - the RPC endpoint, when it queues a call (a callback the view sets, so `src/rpc` stays SDL-free);
   - the scene thread, when it publishes a snapshot.

   Once woken by a call, the wait drains the endpoint at once. It renders a frame only if a drained call wasn't a read, or another reason
   came. Rejected: a condition variable of the view's own, which input from SDL can't reach.
7. **The time base restarts on waking.** After a wait longer than an active frame, `ViewFrame::advanceTime` starts the step from the end
   of the wait (the frame's `dt` is 0), so a time-driven thing (flight now, simulation later) doesn't jump by the idle second.

## Steps
1. **RPC: reads and a wake** (`src/rpc/rpcregistry.h`, `src/rpc/rpcendpoint.*`).
   ```cpp
   struct RpcMethodDesc {
       std::string name;
       std::string summary;
       std::vector<RpcField> params;
       std::string result;
       // The method only reads: a process that renders on demand needn't render for it.
       bool reads = false;
   };

   struct RpcDrained {
       size_t calls = 0;
       size_t changes = 0; // calls to methods not marked reads
   };

   class RpcEndpoint {
   public:
       // Runs queued calls as before; says how many ran and how many could change something.
       auto drain() -> RpcDrained;
       // Called on the I/O thread each time a call is queued; set before start().
       auto setOnQueued(std::function<void()> callback) -> void;
   };
   ```
   - Mark the reads where they are registered (`src/view/*commands.cpp`, `src/rpc` introspect methods, `cvarcommands.cpp`).
   - `RpcRegistry::describe` includes `reads`.
2. **The limiter** (`src/view/framepacing.{h,cpp}`, in the `view` library).
   ```cpp
   enum class PacingReason : uint32_t {
       Focus = 1u << 0,
       Hover = 1u << 1,
       Input = 1u << 2,
       Call = 1u << 3,
       Scene = 1u << 4,
       Flight = 1u << 5,
       Waiting = 1u << 6,
       Script = 1u << 7,
   };

   class FramePacing {
   public:
       // At start-up: the SDL event type that wakes the wait. A headless view makes none and never waits.
       auto start(bool paced) -> void;
       // Any thread: something the next frame should show.
       auto wake() -> void;
       // Main thread, during the frame: what keeps it active.
       auto hold(PacingReason reason) -> void;
       auto setFocused(bool focused) -> void;
       auto setHovered(bool hovered) -> void;
       // Main thread, at the top of the loop: waits until the next frame is due, draining calls while it waits. True when it waited past
       // an active frame, so the time base restarts.
       auto waitForFrame(RpcEndpoint& endpoint) -> bool;
       auto record() const -> nlohmann::json;
   };
   ```
   - Active: wait until `1 / view.fps.max` after the last frame started (no wait when 0).
   - Idle: wait until `1 / view.fps.idle` after it, waking for any SDL event (input) or the wake type:
     - on the wake type, drain; a change ends the wait (`call`);
     - on any other event, end the wait (`input`).
   - Cvars `view.fps.max` (Int, 0), `view.fps.idle` (Float, 1, 0 never idles) and `view.fps.idleAfter` (Float, seconds, 1).
   - Counts for the record: frames active and idle, wakes by kind, calls drained while idle and how many rendered.
3. **The main loop** (`src/apps/view.cpp`, `src/view/viewframe.*`, `src/view/viewcommands.cpp`).
   - Replace `hostedView.waitForTurn()` with `pacing.waitForFrame(endpoint)` for every view; `editorGone` stays for a hosted one.
   - `pollInput` holds `input` per event, and sets focus and hover from `SDL_EVENT_WINDOW_FOCUS_GAINED`/`_LOST` and
     `SDL_EVENT_WINDOW_MOUSE_ENTER`/`_LEAVE`, and ignores the wake type.
   - `runFrameCommands` holds `call` when `drain()` ran a change, and `script` while a script has commands; `waiting` while ready waiters,
     LOD group requests or readbacks for a dump or a screenshot wait.
   - `updateScene` holds `scene` when `!scene.idle()` or it took a snapshot; `advanceTime` holds `flight`, and restarts the time base when
     `waitForFrame` returned true.
   - `ViewScene` takes a publish callback; the view sets it to `pacing.wake()`. `RpcEndpoint::setOnQueued` likewise.
4. **The hosted view** (`src/view/hostedview.*`, `src/view/hostcommands.cpp`, `src/sharedframes/`).
   - Remove `waitForTurn`, its tokens and `waitTimeouts`; `Writer::waitTaken` and the `taken` futex's wait go if nothing else uses them
     (`taken` stays as a count for the records).
   - `view.host.input` takes four more event kinds, `focus`, `blur`, `enter` and `leave`, pushed as the SDL window events above.
5. **The editor** (`src/editor/viewpane.cpp`).
   - `forwardInput` sends `focus`/`blur` when the pane's focus changes and `enter`/`leave` when the image's hover does, and `blur` and
     `leave` when the view starts (a new view starts unfocused).
   - The 3D View's line shows `idle` in place of the frame rate while the view idles, with its reasons in the tooltip while active.
6. **Docs.**
   - `src/view/README.md`: "Pacing" rewritten (the limiter, the reasons, the wait, reads); the hosted view's section without the lockstep.
   - `src/rpc/README.md` (`reads`, `setOnQueued`, `drain`'s counts), `src/sharedframes/README.md` (no waiting writer),
     `src/editor/README.md` (focus and hover forwarded, the line's `idle`), `src/cvar/README.md` if it lists the view's values.
   - `REFERENCE.md` (the cvars, the records), `GLOSSARY.md` (*idle*, *pacing reason*).
   - On landing, an ADR that supersedes ADR 99's pacing bullet.

## Visibility
- Cvars: `view.fps.max`, `view.fps.idle`, `view.fps.idleAfter`, with their record, `cvar.get`/`cvar.set` and the console's `cvar-set`.
- Records: the view's `status` gains `pacing` (state `active` or `idle`, the reasons holding, the time since the last one, the three
  cvars, frames active and idle, wakes by kind, calls answered while idle and how many rendered); `view.status` gains `pacing` (state and
  reasons) for the editor's line.
- RPC: no new method. `introspect.describe` shows each method's `reads`.
- Profiler: the wait is a zone, `FramePacingWait` (group Wait), so an idle second shows as a wait, not as a slow frame.
- UI: the view's Performance window shows the pacing state, its reasons and the cvars; the editor's 3D View line shows `idle`.
- Log: none per change of state, since focus changes would flood it; `FramePacingStarted` once (paced or not, the cvars).

## Verification
- **No lockstep:** on `assets/sponzacopy` in the editor, with the view's frame between 17 and 33 ms (a render size or setting that puts it
  there), `view.status`'s `fps` is within 10% of `1000 / frameMs`, not 30; the `zones` record has no `HostWaitForTurn`.
- **Idle:** the editor on `assets/layered`, nothing hovering or focusing the 3D View: 1 s after the last reason, `status.pacing.state` is
  `idle`; over 10 s the view's frame counter grows by 9 to 11; the Processes pane's CPU % for the view is under 5%.
- **Reads while idle:** 20 `view.status` calls while idle each answer in under 50 ms, and the frame counter grows by no more than the idle
  rate.
- **A change while idle:** `prim.setTransform` on the editor while the view idles: the view's frame counter grows within 50 ms of the call,
  and the frame shows the new transform (a screenshot). A repack of a layer while idle shows the `scene` reason and renders without
  waiting for the idle tick.
- **Focus and hover:** `app.pane` focusing the 3D View, or forwarded `enter`, makes the view `active` with `focus` or `hover`; `blur` and
  `leave` bring it back to `idle` after `idleAfter`.
- **Time base:** the first frame after an idle wait has `dt` 0 (the record's last `dt`).
- **Headless:** a `run-headless` script on Sponza finishes at the same frame count, with `pacing` not paced.
- **Windowed:** an unfocused ngen-view window drops to 1 fps (Henrik checks; this machine can't run a window).
- The editor's `frame_ms` is unchanged; the logs have no new warnings or errors.

## Open questions
- **`view.fps.max` for a hosted view.** At 0, a light scene renders hundreds of frames a second while the user interacts, each copied to
  the editor, which shows 60. I lean 0 to start, with the Processes pane's GPU % as the measure, and the editor setting a cap only if it
  shows waste. The alternative is the editor setting the cap to its display's rate when it starts the view.

## Deferred / follow-ups
- **Play and stop:** a `playing` reason that keeps the view active whatever its focus, and simulation time apart from frame time. Comes
  with the first game loop.
- **Skipping idle frames' GPU work** (show the last frame again when nothing changed): when an idle frame's cost shows in the Processes
  pane.
- **The editor idling itself** (its own frames when nothing changes): when the editor's CPU shows as a cost; the editor runs one core today
  when offscreen.

## Outcome
Landed as planned ([ADR 109](adr/0109_view_paces_itself_idles_without_a_reason.md)), with these differences:
- **SDL's poll sentinel** (`SDL_EVENT_POLL_SENTINEL`) sits in the queue between polls, below the wake's event type. Counted as input, it kept
  the view active; the idle wait leaves it out.
- **The idle state is set before the idle wait**, so a record read during the first idle second says `idle`, not the last frame's `active`.
- **Added for visibility:** `reasonFrames` (frames each reason held) in the record, found useful in finding the sentinel; the Performance
  window's line is `FramePacing::summary`.
- **The asset client got a changed callback** (`AssetClient::setChangedCallback`), since `asset.changed` reached the main loop only by polling.
- **Not checked:** an unfocused window (this machine runs no window; Henrik checks); the time step after an idle wait (no record gives `dt`);
  the `flight` reason (no small test scene authors flight cameras).

Verification, in the editor:
- Sponza at 4K: 26.4 ms a frame, 37.9 fps (the lockstep gave 30); `view.fps.max 45`: 44.8 fps; no `HostWaitForTurn` zone.
- `assets/layered`, nothing focused or hovered: idle 1.0 s after the blur; 10 frames in 10 s; the view at 0% CPU and GPU (Processes pane);
  71 polling reads answered while idle, none rendered; `view.status` in 4 ms.
- `prim.setTransform` while idle: a frame 17 ms after the call, active through the repack, idle again a second later.
- Focusing the 3D View pane: `active` for `focus`; another pane: `idle` a second later. The 3D View line shows `idle`.
- A headless `--script` run: `frame pacing: none (headless)`, finished as before.
- The editor's frame time 0.3 ms; no warnings or errors in the logs.
- Open question, unchanged: `view.fps.max` stays 0, so an active hosted view on `assets/layered` renders about 340 fps.
