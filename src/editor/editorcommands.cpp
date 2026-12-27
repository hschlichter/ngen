#include "editorcommands.h"

#include "consolecommands.h"
#include "editorsession.h"
#include "editorviews.h"
#include "rpcregistry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <sstream>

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
        {"childCount", prim.childCount},
        {"payload", prim.payload},
        {"loaded", prim.loaded},
        {"references", prim.references},
        {"variants", prim.variants},
        {"over", prim.over},
    };
}

// A read of the stage while it works on its own thread (an open, a load, a save) has nothing to read: the call fails saying so, rather than
// answering as if the prim weren't there.
auto failBusy(RpcResponder& responder, const EditorSession& session) -> bool {
    if (auto running = session.stage().busy()) {
        responder.fail(rpc::appError, std::format("the stage is busy {}; ask again when it is back", *running));
        return true;
    }
    return false;
}

// The answer of a call the session may queue: {queued: true, loading} when it waits for the stage, else `made()`.
template <typename Made>
auto answerQueued(RpcResponder& responder, const EditorSession& session, const std::optional<std::string>& error, Made made) -> void {
    if (error) {
        responder.fail(rpc::appError, *error);
        return;
    }
    if (const auto& reason = session.queued()) {
        responder.respond({{"queued", true}, {"loading", *reason}});
        return;
    }
    responder.respond(made());
}

auto transformJson(const EditorTransform& xf) -> Json {
    return {
        {"translate", vec3Json(xf.translate)},
        {"rotate", vec3Json(xf.rotate)},
        {"scale", vec3Json(xf.scale)},
        {"matrix", matrixJson(xf.matrix)},
    };
}

auto attributeJson(const EditorAttribute& attribute) -> Json {
    return {
        {"name", attribute.name},
        {"type", attribute.type},
        {"value", attribute.value},
        {"editable", attribute.editable},
        {"count", attribute.count},
        {"authored", attribute.authored},
        {"layer", attribute.layer},
        {"specPath", attribute.specPath},
        {"source", attribute.source},
        {"role", attribute.role},
        {"allowedTokens", attribute.allowedTokens},
    };
}

