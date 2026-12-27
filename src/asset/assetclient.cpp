#include "assetclient.h"

#include "profile.h"
#include "rpcdiscovery.h"

#include "rpcprotocol.h"
#include "rpcserver.h"
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <format>
#include <mutex>
#include <set>
#include <unistd.h>
#include <unordered_map>
#include <utility>

struct AssetClient::State {
    RpcServer rpc;
    RpcServer::ConnectionId connection = 0;
    bool connected = false;

    mutable std::mutex mutex;
    std::condition_variable changed;
    std::unordered_map<std::string, PackedAsset> partial; // arriving: asset.data seen, asset.ready not yet
    std::unordered_map<std::string, std::shared_ptr<PackedAsset>> ready;
    std::unordered_map<std::string, std::vector<std::string>> failed;
    std::unordered_map<std::string, uint32_t> outstanding; // requests for the id not answered yet
    std::vector<std::string> changedIds;                   // told by asset.changed, not taken yet
    std::set<std::string> changedPending;
    std::vector<std::string> answeredIds; // arrived or failed, not taken yet
    std::function<void()> answeredCallback;
    std::function<void()> changedCallback;
    AssetClientStats stats;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::vector<AssetLogEntry> logEntries;
    std::unordered_map<std::string, size_t> logIndex;

