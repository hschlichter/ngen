#include "codecommands.h"

#include "consolecommands.h"
#include "log.h"
#include "rpcregistry.h"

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
    return out;
}

auto edgesJson(const CodeGraph& graph, NodeId id, EdgeKind kind, Direction direction) -> Json {
    Json list = Json::array();
    std::set<NodeId> files;
    std::set<NodeId> owners;
    if (kind == EdgeKind::Contains) {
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
    out["ms"] = Json{{"import", stats.importMs}, {"parse", stats.parseMs}, {"parse_cpu", stats.parseCpuMs}, {"merge", stats.mergeMs}, {"layout", stats.layoutMs}};
    out["rows"] = stats.rows;
    out["links_drawn_by_default"] = stats.edgesDrawnByDefault;
    return out;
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

auto canvasJson(const CodeModel* model, const CanvasState& canvas) -> Json {
    Json out{
        {"centre", Json::array({round1(canvas.centreX), round1(canvas.centreY)})},
        {"zoom", std::round((double) canvas.zoom * 1000.0) / 1000.0},
        {"detail", detailName(detailFor(canvas.zoom))},
        {"viewport", Json::array({canvas.viewportWidth, canvas.viewportHeight})},
        {"visible", Json{{"boxes", canvas.visibleBoxes}, {"chips", canvas.visibleChips}, {"edges", canvas.visibleEdges}}},
        {"draw_ms", canvas.drawMs},
        {"frame_ms", canvas.frameMs},
        {"frame", canvas.frame},
        {"show_covered_links", canvas.showCoveredLinks},
        {"drawer_open", canvas.drawerOpen},
        {"drawer_height", canvas.drawerHeight},
    };
    if (model != nullptr && canvas.drawerOpen) {
        out["drawer"] = briefJson(model->graph, canvas.drawerNode);
    }
    return out;
}

auto selectionJson(const CodeModel* model, const CanvasState& canvas) -> Json {
    if (model == nullptr || canvas.selected == rootNode) {
        return Json{{"selected", nullptr}};
    }
    return Json{{"selected", nodeJson(*model, canvas.selected)}};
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

auto pathParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto path = trim(args);
    if (path.empty()) {
        return std::unexpected("needs a path");
    }
    return rpc::Json{{"path", path}};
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

// "<name> [file]"
auto recordParser(const std::string& args) -> std::expected<rpc::Json, std::string> {
    auto text = trim(args);
    if (text.empty()) {
        return std::unexpected("needs a record name");
    }
    auto space = text.find(' ');
    if (space == std::string::npos) {
        return rpc::Json{{"name", text}};
    }
    return rpc::Json{{"name", text.substr(0, space)}, {"file", trim(text.substr(space + 1))}};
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
    (*producers)["code.selection"] = [context] {
        return selectionJson(context->project->model().get(), *context->canvas);
    };
    records.add("code.index", "The code index: variant, libclang, counts of targets, files, symbols and edges, units with errors, timings", [producers](RpcResponder responder) {
        responder.respond(producers->at("code.index")());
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
            .summary = "A node's edges of one kind, out or in, with the files they come from",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id"),
                       enumField("kind", "edge kind", {"contains", "links", "includes", "references", "inherits"}),
                       enumField("direction", "out or in", {"out", "in"})},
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
            responder.respond(edgesJson(model->graph, *id, kind, direction));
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
            canvas.centreX = params.value("x", canvas.centreX);
            canvas.centreY = params.value("y", canvas.centreY);
            canvas.zoom = std::clamp(params.value("zoom", canvas.zoom), 0.01f, 8.0f);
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
            .name = "code.drawer.open",
            .summary = "Open the code drawer on a symbol or a file, and select it",
            .params = {requiredField("name", RpcType::String, "full name, short name or #id"),
                       optionalField("height", RpcType::Float, "the drawer's height in pixels; kept as it is when left out")},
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
            context->canvas->drawerOpen = true;
            context->canvas->drawerNode = *id;
            context->canvas->drawerHeight = params.value("height", context->canvas->drawerHeight);
            context->canvas->selected = *id;
            responder.respond(briefJson(model->graph, *id));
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
            .name = "code.screenshot",
            .summary = "Write the window as a PNG after the next frame",
            .params = {requiredField("path", RpcType::String, "the PNG to write")},
            .result = "{path}",
        },
        [context](const rpc::Json& params, RpcResponder responder) {
            context->canvas->screenshotPath = params.value("path", "");
            responder.respond(Json{{"path", context->canvas->screenshotPath}});
        });
    registry.add(
        {
            .name = "code.record",
            .summary = "Write a record as one JSON line to a file, or into the log",
            .params = {requiredField("name", RpcType::String, "code.index, code.canvas or code.selection"),
                       optionalField("file", RpcType::String, "a file to append the line to")},
            .result = "the record",
        },
        [producers](const rpc::Json& params, RpcResponder responder) {
            auto name = params.value("name", "");
            auto it = producers->find(name);
            if (it == producers->end()) {
                responder.fail(rpc::appError, std::format("no record named '{}'", name));
                return;
            }
            auto value = it->second();
            auto file = params.value("file", "");
            if (file.empty()) {
                LOG_EVENT("Code", "CodeRecord", name).text(value.dump());
            } else {
                std::ofstream out(file, std::ios::app);
                out << Json{{"record", name}, {"value", value}}.dump() << "\n";
                LOG_EVENT("Code", "CodeRecordWritten", file).text(std::format("record {} written to {}", name, file));
            }
            responder.respond(value);
        });

    console.add("find", "code.find", queryParser);
    console.add("select", "code.select", optionalNameParser);
    console.add("frame", "code.canvas.frame", optionalNameParser);
    console.add("zoom", "code.canvas.set", zoomParser);
    console.add("look", "code.canvas.set", viewParser);
    console.add("drawer", "code.drawer.open", nameParser);
    console.add("drawer-close", "code.drawer.close", ConsoleCommands::none);
    console.add("reindex", "code.reindex", reindexParser);
    console.add("screenshot", "code.screenshot", pathParser);
    console.add("record", "code.record", recordParser);
}

auto runCodeQuery(const CodeModel& model, const std::vector<std::string>& args, bool json) -> int {
    const auto& graph = model.graph;
    auto print = [](const Json& value) {
        std::println("{}", value.dump(2));
    };
    if (args.empty()) {
        std::println(stderr, "ngen-code: needs a query: index, find, node, edges, source or layout");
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
    if (args.size() < 2) {
        std::println(stderr, "ngen-code {}: needs a name", verb);
        return 2;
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
        auto value = edgesJson(graph, *id, kind, direction);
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
