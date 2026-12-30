#include "codegraph.h"

#include <algorithm>
#include <cctype>
#include <map>

auto CodeGraph::addNode(Node node) -> NodeId {
    node.id = (NodeId) nodes.size();
    nodes.push_back(std::move(node));
    return nodes.back().id;
}

auto CodeGraph::addEdge(Edge edge) -> void {
    edges.push_back(edge);
}

auto CodeGraph::finish() -> void {
    childLists.assign(nodes.size(), {});
    outLists.assign(nodes.size(), {});
    inLists.assign(nodes.size(), {});
    byFullName.clear();
    byName.clear();
    for (const auto& node : nodes) {
        if (node.id != rootNode) {
            childLists[node.parent].push_back(node.id);
        }
        byFullName.emplace(node.fullName, node.id);
        byName.emplace(node.name, node.id);
    }
    for (uint32_t i = 0; i < edges.size(); i++) {
        outLists[edges[i].from].push_back(i);
        inLists[edges[i].to].push_back(i);
    }
}

auto CodeGraph::find(std::string_view name) const -> std::vector<NodeId> {
    std::vector<NodeId> out;
    auto [first, last] = byFullName.equal_range(std::string(name));
    for (auto it = first; it != last; ++it) {
        out.push_back(it->second);
    }
    if (out.empty()) {
        auto [nameFirst, nameLast] = byName.equal_range(std::string(name));
        for (auto it = nameFirst; it != nameLast; ++it) {
            out.push_back(it->second);
        }
    }
    std::ranges::sort(out);
    return out;
}

auto CodeGraph::search(std::string_view text, size_t limit) const -> std::vector<NodeId> {
    auto lower = [](std::string_view s) {
        std::string out(s);
        for (auto& c : out) {
            c = (char) std::tolower((unsigned char) c);
        }
        return out;
    };
    auto needle = lower(text);
    std::vector<NodeId> containers;
    std::vector<NodeId> symbols;
    for (const auto& node : nodes) {
        if (node.id == rootNode) {
            continue;
        }
        if (lower(node.fullName).find(needle) == std::string::npos) {
            continue;
        }
        if (isSymbol(node.kind)) {
            symbols.push_back(node.id);
        } else {
            containers.push_back(node.id);
        }
    }
    auto byLength = [&](NodeId a, NodeId b) {
        if (nodes[a].fullName.size() != nodes[b].fullName.size()) {
            return nodes[a].fullName.size() < nodes[b].fullName.size();
        }
        return nodes[a].fullName < nodes[b].fullName;
    };
    std::ranges::sort(containers, byLength);
    std::ranges::sort(symbols, byLength);
    containers.insert(containers.end(), symbols.begin(), symbols.end());
    if (containers.size() > limit) {
        containers.resize(limit);
    }
    return containers;
}

auto CodeGraph::children(NodeId id) const -> std::span<const NodeId> {
    return childLists[id];
}

auto CodeGraph::edgesOf(NodeId id, EdgeKind kind, Direction direction) const -> std::vector<const Edge*> {
    std::vector<const Edge*> out;
    const auto& list = direction == Direction::Out ? outLists[id] : inLists[id];
    for (auto index : list) {
        if (edges[index].kind == kind) {
            out.push_back(&edges[index]);
        }
    }
    return out;
}

auto CodeGraph::fileOf(NodeId id) const -> NodeId {
    while (id != rootNode) {
        if (nodes[id].kind == NodeKind::File) {
            return id;
        }
        id = nodes[id].parent;
    }
    return rootNode;
}

auto CodeGraph::ownerOf(NodeId id) const -> NodeId {
    while (id != rootNode) {
        if (nodes[id].kind == NodeKind::Target || nodes[id].kind == NodeKind::HeaderGroup) {
            return id;
        }
        id = nodes[id].parent;
    }
    return rootNode;
}

auto CodeGraph::edgeCount(EdgeKind kind) const -> size_t {
    return (size_t) std::ranges::count_if(edges, [&](const Edge& edge) {
        return edge.kind == kind;
    });
}

auto nodeKindName(NodeKind kind) -> std::string_view {
    switch (kind) {
        case NodeKind::Project:
            return "project";
        case NodeKind::Target:
            return "target";
        case NodeKind::HeaderGroup:
            return "headergroup";
        case NodeKind::File:
            return "file";
        case NodeKind::Class:
            return "class";
        case NodeKind::Struct:
            return "struct";
        case NodeKind::Union:
            return "union";
        case NodeKind::Enum:
            return "enum";
        case NodeKind::Function:
            return "function";
        case NodeKind::Method:
            return "method";
        case NodeKind::Field:
            return "field";
        case NodeKind::Variable:
            return "variable";
        case NodeKind::TypeAlias:
            return "typealias";
    }
    return "unknown";
}

