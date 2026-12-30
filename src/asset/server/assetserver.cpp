#include "assetserver.h"

#include "assethash.h"
#include "globmatch.h"
#include "packer.h"
#include "pageparams.h"
#include "profile.h"
#include "profilecommands.h"
#include "rpcdiscovery.h"
#include "rpclog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <print>
#include <set>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

// The job key: everything about a rule that changes what its packer writes.
auto jobKey(const PackRule& rule) -> uint64_t {
    auto hash = fnv1a64(rule.name);
    hash = fnv1a64(std::to_string(rule.version), fnv1a64(std::string_view("\0", 1), hash));
    hash = fnv1a64(rule.packer, fnv1a64(std::string_view("\0", 1), hash));
    for (const auto& [key, value] : rule.params) {
        hash = fnv1a64(key + "=" + value, fnv1a64(std::string_view("\0", 1), hash));
    }
    for (const auto& form : rule.forms) {
        hash = fnv1a64("#" + form, fnv1a64(std::string_view("\0", 1), hash));
    }
    return hash;
}

// An asset id is a relative path below the server's directory, with no ".." segment.
auto validId(const std::string& id) -> bool {
    if (id.empty()) {
        return false;
    }
    fs::path path(id);
    if (path.is_absolute()) {
        return false;
    }
    for (const auto& part : path) {
        if (part == "..") {
            return false;
        }
    }
    return true;
}

} // namespace

auto AssetServer::Outgoing::read() -> bool {
    PROFILE_ZONE_DETAIL("ReadPacked", Io);
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() != static_cast<std::streamoff>(size)) {
        return false;
    }
    in.seekg(0);
    if (size <= largeBudget / 2) {
        bytes.resize(size);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
        return in && hashText(fnv1a64(bytes)) == hash;
    }
    // A pack above the client limit uses a temporary file and one chunk of memory.
    spill.reset(std::tmpfile());
    if (!spill) {
        return false;
    }
    bytes.resize(packChunk);
    uint64_t digest = fnv1a64Seed;
    for (size_t pos = 0; pos < size; pos += packChunk) {
        auto count = std::min(packChunk, size - pos);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count));
        if (!in || std::fwrite(bytes.data(), 1, count, spill.get()) != count) {
            return false;
        }
        digest = fnv1a64(std::span(bytes.data(), count), digest);
    }
    return hashText(digest) == hash && std::fseek(spill.get(), 0, SEEK_SET) == 0;
}

auto AssetServer::start(const Options& startOptions) -> std::expected<void, std::string> {
    options = startOptions;
    rules = packRules(options.config);
    for (size_t i = 0; i < rules.size(); i++) {
        for (const auto& extension : rules[i].extensions) {
            auto [it, added] = ruleByExtension.emplace(extension, i);
            if (!added) {
                return std::unexpected(std::format("pack rules '{}' and '{}' both claim {}", rules[it->second].name, rules[i].name, extension));
            }
        }
    }
    // The cache is in the server's working directory, which is also the root asset ids are relative to; one folder per variant,
    // since packed assets differ by configuration.
    cacheDirectory = fs::path(".ngen-assets") / options.platform / options.config;
    cache.load(cacheDirectory / ".ngen-assetcache");
    for (const auto& rule : rules) {
        std::string extensions;
        for (const auto& extension : rule.extensions) {
            extensions += (extensions.empty() ? "" : " ") + extension;
        }
        logLine("rule {}: {} -> {}", rule.name, extensions, rule.packer);
    }
    logLine("cache {}: {} assets recorded", cacheDirectory.string(), cache.size());
    delays = options.delays;
    for (const auto& delay : delays) {
        logWarning("test aid: answers for {} are held {} ms (--delay)", delay.pattern, delay.ms);
    }
    auto workers = std::max(1u, std::thread::hardware_concurrency());
    jobs = std::make_unique<PackJobs>(workers);

    addRecords();
    watcher.start([this](std::vector<fs::path> files) { onFilesChanged(std::move(files)); }, [](const std::string& message) { logWarning("watch: {}", message); }, options.pollOnly);
    logLine("watching the sources of what clients receive, {}", options.pollOnly ? "polled once a second" : "through inotify");
    logStream = std::make_unique<logging::LogStream>(rpc, std::format("asset:{}", getpid()));
    topics = std::make_unique<RpcTopics>(rpc);
    scanner.start(
        AssetScanner::Options{
            .program = options.binDirectory / "ngen-scanner-usd",
            .roots = scanRoots(options.config),
            .pollOnly = options.pollOnly,
            .typeOf =
                [this](const std::string& extension) {
                    auto it = ruleByExtension.find(extension);
                    return it == ruleByExtension.end() ? std::string("none") : rules[it->second].name;
                },
            // ngen-scanner-usd is listed in the status record beside the packers, though it packs nothing.
            .run = [this](const std::vector<std::string>& argv, const std::string& asset, const std::function<void(int pid)>& started) { return runListed(argv, asset, "ngen-scanner-usd", started); },
        },
        [this](const rpc::Json& params) { topics->publish("asset.catalog.changed", params); });
    rpc.setRequestHandler([this](RpcServer::ConnectionId connection, const rpc::Json& message, std::vector<std::byte>) {
        onMessage(connection, message);
    });
    rpc.setConnectionHandler([this](RpcServer::ConnectionId connection, const std::optional<RpcClosed>& closed) {
        bool connected = !closed.has_value();
        if (connected) {
            logLine("client {} connected", connection);
        } else if (closed->reason == RpcClose::Peer || closed->reason == RpcClose::Stopped) {
            logLine("client {} disconnected", connection);
        } else {
            // Closed by the server on its own: a client that stopped reading, a failed write, a frame it couldn't read.
            logDisconnected("Asset", "asset-server", connection, *closed);
        }
        if (!connected) {
            logStream->disconnected(connection);
            topics->disconnected(connection);
            forget(connection);
            std::lock_guard activityLock(activityMutex);
            clientNames.erase(connection);
        }
        std::lock_guard lock(streamMutex);
        if (connected) {
            connections.insert(connection);
        } else {
            connections.erase(connection);
            auto disconnected = [connection](const Outgoing& item) {
                return item.connection == connection;
            };
            std::erase_if(pendingSmall, disconnected);
            std::erase_if(pendingLarge, disconnected);
            std::erase_if(pendingChunks, [&](const Outgoing& item) {
                if (!disconnected(item)) {
                    return false;
                }
                largeBytes -= item.reservation();
                return true;
            });
            if (auto it = streams.find(connection); it != streams.end()) {
                for (const auto& item : it->second.queue) {
                    releaseTransfer(it->second, item);
                }
                streams.erase(it);
            }
            {
                std::lock_guard requestLock(requestMutex);
                std::erase_if(requests, [connection](const auto& entry) { return entry.second.connection == connection; });
            }
            streamWake.notify_one();
        }
    });
    rpc.setDrainHandler([this](RpcServer::ConnectionId connection) { pump(connection); }, packWindow / 2);
    transferThread = std::thread([this] { transferLoop(); });
    callThread = std::thread([this] { callLoop(); });
    auto port = rpc.start(0);
    if (!port) {
        return std::unexpected(port.error());
    }
    boundPort = *port;

    RpcEndpointInfo info;
    info.kind = "asset";
    info.pid = getpid();
    info.port = boundPort;
    info.label = variant();
    info.protocol = rpc::protocolVersion;
    info.startedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto file = writeRpcEndpoint(info);
    if (!file) {
        rpc.stop();
        return std::unexpected(file.error());
    }
    discoveryFile = *file;
    return {};
}

