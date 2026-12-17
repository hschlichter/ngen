#include "codediff.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <unordered_set>

namespace {

// Past this many cells, two flows' calls are not aligned by subsequence: the middle that differs is all removed and all added.
constexpr size_t alignLimit = 4u << 20;

// What names a node across commits: a target, header group or file by its full name, a symbol by its USR and the target it is in (each
// program's `main` shares one USR), anything else by its kind and full name.
auto nodeKey(const CodeGraph& graph, NodeId id) -> std::string {
    const auto& node = graph.node(id);
    switch (node.kind) {
        case NodeKind::Project:
            return "P";
        case NodeKind::Target:
            return "T\n" + node.fullName;
        case NodeKind::HeaderGroup:
            return "G\n" + node.fullName;
        case NodeKind::File:
            return "F\n" + node.fullName;
        default:
            break;
    }
    const auto& owner = graph.node(graph.ownerOf(id)).name;
    if (!node.usr.empty()) {
        return "S\n" + node.usr + "\n" + owner;
    }
    return std::string("N\n") + std::string(nodeKindName(node.kind)) + "\n" + node.fullName + "\n" + owner;
}

auto packEdge(EdgeKind kind, NodeId from, NodeId to) -> uint64_t {
    return ((uint64_t) kind << 60) | ((uint64_t) from << 30) | (uint64_t) to;
}

struct LineCount {
    uint32_t lines = 0;
    bool touched = false;
};

// The lines of [begin, end] a file's hunks add (the head's side) or remove (the base's side). A hunk with nothing on this side touches
// the range when it falls inside it: lines removed (or added) between two of the range's lines.
auto countLines(const FileDiff* file, uint32_t begin, uint32_t end, bool headSide) -> LineCount {
    LineCount out;
    if (file == nullptr || begin == 0) {
        return out;
    }
    for (const auto& hunk : file->hunks) {
        uint32_t start = headSide ? hunk.newStart : hunk.oldStart;
        uint32_t count = headSide ? hunk.newCount : hunk.oldCount;
        if (count == 0) {
            if (begin <= start && start < end) {
                out.touched = true;
            }
            continue;
        }
        uint32_t first = std::max(start, begin);
        uint32_t last = std::min(start + count - 1, end);
        if (first <= last) {
            out.lines += last - first + 1;
            out.touched = true;
        }
    }
    return out;
}

// Aligns two sequences of keys by their longest common subsequence: each entry is (base index, head index), -1 for the side without one,
// in the order of both.
auto alignKeys(const std::vector<std::string>& base, const std::vector<std::string>& head) -> std::vector<std::pair<int32_t, int32_t>> {
    std::vector<std::pair<int32_t, int32_t>> out;
    size_t prefix = 0;
    while (prefix < base.size() && prefix < head.size() && base[prefix] == head[prefix]) {
        out.emplace_back((int32_t) prefix, (int32_t) prefix);
        prefix++;
    }
    size_t suffix = 0;
    while (suffix < base.size() - prefix && suffix < head.size() - prefix && base[base.size() - 1 - suffix] == head[head.size() - 1 - suffix]) {
        suffix++;
    }
    size_t n = base.size() - prefix - suffix;
    size_t m = head.size() - prefix - suffix;
    if (n > 0 && m > 0 && (n + 1) * (m + 1) <= alignLimit) {
        // table[i][j]: the common subsequence's length of base[prefix + i ...] and head[prefix + j ...] (the middle only).
        std::vector<uint32_t> table((n + 1) * (m + 1), 0);
        auto at = [&table, m](size_t i, size_t j) -> uint32_t& {
            return table[i * (m + 1) + j];
        };
        for (size_t i = n; i-- > 0;) {
            for (size_t j = m; j-- > 0;) {
                if (base[prefix + i] == head[prefix + j]) {
                    at(i, j) = at(i + 1, j + 1) + 1;
                } else {
                    at(i, j) = std::max(at(i + 1, j), at(i, j + 1));
                }
            }
        }
        size_t i = 0;
        size_t j = 0;
        while (i < n && j < m) {
            if (base[prefix + i] == head[prefix + j]) {
                out.emplace_back((int32_t) (prefix + i), (int32_t) (prefix + j));
                i++;
                j++;
            } else if (at(i + 1, j) >= at(i, j + 1)) {
                out.emplace_back((int32_t) (prefix + i), -1);
                i++;
            } else {
                out.emplace_back(-1, (int32_t) (prefix + j));
                j++;
            }
        }
        for (; i < n; i++) {
            out.emplace_back((int32_t) (prefix + i), -1);
        }
        for (; j < m; j++) {
            out.emplace_back(-1, (int32_t) (prefix + j));
        }
    } else {
        for (size_t i = 0; i < n; i++) {
            out.emplace_back((int32_t) (prefix + i), -1);
        }
        for (size_t j = 0; j < m; j++) {
            out.emplace_back(-1, (int32_t) (prefix + j));
        }
    }
    for (size_t k = 0; k < suffix; k++) {
        out.emplace_back((int32_t) (base.size() - suffix + k), (int32_t) (head.size() - suffix + k));
    }
    return out;
}

class Comparison {
public:
    Comparison(ChangeSet& changes) : out(changes), base(changes.base->graph), head(changes.head->graph) {
    }

