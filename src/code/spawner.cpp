#include "spawner.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>

namespace {

// Requests go down one pipe and answers come up the other, one at a time under the mutex. Request: length (u32), command. Answer: whether
// the command ran (u8), its exit status (i32), length (u64), output.
struct Spawner {
    int requestFd = -1;
    int answerFd = -1;
    std::mutex mutex;
};

auto spawner() -> Spawner& {
    static Spawner instance;
    return instance;
}

auto writeAll(int fd, const void* data, size_t size) -> bool {
    const auto* bytes = static_cast<const char*>(data);
    while (size > 0) {
        auto written = write(fd, bytes, size);
        if (written < 0) {
            return false;
        }
        bytes += written;
        size -= (size_t) written;
    }
    return true;
}

auto readAll(int fd, void* data, size_t size) -> bool {
    auto* bytes = static_cast<char*>(data);
    while (size > 0) {
        auto got = read(fd, bytes, size);
        if (got <= 0) {
            return false;
        }
        bytes += got;
        size -= (size_t) got;
    }
    return true;
}

auto runHere(const std::string& command) -> std::optional<CommandResult> {
    FILE* pipe = popen(command.c_str(), "r");
    if (pipe == nullptr) {
        return std::nullopt;
    }
    CommandResult result;
    std::array<char, 65536> buffer{};
    while (true) {
        auto got = fread(buffer.data(), 1, buffer.size(), pipe);
        if (got == 0) {
            break;
        }
        result.output.append(buffer.data(), got);
    }
    int status = pclose(pipe);
    result.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return result;
}

// The spawner's loop: answer requests until the parent closes its end, then exit.
[[noreturn]] auto serve(int requestFd, int answerFd) -> void {
    while (true) {
        uint32_t length = 0;
        if (!readAll(requestFd, &length, sizeof(length))) {
            _exit(0);
        }
        std::string command(length, '\0');
        if (!readAll(requestFd, command.data(), length)) {
            _exit(0);
        }
        auto result = runHere(command);
        uint8_t ran = result ? 1 : 0;
        int32_t status = result ? result->status : -1;
        uint64_t size = result ? result->output.size() : 0;
        bool sent = writeAll(answerFd, &ran, sizeof(ran)) && writeAll(answerFd, &status, sizeof(status)) && writeAll(answerFd, &size, sizeof(size));
        if (sent && size > 0) {
            sent = writeAll(answerFd, result->output.data(), size);
        }
        if (!sent) {
            _exit(0);
        }
    }
}

} // namespace

auto startSpawner() -> bool {
    int request[2];
    int answer[2];
    if (pipe2(request, O_CLOEXEC) != 0) {
        return false;
    }
    if (pipe2(answer, O_CLOEXEC) != 0) {
        close(request[0]);
        close(request[1]);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(request[0]);
        close(request[1]);
        close(answer[0]);
        close(answer[1]);
        return false;
    }
    if (pid == 0) {
        // The spawner ends with its parent, however the parent ends.
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        close(request[1]);
        close(answer[0]);
        serve(request[0], answer[1]);
    }
    close(request[0]);
    close(answer[1]);
    auto& instance = spawner();
    instance.requestFd = request[1];
    instance.answerFd = answer[0];
    // A spawner that has gone away makes a write fail instead of ending this process.
    signal(SIGPIPE, SIG_IGN);
    return true;
}

auto runCommand(const std::string& command) -> std::optional<CommandResult> {
    auto& instance = spawner();
    if (instance.requestFd < 0) {
        return runHere(command);
    }
    std::lock_guard lock(instance.mutex);
    auto length = (uint32_t) command.size();
    if (!writeAll(instance.requestFd, &length, sizeof(length)) || !writeAll(instance.requestFd, command.data(), command.size())) {
        return std::nullopt;
    }
    uint8_t ran = 0;
    int32_t status = 0;
    uint64_t size = 0;
    if (!readAll(instance.answerFd, &ran, sizeof(ran)) || !readAll(instance.answerFd, &status, sizeof(status)) ||
        !readAll(instance.answerFd, &size, sizeof(size))) {
        return std::nullopt;
    }
    CommandResult result;
    result.status = status;
    result.output.resize(size);
    if (size > 0 && !readAll(instance.answerFd, result.output.data(), size)) {
        return std::nullopt;
    }
    if (ran == 0) {
        return std::nullopt;
    }
    return result;
}

auto shellQuoted(const std::string& text) -> std::string {
    std::string out = "'";
    for (char c : text) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
}

auto runCommandOutput(const std::string& command) -> std::expected<std::string, std::string> {
    static std::atomic<uint64_t> runs = 0;
    std::error_code error;
    auto errors = std::filesystem::temp_directory_path(error) / std::format("ngen-code-{}-{}.stderr", getpid(), runs.fetch_add(1));
    auto result = runCommand(std::format("{} 2>{}", command, shellQuoted(errors.string())));
    std::string errorText;
    {
        std::ifstream file(errors);
        errorText.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    std::filesystem::remove(errors, error);
    if (!result) {
        return std::unexpected(std::format("cannot run: {}", command));
    }
    if (result->status != 0) {
        return std::unexpected(std::format("{} failed: {}", command, errorText.substr(0, 400)));
    }
    return result->output;
}