auto AssetServer::stop() -> void {
    // First: the watchers' threads and the scanner's send notices through rpc.
    scanner.stop();
    watcher.stop();
    if (logStream) {
        logStream->finish(std::chrono::seconds(1));
    }
    {
        std::lock_guard lock(streamMutex);
        transfersStopping = true;
    }
    streamWake.notify_one();
    if (transferThread.joinable()) {
        transferThread.join();
    }
    rpc.stop();
    {
        std::lock_guard lock(callMutex);
        callsStopping = true;
    }
    callWake.notify_all();
    if (callThread.joinable()) {
        callThread.join();
    }
    logStream.reset();
    topics.reset();
    jobs.reset();
    cache.flush();
    if (!discoveryFile.empty()) {
        removeRpcEndpoint(discoveryFile);
        discoveryFile.clear();
    }
}

auto AssetServer::onMessage(RpcServer::ConnectionId connection, const rpc::Json& message) -> void {
    if (logStream->handle(connection, message)) {
        return;
    }
    if (topics->handle(connection, message)) {
        return;
    }
    if (rpc::messageKind(message) != rpc::MessageKind::Request) {
        return;
    }
    const auto& id = message["id"];
    auto method = message["method"].get<std::string>();
    auto params = message.contains("params") ? message["params"] : rpc::Json::object();
    RpcResponder responder([this, connection, id, method](const RpcReply& reply) {
        auto answer = reply.ok ? rpc::makeResult(id, *reply.result) : rpc::makeError(id, reply.code, reply.message);
        tell(connection, answer, std::format("the answer to {}", method));
    });
    if (method == "asset.request") {
        onAssetRequest(connection, id, params);
    } else if (method == "asset.hello") {
        // A client names itself: its process and pid, for the records, the steps and the log.
        if (!params.contains("process") || !params["process"].is_string()) {
            responder.fail(rpc::invalidParams, "asset.hello needs \"process\", the client's program name, and \"pid\"");
            return;
        }
        ClientName name{.process = params["process"].get<std::string>(), .pid = params.value("pid", 0)};
        logLine("client {} is {} {}", connection, name.process, name.pid);
        {
            std::lock_guard lock(activityMutex);
            clientNames[connection] = name;
        }
        responder.respond({{"connection", connection}});
    } else if (method == "asset.delay.set") {
        // The test aid at runtime: answers for ids matching `pattern` are held `ms` after packing; 0 ms removes the pattern.
        if (!params.contains("pattern") || !params["pattern"].is_string() || !params.contains("ms") || !params["ms"].is_number_integer()) {
            responder.fail(rpc::invalidParams, "asset.delay.set needs \"pattern\" (a string, '*' matches any run) and \"ms\" (an integer, 0 removes)");
            return;
        }
        auto pattern = params["pattern"].get<std::string>();
        auto ms = std::max(0, params["ms"].get<int>());
        {
            std::lock_guard lock(delayMutex);
            std::erase_if(delays, [&](const Options::Delay& delay) { return delay.pattern == pattern; });
            if (ms > 0) {
                delays.push_back({.pattern = pattern, .ms = ms});
            }
        }
        if (ms > 0) {
            logWarning("test aid: answers for {} are held {} ms (asset.delay.set)", pattern, ms);
        } else {
            logLine("test aid: answers for {} are no longer held", pattern);
        }
        responder.respond(rpc::Json::object());
    } else if (method == "asset.cache" || method == "asset.catalog" || method == "asset.catalog.dir" || method == "asset.catalog.entry" || method == "introspect.plot" || method == "introspect.profile" || method == "introspect.list" || method == "introspect.get") {
        {
            std::lock_guard lock(callMutex);
            calls.push_back([this, method, params, responder] { answerCall(method, params, responder); });
        }
        callWake.notify_one();
    } else {
        logWarning("client {}: unknown method {}", connection, method);
        tell(connection, rpc::makeError(id, rpc::methodNotFound, std::format("no method {}", method)), std::format("the answer to {}", method));
    }
}

auto AssetServer::tell(RpcServer::ConnectionId connection, const rpc::Json& message, std::string_view what, std::span<const std::byte> attachment) -> bool {
    auto sent = rpc.send(connection, message, attachment);
    if (!sent) {
        logNotSent("Asset", "asset-server", connection, what, sent.error());
    }
    return sent.has_value();
}

auto AssetServer::callLoop() -> void {
    profile::registerThread("Calls");
    while (true) {
        std::function<void()> call;
        {
            std::unique_lock lock(callMutex);
            {
                PROFILE_ZONE_DETAIL("Idle", Wait);
                callWake.wait(lock, [this] { return callsStopping || !calls.empty(); });
            }
            if (callsStopping) {
                return;
            }
            call = std::move(calls.front());
            calls.pop_front();
        }
        call();
        callsAnswered++;
    }
}

auto AssetServer::answerCall(const std::string& method, const rpc::Json& params, RpcResponder responder) -> void {
    PROFILE_ZONE_DETAIL("AnswerCall", Io);
    if (method == "asset.cache") {
        auto result = cachePage(params);
        if (!result) {
            responder.fail(rpc::invalidParams, result.error());
            return;
        }
        responder.respond(*result);
    } else if (method == "asset.catalog" || method == "asset.catalog.dir" || method == "asset.catalog.entry") {
        std::expected<rpc::Json, std::string> result;
        if (method == "asset.catalog") {
            result = scanner.page(params);
        } else if (method == "asset.catalog.dir") {
            result = scanner.directory(params);
        } else {
            result = scanner.entry(params);
        }
        if (!result) {
            responder.fail(rpc::invalidParams, result.error());
            return;
        }
        responder.respond(*result);
    } else if (method == "introspect.plot") {
        auto result = profile::plotSamples(params);
        if (!result) {
            responder.fail(rpc::appError, result.error());
            return;
        }
        responder.respond(*result);
    } else if (method == "introspect.profile") {
        // The profiler's history as a Chrome trace, as ngen-view's method of the same name.
        auto result = profile::dumpProfile(params);
        if (!result) {
            responder.fail(rpc::appError, result.error());
            return;
        }
        responder.respond(*result);
    } else {
        serveRecordsCall(records, method, params, responder);
    }
}

auto AssetServer::onAssetRequest(RpcServer::ConnectionId connection, const rpc::Json& id, const rpc::Json& params) -> void {
    PROFILE_ZONE_DETAIL("AssetRequest", Assets);
    if (!params.contains("ids") || !params["ids"].is_array()) {
        logWarning("client {}: asset.request without an \"ids\" array", connection);
        tell(connection, rpc::makeError(id, rpc::invalidParams, "asset.request needs \"ids\", an array of asset ids"), "the answer to asset.request");
        return;
    }
    std::vector<std::string> ids;
    for (const auto& value : params["ids"]) {
        if (!value.is_string()) {
            tell(connection, rpc::makeError(id, rpc::invalidParams, "asset ids are strings"), "the answer to asset.request");
            return;
        }
        ids.push_back(value.get<std::string>());
    }
    rpc::Json held = params.contains("have") && params["have"].is_object() ? params["have"] : rpc::Json::object();
    bool force = params.value("force", false);
    auto request = nextRequest++;
    if (ids.empty()) {
        logLine("client {} request {}: no assets", connection, request);
    } else if (ids.size() == 1) {
        logLine("client {} request {}: {}{}", connection, request, ids.front(), force ? ", forced repack" : "");
    } else {
        logLine("client {} request {}: {} assets{}", connection, request, ids.size(), force ? ", forced repack" : "");
    }
    if (!ids.empty()) {
        std::lock_guard lock(requestMutex);
        requests[request] = RequestLog{.connection = connection, .assets = ids.size(), .remaining = ids.size(), .start = std::chrono::steady_clock::now()};
    }
    tell(connection, rpc::makeResult(id, {{"request", request}}), "the answer to asset.request");
    for (const auto& asset : ids) {
        Subscriber subscriber;
        subscriber.connection = connection;
        subscriber.request = request;
        if (held.contains(asset) && held[asset].is_string()) {
            subscriber.held = held[asset].get<std::string>();
        }
        subscribe(asset, subscriber, force ? request : 0);
    }
}

