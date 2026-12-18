#pragma once

#include "codegraph.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What the canvas shows: where it looks, what is selected, the code drawer, the window's panes. A plain struct the program owns: commands write requests into
// it, the window reads it and writes back what it drew. No ImGui here, so the commands work without a window.

// One column of the flow pane: a function, its selected step (an index into its steps, -1 for none) and its closed groups (rows of its
// outline, sorted).
struct FlowColumn {
    NodeId function = 0;
    int32_t step = -1;
    std::vector<uint32_t> closed;
};

// The Changes pane's view: the change by target, file and symbol with line counts, or what it did to the graph.
enum class ChangesView : uint8_t {
    Lines,
    Structure,
};

// The code drawer's mode: the file as it is, or its diff against the base.
enum class DrawerMode : uint8_t {
    Current,
    Diff,
};

enum class Detail : uint8_t {
    Targets,
    Files,
    Symbols,
};

// The frames a camera flight takes: the same every time, so a script's screenshot after one is the same picture.
inline constexpr uint32_t flyFrameCount = 15;

// An edge the canvas drew for the selection or for Follow, which a hover highlights and a click opens. A click on a link, an include or a
// base selects the far end and flies there; on a reference or a Follow call it opens the flow of the function that makes the call, at
// that call's step (flowFunction and flowStep), and selects the far end when no call made it (a type used, a field read).
struct DrawnEdge {
    // "link", "include", "reference", "base" or "call" (a Follow edge).
    std::string kind;
    // Drawn from the selection's side (out: its links, includes, uses, bases, calls) or into it.
    bool outgoing = true;
    // The end at the selection (or the followed function) and the far end: a target, a file or a symbol.
    NodeId near = rootNode;
    NodeId far = rootNode;
    // The far end's name as the hover and the exit label show it: a target, or its target and file or symbol when in another target.
    std::string label;
    NodeId flowFunction = rootNode;
    int32_t flowStep = -1;
    // Whether the edge leaves the near end's box on screen, and whether its exit label was drawn (one that would cover another is not).
    bool leaves = false;
    bool exitLabel = false;
};

struct CanvasState {
    // The world point at the viewport's centre, and screen pixels per world unit.
    float centreX = 0.0f;
    float centreY = 0.0f;
    float zoom = 0.1f;
    // Requests, taken by the canvas at its next frame.
    bool fitRequested = true;
    bool frameRequested = false;
    NodeId frameNode = rootNode;
    // A move of the view by screen pixels, right and down, as a drag the other way would make; taken once no fit, frame or flight is pending,
    // so it moves from where they end.
    float panX = 0.0f;
    float panY = 0.0f;
    std::string screenshotPath;
    // 0 when nothing is selected.
    NodeId selected = rootNode;
    bool drawerOpen = false;
    NodeId drawerNode = rootNode;
    // The drawer's tab: one of codeFilesOf(drawerNode)'s paths; empty or not among them, the first.
    std::string drawerFile;
    // The drawer's height in pixels when it docks under the canvas; after that its dock node's.
    float drawerHeight = 320.0f;
    // Draw every link, not only those no other path covers.
    bool showCoveredLinks = false;

    // Follow: the function whose calls draw as edges to where they land; 0 when off.
    NodeId follow = 0;
    // The flow pane, under the canvas, open until closed: one column per call level, the first the function opened, each next one the
    // callee of the step selected in the one before (empty when it shows no flow).
    // The focused column is the one the keys, the Follow edges and the commands act on.
    bool flowOpen = false;
    std::vector<FlowColumn> flowColumns;
    // The selection the flow pane and the drawer last followed (followSelection), or set themselves.
    NodeId panesFollowed = rootNode;
    uint32_t flowFocus = 0;
    // The flow pane's least height in pixels when it docks under the canvas (it takes half the canvas's column when that is more); after
    // that its dock node's.
    float flowPaneHeight = 340.0f;
    // The threads overlay and the program whose threads it shows (0: the one with most threads).
    bool showThreads = false;
    NodeId threadsProgram = 0;
    // A request to move the camera to a symbol's row, done by the canvas over `flyFrames` frames.
    bool flyRequested = false;
    NodeId flySymbol = 0;

    // Back and forward through what was selected: every node selected, oldest first, and the one shown (an index into it). Written by
    // noteSelection() once a frame.
    std::vector<NodeId> history;
    size_t historyAt = 0;

