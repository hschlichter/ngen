#include "diffjson.h"

#include <algorithm>
#include <format>
#include <map>
#include <print>

namespace {

using Json = nlohmann::json;

auto brief(const CodeGraph& graph, NodeId id) -> Json {
    const auto& node = graph.node(id);
    return Json{{"id", id}, {"kind", nodeKindName(node.kind)}, {"full_name", node.fullName}};
}

auto hunksJson(const std::vector<Hunk>& hunks) -> Json {
    Json out = Json::array();
    for (const auto& hunk : hunks) {
        out.push_back(Json::array({hunk.oldStart, hunk.oldCount, hunk.newStart, hunk.newCount}));
    }
    return out;
}

auto fileJson(const FileDiff& file) -> Json {
    Json out{{"path", file.path}, {"added", file.added}, {"removed", file.removed}, {"hunks", file.hunks.size()}};
    if (file.oldPath != file.path) {
        out["old_path"] = file.oldPath;
    }
    if (file.created) {
        out["created"] = true;
    }
    if (file.deleted) {
        out["deleted"] = true;
    }
    if (file.untracked) {
        out["untracked"] = true;
    }
    if (file.binary) {
        out["binary"] = true;
    }
    if (file.submodule) {
        out["submodule"] = true;
    }
    return out;
}

// The order symbols are listed in: their file, then where they are declared.
auto declaredBefore(const CodeGraph& graph, NodeId a, NodeId b) -> bool {
    const auto& left = graph.node(a).declaration;
    const auto& right = graph.node(b).declaration;
    if (left.path != right.path) {
        return left.path < right.path;
    }
    if (left.beginLine != right.beginLine) {
        return left.beginLine < right.beginLine;
    }
    return graph.node(a).fullName < graph.node(b).fullName;
}

auto symbolJson(const CodeGraph& graph, const NodeChange& change, NodeId id) -> Json {
    const auto& node = graph.node(id);
    Json out{{"name", node.fullName}, {"kind", nodeKindName(node.kind)}, {"change", changeName(change.change)}};
    if (change.linesAdded > 0 || change.linesRemoved > 0) {
        out["added"] = change.linesAdded;
        out["removed"] = change.linesRemoved;
    }
    if (change.signature) {
        out["signature"] = true;
    }
    return out;
}

} // namespace

auto callName(const CodeGraph& graph, const FlowStep& step) -> std::string {
    if (step.callee != rootNode) {
        return graph.node(step.callee).fullName;
    }
    return step.text;
}

