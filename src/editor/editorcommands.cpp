#include "editorcommands.h"

#include "consolecommands.h"
#include "editorsession.h"
#include "editorviews.h"
#include "rpcregistry.h"

#include <nlohmann/json.hpp>

#include <format>
#include <sstream>

#include <unistd.h>

using rpc::Json;

namespace {

auto vec3Json(const glm::vec3& v) -> Json {
    return Json::array({v.x, v.y, v.z});
}

auto vec3Of(const Json& value) -> glm::vec3 {
    return glm::vec3(value[0].get<float>(), value[1].get<float>(), value[2].get<float>());
}

// Column-major, as glm holds it: the translation is elements 12 to 14.
auto matrixJson(const glm::mat4& m) -> Json {
    auto out = Json::array();
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            out.push_back(m[c][r]);
        }
    }
    return out;
}

auto primJson(const EditorPrim& prim) -> Json {
    return {
        {"path", prim.path},
        {"name", prim.name},
        {"type", prim.type},
        {"xformable", prim.xformable},
        {"visible", prim.visible},
        {"shown", prim.shown},
        {"instance", prim.instance},
        {"active", prim.active},
        {"hasChildren", prim.hasChildren},
    };
}

auto transformJson(const EditorTransform& xf) -> Json {
    return {
        {"translate", vec3Json(xf.translate)},
        {"rotate", vec3Json(xf.rotate)},
        {"scale", vec3Json(xf.scale)},
        {"matrix", matrixJson(xf.matrix)},
    };
}

auto editJson(const EditorEdit& edit) -> Json {
    Json out = {
        {"kind", edit.kind == EditorEdit::Kind::Visibility ? "visibility" : "transform"},
        {"prim", edit.path},
        {"layer", edit.layer},
    };
    if (edit.kind == EditorEdit::Kind::Visibility) {
        out["before"] = edit.visibleBefore;
        out["after"] = edit.visibleAfter;
    } else {
        out["before"] = vec3Json(glm::vec3(edit.transformBefore[3]));
        out["after"] = vec3Json(glm::vec3(edit.transformAfter[3]));
    }
    return out;
}

auto answer(RpcResponder& responder, const std::optional<std::string>& error, Json result) -> void {
    if (error) {
        responder.fail(rpc::appError, *error);
        return;
    }
    responder.respond(result);
}

auto registerScene(RpcRegistry& registry, EditorSession& session) -> void {
    registry.add(
        {
            .name = "scene.open",
            .summary = "Open a USD file (a path relative to the working directory, as an asset id); the history and selection start empty.",
            .params = {requiredField("path", RpcType::String, "the USD file")},
            .result = "{}",
        },
        [&session](const Json& p, RpcResponder responder) {
            answer(responder, session.open(p["path"].get<std::string>()), Json::object());
        });
    registry.add(
        {
            .name = "scene.save",
            .summary = "Save every layer of the layer stack edited since it was saved.",
            .params = {},
            .result = "{saved: [layer]}",
        },
        [&session](const Json&, RpcResponder responder) {
            responder.respond({{"saved", session.save()}});
        });
    registry.add(
        {
            .name = "scene.autosave",
            .summary = "Save the layer an edit, undo or redo wrote, at once (on, the default), or keep edits in memory until scene.save (off). Views show "
                       "an edit once its layer is saved.",
            .params = {requiredField("on", RpcType::Bool, "autosave on")},
            .result = "{}",
        },
        [&session](const Json& p, RpcResponder responder) {
            session.setAutosave(p["on"].get<bool>());
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "layer.setEditTarget",
            .summary = "The layer edits are authored into: one of the layer stack's, by its name (relative to the working directory) or identifier.",
            .params = {requiredField("layer", RpcType::String, "layer name or identifier")},
            .result = "{}",
        },
        [&session](const Json& p, RpcResponder responder) {
            answer(responder, session.stage().setEditTarget(p["layer"].get<std::string>()), Json::object());
        });
}

