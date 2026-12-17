#pragma once

#include "canvasstate.h"
#include "codecanvas.h"
#include "codeproject.h"
#include "flowpane.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

// ngen-code's window: a toolbar (back and forward, find, level of detail, fit, all links, threads, follow, open flow, the panes, reindex), the
// panes docked under it (the outline of targets by row, the canvas, the flow pane and the code drawer under it, the inspector of the
// selection), and a status line saying where the data comes from. Each pane is a window in a dockspace: dragged by its tab it docks
// elsewhere or floats; the outline, the inspector, the flow pane and the drawer close.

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
    auto drawDrawer(const CodeModel& model, CanvasState& canvas) -> void;
    // Begins a pane's window (end it with ImGui::End) and notes how it is drawn in canvas.panesDrawn.
    auto beginPane(const char* name, bool* open, ImGuiWindowFlags flags, CanvasState& canvas) -> bool;
    auto buildLayout(ImGuiID dockspace, ImVec2 size, CanvasState& canvas) -> void;
    // Docks a pane that opens again where it starts, when it was docked as it closed.
    auto dockClosedPanes(ImGuiID dockspace, CanvasState& canvas, const CodeModel* model) -> void;
    auto drawStatus(const CodeProject& project, const CanvasState& canvas) -> void;
    // A row naming a node: click selects it, double-click opens it (openNode).
    auto nodeRow(const CodeModel& model, CanvasState& canvas, NodeId id, const char* suffix) -> void;

    CodeCanvas canvasView;
    // The dockspace's layout is built on the first frame; then each pane by name, whether it was open last frame and whether it was docked
    // when last drawn.
    bool layoutBuilt = false;
    std::map<std::string, bool> paneShown;
    std::map<std::string, bool> paneDocked;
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
