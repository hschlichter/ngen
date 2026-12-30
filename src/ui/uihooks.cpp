#include "uihooks.h"

#include "assetclient.h"
#include "budgetoverlay.h"
#include "imguibackendvulkan.h"
#include "log.h"
#include "profile.h"
#include "rendercvars.h"
#include "renderdoccapture.h"
#include "renderthread.h"
#include "rendertools.h"
#include "toolshooks.h"
#include "uirender.h"
#include "viewframe.h"
#include "viewscene.h"
#include "viewui.h"

#include <SDL3/SDL_events.h>
#include <imgui.h>

#include <algorithm>
#include <format>
#include <string>
#include <utility>

auto UiHooks::afterScene(ViewFrame& frame) -> void {
    auto& state = tools.state();
    state.lod.windowOpen = ui.wantsLodWindow();
    state.streaming.windowOpen = ui.wantsStreamingWindow();
    // The cameras the scene authors, as poses for the Camera window: built only while it is open, once per scene snapshot.
    if (ui.wantsCameraWindow() && cameraListSnapshot != frame.snapshotsTaken) {
        cameraListSnapshot = frame.snapshotsTaken;
        PROFILE_ZONE("SceneWindowLists", Ui);
        auto& sceneCameras = ui.cameraWindow().sceneCameras;
        sceneCameras.clear();
        for (const auto& authored : frame.scene.cameras()) {
            Camera placed = frame.cam;
            placed.place(authored.worldTransform);
            sceneCameras.push_back({.path = authored.path, .pose = {placed.position.x, placed.position.y, placed.position.z, placed.yaw, placed.pitch}});
        }
    }
    tools.afterScene(frame);
}

auto UiHooks::cameras(ViewFrame& frame) -> void {
    tools.cameras(frame);
}

auto UiHooks::event(ViewFrame& frame, const SDL_Event& event) -> bool {
    {
        PROFILE_ZONE("ImGuiEvent", Ui);
        if (imgui.processEvent(&event)) {
            return true;
        }
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F12 && !event.key.repeat) {
        ui.requestScreenshot();
        return true;
    }
    return tools.event(frame, event);
}

auto UiHooks::afterCamera(ViewFrame& frame) -> void {
    tools.afterCamera(frame);
    const auto& cull = frame.latestCull;
    ui.setCullResult(cull);
}

auto UiHooks::debugDraw(ViewFrame& frame) -> void {
    tools.debugDraw(frame);
}

auto UiHooks::wantReadbacks(ViewFrame& frame) -> void {
    auto& request = renderTools.request();
    request.frameGraphDebug = request.frameGraphDebug || ui.wantsFrameGraphDebug();
    request.renderDebug = request.renderDebug || ui.wantsRenderDebug();
    request.counters = request.counters || ui.wantsCounters();
    request.frameDebug = ui.takeFrameDebugRequest() || request.frameDebug;
    auto watches = ui.captureWatches();
    frame.readbacks.watches.insert(frame.readbacks.watches.end(), watches.begin(), watches.end());
}

auto UiHooks::takeReadbacks(ViewFrame& frame) -> void {
    auto& results = renderTools.results();
    if (results.frameDebug.has_value()) {
        ui.onFrameDebugCapture(std::move(*results.frameDebug));
    }
    for (auto& result : frame.readbacks.captures) {
        ui.onCaptureResult(std::move(result));
    }
    frame.readbacks.captures.clear();
    for (auto& counters : results.counters) {
        ui.onCounters(std::move(counters));
    }
}

