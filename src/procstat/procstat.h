#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// What a process costs, and the machine it runs on, as the OS counts them (src/procstat/README.md): CPU time and resident memory, and the
// GPU's busy time and memory the GPU driver gives per process. Read from outside the process, by pid: the process does nothing for it. The
// counters are totals; Watch turns two samples into rates.
namespace procstat {

// A process's counters as the OS has them.
struct Sample {
    int pid = 0;
    bool alive = false;
    std::string name;           // its executable's file name
    int64_t startedUnixMs = 0;  // when it started
    uint64_t startTicks = 0;    // when it started, in clock ticks since boot: with the pid, it names the process (a pid can be reused)
    uint64_t cpuNs = 0;         // user and system time since it started, all its threads
    uint64_t residentBytes = 0; // VmRSS
    uint64_t gpuNs = 0;         // the GPU's graphics and compute engines' time for it, each of its GPU clients counted once
    uint64_t vramBytes = 0;     // its GPU memory in VRAM (on an APU, the carve-out)
    uint64_t gttBytes = 0;      // its GPU memory in system memory mapped for the GPU
    bool gpu = false;           // it has a GPU client: the numbers above mean something
    std::string gpuDevice;      // the GPU's PCI address, as the driver names it ("0000:65:00.0")
};

// The machine's counters.
struct Machine {
    uint32_t cores = 0;
    uint64_t cpuBusyNs = 0;  // every core's busy time since boot
    uint64_t cpuTotalNs = 0; // every core's time since boot, idle included
    uint64_t memoryTotalBytes = 0;
    uint64_t memoryAvailableBytes = 0;
    bool gpu = false; // the GPU's numbers below were read
    uint32_t gpuBusyPercent = 0;
    uint64_t vramUsedBytes = 0;
    uint64_t vramTotalBytes = 0;
    uint64_t gttUsedBytes = 0;
    uint64_t gttTotalBytes = 0;
};

// Reads a process's counters; alive is false when there is no such process.
auto sample(int pid) -> Sample;
// The processes `pid` started that run now, as the OS lists them at the call (each of its threads' children).
auto children(int pid) -> std::vector<int>;
// Reads the machine's counters; the GPU's from `gpuDevice` (a PCI address a sample gave), or the first GPU that has them when empty.
auto machine(const std::string& gpuDevice) -> Machine;

// Rates for a set of processes: CPU % (one core is 100%) and GPU % (the GPU's engines busy for it) since the previous update, or since the
// process started when this update is the first to see it, and the last 120 updates of each, oldest first.
class Watch {
public:
    static constexpr size_t historyLength = 120;
    struct Row {
        Sample sample;
        float cpuPercent = 0.0f;
        float gpuPercent = 0.0f;
        std::array<float, historyLength> cpuHistory = {};
        std::array<float, historyLength> gpuHistory = {};
        std::chrono::steady_clock::time_point sampledAt;
    };

    // Samples every pid, forgets those not given; the machine with them. Takes about 20 µs a process (more for one with many files open).
    auto update(std::span<const int> pids) -> void;
    auto row(int pid) const -> const Row*;
    auto machine() const -> const Machine& { return machineNow; }
    // The machine's CPU % over the last update, all cores (each core 100%).
    auto machineCpuPercent() const -> float { return machineCpu; }
    // How long the last update took.
    auto updateMs() const -> double { return lastUpdateMs; }

private:
    std::unordered_map<int, Row> rows;
    Machine machineNow;
    float machineCpu = 0.0f;
    double lastUpdateMs = 0.0;
};

} // namespace procstat
