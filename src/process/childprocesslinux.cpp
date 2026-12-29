#include "childprocess.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <poll.h>
#include <spawn.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

extern char** environ;

ChildProcess::ChildProcess(ChildProcess&& other) noexcept : childPid(std::exchange(other.childPid, 0)), pidFd(std::exchange(other.pidFd, -1)) {
}

auto ChildProcess::operator=(ChildProcess&& other) noexcept -> ChildProcess& {
    if (this != &other) {
        release();
        childPid = std::exchange(other.childPid, 0);
        pidFd = std::exchange(other.pidFd, -1);
    }
    return *this;
}

ChildProcess::~ChildProcess() {
    release();
}

auto ChildProcess::release() -> void {
    if (pidFd < 0) {
        return;
    }
    // A program that already ended is reaped, so it leaves no zombie; one still running runs on.
    siginfo_t info = {};
    waitid(P_PIDFD, (id_t) pidFd, &info, WEXITED | WNOHANG);
    close(pidFd);
    pidFd = -1;
}

auto ChildProcess::start(const Options& options) -> std::expected<void, std::string> {
    std::vector<std::string> argvStrings;
    argvStrings.push_back(options.binary);
    argvStrings.insert(argvStrings.end(), options.args.begin(), options.args.end());
    std::vector<char*> argv;
    for (auto& arg : argvStrings) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, options.logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    // dup2 clears close-on-exec on the copy: the child keeps the fd at passAs, and no other child gets it.
    if (options.passFd >= 0) {
        posix_spawn_file_actions_adddup2(&actions, options.passFd, options.passAs);
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    pid_t pid = 0;
    int result = posix_spawn(&pid, options.binary.c_str(), &actions, &attributes, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (result != 0) {
        return std::unexpected(std::format("posix_spawn {}: {}", options.binary, std::strerror(result)));
    }
    release();
    childPid = pid;
    pidFd = (int) syscall(SYS_pidfd_open, pid, 0);
    if (pidFd < 0) {
        // Without its pidfd the program couldn't be watched or stopped: it is stopped now, and reaped.
        auto error = std::format("pidfd_open {}: {}", pid, std::strerror(errno));
        ::kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        childPid = 0;
        return std::unexpected(error);
    }
    return {};
}

auto ChildProcess::poll() -> std::optional<std::string> {
    if (pidFd < 0) {
        return std::nullopt;
    }
    pollfd waiting = {.fd = pidFd, .events = POLLIN};
    if (::poll(&waiting, 1, 0) <= 0) {
        return std::nullopt;
    }
    siginfo_t info = {};
    if (waitid(P_PIDFD, (id_t) pidFd, &info, WEXITED | WNOHANG) != 0 || info.si_pid == 0) {
        return std::nullopt;
    }
    close(pidFd);
    pidFd = -1;
    if (info.si_code == CLD_EXITED) {
        return std::format("exit {}", info.si_status);
    }
    return std::format("signal {} ({})", info.si_status, strsignal(info.si_status));
}

auto ChildProcess::terminate() -> void {
    if (pidFd >= 0) {
        syscall(SYS_pidfd_send_signal, pidFd, SIGTERM, nullptr, 0);
    }
}

auto ChildProcess::kill() -> void {
    if (pidFd >= 0) {
        syscall(SYS_pidfd_send_signal, pidFd, SIGKILL, nullptr, 0);
    }
}
