#include "codeflow.h"

#include <algorithm>
#include <bit>
#include <deque>
#include <map>
#include <set>
#include <tuple>

namespace {

// The job system's entry points: a lambda passed to one runs on a worker, and its worker loop is the Workers thread. The job system is
// ngen's own, so it is named here rather than found by a general rule.
constexpr std::string_view jobEntries[] = {"JobSystem::submit", "JobSystem::parallelFor"};
constexpr std::string_view workerLoops[] = {"JobSystem::workerLoop"};
// The call a thread names itself with, its first argument a string literal: the thread's name.
constexpr std::string_view threadNamer = "profile::registerThread";

auto isJobEntry(const CodeGraph& graph, NodeId function) -> bool {
    if (function == rootNode) {
        return false;
    }
    const auto& name = graph.node(function).fullName;
    return std::ranges::find(jobEntries, std::string_view(name)) != std::end(jobEntries);
}

auto isWorkerLoop(const CodeGraph& graph, NodeId function) -> bool {
    if (function == rootNode) {
        return false;
    }
    const auto& name = graph.node(function).fullName;
    return std::ranges::find(workerLoops, std::string_view(name)) != std::end(workerLoops);
}

// Calls, indirect calls, thread starts and exits are what a reader follows; a container is kept when it holds one.
auto prune(std::vector<FlowStep>& steps) -> void {
    std::vector<uint8_t> content(steps.size(), 0);
    std::vector<uint8_t> inLambda(steps.size(), 0);
    for (size_t i = 0; i < steps.size(); i++) {
        auto parent = steps[i].parent;
        inLambda[i] = parent >= 0 && (steps[(size_t) parent].kind == FlowKind::Lambda || inLambda[(size_t) parent] != 0) ? 1 : 0;
    }
    for (size_t i = steps.size(); i-- > 0;) {
        const auto& step = steps[i];
        bool own = (step.kind == FlowKind::Call && step.callee != rootNode) || step.kind == FlowKind::Indirect || step.kind == FlowKind::ThreadStart ||
                   (step.kind == FlowKind::Return && step.parent >= 0 && inLambda[i] == 0);
        if (own) {
            content[i] = 1;
        }
        if (content[i] != 0 && step.parent >= 0) {
            content[(size_t) step.parent] = 1;
        }
        // An else kept keeps the branch it belongs to: `else if (…)` reads only after its `if`.
        if (content[i] != 0 && steps[i].kind == FlowKind::Else) {
            for (size_t j = i; j-- > 0;) {
                if (steps[j].parent != steps[i].parent) {
                    continue;
                }
                if (steps[j].kind == FlowKind::Branch) {
                    content[j] = 1;
                    break;
                }
                if (steps[j].kind != FlowKind::Else) {
                    break;
                }
            }
        }
    }
    std::vector<int32_t> remap(steps.size(), -1);
    std::vector<FlowStep> kept;
    for (size_t i = 0; i < steps.size(); i++) {
        bool keep = content[i] != 0 || (steps[i].kind == FlowKind::Address && steps[i].callee != rootNode);
        if (!keep) {
            continue;
        }
        if (steps[i].parent >= 0 && remap[(size_t) steps[i].parent] < 0) {
            continue;
        }
        remap[i] = (int32_t) kept.size();
        FlowStep step = std::move(steps[i]);
        step.parent = step.parent >= 0 ? remap[(size_t) step.parent] : -1;
        kept.push_back(std::move(step));
    }
    steps = std::move(kept);
}

// Every override of a method, its own included.
auto overridesOf(const FlowModel& model, NodeId method) -> std::vector<NodeId> {
    std::vector<NodeId> out{method};
    for (size_t i = 0; i < out.size(); i++) {
        auto it = model.overriders.find(out[i]);
        if (it == model.overriders.end()) {
            continue;
        }
        for (auto overrider : it->second) {
            if (std::ranges::find(out, overrider) == out.end()) {
                out.push_back(overrider);
            }
        }
    }
    return out;
}

// What a virtual call runs: the override in the object's class or its nearest base that has one; every override when the class is unknown.
auto resolveVirtual(const CodeGraph& graph, const FlowModel& model, const FlowStep& step) -> std::vector<NodeId> {
    auto all = overridesOf(model, step.callee);
    if (step.receiver == rootNode) {
        return all;
    }
    std::vector<NodeId> classes{step.receiver};
    for (size_t i = 0; i < classes.size(); i++) {
        for (auto method : all) {
            if (graph.node(method).parent == classes[i]) {
                return {method};
            }
        }
        for (const auto* edge : graph.edgesOf(classes[i], EdgeKind::Inherits, Direction::Out)) {
            if (std::ranges::find(classes, edge->to) == classes.end()) {
                classes.push_back(edge->to);
            }
        }
    }
    return {step.callee};
}

auto isInside(const std::vector<FlowStep>& steps, size_t index, int32_t ancestor) -> bool {
    for (auto parent = steps[index].parent; parent >= 0; parent = steps[(size_t) parent].parent) {
        if (parent == ancestor) {
            return true;
        }
    }
    return false;
}

// The steps a thread runs when it runs a function: everything but a thread start's lambda and a job's lambda, which other threads run.
template <typename Visit>
auto forEachOwnStep(const CodeGraph& graph, const FunctionFlow& flow, Visit&& visit) -> void {
    std::vector<uint8_t> elsewhere(flow.steps.size(), 0);
    for (size_t i = 0; i < flow.steps.size(); i++) {
        const auto& step = flow.steps[i];
        if (step.parent >= 0 && elsewhere[(size_t) step.parent] != 0) {
            elsewhere[i] = 1;
        }
        bool other = step.kind == FlowKind::ThreadStart || (step.kind == FlowKind::Lambda && isJobEntry(graph, step.callee));
        visit(i, step, elsewhere[i] != 0);
        if (other) {
            elsewhere[i] = 1;
        }
    }
}

// The literal a thread names itself with: `profile::registerThread("Render")`.
auto literalName(const CodeGraph& graph, const FunctionFlow& flow, int32_t within) -> std::string {
    for (size_t i = 0; i < flow.steps.size(); i++) {
        const auto& step = flow.steps[i];
        if (step.kind != FlowKind::Call || step.callee == rootNode || graph.node(step.callee).fullName != threadNamer) {
            continue;
        }
        if (within >= 0 && !isInside(flow.steps, i, within)) {
            continue;
        }
        auto open = step.text.find("(\"");
        auto close = step.text.find("\")");
        if (open != std::string::npos && close != std::string::npos && close > open + 2) {
            return step.text.substr(open + 2, close - open - 2);
        }
    }
    return {};
}

auto buildThreads(const CodeGraph& graph, const FlowModel& model, NodeId program, NodeId main) -> ProgramThreads {
    ProgramThreads out;
    out.program = program;
    out.main = main;
    struct Pending {
        std::vector<NodeId> roots;
    };
    std::vector<Pending> pending;
    std::map<std::pair<NodeId, int32_t>, uint32_t> byStart;
    int32_t workers = -1;

    ThreadInfo mainThread;
    mainThread.name = "Main";
    mainThread.entry = main;
    out.threads.push_back(mainThread);
    pending.push_back(Pending{.roots = {main}});

    auto workersThread = [&]() -> uint32_t {
        if (workers < 0) {
            ThreadInfo thread;
            thread.name = "Workers";
            workers = (int32_t) out.threads.size();
            out.threads.push_back(thread);
            pending.push_back(Pending{});
        }
        return (uint32_t) workers;
    };

    for (size_t t = 0; t < out.threads.size() && t < 64; t++) {
        std::set<NodeId> reached;
        std::deque<NodeId> queue(pending[t].roots.begin(), pending[t].roots.end());
        // Workers' roots grow while other threads are walked: walked last, after every other thread, and again if they grew.
        while (!queue.empty()) {
            auto function = queue.front();
            queue.pop_front();
            if (function == rootNode || !reached.insert(function).second) {
                continue;
            }
            const auto* flow = model.flowOf(function);
            if (flow == nullptr) {
                continue;
            }
            forEachOwnStep(graph, *flow, [&](size_t index, const FlowStep& step, bool elsewhere) {
                if (elsewhere) {
                    return;
                }
                if (step.kind == FlowKind::Call) {
                    for (auto target : step.targets) {
                        queue.push_back(target);
                    }
                    return;
                }
                if (step.kind == FlowKind::Lambda && isJobEntry(graph, step.callee)) {
                    auto index32 = workersThread();
                    for (size_t j = index + 1; j < flow->steps.size(); j++) {
                        if (flow->steps[j].kind == FlowKind::Call && isInside(flow->steps, j, (int32_t) index)) {
                            for (auto target : flow->steps[j].targets) {
                                pending[index32].roots.push_back(target);
                            }
                        }
                    }
                    return;
                }
                if (step.kind != FlowKind::ThreadStart) {
                    return;
                }
                std::vector<NodeId> roots;
                for (size_t j = index + 1; j < flow->steps.size(); j++) {
                    if (flow->steps[j].kind == FlowKind::Call && isInside(flow->steps, j, (int32_t) index)) {
                        for (auto target : flow->steps[j].targets) {
                            roots.push_back(target);
                        }
                    }
                }
                if (step.callee != rootNode && std::ranges::find(roots, step.callee) == roots.end()) {
                    roots.push_back(step.callee);
                }
                if (isWorkerLoop(graph, step.callee)) {
                    auto index32 = workersThread();
                    auto& thread = out.threads[index32];
                    if (thread.entry == rootNode) {
                        thread.entry = step.callee;
                        thread.startedIn = function;
                        thread.startStep = (int32_t) index;
                    }
                    for (auto root : roots) {
                        pending[index32].roots.push_back(root);
                    }
                    return;
                }
                auto key = std::make_pair(function, (int32_t) index);
                if (byStart.contains(key)) {
                    return;
                }
                ThreadInfo thread;
                thread.entry = step.callee;
                thread.startedIn = function;
                thread.startStep = (int32_t) index;
                thread.name = literalName(graph, *flow, (int32_t) index);
                if (thread.name.empty() && step.callee != rootNode) {
                    if (const auto* entryFlow = model.flowOf(step.callee)) {
                        thread.name = literalName(graph, *entryFlow, -1);
                    }
                }
                byStart[key] = (uint32_t) out.threads.size();
                out.threads.push_back(thread);
                pending.push_back(Pending{.roots = roots});
            });
        }
        out.threads[t].reached.assign(reached.begin(), reached.end());
    }
    // The Workers thread's lambdas may come from threads walked after it: walk it again with every root.
    if (workers >= 0) {
        std::set<NodeId> reached;
        std::deque<NodeId> queue(pending[(size_t) workers].roots.begin(), pending[(size_t) workers].roots.end());
        while (!queue.empty()) {
            auto function = queue.front();
            queue.pop_front();
            if (function == rootNode || !reached.insert(function).second) {
                continue;
            }
            const auto* flow = model.flowOf(function);
            if (flow == nullptr) {
                continue;
            }
            forEachOwnStep(graph, *flow, [&](size_t /*index*/, const FlowStep& step, bool elsewhere) {
                if (!elsewhere && step.kind == FlowKind::Call) {
                    for (auto target : step.targets) {
                        queue.push_back(target);
                    }
                }
            });
        }
        out.threads[(size_t) workers].reached.assign(reached.begin(), reached.end());
    }

    // Names: a thread with no literal is named by its entry; two of one name are told apart by where they start.
    for (auto& thread : out.threads) {
        if (thread.name.empty()) {
            thread.name = thread.entry != rootNode ? graph.node(thread.entry).fullName : std::string("thread");
        }
    }
    std::map<std::string, uint32_t> nameCounts;
    for (const auto& thread : out.threads) {
        nameCounts[thread.name]++;
    }
    for (auto& thread : out.threads) {
        if (nameCounts[thread.name] > 1 && thread.startedIn != rootNode) {
            thread.name += " · " + graph.node(thread.startedIn).name;
        }
    }

    for (size_t t = 0; t < out.threads.size(); t++) {
        for (auto function : out.threads[t].reached) {
            out.threadMask[function] |= uint64_t{1} << t;
        }
    }

    // Hand-offs: a member one thread alone writes in a function and another thread alone reads or takes in another, under a common lock or
    // atomic.
    struct Use {
        NodeId function = rootNode;
        const FieldUse* use = nullptr;
    };
    std::map<NodeId, std::vector<Use>> byField;
    for (const auto& [function, mask] : out.threadMask) {
        const auto* flow = model.flowOf(function);
        if (flow == nullptr) {
            continue;
        }
        for (const auto& use : flow->uses) {
            byField[use.field].push_back(Use{.function = function, .use = &use});
        }
    }
    std::map<std::tuple<uint32_t, uint32_t, NodeId, NodeId>, HandOff> found;
    for (const auto& [field, uses] : byField) {
        for (const auto& writer : uses) {
            if (writer.use->kind != AccessKind::Write) {
                continue;
            }
            auto writerMask = out.threadMask[writer.function];
            for (const auto& reader : uses) {
                if (reader.use->kind == AccessKind::Write || reader.function == writer.function) {
                    continue;
                }
                auto readerMask = out.threadMask[reader.function];
                std::vector<NodeId> common;
                std::ranges::set_intersection(writer.use->locks, reader.use->locks, std::back_inserter(common));
                bool atomic = writer.use->atomic && reader.use->atomic;
                if (common.empty() && !atomic) {
                    continue;
                }
                for (uint32_t a = 0; a < out.threads.size(); a++) {
                    if ((writerMask & (uint64_t{1} << a)) == 0 || (readerMask & (uint64_t{1} << a)) != 0) {
                        continue;
                    }
                    for (uint32_t b = 0; b < out.threads.size(); b++) {
                        if (a == b || (readerMask & (uint64_t{1} << b)) == 0 || (writerMask & (uint64_t{1} << b)) != 0) {
                            continue;
                        }
                        auto& handOff = found[{a, b, writer.function, reader.function}];
                        handOff.from = a;
                        handOff.to = b;
                        handOff.writer = writer.function;
                        handOff.reader = reader.function;
                        if (std::ranges::find(handOff.members, field) == handOff.members.end()) {
                            handOff.members.push_back(field);
                        }
                        for (auto lock : common) {
                            if (std::ranges::find(handOff.locks, lock) == handOff.locks.end()) {
                                handOff.locks.push_back(lock);
                            }
                        }
                        handOff.atomic = handOff.atomic || (common.empty() && atomic);
                    }
                }
            }
        }
    }
    auto threadsRunning = [&](NodeId function) {
        return std::popcount(out.threadMask[function]);
    };
    auto many = std::max<int>(3, (int) out.threads.size() / 2 + 1);
    for (auto& [key, handOff] : found) {
        handOff.shared = threadsRunning(handOff.writer) >= many || threadsRunning(handOff.reader) >= many;
        out.handOffs.push_back(std::move(handOff));
    }
    return out;
}

} // namespace