auto changesJson(const ChangeSet& changes, bool withIndex) -> Json {
    const auto& head = changes.head->graph;
    const auto& base = changes.base->graph;
    Json out;
    Json baseJson{
        {"asked", changes.tree.asked},
        {"revision", changes.tree.revision},
        {"label", changes.tree.label},
        {"build_model", changes.base->stats.buildModelFrom},
        {"linked", changes.tree.linked},
        {"checked_out", changes.tree.checkedOut},
        {"missing", changes.tree.missing},
    };
    if (withIndex) {
        baseJson["root"] = changes.tree.root.string();
        const auto& stats = changes.base->stats;
        out["base_index"] = Json{
            {"units", stats.units},
            {"from_cache", stats.unitsFromCache - stats.unitsFromSeed},
            {"from_seed", stats.unitsFromSeed},
            {"parsed", stats.unitsParsed},
            {"parsed_sources", stats.parsedSources},
            {"with_errors", stats.unitsWithErrors},
            {"ms", stats.parseMs},
        };
        out["compare_ms"] = changes.compareMs;
    }
    out["base"] = baseJson;

    // Lines, by file, and the files that are in no graph.
    Json files = Json::array();
    uint32_t added = 0;
    uint32_t removed = 0;
    std::vector<bool> outside(changes.lines.size(), false);
    for (auto index : changes.outside) {
        outside[index] = true;
    }
    for (size_t i = 0; i < changes.lines.size(); i++) {
        auto file = fileJson(changes.lines[i]);
        file["in_graph"] = !outside[i];
        files.push_back(file);
        added += changes.lines[i].added;
        removed += changes.lines[i].removed;
    }
    out["files"] = files;
    out["lines"] = Json{{"added", added}, {"removed", removed}};
    Json outsidePaths = Json::array();
    for (auto index : changes.outside) {
        outsidePaths.push_back(changes.lines[index].path);
    }
    out["outside_graph"] = outsidePaths;

    // Nodes by change and kind.
    std::map<std::string, std::map<std::string, uint32_t>> counts;
    for (const auto& [id, change] : changes.changed) {
        counts[std::string(changeName(change.change))][std::string(nodeKindName(head.node(id).kind))]++;
    }
    for (const auto& change : changes.removed) {
        counts["removed"][std::string(nodeKindName(base.node(change.base).kind))]++;
    }
    Json nodes = Json::object();
    for (const char* name : {"added", "changed", "removed"}) {
        nodes[name] = counts.contains(name) ? Json(counts[name]) : Json::object();
    }
    out["nodes"] = nodes;

    // By target or group, by file, by symbol: the head's, with the symbols the base had in each file.
    std::map<NodeId, std::vector<NodeId>> removedByFile;
    for (const auto& change : changes.removed) {
        const auto& node = base.node(change.base);
        if (!isSymbol(node.kind)) {
            continue;
        }
        auto file = changes.headOf.find(base.fileOf(change.base));
        if (file != changes.headOf.end()) {
            removedByFile[file->second].push_back(change.base);
        }
    }
    std::vector<NodeId> owners;
    for (const auto& [id, change] : changes.changed) {
        auto kind = head.node(id).kind;
        if (kind == NodeKind::Target || kind == NodeKind::HeaderGroup) {
            owners.push_back(id);
        }
    }
    std::ranges::sort(owners, [&head](NodeId a, NodeId b) {
        return head.node(a).fullName < head.node(b).fullName;
    });
    Json targets = Json::array();
    for (auto owner : owners) {
        const auto& ownerChange = changes.changed.at(owner);
        Json ownerJson{{"name", head.node(owner).fullName}, {"kind", nodeKindName(head.node(owner).kind)}, {"change", changeName(ownerChange.change)}, {"added", ownerChange.linesAdded}, {"removed", ownerChange.linesRemoved}};
        Json ownerFiles = Json::array();
        std::vector<NodeId> fileIds;
        for (auto child : head.children(owner)) {
            if (head.node(child).kind == NodeKind::File && changes.changed.contains(child)) {
                fileIds.push_back(child);
            }
        }
        std::ranges::sort(fileIds, [&head](NodeId a, NodeId b) {
            return head.node(a).fullName < head.node(b).fullName;
        });
        for (auto file : fileIds) {
            const auto& fileChange = changes.changed.at(file);
            Json fileJson{{"name", head.node(file).fullName}, {"change", changeName(fileChange.change)}, {"added", fileChange.linesAdded}, {"removed", fileChange.linesRemoved}};
            std::vector<NodeId> symbols;
            for (const auto& [id, change] : changes.changed) {
                if (isSymbol(head.node(id).kind) && head.fileOf(id) == file) {
                    symbols.push_back(id);
                }
            }
            std::ranges::sort(symbols, [&head](NodeId a, NodeId b) {
                return declaredBefore(head, a, b);
            });
            Json symbolsJson = Json::array();
            for (auto id : symbols) {
                symbolsJson.push_back(symbolJson(head, changes.changed.at(id), id));
            }
            if (auto gone = removedByFile.find(file); gone != removedByFile.end()) {
                auto ids = gone->second;
                std::ranges::sort(ids, [&base](NodeId a, NodeId b) {
                    return declaredBefore(base, a, b);
                });
                for (auto id : ids) {
                    symbolsJson.push_back(Json{{"name", base.node(id).fullName}, {"kind", nodeKindName(base.node(id).kind)}, {"change", "removed"}});
                }
            }
            fileJson["symbols"] = symbolsJson;
            ownerFiles.push_back(fileJson);
        }
        ownerJson["files"] = ownerFiles;
        targets.push_back(ownerJson);
    }
    out["targets"] = targets;
    // Files and targets only the base has.
    Json removedFiles = Json::array();
    for (const auto& change : changes.removed) {
        const auto& node = base.node(change.base);
        if (node.kind == NodeKind::File || node.kind == NodeKind::Target || node.kind == NodeKind::HeaderGroup) {
            removedFiles.push_back(Json{{"name", node.fullName}, {"kind", nodeKindName(node.kind)}, {"removed", change.linesRemoved}});
        }
    }
    out["removed"] = removedFiles;

    // Edges: counts by kind, and the links, includes and bases one by one.
    std::map<std::string, uint32_t> edgesAdded;
    std::map<std::string, uint32_t> edgesRemoved;
    Json edgeList = Json::object();
    for (const auto& edge : changes.edges) {
        std::string kind(edgeKindName(edge.kind));
        const auto& graph = edge.change == Change::Removed ? base : head;
        (edge.change == Change::Removed ? edgesRemoved : edgesAdded)[kind]++;
        if (edge.kind == EdgeKind::References) {
            continue;
        }
        edgeList[kind].push_back(Json{{"change", changeName(edge.change)}, {"from", graph.node(edge.from).fullName}, {"to", graph.node(edge.to).fullName}});
    }
    Json edges{{"added", edgesAdded}, {"removed", edgesRemoved}};
    for (const auto& [kind, list] : edgeList.items()) {
        edges[kind] = list;
    }
    out["edges"] = edges;

    // Flows.
    std::vector<const FlowChange*> flows;
    for (const auto& [function, change] : changes.flows) {
        flows.push_back(&change);
    }
    std::ranges::sort(flows, [&head](const FlowChange* a, const FlowChange* b) {
        return head.node(a->function).fullName < head.node(b->function).fullName;
    });
    Json flowsJson = Json::array();
    for (const auto* change : flows) {
        const auto* headFlow = changes.head->flow.flowOf(change->function);
        const auto* baseFlow = changes.base->flow.flowOf(change->baseFunction);
        Json added = Json::array();
        Json removedCalls = Json::array();
        Json moved = Json::array();
        for (const auto& call : change->calls) {
            if (call.change == Change::Added && call.moved) {
                moved.push_back(callName(head, headFlow->steps[(size_t) call.headStep]));
            } else if (call.change == Change::Added) {
                added.push_back(callName(head, headFlow->steps[(size_t) call.headStep]));
            } else if (call.change == Change::Removed && !call.moved) {
                removedCalls.push_back(callName(base, baseFlow->steps[(size_t) call.baseStep]));
            }
        }
        flowsJson.push_back(Json{
            {"function", head.node(change->function).fullName},
            {"calls_added", change->added},
            {"calls_removed", change->removed},
            {"calls_moved", change->moved},
            {"groups_added", change->groupsAdded},
            {"groups_removed", change->groupsRemoved},
            {"added", added},
            {"removed", removedCalls},
            {"moved", moved},
        });
    }
    out["flows"] = flowsJson;

    Json threads = Json::array();
    for (const auto& thread : changes.threads) {
        threads.push_back(Json{{"change", changeName(thread.change)}, {"program", thread.program}, {"name", thread.name}});
    }
    out["threads"] = threads;
    Json handOffs = Json::array();
    for (const auto& handOff : changes.handOffs) {
        const auto& graph = handOff.change == Change::Removed ? base : head;
        handOffs.push_back(Json{{"change", changeName(handOff.change)},
                                {"program", handOff.program},
                                {"from", handOff.from},
                                {"to", handOff.to},
                                {"writer", graph.node(handOff.writer).fullName},
                                {"reader", graph.node(handOff.reader).fullName}});
    }
    out["hand_offs"] = handOffs;
    out["hand_offs_inferred"] = true;
    Json reaches = Json::array();
    for (const auto& reach : changes.reaches) {
        Json from = Json::array();
        for (auto file : reach.from) {
            from.push_back(head.node(file).fullName);
        }
        reaches.push_back(Json{{"target", head.node(reach.target).fullName}, {"file", head.node(reach.file).fullName}, {"from", from}});
    }
    out["reaches"] = reaches;
    return out;
}

