#include "assetcache.h"

#include "assethash.h"
#include "profile.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {

auto stat(const std::string& path, int64_t& size, int64_t& mtimeNs) -> bool {
    std::error_code ec;
    auto fileSize = fs::file_size(path, ec);
    if (ec) {
        return false;
    }
    auto time = fs::last_write_time(path, ec);
    if (ec) {
        return false;
    }
    size = (int64_t) fileSize;
    mtimeNs = (int64_t) std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
    return true;
}

// The file as it is now; nullopt when it can't be read.
auto current(const std::string& path) -> std::optional<AssetCache::File> {
    // One file of a job, hashed: the packer, its output, an input, a sub-asset.
    PROFILE_ZONE_DETAIL("HashFile", Io);
    AssetCache::File file;
    file.path = path;
    if (!stat(path, file.size, file.mtimeNs)) {
        return std::nullopt;
    }
    auto hash = hashFile(path);
    if (!hash) {
        return std::nullopt;
    }
    file.hash = *hash;
    return file;
}

// Whether a recorded file still has the same contents: the stat fast path first, then the hash, read once per `hashes`.
auto unchanged(const AssetCache::File& recorded, AssetCache::FileHashes* hashes) -> bool {
    int64_t size = 0;
    int64_t mtimeNs = 0;
    if (!stat(recorded.path, size, mtimeNs)) {
        return false;
    }
    if (size == recorded.size && mtimeNs == recorded.mtimeNs) {
        return true;
    }
    if (hashes == nullptr) {
        auto hash = hashFile(recorded.path);
        return hash.has_value() && *hash == recorded.hash;
    }
    auto found = hashes->find(recorded.path);
    if (found == hashes->end()) {
        found = hashes->emplace(recorded.path, hashFile(recorded.path)).first;
    }
    return found->second.has_value() && *found->second == recorded.hash;
}

auto writeFields(std::ostream& out, const AssetCache::File& file) -> void {
    out << file.path << '\t' << file.size << '\t' << file.mtimeNs << '\t' << hashText(file.hash) << '\n';
}

auto writeFile(std::ostream& out, const char* tag, const AssetCache::File& file) -> void {
    out << tag << '\t';
    writeFields(out, file);
}

auto readFile(std::istringstream& fields, AssetCache::File& file) -> bool {
    std::string size;
    std::string mtime;
    std::string hash;
    if (!std::getline(fields, file.path, '\t') || !std::getline(fields, size, '\t') || !std::getline(fields, mtime, '\t') ||
        !std::getline(fields, hash, '\t')) {
        return false;
    }
    try {
        file.size = std::stoll(size);
        file.mtimeNs = std::stoll(mtime);
        file.hash = std::stoull(hash, nullptr, 16);
    } catch (...) {
        return false;
    }
    return true;
}

} // namespace

AssetCache::~AssetCache() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    changed.notify_all();
    if (saver.joinable()) {
        saver.join();
    }
    flush();
}

auto AssetCache::load(const fs::path& path) -> void {
    {
        std::lock_guard lock(mutex);
        file = path;
        records.clear();
        subAssetOf.clear();
        changes++;
        std::ifstream in(path);
        std::string line;
        // Version 1 kept a record per sub-asset; its records are dropped, and their assets packed again.
        if (std::getline(in, line) && line == "ngen-assetcache 2") {
            Record* record = nullptr;
            std::string recordId;
            while (std::getline(in, line)) {
                std::istringstream fields(line);
                std::string tag;
                std::getline(fields, tag, '\t');
                if (tag == "asset") {
                    std::string key;
                    std::getline(fields, recordId, '\t');
                    std::getline(fields, key, '\t');
                    record = &records[recordId];
                    *record = Record{};
                    try {
                        record->jobKey = std::stoull(key, nullptr, 16);
                    } catch (...) {
                        records.erase(recordId);
                        record = nullptr;
                    }
                    continue;
                }
                if (record == nullptr) {
                    continue;
                }
                std::string subAssetId;
                // "secondary" is the cache file's tag for a sub-asset, kept so caches written before the word changed still read.
                if (tag == "secondary" && !std::getline(fields, subAssetId, '\t')) {
                    continue;
                }
                File entry;
                if (!readFile(fields, entry)) {
                    continue;
                }
                if (tag == "packer") {
                    record->packer = entry;
                } else if (tag == "input") {
                    record->inputs.push_back(entry);
                } else if (tag == "output") {
                    record->output = entry;
                } else if (tag == "secondary") {
                    record->subAssets.emplace_back(subAssetId, entry);
                    subAssetOf[subAssetId] = recordId;
                }
            }
        }
    }
    if (!saver.joinable()) {
        saver = std::thread([this] { saveLoop(); });
    }
}

