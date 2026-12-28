#include "editorassets.h"

#include "log.h"
#include "rpcdiscovery.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <unistd.h>

namespace {

constexpr auto connectInterval = std::chrono::seconds(1);
// While the asset server the editor started comes up: the view waits for this connection.
constexpr auto startingConnectInterval = std::chrono::milliseconds(50);
// Long: the server takes seconds to answer, and its end is seen at once, so only a server that hangs waits this out.
constexpr auto startTimeout = std::chrono::seconds(60);
constexpr auto statusInterval = std::chrono::milliseconds(500);
constexpr auto cacheInterval = std::chrono::seconds(2);
// A call the server failed waits this long before it is asked again.
constexpr auto retryAfter = std::chrono::seconds(30);

// Why a call's answer is an error, from the response.
auto errorText(const nlohmann::json& response) -> std::string {
    if (response.contains("error") && response["error"].is_object()) {
        return response["error"].value("message", std::string("no reason given"));
    }
    return "no answer";
}

auto stepFrom(const nlohmann::json& json) -> EditorAssets::Step {
    EditorAssets::Step step;
    step.seq = json.value("seq", (int64_t) 0);
    step.unixMs = json.value("unixMs", (int64_t) 0);
    step.state = json.value("state", std::string());
    step.client = json.value("client", std::string());
    step.pid = json.value("pid", 0);
    step.request = json.value("request", (int64_t) 0);
    step.detail = json.value("detail", nlohmann::json::object());
    return step;
}

} // namespace

auto EditorAssets::kindOf(const Asset& asset) -> Kind {
    const auto& state = asset.state;
    if (state == "queued" || state == "waiting" || state == "checking" || state == "packing" || state == "delayed" || state == "streaming") {
        return Kind::Active;
    }
    if (state == "failed" || asset.outcome == "failed") {
        return Kind::Failed;
    }
    if (state == "changed") {
        return Kind::Changed;
    }
    if (asset.outcome == "packed") {
        return Kind::Packed;
    }
    return Kind::Cached;
}

auto EditorAssets::kindName(Kind kind) -> const char* {
    switch (kind) {
        case Kind::Active:
            return "active";
        case Kind::Failed:
            return "failed";
        case Kind::Changed:
            return "changed";
        case Kind::Packed:
            return "packed";
        case Kind::Cached:
            return "cached";
    }
    return "";
}

EditorAssets::EditorAssets() {
    // The server's notifications, for the main thread to take: asset.activity, a step of an asset, and asset.catalog.changed.
    rpc.setRequestHandler([this](RpcServer::ConnectionId, const rpc::Json& message, std::vector<std::byte>) {
        if (!message.contains("params")) {
            return;
        }
        auto method = message.value("method", std::string());
        std::lock_guard lock(mutex);
        if (method == "asset.activity") {
            pendingSteps.push_back(message["params"]);
        } else if (method == "asset.catalog.changed") {
            pendingCatalog.push_back(message["params"]);
            catalogChangeCount++;
        }
    });
    rpc.setConnectionHandler([this](RpcServer::ConnectionId lost, const std::optional<RpcClosed>& closed) {
        // Opened, or closed by the editor's own stop as it ends: nothing was lost.
        if (!closed || closed->reason == RpcClose::Stopped) {
            return;
        }
        std::lock_guard lock(mutex);
        if (connection && *connection == lost) {
            connection.reset();
            state.connected = false;
            // The server closed it, or the editor did: its text says why.
            if (closed->reason == RpcClose::Peer) {
                state.error = std::format("the asset server (pid {}) closed the connection", state.pid);
            } else {
                state.error = std::format("the connection to the asset server (pid {}) was closed: {}", state.pid, closed->text);
            }
            LOG_WARNING("Editor", "AssetServerLost", "editor").text(state.error).field("pid", (int64_t) state.pid).field("reason", rpcCloseName(closed->reason));
        }
    });
    rpc.startWithoutListening();
}

EditorAssets::~EditorAssets() {
    rpc.stop();
}

