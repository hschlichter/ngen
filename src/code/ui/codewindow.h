#pragma once

#include "canvasstate.h"
#include "changespane.h"
#include "codecanvas.h"
#include "codeproject.h"
#include "flowpane.h"

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

// ngen-code's window: a toolbar (back and forward, find, fit, all links, threads, follow, open flow, reindex, and at its right end a button
// per pane), the panes docked under it (the outline of targets by row and the Changes pane as tabs, the canvas, the flow pane
// and the code drawer under it, the inspector of the selection), and a status line saying where the data comes from and the base. Each pane is a window in a dockspace: dragged by its tab it docks
// elsewhere or floats; the outline, the inspector, the flow pane and the drawer close.

class CodeWindow {
public:
    // Fills the program's window. Main thread, once a frame.
    auto draw(CodeProject& project, CanvasState& canvas) -> void;

private:
    auto drawToolbar(CodeProject& project, CanvasState& canvas) -> void;
    auto drawOutline(const CodeModel& model, CanvasState& canvas, const ChangeSet* marks) -> void;
    auto drawInspector(const CodeModel& model, CanvasState& canvas, const ChangeSet* changes) -> void;
    // The selected node's change against the base: lines per path, changed and removed members, edges and calls added and removed, and
    // whether what uses it changed too.
    auto drawChangeSection(const ChangeSet& changes, CanvasState& canvas, NodeId id) -> void;
    // A function's flow, the step selected in its flow pane column, its callers, the threads that run it and its hand-offs.
    auto drawFlowSections(const CodeModel& model, CanvasState& canvas, NodeId id) -> void;
    // A program's threads with their entries, and its hand-offs.
    auto drawProgramThreads(const CodeModel& model, CanvasState& canvas, NodeId id) -> void;
    auto drawDrawer(const CodeModel& model, CanvasState& canvas, const ChangeSet* changes) -> void;
    // The drawer's Diff mode: the file's unified diff against the base, read once per file and base, at the node's first hunk.
    auto drawDiff(const CodeModel& model, CanvasState& canvas, const ChangeSet& changes, const FileDiff* file) -> void;
    // Begins a pane's window (end it with ImGui::End) and notes how it is drawn in canvas.panesDrawn.
    auto beginPane(const char* name, bool* open, ImGuiWindowFlags flags, CanvasState& canvas) -> bool;
    auto buildLayout(ImGuiID dockspace, ImVec2 size, CanvasState& canvas) -> void;
    // Docks a pane that opens again where it starts, when it was docked as it closed.
    auto dockClosedPanes(ImGuiID dockspace, CanvasState& canvas, const CodeModel* model) -> void;
    auto drawStatus(const CodeProject& project, const CanvasState& canvas) -> void;
    // Line selection in the drawer's code, called in its child after the rows: a press on a row starts it, a drag or a Shift press extends
    // it, Escape clears it; Ctrl+C or the context menu asks for a copy. `view` names what the rows are (a new one clears the selection),
    // `originY` is the first row's top on screen.
    enum class CopyRequest {
        None,
        WithLocation,
        Location,
    };
    auto selectLines(CanvasState& canvas, const std::string& view, float originY, float lineHeight, uint32_t rows) -> CopyRequest;
    // Puts the selection's excerpt, or its location alone, on the clipboard.
    auto copySelection(const CanvasState& canvas, CopyRequest request) -> void;
    // The selection's header line in the drawer: how many lines, and a Copy button.
    auto drawSelectionBar(CanvasState& canvas) -> void;
    // The panes' buttons at the toolbar's right end.
    auto drawPaneButtons(CodeProject& project, CanvasState& canvas, bool hasFlow) -> void;
    // A row naming a node: click selects it, double-click opens it (openNode).
    // A row naming a node: a click selects it, a double click opens it. With `marks`, a changed node has its glyph before its name and its
    // line counts after it.
    auto nodeRow(const CodeModel& model, CanvasState& canvas, NodeId id, const char* suffix, const ChangeSet* marks = nullptr) -> void;

    CodeCanvas canvasView;
    // The dockspace's layout is built on the first frame; then each pane by name, whether it was open last frame and whether it was docked
    // when last drawn.
    bool layoutBuilt = false;
    // The first frame of a layout restored from the ini file: every open pane is where it was.
    bool restoring = false;
    std::map<std::string, bool> paneShown;
    std::map<std::string, bool> paneDocked;
    // Panes that opened before the node they dock under was ready: they dock on a later frame.
    std::set<std::string> dockPending;
    FlowPane flowPane;
    ChangesPane changesPane;
    bool changesWasOpen = false;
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
    // The drawer's Diff mode: its lines, parsed from git's unified diff (the whole file, or its hunks with Changes only), the first lines of
    // the changes or hunks among them, and the file, base and mode they are of.
    struct DiffLine {
        // ' ' context, '+' added, '-' removed, '@' a hunk's head, '\\' git's "no newline" note.
        char kind = ' ';
        uint32_t oldLine = 0;
        uint32_t newLine = 0;
        std::string text;
    };
    std::vector<DiffLine> diffLines;
    std::vector<uint32_t> diffHunks;
    // Each hunk's first line and count in the working tree's file, from its head.
    std::vector<std::pair<uint32_t, uint32_t>> diffHunkSpans;
    std::string diffPath;
    std::string diffRevision;
    std::string diffError;
    bool diffWhole = false;
    // The drawer's line selection: what its rows are, the row it started at (from 1, -1 for none), whether a drag extends it, and what
    // the excerpt was made from.
    std::string selectionView;
    int32_t selectionAnchor = -1;
    bool selectionDragging = false;
    std::string excerptView;
    uint32_t excerptFirst = 0;
    uint32_t excerptLast = 0;
    NodeId diffNode = 0;
    int32_t diffScrollTo = -1;
    // The project's changes this frame, and the inspector's change of the selected node, worked out once per node and change set (held,
    // so a later change set is never taken for this one at the same address).
    std::shared_ptr<const ChangeSet> changesShown;
    std::shared_ptr<const ChangeSet> changeFor;
    NodeId changeNode = 0;
    nlohmann::json changeJson;
    // The selected function's callers, found once per selection.
    const CodeModel* calledFromModel = nullptr;
    NodeId calledFromNode = 0;
    std::vector<std::pair<NodeId, uint32_t>> calledFrom;
};
