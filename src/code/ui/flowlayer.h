#pragma once

#include "canvasstate.h"
#include "canvasview.h"
#include "codeproject.h"

#include <imgui.h>

#include <cstdint>
#include <unordered_map>

// What the canvas draws for a flow and for threads, over the boxes and under the card: the edges from a followed function to where its
// calls land, the rows unfolded for the symbols it touches, markers at the canvas's edge for those off screen, and the threads overlay
// (chips painted by the threads that run their code, entry pills, hand-offs).

// A thread's colour, by its index in its program: the same in the card, the overlay and the inspector.
auto threadColor(uint32_t thread) -> ImU32;

class FlowLayer {
public:
    // Returns the edges drawn.
    auto drawFollow(const CodeModel& model, const CanvasState& canvas, const CanvasView& view, ImDrawList* list) -> uint32_t;
    auto drawThreads(const CodeModel& model, const CanvasState& canvas, const CanvasView& view, ImDrawList* list) -> void;

private:
    // Where a symbol draws this frame: its row, or a row unfolded under its chip's bars (each chip's unfolded rows one under another).
    auto placeOf(const CodeModel& model, NodeId symbol) -> std::optional<RowPlace>;
    auto updateMasks(const CodeModel& model, const ProgramThreads& program) -> void;

    std::unordered_map<NodeId, RowPlace> places;
    std::unordered_map<uint32_t, uint32_t> unfoldedInChip;
    // The threads that run each file's and each top-level symbol's code, for the program last drawn.
    const CodeModel* maskModel = nullptr;
    const ProgramThreads* maskProgram = nullptr;
    std::unordered_map<NodeId, uint64_t> fileMask;
    std::unordered_map<NodeId, uint64_t> symbolMask;
};
