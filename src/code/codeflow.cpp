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

namespace {

// A comment's first sentence, or what comes before its first colon (the code's comments name a thing, then say more of it after one),
// without its full stop: a group's heading.
auto firstSentence(const std::string& comment) -> std::string {
    auto end = std::min(comment.find(". "), comment.find(": "));
    auto sentence = end == std::string::npos ? comment : comment.substr(0, end);
    while (!sentence.empty() && (sentence.back() == '.' || sentence.back() == ' ')) {
        sentence.pop_back();
    }
    return sentence;
}

// Steps that make no row: address-of hints.
auto shown(const FlowStep& step) -> bool {
    return step.kind != FlowKind::Address;
}

struct OutlineBuilder {
    const CodeGraph& graph;
    const std::vector<FlowStep>& steps;
    std::vector<std::vector<uint32_t>> childrenOf;
    FlowOutline outline;

    auto addRow(FlowRow row) -> int32_t {
        outline.rows.push_back(std::move(row));
        return (int32_t) outline.rows.size() - 1;
    }

    // A group's heading in words, when its comment gives none.
    auto plainTitle(const FlowStep& step) const -> std::string {
        switch (step.kind) {
            case FlowKind::Loop:
                return "Repeats";
            case FlowKind::Branch:
                return "Sometimes";
            case FlowKind::Else:
                return step.text == "else" ? "Otherwise" : "Otherwise, sometimes";
            case FlowKind::Lambda:
                return step.callee != rootNode ? "Given to " + graph.node(step.callee).fullName : "A function passed on";
            default:
                return {};
        }
    }

    auto groupKind(FlowKind kind) const -> FlowGroupKind {
        switch (kind) {
            case FlowKind::Loop:
                return FlowGroupKind::Loop;
            case FlowKind::Branch:
                return FlowGroupKind::Branch;
            case FlowKind::Else:
                return FlowGroupKind::Otherwise;
            case FlowKind::Lambda:
                return FlowGroupKind::Lambda;
            default:
                return FlowGroupKind::Block;
        }
    }

    // A group for `index`, its rows under it; none when nothing in it makes a row. `title` and `comment`, when given, head it in place of
    // its own. Whether it made a row.
    auto group(uint32_t index, int32_t parentRow, uint32_t depth, const std::string& title, const std::string& comment) -> bool {
        const auto& step = steps[index];
        FlowRow row;
        row.kind = FlowRowKind::Group;
        row.group = groupKind(step.kind);
        row.step = index;
        row.parent = parentRow;
        row.depth = depth;
        row.comment = step.comment;
        row.title = step.comment.empty() ? plainTitle(step) : firstSentence(step.comment);
        if (!title.empty()) {
            row.title = title;
            row.comment = comment;
        }
        uint32_t content = index;
        // A comment-led block around one loop, branch or lambda that has no comment of its own is that one, headed by the block's comment.
        if (step.kind == FlowKind::Block) {
            std::vector<uint32_t> inside;
            for (auto child : childrenOf[(size_t) index + 1]) {
                if (shown(steps[child])) {
                    inside.push_back(child);
                }
            }
            if (inside.size() == 1) {
                const auto& only = steps[inside.front()];
                bool groupLike = only.kind == FlowKind::Loop || only.kind == FlowKind::Branch || only.kind == FlowKind::Lambda;
                if (groupLike && only.comment.empty()) {
                    content = inside.front();
                    row.group = groupKind(only.kind);
                    row.step = content;
                }
            }
        }
        auto at = addRow(std::move(row));
        outline.rowOf[index] = at;
        outline.rowOf[content] = at;
        // A lambda's last return is its end, as a function's is.
        children((int32_t) content, at, depth + 1, steps[content].kind == FlowKind::Lambda);
        if ((size_t) at + 1 == outline.rows.size() && outline.rows[(size_t) at].condition.empty()) {
            outline.rows.pop_back();
            outline.rowOf[index] = -1;
            outline.rowOf[content] = -1;
            return false;
        }
        return true;
    }

