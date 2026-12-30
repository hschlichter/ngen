#include "scenelights.h"

#include "framelights.h"
#include "primquery.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <glm/gtc/constants.hpp>
#include <utility>

namespace {

// The irradiance on a facing surface from a disc of uniform radiance 1 with an angular diameter in degrees, or 1 once divided by it.
auto distantScale(const Light& light) -> float {
    double halfAngle = std::clamp((double) light.angle, 0.0, 360.0) * 0.5;
    if (light.normalize || halfAngle == 0.0) {
        return 1.0f;
    }
    double sine = std::sin(glm::radians(halfAngle));
    double area = halfAngle <= 90.0 ? sine * sine : 2.0 - (sine * sine);
    return (float) (glm::pi<double>() * area);
}

auto pointScale(const Light& light, float radius) -> float {
    return light.normalize ? 0.25f : (float) (glm::pi<double>() * (double) radius * (double) radius);
}

auto isFinite(const glm::vec3& v) -> bool {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

auto interpretLight(const Light& light, const glm::mat4& worldTransform, PrimHandle prim) -> SceneLight {
    SceneLight out{.light = light, .worldTransform = worldTransform};
    bool point = light.shape == LightShape::Sphere && light.treatAsPoint && !light.shaped;
    if (light.shape != LightShape::Distant && !point) {
        out.state = SceneLightState::Unsupported;
        if (light.shape == LightShape::Sphere && light.shaped) {
            out.reason = "a SphereLight with ShapingAPI (a cone, a focus or an IES profile) isn't drawn";
        } else if (light.shape == LightShape::Sphere) {
            out.reason = "a SphereLight with a size isn't drawn; with treatAsPoint = 1 it lights as a point";
        } else {
            out.reason = std::format("a {} isn't drawn", lightShapeName(light.shape));
        }
        return out;
    }
    RenderLight placed{
        .type = point ? LightType::Point : LightType::Directional,
        .color = light.color,
        .intensity = light.intensity,
        .exposure = light.exposure,
        .angle = light.angle,
        .shadowEnable = light.shadowEnable,
        .shadowColor = light.shadowColor,
        .worldTransform = worldTransform,
        .primHandle = prim,
    };
    auto exclude = [&out](const char* reason) {
        out.state = SceneLightState::Excluded;
        out.reason = reason;
        return out;
    };
    if (point) {
        // The radius in metres. A sphere scaled unevenly is an ellipsoid; the largest axis keeps the clamp outside of it.
        glm::vec3 scale(glm::length(glm::vec3(worldTransform[0])), glm::length(glm::vec3(worldTransform[1])), glm::length(glm::vec3(worldTransform[2])));
        float largest = std::max({scale.x, scale.y, scale.z});
        float smallest = std::min({scale.x, scale.y, scale.z});
        placed.radius = std::max(light.radius, 0.0f) * largest;
        placed.strengthScale = pointScale(light, placed.radius);
        if (!isFinite(glm::vec3(worldTransform[3])) || !std::isfinite(placed.radius)) {
            return exclude("its transform leaves it no position");
        }
        if (placed.radius == 0.0f && !light.normalize) {
            return exclude("its radius is 0 and inputs:normalize is off: a light with no area has no strength");
        }
        if (smallest < largest * 0.999f) {
            out.note = "its scale isn't uniform: the radius takes the largest axis";
        }
    } else {
        placed.strengthScale = distantScale(light);
        if (lightDirection(placed) == glm::vec3(0.0f)) {
            return exclude("its transform leaves it no direction (a scale of zero)");
        }
    }
    if (!isFinite(lightStrength(placed))) {
        return exclude("its strength isn't a finite number");
    }
    out.state = SceneLightState::Direct;
    out.placed = placed;
    return out;
}

auto lightsReport(const std::vector<SceneLight>& lights, uint64_t revision, LightingMode mode, bool skyEnabled, glm::vec3 worldUp, const SceneGpuStats& gpu) -> LightsReport {
    LightsReport out{.mode = mode, .revision = revision, .frame = gpu.frame, .rendered = gpu.lighting, .environment = "none"};
    out.current = gpu.lighting.lightsRevision == revision && gpu.lighting.mode == mode;
    bool preview = mode == LightingMode::Preview;
    auto place = [&out](LightRow& row, uint32_t index) {
        if (!out.current) {
            return;
        }
        row.index = index;
        row.inFrame = index < out.rendered.direct;
        row.shadowOwner = out.rendered.shadowIndex == index;
    };
    if (preview) {
        LightRow row{.placed = previewSun(worldUp), .state = "active"};
        place(row, 0);
        out.rows.push_back(std::move(row));
    }
    for (const auto& light : lights) {
        LightRow row{.light = &light, .placed = light.placed, .state = "active", .reason = light.reason};
        bool sky = light.state == SceneLightState::Dome || light.state == SceneLightState::Pending;
        switch (light.state) {
            case SceneLightState::Direct:
                out.direct++;
                break;
            case SceneLightState::Dome:
                if (!preview && !skyEnabled) {
                    row.state = "inactive";
                    row.reason = "render.sky.on is off";
                }
                break;
            case SceneLightState::Pending:
                row.state = "pending";
                break;
            case SceneLightState::Excluded:
                row.state = "excluded";
                break;
            case SceneLightState::Unsupported:
                row.state = "unsupported";
                break;
        }
        if (preview && (light.state == SceneLightState::Direct || light.state == SceneLightState::Dome)) {
            row.state = "inactive";
            row.reason = "the preview lighting is on in its place";
        } else if (light.index) {
            place(row, *light.index);
        }
        if (row.shadowOwner) {
            out.shadowOwner = light.path;
        }
        if (sky) {
            out.environmentPath = light.path;
            if (light.state == SceneLightState::Pending) {
                out.environment = "pending";
            } else if (preview) {
                out.environment = "inactive";
            } else if (!skyEnabled) {
                out.environment = "off";
            } else {
                out.environment = gpu.skyDrawn ? "drawn" : "pending";
                row.inFrame = out.current && gpu.skyDrawn;
            }
        }
        out.rows.push_back(std::move(row));
    }
    return out;
}