auto FlowModel::flowOf(NodeId function) const -> const FunctionFlow* {
    auto it = flows.find(function);
    return it != flows.end() ? &it->second : nullptr;
}

auto FlowModel::programOf(NodeId target) const -> const ProgramThreads* {
    for (const auto& program : programs) {
        if (program.program == target) {
            return &program;
        }
    }
    return nullptr;
}

auto isProgramMain(const CodeGraph& graph, NodeId function) -> bool {
    if (function == rootNode || function >= graph.nodeCount()) {
        return false;
    }
    const auto& node = graph.node(function);
    return node.kind == NodeKind::Function && node.name == "main" && graph.node(node.parent).kind == NodeKind::File;
}

auto buildFlowModel(const CodeGraph& graph, std::vector<FunctionFlow> flows, std::unordered_map<NodeId, std::vector<NodeId>> overriders) -> FlowModel {
    FlowModel model;
    model.overriders = std::move(overriders);
    for (auto& flow : flows) {
        prune(flow.steps);
        if (flow.steps.empty() && flow.uses.empty()) {
            continue;
        }
        model.flows.emplace(flow.function, std::move(flow));
    }
    for (auto& [function, flow] : model.flows) {
        for (auto& step : flow.steps) {
            if (step.kind != FlowKind::Call) {
                continue;
            }
            if (isType(graph.node(step.callee).kind)) {
                // `std::make_unique<T>(…)`: T's constructors.
                for (auto member : graph.children(step.callee)) {
                    if (graph.node(member).kind == NodeKind::Method && graph.node(member).name == graph.node(step.callee).name) {
                        step.targets.push_back(member);
                    }
                }
                if (step.targets.empty()) {
                    step.targets.push_back(step.callee);
                }
            } else {
                step.targets = step.isVirtual ? resolveVirtual(graph, model, step) : std::vector<NodeId>{step.callee};
            }
            model.calls++;
        }
        model.threadStarts += (uint32_t) std::ranges::count(flow.steps, FlowKind::ThreadStart, &FlowStep::kind);
    }

    for (const auto& node : graph.allNodes()) {
        if (node.kind != NodeKind::Target || node.targetKind != TargetKind::Program) {
            continue;
        }
        NodeId main = rootNode;
        for (auto file : graph.children(node.id)) {
            for (auto symbol : graph.children(file)) {
                if (isProgramMain(graph, symbol) && model.flowOf(symbol) != nullptr) {
                    main = symbol;
                }
            }
        }
        if (main == rootNode) {
            continue;
        }
        model.programs.push_back(buildThreads(graph, model, node.id, main));
        model.handOffs += (uint32_t) model.programs.back().handOffs.size();
    }
    return model;
}

