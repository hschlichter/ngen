#include "packjobs.h"

#include "profile.h"

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

PackJobs::PackJobs(unsigned workers) {
    for (unsigned i = 0; i < workers; i++) {
        threads.emplace_back([this, i] { work(i); });
    }
}

PackJobs::~PackJobs() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    wake.notify_all();
    for (auto& thread : threads) {
        thread.join();
    }
}

auto PackJobs::submit(std::function<void()> task) -> void {
    {
        std::lock_guard lock(mutex);
        tasks.push_back(std::move(task));
    }
    wake.notify_one();
}

auto PackJobs::running() -> size_t {
    std::lock_guard lock(mutex);
    return active;
}

auto PackJobs::queued() -> size_t {
    std::lock_guard lock(mutex);
    return tasks.size();
}

auto PackJobs::work(unsigned index) -> void {
    auto name = "Pack " + std::to_string(index);
    profile::registerThread(name.c_str());
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock lock(mutex);
            bool woken = false;
            while (!woken) {
                PROFILE_ZONE_DETAIL("Idle", Wait);
                woken = wake.wait_for(lock, profile::idleSlice, [this] { return stopping || !tasks.empty(); });
            }
            if (stopping && tasks.empty()) {
                return;
            }
            task = std::move(tasks.front());
            tasks.pop_front();
            active++;
        }
        task();
        std::lock_guard lock(mutex);
        active--;
    }
}

auto runProcess(const std::vector<std::string>& argv, const std::function<void(int pid)>& started) -> ProcessResult {
    ProcessResult result;
    std::array<int, 2> pipeFds = {-1, -1};
    if (pipe2(pipeFds.data(), O_CLOEXEC) != 0) {
        result.output = "cannot create a pipe";
        return result;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipeFds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipeFds[1], STDERR_FILENO);
    std::vector<char*> args;
    for (const auto& arg : argv) {
        args.push_back(const_cast<char*>(arg.c_str()));
    }
    args.push_back(nullptr);
    pid_t pid = 0;
    int spawned = posix_spawn(&pid, args[0], &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipeFds[1]);
    if (spawned != 0) {
        close(pipeFds[0]);
        result.output = "cannot run " + argv[0];
        return result;
    }
    result.started = true;
    if (started) {
        started((int) pid);
    }
    std::array<char, 4096> buffer = {};
    while (true) {
        auto count = read(pipeFds[0], buffer.data(), buffer.size());
        if (count > 0) {
            result.output.append(buffer.data(), (size_t) count);
            continue;
        }
        if (count < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
    close(pipeFds[0]);
    int status = 0;
    struct rusage usage{};
    while (wait4(pid, &status, 0, &usage) < 0 && errno == EINTR) {
    }
    result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    auto ms = [](const timeval& time) {
        return (double) time.tv_sec * 1000.0 + (double) time.tv_usec / 1000.0;
    };
    result.cpuMs = ms(usage.ru_utime) + ms(usage.ru_stime);
    // ru_maxrss is in kilobytes on Linux.
    result.maxRssBytes = (uint64_t) usage.ru_maxrss * 1024ull;
    return result;
}

auto splitLines(const std::string& text) -> std::vector<std::string> {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        if (end > start) {
            lines.push_back(text.substr(start, end - start));
        }
        start = end + 1;
    }
    return lines;
}
