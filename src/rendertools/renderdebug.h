#pragma once

#include "framegraphdebug.h"
#include "framegraphdraw.h"
#include "pipelineregistry.h"
#include "rhitypes.h"
#include "scenegpustats.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

// Everything the Render Debug window shows, copied on the render thread once per frame
// while the window is open. Same delivery as FrameGraphDebugSnapshot.
struct RenderDebugMesh {
    uint32_t meshIndex = 0;
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    uint32_t meshletCount = 0;
    uint64_t vertexBytes = 0;
    uint64_t meshletBytes = 0; // meshlets, their vertex indices and triangles
    uint32_t instances = 0;    // GPU instances referencing this mesh (submeshes count separately)
};

struct RenderDebugBinding {
    uint32_t slot = 0;
    uint32_t users = 0;
    const char* wrapS = "repeat";
    const char* wrapT = "repeat";
};

struct RenderDebugTexture {
    uint32_t textureIndex = 0; // TextureHandle::index
    std::vector<RenderDebugBinding> bindings;
    std::vector<uint32_t> materials; // the materials naming it, by MaterialHandle::index
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipLevels = 1;
    RhiFormat format = RhiFormat::Undefined;
    std::string form;
    uint64_t bytes = 0;
};

// Texture inspector: which texture (TextureHandle::index) and level the Render Debug window shows.
struct TextureInspectRequest {
    bool enabled = false;
    uint32_t texture = 0;
    uint32_t level = 0;

    auto operator==(const TextureInspectRequest&) const -> bool = default;
};

// What the renderer captured for the inspector this frame.
struct RenderDebugTextureInspect {
    bool valid = false;
    uint32_t texture = 0;
    uint32_t level = 0;
    uint32_t mipLevels = 1;
    uint32_t levelWidth = 0;
    uint32_t levelHeight = 0;
    uint64_t levelBytes = 0;
    uint64_t previewTextureId = 0; // ImGui texture id
    uint32_t previewWidth = 0;
    uint32_t previewHeight = 0;
};

struct RenderDebugPoolTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    RhiFormat format = RhiFormat::Undefined;
    bool inUse = false;
};

struct RenderDebugSnapshot {
    uint64_t frameIndex = 0;

    // Device
    RhiDeviceLimits limits;
    bool validation = false;

    // Swapchain and pacing
    RhiExtent2D swapchainExtent = {};
    RhiFormat swapchainFormat = RhiFormat::Undefined;
    uint32_t swapchainImages = 0;
    uint64_t swapchainRecreateFailures = 0;
    bool swapchainVsync = false; // presents with vsync; a swapchain with no window never does
    uint32_t currentFrameContext = 0;

    // Scene
    uint32_t instanceCount = 0;
    uint32_t culledInstances = 0; // skipped by the geometry pass this frame
    uint32_t materialCount = 0;
    uint32_t materialsWithTexture = 0;
    uint32_t cutoutMaterials = 0; // drawn only where their opacity reaches the threshold
    uint32_t cutoutInstances = 0; // in the cutout buckets
    uint32_t decalMaterials = 0;  // blended into the surface behind them
    uint32_t decalInstances = 0;  // in the decal buckets
    std::vector<RenderDebugMesh> meshes;
    std::vector<RenderDebugTexture> textures;
    RenderDebugTextureInspect inspect;
    uint32_t lightCount = 0; // direct lights the frame was lit by
    std::string lightingMode;
    int32_t shadowLight = -1; // the light the cascades are fitted to; -1 for none
    uint32_t cascadeCount = 0;
    // The shadow owner, else the first distant light: all zero without one.
    bool hasSun = false;
    glm::vec3 sunDirection = glm::vec3(0.0f);
    float exposure = 0.0f;
    std::string toneMap;
    bool specular = false;
    bool normalMaps = false;
    glm::vec3 sunRadiance = glm::vec3(0.0f);
    glm::vec3 sunShadowColor = glm::vec3(0.0f);
    RhiExtent2D shadowMapExtent = {};
    // The scene's sky (its dome light): whether the frame drew it, and its mean radiance over the sphere (the irradiance's constant term).
    bool hasSky = false;
    bool skyDrawn = false;
    bool skyReflections = false;
    uint32_t reflectionWidth = 0;
    uint32_t reflectionHeight = 0;
    uint32_t reflectionLevels = 0;
    glm::vec3 skyMeanRadiance = glm::vec3(0.0f);

    // Pipelines: every one the passes registered, with its shaders and state
    std::vector<PipelineInfo> pipelines;

    // Frame
    std::vector<FgPassDebug> passes; // execution order, with stats and GPU time
    RhiCommandStats frameTotals;
    std::vector<RenderDebugPoolTexture> poolTextures;
    uint32_t poolAllocationsTotal = 0;

    // GPU memory: every live buffer and texture, and the device heaps (RhiDevice).
    std::vector<RhiAllocationInfo> allocations;
    std::vector<RhiMemoryHeapInfo> heaps;
    RenderDebugGeometryPool geometryPool;

    // Draw log of the most recent frame whose readback has arrived: the indirect commands the GPU
    // culling wrote, one entry per draw.
    std::vector<FgDrawRecord> draws;
};