auto AssetServer::addRecords() -> void {
    profile::registerProfileRecords(records);
    records.add("status", "pid, variant, directory, clients connected, pack tasks running and queued, packer runs and their CPU time, the processes it runs now, packers and the asset scanner's ngen-scanner-usd (pid, asset, packer, ms), the USD files the catalog has still to read (catalogUsdLeft), the calls answered on the calls thread and queued for it, and the RPC server's counts (rpc: messages too large to send, connections closed by why)", [this](RpcResponder responder) {
        responder.respond(status());
    });
    records.add("rules", "the pack rules from pack.cpp: extensions, packer, parameters, version, forms", [this](RpcResponder responder) {
        responder.respond(rulesRecord());
    });
    records.add("cache", "the cache in numbers: its directory, records (one per packed file), sub-assets, the packed files' bytes, the records by packer and its generation; asset.cache gives the entries, by id or a page at a time", [this](RpcResponder responder) {
        responder.respond(cacheRecord());
    });
    records.add("catalog",
                "the asset catalog: the roots and excludes from pack.cpp and those refused, files by type (a pack rule's name or none), USD files read, waiting "
                "and failed, ngen-scanner-usd's runs and their time, the walk at start, the generation, the directories watched and polled, and the files "
                "added, removed and changed since; asset.catalog, asset.catalog.dir and asset.catalog.entry give the entries",
                [this](RpcResponder responder) {
                    responder.respond(scanner.record());
                });
    records.add("requests", "asset requests in flight, and the most recent finished ones", [this](RpcResponder responder) {
        responder.respond(requestsRecord());
    });
    records.add("clients", "each client's active, peak and pending pack bytes, shared limits and RPC queue sizes", [this](RpcResponder responder) {
        responder.respond(clientsRecord());
    });
    records.add("assets",
                "every asset asked for since the server started, newest step first: its state (queued, waiting, checking, packing, up to date, packed, "
                "failed, delayed, streaming, sent, held, changed), its last pack's outcome, packer and size, its client and request, and its last "
                "32 steps; seq is the last step's, as asset.activity numbers them",
                [this](RpcResponder responder) {
                    responder.respond(assetsRecord());
                });
    records.add("packs",
                "pack tasks: running and queued (asset, request, forced, state, packer, waited, ms so far), the last 200 that ran a packer or failed (packer, ms, "
                "packed or failed with the reason), and how many the cache answered",
                [this](RpcResponder responder) {
                    responder.respond(packsRecord());
                });
}

auto AssetServer::taskState(const std::string& id, const std::string& state, const std::string& packer) -> void {
    std::lock_guard lock(packsMutex);
    auto found = activePacks.find(id);
    if (found == activePacks.end()) {
        return;
    }
    auto& task = found->second;
    if (task.state == "queued") {
        auto now = std::chrono::steady_clock::now();
        task.waitedMs = std::chrono::duration<double, std::milli>(now - task.startedAt).count();
        task.startedAt = now;
    }
    task.state = state;
    if (!packer.empty()) {
        task.packer = packer;
    }
}

auto AssetServer::packsRecord() -> rpc::Json {
    auto now = std::chrono::steady_clock::now();
    auto taskJson = [&](const PackTask& task) -> rpc::Json {
        auto json = rpc::Json{
            {"asset", task.id},
            {"request", task.request},
            {"forced", task.forced},
            {"state", task.state},
            {"packer", task.packer},
            {"queuedUnixMs", std::chrono::duration_cast<std::chrono::milliseconds>(task.queuedAt.time_since_epoch()).count()},
            {"waitedMs", task.waitedMs},
        };
        if (task.state == "finished") {
            json["ms"] = task.ms;
            json["ok"] = task.ok;
            json["packed"] = task.packed;
            json["hash"] = hashText(task.hash);
            if (!task.error.empty()) {
                json["error"] = task.error;
            }
        } else if (task.state == "queued") {
            json["waitedMs"] = std::chrono::duration<double, std::milli>(now - task.startedAt).count();
        } else {
            json["ms"] = std::chrono::duration<double, std::milli>(now - task.startedAt).count();
        }
        return json;
    };
    std::lock_guard lock(packsMutex);
    auto running = rpc::Json::array();
    auto queued = rpc::Json::array();
    std::vector<const PackTask*> active;
    for (const auto& [id, task] : activePacks) {
        active.push_back(&task);
    }
    std::sort(active.begin(), active.end(), [](const PackTask* a, const PackTask* b) {
        return a->queuedAt < b->queuedAt;
    });
    for (const auto* task : active) {
        if (task->state == "queued") {
            queued.push_back(taskJson(*task));
        } else {
            running.push_back(taskJson(*task));
        }
    }
    auto finished = rpc::Json::array();
    for (const auto& task : finishedPacks) {
        finished.push_back(taskJson(task));
    }
    return {
        {"running", running},
        {"queued", queued},
        {"finished", finished},
        {"packed", packedTasks},
        {"failed", failedTasks},
        {"upToDate", upToDateTasks},
    };
}

auto AssetServer::delaysJson() -> rpc::Json {
    std::lock_guard lock(delayMutex);
    auto list = rpc::Json::array();
    for (const auto& delay : delays) {
        list.push_back({{"pattern", delay.pattern}, {"ms", delay.ms}});
    }
    return list;
}

auto AssetServer::runListed(const std::vector<std::string>& argv, const std::string& asset, const std::string& program, const std::function<void(int pid)>& started) -> ProcessResult {
    int childPid = 0;
    auto result = runProcess(argv, [&](int pid) {
        childPid = pid;
        {
            std::lock_guard lock(packersMutex);
            runningPackers.push_back({.pid = pid, .asset = asset, .packer = program, .started = std::chrono::steady_clock::now()});
        }
        if (started) {
            started(pid);
        }
    });
    if (childPid != 0) {
        std::lock_guard lock(packersMutex);
        std::erase_if(runningPackers, [&](const RunningPacker& packer) { return packer.pid == childPid; });
    }
    return result;
}

auto AssetServer::status() -> rpc::Json {
    auto packers = rpc::Json::array();
    {
        auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(packersMutex);
        for (const auto& packer : runningPackers) {
            packers.push_back({
                {"pid", packer.pid},
                {"asset", packer.asset},
                {"packer", packer.packer},
                {"ms", std::chrono::duration<double, std::milli>(now - packer.started).count()},
            });
        }
    }
    size_t clients = 0;
    {
        std::lock_guard lock(streamMutex);
        clients = connections.size();
    }
    size_t callsQueued = 0;
    {
        std::lock_guard lock(callMutex);
        callsQueued = calls.size();
    }
    // What the RPC server counted: messages too large to send, and connections closed by why.
    auto counts = rpc.counts();
    auto closed = rpc::Json::object();
    for (size_t i = 0; i < rpcCloseCount; i++) {
        closed[rpcCloseName((RpcClose) i)] = counts.closed[i];
    }
    auto rpcCounts = rpc::Json{{"tooLarge", counts.tooLarge}, {"closed", closed}};
    return {
        {"pid", getpid()},
        {"variant", variant()},
        {"directory", fs::current_path().string()},
        {"clients", clients},
        {"tasksRunning", jobs->running()},
        {"tasksQueued", jobs->queued()},
        {"packerRuns", packerRuns.load()},
        {"packerCpuMs", (double) packerCpuUs.load() / 1000.0},
        {"packers", packers},
        {"catalogUsdLeft", scanner.usdLeft()},
        {"watchedDirectories", watcher.watchedDirectories()},
        {"polledDirectories", watcher.polledDirectories()},
        {"changeNotices", noticesSent.load()},
        {"delays", delaysJson()},
        {"callsAnswered", callsAnswered.load()},
        {"callsQueued", callsQueued},
        {"rpc", rpcCounts},
    };
}

