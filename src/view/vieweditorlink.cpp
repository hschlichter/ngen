#include "vieweditorlink.h"

#include "log.h"

#include <nlohmann/json.hpp>

#include <format>

#include <unistd.h>

ViewEditorLink::ViewEditorLink() {
    // The editor doesn't call the view on this connection: it calls it on its own.
    rpc.setRequestHandler([](RpcServer::ConnectionId, const rpc::Json&, std::vector<std::byte>) {});
    rpc.setConnectionHandler([this](RpcServer::ConnectionId closed, bool connected) {
        if (connected) {
            return;
        }
        std::lock_guard lock(mutex);
        if (connection != closed) {
            return;
        }
        connection.reset();
        current.attached = false;
        LOG_EVENT("Engine", "EditorDetached", "view").text(std::format("the editor (pid {}) went away: gizmo moves stay local", current.pid)).field("pid", (int64_t) current.pid);
    });
    rpc.startWithoutListening();
}

ViewEditorLink::~ViewEditorLink() {
    rpc.stop();
}

auto ViewEditorLink::setViewPort(uint16_t port) -> void {
    std::lock_guard lock(mutex);
    viewPort = port;
}

auto ViewEditorLink::attach(uint16_t editorPort, const std::string& selectedPath) -> std::optional<std::string> {
    auto opened = rpc.connect(editorPort);
    if (!opened) {
        return std::format("cannot reach the editor on port {}: {}", editorPort, opened.error());
    }
    uint16_t ownPort = 0;
    {
        std::lock_guard lock(mutex);
        connection = *opened;
        current.attached = false;
        current.port = editorPort;
        current.pid = 0;
        // The editor sends its selection once attached; the view's own until then isn't sent.
        synced = selectedPath;
        ownPort = viewPort;
    }
    rpc::Json params = {{"port", ownPort}, {"pid", (int) getpid()}};
    rpc.call(*opened, "view.editor.attach", params, [this, editorPort, to = *opened](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Engine", "EditorAttachFailed", "view")
                .text(std::format("the editor on port {} didn't attach this view: {}", editorPort, response["error"].value("message", std::string("no reason given"))));
            return;
        }
        int pid = response.contains("result") ? response["result"].value("pid", 0) : 0;
        {
            std::lock_guard lock(mutex);
            if (connection != to) {
                return;
            }
            current.attached = true;
            current.pid = pid;
        }
        LOG_EVENT("Engine", "EditorAttached", "view")
            .text(std::format("attached to the editor (pid {}, port {}): selections and gizmo edits go to it", pid, editorPort))
            .field("pid", (int64_t) pid)
            .field("port", (int64_t) editorPort);
    });
    return std::nullopt;
}

auto ViewEditorLink::selectedByEditor(const std::string& path) -> void {
    std::lock_guard lock(mutex);
    synced = path;
    current.selectionsReceived++;
}

auto ViewEditorLink::update(const std::string& selectedPath) -> void {
    std::optional<RpcServer::ConnectionId> to;
    {
        std::lock_guard lock(mutex);
        if (!connection || selectedPath == synced) {
            return;
        }
        synced = selectedPath;
        to = connection;
        current.selectionsSent++;
    }
    rpc.call(*to, "selection.set", {{"prim", selectedPath}}, [selectedPath](const rpc::Json& response, std::vector<std::byte>) {
        if (response.contains("error")) {
            LOG_WARNING("Engine", "EditorSelectFailed", selectedPath).text(std::format("the editor didn't select {}: {}", selectedPath, response["error"].value("message", std::string("no reason given"))));
        }
    });
}

auto ViewEditorLink::sendTransform(const std::string& path, const glm::mat4& local) -> void {
    std::optional<RpcServer::ConnectionId> to;
    {
        std::lock_guard lock(mutex);
        if (!connection) {
            return;
        }
        to = connection;
        current.editsSent++;
    }
    auto matrix = rpc::Json::array();
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            matrix.push_back(local[c][r]);
        }
    }
    LOG_EVENT("Engine", "EditSent", path).text(std::format("{}: its new transform sent to the editor", path));
    rpc.call(*to, "prim.setTransform", {{"prim", path}, {"matrix", matrix}}, [this, path](const rpc::Json& response, std::vector<std::byte>) {
        if (!response.contains("error")) {
            return;
        }
        {
            std::lock_guard lock(mutex);
            current.editsFailed++;
        }
        LOG_WARNING("Engine", "EditFailed", path).text(std::format("the editor didn't take {}'s transform, which stays the view's own: {}", path, response["error"].value("message", std::string("no reason given"))));
    });
}

auto ViewEditorLink::stats() const -> Stats {
    std::lock_guard lock(mutex);
    return current;
}
