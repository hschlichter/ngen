# The editor's 3D view: ngen-view rendering into the editor's images

**Status. Superseded by [plan_editor_view_pixels.md](plan_editor_view_pixels.md).** Built, then replaced before it was committed: sharing
GPU images across processes took a Vulkan backend in the app shell, a socket protocol beside RPC and cross-process sharing in the RHI, where
copying pixels through shared memory costs about a millisecond a frame. Decisions locked 2026-12-21: 1 and 2 by Henrik, the rest as proposed,
and the GPU reset as B.

The editor ([plan_editor.md](plan_editor.md)) gets a 3D View pane. ngen-view renders in a process of its own, exactly as it does standalone, but
its final image lands in images that the editor owns instead of a window's swapchain. If the view crashes, the editor keeps running: its state, its
panes and the view's last frame stay. A *Reconnect* button starts a new ngen-view and connects it.

## Current state

- **The renderer presents to an `RhiSwapchain`** (`src/rhi/rhiswapchain.h`), per frame:
  1. it acquires an image (`Renderer::render`, `src/renderer/renderer.cpp:959`);
  2. it imports that image into the frame graph as `backbuffer` (`:996`);
  3. it blits the frame to it, then draws the overlays (debug lines, gizmos, the UI) on it (`:1228`–`:1239`);
  4. it presents (`:1315`).
  - Screenshots read the backbuffer back after the overlays (`src/rendertools/rendertools.cpp`).
- **The device needs a window.** `RhiDevice::init(const RhiWindow&, …)` creates a surface (`src/rhi/rhiwindow.h`). The only device extensions are
  the swapchain, calibrated timestamps, the memory budget and mesh shaders (`src/rhi/vulkan/rhidevicevulkan.cpp:449`–`488`). Nothing exports or
  imports memory or semaphores.
- **Input is SDL events.** `pollInput` (`src/apps/view.cpp:89`) handles each event: the hooks (ImGui, gizmos) first, then the view's controls.
  It reads the held keys and the mouse with `SDL_GetKeyboardState` and `SDL_GetMouseState`.
- **ngen-view's UI** is ImGui drawn by `ImGuiBackendVulkan` (`src/imguibackendvulkan.h`) on the render thread, an overlay pass on the backbuffer.
- **The app shell** draws with SDL's renderer only (`src/appshell/windowbackendsdl.*`). Its README defers a Vulkan backend until a tool needs a 3D
  viewport.
- **This machine**: RADV on the Radeon 890M supports `VK_KHR_external_memory_fd` and `VK_KHR_external_semaphore_fd`. Yama's `ptrace_scope` is 1,
  so `pidfd_getfd` works only on a process's own children.

## Scope

**In**

- **A Vulkan window backend for the app shell** (`appshellvulkan`): the RHI device, the swapchain, and ImGui through `ImGuiBackendVulkan`. The
  editor uses it.
- **External images and timeline semaphores in the RHI**: create exportable, export as a file descriptor, import; read a timeline value without
  blocking.
- **A device with no window** (`RhiWindow` with no surface), picked to match a given device UUID.
- **`RhiSwapchainExternal`**: a swapchain whose images come from the editor. The renderer draws to it unchanged.
- **`src/viewhost/`**: the link between an editor and the view it hosts, over a Unix socket. It carries:
  - images and semaphores as file descriptors;
  - frame and release messages;
  - forwarded input;
  - the size;
  - the lifetime (the socket closing).
- **ngen-view `--host=<socket>`**: no window and no ImGui. It renders into the editor's images and takes the editor's input.
- **The editor's 3D View pane**:
  - the newest finished image;
  - input forwarded while the pane is hovered or focused;
  - resizing with the pane;
  - *Reconnect*;
  - a stopped view's last frame, dimmed, with the reason.
- **The editor starts what it needs**: the view on scene open and on *Reconnect*, and an asset server if none answers in its directory.
- **Replay on reconnect**: the scene, the camera, the view mode, the selection, and the cvars changed from the editor.

**Out**