auto AssetServer::clientsRecord() -> rpc::Json {
    auto clients = rpc::Json::array();
    std::unordered_map<RpcServer::ConnectionId, ClientName> names;
    {
        std::lock_guard lock(activityMutex);
        names = clientNames;
    }
    std::unordered_map<RpcServer::ConnectionId, size_t> receivedCount;
    {
        std::lock_guard lock(watchMutex);
        for (const auto& [connection, ids] : receivedBy) {
            receivedCount[connection] = ids.size();
        }
    }
    std::lock_guard lock(streamMutex);
    for (auto connection : connections) {
        auto it = streams.find(connection);
        static const Stream empty;
        const auto& stream = it == streams.end() ? empty : it->second;
        clients.push_back({
            {"connection", connection},
            {"process", names.contains(connection) ? names[connection].process : std::string()},
            {"pid", names.contains(connection) ? names[connection].pid : 0},
            {"queuedBytes", rpc.queuedBytes(connection)},
            {"peakQueuedBytes", stream.peakQueued},
            {"assetsWaiting", stream.pendingCount + stream.queue.size()},
            {"pendingBytes", stream.pendingBytes},
            {"activeBytes", stream.activeBytes()},
            {"peakActiveBytes", stream.peakActiveBytes},
            {"serverActiveBytes", largeBytes + smallBytes},
            {"serverPeakActiveBytes", peakTransferBytes},
            {"largeBudgetBytes", largeBudget},
            {"smallBudgetBytes", smallBudget},
            {"clientLargeBudgetBytes", largeBudget / 2},
            {"clientSmallBudgetBytes", smallBudget / 2},
            {"received", receivedCount[connection]},
        });
    }
    return clients;
}

auto AssetServer::requestsRecord() -> rpc::Json {
    auto now = std::chrono::steady_clock::now();
    auto inFlightRequests = rpc::Json::array();
    std::lock_guard lock(requestMutex);
    for (const auto& [request, entry] : requests) {
        inFlightRequests.push_back({
            {"request", request},
            {"connection", entry.connection},
            {"assets", entry.assets},
            {"remaining", entry.remaining},
            {"sent", entry.sent},
            {"held", entry.held},
            {"failed", entry.failed},
            {"bytes", entry.bytes},
            {"ms", std::chrono::duration<double, std::milli>(now - entry.start).count()},
        });
    }
    std::sort(inFlightRequests.begin(), inFlightRequests.end(), [](const rpc::Json& a, const rpc::Json& b) { return a["request"].get<int64_t>() < b["request"].get<int64_t>(); });
    auto finished = rpc::Json::array();
    for (const auto& entry : finishedRequests) {
        finished.push_back({
            {"request", entry.request},
            {"connection", entry.log.connection},
            {"assets", entry.log.assets},
            {"sent", entry.log.sent},
            {"held", entry.log.held},
            {"failed", entry.log.failed},
            {"bytes", entry.log.bytes},
            {"ms", entry.ms},
        });
    }
    return {{"inFlight", inFlightRequests}, {"finished", finished}};
}

auto AssetServer::cacheEntryJson(const std::string& id, const AssetCache::Record& record, bool withSubAssets) -> rpc::Json {
    auto fileJson = [](const AssetCache::File& file) -> rpc::Json {
        return {{"path", file.path}, {"size", file.size}, {"hash", hashText(file.hash)}};
    };
    auto inputs = rpc::Json::array();
    for (const auto& input : record.inputs) {
        inputs.push_back(fileJson(input));
    }
    auto entry = rpc::Json{
        {"id", id},
        {"hash", hashText(record.output.hash)},
        {"packer", fileJson(record.packer)},
        {"inputs", inputs},
        {"output", fileJson(record.output)},
        {"subAssetCount", record.subAssets.size()},
    };
    if (withSubAssets) {
        auto subAssets = rpc::Json::array();
        for (const auto& [subAssetId, subAssetFile] : record.subAssets) {
            subAssets.push_back({{"id", subAssetId}, {"hash", hashText(subAssetFile.hash)}, {"output", fileJson(subAssetFile)}});
        }
        entry["subAssets"] = subAssets;
    }
    return entry;
}

auto AssetServer::cacheRecord() -> rpc::Json {
    auto summary = cache.summary();
    auto byPacker = rpc::Json::object();
    for (const auto& [packer, count] : summary.byPacker) {
        byPacker[packer] = count;
    }
    return {
        {"directory", cacheDirectory.string()},
        {"records", summary.records},
        {"subAssets", summary.subAssets},
        {"outputBytes", summary.outputBytes},
        {"byPacker", byPacker},
        {"generation", summary.generation},
    };
}

auto AssetServer::cachePage(const rpc::Json& params) -> std::expected<rpc::Json, std::string> {
    if (!params.is_object()) {
        return std::unexpected("asset.cache takes an object: {ids} or {text, offset, limit}, and since");
    }
    auto generation = cache.generation();
    // Nothing changed since the caller's last answer, as `since` names it: the entries it has are still the cache's.
    if (params.contains("since") && params["since"].is_number_unsigned() && params["since"].get<uint64_t>() == generation) {
        return rpc::Json{{"generation", generation}, {"unchanged", true}};
    }
    auto entries = rpc::Json::array();
    if (params.contains("ids")) {
        if (!params["ids"].is_array()) {
            return std::unexpected("asset.cache's \"ids\" is an array of asset ids");
        }
        std::vector<std::string> ids;
        for (const auto& value : params["ids"]) {
            if (!value.is_string()) {
                return std::unexpected("asset ids are strings");
            }
            ids.push_back(value.get<std::string>());
        }
        if (ids.size() > mostPageLimit) {
            return std::unexpected(std::format("asset.cache answers at most {} ids at once", mostPageLimit));
        }
        for (const auto& [id, record] : cache.lookup(ids)) {
            entries.push_back(cacheEntryJson(id, record, true));
        }
        return rpc::Json{{"directory", cacheDirectory.string()}, {"generation", generation}, {"entries", entries}};
    }
    if (params.contains("text") && !params["text"].is_string()) {
        return std::unexpected("asset.cache's \"text\" is a string");
    }
    auto range = pageRange(params, "asset.cache");
    if (!range) {
        return std::unexpected(range.error());
    }
    auto text = params.value("text", std::string());
    auto page = cache.page(text, range->offset, range->limit);
    // Without their sub-assets: a layer of a large world has thousands, and a page lists files.
    for (const auto& [id, record] : page.records) {
        entries.push_back(cacheEntryJson(id, record, false));
    }
    return rpc::Json{
        {"directory", cacheDirectory.string()},
        {"generation", page.generation},
        {"total", page.total},
        {"matched", page.matched},
        {"offset", range->offset},
        {"limit", range->limit},
        {"entries", entries},
    };
}

auto AssetServer::rulesRecord() const -> rpc::Json {
    auto result = rpc::Json::array();
    for (const auto& rule : rules) {
        auto params = rpc::Json::object();
        for (const auto& [key, value] : rule.params) {
            params[key] = value;
        }
        result.push_back({
            {"name", rule.name},
            {"extensions", rule.extensions},
            {"packer", rule.packer},
            {"params", params},
            {"version", rule.version},
            {"forms", rule.forms},
        });
    }
    return result;
}