    auto run() -> void {
        indexLines();
        match();
        pairSignatures();
        markNodes();
        compareEdges();
        compareFlows();
        compareThreads();
        findReaches();
        rollUp();
        findOutside();
    }

private:
    auto headOfNode(NodeId id) const -> NodeId {
        auto it = out.headOf.find(id);
        return it != out.headOf.end() ? it->second : rootNode;
    }
    auto baseOfNode(NodeId id) const -> NodeId {
        auto it = out.baseOf.find(id);
        return it != out.baseOf.end() ? it->second : rootNode;
    }
    auto pair(NodeId baseId, NodeId headId) -> void {
        if (out.baseOf.contains(headId) || out.headOf.contains(baseId)) {
            return;
        }
        out.baseOf[headId] = baseId;
        out.headOf[baseId] = headId;
    }

    auto indexLines() -> void {
        for (const auto& file : out.lines) {
            if (!file.deleted) {
                byPath[file.path] = &file;
            }
            if (!file.created) {
                byOldPath[file.oldPath] = &file;
                if (file.oldPath != file.path) {
                    renamed[file.oldPath] = file.path;
                }
            }
        }
    }

    auto match() -> void {
        pair(rootNode, rootNode);
        std::unordered_map<std::string, NodeId> headByKey;
        std::unordered_map<std::string, NodeId> headFileOfPath;
        for (const auto& node : head.allNodes()) {
            if (node.id == rootNode) {
                continue;
            }
            headByKey.emplace(nodeKey(head, node.id), node.id);
            if (node.kind == NodeKind::File) {
                for (const auto& path : node.paths) {
                    headFileOfPath.emplace(path, node.id);
                }
            }
        }
        for (const auto& node : base.allNodes()) {
            if (node.id == rootNode) {
                continue;
            }
            // A file git found renamed matches the file its new path is in.
            if (node.kind == NodeKind::File) {
                bool matched = false;
                for (const auto& path : node.paths) {
                    auto to = renamed.find(path);
                    if (to == renamed.end()) {
                        continue;
                    }
                    auto file = headFileOfPath.find(to->second);
                    if (file != headFileOfPath.end()) {
                        pair(node.id, file->second);
                        matched = true;
                        break;
                    }
                }
                if (matched) {
                    continue;
                }
            }
            auto it = headByKey.find(nodeKey(base, node.id));
            if (it != headByKey.end()) {
                pair(node.id, it->second);
            }
        }
    }

