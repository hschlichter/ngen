#pragma once

#include "rpcserver.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class EditorSession;

// The views attached to the editor. A view started with --editor=<the editor's port> (or asked with its view.editor.attach) connects to the
// editor and calls the editor's view.editor.attach with its own port and pid; the editor connects back to that port to send the view its
// selection (view.editor.select) and the transforms its edits set (view.editor.preview), which the view shows at once as a local opinion until
// the saved layer arrives. The view calls the editor's methods on its own connection, as any client does (selection.set, prim.setTransform). A
// closed connection detaches the view.
class EditorViews {
public:
    struct View {
        int pid = 0;
        uint16_t port = 0;
        bool attached = false;
        uint64_t selectionsSent = 0;
        uint64_t previewsSent = 0;
    };

    EditorViews();
    EditorViews(const EditorViews&) = delete;
    auto operator=(const EditorViews&) -> EditorViews& = delete;
    ~EditorViews();

    // view.editor.attach: connects to the view's endpoint and sends it the selection; a view of the same pid attached before is replaced.
    auto attach(int pid, uint16_t port, const std::string& selection) -> std::optional<std::string>;
    // Once a frame, on the main thread: sends the selection to the attached views when it changed, and the session's previews.
    auto update(EditorSession& session) -> void;
    auto views() const -> std::vector<View>;
    // Whether the view of this pid is attached.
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
    };

    auto sendSelection(RpcServer::ConnectionId connection, const std::string& prim) -> void;

    RpcServer rpc;
    mutable std::mutex mutex;  // guards links: the I/O thread detaches
    std::map<int, Link> links; // by the view's pid
    uint64_t sentRevision = 0;
};
