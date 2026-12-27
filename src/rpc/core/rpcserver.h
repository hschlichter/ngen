#pragma once

#include "rpcprotocol.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

// Why send() didn't queue a message as given.
enum class RpcSendFailure : uint8_t {
    Gone,      // the connection is closed or closing; nothing was queued
    TooLarge,  // the message is over maxQueuedBytes: an answer was replaced by an error saying its size, anything else wasn't queued
    QueueFull, // the client stopped reading and its queue would pass maxQueuedBytes; the connection is being closed
};

struct RpcSendError {
    RpcSendFailure failure = RpcSendFailure::Gone;
    size_t bytes = 0; // the message's size as a frame
};

auto rpcSendFailureName(RpcSendFailure failure) -> const char*;
// What happened, in words: "the message is 579 MB, over the 256 MB a connection may queue".
auto rpcSendErrorText(const RpcSendError& error) -> std::string;

// Why a connection closed.
enum class RpcClose : uint8_t {
    Peer,        // the other end closed it, or reading from it failed
    Stopped,     // this server stopped
    QueueFull,   // the client stopped reading and its queue passed maxQueuedBytes
    WriteFailed, // writing to the socket failed
    BadFrame,    // a frame from the other end couldn't be read
};
inline constexpr size_t rpcCloseCount = 5;

struct RpcClosed {
    RpcClose reason = RpcClose::Peer;
    std::string text; // what happened, in words; empty for Peer and Stopped
};

auto rpcCloseName(RpcClose reason) -> const char*;

// An RPC endpoint with its own I/O thread: it listens, opens connections to other endpoints, or both.
//
// The I/O thread accepts connections, reads frames and hands every incoming request and
// notification to the request handler, on the I/O thread. Outgoing connections from connect()
// are served by the same thread and behave like accepted ones. Anything may call send() or
// call() from any thread; those only queue bytes and wake the I/O thread, so a caller never
// blocks on a slow client.
//
// send() says what became of a message: a client that stops reading is dropped once its queue
// passes maxQueuedBytes, and one message larger than that is never queued (an answer is replaced
// by an error saying its size, so the call fails and the connection stays). A connection the
// server closes on its own says why to the connection handler.
class RpcServer {
public:
    using ConnectionId = uint32_t;
    using RequestHandler = std::function<void(ConnectionId connection, const rpc::Json& message, std::vector<std::byte> attachment)>;
    // `closed` is empty when the connection opened, and says why when it closed.
    using ConnectionHandler = std::function<void(ConnectionId connection, const std::optional<RpcClosed>& closed)>;
    using ResponseHandler = std::function<void(const rpc::Json& response, std::vector<std::byte> attachment)>;
    using DrainHandler = std::function<void(ConnectionId connection)>;

    static constexpr size_t maxQueuedBytes = 256ull * 1024 * 1024;

    // What the server counted since it started.
    struct Counts {
        uint64_t tooLarge = 0;                           // messages send() refused as too large
        std::array<uint64_t, rpcCloseCount> closed = {}; // connections closed, by RpcClose
    };

    RpcServer();
    RpcServer(const RpcServer&) = delete;
    auto operator=(const RpcServer&) -> RpcServer& = delete;
    ~RpcServer();

    // Handlers and the thread name must be set before start().
    auto setRequestHandler(RequestHandler handler) -> void;
    // The I/O thread's name in the profiler and Tracy ("RPC I/O" unless set).
    auto setThreadName(std::string name) -> void;
    auto setConnectionHandler(ConnectionHandler handler) -> void;
    // Called on the I/O thread after bytes were written to a connection whose queue is then at or
    // below `threshold` bytes. A sender that paces itself sends more from here.
    auto setDrainHandler(DrainHandler handler, size_t threshold) -> void;
    // Listens on 127.0.0.1:port (0 = any) and starts the I/O thread. Returns the bound port.
    auto start(uint16_t port) -> std::expected<uint16_t, std::string>;
    // Starts the I/O thread without a listening socket, for an endpoint that only connects out.
    auto startWithoutListening() -> void;
    // Connects to 127.0.0.1:port. The connection handler runs for it as for an accepted one.
    auto connect(uint16_t port) -> std::expected<ConnectionId, std::string>;
    auto stop() -> void;

    // Queues a message on a connection, or says why it didn't (RpcSendFailure).
    auto send(ConnectionId connection, const rpc::Json& message, std::span<const std::byte> attachment = {}) -> std::expected<void, RpcSendError>;
    // Sends a request to a connected peer. onResponse runs once, on the I/O thread: with the answer
    // when it arrives, or with an error response when the request couldn't be sent (its text says
    // why) or the connection closes first.
    auto call(ConnectionId connection, std::string_view method, const rpc::Json& params, ResponseHandler onResponse) -> void;
    // Bytes queued on a connection and not yet written; 0 if the connection is gone.
    auto queuedBytes(ConnectionId connection) -> size_t;
    auto counts() const -> Counts;

private:
    struct Connection;

    auto ioLoop() -> void;
    auto wake() -> void;
    auto closeConnection(ConnectionId id, const RpcClosed& why) -> void;
    auto handleFrame(ConnectionId id, std::string json, std::vector<std::byte> attachment) -> void;
    // Runs the handlers of calls whose request couldn't be sent, with their errors; on the I/O thread, and at stop().
    auto deliverFailedCalls() -> void;

    RequestHandler requestHandler;
    ConnectionHandler connectionHandler;
    DrainHandler drainHandler;
    size_t drainThreshold = 0;
    std::string threadName = "RPC I/O";
    int listenFd = -1;
    int wakeFd = -1;
    std::atomic<bool> running{false};
    std::thread ioThread;
    std::atomic<uint64_t> tooLarge{0};
    std::array<std::atomic<uint64_t>, rpcCloseCount> closedCounts = {};

    std::mutex mutex; // guards connections' outgoing queues, pendingCalls, failedCalls and nextCallId
    std::unordered_map<ConnectionId, std::unique_ptr<Connection>> connections;
    ConnectionId nextConnectionId = 1;
    std::map<std::pair<ConnectionId, int64_t>, ResponseHandler> pendingCalls;
    std::vector<std::pair<ResponseHandler, std::string>> failedCalls; // a handler and the error it runs with
    int64_t nextCallId = 1;
};
