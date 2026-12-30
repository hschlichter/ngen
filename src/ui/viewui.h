#pragma once

#include "assetswindow.h"
#include "camerawindow.h"
#include "capturewindow.h"
#include "counterswindow.h"
#include "cullingwindow.h"
#include "cvar.h"
#include "cvarwindow.h"
#include "debugviewwindow.h"
#include "framedebuggerwindow.h"
#include "framegraphdebug.h"
#include "gpuscenewindow.h"
#include "introspectionflags.h"
#include "lightswindow.h"
#include "lodwindow.h"
#include "memorywindow.h"
#include "overlays.h"
#include "performancewindow.h"
#include "renderdebugwindow.h"
#include "statusbar.h"
#include "streamingwindow.h"
#include "tools.h"
#include "worldwindow.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct Camera;
struct RenderWorld;

// A selection command from the Edit menu, for the view to carry out.
enum class ViewEditRequest : uint8_t {
    None,
    Deselect,
    SelectParent,
    FrameSelected,
};

// ngen-view's UI: the menu bar (the overlays' switches among it), the status bar, the camera window and the introspection windows (frame graph,
// performance, render debug, culling, capture, frame debugger, GPU scene, counters, memory). It edits the settings the view renders
// with; the view reads them each frame. Prims are named by the path `primPath` gives for an instance's prim index.
class FramePacing;
class ViewUI {
public:
    // `hasSelection` enables the Edit menu's selection items.
    auto draw(const PrimPathOf& primPath,
              bool hasSelection,
              const RenderWorld& renderWorld,
              Camera& camera,
              std::optional<FrameGraphDebugSnapshot> freshFrameGraphSnap,
              std::optional<RenderDebugSnapshot> freshRenderDebugSnap) -> void;

    // The Edit menu's request this frame, once.
    auto takeEditRequest() -> ViewEditRequest;

    auto wantsQuit() const -> bool { return requestQuit; }

    auto introspection() -> IntrospectionFlags& { return introspectionFlags; }
    // Whether any open window reads the render debug snapshot.
    auto wantsRenderDebug() const -> bool { return showRenderDebugWindow || introspectionFlags.memory; }
    // Whether any open window reads the frame graph debug snapshot.
    auto wantsFrameGraphDebug() const -> bool { return showFrameGraphWindow || introspectionFlags.capture; }
    // Frame Debugger: a frame capture was asked for (cleared by the call), and one arrived.
    auto takeFrameDebugRequest() -> bool { return std::exchange(frameDebuggerState.requestCapture, false); }
    auto onFrameDebugCapture(FrameDebugCapture capture) -> void;
    // Capture watches of the open introspection windows, and their results.
    auto captureWatches() const -> std::vector<CaptureWatch>;
    auto onCaptureResult(CaptureResult result) -> void;
    auto wantsCounters() const -> bool { return introspectionFlags.counters; }
    auto onCounters(GpuCounters counters) -> void { addCountersFrame(countersState, std::move(counters)); }
    // The latest cull result, for the Culling and GPU Scene windows; the caller keeps it alive while the UI draws.
    auto setCullResult(const CullResult& cull) -> void { cullResult = &cull; }

