# The tools in the editor; ngen-view keeps debugging

**Status. Landed.** Built on the branch `editor-tools`, 2026-12-22, to see how it looks and feels, and merged into main with it (#26). Recorded in
[ADR 104](adr/0104_tools_that_change_the_scene_are_the_editors.md).

Supersedes the view-side *Author* flow of [plan_editor_tuning.md](plan_editor_tuning.md) (its decision 1). The editor's attribute and
variant edits of that plan stay.

## Current state

- The editor's 3D View pane is a hosted ngen-view ([ADR 99](adr/0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)). The
  view draws its own menu bar, status bar and windows inside the image, in the editor's style, with its own shortcuts. Where the editor stops
  and the view starts can't be seen.
- Tuning lives in the view: the LOD window's thresholds and the Streaming window's radii are per-root overrides (`LodTuning::overrides`,
  `src/view/viewscene.h`), sent to the editor by *Author* (`authorLodOverrides`, `src/tools/lodtool.*`) and dropped when the saved layer
  arrives (`dropAuthoredOverrides`). The Hierarchy window's variant combo goes to the editor when one is attached. The gizmo tool is picked in
  the view's Edit menu.
- The editor's toolbar holds its File and Edit menus as buttons; it has no menu bar. It doesn't talk to the asset server.
- The asset server's `status` record counts the pack tasks running and queued; nothing lists them.

## Scope

**In**

- The editor edits what the view tuned: LOD and Streaming panes listing the scene's heuristics, edited as attributes.
- The view's tuning, *Author* and variant redirect removed; its LOD and Streaming windows read-only.
- Gizmo mode picked in the editor; a standalone ngen-view has no gizmos.
- The Hierarchy window renamed the World window, a debugger of the composed World.
- A Camera pane in the editor driving the hosted view's camera and bookmarks; the view keeps its Camera window.
- An Assets pane in the editor on the asset server itself: packing, queue, history, requests, cache, log, repack.
- A menu bar and a toolbar in the editor.
- The boundary between the two made visible: a dark style, one menu bar, one set of shortcuts, a frame on the pane.

**Out**

- The menu bar in the app shell for ngen-code and ngen-introspect (deferred).
- A preview of a tuning edit before its layer arrives (decision 2).
- Moving the Performance window: it measures the view's frame and stays there.

## Decisions

Locked 2026-12-22 by Henrik, as recommended.

1. **LOD and Streaming split by authority.** The editor edits the authored thresholds and radii; the view's windows show what the runtime
   does with them (levels, distances, residency, the map, the flight) and keep the debug settings (bias, hysteresis, blending, forced levels).
   - Rejected: the editor showing the view's live numbers too, read from its records: a second copy of about 1,400 lines of window code over
     JSON.
2. **No tuning preview.** A value is authored on Enter or when a field is let go, and shows when the repacked layer arrives. This drops the
   view's per-root overrides entirely.
   - Rejected: a preview as transforms have: keeps an override path in the view only the editor drives.
3. **The gizmo mode is the editor's.** Its toolbar picks Select, Move, Rotate or Scale and sets it in the hosted view (`view.gizmo.tool`).
   The view still draws the gizmos and takes their drags, as it has the picking. A view not attached to an editor draws none.
4. **The Hierarchy window becomes the World window**: the composed World (contents, prototypes, payload states, instances), not the USD
   stage the editor's Scene pane shows. It loses the variant combo; its load rules stay, as they are what the view streams. **Camera is in
   both**: the view keeps its window, and the editor's Camera pane does the same to the hosted view over `view.camera.*`; bookmarks, held
   only in the window's state today, get methods so both use them. **Assets is first class in the editor**, on the asset server itself; the
   view keeps its Assets window on its own client's requests. Performance stays in the view.
5. **The menu bar and toolbar are the editor's**; lifting the menu bar into the app shell is deferred.
6. **The boundary is a rule**: inside the 3D View image is the running engine, for debugging; outside it is the editor, which edits the scene
   and manages the project. Made visible only when hosted (a standalone ngen-view keeps its menu bar, status bar and keys):
   - a darker style for the hosted view's ImGui (a second `uistyle` variant, picked by `--host`);
   - one menu bar: the hosted view draws none and no status bar; the editor's Debug menu opens the view's windows over RPC, and they still
     render in the image; the view's status goes to the editor's status line;
   - one set of shortcuts: the editor owns them; the hosted view keeps what acts on the picture (flight, picking, gizmo drags, the debug
     views 1 to 5);
   - a frame on the pane: a border in the view's colour around the image, and the hosted view's name and pid in the pane's title.

## The view's methods the editor uses

New, or changed, in ngen-view:

| Method | Params | Answer |
|---|---|---|
| `view.gizmo.tool` | `{tool?}`: `select`, `translate`, `rotate` or `scale` | `{tool, drawn}`: the tool, and whether gizmos are drawn (attached to an editor) |
| `view.ui.windows` | | `{windows: [{name, title, menu, open}]}`: every window the menu bar opens, by a stable name |
| `view.ui.window` | `{name, open}` | `{name, open}` |
| `view.status` | | `{frameMs, fps, scene, text}`: what the status bar shows, `text` its line |
| `view.camera.bookmarks` | | `{bookmarks: [{name, x, y, z, yaw, pitch}]}` |
| `view.camera.bookmark.add` | `{name}` | the bookmark: the main camera's pose, saved as the window's are |
| `view.camera.bookmark.remove` | `{name}` | `{removed}` |
| `view.camera.bookmark.go` | `{name}` | the pose |
| `view.world.*`, record `worldwindow` | | the `view.hierarchy.*` methods and `hierarchywindow` record renamed |

Removed: `view.lod.author`, `lod-author`, the override and radii requests, the `LodOverridesDropped` event.

## Steps

1. This plan, indexed in `docs/README.md`.
2. View: remove the per-root overrides (`LodTuning::overrides`, `lodOverrideOf`, `dropAuthoredOverrides`, `LodOverridesDropped`), the windows'
   override, radii, Reset and *Author* requests (`authorLodOverrides`, `view.lod.author`), the `editorAttached` branches, and the variant
   combo's redirect (`ViewEditorLink`'s attribute and variant sends). Global bias, hysteresis, blending and forced levels stay.
