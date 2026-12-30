#include "treemapoverlay.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <format>
#include <set>

namespace {

auto plural(uint32_t count, std::string_view one, std::string_view many) -> std::string {
    return std::format("{} {}", count, count == 1 ? one : many);
}

auto addFunctions(const CodeModel& model, OverlayData& data) -> void {
    for (const auto& node : model.graph.allNodes()) {
        if (!isFunction(node.kind) || !node.defined || node.vendored) {
            continue;
        }
        if (data.overlay == TreemapOverlay::Length) {
            data.items[node.id] = OverlayItem{.value = node.lines};
        } else {
            data.items[node.id] = OverlayItem{.value = node.branches, .extra = node.nesting};
        }
    }
}

auto addTypes(const CodeModel& model, OverlayData& data) -> void {
    const auto& graph = model.graph;
    for (const auto& node : graph.allNodes()) {
        if (!isType(node.kind) || !node.defined || node.vendored) {
            continue;
        }
        OverlayItem item;
        for (auto child : graph.children(node.id)) {
            auto kind = graph.node(child).kind;
            item.value += kind == NodeKind::Field ? 1 : 0;
            item.extra += kind == NodeKind::Method ? 1 : 0;
        }
        data.items[node.id] = item;
    }
}

auto addUsage(const CodeModel& model, OverlayData& data) -> void {
    const auto& graph = model.graph;
    // A call through a base class refers to the base's method: an override has its users too.
    std::unordered_map<NodeId, std::vector<NodeId>> basesOf;
    for (const auto& [base, overriders] : model.flow.overriders) {
        for (auto overrider : overriders) {
            basesOf[overrider].push_back(base);
        }
    }
    for (const auto& node : graph.allNodes()) {
        bool counted = isFunction(node.kind) || isType(node.kind);
        // Nothing in the code names a main or a destructor to use it.
        if (!counted || !node.defined || node.vendored || node.name == "main" || node.name.starts_with("~")) {
            continue;
        }
        std::vector<NodeId> methods{node.id};
        for (size_t i = 0; i < methods.size(); i++) {
            if (auto bases = basesOf.find(methods[i]); bases != basesOf.end()) {
                for (auto base : bases->second) {
                    if (std::ranges::find(methods, base) == methods.end()) {
                        methods.push_back(base);
                    }
                }
            }
        }
        std::set<NodeId> files;
        for (auto method : methods) {
            for (auto kind : {EdgeKind::References, EdgeKind::Inherits}) {
                for (const auto* edge : graph.edgesOf(method, kind, Direction::In)) {
                    files.insert(edge->site != rootNode ? edge->site : graph.fileOf(edge->from));
                }
            }
        }
        // A constructor or an operator is used without its name, which the index does not see: no reference says nothing about it.
        bool unnamed = node.kind == NodeKind::Method && (node.name == graph.node(node.parent).name || node.name.starts_with("operator"));
        if (files.empty() && (unnamed || node.name.starts_with("operator"))) {
            continue;
        }
        data.items[node.id] = OverlayItem{.value = (uint32_t) files.size()};
    }
}

auto addChurn(const CodeModel& model, OverlayData& data) -> void {
    if (!model.historyError.empty()) {
        data.note = "git gave no history: " + model.historyError;
        return;
    }
    for (const auto& node : model.graph.allNodes()) {
        if (node.kind != NodeKind::File || node.vendored) {
            continue;
        }
        // A commit that changed both the header and the source is one.
        std::set<uint32_t> commits;
        for (const auto& path : node.paths) {
            if (auto found = model.history.commitsOf.find(path); found != model.history.commitsOf.end()) {
                commits.insert(found->second.begin(), found->second.end());
            }
        }
        data.items[node.id] = OverlayItem{.value = (uint32_t) commits.size()};
    }
}

// The symbols a node stands for: itself and its members, a file's, a target's.
auto symbolsUnder(const CodeGraph& graph, NodeId id) -> std::set<NodeId> {
    std::set<NodeId> out;
    std::vector<NodeId> open{id};
    while (!open.empty()) {
        auto each = open.back();
        open.pop_back();
        if (isSymbol(graph.node(each).kind)) {
            out.insert(each);
        }
        for (auto child : graph.children(each)) {
            open.push_back(child);
        }
    }
    return out;
}

auto addRelations(const CodeModel& model, OverlayData& data) -> void {
    const auto& graph = model.graph;
    if (data.subject == rootNode) {
        data.note = "Select a symbol, a file or a target to see what it uses and what uses it.";
        return;
    }
    auto own = symbolsUnder(graph, data.subject);
    if (own.empty()) {
        data.note = "The selection has no symbols of its own.";
        return;
    }
    for (auto symbol : own) {
        for (auto kind : {EdgeKind::References, EdgeKind::Inherits}) {
            for (const auto* edge : graph.edgesOf(symbol, kind, Direction::Out)) {
                if (!own.contains(edge->to)) {
                    data.items[edge->to] = OverlayItem{.value = 1, .relation = relationUses};
                }
            }
        }
    }
    std::vector<NodeId> step(own.begin(), own.end());
    std::set<NodeId> seen = own;
    for (uint32_t distance = 1; distance <= relationSteps && !step.empty(); distance++) {
        std::vector<NodeId> next;
        for (auto symbol : step) {
            for (auto kind : {EdgeKind::References, EdgeKind::Inherits}) {
                for (const auto* edge : graph.edgesOf(symbol, kind, Direction::In)) {
                    if (!seen.insert(edge->from).second) {
                        continue;
                    }
                    next.push_back(edge->from);
                    // The steps are its own to the selection, also when the selection uses it directly.
                    auto& item = data.items[edge->from];
                    item.relation |= relationUsedBy;
                    item.value = distance;
                }
            }
        }
        step = std::move(next);
    }
    if (data.items.empty()) {
        data.note = "Nothing uses the selection, and it uses nothing of the project's.";
    }
}

// Every value to 4, then two bins for each doubling: round numbers, and as wide in the long tail as the colour scale is there.
auto makeBins(const CodeModel& model, OverlayData& data) -> void {
    if (data.items.empty()) {
        return;
    }
    uint32_t first = data.overlay == TreemapOverlay::Length || data.overlay == TreemapOverlay::Relations ? 1 : 0;
    uint32_t largest = first;
    for (const auto& [id, item] : data.items) {
        largest = std::max(largest, item.value);
    }
    std::vector<uint32_t> edges;
    for (uint32_t value = first; value <= 4; value++) {
        edges.push_back(value);
    }
    for (uint32_t power = 4; power <= largest && power < (1u << 30); power *= 2) {
        edges.push_back(power + power / 2);
        edges.push_back(power * 2);
    }
    for (size_t i = 0; i < edges.size() && edges[i] <= largest; i++) {
        data.bins.push_back(OverlayBin{.from = edges[i], .to = i + 1 < edges.size() ? edges[i + 1] - 1 : edges[i]});
    }
    for (const auto& [id, item] : data.items) {
        auto bin = std::ranges::find_if(data.bins, [&item](const OverlayBin& each) {
            return item.value >= each.from && item.value <= each.to;
        });
        if (bin != data.bins.end()) {
            bin->count++;
            bin->lines += model.graph.node(id).lines;
        }
    }
}

} // namespace

