#pragma once

#include "childprocess.h"
#include "rpcserver.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// The editor's link to the asset server in its working directory (found in .ngen-discovery, as every tool finds another), and what the Assets
// pane shows of it: every asset the server has been asked for, with its steps (queued, checking, packing, packed or up to date or failed,
// streaming, sent or held, changed) as they happen, through the server's asset.activity topic, after its `assets` record fills them in once
// connected; the server's `status`, its `clients` and, through asset.cache, the cache's entries the pane shows: a page of the Cache tab, and
// the selected asset's. The Asset Browser reads the asset catalog on the same connection (call, and asset.catalog.changed taken through
// takeCatalogChanges). Its log is in the Console pane (EditorConsole). The editor packs nothing
// and asks for no asset itself: a repack is a forced asset.request whose answer it already holds, so no bytes come back.
//
// The link runs on the endpoint's I/O thread; what it receives is kept under a lock until update() takes it on the main thread, where the
// assets are kept and the pane reads them. It connects again when the server restarts, and starts the assets afresh. A call the server
// fails is asked again only after 30 s, or at once for the cache when what the pane wants of it changes, or of another server: one that
// keeps failing (an answer too large, a server that drops the connection) is not asked in a loop.
//
// At its start the editor starts an asset server when its directory has none (startServerIfNone): in a session of its own, never stopped by
// the editor, so it runs on when the editor ends, as one started by hand does. A server that ends later is not started again.
class EditorAssets {
public:
    struct ServerOptions {
        std::string binary; // ngen-asset-server, beside the editor
        std::string log;    // its output when the editor starts it: .ngen-editor/asset-server.log
    };
    struct Snapshot {
        bool connected = false;
        int pid = 0;
        uint16_t port = 0;
        std::string error;      // why it isn't connected
        int startedPid = 0;     // the asset server the editor started; 0 when one ran already
        std::string startError; // why that start failed, or how the server it started ended
        nlohmann::json status;
        nlohmann::json clients;
        uint64_t repacksSent = 0;
    };
    // One step of an asset on its way through the server, as asset.activity carries it.
    struct Step {
        int64_t seq = 0;
        int64_t unixMs = 0;
        std::string state;
        std::string client; // the client's program (asset.hello), or "client <connection>"
        int pid = 0;
        int64_t request = 0;
        nlohmann::json detail;
    };
    // An asset the server has been asked for: its last step's state, its last pack's outcome (up to date, packed, failed), packer and size,
    // the client of its last request, and its last steps, oldest first.
    struct Asset {
        std::string state;
        std::string outcome;
        std::string packer;
        uint64_t bytes = 0;
        std::string client;
        int pid = 0;
        int64_t seq = 0;
        int64_t unixMs = 0;
        std::chrono::steady_clock::time_point heardAt; // when the editor received its last step
        std::deque<Step> steps;
    };
    // What the pane's chips filter by; each asset is one of them: in progress (queued, waiting, checking, packing, delayed or streaming),
    // failed, changed on disk, packed by a packer, or answered from the cache.
    enum class Kind {
        Active,
        Failed,
        Changed,
        Packed,
        Cached,
    };
    static constexpr size_t kindCount = 5;
    static auto kindOf(const Asset& asset) -> Kind;
    static auto kindName(Kind kind) -> const char*;
    // What the Assets pane shows: the pane sets it each frame, assets.view changes it, the assetserver record gives it.
    struct Shown {
        std::string tab = "activity"; // activity or cache
        std::array<bool, kindCount> kinds = {true, true, true, true, true};
        std::string text;
        std::string selected; // an asset id
        bool details = true;
        float detailsHeight = 0.0f; // 0: their first height
        size_t rows = 0;            // the assets the filters let through
        size_t cacheOffset = 0;     // the Cache tab's page: the first entry it shows, of those `text` lets through
    };
    // What the pane wants of the cache this frame: the Cache tab's page (its text and offset), and the selected asset's entry for the
    // details (empty for none).
    struct CacheWanted {
        bool page = false;
        std::string text;
        size_t offset = 0;
        std::string entry;
    };
    static constexpr size_t cachePageSize = 500;

    EditorAssets();
    EditorAssets(const EditorAssets&) = delete;
    auto operator=(const EditorAssets&) -> EditorAssets& = delete;
    ~EditorAssets();

