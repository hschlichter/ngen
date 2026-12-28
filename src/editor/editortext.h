#pragma once

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <format>
#include <span>
#include <string>

// Text the editor's panes show and edit, shared by them.

// Copies a string into a text field's buffer, cut to fit, ended with '\0'.
inline auto copyText(const std::string& from, std::span<char> to) -> void {
    auto length = std::min(from.size(), to.size() - 1);
    from.copy(to.data(), length);
    to[length] = '\0';
}

// A wall-clock time, in nanoseconds since the Unix epoch, as a local time of day: 14:03:07.250.
inline auto clockText(uint64_t unixNs) -> std::string {
    auto seconds = (std::time_t) (unixNs / 1000000000ull);
    std::tm local{};
    localtime_r(&seconds, &local);
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec, (int) ((unixNs / 1000000ull) % 1000));
}

// The same with its local date: 2026-12-28 14:03:07.250.
inline auto dateText(uint64_t unixNs) -> std::string {
    auto seconds = (std::time_t) (unixNs / 1000000000ull);
    std::tm local{};
    localtime_r(&seconds, &local);
    return std::format("{:04}-{:02}-{:02} {}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, clockText(unixNs));
}

// A size in bytes as the editor's panes show it, short: 512 B, 37 KB, 120 MB, 1.25 GB.
inline auto shortBytes(uint64_t bytes) -> std::string {
    if (bytes >= 1024ull * 1024 * 1024) {
        return std::format("{:.2f} GB", (double) bytes / (1024.0 * 1024.0 * 1024.0));
    }
    if (bytes >= 1024ull * 1024) {
        return std::format("{:.0f} MB", (double) bytes / (1024.0 * 1024.0));
    }
    if (bytes < 1024) {
        return std::format("{} B", bytes);
    }
    return std::format("{:.0f} KB", (double) bytes / 1024.0);
}