    // The rows for the steps directly under `parentStep` (-1: the function's top level).
    auto children(int32_t parentStep, int32_t parentRow, uint32_t depth, bool top) -> void {
        const auto& list = childrenOf[(size_t) (parentStep + 1)];
        // The last child that makes a row: a return there is the function's end, not a stop.
        int32_t last = -1;
        for (size_t i = 0; i < list.size(); i++) {
            if (shown(steps[list[i]])) {
                last = (int32_t) i;
            }
        }
        // An else after a branch that made no row (it calls nothing in the project) begins the chain: it is headed as that branch would
        // have been.
        bool chainShown = true;
        std::string chainComment;
        for (size_t i = 0; i < list.size(); i++) {
            auto index = list[i];
            const auto& step = steps[index];
            switch (step.kind) {
                case FlowKind::Address:
                    break;
                case FlowKind::Call:
                case FlowKind::Indirect:
                case FlowKind::ThreadStart: {
                    if (step.condition && parentRow >= 0) {
                        outline.rows[(size_t) parentRow].condition.push_back(index);
                        break;
                    }
                    FlowRow row;
                    row.kind = FlowRowKind::Call;
                    row.step = index;
                    row.parent = parentRow;
                    row.depth = depth;
                    outline.calls.push_back(index);
                    row.number = (uint32_t) outline.calls.size();
                    outline.numbers[index] = row.number;
                    outline.rowOf[index] = addRow(std::move(row));
                    // What a call's arguments run (a lambda passed on, a thread's entry): beneath it.
                    children((int32_t) index, parentRow, depth + 1, false);
                    break;
                }
                case FlowKind::Return: {
                    children((int32_t) index, parentRow, depth, false);
                    if (!(top && (int32_t) i == last)) {
                        FlowRow row;
                        row.kind = FlowRowKind::Stop;
                        row.step = index;
                        row.parent = parentRow;
                        row.depth = depth;
                        outline.rowOf[index] = addRow(std::move(row));
                    }
                    break;
                }
                case FlowKind::Block:
                    if (step.comment.empty()) {
                        children((int32_t) index, parentRow, depth, false);
                    } else {
                        group(index, parentRow, depth, {}, {});
                    }
                    break;
                case FlowKind::Branch:
                    chainShown = group(index, parentRow, depth, {}, {});
                    chainComment = step.comment;
                    break;
                case FlowKind::Else: {
                    std::string title;
                    std::string comment;
                    if (!chainShown && step.comment.empty()) {
                        title = chainComment.empty() ? std::string("Sometimes") : firstSentence(chainComment);
                        comment = chainComment;
                    }
                    chainShown = group(index, parentRow, depth, title, comment) || chainShown;
                    break;
                }
                case FlowKind::Loop:
                case FlowKind::Lambda:
                    group(index, parentRow, depth, {}, {});
                    break;
            }
        }
    }
};

} // namespace

auto outlineOf(const CodeGraph& graph, const FunctionFlow& flow) -> FlowOutline {
    const auto& steps = flow.steps;
    OutlineBuilder builder{.graph = graph, .steps = steps, .childrenOf = std::vector<std::vector<uint32_t>>(steps.size() + 1), .outline = {}};
    for (size_t i = 0; i < steps.size(); i++) {
        builder.childrenOf[(size_t) (steps[i].parent + 1)].push_back((uint32_t) i);
    }
    auto& outline = builder.outline;
    outline.numbers.assign(steps.size(), 0);
    outline.rowOf.assign(steps.size(), -1);
    builder.children(-1, -1, 0, true);

    // Each group's numbered calls.
    for (const auto& row : outline.rows) {
        if (row.kind != FlowRowKind::Call) {
            continue;
        }
        for (auto parent = row.parent; parent >= 0; parent = outline.rows[(size_t) parent].parent) {
            outline.rows[(size_t) parent].calls++;
        }
    }

    // The main loop: at the top level, or inside comment-led blocks at the top level (`// Main loop: …` above the while), with the most
    // calls in it: a program's main loop rather than its argument loop.
    size_t loopCalls = 0;
    for (size_t i = 0; i < steps.size(); i++) {
        if (steps[i].kind != FlowKind::Loop || outline.rowOf[i] < 0) {
            continue;
        }
        bool top = true;
        for (auto parent = steps[i].parent; parent >= 0; parent = steps[(size_t) parent].parent) {
            if (steps[(size_t) parent].kind != FlowKind::Block) {
                top = false;
            }
        }
        auto calls = outline.rows[(size_t) outline.rowOf[i]].calls;
        if (top && (outline.loopStep < 0 || calls > loopCalls)) {
            outline.loopStep = (int32_t) i;
            outline.loopRow = outline.rowOf[i];
            loopCalls = calls;
        }
    }
    if (outline.loopRow >= 0) {
        const auto& loop = outline.rows[(size_t) outline.loopRow];
        outline.loopTitle = loop.title;
        outline.loopHeadRow = outline.loopRow;
        if (loop.comment.empty() && loop.parent >= 0 && outline.rows[(size_t) loop.parent].group == FlowGroupKind::Block) {
            outline.loopTitle = outline.rows[(size_t) loop.parent].title;
            outline.loopHeadRow = loop.parent;
        }
    }
    // With a main loop, what comes before and after it starts closed: the loop is what the function is about.
    if (outline.loopRow >= 0) {
        int32_t loopTop = outline.loopRow;
        while (outline.rows[(size_t) loopTop].parent >= 0) {
            loopTop = outline.rows[(size_t) loopTop].parent;
        }
        for (size_t r = 0; r < outline.rows.size(); r++) {
            auto& row = outline.rows[r];
            if (row.kind == FlowRowKind::Group && row.parent < 0 && (int32_t) r != loopTop) {
                row.closed = true;
            }
        }
    }
    return outline;
}

auto flowGroupKindName(FlowGroupKind kind) -> std::string_view {
    switch (kind) {
        case FlowGroupKind::Block:
            return "block";
        case FlowGroupKind::Loop:
            return "loop";
        case FlowGroupKind::Branch:
            return "branch";
        case FlowGroupKind::Otherwise:
            return "otherwise";
        case FlowGroupKind::Lambda:
            return "lambda";
    }
    return "block";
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
