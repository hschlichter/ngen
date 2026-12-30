#include "framepacing.h"
#include "viewcommands.h"
#include "viewnotices.h"

#include "assetclient.h"
#include "assetid.h"
#include "camera.h"
#include "log.h"
#include "materialjson.h"
#include "renderthread.h"
#include "renderworld.h"
#include "viewpicking.h"
#include "viewscene.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <expected>
#include <format>
#include <map>
#include <sstream>

// The scene's commands: selection, picking, a prim's transform, purposes, readiness, repacking and the assets drawn; and the records of the
// scene, the scene thread and the GPU scene's flow, what drawing reached (instancers, variants, payloads) and the assets asked for.

namespace {

using rpc::Json;

auto parsePrim(const std::string& args) -> std::expected<Json, std::string> {
    return Json{{"prim", args}};
}

auto parseTranslate(const std::string& args) -> std::expected<Json, std::string> {
    auto space = args.find(' ');
    glm::vec3 offset(0.0f);
    bool parsed = space != std::string::npos && std::sscanf(args.c_str() + space + 1, "%f,%f,%f", &offset.x, &offset.y, &offset.z) == 3;
    if (!parsed) {
        return std::unexpected(std::format("expected '/prim dx,dy,dz', got '{}'", args));
    }
    return Json{{"prim", args.substr(0, space)}, {"offset", Json(offset)}};
}

auto parsePick(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    int x = -1;
    int y = -1;
    if (!(in >> x >> y) || x < 0 || y < 0) {
        return std::unexpected(std::format("expected '<x> <y>' in framebuffer pixels, got '{}'", args));
    }
    return Json{{"x", x}, {"y", y}};
}

auto parseSceneOpen(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string scene;
    std::string camera;
    in >> scene >> camera;
    if (scene.empty()) {
        return std::unexpected(std::string("expected the scene's path, relative to the asset server's directory, and a camera it authors if wanted"));
    }
    if (camera.empty()) {
        return Json{{"scene", scene}};
    }
    return Json{{"scene", scene}, {"camera", camera}};
}

auto parseRepack(const std::string& args) -> std::expected<Json, std::string> {
    if (args == "scene") {
        return Json{{"scene", true}};
    }
    std::istringstream in(args);
    Json ids = Json::array();
    std::string id;
    while (in >> id) {
        ids.push_back(id);
    }
    if (ids.empty()) {
        return std::unexpected(std::format("expected 'scene' or asset ids, got '{}'", args));
    }
    return Json{{"ids", ids}};
}

auto parseGoToAsset(const std::string& args) -> std::expected<Json, std::string> {
    std::istringstream in(args);
    std::string id;
    std::string mode;
    in >> id >> mode;
    if (id.empty() || (!mode.empty() && mode != "all")) {
        return std::unexpected(std::format("expected '<asset id> [all]', got '{}'", args));
    }
    return Json{{"id", id}, {"all", mode == "all"}};
}

auto parsePurposes(const std::string& args) -> std::expected<Json, std::string> {
    Json params = Json::object();
    for (const auto& [key, value] : ConsoleCommands::items(args)) {
        if ((key != "guide" && key != "proxy") || (value != "on" && value != "off")) {
            return std::unexpected(std::format("expected guide=on|off,proxy=on|off, got '{}={}'", key, value));
        }
        params[key] = value == "on";
    }
    return params;
}

auto cameraModesJson(const CameraModesState& modes) -> Json {
    Json ground = nullptr;
    if (modes.ground) {
        ground = {{"point", Json(*modes.ground)}, {"prim", modes.groundPrim}};
    }
    return {
        {"follow",
         {{"ground", ground},
          {"tested", {{"chunks", modes.groundChunks}, {"instances", modes.groundInstances}, {"triangles", modes.groundTriangles}, {"ms", modes.groundMs}}}}},
        {"orbit", modes.orbiting ? Json{{"pivot", Json(modes.pivot)}, {"picked", modes.pivotPicked}} : Json(nullptr)},
    };
}

auto statusRecord(const ViewContext& view) -> Json {
    Json status = {
        {"frame", view.frameCounter},
        {"scene", view.scene.sceneId()},
        {"selected", view.selectedPath},
        {"camera", {{"position", Json(view.cam.position)}, {"yaw", view.cam.yaw}, {"pitch", view.cam.pitch}, {"speed", view.cam.speed}}},
        {"cameraModes", cameraModesJson(view.cameraModes)},
        {"framing", view.autoFrame},
        {"startCamera", view.startCamera},
    };
    status["host"] = view.hosted != nullptr ? hostStatusJson(*view.hosted) : Json(nullptr);
    status["pacing"] = view.pacing != nullptr ? view.pacing->record(false) : Json(nullptr);
    return status;
}

auto sceneThreadRecord(const ViewContext& view) -> Json {
    const auto& t = view.scene.threadStats();
    const auto& r = view.readiness;
    auto [posted, applied] = view.scene.requestCounts();
    return {
        {"requests", {{"posted", posted}, {"applied", applied}}},
        {"updates", t.updates},
        {"compose",
         {{"count", t.composes},
          {"lastMs", t.lastComposeMs},
          {"needed", t.composeNeeded},
          {"last",
           {{"ms", t.lastComposeCallMs},
            {"stageMs", t.composeStageMs},
            {"resolveMs", t.composeResolveMs},
            {"finishMs", t.composeFinishMs},
            {"prototypesComposed", t.prototypesComposed},
            {"levelsComposed", t.levelsComposed},
            {"contentsReached", t.contentsReached},
            {"invalidated", t.contentsInvalidated},
            {"allDropped", t.allDropped}}},
          {"held", {{"prototypes", t.prototypesHeld}, {"levels", t.levelsHeld}}}}},
        {"placement",
         {{"passes", t.places},
          {"needed", t.placeNeeded},
          {"placements", t.placements},
          {"drawn", t.placementsDrawn},
          {"walksBuilt", t.walksBuilt},
          {"walksKept", t.walksKept},
          {"lodGroups", t.lodGroups},
          {"last", {{"ms", t.lastPlaceMs}, {"built", t.placementsBuilt}, {"instancesAdded", t.instancesAdded}, {"instancesRemoved", t.instancesRemoved}, {"instancesUpdated", t.instancesUpdated}, {"lodGroupsChanged", t.lodGroupsChanged}}}}},
        {"publishMs", t.publishMs},
        {"assetsReceived", t.assetsReceived},
        {"inFlight", {{"layers", t.inFlightLayers}, {"meshes", t.inFlightMeshes}, {"materials", t.inFlightMaterials}, {"textures", t.inFlightTextures}, {"other", t.inFlightOther}}},
        {"held", {{"layerPacks", t.layerPacks}, {"meshPacks", t.meshPacks}, {"materialPacks", t.materialPacks}, {"texturePacks", t.texturePacks}, {"failed", t.failedAssets}}},
        {"library", {{"meshes", t.meshEntries}, {"materials", t.materialEntries}, {"textures", t.textureEntries}}},
        {"unloaded",
         {{"levels", t.releasedLevels},
          {"contents", t.releasedContents},
          {"meshPacks", t.releasedMeshes},
          {"meshBytes", t.releasedMeshBytes}}},
        {"sinceOpenMs", t.sinceOpenMs},
        {"idle", view.scene.idle()},
        {"renderThreadDrawn", view.renderThread.sceneDrawn()},
        {"ready", r.ready},
        {"everReady", r.everReady},
        {"scriptHeld", view.script.held},
        {"scriptFrame", view.script.frame},
        {"loading", {{"frames", r.loadingFrames}, {"longestFrameMs", r.longestLoadingFrameMs}}},
        {"lastReady", {{"frame", r.lastReadyFrame}, {"ms", r.lastReadyMs}, {"loadFrames", r.lastLoadFrames}, {"longestFrameMs", r.lastLoadLongestMs}}},
    };
}

auto poolUseJson(const RenderDebugPoolUse& use) -> Json {
    return {{"limit", use.limit}, {"capacity", use.capacity}, {"used", use.used}};
}

auto gpuSceneRecord(const ViewContext& view) -> Json {
    auto s = view.renderThread.latestSceneGpuStats();
    const auto& u = s.uploads;
    const auto& p = s.geometryPool;
    auto heaps = Json::array();
    for (const auto& heap : s.heaps) {
        heaps.push_back({{"size", heap.size}, {"budget", heap.budget}, {"usage", heap.usage}, {"allocated", heap.allocated}, {"deviceLocal", heap.deviceLocal}});
    }
    // The GPU tables' growths: capacity and use in each table's unit, a growth in flight, what waits for one.
    auto growth = Json::array();
    for (const auto& g : s.growth) {
        growth.push_back({
            {"name", g.name},
            {"capacity", g.capacity},
            {"used", g.used},
            {"growing", g.growing},
            {"growingMs", g.growingMs},
            {"waiting", g.waiting},
            {"grownAhead", g.grownAhead},
            {"grownNow", g.grownNow},
            {"waits", g.waits},
            {"lastWaitMs", g.lastWaitMs},
        });
    }
    return {
        {"frame", s.frame},
        {"sceneChanges", {{"submitted", s.sceneChangesSubmitted}, {"drawn", s.sceneChangesDrawn}}},
        {"gpuIdle", s.gpuIdle},
        {"tables", {{"instanceSlots", s.instanceSlots}, {"meshes", s.meshes}, {"materials", s.materials}, {"textures", s.textures}}},
        {"uploads",
         {{"queued", u.queued},
          {"queuedBytes", u.queuedBytes},
          {"budget", u.budget},
          {"last", {{"uploads", u.lastUploads}, {"bytes", u.lastBytes}, {"frame", u.lastFrame}}},
          {"totalBytes", u.totalBytes},
          {"texturesWaitingSlot", u.texturesWaitingSlot},
          {"lastInstanceUpload", {{"records", u.instanceRecords}, {"regions", u.instanceRegions}}}}},
        {"geometryPool",
         {{"limitBytes", p.limitBytes},
          {"vertices", poolUseJson(p.vertices)},
          {"meshlets", poolUseJson(p.meshlets)},
          {"meshletVertices", poolUseJson(p.meshletVertices)},
          {"meshletTriangles", poolUseJson(p.meshletTriangles)},
          {"waitingMeshes", p.waitingMeshes},
          {"waitingBytes", p.waitingBytes}}},
        {"frameCommands",
         {{"draws", s.frameCommands.draws},
          {"dispatches", s.frameCommands.dispatches},
          {"barriers", s.frameCommands.barriers},
          {"pipelineBinds", s.frameCommands.pipelineBinds},
          {"indirectDraws", s.frameCommands.indirectDraws},
          {"copies", s.frameCommands.copies},
          {"primitives", s.frameCommands.primitives}}},
        {"heaps", heaps},
        {"growth", growth},
    };
}

// The scene's sky: its dome light as authored, its image, and what the renderer lights with (the irradiance's coefficients, and the light
// arriving at a surface facing straight up and straight down, as the lighting pass reflects it: E / π).
auto environmentRecord(const ViewContext& view) -> Json {
    const auto& environment = view.scene.snapshot().environment;
    if (!environment) {
        return {{"dome", nullptr}, {"drawn", false}};
    }
    auto vec = [](const glm::vec3& v) {
        return Json::array({v.x, v.y, v.z});
    };
    auto gpu = view.renderThread.latestSceneGpuStats();
    Json out = {
        {"dome", environment->prim},
        {"texture", environment->texture},
        {"textureFormat", environment->textureFormat},
        {"poleAxis", environment->poleAxis},
        {"color", vec(environment->color)},
        {"intensity", environment->intensity},
        {"exposure", environment->exposure},
        {"imageHeld", environment->imageHeld},
        {"reflectionAsset", environment->reflectionAsset},
        {"reflectionSize", Json::array({environment->reflectionWidth, environment->reflectionHeight})},
        {"reflectionLevels", environment->reflectionLevels},
        {"reflections", gpu.skyReflections},
        {"size", Json::array({environment->width, environment->height})},
        {"domesIgnored", environment->domesIgnored},
        {"drawn", gpu.skyDrawn},
    };
    if (environment->placed) {
        const auto& placed = *environment->placed;
        auto coefficients = Json::array();
        for (const auto& c : placed.irradiance) {
            coefficients.push_back(vec(c));
        }
        // The irradiance at a world direction, through the image's frame (packedtexture.h's basis), as the lighting pass evaluates it.
        auto reflected = [&placed](const glm::vec3& worldNormal) {
            auto n = glm::normalize(placed.toImage * worldNormal);
            std::array<float, 9> basis = {0.282095f,
                                          0.488603f * n.y,
                                          0.488603f * n.z,
                                          0.488603f * n.x,
                                          1.092548f * n.x * n.y,
                                          1.092548f * n.y * n.z,
                                          0.315392f * ((3.0f * n.z * n.z) - 1.0f),
                                          1.092548f * n.x * n.z,
                                          0.546274f * ((n.x * n.x) - (n.y * n.y))};
            glm::vec3 e(0.0f);
            for (size_t i = 0; i < basis.size(); i++) {
                e += placed.irradiance[i] * basis[i];
            }
            return glm::max(e, glm::vec3(0.0f)) * placed.radiance / glm::pi<float>();
        };
        auto up = view.scene.worldUp();
        out["radiance"] = vec(placed.radiance);
        out["irradiance"] = coefficients;
        out["lightUp"] = vec(reflected(up));
        out["lightDown"] = vec(reflected(-up));
    }
    return out;
}

auto sceneRecord(const ViewContext& view) -> Json {
    const auto& snapshot = view.scene.snapshot();
    auto lodLevels = Json::object();
    for (const auto& [root, level] : *snapshot.lodLevels) {
        lodLevels[root] = level;
    }
    return {
        {"scene", view.scene.sceneId()},
        {"layerStack", *snapshot.layerStack},
        {"upAxis", snapshot.upAxis},
        {"metersPerUnit", snapshot.metersPerUnit},
        {"up", Json(view.scene.worldUp())},
        {"prims", snapshot.prims},
        {"prototypes", snapshot.prototypes},
        {"meshInstances", std::ranges::count_if(view.scene.renderWorld().meshInstances, [](const RenderMeshInstance& instance) { return instance.alive; })},
        {"instancers", view.scene.instancers().size()},
        {"instancerPoints", std::ranges::fold_left(view.scene.instancers(), (uint64_t) 0, [](uint64_t sum, const SceneInstancer& instancer) { return sum + instancer.points; })},
        {"primsWithVariants", view.scene.variantPrims().size()},
        {"lights", view.scene.renderWorld().lights.size()},
        {"lodLevels", lodLevels},
    };
}

auto payloadsRecord(const ViewContext& view) -> Json {
    auto placements = Json::array();
    size_t loaded = 0;
    size_t withoutBounds = 0;
    for (const auto& payload : view.scene.payloads()) {
        auto bounds = Json(nullptr);
        if (payload.worldBounds) {
            bounds = {{"min", Json(payload.worldBounds->min)}, {"max", Json(payload.worldBounds->max)}};
        } else {
            withoutBounds++;
        }
        if (payload.loaded) {
            loaded++;
        }
        placements.push_back({{"path", payload.path}, {"assets", payload.assetIds}, {"loaded", payload.loaded}, {"worldBounds", bounds}});
    }
    return {{"count", placements.size()}, {"loaded", loaded}, {"withoutBounds", withoutBounds}, {"placements", placements}};
}

auto instancersRecord(const ViewContext& view) -> Json {
    auto instancers = Json::array();
    uint64_t points = 0;
    uint64_t visible = 0;
    uint64_t primsDrawn = 0;
    for (const auto& instancer : view.scene.instancers()) {
        points += instancer.points;
        visible += instancer.visiblePoints;
        primsDrawn += instancer.primsDrawn;
        instancers.push_back({{"path", instancer.path}, {"points", instancer.points}, {"visiblePoints", instancer.visiblePoints}, {"prototypes", instancer.prototypes}, {"primsDrawn", instancer.primsDrawn}});
    }
    return {{"count", instancers.size()}, {"points", points}, {"visiblePoints", visible}, {"primsDrawn", primsDrawn}, {"instancers", instancers}};
}

auto variantsRecord(const ViewContext& view) -> Json {
    auto prims = Json::array();
    std::map<std::string, std::map<std::string, uint64_t>> bySet;
    for (const auto& prim : view.scene.variantPrims()) {
        auto selections = Json::object();
        auto authored = Json::object();
        auto session = Json::array();
        for (const auto& state : prim.sets) {
            selections[state.set] = state.selected;
            authored[state.set] = state.variants;
            if (state.session) {
                session.push_back(state.set);
            }
            bySet[state.set][state.selected]++;
        }
        prims.push_back({{"path", prim.path}, {"selections", selections}, {"variants", authored}, {"session", session}});
    }
    auto sets = Json::object();
    for (const auto& [set, variants] : bySet) {
        auto counts = Json::object();
        for (const auto& [variant, count] : variants) {
            counts[variant.empty() ? "(none)" : variant] = count;
        }
        sets[set] = counts;
    }
    return {{"count", prims.size()}, {"sets", sets}, {"prims", prims}};
}

auto describeMaterial(const std::string& id, const MaterialPack& pack) -> Json {
    static const auto defaults = materialPackJson<Json>(previewSurfaceDefaults()).at("inputs");
    auto out = materialPackJson<Json>(pack);
    auto& missing = out["defaults"] = Json::object();
    for (const auto& [name, value] : defaults.items()) {
        if (usesSurfaceDefault(pack, name)) {
            missing[name] = value;
            missing[name]["state"] = "default";
        }
    }
    out["asset"] = id;
    for (const auto& input : pack.inputs) {
        out["inputs"][input.source.name]["state"] = materialInputState(pack, input);
    }
    return out;
}

auto describeInstance(const std::string& key, const MaterialInstance& instance, const SceneMaterialPacks& packs) -> Json {
    auto asset = key.substr(0, key.find('?'));
    auto out = describeMaterial(asset, *instance.pack);
    if (auto pack = packs.find(asset); pack != packs.end() && pack->second != instance.pack) {
        auto authored = materialPackJson<Json>(*pack->second);
        auto addSource = [](Json& field, const Json& original) {
            if (field.contains("interface") && original.contains("value")) {
                field["authoredValue"] = original["value"];
            }
        };
        for (auto& [name, field] : out["inputs"].items()) {
            auto& original = authored["inputs"][name];
            addSource(field, original);
            if (field.contains("parameters")) {
                for (auto& [parameter, value] : field["parameters"].items()) {
                    addSource(value, original["parameters"][parameter]);
                }
            }
        }
    }
    out["key"] = key;
    out["prims"] = instance.prims;
    auto fallbacks = Json::array();
    for (const auto& [prim, sets] : instance.uvFallbacks) {
        for (const auto& set : sets) {
            fallbacks.push_back({{"prim", prim}, {"requested", set.requested}, {"packed", set.packed}});
        }
    }
    out["uvFallbacks"] = std::move(fallbacks);
    return out;
}

auto assetsRecord(const ViewContext& view) -> Json {
    auto stats = view.assets.stats();
    auto assets = Json::array();
    for (const auto& entry : view.assets.log()) {
        const char* state = entry.state == AssetLogState::Received ? "received" : (entry.state == AssetLogState::Failed ? "failed" : "inFlight");
        auto total = entry.doneMs >= 0 && entry.requestedMs >= 0 ? entry.doneMs - entry.requestedMs : -1.0;
        assets.push_back({
            {"id", entry.id},
            {"state", state},
            {"packed", entry.packed},
            {"hash", entry.hash},
            {"bytes", entry.bytes},
            {"requests", entry.requests},
            {"requestedMs", entry.requestedMs},
            {"firstDataMs", entry.firstDataMs},
            {"doneMs", entry.doneMs},
            {"totalMs", total},
            {"serverMs", entry.serverMs},
            {"errors", entry.errors},
            {"stale", entry.stale},
            {"changes", entry.changes},
        });
    }
    return {
        {"requested", stats.requested},
        {"received", stats.received},
        {"packed", stats.packed},
        {"cached", stats.cached},
        {"failed", stats.failed},
        {"inFlight", stats.inFlight()},
        {"bytes", stats.bytes},
        {"assets", assets},
    };
}

} // namespace