    // Once a frame, on the main thread: connects when it isn't (once a second), takes the steps received, and asks for the records the
    // pane shows (status and clients twice a second) and what it wants of the cache (every two seconds, at once when that changes; the
    // server answers "unchanged" when its cache didn't change).
    auto update(const CacheWanted& cache) -> void;
    // Once, at the editor's start: when no asset server is listed in the working directory, starts one there.
    auto startServerIfNone(const ServerOptions& options) -> void;
    // From that start until the editor is connected to the server, the server ended, or 60 s passed. The hosted view, which exits without
    // an asset server, is started after.
    [[nodiscard]] auto serverStarting() const -> bool { return starting; }
    auto snapshot() const -> Snapshot;
    // The assets by id; on the main thread.
    auto assets() const -> const std::unordered_map<std::string, Asset>& { return activity; }
    // Counts every change to assets(): a step applied, or the assets started afresh. What is derived from them is kept until it moves.
    auto generation() const -> uint64_t { return activityGeneration; }
    // The Cache tab's page as asset.cache last answered it (null until it does): directory, total, matched, offset, limit and entries; and
    // one packed file's entry by its id (a sub-asset's is its file's), from the page or the selected asset's; on the main thread.
    auto cachePage() const -> const nlohmann::json& { return cachePageRecord; }
    auto cached(const std::string& id) const -> const nlohmann::json*;
    // Why the server failed the cache's last call, as the pane shows it; empty when it answered.
    auto cacheError() const -> std::string;
    // Forces a repack of the assets: an asset.request with force, holding each one's hash so no bytes come back.
    auto repack(const std::vector<std::string>& ids) -> std::optional<std::string>;
    auto shownNow() const -> Shown;
    auto setShown(const Shown& shown) -> void;
    // assets.view's params: the kinds' switches, text, select, tab, details, detailsHeight; an error for a bad one, and nothing changes.
    auto setView(const nlohmann::json& params) -> std::optional<std::string>;
    // The JSON of the assetserver record.
    auto record() const -> nlohmann::json;
    // The result of a call, or why it failed.
    using Answer = std::expected<nlohmann::json, std::string>;
    // A call to the asset server on the editor's connection, for the Asset Browser: `answered` gets its answer on the main thread, in the
    // next update() after it arrives. False when not connected.
    auto call(const std::string& method, const nlohmann::json& params, std::function<void(const Answer& answer)> answered) -> bool;
    // The asset.catalog.changed notifications received since the last take, oldest first.
    auto takeCatalogChanges() -> std::vector<nlohmann::json>;
    // Counts the asset.catalog.changed notifications received: for a reader that only asks again when it moves (the Tests pane).
    auto catalogChanges() const -> uint64_t;
    // Counts the connections made: at a new one the catalog is read afresh, maybe another server's.
    auto connections() const -> uint64_t;
    auto connected() const -> bool;

private:
    auto connect() -> void;
    auto ask(const std::string& record) -> void;
    auto askCache(const CacheWanted& wanted, std::chrono::steady_clock::time_point now) -> void;
    // A call the server failed: logged once (AssetServerCallFailed) until it answers again, and not asked again for 30 s.
    struct Failure {
        std::string message;
        std::chrono::steady_clock::time_point at;
    };
    auto failed(const std::string& call, const std::string& message) -> void;
    auto answered(const std::string& call) -> void;
    // True when `call` failed less than 30 s ago; under the lock.
    auto holdingOff(const std::string& call, std::chrono::steady_clock::time_point now) const -> bool;
    auto apply(const std::string& id, Step step, std::chrono::steady_clock::time_point now) -> void;

    RpcServer rpc;
    mutable std::mutex mutex;
    Snapshot state;
    std::optional<RpcServer::ConnectionId> connection;
    std::chrono::steady_clock::time_point lastConnectTry;
    // The asset server the editor started: its end is read here while the editor runs; going away leaves it running.
    ChildProcess startedServer;
    std::string startedLog;
    bool starting = false;
    std::chrono::steady_clock::time_point startDeadline;
    std::chrono::steady_clock::time_point lastStatus;
    std::chrono::steady_clock::time_point lastPage;
    std::chrono::steady_clock::time_point lastEntry;
    // The cache's calls, on the main thread through call(): what was asked, whether one is in flight, and the generation of the answer held
    // (asset.cache's `since`).
    CacheWanted pageAsked;
    std::string entryAsked;
    bool pageInFlight = false;
    bool entryInFlight = false;
    uint64_t pageGeneration = 0;
    uint64_t entryGeneration = 0;
    bool pageHeld = false;
    bool entryHeld = false;
    // Received on the I/O thread, taken by update(): the steps, the assets record, call()'s answers, and whether a new connection starts the
    // assets afresh.
    std::vector<nlohmann::json> pendingSteps;
    std::vector<nlohmann::json> pendingCatalog;        // asset.catalog.changed's params
    std::vector<std::function<void()>> pendingAnswers; // call()'s answers, each its callback bound to the answer
    uint64_t connectionCount = 0;
    uint64_t catalogChangeCount = 0;
    nlohmann::json pendingRecord;
    bool pendingReset = false;
    std::unordered_map<std::string, Failure> failures; // by call: a record's name, "cache page" or "cache entry"
    Shown shown;
    // On the main thread.
    std::unordered_map<std::string, Asset> activity;
    uint64_t activityGeneration = 0;
    nlohmann::json cachePageRecord;
    std::string cacheEntryId;
    nlohmann::json cacheEntry;                          // the selected asset's file's entry, null when the cache has none
    std::unordered_map<std::string, size_t> cacheIndex; // a packed file's id: its entry in cachePageRecord["entries"]
    uint64_t stepsReceived = 0;
    int64_t newestSeq = 0;
    int64_t recordSeq = 0;
};
