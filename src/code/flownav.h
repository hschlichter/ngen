#pragma once

#include "canvasstate.h"
#include "codeproject.h"

#include <cstdint>
#include <vector>

// Opening a function's flow on the canvas, choosing a step, stepping into its callee and back: what the window's clicks and keys and the
// commands do, on CanvasState alone (no ImGui). See src/code/README.md, "Flow and threads".

// Opens the card on a function, selects it, and flies the camera to its row. The loop's fold opens when it has one.
auto openFlow(const CodeModel& model, CanvasState& canvas, NodeId function) -> void;
auto closeFlow(CanvasState& canvas) -> void;
// Selects a step by its number in the open fold, counting from 1; false when there is no such step.
auto selectFlowStep(const CodeModel& model, CanvasState& canvas, uint32_t number) -> bool;
// Selects a step by its index in the function's steps, opening the fold it is in; false when there is no such step.
auto selectFlowStepIndex(const CodeModel& model, CanvasState& canvas, int32_t index) -> bool;
// Opens the selected step's callee (its first target), remembering where from; false when the step calls no project function.
auto stepIn(const CodeModel& model, CanvasState& canvas) -> bool;
// Goes back to where the last step in came from; false when the trail is empty.
auto stepBack(const CodeModel& model, CanvasState& canvas) -> bool;
// The selected step's number in its fold (from 1), or 0.
auto flowStepNumber(const CodeModel& model, const CanvasState& canvas) -> uint32_t;
// The program whose threads a function runs on: its own program's when it is in one, else the threads overlay's program, else the program
// with the most threads. Null when no program has threads.
auto threadsProgramFor(const CodeModel& model, const CanvasState& canvas, NodeId function) -> const ProgramThreads*;
// The threads a step's calls hand work to, as indices into the program's threads: the hand-offs (those through shared infrastructure left
// out) whose writer the step's calls reach, from a thread `function` runs on. Inferred, as the hand-offs are.
auto stepHandsTo(const CodeModel& model, const ProgramThreads& program, NodeId function, const FlowStep& step) -> std::vector<uint32_t>;
