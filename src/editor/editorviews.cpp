#include "editorviews.h"

#include "editorsession.h"
#include "log.h"

#include <nlohmann/json.hpp>

#include <format>

EditorViews::EditorViews() {
    // Views don't send requests on these connections: they call the editor on connections of their own.
    rpc.setRequestHandler([](RpcServer::ConnectionId, const rpc::Json&, std::vector<std::byte>) {});
    rpc.setConnectionHandler([this](RpcServer::ConnectionId connection, bool connected) {
        if (connected) {
            return;
        }
        std::lock_guard lock(mutex);
        for (auto it = links.begin(); it != links.end(); ++it) {
            if (it->second.connection == connection) {
                LOG_EVENT("Editor", "ViewDetached", "editor")
                    .text(std::format("view pid {} detached", it->first))
                    .field("pid", (int64_t) it->first);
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

auto EditorViews::attach(int pid, uint16_t port, const std::string& selection) -> std::optional<std::string> {
    auto connection = rpc.connect(port);
    if (!connection) {
        LOG_WARNING("Editor", "ViewUnreachable", "editor").text(std::format("view pid {} can't be reached on port {}: {}", pid, port, connection.error()));
        return std::format("cannot reach the view on port {}: {}", port, connection.error());
    }
    {
        std::lock_guard lock(mutex);
        links[pid] = Link{
            .connection = *connection,
            .view = {.pid = pid, .port = port, .attached = true, .selectionsSent = 1},
        };
    }
    LOG_EVENT("Editor", "ViewAttached", "editor").text(std::format("view pid {} attached on port {}", pid, port)).field("pid", (int64_t) pid).field("port", (int64_t) port);
    sendSelection(*connection, selection);
    return std::nullopt;
}

auto EditorViews::update(EditorSession& session) -> void {
    auto previews = session.takePreviews();
    if (!previews.empty()) {
        std::vector<RpcServer::ConnectionId> attached;
        {
            std::lock_guard lock(mutex);
            for (auto& [pid, link] : links) {
                attached.push_back(link.connection);
                link.view.previewsSent += previews.size();
            }
        }
        for (const auto& [path, local] : previews) {
            auto matrix = rpc::Json::array();
            for (int c = 0; c < 4; c++) {
                for (int r = 0; r < 4; r++) {
                    matrix.push_back(local[c][r]);
                }
            }
            for (auto connection : attached) {
                rpc.call(connection, "view.editor.preview", {{"prim", path}, {"matrix", matrix}}, [path](const rpc::Json& response, std::vector<std::byte>) {
                    if (response.contains("error")) {
                        LOG_WARNING("Editor", "ViewPreviewFailed", path).text(std::format("a view didn't take the preview of {}: {}", path, response["error"].value("message", std::string("no reason given"))));
                    }
                });
            }
        }
    }
    if (session.selectionRevision() == sentRevision) {
        return;
    }
    sentRevision = session.selectionRevision();
    std::vector<RpcServer::ConnectionId> attached;
    {
        std::lock_guard lock(mutex);
        for (auto& [pid, link] : links) {
            attached.push_back(link.connection);
            link.view.selectionsSent++;
        }
    }
    for (auto connection : attached) {
        sendSelection(connection, session.selection());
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
    return links.contains(pid);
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
    rpc.call(connection, "view.editor.select", {{"prim", prim}}, [prim](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Editor", "ViewSelectFailed", "editor").text(std::format("a view didn't take the selection {}: {}", prim, response["error"].value("message", std::string("no reason given"))));
        }
    });
}