auto EditorAssets::startServerIfNone(const ServerOptions& options) -> void {
    for (const auto& endpoint : listRpcEndpoints()) {
        if (endpoint.kind == "asset") {
            return;
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(options.log).parent_path(), ec);
    auto started = startedServer.start({.binary = options.binary, .args = {}, .logPath = options.log});
    if (!started) {
        LOG_ERROR("Editor", "AssetServerStartFailed", "editor").text(std::format("no asset server runs in this directory, and the editor cannot start one: {}", started.error()));
        std::lock_guard lock(mutex);
        state.startError = started.error();
        return;
    }
    startedLog = options.log;
    starting = true;
    startDeadline = std::chrono::steady_clock::now() + startTimeout;
    LOG_EVENT("Editor", "AssetServerStarted", "editor")
        .text(std::format("no asset server ran in this directory: started {} (pid {}), its output in {}; it runs on when the editor ends", options.binary, startedServer.pid(), options.log))
        .field("pid", (int64_t) startedServer.pid());
    std::lock_guard lock(mutex);
    state.startedPid = startedServer.pid();
}

auto EditorAssets::connect() -> void {
    std::optional<RpcEndpointInfo> server;
    for (const auto& endpoint : listRpcEndpoints()) {
        if (endpoint.kind == "asset") {
            server = endpoint;
            break;
        }
    }
    if (!server) {
        std::lock_guard lock(mutex);
        state.error = "no asset server runs in this directory (./ngen-cli asset-server)";
        return;
    }
    auto opened = rpc.connect(server->port);
    if (!opened) {
        std::lock_guard lock(mutex);
        state.error = std::format("cannot reach the asset server (pid {}) on port {}: {}", server->pid, server->port, opened.error());
        return;
    }
    {
        std::lock_guard lock(mutex);
        // Another server than the one that failed the calls: it may answer them. The same one, connected again, still holds them off.
        if (server->pid != state.pid) {
            failures.clear();
        }
        connection = *opened;
        state.connected = true;
        state.pid = server->pid;
        state.port = server->port;
        state.error.clear();
        state.status = nullptr;
        state.clients = nullptr;
        pendingSteps.clear();
        pendingCatalog.clear();
        pendingAnswers.clear();
        connectionCount++;
        pendingRecord = nullptr;
        pendingReset = true;
    }
    // In this order on the connection: the server knows the editor by name, sends each step from now on, then its record of the steps
    // before; update() drops those of the steps the record already has.
    rpc.call(*opened, "asset.hello", {{"process", "ngen-editor"}, {"pid", (int64_t) getpid()}}, [](const rpc::Json&, std::vector<std::byte>) {});
    rpc.call(*opened, "rpc.subscribe", {{"topics", {"asset.activity", "asset.catalog.changed"}}}, [](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Editor", "AssetActivityRefused", "editor").text(std::format("the asset server refused asset.activity and asset.catalog.changed: {}", response["error"].value("message", std::string("no reason given"))));
        }
    });
    ask("assets");
    LOG_EVENT("Editor", "AssetServerConnected", "editor")
        .text(std::format("connected to the asset server, pid {}, port {}", server->pid, server->port))
        .field("pid", (int64_t) server->pid)
        .field("port", (int64_t) server->port);
}

auto EditorAssets::failed(const std::string& call, const std::string& message) -> void {
    auto [it, fresh] = failures.try_emplace(call);
    if (fresh) {
        LOG_WARNING("Editor", "AssetServerCallFailed", "editor").text(std::format("the asset server failed {}: {}; asked again in 30 s", call, message)).field("call", call);
    }
    it->second = Failure{.message = message, .at = std::chrono::steady_clock::now()};
}

auto EditorAssets::answered(const std::string& call) -> void {
    if (failures.erase(call) > 0) {
        LOG_EVENT("Editor", "AssetServerCallAnswered", "editor").text(std::format("the asset server answered {} again", call)).field("call", call);
    }
}

auto EditorAssets::holdingOff(const std::string& call, std::chrono::steady_clock::time_point now) const -> bool {
    auto found = failures.find(call);
    return found != failures.end() && now - found->second.at < retryAfter;
}

