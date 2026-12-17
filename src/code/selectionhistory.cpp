#include "selectionhistory.h"

#include "log.h"

#include <format>

namespace {

// The most selections kept; the oldest go first.
constexpr size_t mostKept = 200;

auto goTo(const CodeModel& model, CanvasState& canvas, size_t at, const char* direction) -> void {
    canvas.historyAt = at;
    auto id = canvas.history[at];
    canvas.selected = id;
    if (isSymbol(model.graph.node(id).kind)) {
        canvas.flyRequested = true;
        canvas.flySymbol = id;
    } else {
        canvas.frameRequested = true;
        canvas.frameNode = id;
    }
    LOG_EVENT("Code", "CodeHistoryMoved", model.graph.node(id).fullName)
        .text(std::format("went {} to {} ({} of {})", direction, model.graph.node(id).fullName, at + 1, canvas.history.size()))
        .field("at", (uint64_t) at);
}

} // namespace

auto noteSelection(CanvasState& canvas) -> void {
    auto selected = canvas.selected;
    if (selected == rootNode) {
        return;
    }
    if (!canvas.history.empty() && canvas.history[canvas.historyAt] == selected) {
        return;
    }
    if (!canvas.history.empty()) {
        canvas.history.resize(canvas.historyAt + 1);
    }
    canvas.history.push_back(selected);
    if (canvas.history.size() > mostKept) {
        canvas.history.erase(canvas.history.begin());
    }
    canvas.historyAt = canvas.history.size() - 1;
}

auto goBack(const CodeModel& model, CanvasState& canvas) -> bool {
    noteSelection(canvas);
    if (canvas.history.empty() || canvas.historyAt == 0) {
        return false;
    }
    goTo(model, canvas, canvas.historyAt - 1, "back");
    return true;
}

auto goForward(const CodeModel& model, CanvasState& canvas) -> bool {
    noteSelection(canvas);
    if (canvas.historyAt + 1 >= canvas.history.size()) {
        return false;
    }
    goTo(model, canvas, canvas.historyAt + 1, "forward");
    return true;
}

auto backNode(const CanvasState& canvas) -> NodeId {
    return canvas.history.empty() || canvas.historyAt == 0 ? rootNode : canvas.history[canvas.historyAt - 1];
}

auto forwardNode(const CanvasState& canvas) -> NodeId {
    return canvas.historyAt + 1 < canvas.history.size() ? canvas.history[canvas.historyAt + 1] : rootNode;
}
