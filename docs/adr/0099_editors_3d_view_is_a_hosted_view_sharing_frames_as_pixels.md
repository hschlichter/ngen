# 99. The editor's 3D view is an ngen-view in its own process; its frames reach the editor as pixels in shared memory, its control over RPC

Date: 2026-12-21

## Status

Accepted; superseded in part: the view's menu bar and status bar in its frame by [104](0104_tools_that_change_the_scene_are_the_editors.md)
(the hosted view draws neither), the link of a view that attaches by [105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md)
(the editor subscribes to the view it hosts), its pacing ("One frame per frame the editor takes") by
[109](0109_view_paces_itself_idles_without_a_reason.md), and the rejection of the editor starting an asset server by
[111](0111_editor_starts_an_asset_server_when_its_directory_has_none.md)

## Context

`ngen-editor` ([ADR 98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md)) edits the stage, but its 3D view was a separate
ngen-view window beside it. Henrik asked for the 3D view inside the editor, the same as ngen-view, with one hard requirement: if the view
crashes, the editor still stands. The process split ([ADR 34](0034_process_split.md)) already keeps the authoring state in the editor.

The first version ([plan_editor_view.md](../plan_editor_view.md)) shared GPU images: the editor allocated them and exported them to the view,
the RHI gained cross-process memory, timeline semaphores and queue-family transfers, the app shell a Vulkan backend, and a Unix-socket link
carried the descriptors, frames, input and replay beside RPC. It worked, and a review Henrik asked for found it was more structure than the pane
needed: the pane reached past `WindowBackend` with a `dynamic_cast`, the shell carried a Vulkan frame hook for one tool, the socket library
mixed process supervision, a second protocol, GPU pacing and the replay, and the RHI knew about hosting. It was replaced before it was
committed. The copy it avoided, about 8 MB a frame at 1080p, costs about a millisecond.

## Decision

Decided by Henrik on 2026-12-21 ([plan_editor_view_pixels.md](../plan_editor_view_pixels.md)): option 2 of the review, then a second review
that cut what existing systems already did.

- **The view runs as a process of its own, `ngen-view --host=<fd>`**, headless ([ADR 100](0100_headless_view_renders_offscreen.md)), in
  its own session (`POSIX_SPAWN_SETSID`). A crash, a kill or a hang in it can't take the editor down.
- **The view draws its own ImGui into its frame**, as a window's view does: the menu bar, the windows, the status bar, the tools' labels.
- **Each finished frame is copied into memory the two processes share**: a memfd with three slots, a triple buffer (`src/sharedframes/`).
  The editor makes it, sized for its largest display, and the view inherits it at `posix_spawn`. A render extension added after the UI reads
  the backbuffer back, waits for the frame's fence after the submit, and copies the pixels into the slot it holds. The writer never waits for
  the reader to move a frame, the reader always takes the newest whole one, and nothing is left in `/dev/shm`.
- **The editor shows the newest frame as a texture of its SDL renderer.** `WindowBackend` gets a texture a tool fills from the CPU; the pixels
  are BGRA and sRGB-encoded on both sides. The editor has no Vulkan device.
- **One frame per frame the editor takes.** The view waits before it starts a frame until the render thread finished the last one and the
  editor took it (a futex in the shared memory), at most 100 ms.
- **Everything else is RPC and the view's own surface**, on the link the editor already has to every view that attaches: input goes through
  `view.host.input`, which pushes SDL events onto the view's queue, so the frame polls them as a window's; Reconnect stops a view with
  `view.quit`; a new view gets the camera of the last frame through `--camera`. An agent drives the hosted view by its own methods.
- **The view ends when the editor does**: it quits when its parent process changes (`getppid`).
- **Timings are the profiler's**: zones and plots on both sides, not records of their own.
- Rejected:
  - sharing GPU images across processes (the first version): the Vulkan backend, the socket protocol and the RHI's sharing, for a copy of
    about a millisecond;
  - the view in a window of its own beside the editor: the 3D view would not be a pane of the editor;
  - reading back straight into the shared memory (`VK_EXT_external_memory_host`): an optional extension for a copy that doesn't show yet;
  - an input source interface in the view: SDL's own queue takes the editor's events;
  - the editor starting an asset server, replaying console lines, and methods of its own for the view's screenshot, input and crash: the
    asset server is started as for any view, and the view's methods, `app.screenshot` and `kill` already do the rest;
  - a file in `/dev/shm`: it outlives both processes when they crash.

## Consequences

- Easier:
  - the editor stands through any crash of the view, and *Reconnect* starts a new one at the same camera;
  - the 3D view is ngen-view: every record, method and console command reaches it as any view's, and its frame matches a standalone run;
  - the editor is an app-shell tool like the others, on SDL's renderer; the renderer and the app shell know nothing of hosting.
- Harder:
  - each frame costs a readback and two copies: about 1 ms in the view at 845x849, 1.4 ms at 2560x1440, and the upload in the editor;
  - the view waits for its frame's fence before it publishes, so frames don't overlap on the GPU;
  - the shared frames are sized for the editor's largest display when the view starts; a larger display needs a new view;
  - the view's windows live inside the 3D View's frame: they can't be docked among the editor's panes.

## Verification

- Sources: [plan_editor_view_pixels.md](../plan_editor_view_pixels.md), [plan_editor_view.md](../plan_editor_view.md); ADR 34, ADR 98.
- Code:
  - `src/sharedframes/` (`Memory`, `Writer`, `Reader`, `FrameInfo`);
  - `src/view/hostedview.*` (`HostedView`, `FramePublisher`), `src/view/hostcommands.cpp` (`view.host.input`);
  - `WindowBackend::createTexture`, `updateTexture`, `destroyTexture`; `Shell::frameEvents`, `rpcPort`;
  - `src/editor/viewpane.*`, `viewprocess.*`, `childprocess.*`; `EditorViews::call`;
  - `src/apps/view.cpp` (`--host`), `src/apps/editor.cpp`.
- Checked headless (the plan's "Results"): the hosted view's screenshot byte-identical to a standalone view's; every frame published taken;
  a click picked a cube and the editor's selection followed; W held moved the camera; a crash left the editor standing and Reconnect brought
  the camera back; the view quit when the editor ended; no validation errors; nothing in `/dev/shm`.
- Not checked: the frame rate in a real window. Offscreen, SDL's GPU renderer has no vsync and the editor's loop took the GPU from the view.
