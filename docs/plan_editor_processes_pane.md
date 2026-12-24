# Editor Processes pane: what runs, what doesn't, and what each costs

**Status. Landed.**

## Current state
- **Processes in a directory.** ngen is several processes working in one directory:
  - the editor and its hosted ngen-view;
  - the asset server and the packer processes it runs;
  - optionally `ngen-code` and `ngen-introspect`.
- **Discovery.** Every process with an RPC endpoint writes `.ngen-discovery/<kind>-<pid>.json` (kind, pid, port, label, start time):
  the app-shell tools (`editor`, `code`, `introspect`), the view (`view`) and the asset server (`asset`).
  - Packers have no endpoint: they are children of the asset server (`runProcess`, `src/asset/server/packjobs.cpp`).
  - The server counts their runs (`packerRuns`) but doesn't say which run now.
- **What the editor shows today.** It knows its hosted view (`ViewProcess`: starting, running, stopped and why) and its asset server
  (`EditorAssets`). Each shows in a different place:
  - the 3D View pane's line;
  - the toolbar's asset-server chip;
  - the Console's process chips.
- **Cost.** No window shows what a process costs (CPU, memory, GPU). The view reports its own CPU and GPU memory in `view.status`.
- **Per-process GPU numbers.** amdgpu gives them, checked on this machine:
  - `/proc/<pid>/fdinfo/<fd>` of a process's DRM file has `drm-engine-gfx` and `drm-engine-compute` (busy time in ns),
    `drm-memory-vram` and `drm-memory-gtt`, and `drm-client-id` (the same client may be open on several fds);
  - `/sys/class/drm/card1/device/` has the whole GPU's `gpu_busy_percent`, `mem_info_vram_used` / `_total` and `mem_info_gtt_used` /
    `_total`.
- **Overlap.** `ngen-introspect`'s window lists the running processes too, for their records and logs, not their cost.

## Scope
- In:
  - A library that samples a process's CPU time, memory and GPU time and memory, and the machine's totals, on Linux.
  - The asset server says which packers run now and what each run cost.
  - An editor pane, Processes, that lists:
    - the processes in its directory;
    - the ones it expects and that aren't running;
    - for each process, its state, uptime, CPU %, memory, GPU % and GPU memory, with a minute of history.
  - The editor's `processes` record.
- Out:
  - Starting or stopping processes from the pane.
  - Processes in other directories.
  - Per-thread CPU: the profiler has that.
  - Other platforms than Linux.
  - `ngen-introspect` showing the same numbers (see Deferred).

## Decisions
1. **Where the numbers come from.**
   - (a) The editor reads the OS per pid: `/proc/<pid>/stat` (CPU time, start time), `/proc/<pid>/status` (`VmRSS`), the DRM fdinfo
     (GPU), and sysfs for the machine.
   - (b) Each process reports itself in a common record.

   I lean (a). It needs nothing from the processes, covers any process by pid (packers included), and a process that hangs still has numbers.
   The engine's own numbers stay where they are (`view.status`: frame time, its Vulkan memory) and the pane shows them beside the OS's.
2. **What "not running" means.** The editor expects:
   - the asset server, which it connects to;
   - its hosted view, whose state `ViewProcess` has.

   They are always listed: *not running* (the asset server), or *starting*, *disconnected*, *exited* with the reason (the view). Other
   processes in the directory's discovery are listed while they run. I lean this way. The alternative, listing only what runs, hides the
   case the pane is most useful for.
