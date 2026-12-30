#pragma once

#include "canvas.h"
#include "canvasstate.h"
#include "codediff.h"
#include "codeproject.h"
#include "overlaylegend.h"
#include "treemapchanges.h"

#include <imgui.h>

#include <memory>

// The treemap pane: the code as tiles sized by lines, with each file's source in its tile. How much it draws follows the zoom
// (TreemapDetail): symbols as coloured bands, then every line as a bar, then the text. Draws only the rows on screen, so its cost follows
// the pane's size and not the code's. A selection another pane made is flown to. With changes against a base, it marks them: the changed lines
// tinted, a line where lines were removed, the counts by the files' and groups' names, and the unchanged dimmed. With an overlay, its
// colours replace the symbols'. See src/code/README.md, "The treemap".

class CodeTreemap {
public:
    // Draws into the current window's remaining area `size` and handles its input. `model` may be null while the first index runs;
    // `changes`, when not null, are the model's changes against a base, marked.
    auto draw(const CodeModel* model, CanvasState& canvas, ImVec2 size, const std::shared_ptr<const ChangeSet>& changes) -> void;

private:
    // Moves the camera as asked: to the whole map, a node, a line, or a selection made elsewhere.
    auto applyRequests(const CodeModel& model, const TreemapLayout& layout, CanvasState& canvas, ImVec2 size) -> void;
    // Flies to rows of a tile, at the size the code pane has: to the first change in them when they are taller than the pane.
    auto flyToRows(const TreemapLayout& layout, TreemapState& state, const TreemapRows& rows, ImVec2 size) -> void;
    auto drawTile(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile) -> void;
    auto drawRows(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile, TreemapDetail detail) -> void;
    // The files' and groups' names over the map, then the breadcrumb of what is at the middle of the view and the detail.
    auto drawLabels(const CodeModel& model, const TreemapLayout& layout, const CanvasState& canvas) -> void;
    auto drawSelection(const CodeModel& model, const TreemapLayout& layout, NodeId selected) -> void;

    auto drawHunks(const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile, const std::vector<TreemapHunk>& hunks) -> void;
    // Makes `hunks` for the changes and the layout shown, once for each.
    auto updateHunks(const TreemapLayout& layout, const std::shared_ptr<const ChangeSet>& changes) -> void;

    // The symbols in the overlay's colours; a tile whole when the overlay is about files. The rest is dim.
    auto drawOverlay(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile) -> void;

    uiwidgets::Canvas surface;
    // This frame's overlay, or null, and whether it colours little of the map, so that each part of it is to be seen at any zoom.
    const OverlayData* overlay = nullptr;
    bool sparse = false;
    OverlayLegend legend;
    // The width the legend has at the pane's left, where the camera brings nothing; 0 without one, and in a pane too narrow to give it up.
    float aside = 0.0f;
    // The changes marked this frame, or null, and their hunks on the layout they were made for. Held, so a later change set is never taken for
    // this one at the same address.
    std::shared_ptr<const ChangeSet> marked;
    const TreemapLayout* hunksLayout = nullptr;
    TreemapHunks hunks;
};
