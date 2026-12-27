# 112. `view.vsync`: a window presents with vsync, a hosted view caps at its editor's display rate, and the editor lingers on its view's frames

Date: 2026-12-27

## Status

Accepted

Supersedes the part of [ADR 110](0110_app_shell_tools_idle_without_input.md) that has the tool's reason hold only the next frame, for the
editor's view frames: a new frame from the view holds the editor active for 100 ms.

## Context

A view in a window always presented with vsync (FIFO), and a hosted view rendered uncapped while active
([ADR 109](0109_view_paces_itself_idles_without_a_reason.md)), though the editor shows only the newest of its frames at the editor's display
rate ([ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)): above that rate the frames are rendered and never shown.
No setting picked between the two, and nothing told the view the rate its frames are shown at.

Capping the hosted view at the display rate showed a gap in ADR 110: the editor kept its display's rate only while each of its frames found
a new frame from the view. A view rendering at the display's rate often has none new for a frame of the editor's, which then fell to its
idle wait of 100 ms: the editor showed 13.9 frames a second of a view rendering 60.

## Decision

Decided with Henrik on 2026-12-27 ([plan_view_vsync.md](../plan_view_vsync.md)).

- **One bool, `view.vsync`, off by default.** On, the view's active rate follows the display its frames are shown on; off, it is uncapped.
  Off by default keeps the hosted view as it was; a window's view becomes uncapped, which it wasn't.
- **In a window the swapchain does it**: with vsync, or without, where a frame may tear (`RhiSwapchain::setVsync`, IMMEDIATE in Vulkan, FIFO
  kept with a warning where the surface lacks it). The RHI takes a bool, not a present mode, so the setting stays one switch.
- **Hosted, the pacing caps at the editor's display rate**, which the editor writes into the shared frames (`Header::displayMilliHz`) from
  its window's display mode; `view.fps.max` caps it too, the lower winning.
- **The editor lingers 100 ms on its view's frames**: a new frame holds it active for its idle frame time, so a view rendering at least 10
  frames a second is shown at the display's rate, and one idling at a frame a second lets the editor idle.
- Rejected:
  - back-pressure on the frames the editor took (`Writer::taken`), locking the view to the editor's refresh: a wake across the two processes,
    and a limit for an editor that idles; the cap gives the rate, and a frame now and then shown twice or skipped is acceptable in a 3D View;
  - a choice of present modes (mailbox, immediate, FIFO) in the setting: more than the switch needs;
  - on by default: a hosted view would change from today's uncapped;
  - waking the editor from the view at each frame: an eventfd beside the shared frames and a wake in the app shell, where the linger is a
    few lines.

## Consequences

- Easier: a hosted view with vsync on renders no frame the editor won't show; an uncapped window measures a scene's own cost.
- Harder: the cap isn't locked to the editor's refresh, so the rates drift and a frame is now and then shown twice or skipped; a window view
  tears with vsync off; the shared frames' version is 4, so an editor and the view it hosts must come from one build; an editor whose view
  renders 10 frames a second or more draws at its display's rate, as it did for an uncapped view.

## Verification

- Sources: [plan_view_vsync.md](../plan_view_vsync.md); ADRs 99, 109 and 110.
- Code: `RhiSwapchain::setVsync` and `vsync` (`src/rhi/rhiswapchain.h`, `RhiSwapchainVulkan::pickPresentMode`); `Renderer::render`'s vsync
  check, `RenderSnapshot::vsync`, `RendererState::swapchainVsync`; `Header::displayMilliHz`, `Reader::setDisplayRate`, `Writer::displayRate`
  (`src/sharedframes/`); `Shell::displayRate` (`src/appshell/appshell.cpp`); `ViewPane::takeFrame`; `FramePacing::setDisplayRate`, `capFps`
  and the `view.vsync` cvar (`src/view/framepacing.*`); the editor's `viewFrameLinger` (`src/apps/editor.cpp`).
- Checked: a window view on Sponza at 240 fps with vsync off and 60.0 on, toggled five times (IMMEDIATE and FIFO in turn); a hosted view at
  355 fps off and 59.8 on, the editor showing 58.8 to 59.3 frames a second (13.9 before the linger), 30.0 with `view.fps.max` 30; the view
  idle, the editor idle at 17.4 frames a second; the RHI examples with `--check --validation`.
