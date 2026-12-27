#include "canvasremap.h"

#include "log.h"

#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>

auto remapCanvas(const CodeModel& before, const CodeModel& after, CanvasState& canvas) -> void {
    std::map<std::pair<NodeKind, std::string>, NodeId> byName;
    for (const auto& node : after.graph.allNodes()) {
        byName.emplace(std::make_pair(node.kind, node.fullName), node.id);
    }
    size_t lost = 0;
    // A node of the old model, as the new one numbers it; none when it is gone (or the id was never a node).
    auto map = [&](NodeId id) -> std::optional<NodeId> {
        if (id == rootNode) {
            return rootNode;
        }
        if (id >= before.graph.nodeCount()) {
            return std::nullopt;
        }
        const auto& node = before.graph.node(id);
        auto found = byName.find(std::make_pair(node.kind, node.fullName));
        if (found == byName.end()) {
            return std::nullopt;
        }
        return found->second;
    };
    auto mapOrRoot = [&](NodeId& id) {
        auto mapped = map(id);
        if (!mapped) {
            lost++;
        }
        id = mapped.value_or(rootNode);
    };
    mapOrRoot(canvas.frameNode);
    mapOrRoot(canvas.selected);
    mapOrRoot(canvas.drawerNode);
    mapOrRoot(canvas.follow);
    mapOrRoot(canvas.panesFollowed);
    mapOrRoot(canvas.threadsProgram);
    mapOrRoot(canvas.flySymbol);
    // The columns after one whose function is gone followed its selected step: they go with it. A column's step and closed groups are its
    // flow's rows, kept while the flow has as many steps.
    std::vector<FlowColumn> columns;
    for (auto column : canvas.flowColumns) {
        auto function = map(column.function);
        if (!function) {
            lost++;
            break;
        }
        auto old = before.flow.flows.find(column.function);
        auto now = after.flow.flows.find(*function);
        bool sameSteps = old != before.flow.flows.end() && now != after.flow.flows.end() && old->second.steps.size() == now->second.steps.size();
        if (!sameSteps) {
            column.step = -1;
            column.closed.clear();
        }
        column.function = *function;
        columns.push_back(std::move(column));
    }
    canvas.flowColumns = std::move(columns);
    if (canvas.flowFocus >= canvas.flowColumns.size()) {
        canvas.flowFocus = canvas.flowColumns.empty() ? 0 : (uint32_t) canvas.flowColumns.size() - 1;
    }
    canvas.history.remap(map);
    LOG_EVENT("Code", "CodeCanvasRemapped", "canvas")
        .text(std::format("the canvas follows the new index: {} of what it showed is gone from it", lost))
        .field("lost", (uint64_t) lost);
}
