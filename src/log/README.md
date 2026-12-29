# Log

Every ngen process records its flow and its messages into an always-on ring in memory, and streams them over RPC to whoever subscribes:
what happened and in what order (a process started, a scene opened, a file was written), and what went wrong (errors and warnings).
`ngen-introspect` subscribes to every process in its directory and merges their events by time: in its Log pane, or as JSON lines from
`ngen-introspect log` (`src/introspect/README.md`).

![ngen-introspect's Log pane: ngen-view's, the asset server's and the window's own events merged by time, the view's warnings in orange](../../screenshots/log_hero.png)

**The log is not for data.** Counts, statistics, timings, pass lists, what is resident on the GPU, the camera: anything that can be asked
for is a record (`src/rpc/README.md`, "Records"), read when it is needed with `ngen-introspect get`, or at an exact frame with the `record`
console command. Nothing is logged every frame. A steady state is silent: a frame that runs like the last one adds nothing to the log.

Events stay in the code. There's no "remove when done" step: they document intent and narrate behaviour the next time anything near that code
runs.

## Emitting an event

```cpp
#include "log.h"

LOG_EVENT("Scene", "SceneOpened", path)
    .text(std::format("scene opened: {} prims in {:.0f} ms", prims, ms))
    .field("prims", prims)
    .field("ms", ms);

LOG_WARNING("Render", "FormatFallback", "AAPass").text("R16G16B16A16_SFLOAT not usable as storage image; falling back to blit");

LOG_ERROR("Render", "ShaderLoadFailed", id).text(std::format("shader {} was not packed", id));
```

`LOG_EVENT`, `LOG_WARNING` and `LOG_ERROR` take `(category, type, name)` and build an event of severity info, warning or error. `.text()`
sets the message for people; chain `.field(key, value)` for the values a reader filters on. The event is pushed into the ring at the end of the
statement.

**The console is the log.** Every event is also printed, prefixed with the local time: info on stdout, warnings and errors on stderr with
`warning:` or `error:`, the event's text (its type and name when it has none). Engine code prints nothing else: no `std::println`, no
`printf`, so what a process's console shows and what its log holds are the same. Give every event a text that reads on its own, path
included, since the console doesn't show the name or the fields. Only a program's own output stays outside: usage errors, and the JSON and
summaries the tools print. For fields added in a loop, name the builder: `logging::Builder event(logging::Severity::Info, "Scene", "SceneOpened",
path);` pushes when `event` goes out of scope.

| Severity | When |
|---|---|
| `info` | Flow: a lifecycle step, a load started or finished, a file written, an edit applied |
| `warning` | Something went wrong and was worked around: a format fallback, a feature off, a request that failed while the process goes on |
| `error` | Something failed: a shader that didn't load, a file that couldn't be written, a validation error |

| Argument | Rule |
|---|---|
| `category` | One of the set below. |
| `type` | CamelCase verb phrase: `SceneOpened`, `LayerMuted`, `ShaderLoadFailed`. |
| `name` | Stable identifier for the subject: USD prim path, layer path, pass name, job id. **Never** a pointer, handle, or ephemeral index. |

| Category | Covers |
|---|---|
| `Scene` | Scene open requests, open and save, meshes and materials built, render world extracted, applied edits (not preview edits), undo/redo, assets the scene could not read, OpenUSD's own diagnostics (`UsdError`, `UsdWarning`, `UsdStatus`) |
| `Render` | Shaders requested and loaded, pipelines created or pending, renderer initialised, scene uploads, the first frame presented, swapchain recreation, files written (screenshots, captures, dumps), shader and format problems, RHI messages (GPU, features, validation) |
| `Engine` | Cross-cutting infrastructure: process start and exit, the asset server connected, the session script, the window, the job system, the main loop starting, RPC listen, connect and failed calls, script commands, RenderDoc |
| `Asset` | The asset server: every line of its log, as `Message` events with the line in `text`; failed requests are warnings; the asset scanner's events by type (`CatalogScanned`, `CatalogChanged`, `CatalogUsdRead`, …) |
| `Code` | `ngen-code`: the index started and finished, units that did not parse (warnings), the layout, selections and finds, records written (`src/code/README.md`) |
| `Test` | `ngen-test` and the editor's Tests pane: the tests listed, the view started and restarted, each test started and its outcome, each check that failed, is known or is fixed; in the editor a test stopped or refused (`src/testrunner/README.md`, `src/editor/README.md`) |

Add a category only when nothing existing fits.

## Start-up reads as a timeline

A view's console, and its log, from start to the first frame (Sponza, warm cache; the shader and pipeline lines shortened):

```text
ngen-view started, pid 1269834
asset server linux-vulkan/release connected: pid 745007, port 39717
window created: 2560x1440 pixels, SDL video driver offscreen
job system: 23 workers
GPU: AMD Radeon 890M Graphics (RADV STRIX1) (…), Vulkan 1.4.354, validation off
device features: timestamps yes, calibrated timestamps yes, …
renderer initialized in 2 ms
13 shaders requested: shaders/meshlet.task, shaders/shadow.mesh, …
scene assets/main_sponza/NewSponza_Main_USD_Zup_003.usda requested
assets/main_sponza/NewSponza_Main_USD_Zup_003.usda composed: 1 layer packs in 1 rounds, 1170 prims, 0 prototypes in 3 ms
115 meshes, 28 materials and 25 textures drawn; 168 fetched in 1246 ms
draws built: 407 instances of 115 meshes, 28 materials, 1 lights in 408 ms
loaded shader shaders/shadow.mesh (70f3f74fed72fa1f)
pipeline shadow.pipeline.cullback created
start-up pipelines created after waiting 1 ms for their shaders
scene on the GPU: 407 instances, 115 meshes, 28 textures in 1911 ms
main loop started, 3601 ms after start
first frame presented (frame 1), 3614 ms after start
```

The renderer registers its pipelines before the scene loads, so their shaders pack while it does; "after waiting" is what the scene's
loading didn't cover. Each step that takes time says how long; the two "after start" lines count from the process's start (`logging::msSinceStart`).

## What not to log

- **Data.** If the event's point is a number someone will read later, it belongs in a record. `FrameGraphCompiled` with a pass count,
  `TextureUploaded` per texture or `RenderStats` every 60 frames are all data: the `render` record holds the passes, textures and draw
  counters, and a script records it at the frame it needs.
- **Steady state.** Nothing per frame, per pass, per draw or per prim, and nothing sampled every N frames. A drag sends preview edits every
  frame; only the edit that commits it is logged.
- **Echoes of a reply.** A method's result goes back to its caller. A call that fails is logged (`RpcCallFailed`), one that works isn't.

## Field conventions

`.field(key, value)` takes ints, floats, bools, string literals, `std::string`, `std::string_view`. Keys are snake_case.

- **Always on.** Every event is built and stored, whether or not anyone subscribes, so keep `.field()` arguments cheap and free of side effects.
- **Stable values.** Pointers, handles and OS resource ids differ between runs; don't emit them. Prim paths, resource names, counts and hashes
  are stable. If two runs of the same scene produce different field values, they can't be diffed.
- **Many simple fields, not one compound.** `.field("width", 2048).field("height", 2048)` beats `.field("size", "2048x2048")`.

## How it works

![LOG_EVENT prints an event and pushes it into the process's ring; LogStream sends each subscriber batches from its cursor through the I/O thread, and ngen-introspect merges the view's and the asset server's batches by ts_ns](../../screenshots/log_ring_stream.svg)

- **The ring** (`logring.*`): the process's last 65,536 events. A push takes a short lock, assigns the event its sequence number and stamps its
  time, so times never decrease with sequence. Readers copy events out by sequence number, each with its own cursor.
- **One clock.** `ts_ns` is `CLOCK_MONOTONIC` in nanoseconds, the same in every process on the machine (and the profiler's clock), so events of
  different processes merge by time.
- **The stream** (`logstream.*`): `log.subscribe {since_ns?}` starts a subscription on a connection, from the oldest event the ring holds or
  from `since_ns`; the reply is `{process, from, head}`. Then `log.events` notifications arrive, `{process, dropped, events: [...]}`, every
  50 ms or once 1,024 events wait, at most 4,096 events each. `log.unsubscribe` stops it. `log.mark {text?}` writes an info event
  `LogMark` with that text and answers `{seq}`: a subscriber that has received that seq has every event logged before the mark, which is how
  `ngen-test` knows a test's log is complete. ngen-view's `RpcEndpoint` and the asset server
  answer both on their I/O thread; the batches are made on the stream's own thread (`LogStream`), which wakes on that interval or that count,
  and queued to the I/O thread to write.
- **Never stalls a frame.** Nothing more is sent to a subscriber while over 16 MiB wait on its connection. Events the ring overwrites meanwhile
  are counted in the next batch's `dropped`.
- **Nothing lost at exit.** A process sends its last events and waits up to a second for them to be written before its connections close:
  ngen-view after its `ProcessExiting` event, the asset server when it stops.

An event on the wire, and as a line from `ngen-introspect log` (which adds `process` and leaves out `seq`):

```json
{"ts_ns":150476660312619,"process":"view:1270004","thread":"140258363158208","severity":"info","category":"Scene","type":"PacksComposed","name":"assets/main_sponza/NewSponza_Main_USD_Zup_003.usda","text":"assets/main_sponza/NewSponza_Main_USD_Zup_003.usda composed: 1 layer packs in 1 rounds, 1170 prims, 0 prototypes in 3 ms","fields":{"ms":3.132717,"packs":1,"prims":1170,"prototypes":0,"rounds":1}}
```

## Reading a log

```bash
ngen-introspect log --until-exit=view --output=/tmp/log.jsonl &   # before the view starts
jq -c 'select(.severity != "info") | {process, severity, type, text}' /tmp/log.jsonl   # what went wrong; empty on a clean run
jq -r '[.process, .type, .text] | @tsv' /tmp/log.jsonl                            # the run's flow
jq -c 'select(.category == "Scene")' /tmp/log.jsonl
jq -c 'select(.name == "/World/Cube")' /tmp/log.jsonl
ngen-introspect log --severity=warning                                                # live: warnings and errors only
```

## Troubleshooting

**My event didn't appear.**

1. Was the log command running before the process, or started with `--history`? Without `--history` it takes events from its own start.
2. Did the ring wrap? A long run before the tool connected keeps only the last 65,536 events; the tool reports dropped events on stderr.
3. Was the emitting branch reached? Add an event higher up in the path to narrow it down.
4. Did the process crash? A crash loses whatever was not yet sent, up to 50 ms of events.

**Values vary across runs.** Something ephemeral got into a field — a pointer, a handle index, a non-deterministic id. Replace it with a stable
identifier.

## Don'ts

- Don't log data or steady state ("What not to log" above). Pick the state transition, or add the value to a record.
- Don't print from engine code (`std::println`, `printf`, `std::cout`): log it, and the log prints it. Tools' own output stays on stdout
  and stderr.
- Don't put expensive computations inside `.field()`: they run on every pass through the code.
- Don't remove events because you're "done with them". They stay; that's the point.
