#pragma once

#include "framegraph.h"
#include "pipelineregistry.h"
#include "rhitypes.h"
#include "shadowcascades.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>

#include <optional>
#include <span>
#include <utility>
#include <vector>

class RhiDevice;
struct RenderLight;
struct GeometryPassData;

struct LightingUBO {
    glm::vec4 display;
    glm::vec4 renderEye;
    glm::ivec4 directLights;                      // x = how many the storage buffer holds (GpuDirectLight), y = the one the cascades are fitted to, -1 for none
    glm::vec4 depthParams;                        // x = the camera's near plane, y = the depth preview's far end, zw = unused
    glm::vec4 shadowTint;                         // xyz = light contribution when shadowed (from UsdLuxShadowAPI::shadow:color), w = unused
    glm::mat4 invViewProj;                        // inverse(proj * view), for world-pos reconstruction from gbuffer
    glm::mat4 cascadeViewProj[maxShadowCascades]; // light view-projection per cascade
    glm::vec4 cascadeRects[maxShadowCascades];    // atlas tile: xy offset, zw scale
    glm::vec4 cascadeSplits;                      // view-depth end of each cascade
    glm::vec4 cascadeTexelDepth;                  // ndc depth per texel, per cascade; bias unit
    glm::vec4 cascadeTexelWorld;                  // world size of one texel, per cascade; normal offset
    glm::vec4 cascadeParams;                      // x = count (0: no shadows, everything lit), y = pcf (0/1), z = atlas size in texels
    glm::vec4 ambientUp;                          // xyz = the scene up axis, w = 1 for GGX
    glm::vec4 skyAmbient;                         // xyz = the preview's fill on faces turned up; zero otherwise
    glm::vec4 groundAmbient;                      // xyz = the preview's fill on faces turned down; zero otherwise
    glm::vec4 cascadeEye;                         // xyz = the eye the cascades were fitted from, w = 1 when it isn't the camera rendered from
    glm::vec4 cascadeForward;                     // xyz = that camera's forward: a pixel's cascade depth is along it
    glm::vec4 skyRadiance;                        // xyz = the sky's scale (the dome's color × intensity × 2^exposure), w = 0 without a sky, 1 for diffuse light, 2 for reflections
    glm::mat4 skyToImage;                         // upper 3x3: a world direction into the sky image's frame (pole +Z)
    glm::vec4 skyIrradiance[9];                   // xyz = the sky's irradiance, 9 spherical-harmonic coefficients in the image's frame
};

// The preview's fill light (LightingMode::Preview): a sky colour on faces turned up and a ground colour on faces turned down, blended by how
// much a face turns up, as fractions of the preview sun's strength. The defaults are a slightly blue sky and a darker, warm ground; a vertical
// face gets their average. A scene's own lighting has no fill: without a dome, a face no light reaches is black.
struct AmbientSettings {
    glm::vec3 sky = glm::vec3(0.20f, 0.21f, 0.24f);
    glm::vec3 ground = glm::vec3(0.10f, 0.09f, 0.08f);

    auto operator==(const AmbientSettings&) const -> bool = default;
};

enum class ToneMap : uint32_t {
    Neutral,
    None,
};

inline constexpr std::array<const char*, 2> toneMapNames = {"neutral", "none"};
inline constexpr std::array<const char*, 2> toneMapLabels = {"Khronos PBR Neutral", "None"};

// A frame's lighting as the pass takes it: the renderer flattens the frame's lights (FrameLights) and the dome's textures into it.
struct LightingInputs {
    float exposure = 0.0f;
    ToneMap toneMap = ToneMap::Neutral;
    glm::vec3 eye = glm::vec3(0.0f);
    bool specular = false;
    bool normalMaps = false;
    uint32_t lightCount = 0;                                                       // direct lights in the storage buffer (DirectLights)
    int32_t shadowLight = -1;                                                      // the one the cascades are fitted to; -1 for none
    bool shadows = false;                                                          // one of them has the cascades; without, the shadow atlas isn't sampled
    glm::vec3 shadowColor = glm::vec3(0.0f);                                       // its attenuation tint, from UsdLuxShadowAPI::shadow:color
    glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);                                    // the scene's up axis, for the preview's fill
    AmbientSettings ambient = {.sky = glm::vec3(0.0f), .ground = glm::vec3(0.0f)}; // the fill as light, the sun's strength in it; zero in scene mode
    std::optional<std::pair<glm::vec3, glm::vec3>> cascadeCamera;                  // RenderSnapshot::cascadeCamera
    // The scene's sky (RenderEnvironment), drawn where nothing is and lighting; none while it loads, without a dome, in preview, or with
    // `render.sky.on` off.
    struct Sky {
        RhiTexture* texture = nullptr; // Rgb9e5 lat-long
        RhiTexture* reflections = nullptr;
        glm::vec3 radiance = glm::vec3(1.0f);
        glm::mat3 toImage = glm::mat3(1.0f);
        std::array<glm::vec3, 9> irradiance = {};
    };
    std::optional<Sky> sky;
};