auto AssetCache::flush() -> void {
    save();
}

auto AssetCache::size() -> size_t {
    std::lock_guard lock(mutex);
    return records.size() + subAssetOf.size();
}

auto AssetCache::page(std::string_view text, size_t offset, size_t limit) -> Page {
    std::string needle;
    for (char c : text) {
        needle += (char) std::tolower((unsigned char) c);
    }
    auto holds = [&needle](const std::string& id) {
        if (needle.empty()) {
            return true;
        }
        auto found = std::search(id.begin(), id.end(), needle.begin(), needle.end(), [](char a, char b) {
            return std::tolower((unsigned char) a) == b;
        });
        return found != id.end();
    };
    Page result;
    // The ids are copied and sorted outside the lock, so packing waits only for the scan; the page's records are copied after.
    std::vector<std::string> ids;
    {
        std::lock_guard lock(mutex);
        result.total = records.size();
        result.generation = changes;
        for (const auto& [id, record] : records) {
            if (holds(id)) {
                ids.push_back(id);
            }
        }
    }
    result.matched = ids.size();
    if (offset >= ids.size() || limit == 0) {
        return result;
    }
    auto end = ids.begin() + (std::ptrdiff_t) std::min(ids.size(), offset + limit);
    std::partial_sort(ids.begin(), end, ids.end());
    std::lock_guard lock(mutex);
    for (auto it = ids.begin() + (std::ptrdiff_t) offset; it != end; ++it) {
        auto found = records.find(*it);
        if (found != records.end()) {
            result.records.emplace_back(*it, found->second);
        }
    }
    return result;
}

auto AssetCache::lookup(const std::vector<std::string>& ids) -> std::vector<std::pair<std::string, Record>> {
    std::vector<std::pair<std::string, Record>> result;
    std::lock_guard lock(mutex);
    for (const auto& id : ids) {
        auto primary = id;
        if (!records.contains(id)) {
            auto owner = subAssetOf.find(id);
            if (owner == subAssetOf.end()) {
                continue;
            }
            primary = owner->second;
        }
        auto listed = std::ranges::any_of(result, [&primary](const auto& entry) { return entry.first == primary; });
        if (!listed) {
            result.emplace_back(primary, records.at(primary));
        }
    }
    return result;
}

auto AssetCache::summary() -> Summary {
    Summary result;
    std::lock_guard lock(mutex);
    result.records = records.size();
    result.subAssets = subAssetOf.size();
    result.generation = changes;
    for (const auto& [id, record] : records) {
        result.outputBytes += (uint64_t) record.output.size;
        for (const auto& [subAssetId, subAssetFile] : record.subAssets) {
            result.outputBytes += (uint64_t) subAssetFile.size;
        }
        result.byPacker[fs::path(record.packer.path).filename().string()]++;
    }
    return result;
}

auto AssetCache::generation() -> uint64_t {
    std::lock_guard lock(mutex);
    return changes;
}

auto AssetCache::find(const std::string& id) -> std::pair<const Record*, const File*> {
    if (auto it = records.find(id); it != records.end()) {
        return {&it->second, &it->second.output};
    }
    auto owner = subAssetOf.find(id);
    if (owner == subAssetOf.end()) {
        return {nullptr, nullptr};
    }
    const Record& record = records.at(owner->second);
    for (const auto& [subAssetId, subAssetFile] : record.subAssets) {
        if (subAssetId == id) {
            return {&record, &subAssetFile};
        }
    }
    return {nullptr, nullptr};
}

auto AssetCache::upToDate(const std::string& id, uint64_t jobKey, FileHashes* hashes) -> std::optional<uint64_t> {
    File packer;
    File output;
    std::vector<File> inputs;
    {
        std::lock_guard lock(mutex);
        auto [record, outputFile] = find(id);
        if (record == nullptr || record->jobKey != jobKey) {
            return std::nullopt;
        }
        packer = record->packer;
        output = *outputFile;
        inputs = record->inputs;
    }
    if (!unchanged(packer, hashes) || !unchanged(output, hashes)) {
        return std::nullopt;
    }
    for (const auto& input : inputs) {
        if (!unchanged(input, hashes)) {
            return std::nullopt;
        }
    }
    return output.hash;
}

