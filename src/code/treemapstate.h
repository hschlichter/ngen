#pragma once

#include "canvascamera.h"
#include "codegraph.h"

#include <cstdint>
#include <string>
#include <string_view>

// What the treemap pane shows: where it looks, what it was asked to show, and what it last drew. Part of CanvasState, without ImGui, so the
// commands work without a window. The selection is CanvasState's.

// What a tile shows, by the height of its text's rows on screen: symbols as coloured bands, each line as a bar, or the source.
enum class TreemapDetail : uint8_t {
    Tiles,
    Lines,
    Text,
};

inline auto treemapDetailFor(float rowPixels) -> TreemapDetail {
    if (rowPixels < 0.7f) {
        return TreemapDetail::Tiles;
    }
    if (rowPixels < 5.0f) {
        return TreemapDetail::Lines;
    }
    return TreemapDetail::Text;
}

inline auto treemapDetailName(TreemapDetail detail) -> std::string_view {
    switch (detail) {
        case TreemapDetail::Tiles:
            return "tiles";
        case TreemapDetail::Lines:
            return "lines";
        case TreemapDetail::Text:
            return "text";
    }
    return "tiles";
}

struct TreemapState {
    bool open = false;
    // Zoom 1 draws text at about the size the code pane does.
    uiwidgets::CanvasCamera camera{.minZoom = 0.01f, .maxZoom = 4.0f};
    // Vendored targets too.
    bool vendored = false;

    // Requests, taken by the pane at its next frame: bring the pane to the front of its tabs, fit the whole map, show a node, show a line.
    bool raiseRequested = false;
    bool fitRequested = true;
    bool showRequested = false;
    NodeId showNode = rootNode;
    // With a path, its line instead of the node (0: the path's heading).
    std::string showPath;
    uint32_t showLine = 0;
    // The selection the pane last flew to, or that a click in it made: another one is flown to.
    NodeId followed = rootNode;

    // Written by the pane each frame.
    float viewportWidth = 0.0f;
    float viewportHeight = 0.0f;
    uint32_t tilesDrawn = 0;
    uint32_t tilesByDetail[3] = {};
    uint32_t bandsDrawn = 0;
    uint32_t linesAsBars = 0;
    uint32_t linesAsText = 0;
    // Against a base with its marks shown: the changed tiles and the hunks on the map, and the hunks drawn.
    bool marked = false;
    uint32_t tilesChanged = 0;
    uint32_t hunks = 0;
    uint32_t hunksDrawn = 0;
    double drawMs = 0.0;
    uint64_t frame = 0;

    // Asks for a node, or for everything with the root, and brings the pane up.
    auto show(NodeId node) -> void {
        open = true;
        raiseRequested = true;
        showPath.clear();
        fitRequested = node == rootNode;
        showRequested = node != rootNode;
        showNode = node;
    }
};
