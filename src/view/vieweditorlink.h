#pragma once

#include "rpcserver.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

// The view's link to ngen-editor (src/editor/README.md). The view attaches to an editor given by its port (--editor=<port>, or
// view.editor.attach): it connects there and calls the editor's view.editor.attach with its own port, so the editor connects back to send
// its selection (view.editor.select). On its connection the view calls the editor's methods as any client does:
// - selection.set when the view's selection changes by the view's own hand (a pick, a key, view.select), not when the editor set it
//   (view.editor.select), so a selection isn't echoed back;
// - prim.setTransform on a gizmo release and on view.translate: the editor authors it into its edit target layer, saves it, and the
//   changed layer pack drops the view's local opinion when it arrives;
// The editor calls the view back: view.editor.select with its selection, view.editor.preview with a transform it edited (an edit, an undo, a
// Properties field dragged), which the view shows at once as a local opinion, dropped as a gizmo's is when the layer arrives.
// The editor also sets the gizmo tool (view.gizmo.tool, the tools' commands); the gizmos are drawn only while an editor is attached, so a view
// on its own only shows and debugs: editing the scene is the editor's.
class ViewEditorLink {
public:
    struct Stats {
        bool attached = false;
        uint16_t port = 0;
        int pid = 0;
        uint64_t editsSent = 0;
        uint64_t editsFailed = 0;
        uint64_t selectionsSent = 0;
        uint64_t selectionsReceived = 0;
        uint64_t previewsReceived = 0;
        std::string gizmoTool = "select"; // the tool the editor set (view.gizmo.tool)
    };

    ViewEditorLink();
    ViewEditorLink(const ViewEditorLink&) = delete;
    auto operator=(const ViewEditorLink&) -> ViewEditorLink& = delete;
    ~ViewEditorLink();

    // The view's own endpoint port, which the editor connects back to; set once the endpoint listens, before attach.
    auto setViewPort(uint16_t port) -> void;
    // Connects to the editor's endpoint and asks it to attach this view (the editor's view.editor.attach); the link to an editor before is
    // no longer used (its connection stays open until that editor closes it). The answer comes later: stats().attached is set then.
    auto attach(uint16_t editorPort, const std::string& selectedPath) -> std::optional<std::string>;
    // view.editor.select: the editor's selection, which the view takes without sending it back.
    auto selectedByEditor(const std::string& path) -> void;
    // The editor's view.editor.preview arrived: a transform it authored, held as the view's local opinion until the layer arrives.
    auto previewedByEditor() -> void;
    // Once a frame, on the main thread: sends the view's selection when it changed since it was last sent or received.
    auto update(const std::string& selectedPath) -> void;
    // The prim's new local transform for the editor to author; nothing without an editor.
    auto sendTransform(const std::string& path, const glm::mat4& local) -> void;
    // The gizmo tool's name, for the editorlink record; the tools hold the tool itself.
    auto setGizmoTool(const std::string& tool) -> void;
    auto stats() const -> Stats;

private:
    // Calls an edit method on the editor; `what` says the edit in the log. False without an editor.
    auto sendEdit(const char* method, rpc::Json params, const std::string& path, const std::string& what) -> bool;

    RpcServer rpc;
    mutable std::mutex mutex; // guards stats and connection: the I/O thread detaches and counts answers
    Stats current;
    std::optional<RpcServer::ConnectionId> connection;
    uint16_t viewPort = 0;
    std::string synced; // the selection last sent or received
};