auto AssetCache::record(const std::string& id,
                        uint64_t jobKey,
                        const std::string& packer,
                        const std::vector<std::string>& inputs,
                        const std::string& output,
                        const std::vector<std::pair<std::string, std::string>>& subAssets) -> std::optional<uint64_t> {
    Record record;
    record.jobKey = jobKey;
    auto packerFile = current(packer);
    auto outputFile = current(output);
    if (!packerFile || !outputFile) {
        return std::nullopt;
    }
    record.packer = *packerFile;
    record.output = *outputFile;
    for (const auto& path : inputs) {
        auto input = current(path);
        if (!input) {
            return std::nullopt;
        }
        record.inputs.push_back(*input);
    }
    for (const auto& [subAssetId, subAssetFile] : subAssets) {
        auto subAsset = current(subAssetFile);
        if (!subAsset) {
            return std::nullopt;
        }
        record.subAssets.emplace_back(subAssetId, *subAsset);
    }
    auto hash = record.output.hash;
    {
        std::lock_guard lock(mutex);
        if (auto old = records.find(id); old != records.end()) {
            for (const auto& [subAssetId, subAssetFile] : old->second.subAssets) {
                subAssetOf.erase(subAssetId);
            }
        }
        for (const auto& [subAssetId, subAssetFile] : record.subAssets) {
            subAssetOf[subAssetId] = id;
        }
        records[id] = std::move(record);
        dirty = true;
        changes++;
    }
    changed.notify_all();
    return hash;
}

auto AssetCache::outputPath(const std::string& id) -> std::optional<std::string> {
    std::lock_guard lock(mutex);
    auto [record, outputFile] = find(id);
    if (record == nullptr) {
        return std::nullopt;
    }
    return outputFile->path;
}

auto AssetCache::filesOf(const std::string& id) -> std::vector<std::string> {
    std::lock_guard lock(mutex);
    auto [record, outputFile] = find(id);
    if (record == nullptr) {
        return {};
    }
    std::vector<std::string> files;
    files.reserve(record->inputs.size() + 1);
    files.push_back(record->packer.path);
    for (const auto& input : record->inputs) {
        files.push_back(input.path);
    }
    return files;
}

// Saves once a second at most while records change.
auto AssetCache::saveLoop() -> void {
    profile::registerThread("Cache Saver");
    for (;;) {
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [this] { return dirty || stopping; });
            if (stopping) {
                return;
            }
        }
        save();
        std::unique_lock lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(1), [this] { return stopping; });
        if (stopping) {
            return;
        }
    }
}

auto AssetCache::save() -> void {
    PROFILE_ZONE("CacheSave", Io);
    std::lock_guard saving(saveMutex);
    std::unordered_map<std::string, Record> snapshot;
    fs::path path;
    {
        std::lock_guard lock(mutex);
        if (!dirty || file.empty()) {
            return;
        }
        snapshot = records;
        path = file;
        dirty = false;
    }
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        out << "ngen-assetcache 2\n";
        for (const auto& [id, record] : snapshot) {
            out << "asset\t" << id << '\t' << hashText(record.jobKey) << '\n';
            writeFile(out, "packer", record.packer);
            for (const auto& input : record.inputs) {
                writeFile(out, "input", input);
            }
            writeFile(out, "output", record.output);
            for (const auto& [subAssetId, subAssetFile] : record.subAssets) {
                out << "secondary\t" << subAssetId << '\t';
                writeFields(out, subAssetFile);
            }
        }
        if (!out) {
            std::lock_guard lock(mutex);
            dirty = true;
            return;
        }
    }
    fs::rename(temporary, path, ec);
}

auto parseDepfile(const std::string& path) -> std::vector<std::string> {
    std::ifstream in(path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    auto text = buffer.str();
    std::vector<std::string> deps;
    auto colon = text.find(':');
    if (colon == std::string::npos) {
        return deps;
    }
    std::string current;
    for (size_t i = colon + 1; i < text.size(); i++) {
        char ch = text[i];
        if (ch == '\\' && i + 1 < text.size()) {
            char next = text[i + 1];
            if (next == '\n') {
                i++;
                continue;
            }
            if (next == ' ' || next == '\\' || next == '#') {
                current += next;
                i++;
                continue;
            }
        }
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            if (!current.empty()) {
                deps.push_back(current);
                current.clear();
            }
            continue;
        }
        current += ch;
    }
    if (!current.empty()) {
        deps.push_back(current);
    }
    return deps;
}
