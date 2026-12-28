#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// A fixed number of worker threads running pack tasks in submission order. A task checks the cache, runs the
// packer through runProcess when needed, and reports its result on the worker thread.
class PackJobs {
public:
    explicit PackJobs(unsigned workers);
    PackJobs(const PackJobs&) = delete;
    auto operator=(const PackJobs&) -> PackJobs& = delete;
    ~PackJobs();

    auto submit(std::function<void()> task) -> void;

    auto running() -> size_t;
    auto queued() -> size_t;

private:
    auto work(unsigned index) -> void;

    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::function<void()>> tasks;
    std::vector<std::thread> threads;
    size_t active = 0;
    bool stopping = false;
};

struct ProcessResult {
    // The program ran; false when it couldn't be started (`output` says so).
    bool started = false;
    int exitCode = -1;
    // stdout and stderr together, in the order written.
    std::string output;
    // What it cost, from wait4: user and system CPU time, and its peak resident memory.
    double cpuMs = 0.0;
    uint64_t maxRssBytes = 0;
};

// Runs a program with arguments, no shell, and waits for it. `started`, when given, is called with the child's pid once it runs.
auto runProcess(const std::vector<std::string>& argv, const std::function<void(int pid)>& started = {}) -> ProcessResult;
// A program's output as its lines, empty ones left out.
auto splitLines(const std::string& text) -> std::vector<std::string>;
