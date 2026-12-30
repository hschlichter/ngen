#pragma once

#include "assetcache.h"
#include "assetlog.h"
#include "assetscanner.h"
#include "filewatcher.h"
#include "logstream.h"
#include "packjobs.h"
#include "packrule.h"
#include "rpcprotocol.h"
#include "rpcrecords.h"
#include "rpcserver.h"
#include "rpctopics.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ngen-asset-server's server: takes asset requests over RPC, packs what is out of date with the rules from
// pack.cpp, and streams the packed bytes back. See src/asset/README.md.
class AssetServer {
public:
    struct Options {
        std::filesystem::path binDirectory; // the server's own directory, where the packers are too
        std::string platform;
        std::string config;
        bool pollOnly = false; // poll watched sources instead of inotify
        // A test aid: answers for ids matching a pattern ('*' matches any run of characters) are held this long after packing, so a test can
        // see what a client does while an asset is missing.
        struct Delay {
            std::string pattern;
            int ms = 0;
        };
        std::vector<Delay> delays;
    };

    // Packed data is sent in chunks of at most this many bytes, and no more than packWindow bytes are queued on
    // a connection at once.
    static constexpr size_t packChunk = 1024 * 1024;
    static constexpr size_t packWindow = 8 * 1024 * 1024;

    AssetServer() = default;
    AssetServer(const AssetServer&) = delete;
    auto operator=(const AssetServer&) -> AssetServer& = delete;

    // Loads the rules and the cache, listens, and writes the discovery file.
    auto start(const Options& options) -> std::expected<void, std::string>;
    // Stops listening and removes the discovery file.
    auto stop() -> void;

    auto port() const -> uint16_t { return boundPort; }
    auto variant() const -> std::string { return options.platform + "/" + options.config; }

private:
    struct Outcome {
        bool ok = false;
        bool packed = false; // a packer ran for it; false when the cache was up to date
        double ms = 0.0;     // the server's time for it: the cache check, and packing when it ran (waiting for the file's job included)
        uint64_t hash = 0;
        std::string path;
        std::string packer; // the rule's packer, once a rule was found
        std::vector<std::string> errors;
        // When this task ran the packer: its CPU time and peak resident memory.
        bool ranPacker = false;
        double cpuMs = 0.0;
        uint64_t maxRssBytes = 0;
    };

    // A packer process running now, for the status record.
    struct RunningPacker {
        int pid = 0;
        std::string asset;
        std::string packer;
        std::chrono::steady_clock::time_point started;
    };

    // A pack task for the packs record: one per asset id in flight (subscribe), from queued to finished.
    struct PackTask {
        std::string id;
        int64_t request = 0;
        bool forced = false;
        // queued (waiting for a worker), checking (the cache, or the file's job held by another task), packing (its packer runs).
        std::string state = "queued";
        std::string packer;
        std::chrono::system_clock::time_point queuedAt;
        std::chrono::steady_clock::time_point startedAt;
        double waitedMs = 0.0;
        double ms = 0.0;
        bool ok = false;
        bool packed = false;
        std::string error;
        uint64_t hash = 0;
    };

    struct Subscriber {
        RpcServer::ConnectionId connection = 0;
        int64_t request = 0;
        unsigned retries = 0;
        std::optional<std::string> held; // the hash the client already has
    };

    static constexpr size_t largeBudget = 256 * packChunk;
    static constexpr size_t smallBudget = packWindow;
    static constexpr unsigned maxTransferRetries = 3;

    struct Outgoing {
        RpcServer::ConnectionId connection = 0;
        std::string path;
        size_t size = 0;
        unsigned retries = 0;
        int64_t request = 0;
        std::string id;
        std::string hash;
        bool packed = false;
        double ms = 0.0;
        std::vector<std::byte> bytes;
        std::unique_ptr<std::FILE, decltype(&std::fclose)> spill{nullptr, &std::fclose};
        size_t offset = 0;
        bool chunkReady = false;

        auto reservation() const -> size_t { return std::min(size, largeBudget / 2); }
        auto read() -> bool;
    };

    // What the log reports when a request is done.
    struct RequestLog {
        RpcServer::ConnectionId connection = 0;
        size_t assets = 0;
        size_t remaining = 0;
        size_t sent = 0;
        size_t held = 0;
        size_t failed = 0;
        uint64_t bytes = 0;
        std::chrono::steady_clock::time_point start;
    };

    struct Stream {
        std::deque<Outgoing> queue;
        size_t peakQueued = 0;
        size_t pendingBytes = 0;
        size_t pendingCount = 0;
        size_t smallBytes = 0;
        size_t largeBytes = 0;
        auto activeBytes() const -> size_t { return smallBytes + largeBytes; }
        size_t peakActiveBytes = 0;
    };

