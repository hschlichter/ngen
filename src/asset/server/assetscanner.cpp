#include "assetscanner.h"

#include "assetid.h"
#include "assetlog.h"
#include "globmatch.h"
#include "packjobs.h"
#include "pageparams.h"
#include "profile.h"

#include <algorithm>
#include <csignal>
#include <format>
#include <sys/stat.h>

namespace fs = std::filesystem;

namespace {

// A path as the catalog keys it: normal, forward slashes, no trailing slash.
auto normalPath(const fs::path& path) -> std::string {
    auto normal = path.lexically_normal();
    if (!normal.has_filename() && normal.has_parent_path()) {
        normal = normal.parent_path();
    }
    return normal.generic_string();
}

auto isUnder(const std::string& path, const std::string& directory) -> bool {
    return path == directory || (path.size() > directory.size() && path.starts_with(directory) && path[directory.size()] == '/');
}

auto countWord(size_t count, std::string_view word) -> std::string {
    return std::format("{} {}{}", count, word, count == 1 ? "" : "s");
}

} // namespace

AssetScanner::~AssetScanner() {
    stop();
}

auto AssetScanner::start(Options startOptions, Published publishedCallback) -> void {
    options = std::move(startOptions);
    published = std::move(publishedCallback);
    for (const auto& root : options.roots.roots) {
        // A root is an asset id's folder: relative, below the server's directory.
        auto id = assetIdForPath(fs::path(root));
        std::error_code ec;
        std::string why;
        if (id.empty()) {
            why = "it isn't below the asset server's directory";
        } else if (!fs::is_directory(id, ec)) {
            why = "it isn't a directory";
        }
        if (!why.empty()) {
            refused.push_back(std::format("{}: {}", root, why));
            LOG_WARNING("Asset", "CatalogRootRefused", root).text(std::format("catalog root {} refused: {}", root, why));
            continue;
        }
        roots.push_back(normalPath(id));
    }
    std::string excluded;
    for (const auto& exclude : options.roots.exclude) {
        excluded += (excluded.empty() ? "" : ", ") + exclude;
    }
    std::string rootList;
    for (const auto& root : roots) {
        rootList += (rootList.empty() ? "" : ", ") + root;
    }
    LOG_EVENT("Asset", "CatalogRootsRead", "asset-server")
        .text(roots.empty() ? std::string("catalog: no roots in pack.cpp, nothing is listed") : std::format("catalog roots: {}{}", rootList, excluded.empty() ? "" : std::format(", leaving out {}", excluded)))
        .field("roots", (int64_t) roots.size())
        .field("refused", (int64_t) refused.size());
    if (roots.empty()) {
        std::lock_guard lock(mutex);
        walked = true;
        return;
    }
    // What the watcher reports during the walk waits for it (`early`).
    watcher.start([this](std::vector<fs::path> paths) { onChanged(std::move(paths)); }, [](const std::string& message) { logWarning("catalog watch: {}", message); }, options.pollOnly);
    thread = std::thread([this] { run(); });
}

auto AssetScanner::stop() -> void {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    wake.notify_all();
    auto pid = runningPid.load();
    if (pid > 0) {
        kill(pid, SIGTERM);
    }
    // The scanner's thread first: its walk adds the watcher's watches.
    if (thread.joinable()) {
        thread.join();
    }
    watcher.stop();
}

auto AssetScanner::listed(const std::string& path) const -> bool {
    const std::string* rootOf = nullptr;
    for (const auto& root : roots) {
        if (isUnder(path, root)) {
            rootOf = &root;
            break;
        }
    }
    if (rootOf == nullptr) {
        return false;
    }
    for (const auto& exclude : options.roots.exclude) {
        if (isUnder(path, normalPath(exclude))) {
            return false;
        }
    }
    // No hidden part below the root: an editor's swap file, a .DS_Store, a .git directory.
    for (size_t at = rootOf->size(); at < path.size(); at++) {
        if (path[at] == '/' && at + 1 < path.size() && path[at + 1] == '.') {
            return false;
        }
    }
    return true;
}

