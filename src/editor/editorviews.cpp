#include "editorviews.h"

#include "editorsession.h"
#include "log.h"

#include <nlohmann/json.hpp>

#include <format>
#include <utility>

namespace {

auto matrixJson(const glm::mat4& local) -> rpc::Json {
    auto matrix = rpc::Json::array();
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            matrix.push_back(local[c][r]);
        }
    }
    return matrix;
}

auto matrixFrom(const rpc::Json& matrix) -> std::optional<glm::mat4> {
    if (!matrix.is_array() || matrix.size() != 16) {
        return std::nullopt;
    }
    glm::mat4 local(1.0f);
    for (int i = 0; i < 16; i++) {
        if (!matrix[i].is_number()) {
            return std::nullopt;
        }
        local[i / 4][i % 4] = matrix[i].get<float>();
    }
    return local;
}

} // namespace

EditorViews::EditorViews() {
    // The views' notifications (their topics) arrive here, on the I/O thread: queued for update().
    rpc.setRequestHandler([this](RpcServer::ConnectionId connection, const rpc::Json& message, std::vector<std::byte>) {
        if (rpc::messageKind(message) != rpc::MessageKind::Notification) {
            return;
        }
        std::lock_guard lock(mutex);
        for (const auto& [pid, link] : links) {
            if (link.connection == connection) {
                notices.push_back({.pid = pid, .topic = message["method"].get<std::string>(), .params = message.value("params", rpc::Json::object())});
                return;
            }
        }
    });
    rpc.setConnectionHandler([this](RpcServer::ConnectionId connection, const std::optional<RpcClosed>& closed) {
        if (!closed) {
            return;
        }
        std::lock_guard lock(mutex);
        for (auto it = links.begin(); it != links.end(); ++it) {
            if (it->second.connection == connection) {
                LOG_EVENT("Editor", "ViewDetached", "editor")
                    .text(closed->text.empty() ? std::format("view pid {} detached", it->first) : std::format("view pid {} detached: {}", it->first, closed->text))
                    .field("pid", (int64_t) it->first)
                    .field("reason", rpcCloseName(closed->reason));
                links.erase(it);
                return;
            }
        }
    });
    rpc.startWithoutListening();
}

EditorViews::~EditorViews() {
    rpc.stop();
}

auto EditorViews::connect(int pid, uint16_t port) -> std::optional<std::string> {
    auto connection = rpc.connect(port);
    if (!connection) {
        LOG_WARNING("Editor", "ViewUnreachable", "editor").text(std::format("view pid {} can't be reached on port {}: {}", pid, port, connection.error()));
        return std::format("cannot reach the view on port {}: {}", port, connection.error());
    }
    {
        std::lock_guard lock(mutex);
        links[pid] = Link{
            .connection = *connection,
            .view = {.pid = pid, .port = port},
        };
    }
    LOG_EVENT("Editor", "ViewConnected", "editor").text(std::format("connected to view pid {} on port {}", pid, port)).field("pid", (int64_t) pid).field("port", (int64_t) port);
    rpc::Json topics = rpc::Json::array({"view.selection.changed", "view.gizmo.released"});
    rpc.call(*connection, "rpc.subscribe", {{"topics", topics}}, [this, pid, to = *connection](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Editor", "ViewSubscribeFailed", "editor")
                .text(std::format("view pid {} didn't take the subscription: {}", pid, response["error"].value("message", std::string("no reason given"))))
                .field("pid", (int64_t) pid);
            return;
        }
        {
            std::lock_guard lock(mutex);
            auto found = links.find(pid);
            if (found == links.end() || found->second.connection != to) {
                return;
            }
            found->second.view.attached = true;
        }
        LOG_EVENT("Editor", "ViewSubscribed", "editor")
            .text(std::format("view pid {} tells the editor its selections and gizmo releases", pid))
            .field("pid", (int64_t) pid);
    });
    return std::nullopt;
}

auto EditorViews::connected(int pid) const -> bool {
    std::lock_guard lock(mutex);
    return links.contains(pid);
}

