#include "flownav.h"

#include "log.h"

#include <algorithm>
#include <format>
#include <set>

namespace {

auto defaultFold(const std::vector<FlowFold>& folds) -> int32_t {
    for (size_t i = 0; i < folds.size(); i++) {
        if (folds[i].step >= 0) {
            return (int32_t) i;
        }
    }
    return folds.empty() ? -1 : 0;
}

auto foldOfStep(const std::vector<FlowFold>& folds, int32_t index) -> int32_t {
    for (size_t i = 0; i < folds.size(); i++) {
        if (std::ranges::find(folds[i].calls, (uint32_t) index) != folds[i].calls.end()) {
            return (int32_t) i;
        }
    }
    for (size_t i = 0; i < folds.size(); i++) {
        if (std::ranges::find(folds[i].roots, (uint32_t) index) != folds[i].roots.end()) {
            return (int32_t) i;
        }
    }
    return -1;
}

// Selects a column's function, follows it, flies to its row and points the drawer at it.
auto show(const CodeModel& model, CanvasState& canvas, NodeId function) -> void {
    canvas.selected = function;
    canvas.flyRequested = true;
    canvas.flySymbol = function;
    canvas.follow = function;
    if (canvas.drawerOpen) {
        canvas.drawerNode = function;
    }
}

auto columnFor(const CodeModel& model, NodeId function) -> FlowColumn {
    const auto* flow = model.flow.flowOf(function);
    auto folds = flow != nullptr ? foldsOf(model.graph, *flow) : std::vector<FlowFold>{};
    return FlowColumn{.function = function, .fold = defaultFold(folds), .step = -1};
}

// A step chosen in the focused column: the columns right of it showed the old step's callee.
auto chooseStep(CanvasState& canvas, int32_t index) -> void {
    auto* column = canvas.focusedFlow();
    if (column->step != index) {
        canvas.flowColumns.resize(canvas.flowFocus + 1);
    }
    column = canvas.focusedFlow();
    column->step = index;
}

} // namespace

auto openFlow(const CodeModel& model, CanvasState& canvas, NodeId function) -> void {
    canvas.flowColumns.clear();
    canvas.flowColumns.push_back(columnFor(model, function));
    canvas.flowFocus = 0;
    show(model, canvas, function);
    const auto* flow = model.flow.flowOf(function);
    LOG_EVENT("Code", "CodeFlowOpened", model.graph.node(function).fullName)
        .text(std::format("flow opened: {}, {} steps", model.graph.node(function).fullName, flow != nullptr ? flow->steps.size() : 0))
        .field("steps", (uint64_t) (flow != nullptr ? flow->steps.size() : 0));
}

auto closeFlow(CanvasState& canvas) -> void {
    canvas.flowColumns.clear();
    canvas.flowFocus = 0;
}

auto focusFlowColumn(const CodeModel& model, CanvasState& canvas, uint32_t column) -> bool {
    if (column >= canvas.flowColumns.size()) {
        return false;
    }
    if (canvas.flowFocus != column) {
        canvas.flowFocus = column;
        show(model, canvas, canvas.flowColumns[column].function);
    }
    return true;
}

auto selectFlowStep(const CodeModel& model, CanvasState& canvas, uint32_t number) -> bool {
    const auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model.flow.flowOf(column->function) : nullptr;
    if (flow == nullptr || number == 0) {
        return false;
    }
    auto folds = foldsOf(model.graph, *flow);
    if (column->fold < 0 || column->fold >= (int32_t) folds.size()) {
        return false;
    }
    const auto& calls = folds[(size_t) column->fold].calls;
    if (number > calls.size()) {
        return false;
    }
    chooseStep(canvas, (int32_t) calls[number - 1]);
    return true;
}

auto selectFlowStepIndex(const CodeModel& model, CanvasState& canvas, int32_t index) -> bool {
    auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model.flow.flowOf(column->function) : nullptr;
    if (flow == nullptr || index < 0 || index >= (int32_t) flow->steps.size()) {
        return false;
    }
    auto folds = foldsOf(model.graph, *flow);
    auto fold = foldOfStep(folds, index);
    if (fold >= 0) {
        column->fold = fold;
    }
    chooseStep(canvas, index);
    return true;
}

