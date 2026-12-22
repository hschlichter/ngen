#pragma once

#include "rpcserver.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// The editor's link to the asset server in its working directory (found in .ngen-discovery, as every tool finds another), and the Assets pane
// that shows it: what the server is packing, what waits, what it packed and what failed (its `packs` record), the requests of every client
// (`requests`) and the packed assets (`cache`); its log is in the Console pane (EditorConsole). The editor packs nothing and asks for no asset itself: a repack is a
// forced asset.request whose answer it already holds, so no bytes come back.
//
// The link runs on the endpoint's I/O thread; the records are kept under a lock, and the pane reads them on the main thread. It
// connects again when the server restarts.
class EditorAssets {
public:
    struct Snapshot {
        bool connected = false;
        int pid = 0;
        uint16_t port = 0;
        std::string error; // why it isn't connected
        nlohmann::json status;
        nlohmann::json packs;
        nlohmann::json requests;
        nlohmann::json cache;
        uint64_t repacksSent = 0;
    };
    EditorAssets();
    EditorAssets(const EditorAssets&) = delete;
    auto operator=(const EditorAssets&) -> EditorAssets& = delete;
    ~EditorAssets();

    // Once a frame, on the main thread: connects when it isn't (once a second), and asks for the records the pane shows (status and packs
    // twice a second; requests and the cache while `detail` names them).
    auto update(const std::string& detail) -> void;
    auto snapshot() const -> Snapshot;
    // Forces a repack of the assets: an asset.request with force, holding each one's hash so no bytes come back.
    auto repack(const std::vector<std::string>& ids) -> std::optional<std::string>;
    // The JSON of the assetserver record.
    auto record() const -> nlohmann::json;

private:
    auto connect() -> void;
    auto ask(const std::string& record) -> void;

    RpcServer rpc;
    mutable std::mutex mutex;
    Snapshot state;
    std::optional<RpcServer::ConnectionId> connection;
    std::chrono::steady_clock::time_point lastConnectTry;
    std::chrono::steady_clock::time_point lastStatus;
    std::chrono::steady_clock::time_point lastDetail;
};
