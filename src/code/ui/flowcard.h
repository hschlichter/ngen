#pragma once

#include "canvasstate.h"
#include "canvasview.h"
#include "codeproject.h"

#include <cstdint>
#include <string>
#include <vector>

// The flow card: one function's steps in order, beside its row on the canvas. Its folds (start-up, the loop, shut-down), numbered calls,
// what each call lands on and the threads it hands work to; a click selects a step, a double-click or Enter steps into its callee,
// Backspace steps back out, Up and Down move through the fold, Escape closes it.

class FlowCard {
public:
    static constexpr float width = 460.0f;

    // Draws the card as a child window over the canvas, inside the canvas's panel after the canvas has drawn, and takes its keys.
    auto draw(const CodeModel& model, CanvasState& canvas, const CanvasView& view) -> void;

private:
    auto update(const CodeModel& model, const CanvasState& canvas) -> void;
    auto drawStep(const CodeModel& model, CanvasState& canvas, uint32_t index, int depth) -> void;

    const CodeModel* cachedModel = nullptr;
    NodeId cachedFunction = 0;
    std::vector<FlowFold> folds;
    std::vector<std::vector<uint32_t>> children;
    // Per step: the threads (indices into the program's) its calls hand work to, and the thread a ThreadStart starts (-1 for none).
    std::vector<std::vector<uint32_t>> handsTo;
    std::vector<int32_t> startsThread;
    std::vector<uint32_t> runsOn;
    const ProgramThreads* program = nullptr;
    // A step's number in the open fold, 0 for one outside it.
    std::vector<uint32_t> numbers;
    int32_t numberedFold = -2;
    int32_t scrolledStep = -2;
    // A double-click on a step, taken after the steps are drawn: stepping in changes the function they are read from.
    bool pendingStepIn = false;
};
