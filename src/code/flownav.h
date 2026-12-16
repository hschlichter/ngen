#pragma once

#include "canvasstate.h"
#include "codeproject.h"

#include <cstdint>
#include <vector>

// Opening a function's flow in the flow pane, choosing a step, stepping into its callee (a column to the right) and back: what the window's
// clicks and keys and the commands do, on CanvasState alone (no ImGui). The calls act on the focused column. See src/code/README.md, "Flow
// and threads".

// Opens the pane on a function, its only column, selects it, and flies the camera to its row. The loop's fold opens when it has one.
auto openFlow(const CodeModel& model, CanvasState& canvas, NodeId function) -> void;
auto closeFlow(CanvasState& canvas) -> void;
// Focuses a column, selects its function and flies to its row; false when there is no such column.
auto focusFlowColumn(const CodeModel& model, CanvasState& canvas, uint32_t column) -> bool;
// Selects a step by its number in the open fold, counting from 1; false when there is no such step. A step other than the one selected
// closes the columns right of the focused one: they were its callee's.
auto selectFlowStep(const CodeModel& model, CanvasState& canvas, uint32_t number) -> bool;
// Selects a step by its index in the function's steps, opening the fold it is in; false when there is no such step. Closes the columns
// right of the focused one as selectFlowStep does.
auto selectFlowStepIndex(const CodeModel& model, CanvasState& canvas, int32_t index) -> bool;
// Opens the selected step's callee (its first target) in a column right of the focused one, in place of the columns there, and focuses it;
// when that column is already the callee's, only focuses it. False when the step calls no project function.
auto stepIn(const CodeModel& model, CanvasState& canvas) -> bool;
// Closes the last column and focuses the one left of it; false when only one is open.
auto stepBack(const CodeModel& model, CanvasState& canvas) -> bool;
// The selected step's number in its fold (from 1), or 0.
auto flowStepNumber(const CodeModel& model, const CanvasState& canvas) -> uint32_t;
// The program whose threads a function runs on: its own program's when it is in one, else the threads overlay's program, else the program
// with the most threads. Null when no program has threads.
auto threadsProgramFor(const CodeModel& model, const CanvasState& canvas, NodeId function) -> const ProgramThreads*;
// The threads a step's calls hand work to, as indices into the program's threads: the hand-offs (those through shared infrastructure left
// out) whose writer the step's calls reach, from a thread `function` runs on. Inferred, as the hand-offs are.
auto stepHandsTo(const CodeModel& model, const ProgramThreads& program, NodeId function, const FlowStep& step) -> std::vector<uint32_t>;
