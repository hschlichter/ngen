#include "rpctestlink.h"

#include "log.h"

#include <format>

using Json = nlohmann::json;

namespace {

// An error answer's message: the call failed in the view, or the connection did.
auto errorOf(const Json& response) -> std::string {
    if (response.contains("error") && response["error"].is_object()) {
        return response["error"].value("message", std::string("no message"));
    }
    return std::string("no result");
}

} // namespace

RpcTestLink::RpcTestLink() {
    rpc.setThreadName("Test Link");
    rpc.setRequestHandler([this](RpcServer::ConnectionId, const Json& message, std::vector<std::byte>) {
        if (rpc::messageKind(message) != rpc::MessageKind::Notification || message["method"] != "log.events" || !message.contains("params")) {
            return;
        }
        std::lock_guard lock(mutex);
        for (const auto& event : message["params"].value("events", Json::array())) {
            log.push_back(event);
        }
    });
    rpc.setConnectionHandler([this](RpcServer::ConnectionId closedConnection, const std::optional<RpcClosed>& closed) {
        if (!closed) {
            return;
        }
        std::lock_guard lock(mutex);
        if (connection == closedConnection) {
            connection.reset();
        }
    });
    rpc.startWithoutListening();
}

RpcTestLink::~RpcTestLink() {
    rpc.stop();
}

auto RpcTestLink::connect(uint16_t port) -> std::expected<void, std::string> {
    auto opened = rpc.connect(port);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    {
        std::lock_guard lock(mutex);
        connection = *opened;
    }
    // From now: what the view logged before belongs to no test of this link.
    rpc.call(*opened, "log.subscribe", {{"since_ns", logging::now()}}, [](const Json&, std::vector<std::byte>) {});
    return {};
}

auto RpcTestLink::connected() const -> bool {
    std::lock_guard lock(mutex);
    return connection.has_value();
}

auto RpcTestLink::poll() -> void {
    std::vector<std::function<void()>> taken;
    {
        std::lock_guard lock(mutex);
        taken.swap(answers);
    }
    for (const auto& answered : taken) {
        answered();
    }
}

auto RpcTestLink::call(const std::string& method, const Json& params, Answered answered) -> void {
    std::optional<RpcServer::ConnectionId> to;
    {
        std::lock_guard lock(mutex);
        to = connection;
        if (!to) {
            answers.push_back([answered, method] { answered(std::unexpected(std::format("{}: the view's connection is closed", method))); });
            return;
        }
    }
    rpc.call(*to, method, params, [this, answered](const Json& response, std::vector<std::byte>) {
        Answer answer = response.contains("result") ? Answer(response["result"]) : Answer(std::unexpected(errorOf(response)));
        std::lock_guard lock(mutex);
        answers.push_back([answered, answer = std::move(answer)] { answered(answer); });
    });
}

auto RpcTestLink::openScene(const std::string& sceneId, const std::string& camera, Answered answered) -> void {
    auto params = Json{{"scene", sceneId}};
    if (!camera.empty()) {
        params["camera"] = camera;
    }
    call("view.scene.open", params, std::move(answered));
}

auto RpcTestLink::takeLog() -> std::vector<Json> {
    std::lock_guard lock(mutex);
    std::vector<Json> taken;
    taken.swap(log);
    return taken;
}