auto registerPrims(RpcRegistry& registry, EditorSession& session) -> void {
    registry.add(
        {
            .name = "prim.get",
            .summary = "A prim: type, visibility, whether it is an instance, and its local transform when it takes one.",
            .params = {requiredField("prim", RpcType::String, "prim path")},
            .result = "{path, name, type, xformable, visible, shown, instance, active, hasChildren, transform?: {translate, rotate, scale, matrix}}",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            auto prim = session.stage().prim(path);
            if (!prim) {
                responder.fail(rpc::appError, std::format("no prim at {}", path));
                return;
            }
            auto out = primJson(*prim);
            if (auto xf = session.stage().localTransform(path)) {
                out["transform"] = transformJson(*xf);
            }
            responder.respond(out);
        });
    registry.add(
        {
            .name = "prim.children",
            .summary = "The prims under a path, in USD's order; / for the stage's root prims. An instance's children aren't listed.",
            .params = {requiredField("prim", RpcType::String, "prim path, or /")},
            .result = "[{path, name, type, xformable, visible, shown, instance, active, hasChildren}]",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto out = Json::array();
            for (const auto& child : session.stage().children(p["prim"].get<std::string>())) {
                out.push_back(primJson(child));
            }
            responder.respond(out);
        });
    registry.add(
        {
            .name = "prim.setTransform",
            .summary = "Author a prim's local transform into the edit target layer, with undo: a matrix, or translate, rotate (degrees, X then Y then Z) "
                       "and scale, each kept as it is when left out.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                optionalField("translate", RpcType::Vec3, "local position"),
                optionalField("rotate", RpcType::Vec3, "degrees about X, then Y, then Z"),
                optionalField("scale", RpcType::Vec3, "scale"),
                optionalField("matrix", RpcType::Array, "16 numbers, column-major (the translation is 12 to 14); wins over the others"),
            },
            .result = "{transform: {translate, rotate, scale, matrix}}",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            auto current = session.stage().localTransform(path);
            if (!current) {
                responder.fail(rpc::appError, std::format("no prim at {} takes a transform", path));
                return;
            }
            glm::mat4 local(1.0f);
            if (p.contains("matrix")) {
                const auto& m = p["matrix"];
                if (m.size() != 16) {
                    responder.fail(rpc::invalidParams, "matrix needs 16 numbers");
                    return;
                }
                for (int i = 0; i < 16; i++) {
                    local[i / 4][i % 4] = m[i].get<float>();
                }
            } else {
                auto translate = p.contains("translate") ? vec3Of(p["translate"]) : current->translate;
                auto rotate = p.contains("rotate") ? vec3Of(p["rotate"]) : current->rotate;
                auto scale = p.contains("scale") ? vec3Of(p["scale"]) : current->scale;
                local = composeTransform(translate, rotate, scale);
            }
            if (auto error = session.setTransform(path, local)) {
                responder.fail(rpc::appError, *error);
                return;
            }
            responder.respond({{"transform", transformJson(*session.stage().localTransform(path))}});
        });
    registry.add(
        {
            .name = "prim.setVisible",
            .summary = "Show or hide a prim (its visibility, inherited or invisible) in the edit target layer, with undo.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("visible", RpcType::Bool, "shown"),
            },
            .result = "{}",
        },
        [&session](const Json& p, RpcResponder responder) {
            answer(responder, session.setVisible(p["prim"].get<std::string>(), p["visible"].get<bool>()), Json::object());
        });
    registry.add(
        {
            .name = "selection.set",
            .summary = "Select a prim; a path inside an instance, or a point of a point instancer, selects the instance or the instancer. Empty "
                       "deselects. Every attached view selects it too.",
            .params = {requiredField("prim", RpcType::String, "prim path, or empty")},
            .result = "{prim}: what was selected",
        },
        [&session](const Json& p, RpcResponder responder) {
            if (auto error = session.select(p["prim"].get<std::string>())) {
                responder.fail(rpc::appError, *error);
                return;
            }
            responder.respond({{"prim", session.selection()}});
        });
    registry.add(
        {
            .name = "edit.undo",
            .summary = "Undo the last edit, on the layer it was made on (saved at once with autosave).",
            .params = {},
            .result = "{edit}: what was undone",
        },
        [&session](const Json&, RpcResponder responder) {
            if (session.undoEntries().empty()) {
                responder.fail(rpc::appError, "nothing to undo");
                return;
            }
            auto edit = editJson(session.undoEntries().back());
            answer(responder, session.undo(), {{"edit", edit}});
        });
    registry.add(
        {
            .name = "edit.redo",
            .summary = "Redo the last edit undone.",
            .params = {},
            .result = "{edit}: what was redone",
        },
        [&session](const Json&, RpcResponder responder) {
            if (session.redoEntries().empty()) {
                responder.fail(rpc::appError, "nothing to redo");
                return;
            }
            auto edit = editJson(session.redoEntries().back());
            answer(responder, session.redo(), {{"edit", edit}});
        });
}

