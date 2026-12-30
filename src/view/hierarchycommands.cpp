#include "viewcommands.h"

#include "log.h"
#include "primquery.h"
#include "viewscene.h"

#include <nlohmann/json.hpp>

#include <expected>
#include <format>
#include <sstream>

// The hierarchy: the World's prims read a prim and a page of children at a time (view.prims.*), and the session opinions on the
// composition: variant selections (view.variant.*) and payload load rules (view.payload.*). See src/view/README.md, "The World window".

namespace {

using rpc::Json;

auto loadRuleName(LoadRule rule) -> const char* {
    switch (rule) {
        case LoadRule::All:
            return "all";
        case LoadRule::Only:
            return "only";
        case LoadRule::None:
            return "none";
    }
    return "all";
}

auto variantSetsJson(const std::vector<VariantSetState>& sets) -> Json {
    auto out = Json::array();
    for (const auto& state : sets) {
        out.push_back({{"set", state.set}, {"selected", state.selected}, {"variants", state.variants}, {"session", state.session}});
    }
    return out;
}

// A prim as view.prims.* answers it; `rules`, the session load rules in force, for its payload's state.
auto primJson(const PrimInfo& prim, bool details, const LoadRules& rules) -> Json {
    Json out = {
        {"path", prim.path},
        {"name", prim.name},
        {"type", prim.typeName},
        {"defined", prim.defined},
        {"abstract", prim.abstract},
        {"active", prim.active},
        {"instance", prim.instance},
        {"instanceProxy", prim.instanceProxy},
        {"purpose", prim.purpose ? Json(purposeName(*prim.purpose)) : Json(nullptr)},
        {"invisible", prim.invisible},
        {"hasPayload", prim.hasPayload},
        {"payloadLoaded", prim.payloadLoaded},
        {"children", prim.childCount},
        {"variantSets", variantSetsJson(prim.variantSets)},
    };
    if (prim.hasPayload) {
        out["payloadState"] = payloadStateName(payloadState(prim, rules));
        out["loadRulesApply"] = prim.loadRulesApply;
    }
    if (prim.lodRoot) {
        out["lodRoot"] = {{"streams", prim.lodStreams}, {"levels", prim.lodLevelCount}};
    }
    if (prim.lodLevel) {
        out["lodLevel"] = {{"linked", prim.lodLevelLinked}};
    }
    if (prim.pointInstancer) {
        out["instancerPoints"] = prim.instancerPoints;
    }
    if (prim.light) {
        out["light"] = true;
    }
    if (!details) {
        return out;
    }
    if (prim.payload) {
        out["payload"] = {{"assets", prim.payload->assetIds}, {"loaded", prim.payload->loaded}, {"pending", prim.payload->pending}, {"failed", prim.payload->failed}};
    }
    out["meshAsset"] = prim.meshAsset;
    out["materialAsset"] = prim.materialAsset;
    out["boundMaterial"] = prim.boundMaterial;
    out["pointCount"] = prim.pointCount;
    out["messages"] = prim.messages;
    out["xformable"] = prim.xformable;
    out["resetsXformStack"] = prim.resetsXformStack;
    auto matrix = [](const glm::dmat4& m) {
        auto values = Json::array();
        for (int column = 0; column < 4; column++) {
            for (int row = 0; row < 4; row++) {
                values.push_back(m[column][row]);
            }
        }
        return values;
    };
    out["localTransform"] = matrix(prim.localTransform);
    out["worldTransform"] = matrix(prim.worldTransform);
    out["visible"] = prim.visible;
    out["effectivePurpose"] = purposeName(prim.effectivePurpose);
    out["ownBinding"] = prim.ownBinding ? Json{{"target", prim.ownBinding->targetPath}, {"material", prim.ownBinding->materialAsset}, {"strongerThanDescendants", prim.ownBinding->strongerThanDescendants}} : Json(nullptr);
    out["strongBinding"] = prim.strongBinding;
    if (!prim.materialInputs.empty()) {
        auto inputs = Json::object();
        for (const auto& [name, value] : prim.materialInputs) {
            inputs[name] = value;
        }
        out["materialInputs"] = inputs;
    }
    if (prim.lightInputs) {
        const auto& l = *prim.lightInputs;
        out["lightInputs"] = {
            {"shape", lightShapeName(l.shape)},
            {"color", {l.color.x, l.color.y, l.color.z}},
            {"intensity", l.intensity},
            {"exposure", l.exposure},
            {"normalize", l.normalize},
            {"angle", l.angle},
            {"radius", l.radius},
            {"treatAsPoint", l.treatAsPoint},
            {"shaped", l.shaped},
            {"shadowEnable", l.shadowEnable},
            {"shadowColor", {l.shadowColor.x, l.shadowColor.y, l.shadowColor.z}},
            {"texture", l.texture},
            {"ignoredInputs", l.ignoredInputs},
        };
    }
    if (prim.lodRoot) {
        auto heuristics = Json::array();
        for (const auto& heuristic : prim.lodHeuristics) {
            heuristics.push_back({{"type", heuristic.type}, {"path", heuristic.path}, {"thresholds", heuristic.thresholds}, {"usable", heuristic.usable()}});
        }
        out["lod"] = {
            {"levels", prim.lodLevelNames},
            {"default", prim.lodDefault},
            {"loaded", prim.lodLoaded},
            {"desired", prim.lodDesired ? Json(*prim.lodDesired) : Json(nullptr)},
            {"drawn", prim.lodDrawn ? Json(*prim.lodDrawn) : Json(nullptr)},
            {"heuristics", heuristics},
        };
    }
    if (prim.pointInstancer) {
        auto prototypes = Json::array();
        for (const auto& [path, points] : prim.instancerPrototypes) {
            prototypes.push_back({{"path", path}, {"points", points}});
        }
        out["instancer"] = {{"prototypes", prototypes}, {"visible", prim.instancerVisible}};
    }
    if (prim.prototypeIndex >= 0) {
        out["prototype"] = {{"index", prim.prototypeIndex}, {"source", prim.prototypeSource}};
    }
    return out;
}

// What the view draws at or under a prim: its world bounds in metres, the drawn prims and instances, and the assets they use.
auto drawnJson(const ViewScene& scene, const std::string& path) -> Json {
    auto bounds = scene.bounds(path);
    auto count = scene.drawnUnder(path);
    Json out = {{"prims", count.prims}, {"instances", count.instances}, {"assets", scene.assetsUnder(path).size()}};
    if (bounds.valid()) {
        out["bounds"] = {{"min", {bounds.min.x, bounds.min.y, bounds.min.z}}, {"max", {bounds.max.x, bounds.max.y, bounds.max.z}}};
    }
    return out;
}

auto answerJson(const PrimQueryAnswer& answer, const LoadRules& rules) -> Json {
    auto children = Json::array();
    for (const auto& child : answer.children) {
        children.push_back(primJson(child, false, rules));
    }
    return {{"prim", primJson(answer.prim, true, rules)}, {"offset", answer.childOffset}, {"childPage", children}};
}

// The answer in a line, for the log: what a script's `prim` and `prims` show (as `pick` logs what it picked).
auto summary(const PrimQueryAnswer& answer, const LoadRules& rules) -> std::string {
    const auto& prim = answer.prim;
    std::string text = std::format("{}: {}{}, {} children", prim.path, prim.typeName.empty() ? std::string("(no type)") : prim.typeName, prim.instance ? " instance" : (prim.instanceProxy ? " instance proxy" : ""), prim.childCount);
    for (const auto& state : prim.variantSets) {
        text += std::format(", {}={}{}", state.set, state.selected.empty() ? std::string("(none)") : state.selected, state.session ? " (session)" : "");
    }
    if (prim.hasPayload) {
        text += std::format(", payload {}", payloadStateName(payloadState(prim, rules)));
    }
    if (!answer.children.empty()) {
        text += std::format("; children {}..{}:", answer.childOffset, answer.childOffset + answer.children.size());
        for (const auto& child : answer.children) {
            text += " " + child.name;
        }
    }
    return text;
}

auto sessionOpinionsJson(const ViewScene& scene) -> Json {
    auto variants = Json::array();
    for (const auto& [path, sets] : scene.sessionVariants()) {
        for (const auto& [set, variant] : sets) {
            variants.push_back({{"path", path}, {"set", set}, {"variant", variant}});
        }
    }
    auto rules = Json::array();
    for (const auto& [path, rule] : scene.loadRules().rules) {
        rules.push_back({{"path", path}, {"rule", loadRuleName(rule)}});
    }
    return {
        {"variantSelections", variants},
        {"loadRules", rules},
        {"loadPolicy", scene.loadRules().policy == LoadPolicy::LoadAll ? "all" : "none"},
    };
}

// The prims a variant or payload method names: `paths`, else `path`; empty when neither is given.
auto pathsOf(const Json& p) -> std::vector<std::string> {
    std::vector<std::string> paths;
    if (p.contains("paths") && p["paths"].is_array()) {
        for (const auto& path : p["paths"]) {
            if (path.is_string()) {
                paths.push_back(path.get<std::string>());
            }
        }
    } else if (p.contains("path") && p["path"].is_string()) {
        paths.push_back(p["path"].get<std::string>());
    }
    return paths;
}

// `prim <path>` and `prims <path> [offset] [count]`.
auto parsePrimPath(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string path;
    in >> path;
    if (path.empty()) {
        return std::unexpected(std::string("expected '<prim path>'"));
    }
    return Json{{"path", path}};
}

auto parseChildren(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string path;
    uint32_t offset = 0;
    uint32_t count = 100;
    in >> path;
    if (path.empty()) {
        return std::unexpected(std::string("expected '<prim path> [offset] [count]'"));
    }
    if (in >> offset) {
        in >> count;
    }
    return Json{{"path", path}, {"offset", offset}, {"count", count}};
}

// `variant <path> <set> <variant>`.
auto parseVariant(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string path;
    std::string set;
    std::string variant;
    in >> path >> set >> variant;
    if (variant.empty()) {
        return std::unexpected(std::format("expected '<prim path> <set> <variant>', got '{}'", args));
    }
    return Json{{"path", path}, {"set", set}, {"variant", variant}};
}

// `variant-reset [<path> <set>]`: nothing resets every selection.
auto parseVariantReset(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string path;
    std::string set;
    in >> path >> set;
    if (path.empty()) {
        return Json::object();
    }
    if (set.empty()) {
        return std::unexpected(std::format("expected '<prim path> <set>' or nothing, got '{}'", args));
    }
    return Json{{"path", path}, {"set", set}};
}

// `load <path> [only]`.
auto parseLoad(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string path;
    std::string mode;
    in >> path >> mode;
    if (path.empty() || (!mode.empty() && mode != "only")) {
        return std::unexpected(std::format("expected '<prim path> [only]', got '{}'", args));
    }
    return Json{{"path", path}, {"only", mode == "only"}};
}

// `load-reset [<path>]`: nothing resets every rule.
auto parseLoadReset(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string path;
    in >> path;
    if (path.empty()) {
        return Json::object();
    }
    return Json{{"path", path}};
}

// `load-policy all|none`.
auto parseLoadPolicy(const std::string& args) -> std::expected<Json, std::string> {
    if (args != "all" && args != "none") {
        return std::unexpected(std::format("expected 'all' or 'none', got '{}'", args));
    }
    return Json{{"load", args}};
}

} // namespace