    // A symbol whose parameters changed has a new USR: the one removed and the one added with the same full name, kind and target are one.
    auto pairSignatures() -> void {
        auto key = [](const CodeGraph& graph, NodeId id) {
            const auto& node = graph.node(id);
            return std::string(nodeKindName(node.kind)) + "\n" + node.fullName + "\n" + graph.node(graph.ownerOf(id)).name;
        };
        std::map<std::string, std::vector<NodeId>> headUnmatched;
        std::map<std::string, std::vector<NodeId>> baseUnmatched;
        for (const auto& node : head.allNodes()) {
            if (isSymbol(node.kind) && !out.baseOf.contains(node.id)) {
                headUnmatched[key(head, node.id)].push_back(node.id);
            }
        }
        for (const auto& node : base.allNodes()) {
            if (isSymbol(node.kind) && !out.headOf.contains(node.id)) {
                baseUnmatched[key(base, node.id)].push_back(node.id);
            }
        }
        for (const auto& [name, heads] : headUnmatched) {
            auto bases = baseUnmatched.find(name);
            if (bases == baseUnmatched.end() || heads.size() != 1 || bases->second.size() != 1) {
                continue;
            }
            pair(bases->second.front(), heads.front());
            signatures.insert(heads.front());
        }
    }

    // A symbol's lines on one side: its definition, and its declaration where that is elsewhere.
    auto symbolLines(const CodeGraph& graph, NodeId id, bool headSide) -> LineCount {
        const auto& node = graph.node(id);
        LineCount total;
        auto add = [&](const SourceRange& range) {
            const auto& paths = headSide ? byPath : byOldPath;
            auto file = paths.find(range.path);
            auto count = countLines(file != paths.end() ? file->second : nullptr, range.beginLine, range.endLine, headSide);
            total.lines += count.lines;
            total.touched = total.touched || count.touched;
        };
        add(node.definition);
        if (node.declaration.path != node.definition.path || node.declaration.beginLine != node.definition.beginLine) {
            add(node.declaration);
        }
        return total;
    }

    auto fileLines(const Node& node, bool headSide, uint32_t& added, uint32_t& removed) -> bool {
        bool any = false;
        for (const auto& path : node.paths) {
            const auto& paths = headSide ? byPath : byOldPath;
            auto file = paths.find(path);
            if (file == paths.end()) {
                continue;
            }
            any = true;
            added += file->second->added;
            removed += file->second->removed;
        }
        return any;
    }

    auto markNodes() -> void {
        for (const auto& node : head.allNodes()) {
            if (node.id == rootNode) {
                continue;
            }
            NodeChange change;
            change.head = node.id;
            change.base = baseOfNode(node.id);
            if (node.kind == NodeKind::File) {
                bool inLines = fileLines(node, true, change.linesAdded, change.linesRemoved);
                if (change.base == rootNode) {
                    change.change = Change::Added;
                } else if (inLines) {
                    change.change = Change::Changed;
                }
            } else if (isSymbol(node.kind)) {
                auto headLines = symbolLines(head, node.id, true);
                change.linesAdded = headLines.lines;
                if (change.base == rootNode) {
                    change.change = Change::Added;
                } else {
                    auto baseLines = symbolLines(base, change.base, false);
                    change.linesRemoved = baseLines.lines;
                    change.signature = signatures.contains(node.id);
                    if (headLines.touched || baseLines.touched || change.signature) {
                        change.change = Change::Changed;
                    }
                }
            } else if (change.base == rootNode) {
                change.change = Change::Added;
            }
            if (change.change != Change::None) {
                out.changed[node.id] = change;
            }
        }
        for (const auto& node : base.allNodes()) {
            if (node.id == rootNode || out.headOf.contains(node.id)) {
                continue;
            }
            NodeChange change;
            change.change = Change::Removed;
            change.base = node.id;
            if (node.kind == NodeKind::File) {
                fileLines(node, false, change.linesAdded, change.linesRemoved);
            } else if (isSymbol(node.kind)) {
                change.linesRemoved = symbolLines(base, node.id, false).lines;
            }
            out.removed.push_back(change);
            auto parent = headOfNode(node.parent);
            if (parent != rootNode && isSymbol(head.node(parent).kind)) {
                out.removedMembers[parent].push_back(node.id);
            }
        }
        std::ranges::sort(out.removed, [this](const NodeChange& a, const NodeChange& b) {
            return base.node(a.base).fullName < base.node(b.base).fullName;
        });
        for (auto& [parent, members] : out.removedMembers) {
            std::ranges::sort(members, [this](NodeId a, NodeId b) {
                const auto& left = base.node(a).declaration;
                const auto& right = base.node(b).declaration;
                if (left.path != right.path) {
                    return left.path < right.path;
                }
                return left.beginLine < right.beginLine;
            });
        }
    }