auto EditorAssets::ask(const std::string& record) -> void {
    RpcServer::ConnectionId to = 0;
    {
        std::lock_guard lock(mutex);
        if (!connection || holdingOff(record, std::chrono::steady_clock::now())) {
            return;
        }
        to = *connection;
    }
    rpc.call(to, "introspect.get", {{"name", record}}, [this, record](const rpc::Json& response, std::vector<std::byte>) {
        if (!response.contains("result")) {
            auto message = errorText(response);
            // The connection's end is AssetServerLost's, and the next connection asks again: it closed while the call waited, or before it
            // was sent.
            if (message == "connection closed" || message.ends_with("the connection is closed")) {
                return;
            }
            std::lock_guard lock(mutex);
            failed(record, message);
            return;
        }
        // Copied before the lock: the assets record is large, and the main thread takes the lock every frame.
        auto result = response["result"];
        std::lock_guard lock(mutex);
        answered(record);
        if (record == "status") {
            state.status = std::move(result);
        } else if (record == "clients") {
            state.clients = std::move(result);
        } else if (record == "assets") {
            pendingRecord = std::move(result);
        }
    });
}

auto EditorAssets::askCache(const CacheWanted& wanted, std::chrono::steady_clock::time_point now) -> void {
    // On the main thread, as call() gives the answers. A failed call is asked again at once only when the pane wants something else of the
    // cache; the same one waits out retryAfter. Every failure counts, a closed connection's too: a server that drops the connection for this
    // call would otherwise be asked again at each reconnect.
    if (wanted.page && !pageInFlight) {
        bool same = pageAsked.page && pageAsked.text == wanted.text && pageAsked.offset == wanted.offset;
        bool due = !same || !pageHeld || now - lastPage >= cacheInterval;
        bool holding = false;
        {
            std::lock_guard lock(mutex);
            holding = same && holdingOff("cache page", now);
        }
        if (due && !holding) {
            nlohmann::json params = {{"text", wanted.text}, {"offset", wanted.offset}, {"limit", cachePageSize}};
            if (same && pageHeld) {
                params["since"] = pageGeneration;
            }
            pageInFlight = call("asset.cache", params, [this](const Answer& answer) {
                pageInFlight = false;
                std::lock_guard lock(mutex);
                if (!answer) {
                    pageHeld = false;
                    failed("cache page", answer.error());
                    return;
                }
                answered("cache page");
                pageGeneration = answer->value("generation", (uint64_t) 0);
                pageHeld = true;
                if (answer->value("unchanged", false)) {
                    return;
                }
                cachePageRecord = *answer;
                cacheIndex.clear();
                const auto& entries = cachePageRecord["entries"];
                for (size_t i = 0; i < entries.size(); i++) {
                    cacheIndex[entries[i].value("id", std::string())] = i;
                }
            });
            if (pageInFlight) {
                pageAsked = wanted;
                lastPage = now;
            }
        }
    }
    if (!wanted.entry.empty() && !entryInFlight) {
        auto primary = wanted.entry.substr(0, wanted.entry.find('#'));
        bool same = entryAsked == primary;
        bool due = !same || !entryHeld || now - lastEntry >= cacheInterval;
        bool holding = false;
        {
            std::lock_guard lock(mutex);
            holding = same && holdingOff("cache entry", now);
        }
        if (due && !holding) {
            nlohmann::json params = {{"ids", {primary}}};
            if (same && entryHeld) {
                params["since"] = entryGeneration;
            }
            entryInFlight = call("asset.cache", params, [this, primary](const Answer& answer) {
                entryInFlight = false;
                std::lock_guard lock(mutex);
                if (!answer) {
                    entryHeld = false;
                    failed("cache entry", answer.error());
                    return;
                }
                answered("cache entry");
                entryGeneration = answer->value("generation", (uint64_t) 0);
                entryHeld = true;
                if (answer->value("unchanged", false)) {
                    return;
                }
                // The entry of the file asked for; none when the cache has no record of it.
                const auto& entries = (*answer)["entries"];
                if (entries.is_array() && !entries.empty()) {
                    cacheEntry = entries[0];
                } else {
                    cacheEntry = {{"id", primary}, {"missing", true}};
                }
            });
            if (entryInFlight) {
                entryAsked = primary;
                lastEntry = now;
            }
        }
    }
}

auto EditorAssets::cacheError() const -> std::string {
    std::lock_guard lock(mutex);
    for (const char* call : {"cache page", "cache entry"}) {
        auto found = failures.find(call);
        if (found != failures.end()) {
            return found->second.message;
        }
    }
    return {};
}

