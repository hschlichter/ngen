#pragma once

#include "clangindex.h"
#include "codegraph.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// What functions do, in order, and which threads run them: each function's flow (its steps, from the index) resolved to the graph, the
// threads each program starts, what each thread reaches through calls, and the hand-offs between threads through shared members. Built
// once per index with the graph, read-only afterwards. See src/code/README.md, "Flow and threads".

// A thread's bit in a mask of threads (ProgramThreads::threadMask and those made from it): one per thread, the first 64 of a program; a
// thread past them has none, so no mask says it runs anything.
inline auto threadBit(uint64_t thread) -> uint64_t {
    return thread < 64 ? uint64_t{1} << thread : 0;
}

// One step of a function's flow: a FlowItem with its callee resolved to a node.
struct FlowStep {
    FlowKind kind = FlowKind::Call;
    int32_t parent = -1;
    uint32_t line = 0;
    uint32_t endLine = 0;
    // A Call's and an Address' function; a ThreadStart's entry; the function a Lambda is passed to. rootNode when not a project function.
    NodeId callee = rootNode;
    // What a Call runs: the callee, or for a virtual call the override the object's class has, or every override when the class is not
    // known.
    std::vector<NodeId> targets;
    std::string text;
    std::string comment;
    bool isVirtual = false;
    NodeId receiver = rootNode;
    // A call in a loop's or branch's head: part of what decides it, not one of its steps.
    bool condition = false;
};

struct FieldUse {
    NodeId field = rootNode;
    AccessKind kind = AccessKind::Read;
    uint32_t line = 0;
    bool atomic = false;
    std::vector<NodeId> locks;
};

struct FunctionFlow {
    NodeId function = rootNode;
    std::string path;
    std::vector<FlowStep> steps;
    std::vector<FieldUse> uses;
};

// How a flow reads, the same for every function: its calls by name, in groups, numbered from 1 through the whole function. A group is a
// loop, a branch, an else, a comment-led block or a lambda, headed in words: its comment's first sentence, or Repeats, Sometimes, Otherwise.
// The calls in a loop's or branch's head are its condition, not rows of their own.
enum class FlowRowKind : uint8_t {
    Group,
    Call,
    // A return before the function's end.
    Stop,
};

enum class FlowGroupKind : uint8_t {
    Block,
    Loop,
    Branch,
    Otherwise,
    Lambda,
};

struct FlowRow {
    FlowRowKind kind = FlowRowKind::Call;
    FlowGroupKind group = FlowGroupKind::Block;
    // The step the row shows: a call, indirect call or thread start; a group's loop, branch, else, block or lambda; a stop's return.
    uint32_t step = 0;
    // The enclosing group's row, -1 at the top.
    int32_t parent = -1;
    uint32_t depth = 0;
    // A group's heading, and its whole comment.
    std::string title;
    std::string comment;
    // A group's calls in its head, as steps.
    std::vector<uint32_t> condition;
    // A call's number, from 1; a group's numbered calls, nested ones included.
    uint32_t number = 0;
    uint32_t calls = 0;
    // A group starts closed: in a function with a main loop, a top-level group the loop is not in.
    bool closed = false;
};

struct FlowOutline {
    std::vector<FlowRow> rows;
    // Per number less one: the step it is.
    std::vector<uint32_t> calls;
    // Per step: its number (0 for none) and its row (-1 for none).
    std::vector<uint32_t> numbers;
    std::vector<int32_t> rowOf;
    // The main loop: the top-level loop (or one inside top-level comment-led blocks) with the most calls, as a step and as the group row
    // that shows it; -1 for none.
    int32_t loopStep = -1;
    int32_t loopRow = -1;
    // The loop's heading: its own, or when it has only a plain one (Repeats), the comment-led block's it is in.
    std::string loopTitle;
    // The row that heads the loop: its own, or that block's.
    int32_t loopHeadRow = -1;
};

struct ThreadInfo {
    std::string name;
    NodeId entry = rootNode;
    // The function whose ThreadStart starts it, and that step; rootNode for the main thread.
    NodeId startedIn = rootNode;
    int32_t startStep = -1;
    // Functions it reaches through calls, sorted.
    std::vector<NodeId> reached;
};

// Work passed from one thread to another: members `writer` (on `from` only) writes and `reader` (on `to` only) reads or takes, under a
// lock both hold or through atomics. Inferred from the code, not proven.
struct HandOff {
    uint32_t from = 0;
    uint32_t to = 0;
    NodeId writer = rootNode;
    NodeId reader = rootNode;
    std::vector<NodeId> members;
    std::vector<NodeId> locks;
    bool atomic = false;
    // Through a function more than half the program's threads run, and at least three (the profiler's, the log's): infrastructure every
    // thread shares, left out of the flow pane and the overlay, listed in the inspector.
    bool shared = false;
};

struct ProgramThreads {
    NodeId program = rootNode;
    NodeId main = rootNode;
    std::vector<ThreadInfo> threads;
    std::vector<HandOff> handOffs;
    // The threads that reach a function, as a bit per thread (threadBit).
    std::unordered_map<NodeId, uint64_t> threadMask;
};

struct FlowModel {
    std::unordered_map<NodeId, FunctionFlow> flows;
    // A method's direct overrides.
    std::unordered_map<NodeId, std::vector<NodeId>> overriders;
    std::vector<ProgramThreads> programs;
    uint32_t calls = 0;
    uint32_t threadStarts = 0;
    uint32_t handOffs = 0;

    auto flowOf(NodeId function) const -> const FunctionFlow*;
    // The program target's threads, or null.
    auto programOf(NodeId target) const -> const ProgramThreads*;
};

// The flows as the index found them, resolved to nodes by the merge: unresolved callees are rootNode, still to be pruned.
auto buildFlowModel(const CodeGraph& graph, std::vector<FunctionFlow> flows, std::unordered_map<NodeId, std::vector<NodeId>> overriders) -> FlowModel;

// A program's `main`: a free function named main.
auto isProgramMain(const CodeGraph& graph, NodeId function) -> bool;
auto outlineOf(const CodeGraph& graph, const FunctionFlow& flow) -> FlowOutline;
auto flowGroupKindName(FlowGroupKind kind) -> std::string_view;
// The functions `start` reaches on one thread: calls followed, a thread start's and a job's lambda left to their own threads.
auto reachFrom(const FlowModel& model, NodeId start) -> std::vector<NodeId>;
auto flowKindName(FlowKind kind) -> std::string_view;
auto accessKindName(AccessKind kind) -> std::string_view;