    auto compareEdges() -> void {
        const EdgeKind kinds[] = {EdgeKind::Links, EdgeKind::Includes, EdgeKind::References, EdgeKind::Inherits};
        auto counted = [&kinds](EdgeKind kind) {
            return std::ranges::find(kinds, kind) != std::end(kinds);
        };
        std::unordered_set<uint64_t> headEdges;
        for (const auto& edge : head.allEdges()) {
            if (counted(edge.kind)) {
                headEdges.insert(packEdge(edge.kind, edge.from, edge.to));
            }
        }
        std::unordered_set<uint64_t> baseMapped;
        std::unordered_set<uint64_t> removedSeen;
        for (const auto& edge : base.allEdges()) {
            if (!counted(edge.kind)) {
                continue;
            }
            auto from = headOfNode(edge.from);
            auto to = headOfNode(edge.to);
            bool both = (from != rootNode || edge.from == rootNode) && (to != rootNode || edge.to == rootNode);
            if (both) {
                auto mapped = packEdge(edge.kind, from, to);
                baseMapped.insert(mapped);
                if (headEdges.contains(mapped)) {
                    continue;
                }
            }
            if (removedSeen.insert(packEdge(edge.kind, edge.from, edge.to)).second) {
                out.edges.push_back(EdgeChange{.change = Change::Removed, .kind = edge.kind, .from = edge.from, .to = edge.to});
            }
        }
        std::unordered_set<uint64_t> addedSeen;
        for (const auto& edge : head.allEdges()) {
            if (!counted(edge.kind)) {
                continue;
            }
            auto packed = packEdge(edge.kind, edge.from, edge.to);
            if (baseMapped.contains(packed) || !addedSeen.insert(packed).second) {
                continue;
            }
            out.edges.push_back(EdgeChange{.change = Change::Added, .kind = edge.kind, .from = edge.from, .to = edge.to});
        }
        std::ranges::sort(out.edges, [this](const EdgeChange& a, const EdgeChange& b) {
            if (a.kind != b.kind) {
                return a.kind < b.kind;
            }
            if (a.change != b.change) {
                return a.change < b.change;
            }
            const auto& graphA = a.change == Change::Removed ? base : head;
            const auto& graphB = b.change == Change::Removed ? base : head;
            const auto& fromA = graphA.node(a.from).fullName;
            const auto& fromB = graphB.node(b.from).fullName;
            if (fromA != fromB) {
                return fromA < fromB;
            }
            return graphA.node(a.to).fullName < graphB.node(b.to).fullName;
        });
        // A target whose links changed has changed.
        for (const auto& edge : out.edges) {
            if (edge.kind != EdgeKind::Links) {
                continue;
            }
            auto from = edge.change == Change::Removed ? headOfNode(edge.from) : edge.from;
            if (from != rootNode && !out.changed.contains(from)) {
                out.changed[from] = NodeChange{.change = Change::Changed, .head = from, .base = baseOfNode(from)};
            }
        }
    }

