#include "codecommands.h"

#include "canvasremap.h"
#include "codediff.h"
#include "consolecommands.h"
#include "diffjson.h"
#include "flownav.h"
#include "log.h"
#include "rpcregistry.h"
#include "selectionhistory.h"
#include "treemapchanges.h"
#include "treemapoverlay.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <print>
#include <set>

namespace {

using Json = nlohmann::json;

auto kindRank(NodeKind kind) -> int {
    switch (kind) {
        case NodeKind::Target:
            return 0;
        case NodeKind::HeaderGroup:
            return 1;
        case NodeKind::File:
            return 2;
        case NodeKind::Class:
        case NodeKind::Struct:
        case NodeKind::Union:
        case NodeKind::Enum:
            return 3;
        case NodeKind::Function:
            return 4;
        case NodeKind::Method:
            return 5;
        case NodeKind::TypeAlias:
            return 6;
        case NodeKind::Variable:
            return 7;
        case NodeKind::Field:
            return 8;
        case NodeKind::Project:
            return 9;
    }
    return 9;
}

auto targetKindName(TargetKind kind) -> std::string_view {
    switch (kind) {
        case TargetKind::Program:
            return "program";
        case TargetKind::StaticLibrary:
            return "static-library";
        case TargetKind::SharedLibrary:
            return "shared-library";
        case TargetKind::None:
            return "";
    }
    return "";
}

auto rangeJson(const SourceRange& range) -> Json {
    return Json{{"path", range.path}, {"begin_line", range.beginLine}, {"end_line", range.endLine}};
}

auto briefJson(const CodeGraph& graph, NodeId id) -> Json {
    const auto& node = graph.node(id);
    Json out{{"id", id}, {"kind", nodeKindName(node.kind)}, {"name", node.name}, {"full_name", node.fullName}};
    if (node.kind == NodeKind::Target) {
        out["target_kind"] = targetKindName(node.targetKind);
    }
    return out;
}

auto nodeJson(const CodeModel& model, NodeId id) -> Json {
    const auto& graph = model.graph;
    const auto& node = graph.node(id);
    Json out = briefJson(graph, id);
    out["lines"] = node.lines;
    out["vendored"] = node.vendored;
    if (!node.usr.empty()) {
        out["usr"] = node.usr;
        out["declaration"] = rangeJson(node.declaration);
        out["definition"] = rangeJson(node.definition);
    }
    if (!node.paths.empty()) {
        out["paths"] = node.paths;
    }
    if (id != rootNode) {
        out["parent"] = briefJson(graph, node.parent);
        auto owner = graph.ownerOf(id);
        if (owner != rootNode && owner != id) {
            out["owner"] = briefJson(graph, owner);
        }
    }
    if (node.kind == NodeKind::Target) {
        for (const auto& target : model.build.targets) {
            if (target.name == node.name) {
                out["sources"] = target.sources.size();
                Json aliases = Json::object();
                for (const auto& [resolved, alias] : target.linkAliases) {
                    aliases[resolved] = alias;
                }
                out["link_aliases"] = aliases;
            }
        }
    }
    std::map<std::string, uint32_t> childKinds;
    Json children = Json::array();
    for (auto child : graph.children(id)) {
        childKinds[std::string(nodeKindName(graph.node(child).kind))]++;
        if (children.size() < 300) {
            children.push_back(briefJson(graph, child));
        }
    }
    out["child_counts"] = childKinds;
    out["children"] = children;
    Json edges = Json::object();
    for (auto kind : {EdgeKind::Links, EdgeKind::Includes, EdgeKind::References, EdgeKind::Inherits}) {
        auto outCount = graph.edgesOf(id, kind, Direction::Out).size();
        auto inCount = graph.edgesOf(id, kind, Direction::In).size();
        if (outCount + inCount > 0) {
            edges[std::string(edgeKindName(kind))] = Json{{"out", outCount}, {"in", inCount}};
        }
    }
    out["edges"] = edges;
    // A class's edges with its members' rolled up, as selecting it draws them.
    if (isSymbol(node.kind) && !graph.children(id).empty()) {
        Json rolled = Json::object();
        for (auto kind : {EdgeKind::References, EdgeKind::Inherits}) {
            auto outCount = edgesWithMembers(graph, id, kind, Direction::Out).size();
            auto inCount = edgesWithMembers(graph, id, kind, Direction::In).size();
            if (outCount + inCount > 0) {
                rolled[std::string(edgeKindName(kind))] = Json{{"out", outCount}, {"in", inCount}};
            }
        }
        out["with_members"] = rolled;
    }
    Json files = Json::array();
    for (const auto& file : codeFilesOf(graph, id)) {
        files.push_back(Json{{"path", file.path}, {"line", file.focusLine}});
    }
    out["code_files"] = files;
    return out;
}

// `members`: a symbol's members' edges rolled up into it, each with the members it comes through (`via`), edges between them left out.
// One of a node's code files by its path or its file name; an empty name is the first (an empty path when it has none). Nothing when no
// file matches.
auto codeFileNamed(const CodeGraph& graph, NodeId id, const std::string& name) -> std::optional<std::string> {
    if (name.empty()) {
        return std::string();
    }
    for (const auto& file : codeFilesOf(graph, id)) {
        if (file.path == name || file.path.ends_with("/" + name)) {
            return file.path;
        }
    }
    return std::nullopt;
}

auto edgesJson(const CodeGraph& graph, NodeId id, EdgeKind kind, Direction direction, bool members) -> Json {
    Json list = Json::array();
    std::set<NodeId> files;
    std::set<NodeId> owners;
    if (members && kind != EdgeKind::Contains) {
        for (const auto& edge : edgesWithMembers(graph, id, kind, direction)) {
            Json entry = briefJson(graph, edge.other);
            Json via = Json::array();
            for (auto member : edge.via) {
                via.push_back(graph.node(member).fullName);
            }
            entry["via"] = via;
            auto file = graph.fileOf(edge.other);
            if (file != rootNode) {
                files.insert(file);
                owners.insert(graph.ownerOf(file));
            }
            list.push_back(entry);
        }
    } else if (kind == EdgeKind::Contains) {
        auto ids = direction == Direction::Out ? std::vector<NodeId>(graph.children(id).begin(), graph.children(id).end())
                                               : std::vector<NodeId>{graph.node(id).parent};
        for (auto other : ids) {
            list.push_back(briefJson(graph, other));
        }
    } else {
        for (const auto* edge : graph.edgesOf(id, kind, direction)) {
            auto other = direction == Direction::Out ? edge->to : edge->from;
            Json entry = briefJson(graph, other);
            NodeId file = edge->site != rootNode ? edge->site : graph.fileOf(other);
            if (edge->site != rootNode) {
                entry["site"] = graph.node(edge->site).fullName;
            }
            if (file != rootNode) {
                files.insert(file);
                owners.insert(graph.ownerOf(file));
            }
            list.push_back(entry);
        }
    }
    Json fileList = Json::array();
    for (auto file : files) {
        fileList.push_back(graph.node(file).fullName);
    }
    std::map<std::string, uint32_t> byOwner;
    for (auto file : files) {
        byOwner[graph.node(graph.ownerOf(file)).fullName]++;
    }
    return Json{
        {"node", briefJson(graph, id)},
        {"kind", edgeKindName(kind)},
        {"direction", direction == Direction::Out ? "out" : "in"},
        {"count", list.size()},
        {"edges", list},
        {"files", fileList},
        {"files_by_owner", byOwner},
    };
}

auto sourceJson(const CodeModel& model, NodeId id) -> Json {
    const auto& graph = model.graph;
    const auto& node = graph.node(id);
    std::string path;
    uint32_t begin = 1;
    uint32_t end = 0;
    if (isSymbol(node.kind)) {
        path = node.definition.path;
        begin = node.definition.beginLine;
        end = node.definition.endLine;
    } else if (node.kind == NodeKind::File && !node.paths.empty()) {
        path = node.paths.front();
    } else {
        return Json{{"error", "only a file or a symbol has source"}};
    }
    std::ifstream in(model.build.projectRoot + "/" + path);
    Json lines = Json::array();
    std::string line;
    uint32_t number = 0;
    while (std::getline(in, line)) {
        number++;
        if (number < begin) {
            continue;
        }
        if (end != 0 && number > end) {
            break;
        }
        lines.push_back(line);
        if (lines.size() >= 2000) {
            break;
        }
    }
    return Json{{"node", briefJson(graph, id)}, {"path", path}, {"begin_line", begin}, {"lines", lines}};
}

auto indexJson(const CodeProject* project, const CodeModel* model) -> Json {
    Json out = Json::object();
    if (project != nullptr) {
        out["indexing"] = project->indexing();
        out["units_done"] = project->unitsDone();
        out["units_total"] = project->unitsTotal();
        if (!project->lastError().empty()) {
            out["error"] = project->lastError();
        }
    }
    if (model == nullptr) {
        out["ready"] = false;
        return out;
    }
    const auto& stats = model->stats;
    Json failures = Json::array();
    for (const auto& failure : stats.failures) {
        failures.push_back(Json{{"source", failure.source}, {"errors", failure.errors}, {"first_error", failure.firstError}});
    }
    out["ready"] = true;
    out["variant"] = stats.variant;
    out["project_root"] = stats.projectRoot;
    out["libclang"] = stats.libclang;
    out["targets"] = stats.targets;
    out["vendored_targets"] = stats.vendoredTargets;
    out["header_groups"] = stats.headerGroups;
    out["files"] = stats.files;
    out["symbols"] = stats.symbols;
    out["edges"] = Json{{"links", stats.links}, {"includes", stats.includes}, {"references", stats.references}, {"inherits", stats.inherits}};
    out["units"] = stats.units;
    out["units_with_errors"] = stats.unitsWithErrors;
    out["failures"] = failures;
    out["cache"] = Json{{"folder", stats.cacheFolder},
                        {"units_from_cache", stats.unitsFromCache},
                        {"units_parsed", stats.unitsParsed},
                        {"stale", stats.cacheStale},
                        {"bytes_read", stats.cacheBytesRead},
                        {"bytes_written", stats.cacheBytesWritten}};
    out["ms"] = Json{{"import", stats.importMs}, {"parse", stats.parseMs}, {"parse_cpu", stats.parseCpuMs}, {"merge", stats.mergeMs}, {"layout", stats.layoutMs}, {"treemap", stats.treemapMs}, {"history", stats.historyMs}};
    out["source_bytes"] = stats.sourceBytes;
    out["rows"] = stats.rows;
    out["links_drawn_by_default"] = stats.edgesDrawnByDefault;
    return out;
}

auto ownerName(const CodeGraph& graph, NodeId id) -> std::string {
    auto owner = graph.ownerOf(id);
    return owner != rootNode ? graph.node(owner).name : std::string();
}

auto stepJson(const CodeGraph& graph, const FlowStep& step, size_t index) -> Json {
    Json out{{"index", index}, {"kind", flowKindName(step.kind)}, {"parent", step.parent}, {"line", step.line}};
    if (!step.text.empty()) {
        out["text"] = step.text;
    }
    if (!step.comment.empty()) {
        out["comment"] = step.comment;
    }
    if (step.callee != rootNode) {
        out["callee"] = graph.node(step.callee).fullName;
        out["target"] = ownerName(graph, step.callee);
    }
    if (step.condition) {
        out["condition"] = true;
    }
    if (step.isVirtual) {
        out["virtual"] = true;
        Json targets = Json::array();
        for (auto target : step.targets) {
            targets.push_back(graph.node(target).fullName);
        }
        out["runs"] = targets;
        if (step.receiver != rootNode) {
            out["receiver"] = graph.node(step.receiver).fullName;
        }
    }
    return out;
}

// The threads of every program that reach a function: "Main", "Render".
auto threadsReaching(const CodeModel& model, NodeId function) -> Json {
    Json out = Json::array();
    for (const auto& program : model.flow.programs) {
        auto it = program.threadMask.find(function);
        if (it == program.threadMask.end()) {
            continue;
        }
        for (size_t t = 0; t < program.threads.size(); t++) {
            if ((it->second & threadBit(t)) != 0) {
                out.push_back(Json{{"program", model.graph.node(program.program).name}, {"thread", program.threads[t].name}});
            }
        }
    }
    return out;
}

// An outline's groups: the row each is, its heading, kind, step and enclosing group, its calls and the calls in its head; open or not when
// `closed` (a column's closed rows) is given.
auto groupsJson(const CodeGraph& graph, const FunctionFlow& flow, const FlowOutline& outline, const std::vector<uint32_t>* closed) -> Json {
    Json out = Json::array();
    for (size_t r = 0; r < outline.rows.size(); r++) {
        const auto& row = outline.rows[r];
        if (row.kind != FlowRowKind::Group) {
            continue;
        }
        Json condition = Json::array();
        for (auto step : row.condition) {
            const auto& callee = flow.steps[step].callee;
            condition.push_back(callee != rootNode ? graph.node(callee).fullName : flow.steps[step].text);
        }
        Json group{{"row", r},
                   {"title", row.title},
                   {"kind", flowGroupKindName(row.group)},
                   {"step", row.step},
                   {"parent", row.parent},
                   {"calls", row.calls},
                   {"condition", condition}};
        if (closed != nullptr) {
            group["open"] = !std::ranges::binary_search(*closed, (uint32_t) r);
        }
        out.push_back(group);
    }
    return out;
}

auto flowJson(const CodeModel& model, NodeId id) -> Json {
    const auto& graph = model.graph;
    const auto* flow = model.flow.flowOf(id);
    Json out{{"function", briefJson(graph, id)}};
    if (flow == nullptr) {
        out["steps"] = Json::array();
        out["groups"] = Json::array();
        return out;
    }
    out["path"] = flow->path;
    out["line"] = graph.node(id).definition.beginLine;
    auto outline = outlineOf(graph, *flow);
    out["groups"] = groupsJson(graph, *flow, outline, nullptr);
    out["main_loop"] = outline.loopRow >= 0 ? Json{{"row", outline.loopRow}, {"title", outline.loopTitle}, {"calls", outline.rows[(size_t) outline.loopRow].calls}} : Json(nullptr);
    out["calls"] = outline.calls;
    Json steps = Json::array();
    for (size_t i = 0; i < flow->steps.size(); i++) {
        auto step = stepJson(graph, flow->steps[i], i);
        if (outline.numbers[i] > 0) {
            step["number"] = outline.numbers[i];
        }
        steps.push_back(step);
    }
    out["steps"] = steps;
    Json uses = Json::array();
    for (const auto& use : flow->uses) {
        Json locks = Json::array();
        for (auto lock : use.locks) {
            locks.push_back(graph.node(lock).fullName);
        }
        uses.push_back(Json{{"member", graph.node(use.field).fullName}, {"kind", accessKindName(use.kind)}, {"line", use.line}, {"atomic", use.atomic}, {"locks", locks}});
    }
    out["members"] = uses;
    out["threads"] = threadsReaching(model, id);
    return out;
}

auto threadsJson(const CodeModel& model, const ProgramThreads& program) -> Json {
    const auto& graph = model.graph;
    Json threads = Json::array();
    for (size_t t = 0; t < program.threads.size(); t++) {
        const auto& thread = program.threads[t];
        std::set<NodeId> files;
        for (auto function : thread.reached) {
            files.insert(graph.fileOf(function));
        }
        Json entry{{"index", t}, {"name", thread.name}, {"functions", thread.reached.size()}, {"files", files.size()}};
        if (thread.entry != rootNode) {
            entry["entry"] = graph.node(thread.entry).fullName;
        }
        if (thread.startedIn != rootNode) {
            entry["started_in"] = graph.node(thread.startedIn).fullName;
            const auto* flow = model.flow.flowOf(thread.startedIn);
            if (flow != nullptr && thread.startStep >= 0) {
                entry["start"] = Json{{"path", flow->path}, {"line", flow->steps[(size_t) thread.startStep].line}, {"step", thread.startStep}};
            }
        }
        threads.push_back(entry);
    }
    Json handOffs = Json::array();
    for (const auto& handOff : program.handOffs) {
        Json members = Json::array();
        for (auto member : handOff.members) {
            members.push_back(graph.node(member).fullName);
        }
        Json locks = Json::array();
        for (auto lock : handOff.locks) {
            locks.push_back(graph.node(lock).fullName);
        }
        handOffs.push_back(Json{
            {"from", program.threads[handOff.from].name},
            {"to", program.threads[handOff.to].name},
            {"writer", graph.node(handOff.writer).fullName},
            {"reader", graph.node(handOff.reader).fullName},
            {"members", members},
            {"locks", locks},
            {"atomic", handOff.atomic},
            {"shared", handOff.shared},
            {"inferred", true},
        });
    }
    return Json{{"program", graph.node(program.program).name}, {"main", graph.node(program.main).fullName}, {"threads", threads}, {"hand_offs", handOffs}};
}

// A program target by name, or the program whose main a name resolves to.
auto findProgram(const CodeModel& model, std::string_view name) -> const ProgramThreads* {
    auto id = resolveNode(model.graph, name);
    if (!id) {
        return nullptr;
    }
    if (const auto* program = model.flow.programOf(*id)) {
        return program;
    }
    return model.flow.programOf(model.graph.ownerOf(*id));
}

auto printFlow(const CodeModel& model, NodeId id) -> void {
    const auto& graph = model.graph;
    const auto* flow = model.flow.flowOf(id);
    std::println("{}  {}:{}", graph.node(id).fullName, graph.node(id).definition.path, graph.node(id).definition.beginLine);
    if (flow == nullptr) {
        std::println("  no flow: no calls into the project");
        return;
    }
    // As the flow pane reads it, with each row's step index and, for the command line, its code.
    auto outline = outlineOf(graph, *flow);
    for (size_t r = 0; r < outline.rows.size(); r++) {
        const auto& row = outline.rows[r];
        const auto& step = flow->steps[row.step];
        auto indent = std::string((size_t) row.depth * 2, ' ');
        switch (row.kind) {
            case FlowRowKind::Group: {
                std::string decided;
                for (auto condition : row.condition) {
                    auto callee = flow->steps[condition].callee;
                    decided += (decided.empty() ? "" : ", ") + (callee != rootNode ? graph.node(callee).name : flow->steps[condition].text);
                }
                std::println("     {}{} {} · {} · {} {}{}   row {}, #{}  {}",
                             indent,
                             row.closed ? "▸" : "▾",
                             row.title,
                             flowGroupKindName(row.group),
                             row.calls,
                             row.calls == 1 ? "call" : "calls",
                             decided.empty() ? std::string() : std::format(" · decided by {}", decided),
                             r,
                             row.step,
                             step.text);
                break;
            }
            case FlowRowKind::Call: {
                std::string name = "indirect call";
                std::string detail;
                if (step.kind == FlowKind::ThreadStart && step.callee != rootNode) {
                    name = "starts " + graph.node(step.callee).fullName;
                } else if (!step.targets.empty()) {
                    name = graph.node(step.targets.front()).fullName;
                    detail = std::format(" [{}]{}", ownerName(graph, step.targets.front()), step.targets.size() > 1 ? std::format(" +{}", step.targets.size() - 1) : std::string());
                }
                std::println("{:>4} {}  {}{}   #{}  {}", row.number, indent, name, detail, row.step, step.text);
                break;
            }
            case FlowRowKind::Stop:
                std::println("     {}  stops here   #{}  {}", indent, row.step, step.text);
                break;
        }
    }
}

auto printThreads(const CodeModel& model, const ProgramThreads& program) -> void {
    auto value = threadsJson(model, program);
    std::println("{}: {} threads, {} hand-offs (inferred)", value["program"].get<std::string>(), value["threads"].size(), value["hand_offs"].size());
    for (const auto& thread : value["threads"]) {
        std::println("  {:<28} entry {:<36} {} functions, {} files{}",
                     thread["name"].get<std::string>(),
                     thread.value("entry", ""),
                     thread["functions"].get<size_t>(),
                     thread["files"].get<size_t>(),
                     thread.contains("start") ? std::format("  started at {}:{}", thread["start"]["path"].get<std::string>(), thread["start"]["line"].get<uint32_t>()) : std::string());
    }
    size_t shared = 0;
    for (const auto& handOff : value["hand_offs"]) {
        if (handOff["shared"].get<bool>()) {
            shared++;
            continue;
        }
        std::string members;
        for (const auto& member : handOff["members"]) {
            members += (members.empty() ? "" : ", ") + member.get<std::string>();
        }
        std::string locks;
        for (const auto& lock : handOff["locks"]) {
            locks += (locks.empty() ? "" : ", ") + lock.get<std::string>();
        }
        std::println("  {} → {}: {} → {}  [{}]  {}",
                     handOff["from"].get<std::string>(),
                     handOff["to"].get<std::string>(),
                     handOff["writer"].get<std::string>(),
                     handOff["reader"].get<std::string>(),
                     members,
                     handOff["atomic"].get<bool>() && locks.empty() ? std::string("atomic") : "under " + locks);
    }
    if (shared > 0) {
        std::println("  and {} through functions most threads run (the profiler's, the log's): --json lists them", shared);
    }
}

auto round1(float value) -> double {
    return std::round((double) value * 10.0) / 10.0;
}

auto layoutJson(const CodeModel& model) -> Json {
    const auto& graph = model.graph;
    const auto& layout = model.layout;
    Json boxes = Json::array();
    for (const auto& box : layout.boxes) {
        boxes.push_back(Json{
            {"node", graph.node(box.node).fullName},
            {"row", box.row},
            {"x", round1(box.x)},
            {"y", round1(box.y)},
            {"w", round1(box.width)},
            {"h", round1(box.height)},
        });
    }
    Json chips = Json::array();
    for (const auto& chip : layout.chips) {
        Json bars = Json::array();
        for (const auto& bar : chip.bars) {
            bars.push_back(Json{{"kind", nodeKindName(bar.kind)}, {"w", round1(bar.width)}});
        }
        chips.push_back(Json{
            {"file", graph.node(chip.file).fullName},
            {"x", round1(chip.x)},
            {"y", round1(chip.y)},
            {"w", round1(chip.width)},
            {"h", round1(chip.height)},
            {"fan_in", chip.fanIn},
            {"more", chip.moreSymbols},
            {"bars", bars},
        });
    }
    Json edges = Json::array();
    for (const auto& edge : layout.edges) {
        edges.push_back(Json{
            {"from", graph.node(edge.from).fullName},
            {"to", graph.node(edge.to).fullName},
            {"header_only", edge.headerOnly},
            {"drawn_by_default", edge.drawnByDefault},
        });
    }
    return Json{
        {"world", Json{{"w", round1(layout.worldWidth)}, {"h", round1(layout.worldHeight)}}},
        {"rows", layout.rows},
        {"boxes", boxes},
        {"chips", chips},
        {"edges", edges},
    };
}

auto rectJson(const TreemapRect& rect) -> Json {
    return Json{{"x", round1(rect.x)}, {"y", round1(rect.y)}, {"w", round1(rect.width)}, {"h", round1(rect.height)}};
}

auto round3(float value) -> double {
    return std::round((double) value * 1000.0) / 1000.0;
}

auto treemapLayoutJson(const CodeModel& model, bool vendored) -> Json {
    const auto& graph = model.graph;
    const auto& layout = treemapOf(model, vendored);
    Json groups = Json::array();
    for (const auto& group : layout.groups) {
        Json tiles = Json::array();
        for (auto index : group.tiles) {
            const auto& tile = layout.tiles[index];
            Json paths = Json::array();
            for (const auto& path : tile.paths) {
                paths.push_back(Json{{"path", path.path}, {"first_row", path.firstRow}, {"lines", path.lines}});
            }
            tiles.push_back(Json{
                {"file", graph.node(tile.file).fullName},
                {"rect", rectJson(tile.rect)},
                {"rows", tile.rows},
                {"columns", tile.columns},
                {"rows_per_column", tile.rowsPerColumn},
                {"text_scale", round3(tile.textScale)},
                {"bands", tile.bands.size()},
                {"paths", paths},
            });
        }
        groups.push_back(Json{{"node", graph.node(group.node).fullName}, {"rect", rectJson(group.rect)}, {"heading", round1(group.heading)}, {"lines", group.lines}, {"tiles", tiles}});
    }
    return Json{
        {"world", Json{{"w", round1(layout.worldWidth)}, {"h", round1(layout.worldHeight)}}},
        {"vendored", vendored},
        {"rows", layout.rows},
        {"text_scale", round3(layout.medianTextScale)},
        {"code_chars", layout.rules.codeChars},
        {"groups", groups},
    };
}

// What is at a world point of the treemap: the innermost node, and in a tile the path and line (0: the path's heading).
// Against a base, what the change did to the line.
// With an overlay, the value of the node there, or of its file.
auto treemapPointJson(const CodeModel& model, const TreemapLayout& layout, float x, float y, const ChangeSet* changes, const OverlayData* overlay) -> Json {
    auto point = pointAt(layout, x, y);
    Json out{{"node", point.node != rootNode ? briefJson(model.graph, point.node) : Json(nullptr)}};
    if (point.tile != nullptr) {
        out["file"] = model.graph.node(point.tile->file).fullName;
    }
    if (point.row) {
        if (auto line = lineAt(*point.tile, *point.row); line.path != nullptr) {
            out["path"] = line.path->path;
            out["line"] = line.line;
            if (changes != nullptr) {
                auto change = lineChangeOf(*changes, line.path->path, line.line);
                out["change"] = change != Change::None ? Json(changeName(change)) : Json(nullptr);
            }
        }
    }
    if (overlay != nullptr && point.tile != nullptr) {
        auto found = overlay->items.find(point.node);
        if (found == overlay->items.end()) {
            found = overlay->items.find(point.tile->file);
        }
        out["overlay"] = found != overlay->items.end() ? Json{{"value", found->second.value}, {"text", overlayText(model, *overlay, found->first)}} : Json(nullptr);
    }
    return out;
}

// An overlay's data: its scale, histogram and the first `most` of its ranking.
auto overlayJson(const CodeModel& model, const OverlayData& data, size_t most) -> Json {
    const auto& info = overlayInfo(data.overlay);
    Json bins = Json::array();
    for (const auto& bin : data.bins) {
        bins.push_back(Json{{"from", bin.from}, {"to", bin.to}, {"count", bin.count}, {"lines", bin.lines}});
    }
    Json top = Json::array();
    for (auto id : data.ranked) {
        if (top.size() == most) {
            break;
        }
        const auto& item = data.items.at(id);
        const auto& node = model.graph.node(id);
        Json row = briefJson(model.graph, id);
        row["value"] = item.value;
        row["text"] = overlayText(model, data, id);
        if (isSymbol(node.kind)) {
            row["path"] = node.definition.path;
            row["line"] = node.definition.beginLine;
        }
        if (data.overlay == TreemapOverlay::Relations) {
            row["relation"] = item.relation == relationUses ? "used by it" : item.relation == relationUsedBy ? "uses it"
                                                                                                             : "both";
        }
        top.push_back(row);
    }
    Json out{
        {"name", info.name},
        {"title", info.title},
        {"description", info.description},
        {"unit", info.unit},
        {"items", info.items},
        {"count", data.items.size()},
        {"scale", Json::array({info.low, info.high})},
        {"histogram", bins},
        {"top", top},
    };
    if (data.overlay == TreemapOverlay::Relations) {
        out["about"] = data.subject != rootNode ? briefJson(model.graph, data.subject) : Json(nullptr);
    }
    if (data.overlay == TreemapOverlay::Churn) {
        out["days"] = model.history.days;
        out["commits"] = model.history.commits;
    }
    if (!data.note.empty()) {
        out["note"] = data.note;
    }
    return out;
}

// The record code.overlay: the overlay the treemap shows, and the values it is kept to.
auto overlayStateJson(const CodeProject& project, CanvasState& canvas) -> Json {
    const auto* model = project.model().get();
    auto& state = canvas.treemap;
    const auto* data = model != nullptr ? overlayOf(*model, state, canvas.selected) : nullptr;
    if (data == nullptr) {
        return Json{{"name", overlayInfo(state.overlay).name}};
    }
    auto out = overlayJson(*model, *data, 10);
    uint32_t shown = 0;
    for (const auto& [id, item] : data->items) {
        shown += overlayShows(state, item.value) ? 1 : 0;
    }
    out["from"] = state.overlayFrom ? Json(*state.overlayFrom) : Json(nullptr);
    out["to"] = state.overlayTo ? Json(*state.overlayTo) : Json(nullptr);
    out["shown"] = shown;
    out["drawn"] = state.overlayDrawn;
    return out;
}

auto treemapJson(const CodeProject& project, CanvasState& canvas) -> Json {
    const auto* model = project.model().get();
    auto changes = project.changes();
    auto& state = canvas.treemap;
    const auto& camera = state.camera;
    Json out{
        {"open", state.open},
        {"centre", Json::array({round1(camera.centreX), round1(camera.centreY)})},
        {"zoom", std::round((double) camera.zoom * 10000.0) / 10000.0},
        {"flying", camera.flyFrames > 0 || state.fitRequested || state.showRequested},
        {"viewport", Json::array({state.viewportWidth, state.viewportHeight})},
        {"vendored", state.vendored},
        {"drawn", Json{{"tiles", state.tilesDrawn}, {"by_detail", Json{{"tiles", state.tilesByDetail[0]}, {"lines", state.tilesByDetail[1]}, {"text", state.tilesByDetail[2]}}}, {"bands", state.bandsDrawn}, {"lines_as_bars", state.linesAsBars}, {"lines_as_text", state.linesAsText}}},
        {"changes", Json{{"marked", state.marked}, {"tiles", state.tilesChanged}, {"hunks", state.hunks}, {"hunks_drawn", state.hunksDrawn}}},
        {"overlay", overlayInfo(state.overlay).name},
        {"draw_ms", state.drawMs},
        {"frame", state.frame},
    };
    if (model != nullptr) {
        const auto& layout = treemapOf(*model, state.vendored);
        float rowPixels = layout.rules.lineHeight * layout.medianTextScale * camera.zoom;
        out["detail"] = treemapDetailName(treemapDetailFor(rowPixels));
        out["row_pixels"] = round3(rowPixels);
        out["middle"] = treemapPointJson(*model, layout, camera.centreX, camera.centreY, changes.get(), overlayOf(*model, state, canvas.selected));
        out["layout"] = Json{{"groups", layout.groups.size()}, {"tiles", layout.tiles.size()}, {"rows", layout.rows}, {"bands", layout.bands}, {"text_scale", round3(layout.medianTextScale)}, {"world", Json::array({round1(layout.worldWidth), round1(layout.worldHeight)})}};
    }
    return out;
}

auto canvasJson(const CodeModel* model, const CanvasState& canvas) -> Json {
    Json out{
        {"centre", Json::array({round1(canvas.camera.centreX), round1(canvas.camera.centreY)})},
        {"zoom", std::round((double) canvas.camera.zoom * 1000.0) / 1000.0},
        {"detail", detailName(detailFor(canvas.camera.zoom))},
        {"viewport", Json::array({canvas.viewportWidth, canvas.viewportHeight})},
        {"visible", Json{{"boxes", canvas.visibleBoxes}, {"chips", canvas.visibleChips}, {"edges", canvas.visibleEdges}}},
        {"draw_ms", canvas.drawMs},
        {"frame_ms", canvas.frameMs},
        {"frame", canvas.frame},
        {"show_covered_links", canvas.showCoveredLinks},
        {"pan_pending", Json::array({round1(canvas.camera.panX), round1(canvas.camera.panY)})},
    };
    out["show_changes"] = canvas.showChanges;
    if (model != nullptr && canvas.drawerOpen) {
        out["drawer"] = briefJson(model->graph, canvas.drawerNode);
        auto file = drawerCodeFile(model->graph, canvas);
        out["drawer_file"] = Json{{"path", file.path}, {"line", file.focusLine}};
        Json files = Json::array();
        for (const auto& each : codeFilesOf(model->graph, canvas.drawerNode)) {
            files.push_back(each.path);
        }
        out["drawer_files"] = files;
        out["drawer_mode"] = canvas.drawerMode == DrawerMode::Diff ? "diff" : "current";
        // The lines selected, and where they are as a copy names them.
        if (canvas.drawerSelection.first != 0) {
            out["drawer_selection"] = Json{{"first", canvas.drawerSelection.first},
                                           {"last", canvas.drawerSelection.last},
                                           {"location", canvas.drawerExcerpt.substr(0, canvas.drawerExcerpt.find('\n'))}};
        }
        if (canvas.drawerMode == DrawerMode::Diff) {
            // The hunks are the changes in the whole file, or git's hunks with Changes only.
            out["drawer_changes_only"] = canvas.drawerChangesOnly;
            out["drawer_hunk"] = canvas.drawerHunk >= 0 ? Json(canvas.drawerHunk + 1) : Json(nullptr);
            out["drawer_hunks"] = canvas.drawerHunks;
        }
    }
    if (model != nullptr && canvas.unfoldedClass != rootNode) {
        out["unfolded"] = Json{{"class", briefJson(model->graph, canvas.unfoldedClass)}, {"members", canvas.unfoldedMembers}};
    }
    // The edges drawn for the selection and Follow, each with what a click on it does (code.edge.open), and the one hovered or held.
    if (model != nullptr) {
        Json edges = Json::array();
        for (size_t i = 0; i < canvas.drawnEdges.size(); i++) {
            const auto& edge = canvas.drawnEdges[i];
            Json each{{"index", i},
                      {"kind", edge.kind},
                      {"direction", edge.outgoing ? "out" : "in"},
                      {"near", model->graph.node(edge.near).fullName},
                      {"far", briefJson(model->graph, edge.far)},
                      {"label", edge.label},
                      {"leaves", edge.leaves},
                      {"exit_label", edge.exitLabel}};
            if (edge.flowFunction != rootNode && edge.flowStep >= 0) {
                uint32_t number = 0;
                if (const auto* flow = model->flow.flowOf(edge.flowFunction)) {
                    number = outlineOf(model->graph, *flow).numbers[(size_t) edge.flowStep];
                }
                each["opens"] = Json{{"flow", model->graph.node(edge.flowFunction).fullName}, {"step", number}};
            } else {
                each["opens"] = Json{{"jump", model->graph.node(edge.far).fullName}};
            }
            edges.push_back(each);
        }
        out["edges"] = edges;
        out["hovered_edge"] = canvas.hoveredEdge >= 0 ? Json(canvas.hoveredEdge) : Json(nullptr);
        out["held_edge"] = canvas.heldEdge >= 0 ? Json(canvas.heldEdge) : Json(nullptr);
    }
    return out;
}

// The selection, and its change when there are changes against a base.
auto selectionJson(const CodeModel* model, const CanvasState& canvas, const ChangeSet* changes) -> Json {
    if (model == nullptr || canvas.selected == rootNode) {
        return Json{{"selected", nullptr}};
    }
    Json out{{"selected", nodeJson(*model, canvas.selected)}};
    if (changes != nullptr) {
        out["change"] = nodeChangeJson(*changes, canvas.selected, rootNode);
    }
    return out;
}

// A flow's change: its calls added, removed and moved, by name; with `detail`, the change of each step and outline row of the head's flow.
auto flowChangeJson(const ChangeSet& changes, const FlowChange& change, bool detail) -> Json {
    const auto& head = changes.head->graph;
    const auto& base = changes.base->graph;
    const auto* headFlow = changes.head->flow.flowOf(change.function);
    const auto* baseFlow = changes.base->flow.flowOf(change.baseFunction);
    Json out{
        {"calls_added", change.added},
        {"calls_removed", change.removed},
        {"calls_moved", change.moved},
        {"groups_added", change.groupsAdded},
        {"groups_removed", change.groupsRemoved},
    };
    if (!detail) {
        return out;
    }
    Json steps = Json::array();
    for (size_t i = 0; i < change.stepChange.size(); i++) {
        if (change.stepChange[i] == Change::None && change.stepMoved[i] == 0) {
            continue;
        }
        steps.push_back(Json{{"index", i}, {"call", callName(head, headFlow->steps[i])}, {"change", changeName(change.stepChange[i])}, {"moved", change.stepMoved[i] != 0}});
    }
    out["steps"] = steps;
    Json removed = Json::array();
    for (const auto& call : change.calls) {
        if (call.change == Change::Removed && !call.moved && baseFlow != nullptr) {
            removed.push_back(callName(base, baseFlow->steps[(size_t) call.baseStep]));
        }
    }
    out["removed"] = removed;
    Json rows = Json::array();
    for (size_t r = 0; r < change.rowChange.size(); r++) {
        if (change.rowChange[r] != Change::None) {
            rows.push_back(Json{{"row", r}, {"change", changeName(change.rowChange[r])}});
        }
    }
    out["rows"] = rows;
    return out;
}

// The flow pane and Follow: the focused column's function, its groups and which are open, the selected step with where it lands and the threads it hands work
// to, and every column, left to right.
auto flowStateJson(const CodeModel* model, const CanvasState& canvas, const ChangeSet* changes) -> Json {
    Json out{{"open", canvas.flowOpen}};
    if (model == nullptr) {
        return out;
    }
    if (changes != nullptr) {
        out["changed_only"] = canvas.flowChangedOnly;
    }
    auto changeOfFlow = [changes](NodeId function) -> const FlowChange* {
        if (changes == nullptr) {
            return nullptr;
        }
        auto it = changes->flows.find(function);
        return it != changes->flows.end() ? &it->second : nullptr;
    };
    const auto& graph = model->graph;
    out["follow"] = canvas.follow != rootNode ? briefJson(graph, canvas.follow) : Json(nullptr);
    const auto* column = canvas.focusedFlow();
    const auto* flow = column != nullptr ? model->flow.flowOf(column->function) : nullptr;
    if (flow == nullptr) {
        return out;
    }
    out["focus"] = canvas.flowFocus;
    Json columns = Json::array();
    for (const auto& each : canvas.flowColumns) {
        Json entry{{"function", graph.node(each.function).fullName}, {"step", each.step}};
        const auto* eachFlow = model->flow.flowOf(each.function);
        if (eachFlow != nullptr && each.step >= 0 && each.step < (int32_t) eachFlow->steps.size()) {
            entry["step_text"] = eachFlow->steps[(size_t) each.step].text;
        }
        if (const auto* change = changeOfFlow(each.function)) {
            entry["change"] = flowChangeJson(*changes, *change, false);
        }
        columns.push_back(entry);
    }
    out["columns"] = columns;
    out["function"] = briefJson(graph, column->function);
    out["path"] = flow->path;
    auto outline = outlineOf(graph, *flow);
    out["calls"] = outline.calls.size();
    out["groups"] = groupsJson(graph, *flow, outline, &column->closed);
    if (const auto* change = changeOfFlow(column->function)) {
        out["change"] = flowChangeJson(*changes, *change, true);
    } else if (changes != nullptr) {
        out["change"] = nullptr;
    }
    const auto* program = threadsProgramFor(*model, canvas, column->function);
    if (program != nullptr) {
        out["program"] = graph.node(program->program).name;
        Json runsOn = Json::array();
        if (auto it = program->threadMask.find(column->function); it != program->threadMask.end()) {
            for (size_t t = 0; t < program->threads.size(); t++) {
                if ((it->second & threadBit(t)) != 0) {
                    runsOn.push_back(program->threads[t].name);
                }
            }
        }
        out["runs_on"] = runsOn;
    }
    if (column->step >= 0 && column->step < (int32_t) flow->steps.size()) {
        const auto& step = flow->steps[(size_t) column->step];
        auto stepOut = stepJson(graph, step, (size_t) column->step);
        stepOut["number"] = flowStepNumber(*model, canvas);
        Json targets = Json::array();
        for (auto target : step.targets) {
            targets.push_back(briefJson(graph, target));
        }
        stepOut["targets"] = targets;
        if (program != nullptr) {
            Json handsTo = Json::array();
            for (auto to : stepHandsTo(*model, *program, column->function, step)) {
                handsTo.push_back(program->threads[to].name);
            }
            stepOut["hands_to"] = handsTo;
            stepOut["hands_to_inferred"] = true;
        }
        out["step"] = stepOut;
    } else {
        out["step"] = nullptr;
    }
    return out;
}

// The threads overlay: on or off, the program it shows, its threads and how many hand-offs.
auto threadsStateJson(const CodeModel* model, const CanvasState& canvas) -> Json {
    Json out{{"show", canvas.showThreads}};
    if (model == nullptr) {
        return out;
    }
    const auto& graph = model->graph;
    auto focus = canvas.flowFunction() != rootNode ? canvas.flowFunction() : canvas.selected;
    const auto* program = threadsProgramFor(*model, canvas, focus != rootNode && isSymbol(graph.node(focus).kind) ? focus : rootNode);
    if (program == nullptr) {
        out["program"] = nullptr;
        return out;
    }
    out["program"] = graph.node(program->program).name;
    Json threads = Json::array();
    for (const auto& thread : program->threads) {
        threads.push_back(Json{{"name", thread.name}, {"entry", graph.node(thread.entry).fullName}, {"functions", thread.reached.size()}});
    }
    out["threads"] = threads;
    size_t shared = 0;
    for (const auto& handOff : program->handOffs) {
        shared += handOff.shared ? 1 : 0;
    }
    out["hand_offs"] = program->handOffs.size() - shared;
    out["hand_offs_shared"] = shared;
    out["inferred"] = true;
    return out;
}

// Changes against a base: whether they show, the base asked for and how far its changes are, and the changes themselves.
auto changesStateJson(const CodeProject& project, const CanvasState& canvas) -> Json {
    Json out{
        {"shown", canvas.showChanges},
        {"pane_open", canvas.changesOpen},
        {"view", canvas.changesView == ChangesView::Lines ? "lines" : "structure"},
        {"asked", project.baseAsked().empty() ? Json(nullptr) : Json(project.baseAsked())},
        {"pending", project.diffPending()},
        {"stage", diffStageName(project.diffStage())},
    };
    if (project.diffing()) {
        out["base_units"] = Json{{"done", project.baseUnitsDone()}, {"total", project.baseUnitsTotal()}};
    }
    if (!project.diffError().empty()) {
        out["error"] = project.diffError();
    }
    auto changes = project.changes();
    if (changes == nullptr) {
        out["changes"] = nullptr;
        return out;
    }
    out["changes"] = changesJson(*changes, true);
    return out;
}

auto enumField(std::string name, std::string description, std::vector<std::string> values) -> RpcField {
    auto field = requiredField(std::move(name), RpcType::Enum, std::move(description));
    field.enumValues = std::move(values);
    return field;
}

struct Context {
    CodeProject* project = nullptr;
    CanvasState* canvas = nullptr;
};

// The model, or a failed responder saying why there is none.
auto requireModel(Context& context, RpcResponder& responder) -> const CodeModel* {
    const auto* model = context.project->model().get();
    if (model == nullptr) {
        responder.fail(rpc::appError,
                       std::format("the code index is not ready: {} of {} units", context.project->unitsDone(), context.project->unitsTotal()));
    }
    return model;
}

auto requireNode(const CodeModel& model, const Json& params, RpcResponder& responder) -> std::optional<NodeId> {
    auto name = params.value("name", "");
    auto id = resolveNode(model.graph, name);
    if (!id) {
        responder.fail(rpc::appError, std::format("no node named '{}'", name));
    }
    return id;
}

auto parseFloat(std::string_view text, float& out) -> bool {
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc() && ptr == text.data() + text.size();
}

auto trim(const std::string& text) -> std::string {
    auto begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos) {
        return {};
    }
    auto end = text.find_last_not_of(" \t");
    return text.substr(begin, end - begin + 1);
}

