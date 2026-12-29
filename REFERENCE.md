# ngen quick reference

A cheat sheet of the commands, flags, console commands, RPC methods and records, for humans and agents. Every row says what it does in one line;
the library READMEs linked at the end explain how and why. The live sources of truth are `./ngen-cli introspect describe view` (every
method and its parameters) and the `cvars` record (every cvar).

## Quick start

```sh
# Once per clone
mkdir -p _out && c++ -std=c++23 -O0 -g -pthread -o _out/ngen-build src/build/bootstrap.cpp
./_out/ngen-build -p linux-vulkan -c debug ngen-cli && ./_out/linux-vulkan/debug/ngen-cli set linux-vulkan debug

# Build and run
./ngen-cli build
./ngen-cli asset-server > /tmp/asset-server.log 2>&1 &     # leave it running; the view exits at start-up without it
./ngen-cli view assets/three_cubes.usda

# Headless verification run
./ngen-cli introspect log --until-exit=view --output=/tmp/log.jsonl & log=$!
./ngen-cli view --headless assets/three_cubes.usda --frames=200 --script=/tmp/script.txt
wait $log
jq -c 'select(.severity != "info") | {process, severity, type, text}' /tmp/log.jsonl   # empty on a clean run
```

A script file holds `<frame> <command> [args]` per line, for example `120 record render /tmp/records.jsonl`. Frames count from when the scene is
first ready.

Test scenes: `assets/three_cubes.usda` (smoke test), `assets/layered/root.usda` (composition), `assets/main_sponza/NewSponza_Main_USD_Zup_003.usda`
(materials, git-ignored), `assets/caldera/caldera.usda` (large, git-ignored).

## ngen-cli

The entry point for humans and agents. Runs the set variant's binaries.

