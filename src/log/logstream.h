#pragma once

#include "rpcprotocol.h"
#include "rpcserver.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace logging {

// Streams the process's ring to RPC subscribers. A client calls log.subscribe and then receives log.events
// notifications: batches of events in seq order, sent every batchInterval or once batchEvents are waiting.
//
// A slow subscriber never stalls the process: while more than maxQueuedBytes wait to be written on its connection
// nothing more is sent, and events the ring overwrites meanwhile are counted in the next batch's `dropped`.
class LogStream {
public:
    static constexpr size_t batchEvents = 1024;
    static constexpr std::chrono::milliseconds batchInterval{50};
    static constexpr size_t maxQueuedBytes = 16ull * 1024 * 1024;
    // Events per notification at most; more go out as several.
    static constexpr size_t maxEventsPerNotification = 4096;

    // `process` names this process in every batch ("view:1234"). The server must outlive the stream.
    LogStream(RpcServer& server, std::string process);
    LogStream(const LogStream&) = delete;
    auto operator=(const LogStream&) -> LogStream& = delete;
    ~LogStream();

    // Answers log.subscribe, log.unsubscribe and log.mark, on whatever thread the message arrived; false for any other
    // message, which the caller handles.
    auto handle(RpcServer::ConnectionId connection, const rpc::Json& message) -> bool;
    // Forgets a closed connection's subscription.
    auto disconnected(RpcServer::ConnectionId connection) -> void;
    // Sends every event pushed so far to every subscriber and waits, at most `timeout`, until it is written. For
    // shutdown, so the last events reach the subscribers before the connections close.
    auto finish(std::chrono::milliseconds timeout) -> void;

private:
    struct Subscriber {
        uint64_t cursor = 0;
    };

    auto loop() -> void;
    // Sends what is waiting to every subscriber whose connection has room. True when every subscriber is caught up. A subscriber a batch
    // can't be sent to (its connection gone, or the batch refused) gets no more; LogStreamStopped says why, unless the connection was gone.
    auto pump() -> bool;
    // pump()'s loop over the subscribers, with the lock held; the subscribers a batch couldn't be sent to go into `failed`.
    auto pumpLocked(std::vector<std::pair<RpcServer::ConnectionId, RpcSendError>>& failed) -> bool;

    RpcServer& server;
    std::string process;
    std::mutex mutex; // guards subscribers; pump() runs on one thread at a time under it
    std::map<RpcServer::ConnectionId, Subscriber> subscribers;
    std::atomic<bool> running{true};
    std::thread thread;
};

} // namespace logging