auto nodeChangeJson(const ChangeSet& changes, NodeId headId, NodeId baseId) -> Json {
    const auto& head = changes.head->graph;
    const auto& base = changes.base->graph;
    Json out;
    if (headId == rootNode) {
        const auto& node = base.node(baseId);
        out["node"] = brief(base, baseId);
        out["change"] = "removed";
        out["in_base_only"] = true;
        out["declaration"] = Json{{"path", node.declaration.path}, {"begin_line", node.declaration.beginLine}, {"end_line", node.declaration.endLine}};
        return out;
    }
    const auto& node = head.node(headId);
    out["node"] = brief(head, headId);
    const auto* change = nodeChangeOf(changes, headId);
    out["change"] = changeName(change != nullptr ? change->change : Change::None);
    if (change != nullptr) {
        out["lines_added"] = change->linesAdded;
        out["lines_removed"] = change->linesRemoved;
        if (change->signature) {
            out["signature"] = true;
        }
    }
    auto baseNode = changes.baseOf.find(headId);
    if (baseNode != changes.baseOf.end() && baseNode->second != rootNode) {
        const auto& was = base.node(baseNode->second);
        out["base"] = Json{{"full_name", was.fullName}, {"lines", was.lines}, {"definition", Json{{"path", was.definition.path}, {"begin_line", was.definition.beginLine}, {"end_line", was.definition.endLine}}}};
    }
    out["lines"] = node.lines;

    // The paths it is in, with the hunks that touch it.
    Json paths = Json::array();
    auto addPath = [&](const std::string& path, uint32_t begin, uint32_t end) {
        const auto* file = fileDiffOf(changes, path);
        if (file == nullptr) {
            return;
        }
        std::vector<Hunk> touching;
        for (const auto& hunk : file->hunks) {
            uint32_t first = hunk.newStart;
            uint32_t last = hunk.newCount > 0 ? hunk.newStart + hunk.newCount - 1 : hunk.newStart;
            if (end == 0 || (last >= begin && first <= end)) {
                touching.push_back(hunk);
            }
        }
        paths.push_back(Json{{"path", path}, {"added", file->added}, {"removed", file->removed}, {"hunks", hunksJson(touching)}});
    };
    if (node.kind == NodeKind::File) {
        for (const auto& path : node.paths) {
            addPath(path, 0, 0);
        }
    } else if (isSymbol(node.kind)) {
        addPath(node.definition.path, node.definition.beginLine, node.definition.endLine);
        if (node.declaration.path != node.definition.path) {
            addPath(node.declaration.path, node.declaration.beginLine, node.declaration.endLine);
        }
    }
    out["paths"] = paths;

    // Its members' changes, and the members only the base has.
    Json members = Json::array();
    std::vector<NodeId> stack(head.children(headId).begin(), head.children(headId).end());
    std::vector<NodeId> changedMembers;
    while (!stack.empty()) {
        auto id = stack.back();
        stack.pop_back();
        if (changes.changed.contains(id)) {
            changedMembers.push_back(id);
        }
        for (auto child : head.children(id)) {
            stack.push_back(child);
        }
    }
    std::ranges::sort(changedMembers, [&head](NodeId a, NodeId b) {
        return declaredBefore(head, a, b);
    });
    for (auto id : changedMembers) {
        members.push_back(symbolJson(head, changes.changed.at(id), id));
    }
    out["members"] = members;
    Json removedMembers = Json::array();
    if (auto gone = changes.removedMembers.find(headId); gone != changes.removedMembers.end()) {
        for (auto id : gone->second) {
            removedMembers.push_back(Json{{"name", base.node(id).fullName}, {"kind", nodeKindName(base.node(id).kind)}});
        }
    }
    out["removed_members"] = removedMembers;

    // Edges added and removed, by kind and direction.
    Json edges = Json::object();
    for (auto kind : {EdgeKind::Links, EdgeKind::Includes, EdgeKind::References, EdgeKind::Inherits}) {
        for (auto direction : {Direction::Out, Direction::In}) {
            Json added = Json::array();
            Json removed = Json::array();
            for (const auto* edge : edgeChangesOf(changes, headId, kind, direction)) {
                const auto& graph = edge->change == Change::Removed ? base : head;
                auto other = direction == Direction::Out ? edge->to : edge->from;
                (edge->change == Change::Removed ? removed : added).push_back(graph.node(other).fullName);
            }
            if (added.empty() && removed.empty()) {
                continue;
            }
            std::string key = std::string(edgeKindName(kind)) + (direction == Direction::Out ? "_out" : "_in");
            edges[key] = Json{{"added", added}, {"removed", removed}};
        }
    }
    out["edges"] = edges;

    // Its calls, when its flow changed.
    if (auto flow = changes.flows.find(headId); flow != changes.flows.end()) {
        const auto* headFlow = changes.head->flow.flowOf(headId);
        const auto* baseFlow = changes.base->flow.flowOf(flow->second.baseFunction);
        Json added = Json::array();
        Json removed = Json::array();
        Json moved = Json::array();
        for (const auto& call : flow->second.calls) {
            if (call.change == Change::Added) {
                (call.moved ? moved : added).push_back(callName(head, headFlow->steps[(size_t) call.headStep]));
            } else if (call.change == Change::Removed && !call.moved) {
                removed.push_back(callName(base, baseFlow->steps[(size_t) call.baseStep]));
            }
        }
        out["calls"] = Json{{"added", added}, {"removed", removed}, {"moved", moved}, {"groups_added", flow->second.groupsAdded}, {"groups_removed", flow->second.groupsRemoved}};
    }

    // What uses it, and whether that changed too.
    if (isSymbol(node.kind)) {
        Json usedBy = Json::array();
        std::map<std::string, std::string> users;
        for (const auto* edge : head.edgesOf(headId, EdgeKind::References, Direction::In)) {
            users[head.node(edge->from).fullName] = std::string(changeName(changeOf(changes, edge->from)));
        }
        for (const auto& [name, change] : users) {
            usedBy.push_back(Json{{"name", name}, {"change", change}});
        }
        out["used_by"] = usedBy;
    }
    return out;
}