auto AssetServer::subscribe(const std::string& id, Subscriber subscriber, int64_t forceRequest) -> void {
    {
        std::lock_guard lock(inFlightMutex);
        auto it = inFlight.find(id);
        if (it != inFlight.end()) {
            // Already being packed: the result goes to this request too.
            logLine("  {}  already in progress; request {} waits for it", id, subscriber.request);
            it->second.push_back(subscriber);
            activityStep(id, "waiting", rpc::Json::object(), subscriber.connection, subscriber.request);
            return;
        }
        inFlight[id].push_back(subscriber);
    }
    activityStep(id, "queued", forceRequest != 0 ? rpc::Json{{"forced", true}} : rpc::Json::object(), subscriber.connection, subscriber.request);
    {
        std::lock_guard lock(packsMutex);
        activePacks[id] = PackTask{
            .id = id,
            .request = subscriber.request,
            .forced = forceRequest != 0,
            .queuedAt = std::chrono::system_clock::now(),
            .startedAt = std::chrono::steady_clock::now(),
        };
    }
    jobs->submit([this, id, forceRequest] {
        auto started = std::chrono::steady_clock::now();
        taskState(id, "checking", "");
        activityStep(id, "checking", rpc::Json::object());
        auto outcome = pack(id, forceRequest);
        outcome.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        {
            auto detail = rpc::Json{{"ms", outcome.ms}};
            if (!outcome.packer.empty()) {
                detail["packer"] = outcome.packer;
            }
            if (outcome.ranPacker) {
                detail["cpuMs"] = outcome.cpuMs;
                detail["maxRssBytes"] = outcome.maxRssBytes;
            }
            if (outcome.ok) {
                detail["hash"] = hashText(outcome.hash);
            } else if (!outcome.errors.empty()) {
                detail["error"] = outcome.errors.back();
            }
            activityStep(id, !outcome.ok ? "failed" : (outcome.packed ? "packed" : "up to date"), detail);
        }
        {
            std::lock_guard lock(packsMutex);
            auto found = activePacks.find(id);
            if (found != activePacks.end()) {
                auto task = std::move(found->second);
                activePacks.erase(found);
                task.state = "finished";
                task.ms = outcome.ms;
                task.ok = outcome.ok;
                task.packed = outcome.packed;
                task.hash = outcome.hash;
                if (!outcome.packer.empty()) {
                    task.packer = outcome.packer;
                }
                if (!outcome.errors.empty()) {
                    task.error = outcome.errors.back();
                }
                if (!task.ok) {
                    failedTasks++;
                } else if (task.packed) {
                    packedTasks++;
                } else {
                    upToDateTasks++;
                }
                if (!task.ok || task.packed) {
                    finishedPacks.push_back(std::move(task));
                    while (finishedPacks.size() > finishedPacksKept) {
                        finishedPacks.pop_front();
                    }
                }
            }
        }
        int heldMs = 0;
        {
            std::lock_guard lock(delayMutex);
            for (const auto& delay : delays) {
                if (globMatch(delay.pattern, id)) {
                    heldMs = delay.ms;
                    break;
                }
            }
        }
        if (heldMs > 0) {
            logLine("  {}  answer held {} ms (--delay)", id, heldMs);
            activityStep(id, "delayed", {{"ms", heldMs}});
            std::this_thread::sleep_for(std::chrono::milliseconds(heldMs));
        }
        deliver(id, outcome);
    });
}

auto AssetServer::pack(const std::string& id, int64_t forceRequest) -> Outcome {
    PROFILE_ZONE("Pack", Assets);
    Outcome outcome;
    auto hash = id.find('#');
    auto source = id.substr(0, hash);
    if (!validId(source)) {
        outcome.errors.push_back(std::format("{} is not an asset id: a relative path below the server's directory", id));
        logWarning("  {}  refused: not a relative path below the server's directory", id);
        return outcome;
    }
    auto extension = fs::path(source).extension().string();
    auto ruleIt = ruleByExtension.find(extension);
    if (ruleIt == ruleByExtension.end()) {
        outcome.errors.push_back(std::format("{}: no pack rule for '{}' files", id, extension));
        logWarning("  {}  failed: no pack rule for '{}' files", id, extension);
        return outcome;
    }
    const auto& rule = rules[ruleIt->second];
    if (!rule.forms.empty() && hash != std::string::npos && !std::ranges::contains(rule.forms, id.substr(hash + 1))) {
        outcome.errors.push_back(std::format("{}: unknown form for rule {}", id, rule.name));
        logWarning("  {}  failed: unknown form for rule {}", id, rule.name);
        return outcome;
    }
    const auto& primary = rule.forms.empty() ? source : id;
    outcome.packer = rule.packer;
    // The pack task, named after its rule.
    profile::ScopedZone ruleZone(profile::registerSourceLocation(rule.name.c_str(), profile::Group::Assets));
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) {
        outcome.errors.push_back(std::format("{}: no such file", source));
        logWarning("  {}  failed: no such file", id);
        return outcome;
    }
    auto key = jobKey(rule);

    // Each USD layer still has one job for all its outputs.
    std::shared_ptr<std::mutex> fileLock;
    {
        std::lock_guard lock(fileLocksMutex);
        auto& slot = fileLocks[primary];
        if (!slot) {
            slot = std::make_shared<std::mutex>();
        }
        fileLock = slot;
    }
    std::lock_guard jobLock(*fileLock);

    auto upToDate = [&]() -> bool {
        auto hash = cache.upToDate(id, key);
        if (!hash) {
            return false;
        }
        outcome.ok = true;
        outcome.hash = *hash;
        outcome.path = cache.outputPath(id).value_or((cacheDirectory / id).string());
        return true;
    };
    // A request forces each job once.
    bool forced = false;
    bool packedByThisRequest = false;
    if (forceRequest != 0) {
        std::lock_guard lock(fileLocksMutex);
        auto& last = forcedBy[primary];
        packedByThisRequest = last == forceRequest;
        forced = !packedByThisRequest;
        last = forceRequest;
    }
    if (!forced && upToDate()) {
        outcome.packed = packedByThisRequest;
        logLine("  {}  {} ({})", id, packedByThisRequest ? "packed by this forced request" : "up to date", hashText(outcome.hash));
        return outcome;
    }
    if (forced) {
        logLine("  {}  repack forced", id);
    }
    taskState(id, "packing", rule.packer);
    activityStep(id, "packing", {{"packer", rule.packer}});
    auto ran = runPacker(primary, source, rule, key);
    outcome.ranPacker = ran.ranPacker;
    outcome.cpuMs = ran.cpuMs;
    outcome.maxRssBytes = ran.maxRssBytes;
    if (!ran.ok) {
        outcome.errors = std::move(ran.errors);
        return outcome;
    }
    if (!upToDate()) {
        outcome.errors.push_back(std::format("{}: packing {} wrote no such output", id, primary));
        logWarning("  {}  failed: packing {} wrote no such output", id, primary);
        return outcome;
    }
    outcome.packed = true;
    return outcome;
}