3. **Packers.** Two ways:
   - (a) The asset server lists the packers running now in its `status` record (`packers: [{pid, asset, packer, ms}]`), and per run records
     its CPU time and peak memory (from `wait4`'s `rusage`) in the asset's `packed` or `failed` step and its log line.
   - (b) The editor finds the server's children in `/proc/<pid>/task/*/children`.

   I lean (a). A packer runs tens of milliseconds, so a sampler at 2 Hz would miss most runs, and `rusage` gives the cost of every run
   exactly. The pane lists running packers under the asset server, and the asset server's row counts the runs and their CPU time.
4. **The library.** `src/procstat/` (`procstat.h`, `procstatlinux.cpp`): standard library only, no RPC or ImGui, so `ngen-introspect` can
   use it later. I lean this way, rather than code in `src/editor/`, because sampling a process isn't the editor's.
5. **CPU %'s scale.** One core is 100%, as `top` shows it, so a view using three cores reads 300%. The alternative is the whole machine
   as 100%. I lean per core: a process's number then doesn't change with the machine. The machine's line gives the total and the core count.

## Steps
1. **`src/procstat/`**, the library `procstat` in `build.cpp`.
   ```cpp
   namespace procstat {

   // A process's counters as the OS has them; rates come from two samples.
   struct Sample {
       int pid = 0;
       bool alive = false;
       std::string name;           // its comm
       int64_t startedUnixMs = 0;
       uint64_t cpuNs = 0;         // user and system time since it started
       uint64_t residentBytes = 0; // VmRSS
       uint64_t gpuNs = 0;         // gfx and compute engine time, its DRM clients summed once each
       uint64_t vramBytes = 0;
       uint64_t gttBytes = 0;
   };

   struct Machine {
       uint32_t cores = 0;
       uint64_t cpuNs = 0; // every core's busy time, from /proc/stat
       uint64_t memoryTotalBytes = 0;
       uint64_t memoryAvailableBytes = 0;
       uint32_t gpuBusyPercent = 0;
       uint64_t vramUsedBytes = 0;
       uint64_t vramTotalBytes = 0;
       uint64_t gttUsedBytes = 0;
       uint64_t gttTotalBytes = 0;
   };

   auto sample(int pid) -> Sample;
   auto machine() -> Machine;

   // Rates over time for a set of pids: CPU and GPU % since the last update, and the last 120 updates of each.
   class Watch {
   public:
       struct Row {
           Sample sample;
           float cpuPercent = 0.0f;
           float gpuPercent = 0.0f;
           std::array<float, 120> cpuHistory = {};
           std::array<float, 120> gpuHistory = {};
       };
       auto update(std::span<const int> pids) -> void;
       auto row(int pid) const -> const Row*;
       auto machine() const -> const Machine&;
   };

   } // namespace procstat
   ```
   - It finds the GPU card as the DRM device the process's fdinfo names (`drm-pdev`), so `card1` isn't hard-coded.
   - A process with no DRM file has GPU 0.
2. **Asset server: packers.**
   - `runProcess` keeps the child's pid while it runs, so the server can list it, and returns `cpuMs` and `maxRssBytes` from `wait4`.
   - The `status` record gains `packers` (pid, asset, packer, ms so far) and `packerCpuMs` (every run's sum).
   - The `packed` and `failed` steps carry `cpuMs` and `maxRssBytes`, and so does the log's "packed in" line.
3. **Editor: `EditorProcesses`** (`src/editor/editorprocesses.*`).
   - At 2 Hz on the main thread it builds the list:
     - itself;
     - the hosted view (from `ViewProcess`, by state);
     - the asset server (from `EditorAssets`), with its packers from its `status`;
     - every other endpoint in `listRpcEndpoints()`.
   - It updates a `procstat::Watch` with their pids.
   - The editor's `processes` record has the list and the machine.
   - If sampling costs over 0.5 ms a frame it moves to a background job (`src/jobs`).
4. **Editor: the Processes pane** (`editortoolpanes.cpp`, docked with Assets and Console).
   - The machine's line: cores and CPU %, memory used of total, GPU busy %, VRAM and GTT used of total.
   - One row per process:
     - a state dot;
     - the kind in its colour (the view teal, the asset server violet, as the Console has them);
     - pid, label (the view's scene, the server's variant), state, uptime;
     - CPU % and GPU % with a minute's sparkline each;
     - memory, VRAM and GTT.
   - A packer row sits under the asset server, with its asset and time so far. The asset server's row shows packer runs and their CPU time.
   - An expected process not running is a dim row with its reason, and how to start it in the tooltip (`./ngen-cli asset-server`).
   - A click on the view's row focuses the 3D View; on the asset server's, the Assets pane. A right click copies the pid.
5. **Docs.**
   - `src/procstat/README.md`, linked from the root `README.md` and the folder list in `AGENTS.md`.
   - `src/editor/README.md` (the pane, the record).
   - `src/asset/README.md` (`packers`, `cpuMs`, `maxRssBytes`).
   - `REFERENCE.md`.
   - `GLOSSARY.md` if a term comes up.

## Visibility
- Records:
  - the editor's `processes` (each process: kind, pid, label, state, why not running, uptime, CPU %, memory, GPU %, VRAM, GTT, and for
    the asset server its packers; and the machine's line);
  - the asset server's `status` gains `packers` and `packerCpuMs`;
  - its steps and log gain each packer run's `cpuMs` and `maxRssBytes`.
- RPC and console commands: none new. The pane has no setting an agent needs to drive; the record holds everything it shows.
- UI: the Processes pane in the editor.

## Verification
- On `assets/layered` in the editor, the pane and the `processes` record list three processes: the editor, the view and the asset server.
  - Each one's memory equals its `VmRSS`.
  - Its CPU % is within 10 points of `top -b -n 2 -d 1 -p <pid>`'s second sample.
  - The view's VRAM plus GTT is within 10% of `view.status`'s `gpuMemoryBytes`.
- `ngen-code` started in the directory adds a row; quitting it removes it.
- `assets.repack` of `assets/sponzacopy/sponza.usda`: the record's asset server has a packer (pid, asset) while it runs; the `packed`
  step has `cpuMs` and `maxRssBytes`; the server's `packerCpuMs` grows by the step's `cpuMs`.
- My asset server stopped: its row says *not running* within a second. `viewpane.disconnect`: the view's row says *disconnected*.
- The editor's `frame_ms` with the pane open is within 0.1 ms of closed, on Sponza.

## Deferred / follow-ups
- Starting the asset server from the pane: when starting it by hand is the usual stumble.
- `ngen-introspect` showing the same numbers with `procstat`: when it is used to watch processes the editor doesn't run with.
- Processes in other directories (the user's other checkouts): when two working directories are in use at once.
- Other platforms: with the first non-Linux platform.

## Outcome
Landed as planned, with these differences:
- **The sample runs in a background job** from the start. Reading `/proc` for three processes cost 1 to 2.4 ms in the editor (0.3 ms
  warm in a tight loop), over the 0.5 ms the plan set. The editor now starts two job workers (`JobSystem::init(2)`); the main thread gathers
  what it knows of the view and the asset server, and the job `ProcessSample` lists the endpoints and samples. The files are read with
  `open`/`read`, which took a process's sample from 0.30 to 0.07 ms against streams.
- **A process's name is its executable's** (`/proc/<pid>/exe`), not `comm`: the profiler renames each main thread `Main`.
- **Start times come from `/proc/uptime`**, since `/proc/stat`'s `btime` is in whole seconds; a pid's identity across samples is its raw
  start ticks.
- **The state is a chip**, not a dot; the label is short (a scene's file name) with the whole in the tooltip.
- **Not checked**: `ngen-code` adding a row, since it needs arguments to stay up; an `ngen-introspect` window was used instead.

Verification, on `assets/layered` and `assets/sponzacopy`:
- memory equaled `VmRSS` for all three; CPU % was within 2 points of `top` (32 and 31, 104 and 104.8);
- the view's VRAM plus GTT, 247 MB, against `view.status`'s `gpuMemoryBytes`, 249 MB;
- the Sponza repack listed `ngen-packer-usd` (174 MB resident) under the asset server; its `packed` step had `cpuMs` 7630 and `maxRssBytes`
  2.5 GB, `packerCpuMs` 7630.175, and the log line `packed in 8374 ms (7630 ms CPU, 2414.3 MiB peak)`;
- the asset server stopped: *not running* with its error and how to start one, within a second; back on restart;
- `viewpane.disconnect`: *disconnected by the editor*; reconnected: running with the new pid;
- frame time on Sponza 0.40 ms median with the pane closed and open; no warnings or errors in the log.

Found with it: the editor's GTT grows by about 1 GB the first time the 3D View is disconnected, and stays (124 MB to 1.16 GB). It comes from
the disconnect path, not this change.
