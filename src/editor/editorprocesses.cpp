#include "editorprocesses.h"

#include "editorassets.h"
#include "rpcdiscovery.h"
#include "viewprocess.h"

#include <algorithm>
#include <chrono>
#include <set>
#include <unistd.h>

namespace {

constexpr auto updateInterval = std::chrono::milliseconds(500);

} // namespace

auto EditorProcesses::update(const ViewProcess* view, const EditorAssets& assets) -> void {
    if (sampling) {
        if (!fence.ready()) {
            return;
        }
        sampling = false;
        list = work->list;
        sampler = work->watch;
        updates++;
    }
    auto now = std::chrono::steady_clock::now();
    if (updates > 0 && now - lastUpdate < updateInterval) {
        return;
    }
    lastUpdate = now;
    std::vector<Process> known;

    // The editor.
    known.push_back({.kind = "editor", .pid = (int) getpid(), .state = "running", .expected = true});

    // Its hosted view, as the 3D View's process has it.
    Process hosted{.kind = "view", .expected = true};
    if (view == nullptr) {
        hosted.state = "not running";
        hosted.reason = "the 3D View has started none";
    } else {
        hosted.pid = view->pid();
        hosted.label = view->scene();
        switch (view->state()) {
            case ViewProcess::State::Running:
                hosted.state = "running";
                break;
            case ViewProcess::State::Starting:
                hosted.state = "starting";
                break;
            case ViewProcess::State::Stopped: {
                hosted.pid = 0;
                // Why it isn't running: the editor stopped it, it ended, it couldn't start, or it hasn't started yet.
                const auto& exit = view->exitReason();
                if (exit == ViewProcess::disconnectedReason) {
                    hosted.state = "disconnected";
                    hosted.reason = exit;
                } else if (exit == ViewProcess::restartReason) {
                    hosted.state = "restarting";
                    hosted.reason = exit;
                } else if (!exit.empty()) {
                    hosted.state = "exited";
                    hosted.reason = exit;
                } else if (!view->startError().empty()) {
                    hosted.state = "failed to start";
                    hosted.reason = view->startError();
                } else {
                    hosted.state = "not started";
                    hosted.reason = assets.serverStarting() ? "waits for the asset server the editor started" : "starts with the next frame";
                }
                break;
            }
        }
    }
    known.push_back(hosted);

    // The asset server; the processes it runs are listed by the sample.
    auto server = assets.snapshot();
    Process asset{.kind = "asset", .expected = true};
    if (server.connected) {
        asset.pid = server.pid;
        asset.state = "running";
        if (server.status.is_object()) {
            asset.label = server.status.value("variant", std::string());
        }
    } else {
        asset.state = "not running";
        asset.reason = server.error.empty() ? "connecting" : server.error;
        if (!server.startError.empty()) {
            asset.reason = server.startError;
        }
        asset.reason += "; start one in the editor's directory: ./ngen-cli asset-server";
    }
    known.push_back(asset);
    runs = 0;
    runsCpuMs = 0.0;
    if (server.connected && server.status.is_object()) {
        runs = server.status.value("packerRuns", (uint64_t) 0);
        runsCpuMs = server.status.value("packerCpuMs", 0.0);
    }
    std::map<int, std::pair<std::string, std::string>> labels;
    if (server.connected && server.status.is_object()) {
        for (const auto& packer : server.status.value("packers", nlohmann::json::array())) {
            labels[packer.value("pid", 0)] = {packer.value("asset", std::string()), packer.value("packer", std::string())};
        }
    }
    work->known = std::move(known);
    work->labels = std::move(labels);
    auto job = work;
    fence = JobSystem::submit(
        [job] {
            job->run();
        },
        "ProcessSample",
        JobKind::Background);
    sampling = true;
}

