#include "uicommands.h"
#include "framepacing.h"

#include "log.h"
#include "tabrequest.h"
#include "viewcommands.h"
#include "viewframe.h"
#include "viewscene.h"
#include "viewui.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <expected>
#include <format>
#include <sstream>
#include <string>
#include <vector>

namespace {

using rpc::Json;

// `window <name> [off|on|<tab>]`.
auto parseWindow(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string name;
    std::string second;
    in >> name >> second;
    Json out = {{"name", name}, {"open", second != "off"}};
    if (!second.empty() && second != "on" && second != "off") {
        out["tab"] = second;
    }
    return out;
}

auto paneName(WorldWindowState::Pane pane) -> const char* {
    switch (pane) {
        case WorldWindowState::Pane::Tree:
            return "tree";
        case WorldWindowState::Pane::Inspector:
            return "inspector";
        case WorldWindowState::Pane::None:
            return "none";
    }
    return "none";
}

} // namespace

auto registerUiCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewUI& ui, const ViewContext& view) -> void {
    registry.add(
        {
            .name = "view.ui.windows",
            .summary = "Every window the view's menu bar opens, in its order: by name (view.window's), title and menu, and whether it is open. An editor hosting the view lists them under its 3D View's Windows button.",
            .result = "{windows: [{name, title, menu, open}], hosted}",
            .reads = true,
        },
        [&ui](const Json&, RpcResponder responder) {
            auto windows = Json::array();
            for (const auto& window : ViewUI::menuWindows) {
                windows.push_back({{"name", window.name}, {"title", window.title}, {"menu", window.menu}, {"open", *ui.windowFlag(window.name)}});
            }
            responder.respond({{"windows", windows}, {"hosted", ui.isHosted()}});
        });
    registry.add(
        {
            .name = "view.ui.window",
            .summary = "Open or close a window by its name in view.ui.windows, as its menu item does.",
            .params = {requiredField("name", RpcType::String, "the window's name"), requiredField("open", RpcType::Bool, "open or closed")},
            .result = "{name, open}",
        },
        [&ui](const Json& p, RpcResponder responder) {
            auto name = p["name"].get<std::string>();
            auto* open = ui.windowFlag(name);
            if (open == nullptr) {
                responder.fail(rpc::invalidParams, std::format("unknown window '{}'", name));
                return;
            }
            bool on = p["open"].get<bool>();
            if (*open != on) {
                LOG_EVENT("Ui", "WindowToggled", name).text(std::format("{} {}", name, on ? "opened" : "closed")).field("open", on);
            }
            *open = on;
            responder.respond({{"name", name}, {"open", *open}});
        });
    registry.add(
        {
            .name = "view.status",
            .summary = "What the status bar shows: the frame time and rate, the triangles drawn, the camera's speed, the memory, the asset counts, the scene and whether it is ready, the bar's line as text, and whether the view is active or idle and why. An editor hosting the view shows it in its 3D View pane's bar, as the hosted view draws no status bar.",
            .result = "{frameMs, fps, gpuMs, trianglesDrawn, trianglesScene, cameraSpeed, cpuMemoryBytes, gpuMemoryBytes, assets {connected, requested, packed, cached, failed, inFlight, bytes}, scene, ready, text, pacing {state, reasons}}",
            .reads = true,
        },
        [&ui, &view](const Json&, RpcResponder responder) {
            const auto& data = ui.statusData();
            responder.respond({
                {"frameMs", data.frameMs},
                {"fps", data.fps},
                {"gpuMs", data.gpuMs},
                {"trianglesDrawn", data.trianglesDrawn},
                {"trianglesScene", data.trianglesScene},
                {"cameraSpeed", data.cameraSpeed},
                {"cpuMemoryBytes", data.cpuMemoryBytes},
                {"gpuMemoryBytes", data.gpuMemoryBytes},
                {"assets",
                 {
                     {"connected", data.assetsConnected},
                     {"requested", data.assetsRequested},
                     {"packed", data.assetsPacked},
                     {"cached", data.assetsCached},
                     {"failed", data.assetsFailed},
                     {"inFlight", data.assetsInFlight},
                     {"bytes", data.assetBytes},
                 }},
                {"scene", view.scene.sceneId()},
                {"ready", view.readiness.ready},
                {"text", ui.statusLine()},
                {"pacing", view.pacing != nullptr ? view.pacing->record(true) : Json(nullptr)},
            });
        });
    registry.add(
        {
            .name = "view.window",
            .summary = "Open or close a window.",
            .params = {
                requiredField("name", RpcType::String, "a window: memory, capture, framedebugger, gpuscene, counters, shaders, culling, assets, lod, streaming, camera, lights, renderdebug, framegraph, performance, cvars, world"),
                optionalField("open", RpcType::Bool, "default true"),
                optionalField("tab", RpcType::String, "a tab to show, by its label: streaming roots|map, framegraph list|graph"),
            },
            .result = "{}",
        },
        [&ui](const Json& p, RpcResponder responder) {
            auto name = p["name"].get<std::string>();
            if (!ui.setIntrospectionWindow(name, p.value("open", true))) {
                responder.fail(rpc::appError, std::format("unknown window '{}'", name));
                return;
            }
            if (p.contains("tab") && p["tab"].is_string()) {
                requestTab(name, p["tab"].get<std::string>());
            }
            responder.respond(Json::object());
        });
    console.add("window", "view.window", parseWindow);
    registry.add(
        {
            .name = "view.world.inspect",
            .summary = "Open the World window at a prim: its ancestors opened, the prim inspected and scrolled to, drawn or not.",
            .params = {
                requiredField("path", RpcType::String, "the prim's full path"),
            },
            .result = "{}",
        },
        [&ui](const Json& p, RpcResponder responder) {
            auto path = p["path"].get<std::string>();
            if (!path.starts_with('/')) {
                responder.fail(rpc::invalidParams, "expected a full prim path");
                return;
            }
            auto [show, state] = ui.worldWindow();
            show = true;
            state.reveal = path;
            responder.respond(Json::object());
        });
    console.add("world-inspect", "view.world.inspect", [](const std::string& args) -> std::expected<Json, std::string> {
        return Json{{"path", args}};
    });
    registry.add(
        {
            .name = "view.world.select",
            .summary = "Select prims in the World window, as Ctrl-clicking them does: the last is inspected, revealed and the view's selection; its load rule and variant set combos then apply to all of them.",
            .params = {
                requiredField("paths", RpcType::Array, "full prim paths"),
            },
            .result = "{}",
        },
        [&ui](const Json& p, RpcResponder responder) {
            std::vector<std::string> paths;
            for (const auto& path : p["paths"]) {
                if (!path.is_string() || !path.get<std::string>().starts_with('/')) {
                    responder.fail(rpc::invalidParams, "expected full prim paths");
                    return;
                }
                paths.push_back(path.get<std::string>());
            }
            if (paths.empty()) {
                responder.fail(rpc::invalidParams, "expected at least one path");
                return;
            }
            auto [show, state] = ui.worldWindow();
            show = true;
            state.reveal = paths.back();
            state.revealSelection = {paths.begin(), paths.end()};
            state.selectRequest = paths.back();
            responder.respond(Json::object());
        });
    console.add("world-select", "view.world.select", [](const std::string& args) -> std::expected<Json, std::string> {
        std::istringstream in(args);
        Json paths = Json::array();
        std::string path;
        while (in >> path) {
            paths.push_back(path);
        }
        if (paths.empty()) {
            return std::unexpected(std::string("expected '<prim path>...'"));
        }
        return Json{{"paths", paths}};
    });

    records.add("worldwindow", "the World window: open, the prim inspected, the rows selected and open, the prims fetched, the inspector's height, the pane with the keyboard (tree, inspector, none)", [&ui](RpcResponder responder) {
        auto [show, state] = ui.worldWindow();
        std::vector<std::string> open;
        for (const auto& [path, node] : state.nodes) {
            if (node.expanded) {
                open.push_back(path);
            }
        }
        std::ranges::sort(open);
        std::vector<std::string> selected(state.selected.begin(), state.selected.end());
        responder.respond({{"open", show}, {"inspected", state.inspected}, {"selected", selected}, {"rowsOpen", open}, {"primsFetched", state.nodes.size()}, {"inspectorHeight", state.inspectorHeight}, {"keyboardPane", paneName(state.focusedPane)}});
    });
    records.add("windows", "the UI's windows by name and whether each is open (view.window opens and closes them)", [&ui](RpcResponder responder) {
        auto windows = Json::object();
        for (const auto* name : ViewUI::windowNames) {
            windows[name] = *ui.windowFlag(name);
        }
        responder.respond({{"windows", windows}});
    });
}