3. View: gizmos only while an editor is attached; the Edit menu's tool radio goes; `view.gizmo.tool`.
4. View: the Hierarchy window renamed the World window (`worldwindow.*`, `view.world.*`, `worldwindow`).
5. View: bookmarks held by the view, with their methods; the Camera window uses them.
6. View, hosted: the dark style; no menu bar or status bar; `view.ui.windows`, `view.ui.window`, `view.status`; window shortcuts off.
7. Editor stage: the scene's LOD and streaming heuristics (`EditorStage::heuristics`: prims with the engine's heuristic attributes, instance
   proxies included, in what is loaded), read when the stage's revision moves.
8. Editor: LOD and Streaming panes, a row per heuristic, its values edited through `prim.setAttribute`; a click selects the prim.
9. Editor: a menu bar (File, Edit, Debug, Window) and a toolbar under it (back and forward, Select, Move, Rotate, Scale, undo, redo, save, the
   edit target, what runs); the status line with the view's status.
10. Editor: the Camera pane (`view.camera.get`, `set`, `frame`, `follow`, `debug`, the bookmarks).
11. Asset server: a `packs` record: tasks running (asset, packer, why, since), queued (asset, why) and the last 200 finished (asset, packer, ms,
    packed or failed with its message).
12. Editor: a link to the asset server in its directory (`.ngen-discovery`, reconnecting when it restarts) and an Assets pane: Packing
    (running, queued, history), Requests, Cache, Log (the server's log); repack through `asset.request` with force.
13. Editor: the pane's border and title; the Debug menu from `view.ui.windows`; the gizmo mode and Frame Selected sent to the hosted view.
14. Docs: the asset, editor, view, tools and ui READMEs, `REFERENCE.md`, `GLOSSARY.md`, ADR 104.
15. Editor, added after the first pass: a Console pane (`EditorConsole`): the log of the editor, the hosted view and the asset server as one
    list, filtered by process, severity and text, with a command line that runs the editor's console commands; the Assets pane's Log tab moves
    into it. `ConsoleCommands::run` gains an overload that hands back the method's answer, and `names()`.
16. Editor, added after the first pass: the Debug menu leaves the menu bar. The 3D View pane's line is the view's toolbar: icon buttons for
    its windows, its overlays (the cvars that switch them) and its view mode, each a popup, and Reconnect as an icon; the icons are drawn as
    shapes (`uiwidgets::Icon`, `iconButton`). `ViewControls` reads every cvar of the view twice a second and sets them with `cvar.set`.

## Visibility

- Asset server: the `packs` record.
- Editor: the `assetserver` record (connected, its pid, tasks running and queued), the `heuristics` record, `editor.tool`; console `tool
  <name>`, `repack <asset>`; the menu bar, toolbar, and the LOD, Streaming, Camera, Assets and Console panes; the `console` record and
  `editor.console {line}`, with the log events `ConsoleCommand` and `ConsoleAnswered`.
- View: `view.gizmo.tool`, `view.ui.windows`, `view.ui.window`, `view.status`, `view.camera.bookmark*`, `view.world.*`; the LOD and
  Streaming windows say they are read-only and that the editor edits the values.

## Verification

- On the oak LOD scene and the stream world, the editor headless: the LOD pane lists the heuristics; a threshold edited logs `EditAuthored`
  and `LayerSaved`, and the view's `lodtool` record then shows it; undo puts the file back byte for byte.
- The toolbar's Move sets the view's tool (`view.gizmo.tool` answers `translate`, `drawn: true`); a standalone ngen-view answers `drawn:
  false`.
- `rg` finds no `authorLodOverrides`, `LodOverridesDropped` or `editorAttached` under `src/`.
- Hosted: the view's frame has no menu bar or status bar and the dark style; Debug > Render Debug opens it and `view.ui.windows` says open;
  Ctrl+S with the 3D View focused saves (`LayerSaved`) and opens no Streaming window. A standalone ngen-view keeps its menu bar, and Ctrl+S
  opens Streaming.
- A texture and a layer touched under `assets/`: the Assets pane's Packing tab shows each running, then in history with its time; the `packs`
  record agrees; the pane reconnects when the asset server restarts.
- A full build with no warnings; no warning or error in either log.

## Where the code differs

- The pane's title is not changed: the 3D View pane's line names the view and its pid in the view's colour, and the image has a border in it.
- `editor.debugWindow {name, open}` is added, so an agent opens the view's windows through the editor as the Debug menu does.
- The heuristics are read on the stage's thread after an open or a load, not by the panes: on the stream world a full read takes 250 to
  360 ms (6,700 heuristics), which the main thread would have paid after every edit. An edit reads again only the values under it.
- Below panes with the same `under` are tabs in one node (`src/appshell/panes.cpp`): LOD, Streaming and Assets each split the 3D View
  otherwise.
- The view: `view.status` also answers `gpuMs` and `ready`, `view.ui.windows` `hosted`, `view.camera.bookmarks` `file`;
  `hierarchycommands.cpp` keeps its name (it holds `view.prims.*`, `view.variant.*`, `view.payload.*`, not the window); `view.variant.*`
  stay as session opinions, the World window showing variants read-only; the View menu's overlays and view modes have no window, so a hosted
  view reaches them through cvars and keys 1 to 5.

- The pane buttons left the toolbar once the menu bar's Window menu opened every pane.
- The Debug menu left the menu bar: what acts on the view is on the 3D View pane's line, beside the picture it acts on, with the overlays and
  view modes, which had no way in from the editor before.
- The Assets pane has no Log tab: the server's log is in the Console, beside the editor's and the view's.

## Results

On `assets/layered` and the stream world, the editor offscreen with its hosted view, its own asset server in a test directory:

- `editor.tool translate`: `hostedview` says `toolDrawn: true`, the view's `editorlink` `gizmoTool: translate`; the Move gizmo is drawn on the
  selection. The fork's standalone run: `view.gizmo.tool` answers `drawn: false`.
- `editor.debugWindow {renderdebug, open}`: the `hostedview` record lists it open; the view's `view.ui.windows` answers `hosted: true` and 15
  windows. Ctrl+S sent to the hosted view (`view.host.input`) opened no window.
- `heuristics` on `assets/layered`: 2 rows (`/World/Tree/lod` x2 in `base.usda`, `/World/LodGroups/RockNear/lod` x3 in `rock.usda`); on the
  stream world 6,700 (1,700 streaming, 3,400 imaging, 1,600 physics), read on the stage's thread in 250 to 364 ms.
- A threshold set through the editor (`[0.25]` to `[0.4]` on the tree's heuristic, authored in `base.usda`) showed in the view's
  `view.lod.inspect` 411 ms after the call; undo put `[0.25]` back. The saved file differs from the hand-written one only as USD writes it
  (its `#` comments dropped), as every save does.
- `assets.repack` of `rock.usda`: the server's `packs` record shows it forced and packed in 56 ms; the editor's `assetserver` record counts
  the repack.
- Screenshots: the menu bar, the toolbar's tools, the 3D View framed, the hosted view's LOD window in the dark style with no menu or status
  bar, the LOD, Streaming and Assets panes as tabs, the Camera pane, the status line with the view's and the server's state.
- Console: `help`, `select /World/Tree`, `tool rotate`, an unknown command and `record hostedview <file>` run through `editor.console`; the
  pane shows each line, its answer (`{"prim":"/World/Tree"}`; the unknown command in red), the view's `GizmoToolChanged` and the asset
  server's lines; the `console` record shows both subscriptions, 100 and 77 lines received.
- Found and fixed while checking: log events carry CLOCK_MONOTONIC, so the old Log tab showed times hours off; the Console puts them on the
  wall clock. The Camera pane read the camera's switches before the view answered (an exception, the editor ended).

Not checked: a click on each menu and button (the calls they make were); the Camera pane's bookmarks through the pane (the view's methods
were, by the view's run); File > Open's dialog; a debug build. Observed, not caused here: the app shell has no frame pacing besides vsync, so
an offscreen editor runs its loop at about 5,800 frames a second; the GPU was fully busy during part of the run, slowing every view.

## Deferred / follow-ups

- The menu bar in the app shell, for ngen-code and ngen-introspect: when this branch is merged and the menu bar has settled.
- A tuning preview: if waiting for the repack feels too slow while tuning.
- The view's console commands from the editor's Console: the view has no method that runs a console line; add one (`view.console {line}`)
  when the Console should drive the view directly rather than through the editor's own commands.