auto foldsOf(const CodeGraph& graph, const FunctionFlow& flow) -> std::vector<FlowFold> {
    const auto& steps = flow.steps;
    bool main = isProgramMain(graph, flow.function);
    std::vector<std::vector<uint32_t>> childrenOf(steps.size() + 1);
    for (size_t i = 0; i < steps.size(); i++) {
        if (steps[i].kind == FlowKind::Address) {
            continue;
        }
        childrenOf[(size_t) (steps[i].parent + 1)].push_back((uint32_t) i);
    }
    // The loop at the top level, or inside comment-led blocks at the top level (`// Main loop: …` above the while), with the most calls in
    // it: a program's main loop rather than its argument loop.
    int32_t loop = -1;
    size_t loopCalls = 0;
    for (size_t i = 0; i < steps.size(); i++) {
        if (steps[i].kind != FlowKind::Loop) {
            continue;
        }
        bool top = true;
        for (auto parent = steps[i].parent; parent >= 0; parent = steps[(size_t) parent].parent) {
            if (steps[(size_t) parent].kind != FlowKind::Block) {
                top = false;
            }
        }
        if (!top) {
            continue;
        }
        size_t calls = 0;
        for (size_t j = i + 1; j < steps.size(); j++) {
            if (steps[j].kind == FlowKind::Call && isInside(steps, j, (int32_t) i)) {
                calls++;
            }
        }
        if (loop < 0 || calls > loopCalls) {
            loop = (int32_t) i;
            loopCalls = calls;
        }
    }
    auto collect = [&](FlowFold& fold) {
        for (size_t i = 0; i < steps.size(); i++) {
            if (steps[i].kind != FlowKind::Call && steps[i].kind != FlowKind::Indirect) {
                continue;
            }
            for (auto root : fold.roots) {
                if (i == root || isInside(steps, i, (int32_t) root)) {
                    fold.calls.push_back((uint32_t) i);
                    break;
                }
            }
        }
    };
    std::vector<FlowFold> folds;
    if (loop < 0) {
        FlowFold all;
        all.title = "Steps";
        all.roots = childrenOf[0];
        collect(all);
        folds.push_back(std::move(all));
        return folds;
    }
    // The top level in order, with the blocks the loop is in opened: what comes before the loop, and what after.
    std::set<int32_t> around;
    std::string comment = steps[(size_t) loop].comment;
    for (auto parent = steps[(size_t) loop].parent; parent >= 0; parent = steps[(size_t) parent].parent) {
        around.insert(parent);
        if (comment.empty()) {
            comment = steps[(size_t) parent].comment;
        }
    }
    std::vector<uint32_t> sequence;
    auto expand = [&](auto& self, int32_t parent) -> void {
        for (auto child : childrenOf[(size_t) (parent + 1)]) {
            if (around.contains((int32_t) child)) {
                self(self, (int32_t) child);
            } else {
                sequence.push_back(child);
            }
        }
    };
    expand(expand, -1);
    FlowFold before;
    before.title = main ? "Start-up" : "Before the loop";
    FlowFold inLoop;
    inLoop.title = steps[(size_t) loop].text.empty() ? std::string("The loop") : steps[(size_t) loop].text;
    inLoop.comment = comment;
    inLoop.step = loop;
    inLoop.roots = childrenOf[(size_t) (loop + 1)];
    FlowFold after;
    after.title = main ? "Shut-down" : "After the loop";
    for (auto index : sequence) {
        if ((int32_t) index < loop) {
            before.roots.push_back(index);
        } else if ((int32_t) index > loop) {
            after.roots.push_back(index);
        }
    }
    collect(before);
    collect(inLoop);
    collect(after);
    if (!before.roots.empty()) {
        folds.push_back(std::move(before));
    }
    folds.push_back(std::move(inLoop));
    if (!after.roots.empty()) {
        folds.push_back(std::move(after));
    }
    return folds;
}

