#pragma once

#include "canvasstate.h"
#include "codeproject.h"

#include <cstdint>
#include <string>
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
// The first numbered call in a function's flow whose targets (or, for a thread start, its entry) one of `matches` accepts, as a step index;
// -1 when there is none.
template <typename Match>
auto firstCallTo(const CodeModel& model, NodeId function, Match matches) -> int32_t;
// The far end's name as an edge's hover and exit label show it: its own name when it is in the near end's target, else its target's name
// and its own (`renderer › FrameGraph`); a target's name alone.
auto edgeLabel(const CodeModel& model, NodeId near, NodeId far) -> std::string;
// A reference the canvas draws between a symbol's file and another file, as a click opens it. Out: the first call from the symbol (or, for
// a class, one of its members) into the file, else the first symbol in the file it uses. In: the first call to the symbol from a
// function in the file, else the first symbol there that uses it.
auto referenceEdge(const CodeModel& model, NodeId symbol, NodeId file, bool outgoing) -> DrawnEdge;
// Selects a node and flies the camera to it, at the zoom it has: a symbol's row, a file's chip, a target's box.
auto jumpTo(const CodeModel& model, CanvasState& canvas, NodeId node) -> void;
// What a click on a drawn edge does: opens its flow at its step (the flow pane on that function, or its focused column when it shows it
// already), or jumps to its far end.
auto openEdge(const CodeModel& model, CanvasState& canvas, const DrawnEdge& edge) -> void;

template <typename Match>
auto firstCallTo(const CodeModel& model, NodeId function, Match matches) -> int32_t {
    const auto* flow = model.flow.flowOf(function);
    if (flow == nullptr) {
        return -1;
    }
    auto outline = outlineOf(model.graph, *flow);
    for (size_t i = 0; i < flow->steps.size(); i++) {
        if (outline.numbers[i] == 0) {
            continue;
        }
        const auto& step = flow->steps[i];
        if (step.kind == FlowKind::Call) {
            for (auto target : step.targets) {
                if (matches(target)) {
                    return (int32_t) i;
                }
            }
        } else if (step.kind == FlowKind::ThreadStart && step.callee != rootNode && matches(step.callee)) {
            return (int32_t) i;
        }
    }
    return -1;
}