auto AssetScanner::walk(const std::string& directoryPath, Catalog& into, std::set<std::pair<uint64_t, uint64_t>>& visited) -> bool {
    struct stat info = {};
    if (stat(directoryPath.c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) {
        return true;
    }
    if (!visited.insert({(uint64_t) info.st_dev, (uint64_t) info.st_ino}).second) {
        return true;
    }
    // Watched before it is listed, so nothing written meanwhile is missed.
    watcher.watchDirectory(directoryPath);
    std::error_code ec;
    // Incremented with the error code: a directory that can't be read further ends its listing, it doesn't throw.
    for (fs::directory_iterator it(directoryPath, ec), end; !ec && it != end; it.increment(ec)) {
        if (stopping) {
            return false;
        }
        auto path = directoryPath + "/" + it->path().filename().string();
        if (!listed(path)) {
            continue;
        }
        // stat follows a link: a link to a directory is walked, a link to nothing is left out.
        struct stat itemInfo = {};
        if (stat(path.c_str(), &itemInfo) != 0) {
            continue;
        }
        if (S_ISDIR(itemInfo.st_mode)) {
            if (!walk(path, into, visited)) {
                return false;
            }
        } else if (S_ISREG(itemInfo.st_mode)) {
            auto stamp = FileWatcher::stampOf(itemInfo);
            into[path] = Entry{.type = options.typeOf(fs::path(path).extension().string()), .size = (uint64_t) stamp.size, .modifiedNs = stamp.mtimeNs, .usd = std::nullopt, .error = {}};
        }
    }
    return true;
}

auto AssetScanner::run() -> void {
    profile::registerThread("Scanner");
    auto started = std::chrono::steady_clock::now();
    Catalog walkedCatalog;
    std::set<std::pair<uint64_t, uint64_t>> visited;
    {
        PROFILE_ZONE("CatalogWalk", Io);
        for (const auto& root : roots) {
            if (!walk(root, walkedCatalog, visited)) {
                return;
            }
        }
    }
    auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    std::vector<fs::path> reported;
    uint64_t walkGeneration = 0;
    size_t files = walkedCatalog.size();
    size_t usdFiles = 0;
    {
        std::lock_guard lock(mutex);
        catalog = std::move(walkedCatalog);
        for (const auto& [path, entry] : catalog) {
            if (entry.type == "usd") {
                usdWaiting.insert(path);
            }
        }
        usdFiles = usdWaiting.size();
        walkMs = ms;
        walked = true;
        walkGeneration = ++generation;
        reported = std::move(early);
        early.clear();
    }
    LOG_EVENT("Asset", "CatalogScanned", "asset-server")
        .text(std::format("catalog: {} under {} ({} USD) listed in {:.0f} ms, {} directories watched", countWord(files, "file"), countWord(roots.size(), "root"), usdFiles, ms, watcher.watchedDirectories() + watcher.polledDirectories()))
        .field("files", (int64_t) files)
        .field("usd", (int64_t) usdFiles)
        .field("directories", (int64_t) (watcher.watchedDirectories() + watcher.polledDirectories()))
        .field("ms", ms);
    publish(Change{}, true, walkGeneration);
    if (!reported.empty()) {
        onChanged(std::move(reported));
    }

    // The USD files waiting for facts, a run at a time. A drain is from the first file waiting to none: logged once.
    size_t drainFiles = 0;
    size_t drainRuns = 0;
    size_t drainFailed = 0;
    auto drainStart = std::chrono::steady_clock::now();
    while (true) {
        std::vector<std::string> batch;
        {
            std::unique_lock lock(mutex);
            bool woken = false;
            while (!woken) {
                PROFILE_ZONE_DETAIL("Idle", Wait);
                woken = wake.wait_for(lock, profile::idleSlice, [this] { return stopping || (!usdWaiting.empty() && programError.empty()); });
            }
            if (stopping) {
                return;
            }
            // What a client asked for first, then in path order.
            for (const auto& path : usdAsked) {
                if (batch.size() < usdFilesPerRun && usdWaiting.erase(path) > 0) {
                    batch.push_back(path);
                }
            }
            usdAsked.clear();
            while (!usdWaiting.empty() && batch.size() < usdFilesPerRun) {
                batch.push_back(*usdWaiting.begin());
                usdWaiting.erase(usdWaiting.begin());
            }
        }
        if (drainFiles == 0) {
            drainStart = std::chrono::steady_clock::now();
        }
        auto [applied, failed] = readBatch(batch);
        drainFiles += batch.size();
        drainFailed += failed;
        drainRuns++;
        uint64_t batchGeneration = 0;
        bool drained = false;
        {
            std::lock_guard lock(mutex);
            if (!applied.empty()) {
                batchGeneration = ++generation;
            }
            drained = usdWaiting.empty();
        }
        if (!applied.empty()) {
            publish(Change{.added = {}, .removed = {}, .changed = {}, .read = applied}, false, batchGeneration);
        }
        if (drained && !stopping) {
            auto drainMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - drainStart).count();
            LOG_EVENT("Asset", "CatalogUsdRead", "asset-server")
                .text(std::format("catalog: {} read in {} of ngen-scanner-usd, {:.0f} ms, {} failed", countWord(drainFiles, "USD file"), countWord(drainRuns, "run"), drainMs, drainFailed))
                .field("files", (int64_t) drainFiles)
                .field("runs", (int64_t) drainRuns)
                .field("failed", (int64_t) drainFailed)
                .field("ms", drainMs);
            drainFiles = 0;
            drainRuns = 0;
            drainFailed = 0;
        }
    }
}