auto overlayInfos() -> const std::vector<OverlayInfo>& {
    static const std::vector<OverlayInfo> infos{
        {.overlay = TreemapOverlay::None, .name = "none", .title = "None", .description = "Symbols in their kind's colour"},
        {.overlay = TreemapOverlay::Length,
         .name = "length",
         .title = "Function length",
         .unit = "lines",
         .items = "functions",
         .description = "Functions by their lines: where the long ones are",
         .low = 5,
         .high = 300},
        {.overlay = TreemapOverlay::Branching,
         .name = "branching",
         .title = "Branching",
         .unit = "branches and loops",
         .items = "functions",
         .description = "Functions by their ifs, else ifs, switches and loops: tangled code, whatever its length",
         .low = 0,
         .high = 40},
        {.overlay = TreemapOverlay::Types,
         .name = "types",
         .title = "Types",
         .unit = "fields",
         .items = "types",
         .description = "Classes, structs and enums in their kind's colour, stronger with more fields: where the data is",
         .low = 0,
         .high = 40},
        {.overlay = TreemapOverlay::Usage,
         .name = "usage",
         .title = "Usage",
         .unit = "files",
         .items = "functions and types",
         .description = "Functions and types by the files that use them: the hubs, and what nothing refers to",
         .low = 1,
         .high = 40},
        {.overlay = TreemapOverlay::Churn,
         .name = "churn",
         .title = "Churn",
         .unit = "commits",
         .items = "files",
         .description = std::format("Files by the commits that changed them in the last {} days: where the work is", churnDays),
         .low = 0,
         .high = 60},
        {.overlay = TreemapOverlay::Relations,
         .name = "relations",
         .title = "Relations",
         .unit = "steps",
         .items = "symbols",
         .description = std::format("What the selection uses, and what uses it up to {} steps away: how far a change reaches", relationSteps),
         .low = 1,
         .high = relationSteps},
    };
    return infos;
}