auto EditorAssets::update(const CacheWanted& cache) -> void {
    auto now = std::chrono::steady_clock::now();
    bool connected = false;
    std::vector<nlohmann::json> steps;
    nlohmann::json assetsRecord;
    bool reset = false;
    std::vector<std::function<void()>> answers;
    {
        std::lock_guard lock(mutex);
        connected = connection.has_value();
        steps.swap(pendingSteps);
        assetsRecord = std::move(pendingRecord);
        pendingRecord = nullptr;
        reset = pendingReset;
        pendingReset = false;
        answers.swap(pendingAnswers);
    }
    // A new connection first: the calls asked on the one before won't be answered, and the answers here are the new one's.
    if (reset) {
        activityGeneration++;
        activity.clear();
        stepsReceived = 0;
        newestSeq = 0;
        recordSeq = 0;
        cachePageRecord = nullptr;
        cacheEntry = nullptr;
        cacheIndex.clear();
        pageInFlight = false;
        entryInFlight = false;
        pageHeld = false;
        entryHeld = false;
    }
    for (const auto& answered : answers) {
        answered();
    }
    // The record first: the steps received before it that it already has are dropped by their seq.
    if (assetsRecord.is_object()) {
        recordSeq = assetsRecord.value("seq", (int64_t) 0);
        for (const auto& entry : assetsRecord.value("assets", nlohmann::json::array())) {
            auto id = entry.value("id", std::string());
            for (const auto& step : entry.value("steps", nlohmann::json::array())) {
                apply(id, stepFrom(step), now);
            }
        }
    }
    for (const auto& json : steps) {
        stepsReceived++;
        apply(json.value("id", std::string()), stepFrom(json), now);
    }
    // The asset server the editor started: its end (reaped here), and whether the view still waits for it.
    if (auto reason = startedServer.poll()) {
        auto text = std::format("the asset server the editor started (pid {}) ended: {}; its output is in {}", startedServer.pid(), *reason, startedLog);
        LOG_WARNING("Editor", "AssetServerEnded", "editor").text(text).field("pid", (int64_t) startedServer.pid());
        starting = false;
        std::lock_guard lock(mutex);
        state.startError = text;
    }
    if (starting && connected) {
        starting = false;
    }
    // Connected to a server (the one it started, or another that won the start): an earlier failure no longer says anything.
    if (connected) {
        std::lock_guard lock(mutex);
        state.startError.clear();
    }
    if (starting && now > startDeadline) {
        starting = false;
        auto text = std::format("the asset server the editor started (pid {}) didn't answer in 60 s; its output is in {}", startedServer.pid(), startedLog);
        LOG_WARNING("Editor", "AssetServerStartTimeout", "editor").text(text).field("pid", (int64_t) startedServer.pid());
        std::lock_guard lock(mutex);
        state.startError = text;
    }
    if (!connected) {
        if (now - lastConnectTry < (starting ? startingConnectInterval : connectInterval)) {
            return;
        }
        lastConnectTry = now;
        connect();
        return;
    }
    if (now - lastStatus >= statusInterval) {
        lastStatus = now;
        ask("status");
        ask("clients");
    }
    askCache(cache, now);
}

auto EditorAssets::apply(const std::string& id, Step step, std::chrono::steady_clock::time_point now) -> void {
    if (id.empty()) {
        return;
    }
    newestSeq = std::max(newestSeq, step.seq);
    auto& asset = activity[id];
    // Already had: a step both in the record and received before it.
    if (!asset.steps.empty() && step.seq <= asset.steps.back().seq) {
        return;
    }
    activityGeneration++;
    asset.state = step.state;
    asset.seq = step.seq;
    asset.unixMs = step.unixMs;
    asset.heardAt = now;
    if (!step.client.empty()) {
        asset.client = step.client;
        asset.pid = step.pid;
    }
    if (step.state == "up to date" || step.state == "packed" || step.state == "failed") {
        asset.outcome = step.state;
    }
    if (step.detail.contains("packer") && step.detail["packer"].is_string()) {
        asset.packer = step.detail["packer"].get<std::string>();
    }
    if (step.detail.contains("bytes") && step.detail["bytes"].is_number()) {
        asset.bytes = step.detail["bytes"].get<uint64_t>();
    }
    asset.steps.push_back(std::move(step));
    // As many as the server keeps.
    while (asset.steps.size() > 32) {
        asset.steps.pop_front();
    }
}

