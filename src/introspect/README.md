# Introspection

`ngen-introspect` is the one tool for seeing into the running processes — ngen-view, ngen-asset-server, later the editor — and for calling them: their
records, their logs merged by time, and their methods. It has a window for humans and a command line for agents and scripts; both are RPC clients
and nothing else. The processes don't know about the tool: it finds them through `.ngen-discovery/` in its working directory and connects to each.

![ngen-introspect's window: the Processes pane with the asset server's, the window's own and ngen-view's records, and the Record pane with the view's assets record as a table](../../screenshots/introspect_hero.png)

ngen-view keeps its own windows. The tool shows what any process gives as records, and doesn't look into GPU buffers, textures or captures; those
stay in the view (`introspect.frame`, `introspect.gpuscene`, `capture.request`).

## Records

A record is one named piece of a process's data as JSON. Every endpoint serves its records through two methods:

- **`introspect.list`** → `{records: [{name, description}]}`
- **`introspect.get {name}`** → the record

The table behind them is `RpcRecords` in the RPC core (`src/rpc/core/rpcrecords.*`). A record's producer answers through an `RpcResponder`, at
once or frames later, so a record that needs GPU readback (`render`, `memory`, `counters`) completes when the data is in. ngen-view registers its
records with `registerRpcRecords` (engine layer); the asset server answers the two methods from its own dispatch with `serveRecordsCall`.

| Process | Record | What it holds |
|---|---|---|
| view | `status` | frame counter, scene, selection, the main camera, the camera modes (the follow mode's ground hit, the orbit's pivot), whether the camera still frames the scene as it arrives (`framing`) and the start camera not placed yet (`startCamera`) |
| view | `cvars` | every cvar with its type, value, default, description and range or choices (`src/cvar/README.md`) |
| view | `debugcamera` | the debug camera's pose and the main camera's trail (the tools'; its switches are `cvars`' `tools.debugcamera.*`) |
| view | `lodtool`, `streamingtool` | the LOD and Streaming tools: the inspection of the root at or above the selection, and the tools' totals (the tools'; `src/tools/README.md`) |
| view | `windows` | the UI's windows by name and whether each is open (the UI's) |
| view | `scene` | layer stack, up axis and units, prims (instances expanded), prototypes, instances, lights, LOD levels set, point instancers and their points, prims with variant sets |
| view | `lights` | what lights the view: the mode, the scene's direct lights and sky, the shadow owner, what the last frame's lighting pass was given, and every light by path with its state, its reason when it doesn't light, its inputs and effective strength (`src/view/README.md`, "Lights") |
| view | `environment` | the scene's sky: its dome light as authored (texture, format, pole axis, colour, intensity, exposure), whether its image is held and drawn, its irradiance's coefficients, and the light it casts facing up and facing down |
| view | `instancers` | every PointInstancer reached while drawing: its points and those shown, its prototypes, the prims its points draw |
| view | `variants` | every prim with variant sets reached while drawing: each set and the variant it composed to; per set, how many prims chose each variant |
| view | `assets` | what the view asked the asset server for and received: totals, and per asset its state, packed or cached, size, request and arrival times and the server's time |
| view | `culling` | GPU culling's latest readback, camera and per cascade: instances drawn and culled, meshlets tested and culled (frustum, cone, depth), triangles drawn after meshlet culling and before it (`instanceTriangles`), slots of LOD-group levels not drawn |
| view | `lodgroups` | LOD groups: groups placed, slots per level, what the GPU picked (groups drawing each level, falling back, forced) and that pick checked against the view's heuristic at the camera it measured from (next frames); `view.lodgroups {path}` lists the groups under a path |
| view | `profile` | the profiler's frame history, CPU and GPU time per frame |
| view | `zones` | where the time goes over the last 60 frames: every profiler zone per thread track and on the GPU, its count, total, per frame, median and longest time |
| view | `pipelines` | every pipeline the renderer registered: start-up or first use, state, shaders and hashes, the last error |
| view | `render` | the render debug snapshot (next frames) |
| view | `memory` | every allocation and heap (next frames) |
| view | `counters` | one frame's GPU zones and pipeline statistics per pass (next frames) |
| asset | `status` | pid, variant, directory, clients, pack tasks running and queued, packer runs |
| asset | `rules` | the pack rules from `pack.cpp` |
| asset | `cache` | the cache in numbers: records, sub-assets, the packed files' bytes, records by packer, its generation (`asset.cache` gives the entries) |
| asset | `requests` | requests in flight and the 64 most recent finished ones |
| asset | `clients` | connected clients, bytes queued, assets waiting to stream |
| introspect | `app.window` | the window: size, frames, its panes (open, docked, size), the layout file and whether it was restored (the app shell's, as in every tool on it) |
| introspect | `introspect.window` | the selected process and record, auto refresh and its interval, the Log pane's rows (held and shown), Pause, Follow and its filters |

Records are data and the log is flow and messages (`src/log/README.md`): a record never goes into the log.

**A record at a frame:** the console command `record <name> <file>` (method `introspect.record {name, path}`) appends the record to a file as one
JSON line: `{record, requested_frame, frame, ts_ns, value}`, `frame` being the frame it was ready (GPU readbacks take a few). The view takes the
sample itself, so the frame is exact and nothing has to be connected at that frame; a script run collects its values in one file, for example
`120 record render /tmp/records.jsonl` and `150 record memory /tmp/records.jsonl`.

**Adding a record:** `records.add(name, description, producer)` in the process — for ngen-view in the register function of the domain or
layer that owns the data (`src/view/*commands.cpp`, `src/tools/toolcommands.cpp`, `src/ui/uicommands.cpp`), `AssetServer::addRecords` for the asset server. The tool shows it without changes. A record is for reading; anything that changes
state is a method.

## Command line

```sh
./ngen-cli introspect list                              # live processes and their records
./ngen-cli introspect get view culling                  # one record as JSON
./ngen-cli introspect get asset:12345 cache
./ngen-cli introspect describe view                     # methods with parameter schemas
./ngen-cli introspect call view view.camera.set '{"x": 5.3, "y": 11.3, "z": 1.2, "yaw": -169.8, "pitch": -0.2}'
./ngen-cli introspect log --until-exit=view --output=/tmp/log.jsonl   # every process's events until the view exits
```

**`log`** subscribes to every process (`log.subscribe`, `src/log/README.md`), including ones that start later, and writes their events as
JSON lines: `ts_ns, process, thread, severity, category, type, name, text, fields`. It takes events from its own start; `--history` takes
everything the processes' rings still hold. `--until-exit=<target>` stops once a matching process has connected and gone, its last events
included; without it the command runs until Ctrl-C. `--process=`, `--category=` and `--type=` filter (comma lists); `--severity=warning` keeps
warnings and errors, `--severity=error` errors only. With `--output` the file is written at the end,
sorted by time across processes; on stdout lines go out live, about a quarter of a second after they arrive. Dropped events (overwritten in a
process's ring before they were sent) are reported on stderr.

A target is a kind (`view`), `kind:pid`, or a pid; a kind with several live processes fails and lists them. Output is JSON on stdout. Exit codes:
0 success, 1 the call returned an error (printed as JSON), 2 no process or it can't be reached, 3 usage.

## Window

`./ngen-cli introspect` with no command opens the window, which runs in the [app shell](../appshell/README.md). It has three panes: Processes on
the left, with each process's records; Record, the selected record; and Log, every process's events, as a tab beside Record, with any process
the tool can't reach named in its toolbar. The buttons at the top right show or hide each pane, and *Reset* puts them back; a pane dragged by
its tab docks elsewhere or floats. Objects show as a tree, arrays of objects as tables (click a header to sort, again to reverse, a third time for the record's own
order; a refresh sorts again). Refresh fetches the record again; Auto refreshes it on an interval. The Log pane holds the last 200,000 events of
every process, merged by time, their times in seconds from the first event received (an older one, another process's backlog, is negative),
with a severity column (warnings yellow, errors red), filters by severity, process, category, type and name, text or fields, Pause, Follow, and
the selected event below. It is drawn with SDL's
renderer and Dear ImGui — no Vulkan device, nothing of the renderer. The panes' layout is kept in `.ngen-introspect/layout.ini` in the working
directory; a run with `--script` or `--frames` keeps none unless `--layout=PATH` names a file.

**The window is a process too.** It has an RPC endpoint of kind `introspect`, so `list` shows it (and its own Processes pane, marked *this
window*), and an agent can read its records and call the methods every tool in the shell answers: `app.pane`, `app.layout.reset`,
`app.screenshot`, `introspect.record`. `--script=FILE` runs console commands at frames, as in `ngen-code`.

For a look without a display: `SDL_VIDEODRIVER=offscreen ./ngen-cli introspect --select=view/culling --frames=60 --screenshot=out.png`.
`--select=<target>/<record>` shows a record as soon as its process is there; `--log` brings the Log pane to the front.

## Layout

| Part | Files |
|---|---|
| Targets | `introspecttarget.*` — process names (`kind:pid`) and resolving a target |
| Command line | `introspectcommands.*` — `list`, `get`, `describe`, `call` over a blocking `RpcClient`; `introspectlog.*` — `log` |
| Session | `introspectsession.*` — the connections: polls discovery, connects to new processes, fetches records and subscribes to logs on an `RpcServer` that only connects out |
| Window | `introspectwindow.*` — the panes, the generic JSON view, the `introspect.window` record |
| Program | `src/apps/introspect.cpp` — arguments, and the window as a tool in the app shell |

## Known gaps

- Table cells that hold objects or arrays show compact JSON; they can't be expanded in place.
- The asset server has no `rpc.describe`, so `describe asset` fails; its methods are listed in `src/asset/README.md`.
- A process is connected to once; if the tool's connection to it drops, it isn't reconnected (a restarted process has a new pid and is).
- Profiler zones aren't on the log stream; the `profile` record has frame times, the `zones` record each zone's times over the last
  60 frames, and `dump-profile` writes the full Chrome trace.
