# ngen-view's windows from records, in the view and as editor panes

**Status. Superseded by [plan_editor_tuning.md](plan_editor_tuning.md).** Not built. The hosted view draws its own windows into its frame
([ADR 99](adr/0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)), so the editor shows them without moving them; what moves is
what edits authored data. Decisions locked 2026-12-21: 1 by Henrik, the rest as proposed.

ngen-view's debug windows are drawn by the same code in two places. In the standalone ngen-view they are windows, as today. In the editor
([plan_editor.md](plan_editor.md)) they are panes beside the hosted 3D view ([plan_editor_view.md](plan_editor_view.md)). They read records and
call methods, through a link that is in-process in the view and RPC in the editor.

## Current state

- **ngen-view has 15 windows** (`src/ui/`; `src/ui/viewui.h:160`–`197` holds their `show*` flags):
  - Hierarchy, Render Debug, Frame Graph, Capture, Frame Debugger, GPU Scene, Culling, Counters, Memory, Performance, Cvars, Camera, Assets, LOD
    and Streaming;
  - and a Debug View window that opens by itself, the menu bar, the status bar and the budget overlay.
  - Each opens through `uistyle::beginWindow`.
  - `UiHooks::drawUi` (`src/ui/uihooks.cpp:95`) draws them between `imgui.beginFrame` and `endFrame`.
  - The `window` console command, the `view.window` method and the `windows` record toggle them (`src/ui/uicommands.cpp`).
- **Every window reads engine state directly.** No window reads a record, for example:
  - Hierarchy reads `ViewScene::queryPrim`;
  - Culling reads `CullResult`;
  - Memory reads `RenderDebugSnapshot`;
  - Performance reads `profile::frameHistory`.
  - Windows hand requests back through `ViewUI` fields that `ViewFrame` reads once a frame (`takeEditRequest`, `takeGoToRequest`,
    `takeRepackRequest`, `takeTextureInspectRequest`).
- **Records and methods cover most of it already** (`src/view/*commands.cpp`, `src/tools/`, `src/rendertools/`):

  | Window | Records and methods today |
  |---|---|
  | Hierarchy | `view.prims.get` and `.children` (the same `queryPrim`), `view.variant.*`, `view.payload.*`, `view.select`, `view.camera.frame`, `view.assetsOf`; record `hierarchywindow` |
  | Cvars | record `cvars`; `cvar.get`, `cvar.set`, `cvar.reset` |
  | Culling | records `culling`, `cvars`; `cvar.set` |
  | Counters | record `counters` |
  | Memory | record `memory` |
  | Camera | records `status`, `debugcamera`; `view.camera.*` |
  | Assets | record `assets`; `view.gotoAsset`, `view.repack`, `view.assetsOf` |
  | LOD | records `lod`, `lodtool`, `lodgroups`; `view.lod.*` |
  | Streaming | records `streaming`, `streamingtool`; `view.streaming.*` |
  | GPU Scene | `introspect.gpuscene`; record `gpuscene` |
  | Render Debug | records `render`, `pipelines`, `cvars`; `cvar.set`, `view.inspect` |
  | Performance | records `profile`, `zones`, `plots`; the timeline only as a trace file (`introspect.profile`) |
  | Frame Graph, Capture, Frame Debugger | `introspect.frame`, `capture.request`; they show GPU textures with `ImGui::Image` |

- **Records are polled** (`src/rpc/README.md`, Known gaps). Some answer a few frames later (`render`, `memory`, `counters`, `lodtool`,
  `lodgroups`).
- **ADR 34** rejected moving the view's windows into the introspection tool: "data is best looked at where it is used". The editor shows the
  view's picture, so it is a place where the data is used. The windows stay in the view too.

## Scope

**In**

- **`src/viewwindows/`**, a library with ImGui, `uistyle`, `uiwidgets` and nlohmann/json, and no engine headers. It holds the windows that can
  draw from records, and `ViewLink`, the interface they read and call through.
- **`ViewLinkLocal`** in ngen-view, which answers from the view's registry in-process, and **`ViewLinkRemote`** in the editor, which answers over
  RPC without blocking a frame.
- **Records made complete** where a window needs more than its record has today.
- **The windows moved**, in this order: Cvars, Culling, Counters, Memory, Camera, Assets, Hierarchy, LOD, Streaming, GPU Scene, Render Debug
  (without its texture inspector), Performance.
