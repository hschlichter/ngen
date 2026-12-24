#include "selectionhistory.h"

#include "log.h"

#include <format>

namespace {

auto goTo(const CodeModel& model, CanvasState& canvas, NodeId id, const char* direction) -> void {
    canvas.selected = id;
    if (isSymbol(model.graph.node(id).kind)) {
        canvas.flyRequested = true;
        canvas.flySymbol = id;
    } else {
        canvas.frameRequested = true;
        canvas.frameNode = id;
    }
    LOG_EVENT("Code", "CodeHistoryMoved", model.graph.node(id).fullName)
        .text(std::format("went {} to {} ({} of {})", direction, model.graph.node(id).fullName, canvas.history.at() + 1, canvas.history.size()))
        .field("at", (uint64_t) canvas.history.at());
}

} // namespace

auto noteSelection(CanvasState& canvas) -> void {
    canvas.history.note(canvas.selected, rootNode);
}

auto goBack(const CodeModel& model, CanvasState& canvas) -> bool {
    noteSelection(canvas);
    auto id = canvas.history.back();
    if (!id) {
        return false;
    }
    goTo(model, canvas, *id, "back");
    return true;
}

auto goForward(const CodeModel& model, CanvasState& canvas) -> bool {
    noteSelection(canvas);
    auto id = canvas.history.forward();
    if (!id) {
        return false;
    }
    goTo(model, canvas, *id, "forward");
    return true;
}

auto backNode(const CanvasState& canvas) -> NodeId {
    return canvas.history.peekBack().value_or(rootNode);
}

auto forwardNode(const CanvasState& canvas) -> NodeId {
    return canvas.history.peekForward().value_or(rootNode);
}