auto EditorAssets::snapshot() const -> Snapshot {
    std::lock_guard lock(mutex);
    return state;
}

auto EditorAssets::repack(const std::vector<std::string>& ids) -> std::optional<std::string> {
    RpcServer::ConnectionId to = 0;
    auto have = rpc::Json::object();
    {
        std::lock_guard lock(mutex);
        if (!connection) {
            return state.error.empty() ? std::string("not connected to the asset server") : state.error;
        }
        to = *connection;
        // Held at the hash its last step or the cache has, so the server answers "held" unless packing changes it.
        for (const auto& id : ids) {
            auto found = activity.find(id);
            if (found == activity.end()) {
                continue;
            }
            for (auto it = found->second.steps.rbegin(); it != found->second.steps.rend(); ++it) {
                if (it->detail.contains("hash") && it->detail["hash"].is_string()) {
                    have[id] = it->detail["hash"];
                    break;
                }
            }
        }
        for (const auto& id : ids) {
            const auto* entry = have.contains(id) ? nullptr : cached(id);
            if (entry != nullptr && entry->value("id", std::string()) == id) {
                have[id] = entry->value("hash", std::string());
            }
        }
        state.repacksSent += ids.size();
    }
    auto list = rpc::Json::array();
    for (const auto& id : ids) {
        list.push_back(id);
    }
    rpc.call(to, "asset.request", {{"ids", list}, {"force", true}, {"have", have}}, [](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Editor", "RepackFailed", "editor").text(std::format("the asset server refused the repack: {}", response["error"].value("message", std::string("no reason given"))));
        }
    });
    LOG_EVENT("Editor", "RepackRequested", "editor").text(std::format("repack of {} asked for", ids.size() == 1 ? ids.front() : std::format("{} assets", ids.size()))).field("assets", (int64_t) ids.size());
    lastStatus = {};
    return std::nullopt;
}

auto EditorAssets::cached(const std::string& id) const -> const nlohmann::json* {
    auto primary = id.substr(0, id.find('#'));
    if (cacheEntry.is_object() && cacheEntry.value("id", std::string()) == primary) {
        if (cacheEntry.value("missing", false)) {
            return nullptr;
        }
        return &cacheEntry;
    }
    auto found = cacheIndex.find(primary);
    if (found == cacheIndex.end()) {
        return nullptr;
    }
    return &cachePageRecord["entries"][found->second];
}

auto EditorAssets::shownNow() const -> Shown {
    std::lock_guard lock(mutex);
    return shown;
}

auto EditorAssets::setShown(const Shown& now) -> void {
    std::lock_guard lock(mutex);
    shown = now;
}

auto EditorAssets::setView(const nlohmann::json& params) -> std::optional<std::string> {
    std::lock_guard lock(mutex);
    auto next = shown;
    for (size_t i = 0; i < kindCount; i++) {
        auto name = kindName((Kind) i);
        if (params.contains(name)) {
            next.kinds[i] = params[name].get<bool>();
        }
    }
    if (params.contains("text")) {
        next.text = params["text"].get<std::string>();
        next.cacheOffset = 0;
    }
    if (params.contains("cacheOffset")) {
        if (!params["cacheOffset"].is_number_unsigned()) {
            return std::string("cacheOffset is the first entry the Cache tab shows, 0 or more");
        }
        next.cacheOffset = params["cacheOffset"].get<size_t>();
    }
    if (params.contains("tab")) {
        next.tab = params["tab"].get<std::string>();
    }
    if (params.contains("details")) {
        next.details = params["details"].get<bool>();
    }
    if (params.contains("detailsHeight")) {
        next.detailsHeight = std::max(0.0f, params["detailsHeight"].get<float>());
    }
    if (params.contains("select")) {
        auto id = params["select"].get<std::string>();
        if (!id.empty() && !activity.contains(id)) {
            return std::format("no asset {} has been asked for since the editor connected", id);
        }
        next.selected = id;
        if (!id.empty()) {
            next.details = true;
        }
    }
    shown = next;
    return std::nullopt;
}

