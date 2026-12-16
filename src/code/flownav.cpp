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

auto show(const CodeModel& model, CanvasState& canvas, NodeId function, int32_t fold, int32_t step) -> void {
    canvas.flowNode = function;
    canvas.selected = function;
    canvas.flyRequested = true;
    canvas.flySymbol = function;
    canvas.follow = function;
    if (canvas.drawerOpen) {
        canvas.drawerNode = function;
    }
    const auto* flow = model.flow.flowOf(function);
    auto folds = flow != nullptr ? foldsOf(model.graph, *flow) : std::vector<FlowFold>{};
    canvas.flowFold = fold >= 0 && fold < (int32_t) folds.size() ? fold : defaultFold(folds);
    canvas.flowStep = flow != nullptr && step >= 0 && step < (int32_t) flow->steps.size() ? step : -1;
}

} // namespace

auto openFlow(const CodeModel& model, CanvasState& canvas, NodeId function) -> void {
    canvas.flowTrail.clear();
    show(model, canvas, function, -1, -1);
    const auto* flow = model.flow.flowOf(function);
    LOG_EVENT("Code", "CodeFlowOpened", model.graph.node(function).fullName)
        .text(std::format("flow opened: {}, {} steps", model.graph.node(function).fullName, flow != nullptr ? flow->steps.size() : 0))
        .field("steps", (uint64_t) (flow != nullptr ? flow->steps.size() : 0));
}

auto closeFlow(CanvasState& canvas) -> void {
    canvas.flowNode = rootNode;
    canvas.flowFold = -1;
    canvas.flowStep = -1;
    canvas.flowTrail.clear();
}

auto selectFlowStep(const CodeModel& model, CanvasState& canvas, uint32_t number) -> bool {
    const auto* flow = model.flow.flowOf(canvas.flowNode);
    if (flow == nullptr || number == 0) {
        return false;
    }
    auto folds = foldsOf(model.graph, *flow);
    if (canvas.flowFold < 0 || canvas.flowFold >= (int32_t) folds.size()) {
        return false;
    }
    const auto& calls = folds[(size_t) canvas.flowFold].calls;
    if (number > calls.size()) {
        return false;
    }
    canvas.flowStep = (int32_t) calls[number - 1];
    return true;
}

auto selectFlowStepIndex(const CodeModel& model, CanvasState& canvas, int32_t index) -> bool {
    const auto* flow = model.flow.flowOf(canvas.flowNode);
    if (flow == nullptr || index < 0 || index >= (int32_t) flow->steps.size()) {
        return false;
    }
    auto folds = foldsOf(model.graph, *flow);
    auto fold = foldOfStep(folds, index);
    if (fold >= 0) {
        canvas.flowFold = fold;
    }
    canvas.flowStep = index;
    return true;
}

auto stepIn(const CodeModel& model, CanvasState& canvas) -> bool {
    const auto* flow = model.flow.flowOf(canvas.flowNode);
    if (flow == nullptr || canvas.flowStep < 0 || canvas.flowStep >= (int32_t) flow->steps.size()) {
        return false;
    }
    const auto& step = flow->steps[(size_t) canvas.flowStep];
    NodeId callee = !step.targets.empty() ? step.targets.front() : step.callee;
    if (callee == rootNode || !isSymbol(model.graph.node(callee).kind)) {
        return false;
    }
    canvas.flowTrail.push_back(FlowTrailEntry{.function = canvas.flowNode, .fold = canvas.flowFold, .step = canvas.flowStep});
    show(model, canvas, callee, -1, -1);
    LOG_EVENT("Code", "CodeFlowSteppedIn", model.graph.node(callee).fullName)
        .text(std::format("stepped into {} from {}", model.graph.node(callee).fullName, model.graph.node(canvas.flowTrail.back().function).fullName))
        .field("depth", (uint64_t) canvas.flowTrail.size());
    return true;
}

auto stepBack(const CodeModel& model, CanvasState& canvas) -> bool {
    if (canvas.flowTrail.empty()) {
        return false;
    }
    auto entry = canvas.flowTrail.back();
    canvas.flowTrail.pop_back();
    show(model, canvas, entry.function, entry.fold, entry.step);
    return true;
}

auto flowStepNumber(const CodeModel& model, const CanvasState& canvas) -> uint32_t {
    const auto* flow = model.flow.flowOf(canvas.flowNode);
    if (flow == nullptr || canvas.flowStep < 0) {
        return 0;
    }
    auto folds = foldsOf(model.graph, *flow);
    if (canvas.flowFold < 0 || canvas.flowFold >= (int32_t) folds.size()) {
        return 0;
    }
    const auto& calls = folds[(size_t) canvas.flowFold].calls;
    auto it = std::ranges::find(calls, (uint32_t) canvas.flowStep);
    return it != calls.end() ? (uint32_t) (it - calls.begin()) + 1 : 0;
}

auto threadsProgramFor(const CodeModel& model, const CanvasState& canvas, NodeId function) -> const ProgramThreads* {
    if (function != rootNode) {
        if (const auto* own = model.flow.programOf(model.graph.ownerOf(function))) {
            return own;
        }
    }
    // Stepped in from a program's main: that program's threads.
    if (!canvas.flowTrail.empty()) {
        if (const auto* root = model.flow.programOf(model.graph.ownerOf(canvas.flowTrail.front().function))) {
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