    // A call's key: its kind and its callee as the head names it (a base callee the head has no node for keeps its own name), or the
    // call as written when it lands on no project function.
    auto callKey(const FlowStep& step, bool baseSide) -> std::string {
        std::string kind(flowKindName(step.kind));
        if (step.callee == rootNode) {
            return kind + "\ntext\n" + step.text;
        }
        if (!baseSide) {
            return kind + "\n" + nodeKey(head, step.callee);
        }
        auto inHead = headOfNode(step.callee);
        if (inHead != rootNode) {
            return kind + "\n" + nodeKey(head, inHead);
        }
        return kind + "\nbase\n" + nodeKey(base, step.callee);
    }

    auto compareFlows() -> void {
        for (const auto& [function, flow] : out.head->flow.flows) {
            auto baseFunction = baseOfNode(function);
            const auto* baseFlow = baseFunction != rootNode ? out.base->flow.flowOf(baseFunction) : nullptr;
            if (baseFlow == nullptr) {
                continue;
            }
            auto headOutline = outlineOf(head, flow);
            auto baseOutline = outlineOf(base, *baseFlow);
            std::vector<std::string> headKeys;
            std::vector<std::string> baseKeys;
            for (auto step : headOutline.calls) {
                headKeys.push_back(callKey(flow.steps[step], false));
            }
            for (auto step : baseOutline.calls) {
                baseKeys.push_back(callKey(baseFlow->steps[step], true));
            }
            FlowChange change;
            change.function = function;
            change.baseFunction = baseFunction;
            change.stepChange.assign(flow.steps.size(), Change::None);
            change.stepMoved.assign(flow.steps.size(), 0);
            change.rowChange.assign(headOutline.rows.size(), Change::None);
            for (auto [baseIndex, headIndex] : alignKeys(baseKeys, headKeys)) {
                CallChange call;
                call.baseStep = baseIndex >= 0 ? (int32_t) baseOutline.calls[(size_t) baseIndex] : -1;
                call.headStep = headIndex >= 0 ? (int32_t) headOutline.calls[(size_t) headIndex] : -1;
                if (baseIndex < 0) {
                    call.change = Change::Added;
                } else if (headIndex < 0) {
                    call.change = Change::Removed;
                }
                change.calls.push_back(call);
            }
            // A call removed in one place and added in another, to the same callee, moved.
            std::map<std::string, std::vector<size_t>> removedByKey;
            for (size_t i = 0; i < change.calls.size(); i++) {
                if (change.calls[i].change == Change::Removed) {
                    removedByKey[callKey(baseFlow->steps[(size_t) change.calls[i].baseStep], true)].push_back(i);
                }
            }
            for (auto& call : change.calls) {
                if (call.change != Change::Added) {
                    continue;
                }
                auto it = removedByKey.find(callKey(flow.steps[(size_t) call.headStep], false));
                if (it == removedByKey.end() || it->second.empty()) {
                    continue;
                }
                call.moved = true;
                change.calls[it->second.front()].moved = true;
                it->second.erase(it->second.begin());
            }
            for (const auto& call : change.calls) {
                if (call.moved) {
                    if (call.change == Change::Added) {
                        change.moved++;
                        change.stepChange[(size_t) call.headStep] = Change::Changed;
                        change.stepMoved[(size_t) call.headStep] = 1;
                    }
                } else if (call.change == Change::Added) {
                    change.added++;
                    change.stepChange[(size_t) call.headStep] = Change::Added;
                } else if (call.change == Change::Removed) {
                    change.removed++;
                }
            }
            // Groups align by kind and heading.
            std::vector<std::string> headGroups;
            std::vector<uint32_t> headGroupRows;
            std::vector<std::string> baseGroups;
            for (uint32_t row = 0; row < headOutline.rows.size(); row++) {
                const auto& each = headOutline.rows[row];
                if (each.kind == FlowRowKind::Group) {
                    headGroups.push_back(std::string(flowGroupKindName(each.group)) + "\n" + each.title);
                    headGroupRows.push_back(row);
                }
            }
            for (const auto& each : baseOutline.rows) {
                if (each.kind == FlowRowKind::Group) {
                    baseGroups.push_back(std::string(flowGroupKindName(each.group)) + "\n" + each.title);
                }
            }
            for (auto [baseIndex, headIndex] : alignKeys(baseGroups, headGroups)) {
                if (baseIndex < 0) {
                    change.groupsAdded++;
                    change.rowChange[headGroupRows[(size_t) headIndex]] = Change::Added;
                } else if (headIndex < 0) {
                    change.groupsRemoved++;
                }
            }
            if (change.added + change.removed + change.moved + change.groupsAdded + change.groupsRemoved == 0) {
                continue;
            }
            // A group whose calls changed has changed; a removed call changes the group the head's call before it is in.
            auto markGroups = [&](int32_t row) {
                while (row >= 0) {
                    if (headOutline.rows[(size_t) row].kind == FlowRowKind::Group && change.rowChange[(size_t) row] == Change::None) {
                        change.rowChange[(size_t) row] = Change::Changed;
                    }
                    row = headOutline.rows[(size_t) row].parent;
                }
            };
            int32_t lastHeadStep = -1;
            for (const auto& call : change.calls) {
                if (call.headStep >= 0) {
                    lastHeadStep = call.headStep;
                    if (call.change != Change::None) {
                        markGroups(headOutline.rows[(size_t) headOutline.rowOf[(size_t) call.headStep]].parent);
                    }
                } else if (lastHeadStep >= 0) {
                    markGroups(headOutline.rows[(size_t) headOutline.rowOf[(size_t) lastHeadStep]].parent);
                }
            }
            out.flows[function] = std::move(change);
        }
    }