    // One step of an asset on its way through the server: queued, waiting (on the same id packing for another request), checking (a
    // worker checks its cache), packing, up to date, packed, failed, delayed (the test aid holds its answer), streaming, sent, held (the
    // client had it), changed (its sources changed on disk). The assets record keeps the last of them; asset.activity carries each.
    struct ActivityStep {
        int64_t seq = 0;
        int64_t unixMs = 0;
        std::string state;
        RpcServer::ConnectionId connection = 0;
        int64_t request = 0;
        rpc::Json detail;
        // The client's name when the step was taken: a client that has gone keeps it.
        std::string client;
        int pid = 0;
    };
    // An asset id asked for since the server started: its last step, what its last pack said, and its last steps, oldest first.
    struct AssetActivity {
        std::string state;
        std::string outcome; // up to date, packed or failed: its last pack's
        std::string packer;
        uint64_t bytes = 0;                     // its packed file's, from its last answer
        RpcServer::ConnectionId connection = 0; // the client of its last request
        int64_t request = 0;
        int64_t seq = 0;
        std::deque<ActivityStep> steps;
    };
    // A client by the name it gave (asset.hello), or "client <connection>".
    struct ClientName {
        std::string process;
        int pid = 0;
    };

    auto onMessage(RpcServer::ConnectionId connection, const rpc::Json& message) -> void;
    // Sends a message to a client; false when it wasn't queued, logged (RpcNotSent) unless the connection was gone. `what` names it.
    auto tell(RpcServer::ConnectionId connection, const rpc::Json& message, std::string_view what, std::span<const std::byte> attachment = {}) -> bool;
    // The calls answered on the calls thread, not the I/O thread: the records, asset.cache, the asset.catalog methods and the profiler's
    // methods build JSON for a while (a large cache or catalog, a profile), and the I/O thread reads every request and streams every client's
    // assets meanwhile.
    auto answerCall(const std::string& method, const rpc::Json& params, RpcResponder responder) -> void;
    auto callLoop() -> void;
    // asset.cache: the cache's entries by id, or a page of them; the error for bad params.
    auto cachePage(const rpc::Json& params) -> std::expected<rpc::Json, std::string>;
    // One record as asset.cache gives it: its sub-assets counted, and listed when `withSubAssets` (an entry asked for by id).
    static auto cacheEntryJson(const std::string& id, const AssetCache::Record& record, bool withSubAssets) -> rpc::Json;
    auto onAssetRequest(RpcServer::ConnectionId connection, const rpc::Json& id, const rpc::Json& params) -> void;
    auto addRecords() -> void;
    auto delaysJson() -> rpc::Json;
    auto status() -> rpc::Json;
    auto clientsRecord() -> rpc::Json;
    auto requestsRecord() -> rpc::Json;
    auto cacheRecord() -> rpc::Json;
    auto rulesRecord() const -> rpc::Json;
    auto packsRecord() -> rpc::Json;
    auto assetsRecord() -> rpc::Json;
    // An asset took a step: kept for the assets record and published on asset.activity. With no connection the step is for the asset's
    // last request (a worker's steps, for the request that queued the task).
    auto activityStep(const std::string& id, const std::string& state, rpc::Json detail, RpcServer::ConnectionId connection = 0, int64_t request = 0) -> void;
    // The JSON of a step, as the record and the topic give it.
    static auto stepJson(const ActivityStep& step) -> rpc::Json;
    // The pack task of an id moved on: a worker took it, or its packer started.
    auto taskState(const std::string& id, const std::string& state, const std::string& packer) -> void;

    // `forceRequest` is the request that forces a repack of the asset, 0 for none.
    auto subscribe(const std::string& id, Subscriber subscriber, int64_t forceRequest) -> void;
    // Pack the requested form or the file that owns the sub-asset.
    // Packs the asset when its cache is stale, or once per forcing request (`forceRequest`, 0 for none): the outputs of one file, forced
    // together, pack it once.
    auto pack(const std::string& id, int64_t forceRequest) -> Outcome;
    // Runs a file's packer and records its outputs, the file's own and its sub-assets.
    auto runPacker(const std::string& primary, const std::string& source, const PackRule& rule, uint64_t key) -> Outcome;
    // Runs a program the server starts (a packer, ngen-scanner-usd), listed in the status record's packers while it runs. `started` is
    // also called with its pid.
    auto runListed(const std::vector<std::string>& argv, const std::string& asset, const std::string& program, const std::function<void(int pid)>& started = {}) -> ProcessResult;
    auto deliver(const std::string& id, const Outcome& outcome) -> void;
    auto retryTransfer(const std::string& id, Subscriber subscriber, double ms) -> void;
    auto transferLoop() -> void;
    auto releaseTransfer(Stream& stream, const Outgoing& item) -> void;
    auto pump(RpcServer::ConnectionId connection) -> void;
    // One of a request's assets was answered: sent with its bytes, held (the client had it), or failed.
    enum class Answer {
        Sent,
        Held,
        Failed,
    };
    auto answered(int64_t request, Answer answer, uint64_t bytes) -> void;

