#pragma once

#include "rpcserver.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>

// Topics a connection subscribes to: an endpoint's notifications of what changed by its process's own hand, sent only to those who asked.
// A client calls rpc.subscribe {topics} and then receives each topic's notifications (method: the topic, params: what changed) until it calls
// rpc.unsubscribe or its connection closes. The endpoint answers these on the I/O thread, as it answers log.subscribe (src/rpc/README.md).
class RpcTopics {
public:
    explicit RpcTopics(RpcServer& server);
    RpcTopics(const RpcTopics&) = delete;
    auto operator=(const RpcTopics&) -> RpcTopics& = delete;

    // Answers rpc.subscribe, rpc.unsubscribe and rpc.subscriptions, on whatever thread the message arrived; false for any other message.
    auto handle(RpcServer::ConnectionId connection, const rpc::Json& message) -> bool;
    auto disconnected(RpcServer::ConnectionId connection) -> void;
    // Sends a topic's notification to every connection subscribed to it, from any thread; how many it went to.
    auto publish(const std::string& topic, const rpc::Json& params) -> size_t;
    // What rpc.subscriptions answers: {connections: [{connection, topics}], published: {topic: count}}.
    auto json() const -> rpc::Json;

private:
    RpcServer& server;
    mutable std::mutex mutex; // guards subscribers and published
    std::map<RpcServer::ConnectionId, std::set<std::string>> subscribers;
    std::map<std::string, uint64_t> published; // notifications sent per topic, each subscriber counted
};
