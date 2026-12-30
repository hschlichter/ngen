#pragma once

#include "renderworld.h"
#include "scenegpustats.h"
#include "world.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

// What the placement makes of a light prim.
enum class SceneLightState : uint8_t {
    Direct,      // in RenderWorld::lights
    Dome,        // the scene's sky (RenderWorld::environment)
    Pending,     // a dome whose image is on its way
    Excluded,    // a light the engine draws, which can't light as it is authored or placed
    Unsupported, // a light the engine doesn't draw
};

// A light prim as placed: what it authors, what the renderer takes of it, and why not when it takes nothing. Every light of a drawn placement
// has one, for the `lights` record, the Lights window and the log.
struct SceneLight {
    std::string path;                           // the prim's full path, instances expanded
    Light light;                                // as composed
    glm::mat4 worldTransform = glm::mat4(1.0f); // to world metres
    SceneLightState state = SceneLightState::Unsupported;
    std::string reason;                // why it doesn't light; empty for one that does
    std::string note;                  // what the engine approximates of one that does; empty for nothing
    std::optional<RenderLight> placed; // a direct light's
    std::optional<uint32_t> index;     // its place in RenderWorld::lights

    auto operator==(const SceneLight&) const -> bool = default;
};

// A light other than a dome as the renderer takes it (`path` and `index` are the caller's to fill). The one place where UsdLux's inputs become
// the renderer's units. A light's strength is the light arriving at a surface that faces it, color × intensity × 2^exposure times a scale, as
// UsdLux defines it:
//
//     distant, half angle θ    normalized: 1    otherwise: π sin²θ up to 90°, π (2 - sin²θ) above, 1 at θ = 0
//     point, radius r metres   normalized: 1/4    otherwise: π r²    (at one metre; the shader divides by the distance squared)
auto interpretLight(const Light& light, const glm::mat4& worldTransform, PrimHandle prim) -> SceneLight;

// The lighting as the `lights` record and the Lights window show it: every light from its prim through the placement to the frame rendered
// last, and the preview's own.
struct LightRow {
    const SceneLight* light = nullptr; // null for the preview's sun, which no prim is
    std::optional<RenderLight> placed; // what the renderer takes of it; none for a dome and for a light it takes nothing of
    const char* state = "";            // active, inactive, pending, excluded, unsupported
    std::string reason;                // why it isn't active
    std::optional<uint32_t> index;     // its place among the frame's direct lights
    bool inFrame = false;              // it lit the frame: a direct light with a place there, or the dome drawn as the sky
    bool shadowOwner = false;          // the shadow cascades are fitted to it
};

struct LightsReport {
    LightingMode mode = LightingMode::Scene; // as set (render.lightingMode)
    uint64_t revision = 0;                   // of the scene's lights (PlacedScene::lightsRevision)
    uint64_t frame = 0;                      // the frame rendered last, and what it was lit by
    RenderLightingStats rendered;
    // That frame was lit by these lights in this mode: only then do the rows have places among its lights and a shadow owner.
    bool current = false;
    uint32_t direct = 0;          // direct lights placed, whatever the mode
    const char* environment = ""; // the scene's sky: none, pending (its image is on its way), off (render.sky.on), inactive (preview), drawn
    std::string environmentPath;
    std::string shadowOwner; // its path; empty without one, and for the preview's sun
    std::vector<LightRow> rows;
};

auto lightsReport(const std::vector<SceneLight>& lights, uint64_t revision, LightingMode mode, bool skyEnabled, glm::vec3 worldUp, const SceneGpuStats& gpu) -> LightsReport;