auto nameParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto name = trim(args);
    if (name.empty()) {
        return std::unexpected("needs a name");
    }
    return rpc::Json{{"name", name}};
}

auto fileParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto file = trim(args);
    if (file.empty()) {
        return std::unexpected("drawer-file <path or file name>");
    }
    return rpc::Json{{"file", file}};
}

// "<first>[-<last>]", or nothing to clear the selection.
auto selectLinesParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    if (text.empty()) {
        return rpc::Json::object();
    }
    auto dash = text.find('-');
    uint32_t first = 0;
    uint32_t last = 0;
    auto firstText = text.substr(0, dash);
    auto [ptr, ec] = std::from_chars(firstText.data(), firstText.data() + firstText.size(), first);
    if (ec != std::errc() || ptr != firstText.data() + firstText.size() || first == 0) {
        return std::unexpected("drawer-select <first>[-<last>]");
    }
    last = first;
    if (dash != std::string::npos) {
        auto lastText = text.substr(dash + 1);
        auto [end, error] = std::from_chars(lastText.data(), lastText.data() + lastText.size(), last);
        if (error != std::errc() || end != lastText.data() + lastText.size() || last < first) {
            return std::unexpected("drawer-select <first>[-<last>]");
        }
    }
    return rpc::Json{{"first", first}, {"last", last}};
}

