# Plan: vsync for the view

**Status. Landed.**

## Current state

- **A view in a window** always presents with vsync: `RhiSwapchainVulkan::init` creates the swapchain with `VK_PRESENT_MODE_FIFO_KHR`, so the
  display's refresh holds its active rate. `view.fps.max` can only lower it.
- **A view hosted in the editor** renders uncapped while active ([plan_view_frame_pacing.md](plan_view_frame_pacing.md), ADR 109). It writes into the
  shared frames (`src/sharedframes/`), and the editor's 3D View shows the newest one at its own display's rate, so the frames above that rate
  are rendered and never shown.
- No setting picks between the two, and nothing tells the view the editor's display rate.

## Scope

In:
- One cvar, `view.vsync` (a bool, off by default): on, the view's active rate follows the display it is shown on; off, it is uncapped.
- In a window: on presents with vsync; off presents without it, where frames may tear. The change applies at once, the swapchain recreated.
- Hosted: the editor writes its display's refresh rate into the shared frames' header; with vsync on, the view's frame pacing caps its active
  rate at that rate, as `view.fps.max` caps it.
- The setting and what it does shown in records and windows (Visibility).

Out:
- Locking the hosted view's frames to the editor's refresh (starting a frame only once the editor took the last): it needs a wake across the
  two processes and a limit for an idle editor. The cap gives the rate; a frame now and then shown twice or skipped is acceptable in a 3D View.
- A headless view: it isn't paced, its scripts count frames.
- The app shell's own vsync (`WindowBackendSdl`): unchanged.

Decided with Henrik on 2026-12-27:
- **Hosted, cap at the editor's display rate**, not back-pressure on `Writer::taken`: the frame pacing's deadline already does it; nothing
  waits across processes.
- **Off by default**: a hosted view stays uncapped as today, and a window becomes uncapped too, which is a change from today's FIFO.
- **Off is one present mode**, kept simple: the backend's uncapped mode (Vulkan: `IMMEDIATE`). A surface without it keeps vsync, and says so
  (log and record). The RHI takes a bool, not a present mode.

## Steps

1. **RHI** (`src/rhi/rhiswapchain.h`, `src/rhi/vulkan/rhiswapchainvulkan.*`, `rhiswapchainoffscreenvulkan.*`):
   ```cpp
   // Asks for presenting with or without vsync from the next recreate. Without: frames are shown as they are presented and may tear; a
   // surface that can't keeps vsync.
   virtual auto setVsync(bool vsync) -> void = 0;
   // Whether the swapchain presents with vsync now. An offscreen swapchain presents to nothing: false.
   virtual auto vsync() const -> bool = 0;
   ```
   The Vulkan swapchain picks `FIFO`, or `IMMEDIATE` when vsync is off and `vkGetPhysicalDeviceSurfacePresentModesKHR` lists it, and reports
   the mode it took through the message handler (Info). The offscreen swapchain ignores `setVsync`. `src/rhi/README.md`'s Swapchain bullet.
2. **Renderer** (`src/renderer/rendersnapshot.h`, `renderer.cpp`, `renderer.h`): `RenderSnapshot::vsync`; when it differs from what the
   swapchain was asked for, `setVsync` and `recreateSwapchain(snapshot, "vsync")`. `RendererState::swapchainVsync`, the swapchain's
   `vsync()`.
3. **Shared frames** (`src/sharedframes/sharedframes.*`): `Header::displayRate`, an atomic float in hertz (0: not known); `Reader::setDisplayRate`,
   `Writer::displayRate`. `version` goes to 4. `src/sharedframes/README.md`.
4. **App shell** (`src/appshell/appshell.*`): `Shell::displayRate() -> float`, the refresh rate of the display the window is on
   (`SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window))->refresh_rate`), 0 offscreen or when SDL doesn't know. `app.window` gets
   `displayRate`.
5. **Editor** (`src/editor/viewpane.cpp`): each frame, with `setWanted`, `reader->setDisplayRate(shell.displayRate())`; the `viewpane` record
   gets `displayRate`. Added while verifying (`src/apps/editor.cpp`): the editor stays active for 100 ms after each new frame from its view
   (`viewFrameLinger`), where it held only the next frame (ADR 110). A view capped at the display's rate often has no new frame for a frame
   of the editor's, which then fell to its idle wait: it showed 13.9 frames a second of a view rendering 60. ADR 112 records it.
6. **View** (`src/view/framepacing.*`, `src/apps/view.cpp`, `src/view/hostedview.*`):
   - `cvar::Bool vsync{"view.vsync", false, …}` beside the `view.fps.*` cvars.
   - `FramePacing::setDisplayRate(float hz)`, which the main loop calls each frame with `HostedView`'s `writer->displayRate()` (0 in a window).
     The active cap is the lower of `view.fps.max` and, with vsync on and a rate known, the display rate.
   - `ViewFrame` puts `view.vsync` in the `RenderSnapshot` for a window's swapchain.
   - `src/view/README.md` "Pacing": the cvar, the cap, and where each case waits (the swapchain in a window, the pacing hosted).

## Visibility

- **Cvar** `view.vsync`: the Cvars window, `cvar.get`/`cvar.set`, the console's `cvar view.vsync on`.
- **Records**:
  - the view's `status` record's `pacing`: `vsync`, `displayRate` (the editor's, hosted) and `capFps`, the active cap in effect (0: none);
  - the render debug snapshot's swapchain: `vsync`, what the swapchain presents with;
  - the editor's `viewpane` record and `app.window`: `displayRate`.
- **Windows**: the Performance window's pacing line says `vsync 60 Hz` or `uncapped`; the Render Debug window's swapchain line says `vsync` or
  `no vsync`.
- **Log**: the swapchain's Info message with the present mode taken, and a warning when vsync off fell back to vsync.

## Verification

- A window view on Sponza (`DISPLAY=:1`), `view.vsync` off: the swapchain message says `IMMEDIATE`, the render snapshot's `vsync` is false, and
  the `pacing` record's active frames run above the display's rate. `cvar view.vsync on`: the swapchain is recreated (`FIFO`), `vsync` true,
  and frames at the display's rate (±2%).
- The editor on Sponza, its 3D View focused: `viewpane.displayRate` is the monitor's refresh rate. `view.vsync` off: the hosted view's active
  frame rate is above it, as today. On: the `pacing` record's `capFps` equals it, and the view's frames a second match it (±2%), with the
  editor's `framesShown` keeping pace.
- `view.fps.max` 30 with vsync on caps at 30 in both cases.
- The RHI examples pass `--check --validation` (the offscreen swapchain's `setVsync` is a no-op), and no validation error in a window view
  switching vsync on and off five times.
- Both logs clean of warnings and errors, apart from the fallback warning where it applies.

Checked on 2026-12-27: a window view on Sponza at 240 fps off and 60.0 on, toggled five times (IMMEDIATE and FIFO in turn); a hosted view at
355 fps off and 59.8 on, the editor showing 58.8 to 59.3 frames a second, and 30.0 at `view.fps.max` 30; the RHI examples pass. The logs had
no errors; their only warnings were `GrowthBehind` while Sponza loaded.

## Deferred / follow-ups

- **Locking the hosted view to the editor's refresh** (back-pressure on `Writer::taken`): when the cap's occasional doubled or skipped frame
  shows in use, or a latency measurement needs the frame started right after the editor took the last.
- **A display change** while the editor runs (a window dragged to a monitor with another rate) is followed at the next frame through
  `Shell::displayRate`; a refresh rate that varies (VRR) is read as the display mode reports it.
