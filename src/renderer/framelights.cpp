#include "framelights.h"

#include <cmath>

auto FrameLights::sun() const -> const RenderLight* {
    if (shadowIndex) {
        return shadowOwner();
    }
    for (const auto& light : *direct) {
        if (light.type == LightType::Directional) {
            return &light;
        }
    }
    return nullptr;
}

auto lightDirection(const RenderLight& light) -> glm::vec3 {
    auto toward = glm::vec3(light.worldTransform[2]);
    float length = glm::length(toward);
    if (!(length > 1e-12f) || !std::isfinite(length)) {
        return glm::vec3(0.0f);
    }
    return toward / length;
}

auto lightStrength(const RenderLight& light) -> glm::vec3 {
    return light.color * (light.intensity * std::exp2(light.exposure) * light.strengthScale);
}

auto previewSun(glm::vec3 worldUp) -> RenderLight {
    bool zUp = worldUp.z > 0.5f;
    glm::vec3 sceneUp = zUp ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    auto toward = glm::normalize(zUp ? glm::vec3(1.0f, 1.0f, 2.0f) : glm::vec3(1.0f, 2.0f, 1.0f));
    auto xAxis = glm::normalize(glm::cross(sceneUp, toward));
    auto yAxis = glm::cross(toward, xAxis);
    return {
        .type = LightType::Directional,
        .color = glm::vec3(1.0f, 0.95f, 0.88f),
        .intensity = 1.0f,
        .exposure = 0.0f,
        .angle = 0.53f,
        .shadowEnable = true,
        .shadowColor = glm::vec3(0.0f),
        .worldTransform = glm::mat4(glm::vec4(xAxis, 0.0f), glm::vec4(yAxis, 0.0f), glm::vec4(toward, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)),
        .primHandle = {},
    };
}

auto resolveLights(const RenderWorld& world, uint64_t lightsRevision, LightingMode mode, glm::vec3 worldUp, bool skyEnabled, const FrameLights& previous) -> FrameLights {
    FrameLights out{.mode = mode, .lightsRevision = lightsRevision};
    std::vector<RenderLight> preview;
    if (mode == LightingMode::Preview) {
        preview.push_back(previewSun(worldUp));
        out.useHemisphere = true;
    } else {
        out.useEnvironment = skyEnabled;
    }
    const auto& lights = mode == LightingMode::Preview ? preview : world.lights;
    out.direct = *previous.direct == lights ? previous.direct : std::make_shared<const std::vector<RenderLight>>(lights);
    for (uint32_t i = 0; i < out.direct->size(); i++) {
        const auto& light = (*out.direct)[i];
        // A sun without strength has no light to shadow, and would keep the cascades from one that does.
        bool lit = glm::any(glm::notEqual(lightStrength(light), glm::vec3(0.0f)));
        if (light.type == LightType::Directional && light.shadowEnable && lit) {
            out.shadowIndex = i;
            break;
        }
    }
    return out;
}