auto AssetScanner::readBatch(const std::vector<std::string>& paths) -> std::pair<std::vector<std::string>, size_t> {
    // Each file's size and time as given to the run: facts read from a file that changed since are dropped, the change having put it back
    // in the queue.
    std::vector<std::pair<uint64_t, int64_t>> stamps;
    {
        std::lock_guard lock(mutex);
        if (stopping) {
            return {};
        }
        for (const auto& path : paths) {
            auto it = catalog.find(path);
            if (it == catalog.end()) {
                stamps.emplace_back(0, -1);
            } else {
                stamps.emplace_back(it->second.size, it->second.modifiedNs);
            }
        }
        reading = paths.size();
    }
    std::vector<std::string> argv = {options.program.string()};
    argv.insert(argv.end(), paths.begin(), paths.end());
    auto asset = paths.size() > 1 ? std::format("{} and {} more USD files", paths.front(), paths.size() - 1) : paths.front();
    auto started = std::chrono::steady_clock::now();
    ProcessResult result;
    {
        PROFILE_ZONE("ScannerRun", Wait);
        result = options.run(argv, asset, [this](int pid) { runningPid = pid; });
    }
    runningPid = 0;
    if (!result.started) {
        // No file is to blame: they wait, and no run is tried again until the server restarts.
        logWarning("catalog: {}: USD files aren't read", result.output);
        std::lock_guard lock(mutex);
        reading = 0;
        programError = result.output;
        for (const auto& path : paths) {
            if (catalog.contains(path)) {
                usdWaiting.insert(path);
            }
        }
        return {};
    }
    auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    std::map<std::string, rpc::Json> lines;
    std::string otherOutput;
    for (const auto& line : splitLines(result.output)) {
        auto json = rpc::Json::parse(line, nullptr, false);
        if (json.is_object() && json.contains("path") && json["path"].is_string()) {
            auto path = json["path"].get<std::string>();
            lines[path] = std::move(json);
        } else {
            otherOutput += (otherOutput.empty() ? "" : "; ") + line;
        }
    }
    std::vector<std::string> applied;
    std::vector<std::string> missed;
    std::vector<std::pair<std::string, std::string>> failures;
    {
        std::lock_guard lock(mutex);
        reading = 0;
        usdRuns++;
        usdRunMs += ms;
        usdCpuMs += result.cpuMs;
        if (stopping) {
            return {};
        }
        for (size_t i = 0; i < paths.size(); i++) {
            const auto& path = paths[i];
            auto entryIt = catalog.find(path);
            if (entryIt == catalog.end() || entryIt->second.size != stamps[i].first || entryIt->second.modifiedNs != stamps[i].second) {
                continue;
            }
            auto& entry = entryIt->second;
            auto lineIt = lines.find(path);
            if (lineIt == lines.end()) {
                if (paths.size() > 1) {
                    missed.push_back(path);
                    continue;
                }
                // Read alone and still no line: the program crashed on this file.
                entry.usd.reset();
                entry.error = std::format("ngen-scanner-usd exited with {} reading it{}", result.exitCode, otherOutput.empty() ? "" : ": " + otherOutput);
            } else if (lineIt->second.contains("usd") && lineIt->second["usd"].is_object()) {
                entry.usd = usdFactsFromJson(lineIt->second["usd"]);
                entry.error.clear();
            } else if (lineIt->second.contains("error") && lineIt->second["error"].is_string()) {
                entry.usd.reset();
                entry.error = lineIt->second["error"].get<std::string>();
            } else {
                entry.usd.reset();
                entry.error = "ngen-scanner-usd gave no facts";
            }
            usdRead++;
            if (!entry.error.empty()) {
                failures.emplace_back(path, entry.error);
            }
            applied.push_back(path);
        }
    }
    for (const auto& [path, error] : failures) {
        LOG_EVENT("Asset", "CatalogUsdFailed", path).text(std::format("catalog: {} can't be read as a USD layer: {}", path, error)).field("error", error);
    }
    size_t failed = failures.size();
    // A run that ended before every file was read: the program prints its files in order, so the first it didn't print is the one it
    // crashed on. That file is read alone, so it fails only itself, and the files after it in a run of their own.
    if (!missed.empty() && !stopping) {
        logWarning("catalog: ngen-scanner-usd exited with {} after {} of {} files; {} is read alone", result.exitCode, paths.size() - missed.size(), paths.size(), missed.front());
        std::vector<std::vector<std::string>> reruns = {{missed.front()}};
        if (missed.size() > 1) {
            reruns.emplace_back(missed.begin() + 1, missed.end());
        }
        for (const auto& rerun : reruns) {
            auto [again, againFailed] = readBatch(rerun);
            applied.insert(applied.end(), again.begin(), again.end());
            failed += againFailed;
        }
    }
    return {applied, failed};
}