auto AssetServer::runPacker(const std::string& primary, const std::string& source, const PackRule& rule, uint64_t key) -> Outcome {
    Outcome outcome;
    auto packer = (options.binDirectory / rule.packer).string();
    auto output = (cacheDirectory / primary).string();
    auto depfile = output + ".d";
    std::vector<std::string> argv = {
        packer,
        "--rule",
        rule.name,
        "--rule-version",
        std::to_string(rule.version),
        "--asset",
        primary,
        "--source",
        source,
        "--out",
        output,
        "--depfile",
        depfile,
    };
    for (const auto& [name, value] : rule.params) {
        argv.push_back("--param");
        argv.push_back(name + "=" + value);
    }
    // Only rules without forms can own secondary outputs.
    if (rule.forms.empty()) {
        clearSubAssets(output);
    }
    logLine("  {}  packing with {}", primary, rule.packer);
    packerRuns++;
    auto started = std::chrono::steady_clock::now();
    ProcessResult result;
    int childPid = 0;
    {
        // The packer is a child process: this thread waits for it.
        PROFILE_ZONE("PackerRun", Wait);
        result = runListed(argv, primary, rule.packer, [&](int pid) { childPid = pid; });
    }
    packerCpuUs += (uint64_t) (result.cpuMs * 1000.0);
    outcome.ranPacker = childPid != 0;
    outcome.cpuMs = result.cpuMs;
    outcome.maxRssBytes = result.maxRssBytes;
    if (result.exitCode != 0) {
        outcome.errors = splitLines(result.output);
        outcome.errors.push_back(std::format("{} exited with {}", rule.packer, result.exitCode));
        logWarning("  {}  failed after {} ms ({:.0f} ms CPU, {} peak): {} exited with {}", primary, millisSince(started), result.cpuMs, bytesText(result.maxRssBytes), rule.packer, result.exitCode);
        for (const auto& line : splitLines(result.output)) {
            logWarning("  {}    {}", primary, line);
        }
        return outcome;
    }
    // A packer's output on success is its warnings: shown, the job still succeeds.
    for (const auto& line : splitLines(result.output)) {
        logWarning("  {}    {}", primary, line);
    }
    std::vector<std::string> inputs = {source};
    for (const auto& dep : parseDepfile(depfile)) {
        if (std::find(inputs.begin(), inputs.end(), dep) == inputs.end()) {
            inputs.push_back(dep);
        }
    }
    std::vector<std::pair<std::string, std::string>> subAssets;
    if (rule.forms.empty()) {
        subAssets = readSubAssets(output);
    }
    PROFILE_ZONE_DETAIL("CacheRecord", Io);
    auto hash = cache.record(primary, key, packer, inputs, output, subAssets);
    if (!hash) {
        outcome.errors.push_back(std::format("{}: cannot hash the packer's inputs or outputs", primary));
        logWarning("  {}  failed: cannot hash the packer's inputs or outputs", primary);
        return outcome;
    }
    outcome.ok = true;
    outcome.packed = true;
    outcome.hash = *hash;
    outcome.path = output;
    std::error_code ec;
    auto size = fs::file_size(output, ec);
    if (subAssets.empty()) {
        logLine("  {}  packed in {} ms ({:.0f} ms CPU, {} peak), {}, {} inputs ({})", primary, millisSince(started), result.cpuMs, bytesText(result.maxRssBytes), bytesText(ec ? 0 : size), inputs.size(), hashText(*hash));
    } else {
        logLine("  {}  packed in {} ms ({:.0f} ms CPU, {} peak), {} and {} more outputs, {} inputs ({})",
                primary,
                millisSince(started),
                result.cpuMs,
                bytesText(result.maxRssBytes),
                bytesText(ec ? 0 : size),
                subAssets.size(),
                inputs.size(),
                hashText(*hash));
    }
    return outcome;
}

auto AssetServer::deliver(const std::string& id, const Outcome& outcome) -> void {
    PROFILE_ZONE_DETAIL("Deliver", Io);
    std::vector<Subscriber> subscribers;
    {
        std::lock_guard lock(inFlightMutex);
        subscribers = std::move(inFlight[id]);
        inFlight.erase(id);
    }
    auto hash = hashText(outcome.hash);
    std::error_code fileError;
    auto size = outcome.ok ? fs::file_size(outcome.path, fileError) : 0;
    for (const auto& subscriber : subscribers) {
        // Answered, sent, held or failed: a failed repack leaves the client with what it had, and a fix to the source is a change too.
        received(subscriber.connection, id, !outcome.ok);
        if (!outcome.ok) {
            tell(subscriber.connection, rpc::makeNotification("asset.failed", {{"request", subscriber.request}, {"id", id}, {"errors", outcome.errors}, {"ms", outcome.ms}}), std::format("asset.failed for {}", id));
            answered(subscriber.request, Answer::Failed, 0);
            continue;
        }
        if (subscriber.held == hash) {
            tell(subscriber.connection,
                 rpc::makeNotification("asset.ready", {{"request", subscriber.request}, {"id", id}, {"hash", hash}, {"size", fileError ? 0 : size}, {"sent", false}, {"packed", outcome.packed}, {"ms", outcome.ms}}),
                 std::format("asset.ready for {}", id));
            answered(subscriber.request, Answer::Held, 0);
            activityStep(id, "held", {{"bytes", fileError ? 0 : size}, {"hash", hash}}, subscriber.connection, subscriber.request);
            continue;
        }
        if (fileError) {
            retryTransfer(id, subscriber, outcome.ms);
            continue;
        }
        {
            std::lock_guard lock(streamMutex);
            if (!connections.contains(subscriber.connection)) {
                std::lock_guard requestLock(requestMutex);
                requests.erase(subscriber.request);
                continue;
            }
            auto& stream = streams[subscriber.connection];
            stream.pendingBytes += size;
            stream.pendingCount++;
            auto& pending = size <= packChunk ? pendingSmall : pendingLarge;
            pending.push_back(Outgoing{
                .connection = subscriber.connection,
                .path = outcome.path,
                .size = size,
                .retries = subscriber.retries,
                .request = subscriber.request,
                .id = id,
                .hash = hash,
                .packed = outcome.packed,
                .ms = outcome.ms,
                .bytes = {},
            });
            // Under the stream's lock, so the step comes before the pump's sent, on whichever thread it runs.
            activityStep(id, "streaming", {{"bytes", size}, {"hash", hash}}, subscriber.connection, subscriber.request);
        }
        streamWake.notify_one();
    }
}

auto AssetServer::retryTransfer(const std::string& id, Subscriber subscriber, double ms) -> void {
    if (subscriber.retries < maxTransferRetries) {
        subscriber.retries++;
        logLine("  {}  retry {} for request {}", id, subscriber.retries, subscriber.request);
        subscribe(id, subscriber, 0);
        return;
    }
    received(subscriber.connection, id, true);
    auto error = std::format("Cannot read a stable version of {}", id);
    tell(subscriber.connection, rpc::makeNotification("asset.failed", {{"request", subscriber.request}, {"id", id}, {"errors", {error}}, {"ms", ms}}), std::format("asset.failed for {}", id));
    activityStep(id, "failed", {{"error", error}}, subscriber.connection, subscriber.request);
    answered(subscriber.request, Answer::Failed, 0);
}

auto AssetServer::releaseTransfer(Stream& stream, const Outgoing& item) -> void {
    auto& used = item.size <= packChunk ? smallBytes : largeBytes;
    auto& client = item.size <= packChunk ? stream.smallBytes : stream.largeBytes;
    client -= item.reservation();
    used -= item.reservation();
}

