#include "rpcserver.h"

#include "profile.h"
#include "rpcframe.h"
#include "rpcsocket.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cerrno>
#include <cstring>
#include <format>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <tuple>
#include <unistd.h>

struct RpcServer::Connection {
    int fd = -1;
    RpcFrameReader reader;
    std::vector<std::byte> outgoing; // guarded by RpcServer::mutex
    size_t outgoingOffset = 0;
    bool closing = false;
    RpcClosed closingWhy; // why, once `closing`
};

namespace {

auto megabytes(size_t bytes) -> double {
    return (double) bytes / (1024.0 * 1024.0);
}

} // namespace

auto rpcSendFailureName(RpcSendFailure failure) -> const char* {
    switch (failure) {
        case RpcSendFailure::Gone:
            return "gone";
        case RpcSendFailure::TooLarge:
            return "tooLarge";
        case RpcSendFailure::QueueFull:
            return "queueFull";
    }
    return "";
}

auto rpcSendErrorText(const RpcSendError& error) -> std::string {
    switch (error.failure) {
        case RpcSendFailure::Gone:
            return "the connection is closed";
        case RpcSendFailure::TooLarge:
            return std::format("the message is {:.0f} MB, over the {:.0f} MB a connection may queue", megabytes(error.bytes), megabytes(RpcServer::maxQueuedBytes));
        case RpcSendFailure::QueueFull:
            return std::format("the client stopped reading: {:.1f} MB more would pass the {:.0f} MB a connection may queue; the connection is closed", megabytes(error.bytes), megabytes(RpcServer::maxQueuedBytes));
    }
    return "";
}

auto rpcCloseName(RpcClose reason) -> const char* {
    switch (reason) {
        case RpcClose::Peer:
            return "peer";
        case RpcClose::Stopped:
            return "stopped";
        case RpcClose::QueueFull:
            return "queueFull";
        case RpcClose::WriteFailed:
            return "writeFailed";
        case RpcClose::BadFrame:
            return "badFrame";
    }
    return "";
}

RpcServer::RpcServer() = default;

RpcServer::~RpcServer() {
    stop();
}

auto RpcServer::setRequestHandler(RequestHandler handler) -> void {
    requestHandler = std::move(handler);
}

auto RpcServer::setThreadName(std::string name) -> void {
    threadName = std::move(name);
}

auto RpcServer::setConnectionHandler(ConnectionHandler handler) -> void {
    connectionHandler = std::move(handler);
}

auto RpcServer::setDrainHandler(DrainHandler handler, size_t threshold) -> void {
    drainHandler = std::move(handler);
    drainThreshold = threshold;
}

auto RpcServer::counts() const -> Counts {
    Counts result;
    result.tooLarge = tooLarge.load();
    for (size_t i = 0; i < rpcCloseCount; i++) {
        result.closed[i] = closedCounts[i].load();
    }
    return result;
}

auto RpcServer::startWithoutListening() -> void {
    wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    running = true;
    ioThread = std::thread([this] { ioLoop(); });
}

auto RpcServer::connect(uint16_t port) -> std::expected<ConnectionId, std::string> {
    auto fd = rpc::connectLoopback(port);
    if (!fd) {
        return std::unexpected(fd.error());
    }
    rpc::setNonBlocking(*fd);
    ConnectionId id = 0;
    {
        std::lock_guard lock(mutex);
        id = nextConnectionId++;
        auto connection = std::make_unique<Connection>();
        connection->fd = *fd;
        connections[id] = std::move(connection);
    }
    if (connectionHandler) {
        connectionHandler(id, std::nullopt);
    }
    wake();
    return id;
}

auto RpcServer::queuedBytes(ConnectionId id) -> size_t {
    std::lock_guard lock(mutex);
    auto it = connections.find(id);
    if (it == connections.end()) {
        return 0;
    }
    return it->second->outgoing.size() - it->second->outgoingOffset;
}

auto RpcServer::start(uint16_t port) -> std::expected<uint16_t, std::string> {
    uint16_t bound = 0;
    auto fd = rpc::listenLoopback(port, bound);
    if (!fd) {
        return std::unexpected(fd.error());
    }
    listenFd = *fd;
    rpc::setNonBlocking(listenFd);
    wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    running = true;
    ioThread = std::thread([this] { ioLoop(); });
    return bound;
}

auto RpcServer::stop() -> void {
    if (!running.exchange(false)) {
        return;
    }
    wake();
    if (ioThread.joinable()) {
        ioThread.join();
    }
    std::vector<ConnectionId> ids;
    {
        std::lock_guard lock(mutex);
        for (const auto& [id, connection] : connections) {
            ids.push_back(id);
        }
    }
    for (auto id : ids) {
        closeConnection(id, RpcClosed{.reason = RpcClose::Stopped});
    }
    deliverFailedCalls();
    rpc::closeSocket(listenFd);
    rpc::closeSocket(wakeFd);
    listenFd = -1;
    wakeFd = -1;
}

auto RpcServer::wake() -> void {
    if (wakeFd >= 0) {
        uint64_t one = 1;
        // Fails only when the counter is full, and then the I/O thread is woken already.
        std::ignore = write(wakeFd, &one, sizeof(one));
    }
}

