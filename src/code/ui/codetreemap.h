#pragma once

#include "canvas.h"
#include "canvasstate.h"
#include "codeproject.h"

#include <imgui.h>

// The treemap pane: the code as tiles sized by lines, with each file's source in its tile. How much it draws follows the zoom
// (TreemapDetail): symbols as coloured bands, then every line as a bar, then the text. Draws only the rows on screen, so its cost follows
// the pane's size and not the code's. A selection another pane made is flown to. See src/code/README.md, "The treemap".

class CodeTreemap {
public:
    // Draws into the current window's remaining area `size` and handles its input. `model` may be null while the first index runs.
    auto draw(const CodeModel* model, CanvasState& canvas, ImVec2 size) -> void;

private:
    // Moves the camera as asked: to the whole map, a node, a line, or a selection made elsewhere.
    auto applyRequests(const CodeModel& model, const TreemapLayout& layout, CanvasState& canvas, ImVec2 size) -> void;
    // Flies to rows of a tile, at the size the code pane has.
    auto flyToRows(const TreemapLayout& layout, TreemapState& state, const TreemapRows& rows, ImVec2 size) -> void;
    auto drawTile(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile) -> void;
    auto drawRows(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile, TreemapDetail detail) -> void;
    // The files' and groups' names over the map, then the breadcrumb of what is at the middle of the view and the detail.
    auto drawLabels(const CodeModel& model, const TreemapLayout& layout, const CanvasState& canvas) -> void;
    auto drawSelection(const CodeModel& model, const TreemapLayout& layout, NodeId selected) -> void;

    uiwidgets::Canvas surface;
};
