#include "rpclog.h"

#include "log.h"

#include <format>

auto logDisconnected(std::string_view category, std::string_view name, RpcServer::ConnectionId connection, const RpcClosed& closed) -> void {
    if (closed.reason == RpcClose::Peer || closed.reason == RpcClose::Stopped) {
        LOG_EVENT(category, "RpcDisconnected", name)
            .text(std::format("rpc: connection {} closed{}", connection, closed.reason == RpcClose::Stopped ? " (stopping)" : ""))
            .field("connection", (int64_t) connection)
            .field("reason", rpcCloseName(closed.reason));
        return;
    }
    LOG_WARNING(category, "RpcDisconnected", name)
        .text(std::format("rpc: connection {} closed by this end: {}", connection, closed.text))
        .field("connection", (int64_t) connection)
        .field("reason", rpcCloseName(closed.reason));
}

auto logNotSent(std::string_view category, std::string_view name, RpcServer::ConnectionId connection, std::string_view what, const RpcSendError& error) -> void {
    if (error.failure == RpcSendFailure::Gone) {
        return;
    }
    LOG_WARNING(category, "RpcNotSent", name)
        .text(std::format("rpc: connection {}: {} was not sent: {}", connection, what, rpcSendErrorText(error)))
        .field("connection", (int64_t) connection)
        .field("failure", rpcSendFailureName(error.failure))
        .field("bytes", (int64_t) error.bytes);
}