auto AssetServer::transferLoop() -> void {
    profile::registerThread("Transfers");
    std::unique_lock lock(streamMutex);
    bool preferSmall = true;
    bool preferChunk = false;
    while (!transfersStopping) {
        // The first eligible request in each queue can pass a client at its limit.
        auto eligible = [&](const Outgoing& item) {
            const auto& stream = streams.at(item.connection);
            if (item.size <= packChunk) {
                return item.size <= smallBudget - smallBytes && item.size <= smallBudget / 2 - stream.smallBytes;
            }
            return item.reservation() <= largeBudget - largeBytes && item.reservation() <= largeBudget / 2 - stream.largeBytes;
        };
        auto small = std::ranges::find_if(pendingSmall, eligible);
        auto large = std::ranges::find_if(pendingLarge, eligible);
        bool canStart = small != pendingSmall.end() || large != pendingLarge.end();
        if (!canStart && pendingChunks.empty()) {
            streamWake.wait(lock);
            continue;
        }
        bool refill = !pendingChunks.empty() && (!canStart || preferChunk);
        preferChunk = !refill;
        Outgoing item;
        if (refill) {
            item = std::move(pendingChunks.front());
            pendingChunks.pop_front();
        } else {
            bool takeSmall = small != pendingSmall.end() && (large == pendingLarge.end() || preferSmall);
            preferSmall = !takeSmall;
            auto& pending = takeSmall ? pendingSmall : pendingLarge;
            auto next = takeSmall ? small : large;
            item = std::move(*next);
            pending.erase(next);
            auto& stream = streams.at(item.connection);
            stream.pendingBytes -= item.size;
            auto& client = takeSmall ? stream.smallBytes : stream.largeBytes;
            client += item.reservation();
            stream.peakActiveBytes = std::max(stream.peakActiveBytes, stream.activeBytes());
            auto& used = takeSmall ? smallBytes : largeBytes;
            used += item.reservation();
            peakTransferBytes = std::max(peakTransferBytes, largeBytes + smallBytes);
        }
        auto connection = item.connection;
        // The reservation includes the file read. A disconnect can remove the stream during the read.
        lock.unlock();
        bool valid = refill || item.read();
        if (valid && item.spill) {
            auto count = std::min(packChunk, item.size - item.offset);
            valid = std::fread(item.bytes.data(), 1, count, item.spill.get()) == count;
            item.chunkReady = valid;
        }
        lock.lock();
        auto it = streams.find(connection);
        if (it == streams.end()) {
            auto& used = item.size <= packChunk ? smallBytes : largeBytes;
            used -= item.reservation();
            continue;
        }
        auto& stream = it->second;
        stream.pendingCount--;
        if (!valid) {
            releaseTransfer(stream, item);
            lock.unlock();
            auto retries = refill ? maxTransferRetries : item.retries;
            retryTransfer(item.id, {.connection = connection, .request = item.request, .retries = retries, .held = std::nullopt}, item.ms);
            lock.lock();
            continue;
        }
        stream.queue.push_back(std::move(item));
        lock.unlock();
        pump(connection);
        lock.lock();
    }
}

auto AssetServer::pump(RpcServer::ConnectionId connection) -> void {
    PROFILE_ZONE_DETAIL("Pump", Io);
    std::lock_guard lock(streamMutex);
    auto it = streams.find(connection);
    if (it == streams.end()) {
        return;
    }
    auto& stream = it->second;
    streamWake.notify_one();
    // A chunk goes out only when it fits in the window, so no more than packWindow bytes are ever queued (plus a
    // few hundred bytes of JSON).
    while (!stream.queue.empty() && rpc.queuedBytes(connection) + packChunk <= packWindow) {
        auto& outgoing = stream.queue.front();
        auto count = std::min(packChunk, outgoing.size - outgoing.offset);
        if (count > 0) {
            // Read temporary files only on the transfer thread, never in the RPC drain callback.
            if (outgoing.spill && !outgoing.chunkReady) {
                pendingChunks.push_back(std::move(outgoing));
                stream.queue.pop_front();
                stream.pendingCount++;
                continue;
            }
            auto* chunk = outgoing.bytes.data() + (outgoing.spill ? 0 : outgoing.offset);
            auto data = rpc::makeNotification("asset.data",
                                              {
                                                  {"request", outgoing.request},
                                                  {"id", outgoing.id},
                                                  {"hash", outgoing.hash},
                                                  {"offset", outgoing.offset},
                                                  {"total", outgoing.size},
                                              });
            // Not sent, the connection is gone or going: its close drops the stream.
            if (!tell(connection, data, std::format("asset.data for {}", outgoing.id), std::span(chunk, count))) {
                return;
            }
            outgoing.chunkReady = false;
            outgoing.offset += count;
            stream.peakQueued = std::max(stream.peakQueued, rpc.queuedBytes(connection));
        }
        if (outgoing.offset == outgoing.size) {
            tell(connection,
                 rpc::makeNotification("asset.ready", {{"request", outgoing.request}, {"id", outgoing.id}, {"hash", outgoing.hash}, {"size", outgoing.size}, {"sent", true}, {"packed", outgoing.packed}, {"ms", outgoing.ms}}),
                 std::format("asset.ready for {}", outgoing.id));
            answered(outgoing.request, Answer::Sent, outgoing.size);
            activityStep(outgoing.id, "sent", {{"bytes", outgoing.size}, {"hash", outgoing.hash}}, connection, outgoing.request);
            releaseTransfer(stream, outgoing);
            stream.queue.pop_front();
            continue;
        }
        // Interleave: the next chunk comes from the next asset in the queue.
        if (stream.queue.size() > 1) {
            auto rest = std::move(stream.queue.front());
            stream.queue.pop_front();
            stream.queue.push_back(std::move(rest));
        }
    }
}

auto AssetServer::jobKeyFor(const std::string& id) const -> std::optional<uint64_t> {
    auto primary = id.substr(0, id.find('#'));
    auto ruleIt = ruleByExtension.find(fs::path(primary).extension().string());
    if (ruleIt == ruleByExtension.end()) {
        return std::nullopt;
    }
    return jobKey(rules[ruleIt->second]);
}

auto AssetServer::received(RpcServer::ConnectionId connection, const std::string& id, bool failed) -> void {
    PROFILE_ZONE_DETAIL("Received", Assets);
    std::vector<std::string> files;
    {
        PROFILE_ZONE_DETAIL("CacheFilesOf", Assets);
        files = cache.filesOf(id);
    }
    std::unique_lock lock(watchMutex, std::defer_lock);
    {
        PROFILE_ZONE_DETAIL("WatchLock", Wait);
        lock.lock();
    }
    {
        PROFILE_ZONE_DETAIL("StreamLock", Wait);
        std::lock_guard streamLock(streamMutex);
        if (!connections.contains(connection)) {
            return;
        }
    }
    if (receivedBy[connection].insert(id).second) {
        holders[id]++;
    }
    if (failed) {
        failedFor[connection].insert(id);
    } else if (auto it = failedFor.find(connection); it != failedFor.end()) {
        it->second.erase(id);
    }
    watchFiles(id, std::move(files));
}

auto AssetServer::forget(RpcServer::ConnectionId connection) -> void {
    std::lock_guard lock(watchMutex);
    auto it = receivedBy.find(connection);
    if (it == receivedBy.end()) {
        return;
    }
    for (const auto& id : it->second) {
        auto holder = holders.find(id);
        if (holder == holders.end() || --holder->second > 0) {
            continue;
        }
        holders.erase(holder);
        watchFiles(id, {});
    }
    receivedBy.erase(it);
    failedFor.erase(connection);
}

auto AssetServer::watchFiles(const std::string& id, std::vector<std::string> files) -> void {
    PROFILE_ZONE_DETAIL("WatchFiles", Assets);
    std::ranges::sort(files);
    auto& current = filesOfAsset[id];
    std::vector<fs::path> added;
    std::vector<fs::path> removed;
    for (const auto& file : current) {
        if (std::ranges::binary_search(files, file)) {
            continue;
        }
        auto& assets = assetsOfFile[file];
        assets.erase(id);
        if (assets.empty()) {
            assetsOfFile.erase(file);
            removed.emplace_back(file);
        }
    }
    for (const auto& file : files) {
        if (std::ranges::binary_search(current, file)) {
            continue;
        }
        auto& assets = assetsOfFile[file];
        if (assets.empty()) {
            added.emplace_back(file);
        }
        assets.insert(id);
    }
    if (files.empty()) {
        filesOfAsset.erase(id);
    } else {
        current = std::move(files);
    }
    watcher.unwatch(removed);
    watcher.watch(added);
}