auto editJson(const EditorEdit& edit) -> Json {
    Json out = {
        {"prim", edit.path},
        {"layer", edit.layer},
    };
    switch (edit.kind) {
        case EditorEdit::Kind::Visibility:
            out["kind"] = "visibility";
            out["before"] = edit.visibleBefore;
            out["after"] = edit.visibleAfter;
            break;
        case EditorEdit::Kind::Attribute:
        case EditorEdit::Kind::Variant:
        case EditorEdit::Kind::Clear:
            out["kind"] = edit.kind == EditorEdit::Kind::Attribute ? "attribute" : (edit.kind == EditorEdit::Kind::Variant ? "variant" : "clear");
            out["name"] = edit.name;
            out["specPath"] = edit.specPath;
            out["before"] = edit.valueBefore;
            out["after"] = edit.valueAfter;
            break;
        case EditorEdit::Kind::Apply:
        case EditorEdit::Kind::Discard:
            out["kind"] = edit.kind == EditorEdit::Kind::Apply ? "apply" : "discard";
            out["field"] = edit.name;
            out["opinions"] = edit.opinions;
            out["layersWritten"] = edit.layersWritten;
            break;
        case EditorEdit::Kind::CameraAdd:
            out["kind"] = "cameraAdd";
            out["after"] = vec3Json(glm::vec3(edit.transformAfter[3]));
            break;
        case EditorEdit::Kind::CameraRemove:
            out["kind"] = "cameraRemove";
            break;
        case EditorEdit::Kind::Transform:
            out["kind"] = "transform";
            out["before"] = vec3Json(glm::vec3(edit.transformBefore[3]));
            out["after"] = vec3Json(glm::vec3(edit.transformAfter[3]));
            break;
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
            .summary = "Open a USD file (a path relative to the working directory, as an asset id) with no payload loaded, on a thread of its own: "
                       "answers at once; the editor record's open and busy say when it is open. The history and selection start empty.",
            .params = {requiredField("path", RpcType::String, "the USD file")},
            .result = "{}",
        },
        [&session](const Json& p, RpcResponder responder) {
            answer(responder, session.open(p["path"].get<std::string>()), Json::object());
        });
    registry.add(
        {
            .name = "scene.save",
            .summary = "Save: apply the edits layer's opinions to the scene's layers (scene.apply, one edit in the history), then save every layer "
                       "edited since it was saved, on the stage's thread (LayersSaved says when).",
            .params = {},
            .result = "{saved: [layer]}: the layers being saved",
        },
        [&session](const Json&, RpcResponder responder) {
            responder.respond({{"saved", session.save()}});
        });
    registry.add(
        {
            .name = "scene.apply",
            .summary = "Move the edits layer's opinions into the scene's layers, each into the layer holding the strongest opinion below it (the "
                       "scene's root for a new one), checking each composes to the value it had; one edit, undoable. With autosave the layers "
                       "written are saved on the stage's thread. Opinions on prims the scene no longer has stay (stale).",
            .params = {},
            .result = "{edit}: the apply, with its opinions and layers written; {queued, loading} while the stage is busy",
        },
        [&session](const Json&, RpcResponder responder) {
            answerQueued(responder, session, session.applyEdits(), [&session] {
                return Json{{"edit", editJson(session.undoEntries().back())}};
            });
        });
    registry.add(
        {
            .name = "scene.discard",
            .summary = "Drop opinions from the edits layer: every one, a prim's (prim), or one of its fields (prim and field, as scene.pending names "
                       "it); one edit, undoable.",
            .params = {optionalField("prim", RpcType::String, "only this prim's opinions"),
                       optionalField("field", RpcType::String, "only this field of the prim: an attribute's name, visibility, variantSelection:<set>")},
            .result = "{edit}; {queued, loading} while the stage is busy",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto prim = p.value("prim", std::string());
            auto field = p.value("field", std::string());
            if (prim.empty() && !field.empty()) {
                responder.fail(rpc::invalidParams, "a field needs its prim");
                return;
            }
            answerQueued(responder, session, session.discardEdits(prim, field), [&session] {
                return Json{{"edit", editJson(session.undoEntries().back())}};
            });
        });
    registry.add(
        {
            .name = "scene.pending",
            .summary = "The opinions in the edits layer, as scene.apply would move them: per opinion its prim, field, value, whether it is a clear "
                       "or stale, and the layer it goes to.",
            .params = {},
            .result = "{editsLayer, pending: [{prim, field, property, value, before, clear, layer, stale, error}], stale}: before is what composes "
                      "without the opinion (the next weaker value, or the fallback)",
        },
        [&session](const Json&, RpcResponder responder) {
            auto out = Json::array();
            // Read now when the stage is here; while it works on its thread, as the session last read them.
            auto pending = session.stage().busy() ? session.pending() : session.stage().pendingEdits();
            for (const auto& entry : pending) {
                out.push_back({
                    {"prim", entry.path},
                    {"field", entry.field},
                    {"property", entry.property},
                    {"value", entry.value},
                    {"before", entry.before},
                    {"clear", entry.clear},
                    {"layer", entry.layer},
                    {"stale", entry.stale},
                    {"error", entry.error},
                });
            }
            responder.respond({{"editsLayer", session.editsLayer()}, {"pending", out}, {"stale", session.pendingStale()}});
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
            .summary = "A prim: type, visibility, whether it is an instance, its composition (payloads, references, variant sets, an over in the "
                       "edit target), its local transform when it takes one, the attributes the engine reads (each with the layer and path an edit "
                       "of it goes to, its role and allowed tokens), its variant sets, and the layers holding an opinion on it, strongest first.",
            .params = {requiredField("prim", RpcType::String, "prim path")},
            .result = "{path, name, type, xformable, visible, shown, instance, active, hasChildren, childCount, payload, loaded, references, variants, over, "
                      "transform?: {translate, rotate, scale, matrix}, attributes: [{name, type, value, editable, count, authored, layer, specPath, role, "
                      "allowedTokens}], variantSets: [{set, selected, variants}], opinions: [{layer, specPath, specifier, editTarget}]}",
        },
        [&session](const Json& p, RpcResponder responder) {
            if (failBusy(responder, session)) {
                return;
            }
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
            auto attributes = Json::array();
            for (const auto& attribute : session.stage().attributes(path)) {
                attributes.push_back(attributeJson(attribute));
            }
            out["attributes"] = attributes;
            auto variantSets = Json::array();
            for (const auto& set : session.stage().variantSets(path)) {
                variantSets.push_back({{"set", set.set}, {"selected", set.selected}, {"variants", set.variants}});
            }
            out["variantSets"] = variantSets;
            auto opinions = Json::array();
            for (const auto& opinion : session.stage().opinions(path)) {
                opinions.push_back({{"layer", opinion.layer}, {"specPath", opinion.specPath}, {"specifier", opinion.specifier}, {"editTarget", opinion.editTarget}});
            }
            out["opinions"] = opinions;
            responder.respond(out);
        });
    registry.add(
        {
            .name = "prim.children",
            .summary = "The prims under a path, in USD's order; / for the stage's root prims. An instance's children aren't listed.",
            .params = {requiredField("prim", RpcType::String, "prim path, or /")},
            .result = "[{path, name, type, xformable, visible, shown, instance, active, hasChildren, childCount, payload, loaded, references, variants, over}]",
        },
        [&session](const Json& p, RpcResponder responder) {
            if (failBusy(responder, session)) {
                return;
            }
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
            .result = "{transform: {translate, rotate, scale, matrix}}, or {queued: true, loading} when the stage is busy or the prim is inside a "
                      "payload not loaded (which it starts loading): the edit is made once the stage is back",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            std::optional<std::string> error;
            if (p.contains("matrix")) {
                const auto& m = p["matrix"];
                if (m.size() != 16) {
                    responder.fail(rpc::invalidParams, "matrix needs 16 numbers");
                    return;
                }
                glm::mat4 local(1.0f);
                for (int i = 0; i < 16; i++) {
                    local[i / 4][i % 4] = m[i].get<float>();
                }
                error = session.setTransform(path, local);
            } else {
                // The parts left out are the prim's own, read when the edit is made: once the stage is back, when it is busy or the prim is
                // inside a payload not loaded.
                auto part = [&p](const char* name) -> std::optional<glm::vec3> {
                    if (!p.contains(name)) {
                        return std::nullopt;
                    }
                    return vec3Of(p[name]);
                };
                error = session.setTransformParts(path, part("translate"), part("rotate"), part("scale"));
            }
            answerQueued(responder, session, error, [&] {
                auto now = session.stage().localTransform(path);
                return Json{{"transform", now ? transformJson(*now) : Json(nullptr)}};
            });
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
            answerQueued(responder, session, session.setVisible(p["prim"].get<std::string>(), p["visible"].get<bool>()), [] { return Json::object(); });
        });
    registry.add(
        {
            .name = "prim.setAttribute",
            .summary = "Author an attribute the engine reads, with undo, where its strongest opinion is: in a referenced asset's file for a prim the "
                       "scene references (every placement of the asset takes it), the edit target when nothing authors it. The value as JSON, as "
                       "its type takes it: a number, a string (a token), a bool, or an array of them.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("name", RpcType::String, "attribute name, e.g. thresholds"),
                requiredField("value", RpcType::Any, "the value"),
            },
            .result = "{attribute: {name, type, value, editable, count, authored, layer, specPath}}, or {queued: true, loading} when the stage is busy",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            auto name = p["name"].get<std::string>();
            answerQueued(responder, session, session.setAttribute(path, name, p["value"]), [&] {
                auto now = session.stage().attribute(path, name);
                return Json{{"attribute", now ? attributeJson(*now) : Json(nullptr)}};
            });
        });
    registry.add(
        {
            .name = "prim.clearAttribute",
            .summary = "Remove an attribute's strongest opinion (one the engine reads), with undo, from the layer holding it: the next weaker opinion "
                       "or the schema's fallback shows. Refused when no layer authors it.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("name", RpcType::String, "attribute name"),
            },
            .result = "{attribute: {name, type, value, editable, count, authored, layer, specPath, role, allowedTokens}}: as it is now; {queued: true, "
                      "loading} when the stage is busy",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            auto name = p["name"].get<std::string>();
            answerQueued(responder, session, session.clearAttribute(path, name), [&] {
                auto now = session.stage().attribute(path, name);
                return Json{{"attribute", now ? attributeJson(*now) : Json(nullptr)}};
            });
        });
    registry.add(
        {
            .name = "prim.setVariant",
            .summary = "Select a variant of one of a prim's variant sets, in the edit target layer, with undo.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("set", RpcType::String, "variant set"),
                requiredField("variant", RpcType::String, "variant"),
            },
            .result = "{}",
        },
        [&session](const Json& p, RpcResponder responder) {
            answerQueued(responder, session, session.setVariant(p["prim"].get<std::string>(), p["set"].get<std::string>(), p["variant"].get<std::string>()), [] { return Json::object(); });
        });
    registry.add(
        {
            .name = "prim.load",
            .summary = "Load or unload a prim's payloads, and those under it, on the stage's own thread (the editor opens with none loaded); "
                       "PayloadLoaded or PayloadUnloaded is logged when done. Queued while the stage is busy.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("load", RpcType::Bool, "load (true) or unload (false)"),
            },
            .result = "{loading: prim}, or {queued: true, loading}",
        },
        [&session](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            answerQueued(responder, session, session.load(path, p["load"].get<bool>()), [&] { return Json{{"loading", path}}; });
        });
    registry.add(
        {
            .name = "selection.set",
            .summary = "Select a prim; a path inside an instance, or a point of a point instancer, selects the instance or the instancer. Empty "
                       "deselects. The views the editor hosts select it too.",
            .params = {requiredField("prim", RpcType::String, "prim path, or empty")},
            .result = "{prim}: what was selected",
        },
        [&session](const Json& p, RpcResponder responder) {
            answerQueued(responder, session, session.select(p["prim"].get<std::string>()), [&] { return Json{{"prim", session.selection()}}; });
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
            answerQueued(responder, session, session.undo(), [&] { return Json{{"edit", edit}}; });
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
            answerQueued(responder, session, session.redo(), [&] { return Json{{"edit", edit}}; });
        });
}

