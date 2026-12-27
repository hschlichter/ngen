#include "consolecommands.h"
#include "editorassets.h"
#include "editorcommands.h"
#include "editorconsole.h"
#include "editorprocesses.h"
#include "editorsession.h"
#include "editorstage.h"
#include "rpcregistry.h"
#include "viewcontrols.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <format>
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

// `key=value` items: on|off for the filters, follow and details, text=, detailsHeight=<pixels> (0 the first), select=first:last (or one
// row; none clears),
// copy=lines|json.
auto parseConsoleView(const std::string& args) -> std::expected<Json, std::string> {
    auto params = Json::object();
    for (const auto& [key, value] : ConsoleCommands::items(args)) {
        if (key == "text") {
            params["text"] = value;
        } else if (key == "detailsHeight") {
            try {
                params["detailsHeight"] = std::stof(value);
            } catch (const std::exception&) {
                return std::unexpected(std::format("detailsHeight={}: a height in pixels, 0 for the first", value));
            }
        } else if (key == "copy") {
            params["copy"] = value;
        } else if (key == "select") {
            auto rows = Json::array();
            if (value != "none") {
                auto colon = value.find(':');
                try {
                    rows.push_back(std::stoll(value.substr(0, colon)));
                    rows.push_back(std::stoll(colon == std::string::npos ? value : value.substr(colon + 1)));
                } catch (const std::exception&) {
                    return std::unexpected(std::format("select={}: rows are numbers, first:last", value));
                }
            }
            params["select"] = rows;
        } else if (value == "on" || value == "off") {
            params[key] = value == "on";
        } else {
            return std::unexpected(std::format("{}={}: on or off", key, value));
        }
    }
    return params;
}

// `key=value` items: on|off for the kinds (active, failed, changed, packed, cached) and details, text=, tab=activity|cache, select=<asset id>
// (none clears), detailsHeight=<pixels> (0 the first), cacheOffset=<entry> (the Cache tab's page).
auto parseAssetsView(const std::string& args) -> std::expected<Json, std::string> {
    auto params = Json::object();
    for (const auto& [key, value] : ConsoleCommands::items(args)) {
        if (key == "text" || key == "tab") {
            params[key] = value;
        } else if (key == "select") {
            params["select"] = value == "none" ? std::string() : value;
        } else if (key == "detailsHeight") {
            try {
                params["detailsHeight"] = std::stof(value);
            } catch (const std::exception&) {
                return std::unexpected(std::format("detailsHeight={}: a height in pixels, 0 for the first", value));
            }
        } else if (key == "cacheOffset") {
            try {
                params["cacheOffset"] = (uint64_t) std::stoull(value);
            } catch (const std::exception&) {
                return std::unexpected(std::format("cacheOffset={}: the first entry the Cache tab shows, 0 or more", value));
            }
        } else if (value == "on" || value == "off") {
            params[key] = value == "on";
        } else {
            return std::unexpected(std::format("{}={}: on or off", key, value));
        }
    }
    return params;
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

// A transform as view.camera.get and camera.add give it, 4 rows of 4 as USD writes a matrix (row i is glm's column i); none when it isn't.
auto transformOf(const Json& rows) -> std::optional<glm::mat4> {
    if (!rows.is_array() || rows.size() != 4) {
        return std::nullopt;
    }
    glm::mat4 out(1.0f);
    for (int i = 0; i < 4; i++) {
        if (!rows[i].is_array() || rows[i].size() != 4) {
            return std::nullopt;
        }
        for (int j = 0; j < 4; j++) {
            if (!rows[i][j].is_number()) {
                return std::nullopt;
            }
            out[i][j] = rows[i][j].get<float>();
        }
    }
    return out;
}

// `<name>`, or `<camera>`: one word.
auto parseCameraName(const std::string& args, const char* field) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string name;
    if (!(in >> name)) {
        return std::unexpected(std::format("needs <{}>", field));
    }
    return Json{{field, name}};
}

// The answer of a camera edit the session may queue: `out`, with {queued: true, loading} when it waits for the stage.
auto answerCamera(RpcResponder& responder, const EditorSession& session, Json out) -> void {
    if (const auto& reason = session.queued()) {
        out["queued"] = true;
        out["loading"] = *reason;
    }
    responder.respond(out);
}

} // namespace