auto RpcServer::send(ConnectionId id, const rpc::Json& message, std::span<const std::byte> attachment) -> std::expected<void, RpcSendError> {
    auto bytes = encodeRpcFrame(message.dump(), attachment);
    std::optional<RpcSendError> refused;
    if (bytes.size() > maxQueuedBytes) {
        // One message larger than a connection may queue: no client is at fault, so the connection stays. An answer becomes an error, so
        // the call fails saying why instead of waiting for an answer that never comes.
        refused = RpcSendError{.failure = RpcSendFailure::TooLarge, .bytes = bytes.size()};
        tooLarge++;
        if (rpc::messageKind(message) != rpc::MessageKind::Response) {
            return std::unexpected(*refused);
        }
        bytes = encodeRpcFrame(rpc::makeError(message["id"], rpc::internalError, "the answer was not sent: " + rpcSendErrorText(*refused)).dump(), {});
    }
    {
        std::lock_guard lock(mutex);
        auto it = connections.find(id);
        if (it == connections.end() || it->second->closing) {
            return std::unexpected(RpcSendError{.failure = RpcSendFailure::Gone, .bytes = bytes.size()});
        }
        auto& connection = *it->second;
        auto queued = connection.outgoing.size() - connection.outgoingOffset;
        if (queued + bytes.size() > maxQueuedBytes) {
            // The client stopped reading; drop it rather than grow without bound.
            RpcSendError error{.failure = RpcSendFailure::QueueFull, .bytes = bytes.size()};
            connection.closing = true;
            connection.closingWhy = RpcClosed{.reason = RpcClose::QueueFull, .text = std::format("the client stopped reading: {:.0f} MB queued", megabytes(queued))};
            refused = error;
        } else {
            connection.outgoing.insert(connection.outgoing.end(), bytes.begin(), bytes.end());
        }
    }
    wake();
    if (refused) {
        return std::unexpected(*refused);
    }
    return {};
}

auto RpcServer::call(ConnectionId id, std::string_view method, const rpc::Json& params, ResponseHandler onResponse) -> void {
    int64_t callId = 0;
    {
        std::lock_guard lock(mutex);
        callId = nextCallId++;
        pendingCalls[{id, callId}] = std::move(onResponse);
    }
    auto sent = send(id, rpc::makeRequest(callId, method, params));
    if (sent) {
        return;
    }
    // Not sent: the handler runs with the reason, on the I/O thread as an answer would, unless the connection's close took it first.
    {
        std::lock_guard lock(mutex);
        auto it = pendingCalls.find({id, callId});
        if (it == pendingCalls.end()) {
            return;
        }
        failedCalls.emplace_back(std::move(it->second), std::format("{} was not sent: {}", method, rpcSendErrorText(sent.error())));
        pendingCalls.erase(it);
    }
    wake();
}

auto RpcServer::deliverFailedCalls() -> void {
    std::vector<std::pair<ResponseHandler, std::string>> failed;
    {
        std::lock_guard lock(mutex);
        failed.swap(failedCalls);
    }
    for (auto& [handler, text] : failed) {
        handler(rpc::makeError(nullptr, rpc::internalError, text), {});
    }
}

auto RpcServer::closeConnection(ConnectionId id, const RpcClosed& why) -> void {
    std::unique_ptr<Connection> connection;
    std::vector<ResponseHandler> orphaned;
    {
        std::lock_guard lock(mutex);
        auto it = connections.find(id);
        if (it == connections.end()) {
            return;
        }
        connection = std::move(it->second);
        connections.erase(it);
        for (auto call = pendingCalls.begin(); call != pendingCalls.end();) {
            if (call->first.first == id) {
                orphaned.push_back(std::move(call->second));
                call = pendingCalls.erase(call);
            } else {
                ++call;
            }
        }
    }
    rpc::closeSocket(connection->fd);
    closedCounts[(size_t) why.reason]++;
    for (auto& handler : orphaned) {
        handler(rpc::makeError(nullptr, rpc::internalError, "connection closed"), {});
    }
    if (connectionHandler) {
        connectionHandler(id, why);
    }
}

auto RpcServer::handleFrame(ConnectionId id, std::string json, std::vector<std::byte> attachment) -> void {
    auto message = rpc::Json::parse(json, nullptr, false);
    if (message.is_discarded()) {
        // A small answer: unsent only when the connection is gone or no longer read, and its close says so.
        std::ignore = send(id, rpc::makeError(nullptr, rpc::parseError, "invalid JSON"));
        return;
    }
    auto kind = rpc::messageKind(message);
    if (kind == rpc::MessageKind::Response) {
        ResponseHandler handler;
        {
            std::lock_guard lock(mutex);
            if (message["id"].is_number_integer()) {
                auto it = pendingCalls.find({id, message["id"].get<int64_t>()});
                if (it != pendingCalls.end()) {
                    handler = std::move(it->second);
                    pendingCalls.erase(it);
                }
            }
        }
        if (handler) {
            handler(message, std::move(attachment));
        }
        return;
    }
    if (kind == rpc::MessageKind::Invalid) {
        // A small answer, as above.
        std::ignore = send(id, rpc::makeError(message.contains("id") ? message["id"] : rpc::Json(), rpc::invalidRequest, "not a JSON-RPC request"));
        return;
    }
    if (requestHandler) {
        requestHandler(id, message, std::move(attachment));
    }
}