    // A connection was answered for an asset: it is told when the asset's sources change, until it closes. Refreshes the files watched for
    // the asset, which change when it is packed again.
    // `failed`: the answer was a failure; a change back to what the cache holds is then news to the connection too.
    auto received(RpcServer::ConnectionId connection, const std::string& id, bool failed) -> void;
    // Drops what a closed connection was watched for.
    auto forget(RpcServer::ConnectionId connection) -> void;
    // Sets the files watched for an asset; called with watchMutex held.
    auto watchFiles(const std::string& id, std::vector<std::string> files) -> void;
    // From the watcher: sends asset.changed to each connection holding an asset whose sources changed.
    auto onFilesChanged(std::vector<std::filesystem::path> files) -> void;
    // The job key of the rule for an asset id; nullopt when no rule packs it.
    auto jobKeyFor(const std::string& id) const -> std::optional<uint64_t>;

    Options options;
    std::vector<PackRule> rules;
    std::unordered_map<std::string, size_t> ruleByExtension;
    std::filesystem::path cacheDirectory;
    AssetCache cache;
    std::unique_ptr<PackJobs> jobs;
    RpcServer rpc;
    // Answers log.subscribe and streams the log; created in start(), reset in stop() after rpc has stopped.
    std::unique_ptr<logging::LogStream> logStream;
    uint16_t boundPort = 0;
    std::filesystem::path discoveryFile;
    std::atomic<int64_t> nextRequest{1};
    std::atomic<uint64_t> packerRuns{0};
    std::atomic<uint64_t> packerCpuUs{0}; // every packer run's CPU time
    std::mutex packersMutex;
    std::vector<RunningPacker> runningPackers;

    std::mutex inFlightMutex;
    std::unordered_map<std::string, std::vector<Subscriber>> inFlight;

    // One lock per primary ID for the cache check and the packer run.
    std::mutex fileLocksMutex;
    std::unordered_map<std::string, std::shared_ptr<std::mutex>> fileLocks;
    std::unordered_map<std::string, int64_t> forcedBy; // by primary ID: the last request that forced its job; guarded by fileLocksMutex

    // The data introspect.list and introspect.get serve.
    RpcRecords records;

    // The calls thread: the calls answerCall() answers, in arrival order.
    std::thread callThread;
    std::mutex callMutex;
    std::condition_variable callWake;
    std::deque<std::function<void()>> calls;
    bool callsStopping = false;
    std::atomic<uint64_t> callsAnswered{0};

    std::mutex requestMutex;
    std::unordered_map<int64_t, RequestLog> requests;
    // The most recent finished requests, oldest first, for the requests record.
    struct FinishedRequest {
        int64_t request = 0;
        RequestLog log;
        double ms = 0.0;
    };
    std::deque<FinishedRequest> finishedRequests;
    static constexpr size_t finishedRequestsKept = 64;

    // The pack tasks in flight by asset id, and the last finished ones that ran a packer or failed, oldest first; the tasks the cache answered
    // are only counted.
    std::mutex packsMutex;
    std::unordered_map<std::string, PackTask> activePacks;
    std::deque<PackTask> finishedPacks;
    uint64_t upToDateTasks = 0;
    uint64_t packedTasks = 0;
    uint64_t failedTasks = 0;
    static constexpr size_t finishedPacksKept = 200;

    // The asset catalog: every file under pack.cpp's roots, kept current, USD layers' facts read by ngen-scanner-usd.
    AssetScanner scanner;

    // What each connection received, and the files watched for it (src/asset/README.md, "Change notices").
    FileWatcher watcher;
    std::mutex watchMutex;
    std::unordered_map<RpcServer::ConnectionId, std::unordered_set<std::string>> receivedBy;
    std::unordered_map<RpcServer::ConnectionId, std::unordered_set<std::string>> failedFor; // the last answer for the id was a failure
    std::unordered_map<std::string, uint32_t> holders;                                      // by asset id: how many connections received it
    std::unordered_map<std::string, std::vector<std::string>> filesOfAsset;
    std::unordered_map<std::string, std::unordered_set<std::string>> assetsOfFile;
    std::atomic<uint64_t> noticesSent{0};

    // Each asset's steps, the clients' names; guarded by activityMutex, taken after any other lock and never before one.
    std::mutex activityMutex;
    std::unordered_map<std::string, AssetActivity> activity;
    std::unordered_map<RpcServer::ConnectionId, ClientName> clientNames;
    int64_t activitySeq = 0;
    static constexpr size_t activityStepsKept = 32;
    static constexpr size_t activityAssetsKept = 20000;
    // Answers rpc.subscribe for asset.activity; created in start(), reset in stop() after rpc has stopped.
    std::unique_ptr<RpcTopics> topics;

    std::mutex streamMutex;
    std::condition_variable streamWake;
    std::thread transferThread;
    bool transfersStopping = false;
    std::deque<Outgoing> pendingSmall;
    std::deque<Outgoing> pendingLarge;
    std::deque<Outgoing> pendingChunks;
    size_t largeBytes = 0;
    size_t smallBytes = 0;
    size_t peakTransferBytes = 0;
    // The test aid's delays: options.delays at start, changed by asset.delay.set while running.
    std::mutex delayMutex;
    std::vector<Options::Delay> delays;
    std::unordered_set<RpcServer::ConnectionId> connections;
    std::unordered_map<RpcServer::ConnectionId, Stream> streams;
};