auto registerViews(RpcRegistry& registry, EditorSession& session, EditorViews& views) -> void {
    registry.add(
        {
            .name = "view.editor.attach",
            .summary = "Called by an ngen-view started with --editor=<this port>: the editor connects to the view's port to send it the selection, "
                       "and the view sends the editor its selections and gizmo edits.",
            .params = {
                requiredField("port", RpcType::Int, "the view's endpoint port"),
                requiredField("pid", RpcType::Int, "the view's process id"),
            },
            .result = "{pid}: the editor's process id",
        },
        [&session, &views](const Json& p, RpcResponder responder) {
            auto port = p["port"].get<int>();
            if (port <= 0 || port > 65535) {
                responder.fail(rpc::invalidParams, "port must be 1 to 65535");
                return;
            }
            if (auto error = views.attach(p["pid"].get<int>(), (uint16_t) port, session.selection())) {
                responder.fail(rpc::appError, *error);
                return;
            }
            responder.respond({{"pid", (int) getpid()}});
        });
}

auto parsePrim(const std::string& args) -> std::expected<Json, std::string> {
    return Json{{"prim", args}};
}

auto parsePath(const std::string& args) -> std::expected<Json, std::string> {
    if (args.empty()) {
        return std::unexpected("needs a USD file");
    }
    return Json{{"path", args}};
}

auto parseOn(const std::string& args) -> std::expected<Json, std::string> {
    if (args != "on" && args != "off") {
        return std::unexpected("needs on or off");
    }
    return Json{{"on", args == "on"}};
}

auto parseLayer(const std::string& args) -> std::expected<Json, std::string> {
    if (args.empty()) {
        return std::unexpected("needs a layer");
    }
    return Json{{"layer", args}};
}

// `<prim> <x> <y> <z>`: the prim's local position.
auto parseTransform(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    if (!(in >> prim >> x >> y >> z)) {
        return std::unexpected("needs <prim> <x> <y> <z>");
    }
    return Json{{"prim", prim}, {"translate", Json::array({x, y, z})}};
}

// `<prim> on|off`.
auto parseVisible(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    std::string on;
    if (!(in >> prim >> on) || (on != "on" && on != "off")) {
        return std::unexpected("needs <prim> on|off");
    }
    return Json{{"prim", prim}, {"visible", on == "on"}};
}

} // namespace

auto registerEditorMethods(RpcRegistry& registry, EditorSession& session, EditorViews& views) -> void {
    registerScene(registry, session);
    registerPrims(registry, session);
    registerViews(registry, session, views);
}

auto registerEditorConsoleCommands(ConsoleCommands& console) -> void {
    console.add("open", "scene.open", parsePath);
    console.add("save", "scene.save", ConsoleCommands::none);
    console.add("autosave", "scene.autosave", parseOn);
    console.add("edit-target", "layer.setEditTarget", parseLayer);
    console.add("select", "selection.set", parsePrim);
    console.add("transform", "prim.setTransform", parseTransform);
    console.add("visible", "prim.setVisible", parseVisible);
    console.add("undo", "edit.undo", ConsoleCommands::none);
    console.add("redo", "edit.redo", ConsoleCommands::none);
}

auto registerEditorRecords(RpcRecords& records, const EditorSession& session, const EditorViews& views) -> void {
    records.add("editor", "the editor: its scene, the layer stack (dirty, edit target), autosave, the selection, the history's depth, saves, and the views attached", [&session, &views](RpcResponder responder) {
        auto layers = Json::array();
        for (const auto& layer : session.stage().layers()) {
            layers.push_back({{"name", layer.name}, {"identifier", layer.identifier}, {"dirty", layer.dirty}, {"editTarget", layer.editTarget}});
        }
        auto attached = Json::array();
        for (const auto& view : views.views()) {
            attached.push_back({{"pid", view.pid}, {"port", view.port}, {"attached", view.attached}, {"selectionsSent", view.selectionsSent}});
        }
        responder.respond({
            {"scene", session.sceneId()},
            {"open", session.stage().isOpen()},
            {"layers", layers},
            {"editTarget", session.stage().editTarget()},
            {"autosave", session.autosave()},
            {"selection", session.selection()},
            {"undo", session.undoEntries().size()},
            {"redo", session.redoEntries().size()},
            {"saves", session.saves()},
            {"views", attached},
        });
    });
    records.add("history", "the undo history, oldest first, and the redo entries, next first: per edit its kind, prim, layer, and the value before and after", [&session](RpcResponder responder) {
        auto undo = Json::array();
        for (const auto& edit : session.undoEntries()) {
            undo.push_back(editJson(edit));
        }
        auto redo = Json::array();
        for (auto it = session.redoEntries().rbegin(); it != session.redoEntries().rend(); ++it) {
            redo.push_back(editJson(*it));
        }
        responder.respond({{"undo", undo}, {"redo", redo}});
    });
}
