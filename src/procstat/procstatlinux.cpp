#include "procstat.h"

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <set>
#include <sstream>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace procstat {

namespace {

// A small file read whole with POSIX calls: /proc and sysfs files are generated on read, and streams cost more than the read itself.
auto readText(const std::string& path) -> std::string {
    std::string text;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return text;
    }
    std::array<char, 4096> buffer = {};
    while (true) {
        auto count = ::read(fd, buffer.data(), buffer.size());
        if (count > 0) {
            text.append(buffer.data(), (size_t) count);
            continue;
        }
        if (count < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
    ::close(fd);
    return text;
}

auto trimmed(std::string_view text) -> std::string_view {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return text;
}

auto number(std::string_view text) -> uint64_t {
    text = trimmed(text);
    uint64_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

// "611832 KiB", "12 kB", "3 MiB": bytes.
auto bytesOf(std::string_view text) -> uint64_t {
    text = trimmed(text);
    auto space = text.find(' ');
    auto value = number(text.substr(0, space));
    if (space == std::string_view::npos) {
        return value;
    }
    auto unit = trimmed(text.substr(space));
    if (unit == "KiB" || unit == "kB") {
        return value * 1024;
    }
    if (unit == "MiB" || unit == "mB") {
        return value * 1024 * 1024;
    }
    if (unit == "GiB") {
        return value * 1024 * 1024 * 1024;
    }
    return value;
}

// Calls `line(key, value)` for each "key: value" line.
template <typename Line>
auto eachField(std::string_view text, Line line) -> void {
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto row = text.substr(start, end - start);
        auto colon = row.find(':');
        if (colon != std::string_view::npos) {
            line(trimmed(row.substr(0, colon)), trimmed(row.substr(colon + 1)));
        }
        start = end + 1;
    }
}

auto ticksPerSecond() -> uint64_t {
    static const uint64_t ticks = (uint64_t) sysconf(_SC_CLK_TCK);
    return ticks;
}

// When the machine booted, in Unix milliseconds: now less /proc/uptime. /proc/stat's btime is in whole seconds, too coarse for a process
// started a moment ago.
auto bootUnixMs() -> int64_t {
    auto uptime = readText("/proc/uptime");
    auto end = uptime.find(' ');
    double seconds = std::strtod(uptime.substr(0, end).c_str(), nullptr);
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return now - (int64_t) (seconds * 1000.0);
}

// A process's DRM clients, each read from the fdinfo of a file it has open in /dev/dri; a client open on several files counts once.
auto readGpu(int pid, Sample& out) -> void {
    auto base = "/proc/" + std::to_string(pid);
    auto fdDirectory = base + "/fd";
    DIR* directory = opendir(fdDirectory.c_str());
    if (directory == nullptr) {
        return;
    }
    std::set<uint64_t> clients;
    std::array<char, 256> target = {};
    constexpr std::string_view dri = "/dev/dri/";
    while (const auto* entry = readdir(directory)) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        auto length = readlinkat(dirfd(directory), entry->d_name, target.data(), target.size());
        if (length <= 0 || !std::string_view(target.data(), (size_t) length).starts_with(dri)) {
            continue;
        }
        auto info = readText(base + "/fdinfo/" + entry->d_name);
        uint64_t client = 0;
        bool hasClient = false;
        uint64_t engineNs = 0;
        uint64_t vram = 0;
        uint64_t gtt = 0;
        std::string device;
        eachField(info, [&](std::string_view key, std::string_view value) {
            if (key == "drm-client-id") {
                client = number(value);
                hasClient = true;
            } else if (key == "drm-engine-gfx" || key == "drm-engine-compute") {
                engineNs += number(value);
            } else if (key == "drm-memory-vram") {
                vram = bytesOf(value);
            } else if (key == "drm-memory-gtt") {
                gtt = bytesOf(value);
            } else if (key == "drm-pdev") {
                device = std::string(value);
            }
        });
        if (!hasClient || !clients.insert(client).second) {
            continue;
        }
        out.gpu = true;
        out.gpuNs += engineNs;
        out.vramBytes += vram;
        out.gttBytes += gtt;
        if (out.gpuDevice.empty()) {
            out.gpuDevice = device;
        }
    }
    closedir(directory);
}

// The sysfs directory of the GPU at a PCI address, or of the first that reports its busy percentage.
auto gpuDirectory(const std::string& device) -> fs::path {
    std::error_code ec;
    if (!device.empty()) {
        auto path = fs::path("/sys/bus/pci/devices") / device;
        if (fs::exists(path / "gpu_busy_percent", ec)) {
            return path;
        }
    }
    for (const auto& entry : fs::directory_iterator("/sys/class/drm", ec)) {
        auto path = entry.path() / "device";
        if (fs::exists(path / "gpu_busy_percent", ec)) {
            return path;
        }
    }
    return fs::path();
}

} // namespace