auto optionalNameParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto name = trim(args);
    if (name.empty()) {
        return rpc::Json::object();
    }
    return rpc::Json{{"name", name}};
}

// Nothing, or "fresh".
auto reindexParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto word = trim(args);
    if (word.empty()) {
        return rpc::Json::object();
    }
    if (word == "fresh") {
        return rpc::Json{{"fresh", true}};
    }
    return std::unexpected("reindex [fresh]");
}

auto queryParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto query = trim(args);
    if (query.empty()) {
        return std::unexpected("needs text to find");
    }
    return rpc::Json{{"query", query}};
}

// "targets", "files", "symbols" or a number.
auto zoomParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    for (auto detail : {Detail::Targets, Detail::Files, Detail::Symbols}) {
        if (text == detailName(detail)) {
            return rpc::Json{{"zoom", zoomFor(detail)}};
        }
    }
    float zoom = 0.0f;
    if (!parseFloat(text, zoom) || zoom <= 0.0f) {
        return std::unexpected("needs targets, files, symbols or a zoom above 0");
    }
    return rpc::Json{{"zoom", zoom}};
}

// "x,y,zoom"
auto viewParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    float values[3] = {};
    size_t start = 0;
    for (int i = 0; i < 3; i++) {
        auto comma = text.find(',', start);
        auto part = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!parseFloat(part, values[i])) {
            return std::unexpected("needs x,y,zoom");
        }
        if (comma == std::string::npos && i < 2) {
            return std::unexpected("needs x,y,zoom");
        }
        start = comma + 1;
    }
    return rpc::Json{{"x", values[0]}, {"y", values[1]}, {"zoom", values[2]}};
}