    // The window's panes, each a docked window open until closed (the flow pane and the code drawer above, empty until they show something),
    // and a request to put every pane back where it starts.
    bool outlineOpen = true;
    bool inspectorOpen = true;
    bool layoutResetRequested = false;
    // The file the panes' layout is kept in between runs (empty: not kept), and whether this run's came from it.
    std::string layoutFile;
    bool layoutRestored = false;
    // Changes against a base (CodeProject::setBase): whether the canvas, the flow pane and the inspector mark them, the Changes pane
    // (open from when a base is set until closed) and its view, and the flow pane's Changed only, which leaves out calls and groups the
    // change did not touch.
    bool showChanges = true;
    bool changesOpen = false;
    ChangesView changesView = ChangesView::Lines;
    bool flowChangedOnly = false;
    // The code drawer's mode, a request to step through its file's hunks in Diff mode (+1 next, -1 previous) or go to one (from 0, -1 for
    // none), and the hunk shown and how many the file has, written by the drawer.
    DrawerMode drawerMode = DrawerMode::Current;
    // Diff mode shows the whole file with the changes in place, each a stretch of added and removed lines; Changes only, git's hunks with
    // three lines around them.
    bool drawerChangesOnly = false;
    // The lines selected in the drawer, from 1, in the rows it shows (the file's lines, or the diff's rows in Diff mode); 0 for none. A new
    // file or mode clears them. The selection as it is copied, its location and its lines in a fenced block, written by the drawer when
    // the selection changes.
    uint32_t drawerSelectFirst = 0;
    uint32_t drawerSelectLast = 0;
    std::string drawerExcerpt;
    int32_t drawerHunkStep = 0;
    int32_t drawerHunkGoTo = -1;
    int32_t drawerHunk = -1;
    uint32_t drawerHunks = 0;

    // Each pane as the window drew it last frame.
    struct PaneDrawn {
        std::string name;
        bool docked = false;
        float width = 0.0f;
        float height = 0.0f;
    };
    std::vector<PaneDrawn> panesDrawn;

    // Written by the canvas each frame.
    float viewportWidth = 0.0f;
    float viewportHeight = 0.0f;
    uint32_t visibleBoxes = 0;
    uint32_t visibleChips = 0;
    uint32_t visibleEdges = 0;
    // The edges drawn for the selection and Follow, the one under the mouse (-1 for none), and one a command holds highlighted as if
    // hovered (-1 for none; the mouse's wins when there is one).
    std::vector<DrawnEdge> drawnEdges;
    int32_t hoveredEdge = -1;
    int32_t heldEdge = -1;
    // The class whose members are unfolded under its row (the selection's, at Symbols), and how many; 0 for none.
    NodeId unfoldedClass = 0;
    uint32_t unfoldedMembers = 0;
    double drawMs = 0.0;
    double frameMs = 0.0;
    uint64_t frame = 0;
    // The camera's flight: frames left, and where it ends.
    uint32_t flyFrames = 0;
    float flyX = 0.0f;
    float flyY = 0.0f;
    float flyZoom = 1.0f;

    // Opens the code drawer on a node, at one of its files (empty: the first).
    auto showCode(NodeId node, std::string file = {}) -> void {
        drawerOpen = true;
        drawerNode = node;
        drawerFile = std::move(file);
    }

    // The focused flow column, or null when the pane is closed.
    auto focusedFlow() -> FlowColumn* {
        return flowFocus < flowColumns.size() ? &flowColumns[flowFocus] : nullptr;
    }
    auto focusedFlow() const -> const FlowColumn* {
        return flowFocus < flowColumns.size() ? &flowColumns[flowFocus] : nullptr;
    }
    // The focused column's function, 0 when the pane is closed.
    auto flowFunction() const -> NodeId {
        const auto* column = focusedFlow();
        return column != nullptr ? column->function : rootNode;
    }
};

// The file the drawer shows: drawerFile when it is one of the drawer's node's files, else its first.
inline auto drawerCodeFile(const CodeGraph& graph, const CanvasState& canvas) -> CodeFile {
    auto files = codeFilesOf(graph, canvas.drawerNode);
    for (const auto& file : files) {
        if (file.path == canvas.drawerFile) {
            return file;
        }
    }
    return files.empty() ? CodeFile{} : files.front();
}

// The level of detail at a zoom: boxes with miniatures below 0.5, file names below 0.8, symbols above. Symbol names are 11.5 world units
// tall, so at 0.8 they are 9 pixels: the smallest that reads.
inline auto detailFor(float zoom) -> Detail {
    if (zoom < 0.5f) {
        return Detail::Targets;
    }
    if (zoom < 0.8f) {
        return Detail::Files;
    }
    return Detail::Symbols;
}

inline auto detailName(Detail detail) -> std::string_view {
    switch (detail) {
        case Detail::Targets:
            return "targets";
        case Detail::Files:
            return "files";
        case Detail::Symbols:
            return "symbols";
    }
    return "targets";
}

// The zoom each level of detail opens at.
inline auto zoomFor(Detail detail) -> float {
    switch (detail) {
        case Detail::Targets:
            return 0.2f;
        case Detail::Files:
            return 0.65f;
        case Detail::Symbols:
            return 1.0f;
    }
    return 0.2f;
}