- **The editor** shows each moved window as a pane, opened from a View menu, with its layout kept by the shell.
- **The standalone view** draws the same windows as today, with the same menu, shortcuts, `view.window` and `windows` record.

**Out**

- **The windows that show GPU textures**: Frame Graph, Capture, Frame Debugger, and Render Debug's texture inspector. They stay view-only, and
  in-process. They need the view's images in the editor ([plan_editor_view.md](plan_editor_view.md), Deferred).
- **Debug View's readout under the mouse.** Its legend moves; the readout needs the hosted pane's mouse position. Deferred.
- **The tools' viewport layers** (LOD and Streaming labels and rings), which are drawn over the 3D image. Deferred in
  [plan_editor_view.md](plan_editor_view.md).
- **The menu bar, status bar and budget overlay.** The editor has its own menus. Its status line shows the `status` record's frame and memory
  numbers.
- **A subscription for records** instead of polling. Deferred.

## Decisions

1. **The windows draw from records** (locked 2026-12-21, Henrik).
   - A window reads records and calls methods only through `ViewLink`.
   - ngen-view gives it a link that calls the registry in-process; the editor gives it a link over RPC.
   - There is one drawing code path, and every value a window shows is reachable by an agent as a record. That is the project's rule anyway.
   - Rejected:
     - typed models with two fills: two paths per window that drift apart;
     - a generic record view only: not the same windows.
2. **`ViewLink` is asynchronous and keeps the last answer** (locked 2026-12-21).

   ```cpp
   namespace viewwindows {

   struct RecordState {
       const nlohmann::json* value = nullptr;  // the last answer, null until one arrived
       uint64_t frame = 0;                     // the view's frame it was taken at
       bool stale = false;                     // the link is down; value is the last one
   };

   class ViewLink {
   public:
       virtual ~ViewLink() = default;
       // Asks for the record if no request for it is in flight, and returns what arrived last. Never blocks.
       virtual auto record(std::string_view name, const nlohmann::json& params = {}) -> RecordState = 0;
       // Sends a method call; done() runs on the main thread with the result or the error, in a later frame.
       virtual auto call(std::string_view method, nlohmann::json params, std::function<void(std::expected<nlohmann::json, std::string>)> done = {}) -> void = 0;
       virtual auto connected() const -> bool = 0;
   };

   }
   ```

   - A window asks for its records every frame it is open. A record is fetched again only when the previous answer has arrived, so the rate
     adapts to how fast the view answers.
   - In the view, an answer arrives within the same frame for most records. For a record that answers later, it arrives in the frame it
     completes.
   - When the view is down in the editor, `stale` is set and the window greys its values. It doesn't empty them.
3. **Each window decodes its records into a plain struct** (locked 2026-12-21). An example is `CullingData` from the `culling` record. The window draws
   the struct, so a missing field shows as missing, and the window doesn't crash. The struct and its decoder live in the window's file; the
   record's encoder stays in the engine.
4. **Records grow where a window needs more** (locked 2026-12-21). Each window's step lists the fields it adds:
   - Performance needs the timeline: `profile.frames {since}` returns the frames and zones recorded after a frame number, a bounded number at a
     time.
   - Render Debug's Frame tab needs the frame graph's passes as a record. `introspect.frame` has them; the window reads that method's result.
5. **In the view, the windows stay where they are drawn now** (locked 2026-12-21).
   - `UiHooks::drawUi` keeps drawing them, now through `viewwindows::draw*` with a `ViewLinkLocal`.
   - Requests that went through `ViewUI` fields become method calls, for example `takeRepackRequest` becomes `view.repack`.
   - The `ViewUI` fields go once no window uses them.
6. **ADR 34 is refined, not superseded** (locked 2026-12-21). The windows stay in the view, and the editor shows them where it shows the view's picture. A
   new ADR records that the view's windows draw from records.

## Steps

1. **`ViewLink`**:
   - the interface, in `src/viewwindows/viewlink.h`;
   - `ViewLinkLocal`, in `src/view/viewlinklocal.*`: it dispatches through the view's `RpcRegistry` on the main thread, and handles responders
     that complete later;
   - `ViewLinkRemote`, in `src/editor/viewlinkremote.*`: an `RpcServer` connection to the hosted view, polled, with one request in flight per
     record and the call results queued for the main thread.
