#pragma once

#include "clangindex.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// libclang's result for each unit, kept on disk so an index only parses the units whose inputs changed. One file per unit,
// `<folder>/<source hash>.unit`, binary. An entry is used only when its key and every dependency match:
//
// - the key: the cache format, libclang's version, the compiler's path, the unit's source and every compile argument;
// - the dependencies: every file under the project root the unit read (its source, project headers, external/ headers), each with the
//   hash of its contents. A file that changed or went away makes the entry stale.
//
// Files outside the project root (the system's and the compiler's headers) are not checked: libclang's version stands for them. Units
// that did not parse cleanly are not stored, so a failure is never served from the cache. See src/code/README.md, "The index cache".
//
// The key leaves out the project root: the arguments and the dependencies are project-relative, so an entry holds in any tree whose files
// match. Another tree (a base commit's worktree) keeps its own folder and reads this one's as a seed, read-only: a unit whose files are the
// same there comes from the seed.
class IndexCache {
public:
    // `folder` holds one variant's entries; it is made on the first store. `seed` (empty: none) is another folder of entries, read when
    // `folder` has none that holds, never written. `compiler` is the absolute path libclang's driver is given.
    IndexCache(std::filesystem::path folder, std::filesystem::path seed, std::string projectRoot, std::string compiler, std::string libclang);

    // The stored result for a unit, when its key and every dependency match; its `ms` is the time the load took. Any thread.
    auto load(const std::string& source, const std::vector<std::string>& arguments) -> std::optional<UnitResult>;
    // Stores a unit that parsed without errors; written to a temporary file and renamed, so a reader never sees half an entry. Any thread.
    auto store(const UnitResult& result, const std::vector<std::string>& arguments) -> void;

    auto folder() const -> const std::filesystem::path& { return entries; }
    // Units served, units with no entry, units whose entry was stale, and the bytes read and written.
    auto hits() const -> uint32_t { return hitCount.load(); }
    // Of the hits, those from the seed.
    auto seedHits() const -> uint32_t { return seedHitCount.load(); }
    auto missing() const -> uint32_t { return missingCount.load(); }
    auto stale() const -> uint32_t { return staleCount.load(); }
    auto bytesRead() const -> uint64_t { return readBytes.load(); }
    auto bytesWritten() const -> uint64_t { return writtenBytes.load(); }

private:
    enum class Outcome : uint8_t {
        Hit,
        Missing,
        Stale,
    };
    auto readEntry(const std::filesystem::path& path, const std::string& source, const std::vector<std::string>& arguments, Outcome& outcome)
        -> std::optional<UnitResult>;
    auto keyOf(const std::string& source, const std::vector<std::string>& arguments) const -> uint64_t;
    auto entryPath(const std::string& source) const -> std::filesystem::path;
    // The hash of a project file's contents, read once per index and shared by every unit; 0 when it cannot be read.
    auto fileHash(const std::string& relative) -> uint64_t;

    std::filesystem::path entries;
    std::filesystem::path seedEntries;
    std::string root;
    std::string compilerPath;
    std::string libclangVersion;
    std::mutex hashMutex;
    std::unordered_map<std::string, uint64_t> hashes;
    std::atomic<uint32_t> hitCount = 0;
    std::atomic<uint32_t> seedHitCount = 0;
    std::atomic<uint32_t> missingCount = 0;
    std::atomic<uint32_t> staleCount = 0;
    std::atomic<uint64_t> readBytes = 0;
    std::atomic<uint64_t> writtenBytes = 0;
};
