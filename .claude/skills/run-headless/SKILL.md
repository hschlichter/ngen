---
name: run-headless
description: Build and run ngen-view headless, read its records and its log through ngen-introspect to verify engine behavior. Use when running the app, confirming a change works, or checking rendering/scene/material behavior — headless runs logged with ngen-introspect are this project's primary verification loop (the app is a Vulkan window; this machine cannot screenshot it).
---

# Run ngen headless and read the evidence

The verification loop for engine changes: build, run headless with a script that records the values the change is about, while
`ngen-introspect log` records every process's flow and messages; read both, judge whether the intended behavior actually happened. Records
hold the numbers (passes, draws, textures, culling, memory); the log holds what happened in what order, and the warnings and errors, which a
clean run has none of. Prefer this over screenshots or "it compiles".

## Build

```sh
./ngen-cli build            # the set variant; ./ngen-cli set prints which
```

If `./ngen-cli` is missing (fresh clone), bootstrap `ngen-build`, then build the cli and set a variant (`AGENTS.md`, "Build"):

```sh
mkdir -p _out && c++ -std=c++23 -O0 -g -pthread -o _out/ngen-build src/build/bootstrap.cpp
./_out/ngen-build -p linux-vulkan -c debug ngen-cli && ./_out/linux-vulkan/debug/ngen-cli set linux-vulkan debug
```

Don't change the set variant unless asked; it is shared with the human's session. For another variant, `./ngen-cli build -p … -c …` and run
`_out/<platform>/<config>/ngen-view` directly.

## Run headless

Every run happens in the repository root: the view, the editor, the asset server and `introspect` alike. Assets the run needs that the test
didn't name (the shaders, a scene's textures) are only there. Use the asset server already running there for the variant
(`./ngen-cli introspect list`); start one only when none is, and never a second one for the same variant. If the running one is out of
date, restart it, the user's included: stop it by pid and start it again in the root with the same command. It is out of date when the
change is to `pack.cpp` or anything under `src/asset/`, or when its binary was rebuilt since it started (`ls -l /proc/<pid>/exe` ends in
`(deleted)`) and the run depends on what changed. What a run writes that isn't the
engine's (logs, screenshots, scripts, layouts) goes to `/tmp` or the session scratchpad. An editor run writes its edits layer in the root
(`.ngen-editor/edits/<scene>`): edit only the test scenes below, never a scene the user has open, and discard the edits at the end
(`scene.discard`).

ngen-view needs its variant's asset server running in the same working directory (they find each other through `.ngen-discovery/` there, and
asset ids are relative to it); without one it exits at start-up. Start it once in the background from the repository root and leave it running
across runs (it packs only what a view requests, and caches the result in `.ngen-assets/`):

```sh
./ngen-cli asset-server > /tmp/asset-server.log 2>&1 &        # the set variant's server; leave it running
./ngen-cli introspect log --until-exit=view --output=/tmp/log.jsonl & log=$!   # first; records until the view has exited
./ngen-cli view --headless <scene> --frames=200
wait $log                                                     # the log file is written when the view has gone
```

`--headless` renders with no window: the device has no surface, and the frames go to images the view owns (an offscreen swapchain) at the
window's size, 2560x1440, byte-identical to a window's. It needs no SDL video driver. `SDL_VIDEODRIVER=offscreen` is for the tools that draw
with SDL (ngen-editor, ngen-code, ngen-introspect) and the RHI examples.

Rebuild and restart the asset server after changing `pack.cpp` or anything under `src/asset/` (above). `./ngen-cli introspect get asset status`
shows what it is doing (also `rules`, `cache`, `requests`, `clients`); with servers for several variants running, name one by pid (`asset:<pid>`,
from `./ngen-cli introspect list`).