auto overlayInfo(TreemapOverlay overlay) -> const OverlayInfo& {
    const auto& info = overlayInfos()[(size_t) overlay];
    assert(info.overlay == overlay && "overlayInfos has the enum's order");
    return info;
}

auto parseOverlay(std::string_view name, TreemapOverlay& out) -> bool {
    for (const auto& info : overlayInfos()) {
        if (info.name == name) {
            out = info.overlay;
            return true;
        }
    }
    return false;
}

auto overlayNames() -> std::string {
    std::string out;
    for (const auto& info : overlayInfos()) {
        out += out.empty() ? "" : ", ";
        out += info.name;
    }
    return out;
}

auto makeOverlay(const CodeModel& model, TreemapOverlay overlay, NodeId subject) -> OverlayData {
    OverlayData data;
    data.overlay = overlay;
    switch (overlay) {
        case TreemapOverlay::None:
            return data;
        case TreemapOverlay::Length:
        case TreemapOverlay::Branching:
            addFunctions(model, data);
            break;
        case TreemapOverlay::Types:
            addTypes(model, data);
            break;
        case TreemapOverlay::Usage:
            addUsage(model, data);
            break;
        case TreemapOverlay::Churn:
            addChurn(model, data);
            break;
        case TreemapOverlay::Relations:
            data.subject = subject;
            addRelations(model, data);
            break;
    }
    if (data.items.empty() && data.note.empty()) {
        data.note = "Nothing to show.";
    }
    for (const auto& [id, item] : data.items) {
        data.ranked.push_back(id);
    }
    bool nearest = overlay == TreemapOverlay::Relations;
    std::ranges::sort(data.ranked, [&](NodeId a, NodeId b) {
        auto first = data.items.at(a);
        auto second = data.items.at(b);
        if (nearest && first.relation != second.relation) {
            // What a change to the selection reaches comes before what it uses.
            return (first.relation & relationUsedBy) > (second.relation & relationUsedBy) || ((first.relation & relationUsedBy) == (second.relation & relationUsedBy) && first.relation > second.relation);
        }
        if (first.value != second.value) {
            return nearest ? first.value < second.value : first.value > second.value;
        }
        const auto& firstName = model.graph.node(a).fullName;
        const auto& secondName = model.graph.node(b).fullName;
        return firstName != secondName ? firstName < secondName : a < b;
    });
    makeBins(model, data);
    return data;
}