auto registerHierarchyCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewContext& view) -> void {
    registry.add(
        {
            .name = "view.prims.get",
            .summary = "A prim of the World by its full path (instances expanded): its type, state, variant sets, payload, transforms, visibility and purpose in force, binding, material inputs, light, LOD state, instancer prototypes, assets, what the composer reported for it and what the view draws under it, with a page of its children. Answers after the scene thread's next update.",
            .params = {
                requiredField("path", RpcType::String, "the prim's full path; / for the root"),
                optionalField("offset", RpcType::Int, "the first child of the page (default 0)"),
                optionalField("count", RpcType::Int, "children in the page (default 100; 0 for none)"),
            },
            .result = "{prim, offset, childPage}",
            .reads = true,
        },
        [&view](const Json& p, RpcResponder responder) {
            PrimQuery query;
            query.path = p["path"].get<std::string>();
            query.details = true;
            query.childOffset = p.value("offset", 0U);
            query.childCount = p.value("count", 100U);
            auto path = query.path;
            view.scene.queryPrim(std::move(query), [&view, responder, path](const PrimQueryAnswer& answer) mutable {
                if (!answer.found) {
                    responder.fail(rpc::appError, std::format("no prim at {}", path));
                    return;
                }
                const auto& rules = view.scene.loadRules();
                LOG_EVENT("Engine", "PrimQueried", answer.prim.path).text(summary(answer, rules)).field("prim", answer.prim.path);
                auto json = answerJson(answer, rules);
                json["prim"]["drawn"] = drawnJson(view.scene, answer.prim.path);
                responder.respond(json);
            });
        });
    registry.add(
        {
            .name = "view.prims.children",
            .summary = "A page of a prim's children (instances expanded, LOD levels stepped into), each with its type, state and child count.",
            .params = {
                requiredField("path", RpcType::String, "the parent's full path; / for the root prims"),
                optionalField("offset", RpcType::Int, "the first child (default 0)"),
                optionalField("count", RpcType::Int, "children (default 100)"),
            },
            .result = "{path, children, offset, childPage}",
            .reads = true,
        },
        [&view](const Json& p, RpcResponder responder) {
            PrimQuery query;
            query.path = p["path"].get<std::string>();
            query.childOffset = p.value("offset", 0U);
            query.childCount = p.value("count", 100U);
            auto path = query.path;
            view.scene.queryPrim(std::move(query), [&view, responder, path](const PrimQueryAnswer& answer) mutable {
                if (!answer.found) {
                    responder.fail(rpc::appError, std::format("no prim at {}", path));
                    return;
                }
                const auto& rules = view.scene.loadRules();
                auto children = Json::array();
                for (const auto& child : answer.children) {
                    children.push_back(primJson(child, false, rules));
                }
                LOG_EVENT("Engine", "PrimQueried", answer.prim.path).text(summary(answer, rules)).field("prim", answer.prim.path);
                responder.respond({{"path", answer.prim.path}, {"children", answer.prim.childCount}, {"offset", answer.childOffset}, {"childPage", children}});
            });
        });
    registry.add(
        {
            .name = "view.variant.set",
            .summary = "Select a variant for prims' variant set, as a session layer's selection would: the strongest, kept until the view closes, never saved. Answers once the scene is ready again.",
            .params = {
                optionalField("path", RpcType::String, "a prim's full path"),
                optionalField("paths", RpcType::Array, "several prims' full paths, in place of path"),
                requiredField("set", RpcType::String, "the variant set"),
                requiredField("variant", RpcType::String, "the variant"),
            },
            .result = "{selections}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto paths = pathsOf(p);
            if (paths.empty()) {
                responder.fail(rpc::invalidParams, "expected path or paths");
                return;
            }
            for (const auto& path : paths) {
                view.scene.setVariantSelection(path, p["set"].get<std::string>(), p["variant"].get<std::string>());
            }
            view.readyWaiters.push_back({.responder = std::move(responder), .result = {{"selections", paths.size()}}});
        });
    registry.add(
        {
            .name = "view.variant.reset",
            .summary = "Drop session variant selections, so the set selects as authored; with neither path nor paths, every one. Answers once the scene is ready again.",
            .params = {
                optionalField("path", RpcType::String, "a prim's full path"),
                optionalField("paths", RpcType::Array, "several prims' full paths, in place of path"),
                optionalField("set", RpcType::String, "the variant set (with path or paths)"),
            },
            .result = "{}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto paths = pathsOf(p);
            auto set = p.value("set", std::string());
            if (!paths.empty() && set.empty()) {
                responder.fail(rpc::invalidParams, "expected a set with the path");
                return;
            }
            if (paths.empty()) {
                view.scene.resetVariantSelection({}, {});
            }
            for (const auto& path : paths) {
                view.scene.resetVariantSelection(path, set);
            }
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });
    registry.add(
        {
            .name = "view.payload.load",
            .summary = "Load the payloads at and under prims (a load rule All each), or with only each prim's own (Only), as UsdStage::Load does; LOD levels' payloads stay residency's. Answers once the scene is ready again.",
            .params = {
                optionalField("path", RpcType::String, "a prim's full path"),
                optionalField("paths", RpcType::Array, "several prims' full paths, in place of path"),
                optionalField("only", RpcType::Bool, "the prims' own payloads, not their descendants'"),
            },
            .result = "{rules}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto paths = pathsOf(p);
            if (paths.empty()) {
                responder.fail(rpc::invalidParams, "expected path or paths");
                return;
            }
            for (const auto& path : paths) {
                view.scene.setLoadRule(path, p.value("only", false) ? LoadRule::Only : LoadRule::All);
            }
            view.readyWaiters.push_back({.responder = std::move(responder), .result = {{"rules", paths.size()}}});
        });
    registry.add(
        {
            .name = "view.payload.unload",
            .summary = "Unload the payloads at and under prims (a load rule None each), as UsdStage::Unload does. Answers once the scene is ready again.",
            .params = {
                optionalField("path", RpcType::String, "a prim's full path"),
                optionalField("paths", RpcType::Array, "several prims' full paths, in place of path"),
            },
            .result = "{rules}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto paths = pathsOf(p);
            if (paths.empty()) {
                responder.fail(rpc::invalidParams, "expected path or paths");
                return;
            }
            for (const auto& path : paths) {
                view.scene.setLoadRule(path, LoadRule::None);
            }
            view.readyWaiters.push_back({.responder = std::move(responder), .result = {{"rules", paths.size()}}});
        });
    registry.add(
        {
            .name = "view.payload.reset",
            .summary = "Drop prims' load rules; with neither path nor paths, every rule (the open policy stays). Answers once the scene is ready again.",
            .params = {
                optionalField("path", RpcType::String, "a prim's full path"),
                optionalField("paths", RpcType::Array, "several prims' full paths, in place of path"),
            },
            .result = "{}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto paths = pathsOf(p);
            if (paths.empty()) {
                view.scene.resetLoadRule({});
            }
            for (const auto& path : paths) {
                view.scene.resetLoadRule(path);
            }
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });
    registry.add(
        {
            .name = "view.payload.policy",
            .summary = "Whether payloads no load rule covers load (all, as UsdStage::LoadAll) or not (none, as LoadNone and --unloaded). Held across scenes opened. Answers once the scene is ready again.",
            .params = {
                requiredField("load", RpcType::String, "all or none"),
            },
            .result = "{}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto load = p["load"].get<std::string>();
            if (load != "all" && load != "none") {
                responder.fail(rpc::invalidParams, "expected load all or none");
                return;
            }
            view.scene.setLoadPolicy(load == "all" ? LoadPolicy::LoadAll : LoadPolicy::LoadNone);
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });

    console.add("prim", "view.prims.get", parsePrimPath);
    console.add("prims", "view.prims.children", parseChildren);
    console.add("variant", "view.variant.set", parseVariant);
    console.add("variant-reset", "view.variant.reset", parseVariantReset);
    console.add("load", "view.payload.load", parseLoad);
    console.add("unload", "view.payload.unload", parsePrimPath);
    console.add("load-reset", "view.payload.reset", parseLoadReset);
    console.add("load-policy", "view.payload.policy", parseLoadPolicy);

    records.add("sessionopinions", "the session opinions on the composition the view holds: variant selections, payload load rules and the open policy", [&view](RpcResponder responder) {
        responder.respond(sessionOpinionsJson(view.scene));
    });
}
