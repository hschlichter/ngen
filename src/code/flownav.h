#pragma once

#include "canvasstate.h"
#include "codeproject.h"

#include <cstdint>
#include <vector>

// Opening a function's flow in the flow pane, choosing a step, stepping into its callee (a column to the right) and back: what the window's
// clicks and keys and the commands do, on CanvasState alone (no ImGui). The calls act on the focused column. See src/code/README.md, "Flow
// and threads".

// Opens the pane on a function, its only column, selects it, and flies the camera to its row (fly false: the camera stays). With a main
// loop, the groups before and after it start closed.
auto openFlow(const CodeModel& model, CanvasState& canvas, NodeId function, bool fly = true) -> void;
// The open flow pane and drawer follow a selection made anywhere but the flow pane (the canvas, the outline, the inspector, back and forward,
// a command), once a frame: a function with calls opens in the flow pane (focused, if a column already shows it), a node with code in the
// drawer. A selection with neither leaves them as they are.
auto followSelection(const CodeModel& model, CanvasState& canvas) -> void;
// Closes the flow pane, and the flow in it.
auto closeFlow(CanvasState& canvas) -> void;
// Takes the flow out of the pane and leaves the pane open, empty.
auto clearFlow(CanvasState& canvas) -> void;
// What a double click does to a node: a function with steps opens its flow, another symbol its code in the drawer (flying to it), a target
// or a file is framed. A function's code opens with Show code or the C key, so the drawer and the flow pane open one at a time.
auto openNode(const CodeModel& model, CanvasState& canvas, NodeId id) -> void;
// Focuses a column, selects its function and flies to its row; false when there is no such column.
auto focusFlowColumn(const CodeModel& model, CanvasState& canvas, uint32_t column) -> bool;
// Selects a call by its number, counting from 1 through the function, opening the groups it is in; false when there is no such call. A
// step other than the one selected closes the columns right of the focused one: they were its callee's.
auto selectFlowStep(const CodeModel& model, CanvasState& canvas, uint32_t number) -> bool;
// Selects a step by its index in the function's steps, as selectFlowStep does; false when it is not a numbered call.
auto selectFlowStepIndex(const CodeModel& model, CanvasState& canvas, int32_t index) -> bool;
// Opens or closes a group of the focused column, by its row in the outline; opening one opens the groups it is in. False when the row is
// not a group.
auto setFlowGroup(const CodeModel& model, CanvasState& canvas, uint32_t row, bool open) -> bool;
// Opens the selected step's callee (its first target) in a column right of the focused one, in place of the columns there, and focuses it;
// when that column is already the callee's, only focuses it. False when the step calls no project function.
auto stepIn(const CodeModel& model, CanvasState& canvas) -> bool;
// Closes the last column and focuses the one left of it; false when only one is open.
auto stepBack(const CodeModel& model, CanvasState& canvas) -> bool;
// The selected step's number (from 1), or 0.
auto flowStepNumber(const CodeModel& model, const CanvasState& canvas) -> uint32_t;
// The program whose threads a function runs on: its own program's when it is in one, else the threads overlay's program, else the program
// with the most threads. Null when no program has threads.
auto threadsProgramFor(const CodeModel& model, const CanvasState& canvas, NodeId function) -> const ProgramThreads*;
// The threads a step's calls hand work to, as indices into the program's threads: the hand-offs (those through shared infrastructure left
// out) whose writer the step's calls reach, from a thread `function` runs on. Inferred, as the hand-offs are.
auto stepHandsTo(const CodeModel& model, const ProgramThreads& program, NodeId function, const FlowStep& step) -> std::vector<uint32_t>;
