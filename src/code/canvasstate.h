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

enum class Detail : uint8_t {
    Targets,
    Files,
    Symbols,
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
    // The flow pane, under the canvas: one column per call level, the first the function opened, each next one the callee of the step
    // selected in the one before (empty when closed). The focused column is the one the keys, the Follow edges and the commands act on.
    std::vector<FlowColumn> flowColumns;
    uint32_t flowFocus = 0;
    // The flow pane's height in pixels when it docks under the canvas; after that its dock node's.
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

    // The window's panes, each a docked window: the outline and the inspector, open until closed (the flow pane and the code drawer are
    // open while a flow and the drawer are), and a request to put every pane back where it starts.
    bool outlineOpen = true;
    bool inspectorOpen = true;
    bool layoutResetRequested = false;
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
