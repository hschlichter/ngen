#pragma once

#include "canvascamera.h"
#include "codegraph.h"

#include <cstdint>
#include <memory>
#include <optional>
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

// What colours the map: the symbols' kinds, or one measure of the functions, types or files (treemapoverlay.h).
enum class TreemapOverlay : uint8_t {
    None,
    Length,
    Branching,
    Types,
    Usage,
    Churn,
    Relations,
};

struct CodeModel;
struct OverlayData;

struct TreemapState {
    bool open = false;
    // Zoom 1 draws text at about the size the code pane does.
    uiwidgets::CanvasCamera camera{.minZoom = 0.01f, .maxZoom = 4.0f};
    // Vendored targets too.
    bool vendored = false;

    TreemapOverlay overlay = TreemapOverlay::None;
    // The values the overlay colours, both ends included; the others are dimmed. Without an end, all on that side.
    std::optional<uint32_t> overlayFrom;
    std::optional<uint32_t> overlayTo;
    // The overlay's data and the model it was made from (overlayOf keeps both).
    std::shared_ptr<const OverlayData> overlayData;
    const CodeModel* overlayModel = nullptr;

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
    // The bands and tiles in the overlay's colours.
    uint32_t overlayDrawn = 0;
    double drawMs = 0.0;
    uint64_t frame = 0;

    // Another overlay starts with all its values.
    auto setOverlay(TreemapOverlay wanted) -> void {
        if (wanted == overlay) {
            return;
        }
        overlay = wanted;
        overlayFrom.reset();
        overlayTo.reset();
    }

    // Opens the pane and brings it to the front of its tabs.
    auto raise() -> void {
        open = true;
        raiseRequested = true;
    }

    // Asks for a node, whatever pane is in front.
    auto flyTo(NodeId node) -> void {
        showRequested = true;
        showNode = node;
        showPath.clear();
    }

    // Brings the pane up on a node, or on everything with the root. The selection is what it is about now, so the pane does not fly to that.
    auto show(NodeId node, NodeId selected) -> void {
        raise();
        flyTo(node);
        fitRequested = node == rootNode;
        showRequested = node != rootNode;
        followed = selected;
    }

    // Whether all of a world this large is in the pane.
    auto seesAll(float worldWidth, float worldHeight) const -> bool {
        return viewportWidth >= worldWidth * camera.zoom && viewportHeight >= worldHeight * camera.zoom;
    }
};
