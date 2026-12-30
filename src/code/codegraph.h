#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The code graph: ngen's code as nodes and edges. Targets and header groups contain files, files contain symbols, classes contain their
// members; targets link targets, files include files, symbols reference and inherit symbols. Built once per index by CodeProject and
// read-only afterwards, so any thread may read a finished graph. See src/code/README.md.

using NodeId = uint32_t;

// Node 0 is the project itself, the root every target and header group is a child of.
inline constexpr NodeId rootNode = 0;

enum class NodeKind : uint8_t {
    Project,
    Target,
    HeaderGroup,
    File,
    Class,
    Struct,
    Union,
    Enum,
    Function,
    Method,
    Field,
    Variable,
    TypeAlias,
};

enum class EdgeKind : uint8_t {
    Contains,
    Links,
    Includes,
    References,
    Inherits,
};

enum class Direction : uint8_t {
    Out,
    In,
};

enum class TargetKind : uint8_t {
    None,
    Program,
    StaticLibrary,
    SharedLibrary,
};

struct SourceRange {
    // The file node (a stem) and the path within it, project-relative.
    NodeId file = 0;
    std::string path;
    uint32_t beginLine = 0;
    uint32_t endLine = 0;
};

struct Node {
    NodeId id = 0;
    NodeKind kind = NodeKind::File;
    NodeId parent = rootNode;
    // Short name: a target's name, a file's stem name, a symbol's unqualified name.
    std::string name;
    // Unique among its kind: a target's name, a header group's folder, a file's project-relative stem, a symbol's qualified name.
    std::string fullName;
    // clang's unified symbol resolution for symbols; empty for everything else.
    std::string usr;
    // Where a symbol is declared first (its home file), and where it is defined; equal when it has one place.
    SourceRange declaration;
    SourceRange definition;
    // A file's paths (header and source of one stem), project-relative.
    std::vector<std::string> paths;
    // Lines: a file's over its paths, a symbol's definition's, a target's over its files.
    uint32_t lines = 0;
    // A symbol with a definition in the project, not only a declaration.
    bool defined = false;
    // A function's ifs, else ifs, switches and loops, and how deep they nest.
    uint32_t branches = 0;
    uint32_t nesting = 0;
    TargetKind targetKind = TargetKind::None;
    // A target whose sources are under external/: its files show, their symbols are not indexed.
    bool vendored = false;
};

struct Edge {
    NodeId from = 0;
    NodeId to = 0;
    EdgeKind kind = EdgeKind::Contains;
    // For a reference: the file it is written in, which can differ from the referring symbol's home file.
    NodeId site = 0;
};

class CodeGraph {
public:
    auto addNode(Node node) -> NodeId;
    auto addEdge(Edge edge) -> void;
    // A node while the graph is being built, before finish().
    auto editNode(NodeId id) -> Node& { return nodes[id]; }
    // Builds the adjacency lists and the name index; call once, after the last addEdge.
    auto finish() -> void;

    // An id the graph doesn't have (one kept from another index) gives the root, rather than reading past the nodes.
    auto node(NodeId id) const -> const Node& { return id < nodes.size() ? nodes[id] : nodes[rootNode]; }
    auto nodeCount() const -> size_t { return nodes.size(); }
    auto allNodes() const -> std::span<const Node> { return nodes; }
    auto allEdges() const -> std::span<const Edge> { return edges; }

    // Exact matches on fullName first, then on name; empty when nothing matches.
    auto find(std::string_view name) const -> std::vector<NodeId>;
    // Case-insensitive substring of fullName, at most `limit` results, targets and files before symbols.
    auto search(std::string_view text, size_t limit) const -> std::vector<NodeId>;
    auto children(NodeId id) const -> std::span<const NodeId>;
    // The edges of one kind leaving or entering a node.
    auto edgesOf(NodeId id, EdgeKind kind, Direction direction) const -> std::vector<const Edge*>;
    // The file a node is in (itself for a file), or 0 for targets, groups and the project.
    auto fileOf(NodeId id) const -> NodeId;
    // The target or header group a node is in (itself for one), or 0 for the project.
    auto ownerOf(NodeId id) const -> NodeId;
    auto edgeCount(EdgeKind kind) const -> size_t;

private:
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<std::vector<NodeId>> childLists;
    std::vector<std::vector<uint32_t>> outLists;
    std::vector<std::vector<uint32_t>> inLists;
    std::unordered_multimap<std::string, NodeId> byFullName;
    std::unordered_multimap<std::string, NodeId> byName;
};

auto nodeKindName(NodeKind kind) -> std::string_view;
auto edgeKindName(EdgeKind kind) -> std::string_view;
auto parseEdgeKind(std::string_view text, EdgeKind& out) -> bool;
// A class, struct, union or enum: what draws as a coloured bar and owns members.
auto isType(NodeKind kind) -> bool;
auto isFunction(NodeKind kind) -> bool;
// Anything clang declares: a type, a function, a method, a field, a variable or an alias.
auto isSymbol(NodeKind kind) -> bool;

// A symbol and every member under it (a class's methods, fields and nested types, and theirs), sorted: what selecting a class stands for.
auto withMembers(const CodeGraph& graph, NodeId id) -> std::vector<NodeId>;

// One node at the other end of a symbol's edges, its members' included, and the symbols (it or its members) whose edges reach it.
struct MemberEdge {
    NodeId other = 0;
    std::vector<NodeId> via;
};

// A symbol's edges of one kind with its members' rolled up into it, by the node at the other end, sorted by its full name. Edges between
// two of them (a method calling another of its class) are left out.
auto edgesWithMembers(const CodeGraph& graph, NodeId id, EdgeKind kind, Direction direction) -> std::vector<MemberEdge>;

// A file a node's code is in, for the code drawer's tabs: the line it opens at and the last line it marks (0: none).
struct CodeFile {
    std::string path;
    uint32_t focusLine = 1;
    uint32_t focusEnd = 0;
};

// The files a node's code is in. A file: its header and its source. A symbol: its definition, then its declaration when that is elsewhere,
// then the files its members are defined in (a class's source), each at the first member defined there.
auto codeFilesOf(const CodeGraph& graph, NodeId id) -> std::vector<CodeFile>;
