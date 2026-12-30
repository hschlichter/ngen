#pragma once

#include "renderworld.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <vector>

// What lights the view: the scene's own lights, or a fixed light to look at a scene by. Preview replaces all of the scene's lighting (its
// direct lights, and its dome as background, diffuse light and reflections) with one sun and a hemisphere fill, so an object looks the same
// whatever lights the scene has. It belongs to the view: nothing in the scene changes.
enum class LightingMode : uint8_t {
    Scene,
    Preview,
};

inline constexpr std::array<const char*, 2> lightingModeNames = {"scene", "preview"};
inline constexpr std::array<const char*, 2> lightingModeLabels = {"Scene", "Preview"};

// A frame's lighting, resolved once on the main thread (resolveLights) and carried by the snapshot: the shadow cascades are fitted to it, the
// lighting pass shades with it, and the records show it. Immutable: the render thread holds the list for as long as it needs it.
struct FrameLights {
    LightingMode mode = LightingMode::Scene;
    uint64_t lightsRevision = 0; // the scene's lights they are of (PlacedScene::lightsRevision): indices into `direct` mean nothing in others
    // The direct lights, in the order the shader gets them; never null.
    std::shared_ptr<const std::vector<RenderLight>> direct = std::make_shared<const std::vector<RenderLight>>();
    // The one light the shadow cascades are fitted to; none when no sun casts shadows, and then nothing draws into the shadow atlas.
    std::optional<uint32_t> shadowIndex;
    bool useEnvironment = false; // the scene's dome light, when it has one, is drawn and lights once its image is on the GPU
    bool useHemisphere = false;  // render.ambient.sky and .ground light: the preview's fill

    auto shadowOwner() const -> const RenderLight* { return shadowIndex ? &(*direct)[*shadowIndex] : nullptr; }
    // The sun the records name: the shadow owner, else the first distant light; null without one.
    auto sun() const -> const RenderLight*;
};

// The lights of a frame. `previous` is the last frame's: its list is kept when nothing in it changed. Scene mode takes the world's lights in
// their order, which is by the path of the prim they come from; the first distant light with shadows enabled
// and a strength other than zero owns the cascades.
auto resolveLights(const RenderWorld& world, uint64_t lightsRevision, LightingMode mode, glm::vec3 worldUp, bool skyEnabled, const FrameLights& previous) -> FrameLights;

// The unit vector toward a distant light; its transform's +Z axis, as a UsdLux light shines along its -Z. Zero for a transform that has none.
auto lightDirection(const RenderLight& light) -> glm::vec3;

// The light arriving at a surface that faces the source: colour × intensity × 2^exposure × strengthScale; for a point, at one metre.
auto lightStrength(const RenderLight& light) -> glm::vec3;

// The preview's sun: high in front and to the right in the scene's own frame, so it stays put as the camera moves.
auto previewSun(glm::vec3 worldUp) -> RenderLight;
