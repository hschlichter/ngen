#pragma once

#include "canvasline.h"
#include "canvasstate.h"
#include "canvasview.h"
#include "codeproject.h"

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <unordered_map>

// What the canvas draws for a flow and for threads, over the boxes: the edges from a followed function to where its
// calls land, the rows unfolded for the symbols it touches, markers at the canvas's edge for those off screen, and the threads overlay
// (chips painted by the threads that run their code, entry pills, hand-offs).

// A thread's colour, by its index in its program: the same in the flow pane, the overlay and the inspector.
auto threadColor(uint32_t thread) -> ImU32;

class FlowLayer {
public:
    // Returns the edges drawn, and adds each to `edges` and its line to `lines`, index for index, for its hover, its click and its exit label.
    auto drawFollow(const CodeModel& model, const CanvasState& canvas, const uiwidgets::CanvasView& view, ImDrawList* list, std::vector<DrawnEdge>& edges, std::vector<uiwidgets::CanvasLine>& lines) -> uint32_t;
    auto drawThreads(const CodeModel& model, const CanvasState& canvas, const uiwidgets::CanvasView& view, ImDrawList* list) -> void;
    // The threads' legend, top right under the level of detail. Returns the rectangle it covers (min x, min y, max x, max y), none when no
    // program has threads; the canvas keeps box labels out of it.
    auto drawThreadLegend(const CodeModel& model, const CanvasState& canvas, const uiwidgets::CanvasView& view, ImDrawList* list) -> std::optional<ImVec4>;

private:
    // Where a symbol draws this frame: its row, or a row unfolded under its chip's bars (each chip's unfolded rows one under another).
    auto placeOf(const CodeModel& model, NodeId symbol) -> std::optional<RowPlace>;
    auto updateMasks(const CodeModel& model, const ProgramThreads& program) -> void;
    // The program the overlay shows: the open flow's function's, else the selected symbol's, else the one with most threads.
    auto overlayProgram(const CodeModel& model, const CanvasState& canvas) -> const ProgramThreads*;

    std::unordered_map<NodeId, RowPlace> places;
    std::unordered_map<uint32_t, uint32_t> unfoldedInChip;
    // The threads that run each file's and each top-level symbol's code, for the program last drawn.
    const CodeModel* maskModel = nullptr;
    const ProgramThreads* maskProgram = nullptr;
    std::unordered_map<NodeId, uint64_t> fileMask;
    std::unordered_map<NodeId, uint64_t> symbolMask;
};