// The view modes by name, in ViewMode's order: the `render.view.mode` cvar's choices.
inline constexpr std::array<const char*, 18> viewModeNames = {"lit", "albedo", "normals", "depth", "shadowfactor", "shadowmap", "shadowuv", "worldpos", "miplevel", "cascades", "lodlevel", "hzb", "roughness", "metallic", "occlusion", "diffuse", "specular", "exposure"};
// What a menu shows for each, in the same order.
inline constexpr std::array<const char*, 18> viewModeLabels = {"Lit", "Albedo", "Normals", "Depth", "Shadow Factor", "Shadow Map", "Shadow UV", "World Pos", "Mip Level", "Cascades", "LOD Level", "Depth Pyramid (occlusion)", "Roughness", "Metallic", "Occlusion", "Direct diffuse", "Direct specular", "Exposure"};

enum class ViewMode : int {
    Lit = 0,
    Albedo,
    Normals,
    Depth,
    ShadowFactor,
    ShadowMap,
    ShadowUV,
    WorldPos,
    MipLevel,
    Cascades,
    LodLevel,
    // Occlusion's depth pyramid at one level (RenderSnapshot::hzbLevel), the farthest depth each texel covers, coloured as the depth view;
    // dark red while occlusion didn't build it this frame.
    Hzb,
    Roughness,
    Metallic,
    Occlusion,
    Diffuse,
    Specular,
    Exposure,
};

struct LightingPassData {
    FgTextureHandle albedo;
    FgTextureHandle material;
    FgTextureHandle normal;
    FgTextureHandle depth;
    FgTextureHandle shadowMap;
    FgBufferHandle directLights;
    FgTextureHandle hzb; // read only in the Hzb view
    FgTextureHandle sceneColor;
};

class LightingPass {
public:
    auto init(RhiDevice* device, PipelineRegistry& pipelines, uint32_t imageCount, RhiExtent2D extent, RhiFormat colorFormat) -> bool;
    auto destroy(RhiDevice* device) -> void;

    auto addPass(
        FrameGraph& fg,
        const GeometryPassData& geomData,
        FgTextureHandle depthHandle,
        FgTextureHandle shadowHandle,
        FgBufferHandle directLightsHandle,
        RhiExtent2D extent,
        uint32_t imageIndex,
        RhiSampler* sampler,
        const LightingInputs& lightInputs,
        ViewMode viewMode,
        FgTextureHandle hzbHandle,
        int hzbLevel,
        bool showOverlay,
        bool showShadowOverlay,
        bool lodFlash,
        bool lodColorByDepth,
        const glm::mat4& invViewProj,
        RhiSampler* shadowSampler,
        std::span<const ShadowCascade> cascades,
        bool pcf,
        RhiExtent2D atlasExtent,
        float previewFar,
        RhiTexture* noSky) -> const LightingPassData&;

    // Whether its pipelines have been created; until then the frame leaves the pass out.
    auto ready() -> bool;

private:
    RhiDevice* device = nullptr;
    PipelineRegistry* registry = nullptr;
    PipelineHandle pipelineHandle;
    RhiDescriptorSetLayout* descriptorSetLayout = nullptr;
    RhiDescriptorPool* descriptorPool = nullptr;
    std::vector<RhiDescriptorSet*> descriptorSets;
    std::vector<RhiBuffer*> uniformBuffers;
    std::vector<void*> uniformBuffersMapped;
    RhiFormat sceneColorFormat = RhiFormat::Undefined;
    RhiSampler* skySampler = nullptr; // linear; wraps around the longitude, clamps at the poles
};
