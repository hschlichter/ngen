# Process stats

`procstat` reads what a process costs from the OS, by pid: CPU time, resident memory, and the GPU's busy time and memory the GPU driver
counts for it, with the machine's totals beside them. The process does nothing for it, so one that hangs or never started an endpoint is
measured the same as one that answers. Standard library only: no RPC, no ImGui, no engine code. The editor's Processes pane is its user
(`src/editor/README.md`, "The tools").

## Rules

- **Outside in.** Every number is read from the OS about a pid; nothing asks the process. A process's own view of itself (the view's
  `view.status`, the asset server's `status`) says what it does; this says what it costs.
- **Totals, then rates.** `sample(pid)` and `machine(device)` return counters as the OS keeps them (nanoseconds of CPU, bytes). `Watch` keeps
  the last sample per pid and turns two into rates (CPU %, GPU %) and a minute of history (120 samples). A process an update sees for the
  first time gets its rates since it started (its busy time over its age, as `ps` gives %CPU), so one that lives less than the time between
  two updates (a packer, a run of `ngen-scanner-usd`) shows what it uses while it is listed. Both are counted in clock ticks (10 ms), so a
  process a few ticks old reads coarse. `children(pid)` lists the processes a process started that run now, as the OS has them at the call.
- **A pid names a process with its start time.** A pid can be reused; `Watch` keeps a row's history only while the pid's start time
  (`startTicks`) is the same.
- **One core is 100%.** A process's CPU % is its CPU time over the wall time, so a process busy on four cores is 400%, as `top` shows it.
- **Platform code by suffix.** `procstat.h` and `procstat.cpp` (`Watch`) are portable; `procstatlinux.cpp` reads Linux's `/proc` and
  sysfs. Another platform adds its own file.

## What it reads on Linux

| Number | From |
|---|---|
| CPU time | `/proc/<pid>/stat`: `utime` and `stime` (fields 14 and 15, in clock ticks), all threads |
| started | `/proc/<pid>/stat`: `starttime` (field 22, ticks since boot), with `/proc/uptime` for when the machine booted |
| name | the `/proc/<pid>/exe` link's file name (a program may rename its main thread, which `comm` gives) |
| resident memory | `/proc/<pid>/status`: `VmRSS` |
| GPU busy time, VRAM, GTT | `/proc/<pid>/fdinfo/<fd>` of each fd open on `/dev/dri/*`: `drm-engine-gfx` and `drm-engine-compute` (ns), `drm-memory-vram` and `drm-memory-gtt` (KiB), `drm-pdev`; a DRM client open on several fds (`drm-client-id`) counts once |
| machine CPU | `/proc/stat`'s `cpu` line: busy is the total less `idle` and `iowait` |
| machine memory | `/proc/meminfo`: `MemTotal`, `MemAvailable` |
| machine GPU | the GPU's sysfs directory (`/sys/bus/pci/devices/<drm-pdev>/`, or the first `/sys/class/drm/card*/device` that has them): `gpu_busy_percent`, `mem_info_vram_used` and `_total`, `mem_info_gtt_used` and `_total` |

GTT is system memory the GPU has mapped; on an APU, VRAM is the carve-out of system memory set aside for the GPU, so both are system RAM. The
fdinfo keys are the DRM subsystem's (`drm-usage-stats` in the kernel's documentation); amdgpu gives them all, other drivers some, and a process
with no DRM client reports `gpu = false`.

The files are read with `open` and `read`, not streams: they are generated as they are read, and a sample of the editor, its view and the
asset server costs about a millisecond, most of it the fd links of a process with many files open. The editor takes its samples in a background
job for that reason.

## API

```cpp
#include "procstat.h"

procstat::Watch watch;
// Samples each pid and the machine; twice a second.
watch.update(pids);
if (const auto* row = watch.row(pid)) {
    // Since the last update, and the last 120, oldest first.
    float cpu = row->cpuPercent;
    float oldest = row->cpuHistory.front();
    uint64_t resident = row->sample.residentBytes;
}
// As a process's: all cores busy is cores * 100.
float machine = watch.machineCpuPercent();
```

`update` drops the rows of pids it wasn't given. `updateMs` says how long the last update took.
