#pragma once

#include "rpcserver.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class EditorSession;

// The views the editor hosts, over connections of its own. ViewProcess finds a view it started by its pid in the discovery files and calls
// connect(): the editor connects to the view's endpoint, subscribes to its topics (view.selection.changed, view.gizmo.released) and sends it
// the selection (view.select). The view tells those subscribed what it changed by its own hand and knows nothing of the editor: a selection
// selects in the session, a gizmo released authors the prim's transform (EditorSession::setTransform). The editor sends the selection when
// it changes (view.select, which the view doesn't tell back) and the transforms its edits set (view.setLocalTransform), which the view shows
// at once as a local opinion until the saved layer arrives. A closed connection drops the view.
class EditorViews {
public:
    struct View {
        int pid = 0;
        uint16_t port = 0;
        bool attached = false; // subscribed: the view answered rpc.subscribe
        uint64_t selectionsSent = 0;
        uint64_t previewsSent = 0;
        uint64_t selectionsReceived = 0;
        uint64_t releasesReceived = 0;
    };

    EditorViews();
    EditorViews(const EditorViews&) = delete;
    auto operator=(const EditorViews&) -> EditorViews& = delete;
    ~EditorViews();

    // Connects to a view's endpoint and subscribes to its topics; a view of the same pid connected before is replaced. attached() says once
    // it answered the subscription; the next update() sends it the selection.
    auto connect(int pid, uint16_t port) -> std::optional<std::string>;
    // Whether a connection to the view of this pid is open (attached or not yet).
    auto connected(int pid) const -> bool;
    // Once a frame, on the main thread: takes the views' notifications into the session (a selection, a gizmo released), then sends the
    // selection to the views when it changed and the session's previews.
    auto update(EditorSession& session) -> void;
    auto views() const -> std::vector<View>;
    // Whether the view of this pid is attached: connected, and subscribed to its topics.
    auto attached(int pid) const -> bool;
    // Calls a method of the attached view of this pid (the 3D View pane's input and console lines); false when it isn't attached. A failed
    // call is logged.
    auto call(int pid, const std::string& method, const rpc::Json& params) -> bool;
    // Calls a method of the attached view of this pid and hands `done` its result, or the error's message (on the endpoint's I/O thread);
    // false when it isn't attached.
    using Answer = std::function<void(const rpc::Json& result, const std::string& error)>;
    auto request(int pid, const std::string& method, const rpc::Json& params, Answer done) -> bool;

private:
    struct Link {
        RpcServer::ConnectionId connection = 0;
        View view;
        uint64_t sentRevision = 0; // the session's selection revision this view has
    };
    // A view's notification, taken on the main thread.
    struct Notice {
        int pid = 0;
        std::string topic;
        rpc::Json params;
    };

    auto sendSelection(RpcServer::ConnectionId connection, const std::string& prim) -> void;

    RpcServer rpc;
    mutable std::mutex mutex;  // guards links and notices: the I/O thread detaches, subscribes and queues notifications
    std::map<int, Link> links; // by the view's pid
    std::vector<Notice> notices;
};
