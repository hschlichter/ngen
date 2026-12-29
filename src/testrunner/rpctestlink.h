#pragma once

#include "rpcserver.h"
#include "testrun.h"

#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// A TestLink over a connection of its own to a view's endpoint, for ngen-test: calls go out on an RpcServer that only connects out, and the
// view's log is subscribed to from the connection on. Answers and log batches arrive on its I/O thread and wait for poll(), on the thread
// that runs the tests.
class RpcTestLink : public TestLink {
public:
    RpcTestLink();
    RpcTestLink(const RpcTestLink&) = delete;
    auto operator=(const RpcTestLink&) -> RpcTestLink& = delete;
    ~RpcTestLink() override;

    // Connects to the endpoint on 127.0.0.1:port and subscribes to its log from now on.
    auto connect(uint16_t port) -> std::expected<void, std::string>;
    // False once the connection closed (the view ended): calls then fail.
    auto connected() const -> bool;
    // Gives the answers that arrived to their callbacks, on this thread.
    auto poll() -> void;

    auto call(const std::string& method, const nlohmann::json& params, Answered answered) -> void override;
    // view.scene.open, which answers once the scene is ready.
    auto openScene(const std::string& sceneId, const std::string& camera, Answered answered) -> void override;
    auto takeLog() -> std::vector<nlohmann::json> override;

private:
    mutable std::mutex mutex;
    std::optional<RpcServer::ConnectionId> connection;
    std::vector<std::function<void()>> answers;
    std::vector<nlohmann::json> log;
    // Last member: stopped first in the destructor, so no answer arrives while the rest is torn down.
    RpcServer rpc;
};