auto AssetScanner::upsert(const std::string& path, uint64_t size, int64_t modifiedNs, Change& change) -> void {
    auto it = catalog.find(path);
    if (it == catalog.end()) {
        auto type = options.typeOf(fs::path(path).extension().string());
        catalog.emplace(path, Entry{.type = type, .size = size, .modifiedNs = modifiedNs, .usd = std::nullopt, .error = {}});
        if (type == "usd") {
            usdWaiting.insert(path);
        }
        change.added.push_back(path);
        return;
    }
    auto& entry = it->second;
    if (entry.size == size && entry.modifiedNs == modifiedNs) {
        return;
    }
    entry.size = size;
    entry.modifiedNs = modifiedNs;
    if (entry.type == "usd") {
        entry.usd.reset();
        entry.error.clear();
        usdWaiting.insert(path);
    }
    change.changed.push_back(path);
}

auto AssetScanner::remove(const std::string& path, Change& change) -> void {
    catalog.erase(path);
    usdWaiting.erase(path);
    change.removed.push_back(path);
}

auto AssetScanner::look(const std::string& path) -> Found {
    Found found{.path = path, .file = std::nullopt, .under = {}};
    struct stat info = {};
    bool exists = stat(path.c_str(), &info) == 0;
    if (exists && S_ISREG(info.st_mode)) {
        found.file = FileWatcher::stampOf(info);
    } else if (exists && S_ISDIR(info.st_mode)) {
        std::set<std::pair<uint64_t, uint64_t>> visited;
        walk(path, found.under, visited);
    }
    return found;
}

auto AssetScanner::reconcile(const Found& found, Change& change) -> void {
    if (found.file) {
        upsert(found.path, (uint64_t) found.file->size, found.file->mtimeNs, change);
        return;
    }
    // A directory created, removed or listed again (a root, when events were lost), or a file gone: its entries made to match the disk.
    if (catalog.contains(found.path)) {
        remove(found.path, change);
    }
    auto prefix = found.path + "/";
    std::vector<std::string> gone;
    for (auto it = catalog.lower_bound(prefix); it != catalog.end() && it->first.starts_with(prefix); ++it) {
        if (!found.under.contains(it->first)) {
            gone.push_back(it->first);
        }
    }
    for (const auto& file : gone) {
        remove(file, change);
    }
    for (const auto& [file, entry] : found.under) {
        upsert(file, entry.size, entry.modifiedNs, change);
    }
}