    auto compareThreads() -> void {
        std::map<std::string, const ProgramThreads*> headPrograms;
        std::map<std::string, const ProgramThreads*> basePrograms;
        for (const auto& program : out.head->flow.programs) {
            headPrograms[head.node(program.program).name] = &program;
        }
        for (const auto& program : out.base->flow.programs) {
            basePrograms[base.node(program.program).name] = &program;
        }
        std::set<std::string> names;
        for (const auto& [name, program] : headPrograms) {
            names.insert(name);
        }
        for (const auto& [name, program] : basePrograms) {
            names.insert(name);
        }
        auto writerKey = [this](NodeId id, bool baseSide) -> std::string {
            if (!baseSide) {
                return nodeKey(head, id);
            }
            auto inHead = headOfNode(id);
            return inHead != rootNode ? nodeKey(head, inHead) : "base\n" + nodeKey(base, id);
        };
        for (const auto& name : names) {
            auto headIt = headPrograms.find(name);
            auto baseIt = basePrograms.find(name);
            const ProgramThreads* headProgram = headIt != headPrograms.end() ? headIt->second : nullptr;
            const ProgramThreads* baseProgram = baseIt != basePrograms.end() ? baseIt->second : nullptr;
            std::set<std::string> headThreads;
            std::set<std::string> baseThreads;
            if (headProgram != nullptr) {
                for (const auto& thread : headProgram->threads) {
                    headThreads.insert(thread.name);
                }
            }
            if (baseProgram != nullptr) {
                for (const auto& thread : baseProgram->threads) {
                    baseThreads.insert(thread.name);
                }
            }
            for (const auto& thread : headThreads) {
                if (!baseThreads.contains(thread)) {
                    out.threads.push_back(ThreadChange{.change = Change::Added, .program = name, .name = thread});
                }
            }
            for (const auto& thread : baseThreads) {
                if (!headThreads.contains(thread)) {
                    out.threads.push_back(ThreadChange{.change = Change::Removed, .program = name, .name = thread});
                }
            }
            // Hand-offs through infrastructure every thread shares are left out, as the flow pane leaves them out.
            auto keysOf = [&](const ProgramThreads* program, bool baseSide) {
                std::map<std::string, const HandOff*> keys;
                if (program == nullptr) {
                    return keys;
                }
                for (const auto& handOff : program->handOffs) {
                    if (handOff.shared) {
                        continue;
                    }
                    auto key = program->threads[handOff.from].name + "\n" + program->threads[handOff.to].name + "\n" + writerKey(handOff.writer, baseSide) + "\n" + writerKey(handOff.reader, baseSide);
                    keys.emplace(key, &handOff);
                }
                return keys;
            };
            auto headKeys = keysOf(headProgram, false);
            auto baseKeys = keysOf(baseProgram, true);
            for (const auto& [key, handOff] : headKeys) {
                if (!baseKeys.contains(key)) {
                    out.handOffs.push_back(HandOffChange{.change = Change::Added, .program = name, .from = headProgram->threads[handOff->from].name, .to = headProgram->threads[handOff->to].name, .writer = handOff->writer, .reader = handOff->reader});
                }
            }
            for (const auto& [key, handOff] : baseKeys) {
                if (!headKeys.contains(key)) {
                    out.handOffs.push_back(HandOffChange{.change = Change::Removed, .program = name, .from = baseProgram->threads[handOff->from].name, .to = baseProgram->threads[handOff->to].name, .writer = handOff->writer, .reader = handOff->reader});
                }
            }
        }
    }