auto stepIn(const CodeModel& model, CanvasState& canvas) -> bool {
    const auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model.flow.flowOf(column->function) : nullptr;
    if (flow == nullptr || column->step < 0 || column->step >= (int32_t) flow->steps.size()) {
        return false;
    }
    const auto& step = flow->steps[(size_t) column->step];
    NodeId callee = !step.targets.empty() ? step.targets.front() : step.callee;
    if (callee == rootNode || !isSymbol(model.graph.node(callee).kind)) {
        return false;
    }
    auto from = column->function;
    uint32_t next = canvas.flowFocus + 1;
    if (next >= canvas.flowColumns.size() || canvas.flowColumns[next].function != callee) {
        canvas.flowColumns.resize(next);
        canvas.flowColumns.push_back(columnFor(model, callee));
    }
    canvas.flowFocus = next;
    show(model, canvas, callee);
    LOG_EVENT("Code", "CodeFlowSteppedIn", model.graph.node(callee).fullName)
        .text(std::format("stepped into {} from {}", model.graph.node(callee).fullName, model.graph.node(from).fullName))
        .field("depth", (uint64_t) next);
    return true;
}

auto stepBack(const CodeModel& model, CanvasState& canvas) -> bool {
    if (canvas.flowColumns.size() < 2) {
        return false;
    }
    canvas.flowColumns.pop_back();
    canvas.flowFocus = (uint32_t) canvas.flowColumns.size() - 1;
    show(model, canvas, canvas.flowColumns.back().function);
    return true;
}

auto flowStepNumber(const CodeModel& model, const CanvasState& canvas) -> uint32_t {
    const auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model.flow.flowOf(column->function) : nullptr;
    if (flow == nullptr || column->step < 0) {
        return 0;
    }
    auto folds = foldsOf(model.graph, *flow);
    if (column->fold < 0 || column->fold >= (int32_t) folds.size()) {
        return 0;
    }
    const auto& calls = folds[(size_t) column->fold].calls;
    auto it = std::ranges::find(calls, (uint32_t) column->step);
    return it != calls.end() ? (uint32_t) (it - calls.begin()) + 1 : 0;
}

auto threadsProgramFor(const CodeModel& model, const CanvasState& canvas, NodeId function) -> const ProgramThreads* {
    if (function != rootNode) {
        if (const auto* own = model.flow.programOf(model.graph.ownerOf(function))) {
            return own;
        }
    }
    // Stepped in from a program's main: that program's threads.
    if (!canvas.flowColumns.empty()) {
        if (const auto* root = model.flow.programOf(model.graph.ownerOf(canvas.flowColumns.front().function))) {
            return root;
        }
    }
    if (const auto* chosen = model.flow.programOf(canvas.threadsProgram)) {
        return chosen;
    }
    const ProgramThreads* best = nullptr;
    for (const auto& program : model.flow.programs) {
        if (best == nullptr || program.threads.size() > best->threads.size() ||
            (program.threads.size() == best->threads.size() && model.graph.node(program.program).name < model.graph.node(best->program).name)) {
            best = &program;
        }
    }
    return best;
}

auto stepHandsTo(const CodeModel& model, const ProgramThreads& program, NodeId function, const FlowStep& step) -> std::vector<uint32_t> {
    if (step.kind != FlowKind::Call || step.targets.empty()) {
        return {};
    }
    uint64_t mask = 0;
    if (auto it = program.threadMask.find(function); it != program.threadMask.end()) {
        mask = it->second;
    }
    std::set<NodeId> reached;
    for (auto target : step.targets) {
        auto functions = reachFrom(model.flow, target);
        reached.insert(functions.begin(), functions.end());
        reached.insert(target);
    }
    std::set<uint32_t> to;
    for (const auto& handOff : program.handOffs) {
        if (handOff.shared || (mask & (uint64_t{1} << handOff.from)) == 0 || !reached.contains(handOff.writer)) {
            continue;
        }
        to.insert(handOff.to);
    }
    return {to.begin(), to.end()};
}