| Command | Does |
|---|---|
| `ngen-cli set` | Print the set variant. |
| `ngen-cli set <platform> <config>` | Make a variant the set one (prefixes accepted). Agents don't change it unless asked: `_out/set` is shared. |
| `ngen-cli build [args]` | Run `ngen-build`; `-p`/`-c` default to the set variant, other arguments pass through. |
| `ngen-cli view [args]` | Run `ngen-view` (replaces the process, so signals and exit codes are the view's). |
| `ngen-cli asset-server [args]` | Run `ngen-asset-server` in the foreground. |
| `ngen-cli code [args]` | Run `ngen-code`: no arguments opens the window; `index`, `find`, `node`, `edges`, `source`, `layout`, `flow`, `threads`, `diff` for the command line. |
| `ngen-cli editor [scene] [args]` | Run `ngen-editor`, the USD editor, on a scene. |
| `ngen-cli introspect [args]` | Run `ngen-introspect`: no arguments opens the window; `list`, `get`, `describe`, `call`, `log` for the command line. |
| `ngen-cli pack <scene>...` | Run `ngen-pack`: pack everything a scene can reach, so the view opens it from the cache. |
| `ngen-cli test [names] [args]` | Run `ngen-test`: the tests in a headless view; exit 0 all passed (known counts), 1 one failed, 2 couldn't run. |
| `ngen-cli help` | Usage, the set variant and which tools are built. |

After changing `src/apps/cli.cpp`: `./ngen-cli build ngen-cli`.

## ngen-build

`./_out/ngen-build -p <platform> -c <config> [options] [target...]`. Platforms: `linux-vulkan`. Configs: `debug`, `release`, `gamerelease`
(no RPC, no introspection).

| Option | Does |
|---|---|
| `-p`, `--platform <name>` | Platform (required for builds). |
| `-c`, `--config <name>` | Config (required for builds). |
| `--clean` | Remove the variant's build outputs and exit. |
| `--rebuild` | Run every step of the requested targets again. |
| `--compile-commands` | Write `compile_commands.json` for the variant and the merged top-level union. |
| `-v`, `--verbose` | One line per edge. |
| `-vv` | Echo each shell command. |
| `-l`, `--list` | Show platforms, configs and targets, and exit. |
| `--dump-graph` | Print the project IR as JSON and exit. |
| `--dump-targets` | Print the variant's targets (kind, sources, links, compile arguments) as JSON and exit. |
| `-h`, `--help` | Usage. |

No target builds every target except the global tools. A target matches by exact name, then by substring of a source file stem, then by
substring of a library, program, tool or alias name.

| Target | Is |
|---|---|
| `ngen-view`, `ngen-asset-server`, `ngen-introspect`, `ngen-cli` | The main programs. |
| `ngen-code` | The code browser. |
| `ngen-editor` | The USD editor. |
| `ngen-pack`, `ngen-packdump`, `ngen-worldcheck`, `ngen-usdcheck` | Asset and scene check tools. |
| `ngen-test` | Runs the tests in a headless view. |
| `ngen-packer-usd`, `-texture`, `-exr`, `-shader`, `-copy` | Packers, run by the asset server. |
| `ngen-scanner-usd` | Reads USD layers' facts for the asset catalog, run by the asset server's scanner; packs nothing. |
| `examples` | Every RHI example (`ngen-example-triangle` … `ngen-example-mipchain`). |
| `format` | clang-format the tree (only when named). |
| `tidy` | clang-tidy (only when named). |

## ngen-view

`ngen-view [flags] <scene>`. The scene is an asset id: a path relative to the working directory, which must be the asset server's.

| Flag | Does |
|---|---|
| `--frames=N` | Quit after N frames (counted from the scene first being ready). |
| `--script=FILE` | Run a script: `<frame> <command> [args]` per line. |
| `--screenshot=PATH` | Write the presented frame as PNG on the last frame (frame 3 without `--frames`). The UI is left out. |
| `--show-ui` | Keep the UI (menu bar, windows, status bar) in screenshots. |
| `--camera=x,y,z,yaw,pitch` | Start camera pose, set before the scene loads. |
| `--camera=/camera/prim` | Start at a camera the scene authors. |
| `--camera-frame=scene\|/prim` | What the camera frames while the scene arrives. |
| `--select=/prim` | Select a prim (full path, instances expanded). |
| `--view=<mode>` | View mode: `lit`, `albedo`, `normals`, `depth`, `shadowfactor`, `shadowmap`, `shadowuv`, `worldpos`, `miplevel`, `cascades`, `lodlevel`, `hzb`. |
| `--overlay=name=on\|off,...` | Overlays: `grid`, `origin`, `gizmo`, `aabbs`, `lightgizmos`, `buffer`, `shadow`, `aa`, `cascadefrusta`. |
| `--no-wait-ready` | Count script frames from start-up instead of from the scene first being ready, to look at loading. |
| `--validation` | Turn on the Vulkan validation layer. |
| `--fail-on-validation` | Validation on; exit code 2 if it reported anything. |
| `--geometry-limit=<MiB>` | Cap each geometry pool buffer, to exercise a full pool. |
| `--render-debug` | Keep the render debug snapshot and draw log on without the window. |
| `--renderdoc` | Load RenderDoc before the device so `renderdoc-capture` works. |
| `--no-rpc` | No RPC endpoint and no discovery file. |
| `--headless` | No window: render into images of the view's own (an offscreen swapchain) at 2560x1440, byte-identical to a window's. No SDL video driver is needed. |
| `--host=<fd>` | A hosted view, the editor's 3D View: headless, copying each frame into the shared frames behind this inherited fd, at the size the editor asks; input from the editor; quit when the editor ends. The editor passes it. |

### Keys

| Key | Does |
|---|---|
| W A S D, E / Q, Shift | Move, up and down, fast. |
| Right mouse drag | Look. |
| Mouse wheel | Move speed; while orbiting, dolly toward the pivot. |
| Left click | Pick: select the prim under the cursor. |
| Left Alt + right drag | Orbit around the point under the cursor. |
| Z / R / F | Deselect / select the parent / frame the selection. |
| G | Camera follow (keep the eye a height above the ground) on or off. |
| C | With the debug camera on: hand the controls between debug and main camera. |
| Ctrl+D | Debug camera on or off. |
| Ctrl+P / C / S / L / A / H | Performance / Camera / Streaming / LOD / Assets / World window. |
| Ctrl+W | Close the focused window. |
| | A hosted view (the editor's 3D View) keeps the camera keys, picking, gizmo drags and 1 to 5; the Ctrl chords are the editor's. |
| 1 to 5 | Debug view: wireframe, triangle size, overdraw, instance, streaming. Press again for off. |
| Ctrl+1 / Ctrl+2 | Buffer overlay / shadow overlay. |
| Ctrl+3 / Ctrl+4 | Mip level view / LOD level view. |
| Ctrl+5 | Every view and overlay off for the plain lit image; again restores them. |
| F12 | Screenshot. |

## Console commands

A script line is `<frame> <command> [args]`. Every console command runs an RPC method with the same code, so the method column also tells you what to call
live.

### Scene and selection

| Console command | Method | Does |
|---|---|---|
| `scene-open <path> [camera]` | `view.scene.open {scene, camera?}` | Open a scene in place of the one open (its asset id); the camera stays, or goes to the camera the scene authors at `camera`, the scene evaluated without a camera until then. Answers once the view is ready; holds the script until then. |
| `scene-close` | `view.scene.close` | Open the empty scene in place of the one open; answers once the view is ready. |
| `select /prim` | `view.select {prim, ifDrawn?}` | Select a prim; an empty path deselects, and with `ifDrawn` so does a prim with nothing drawn. Not told to subscribers. |
| `pick <x> <y>` | `view.pick` | Select what is drawn at a framebuffer pixel (GPU readback; the `Picked` event names it). |
| `translate /prim dx,dy,dz` | `view.translate` | Offset a prim's local position, as a gizmo release does: a local opinion of the view, told as `view.gizmo.released`. |
| `purposes guide=on\|off,proxy=on\|off` | `view.purposes` | Draw guide and proxy prims. Holds the script until drawn. |
| `repack <id>...\|scene` | `view.repack` | Force the asset server to repack, and rebuild the scene. Holds the script until ready. |
| `goto-asset <id> [all]` | `view.gotoAsset` | Move the camera to the next prim using an asset (nearest first) and select it; `all` frames every such prim. |
| `assets-of [/prim]` | `view.assetsOf` | The assets drawn at or under a prim, or the selection. |
| `wait-ready` | `view.waitReady` | Hold the script until the scene is ready. |
| `quit` | `view.quit` | Stop the view after this frame. |
| | `view.host.input {events, seq}` | A hosted view's input, as the editor's pane sends it, in the frame's pixels: `{k: move\|down\|up\|wheel\|keydown\|keyup\|text, x, y, dx, dy, button, key, scancode, mod, repeat, text}`. |

### Camera

| Console command | Method | Does |
|---|---|---|
| `camera x,y,z,yaw,pitch [debug]` | `view.camera.set` | Place the main camera, or the debug camera (turn it on first: `debug-camera on`). |
| `camera-use /camera/prim` | `view.camera.use` | Move to a camera the scene authors (a `Camera` prim: the scene's viewpoints; the editor adds them, `camera-add`). |
| `camera-frame [scene\|/prim]` | `view.camera.frame` | Frame the scene or a prim. |
| `camera-orbit x,y,z yaw pitch [debug]` | `view.camera.orbit` | Turn around a pivot by angles, the distance kept. |
| `camera-follow on\|off`, `camera-follow height <m>` | `cvar.set` | Keep the eye a height above the highest drawn surface under it. |
| `fly <path prefix> <m/s>` | `view.camera.fly` | Fly through the scene's cameras with that prefix, in path order. Holds the script while flying. |
| `fly-stop` | `view.camera.fly.stop` | Stop the flight. |
| `debug-camera on\|off\|place` | `view.camera.debug` | Debug camera on, off, or placed 15 m behind and 10 m above the main camera. |
| `debug-camera control main\|debug` | `view.camera.debug` | Which camera the controls move. |
| `debug-camera lod\|cull\|shadows main\|debug` | `view.camera.debug` | Which camera drives LOD, culling or shadow cascades. |
| `debug-camera trail on\|off\|clear` | `view.camera.debug` | The main camera's trail. |

### LOD and streaming

| Console command | Method | Does |
|---|---|---|
| `lod <root> <level>` | `view.lod.set` | The level a LOD root wants; loads it. Holds the script until drawn. |
| `lod-reset <root>` | `view.lod.reset` | Back to the default level. |
| `lod-heuristic on\|off` | `view.lod.heuristic` | The LOD heuristic (on by default). |
| `lod-prefer distance\|screen\|authored` | `view.lod.heuristic` | Which heuristic a root with several measures by. |
| `lod-bias <f>` | `view.lod.tuning` | Pick every root as if this many times closer. |
| `lod-hysteresis <fraction>` | `view.lod.tuning` | Hysteresis at a boundary without a blend band. |
| `lod-blending on\|off` | `view.lod.tuning` | LOD blending. |
| `lod-show labels\|gizmo\|gizmo-all\|flash on\|off` | `cvar.set` | LOD tool viewport layers. |
| `lod-show color level\|depth` | `cvar.set` | What the `lodlevel` view colours by. |
| `streaming-show bounds\|rings\|rings-all\|labels on\|off` | `cvar.set` | Streaming tool viewport layers. |
| `streaming-reset` | `view.streaming.reset` | Zero the `streaming` record's measured totals. |

### Rendering settings

These set cvars. `cvar <name> <value>` sets any value; `cvar-reset [<name or prefix>]` puts values back to their defaults.

| Console command | Does |
|---|---|
| `cvar <name> <value>` | Set any cvar (`cvar render.shadow.cascades 1`). |
| `cvar-reset [<name or prefix>]` | Reset one value, a group, or all. |
| `view <mode>` | View mode, same modes as `--view`. |
| `debugview <mode>` | `off`, `wireframe`, `trianglesize`, `overdraw`, `instance`, `mesh`, `material`, `primitive`, `uv`, `streaming`, `meshlet`, `meshletcull`. |
| `overlay name=on\|off,...` | Overlays, same names as `--overlay`. |
| `cull on\|off\|freeze\|unfreeze\|show\|hide` | Frustum culling, frozen frustum, AABB overlay. |
| `cull view N` | Colour the AABB overlay by view N's visibility (0 camera, 1+ cascades). |
| `occlusion on\|off` | Two-phase occlusion culling (on by default). |
| `hzb-level <n>` | The depth pyramid level the `hzb` view shows. |
| `prepass on\|off` | Depth prepass. |
| `aa on\|off` | Anti-aliasing; off to compare images pixel for pixel. |
| `ambient sky=r,g,b ground=r,g,b\|reset` | Hemisphere ambient. |
| `sampler aniso=8,bias=0,minlod=0,mip=linear\|nearest` | Material sampler. |
| `shadow cascades=3,tile=1024,lambda=0.5,pcf=on\|off,distance=200` | Cascaded shadows. |
| `gpuscene budget=<MiB>,limit=<MiB>` | Upload budget, geometry pool limit. |

### Output, capture and UI

| Console command | Method | Does |
|---|---|---|
| `record <record> <file>` | `introspect.record` | Append a record to a file as one JSON line: `{record, requested_frame, frame, ts_ns, value}`. |
| `screenshot <path>` | `view.screenshot` | Write the presented image as PNG. |
| `inspect <texture> <level>\|off` | `view.inspect` | Texture inspector capture. `<texture>` is a texture handle, the `render` record's `textures[].texture`: not a list position, 0 is "no texture", ids are never reused. |
| `dump-texture <texture> <level> <path>` | `view.dumpTexture` | One mip level of a material texture as PNG; same texture id. |
| `capture <pass\|-\|+> <resource> <path> [x y w h]` | `capture.request` | A frame-graph resource after a pass (`-` end of frame, `+` after its last writer). Buffers as JSON, textures as PNG + JSON. |
| `dump-frame <dir>` | `introspect.frame` | Every pass, barrier, command and descriptor, plus captures of what each pass writes. |
| `dump-gpuscene <dir>` | `introspect.gpuscene` | GPU scene tables, culling buffers and `instances_joined.json`. |
| `dump-profile <path>` | `introspect.profile` | Profiler history as a Chrome trace (Perfetto). |
| `renderdoc-capture` | `renderdoc.capture` | RenderDoc capture of the next frame (needs `--renderdoc`). |
| `window <name> on\|off` | `view.window` | Open or close a window: `memory`, `capture`, `framedebugger`, `gpuscene`, `counters`, `shaders`, `culling`, `assets`, `lod`, `streaming`, `camera`, `renderdebug`, `framegraph`, `performance`, `cvars`, `world`. |
| `world-inspect <prim>` | `view.world.inspect` | Open the World window at a prim. |
| `world-select <prim>...` | `view.world.select` | Select several prims there, as Ctrl+click does. |
| `gizmo-tool select\|translate\|rotate\|scale` | `view.gizmo.tool` | The gizmo tool, which the editor hosting the view sets; a view starts on Select, with no gizmo. Answers `{tool}`. |

## RPC methods without a console command

Every method above is also callable live: `./ngen-cli introspect call view <method> '<json params>'`. These ngen-view methods have no console command.
The asset server serves only its own methods (next section), and no `rpc.*`.

| Method | Does |
|---|---|
| `rpc.describe` | Every method with its parameter schema. |
| `rpc.ping` | Liveness and latency. |
| `rpc.version` | Protocol version and endpoint kind. |
| `introspect.list` | The records this endpoint gives. |
| `introspect.get` | One record as JSON. |
| `cvar.get` | One value by name, or every one under a prefix; an enum's `choices` and their display `labels`. |
| `cvar.set` | One value, or several as `{values: {name: value}}`; nothing is set when one fails. |
| `cvar.reset` | Reset a value, a prefix, or all. |
| `view.camera.get` | A camera's position and yaw/pitch, and its `transform` in the stage's frame and units (what `camera.add` authors). |
| `view.camera.list` | The cameras the scene authors, as the `cameras` record has them. |
| `view.transform` | A prim's local and world transform. |
| `view.lod.inspect` | One LOD root as the LOD window's inspector shows it. |
| `view.streaming.inspect` | One streaming root as the Streaming window shows it. |
| `view.lodgroups` | LOD groups under a path, with what the GPU wants and draws (answers frames later). |
| `view.setLocalTransform {prim, matrix}` | A prim's local transform as the view's own opinion until a changed layer arrives: the editor's previews of the transforms it edits. |
| `view.ui.windows` | Every window the menu bar opens: `{windows: [{name, title, menu, open}], hosted}`. A hosted view's editor lists them under its 3D View's Windows button. |
| `view.ui.window {name, open}` | Open or close one of them; answers `{name, open}`. |
| `view.status` | What the status bar shows: `{frameMs, fps, gpuMs, trianglesDrawn, trianglesScene, cameraSpeed, cpuMemoryBytes, gpuMemoryBytes, assets {connected, requested, packed, cached, failed, inFlight, bytes}, scene, ready, text}`. |
| `log.subscribe`, `log.unsubscribe`, `log.mark {text?}` | Log stream, and a mark written into the log answering its `{seq}` (answered by the endpoint itself; not in `rpc.describe`). |
| `rpc.subscribe {topics}`, `rpc.unsubscribe {topics?}`, `rpc.subscriptions` | Topics: notifications of what the process changed by its own hand, sent to the connections subscribed (answered by the endpoint itself; not in `rpc.describe`). ngen-view's are `view.selection.changed {prim}` and `view.gizmo.released {prim, matrix}`. |

Errors: `-32601` unknown method, `-32602` invalid params (names the field), `-32603` internal, `-32000` engine failure with a message.

## ngen-asset-server

Run from the directory that holds the assets; the cache is `.ngen-assets/` there. Stop it with Ctrl-C. Restart it after changing `pack.cpp`
or `src/asset/server/`.

| Flag | Does |
|---|---|
| `--watch=inotify` | Watch sources with inotify (default). |
| `--watch=poll` | Poll the sources of what clients received, and the asset catalog's roots, once a second. |
| `--delay=<id pattern>:<ms>` | Test aid: hold answers for matching ids (`*` matches anything) that long after packing. Repeatable. |

| Method | Does |
|---|---|
| `asset.request {ids, have, force}` | Request assets; answers `{request}`, then streams `asset.data` chunks and `asset.ready` or `asset.failed`. |
| `asset.delay.set {pattern, ms}` | Change a test delay at runtime; 0 ms removes it. |
| `asset.cache {ids}` or `{text, offset, limit}`, `since` | The cache's entries for these ids, or a page of them sorted by id and filtered by the text; `unchanged` when `since` is the cache's generation. |
| `asset.changed` (notification) | Sent by the server when the sources of held assets change. |
| `asset.catalog {offset, limit, under, match, type}` | A page of the asset catalog sorted by path: every file under `pack.cpp`'s roots with its type (a pack rule's name or `none`), size, time and a USD file's state; `match` takes `*`, against the name, or the whole path when it has a slash. |
| `asset.catalog.dir {path}` | One directory's files and subdirectories (with the files under each); `""` lists the roots. |
| `asset.catalog.entry {path}` | One file's entry with a USD layer's facts (doc, default prim, kind, up axis, units, sublayers, references, payloads); `entry: null` when not listed. |
| `asset.catalog.changed` (topic) | `{generation, added, removed, changed, read}`: how many files were added, removed or changed on disk, and how many USD files had their facts read; `walked` once the walk at start finished. The paths are in the log (`CatalogChanged`) and in the catalog at `generation`. |
| `introspect.list`, `introspect.get` | Its records. |

Records: `status` (pid, variant, clients, pack tasks, packer runs and their CPU time, the packer processes running now), `rules` (pack rules from `pack.cpp`),
`cache` (the cache in numbers; `asset.cache` gives its entries), `catalog` (the asset catalog in numbers: roots, files by type, USD files read and
waiting, `ngen-scanner-usd`'s runs, directories watched, changes), `requests` (in flight and recent), `clients` (bytes queued, assets waiting).

## ngen-introspect

Finds processes through `.ngen-discovery/` in the working directory. A target is `<kind>`, `<kind>:<pid>` or `<pid>` (`view`, `asset`,
`view:12345`). Exit codes: 0 ok, 1 the call returned an error, 2 no endpoint.

| Command | Does |
|---|---|
| `ngen-introspect` | The window. |
| `list` | Live endpoints and their records. |
| `get <target> <record>` | One record as JSON. |
| `describe <target>` | Every method and its parameters. |
| `call <target> <method> [params-json]` | Call a method. |
| `log [options]` | Record the log of every process, merged by time. |

The window runs in the app shell: `--frames=N`, `--screenshot=PATH`, `--script=FILE`, `--layout=PATH` (default `.ngen-introspect/layout.ini`),
`--select=TARGET/RECORD`, `--log`. It is a process of kind `introspect` with records `app.window` and `introspect.window`.

| Log option | Does |
|---|---|
| `--output=FILE` | Write the log to a file (sorted, when done). |
| `--until-exit=TARGET` | Stop once that process has exited. Without it, run until Ctrl-C. |
| `--process=A,...` | Only these processes. |
| `--category=A,...` | Only these categories. |
| `--type=A,...` | Only these event types. |
| `--severity=warning\|error` | Only this severity and above. |
| `--history` | Include what the processes' rings still hold. |

| Window option | Does |
|---|---|
| `--select=<target>/<record>` | Show a record once its process is there. |
| `--log` | Bring the Log pane to the front. |
| `--frames=N` | Quit after N frames. |
| `--screenshot=PATH` | Write the last frame as PNG. |
| `--script=FILE` | Run console commands at frames (`pane`, `screenshot`, `record`…). |
| `--layout=PATH` | Keep the panes' layout in this file (default `.ngen-introspect/layout.ini`; none with `--script` or `--frames`). |

## ngen-view records

Read live with `./ngen-cli introspect get view <record>`, or in a script with `record <record> <file>`. "Next frames" records answer a few
frames later; record them at steady state (frame 120 or later).

| Record | Holds |
|---|---|
| `status` | Frame counter, scene, selection, main camera, camera modes, the hosted view's side (`host`), the frame pacing (`pacing`: active or idle, the reasons, frames and wakes counted). |
| `cvars` | Every cvar: type, value, default, description, range or choices. |
| `scene` | The scene's id (empty for the empty scene), layer stack, up axis and units, prims, prototypes, instances, lights, LOD levels set. |
| `cameras` | The cameras the scene authors, in scene order: path, the pose `camera-use` gives (x, y, z, yaw, pitch), the transform in the stage's frame and units. |
| `environment` | The dome light, its image and the light it casts. |
| `scenethread` | Requests, composes, placement passes, assets in flight and held, readiness. |
| `gpuscene` | Scene changes, upload queue and budget, geometry pool. |
| `instancers` | Every PointInstancer: points, those shown, prototypes. |
| `variants` | Every prim with variant sets: the variant composed, counts per variant. |
| `payloads` | Every payload placement: prim, asset ids, loaded, extentsHint. |
| `assets` | What the view asked the asset server for: per asset state, size, times. |
| `culling` | Per view: instances drawn and culled, meshlets culled by frustum, cone and depth, triangles; from a frame drawn after the request (next frames). |
| `pipelines` | Every pipeline: state, shaders and hashes, last error. |
| `render` | Device, swapchain, scene tables, per-pass stats, draw log (next frames). |
| `memory` | Every allocation and memory heap (next frames). |
| `counters` | GPU zones and pipeline statistics per pass (next frames). |
| `profile` | CPU and GPU time per frame. |
| `zones` | Every profiler zone over the last 60 frames: count, total, median, longest. |
| `lod` | Every LOD root: levels, default, desired, drawn, loaded, set by hand. |
| `streaming` | Per streaming root: desired level and why, radii, state, resident, late; measured totals. |
| `lodgroups` | LOD groups, the GPU's pick and its check against the heuristic (next frames). |
| `lodtool` | The LOD tool's inspection of the root at or above the selection, tuning, layers, pops. |
| `streamingtool` | The Streaming tool's inspection of the root at or above the selection, totals, map view. |
| `debugcamera` | Debug camera position, yaw, pitch and the main camera's trail. |
| `windows` | The UI's windows and whether each is open. |
| `worldwindow` | The World window: open, selected and inspected prims, rows open, keyboard pane. |
| `notices` | What the view tells its subscribers: selections and gizmo releases published, selections set by `view.select`, notifications delivered, local opinions held and dropped. |

```sh
jq 'select(.record == "render") | .value.passes' /tmp/records.jsonl
```

## Cvars

Set with `cvar <name> <value>` or `cvar.set`; list with the `cvars` record or `cvar.get`. A prefix selects a group (`render.shadow`).

| Group | Values |
|---|---|
| `render.view` | `debug`, `buffer`, `hzblevel` |
| `render.overlay` | `buffer`, `shadow` |
| `render.shadow` | `cascades`, `tile`, `distance`, `splitLambda`, `pcf` |
| `render.sampler` | `anisotropy`, `lodBias`, `minLod`, `nearestMip` |
| `render.culling` | `enabled`, `frozen`, `occlusion` |
| `render.ambient` | `sky`, `ground` |
| `render` (other) | `antialiasing`, `prepass`, `sky.on`, `upload.budgetMiB`, `geometry.limitMiB` |
| `scene.purposes` | `guide`, `proxy` |
| `view.camera` | `follow`, `followHeight` |
| `view.fps` | `max` (frames a second while active, 0 no cap), `idle` (frames a second while idle, 0 never idles), `idleAfter` (seconds without a reason before idling) |
| `tools.debugcamera` | `on`, `controlMain`, `lod`, `cull`, `shadows`, `trail` |
| `tools.overlay` | `grid`, `origin`, `gizmos`, `aabbs`, `selectedAabb`, `culled`, `culledView`, `lightGizmos`, `cascadeFrusta` |
| `tools.lod` | `labels`, `gizmo`, `gizmoAll`, `popFlash`, `colorByDepth` |
| `tools.streaming` | `bounds`, `rings`, `ringsAll`, `labels` |

## ngen-code

Run from the repository root. A name is `#<id>`, a full name (`FrameGraph::addPass`, `src/renderer/framegraph`) or a short one.

| Command | Does |
|---|---|
| `ngen-code` | The window. |
| `index` | Index and print counts, timings and failed units. |
| `find <text>` | Nodes whose full name contains the text. |
| `node <name>` | One node: kind, parent, paths, lines, declaration, definition. |
| `edges <name> <links\|includes\|references\|inherits\|contains> <in\|out>` | A node's edges of one kind, grouped by file and owner. |
| `source <name>` | A symbol's source. |
| `layout` | The layout (use `--json`; byte-identical between runs). |

Options: `--json`, `--targets=FILE`, `--only=TEXT`, `--platform=`, `--config=`, `--fresh` (parse every unit past the index cache in
`.ngen-code/`), `--no-cache`, and for the window `--frames=N`, `--screenshot=PATH`,
`--script=FILE` (frames counted from when the index is ready), `--select=NAME`, `--layout=PATH`. Records `code.index`, `code.canvas`, `code.selection`;
methods and console commands in `src/code/README.md`.

## ngen-editor

`ngen-editor [scene] [--validation] [--frames=N] [--screenshot=PATH] [--script=FILE] [--layout=PATH]`, run in the scene's directory: the scene
is a USD file relative to it, opened through its edits layer, `.ngen-editor/edits/<scene>`, which Save applies to the scene's layers. It starts
its 3D View's ngen-view on the edits layer (`--host`), which needs the asset server running there. The layout is kept in
`.ngen-editor/layout.ini`, the view's output in `.ngen-editor/view.log`. `--validation` turns on the Vulkan validation layer in its view.

| Console | Method | Does |
|---|---|---|
| `open <path>` | `scene.open {path}` | Open a USD file with no payload loaded, on the stage's thread; answers at once. |
| `load <prim> on\|off` | `prim.load {prim, load}` | Load or unload the payloads at and under a prim, on the stage's thread. |
| `save` | `scene.save` | Apply the edits layer, then save every dirty layer on the stage's thread. |
| `apply` | `scene.apply` | Move the edits layer's opinions into the scene's layers (one undoable edit). |
| `discard [<prim> [<field>]]` | `scene.discard {prim?, field?}` | Drop the edits layer's opinions, a prim's, or one field's (one undoable edit). |
| `pending` | `scene.pending` | The edits layer's opinions, the values they hide, their destinations and which are stale. |
| `autosave on\|off` | `scene.autosave {on}` | Save on every edit (on at the start), or not. |
| `edit-target <layer>` | `layer.setEditTarget {layer}` | The layer edits go into. |
| | `prim.get {prim}`, `prim.children {prim}` | A prim (its composition, attributes and the layers holding an opinion on it); the prims under one (`/` for the root's). |
| `transform <prim> <x> <y> <z>` | `prim.setTransform {prim, translate?, rotate?, scale?, matrix?}` | Author a local transform. |
| `visible <prim> on\|off` | `prim.setVisible {prim, visible}` | Author visibility. |
| `attr <prim> <name> <value>` | `prim.setAttribute {prim, name, value}` | Author an attribute the engine reads: in a referenced asset's file when its strongest opinion is there, else in the edits layer; the value as JSON, or a string. |
| `clear <prim> <name>` | `prim.clearAttribute {prim, name}` | Remove an attribute's strongest opinion, so the next weaker one or the fallback shows; one below the edits layer as a clear there, carried out by Apply. |
| `variant <prim> <set> <variant>` | `prim.setVariant {prim, set, variant}` | Select a variant, in the edit target. |
| `find <text>` | `scene.find {text, limit?}` | The loaded prims whose name or type holds the text. |
| `filter <text>` | `scene.filter {text}` | The Scene pane's filter; empty shows the whole tree. |
| `camera-add <name>` | `camera.add {name, transform?}` | Add `/Cameras/<name>`, a `Camera` prim, where the 3D View's camera is (or at `transform`, 4 rows of 4), as an edit. |
| `camera-remove <camera>` | `camera.remove {camera}` | Remove a camera (a path, or a name under `/Cameras`) from the scene's own layers; refused for one a reference brings. |
| `select <prim>` | `selection.set {prim}` | Select, in the editor and the views it hosts. |
| `undo`, `redo` | `edit.undo`, `edit.redo` | Undo or redo the last edit. |
| `view-reconnect` | `viewpane.reconnect` | Start a new view in the 3D View pane, stopping the one there is, at the camera of the last frame. |
| `view-disconnect` | `viewpane.disconnect` | Stop the 3D View pane's view and start none until `view-reconnect`. |
| `view-resize <w> <h>` | `viewpane.resize {width, height}` | The size the view renders at, in pixels; `0 0` follows the pane. |
| `tool [select\|translate\|rotate\|scale]` | `editor.tool {tool?}` | The gizmo tool the 3D View draws on the selection (the toolbar's). |
| | `editor.debugWindow {name, open}` | Open or close one of the 3D View's debugging windows (its Windows button). |
| `repack <asset>...` | `assets.repack {ids}` | Have the asset server pack the assets again (the Assets pane's Repack). |
| `assets-view key=value,...` | `assets.view` | Set the Assets pane's kinds and filter (`failed=off`, `text=textures`), the tab (`tab=cache`), the details (`details=off`, `detailsHeight=120`) and the asset whose steps they show (`select=assets/layered/rock.usda`, `select=none`). |
| `assetbrowser-view key=value,...` | `assetbrowser.view` | Set the Asset Browser: select a file, its folders opened (`select=assets/tests/lod_groups/scene.usda`, `select=none`), filter by name (`filter=crate`), show some types (`types=usd,texture`; `types=` all), the details under the tree shown or not (`details=off`) and their height (`detailsHeight=200`, `0` their first). |
| `tests` | `tests.list` | The tests the asset catalog lists, each with its state (idle, queued, running, or its last result's). |
| `test-run [name...]` | `tests.run {names?}` | Run tests in the 3D View's view, one after another, each opening its scene in the editor; all without names. Refused for a test scene whose edits layer holds opinions, and while the scene open has layers not saved. |
| `test-stop` | `tests.stop` | End the run: the test running ends as stopped. |
| | `tests.result {name}` | A test's last result: verdict, checks with expected and actual, screenshots. |
| `tests-view <name>\|none` | `tests.view {select?, details?, detailsHeight?}` | Set the Tests pane's selected test and its details. |
| `help` (Console only) | `editor.console {line}` | Run a console line as the Console pane's command line does; the answer is logged (`ConsoleAnswered`). |
| `console-view key=value,...` | `console.view` | Set the Console pane's chips and filter (`connections=on`, `text=Edits`), the details (`details=off`, `detailsHeight=120`, 0 the first height), select rows (`select=-3:-1`, `select=none`) and copy them (`copy=lines\|json`). |

Records: `editor`, `history`, `viewpane` (the pane's view, the shared frames, the frame shown, frames shown, skipped and refused), `hostedview` (the 3D View's
view as the editor drives it), `assetserver` (the link to the asset server, and whether the editor started it), `assetbrowser` (the Asset Browser: the
folders open, the selection, the filter, the catalog's generation heard of, whether the details are open, its last error), `console` (the Console pane's lines and
subscriptions), `heuristics` (the scene's LOD heuristics, as the LOD and Streaming panes list them), `processes` (the editor, its view, the asset server
and its packers, and the directory's other tools: state, CPU, memory, GPU and GPU memory, as the Processes pane lists them) and `tests` (each test's state
and last result's counts, the run: its queue, the test running, what the next waits for; topic `tests.changed`: `{name, state}` as a test starts and finishes,
`{running: true, queued}` and `{running: false}` as a run starts and ends). The asset server's `assets`
record has each asset's steps (queued, checking, packing, packed or up to date or failed, streaming, sent, held, changed) and its topic `asset.activity`
carries them as they happen; its `packs` record lists its pack tasks: running, queued and the last 200 packed or failed. The profiler's `zones` and `plots`
have the pane's upload, `3D View frame interval ms` and `3D View input to frame ms`. The view's side is its `notices` record, `rpc.subscriptions` and, hosted,
the `status` record's `host` (`src/editor/README.md`, `src/view/README.md`).

## Every tool in the app shell

`ngen-code`, `ngen-editor` and `ngen-introspect` answer these beside their own (`src/appshell/README.md`).

| Console | Method | Does |
|---|---|---|
| | record `app.window` | The window: size, frames, the window as the OS has it, its pacing (idle or active and why), panes (open, docked, size), the layout file and whether it was restored, the history. |
| `pacing [<idle fps> [<idle after s>]]` | `app.pacing {idleFps?, idleAfter?}` | How the tool idles: frames a second with no input, typing, changing call or tool reason (10; 0 never idles), and seconds after the last input (1). |
| `pane <name> [open\|close]` | `app.pane {name, open?}` | Show or hide a pane; without `open`, toggle it. |
| `layout-reset` | `app.layout.reset` | Put every pane back where it starts. |
| `screenshot <path>` | `app.screenshot {path}` | Write the next frame as a PNG. |
| `go-back`, `go-forward` | `app.history.back`, `app.history.forward` | Back and forward through the tool's selections. |
| `record <record> [path]` | `introspect.record {name, path?}` | Append a record to a file as one JSON line, or log it. |

## Other programs

Run from the asset server's directory; most fetch from the set variant's server. Exit code 3 means usage.

| Program | Usage | Does |
|---|---|---|
| `ngen-pack` | `ngen-pack <scene>...` | Pack every asset a scene can reach (every LOD level and variant), so the cache is full. |
| `ngen-packdump` | `ngen-packdump [--vertices] <file>...` or `[--vertices] --id <id>...` | Print a scene pack as JSON, from a file or from the server. |
| `ngen-test` | `ngen-test [names...] [--view=<pid>] [--output=FILE] [--validation] [--self-test]` | Run the tests (each `expect.json` the asset catalog lists) in a headless view it starts, or in a running one; write `test-results.json` and `.ngen-test/<run>/`; exit 0 passed, 1 a test failed or timed out, 2 couldn't run (`src/testrunner/README.md`). |
| `ngen-worldcheck` | `[--lod <root>=<level>]... [--transforms] [--instancing] [--instancers] [--lod-heuristics] [--lod-authoring] [--replace <id>=<other>]... [--swap <id>=<other>]... [--output <file>] <scene id>` | Compose the World from packs and print its fingerprint; `--swap` adds the other pack as the id's after composing and composes again, to compare with `--replace`. |
| `ngen-usdcheck` | `[--lod <root>=<level>]... [--transforms] [--instancing] [--instancers] [--lod-heuristics] [--lod-picks <file>] [--output <file>] <scene file>` | Open the scene with OpenUSD and print its fingerprint, to compare with `ngen-worldcheck`. |
| `ngen-packer-*` | Run by the asset server | `usd` (layer packs), `texture` (PNG/JPG to mipped RGBA8), `exr` (sky HDR + irradiance), `shader` (GLSL to SPIR-V), `copy` (bytes unchanged). |
| `ngen-example-*` | `--frames=N --check --validation [--size=WxH] [--screenshot=PATH] [--resize-at=N]` | RHI examples; nonzero exit on a pixel mismatch or validation error. |

```sh
./_out/ngen-build -p linux-vulkan -c debug examples
for t in triangle quad texture uniforms depth rendertarget pushconstants blend lines mipcube compute timestamps gpuzones bindless indirect meshshader mipchain; do
  SDL_VIDEODRIVER=offscreen ./_out/linux-vulkan/debug/ngen-example-$t --frames=10 --check --validation >/dev/null 2>&1; echo "$t=$?"
done
```

## Where to read more

[`src/rpc/README.md`](src/rpc/README.md) (protocol, adding a method), [`src/introspect/README.md`](src/introspect/README.md) (records, the
tool), [`src/log/README.md`](src/log/README.md) (events), [`src/view/README.md`](src/view/README.md) (commands, camera, frame),
[`src/cvar/README.md`](src/cvar/README.md) (cvars), [`src/asset/README.md`](src/asset/README.md) (asset server, packers),
[`src/build/README.md`](src/build/README.md) (build system), [`src/rhi/README.md`](src/rhi/README.md) (RHI examples), and the `run-headless`
skill (`.claude/skills/run-headless/SKILL.md`).
