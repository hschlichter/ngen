#include "flownav.h"

#include "log.h"

#include <algorithm>
#include <format>
#include <set>

namespace {

// Selects a column's function, follows it, flies to its row (unless the selection was made on the graph, where it is already in sight) and
// points the drawer at it. The selection is the panes' own: followSelection leaves it.
auto show(const CodeModel& model, CanvasState& canvas, NodeId function, bool fly = true) -> void {
    canvas.selected = function;
    canvas.panesFollowed = function;
    canvas.flyRequested = fly;
    canvas.flySymbol = function;
    canvas.follow = function;
    if (canvas.drawerOpen) {
        canvas.showCode(function);
    }
}

auto columnFor(const CodeModel& model, NodeId function) -> FlowColumn {
    FlowColumn column{.function = function, .step = -1, .closed = {}};
    if (const auto* flow = model.flow.flowOf(function)) {
        auto outline = outlineOf(model.graph, *flow);
        for (size_t r = 0; r < outline.rows.size(); r++) {
            if (outline.rows[r].closed) {
                column.closed.push_back((uint32_t) r);
            }
        }
    }
    return column;
}

// Opens the groups a row is in, so it shows.
auto openAround(const FlowOutline& outline, FlowColumn& column, int32_t row) -> void {
    for (auto parent = outline.rows[(size_t) row].parent; parent >= 0; parent = outline.rows[(size_t) parent].parent) {
        std::erase(column.closed, (uint32_t) parent);
    }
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

auto openFlow(const CodeModel& model, CanvasState& canvas, NodeId function, bool fly) -> void {
    canvas.flowOpen = true;
    canvas.flowColumns.clear();
    canvas.flowColumns.push_back(columnFor(model, function));
    canvas.flowFocus = 0;
    show(model, canvas, function, fly);
    const auto* flow = model.flow.flowOf(function);
    LOG_EVENT("Code", "CodeFlowOpened", model.graph.node(function).fullName)
        .text(std::format("flow opened: {}, {} steps", model.graph.node(function).fullName, flow != nullptr ? flow->steps.size() : 0))
        .field("steps", (uint64_t) (flow != nullptr ? flow->steps.size() : 0));
}

auto openNode(const CodeModel& model, CanvasState& canvas, NodeId id) -> void {
    canvas.selected = id;
    if (!isSymbol(model.graph.node(id).kind)) {
        canvas.frameRequested = true;
        canvas.frameNode = id;
        return;
    }
    if (model.flow.flowOf(id) != nullptr) {
        openFlow(model, canvas, id);
        return;
    }
    canvas.showCode(id);
    canvas.flyRequested = true;
    canvas.flySymbol = id;
}
auto followSelection(const CodeModel& model, CanvasState& canvas) -> void {
    if (canvas.selected == canvas.panesFollowed) {
        return;
    }
    canvas.panesFollowed = canvas.selected;
    auto id = canvas.selected;
    if (id == rootNode || id >= model.graph.nodeCount()) {
        return;
    }
    if (canvas.flowOpen && model.flow.flowOf(id) != nullptr) {
        // A function already in a column is focused there, so the columns stepped into stay; another opens in the pane's place.
        auto column = std::ranges::find(canvas.flowColumns, id, &FlowColumn::function);
        if (column != canvas.flowColumns.end()) {
            canvas.flowFocus = (uint32_t) (column - canvas.flowColumns.begin());
            canvas.follow = id;
        } else {
            openFlow(model, canvas, id, false);
        }
    }
    if (canvas.drawerOpen && canvas.drawerNode != id && !codeFilesOf(model.graph, id).empty()) {
        canvas.showCode(id);
    }
}

auto closeFlow(CanvasState& canvas) -> void {
    clearFlow(canvas);
    canvas.flowOpen = false;
}

auto clearFlow(CanvasState& canvas) -> void {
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
    auto outline = outlineOf(model.graph, *flow);
    if (number > outline.calls.size()) {
        return false;
    }
    return selectFlowStepIndex(model, canvas, (int32_t) outline.calls[number - 1]);
}

auto selectFlowStepIndex(const CodeModel& model, CanvasState& canvas, int32_t index) -> bool {
    auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model.flow.flowOf(column->function) : nullptr;
    if (flow == nullptr || index < 0 || index >= (int32_t) flow->steps.size()) {
        return false;
    }
    auto outline = outlineOf(model.graph, *flow);
    if (outline.numbers[(size_t) index] == 0) {
        return false;
    }
    openAround(outline, *column, outline.rowOf[(size_t) index]);
    chooseStep(canvas, index);
    return true;
}

auto setFlowGroup(const CodeModel& model, CanvasState& canvas, uint32_t row, bool open) -> bool {
    auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model.flow.flowOf(column->function) : nullptr;
    if (flow == nullptr) {
        return false;
    }
    auto outline = outlineOf(model.graph, *flow);
    if (row >= outline.rows.size() || outline.rows[row].kind != FlowRowKind::Group) {
        return false;
    }
    std::erase(column->closed, row);
    if (!open) {
        column->closed.insert(std::ranges::lower_bound(column->closed, row), row);
    } else {
        openAround(outline, *column, (int32_t) row);
    }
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
    if (flow == nullptr || column->step < 0 || column->step >= (int32_t) flow->steps.size()) {
        return 0;
    }
    return outlineOf(model.graph, *flow).numbers[(size_t) column->step];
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

auto edgeLabel(const CodeModel& model, NodeId near, NodeId far) -> std::string {
    const auto& graph = model.graph;
    const auto& node = graph.node(far);
    auto owner = graph.ownerOf(far);
    if (owner == far || owner == graph.ownerOf(near)) {
        return node.kind == NodeKind::File ? node.name : node.fullName;
    }
    return std::format("{} › {}", graph.node(owner).name, node.kind == NodeKind::File ? node.name : node.fullName);
}

auto referenceEdge(const CodeModel& model, NodeId symbol, NodeId file, bool outgoing) -> DrawnEdge {
    const auto& graph = model.graph;
    DrawnEdge edge{.kind = "reference", .outgoing = outgoing, .near = symbol, .far = file};
    // The symbol and, for a class, its members: the ends on the selection's side.
    std::vector<NodeId> own{symbol};
    for (auto child : graph.children(symbol)) {
        own.push_back(child);
    }
    auto isOwn = [&](NodeId id) {
        return std::ranges::find(own, id) != own.end();
    };
    if (outgoing) {
        for (auto function : own) {
            auto step = firstCallTo(model, function, [&](NodeId target) {
                return graph.fileOf(target) == file && !isOwn(target);
            });
            if (step >= 0) {
                const auto& callee = model.flow.flowOf(function)->steps[(size_t) step];
                edge.flowFunction = function;
                edge.flowStep = step;
                edge.far = callee.kind == FlowKind::Call ? callee.targets.front() : callee.callee;
                for (auto target : callee.targets) {
                    if (graph.fileOf(target) == file) {
                        edge.far = target;
                        break;
                    }
                }
                break;
            }
        }
        if (edge.flowStep < 0) {
            for (auto function : own) {
                for (const auto* reference : graph.edgesOf(function, EdgeKind::References, Direction::Out)) {
                    if (graph.fileOf(reference->to) == file && !isOwn(reference->to)) {
                        edge.far = reference->to;
                        break;
                    }
                }
                if (edge.far != file) {
                    break;
                }
            }
        }
    } else {
        for (auto function : own) {
            for (const auto* reference : graph.edgesOf(function, EdgeKind::References, Direction::In)) {
                auto site = reference->site != rootNode ? reference->site : graph.fileOf(reference->from);
                if (site != file || isOwn(reference->from)) {
                    continue;
                }
                if (edge.far == file) {
                    edge.far = reference->from;
                }
                auto step = firstCallTo(model, reference->from, [&](NodeId target) {
                    return target == function;
                });
                if (step >= 0) {
                    edge.far = reference->from;
                    edge.flowFunction = reference->from;
                    edge.flowStep = step;
                    break;
                }
            }
            if (edge.flowStep >= 0) {
                break;
            }
        }
    }
    edge.label = edgeLabel(model, symbol, edge.far);
    return edge;
}

auto jumpTo(const CodeModel& model, CanvasState& canvas, NodeId node) -> void {
    const auto& layout = model.layout;
    canvas.selected = node;
    if (isSymbol(model.graph.node(node).kind)) {
        canvas.flyRequested = true;
        canvas.flySymbol = node;
        return;
    }
    float x = 0.0f;
    float y = 0.0f;
    if (const auto* box = layout.findBox(node)) {
        x = box->x + box->width * 0.5f;
        y = box->y + box->height * 0.5f;
    } else if (const auto* chip = layout.findChip(node)) {
        x = chip->x + chip->width * 0.5f;
        y = chip->y + chip->height * 0.5f;
    } else {
        return;
    }
    canvas.flyX = x;
    canvas.flyY = y;
    canvas.flyZoom = canvas.zoom;
    canvas.flyFrames = flyFrameCount;
}

auto openEdge(const CodeModel& model, CanvasState& canvas, const DrawnEdge& edge) -> void {
    const auto& graph = model.graph;
    if (edge.flowFunction != rootNode && edge.flowStep >= 0) {
        if (canvas.flowFunction() != edge.flowFunction) {
            openFlow(model, canvas, edge.flowFunction);
        }
        selectFlowStepIndex(model, canvas, edge.flowStep);
        LOG_EVENT("Code", "CodeEdgeOpened", graph.node(edge.flowFunction).fullName)
            .text(std::format("{} edge opened: flow of {}, step {}", edge.kind, graph.node(edge.flowFunction).fullName, flowStepNumber(model, canvas)))
            .field("kind", edge.kind)
            .field("step", (uint64_t) flowStepNumber(model, canvas));
        return;
    }
    jumpTo(model, canvas, edge.far);
    LOG_EVENT("Code", "CodeEdgeOpened", graph.node(edge.far).fullName)
        .text(std::format("{} edge opened: jumped to {}", edge.kind, graph.node(edge.far).fullName))
        .field("kind", edge.kind);
}