2. **Move a window**, the same steps for each:
   1. list what it reads and what it asks for;
   2. add the missing record fields or methods, with the record's README row;
   3. write `XData` and its decoder;
   4. move the drawing into `src/viewwindows/<name>window.*`, which reads through `ViewLink` and draws `XData`;
   5. replace its `ViewUI` take-requests with calls;
   6. compare screenshots before and after (Verification).

   The order runs from the simplest data to the largest:

   | # | Window | Records, methods | Adds |
   |---|---|---|---|
   | 1 | Cvars | `cvars`, `cvar.*` | — |
   | 2 | Culling | `culling`, `cvars`, `cvar.set` | — |
   | 3 | Counters | `counters` | — |
   | 4 | Memory | `memory` | heaps per type, if missing |
   | 5 | Camera | `status`, `debugcamera`, `view.camera.*` | camera modes in `status` |
   | 6 | Assets | `assets`, `view.gotoAsset`, `view.repack` | — |
   | 7 | Hierarchy | `view.prims.*`, `view.variant.*`, `view.payload.*`, `hierarchywindow` | the drawn state per prim, if missing |
   | 8 | LOD | `lod`, `lodtool`, `lodgroups`, `view.lod.*` | — |
   | 9 | Streaming | `streaming`, `streamingtool`, `view.streaming.*` | the map's cells, if missing |
   | 10 | GPU Scene | `introspect.gpuscene` | the prim of each instance |
   | 11 | Render Debug (without the texture inspector) | `render`, `pipelines`, `cvars`, `introspect.frame` | — |
   | 12 | Performance | `profile`, `zones`, `plots`, `profile.frames` | `profile.frames {since}` |

3. **The editor's panes**:
   - `src/editor/viewwindowpanes.*` declares one pane per moved window, docked right by default and closed;
   - a View menu opens them;
   - the panes draw with the hosted view's `ViewLinkRemote`;
   - Cvars set from a pane are noted in `ViewSession`, for the replay ([plan_editor_view.md](plan_editor_view.md) Decision 9).
4. **Docs**:
   - `src/viewwindows/README.md`: the link, moving a window, the window table, with each window's records;
   - `src/view/README.md`: which windows stay in-process and why;
   - the record rows in each library's README for the fields added;
   - `GLOSSARY.md`: View link;
   - the ADR (Decision 6);
   - `docs/README.md`.

## Visibility

- **Records and methods**: the fields each window adds (Steps, table), and the new method `profile.frames {since}`. Every value a moved window
  shows is in a record.
- **Editor**:
  - a pane per moved window;
  - the record `viewlink`: connected, requests in flight, answers per record, the last error.
- **ngen-view**: the same windows; `view.window` and `windows` are unchanged. Moved windows have no new log events; a failed decode logs
  `RecordDecodeFailed` once per record and field.

## Verification

- **The same window**: for each moved window, a screenshot of the standalone view with that window open (`--show-ui`, `window <name>`) is equal
  before and after the move, apart from values that change from frame to frame. These values are masked as in `ngen-code`'s compare script.
- **The same window in the editor**: the editor's pane and the standalone view's window show the same values for the same view: the record
  behind them, read with `ngen-introspect` at the same frame.
- **Actions**: in the editor, each pane's actions change the view as the window does in the view, checked by the record:
  - setting a cvar from Culling;
  - repacking from Assets;
  - a load rule from Hierarchy;
  - a camera bookmark from Camera.
- **A view crash**: the panes keep their last values, greyed, and the `viewlink` record shows `connected: false`. After *Reconnect* the values
  come back without reopening the panes.
- **Cost in the view**: with all moved windows open, the view's CPU frame time (`profile` record, mean over 300 frames) grows by at most 0.5 ms
  against before the move. If it grows more, the plan stops and says so.
- **Logs**: no `RecordDecodeFailed`, warnings or errors on these runs.

## Open questions

- **Performance's timeline over RPC.** It is the largest data a window reads. If `profile.frames` costs too much per frame in the view or on the
  wire, Performance stays view-only, like the texture windows. This is decided at step 12 with measurements.

## Deferred / follow-ups

- **The texture windows in the editor** (Frame Graph, Capture, Frame Debugger, texture inspector). Trigger: the hosted view's link carries more
  images ([plan_editor_view.md](plan_editor_view.md), Deferred).
- **Debug View's readout** in the editor. Trigger: the hosted pane forwards the mouse position to `capture.request`.
- **Record subscriptions**: the view pushes a record when it changes, instead of being polled. Trigger: polling shows up in the view's frame time
  or on the wire.
- **The status bar and budget overlay** in the editor. Trigger: the editor's status line isn't enough.