auto addCameraAtView(EditorSession& session, ViewControls& controls, const std::string& name, std::function<void(const std::expected<std::string, std::string>&)> done) -> void {
    if (name.empty()) {
        done(std::unexpected(std::string("a camera needs a name")));
        return;
    }
    bool sent = controls.request("view.camera.get", Json::object(), [&session, &controls, name, done](const Json& result, const std::string& error) {
        if (!error.empty()) {
            done(std::unexpected(std::format("the 3D View's camera: {}", error)));
            return;
        }
        auto transform = transformOf(result.value("transform", Json()));
        if (!transform) {
            done(std::unexpected(std::string("the 3D View's view answered no transform for its camera")));
            return;
        }
        auto added = session.addCamera(name, *transform);
        controls.refreshCameras();
        done(added);
    });
    if (!sent) {
        done(std::unexpected(std::string("the 3D View's ngen-view isn't attached: give camera.add a transform")));
    }
}

auto registerEditorToolCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, EditorSession& session, ViewControls& controls, EditorAssets& assets, EditorConsole& logConsole, const EditorProcesses& processes) -> void {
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
            .name = "camera.add",
            .summary = "Adds a camera to the scene, /Cameras/<name> (a Camera, under a Scope at the root), as an edit with undo in the edit target: "
                       "at `transform`, or where the 3D View's camera is (view.camera.get's transform). A camera of that name gets the new transform; "
                       "Apply moves it into the scene's layer. The view lists it (view.camera.list, its cameras record) once it has the edit.",
            .params = {
                requiredField("name", RpcType::String, "the camera's name; what isn't a USD identifier becomes _"),
                optionalField("transform", RpcType::Array, "4 rows of 4, as USD writes a matrix, in the stage's frame and units, looking down -Z; "
                                                           "the 3D View's camera when left out"),
            },
            .result = "{path}, with {queued: true, loading} when the stage is busy",
        },
        [&session, &controls](const Json& p, RpcResponder responder) {
            auto name = p["name"].get<std::string>();
            if (p.contains("transform")) {
                auto transform = transformOf(p["transform"]);
                if (!transform) {
                    responder.fail(rpc::invalidParams, "transform needs 4 rows of 4 numbers");
                    return;
                }
                auto added = session.addCamera(name, *transform);
                if (!added) {
                    responder.fail(rpc::appError, added.error());
                    return;
                }
                controls.refreshCameras();
                answerCamera(responder, session, {{"path", *added}});
                return;
            }
            addCameraAtView(session, controls, name, [&session, responder](const std::expected<std::string, std::string>& added) mutable {
                if (!added) {
                    responder.fail(rpc::appError, added.error());
                    return;
                }
                answerCamera(responder, session, {{"path", *added}});
            });
        });
    registry.add(
        {
            .name = "camera.remove",
            .summary = "Removes a camera from the scene, as an edit with undo: from every layer of the scene's own that holds it (the edits layer, "
                       "the scene's, its sublayers). Refused for a camera a reference or payload brings, naming its file.",
            .params = {requiredField("camera", RpcType::String, "the camera's path, or its name under /Cameras")},
            .result = "{path}, with {queued: true, loading} when the stage is busy",
        },
        [&session, &controls](const Json& p, RpcResponder responder) {
            auto camera = p["camera"].get<std::string>();
            if (auto error = session.removeCamera(camera)) {
                responder.fail(rpc::appError, *error);
                return;
            }
            controls.refreshCameras();
            answerCamera(responder, session, {{"path", camera.starts_with('/') ? camera : EditorStage::cameraPath(camera)}});
        });
    registry.add(
        {
            .name = "assets.repack",
            .summary = "Has the asset server pack assets again, though their cache is up to date (the Assets pane's Repack): a forced asset.request; the Assets pane's Activity tab and the server's assets record show its steps.",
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
    console.add("camera-add", "camera.add", [](const std::string& args) {
        return parseCameraName(args, "name");
    });
    console.add("camera-remove", "camera.remove", [](const std::string& args) {
        return parseCameraName(args, "camera");
    });
    registry.add(
        {
            .name = "console.view",
            .summary = "Set what the Console pane shows, as its chips and filter do, select rows of it and copy them",
            .params = {optionalField("editor", RpcType::Bool, "show the editor's lines"),
                       optionalField("view", RpcType::Bool, "show the hosted view's lines"),
                       optionalField("asset", RpcType::Bool, "show the asset server's lines"),
                       optionalField("info", RpcType::Bool, "show info lines"),
                       optionalField("warnings", RpcType::Bool, "show warnings"),
                       optionalField("errors", RpcType::Bool, "show errors"),
                       optionalField("connections", RpcType::Bool, "show RpcConnected and RpcDisconnected"),
                       optionalField("text", RpcType::String, "the text filter, case ignored; empty shows every line"),
                       optionalField("follow", RpcType::Bool, "follow the newest line"),
                       optionalField("details", RpcType::Bool, "open the details under the list, or close them"),
                       optionalField("detailsHeight", RpcType::Float, "the height of the details under the list, in pixels, as dragging their splitter sets it; 0 is their first height"),
                       optionalField("select", RpcType::Array, "[first, last] rows of the list as shown, from 1, or counted back from the last when negative (-1 the last); [] clears"),
                       {.name = "copy", .type = RpcType::Enum, .required = false, .description = "copy the selected rows: as the list shows them, or the events as JSON", .enumValues = {"lines", "json"}}},
            .result = "the console record as it was before the change; the pane makes it at its next frame",
        },
        [&logConsole](const Json& params, RpcResponder responder) {
            logConsole.requestView(params);
            responder.respond(logConsole.record());
        });
    console.add("console-view", "console.view", parseConsoleView);
    registry.add(
        {
            .name = "assets.view",
            .summary = "Set what the Assets pane shows, as its tabs, chips and filter do, and select an asset for its steps in the details",
            .params = {optionalField("active", RpcType::Bool, "show the assets in progress (queued, waiting, checking, packing, delayed, streaming)"),
                       optionalField("failed", RpcType::Bool, "show the assets whose last pack failed"),
                       optionalField("changed", RpcType::Bool, "show the assets whose sources changed on disk"),
                       optionalField("packed", RpcType::Bool, "show the assets a packer ran for at their last request"),
                       optionalField("cached", RpcType::Bool, "show the assets the cache answered at their last request"),
                       optionalField("text", RpcType::String, "the text filter on the asset ids, case ignored; empty shows every asset"),
                       {.name = "tab", .type = RpcType::Enum, .required = false, .description = "the tab: the assets' activity, or the packed assets in the cache", .enumValues = {"activity", "cache"}},
                       optionalField("select", RpcType::String, "an asset id the editor has heard of, whose steps the details show; empty clears"),
                       optionalField("details", RpcType::Bool, "open the details under the list, or close them"),
                       optionalField("detailsHeight", RpcType::Float, "the height of the details under the list, in pixels; 0 is their first height"),
                       optionalField("cacheOffset", RpcType::Int, "the Cache tab's page: the first of the entries the text lets through, sorted by id, it shows (500 a page); a text resets it to 0")},
            .result = "the assetserver record after the change; the pane draws it at its next frame",
        },
        [&assets](const Json& params, RpcResponder responder) {
            if (auto error = assets.setView(params)) {
                responder.fail(rpc::invalidParams, *error);
                return;
            }
            responder.respond(assets.record());
        });
    console.add("assets-view", "assets.view", parseAssetsView);

    records.add("hostedview", "what the editor sets and reads of the 3D View's ngen-view: its pid, the gizmo tool and whether the view draws it, its windows open, its status (view.status, as the 3D View's line shows it), the calls sent and failed", [&controls](RpcResponder responder) {
        responder.respond(controls.record());
    });
    records.add("assetserver", "the editor's link to the asset server: connected, its pid and port, startedPid when the editor started it at its start and startError when that failed, tasks running and queued, packer runs, repacks asked for; the assets heard of by kind (in progress, failed, changed, packed, from the cache), the steps received on asset.activity and the newest seq; and what the Assets pane shows (`pane`: tab, kinds, text filter, selected asset, details, rows)", [&assets](RpcResponder responder) {
        responder.respond(assets.record());
    });
    records.add("console", "the Console pane's log: the lines kept and the newest's seq, the editor's events let go before it read them, the console commands run from it, the hosted view's and the asset server's subscriptions (pid, port, lines received, why not subscribed), and what the pane shows (`pane`: the processes, severities and connection events shown, the text filter, whether it follows the newest line, the lines shown and selected)", [&logConsole](RpcResponder responder) {
        responder.respond(logConsole.record());
    });
    records.add("processes",
                "the processes the editor works with, as the Processes pane lists them: the editor, its hosted view and the asset server (listed when they "
                "don't run, with why), the packers the asset server runs now, and every other process with an endpoint in the directory; each one's kind, pid, "
                "label, state, uptime, CPU % (one core is 100%), resident memory, GPU %, VRAM and GTT, read from the OS; the machine's cores, CPU %, memory "
                "and GPU; and how long the last sample took (sampleMs)",
                [&processes](RpcResponder responder) {
                    responder.respond(processes.record());
                });
    records.add("heuristics", "the scene's LOD heuristics in what is loaded, one per place it is authored: its first path, the root naming it, type, domain, placements, where it is authored, its values; and how long the last full read took (on the stage's thread after an open or a load)", [&session](RpcResponder responder) {
        responder.respond(heuristicsJson(session));
    });
}