auto overlayOf(const CodeModel& model, TreemapState& state, NodeId selected) -> const OverlayData* {
    if (state.overlay == TreemapOverlay::None) {
        state.overlayData = nullptr;
        state.overlayModel = nullptr;
        return nullptr;
    }
    auto subject = state.overlay == TreemapOverlay::Relations ? selected : rootNode;
    if (state.overlayData == nullptr || state.overlayModel != &model || state.overlayData->overlay != state.overlay || state.overlayData->subject != subject) {
        state.overlayData = std::make_shared<const OverlayData>(makeOverlay(model, state.overlay, subject));
        state.overlayModel = &model;
    }
    return state.overlayData.get();
}

auto overlayStrength(TreemapOverlay overlay, uint32_t value) -> float {
    const auto& info = overlayInfo(overlay);
    auto low = std::log1p((float) info.low);
    auto high = std::log1p((float) info.high);
    auto at = std::clamp((std::log1p((float) value) - low) / (high - low), 0.0f, 1.0f);
    // Near the selection is strong.
    return overlay == TreemapOverlay::Relations ? 1.0f - at : at;
}

auto overlayShows(const TreemapState& state, uint32_t value) -> bool {
    return (!state.overlayFrom || value >= *state.overlayFrom) && (!state.overlayTo || value <= *state.overlayTo);
}

auto overlayShownCount(const OverlayData& data, const TreemapState& state) -> uint32_t {
    return (uint32_t) std::ranges::count_if(data.items, [&state](const auto& each) {
        return overlayShows(state, each.second.value);
    });
}

auto overlayNodeFor(const OverlayData& data, NodeId node, NodeId file) -> NodeId {
    if (data.items.contains(node)) {
        return node;
    }
    return data.items.contains(file) ? file : rootNode;
}

auto overlayRangeText(uint32_t from, uint32_t to) -> std::string {
    return from == to ? std::format("{}", from) : std::format("{}–{}", from, to);
}

auto overlayFullestBin(const OverlayData& data) -> uint32_t {
    uint32_t most = 1;
    for (const auto& bin : data.bins) {
        most = std::max(most, bin.count);
    }
    return most;
}

auto overlayRelationName(uint8_t relation) -> std::string_view {
    switch (relation) {
        case relationUses:
            return "used by it";
        case relationUsedBy:
            return "uses it";
        case relationUses | relationUsedBy:
            return "both";
        default:
            return "";
    }
}

auto overlayText(const CodeModel& model, const OverlayData& data, NodeId node) -> std::string {
    auto found = data.items.find(node);
    if (found == data.items.end()) {
        return {};
    }
    const auto& item = found->second;
    switch (data.overlay) {
        case TreemapOverlay::None:
            break;
        case TreemapOverlay::Length:
            return plural(item.value, "line", "lines");
        case TreemapOverlay::Branching:
            return item.value == 0 ? "no branches or loops" : std::format("{}, nested {} deep", plural(item.value, "branch or loop", "branches and loops"), item.extra);
        case TreemapOverlay::Types:
            return std::format("{}, {}", plural(item.value, "field", "fields"), plural(item.extra, "method", "methods"));
        case TreemapOverlay::Usage:
            return item.value == 0 ? "no reference found" : "used from " + plural(item.value, "file", "files");
        case TreemapOverlay::Churn:
            return std::format("{} in {} days", plural(item.value, "commit", "commits"), model.history.days);
        case TreemapOverlay::Relations: {
            auto name = model.graph.node(data.subject).name;
            if (item.relation == relationUses) {
                return std::format("used by {}", name);
            }
            auto text = item.value == 1 ? std::format("uses {}", name) : std::format("reaches {} in {} steps", name, item.value);
            return (item.relation & relationUses) != 0 ? text + " and is used by it" : text;
        }
    }
    return {};
}
