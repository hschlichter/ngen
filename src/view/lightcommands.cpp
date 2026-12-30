#include "viewcommands.h"

#include "cvar.h"
#include "framelights.h"
#include "primquery.h"
#include "rendercvars.h"
#include "renderthread.h"
#include "scenelights.h"
#include "viewscene.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

// The lights' commands: every light of the scene from its prim to the frame, as the `lights` record and view.light.list.

namespace {

using rpc::Json;

auto vec(const glm::vec3& v) -> Json {
    return Json::array({v.x, v.y, v.z});
}

auto rowJson(const LightRow& row) -> Json {
    Json out = {
        {"source", row.light != nullptr ? "scene" : "preview"},
        {"state", row.state},
        {"reason", row.reason},
    };
    if (row.light != nullptr) {
        const auto& light = row.light->light;
        out["path"] = row.light->path;
        out["shape"] = lightShapeName(light.shape);
        out["color"] = vec(light.color);
        out["intensity"] = light.intensity;
        out["exposure"] = light.exposure;
        out["normalize"] = light.normalize;
        out["position"] = vec(glm::vec3(row.light->worldTransform[3]));
        out["note"] = row.light->note;
        out["ignoredInputs"] = light.ignoredInputs;
        if (light.shape == LightShape::Sphere) {
            out["treatAsPoint"] = light.treatAsPoint;
            out["shaped"] = light.shaped;
            out["radius"] = light.radius;
        }
        if (light.shape == LightShape::Distant) {
            out["angle"] = light.angle;
            out["shadowEnable"] = light.shadowEnable;
        }
        if (light.shape == LightShape::Dome) {
            out["texture"] = light.texture;
        }
    }
    if (row.placed) {
        const auto& placed = *row.placed;
        if (row.light == nullptr) {
            out["shape"] = "DistantLight";
            out["color"] = vec(placed.color);
            out["intensity"] = placed.intensity;
            out["exposure"] = placed.exposure;
        }
        out["strength"] = vec(lightStrength(placed));
        out["strengthScale"] = placed.strengthScale;
        if (placed.type == LightType::Directional) {
            out["direction"] = vec(lightDirection(placed));
            out["angle"] = placed.angle;
            out["shadowEnable"] = placed.shadowEnable;
            out["shadowOwner"] = row.shadowOwner;
        } else {
            out["radiusMeters"] = placed.radius;
        }
    }
    out["index"] = row.index ? Json(*row.index) : Json(nullptr);
    out["inFrame"] = row.inFrame;
    return out;
}

auto lightsRecord(const ViewContext& view) -> Json {
    const auto& scene = view.scene;
    auto mode = static_cast<LightingMode>(rendercvars::lightingMode.get());
    auto report = lightsReport(*scene.snapshot().placedScene->lights, scene.snapshot().placedScene->lightsRevision, mode, rendercvars::skyOn.get(), scene.worldUp(), view.renderThread.latestSceneGpuStats());
    auto lights = Json::array();
    for (const auto& row : report.rows) {
        lights.push_back(rowJson(row));
    }
    const auto& rendered = report.rendered;
    return {
        {"mode", lightingModeNames[(size_t) report.mode]},
        {"revision", report.revision},
        {"direct", report.direct},
        {"environment", {{"state", report.environment}, {"path", report.environmentPath}}},
        {"shadowOwner", report.shadowOwner},
        {"rendered",
         {{"frame", report.frame},
          {"current", report.current},
          {"mode", lightingModeNames[(size_t) rendered.mode]},
          {"revision", rendered.lightsRevision},
          {"direct", rendered.direct},
          {"shadowIndex", rendered.shadowIndex ? Json(*rendered.shadowIndex) : Json(nullptr)},
          {"cascades", rendered.cascades},
          {"previewFill", rendered.hemisphere}}},
        {"lights", std::move(lights)},
    };
}

// Answered from a frame drawn after the request, so what it says of the frame is of the scene and mode it was asked in.
auto answerNextFrame(ViewContext& view, RpcResponder responder) -> void {
    view.readbackRequests.push_back({.askedAt = view.framesSubmitted, .answer = [&view, responder]() mutable { responder.respond(lightsRecord(view)); }});
}

} // namespace

auto registerLightCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewContext& view) -> void {
    records.add("lights",
                "what lights the view: the mode (render.lightingMode), the scene's direct lights and its sky, the light the shadow cascades are fitted to, the frame rendered last, and every light by path with "
                "what it authors, the light arriving from it, and why it doesn't light when it doesn't (next frames)",
                [&view](RpcResponder responder) {
                    answerNextFrame(view, std::move(responder));
                });
    registry.add(
        {
            .name = "view.light.list",
            .summary = "The `lights` record: every light of the scene by its full path, and the preview's while render.lightingMode is preview.",
            .params = {},
            .result = "{mode, revision, direct, environment {state, path}, shadowOwner, rendered {frame, current, mode, revision, direct, shadowIndex, cascades, previewFill}, lights: [{source, path, shape, state, "
                      "reason, color, intensity, exposure, strength, strengthScale, direction or position, index, shadowOwner, …}]}",
            .reads = true,
        },
        [&view](const Json&, RpcResponder responder) {
            answerNextFrame(view, std::move(responder));
        });
    console.add("lights", "view.light.list", ConsoleCommands::none);
}
