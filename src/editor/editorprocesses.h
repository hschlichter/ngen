#pragma once

#include "jobsystem.h"
#include "procstat.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

class EditorAssets;
class ViewProcess;

// The processes the editor works with, and what each costs, for the Processes pane and the `processes` record: the editor, its hosted
// view and the asset server, listed whether they run or not; the processes the asset server runs (packers, ngen-scanner-usd), under it while
// they are alive at a sample, as the OS lists its children then, labelled by its status record; and every other process with an endpoint in
// the directory (.ngen-discovery), while it runs. Their CPU, memory and GPU are read from the OS by pid
// (procstat), twice a second: the main thread says what it knows of the view and the asset server, and a background job lists the endpoints
// and samples, since reading /proc costs about a millisecond. The pane shows the last sample until the next is taken.
class EditorProcesses {
public:
    struct Process {
        std::string kind;      // editor, view, asset, packer, or another endpoint's kind (code, introspect)
        int pid = 0;           // 0 while it doesn't run
        std::string label;     // the view's scene, the asset server's variant, a packer's asset
        std::string state;     // running, starting, not running, disconnected, exited
        std::string reason;    // why it doesn't run, or how to start it
        bool expected = false; // the editor expects it, so it is listed when it doesn't run
        int parent = 0;        // a packer's asset server
        std::string program;   // a packer's program
        double runningMs = 0;  // a packer's time so far, at the sample
    };

    // On the main thread, each frame: takes the last sample once its job is done, and starts the next at most twice a second. `view` is the
    // 3D View's process, if it has one.
    auto update(const ViewProcess* view, const EditorAssets& assets) -> void;
    auto processes() const -> const std::vector<Process>& { return list; }
    auto watch() const -> const procstat::Watch& { return sampler; }
    // The asset server's packer runs and their CPU time, from its status record.
    auto packerRuns() const -> uint64_t { return runs; }
    auto packerCpuMs() const -> double { return runsCpuMs; }
    // The JSON of the processes record.
    auto record() const -> nlohmann::json;

private:
    // What a sample's job works on: the main thread fills `known` and leaves the rest to the job until its fence is ready.
    struct Work {
        std::vector<Process> known; // the editor, its view and the asset server
        // What the asset server's status says of each process it runs, by pid: the asset (or files) and the program.
        std::map<int, std::pair<std::string, std::string>> labels;
        std::vector<Process> list; // `known`, then the other endpoints
        procstat::Watch watch;     // kept from one sample to the next, for the rates and their history
        auto run() -> void;
    };

    std::vector<Process> list;
    procstat::Watch sampler;
    uint64_t runs = 0;
    double runsCpuMs = 0.0;
    uint64_t updates = 0;
    std::chrono::steady_clock::time_point lastUpdate;
    std::shared_ptr<Work> work = std::make_shared<Work>();
    JobFence fence;
    bool sampling = false;
};