auto sample(int pid) -> Sample {
    Sample out;
    out.pid = pid;
    if (pid <= 0) {
        return out;
    }
    auto directory = "/proc/" + std::to_string(pid);
    auto stat = readText(directory + "/stat");
    // "<pid> (<comm>) <state> ...": the name can hold spaces and parentheses, so the fields start after the last ')'.
    auto open = stat.find('(');
    auto close = stat.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open) {
        return out;
    }
    out.alive = true;
    // The executable's name: comm is cut to 15 characters (ngen-asset-serv) and is the main thread's name, which a program may change
    // (the profiler leaves the main thread's as it is).
    std::error_code ec;
    out.name = fs::read_symlink(directory + "/exe", ec).filename().string();
    if (ec || out.name.empty()) {
        out.name = stat.substr(open + 1, close - open - 1);
    }
    std::vector<std::string_view> fields;
    std::string_view rest(stat.data() + close + 1, stat.size() - close - 1);
    size_t start = 0;
    while (start < rest.size()) {
        while (start < rest.size() && rest[start] == ' ') {
            start++;
        }
        auto end = rest.find(' ', start);
        if (end == std::string_view::npos) {
            end = rest.size();
        }
        if (end > start) {
            fields.push_back(rest.substr(start, end - start));
        }
        start = end;
    }
    // Fields from the state (the third, in proc(5)'s numbering): utime is the 14th, stime the 15th, starttime the 22nd.
    if (fields.size() > 19) {
        auto ticks = ticksPerSecond();
        out.cpuNs = (number(fields[11]) + number(fields[12])) * 1'000'000'000ull / ticks;
        out.startTicks = number(fields[19]);
        out.startedUnixMs = bootUnixMs() + (int64_t) (out.startTicks * 1000 / ticks);
    }
    eachField(readText(directory + "/status"), [&](std::string_view key, std::string_view value) {
        if (key == "VmRSS") {
            out.residentBytes = bytesOf(value);
        }
    });
    readGpu(pid, out);
    return out;
}

auto children(int pid) -> std::vector<int> {
    std::vector<int> out;
    auto tasks = "/proc/" + std::to_string(pid) + "/task";
    DIR* directory = opendir(tasks.c_str());
    if (directory == nullptr) {
        return out;
    }
    while (const auto* entry = readdir(directory)) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        // "pid pid ...": the children the thread started, space separated.
        std::istringstream list(readText(tasks + "/" + entry->d_name + "/children"));
        int child = 0;
        while (list >> child) {
            out.push_back(child);
        }
    }
    closedir(directory);
    return out;
}

auto machine(const std::string& gpuDevice) -> Machine {
    Machine out;
    out.cores = (uint32_t) sysconf(_SC_NPROCESSORS_ONLN);
    // "cpu  user nice system idle iowait irq softirq steal ...", in ticks.
    std::istringstream stat(readText("/proc/stat"));
    std::string label;
    stat >> label;
    if (label == "cpu") {
        std::array<uint64_t, 8> ticks = {};
        for (auto& value : ticks) {
            stat >> value;
        }
        uint64_t total = 0;
        for (auto value : ticks) {
            total += value;
        }
        auto idle = ticks[3] + ticks[4];
        auto perSecond = ticksPerSecond();
        out.cpuTotalNs = total * 1'000'000'000ull / perSecond;
        out.cpuBusyNs = (total - idle) * 1'000'000'000ull / perSecond;
    }
    eachField(readText("/proc/meminfo"), [&](std::string_view key, std::string_view value) {
        if (key == "MemTotal") {
            out.memoryTotalBytes = bytesOf(value);
        } else if (key == "MemAvailable") {
            out.memoryAvailableBytes = bytesOf(value);
        }
    });
    auto gpu = gpuDirectory(gpuDevice);
    if (!gpu.empty()) {
        out.gpu = true;
        out.gpuBusyPercent = (uint32_t) number(readText((gpu / "gpu_busy_percent").string()));
        out.vramUsedBytes = number(readText((gpu / "mem_info_vram_used").string()));
        out.vramTotalBytes = number(readText((gpu / "mem_info_vram_total").string()));
        out.gttUsedBytes = number(readText((gpu / "mem_info_gtt_used").string()));
        out.gttTotalBytes = number(readText((gpu / "mem_info_gtt_total").string()));
    }
    return out;
}

} // namespace procstat
