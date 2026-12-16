#pragma once

#include "canvasstate.h"
#include "codecanvas.h"
#include "codeproject.h"
#include "flowpane.h"

#include <string>
#include <utility>
#include <vector>

// ngen-code's window: a toolbar (find, level of detail, fit, all links, threads, follow, open flow, reindex), the outline of targets by row,
// the canvas, the flow pane and the code drawer under it, the inspector of the selection, and a status line saying where the data
// comes from.

class CodeWindow {
public:
    // Fills the program's window. Main thread, once a frame.
    auto draw(CodeProject& project, CanvasState& canvas) -> void;

private:
    auto drawToolbar(CodeProject& project, CanvasState& canvas) -> void;
    auto drawOutline(const CodeModel& model, CanvasState& canvas) -> void;
    auto drawInspector(const CodeModel& model, CanvasState& canvas) -> void;
    // A function's flow, the step selected in its flow pane column, its callers, the threads that run it and its hand-offs.
    auto drawFlowSections(const CodeModel& model, CanvasState& canvas, NodeId id) -> void;
    // A program's threads with their entries, and its hand-offs.
    auto drawProgramThreads(const CodeModel& model, CanvasState& canvas, NodeId id) -> void;
    // A splitter over the gap above a panel; dragging it moves the panel's top edge, changing `height`.
    auto drawSplitter(const char* id, float& height, float gap) -> void;
    auto drawDrawer(const CodeModel& model, CanvasState& canvas, float height) -> void;
    auto drawStatus(const CodeProject& project, const CanvasState& canvas) -> void;
    // A row naming a node: click selects it, double-click frames it.
    auto nodeRow(const CodeModel& model, CanvasState& canvas, NodeId id, const char* suffix) -> void;

    CodeCanvas canvasView;
    FlowPane flowPane;
    std::string findText;
    std::vector<NodeId> findResults;
    // The file the drawer shows, read when the drawer's node changes.
    NodeId drawerLoaded = 0;
    std::string drawerPath;
    std::vector<std::string> drawerLines;
    uint32_t drawerFocusLine = 0;
    uint32_t drawerFocusEnd = 0;
    bool drawerScroll = false;
    uint32_t drawerStepLine = 0;
    // The selected function's callers, found once per selection.
    const CodeModel* calledFromModel = nullptr;
    NodeId calledFromNode = 0;
    std::vector<std::pair<NodeId, uint32_t>> calledFrom;
};
