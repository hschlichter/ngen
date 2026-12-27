#include "rpctopics.h"

#include "log.h"
#include "rpclog.h"

#include <nlohmann/json.hpp>

#include <format>
#include <vector>

namespace {

auto topicsJson(const std::set<std::string>& topics) -> rpc::Json {
    auto out = rpc::Json::array();
    for (const auto& topic : topics) {
        out.push_back(topic);
    }
    return out;
}

} // namespace

RpcTopics::RpcTopics(RpcServer& rpcServer) : server(rpcServer) {
}

auto RpcTopics::handle(RpcServer::ConnectionId connection, const rpc::Json& message) -> bool {
    if (rpc::messageKind(message) != rpc::MessageKind::Request) {
        return false;
    }
    const auto& method = message["method"];
    if (method != "rpc.subscribe" && method != "rpc.unsubscribe" && method != "rpc.subscriptions") {
        return false;
    }
    const auto& id = message["id"];
    auto answer = [&](const rpc::Json& reply) {
        auto sent = server.send(connection, reply);
        if (!sent) {
            logNotSent("Engine", "rpc", connection, std::format("the answer to {}", method.get<std::string>()), sent.error());
        }
    };
    if (method == "rpc.subscriptions") {
        answer(rpc::makeResult(id, json()));
        return true;
    }
    auto params = message.contains("params") && message["params"].is_object() ? message["params"] : rpc::Json::object();
    std::vector<std::string> asked;
    if (params.contains("topics")) {
        if (!params["topics"].is_array()) {
            answer(rpc::makeError(id, rpc::invalidParams, "topics must be an array of strings"));
            return true;
        }
        for (const auto& topic : params["topics"]) {
            if (!topic.is_string() || topic.get<std::string>().empty()) {
                answer(rpc::makeError(id, rpc::invalidParams, "topics must be an array of strings"));
                return true;
            }
            asked.push_back(topic.get<std::string>());
        }
    } else if (method == "rpc.subscribe") {
        answer(rpc::makeError(id, rpc::invalidParams, "rpc.subscribe needs topics"));
        return true;
    }
    rpc::Json topics;
    {
        std::lock_guard lock(mutex);
        auto& held = subscribers[connection];
        if (method == "rpc.subscribe") {
            held.insert(asked.begin(), asked.end());
        } else if (params.contains("topics")) {
            for (const auto& topic : asked) {
                held.erase(topic);
            }
        } else {
            held.clear();
        }
        topics = topicsJson(held);
        if (held.empty()) {
            subscribers.erase(connection);
        }
    }
    answer(rpc::makeResult(id, {{"topics", topics}}));
    LOG_EVENT("Engine", method == "rpc.subscribe" ? "RpcSubscribed" : "RpcUnsubscribed", "rpc")
        .text(std::format("rpc: connection {} {} to {}", connection, method == "rpc.subscribe" ? "subscribed" : "unsubscribed", topics.dump()))
        .field("connection", (int64_t) connection);
    return true;
}

auto RpcTopics::disconnected(RpcServer::ConnectionId connection) -> void {
    std::lock_guard lock(mutex);
    subscribers.erase(connection);
}

auto RpcTopics::publish(const std::string& topic, const rpc::Json& params) -> size_t {
    std::vector<RpcServer::ConnectionId> to;
    {
        std::lock_guard lock(mutex);
        for (const auto& [connection, topics] : subscribers) {
            if (topics.contains(topic)) {
                to.push_back(connection);
            }
        }
        published[topic] += to.size();
    }
    if (to.empty()) {
        return 0;
    }
    auto notification = rpc::makeNotification(topic, params);
    for (auto connection : to) {
        auto sent = server.send(connection, notification);
        if (!sent) {
            logNotSent("Engine", "rpc", connection, std::format("a {} notification", topic), sent.error());
        }
    }
    return to.size();
}

auto RpcTopics::json() const -> rpc::Json {
    std::lock_guard lock(mutex);
    auto connections = rpc::Json::array();
    for (const auto& [connection, topics] : subscribers) {
        connections.push_back({{"connection", connection}, {"topics", topicsJson(topics)}});
    }
    auto counts = rpc::Json::object();
    for (const auto& [topic, count] : published) {
        counts[topic] = count;
    }
    return {{"connections", connections}, {"published", counts}};
}
