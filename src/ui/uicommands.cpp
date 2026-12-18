#include "uicommands.h"

#include "tabrequest.h"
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

auto paneName(HierarchyWindowState::Pane pane) -> const char* {
    switch (pane) {
        case HierarchyWindowState::Pane::Tree:
            return "tree";
        case HierarchyWindowState::Pane::Inspector:
            return "inspector";
        case HierarchyWindowState::Pane::None:
            return "none";
    }
    return "none";
}

} // namespace

auto registerUiCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewUI& ui) -> void {
    registry.add(
        {
            .name = "view.window",
            .summary = "Open or close a window.",
            .params = {
                requiredField("name", RpcType::String, "a window: memory, capture, framedebugger, gpuscene, counters, shaders, culling, assets, lod, streaming, camera, renderdebug, framegraph, performance, cvars, hierarchy"),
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
            .name = "view.hierarchy.inspect",
            .summary = "Open the Hierarchy window at a prim: its ancestors opened, the prim inspected and scrolled to, drawn or not.",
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
            auto [show, state] = ui.hierarchyWindow();
            show = true;
            state.reveal = path;
            responder.respond(Json::object());
        });
    console.add("hierarchy-inspect", "view.hierarchy.inspect", [](const std::string& args) -> std::expected<Json, std::string> {
        return Json{{"path", args}};
    });
    registry.add(
        {
            .name = "view.hierarchy.select",
            .summary = "Select prims in the Hierarchy window, as Ctrl-clicking them does: the last is inspected, revealed and the view's selection; its load rule and variant set combos then apply to all of them.",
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
            auto [show, state] = ui.hierarchyWindow();
            show = true;
            state.reveal = paths.back();
            state.revealSelection = {paths.begin(), paths.end()};
            state.selectRequest = paths.back();
            responder.respond(Json::object());
        });
    console.add("hierarchy-select", "view.hierarchy.select", [](const std::string& args) -> std::expected<Json, std::string> {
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

    records.add("hierarchywindow", "the Hierarchy window: open, the prim inspected, the rows selected and open, the prims fetched, the inspector's height, the pane with the keyboard (tree, inspector, none)", [&ui](RpcResponder responder) {
        auto [show, state] = ui.hierarchyWindow();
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
