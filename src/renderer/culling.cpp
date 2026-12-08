#include "culling.h"

#include "rendercvars.h"

#include <algorithm>

auto CullState::update(const glm::mat4& liveViewProj) -> glm::mat4 {
    if (frozen) {
        if (!frozenActive) {
            frozenViewProj = liveViewProj;
            frozenActive = true;
        }
        return frozenViewProj;
    }
    frozenActive = false;
    return liveViewProj;
}

auto CullState::frozenCorners(float farDepth) const -> std::array<glm::vec3, 8> {
    return Frustum::corners(frozenViewProj, 1.0f, farDepth);
}

namespace rendercvars {

cvar::Bool cullingEnabled{"render.culling.enabled", true, "GPU culling of the instances against the camera's and the cascades' frustums; off draws every instance."};
cvar::Bool cullingFrozen{"render.culling.frozen", false, "Cull against the frustum as it was when frozen, so the culled set can be looked at from elsewhere."};
cvar::Bool cullingOcclusion{"render.culling.occlusion",
                            true,
                            "Two-phase occlusion culling: the camera's instances and meshlets tested against a depth pyramid of what was visible last frame; runs the "
                            "depth prepass. While the culling camera isn't the rendered one (a debug camera, a frozen frustum), from the culling camera into a "
                            "depth of its own. Skipped while culling is off."};
cvar::Bool clusterLodEnabled{"render.clusterLod.enabled", true, "Pick each mesh's clusters by their projected error; off draws every mesh at full detail (DAG depth 0)."};
cvar::Bool clusterLodDepthRange{"render.clusterLod.depthRange", true, "Give the task shaders only the DAG depths each instance's selection could pick; off gives them every depth, as work items to reject."};
cvar::Float clusterLodThreshold{"render.clusterLod.threshold", 1.0, "Pixels of simplification error a cluster may show before a finer one is drawn.", {.min = 0.0, .max = 1000.0}};

} // namespace rendercvars