// "[name]", "<path>:<line>"
auto treemapShowParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto name = trim(args);
    if (name.empty()) {
        return rpc::Json::object();
    }
    auto colon = name.rfind(':');
    if (colon != std::string::npos && colon + 1 < name.size()) {
        uint32_t line = 0;
        auto [ptr, ec] = std::from_chars(name.data() + colon + 1, name.data() + name.size(), line);
        if (ec == std::errc() && ptr == name.data() + name.size()) {
            return rpc::Json{{"name", name.substr(0, colon)}, {"line", line}};
        }
    }
    return rpc::Json{{"name", name}};
}

// "dx,dy", screen pixels
auto panParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    auto comma = text.find(',');
    if (comma == std::string::npos) {
        return std::unexpected("needs dx,dy in pixels");
    }
    float dx = 0.0f;
    float dy = 0.0f;
    if (!parseFloat(text.substr(0, comma), dx) || !parseFloat(text.substr(comma + 1), dy)) {
        return std::unexpected("needs dx,dy in pixels");
    }
    return rpc::Json{{"dx", dx}, {"dy", dy}};
}

// "<n>", "#<index>", "in", or "<n> in"
auto stepParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    rpc::Json out = rpc::Json::object();
    if (text.ends_with(" in") || text == "in") {
        out["in"] = true;
        text = trim(text.substr(0, text.size() - 2));
    }
    if (text.empty()) {
        if (out.contains("in")) {
            return out;
        }
        return std::unexpected("step <n> | #<index> | in | <n> in");
    }
    bool byIndex = text.starts_with("#");
    auto digits = byIndex ? std::string_view(text).substr(1) : std::string_view(text);
    uint32_t value = 0;
    auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (ec != std::errc() || ptr != digits.data() + digits.size()) {
        return std::unexpected("step <n> | #<index> | in | <n> in");
    }
    out[byIndex ? "index" : "number"] = value;
    return out;
}

