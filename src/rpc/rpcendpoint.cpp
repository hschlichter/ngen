#include "rpcendpoint.h"

#include "log.h"
#include "rpcdiscovery.h"
#include "rpclog.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <format>
#include <unistd.h>

namespace {

auto nowNs() -> int64_t {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

struct RpcEndpoint::Queued {
    RpcServer::ConnectionId connection = 0;
    rpc::Json message;
    std::vector<std::byte> attachment;
};

RpcEndpoint::RpcEndpoint() = default;

RpcEndpoint::~RpcEndpoint() {
    stop();
}

auto RpcEndpoint::start(const RpcRegistry* methods, std::string endpointKind, std::string label) -> bool {
    registry = methods;
    kind = std::move(endpointKind);
    server = std::make_unique<RpcServer>();
    logStream = std::make_unique<logging::LogStream>(*server, std::format("{}:{}", kind, getpid()));
    topics = std::make_unique<RpcTopics>(*server);
    server->setRequestHandler([this](RpcServer::ConnectionId connection, const rpc::Json& message, std::vector<std::byte> attachment) {
        if (logStream->handle(connection, message)) {
            return;
        }
        if (topics->handle(connection, message)) {
            return;
        }
        {
            std::lock_guard lock(queueMutex);
            queue.push_back(std::make_unique<Queued>(Queued{.connection = connection, .message = message, .attachment = std::move(attachment)}));
        }
        if (onQueued) {
            onQueued();
        }
    });
    server->setConnectionHandler([this](RpcServer::ConnectionId connection, const std::optional<RpcClosed>& closed) {
        if (!closed) {
            LOG_EVENT("Engine", "RpcConnected", kind).text(std::format("rpc: connection {} opened", connection)).field("connection", (int64_t) connection);
            return;
        }
        logStream->disconnected(connection);
        topics->disconnected(connection);
        logDisconnected("Engine", kind, connection, *closed);
    });
    auto port = server->start(0);
    if (!port) {
        LOG_ERROR("Engine", "RpcListenFailed", kind).text(std::format("rpc: cannot listen: {}", port.error()));
        logStream.reset();
        topics.reset();
        server.reset();
        return false;
    }
    boundPort = *port;
    RpcEndpointInfo info = {
        .kind = kind,
        .pid = (int) getpid(),
        .port = boundPort,
        .label = std::move(label),
        .protocol = rpc::protocolVersion,
        .startedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(),
    };
    auto file = writeRpcEndpoint(info);
    if (!file) {
        LOG_ERROR("Engine", "RpcDiscoveryFailed", kind).text(std::format("rpc: {}", file.error()));
    } else {
        discoveryFile = *file;
    }
    LOG_EVENT("Engine", "RpcListening", kind)
        .text(std::format("rpc: listening on 127.0.0.1:{}", boundPort))
        .field("port", (int64_t) boundPort)
        .field("discovery", discoveryFile.string());
    return true;
}

auto RpcEndpoint::finishLog(std::chrono::milliseconds timeout) -> void {
    if (logStream) {
        logStream->finish(timeout);
    }
}

auto RpcEndpoint::publish(const std::string& topic, const rpc::Json& params) -> size_t {
    if (!topics) {
        return 0;
    }
    return topics->publish(topic, params);
}

auto RpcEndpoint::stop() -> void {
    // The server stops first (its connection handler still reaches the log stream and the topics as connections close); they go before
    // the server object they send on.
    if (server) {
        server->stop();
    }
    logStream.reset();
    topics.reset();
    server.reset();
    if (!discoveryFile.empty()) {
        removeRpcEndpoint(discoveryFile);
        discoveryFile.clear();
    }
}

auto RpcEndpoint::setOnQueued(std::function<void()> callback) -> void {
    onQueued = std::move(callback);
}

auto RpcEndpoint::drain() -> RpcDrained {
    auto drainStart = nowNs();
    RpcDrained drained;
    while (true) {
        std::unique_ptr<Queued> queued;
        {
            std::lock_guard lock(queueMutex);
            if (queue.empty()) {
                return drained;
            }
            queued = std::move(queue.front());
            queue.pop_front();
        }
        auto& call = *queued;
        auto method = call.message["method"].get<std::string>();
        auto params = call.message.contains("params") ? call.message["params"] : rpc::Json::object();
        bool notification = !call.message.contains("id") || call.message["id"].is_null();
        auto id = notification ? rpc::Json() : call.message["id"];
        auto* srv = server.get();
        auto connection = call.connection;
        RpcResponder responder([srv, connection, id, notification, method](const RpcReply& reply) {
            if (!reply.ok) {
                LOG_WARNING("Engine", "RpcCallFailed", method).text(reply.message).field("code", (int64_t) reply.code);
            }
            if (notification || srv == nullptr) {
                return;
            }
            auto sent = reply.ok ? srv->send(connection, rpc::makeResult(id, *reply.result), reply.attachment) : srv->send(connection, rpc::makeError(id, reply.code, reply.message));
            if (!sent) {
                logNotSent("Engine", method, connection, std::format("the answer to {}", method), sent.error());
            }
        });
        drained.calls++;
        const auto* desc = registry->find(method);
        if (desc == nullptr || !desc->reads) {
            drained.changes++;
        }
        registry->invoke(method, params, responder);
        if (nowNs() - drainStart > drainBudgetNs) {
            std::lock_guard lock(queueMutex);
            drained.left = queue.size();
            return drained;
        }
    }
}

auto RpcEndpoint::drainWoken() -> RpcDrained {
    auto start = nowNs();
    RpcDrained total;
    while (true) {
        auto drained = drain();
        total.calls += drained.calls;
        total.changes += drained.changes;
        total.left = drained.left;
        // Reads that keep coming as fast as they are answered stop here too: the caller wakes itself for the rest, after it has seen to
        // its input and its deadline.
        if (total.changes > 0 || drained.left == 0 || nowNs() - start > wokenBudgetNs) {
            return total;
        }
    }
}