auto UiHooks::drawUi(ViewFrame& frame) -> void {
    static const uint32_t uiZoneId = profile::registerSourceLocation("EditorUI", profile::Group::Ui);
    profile::beginZone(uiZoneId);
    auto& scene = frame.scene;
    {
        PROFILE_ZONE("ImGuiBeginFrame", Ui);
        imgui.beginFrame();
    }
    {
        PROFILE_ZONE("StatusBarGather", Ui);
        auto statusBarData = statusBar.gather(device, frame.assets, frame.latestCull);
        statusBarData.cameraSpeed = (float) (frame.cameras.controlled->speed * scene.lodMetersPerUnit());
        ui.setStatusBar(statusBarData);
    }
    if (ui.wantsAssetLog()) {
        ui.setAssetLog(frame.assets.log());
    }
    // The Assets window: the selected prim's assets, a go-to, repacks (blocking, as loading the scene is; the rebuilt scene uploads as any
    // change does).
    ui.setHasPrimSelected(!frame.selectedPath.empty());
    if (ui.takeFindSelectedRequest()) {
        ui.selectAssets(scene.assetsUnder(frame.selectedPath));
    }
    if (auto goTo = ui.takeGoToRequest()) {
        auto result = goToAsset(frame.goTo, frame.cam, scene, frame.selectedPath, goTo->id, goTo->all);
        if (!result.error.empty()) {
            ui.setGoToStatus(result.error);
        } else if (goTo->all) {
            ui.setGoToStatus(std::format("{}: all {} prims framed", goTo->id, result.count));
        } else {
            ui.setGoToStatus(std::format("{}: prim {} of {}, {}", goTo->id, result.index + 1, result.count, result.prim));
        }
    }
    if (auto repack = ui.takeRepackRequest(); repack.scene) {
        scene.refresh(scene.assetIds(), true);
    } else if (!repack.ids.empty()) {
        scene.refresh(repack.ids, true);
    }
    {
        // The World window, and what it asked for: a drawn prim selected (one that isn't drawn is only inspected), framed, its asset
        // shown in the Assets window, the LOD window opened.
        PROFILE_ZONE("WorldWindow", Ui);
        auto [showWorld, world] = ui.worldWindow();
        drawWorldWindow(showWorld, world, scene, frame.selectedPath);
        // Any prim may be selected from the tree, as selecting a parent can: framing frames what is drawn under it.
        if (auto select = std::exchange(world.selectRequest, std::nullopt)) {
            frame.selectedPath = *select;
            world.followedSelection = *select;
        }
        // Several prims selected in the tree go with the view's selection, so F and Frame Selected frame them together.
        frame.selectionGroup.clear();
        if (showWorld && world.selected.size() > 1 && world.selected.contains(frame.selectedPath)) {
            frame.selectionGroup.assign(world.selected.begin(), world.selected.end());
        }
        if (std::exchange(world.frameRequest, false)) {
            frame.frameSelected();
        }
        if (auto asset = std::exchange(world.assetRequest, std::nullopt)) {
            ui.selectAssets({*asset});
            ui.openAssetsWindow();
        }
        if (auto under = std::exchange(world.assetsUnderRequest, std::nullopt)) {
            ui.selectAssets(scene.assetsUnder(*under));
            ui.openAssetsWindow();
        }
        if (std::exchange(world.lodWindowRequest, false)) {
            ui.openLodWindow();
        }
    }
    {
        PROFILE_ZONE("LightsWindow", Ui);
        auto [showLights, lights] = ui.lightsWindow();
        auto mode = static_cast<LightingMode>(rendercvars::lightingMode.get());
        const auto& placed = *scene.snapshot().placedScene->lights;
        if (showLights) {
            drawLightsWindow(showLights, lights, lightsReport(placed, scene.snapshot().placedScene->lightsRevision, mode, rendercvars::skyOn.get(), scene.worldUp(), frame.renderThread.latestSceneGpuStats()));
        }
        auto lightsScene = [](const SceneLight& light) {
            return light.state == SceneLightState::Direct || light.state == SceneLightState::Dome || light.state == SceneLightState::Pending;
        };
        drawLightingMarker(mode, frame.readiness.ready && !scene.sceneId().empty() && std::ranges::none_of(placed, lightsScene), !placed.empty());
        if (auto select = std::exchange(lights.selectPrim, std::nullopt)) {
            frame.selectedPath = *select;
        }
    }
    {
        PROFILE_ZONE("ViewUIDraw", Ui);
        auto primPathOf = [&scene](uint32_t prim) -> std::string {
            return scene.primPath(prim);
        };
        auto& results = renderTools.results();
        ui.draw(primPathOf, !frame.selectedPath.empty(), scene.renderWorld(), frame.cam, std::move(results.frameGraph), std::move(results.renderDebug));
    }
    {
        PROFILE_ZONE("LodLabels", Ui);
        const auto& io = ImGui::GetIO();
        auto viewProj = frame.proj * frame.cameras.view->viewMatrix();
        auto& state = tools.state();
        drawLodLabels(state.lod, viewProj, glm::vec2(io.DisplaySize.x, io.DisplaySize.y));
        drawStreamingLabels(state.streaming, viewProj, glm::vec2(io.DisplaySize.x, io.DisplaySize.y));
    }
    if (uicvars::budgetOverlay.get()) {
        PROFILE_ZONE("BudgetOverlay", Ui);
        drawBudgetOverlay(frame.renderThread.latestSceneGpuStats().frameCommands);
    }
    switch (ui.takeEditRequest()) {
        case ViewEditRequest::Deselect:
            frame.deselect();
            break;
        case ViewEditRequest::SelectParent:
            frame.selectParent();
            break;
        case ViewEditRequest::FrameSelected:
            frame.frameSelected();
            break;
        case ViewEditRequest::None:
            break;
    }
    if (auto inspect = ui.takeTextureInspectRequest(); inspect.has_value()) {
        renderTools.setTextureInspect(*inspect);
    }
    if (auto dump = ui.takeTextureDumpRequest(); dump.has_value()) {
        renderTools.requestTextureDump(dump->texture, dump->level, "texture_" + std::to_string(dump->texture) + "_L" + std::to_string(dump->level) + ".png");
    }
    {
        auto& flags = ui.introspection();
        flags.renderDocAvailable = renderDoc.available();
        if (flags.renderDocCaptureRequested) {
            flags.renderDocCaptureRequested = false;
            renderDoc.triggerCapture();
        }
        if (flags.renderDocOpenRequested) {
            flags.renderDocOpenRequested = false;
            if (!renderDoc.openInUi(renderDoc.lastCapture())) {
                LOG_WARNING("Engine", "RenderDocOpenFailed", "renderdoc").text("RenderDoc: no capture to open");
            }
        }
        for (const auto& path : renderDoc.pollNewCaptures()) {
            LOG_EVENT("Engine", "RenderDocCapture", path).text(std::format("RenderDoc capture written: {}", path)).field("frame", (int64_t) frame.frameCounter);
        }
    }
    if (ui.takeScreenshotRequest()) {
        renderTools.requestScreenshot("screenshot_" + std::to_string(frame.frameCounter) + ".png");
    }
    {
        auto& camWindow = ui.cameraWindow();
        if (camWindow.requestFrameScene) {
            camWindow.requestFrameScene = false;
            frame.frameScene();
        }
        if (camWindow.requestFrameSelected) {
            camWindow.requestFrameSelected = false;
            frame.frameSelected();
        }
    }
    // The tools carry out what their windows asked for this frame.
    tools.drawUi(frame);
    {
        PROFILE_ZONE("ImGuiRender", Ui);
        imguiSnapshot = imgui.endFrame();
    }
    if (ui.wantsQuit()) {
        frame.quit = true;
    }
    profile::endZone();
}

auto UiHooks::fillSnapshot(ViewFrame& frame, RenderSnapshot& snapshot) -> void {
    tools.fillSnapshot(frame, snapshot);
    auto uiFrame = std::make_unique<UiFrame>();
    uiFrame->imgui = std::move(imguiSnapshot);
    snapshot.setExtension(uiRender.index(), std::move(uiFrame));
}