    // The windows view.window opens and closes, by name.
    static constexpr std::array windowNames = {"memory", "capture", "framedebugger", "gpuscene", "counters", "shaders", "culling", "assets", "lod", "streaming", "camera", "lights", "renderdebug", "framegraph", "performance", "cvars", "world"};
    // Every window the menu bar opens, in its order: its name (windowNames'), its title, and the menu it is in. view.ui.windows lists them,
    // so a hosted view's editor can open them from its 3D View pane.
    struct WindowInfo {
        const char* name;
        const char* title;
        const char* menu;
    };
    static constexpr std::array<WindowInfo, 16> menuWindows = {{
        {"world", "World", "Scene"},
        {"camera", "Camera", "Scene"},
        {"lights", "Lights", "Scene"},
        {"lod", "LOD", "Scene"},
        {"streaming", "Streaming", "Scene"},
        {"assets", "Assets", "Scene"},
        {"renderdebug", "Render Debug", "Render"},
        {"culling", "Culling", "Render"},
        {"gpuscene", "GPU Scene", "Render"},
        {"framegraph", "Frame Graph", "Render"},
        {"framedebugger", "Frame Debugger", "Render"},
        {"capture", "Capture", "Render"},
        {"performance", "Performance", "Perf"},
        {"counters", "Counters", "Perf"},
        {"memory", "Memory", "Perf"},
        {"cvars", "Cvars", "Settings"},
    }};
    // A view the editor hosts (--host): no menu bar and no status bar (the editor's 3D View pane opens the windows, its status line shows
    // the status), the hosted style (uistyle::applyHosted), and of the shortcuts only the debug views' 1 to 5; the editor owns the rest.
    auto setHosted(bool on) -> void { hosted = on; }
    // The main loop's frame limiter, for the Performance window's pacing line.
    auto setPacing(const FramePacing* framePacing) -> void { pacing = framePacing; }
    auto isHosted() const -> bool { return hosted; }
    // What the status bar shows, as one line (view.status).
    auto statusLine() const -> std::string;
    auto statusData() const -> const StatusBarData& { return statusBarData; }
    // Whether a window is open, by its name in windowNames; null for an unknown name.
    auto windowFlag(std::string_view name) -> bool*;
    // Opens or closes a window by its name in windowNames; false for an unknown name.
    auto setIntrospectionWindow(std::string_view name, bool on) -> bool;
    // Screenshot requested from the UI (button or F12); main hands it to the renderer.
    auto takeScreenshotRequest() -> bool { return std::exchange(screenshotRequested, false); }
    auto requestScreenshot() -> void { screenshotRequested = true; }
    // The Assets window's rows: the application sets them each frame while the window is open.
    auto wantsAssetLog() const -> bool { return showAssetsWindow; }
    auto setAssetLog(std::vector<AssetLogEntry> log) -> void { assetLog = std::move(log); }
    // The repacks the Assets window asked for this frame, once: asset ids, and whether the whole scene.
    struct RepackRequest {
        std::vector<std::string> ids;
        bool scene = false;
    };
    // A "go to" the Assets window asked for this frame, once; the answer shows in the window.
    auto takeGoToRequest() -> std::optional<AssetsWindowState::GoTo> { return std::exchange(assetsState.goToRequested, std::nullopt); }
    auto setGoToStatus(std::string status) -> void { assetsState.goToStatus = std::move(status); }
    auto setAssetSnapshot(std::function<const SceneSnapshot&()> snapshot) -> void { assetsState.snapshot = std::move(snapshot); }
    auto setAssetPrimCount(std::function<size_t(const std::string&)> primCount) -> void { assetsState.primCount = std::move(primCount); }
    // Whether the view has a prim selected, for the Assets window's "Selected prim's assets"; and that button's press, once.
    auto setHasPrimSelected(bool selected) -> void { assetsState.hasPrimSelected = selected; }
    auto takeFindSelectedRequest() -> bool { return std::exchange(assetsState.findSelectedRequested, false); }
    // Selects these rows in the Assets window, alone, and shows only them.
    auto selectAssets(const std::vector<std::string>& ids) -> void {
        assetsState.selected = {ids.begin(), ids.end()};
        assetsState.anchor = ids.empty() ? std::string() : ids.front();
        assetsState.showSelectedOnly = !ids.empty();
    }
    auto takeRepackRequest() -> RepackRequest {
        RepackRequest request{.ids = std::exchange(assetsState.repackRequested, {}), .scene = std::exchange(assetsState.repackSceneRequested, false)};
        return request;
    }
    // What the status bar shows next frame; the application sets it each frame.
    auto setStatusBar(const StatusBarData& data) -> void { statusBarData = data; }
    auto cameraWindow() -> CameraWindowState& { return cameraState; }
    // The tools' state and the camera modes' the windows draw and edit; the application owns them. Windows over them are drawn once bound.
    auto bindTools(ToolsState& state, CameraModesState& modes) -> void {
        tools = &state;
        cameraModes = &modes;
    }
    auto wantsStreamingWindow() const -> bool { return showStreamingWindow; }
    // Whether the LOD and Camera windows are open: their lists are built from the scene only then.
    auto wantsLodWindow() const -> bool { return showLodWindow; }
    auto wantsCameraWindow() const -> bool { return showCameraWindow; }
    // The World window: drawn by the caller, which holds the scene and the selection (UiHooks::drawUi); its show flag and state are here.
    auto worldWindow() -> std::pair<bool&, WorldWindowState&> { return {showWorldWindow, worldState}; }
    auto openAssetsWindow() -> void { showAssetsWindow = true; }
    auto openLodWindow() -> void { showLodWindow = true; }
    // The Lights window and the lighting marker over the view: drawn by the caller, which holds the scene (UiHooks::drawUi).
    auto lightsWindow() -> std::pair<bool&, LightsWindowState&> { return {showLightsWindow, lightsState}; }
    // A texture inspector selection changed in the Render Debug window; main forwards it to the render thread.
    auto takeTextureInspectRequest() -> std::optional<TextureInspectRequest>;
    // "Dump level" in the inspector: the material and level, once.
    auto takeTextureDumpRequest() -> std::optional<TextureInspectRequest>;

private:
    // The window and view toggles' keys, routed through ImGui so typing in a field doesn't trigger them and a focused window's own chord
    // (the Assets window's Ctrl+A) wins: Ctrl+D the debug camera; Ctrl+P/C/S/L/A/H the Performance, Camera, Streaming, LOD, Assets and World
    // windows; 1-5 the wireframe, triangle size, overdraw, instance and streaming debug views; Ctrl+1/2 the buffer and shadow overlays,
    // Ctrl+3/4 the mip and LOD level views; Ctrl+5 back to the plain lit image, and again to what was on. Hosted, only 1-5: the editor owns
    // the Ctrl chords.
    auto toggleShortcuts() -> void;
    // What Ctrl+5 turned off, restored when it is pressed again with nothing on since.
    struct PlainLit {
        int viewMode = 0;
        int debugView = 0;
        bool bufferOverlay = false;
        bool shadowOverlay = false;
    };
    std::optional<PlainLit> beforePlainLit;
    bool hosted = false;
    bool deselectRequested = false;
    bool selectParentRequested = false;
    bool frameSelectedRequested = false;
    bool showFrameGraphWindow = false;
    bool showPerformanceWindow = false;
    bool showCvarWindow = false;
    CvarWindowState cvarState;
    bool showStatusBar = true;
    StatusBarData statusBarData;
    bool showRenderDebugWindow = false;
    bool showCameraWindow = false;
    bool showCullingWindow = false;
    bool showAssetsWindow = false;
    bool showWorldWindow = false;
    WorldWindowState worldState;
    bool showLightsWindow = false;
    LightsWindowState lightsState;
    bool showLodWindow = false;
    LodWindowState lodWindowState;
    bool showStreamingWindow = false;
    StreamingWindowState streamingWindowState;
    ToolsState* tools = nullptr;
    CameraModesState* cameraModes = nullptr;
    std::vector<AssetLogEntry> assetLog;
    AssetsWindowState assetsState;
    static inline const CullResult noCullResult = {};
    const CullResult* cullResult = &noCullResult;
    bool screenshotRequested = false;
    CameraWindowState cameraState;
    bool requestQuit = false;
    std::optional<FrameGraphDebugSnapshot> fgLastSnapshot;
    std::optional<uint32_t> fgSelectedPass;
    std::optional<uint32_t> fgSelectedResource;
    PerformanceWindowState performanceState;
    const FramePacing* pacing = nullptr;
    std::optional<RenderDebugSnapshot> renderDebugLast;
    uint32_t renderDebugSelectedPrim = 0; // an instance picked in the Render Debug window's list
    IntrospectionFlags introspectionFlags;
    MemoryWindowState memoryWindowState;
    CaptureWindowState captureWindowState;
    FrameDebuggerState frameDebuggerState;
    GpuSceneWindowState gpuSceneState;
    CountersWindowState countersState;
    DebugViewWindowState debugViewState;
    RenderDebugDrawState renderDebugDraws;
};