- Start the log before the view. It takes events from its own start, from the view and the asset server alike, merged by time; the file
  is written, sorted, once the view has exited and its last events are in (`ProcessExiting` is the view's last event). Without
  `--until-exit` it runs until Ctrl-C. Filters: `--category=`, `--type=`, `--process=` (comma lists), `--severity=warning|error`; `--history`
  takes everything the processes' rings still hold.
- A view's log is short: the start-up timeline (each step with its time, up to `FirstFramePresented`), the files the run wrote, exit — a
  few dozen events for a clean run, however many frames. Nothing is logged per frame; per-frame numbers are records. The console shows the
  same lines, so `./ngen-cli view … 2>&1 | less` reads a run without the tool; for a slow start, look at which step's `ms` is large.
- `ngen-cli view` replaces itself with the set variant's `ngen-view`, so `timeout`, signals and exit codes behave exactly as with the binary.
  Prefer `--frames` to a `timeout` kill, so the view exits cleanly and its last events are sent.
- Write the log to `/tmp` or the session scratchpad, not into the repo.
- The view's first frame comes at once; the scene arrives while it runs. `--frames`, `--screenshot` and script frame numbers count from when
  the scene is first ready (everything it wants loaded, uploaded and drawn; the log's `SceneReady`), so a script sees the loaded
  scene. `--no-wait-ready` counts from start-up instead, to look at loading itself. Console commands that change what is drawn (`lod`, `purposes`,
  `repack`) hold the script's count until the change is drawn, and `wait-ready` does the same. Sponza takes a few seconds to be ready:
  give the log command a `timeout` above that if you add one.

## See and drive the frame

`ngen-view` takes session flags so a run can be looked at, not only grepped:

```sh
./ngen-cli view --headless <scene> --frames=30 \
  --camera=2,1.5,2,-135,-20 --view=normals --overlay=grid=off \
  --screenshot=/tmp/shot.png --script=/tmp/records.txt --fail-on-validation
```

- `--screenshot=PATH` writes the presented frame as PNG on the last frame of `--frames`; Read the PNG to see it. Screenshots leave the UI out
  (the menu bar, windows and the status bar, whose numbers change every run), so they compare byte for byte; `--show-ui` keeps it in.
- `--view=lit|albedo|normals|depth|shadowfactor|shadowmap|shadowuv|worldpos|miplevel|cascades|lodlevel|hzb` (hzb: occlusion's depth pyramid at the level
  `hzb-level <n>` sets, shaded as the depth view, dark red while occlusion is off; miplevel: red level 0 to white level 7+; cascades: red, green, blue, yellow
  near to far; lodlevel: at half strength over the lit image, the drawn level of the nearest LOD root, red level 0, orange 1, yellow 2, green 3, … white 7+
  (an index within that root), or with `lod-show color depth` how many LOD roots deep it is (1 blue, 2 green, 3 orange, 4+ magenta), grey under none;
  shadowmap shows the cascade atlas), `--overlay=grid=on,aabbs=off,...` (grid, origin, gizmo, aabbs, lightgizmos, buffer, shadow, aa),
  `--camera=x,y,z,yaw,pitch` or `--camera=/camera/prim` (a camera the scene authors; Caldera has 13 under `/cameras`; placed before the scene loads, so the
  scene first being ready is at that camera), `--camera-frame=scene|/prim` (what the camera frames while the scene arrives), `--select=/prim` (full path,
  instances expanded).
- Records at a frame go to a file: a script line `120 record render /tmp/records.jsonl` appends the render debug record (meshes, textures, passes with draw
  counters and GPU time, culled passes, draw log with prim paths) as one JSON line, `value` holding the record, `requested_frame` the frame asked for and
  `frame` the frame it was ready (GPU readbacks take a few). Any record works: `render`, `memory`, `counters`, `culling`, `scene`, `assets` (per asset: state,
  size, times), `lod` (every LOD root: levels and their payloads, heuristic, default, desired, drawn, loaded), `payloads` (every payload placement reached:
  assets, loaded, extentsHint in world metres), `streaming` (residency: per streaming root `desired` and why, its streaming radii and `state`, `resident` and
  why, `drawn`, `late`/`hole`, per level requested/loaded/ready/drawn and lead, authoring `findings`; `measured` totals: late switches, holes, root-seconds
  coarser, loads, reloads, lead, `arrivedUnwanted`), `scenethread` (requests, composes, extracts, assets in flight and held, readiness), `gpuscene` (scene
  changes, upload queue and budget, geometry pool), `pipelines`, `profile`, `status` (`src/introspect/README.md`); several lines into one file are fine. Read
  it with `jq 'select(.record == "render") | .value.passes' /tmp/records.jsonl`.
- `dump-profile PATH` (console command): the profiler history as a Chrome trace file (`jq '.traceEvents'`, or open in Perfetto).
- `--script=FILE`: `<frame> <command> [args]` per line, same console commands as the flags plus `quit`, `pick <x> <y>` (select what is drawn at that
  framebuffer pixel, read back from the GPU; the `Picked` event names it), `translate /prim dx,dy,dz` (a session opinion of the view, never saved),
  `purposes guide=on|off,proxy=on|off` (draw guide and proxy prims), `repack <id>...|scene` (force the asset server to repack them, and rebuild the scene; a
  live view takes a source edit by itself, from the asset server's change notice, so this is for repacking an unchanged source), `goto-asset <id> [all]` (move
  the camera to an asset's next draw, nearest first, and select it; `all` frames every draw), `assets-of [/prim]` (the assets drawn at or under a prim use, or
  the selection's; `view.assetsOf` answers with them), the hierarchy and the session opinions on composition (generic USD, as usdview's): `prim <path>` and
  `prims <path> [offset] [count]` (a prim and a page of its children, logged as `PrimQueried`; `view.prims.get/children` answer with them),
  `variant <path> <set> <variant>` and `variant-reset [<path> <set>]` (a session variant selection), `load <path> [only]`, `unload <path>`,
  `load-reset [<path>]` and `load-policy all|none` (payload load rules, as `UsdStageLoadRules`; `--unloaded` opens with none loaded; `view.payload.*` and
  `view.variant.*` also take `paths`; `view.prims.*` give each payload's `payloadState`; `view.prims.get` also transforms, visibility and purpose in force,
  binding, material and light inputs, LOD state, instancer prototypes and `drawn`), `world-inspect <path>` (the World window at a prim; `window world` opens
  it), `world-select <path>...` (several selected there, as Ctrl-click does); the `sessionopinions` and `worldwindow` records, `lod <LOD root path> <level>`
  (the level a LOD root wants; loads it), `lod-reset <LOD root path>` (back to its default), `lod-heuristic on|off` (the LOD heuristic; on by default),
  `lod-prefer distance|screen|authored` (which heuristic a LOD root naming several measures by; distance first by default), the LOD debug settings (session
  opinions, never saved: `lod-bias <f>`, `lod-hysteresis <fraction>`, `lod-blending on|off`; thresholds and radii are edited in ngen-editor's LOD and
  Streaming panes, `attr <prim> thresholds <json>` in an editor script), `lod-show labels|gizmo|gizmo-all|flash on|off`, `lod-show color level|depth` (the LOD
  tool's layers; `view lodlevel` is the level view; the `lodtool` record inspects the root at or above the selection, `view.lod.inspect {root}` any root),
  `fly <camera path prefix> <speed m/s>` (fly the camera through the scene's cameras with that prefix, in path order: `fly /cameras/flight_ 30` on the
  streaming test world; the script holds while it flies; a measurement, its numbers depend on build, cache and machine), `fly-stop`, the debug camera
  (`debug-camera on|off|place`, `debug-camera control main|debug`, `debug-camera lod|cull|shadows main|debug`, `debug-camera trail on|off|clear`: the view
  renders from it while the main camera, which `camera`, `camera-use` and `fly` move, drives LOD and streaming, culling and the shadow cascades, each
  switchable to the debug camera; `camera x,y,z,yaw,pitch debug` places it; the `status` record's `debugCamera`), the camera modes (`camera-follow on|off`,
  `camera-follow height <m>`: the eye kept that height above the highest drawn surface under it; `camera-orbit x,y,z yaw pitch [debug]`; the `status` record's
  `cameraModes`), `streaming-reset` (zero the `streaming` record's measured totals), the Streaming tool (`window streaming`,
  `streaming-show bounds|rings|rings-all|labels on|off`, `debugview streaming`; the `streamingtool` record inspects the streaming root at or above the
  selection, `view.streaming.inspect {root}` any root; `--show-ui` puts the windows in screenshots) and `cull on|off|freeze|unfreeze|show|hide` (frustum
  culling toggle, frozen frustum, red/green AABB overlay), `prepass on|off` (depth prepass), `occlusion on|off` (two-phase occlusion culling, on by default;
  runs the prepass, from the culling camera into its own depth while a debug camera renders or the frustum is frozen), `aa on|off` (anti-aliasing; off to
  compare images pixel for pixel, a LOD fade's dither unblurred) and `ambient sky=r,g,b ground=r,g,b|reset` (the preview lighting's fill),
  `cvar render.lightingMode preview|scene` (a fixed sun and fill in place of the scene's lights; a scene without lights is black in the lit view
  without it), `lights` (every light, its state and why it doesn't light),
  `gpuscene budget=<MiB>,limit=<MiB>` (upload budget, geometry pool limit), `sampler aniso=8,bias=0,minlod=0,mip=linear|nearest` (material sampler),
  `shadow cascades=3,tile=1024,lambda=0.5,pcf=on|off,distance=200` (cascaded shadows) — these set cvars; `cvar <name> <value>` sets any
  (`cvar render.shadow.cascades 1`), `cvar-reset [<name or prefix>]` puts values back to their defaults, and the `cvars` record lists every value with its
  default and description, `inspect <texture> <level>|off` (texture inspector capture) and `dump-texture <texture> <level> <path>` (one mip level as PNG; the
  texture index as the `render` record's `textures` list it); several screenshots in one run.
- `--fail-on-validation`: exit code 2 if the validation layer reported anything. `--geometry-limit=<MiB>`: cap each geometry pool buffer below the device's
  limit, to exercise a full pool on a small scene (the `GeometryPoolFull` warning, the `memory` record's `geometryPool`). `--render-debug`: draw log on
  without the window.
- Introspection console commands (debug and release builds; each writes when its data arrives, a few frames after the console command):
  - `capture <pass|-|+> <resource> <path> [x y w h]`: any frame-graph resource right after `<pass>` (`-` = end of frame, also `gpuscene.meshtable`,
    `gpuscene.materials`; `+` = after the pass that writes it last this frame, or the end of the frame when none does; named in the result). Buffers as JSON
    rows decoded with their schema; textures as PNG plus `<path>.json` (format, size, channel ranges, and the texel values when the region is 64 texels or
    fewer).
  - `dump-frame DIR`: `DIR/frame.json` (every pass with barriers and their Vulkan stages/layouts, command log, descriptor contents) plus a capture of
    every resource each pass writes.
  - `dump-gpuscene DIR`: the GPU scene tables and culling buffers, and `DIR/instances_joined.json` (per instance: prim, mesh, material, bounds,
    visibility and cull plane per view).
  - `debugview off|wireframe|trianglesize|overdraw|instance|mesh|material|primitive|uv|streaming|meshlet|meshletcull`: replaces the lit image (meshletcull:
    each meshlet by the test that culls it, red value 0 kept, 1 frustum, 2 cone, 3 depth); read raw values with
    `capture DebugViewPass debugview.value <path> X Y W H`.
  - `cull view N`: colour the AABB overlay by view N's visibility (0 camera, 1+ cascades); `overlay cascadefrusta=on` draws the cascade frusta.
  - `window memory|capture|framedebugger|gpuscene|counters|shaders|culling|assets|lod|streaming|camera|renderdebug|framegraph|performance|cvars|hierarchy on|off|<tab>`:
    open a window, to exercise its drawing headless; with `--show-ui` the screenshot shows it. A tab name opens the window at that tab
    (`window streaming map`, `window framegraph graph`; `view.window`'s `tab`). Windows open where `./imgui.ini` (shared with the human's
    sessions) places them: back it up before arranging windows for screenshots, and restore it after.
  - `renderdoc-capture` with `--renderdoc`: a RenderDoc capture of the next frame under `captures/`.
- Where the numbers are: the device and swapchain, scene tables, passes and draws in `render`; camera, anti-aliasing and sampler in `status`;
  instances drawn and culled per view in `culling`; CPU and GPU frame times in `profile`; GPU zones and pipeline statistics in `counters`
  (asking for it turns them on; it answers a few frames later); every buffer and texture in `memory`.
- Culling runs on the GPU (`src/renderer/README.md`). The `culling` and `lodgroups` records answer once a readback of a frame drawn after the
  request has arrived, so they hold what the calls before them changed (a camera moved, a scene opened); `render` answers from a frame after
  the request too.

## Live investigation over RPC

A running ngen-view answers RPC calls (`src/rpc/README.md`). Every console command is also a method, and records return their JSON directly:

```sh
./ngen-cli view --headless <scene> &          # keeps running; no --frames
./ngen-cli introspect list                                     # wait until it's listed; every process and its records
./ngen-cli introspect get view status                          # frame, scene, selection, camera, purposes
./ngen-cli introspect get view culling                         # also scene, assets, profile, render, memory, counters
./ngen-cli introspect describe view                            # every method with its parameters
./ngen-cli introspect call view view.camera.set '{"x":5.3,"y":11.3,"z":1.2,"yaw":-169.8,"pitch":-0.2}'
./ngen-cli introspect call view view.screenshot '{"path":"/tmp/shot.png"}'   # answers when the file is written
./ngen-cli introspect call view introspect.gpuscene            # GPU-native data stays a method; also introspect.frame
./ngen-cli introspect call view capture.request '{"pass":"GeometryPass","resource":"gbuffer.normal"}'
./ngen-cli introspect call view view.quit
```

- Offline `--script` runs stay the default for reproducible verification; live calls are for investigating interactively.
- With several views running, `view` is ambiguous: use `view:<pid>` from `ngen-cli introspect list`.
- Exit codes: 0 ok, 1 the call returned an error (printed as JSON), 2 no endpoint.

## Editing the scene

Scene edits go through `ngen-editor` (`src/editor/README.md`), never by writing the scene's files: every edit is a method, with undo. An edit
goes into the scene's edits layer (`.ngen-editor/edits/<scene>`), which autosave writes at once; `save` and `apply` move its opinions into
the scene's own layers, so run them only on a copy of a tracked test scene.

```sh
SDL_VIDEODRIVER=offscreen ./ngen-cli editor assets/three_cubes.usda &                  # starts its hosted view; its port: .ngen-discovery/editor-<pid>.json
./ngen-cli introspect call editor prim.setTransform '{"prim":"/World/Cube","translate":[0,3,0]}'
./ngen-cli introspect call view view.transform '{"prim":"/World/Cube"}'                # the hosted view's value, once the layer is repacked
./ngen-cli introspect call view view.translate '{"prim":"/World/Cube","offset":[1,0,0]}'  # as a gizmo release: the editor authors it
./ngen-cli introspect get view notices                                                  # releases and selections published, local opinions held and dropped
./ngen-cli introspect call editor edit.undo
```

A script drives the editor alone: `ngen-editor <scene> --script=FILE` with `select`, `transform <prim> x y z`, `visible <prim> on|off`, `undo`,
`redo`, `pending`, `record editor <file>` and `screenshot <file>` lines.

The editor starts its own 3D view, a hosted ngen-view (`--host`, `src/editor/README.md` "The 3D View"); like any view, it needs the asset server running in
the directory, and the editor starts one at its start when none runs there (it runs on after the editor ends; stop it by pid if the run started it and the
next run needs a rebuilt one). The view needs a Vulkan device; the editor doesn't. The hosted view is a view like any other to `introspect` (`view:<pid>`; its
pid is in the editor's `viewpane` record), so it is driven by its own methods. Offscreen, give the editor SDL's software renderer: SDL's GPU renderer has no
vsync there, so the editor's loop spins and takes the GPU from the view (frames of 215 ms where 60 is normal). Use a fresh `--layout` so the 3D View pane has
its starting size.

```sh
SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software ./ngen-cli editor assets/three_cubes.usda --layout=/tmp/x.ini --validation &
./ngen-cli introspect get editor viewpane                                               # state, pid, the frame shown, frames shown and skipped
./ngen-cli introspect get editor plots                                                  # "3D View frame interval ms", "3D View input to frame ms"
./ngen-cli introspect call editor viewpane.resize '{"width":2560,"height":1440}'        # the standalone window's size, to compare pictures
./ngen-cli introspect call view:<pid> view.camera.set '{"x":8,"y":4,"z":6,"yaw":-140,"pitch":-20}'
./ngen-cli introspect call view:<pid> view.screenshot '{"path":"/tmp/hosted.png"}'      # byte-identical to a standalone --screenshot
./ngen-cli introspect call view:<pid> view.host.input '{"events":[{"k":"down","x":300,"y":200,"button":1},{"k":"up","x":300,"y":200,"button":1}]}'
kill -SEGV <pid>                                                                        # the editor stands; viewpane says signal 11
./ngen-cli introspect call editor viewpane.reconnect                                    # a new view, at the camera of the last frame
```

The editor opens a scene with no payload loaded (`prim.load` loads them, on the stage's thread): don't load the streaming test world's
payloads in it on this machine while a view holds the world too.

## Inspect

Read the records and the log with `jq`. Typical checks:

```sh
jq -c 'select(.severity != "info") | {process, severity, type, text}' /tmp/log.jsonl   # warnings and errors; empty on a clean run
jq -r '[.process, .type, .text] | @tsv' /tmp/log.jsonl                            # the run's flow
jq -c 'select(.record == "render") | [.value.textures[] | "\(.width)x\(.height)"] | group_by(.) | map({(.[0]): length}) | add' /tmp/records.jsonl
```

If the value under test is not in a record, add it to one (the view's records are registered by domain in `src/view/*commands.cpp`, as
`status` in `scenecommands.cpp`). If a step of the flow or
a failure is not visible in the log, add a `LOG_EVENT`, `LOG_WARNING` or `LOG_ERROR` at that point (conventions in
`src/log/README.md`: flow and messages, not data; stable field values, no pointers/handles), rebuild, rerun. Events added for a change stay
in the code — there is no "remove when done" step.

## Test scenes

- One feature each: `assets/tests/<name>/scene.usda`, by area (`composition_`, `material_`, `lighting_`, `lod_`, `streaming_`, `culling_`,
  `geometry_`, `editor_`, `broken_`). Each root layer's `doc` says what it shows and what a correct run shows in which records, and its
  cameras are under `/Cameras` (`camera-use /Cameras/<name>`, then `wait-ready`, then `record`); a doc that names a known problem gives
  today's result. Conventions in `assets/tests/README.md`; the problems found in `docs/plan_test_scenes.md`.
- A test scene with an `expect.json` beside it is a test: `./ngen-cli test [names] --validation` runs them in a headless view it starts, with the
  asset server running, and exits nonzero when one fails; each failed check is logged with its path, expected and actual, and
  `test-results.json` holds every check. Run it after a change that touches what a test scene shows; the format in `src/testrunner/README.md`.
- Minimal: `assets/three_cubes.usda` — cheap smoke test for extraction, lighting, frame graph.
- Composition: `assets/layered/root.usda` — sublayers, references (one instanced, one internal), a payload, a UsdLod root, bindings on a
  parent and a child, visibility, a guide, a texture. Default: 10 draws; `purposes guide=on` 11; `lod /World/Tree/lod 0` 12.
- Materials/textures stress test: Intel NewSponza at `assets/main_sponza/NewSponza_Main_USD_Zup_003.usda` (git-ignored; scenes must be under the asset
  server's directory, since they are assets). Correct result: the `render` record's `textures` hold 25 base colours at 4096×4096, 3 at 1×1 (materials without
  a diffuse map) and the decals' 4096×4096 opacity mask (`opacity: true`), 29 in all, and `SceneUploaded` says 29 textures; `cutoutMaterials` 1,
  `cutoutInstances` 4. Byte-identical screenshots of three_cubes and Sponza at the default camera (`--frames=80`, headless) are the check that the scene path
  draws what it always drew. All-1×1 means texturing is broken. It exercises GeomSubset per-face materials, NodeGraph-wrapped textures, backslash asset paths,
  and indexed faceVarying primvars.
- Large scene: Caldera at `assets/caldera/caldera.usda` (git-ignored; its own checkout of the fork: branch `usdlod` is UsdLod-converted, branch `textures` the
  variant release with generated materials; `git -C assets/caldera branch` says which is out). It opens its default lightweight map. Without UsdLod a district
  goes to full detail by a session variant selection: `variant /world/mp_wz_island/mp_wz_island_paths/mp_wz_island_geo/map_capital districtLod full`; one
  district at a time on this machine. Its first open after a cache wipe or a move packs thousands of files: give the run minutes, not seconds, and watch the
  server's `status` record (`tasksQueued`, `packerRuns`).

## Machine constraints

This machine is Wayland-only — X11 screenshot tools (`import` etc.) cannot capture the Vulkan window.
When visual confirmation is genuinely needed, ask the user to look rather than trying to capture it.