    // The files a target's files include, outside the target, with the files that include each.
    static auto reachOf(const CodeGraph& graph, NodeId target) -> std::map<NodeId, std::vector<NodeId>> {
        std::map<NodeId, std::vector<NodeId>> reach;
        for (auto file : graph.children(target)) {
            if (graph.node(file).kind != NodeKind::File) {
                continue;
            }
            for (const auto* edge : graph.edgesOf(file, EdgeKind::Includes, Direction::Out)) {
                if (graph.ownerOf(edge->to) != target) {
                    reach[edge->to].push_back(file);
                }
            }
        }
        return reach;
    }

    auto findReaches() -> void {
        for (const auto& node : head.allNodes()) {
            if (node.kind != NodeKind::Target || node.vendored) {
                continue;
            }
            auto baseTarget = baseOfNode(node.id);
            if (baseTarget == rootNode) {
                continue;
            }
            std::set<NodeId> before;
            for (const auto& [file, from] : reachOf(base, baseTarget)) {
                before.insert(headOfNode(file));
            }
            for (const auto& [file, from] : reachOf(head, node.id)) {
                if (baseOfNode(file) == rootNode || before.contains(file)) {
                    continue;
                }
                out.reaches.push_back(NewReach{.target = node.id, .file = file, .from = from});
            }
        }
    }

    // A node whose member, file or symbol changed, was added or was removed has changed; its lines are its files'.
    auto rollUp() -> void {
        std::vector<NodeId> starts;
        for (const auto& [id, change] : out.changed) {
            starts.push_back(id);
        }
        for (const auto& change : out.removed) {
            auto parent = headOfNode(base.node(change.base).parent);
            if (parent != rootNode) {
                starts.push_back(parent);
                if (!out.changed.contains(parent)) {
                    out.changed[parent] = NodeChange{.change = Change::Changed, .head = parent, .base = baseOfNode(parent)};
                }
            }
        }
        std::ranges::sort(starts);
        for (auto id : starts) {
            for (auto parent = head.node(id).parent; parent != rootNode; parent = head.node(parent).parent) {
                auto it = out.changed.find(parent);
                if (it != out.changed.end()) {
                    continue;
                }
                out.changed[parent] = NodeChange{.change = Change::Changed, .head = parent, .base = baseOfNode(parent)};
            }
        }
        // A target's or group's lines are its files'.
        for (auto& [id, change] : out.changed) {
            const auto& node = head.node(id);
            if (node.kind != NodeKind::Target && node.kind != NodeKind::HeaderGroup) {
                continue;
            }
            change.linesAdded = 0;
            change.linesRemoved = 0;
            for (auto child : head.children(id)) {
                auto it = out.changed.find(child);
                if (it != out.changed.end() && head.node(child).kind == NodeKind::File) {
                    change.linesAdded += it->second.linesAdded;
                    change.linesRemoved += it->second.linesRemoved;
                }
            }
            for (const auto& removed : out.removed) {
                const auto& gone = base.node(removed.base);
                if (gone.kind == NodeKind::File && headOfNode(gone.parent) == id) {
                    change.linesRemoved += removed.linesRemoved;
                }
            }
        }
    }