auto AssetScanner::onChanged(std::vector<fs::path> paths) -> void {
    PROFILE_ZONE("CatalogChange", Io);
    Change change;
    uint64_t changeGeneration = 0;
    {
        std::lock_guard lock(mutex);
        if (!walked) {
            early.insert(early.end(), paths.begin(), paths.end());
            return;
        }
    }
    // The disk is read without the lock: a directory created, or a root listed again when events were lost, is a walk the catalog's
    // readers don't wait for.
    std::vector<Found> found;
    for (const auto& path : paths) {
        auto normal = normalPath(path);
        if (listed(normal)) {
            found.push_back(look(normal));
        }
    }
    {
        std::lock_guard lock(mutex);
        for (const auto& item : found) {
            reconcile(item, change);
        }
        if (change.empty()) {
            return;
        }
        added += change.added.size();
        removed += change.removed.size();
        changed += change.changed.size();
        changeGeneration = ++generation;
    }
    std::string text;
    size_t shown = 0;
    for (const auto& [list, verb] : {std::pair{&change.added, "added"}, std::pair{&change.removed, "removed"}, std::pair{&change.changed, "changed"}}) {
        for (const auto& path : *list) {
            if (shown == 3) {
                break;
            }
            text += (text.empty() ? "" : ", ") + path + " " + verb;
            shown++;
        }
    }
    auto total = change.added.size() + change.removed.size() + change.changed.size();
    if (total > shown) {
        text += std::format(" and {} more", total - shown);
    }
    LOG_EVENT("Asset", "CatalogChanged", "asset-server")
        .text(std::format("catalog: {}", text))
        .field("added", (int64_t) change.added.size())
        .field("removed", (int64_t) change.removed.size())
        .field("changed", (int64_t) change.changed.size())
        .field("generation", (int64_t) changeGeneration);
    publish(change, false, changeGeneration);
    wake.notify_one();
}

auto AssetScanner::publish(const Change& change, bool walkDone, uint64_t publishGeneration) -> void {
    if (!published) {
        return;
    }
    // Counts, not paths: a reader asks for what it shows again, and the log names the paths.
    auto params = rpc::Json{
        {"generation", publishGeneration},
        {"added", change.added.size()},
        {"removed", change.removed.size()},
        {"changed", change.changed.size()},
        {"read", change.read.size()},
    };
    if (walkDone) {
        params["walked"] = true;
    }
    published(params);
}

auto AssetScanner::entryJson(const std::string& path, const Entry& entry, bool withFacts) -> rpc::Json {
    auto json = rpc::Json{
        {"path", path},
        {"type", entry.type},
        {"size", entry.size},
        {"modifiedNs", entry.modifiedNs},
    };
    if (entry.type == "usd") {
        json["state"] = entry.usd ? "read" : (entry.error.empty() ? "waiting" : "failed");
        if (entry.usd && withFacts) {
            json["usd"] = usdFactsJson(*entry.usd);
        }
    }
    if (!entry.error.empty()) {
        json["error"] = entry.error;
    }
    return json;
}

auto AssetScanner::page(const rpc::Json& params) -> std::expected<rpc::Json, std::string> {
    if (!params.is_object()) {
        return std::unexpected("asset.catalog takes an object: {offset, limit, under, match, type}, each optional");
    }
    auto range = pageRange(params, "asset.catalog");
    if (!range) {
        return std::unexpected(range.error());
    }
    for (const char* name : {"under", "match", "type"}) {
        if (params.contains(name) && !params[name].is_string()) {
            return std::unexpected(std::format("asset.catalog's \"{}\" is a string", name));
        }
    }
    auto [offset, limit] = *range;
    auto under = params.contains("under") ? normalPath(params["under"].get<std::string>()) : std::string();
    if (under == ".") {
        under.clear();
    }
    auto match = params.value("match", std::string());
    auto type = params.value("type", std::string());
    // A pattern with a slash is matched against the whole path, one without against the file's name.
    bool matchPath = match.find('/') != std::string::npos;
    std::lock_guard lock(mutex);
    auto entries = rpc::Json::array();
    size_t matched = 0;
    auto it = under.empty() ? catalog.begin() : catalog.lower_bound(under + "/");
    for (; it != catalog.end(); ++it) {
        const auto& [path, entry] = *it;
        if (!under.empty() && !path.starts_with(under + "/")) {
            break;
        }
        if (!type.empty() && entry.type != type) {
            continue;
        }
        if (!match.empty()) {
            auto slash = path.rfind('/');
            auto name = slash == std::string::npos ? std::string_view(path) : std::string_view(path).substr(slash + 1);
            if (!globMatch(match, matchPath ? std::string_view(path) : name)) {
                continue;
            }
        }
        if (matched >= offset && entries.size() < limit) {
            entries.push_back(entryJson(path, entry, false));
        }
        matched++;
    }
    return rpc::Json{
        {"generation", generation},
        {"walked", walked},
        {"total", catalog.size()},
        {"matched", matched},
        {"offset", offset},
        {"limit", limit},
        {"entries", entries},
    };
}