    auto nowMs() const -> double {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    auto entry(const std::string& id) -> AssetLogEntry& {
        auto [it, added] = logIndex.try_emplace(id, logEntries.size());
        if (added) {
            logEntries.push_back({.id = id});
        }
        return logEntries[it->second];
    }

    auto answered(const std::string& id) -> void {
        if (answeredCallback) {
            answeredIds.push_back(id);
        }
        auto it = outstanding.find(id);
        if (it == outstanding.end()) {
            return;
        }
        if (--it->second == 0) {
            outstanding.erase(it);
        }
    }

    auto fail(const std::string& id, std::vector<std::string> messages, double serverMs = -1) -> void {
        partial.erase(id);
        answered(id);
        auto& logged = entry(id);
        logged.state = AssetLogState::Failed;
        logged.doneMs = nowMs();
        logged.serverMs = serverMs;
        logged.errors = messages;
        failed[id] = std::move(messages);
        stats.failed++;
    }

    auto onMessage(const rpc::Json& message, std::vector<std::byte> attachment) -> void {
        if (rpc::messageKind(message) != rpc::MessageKind::Notification) {
            return;
        }
        PROFILE_ZONE_DETAIL("AssetMessage", Assets);
        auto method = message["method"].get<std::string>();
        const auto& params = message["params"];
        auto id = params.value("id", std::string());
        std::lock_guard lock(mutex);
        if (method == "asset.changed") {
            for (const auto& changedId : params.value("ids", rpc::Json::array())) {
                auto name = changedId.get<std::string>();
                auto& logged = entry(name);
                logged.stale = true;
                logged.changes++;
                if (changedPending.insert(name).second) {
                    changedIds.push_back(name);
                }
            }
            if (changedCallback) {
                changedCallback();
            }
        } else if (method == "asset.data") {
            auto& asset = partial[id];
            auto offset = params.value("offset", size_t(0));
            auto total = params.value("total", size_t(0));
            asset.id = id;
            asset.hash = params.value("hash", std::string());
            asset.bytes.resize(total);
            if (offset + attachment.size() <= total) {
                std::memcpy(asset.bytes.data() + offset, attachment.data(), attachment.size());
            }
            stats.bytes += attachment.size();
            if (auto& logged = entry(id); logged.firstDataMs < 0) {
                logged.firstDataMs = nowMs();
            }
        } else if (method == "asset.ready") {
            if (params.value("sent", false) && params.value("size", size_t(0)) == 0 && !partial.contains(id)) {
                // An empty asset: no asset.data precedes it.
                partial[id] = PackedAsset{.id = id, .hash = params.value("hash", std::string()), .bytes = {}};
            }
            auto it = partial.find(id);
            if (it == partial.end() && !ready.contains(id)) {
                // Ready without data: only for a hash the client said it holds, which this client never does.
                fail(id, {std::format("{}: the asset server sent no data", id)});
            } else {
                stats.received++;
                if (params.value("packed", false)) {
                    stats.packed++;
                } else {
                    stats.cached++;
                }
                auto& logged = entry(id);
                logged.state = AssetLogState::Received;
                logged.packed = params.value("packed", false);
                logged.hash = params.value("hash", std::string());
                logged.bytes = params.value("size", uint64_t(0));
                logged.doneMs = nowMs();
                logged.serverMs = params.value("ms", -1.0);
                logged.errors.clear();
                logged.stale = false;
                if (it != partial.end()) {
                    ready[id] = std::make_shared<PackedAsset>(std::move(it->second));
                    partial.erase(it);
                    failed.erase(id);
                }
                answered(id);
            }
        } else if (method == "asset.failed") {
            std::vector<std::string> messages;
            for (const auto& line : params.value("errors", rpc::Json::array())) {
                messages.push_back(line.get<std::string>());
            }
            fail(id, std::move(messages), params.value("ms", -1.0));
        } else {
            return;
        }
        changed.notify_all();
        if (answeredCallback) {
            answeredCallback();
        }
    }
};

AssetClient::AssetClient() : state(std::make_unique<State>()) {
}

AssetClient::~AssetClient() {
    state->rpc.stop();
}

auto AssetClient::connect(const std::string& variant, const std::string& process) -> std::expected<RpcEndpointInfo, std::string> {
    const RpcEndpointInfo* server = nullptr;
    auto endpoints = listRpcEndpoints();
    for (const auto& endpoint : endpoints) {
        if (endpoint.kind == "asset" && endpoint.label == variant) {
            server = &endpoint;
            break;
        }
    }
    if (server == nullptr) {
        return std::unexpected(std::format("no asset server for {} is running in {}; start that variant's ngen-asset-server here", variant, std::filesystem::current_path().string()));
    }
    state->rpc.setThreadName("Asset I/O");
    state->rpc.setRequestHandler([this](RpcServer::ConnectionId, const rpc::Json& message, std::vector<std::byte> attachment) {
        state->onMessage(message, std::move(attachment));
    });
    state->rpc.setConnectionHandler([this](RpcServer::ConnectionId, const std::optional<RpcClosed>& closed) {
        if (!closed) {
            return;
        }
        // Everything still pending fails: the server is gone.
        std::lock_guard lock(state->mutex);
        state->connected = false;
        state->changed.notify_all();
        if (state->answeredCallback) {
            state->answeredCallback();
        }
    });
    state->rpc.startWithoutListening();
    auto connection = state->rpc.connect(server->port);
    if (!connection) {
        state->rpc.stop();
        return std::unexpected(std::format("cannot reach the asset server on port {}: {}", server->port, connection.error()));
    }
    // First on the connection, so the server knows the client by name before its first request.
    state->rpc.call(*connection, "asset.hello", {{"process", process}, {"pid", (int64_t) getpid()}}, [](const rpc::Json&, std::vector<std::byte>) {});
    std::lock_guard lock(state->mutex);
    state->connection = *connection;
    state->connected = true;
    return *server;
}

auto AssetClient::request(std::span<const std::string> ids, bool force) -> void {
    PROFILE_ZONE_DETAIL("AssetRequest", Assets);
    PROFILE_ZONE_VALUE(ids.size());
    rpc::Json list = rpc::Json::array();
    for (const auto& id : ids) {
        list.push_back(id);
    }
    std::vector<std::string> copy(ids.begin(), ids.end());
    {
        // A new request supersedes an earlier failure for the same id.
        std::lock_guard lock(state->mutex);
        auto now = state->nowMs();
        for (const auto& id : ids) {
            state->failed.erase(id);
            state->outstanding[id]++;
            auto& logged = state->entry(id);
            logged.requests++;
            logged.state = AssetLogState::InFlight;
            logged.requestedMs = now;
            logged.firstDataMs = -1;
            logged.doneMs = -1;
            logged.serverMs = -1;
        }
        state->stats.requested += ids.size();
    }
    rpc::Json params = {{"ids", list}};
    if (force) {
        params["force"] = true;
    }
    state->rpc.call(state->connection, "asset.request", params, [this, copy](const rpc::Json& response, std::vector<std::byte>) {
        if (!response.contains("error")) {
            return;
        }
        std::lock_guard lock(state->mutex);
        auto message = response["error"].value("message", std::string("asset.request failed"));
        for (const auto& id : copy) {
            state->fail(id, {message});
        }
        state->changed.notify_all();
    });
}

auto AssetClient::wait(std::span<const std::string> ids) -> void {
    std::unique_lock lock(state->mutex);
    state->changed.wait(lock, [&] {
        if (!state->connected) {
            return true;
        }
        for (const auto& id : ids) {
            if (state->outstanding.contains(id)) {
                return false;
            }
        }
        return true;
    });
    if (state->connected) {
        return;
    }
    for (const auto& id : ids) {
        while (state->outstanding.contains(id)) {
            state->fail(id, {"the connection to the asset server closed"});
        }
    }
}

auto AssetClient::find(const std::string& id) const -> std::shared_ptr<const PackedAsset> {
    std::lock_guard lock(state->mutex);
    auto it = state->ready.find(id);
    if (it == state->ready.end()) {
        return nullptr;
    }
    return it->second;
}

auto AssetClient::take(const std::string& id) -> std::optional<PackedAsset> {
    PROFILE_ZONE_DETAIL("AssetTake", Assets);
    std::lock_guard lock(state->mutex);
    auto it = state->ready.find(id);
    if (it == state->ready.end()) {
        return std::nullopt;
    }
    // Moved out unless a reader from find() still holds it.
    std::optional<PackedAsset> asset;
    if (it->second.use_count() == 1) {
        asset = std::move(*it->second);
    } else {
        asset = *it->second;
    }
    state->ready.erase(it);
    return asset;
}

auto AssetClient::stats() const -> AssetClientStats {
    std::lock_guard lock(state->mutex);
    return state->stats;
}

auto AssetClient::log() const -> std::vector<AssetLogEntry> {
    std::lock_guard lock(state->mutex);
    return state->logEntries;
}

auto AssetClient::pending(const std::string& id) const -> bool {
    std::lock_guard lock(state->mutex);
    return state->outstanding.contains(id);
}

auto AssetClient::takeAnswered() -> std::vector<std::string> {
    std::lock_guard lock(state->mutex);
    return std::exchange(state->answeredIds, {});
}

auto AssetClient::setAnsweredCallback(std::function<void()> callback) -> void {
    std::lock_guard lock(state->mutex);
    state->answeredCallback = std::move(callback);
}

auto AssetClient::setChangedCallback(std::function<void()> callback) -> void {
    std::lock_guard lock(state->mutex);
    state->changedCallback = std::move(callback);
}

auto AssetClient::takeChanged() -> std::vector<std::string> {
    std::lock_guard lock(state->mutex);
    state->changedPending.clear();
    return std::exchange(state->changedIds, {});
}

auto AssetClient::errors(const std::string& id) const -> std::vector<std::string> {
    std::lock_guard lock(state->mutex);
    auto it = state->failed.find(id);
    return it == state->failed.end() ? std::vector<std::string>() : it->second;
}