auto EditorViews::update(EditorSession& session) -> void {
    std::vector<Notice> taken;
    {
        std::lock_guard lock(mutex);
        taken = std::exchange(notices, {});
    }
    for (const auto& notice : taken) {
        auto prim = notice.params.value("prim", std::string());
        if (notice.topic == "view.selection.changed") {
            {
                std::lock_guard lock(mutex);
                if (auto found = links.find(notice.pid); found != links.end()) {
                    found->second.view.selectionsReceived++;
                }
            }
            if (prim == session.selection()) {
                continue;
            }
            if (auto error = session.select(prim)) {
                LOG_WARNING("Editor", "ViewSelectionRefused", prim.empty() ? "(none)" : prim).text(std::format("view pid {} selected {}: {}", notice.pid, prim, *error)).field("pid", (int64_t) notice.pid);
                continue;
            }
            // The view has it: only the others are told. A selection the session moved to an editable ancestor goes back to it too.
            std::lock_guard lock(mutex);
            if (auto found = links.find(notice.pid); found != links.end() && session.selection() == prim) {
                found->second.sentRevision = session.selectionRevision();
            }
        } else if (notice.topic == "view.gizmo.released") {
            {
                std::lock_guard lock(mutex);
                if (auto found = links.find(notice.pid); found != links.end()) {
                    found->second.view.releasesReceived++;
                }
            }
            auto local = matrixFrom(notice.params.value("matrix", rpc::Json()));
            if (!local || prim.empty()) {
                LOG_WARNING("Editor", "ViewReleaseInvalid", "editor").text(std::format("view pid {} released a gizmo with no prim or no 16-number matrix", notice.pid)).field("pid", (int64_t) notice.pid);
                continue;
            }
            if (auto error = session.setTransform(prim, *local)) {
                LOG_WARNING("Editor", "ViewReleaseRefused", prim).text(std::format("view pid {} moved {}, which isn't authored: {}", notice.pid, prim, *error)).field("pid", (int64_t) notice.pid);
            }
        }
    }
    auto previews = session.takePreviews();
    std::vector<std::pair<RpcServer::ConnectionId, bool>> attached; // and whether it is due the selection
    {
        std::lock_guard lock(mutex);
        for (auto& [pid, link] : links) {
            bool due = link.sentRevision != session.selectionRevision();
            link.sentRevision = session.selectionRevision();
            if (due) {
                link.view.selectionsSent++;
            }
            link.view.previewsSent += previews.size();
            attached.emplace_back(link.connection, due);
        }
    }
    for (const auto& [path, local] : previews) {
        auto matrix = matrixJson(local);
        for (const auto& [connection, due] : attached) {
            rpc.call(connection, "view.setLocalTransform", {{"prim", path}, {"matrix", matrix}}, [path](const rpc::Json& response, std::vector<std::byte>) {
                if (response.contains("error")) {
                    LOG_WARNING("Editor", "ViewPreviewFailed", path).text(std::format("a view didn't take the preview of {}: {}", path, response["error"].value("message", std::string("no reason given"))));
                }
            });
        }
    }
    for (const auto& [connection, due] : attached) {
        if (due) {
            sendSelection(connection, session.selection());
        }
    }
}

auto EditorViews::views() const -> std::vector<View> {
    std::lock_guard lock(mutex);
    std::vector<View> out;
    for (const auto& [pid, link] : links) {
        out.push_back(link.view);
    }
    return out;
}

auto EditorViews::attached(int pid) const -> bool {
    std::lock_guard lock(mutex);
    auto found = links.find(pid);
    return found != links.end() && found->second.view.attached;
}

auto EditorViews::call(int pid, const std::string& method, const rpc::Json& params) -> bool {
    RpcServer::ConnectionId connection = 0;
    {
        std::lock_guard lock(mutex);
        auto found = links.find(pid);
        if (found == links.end()) {
            return false;
        }
        connection = found->second.connection;
    }
    rpc.call(connection, method, params, [method, pid](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Editor", "ViewCallFailed", method)
                .text(std::format("view pid {}: {} failed: {}", pid, method, response["error"].value("message", std::string("no reason given"))))
                .field("pid", (int64_t) pid);
        }
    });
    return true;
}

auto EditorViews::request(int pid, const std::string& method, const rpc::Json& params, Answer done) -> bool {
    RpcServer::ConnectionId connection = 0;
    {
        std::lock_guard lock(mutex);
        auto found = links.find(pid);
        if (found == links.end()) {
            return false;
        }
        connection = found->second.connection;
    }
    rpc.call(connection, method, params, [done = std::move(done)](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            done(nullptr, response["error"].value("message", std::string("no reason given")));
            return;
        }
        done(response.value("result", rpc::Json()), std::string());
    });
    return true;
}

auto EditorViews::sendSelection(RpcServer::ConnectionId connection, const std::string& prim) -> void {
    // A prim the view doesn't draw (a Scope, a material) deselects there.
    rpc.call(connection, "view.select", {{"prim", prim}, {"ifDrawn", true}}, [prim](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Editor", "ViewSelectFailed", "editor").text(std::format("a view didn't take the selection {}: {}", prim, response["error"].value("message", std::string("no reason given"))));
        }
    });
}