// "<n>": a flow pane column, from 1.
auto columnParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    uint32_t value = 0;
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc() || ptr != text.data() + text.size()) {
        return std::unexpected("column <n>");
    }
    return rpc::Json{{"column", value}};
}

// "<n>": an edge of the code.canvas record's edges; "" for none.
auto edgeParser(const std::string& args, bool optional) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    if (text.empty() && optional) {
        return rpc::Json::object();
    }
    uint32_t value = 0;
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc() || ptr != text.data() + text.size()) {
        return std::unexpected(optional ? "edge-hover [n]" : "edge-open <n>");
    }
    return rpc::Json{{"index", value}};
}

auto edgeOpenParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    return edgeParser(args, false);
}

auto edgeHoverParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    return edgeParser(args, true);
}

// "<row>", "<row> open", "<row> close": a group of the focused flow column.
auto groupParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    rpc::Json out = rpc::Json::object();
    for (auto [word, open] : {std::pair{std::string_view(" open"), true}, std::pair{std::string_view(" close"), false}}) {
        if (text.ends_with(word)) {
            out["open"] = open;
            text = trim(text.substr(0, text.size() - word.size()));
        }
    }
    uint32_t value = 0;
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc() || ptr != text.data() + text.size()) {
        return std::unexpected("group <row> [open|close]");
    }
    out["row"] = value;
    return out;
}

// "on", "off", "on <program>"
auto threadsParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    auto space = text.find(' ');
    auto word = space == std::string::npos ? text : text.substr(0, space);
    if (word != "on" && word != "off") {
        return std::unexpected("threads on [program] | off");
    }
    rpc::Json out{{"show", word == "on"}};
    if (space != std::string::npos) {
        out["program"] = trim(text.substr(space + 1));
    }
    return out;
}

// "<revision>", "head", "last", "branch" or "off"
auto diffParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto word = trim(args);
    if (word.empty()) {
        return std::unexpected("diff <revision>|head|last|branch|off");
    }
    return rpc::Json{{"base", word}};
}

// "on" or "off", as {key: bool}.
auto onOff(const std::string& args, const char* key, const char* usage) -> std::expected<rpc::Json, std::string> {
    auto word = trim(args);
    if (word != "on" && word != "off") {
        return std::unexpected(usage);
    }
    return rpc::Json{{key, word == "on"}};
}

auto changesParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    return onOff(args, "show", "changes on|off");
}

auto treemapVendoredParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    return onOff(args, "show", "treemap-vendored on|off");
}

// "<name>", "<name> <from>-<to>", either end left out
auto treemapOverlayParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    constexpr const char* usage = "needs a name, and optionally a range: length 100-, length 50-100, usage 0-0";
    auto text = trim(args);
    auto space = text.find(' ');
    rpc::Json out{{"name", text.substr(0, space)}};
    if (text.empty()) {
        return std::unexpected(usage);
    }
    if (space == std::string::npos) {
        return out;
    }
    auto range = trim(text.substr(space + 1));
    auto dash = range.find('-');
    if (dash == std::string::npos) {
        return std::unexpected(usage);
    }
    for (const auto& [key, part] : {std::pair{"from", range.substr(0, dash)}, std::pair{"to", range.substr(dash + 1)}}) {
        if (part.empty()) {
            continue;
        }
        uint32_t value = 0;
        auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (error != std::errc() || end != part.data() + part.size()) {
            return std::unexpected(usage);
        }
        out[key] = value;
    }
    return out;
}

auto flowChangedParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    return onOff(args, "only", "flow-changed on|off");
}

auto changesViewParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto word = trim(args);
    if (word != "lines" && word != "structure") {
        return std::unexpected("changes-view lines|structure");
    }
    return rpc::Json{{"view", word}};
}

auto drawerModeParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    auto space = text.find(' ');
    auto word = text.substr(0, space);
    auto rest = space == std::string::npos ? std::string() : trim(text.substr(space + 1));
    if ((word != "current" && word != "diff") || (!rest.empty() && (word != "diff" || (rest != "changes" && rest != "whole")))) {
        return std::unexpected("drawer-mode current|diff [whole|changes]");
    }
    rpc::Json out{{"mode", word}};
    if (!rest.empty()) {
        out["changes_only"] = rest == "changes";
    }
    return out;
}

// "next", "prev" or "<n>", from 1.
auto hunkParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto word = trim(args);
    if (word == "next") {
        return rpc::Json{{"step", 1}};
    }
    if (word == "prev") {
        return rpc::Json{{"step", -1}};
    }
    uint32_t value = 0;
    auto [ptr, ec] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (word.empty() || ec != std::errc() || ptr != word.data() + word.size() || value == 0) {
        return std::unexpected("hunk next|prev|<n>");
    }
    return rpc::Json{{"index", value}};
}

} // namespace

auto resolveNode(const CodeGraph& graph, std::string_view name) -> std::optional<NodeId> {
    if (name.starts_with("#")) {
        uint32_t id = 0;
        auto digits = name.substr(1);
        auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), id);
        if (ec == std::errc() && ptr == digits.data() + digits.size() && id < graph.nodeCount()) {
            return id;
        }
        return std::nullopt;
    }
    auto matches = graph.find(name);
    if (matches.empty()) {
        return std::nullopt;
    }
    std::ranges::stable_sort(matches, [&](NodeId a, NodeId b) {
        return kindRank(graph.node(a).kind) < kindRank(graph.node(b).kind);
    });
    return matches.front();
}