    auto findOutside() -> void {
        std::unordered_set<std::string> headPaths;
        std::unordered_set<std::string> basePaths;
        for (const auto& node : head.allNodes()) {
            if (node.kind == NodeKind::File) {
                headPaths.insert(node.paths.begin(), node.paths.end());
            }
        }
        for (const auto& node : base.allNodes()) {
            if (node.kind == NodeKind::File) {
                basePaths.insert(node.paths.begin(), node.paths.end());
            }
        }
        for (uint32_t i = 0; i < out.lines.size(); i++) {
            const auto& file = out.lines[i];
            if (!headPaths.contains(file.path) && !basePaths.contains(file.oldPath)) {
                out.outside.push_back(i);
            }
        }
    }

    ChangeSet& out;
    const CodeGraph& base;
    const CodeGraph& head;
    std::unordered_map<std::string, const FileDiff*> byPath;
    std::unordered_map<std::string, const FileDiff*> byOldPath;
    std::unordered_map<std::string, std::string> renamed;
    std::unordered_set<NodeId> signatures;
};

} // namespace

auto compareModels(std::shared_ptr<const CodeModel> base, std::shared_ptr<const CodeModel> head, std::vector<FileDiff> lines, BaseTree tree) -> ChangeSet {
    auto start = std::chrono::steady_clock::now();
    ChangeSet changes;
    changes.tree = std::move(tree);
    changes.base = std::move(base);
    changes.head = std::move(head);
    changes.lines = std::move(lines);
    Comparison(changes).run();
    changes.compareMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return changes;
}

auto nodeChangeOf(const ChangeSet& changes, NodeId head) -> const NodeChange* {
    auto it = changes.changed.find(head);
    return it != changes.changed.end() ? &it->second : nullptr;
}

auto changeOf(const ChangeSet& changes, NodeId head) -> Change {
    const auto* change = nodeChangeOf(changes, head);
    return change != nullptr ? change->change : Change::None;
}

auto changeName(Change change) -> std::string_view {
    switch (change) {
        case Change::None:
            return "none";
        case Change::Added:
            return "added";
        case Change::Changed:
            return "changed";
        case Change::Removed:
            return "removed";
    }
    return "none";
}

auto changeGlyph(Change change) -> const char* {
    switch (change) {
        case Change::None:
            return " ";
        case Change::Added:
            return "+";
        case Change::Changed:
            return "~";
        case Change::Removed:
            return "\xe2\x88\x92";
    }
    return " ";
}

auto fileDiffOf(const ChangeSet& changes, const std::string& path) -> const FileDiff* {
    for (const auto& file : changes.lines) {
        if (file.path == path) {
            return &file;
        }
    }
    return nullptr;
}

auto edgeChangesOf(const ChangeSet& changes, NodeId head, EdgeKind kind, Direction direction) -> std::vector<const EdgeChange*> {
    std::vector<const EdgeChange*> out;
    auto baseNode = changes.baseOf.find(head);
    for (const auto& edge : changes.edges) {
        if (edge.kind != kind) {
            continue;
        }
        NodeId end = direction == Direction::Out ? edge.from : edge.to;
        if (edge.change == Change::Added && end == head) {
            out.push_back(&edge);
        } else if (edge.change == Change::Removed && baseNode != changes.baseOf.end() && end == baseNode->second) {
            out.push_back(&edge);
        }
    }
    return out;
}