auto reachFrom(const FlowModel& model, NodeId start) -> std::vector<NodeId> {
    std::set<NodeId> reached;
    std::deque<NodeId> queue{start};
    while (!queue.empty()) {
        auto function = queue.front();
        queue.pop_front();
        if (function == rootNode || !reached.insert(function).second) {
            continue;
        }
        const auto* flow = model.flowOf(function);
        if (flow == nullptr) {
            continue;
        }
        std::vector<uint8_t> elsewhere(flow->steps.size(), 0);
        for (size_t i = 0; i < flow->steps.size(); i++) {
            const auto& step = flow->steps[i];
            if (step.parent >= 0 && elsewhere[(size_t) step.parent] != 0) {
                elsewhere[i] = 1;
                continue;
            }
            if (step.kind == FlowKind::ThreadStart || step.kind == FlowKind::Lambda) {
                // A lambda's calls run when its holder calls it; only a thread start's are certain to run elsewhere. A job's lambda is
                // marked by the thread model; here both stay out, so a step's reach is what it does itself, now.
                elsewhere[i] = step.kind == FlowKind::ThreadStart ? 1 : 0;
            }
            if (step.kind == FlowKind::Call) {
                for (auto target : step.targets) {
                    queue.push_back(target);
                }
            }
        }
    }
    return std::vector<NodeId>(reached.begin(), reached.end());
}

auto flowKindName(FlowKind kind) -> std::string_view {
    switch (kind) {
        case FlowKind::Call:
            return "call";
        case FlowKind::Loop:
            return "loop";
        case FlowKind::Branch:
            return "branch";
        case FlowKind::Else:
            return "else";
        case FlowKind::Block:
            return "block";
        case FlowKind::Return:
            return "return";
        case FlowKind::ThreadStart:
            return "thread-start";
        case FlowKind::Lambda:
            return "lambda";
        case FlowKind::Indirect:
            return "indirect";
        case FlowKind::Address:
            return "address";
    }
    return "call";
}

auto accessKindName(AccessKind kind) -> std::string_view {
    switch (kind) {
        case AccessKind::Read:
            return "read";
        case AccessKind::Write:
            return "write";
        case AccessKind::Take:
            return "take";
    }
    return "read";
}
