#include "consolecommands.h"
#include "editorassets.h"
#include "editorcommands.h"
#include "editorconsole.h"
#include "editorsession.h"
#include "rpcregistry.h"
#include "viewcontrols.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <sstream>

using rpc::Json;

namespace {

auto attributeJson(const EditorAttribute& attribute) -> Json {
    return {
        {"name", attribute.name},
        {"type", attribute.type},
        {"value", attribute.value},
        {"layer", attribute.layer},
        {"specPath", attribute.specPath},
    };
}

auto heuristicsJson(const EditorSession& session) -> Json {
    const auto& heuristics = session.stage().heuristics();
    auto ms = session.stage().heuristicsMs();
    auto list = Json::array();
    for (const auto& heuristic : heuristics) {
        auto values = Json::array();
        for (const auto& value : heuristic.values) {
            values.push_back(attributeJson(value));
        }
        list.push_back({
            {"path", heuristic.path},
            {"root", heuristic.root},
            {"type", heuristic.type},
            {"domain", heuristic.domain},
            {"placements", heuristic.placements},
            {"layer", heuristic.layer},
            {"specPath", heuristic.specPath},
            {"values", values},
        });
    }
    return {{"heuristics", list}, {"ms", ms}};
}

auto parseTool(const std::string& args) -> std::expected<Json, std::string> {
    if (args.empty()) {
        return Json::object();
    }
    return Json{{"tool", args}};
}

auto parseAssets(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    auto ids = Json::array();
    std::string id;
    while (in >> id) {
        ids.push_back(id);
    }
    if (ids.empty()) {
        return std::unexpected("needs one or more asset ids");
    }
    return Json{{"ids", ids}};
}

} // namespace

auto registerEditorToolCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, EditorSession& session, ViewControls& controls, EditorAssets& assets, EditorConsole& logConsole) -> void {
    registry.add(
        {
            .name = "editor.tool",
            .summary = "The gizmo tool, which the 3D View's view draws on the selection (the toolbar's Select, Move, Rotate, Scale); without `tool` answers it.",
            .params = {{.name = "tool", .type = RpcType::Enum, .required = false, .description = "the tool", .enumValues = {"select", "translate", "rotate", "scale"}}},
            .result = "{tool}",
        },
        [&controls](const Json& p, RpcResponder responder) {
            if (p.contains("tool")) {
                if (auto error = controls.setTool(p["tool"].get<std::string>())) {
                    responder.fail(rpc::invalidParams, *error);
                    return;
                }
            }
            responder.respond({{"tool", controls.tool()}});
        });
    registry.add(
        {
            .name = "assets.repack",
            .summary = "Has the asset server pack assets again, though their cache is up to date (the Assets pane's Repack): a forced asset.request; the Packing tab and the packs record show it.",
            .params = {requiredField("ids", RpcType::Array, "asset ids")},
            .result = "{requested}",
        },
        [&assets](const Json& p, RpcResponder responder) {
            std::vector<std::string> ids;
            for (const auto& id : p["ids"]) {
                if (!id.is_string()) {
                    responder.fail(rpc::invalidParams, "asset ids are strings");
                    return;
                }
                ids.push_back(id.get<std::string>());
            }
            if (auto error = assets.repack(ids)) {
                responder.fail(rpc::appError, *error);
                return;
            }
            responder.respond({{"requested", ids.size()}});
        });
    registry.add(
        {
            .name = "editor.debugWindow",
            .summary = "Opens or closes one of the 3D View's debugging windows (the 3D View's Windows button), by the name view.ui.windows gives it; it draws in the view's frame.",
            .params = {requiredField("name", RpcType::String, "the window's name: renderdebug, framedebugger, world, lod, ..."), requiredField("open", RpcType::Bool, "open or close it")},
            .result = "{name, open}",
        },
        [&controls](const Json& p, RpcResponder responder) {
            if (controls.snapshot().pid == 0) {
                responder.fail(rpc::appError, "the 3D View's ngen-view isn't attached");
                return;
            }
            auto name = p["name"].get<std::string>();
            controls.openWindow(name, p["open"].get<bool>());
            responder.respond({{"name", name}, {"open", p["open"].get<bool>()}});
        });
    registry.add(
        {
            .name = "editor.console",
            .summary = "Runs a line of the editor's console, as the Console pane's command line does: the command and its answer are logged (ConsoleCommand, ConsoleAnswered) and shown in the pane. Answers once the line is sent, not with the command's answer.",
            .params = {requiredField("line", RpcType::String, "a console command and its arguments, as a --script line: `select /World/Tree`, `help`")},
            .result = "{line}",
        },
        [&registry, &console, &logConsole](const Json& p, RpcResponder responder) {
            auto line = p["line"].get<std::string>();
            logConsole.run(console, registry, line);
            responder.respond({{"line", line}});
        });
    console.add("tool", "editor.tool", parseTool);
    console.add("repack", "assets.repack", parseAssets);

    records.add("hostedview", "what the editor sets and reads of the 3D View's ngen-view: its pid, the gizmo tool and whether the view draws it, its windows open, its status line, the calls sent and failed", [&controls](RpcResponder responder) {
        responder.respond(controls.record());
    });
    records.add("assetserver", "the editor's link to the asset server: connected, its pid and port, tasks running and queued, packer runs, packed, failed and answered from the cache, repacks asked for", [&assets](RpcResponder responder) {
        responder.respond(assets.record());
    });
    records.add("console", "the Console pane's log: the lines kept and the newest's seq, the editor's events let go before it read them, the console commands run from it, and the hosted view's and the asset server's subscriptions (pid, port, lines received, why not subscribed)", [&logConsole](RpcResponder responder) {
        responder.respond(logConsole.record());
    });
    records.add("heuristics", "the scene's LOD heuristics in what is loaded, one per place it is authored: its first path, the root naming it, type, domain, placements, where it is authored, its values; and how long the last full read took (on the stage's thread after an open or a load)", [&session](RpcResponder responder) {
        responder.respond(heuristicsJson(session));
    });
}