auto EditorProcesses::Work::run() -> void {
    list = known;
    // The asset server's children as the OS lists them now, labelled by what its status said of each pid: a process that started since
    // the status has no label yet, and one that ended is gone.
    for (const auto& process : known) {
        if (process.kind != "asset" || process.pid == 0) {
            continue;
        }
        for (auto pid : procstat::children(process.pid)) {
            Process child{.kind = "packer", .pid = pid, .state = "running", .parent = process.pid};
            auto label = labels.find(pid);
            if (label != labels.end()) {
                child.label = label->second.first;
                child.program = label->second.second;
            }
            list.push_back(child);
        }
    }
    std::set<int> listed;
    for (const auto& process : list) {
        if (process.pid != 0) {
            listed.insert(process.pid);
        }
    }
    // Every other process with an endpoint in the directory; the asset server, before its status record arrives, takes its endpoint's label
    // (its variant).
    for (const auto& endpoint : listRpcEndpoints()) {
        if (listed.contains(endpoint.pid)) {
            for (auto& process : list) {
                if (process.pid == endpoint.pid && process.kind == "asset" && process.label.empty()) {
                    process.label = endpoint.label;
                }
            }
            continue;
        }
        listed.insert(endpoint.pid);
        list.push_back({.kind = endpoint.kind, .pid = endpoint.pid, .label = endpoint.label, .state = "running"});
    }
    std::vector<int> pids;
    for (const auto& process : list) {
        if (process.pid != 0) {
            pids.push_back(process.pid);
        }
    }
    watch.update(pids);
    // A child that ended between being listed and being sampled isn't listed; the others take their program's name and age from the sample.
    auto nowUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::erase_if(list, [this](const Process& process) {
        const auto* row = watch.row(process.pid);
        return process.kind == "packer" && (row == nullptr || !row->sample.alive);
    });
    for (auto& process : list) {
        if (process.kind != "packer") {
            continue;
        }
        const auto* row = watch.row(process.pid);
        if (process.program.empty()) {
            process.program = row->sample.name;
        }
        process.runningMs = (double) std::max<int64_t>(0, nowUnixMs - row->sample.startedUnixMs);
    }
}

auto EditorProcesses::record() const -> nlohmann::json {
    const auto& machine = sampler.machine();
    auto processes = nlohmann::json::array();
    for (const auto& process : list) {
        nlohmann::json out = {
            {"kind", process.kind},
            {"pid", process.pid},
            {"label", process.label},
            {"state", process.state},
            {"expected", process.expected},
        };
        if (!process.reason.empty()) {
            out["reason"] = process.reason;
        }
        if (process.kind == "packer") {
            out["parent"] = process.parent;
            out["program"] = process.program;
            out["runningMs"] = process.runningMs;
        }
        if (process.kind == "asset") {
            out["packerRuns"] = runs;
            out["packerCpuMs"] = runsCpuMs;
        }
        if (const auto* row = sampler.row(process.pid); row != nullptr && row->sample.alive) {
            auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            out["name"] = row->sample.name;
            out["uptimeS"] = (double) std::max<int64_t>(0, nowMs - row->sample.startedUnixMs) / 1000.0;
            out["cpuPercent"] = row->cpuPercent;
            out["residentBytes"] = row->sample.residentBytes;
            out["gpu"] = row->sample.gpu;
            if (row->sample.gpu) {
                out["gpuPercent"] = row->gpuPercent;
                out["vramBytes"] = row->sample.vramBytes;
                out["gttBytes"] = row->sample.gttBytes;
            }
        }
        processes.push_back(out);
    }
    return {
        {"machine",
         {
             {"cores", machine.cores},
             {"cpuPercent", sampler.machineCpuPercent()},
             {"memoryTotalBytes", machine.memoryTotalBytes},
             {"memoryAvailableBytes", machine.memoryAvailableBytes},
             {"gpu", machine.gpu},
             {"gpuBusyPercent", machine.gpuBusyPercent},
             {"vramUsedBytes", machine.vramUsedBytes},
             {"vramTotalBytes", machine.vramTotalBytes},
             {"gttUsedBytes", machine.gttUsedBytes},
             {"gttTotalBytes", machine.gttTotalBytes},
         }},
        {"processes", processes},
        {"updates", updates},
        {"sampleMs", sampler.updateMs()},
    };
}