auto printChanges(const ChangeSet& changes) -> void {
    auto json = changesJson(changes, false);
    std::println("base {} ({}), build model from {}", changes.tree.revision.substr(0, 12), changes.tree.label, json["base"]["build_model"].get<std::string>());
    std::println("files {}: +{} −{}; outside the graph {}", changes.lines.size(), json["lines"]["added"].get<uint32_t>(), json["lines"]["removed"].get<uint32_t>(), json["outside_graph"].size());
    for (const auto& path : json["outside_graph"]) {
        std::println("  {}", path.get<std::string>());
    }
    for (const char* change : {"added", "changed", "removed"}) {
        std::string line;
        for (const auto& [kind, count] : json["nodes"][change].items()) {
            line += std::format(" {} {},", kind, count.get<uint32_t>());
        }
        if (!line.empty()) {
            line.pop_back();
        }
        std::println("{}:{}", change, line);
    }
    auto glyph = [](const std::string& change) {
        return change == "added" ? "+" : change == "removed" ? "−"
                                                             : "~";
    };
    for (const auto& target : json["targets"]) {
        std::println("{} {} +{} −{}", glyph(target["change"]), target["name"].get<std::string>(), target["added"].get<uint32_t>(), target["removed"].get<uint32_t>());
        for (const auto& file : target["files"]) {
            std::println("  {} {} +{} −{}", glyph(file["change"]), file["name"].get<std::string>(), file["added"].get<uint32_t>(), file["removed"].get<uint32_t>());
            for (const auto& symbol : file["symbols"]) {
                std::println("      {} {:<8} {}{}", glyph(symbol["change"]), symbol["kind"].get<std::string>(), symbol["name"].get<std::string>(), symbol.value("signature", false) ? " (signature)" : "");
            }
        }
    }
    for (const auto& gone : json["removed"]) {
        std::println("− {} {}", gone["kind"].get<std::string>(), gone["name"].get<std::string>());
    }
    std::println("edges added: {}; removed: {}", json["edges"]["added"].dump(), json["edges"]["removed"].dump());
    for (const char* kind : {"links", "includes", "inherits"}) {
        if (!json["edges"].contains(kind)) {
            continue;
        }
        for (const auto& edge : json["edges"][kind]) {
            std::println("  {} {} {} -> {}", glyph(edge["change"]), kind, edge["from"].get<std::string>(), edge["to"].get<std::string>());
        }
    }
    for (const auto& flow : json["flows"]) {
        std::println("flow ~ {}: +{} −{} moved {}{}", flow["function"].get<std::string>(), flow["calls_added"].get<uint32_t>(), flow["calls_removed"].get<uint32_t>(), flow["calls_moved"].get<uint32_t>(), flow["groups_added"].get<uint32_t>() + flow["groups_removed"].get<uint32_t>() > 0 ? std::format("; groups +{} −{}", flow["groups_added"].get<uint32_t>(), flow["groups_removed"].get<uint32_t>()) : std::string());
        for (const auto& call : flow["added"]) {
            std::println("    + {}", call.get<std::string>());
        }
        for (const auto& call : flow["removed"]) {
            std::println("    − {}", call.get<std::string>());
        }
        for (const auto& call : flow["moved"]) {
            std::println("    ~ {} (moved)", call.get<std::string>());
        }
    }
    for (const auto& thread : json["threads"]) {
        std::println("thread {} {} in {}", glyph(thread["change"]), thread["name"].get<std::string>(), thread["program"].get<std::string>());
    }
    for (const auto& handOff : json["hand_offs"]) {
        std::println("hand-off {} {}: {} -> {} through {} / {} (inferred)", glyph(handOff["change"]), handOff["program"].get<std::string>(), handOff["from"].get<std::string>(), handOff["to"].get<std::string>(), handOff["writer"].get<std::string>(), handOff["reader"].get<std::string>());
    }
    for (const auto& reach : json["reaches"]) {
        std::println("new reach: {} includes {} (from {})", reach["target"].get<std::string>(), reach["file"].get<std::string>(), reach["from"].dump());
    }
}

auto printNodeChange(const Json& change) -> void {
    std::println("{}", change.dump(2));
}