auto registerCodeCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, CodeProject& project, CanvasState& canvas)
    -> void {
    auto context = std::make_shared<Context>(Context{.project = &project, .canvas = &canvas});

    // Records, by name, so the `record` console command reads them the way introspect.get does.
    using Producer = std::function<Json()>;
    auto producers = std::make_shared<std::map<std::string, Producer>>();
    (*producers)["code.index"] = [context] {
        return indexJson(context->project, context->project->model().get());
    };
    (*producers)["code.canvas"] = [context] {
        return canvasJson(context->project->model().get(), *context->canvas);
    };
    (*producers)["code.treemap"] = [context] {
        return treemapJson(*context->project, *context->canvas);
    };
    (*producers)["code.overlay"] = [context] {
        return overlayStateJson(*context->project, *context->canvas);
    };
    (*producers)["code.selection"] = [context] {
        return selectionJson(context->project->model().get(), *context->canvas, context->project->changes().get());
    };
    (*producers)["code.flow"] = [context] {
        return flowStateJson(context->project->model().get(), *context->canvas, context->project->changes().get());
    };
    (*producers)["code.changes"] = [context] {
        return changesStateJson(*context->project, *context->canvas);
    };
    (*producers)["code.threads"] = [context] {
        return threadsStateJson(context->project->model().get(), *context->canvas);
    };
    records.add("code.flow", "The flow pane and Follow: every column, the focused one's function, its groups and which are open, the selected step, where it lands and the threads it hands work to (inferred)", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.flow")());
    });
    records.add("code.threads", "The threads overlay: on or off, the program it shows, its threads and the count of hand-offs (inferred)", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.threads")());
    });
    records.add("code.changes", "Changes against a base: shown or not, the base asked for, its revision and worktree, how its model was built and indexed, files and lines, nodes, edges, flows, threads and hand-offs added, changed and removed, new reaches", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.changes")());
    });
    records.add("code.index", "The code index: variant, libclang, counts of targets, files, symbols and edges, units with errors, timings", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.index")());
    });
    records.add("code.treemap", "The treemap pane: centre, zoom, detail, what is drawn, the node, path and line at the middle of the view, the layout's counts, draw time", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.treemap")());
    });
    records.add("code.overlay", "The treemap's overlay: what it measures, its histogram, the first ten of its ranking, the range it is kept to and how many are in it", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.overlay")());
    });
    records.add("code.canvas", "The canvas: centre, zoom, level of detail, what is visible, draw and frame time, the code drawer", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.canvas")());
    });
    records.add("code.selection", "The selected node with its children and its edge counts by kind", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.selection")());
    });

    registry.add(
        {
            .name = "code.find",
            .summary = "Find nodes whose full name contains the text",
            .params = {requiredField("query", RpcType::String, "text to find, case ignored"),
                       optionalField("limit", RpcType::Int, "most results, default 50")},
            .result = "{query, results: [{id, kind, name, full_name}]}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto query = params.value("query", "");
            Json results = Json::array();
            for (auto id : model->graph.search(query, (size_t) params.value("limit", 50))) {
                results.push_back(briefJson(model->graph, id));
            }
            LOG_EVENT("Code", "CodeFound", query).text(std::format("find '{}': {} results", query, results.size())).field("results", (uint64_t) results.size());
            responder.respond(Json{{"query", query}, {"results", results}});
        });
    registry.add(
        {
            .name = "code.node",
            .summary = "One node: kind, place, lines, children and edge counts",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id")},
            .result = "the node",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (id) {
                responder.respond(nodeJson(*model, *id));
            }
        });
    registry.add(
        {
            .name = "code.edges",
            .summary = "A node's edges of one kind, out or in, with the files they come from; with members, a class's members' edges rolled up",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id"),
                       enumField("kind", "edge kind", {"contains", "links", "includes", "references", "inherits"}),
                       enumField("direction", "out or in", {"out", "in"}),
                       optionalField("members", RpcType::Bool, "roll a symbol's members' edges up into it, each with the members it comes through")},
            .result = "{node, kind, direction, count, edges, files, files_by_owner}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            EdgeKind kind = EdgeKind::References;
            parseEdgeKind(params.value("kind", ""), kind);
            auto direction = params.value("direction", "") == "in" ? Direction::In : Direction::Out;
            responder.respond(edgesJson(model->graph, *id, kind, direction, params.value("members", false)));
        });
    registry.add(
        {
            .name = "code.source",
            .summary = "A symbol's definition or a file's first path, as lines of text",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id")},
            .result = "{node, path, begin_line, lines}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (id) {
                responder.respond(sourceJson(*model, *id));
            }
        });
    registry.add(
        {
            .name = "code.layout",
            .summary = "Every box, chip and link edge on the canvas, in world units",
            .params = {},
            .result = "{world, rows, boxes, chips, edges}",
        },
        [context](const rpc::Json& /*params*/, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model != nullptr) {
                responder.respond(layoutJson(*model));
            }
        });
    registry.add(
        {
            .name = "code.select",
            .summary = "Select a node; its edges draw across the canvas",
            .params = {optionalField("name", RpcType::String, "full name, short name or #id; empty or left out clears")},
            .result = "the selected node",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            if (params.value("name", "").empty()) {
                context->canvas->selected = rootNode;
                responder.respond(Json{{"selected", nullptr}});
                return;
            }
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            context->canvas->selected = *id;
            LOG_EVENT("Code", "CodeSelected", model->graph.node(*id).fullName).text(std::format("selected {}", model->graph.node(*id).fullName));
            responder.respond(briefJson(model->graph, *id));
        });
    registry.add(
        {
            .name = "code.canvas.set",
            .summary = "Move the canvas: centre and zoom, each optional",
            .params = {optionalField("x", RpcType::Float, "world x at the centre"),
                       optionalField("y", RpcType::Float, "world y at the centre"),
                       optionalField("zoom", RpcType::Float, "pixels per world unit; below 0.5 targets, below 0.8 files, above symbols")},
            .result = "the canvas record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& canvas = *context->canvas;
            canvas.fitRequested = false;
            canvas.frameRequested = false;
            canvas.camera.centreX = params.value("x", canvas.camera.centreX);
            canvas.camera.centreY = params.value("y", canvas.camera.centreY);
            canvas.camera.zoom = std::clamp(params.value("zoom", canvas.camera.zoom), 0.01f, 8.0f);
            responder.respond(canvasJson(context->project->model().get(), canvas));
        });
    registry.add(
        {
            .name = "code.canvas.pan",
            .summary = "Move the view by screen pixels, as a drag with the right button would, once a fit, frame or flight pending has ended",
            .params = {optionalField("dx", RpcType::Float, "pixels right; negative moves left"),
                       optionalField("dy", RpcType::Float, "pixels down; negative moves up")},
            .result = "the canvas record, the move in pan_pending until the canvas takes it",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& canvas = *context->canvas;
            canvas.camera.panX += params.value("dx", 0.0f);
            canvas.camera.panY += params.value("dy", 0.0f);
            responder.respond(canvasJson(context->project->model().get(), canvas));
        });
    registry.add(
        {
            .name = "code.canvas.frame",
            .summary = "Frame a node on the canvas, or everything without a name",
            .params = {optionalField("name", RpcType::String, "full name, short name or #id")},
            .result = "the node framed, or {fit: true}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            if (params.value("name", "").empty()) {
                context->canvas->fitRequested = true;
                responder.respond(Json{{"fit", true}});
                return;
            }
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            context->canvas->frameRequested = true;
            context->canvas->frameNode = *id;
            responder.respond(briefJson(model->graph, *id));
        });
    registry.add(
        {
            .name = "code.treemap.set",
            .summary = "Move the treemap's view: centre and zoom, each optional; opens the pane",
            .params = {optionalField("x", RpcType::Float, "world x at the centre"),
                       optionalField("y", RpcType::Float, "world y at the centre"),
                       optionalField("zoom", RpcType::Float, "pixels per world unit; at 1 text is about the code pane's size")},
            .result = "the code.treemap record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& state = context->canvas->treemap;
            state.open = true;
            state.raiseRequested = true;
            state.fitRequested = false;
            state.showRequested = false;
            state.followed = context->canvas->selected;
            state.camera.flyFrames = 0;
            state.camera.centreX = params.value("x", state.camera.centreX);
            state.camera.centreY = params.value("y", state.camera.centreY);
            state.camera.zoom = std::clamp(params.value("zoom", state.camera.zoom), state.camera.minZoom, state.camera.maxZoom);
            responder.respond(treemapJson(*context->project, *context->canvas));
        });
    registry.add(
        {
            .name = "code.treemap.frame",
            .summary = "Show a node on the treemap: a target or file framed, a symbol or a line flown to as text; everything without a name. Opens the pane",
            .params = {optionalField("name", RpcType::String, "full name, short name or #id; with line, a file's path"),
                       optionalField("line", RpcType::Int, "a line of the path, from 1")},
            .result = "the node, or {path, line}, or {fit: true}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& state = context->canvas->treemap;
            auto name = params.value("name", "");
            if (name.empty()) {
                state.show(rootNode);
                state.followed = context->canvas->selected;
                responder.respond(Json{{"fit", true}});
                return;
            }
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            const auto& layout = treemapOf(*model, state.vendored);
            if (params.contains("line")) {
                auto line = params["line"].get<int64_t>();
                auto rows = line > 0 ? rowOfLine(layout, name, (uint32_t) line) : std::nullopt;
                if (!rows) {
                    responder.fail(rpc::appError, std::format("no line {} of '{}' on the treemap", line, name));
                    return;
                }
                state.show(layout.tiles[rows->tile].file);
                state.showPath = name;
                state.showLine = (uint32_t) line;
                state.followed = context->canvas->selected;
                responder.respond(Json{{"path", name}, {"line", line}});
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            if (!layout.groupOf.contains(*id) && !layout.tileOf.contains(*id) && !rowsOf(model->graph, layout, *id)) {
                responder.fail(rpc::appError, std::format("'{}' is not on the treemap{}", name, model->graph.node(*id).vendored && !state.vendored ? ": it is vendored (code.treemap.vendored shows it)" : ""));
                return;
            }
            state.show(*id);
            state.followed = context->canvas->selected;
            responder.respond(briefJson(model->graph, *id));
        });
    registry.add(
        {
            .name = "code.treemap.at",
            .summary = "What is at a world point of the treemap",
            .params = {requiredField("x", RpcType::Float, "world x"), requiredField("y", RpcType::Float, "world y")},
            .result = "{node, file, path, line, change, overlay}; line 0 is the path's heading; change is there against a base, overlay with one shown",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            if (const auto* model = requireModel(*context, responder)) {
                auto& state = context->canvas->treemap;
                const auto* overlay = overlayOf(*model, state, context->canvas->selected);
                responder.respond(treemapPointJson(*model, treemapOf(*model, state.vendored), params["x"].get<float>(), params["y"].get<float>(), context->project->changes().get(), overlay));
            }
        });
    registry.add(
        {
            .name = "code.treemap.overlay",
            .summary = "Colour the treemap by a measure of the code, kept to a range of its values or not; opens the pane",
            .params = {requiredField("name", RpcType::String, "none, length, branching, types, usage, churn or relations (of the selection)"),
                       optionalField("from", RpcType::Int, "dim the values below"),
                       optionalField("to", RpcType::Int, "dim the values above")},
            .result = "the code.overlay record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto name = params["name"].get<std::string>();
            auto overlay = TreemapOverlay::None;
            if (!parseOverlay(name, overlay)) {
                responder.fail(rpc::appError, std::format("no overlay '{}': {}", name, overlayNames()));
                return;
            }
            auto bound = [&params](const char* key) -> std::optional<uint32_t> {
                if (!params.contains(key)) {
                    return std::nullopt;
                }
                return (uint32_t) std::clamp<int64_t>(params[key].get<int64_t>(), 0, UINT32_MAX);
            };
            auto from = bound("from");
            auto to = bound("to");
            if (from && to && *from > *to) {
                responder.fail(rpc::appError, std::format("the range {} to {} is empty", *from, *to));
                return;
            }
            auto& state = context->canvas->treemap;
            state.open = true;
            state.raiseRequested = true;
            state.setOverlay(overlay);
            state.overlayFrom = from;
            state.overlayTo = to;
            responder.respond(overlayStateJson(*context->project, *context->canvas));
        });
    registry.add(
        {
            .name = "code.treemap.vendored",
            .summary = "Show the vendored targets on the treemap or not",
            .params = {requiredField("show", RpcType::Bool, "with the targets under external/")},
            .result = "the code.treemap record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = context->project->model().get();
            showTreemapVendored(model, context->canvas->treemap, params["show"].get<bool>());
            responder.respond(treemapJson(*context->project, *context->canvas));
        });
    registry.add(
        {
            .name = "code.treemap.layout",
            .summary = "The treemap's groups and tiles: rectangles in world units, text columns and scale, and each path's rows",
            .result = "{world, rows, text_scale, groups: [{node, rect, tiles}]}",
        },
        [context](const rpc::Json&, RpcResponder responder) {
            if (const auto* model = requireModel(*context, responder)) {
                responder.respond(treemapLayoutJson(*model, context->canvas->treemap.vendored));
            }
        });
    registry.add(
        {
            .name = "code.drawer.open",
            .summary = "Open the code drawer on a symbol or a file, and select it; file picks one of its files (a path or a file name)",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id"),
                       optionalField("file", RpcType::String, "one of the node's code files: a path, or a file name such as geometrypass.cpp")},
            .result = "the node",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            auto file = codeFileNamed(model->graph, *id, params.value("file", ""));
            if (!file) {
                responder.fail(rpc::appError, std::format("{} has no code file {}", model->graph.node(*id).fullName, params.value("file", "")));
                return;
            }
            context->canvas->showCode(*id, *file);
            context->canvas->selected = *id;
            responder.respond(briefJson(model->graph, *id));
        });
    registry.add(
        {
            .name = "code.drawer.file",
            .summary = "Show another of the drawer's node's files (a path or a file name): a class's header or source",
            .params = {requiredField("file", RpcType::String, "a path, or a file name such as geometrypass.cpp")},
            .result = "the code.canvas record",
        },
        [context, producers](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto& canvas = *context->canvas;
            auto file = canvas.drawerOpen ? codeFileNamed(model->graph, canvas.drawerNode, params.value("file", "")) : std::nullopt;
            if (!file || file->empty()) {
                responder.fail(rpc::appError, std::format("the drawer has no file {}", params.value("file", "")));
                return;
            }
            canvas.drawerFile = *file;
            responder.respond(producers->at("code.canvas")());
        });
    registry.add(
        {
            .name = "code.drawer.close",
            .summary = "Close the code drawer",
            .params = {},
            .result = "{}",
        },
        [context](const rpc::Json& /*params*/, RpcResponder responder) {
            context->canvas->drawerOpen = false;
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "code.drawer.select",
            .summary = "Select lines in the code drawer, from 1, in the rows it shows (the file's lines, or the diff's rows in Diff mode); no first clears the selection",
            .params = {optionalField("first", RpcType::Int, "the first line"), optionalField("last", RpcType::Int, "the last line; no last: the first alone")},
            .result = "{first, last}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& canvas = *context->canvas;
            if (!canvas.drawerOpen) {
                responder.fail(rpc::appError, "the drawer is not open: code.drawer.open first");
                return;
            }
            auto first = params.value("first", 0u);
            auto last = params.value("last", first);
            if (first != 0 && last < first) {
                responder.fail(rpc::appError, "last comes before first");
                return;
            }
            canvas.drawerSelection.first = first;
            canvas.drawerSelection.last = first != 0 ? last : 0;
            responder.respond(Json{{"first", canvas.drawerSelection.first}, {"last", canvas.drawerSelection.last}});
        });
    registry.add(
        {
            .name = "code.drawer.copy",
            .summary = "The drawer's selected lines as Ctrl+C copies them: the location, then the lines in a fenced block (a diff block in Diff mode); made at the frame after a selection",
            .params = {},
            .result = "{location, text}",
        },
        [context](const rpc::Json& /*params*/, RpcResponder responder) {
            const auto& excerpt = context->canvas->drawerExcerpt;
            if (excerpt.empty()) {
                responder.fail(rpc::appError, "no lines are selected in the drawer: code.drawer.select first");
                return;
            }
            LOG_EVENT("Code", "CodeCopied", excerpt.substr(0, excerpt.find('\n'))).text(std::format("copied {}", excerpt.substr(0, excerpt.find('\n'))));
            responder.respond(Json{{"location", excerpt.substr(0, excerpt.find('\n'))}, {"text", excerpt}});
        });
    registry.add(
        {
            .name = "code.links.covered",
            .summary = "Draw every link, or only those no other path covers",
            .params = {requiredField("show", RpcType::Bool, "true draws every link")},
            .result = "{show}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            context->canvas->showCoveredLinks = params.value("show", false);
            responder.respond(Json{{"show", context->canvas->showCoveredLinks}});
        });
    registry.add(
        {
            .name = "code.reindex",
            .summary = "Index the code again: the build's targets, then every unit whose inputs changed since the index cache stored it",
            .params = {optionalField("fresh", RpcType::Bool, "parse every unit, past the cache, and store them again")},
            .result = "{started}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            bool started = !context->project->indexing();
            context->project->reindex(params.value("fresh", false));
            responder.respond(Json{{"started", started}});
        });
    registry.add(
        {
            .name = "code.flow",
            .summary = "A function's flow: its steps in order with what each call lands on and its number, its groups, and the threads that run it",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id of a function")},
            .result = "{function, path, groups, main_loop, calls, steps, members, threads}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            if (model->flow.flowOf(*id) == nullptr) {
                responder.fail(rpc::appError, std::format("{} has no flow: not a function defined in the project, or it calls nothing", model->graph.node(*id).fullName));
                return;
            }
            responder.respond(flowJson(*model, *id));
        });
    registry.add(
        {
            .name = "code.flow.open",
            .summary = "Open a function's flow in the flow pane, its only column, follow its calls and fly to it",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id of a function")},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            if (model->flow.flowOf(*id) == nullptr) {
                responder.fail(rpc::appError, std::format("{} has no flow", model->graph.node(*id).fullName));
                return;
            }
            openFlow(*model, *context->canvas, *id);
            responder.respond(flowStateJson(model, *context->canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.flow.close",
            .summary = "Close the flow pane",
            .params = {},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& /*params*/, RpcResponder responder) {
            closeFlow(*context->canvas);
            responder.respond(flowStateJson(context->project->model().get(), *context->canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.flow.step",
            .summary = "Select a call of the focused column, by its number or its step index, opening the groups it is in; with in, open its callee "
                       "in a column to the right",
            .params = {optionalField("number", RpcType::Int, "the call's number, from 1 through the function"),
                       optionalField("index", RpcType::Int, "the call's index in the function's steps (#index in the command line's terms)"),
                       optionalField("in", RpcType::Bool, "step into the selected step's callee after selecting")},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto& canvas = *context->canvas;
            if (canvas.flowColumns.empty()) {
                responder.fail(rpc::appError, "no flow is open: code.flow.open first");
                return;
            }
            if (params.contains("number") && !selectFlowStep(*model, canvas, params.value("number", 0u))) {
                responder.fail(rpc::appError, std::format("the flow has no call {}", params.value("number", 0u)));
                return;
            }
            if (params.contains("index") && !selectFlowStepIndex(*model, canvas, params.value("index", -1))) {
                responder.fail(rpc::appError, std::format("step #{} is not a numbered call", params.value("index", -1)));
                return;
            }
            if (params.value("in", false) && !stepIn(*model, canvas)) {
                responder.fail(rpc::appError, "the selected step calls no project function");
                return;
            }
            responder.respond(flowStateJson(model, canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.flow.back",
            .summary = "Close the flow pane's last column and focus the one left of it",
            .params = {},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& /*params*/, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            if (!stepBack(*model, *context->canvas)) {
                responder.fail(rpc::appError, "nothing to step back to");
                return;
            }
            responder.respond(flowStateJson(model, *context->canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.edge.open",
            .summary = "Open an edge the canvas drew, as a click on it does: a reference or a Follow call opens its flow at its call, a link, include "
                       "or base selects its far end and flies there",
            .params = {requiredField("index", RpcType::Int, "the edge's index in the code.canvas record's edges")},
            .result = "the code.canvas record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto& canvas = *context->canvas;
            auto index = params.value("index", 0u);
            if (index >= canvas.drawnEdges.size()) {
                responder.fail(rpc::appError, std::format("the canvas drew {} edges, none at {}", canvas.drawnEdges.size(), index));
                return;
            }
            openEdge(*model, canvas, canvas.drawnEdges[index]);
            responder.respond(canvasJson(model, canvas));
        });
    registry.add(
        {
            .name = "code.edge.hover",
            .summary = "Hold an edge the canvas drew highlighted, its far end and what a click does shown, as a hover does; no index lets go",
            .params = {optionalField("index", RpcType::Int, "the edge's index in the code.canvas record's edges")},
            .result = "the code.canvas record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& canvas = *context->canvas;
            canvas.heldEdge = params.contains("index") ? params.value("index", 0) : -1;
            responder.respond(canvasJson(context->project->model().get(), canvas));
        });
    registry.add(
        {
            .name = "code.flow.focus",
            .summary = "Focus a column of the flow pane, counting from 1 at the left; the keys and code.flow.step act on it",
            .params = {requiredField("column", RpcType::Int, "the column, from 1")},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto column = params.value("column", 0u);
            if (column == 0 || !focusFlowColumn(*model, *context->canvas, column - 1)) {
                responder.fail(rpc::appError, std::format("the flow pane has no column {}", column));
                return;
            }
            responder.respond(flowStateJson(model, *context->canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.flow.group",
            .summary = "Open or close a group of the focused column, by its row (the code.flow record's groups); no open toggles it",
            .params = {requiredField("row", RpcType::Int, "the group's row"), optionalField("open", RpcType::Bool, "open it, or close it")},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto& canvas = *context->canvas;
            const auto* column = canvas.focusedFlow();
            if (column == nullptr) {
                responder.fail(rpc::appError, "no flow is open: code.flow.open first");
                return;
            }
            auto row = params.value("row", 0u);
            bool open = params.contains("open") ? params.value("open", true) : std::ranges::binary_search(column->closed, row);
            if (!setFlowGroup(*model, canvas, row, open)) {
                responder.fail(rpc::appError, std::format("row {} is not a group", row));
                return;
            }
            responder.respond(flowStateJson(model, canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.follow",
            .summary = "Draw a function's calls as edges to where they land, without the flow pane; no name stops following",
            .params = {optionalField("name", RpcType::String, "full name, short name or #id of a function")},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto& canvas = *context->canvas;
            if (params.value("name", "").empty()) {
                canvas.follow = rootNode;
                responder.respond(flowStateJson(model, canvas, context->project->changes().get()));
                return;
            }
            auto id = requireNode(*model, params, responder);
            if (!id) {
                return;
            }
            if (model->flow.flowOf(*id) == nullptr) {
                responder.fail(rpc::appError, std::format("{} has no flow", model->graph.node(*id).fullName));
                return;
            }
            canvas.follow = *id;
            canvas.selected = *id;
            LOG_EVENT("Code", "CodeFollowed", model->graph.node(*id).fullName).text(std::format("following {}", model->graph.node(*id).fullName));
            responder.respond(flowStateJson(model, canvas, context->project->changes().get()));
        });
    registry.add(
        {
            .name = "code.threads",
            .summary = "A program's threads (name, entry, where started, functions reached) and the hand-offs between them, inferred",
            .params = {requiredField("program", RpcType::String, "a program target, or a function in one")},
            .result = "{program, main, threads, hand_offs}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            const auto* program = findProgram(*model, params.value("program", ""));
            if (program == nullptr) {
                responder.fail(rpc::appError, std::format("no program with threads named '{}'", params.value("program", "")));
                return;
            }
            responder.respond(threadsJson(*model, *program));
        });
    registry.add(
        {
            .name = "code.threads.show",
            .summary = "Turn the threads overlay on or off, and choose the program it shows",
            .params = {requiredField("show", RpcType::Bool, "true shows the overlay"),
                       optionalField("program", RpcType::String, "a program target; kept when left out")},
            .result = "the code.threads record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            const auto* model = requireModel(*context, responder);
            if (model == nullptr) {
                return;
            }
            auto& canvas = *context->canvas;
            if (params.contains("program")) {
                const auto* program = findProgram(*model, params.value("program", ""));
                if (program == nullptr) {
                    responder.fail(rpc::appError, std::format("no program with threads named '{}'", params.value("program", "")));
                    return;
                }
                canvas.threadsProgram = program->program;
            }
            canvas.showThreads = params.value("show", false);
            responder.respond(threadsStateJson(model, canvas));
        });
    registry.add(
        {
            .name = "code.diff",
            .summary = "Compare the working tree with a base: a revision, head (HEAD), last (HEAD~1) or branch (the merge base with main); off drops "
                       "it. The base is checked out in a worktree under .ngen-code/base and indexed there, on a thread of its own; the "
                       "code.changes record says when the changes are made",
            .params = {requiredField("base", RpcType::String, "a revision, head, last, branch, or off")},
            .result = "the code.changes record",
        },
        [context, producers](const rpc::Json& params, RpcResponder responder) {
            auto base = params.value("base", "");
            if (base.empty() || base == "off") {
                context->project->clearBase();
            } else {
                context->project->setBase(base);
                context->canvas->changesOpen = true;
                context->canvas->showChanges = true;
            }
            responder.respond(producers->at("code.changes")());
        });
    registry.add(
        {
            .name = "code.diff.clear",
            .summary = "Drop the base and its changes",
            .params = {},
            .result = "the code.changes record",
        },
        [context, producers](const rpc::Json& /*params*/, RpcResponder responder) {
            context->project->clearBase();
            responder.respond(producers->at("code.changes")());
        });
    registry.add(
        {
            .name = "code.changes.show",
            .summary = "Show or hide the change marks on the canvas, the flow pane and the inspector, keeping the base",
            .params = {requiredField("show", RpcType::Bool, "true shows the marks")},
            .result = "{show}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            context->canvas->showChanges = params.value("show", true);
            responder.respond(Json{{"show", context->canvas->showChanges}});
        });
    registry.add(
        {
            .name = "code.changes.view",
            .summary = "The Changes pane's view: lines (by target, file and symbol, with line counts) or structure (what the change did to the graph)",
            .params = {enumField("view", "the view", {"lines", "structure"})},
            .result = "{view}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto view = params.value("view", "");
            if (view != "lines" && view != "structure") {
                responder.fail(rpc::appError, std::format("no view {}: lines or structure", view));
                return;
            }
            context->canvas->changesView = view == "lines" ? ChangesView::Lines : ChangesView::Structure;
            context->canvas->changesOpen = true;
            responder.respond(Json{{"view", view}});
        });
    registry.add(
        {
            .name = "code.change",
            .summary = "One node's change against the base: its status, lines, the hunks that touch it, its members, edges and calls added and removed, "
                       "and what uses it; a node only the base has is found by name too",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id (of the working tree's graph)")},
            .result = "{node, change, lines_added, lines_removed, paths, members, removed_members, edges, calls, used_by}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto changes = context->project->changes();
            if (changes == nullptr) {
                responder.fail(rpc::appError, "no changes: code.diff first, and wait for the code.changes record's changes");
                return;
            }
            auto name = params.value("name", "");
            auto head = resolveNode(changes->head->graph, name);
            std::optional<NodeId> base;
            if (!head) {
                base = resolveNode(changes->base->graph, name);
            }
            if (!head && !base) {
                responder.fail(rpc::appError, std::format("no node named '{}' in the working tree or the base", name));
                return;
            }
            responder.respond(nodeChangeJson(*changes, head.value_or(rootNode), base.value_or(rootNode)));
        });
    registry.add(
        {
            .name = "code.drawer.mode",
            .summary = "The code drawer's mode: current (the file as it is) or diff (the file against the base, its changes in place, at the drawer's node's first change)",
            .params = {enumField("mode", "the mode", {"current", "diff"}),
                       optionalField("changes_only", RpcType::Bool, "in diff mode, only the changes with three lines around them (git's hunks)")},
            .result = "the code.canvas record",
        },
        [context, producers](const rpc::Json& params, RpcResponder responder) {
            auto mode = params.value("mode", "");
            if (mode != "current" && mode != "diff") {
                responder.fail(rpc::appError, std::format("no mode {}: current or diff", mode));
                return;
            }
            context->canvas->drawerMode = mode == "diff" ? DrawerMode::Diff : DrawerMode::Current;
            if (params.contains("changes_only")) {
                context->canvas->drawerChangesOnly = params.value("changes_only", false);
            }
            responder.respond(producers->at("code.canvas")());
        });
    registry.add(
        {
            .name = "code.drawer.hunk",
            .summary = "Step through the drawer's file's hunks in Diff mode, or go to one (n and p in the drawer); taken at the next frame",
            .params = {optionalField("step", RpcType::Int, "1 for the next hunk, -1 for the one before"),
                       optionalField("index", RpcType::Int, "the hunk, from 1")},
            .result = "{step, index}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            auto& canvas = *context->canvas;
            if (canvas.drawerMode != DrawerMode::Diff || !canvas.drawerOpen) {
                responder.fail(rpc::appError, "the drawer is not open in Diff mode: code.drawer.mode diff first");
                return;
            }
            if (params.contains("index")) {
                auto index = params.value("index", 0);
                if (index <= 0) {
                    responder.fail(rpc::appError, "hunks count from 1");
                    return;
                }
                canvas.drawerHunkGoTo = index - 1;
            } else {
                canvas.drawerHunkStep = params.value("step", 1) < 0 ? -1 : 1;
            }
            responder.respond(Json{{"step", canvas.drawerHunkStep}, {"index", canvas.drawerHunkGoTo >= 0 ? Json(canvas.drawerHunkGoTo + 1) : Json(nullptr)}});
        });
    registry.add(
        {
            .name = "code.flow.changed",
            .summary = "The flow pane's Changed only: show only the calls and groups the change touched, and the calls it removed",
            .params = {requiredField("only", RpcType::Bool, "true shows only what changed")},
            .result = "the code.flow record",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            context->canvas->flowChangedOnly = params.value("only", false);
            responder.respond(flowStateJson(context->project->model().get(), *context->canvas, context->project->changes().get()));
        });

    console.add("find", "code.find", queryParser);
    console.add("select", "code.select", optionalNameParser);
    console.add("frame", "code.canvas.frame", optionalNameParser);
    console.add("zoom", "code.canvas.set", zoomParser);
    console.add("look", "code.canvas.set", viewParser);
    console.add("pan", "code.canvas.pan", panParser);
    console.add("treemap-look", "code.treemap.set", viewParser);
    console.add("treemap-frame", "code.treemap.frame", treemapShowParser);
    console.add("treemap-overlay", "code.treemap.overlay", treemapOverlayParser);
    console.add("treemap-vendored", "code.treemap.vendored", treemapVendoredParser);
    console.add("drawer", "code.drawer.open", nameParser);
    console.add("drawer-close", "code.drawer.close", ConsoleCommands::none);
    console.add("drawer-file", "code.drawer.file", fileParser);
    console.add("drawer-select", "code.drawer.select", selectLinesParser);
    console.add("drawer-copy", "code.drawer.copy", ConsoleCommands::none);
    console.add("reindex", "code.reindex", reindexParser);
    console.add("flow", "code.flow.open", nameParser);
    console.add("flow-close", "code.flow.close", ConsoleCommands::none);
    console.add("step", "code.flow.step", stepParser);
    console.add("back", "code.flow.back", ConsoleCommands::none);
    console.add("column", "code.flow.focus", columnParser);
    console.add("edge-open", "code.edge.open", edgeOpenParser);
    console.add("edge-hover", "code.edge.hover", edgeHoverParser);
    console.add("group", "code.flow.group", groupParser);
    console.add("follow", "code.follow", optionalNameParser);
    console.add("threads", "code.threads.show", threadsParser);
    console.add("diff", "code.diff", diffParser);
    console.add("changes", "code.changes.show", changesParser);
    console.add("changes-view", "code.changes.view", changesViewParser);
    console.add("drawer-mode", "code.drawer.mode", drawerModeParser);
    console.add("hunk", "code.drawer.hunk", hunkParser);
    console.add("flow-changed", "code.flow.changed", flowChangedParser);
}

auto runCodeQuery(const CodeModel& model, const std::vector<std::string>& args, bool json) -> int {
    const auto& graph = model.graph;
    auto print = [](const Json& value) {
        std::println("{}", value.dump(2));
    };
    if (args.empty()) {
        std::println(stderr, "ngen-code: needs a query: index, find, node, edges, source, layout, treemap or overlay");
        return 2;
    }
    const auto& verb = args[0];
    if (verb == "index") {
        auto value = indexJson(nullptr, &model);
        if (json) {
            print(value);
            return 0;
        }
        const auto& stats = model.stats;
        std::println("{} ({})", stats.variant, stats.libclang);
        std::println("flow: {} functions, {} calls, {} thread starts; {} programs with threads, {} hand-offs ({:.0f} ms)", stats.flows, stats.calls, stats.threadStarts, stats.programs, stats.handOffs, stats.flowMs);
        std::println("targets {} ({} vendored), header groups {}, files {}, symbols {}", stats.targets, stats.vendoredTargets, stats.headerGroups, stats.files, stats.symbols);
        std::println("edges: links {}, includes {}, references {}, inherits {}", stats.links, stats.includes, stats.references, stats.inherits);
        std::println("units {}, with errors {}; {} from the cache, {} parsed ({} stale entries); units {:.0f} ms wall, {:.0f} ms of work; import {:.0f} ms; merge {:.0f} ms; layout {:.0f} ms, {} rows",
                     stats.units,
                     stats.unitsWithErrors,
                     stats.unitsFromCache,
                     stats.unitsParsed,
                     stats.cacheStale,
                     stats.parseMs,
                     stats.parseCpuMs,
                     stats.importMs,
                     stats.mergeMs,
                     stats.layoutMs,
                     stats.rows);
        if (!stats.cacheFolder.empty()) {
            std::println("cache {}: {:.1f} MB read, {:.1f} MB written", stats.cacheFolder, (double) stats.cacheBytesRead / 1e6, (double) stats.cacheBytesWritten / 1e6);
        }
        for (size_t i = 0; i < stats.failures.size() && i < 10; i++) {
            const auto& failure = stats.failures[i];
            std::println("  {}: {} errors: {}", failure.source, failure.errors, failure.firstError);
        }
        if (stats.failures.size() > 10) {
            std::println("  … and {} more units with errors", stats.failures.size() - 10);
        }
        return 0;
    }
    if (verb == "layout") {
        std::println("{}", layoutJson(model).dump(1));
        return 0;
    }
    if (verb == "treemap") {
        bool vendored = args.size() > 1 && args[1] == "vendored";
        if (json) {
            std::println("{}", treemapLayoutJson(model, vendored).dump(1));
            return 0;
        }
        const auto& layout = treemapOf(model, vendored);
        std::println("{} groups, {} tiles, {} rows; text scale {:.2f} (median)", layout.groups.size(), layout.tiles.size(), layout.rows, layout.medianTextScale);
        std::vector<const TreemapGroup*> groups;
        for (const auto& group : layout.groups) {
            groups.push_back(&group);
        }
        std::ranges::stable_sort(groups, [](const TreemapGroup* a, const TreemapGroup* b) {
            return a->lines > b->lines;
        });
        for (const auto* group : groups) {
            std::println("{:>8} lines  {:>4} files  {}", group->lines, group->tiles.size(), graph.node(group->node).fullName);
        }
        return 0;
    }
    if (args.size() < 2) {
        std::println(stderr, "ngen-code {}: needs a name{}", verb, verb == "overlay" ? ": " + overlayNames() : "");
        return 2;
    }
    if (verb == "overlay") {
        auto overlay = TreemapOverlay::None;
        if (!parseOverlay(args[1], overlay) || overlay == TreemapOverlay::None) {
            std::println(stderr, "ngen-code overlay: no overlay '{}': {}", args[1], overlayNames());
            return 2;
        }
        NodeId subject = rootNode;
        if (overlay == TreemapOverlay::Relations) {
            auto found = args.size() > 2 ? resolveNode(graph, args[2]) : std::nullopt;
            if (!found) {
                std::println(stderr, "ngen-code overlay relations: needs a target, a file or a symbol{}", args.size() > 2 ? std::format("; none is named '{}'", args[2]) : "");
                return 2;
            }
            subject = *found;
        }
        auto data = makeOverlay(model, overlay, subject);
        if (json) {
            std::println("{}", overlayJson(model, data, data.ranked.size()).dump(1));
            return 0;
        }
        const auto& info = overlayInfo(overlay);
        std::println("{}: {} {}, by {}", info.title, data.items.size(), info.items, info.unit);
        if (!data.note.empty()) {
            std::println("{}", data.note);
            return 0;
        }
        uint32_t most = 1;
        for (const auto& bin : data.bins) {
            most = std::max(most, bin.count);
        }
        for (const auto& bin : data.bins) {
            auto range = bin.from == bin.to ? std::format("{}", bin.from) : std::format("{}-{}", bin.from, bin.to);
            auto width = bin.count > 0 ? std::max<size_t>(1, 40 * (size_t) bin.count / most) : 0;
            std::println("{:>11} {:>6}  {}", range, bin.count, std::string(width, '#'));
        }
        for (size_t i = 0; i < data.ranked.size() && i < 20; i++) {
            std::println("{:>7}  {}  ({})", data.items.at(data.ranked[i]).value, graph.node(data.ranked[i]).fullName, overlayText(model, data, data.ranked[i]));
        }
        return 0;
    }
    if (verb == "find") {
        Json results = Json::array();
        for (auto id : graph.search(args[1], 50)) {
            results.push_back(briefJson(graph, id));
        }
        if (json) {
            print(results);
            return 0;
        }
        for (const auto& result : results) {
            std::println("{:>7}  {:<12} {}", std::format("#{}", result["id"].get<uint32_t>()), result["kind"].get<std::string>(), result["full_name"].get<std::string>());
        }
        return 0;
    }
    auto id = resolveNode(graph, args[1]);
    if (!id) {
        std::println(stderr, "ngen-code: no node named '{}'", args[1]);
        return 1;
    }
    if (verb == "node") {
        print(nodeJson(model, *id));
        return 0;
    }
    if (verb == "flow") {
        if (json) {
            print(flowJson(model, *id));
            return 0;
        }
        printFlow(model, *id);
        return 0;
    }
    if (verb == "threads") {
        const auto* program = findProgram(model, args[1]);
        if (program == nullptr) {
            std::println(stderr, "ngen-code threads: '{}' is not a program with a main", args[1]);
            return 1;
        }
        if (json) {
            print(threadsJson(model, *program));
            return 0;
        }
        printThreads(model, *program);
        return 0;
    }
    if (verb == "source") {
        auto value = sourceJson(model, *id);
        if (json) {
            print(value);
            return 0;
        }
        auto line = value.value("begin_line", 1u);
        std::println("{}:{}", value.value("path", ""), line);
        for (const auto& text : value["lines"]) {
            std::println("{:>5}  {}", line, text.get<std::string>());
            line++;
        }
        return 0;
    }
    if (verb == "edges") {
        if (args.size() < 4) {
            std::println(stderr, "ngen-code edges: needs <name> <kind> in|out");
            return 2;
        }
        EdgeKind kind = EdgeKind::References;
        if (!parseEdgeKind(args[2], kind)) {
            std::println(stderr, "ngen-code edges: unknown kind '{}' (contains, links, includes, references, inherits)", args[2]);
            return 2;
        }
        auto direction = args[3] == "in" ? Direction::In : Direction::Out;
        bool members = args.size() > 4 && args[4] == "members";
        auto value = edgesJson(graph, *id, kind, direction, members);
        if (json) {
            print(value);
            return 0;
        }
        std::println("{} {} {}: {} edges from {} files", graph.node(*id).fullName, args[2], args[3], value["count"].get<size_t>(), value["files"].size());
        for (const auto& [owner, count] : value["files_by_owner"].items()) {
            std::println("  {}: {} files", owner, count.get<uint32_t>());
        }
        for (const auto& file : value["files"]) {
            std::println("    {}", file.get<std::string>());
        }
        return 0;
    }
    std::println(stderr, "ngen-code: unknown query '{}'", verb);
    return 2;
}

auto runDiffQuery(const ChangeSet& changes, const std::vector<std::string>& args, bool json) -> int {
    if (args.size() < 3) {
        if (json) {
            std::println("{}", changesJson(changes, false).dump(2));
        } else {
            printChanges(changes);
        }
        return 0;
    }
    auto head = resolveNode(changes.head->graph, args[2]);
    std::optional<NodeId> base;
    if (!head) {
        base = resolveNode(changes.base->graph, args[2]);
    }
    if (!head && !base) {
        std::println(stderr, "ngen-code diff: no node named '{}' in the working tree or the base", args[2]);
        return 1;
    }
    auto value = nodeChangeJson(changes, head.value_or(rootNode), base.value_or(rootNode));
    if (json) {
        std::println("{}", value.dump(2));
    } else {
        printNodeChange(value);
    }
    return 0;
}