auto AssetServer::onFilesChanged(std::vector<fs::path> files) -> void {
    PROFILE_ZONE_DETAIL("FilesChanged", Assets);
    auto checkStart = std::chrono::steady_clock::now();
    std::set<std::string> candidates;
    {
        std::lock_guard lock(watchMutex);
        for (const auto& file : files) {
            auto it = assetsOfFile.find(file.string());
            if (it != assetsOfFile.end()) {
                candidates.insert(it->second.begin(), it->second.end());
            }
        }
    }
    // A touch, or a save of the same bytes, leaves the cache up to date: nothing changed, except to a client whose last answer for the id
    // was a failure (an edit that broke the source, undone).
    std::vector<std::string> changed;
    std::vector<std::string> restored;
    // A file is hashed once for the whole notice, however many assets were packed from it.
    AssetCache::FileHashes hashes;
    for (const auto& id : candidates) {
        auto key = jobKeyFor(id);
        if (!key || !cache.upToDate(id, *key, &hashes)) {
            changed.push_back(id);
        } else {
            restored.push_back(id);
        }
    }
    std::string fileList;
    for (const auto& file : files) {
        fileList += (fileList.empty() ? "" : ", ") + file.string();
    }
    std::vector<std::pair<RpcServer::ConnectionId, std::vector<std::string>>> notices;
    size_t told = changed.size();
    {
        std::lock_guard lock(watchMutex);
        std::set<std::string> restoredTold;
        for (const auto& [connection, ids] : receivedBy) {
            std::vector<std::string> held;
            for (const auto& id : changed) {
                if (ids.contains(id)) {
                    held.push_back(id);
                }
            }
            if (auto failedIt = failedFor.find(connection); failedIt != failedFor.end()) {
                for (const auto& id : restored) {
                    if (failedIt->second.contains(id)) {
                        held.push_back(id);
                        restoredTold.insert(id);
                    }
                }
            }
            if (!held.empty()) {
                notices.emplace_back(connection, std::move(held));
            }
        }
        told += restoredTold.size();
    }
    auto checkMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - checkStart).count();
    if (notices.empty()) {
        logLine("changed: {}; content unchanged, nothing to tell ({} asset{} checked, {} file{} hashed, {:.0f} ms)", fileList, candidates.size(), candidates.size() == 1 ? "" : "s", hashes.size(), hashes.size() == 1 ? "" : "s", checkMs);
        return;
    }
    for (const auto& [connection, ids] : notices) {
        if (tell(connection, rpc::makeNotification("asset.changed", {{"ids", ids}}), "asset.changed")) {
            noticesSent++;
        }
    }
    auto changedFiles = rpc::Json::array();
    for (const auto& file : files) {
        changedFiles.push_back(file.string());
    }
    for (const auto& id : changed) {
        activityStep(id, "changed", {{"files", changedFiles}});
    }

    LOG_EVENT("Asset", "AssetChanged", "asset-server")
        .text(std::format("changed: {}; {} asset{} out of date, {} client{} told ({} file{} hashed, {:.0f} ms)", fileList, told, told == 1 ? "" : "s", notices.size(), notices.size() == 1 ? "" : "s", hashes.size(), hashes.size() == 1 ? "" : "s", checkMs))
        .field("files", (int64_t) files.size())
        .field("hashed", (int64_t) hashes.size())
        .field("ms", checkMs)
        .field("assets", (int64_t) told)
        .field("clients", (int64_t) notices.size());
}

auto AssetServer::answered(int64_t request, Answer answer, uint64_t bytes) -> void {
    std::lock_guard lock(requestMutex);
    auto it = requests.find(request);
    if (it == requests.end()) {
        return;
    }
    auto& entry = it->second;
    if (answer == Answer::Sent) {
        entry.sent++;
        entry.bytes += bytes;
    } else if (answer == Answer::Held) {
        entry.held++;
    } else {
        entry.failed++;
    }
    if (--entry.remaining > 0) {
        return;
    }
    logLine("client {} request {}: done in {} ms; {} sent ({}), {} already held, {} failed", entry.connection, request, millisSince(entry.start), entry.sent, bytesText(entry.bytes), entry.held, entry.failed);
    finishedRequests.push_back({
        .request = request,
        .log = entry,
        .ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - entry.start).count(),
    });
    if (finishedRequests.size() > finishedRequestsKept) {
        finishedRequests.pop_front();
    }
    requests.erase(it);
}

auto AssetServer::activityStep(const std::string& id, const std::string& state, rpc::Json detail, RpcServer::ConnectionId connection, int64_t request) -> void {
    std::lock_guard lock(activityMutex);
    auto& asset = activity[id];
    if (connection != 0) {
        asset.connection = connection;
        asset.request = request;
    }
    ActivityStep step;
    step.seq = ++activitySeq;
    step.unixMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    step.state = state;
    step.connection = asset.connection;
    step.request = asset.request;
    step.detail = std::move(detail);
    auto name = clientNames.find(step.connection);
    if (name != clientNames.end()) {
        step.client = name->second.process;
        step.pid = name->second.pid;
    } else if (step.connection != 0) {
        step.client = std::format("client {}", step.connection);
    }
    asset.state = state;
    asset.seq = step.seq;
    if (state == "up to date" || state == "packed" || state == "failed") {
        asset.outcome = state;
    }
    if (step.detail.contains("packer")) {
        asset.packer = step.detail["packer"].get<std::string>();
    }
    if (step.detail.contains("bytes")) {
        asset.bytes = step.detail["bytes"].get<uint64_t>();
    }
    auto params = stepJson(step);
    params["id"] = id;
    asset.steps.push_back(std::move(step));
    while (asset.steps.size() > activityStepsKept) {
        asset.steps.pop_front();
    }
    // The asset whose last step is the oldest goes when there are too many: one that hasn't been asked for in the longest time.
    if (activity.size() > activityAssetsKept) {
        auto oldest = activity.begin();
        for (auto it = activity.begin(); it != activity.end(); ++it) {
            if (it->second.seq < oldest->second.seq) {
                oldest = it;
            }
        }
        activity.erase(oldest);
    }
    // Published under the lock, so subscribers receive the steps in seq order.
    topics->publish("asset.activity", params);
}

auto AssetServer::stepJson(const ActivityStep& step) -> rpc::Json {
    return {
        {"seq", step.seq},
        {"unixMs", step.unixMs},
        {"state", step.state},
        {"connection", step.connection},
        {"request", step.request},
        {"client", step.client},
        {"pid", step.pid},
        {"detail", step.detail},
    };
}

auto AssetServer::assetsRecord() -> rpc::Json {
    std::lock_guard lock(activityMutex);
    std::vector<const std::pair<const std::string, AssetActivity>*> ordered;
    ordered.reserve(activity.size());
    for (const auto& entry : activity) {
        ordered.push_back(&entry);
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
        return a->second.seq > b->second.seq;
    });
    auto assets = rpc::Json::array();
    for (const auto* entry : ordered) {
        const auto& [id, asset] = *entry;
        auto steps = rpc::Json::array();
        for (const auto& step : asset.steps) {
            steps.push_back(stepJson(step));
        }
        assets.push_back({
            {"id", id},
            {"state", asset.state},
            {"outcome", asset.outcome},
            {"packer", asset.packer},
            {"bytes", asset.bytes},
            {"seq", asset.seq},
            {"steps", steps},
        });
    }
    auto clients = rpc::Json::array();
    for (const auto& [connection, name] : clientNames) {
        clients.push_back({{"connection", connection}, {"process", name.process}, {"pid", name.pid}});
    }
    return {{"seq", activitySeq}, {"assets", assets}, {"clients", clients}};
}
