#pragma once

#include "logstream.h"
#include "rpcregistry.h"
#include "rpcserver.h"
#include "rpctopics.h"

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// An engine process's RPC endpoint: the server, discovery, and dispatch of calls onto the
// thread that owns the data.
//
// log.subscribe and log.unsubscribe are answered on the I/O thread by the endpoint's log stream, which sends
// the process's events to subscribers (src/log/README.md). rpc.subscribe, rpc.unsubscribe and rpc.subscriptions are answered there too, by
// its topics (RpcTopics): publish() sends a topic's notification to the connections subscribed to it.
//
// Requests arrive on the server's I/O thread and are queued. drain() runs them on the calling
// thread (the main thread, at the point in the frame where session commands run) through the
// registry. Each handler gets a responder whose reply goes straight back through the I/O
// thread, whenever the handler completes it.
// What one drain() ran.
struct RpcDrained {
    size_t calls = 0;
    // Calls to methods not marked `reads`, unknown ones included: what may have changed something.
    size_t changes = 0;
    // Calls still queued when the budget ran out: their wake was taken with this drain's, so a caller that sleeps until woken runs them
    // first.
    size_t left = 0;
};

class RpcEndpoint {
public:
    RpcEndpoint();
    RpcEndpoint(const RpcEndpoint&) = delete;
    auto operator=(const RpcEndpoint&) -> RpcEndpoint& = delete;
    ~RpcEndpoint();

    // Listens on a free loopback port and writes the discovery file. Logs and returns false
    // on failure; the process runs on without an endpoint.
    auto start(const RpcRegistry* registry, std::string kind, std::string label) -> bool;
    auto stop() -> void;
    // Runs queued calls, in arrival order, for at most drainBudgetNs (at least one call); the
    // rest wait for the next drain, so a flood of calls can't starve the frame. Main thread only.
    auto drain() -> RpcDrained;
    // For a main thread woken from sleep by a queued call: drains until a call may have changed something (the frame that follows runs
    // the rest) or none is left, past drain()'s budget, so calls queued behind reads don't wait for the next wake; at most wokenBudgetNs,
    // after which `left` says what is still queued and the caller wakes itself for it. Main thread only.
    auto drainWoken() -> RpcDrained;
    // Called on the I/O thread each time a call is queued for drain(), to wake a main thread that sleeps between frames. Set before start().
    auto setOnQueued(std::function<void()> callback) -> void;
    static constexpr int64_t drainBudgetNs = 2'000'000;
    static constexpr int64_t wokenBudgetNs = 16'000'000;
    auto port() const -> uint16_t { return boundPort; }
    // Sends the log's last events to its subscribers, waiting at most `timeout`. Call before stop() at exit.
    auto finishLog(std::chrono::milliseconds timeout) -> void;
    // Sends a topic's notification to the connections subscribed to it (rpc.subscribe), from any thread; how many it went to (0 without an
    // endpoint).
    auto publish(const std::string& topic, const rpc::Json& params) -> size_t;

private:
    struct Queued; // a received call; defined in the .cpp so this header needs no full JSON type

    const RpcRegistry* registry = nullptr;
    std::unique_ptr<RpcServer> server;
    std::unique_ptr<logging::LogStream> logStream; // reset before the server it sends on
    std::unique_ptr<RpcTopics> topics;             // as the log stream
    std::string kind;
    uint16_t boundPort = 0;
    std::filesystem::path discoveryFile;
    std::mutex queueMutex;
    std::deque<std::unique_ptr<Queued>> queue;
    std::function<void()> onQueued;
};
