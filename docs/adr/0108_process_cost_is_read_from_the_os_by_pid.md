# 108. What a process costs is read from the OS by pid; the asset server counts each packer run

Date: 2026-12-23

## Status

Accepted

## Context

ngen runs as several processes in one directory: the editor and its hosted ngen-view, the asset server and the packer processes it starts,
and at times ngen-code and ngen-introspect ([ADR 34](0034_process_split.md)). No window showed which of them
ran, which the editor expected and didn't find, or what each cost in CPU, memory and GPU. Each process reported some of its own numbers
(`view.status`: frame time, its Vulkan memory; the asset server's `status`: packer runs), each in its own shape, and a packer, which runs for
tens of milliseconds to seconds and has no endpoint, reported nothing.

## Decision

Decided with Henrik on 2026-12-23 ([plan_editor_processes_pane.md](../plan_editor_processes_pane.md)).

- **A process's cost is read from outside, by pid**, from the OS: CPU time and start time from `/proc/<pid>/stat`, resident memory from
  `/proc/<pid>/status`, the GPU's busy time and memory from the DRM driver's per-client counters (`/proc/<pid>/fdinfo`), and the machine's
  totals from `/proc/stat`, `/proc/meminfo` and sysfs. A process does nothing for it, so one that hangs, or has no endpoint, is measured the
  same. The library is `src/procstat/`, standard library only; Linux in `procstatlinux.cpp`.
- **A process's own numbers stay its own.** `view.status` says what the engine does (frame time, the memory it allocated); procstat says
  what the OS charges it. The two sit side by side.
- **The asset server counts each packer run itself**: it lists the packers running now in its `status` record (`packers`), and takes each
  run's CPU time and peak resident memory from `wait4`'s `rusage` into the run's `packed` or `failed` step and its log line, with the sum in
  `packerCpuMs`.
- **CPU % is per core**, as `top` shows it: a process busy on three cores is 300%.
- **The editor expects its view and its asset server**: they are listed when they don't run, with why. Other processes with an endpoint in
  the directory are listed while they run.
- Rejected:
  - each process reporting itself in a common record: it needs every process's cooperation, a hung process has no numbers, and packers have
    no endpoint;
  - sampling the asset server's children (`/proc/<pid>/task/*/children`) for packers: a sampler at 2 Hz misses most runs, and `rusage`
    gives every run's cost exactly;
  - the machine as 100%: a process's number would change with the machine it runs on.

## Consequences

- Easier:
  - the editor's Processes pane and its `processes` record show every process of the directory, running or expected, with the same numbers
    for each; an agent reads them with `ngen-cli introspect get editor processes`;
  - a packer run's cost is in its step, so a slow or large pack is seen without a profiler.
- Harder:
  - the GPU numbers depend on the driver's fdinfo keys: amdgpu gives them all; another driver may give fewer, and the pane says `no GPU`;
  - reading `/proc` costs about a millisecond for three processes, so the editor samples in a background job, and the editor now starts two
    job workers (`JobSystem::init(2)`);
  - another platform needs its own `procstat` file.

## Verification

- Sources: [plan_editor_processes_pane.md](../plan_editor_processes_pane.md); ADR 34.
- Code:
  - `procstat::sample`, `procstat::machine` (`src/procstat/procstatlinux.cpp`), `procstat::Watch` (`src/procstat/procstat.cpp`);
  - `runProcess` with its `started` callback and `wait4` (`src/asset/server/packjobs.cpp`); `AssetServer::runPacker` and `status`, the
    `runningPackers` list (`src/asset/server/assetserver.cpp`);
  - `EditorProcesses::update`, `Work::run` and `record` (`src/editor/editorprocesses.cpp`); `EditorPanes::drawProcesses`
    (`src/editor/editortoolpanes.cpp`); `JobSystem::init(2)` in `src/apps/editor.cpp`.
- Checked on `assets/layered` and `assets/sponzacopy` in the editor:
  - each process's memory equaled its `VmRSS`, and its CPU % was within 2 points of `top`'s;
  - the view's VRAM plus GTT (247 MB) was within 1% of `view.status`'s `gpuMemoryBytes` (249 MB);
  - a repack of Sponza listed `ngen-packer-usd` under the asset server while it ran; its `packed` step had `cpuMs` 7630 and `maxRssBytes`
    2.5 GB, and `packerCpuMs` equaled it;
  - the asset server stopped showed *not running* with its connection error; `viewpane.disconnect` showed *disconnected*; an
    `ngen-introspect` window added a row and removed it on quitting;
  - the editor's frame time was 0.40 ms on Sponza with the pane open and closed; the sample took 1 to 2.4 ms in its job.
- Differs from plan: the state is a chip, not a dot; the sample runs in a background job from the start, since it cost over the plan's 0.5 ms;
  the process's name is its executable's, not `comm`, because the profiler renames the main thread `Main`.
