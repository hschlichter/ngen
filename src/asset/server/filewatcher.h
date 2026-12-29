#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct stat;

// Reports files that changed in watched directories. A directory is watched, not each file, so a save that replaces a file through a rename
// is seen, and many files in one directory cost one watch. Only the files asked for are reported, but for a directory watched whole
// (watchDirectory), where every file is, and each directory created or removed in it: one removed stops being watched with every directory
// under it, one created is the caller's to list and watch (what was written in it before its watch was added is in no event).
//
// Linux: inotify on each directory; a directory inotify can't watch (out of watches) is polled instead, by the size and modification time of
// its files once a second. Changes are collected for `settle` after the first one and reported together, so an editor's truncate, write and
// rename is one report. Thread-safe; `changed` is called on the watcher's own thread, never with the watcher's lock held.
class FileWatcher {
public:
    using Changed = std::function<void(std::vector<std::filesystem::path> files)>;
    using Warned = std::function<void(const std::string& message)>;

    static constexpr auto settle = std::chrono::milliseconds(100);
    static constexpr auto pollInterval = std::chrono::seconds(1);

    FileWatcher() = default;
    FileWatcher(const FileWatcher&) = delete;
    auto operator=(const FileWatcher&) -> FileWatcher& = delete;
    ~FileWatcher();

    // `pollOnly` polls every directory instead of using inotify.
    auto start(Changed changed, Warned warned, bool pollOnly) -> void;
    auto stop() -> void;

    // Watches the directory of each file. Paths are taken as given (relative to the working directory, or absolute).
    auto watch(std::span<const std::filesystem::path> files) -> void;
    // Stops reporting these files; a directory with no file left is no longer watched.
    auto unwatch(std::span<const std::filesystem::path> files) -> void;
    // Watches one directory whole, its path normal and without a trailing slash: every file that changes in it is reported, and every
    // directory created, removed or replaced in it (one watched stops being watched, with those under it); its subdirectories are the
    // caller's to watch. False when the same directory is watched already through another path (a link). If the events overflow, the
    // directories watched whole that aren't under another stop being watched and are reported, for the caller to list and watch again.
    auto watchDirectory(const std::string& directory) -> bool;

    auto watchedDirectories() const -> size_t;
    auto polledDirectories() const -> size_t;

    // A file's size and modification time, what tells that it changed.
    struct Stamp {
        bool exists = false;
        int64_t size = 0;
        int64_t mtimeNs = 0;

        auto operator==(const Stamp&) const -> bool = default;
    };
    static auto stampOf(const struct stat& info) -> Stamp;

private:
    struct Directory {
        int watch = -1;                               // the inotify watch, -1 when polled
        std::unordered_map<std::string, Stamp> files; // by file name; the stamp is only kept while polled; every file when watched whole and polled
        std::set<std::string> subdirectories;         // watched whole and polled: the subdirectories seen, so a new one is reported once
        bool whole = false;                           // watched whole: every file is reported
    };

    static auto stampOf(const std::filesystem::path& file) -> Stamp;
    auto run() -> void;
    // Reads the inotify events waiting; adds the watched files they name to `pending`.
    auto readEvents() -> void;
    // Stats the files of every polled directory; adds those that changed to `pending`.
    auto pollDirectories() -> void;
    auto addPending(const std::filesystem::path& file) -> void;
    // With the lock held: watches a directory through inotify, or polls it. False when inotify watches it already through another path.
    auto addWatch(const std::string& directoryPath, Directory& directory) -> bool;
    // With the lock held: stops watching a directory watched whole and every one under it.
    auto removeWhole(const std::string& directoryPath) -> void;
    // With the lock held: lists a polled directory watched whole, reporting the files added, changed or removed and the directories added
    // or removed in it.
    auto pollWholeDirectory(const std::string& directoryPath) -> void;

    Changed changed;
    Warned warned;
    bool pollOnly = false;
    int inotifyFd = -1;
    int wakeFd = -1; // an eventfd that stop() writes, so the thread's poll() returns
    std::thread thread;

    mutable std::mutex mutex;
    std::unordered_map<std::string, Directory> directories; // by directory path
    std::unordered_map<int, std::string> directoryOfWatch;
    std::set<std::filesystem::path> pending;
    std::chrono::steady_clock::time_point firstPending;
    std::chrono::steady_clock::time_point lastPoll;
};
