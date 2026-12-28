#pragma once

#include "filewatcher.h"
#include "packjobs.h"
#include "packrule.h"
#include "rpcprotocol.h"
#include "usdfacts.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

// The asset scanner: lists every file under the roots pack.cpp names into the asset catalog, with its type from the pack rules, keeps it
// current through a FileWatcher of its own, and has ngen-scanner-usd read each USD layer's facts. It packs nothing and writes nothing to
// the pack cache. See src/asset/README.md, "The asset catalog".
//
// Its thread walks the roots at start, then runs ngen-scanner-usd on the USD files waiting for facts, a run at a time; the watcher's
// thread applies what changed. The catalog's readers (the methods and the record) run on the server's calls thread.
class AssetScanner {
public:
    struct Options {
        std::filesystem::path program; // ngen-scanner-usd
        ScanRoots roots;
        bool pollOnly = false;
        // A file's type by its extension: the name of the pack rule that packs it, or "none".
        std::function<std::string(const std::string& extension)> typeOf;
        // Runs ngen-scanner-usd on files (`asset` names them), as the server runs its programs; `started` gets its pid.
        std::function<ProcessResult(const std::vector<std::string>& argv, const std::string& asset, const std::function<void(int pid)>& started)> run;
    };
    // The catalog changed: asset.catalog.changed's params. Called on the scanner's or the watcher's thread, with no lock held.
    using Published = std::function<void(const rpc::Json& params)>;

    struct Entry {
        std::string type; // a pack rule's name, or "none"
        uint64_t size = 0;
        int64_t modifiedNs = 0;
        std::optional<UsdFacts> usd; // a USD file's, once read
        std::string error;           // why a USD file couldn't be read
    };

    // USD files given to one run of ngen-scanner-usd.
    static constexpr size_t usdFilesPerRun = 256;

    AssetScanner() = default;
    AssetScanner(const AssetScanner&) = delete;
    auto operator=(const AssetScanner&) -> AssetScanner& = delete;
    ~AssetScanner();

    auto start(Options options, Published published) -> void;
    // Stops the scanner's thread, ending a run of ngen-scanner-usd in progress, then the watcher.
    auto stop() -> void;

    // asset.catalog {offset?, limit?, under?, match?, type?}: a page of entries, sorted by path.
    auto page(const rpc::Json& params) -> std::expected<rpc::Json, std::string>;
    // asset.catalog.dir {path}: a directory's subdirectories, with the files under each, and its files; "" for the roots.
    auto directory(const rpc::Json& params) -> std::expected<rpc::Json, std::string>;
    // asset.catalog.entry {path}: one entry, with its USD facts. A USD file still waiting for them is read next.
    auto entry(const rpc::Json& params) -> std::expected<rpc::Json, std::string>;
    // The catalog record.
    auto record() -> rpc::Json;
    // The USD files whose facts aren't read yet, the run in progress's included.
    auto usdLeft() const -> size_t;

private:
    struct Change {
        std::vector<std::string> added;
        std::vector<std::string> removed;
        std::vector<std::string> changed;
        std::vector<std::string> read; // USD files whose facts, or error, were read

        auto empty() const -> bool { return added.empty() && removed.empty() && changed.empty() && read.empty(); }
    };
    using Catalog = std::map<std::string, Entry>;

    auto run() -> void;
    // Lists every file under a directory into `catalog` and has the watcher watch each directory, links to directories followed, each
    // directory once (`visited`, by device and inode). Returns false when stopped.
    auto walk(const std::string& directoryPath, Catalog& catalog, std::set<std::pair<uint64_t, uint64_t>>& visited) -> bool;
    // A file the catalog lists: under a root, not excluded, no part of its path hidden (a name starting with '.').
    auto listed(const std::string& path) const -> bool;
    // From the watcher: files changed, directories created or removed. Applied, then published.
    auto onChanged(std::vector<std::filesystem::path> paths) -> void;
    // What the disk holds at a path the watcher reported: a file's stamp, or every file under a directory (none when it's gone).
    struct Found {
        std::string path;
        std::optional<FileWatcher::Stamp> file;
        Catalog under;
    };
    // Without the lock: reads a path from the disk, walking a directory.
    auto look(const std::string& path) -> Found;
    // With the lock held: brings one path's entries in line with what `look` found.
    auto reconcile(const Found& found, Change& change) -> void;
    // With the lock held: adds or updates a file's entry from what `stat` says.
    auto upsert(const std::string& path, uint64_t size, int64_t modifiedNs, Change& change) -> void;
    // With the lock held: removes an entry.
    auto remove(const std::string& path, Change& change) -> void;
    // Runs ngen-scanner-usd on a batch of USD files and keeps what it read; the files of a run that crashed are read again a file at a
    // time. Returns the files whose facts or error were kept, and how many failed.
    auto readBatch(const std::vector<std::string>& paths) -> std::pair<std::vector<std::string>, size_t>;
    auto publish(const Change& change, bool walkDone, uint64_t publishGeneration) -> void;
    static auto entryJson(const std::string& path, const Entry& entry, bool withFacts) -> rpc::Json;

    Options options;
    Published published;
    std::vector<std::string> roots;   // the roots accepted, normal, without a trailing slash
    std::vector<std::string> refused; // the roots refused, and why
    FileWatcher watcher;
    std::thread thread;

    std::atomic<bool> stopping{false}; // set with the lock held, read by the walk without it

    mutable std::mutex mutex; // guards everything below
    std::condition_variable wake;
    bool walked = false; // the walk at start finished: until then the watcher's reports wait in `early`
    std::vector<std::filesystem::path> early;
    Catalog catalog;
    std::set<std::string> usdWaiting; // USD files without facts or an error, read in path order
    std::set<std::string> usdAsked;   // those of them asset.catalog.entry asked for: read first
    size_t reading = 0;               // the files of the run in progress
    uint64_t generation = 0;
    double walkMs = 0.0;
    uint64_t usdRuns = 0;
    double usdRunMs = 0.0;
    double usdCpuMs = 0.0;
    uint64_t usdRead = 0; // files read since start, failed or not
    uint64_t added = 0;   // changes applied since the walk at start
    uint64_t removed = 0;
    uint64_t changed = 0;
    std::atomic<int> runningPid{0};
    std::string programError; // why ngen-scanner-usd couldn't be started: no USD file is read after it
};