auto findJson(const EditorFind& found) -> Json {
    return {{"paths", found.paths}, {"total", found.total}};
}

auto registerFind(RpcRegistry& registry, EditorSession& session) -> void {
    registry.add(
        {
            .name = "scene.find",
            .summary = "The loaded prims whose name or type holds a text, case ignored, in the stage's order: no payload is opened for it and an "
                       "instance's children aren't searched. As the Scene pane's filter finds them.",
            .params = {
                requiredField("text", RpcType::String, "text in the name or the type"),
                optionalField("limit", RpcType::Int, "most paths answered (default 2000)"),
            },
            .result = "{paths, total}: total counts every match, past the limit too",
        },
        [&session](const Json& p, RpcResponder responder) {
            if (failBusy(responder, session)) {
                return;
            }
            auto limit = p.contains("limit") ? (size_t) std::max(0, p["limit"].get<int>()) : EditorSession::filterLimit;
            responder.respond(findJson(session.stage().find(p["text"].get<std::string>(), limit)));
        });
    registry.add(
        {
            .name = "scene.filter",
            .summary = "Set the Scene pane's filter: the tree shows the prims scene.find finds and the prims above them, opened down to them. Empty "
                       "shows the whole tree. The editor record has the text and the number of matches.",
            .params = {requiredField("text", RpcType::String, "the filter, or empty")},
            .result = "{text, paths, total}",
        },
        [&session](const Json& p, RpcResponder responder) {
            session.setFilter(p["text"].get<std::string>());
            auto out = findJson(session.filterMatches());
            out["text"] = session.filter();
            responder.respond(out);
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

// `<prim> <name> <value>`: the value as JSON (`[10, 40]`, `0.5`), or as a string when it isn't JSON (`render`).
auto parseAttribute(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    std::string name;
    if (!(in >> prim >> name)) {
        return std::unexpected("needs <prim> <name> <value>");
    }
    std::string text;
    std::getline(in >> std::ws, text);
    if (text.empty()) {
        return std::unexpected("needs <prim> <name> <value>");
    }
    auto value = Json::parse(text, nullptr, false);
    if (value.is_discarded()) {
        value = text;
    }
    return Json{{"prim", prim}, {"name", name}, {"value", value}};
}

// `<prim> on|off`.
auto parseLoad(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    std::string on;
    if (!(in >> prim >> on) || (on != "on" && on != "off")) {
        return std::unexpected("needs <prim> on|off");
    }
    return Json{{"prim", prim}, {"load", on == "on"}};
}

// `[<prim> [<field>]]`.
auto parseDiscard(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    std::string field;
    Json out = Json::object();
    if (in >> prim) {
        out["prim"] = prim;
    }
    if (in >> field) {
        out["field"] = field;
    }
    return out;
}

// `<prim> <name>`.
auto parseClear(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    std::string name;
    if (!(in >> prim >> name)) {
        return std::unexpected("needs <prim> <name>");
    }
    return Json{{"prim", prim}, {"name", name}};
}

auto parseText(const std::string& args) -> std::expected<Json, std::string> {
    return Json{{"text", args}};
}

// `<prim> <set> <variant>`.
auto parseVariant(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string prim;
    std::string set;
    std::string variant;
    if (!(in >> prim >> set >> variant)) {
        return std::unexpected("needs <prim> <set> <variant>");
    }
    return Json{{"prim", prim}, {"set", set}, {"variant", variant}};
}

} // namespace

auto registerEditorMethods(RpcRegistry& registry, EditorSession& session) -> void {
    registerScene(registry, session);
    registerPrims(registry, session);
    registerFind(registry, session);
}

auto registerEditorConsoleCommands(ConsoleCommands& console) -> void {
    console.add("open", "scene.open", parsePath);
    console.add("save", "scene.save", ConsoleCommands::none);
    console.add("apply", "scene.apply", ConsoleCommands::none);
    console.add("discard", "scene.discard", parseDiscard);
    console.add("pending", "scene.pending", ConsoleCommands::none);
    console.add("autosave", "scene.autosave", parseOn);
    console.add("edit-target", "layer.setEditTarget", parseLayer);
    console.add("select", "selection.set", parsePrim);
    console.add("transform", "prim.setTransform", parseTransform);
    console.add("visible", "prim.setVisible", parseVisible);
    console.add("attr", "prim.setAttribute", parseAttribute);
    console.add("clear", "prim.clearAttribute", parseClear);
    console.add("find", "scene.find", parseText);
    console.add("filter", "scene.filter", parseText);
    console.add("variant", "prim.setVariant", parseVariant);
    console.add("load", "prim.load", parseLoad);
    console.add("undo", "edit.undo", ConsoleCommands::none);
    console.add("redo", "edit.redo", ConsoleCommands::none);
}

auto registerEditorRecords(RpcRecords& records, const EditorSession& session, const EditorViews& views) -> void {
    records.add("editor", "the editor: its scene, its edits layer and what the views open, the opinions in the edits layer not applied (pending) and those on prims the scene no longer has (stale), whether it is open, what runs on the stage's thread (busy: opening or loading, for how long) and the calls queued for it, its layers (dirty, edit target, in the layer stack or an asset an attribute edit wrote to), autosave, the selection, the Scene pane's filter and its number of matches, the history's depth, saves, and the views attached", [&session, &views](RpcResponder responder) {
        auto layers = Json::array();
        for (const auto& layer : session.stage().layers()) {
            auto pending = std::ranges::count_if(session.pending(), [&layer](const EditorPending& entry) {
                return !entry.stale && entry.layer == layer.name;
            });
            layers.push_back({
                {"name", layer.name},
                {"identifier", layer.identifier},
                {"dirty", layer.dirty},
                {"editTarget", layer.editTarget},
                {"inLayerStack", layer.inLayerStack},
                {"edits", layer.edits},
                {"depth", layer.depth},
                {"parent", layer.parent},
                {"pending", pending},
            });
        }
        auto attached = Json::array();
        for (const auto& view : views.views()) {
            attached.push_back({
                {"pid", view.pid},
                {"port", view.port},
                {"attached", view.attached},
                {"selectionsSent", view.selectionsSent},
                {"previewsSent", view.previewsSent},
                {"selectionsReceived", view.selectionsReceived},
                {"releasesReceived", view.releasesReceived},
            });
        }
        responder.respond({
            {"scene", session.sceneId()},
            {"editsLayer", session.editsLayer()},
            {"viewScene", session.viewSceneId()},
            {"pending", session.pending().size() - session.pendingStale()},
            {"stale", session.pendingStale()},
            {"open", session.stage().isOpen()},
            {"busy", session.stage().busy() ? Json(*session.stage().busy()) : Json(nullptr)},
            {"busyMs", session.stage().busyMs()},
            {"queued", session.queuedCount()},
            {"layers", layers},
            {"editTarget", session.stage().editTarget()},
            {"autosave", session.autosave()},
            {"selection", session.selection()},
            {"filter", session.filter()},
            {"filterMatches", session.filterMatches().total},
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