auto EditorAssets::record() const -> nlohmann::json {
    std::lock_guard lock(mutex);
    nlohmann::json out = {
        {"connected", state.connected},
        {"pid", state.pid},
        {"port", state.port},
        {"repacksSent", state.repacksSent},
    };
    if (!state.error.empty()) {
        out["error"] = state.error;
    }
    // The asset server the editor started at its start, when its directory had none.
    if (state.startedPid != 0) {
        out["startedPid"] = state.startedPid;
    }
    if (!state.startError.empty()) {
        out["startError"] = state.startError;
    }
    if (state.status.is_object()) {
        out["tasksRunning"] = state.status.value("tasksRunning", (int64_t) 0);
        out["tasksQueued"] = state.status.value("tasksQueued", (int64_t) 0);
        out["packerRuns"] = state.status.value("packerRuns", (int64_t) 0);
    }
    std::array<uint64_t, kindCount> kinds = {};
    for (const auto& [id, asset] : activity) {
        kinds[(size_t) kindOf(asset)]++;
    }
    auto byKind = nlohmann::json::object();
    for (size_t i = 0; i < kindCount; i++) {
        byKind[kindName((Kind) i)] = kinds[i];
    }
    out["assets"] = activity.size();
    out["byKind"] = byKind;
    out["stepsReceived"] = stepsReceived;
    out["newestSeq"] = newestSeq;
    out["recordSeq"] = recordSeq;
    auto shownKinds = nlohmann::json::object();
    for (size_t i = 0; i < kindCount; i++) {
        shownKinds[kindName((Kind) i)] = shown.kinds[i];
    }
    out["pane"] = {
        {"tab", shown.tab},
        {"kinds", shownKinds},
        {"text", shown.text},
        {"selected", shown.selected},
        {"details", shown.details},
        {"detailsHeight", shown.detailsHeight},
        {"rows", shown.rows},
        {"cacheOffset", shown.cacheOffset},
    };
    // The cache as the pane has it: the Cache tab's page, and the selected asset's entry; the calls the server failed, asked again after 30 s.
    if (cachePageRecord.is_object()) {
        out["cachePage"] = {
            {"total", cachePageRecord.value("total", (uint64_t) 0)},
            {"matched", cachePageRecord.value("matched", (uint64_t) 0)},
            {"offset", cachePageRecord.value("offset", (uint64_t) 0)},
            {"entries", cachePageRecord.contains("entries") ? cachePageRecord["entries"].size() : (size_t) 0},
            {"generation", pageGeneration},
        };
    }
    if (cacheEntry.is_object()) {
        out["cacheEntry"] = {{"id", cacheEntry.value("id", std::string())}, {"found", !cacheEntry.value("missing", false)}};
    }
    auto callErrors = nlohmann::json::object();
    for (const auto& [call, failure] : failures) {
        callErrors[call] = failure.message;
    }
    out["callErrors"] = callErrors;
    return out;
}

auto EditorAssets::call(const std::string& method, const nlohmann::json& params, std::function<void(const Answer& answer)> answered) -> bool {
    RpcServer::ConnectionId to = 0;
    {
        std::lock_guard lock(mutex);
        if (!connection) {
            return false;
        }
        to = *connection;
    }
    rpc.call(to, method, params, [this, answered = std::move(answered)](const rpc::Json& response, std::vector<std::byte>) {
        Answer answer = response.contains("result") ? Answer(response["result"]) : Answer(std::unexpected(errorText(response)));
        std::lock_guard lock(mutex);
        pendingAnswers.push_back([answered, answer = std::move(answer)] { answered(answer); });
    });
    return true;
}

auto EditorAssets::takeCatalogChanges() -> std::vector<nlohmann::json> {
    std::lock_guard lock(mutex);
    std::vector<nlohmann::json> taken;
    taken.swap(pendingCatalog);
    return taken;
}

auto EditorAssets::catalogChanges() const -> uint64_t {
    std::lock_guard lock(mutex);
    return catalogChangeCount;
}

auto EditorAssets::connections() const -> uint64_t {
    std::lock_guard lock(mutex);
    return connectionCount;
}

auto EditorAssets::connected() const -> bool {
    std::lock_guard lock(mutex);
    return connection.has_value();
}
