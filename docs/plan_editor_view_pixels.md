# The editor's 3D view as pixels in shared memory

**Status. Landed.** Option 2 of the viewhost/appshellvulkan review, chosen by Henrik on 2026-12-21, then cut down by a second review.
Supersedes [plan_editor_view.md](plan_editor_view.md). Recorded in
[ADR 99](adr/0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md) and [ADR 100](adr/0100_headless_view_renders_offscreen.md).

The 3D View pane keeps what [plan_editor_view.md](plan_editor_view.md) asked for: ngen-view in a process of its own, a crash that leaves the
editor standing, Reconnect, the view's own ImGui in the frame. What changes is how a frame crosses: the view renders into images of its own and
copies each finished frame into memory it shares with the editor, and the editor uploads the newest one into a texture of its SDL renderer.
Nothing on the GPU is shared.

## Current state

- `ngen-editor` runs in the app shell on SDL's renderer, with the Scene, Properties, Layers and History panes ([plan_editor.md](plan_editor.md)).
  A view attaches with `--editor`.
- [plan_editor_view.md](plan_editor_view.md) was built first, and not committed: the editor's images shared with the view (external memory, a
  swapchain whose images the host owns), a Vulkan backend for the app shell (`appshellvulkan`), and a Unix-socket link (`src/viewhost/`). A
  review found the pane reaching past `WindowBackend` with a `dynamic_cast`, which dereferenced null under any other backend, and more structure
  than the pane needed.
- ngen-view ran headless only through SDL's offscreen video driver.

## Scope

**In**

- **The RHI's offscreen swapchain** (`RhiDevice::createOffscreenSwapchain`): images the device owns, no window. Acquire waits only for the
  image's last frame; `resize` makes the next acquire OutOfDate. A device with no window (no `createSurface`).
- **`ngen-view --headless`**: no window, the offscreen swapchain at 2560x1440, SDL's event queue only. The preferred way to run the view
  headless, in place of `SDL_VIDEODRIVER=offscreen`.
- **`src/sharedframes/`**: frames in shared memory between two processes. A memfd the editor makes and the view inherits: a header, then three
  slots of BGRA pixels. A triple buffer: the writer never waits for the reader, the reader always takes the newest. A `taken` counter, which the
  writer can wait on (a futex), paces the writer to the reader. No Vulkan, SDL or RPC.
- **`src/view/hostedview.*`**: the hosted view's code. It maps the frames, renders at the size the editor asks for, publishes frames (a render
  extension that reads the backbuffer back), paces the main loop, pushes the editor's input onto SDL's queue (`view.host.input`), and quits when
  the editor is gone.
- **The editor's pane** on the SDL renderer: a texture filled from the newest frame. `WindowBackend` gets a texture interface (create, update,
  destroy), so no tool reaches past it.
- **Control over RPC**: the pane calls the view's methods on the editor's existing link to its views (`EditorViews::call`): input through
  `view.host.input`, `view.quit` on Reconnect. The camera of the last frame goes on the new view's `--camera` flag.
- **`src/editor/childprocess.*`**: starting and reaping a child (`posix_spawn`, a new session, a pidfd, one fd passed).

**Not built, from the first version and the first draft of this plan** (the second review)

- The editor starting an asset server: the view needs one as any view does.
- Console lines replayed to a new view (`viewpane.run`, `view.console.run`): an agent calls the view's methods directly.
- `viewpane.stop` and the Stop button; `viewpane.screenshot` (`app.screenshot` and the view's `view.screenshot` cover it); `viewpane.input`
  (the view's `view.host.input`); `view.debug.crash` (`kill -SEGV`).
- An input source interface in the view: SDL's queue takes the editor's events.
- Rolling timings in records (`RecentMs`): the profiler's zones and plots.
- `Tool::stop` in the app shell: SDL frees a renderer's textures with it.

**Out**

- Zero-copy frames (`VK_EXT_external_memory_host` to read back straight into the shared memory): an optional extension, asked for only if the
  copy shows in the frame times.
- The RHI examples on the offscreen swapchain: they keep SDL's offscreen driver and their own window glue.

## Decisions

1. **The pacing.** One frame per frame the editor takes. The view's main loop waits before it starts a frame until the render thread has
   finished the last one, and the editor has taken it (100 ms at most, so a minimized editor only slows the view to 10 frames a second). The
   input a frame takes is the newest when the frame starts.
   - The alternative: wait in the render thread. It's simpler, but the snapshot it renders is a frame old when the wait ends.
2. **The frame's publication.** The view's render thread waits for the frame's fence right after the submit (`Renderer::waitForFrame`, which
   `afterSubmit` allows), then copies the readback into the slot. A frame waiting for the next use of its frame context would arrive two frames
   late.
3. **Where the memory comes from.** The editor makes a memfd per view, sized for three frames of its largest display, and the view inherits it
   at `posix_spawn` (`--host=<fd>`). Its pages are only allocated as frames are written, and nothing is left in `/dev/shm` when either process
   dies.
4. **The editor's death.** The hosted view quits when its parent process changes (`getppid`).
5. **Headless renders offscreen** (Henrik, after the second review): the offscreen swapchain stays, and becomes how ngen-view runs headless,
   instead of the hosted view moving onto SDL's offscreen driver.

## Steps

1. RHI: the device with no window; `RhiOffscreenSwapchain` and `RhiSwapchainOffscreenVulkan`.
2. `src/sharedframes/sharedframes.{h,cpp}`: `Memory`, `Writer`, `Reader`.
3. `src/view/hostedview.{h,cpp}`: `HostedView` (frames, size, pacing, input, status) and `FramePublisher` (a `RenderExtension`);
   `view.host.input` in `hostcommands.cpp`.
4. `src/apps/view.cpp`: `--headless` and `--host=<fd>`; with no window, SDL's events only, and the keys and mouse kept from the events.
5. App shell: `WindowBackend::createTexture`, `updateTexture`, `destroyTexture` on `WindowBackendSdl`; `Shell::frameEvents`, `rpcPort`.
6. Editor: `ChildProcess`, `ViewProcess`, `ViewPane` on `Reader` and `EditorViews::call`; the profiler's records.
7. `build.cpp`, the READMEs, `GLOSSARY.md`, the `run-headless` skill and the hero script on `--headless`, ADRs 99 and 100, the plan index.

## Visibility

- **Records**: the editor's `viewpane` (state, pid, how the last one ended, the shared frames, the frame shown, frames shown and skipped, input
  sent, the pane's size and a fixed size, the camera a new view gets), and the profiler's `zones` and `plots` in the editor (`ViewUpload`,
  `3D View frame interval ms`, `3D View input to frame ms`). The view's `status.host` (the size, frames published and taken, waits that reached
  100 ms, input, the editor's pid and whether it's gone) and its zones `HostWaitForTurn`, `HostWaitFrame`, `HostCopyFrame`.