auto RpcServer::ioLoop() -> void {
    profile::registerThread(threadName.c_str());
    std::array<std::byte, 64 * 1024> readBuffer = {};
    while (running) {
        deliverFailedCalls();
        std::vector<pollfd> fds;
        std::vector<ConnectionId> ids;
        fds.push_back({.fd = listenFd, .events = POLLIN, .revents = 0});
        fds.push_back({.fd = wakeFd, .events = POLLIN, .revents = 0});
        std::vector<std::pair<ConnectionId, RpcClosed>> toClose;
        {
            std::lock_guard lock(mutex);
            for (const auto& [id, connection] : connections) {
                if (connection->closing) {
                    toClose.emplace_back(id, connection->closingWhy);
                    continue;
                }
                short events = POLLIN;
                if (connection->outgoingOffset < connection->outgoing.size()) {
                    events |= POLLOUT;
                }
                fds.push_back({.fd = connection->fd, .events = events, .revents = 0});
                ids.push_back(id);
            }
        }
        for (const auto& [id, why] : toClose) {
            closeConnection(id, why);
        }
        int polled = 0;
        {
            // Idle in slices, so an idle I/O thread has zones too (profile::idleSlice).
            PROFILE_ZONE_DETAIL("RpcPoll", Wait);
            polled = poll(fds.data(), (nfds_t) fds.size(), (int) profile::idleSlice.count());
        }
        if (polled < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if ((fds[1].revents & POLLIN) != 0) {
            uint64_t value = 0;
            // Only empties the counter: the wake itself is what mattered.
            std::ignore = read(wakeFd, &value, sizeof(value));
        }
        if ((fds[0].revents & POLLIN) != 0) {
            PROFILE_ZONE_DETAIL("RpcAccept", Io);
            while (true) {
                int fd = accept4(listenFd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
                if (fd < 0) {
                    break;
                }
                ConnectionId id = 0;
                {
                    std::lock_guard lock(mutex);
                    id = nextConnectionId++;
                    auto connection = std::make_unique<Connection>();
                    connection->fd = fd;
                    connections[id] = std::move(connection);
                }
                if (connectionHandler) {
                    connectionHandler(id, std::nullopt);
                }
            }
        }
        for (size_t i = 0; i < ids.size(); i++) {
            auto id = ids[i];
            auto revents = fds[i + 2].revents;
            if ((revents & POLLOUT) != 0) {
                PROFILE_ZONE_DETAIL("RpcSend", Io);
                bool drained = false;
                {
                    std::lock_guard lock(mutex);
                    auto it = connections.find(id);
                    if (it != connections.end()) {
                        auto& connection = *it->second;
                        auto pending = connection.outgoing.size() - connection.outgoingOffset;
                        auto written = ::send(connection.fd, connection.outgoing.data() + connection.outgoingOffset, pending, MSG_NOSIGNAL);
                        if (written > 0) {
                            connection.outgoingOffset += (size_t) written;
                            if (connection.outgoingOffset == connection.outgoing.size()) {
                                connection.outgoing.clear();
                                connection.outgoingOffset = 0;
                            }
                            drained = connection.outgoing.size() - connection.outgoingOffset <= drainThreshold;
                        } else if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                            connection.closing = true;
                            connection.closingWhy = RpcClosed{.reason = RpcClose::WriteFailed, .text = std::format("writing to the socket failed: {}", std::strerror(errno))};
                        }
                    }
                }
                // Outside the lock: the handler sends more.
                if (drained && drainHandler) {
                    drainHandler(id);
                }
            }
            if ((revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                continue;
            }
            PROFILE_ZONE_DETAIL("RpcReceive", Io);
            int fd = fds[i + 2].fd;
            auto received = recv(fd, readBuffer.data(), readBuffer.size(), 0);
            if (received == 0 || (received < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                closeConnection(id, RpcClosed{.reason = RpcClose::Peer});
                continue;
            }
            if (received < 0) {
                continue;
            }
            // Frames are parsed outside the lock: the reader belongs to the I/O thread.
            RpcFrameReader* reader = nullptr;
            {
                std::lock_guard lock(mutex);
                auto it = connections.find(id);
                if (it != connections.end()) {
                    reader = &it->second->reader;
                }
            }
            if (reader == nullptr) {
                continue;
            }
            reader->append(std::span(readBuffer.data(), (size_t) received));
            std::string error;
            while (auto frame = reader->next(error)) {
                handleFrame(id, std::move(frame->json), std::move(frame->attachment));
            }
            if (!error.empty()) {
                closeConnection(id, RpcClosed{.reason = RpcClose::BadFrame, .text = std::format("a frame couldn't be read: {}", error)});
            }
        }
    }
}
