# 100. A headless ngen-view renders into images of its own, with no window and no SDL video driver

Date: 2026-12-21

## Status

Accepted

## Context

Agents and scripts ran ngen-view headless through SDL's offscreen video driver (`SDL_VIDEODRIVER=offscreen`): a window SDL draws nowhere, and a
swapchain on Vulkan's headless surface. The rendering depended on an environment variable and on the driver offering `VK_EXT_headless_surface`.

The editor's 3D view ([ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)) needed a view with no window at all, so
the RHI gained a device with no surface and an offscreen swapchain, and the view's ImGui backend a path with no window. A review proposed using
SDL's offscreen driver for the hosted view too, to remove those. Henrik chose to keep the offscreen render, and to make it the way ngen-view
renders headless.

## Decision

Decided by Henrik on 2026-12-21.

- **`ngen-view --headless` has no window**: the device has no surface (an `RhiWindow` without `createSurface`), and the renderer draws to an
  offscreen swapchain (`RhiDevice::createOffscreenSwapchain`) at the window's size, 2560x1440. A hosted view (`--host`) is headless.
- **The offscreen swapchain is an `RhiSwapchain`**: three images the device owns, each with a fence. Acquire waits only for the image's last
  frame; `resize` makes the next acquire out of date, so the renderer recreates it as it would a window's. The renderer doesn't change.
- **SDL runs only its event queue.** `SIGTERM` still arrives as a quit event, and a hosted view's input is pushed onto the queue. With no
  window SDL keeps no keyboard or mouse state, so the main loop keeps the keys held and the mouse from the events; the ImGui backend gives
  ImGui the events itself, with the frame's size as the display.
- **It is the preferred way to run the view headless**: the scripts, the `run-headless` skill and the docs use `--headless`.
  `SDL_VIDEODRIVER=offscreen` stays for what draws through SDL (the app-shell tools) and for the RHI examples, which have their own window glue.
- Rejected:
  - SDL's offscreen driver for the view: it depends on an environment variable and on `VK_EXT_headless_surface`;
  - an offscreen path beside the swapchain in the renderer: a second way to the backbuffer, and screenshots and overlays that could differ.

## Consequences

- Easier:
  - a headless run needs no environment and no surface extension, and its frames are a window's byte for byte;
  - the hosted view and a headless run are the same path, so each exercises the other.
- Harder:
  - two ways the view gets input: SDL's state with a window, the events' without; the window's path is unchanged.
- The RHI examples still run headless through SDL's offscreen driver.

## Verification

- Code: `RhiOffscreenSwapchain`, `src/rhi/vulkan/rhiswapchainoffscreenvulkan.*`, `RhiDeviceVulkan::init` with no `createSurface`;
  `ImGuiBackendVulkan` with no window; `src/apps/view.cpp` (`--headless`, `pollInput`, `WindowInput`).
- Checked: `--headless` on three_cubes at camera `8,4,6,-140,-20` is byte-identical to the screenshot of a run under SDL's offscreen driver,
  with validation on and no warnings; a headless view quits on `SIGTERM`.
