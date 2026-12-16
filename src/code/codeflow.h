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

// A part of a flow the flow pane folds: the steps before a function's first top-level loop, the loop, the steps after it; or all of them.
struct FlowFold {
    std::string title;
    // A loop's comment, or the comment of the block it is in.
    std::string comment;
    // The step the fold is (a loop), or -1.
    int32_t step = -1;
    // Its top-level steps, and every Call and Indirect in it in order: a fold's step numbers.
    std::vector<uint32_t> roots;
    std::vector<uint32_t> calls;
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
    // The threads that reach a function, as a bit per thread.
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
auto foldsOf(const CodeGraph& graph, const FunctionFlow& flow) -> std::vector<FlowFold>;
// The functions `start` reaches on one thread: calls followed, a thread start's and a job's lambda left to their own threads.
auto reachFrom(const FlowModel& model, NodeId start) -> std::vector<NodeId>;
auto flowKindName(FlowKind kind) -> std::string_view;
auto accessKindName(AccessKind kind) -> std::string_view;
