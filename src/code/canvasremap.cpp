#include "canvasremap.h"

#include "log.h"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>

auto keepTreemapPlace(const TreemapLayout& from, const TreemapLayout& to, TreemapState& state) -> void {
    auto& camera = state.camera;
    camera.flyFrames = 0;
    bool wholeMap = state.viewportWidth >= from.worldWidth * camera.zoom && state.viewportHeight >= from.worldHeight * camera.zoom;
    auto point = pointAt(from, camera.centreX, camera.centreY);
    if (wholeMap || point.tile == nullptr || !point.row) {
        state.fitRequested = state.fitRequested || wholeMap;
        return;
    }
    auto line = lineAt(*point.tile, *point.row);
    if (line.path == nullptr) {
        return;
    }
    // The file may be shorter now, or gone.
    auto rows = rowOfLine(to, line.path->path, line.line);
    if (!rows) {
        rows = rowOfLine(to, line.path->path, 0);
    }
    if (!rows) {
        return;
    }
    const auto& tile = to.tiles[rows->tile];
    auto was = rowRects(from, *point.tile, *point.row, *point.row).front();
    auto now = rowRects(to, tile, rows->firstRow, rows->firstRow).front();
    camera.centreX = now.x + (camera.centreX - was.x) / was.width * now.width;
    camera.centreY = now.y + (camera.centreY - was.y) / was.height * now.height;
    camera.zoom = std::clamp(camera.zoom * point.tile->textScale / tile.textScale, camera.minZoom, camera.maxZoom);
}

auto showTreemapVendored(const CodeModel* model, TreemapState& state, bool show) -> void {
    if (show == state.vendored) {
        return;
    }
    if (model != nullptr) {
        keepTreemapPlace(treemapOf(*model, state.vendored), treemapOf(*model, show), state);
    }
    state.vendored = show;
}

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
    mapOrRoot(canvas.treemap.showNode);
    mapOrRoot(canvas.treemap.followed);
    canvas.treemap.overlayData = nullptr;
    canvas.treemap.overlayModel = nullptr;
    keepTreemapPlace(treemapOf(before, canvas.treemap.vendored), treemapOf(after, canvas.treemap.vendored), canvas.treemap);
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