- **RPC methods**: on the view, `view.host.input`. On the editor, `viewpane.reconnect` and `viewpane.resize`.
- **Console commands**: `view-reconnect`, `view-resize`.
- **UI**: the 3D View pane, with the view's own ImGui in the frame, and *Reconnect*.

## Verification

- A hosted view's screenshot (`view.screenshot` on the view, at a size fixed by `viewpane.resize`) is byte-identical to a standalone view's
  screenshot of the same scene, camera and size. So is `ngen-view --headless --screenshot`.
- `viewpane` shows `framesSkipped` near 0, and the view's `published` equals `taken`, with an offscreen editor.
- A click and a held key through `view.host.input` pick and move the camera.
- `kill -SEGV` of the view: the editor shows the signal, and Reconnect brings a new view at the same camera. The editor's end: the view logs
  `HostClosed` and exits.
- No validation errors in the view (`--validation` passed on by the editor), and no warnings in either log beyond those a check causes.
- `fd` finds no `ngen` entry in `/dev/shm` after either process dies.

## Where the code differs

- The editor keeps `--validation` and passes it on to its view (`ViewProcess::Options::viewArgs`).
- The editor doesn't ask its view to quit when it ends: the view's parent changes, and it quits by itself (`HostClosed`).
- The editor's attach event for its hosted view is `HostedViewAttached`; `ViewAttached` stays the event of any view attaching.

## Results

Checked headless on three_cubes, the editor offscreen on SDL's software renderer, the view under validation:

- `ngen-view --headless --screenshot` at camera `8,4,6,-140,-20` is byte-identical (`cmp`) to the screenshot of a run under SDL's offscreen
  driver, and so is the hosted view's `view.screenshot` at 2560x1440 (`viewpane.resize`, `view.camera.set`).
- Every frame the view published was taken (`published` = `taken`), `framesSkipped` 0, about 18 frames a second at the software renderer's
  55 ms frame (`3D View frame interval ms`). The upload took 0.2 ms (`ViewUpload`); the copy, before the second review, 1.1 ms at 845x849 and
  1.4 ms at 2560x1440.
- A click through `view.host.input` picked `/World/Cube_2`, and the editor's selection followed; W held for a second moved the camera; a text
  event went through.
- `kill -SEGV` of the view: the editor stood, `viewpane` showed signal 11, and Reconnect started a view at the camera of the last frame.
- The editor's `SIGTERM`: the view logged `HostClosed` and its process ended 240 ms later, its teardown included. A `--headless` view quits on
  `SIGTERM`.
- No validation errors; the only warning was the crash caused on purpose. Nothing in `/dev/shm`.

Not checked: a real window. Offscreen, SDL's GPU renderer has no vsync, so the editor's loop spun at 5,000 frames a second and took the GPU
from the view (215 ms frames); a window's renderer has vsync on (`WindowBackendSdl`), which should cap it at the display's rate. Not checked
either: the `3D View input to frame ms` plot, which only the pane's own forwarding feeds.

## Deferred / follow-ups

- Zero-copy readback (see Out), if `HostCopyFrame` shows in the view's frame time.
- Several views in one editor: a memfd and a pane each. Nothing here is single-view but the pane.
- The RHI examples on the offscreen swapchain, if SDL's offscreen driver gets in the way.
- An app-shell frame cap when vsync can't hold, if headless editor runs need the GPU renderer.