auto edgeKindName(EdgeKind kind) -> std::string_view {
    switch (kind) {
        case EdgeKind::Contains:
            return "contains";
        case EdgeKind::Links:
            return "links";
        case EdgeKind::Includes:
            return "includes";
        case EdgeKind::References:
            return "references";
        case EdgeKind::Inherits:
            return "inherits";
    }
    return "unknown";
}

auto parseEdgeKind(std::string_view text, EdgeKind& out) -> bool {
    for (auto kind : {EdgeKind::Contains, EdgeKind::Links, EdgeKind::Includes, EdgeKind::References, EdgeKind::Inherits}) {
        if (edgeKindName(kind) == text) {
            out = kind;
            return true;
        }
    }
    return false;
}

auto isType(NodeKind kind) -> bool {
    return kind == NodeKind::Class || kind == NodeKind::Struct || kind == NodeKind::Union || kind == NodeKind::Enum;
}

auto isFunction(NodeKind kind) -> bool {
    return kind == NodeKind::Function || kind == NodeKind::Method;
}

auto isSymbol(NodeKind kind) -> bool {
    return isType(kind) || isFunction(kind) || kind == NodeKind::Field || kind == NodeKind::Variable ||
           kind == NodeKind::TypeAlias;
}

auto withMembers(const CodeGraph& graph, NodeId id) -> std::vector<NodeId> {
    std::vector<NodeId> out{id};
    for (size_t i = 0; i < out.size(); i++) {
        for (auto child : graph.children(out[i])) {
            if (isSymbol(graph.node(child).kind)) {
                out.push_back(child);
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

auto edgesWithMembers(const CodeGraph& graph, NodeId id, EdgeKind kind, Direction direction) -> std::vector<MemberEdge> {
    auto members = withMembers(graph, id);
    std::map<NodeId, std::vector<NodeId>> by;
    for (auto member : members) {
        for (const auto* edge : graph.edgesOf(member, kind, direction)) {
            auto other = direction == Direction::Out ? edge->to : edge->from;
            if (std::ranges::binary_search(members, other)) {
                continue;
            }
            auto& via = by[other];
            if (via.empty() || via.back() != member) {
                via.push_back(member);
            }
        }
    }
    std::vector<MemberEdge> out;
    out.reserve(by.size());
    for (auto& [other, via] : by) {
        out.push_back(MemberEdge{.other = other, .via = std::move(via)});
    }
    std::ranges::sort(out, [&](const MemberEdge& a, const MemberEdge& b) {
        return graph.node(a.other).fullName < graph.node(b.other).fullName;
    });
    return out;
}

auto codeFilesOf(const CodeGraph& graph, NodeId id) -> std::vector<CodeFile> {
    const auto& node = graph.node(id);
    std::vector<CodeFile> out;
    if (!isSymbol(node.kind)) {
        for (const auto& path : node.paths) {
            out.push_back(CodeFile{.path = path, .focusLine = 1, .focusEnd = 0});
        }
        return out;
    }
    auto add = [&](const SourceRange& range) {
        if (range.path.empty()) {
            return;
        }
        for (const auto& file : out) {
            if (file.path == range.path) {
                return;
            }
        }
        out.push_back(CodeFile{.path = range.path, .focusLine = std::max(range.beginLine, 1u), .focusEnd = range.endLine});
    };
    add(node.definition);
    add(node.declaration);
    // The files the members are defined in, each opened at the first member there.
    std::map<std::string, uint32_t> memberFiles;
    for (auto member : withMembers(graph, id)) {
        const auto& range = graph.node(member).definition;
        if (member == id || range.path.empty()) {
            continue;
        }
        auto [it, added] = memberFiles.emplace(range.path, range.beginLine);
        if (!added) {
            it->second = std::min(it->second, range.beginLine);
        }
    }
    for (const auto& [path, line] : memberFiles) {
        bool listed = false;
        for (const auto& file : out) {
            listed = listed || file.path == path;
        }
        if (!listed) {
            out.push_back(CodeFile{.path = path, .focusLine = std::max(line, 1u), .focusEnd = 0});
        }
    }
    return out;
}