- The view's ImGui windows: they become editor panes in [plan_view_windows.md](plan_view_windows.md). Until then, they are not shown in hosted mode.
- The viewport layers that the LOD and Streaming tools draw with ImGui (labels, rings). They need the view's camera in the editor. Deferred.
- Several views in one editor; remote views (video streamed from another machine). Deferred.
- Recovering the editor from a GPU reset (Open questions).
- Platforms other than `linux-vulkan`. The build has no other.

## Decisions

1. **The editor allocates the images** (locked 2026-12-21, Henrik). The editor creates three colour images and one timeline semaphore, exportable,
   and hands them to the view. The view imports them and renders into them.
   - When the view dies, the editor's objects are untouched. The last finished image is still in the editor's memory and still shown.
   - *Reconnect* hands the same images to the new view.
   - Rejected: the view allocates and exports, as in the pasted design. The editor would have to copy each frame, or lose the last one when the
     view dies.
2. **`VK_KHR_external_memory_fd` and `VK_KHR_external_semaphore_fd`** (approved 2026-12-21, Henrik). They are enabled when a device is created
   with `RhiDeviceOptions::externalImages`. Only the editor and a hosted view ask for them, and the standalone view runs as before.
   - Rejected: copying through the CPU into shared memory, about 8 MB a frame at 1080p each way, plus a frame of latency.
3. **The editor's images reach the renderer as a swapchain** (locked 2026-12-21). `RhiSwapchainExternal` implements `RhiSwapchain`:
   - `acquireNextImage` takes a slot the editor has released, and signals the binary semaphore the renderer waits on, with an empty submit;
   - `present` signals the timeline semaphore with the frame's value, through an empty submit that waits on the render-finished semaphore. It
     then sends `frame {slot, value}`;
   - a resize makes `acquireNextImage` return `OutOfDate`, so the renderer recreates as it does for a window, and `recreate` takes the new images.
   - The renderer only learns where its swapchain comes from. The image's final layout becomes shader-read instead of present, and the image is
     released to `VK_QUEUE_FAMILY_EXTERNAL`.
   - The frame graph, the passes, the overlays and screenshots are unchanged. So the hosted view's image is the standalone view's image.
   - Rejected: a blit into an extra target next to `BlitToBackbuffer`. It needs a second path through the renderer, and the overlays would differ.
4. **A Unix socket carries the link, not the RPC endpoint** (locked 2026-12-21). File descriptors travel only over a Unix socket (`SCM_RIGHTS`). The RPC
   endpoint is TCP on loopback. `pidfd_getfd` can't be used either: the view would pull from its parent, which yama's setting 1 refuses.
   - The editor listens on `.ngen-discovery/editor-<pid>.sock`.
   - The view connects with `--host=<path>`.
   - Messages are small JSON objects, one per frame of the socket, with descriptors attached.
   - RPC stays the way to everything else: records, methods, the log.
   - `src/viewhost/` has no Vulkan: it deals in descriptors and plain structs.
5. **The editor never waits on the view** (locked 2026-12-21). Each editor frame does the following:
   - it reads the timeline's value with `vkGetSemaphoreCounterValue`, which doesn't block;
   - it shows the newest slot whose `frame` message has arrived and whose value has been reached;
   - it sends `release {slot}` for the slot it stopped showing, once the editor's own frame that sampled it has finished.
   - If the view stops (crashed, killed, `SIGSTOP`, a hung CPU thread), no value advances and the last finished slot stays on screen.
   - The view writes only slots that have been released. So a view that dies in the middle of a frame leaves the shown image intact.
6. **The view has no window, no ImGui and no SDL video when it is hosted** (locked 2026-12-21).
   - Its device is created with no surface and with the editor's device UUID (`RhiDeviceOptions::deviceUuid`). A mismatch exits with
     `HostDeviceMismatch`.
   - The input source replaces SDL's event queue (Decision 7).
   - Everything else in `ViewFrame` is unchanged: streaming, picking, gizmos, records, methods, `--script`.
7. **Input is forwarded as the view's own input** (locked 2026-12-21).
   - `pollInput` takes its events and its held keys and mouse from an `InputSource`:
     - `InputSourceSdl`, today's code;
     - `InputSourceHost`, the editor's messages: SDL events re-made from `input {events, keys, mouse}`.
   - The view's controls and hooks don't change. Pixel positions are in the image's pixels, because the editor maps the pane to the image.
   - The editor sends input only while the 3D View pane is hovered, or holds the mouse after a click in it.
