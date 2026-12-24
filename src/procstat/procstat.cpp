#include "procstat.h"

#include <algorithm>

namespace procstat {

namespace {

// The share of `seconds` that `deltaNs` of busy time is, as a percentage.
auto percentOf(uint64_t now, uint64_t before, double seconds) -> float {
    if (now < before || seconds <= 0.0) {
        return 0.0f;
    }
    return (float) ((double) (now - before) / (seconds * 1e9) * 100.0);
}

auto pushHistory(std::array<float, Watch::historyLength>& history, float value) -> void {
    std::rotate(history.begin(), history.begin() + 1, history.end());
    history.back() = value;
}

} // namespace

auto Watch::update(std::span<const int> pids) -> void {
    auto start = std::chrono::steady_clock::now();
    std::unordered_map<int, Row> next;
    std::string device;
    for (auto pid : pids) {
        if (next.contains(pid)) {
            continue;
        }
        auto now = std::chrono::steady_clock::now();
        Row row;
        row.sample = sample(pid);
        row.sampledAt = now;
        auto before = rows.find(pid);
        // The same process as before (a pid can be reused): rates since then, the history on.
        if (before != rows.end() && before->second.sample.alive && row.sample.alive && before->second.sample.startTicks == row.sample.startTicks) {
            const auto& old = before->second;
            auto seconds = std::chrono::duration<double>(now - old.sampledAt).count();
            row.cpuPercent = percentOf(row.sample.cpuNs, old.sample.cpuNs, seconds);
            row.gpuPercent = percentOf(row.sample.gpuNs, old.sample.gpuNs, seconds);
            row.cpuHistory = old.cpuHistory;
            row.gpuHistory = old.gpuHistory;
            pushHistory(row.cpuHistory, row.cpuPercent);
            pushHistory(row.gpuHistory, row.gpuPercent);
        }
        if (device.empty() && row.sample.gpu) {
            device = row.sample.gpuDevice;
        }
        next[pid] = std::move(row);
    }
    rows = std::move(next);
    auto previous = machineNow;
    machineNow = procstat::machine(device);
    if (previous.cpuTotalNs > 0 && machineNow.cpuTotalNs > previous.cpuTotalNs && machineNow.cpuBusyNs >= previous.cpuBusyNs) {
        auto busy = (double) (machineNow.cpuBusyNs - previous.cpuBusyNs);
        auto total = (double) (machineNow.cpuTotalNs - previous.cpuTotalNs);
        machineCpu = (float) (busy / total * 100.0 * (double) machineNow.cores);
    }
    lastUpdateMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

auto Watch::row(int pid) const -> const Row* {
    auto found = rows.find(pid);
    return found != rows.end() ? &found->second : nullptr;
}

} // namespace procstat
