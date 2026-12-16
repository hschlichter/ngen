#pragma once

#include "codegraph.h"

#include <cstdint>
#include <string>
#include <string_view>

// What the canvas shows: where it looks, what is selected, the code drawer. A plain struct the program owns: commands write requests into
// it, the window reads it and writes back what it drew. No ImGui here, so the commands work without a window.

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
    // The drawer's height in pixels, dragged by the splitter above it; the window keeps the canvas and the drawer at least 60 pixels each.
    float drawerHeight = 320.0f;
    // Draw every link, not only those no other path covers.
    bool showCoveredLinks = false;

    // Written by the canvas each frame.
    float viewportWidth = 0.0f;
    float viewportHeight = 0.0f;
    uint32_t visibleBoxes = 0;
    uint32_t visibleChips = 0;
    uint32_t visibleEdges = 0;
    double drawMs = 0.0;
    double frameMs = 0.0;
    uint64_t frame = 0;
};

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