8. **The view's lifetime follows the link** (locked 2026-12-21).
   - The editor starts the view detached: `posix_spawn` with its own session, so a crash in either process doesn't signal the other.
   - The view exits when the socket closes, because a hosted view has nothing to show without its editor.
   - The editor notices a stopped view in two ways:
     - the socket closes (EOF);
     - a `pidfd` for the child becomes readable, which also gives the exit status or signal.
   - Rejected: the view outlives the editor, as [plan_editor_split.md](plan_editor_split.md) decision 6 has for side-by-side views. That made
     sense for a view with a window, not for a hosted one.
9. **The editor keeps what it replays** (locked 2026-12-21). `ViewSession` in the editor holds:
   - the scene path;
   - the camera pose, from each `frame` message (eye, target, field of view);
   - the view mode;
   - the selection, from `EditorSession`;
   - the cvars set through the editor, from [plan_view_windows.md](plan_view_windows.md)'s panes.
   - On `hello` from a new view, the editor sends them with the images, before the first frame.
10. **The editor starts an asset server when none answers** (locked 2026-12-21). It starts one in its working directory, detached and outliving the editor,
    as `ngen-cli asset-server` would. Without one, a view exits at start-up.

## Steps

1. **RHI: external images and semaphores**, in `src/rhi/rhitypes.h`, `rhidevice.h` and `vulkan/`:

   ```cpp
   struct RhiDeviceOptions {
       bool enableValidation = false;
       RhiMessageHandler onMessage;
       bool externalImages = false;               // enables VK_KHR_external_memory_fd and VK_KHR_external_semaphore_fd
       std::optional<std::array<uint8_t, 16>> deviceUuid;  // pick this physical device, or fail
   };

   struct RhiExternalImage {
       int fd = -1;                               // owned by whoever holds the struct
       uint64_t allocationSize = 0;
       uint32_t width = 0;
       uint32_t height = 0;
       RhiFormat format = RhiFormat::Undefined;
   };

   // RhiDevice
   virtual auto deviceUuid() const -> std::array<uint8_t, 16> = 0;
   virtual auto createExportableTexture(const RhiTextureDesc& desc) -> RhiTexture* = 0;
   virtual auto exportTexture(RhiTexture* texture) -> std::expected<RhiExternalImage, RhiError> = 0;
   virtual auto importTexture(const RhiTextureDesc& desc, RhiExternalImage image) -> RhiTexture* = 0;  // takes the fd
   virtual auto createTimelineSemaphore(uint64_t initial, bool exportable) -> RhiSemaphore* = 0;
   virtual auto exportSemaphore(RhiSemaphore* semaphore) -> std::expected<int, RhiError> = 0;
   virtual auto importTimelineSemaphore(int fd) -> RhiSemaphore* = 0;
   virtual auto semaphoreValue(RhiSemaphore* semaphore) -> uint64_t = 0;  // never blocks
   ```

   - `RhiWindow` with no `createSurface` means no surface. `createSwapchain` then fails, and `RhiSwapchainExternal` is the only swapchain.
   - A new RHI example, `ngen-example-shared`, runs two devices in one process. It exports from one, imports into the other, and checks the pixels
     with `--check --validation`.
2. **`RhiSwapchainExternal`**, in `src/rhi/vulkan/rhiswapchainexternalvulkan.*` (Decision 3), with the interface in `src/rhi/rhiswapchain.h`:

   ```cpp
   struct RhiExternalSwapchainDesc {
       std::vector<RhiExternalImage> images;      // the editor's slots
       int timelineFd = -1;
       uint64_t generation = 0;
   };

   // RhiDevice
   virtual auto createExternalSwapchain(RhiExternalSwapchainHost& host) -> RhiSwapchain* = 0;

   // Given by the caller: where images come from and where frames go.
   class RhiExternalSwapchainHost {
   public:
       virtual ~RhiExternalSwapchainHost() = default;
       virtual auto takeImages() -> std::optional<RhiExternalSwapchainDesc> = 0;  // new set after a resize
       virtual auto releasedSlot() -> std::optional<uint32_t> = 0;                 // never blocks
       virtual auto framePresented(uint32_t slot, uint64_t value) -> void = 0;
   };
   ```

   - With no slot released, `acquireNextImage` returns a new `RhiError::NotReady`. The renderer skips the frame, as it does on `OutOfDate`, and logs
     `HostFrameSkipped` once per run of skips.
