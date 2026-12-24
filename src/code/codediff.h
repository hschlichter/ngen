#pragma once

#include "basetree.h"
#include "codeproject.h"
#include "gitdiff.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// What a change did to the graph: a base commit's model compared with the working tree's (the head, the one on screen). Nodes match by
// what names them across commits (a target, group or file by its full name, git's renames followed; a symbol by its USR and its target),
// a symbol changed when its lines meet a hunk on its side, a class or file when one of its members did; edges match by kind and the
// matched nodes at both ends; a flow's calls align by callee. Built once per base and head on a worker thread, read-only afterwards. See
// src/code/README.md, "Changes".

enum class Change : uint8_t {
    None,
    Added,
    Changed,
    Removed,
};

struct NodeChange {
    Change change = Change::None;
    // The node in the head's model and in the base's; rootNode where it has none.
    NodeId head = rootNode;
    NodeId base = rootNode;
    // Lines added and removed within it: a symbol's definition and declaration, a file's paths, a target's files.
    uint32_t linesAdded = 0;
    uint32_t linesRemoved = 0;
    // A removed and an added symbol with the same full name, kind and target: one symbol whose parameters changed (its USR did).
    bool signature = false;
};

struct EdgeChange {
    Change change = Change::Added;
    EdgeKind kind = EdgeKind::Includes;
    // Ends in the head's model for an added edge, in the base's for a removed one.
    NodeId from = rootNode;
    NodeId to = rootNode;
};

// A call of a flow, in the order of both: aligned (None), only the head's (Added), only the base's (Removed). A removed and an added call
// to the same callee are one call that moved.
struct CallChange {
    Change change = Change::None;
    // Step indices in the head's flow and in the base's; -1 where it has none.
    int32_t headStep = -1;
    int32_t baseStep = -1;
    bool moved = false;
};

struct FlowChange {
    NodeId function = rootNode;
    NodeId baseFunction = rootNode;
    // Every call of both, in order: a removed call sits after the head's call before it.
    std::vector<CallChange> calls;
    // Per head step: its change (Added for a call only the head has), whether it moved; per head outline row: Added for a group only the
    // head has, Changed for a group whose heading or calls changed.
    std::vector<Change> stepChange;
    std::vector<uint8_t> stepMoved;
    std::vector<Change> rowChange;
    uint32_t added = 0;
    uint32_t removed = 0;
    uint32_t moved = 0;
    uint32_t groupsAdded = 0;
    uint32_t groupsRemoved = 0;
};

struct ThreadChange {
    Change change = Change::Added;
    // The program target, in the head's model (or the base's when the head has none).
    std::string program;
    std::string name;
};

struct HandOffChange {
    Change change = Change::Added;
    std::string program;
    std::string from;
    std::string to;
    // Writer and reader, in the head's model for an added hand-off and in the base's for a removed one.
    NodeId writer = rootNode;
    NodeId reader = rootNode;
};

// A file a target includes that none of its files included at the base: not its own, not new.
struct NewReach {
    NodeId target = rootNode;
    NodeId file = rootNode;
    std::vector<NodeId> from;
};

struct ChangeSet {
    BaseTree tree;
    std::shared_ptr<const CodeModel> base;
    std::shared_ptr<const CodeModel> head;
    std::vector<FileDiff> lines;
    // Of the lines' files, those that are no file of either graph (documents, submodules, files no unit reads), by index.
    std::vector<uint32_t> outside;
    // Head nodes added or changed (a container whose member changed is changed), by head node.
    std::unordered_map<NodeId, NodeChange> changed;
    // The base node each head node matches, and the reverse.
    std::unordered_map<NodeId, NodeId> baseOf;
    std::unordered_map<NodeId, NodeId> headOf;
    // Base nodes with no head node, sorted by full name; and those whose parent is a head symbol, by that symbol (a class's removed
    // members, in the order they were declared).
    std::vector<NodeChange> removed;
    std::unordered_map<NodeId, std::vector<NodeId>> removedMembers;
    std::vector<EdgeChange> edges;
    std::unordered_map<NodeId, FlowChange> flows;
    std::vector<ThreadChange> threads;
    std::vector<HandOffChange> handOffs;
    std::vector<NewReach> reaches;
    double compareMs = 0.0;
};

auto compareModels(std::shared_ptr<const CodeModel> base, std::shared_ptr<const CodeModel> head, std::vector<FileDiff> lines, BaseTree tree) -> ChangeSet;

// A head node's change: Added, Changed or None.
auto changeOf(const ChangeSet& changes, NodeId head) -> Change;
auto nodeChangeOf(const ChangeSet& changes, NodeId head) -> const NodeChange*;
auto changeName(Change change) -> std::string_view;
// The mark that goes with a change's colour, so a change is never told by colour alone: +, ~, a minus sign.
auto changeGlyph(Change change) -> const char*;
// The file a path is in the lines of, or null.
auto fileDiffOf(const ChangeSet& changes, const std::string& path) -> const FileDiff*;
// The edges of a head node that the change added and the base node's that it removed, of one kind and direction.
auto edgeChangesOf(const ChangeSet& changes, NodeId head, EdgeKind kind, Direction direction) -> std::vector<const EdgeChange*>;
