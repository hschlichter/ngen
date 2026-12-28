#pragma once

#include <expected>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

// A program a tool starts (the view the editor's 3D View pane hosts, the asset server the editor needs, the view ngen-test runs its tests
// in): in a session of its own, so a signal to the tool's process group (Ctrl-C in its terminal) doesn't reach it, its output into a file,
// and one fd of the tool's passed at a number. Its end is read from a pidfd when polled, never waited for. A ChildProcess that goes away
// leaves its program running (one that has ended is reaped). See src/process/README.md.
class ChildProcess {
public:
    struct Options {
        std::string binary;
        std::vector<std::string> args;
        std::string logPath;
        int passFd = -1; // an fd of the tool's the child gets as passAs (the editor's shared frames' memfd)
        int passAs = 3;
    };

    ChildProcess() = default;
    ChildProcess(const ChildProcess&) = delete;
    auto operator=(const ChildProcess&) -> ChildProcess& = delete;
    ChildProcess(ChildProcess&& other) noexcept;
    auto operator=(ChildProcess&& other) noexcept -> ChildProcess&;
    ~ChildProcess();

    auto start(const Options& options) -> std::expected<void, std::string>;
    [[nodiscard]] auto running() const -> bool { return pidFd >= 0; }
    [[nodiscard]] auto pid() const -> pid_t { return childPid; }
    // Once it ended: "exit 0", "signal 9 (Killed)"; reaped here. Nothing while it runs.
    auto poll() -> std::optional<std::string>;
    // SIGTERM, then SIGKILL: what a program that doesn't quit when asked is sent.
    auto terminate() -> void;
    auto kill() -> void;

private:
    // Lets go of the program: reaped when it has ended, left running when it hasn't.
    auto release() -> void;

    pid_t childPid = 0;
    int pidFd = -1;
};