3. **The renderer takes its swapchain from its caller**:
   - `Renderer::init(device, swapchain, …)`, with `view.cpp` making a window's or a host's swapchain;
   - the final layout and the release to `VK_QUEUE_FAMILY_EXTERNAL` follow from a flag on the swapchain (`presentsToHost()`).
4. **`src/viewhost/`**, no Vulkan:
   - `viewhostprotocol.h`: the messages:
     - from the view: `hello {pid, deviceUuid, protocol}` and `frame {slot, value, generation, camera}`;
     - from the editor: `images {generation, width, height, format, slots, allocationSize}` with fds, `release {slot}`,
       `input {events, keys, mouse}`, `replay {editorPort, scene, camera, viewMode, selection, cvars}` and `quit`.
   - `viewhostsocket.*`: a Unix socket, non-blocking, with `SCM_RIGHTS`.
   - `ViewHost` (the editor's side):
     - `listen`, `spawn(scene)`, `poll()`;
     - the state: `Stopped`, `Starting`, `Connected`, with the exit status or signal;
     - the images it was given, the newest finished slot, and `send(input)`;
     - a `pidfd` for the child.
   - `ViewHostClient` (the view's side), which implements `RhiExternalSwapchainHost` and `InputSource`.
5. **ngen-view `--host=<path>`** (`src/apps/view.cpp`, `src/view/`):
   - no SDL window or ImGui;
   - the device with no surface, `externalImages`, and the editor's UUID;
   - `InputSource` in `pollInput`;
   - the hooks (`ViewHooks`) without the UI;
   - it quits when the link closes, logging `HostClosed`;
   - it attaches to the editor as `--editor` does ([plan_editor.md](plan_editor.md) Decision 4): the `replay` message carries the editor's RPC
     port, so selection and gizmo edits take the same path as a side-by-side view's.
6. **`appshellvulkan`**, in `src/appshell/windowbackendvulkan.*`, a library of its own so the SDL-renderer tools don't link the RHI:
   - an SDL window with Vulkan, the RHI device (`externalImages`), a swapchain, and `ImGuiBackendVulkan` used on one thread;
   - `writeScreenshot` from the swapchain image;
   - `registerTexture(RhiTexture*)` for the 3D View pane;
   - `ImGuiBackendVulkan` moves from `src/` into a library both use, `src/imguivulkan/`.
7. **The 3D View pane**, in `src/editor/viewpane.*`:
   - `ImGui::Image` of the newest finished slot, scaled to fit with the image's aspect ratio;
   - a new image set when the pane's size in pixels changes;
   - input forwarding (Decision 7);
   - an overlay with the view's state:
     - starting: a spinner and the log's last line;
     - stopped: the last frame dimmed, "View stopped: signal 11", and *Reconnect*;
   - `ViewSession` for the replay (Decision 9).
   - The editor starts the asset server and the view when a scene opens.
8. **Docs**:
   - `src/viewhost/README.md`: the protocol, the life of a frame, the lifetime, with an SVG diagram in `screenshots/viewhost_frame.svg`;
   - `src/rhi/README.md`: external images and the swapchain from a host;
   - `src/renderer/README.md`: the swapchain from the caller;
   - `src/view/README.md`: hosted mode;
   - `src/appshell/README.md`: the Vulkan backend;
   - `src/editor/README.md`: the 3D View pane;
   - `GLOSSARY.md`: Hosted view, View host, Slot (a new meaning, added to the list of multi-meaning words);
   - ADRs for the hosted view (Decisions 1, 3, 4, 8) and the external-image extensions;
   - `docs/README.md`.

## Visibility

- **Editor records**: `viewhost`, which holds:
  - the state, the pid, and the exit status or signal;
  - the generation, the size and the slots;
  - the newest value shown;
  - frames received, frames skipped, the frame interval, input events sent;
  - the replay sent.
- **Editor methods and console commands**:
  - `viewhost.reconnect` (`view-reconnect`);
  - `viewhost.stop` (`view-stop`);
  - `viewhost.resize {width, height}` (`view-resize`), for scripts with no mouse;
  - `viewhost.input {events}`, for scripts that drive the camera;
  - `viewhost.screenshot {path}` (`view-screenshot`): the shown slot read back to a PNG, without the pane's overlay.
- **Log events in the editor**: `ViewStarted`, `ViewConnected`, `ViewStopped` (with exit status or signal), `ViewImagesCreated`,
  `ViewReplaySent`, `AssetServerStarted`.
- **ngen-view in hosted mode**:
  - the `status` record gains `host {socket, generation, slots, framesSkipped}`;
  - the log events `HostConnected`, `HostImagesImported`, `HostFrameSkipped`, `HostClosed`, `HostDeviceMismatch`;
  - a debug method `view.debug.crash {how: abort|segv}`, compiled out of `gamerelease` as the endpoint is, so crashes can be tested.
  - Its records and methods are unchanged, so `ngen-introspect` and agents reach it as they reach any view.
- **Windows**:
  - the 3D View pane and its overlay;
  - the Engine Map gains the host link.
- **RHI**: `allocations()` marks exported and imported textures. The Memory window shows them.

## Verification

- **RHI**: `ngen-example-shared --check --validation` passes, with pixel equality and no validation errors.
- **The same picture**:
  - At the same camera and size, the 3D View's image is byte-identical to the standalone view's `--screenshot` on `three_cubes` and on the
    streaming test world's castle.
  - The editor writes its image with `viewhost.screenshot` (a method that reads the shown slot back).
- **A crash leaves the editor standing**, for `kill -9`, `kill -SEGV` and `abort()` in the view (through a debug method, `view.debug.crash`):
  - the editor's frame counter (`app.window`) keeps advancing;
  - `viewhost` shows `Stopped` with the signal;
  - the `editor` record is unchanged;
  - the pane shows the last frame: a screenshot after the crash equals the one before, apart from the overlay;
  - no errors in the editor's log apart from `ViewStopped`.
- **A hung view**: after `kill -STOP`, the editor keeps advancing frames. After `kill -CONT`, frames arrive again.
- **Reconnect**:
  - `viewhost.reconnect` starts a new pid that reaches `Connected`;
  - after the replay, the new view's `status` record has the camera, the view mode and the selection from before;
  - its first frame equals the last one before the crash, once the scene is loaded.
- **Resize**: `viewhost.resize {800, 600}`, then the view's `status` shows 800×600, `HostImagesImported` with the new generation, and the old
  images are freed (`viewhost` slots).
- **Input**: `viewhost.input` with W held for 30 frames moves the view's camera as the same keys do in a standalone view. A left click picks:
  the `editor` record's selection becomes the picked prim.
- **Standalone view**: `--screenshot` and the record tests from the run-headless skill are unchanged, and no external-memory extension is enabled
  (the `render` record's device extensions).

## Open questions

- **A GPU reset.** Separate processes guard against CPU crashes, not GPU faults. A fault or hang in the view can reset the GPU and give the editor
  `VK_ERROR_DEVICE_LOST` too. Options:
  - A. The editor rebuilds its device, swapchain, ImGui backend and images, then reconnects. This works, but it is a recovery path that is rarely
    run.
  - B. The editor saves (autosave already has) and exits with a message.
  - **Locked B** (2026-12-21): the editor saves and exits with a message; A is deferred until a reset happens in practice.

## Deferred / follow-ups

- **Viewport layers in the editor** (the LOD and Streaming labels). The editor draws them over the image from the view's records and the camera
  in `frame`. Trigger: [plan_view_windows.md](plan_view_windows.md) moves those tools.
- **The view's GPU images in panes** (Frame Graph thumbnails, Capture, Frame Debugger, the texture inspector): more exported images over the same
  link. Trigger: those windows are wanted in the editor.
- **Several views** (cameras, view modes) in one editor. Trigger: a need to compare.
- **Remote views**: encoded video through the same `ViewHost` interface. Trigger: a device that isn't this machine.
- **Recovering from a GPU reset** (Open questions A).