auto AssetScanner::directory(const rpc::Json& params) -> std::expected<rpc::Json, std::string> {
    if (!params.is_object() || !params.contains("path") || !params["path"].is_string()) {
        return std::unexpected("asset.catalog.dir needs \"path\", a directory below a root, or \"\" for the roots");
    }
    auto path = params["path"].get<std::string>();
    if (!path.empty()) {
        path = normalPath(path);
    }
    std::lock_guard lock(mutex);
    auto subdirectories = rpc::Json::array();
    auto files = rpc::Json::array();
    if (path.empty() || path == ".") {
        for (const auto& root : roots) {
            size_t count = 0;
            auto prefix = root + "/";
            for (auto it = catalog.lower_bound(prefix); it != catalog.end() && it->first.starts_with(prefix); ++it) {
                count++;
            }
            subdirectories.push_back({{"path", root}, {"name", root}, {"files", count}});
        }
        return rpc::Json{{"generation", generation}, {"walked", walked}, {"path", ""}, {"directories", subdirectories}, {"files", files}};
    }
    bool inRoot = std::ranges::any_of(roots, [&](const std::string& root) { return isUnder(path, root); });
    if (!inRoot) {
        return std::unexpected(std::format("{} isn't below a catalog root", path));
    }
    auto prefix = path + "/";
    std::map<std::string, size_t> counts;
    for (auto it = catalog.lower_bound(prefix); it != catalog.end() && it->first.starts_with(prefix); ++it) {
        auto rest = std::string_view(it->first).substr(prefix.size());
        auto slash = rest.find('/');
        if (slash == std::string_view::npos) {
            files.push_back(entryJson(it->first, it->second, false));
        } else {
            counts[std::string(rest.substr(0, slash))]++;
        }
    }
    for (const auto& [name, count] : counts) {
        subdirectories.push_back({{"path", prefix + name}, {"name", name}, {"files", count}});
    }
    return rpc::Json{{"generation", generation}, {"walked", walked}, {"path", path}, {"directories", subdirectories}, {"files", files}};
}

auto AssetScanner::entry(const rpc::Json& params) -> std::expected<rpc::Json, std::string> {
    if (!params.is_object() || !params.contains("path") || !params["path"].is_string()) {
        return std::unexpected("asset.catalog.entry needs \"path\", a file's asset id");
    }
    auto path = normalPath(params["path"].get<std::string>());
    std::lock_guard lock(mutex);
    auto it = catalog.find(path);
    if (it == catalog.end()) {
        return rpc::Json{{"generation", generation}, {"walked", walked}, {"entry", nullptr}};
    }
    if (usdWaiting.contains(path)) {
        usdAsked.insert(path);
    }
    return rpc::Json{{"generation", generation}, {"walked", walked}, {"entry", entryJson(it->first, it->second, true)}};
}

auto AssetScanner::usdLeft() const -> size_t {
    std::lock_guard lock(mutex);
    return usdWaiting.size() + reading;
}

auto AssetScanner::record() -> rpc::Json {
    std::lock_guard lock(mutex);
    std::map<std::string, size_t> byType;
    size_t usdFiles = 0;
    size_t usdFacts = 0;
    size_t usdFailed = 0;
    for (const auto& [path, entry] : catalog) {
        byType[entry.type]++;
        if (entry.type != "usd") {
            continue;
        }
        usdFiles++;
        if (entry.usd) {
            usdFacts++;
        } else if (!entry.error.empty()) {
            usdFailed++;
        }
    }
    auto types = rpc::Json::object();
    for (const auto& [type, count] : byType) {
        types[type] = count;
    }
    return {
        {"roots", roots},
        {"exclude", options.roots.exclude},
        {"refused", refused},
        {"program", options.program.string()},
        {"walked", walked},
        {"walkMs", walkMs},
        {"generation", generation},
        {"files", catalog.size()},
        {"byType", types},
        {"usd",
         {
             {"files", usdFiles},
             {"read", usdFacts},
             {"failed", usdFailed},
             {"waiting", usdWaiting.size()},
             {"reading", reading},
             {"runs", usdRuns},
             {"programError", programError},
             {"runMs", usdRunMs},
             {"cpuMs", usdCpuMs},
             {"readSinceStart", usdRead},
             {"filesPerRun", usdFilesPerRun},
         }},
        {"watchedDirectories", watcher.watchedDirectories()},
        {"polledDirectories", watcher.polledDirectories()},
        {"changes", {{"added", added}, {"removed", removed}, {"changed", changed}}},
    };
}
