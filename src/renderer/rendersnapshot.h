#pragma once

#include "capture.h"
#include "debugdraw.h"
#include "debugview.h"
#include "lightingpass.h"
#include "renderextension.h"
#include "shadowcascades.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

// Material sampler state, editable live from the Render Debug View tab and the
// `sampler` console command.
struct SamplerSettings {
    float maxAnisotropy = 8.0f; // 0 = off
    float lodBias = 0.0f;
    float minLod = 0.0f; // forces coarser levels
    bool nearestMip = false;

    auto operator==(const SamplerSettings&) const -> bool = default;
};

struct RenderSnapshot {
    glm::mat4 viewMatrix;
    glm::mat4 projMatrix;
    // Where LOD group selection measures from: the main camera's eye, which a debug camera rendered from (viewMatrix) leaves where it is.
    glm::vec3 lodEye = glm::vec3(0.0f);
    glm::vec3 worldUp = glm::vec3(0.0f, 1.0f, 0.0f); // stage's up axis (from USDScene::worldUp())

    int windowWidth = 0;
    int windowHeight = 0;

    ViewMode viewMode = ViewMode::Lit;
    int hzbLevel = 0;                      // the depth pyramid level the Hzb view mode shows
    DebugView debugView = DebugView::None; // replaces the lit image when on (DebugViewPass)
    // Per streaming root slot, its state (StreamingRootState, with streamingStateFinding), for the streaming view; empty while it is off.
    std::vector<uint32_t> streamingStates;
    bool showBufferOverlay = false;
    bool showShadowOverlay = false;
    bool antiAliasing = true;
    bool depthPrepass = false; // off by default: costs more than it saves without heavy overdraw; with it on, occlusion's phases draw in it
    // Two-phase occlusion culling of the camera's instances and meshlets against a depth pyramid (DepthPyramid): the geometry pass draws
    // the two phases, or the depth prepass when it is on. Skipped while culling is off.
    bool occlusion = true;
    // The culling camera isn't the rendered one (a debug camera rendering while the main camera culls, a frozen culling frustum): occlusion's
    // depth is drawn from the culling camera into a depth buffer of its own, and the geometry pass draws without the prepass's Equal test.
    bool cullCameraSeparate = false;
    SamplerSettings sampler;

    // GPU culling inputs: the camera frustum to cull against (live,
    // or frozen from the editor) and whether culling is on.
    bool cullEnabled = true;
    glm::mat4 cullViewProj = glm::mat4(1.0f);
    // Cluster LOD (render.clusterLod.*): each mesh's clusters picked by their projected error from lodEye, at most clusterLodThreshold
    // pixels; off, every mesh draws its full detail (DAG depth 0).
    bool clusterLod = true;
    float clusterLodThreshold = 1.0f;
    bool clusterLodDepthRange = true; // the instance cull gives each instance's draw lists only the depths its selection could pick
    // Read every instance's visibility bits per view back with the culling readback (CullResult::viewBits, the culled overlay).
    bool readVisibility = false;
    // Read every LOD group's level drawn and desired back with the culling readback (for the `lodgroups` record).
    bool readLodStates = false;
    // LOD groups' tuning: the margin at a boundary without a blend band, as a fraction of a screen size (a distance's is the same margin
    // in the size: 1 / sqrt(1 - h) farther); and the pop flash, tinting a group's meshes after its level changed without a fade.
    float lodHysteresis = 0.2f;
    bool lodPopFlash = false;
    bool lodColorByDepth = false; // the LOD Level view coloured by how many LOD roots deep a draw is, not by its drawn level
    uint32_t lodFlashFrames = 30; // half a second at the view's frame rate, at most 127

    // Shadow cascades fitted on the main thread, culled on the GPU.
    // cascadeCount 0 means the renderer fits a single cascade itself.
    ShadowCascadeSettings shadowSettings;
    AmbientSettings ambient;
    bool sky = true; // the scene's dome light, when it has one, drawn as the sky and lighting in place of `ambient`
    uint32_t cascadeCount = 0;
    std::array<ShadowCascade, maxShadowCascades> cascades;
    // The camera the cascades were fitted to, when it isn't the one rendered from (a debug camera watching the main camera): the lighting
    // pass picks a pixel's cascade by its depth from this camera instead.
    std::optional<std::pair<glm::vec3, glm::vec3>> cascadeCamera; // eye, forward
    // Everything drawn, from the main thread (invalid when nothing is): the single-cascade fallback is fitted to it, and the depth preview
    // reaches its far corner.
    AABB sceneBounds = {.min = glm::vec3(1e30f), .max = glm::vec3(-1e30f)};

    DebugDrawData debugData;
    // The capture watches (picking's and the inspectors'), when they changed since the last snapshot that carried them.
    std::optional<std::vector<CaptureWatch>> captureWatches;

    // Each render extension's data for this frame, at its index (RenderExtension::index); empty or null for one that sent none.
    std::vector<std::unique_ptr<RenderExtensionData>> extensions;
    auto setExtension(uint32_t index, std::unique_ptr<RenderExtensionData> data) -> void {
        if (extensions.size() <= index) {
            extensions.resize(index + 1);
        }
        extensions[index] = std::move(data);
    }
    // The data an extension sent, as the type it made it with; null when it sent none.
    template <typename T>
    auto extension(uint32_t index) -> T* {
        return index < extensions.size() ? static_cast<T*>(extensions[index].get()) : nullptr;
    }
};
