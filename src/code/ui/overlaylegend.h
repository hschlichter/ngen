#pragma once

#include "canvasstate.h"
#include "codeproject.h"
#include "treemapoverlay.h"

#include <imgui.h>

// The treemap's overlay in colours: what colour a value has, and the panel over the map's top left corner. The panel is the picker the
// overlay is chosen in and, with one shown, its legend below: the histogram, its bars in the scale's colours, and the ranking. A drag over the bars keeps their values and dims the rest; a click on a row of the
// ranking shows it on the map.

// The colour of an item: by its value, or for Types by its kind and for Relations by its side of the selection, with the strength in the alpha.
auto overlayColor(TreemapOverlay overlay, NodeKind kind, const OverlayItem& item) -> ImVec4;

class OverlayLegend {
public:
    // The width it takes at the map's left, its margins included.
    static constexpr float extent = 334.0f;

    // Where the panel is, over a map at `origin` with `size`; `data` is null without an overlay. Only the picker when the map is too small for the
    // legend, and empty when it is too small for that.
    auto place(const OverlayData* data, ImVec2 origin, ImVec2 size) -> ImVec4;
    // Draws it there, in a child window of its own, so the map under it takes no mouse.
    auto draw(const CodeModel& model, CanvasState& canvas, const OverlayData* data) -> void;

private:
    auto drawPicker(TreemapState& state) -> void;
    auto drawLegend(const CodeModel& model, CanvasState& canvas, const OverlayData& data) -> void;
    auto drawHistogram(CanvasState& canvas, const OverlayData& data, float width) -> void;
    auto drawKey(const CodeModel& model, const OverlayData& data) -> void;

    ImVec4 rect{};
    // Whether the legend has room, and how many rows of the ranking.
    bool legendShown = false;
    size_t rows = 0;
    // The bar a drag over the histogram started on, -1 for none.
    int32_t dragFrom = -1;
};