auto registerSceneCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewContext& view) -> void {
    registry.add(
        {
            .name = "view.select",
            .summary = "Select a prim by its full path (instances expanded), as clicking it does or the World window: a drawn prim, or one with something drawn under it. An empty path deselects. The selection isn't told to those subscribed to view.selection.changed: the caller set it.",
            .params = {
                requiredField("prim", RpcType::String, "prim path, or empty"),
                optionalField("ifDrawn", RpcType::Bool, "a prim with nothing drawn at or under it deselects instead of failing"),
            },
            .result = "{prim}: what the view selected",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            if (!path.empty() && !view.scene.transform(path) && !view.scene.bounds(path).valid()) {
                if (!p.value("ifDrawn", false)) {
                    responder.fail(rpc::appError, std::format("nothing is drawn at or under '{}'", path));
                    return;
                }
                path.clear();
            }
            view.selectedPath = path;
            view.notices.selectedByCall(path);
            responder.respond({{"prim", path}});
        });
    registry.add(
        {
            .name = "view.transform",
            .summary = "A drawn prim's transforms: local, and world in metres (position, rotation as a quaternion x y z w, scale), and whether it takes a transform (view.translate).",
            .params = {requiredField("prim", RpcType::String, "prim path")},
            .result = "{local, world, xformable}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            auto xf = view.scene.transform(path);
            if (!xf) {
                responder.fail(rpc::appError, std::format("no drawn prim at '{}'", path));
                return;
            }
            auto json = [](const glm::mat4& m) {
                auto t = decomposeTransform(m);
                return Json{{"position", Json(t.position)}, {"rotation", {t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w}}, {"scale", Json(t.scale)}};
            };
            responder.respond({{"local", json(xf->local)}, {"world", json(xf->world)}, {"xformable", xf->xformable}});
        });
    registry.add(
        {
            .name = "view.translate",
            .summary = "Offset a prim's local position, as a gizmo drag and release do: the view's own opinion until a changed layer of the "
                       "scene arrives, told to those subscribed to view.gizmo.released.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("offset", RpcType::Vec3, "added to the local position"),
            },
            .result = "{}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto path = p["prim"].get<std::string>();
            auto xf = view.scene.transform(path);
            if (!xf || !xf->xformable) {
                responder.fail(rpc::appError, std::format("no prim at '{}' that takes a transform is drawn", path));
                return;
            }
            const auto& o = p["offset"];
            auto local = decomposeTransform(xf->local);
            local.position += glm::vec3(o[0].get<float>(), o[1].get<float>(), o[2].get<float>());
            view.scene.setLocalTransform(path, local.toMat4());
            view.notices.transformReleased(path, local.toMat4());
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "view.setLocalTransform",
            .summary = "A prim's local transform, shown at once as the view's own opinion, as a gizmo drag's, until a changed layer of the scene "
                       "arrives: what the editor hosting the view sends for an edit, an undo or a Properties field dragged. Not told to subscribers.",
            .params = {
                requiredField("prim", RpcType::String, "prim path"),
                requiredField("matrix", RpcType::Array, "16 numbers, column-major (the translation is 12 to 14)"),
            },
            .result = "{}",
        },
        [&view](const Json& p, RpcResponder responder) {
            const auto& m = p["matrix"];
            if (m.size() != 16) {
                responder.fail(rpc::invalidParams, "matrix needs 16 numbers");
                return;
            }
            glm::mat4 local(1.0f);
            for (int i = 0; i < 16; i++) {
                local[i / 4][i % 4] = m[i].get<float>();
            }
            view.scene.setLocalTransform(p["prim"].get<std::string>(), local);
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "view.pick",
            .summary = "Pick at a framebuffer pixel as a click does: the instance there is read back from the GPU and its prim selected.",
            .params = {
                requiredField("x", RpcType::Int, "pixel column"),
                requiredField("y", RpcType::Int, "pixel row"),
            },
            .result = "{prim} a few frames later; empty when nothing is drawn there",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto x = (uint32_t) std::max(0, p["x"].get<int>());
            auto y = (uint32_t) std::max(0, p["y"].get<int>());
            view.picking.request(x, y, [&view, responder](std::optional<uint32_t> instance) mutable {
                view.selectedPath = instance ? view.scene.instancePath(*instance) : std::string();
                LOG_EVENT("Engine", "Picked", view.selectedPath.empty() ? "(nothing)" : view.selectedPath)
                    .text(view.selectedPath.empty() ? std::string("picked nothing") : std::format("picked {}", view.selectedPath))
                    .field("prim", view.selectedPath);
                responder.respond({{"prim", view.selectedPath}});
            });
        });
    registry.add(
        {
            .name = "view.purposes",
            .summary = "Draw the prims of the guide and proxy purposes, or not; default and render prims are always drawn. Answers once the change is drawn.",
            .params = {
                optionalField("guide", RpcType::Bool, "guides drawn"),
                optionalField("proxy", RpcType::Bool, "proxies drawn"),
            },
            .result = "{}",
        },
        [&view](const Json& p, RpcResponder responder) {
            if (p.contains("guide")) {
                viewcvars::purposeGuide.set(p["guide"].get<bool>());
                view.scene.setPurposeShown(Purpose::Guide, p["guide"].get<bool>());
            }
            if (p.contains("proxy")) {
                viewcvars::purposeProxy.set(p["proxy"].get<bool>());
                view.scene.setPurposeShown(Purpose::Proxy, p["proxy"].get<bool>());
            }
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });
    registry.add(
        {
            .name = "view.waitReady",
            .summary = "Answers once the scene is ready: everything it wants loaded, uploaded and drawn. A script holds its frame count until then.",
            .params = {},
            .result = "{}",
        },
        [&view](const Json&, RpcResponder responder) {
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });
    // Opening a scene in place of the one open: the scene thread composes it from its root layer with a new composer, and everything of the
    // scene before goes as an edit takes away what it removes. The answer waits for ready, which the open posted ends until it is applied.
    registry.add(
        {
            .name = "view.scene.open",
            .summary = "Opens a scene in place of the one open: its asset id, a path relative to the asset server's directory. Everything of the scene before goes; "
                       "the camera and the view's settings stay, or with `camera` the view goes to that camera the scene authors as soon as the scene names "
                       "it, the scene evaluated without a camera until then, as at start-up with --camera. Answers once the view is ready (with a scene "
                       "opened after it, once that one is); the status record names the scene open, and a root layer that fails shows in the log "
                       "(SceneAssetFailed) and the assets record.",
            .params = {requiredField("scene", RpcType::String, "the scene's asset id (its root layer), a path relative to the asset server's directory"),
                       optionalField("camera", RpcType::String, "a camera the scene authors, its prim path, to open at")},
            .result = "{}",
        },
        [&view](const Json& params, RpcResponder responder) {
            auto path = params.value("scene", std::string());
            auto sceneId = assetIdForPath(path);
            if (sceneId.empty()) {
                responder.fail(rpc::invalidParams, std::format("'{}' is not an asset id: give the scene's path relative to the asset server's directory", path));
                return;
            }
            view.openScene(sceneId, params.value("camera", std::string()));
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });
    registry.add(
        {
            .name = "view.scene.close",
            .summary = "Closes the scene: opens the empty scene in its place. Answers once the scene before is gone from what is drawn.",
            .params = {},
            .result = "{}",
        },
        [&view](const Json&, RpcResponder responder) {
            view.scene.open(std::string());
            view.readyWaiters.push_back({.responder = std::move(responder), .result = Json::object()});
        });
    registry.add(
        {
            .name = "view.repack",
            .summary = "Have the asset server repack assets even when its cache is up to date, and rebuild the scene from them. Answers once the scene is ready with them drawn.",
            .params = {
                optionalField("ids", RpcType::Array, "asset ids"),
                optionalField("scene", RpcType::Bool, "every asset of the scene"),
            },
            .result = "{assets}",
        },
        [&view](const Json& p, RpcResponder responder) {
            std::vector<std::string> ids;
            if (p.value("scene", false)) {
                ids = view.scene.assetIds();
            } else if (p.contains("ids") && p["ids"].is_array()) {
                for (const auto& id : p["ids"]) {
                    ids.push_back(id.get<std::string>());
                }
            }
            if (ids.empty()) {
                responder.fail(rpc::invalidParams, "expected ids or scene");
                return;
            }
            view.scene.refresh(ids, true);
            view.readyWaiters.push_back({.responder = std::move(responder), .result = {{"assets", ids.size()}}});
        });
    registry.add(
        {
            .name = "view.gotoAsset",
            .summary = "Move the camera to the prims using an asset: the next of them (the nearest first), framed and selected, or all of them framed.",
            .params = {
                requiredField("id", RpcType::String, "asset id: a mesh, material, texture or USD file"),
                optionalField("all", RpcType::Bool, "frame every prim together"),
            },
            .result = "{prim, index, count}",
        },
        [&view](const Json& p, RpcResponder responder) {
            auto result = goToAsset(view.goTo, view.cam, view.scene, view.selectedPath, p["id"].get<std::string>(), p.value("all", false));
            if (!result.error.empty()) {
                responder.fail(rpc::appError, result.error);
                return;
            }
            responder.respond({{"prim", result.prim}, {"index", result.index}, {"count", result.count}});
        });
    registry.add(
        {
            .name = "view.assetsOf",
            .summary = "The assets used by what is drawn at or under a prim: meshes, the USD files defining them, materials and their textures.",
            .params = {optionalField("prim", RpcType::String, "prim path; the selection when left out")},
            .result = "{prim, assets}",
            .reads = true,
        },
        [&view](const Json& p, RpcResponder responder) {
            auto path = p.value("prim", std::string());
            if (path.empty()) {
                path = view.selectedPath;
            }
            if (path.empty()) {
                responder.fail(rpc::invalidParams, "no prim given and none selected");
                return;
            }
            auto assets = view.scene.assetsUnder(path);
            LOG_EVENT("Engine", "AssetsOf", path).text(std::format("{} uses {} assets", path, assets.size())).field("assets", (int64_t) assets.size());
            responder.respond({{"prim", path}, {"assets", assets}});
        });
    registry.add({.name = "view.quit", .summary = "Stop the view after this frame.", .result = "{}"}, [&view](const Json&, RpcResponder responder) {
        view.quit = true;
        responder.respond(Json::object());
    });

    console.add("select", "view.select", parsePrim);
    console.add("translate", "view.translate", parseTranslate);
    console.add("pick", "view.pick", parsePick);
    console.add("purposes", "view.purposes", parsePurposes);
    console.add("repack", "view.repack", parseRepack);
    console.add("goto-asset", "view.gotoAsset", parseGoToAsset);
    console.add("assets-of", "view.assetsOf", parsePrim);
    registry.add(
        {
            .name = "view.material.get",
            .summary = "Inspect a material pack or a resolved instance.",
            .params = {requiredField("asset", RpcType::String, "Material asset id or instance key")},
            .result = "{asset, kind, prims, inputs, defaults, key?, instances?, uvFallbacks?}",
        },
        [&view](const Json& params, RpcResponder responder) {
            auto id = params["asset"].get<std::string>();
            const auto& snapshot = view.scene.snapshot();
            const auto& instances = snapshot.placedScene->materialInstances();
            if (id.contains('?')) {
                if (auto it = instances.find(id); it != instances.end()) {
                    responder.respond(describeInstance(id, it->second, *snapshot.materials));
                } else {
                    responder.fail(rpc::appError, std::format("No material instance for {}", id));
                }
                return;
            }
            const auto& packs = *snapshot.materials;
            auto found = packs.find(id);
            if (found == packs.end()) {
                responder.fail(rpc::appError, std::format("No material pack for {}", id));
                return;
            }
            auto out = describeMaterial(id, *found->second);
            out["prims"] = Json::array();
            for (auto index : view.scene.primsUsing(id)) {
                out["prims"].push_back(view.scene.primPath(index));
            }
            out["instances"] = Json::array();
            for (const auto& [key, instance] : instances) {
                if (key == id || key.starts_with(id + "?")) {
                    out["instances"].push_back(describeInstance(key, instance, packs));
                }
            }
            responder.respond(std::move(out));
        });
    console.add("material", "view.material.get", [](const std::string& args) -> std::expected<Json, std::string> {
        return Json{{"asset", args}};
    });
    records.add("materials", "Resolved material instances and the prims that use them", [&view](RpcResponder responder) {
        auto materials = Json::array();
        const auto& snapshot = view.scene.snapshot();
        for (const auto& [key, instance] : snapshot.placedScene->materialInstances()) {
            materials.push_back(describeInstance(key, instance, *snapshot.materials));
        }
        responder.respond({{"count", materials.size()}, {"materials", std::move(materials)}});
    });
    console.add("wait-ready", "view.waitReady", ConsoleCommands::none);
    console.add("scene-open", "view.scene.open", parseSceneOpen);
    console.add("scene-close", "view.scene.close", ConsoleCommands::none);
    console.add("quit", "view.quit", ConsoleCommands::none);

    records.add("notices", "what the view tells those subscribed to its topics: selections and gizmo releases published, selections set by view.select (not published), notifications delivered, and the view's local opinions (gizmo moves, view.setLocalTransform) held and dropped", [&view](RpcResponder responder) {
        auto notices = view.notices.stats();
        const auto& t = view.scene.threadStats();
        responder.respond({
            {"selectionsPublished", notices.selectionsPublished},
            {"releasesPublished", notices.releasesPublished},
            {"selectionsByCall", notices.selectionsByCall},
            {"delivered", notices.delivered},
            {"localOpinions", t.localOpinions},
            {"localOpinionsDropped", t.localOpinionsDropped},
        });
    });
    records.add("status", "frame counter, scene, selection, the main camera and the camera modes, the hosted view's side (host), the frame pacing (pacing: active or idle, the reasons holding it active, the fps cvars, frames and wakes counted); the render settings are the cvars record's, the debug camera's the debugcamera record", [&view](RpcResponder responder) {
        responder.respond(statusRecord(view));
    });
    records.add("scene", "the open scene: its id (empty for the empty scene), its layer stack, up axis and units, prims (instances expanded), prototypes, instances, lights and LOD levels set", [&view](RpcResponder responder) {
        responder.respond(sceneRecord(view));
    });
    records.add("environment", "The environment record shows the dome, diffuse light and reflection texture.", [&view](RpcResponder responder) {
        responder.respond(environmentRecord(view));
    });
    records.add("scenethread", "the scene thread: requests, composes and placement passes, assets in flight and held, and readiness (the script's hold, the load's longest frame)", [&view](RpcResponder responder) {
        responder.respond(sceneThreadRecord(view));
    });
    records.add("gpuscene", "the GPU scene's flow: scene changes taken and drawn, the upload queue and its budget, the geometry pool and what waits for room, the last frame's commands summed over its passes, and the memory heaps", [&view](RpcResponder responder) {
        responder.respond(gpuSceneRecord(view));
    });
    records.add("instancers", "every PointInstancer reached while drawing: its points and those shown, its prototypes, and the prims its points draw", [&view](RpcResponder responder) {
        responder.respond(instancersRecord(view));
    });
    records.add("variants", "every prim with variant sets reached while drawing: each set and the variant it composed to, and per set how many prims chose each variant", [&view](RpcResponder responder) {
        responder.respond(variantsRecord(view));
    });
    records.add("payloads", "every payload placement reached while drawing: its prim, asset ids, whether loaded, and its extentsHint in world metres", [&view](RpcResponder responder) {
        responder.respond(payloadsRecord(view));
    });
    records.add("assets", "what the view asked the asset server for and received: totals, and every asset with its state, size and times", [&view](RpcResponder responder) {
        responder.respond(assetsRecord(view));
    });
}
