#include "editorassets.h"

#include "log.h"
#include "rpcdiscovery.h"

#include <algorithm>
#include <format>

namespace {

constexpr auto connectInterval = std::chrono::seconds(1);
constexpr auto statusInterval = std::chrono::milliseconds(500);
constexpr auto detailInterval = std::chrono::seconds(2);

} // namespace

EditorAssets::EditorAssets() {
    rpc.setConnectionHandler([this](RpcServer::ConnectionId closed, bool connected) {
        if (connected) {
            return;
        }
        std::lock_guard lock(mutex);
        if (connection && *connection == closed) {
            connection.reset();
            state.connected = false;
            state.error = std::format("the asset server (pid {}) closed the connection", state.pid);
            LOG_WARNING("Editor", "AssetServerLost", "editor").text(state.error).field("pid", (int64_t) state.pid);
        }
    });
    rpc.startWithoutListening();
}

EditorAssets::~EditorAssets() {
    rpc.stop();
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
        connection = *opened;
        state.connected = true;
        state.pid = server->pid;
        state.port = server->port;
        state.error.clear();
        state.status = nullptr;
        state.packs = nullptr;
        state.requests = nullptr;
        state.cache = nullptr;
    }
    LOG_EVENT("Editor", "AssetServerConnected", "editor")
        .text(std::format("connected to the asset server, pid {}, port {}", server->pid, server->port))
        .field("pid", (int64_t) server->pid)
        .field("port", (int64_t) server->port);
}

auto EditorAssets::ask(const std::string& record) -> void {
    RpcServer::ConnectionId to = 0;
    {
        std::lock_guard lock(mutex);
        if (!connection) {
            return;
        }
        to = *connection;
    }
    rpc.call(to, "introspect.get", {{"name", record}}, [this, record](const rpc::Json& response, std::vector<std::byte>) {
        if (!response.contains("result")) {
            return;
        }
        std::lock_guard lock(mutex);
        if (record == "status") {
            state.status = response["result"];
        } else if (record == "packs") {
            state.packs = response["result"];
        } else if (record == "requests") {
            state.requests = response["result"];
        } else if (record == "cache") {
            state.cache = response["result"];
        }
    });
}

auto EditorAssets::update(const std::string& detail) -> void {
    auto now = std::chrono::steady_clock::now();
    bool connected = false;
    {
        std::lock_guard lock(mutex);
        connected = connection.has_value();
    }
    if (!connected) {
        if (now - lastConnectTry < connectInterval) {
            return;
        }
        lastConnectTry = now;
        connect();
        return;
    }
    if (now - lastStatus >= statusInterval) {
        lastStatus = now;
        ask("status");
        ask("packs");
    }
    if (!detail.empty() && now - lastDetail >= detailInterval) {
        lastDetail = now;
        ask(detail);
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
        // Held at the hash the cache has, so the server answers "held" unless packing changes it.
        if (state.cache.contains("assets")) {
            for (const auto& asset : state.cache["assets"]) {
                auto id = asset.value("id", std::string());
                if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
                    have[id] = asset.value("hash", std::string());
                }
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
    if (state.status.is_object()) {
        out["tasksRunning"] = state.status.value("tasksRunning", (int64_t) 0);
        out["tasksQueued"] = state.status.value("tasksQueued", (int64_t) 0);
        out["packerRuns"] = state.status.value("packerRuns", (int64_t) 0);
    }
    if (state.packs.is_object()) {
        out["packed"] = state.packs.value("packed", (int64_t) 0);
        out["failed"] = state.packs.value("failed", (int64_t) 0);
        out["upToDate"] = state.packs.value("upToDate", (int64_t) 0);
    }
    return out;
}
