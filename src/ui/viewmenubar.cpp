#include "viewmenubar.h"
#include "uistyle.h"

#include "cvarwindow.h"
#include "debugview.h"
#include "rendercvars.h"

#include <imgui.h>

#include <format>
#include <string>

auto drawViewMenuBar(ViewMenuBarState& state) -> void {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Quit")) {
            state.requestQuit = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Deselect", "Z", false, state.hasSelection)) {
            state.requestDeselect = true;
        }
        if (ImGui::MenuItem("Select Parent", "R", false, state.hasSelection)) {
            state.requestSelectParent = true;
        }
        if (ImGui::MenuItem("Frame Selected", "F", false, state.hasSelection)) {
            state.requestFrameSelected = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Show Guides", nullptr, &state.showGuides);
        ImGui::MenuItem("Show Proxies", nullptr, &state.showProxies);
        ImGui::Separator();
        ImGui::MenuItem("Show Grid", nullptr, &state.showGrid);
        ImGui::MenuItem("Show Origin", nullptr, &state.showOrigin);
        ImGui::MenuItem("Show Gizmos", nullptr, &state.showGizmo);
        ImGui::MenuItem("Show AABBs", nullptr, &state.showAABBs);
        ImGui::MenuItem("Show Selected AABB", nullptr, &state.showSelectedAABB);
        ImGui::MenuItem("Show Light Gizmos", nullptr, &state.showLightGizmos);
        cvarMenuItem("Frame Budget", "Ctrl+B", "ui.overlay.budget");
        ImGui::Separator();
        ImGui::MenuItem("Depth Prepass", nullptr, &state.depthPrepass);
        ImGui::MenuItem("Show Buffer Overlay", "Ctrl+1", &state.showBufferOverlay);
        ImGui::MenuItem("Show Shadow Overlay", "Ctrl+2", &state.showShadowOverlay);
        bool preview = rendercvars::lightingMode.get() == (size_t) LightingMode::Preview;
        if (ImGui::MenuItem("Preview Lighting", nullptr, preview)) {
            (void) rendercvars::lightingMode.set((size_t) (preview ? LightingMode::Scene : LightingMode::Preview));
        }
        ImGui::MenuItem("Anti-Aliasing (FXAA)", nullptr, &state.antiAliasing);
        ImGui::Separator();
        cvarMenuItem("Follow Ground", "G", "view.camera.follow");
        bool debugCamera = cvarMenuItem("Debug Camera", "Ctrl+D", "tools.debugcamera.on");
        cvarMenuItem("Controls Move Main Camera", "C", "tools.debugcamera.controlMain", debugCamera);
        ImGui::Separator();
        ImGui::Text("View Mode");
        uistyle::radioButton("Albedo", &state.viewMode, 1);
        uistyle::radioButton("Normals", &state.viewMode, 2);
        uistyle::radioButton("Depth", &state.viewMode, 3);
        uistyle::radioButton("Shadow Factor", &state.viewMode, 4);
        uistyle::radioButton("Shadow Map", &state.viewMode, 5);
        uistyle::radioButton("Shadow UV", &state.viewMode, 6);
        uistyle::radioButton("World Pos", &state.viewMode, 7);
        uistyle::radioButton("Mip Level (Ctrl+3)", &state.viewMode, 8);
        uistyle::radioButton("Cascades", &state.viewMode, 9);
        uistyle::radioButton("LOD Level (Ctrl+4)", &state.viewMode, 10);
        uistyle::radioButton("Depth Pyramid (occlusion)", &state.viewMode, 11);
        uistyle::radioButton("Roughness", &state.viewMode, 12);
        uistyle::radioButton("Metallic", &state.viewMode, 13);
        uistyle::radioButton("Occlusion", &state.viewMode, 14);
        uistyle::radioButton("Direct diffuse", &state.viewMode, 15);
        uistyle::radioButton("Direct specular", &state.viewMode, 16);
        uistyle::radioButton("Exposure", &state.viewMode, 17);
        uistyle::radioButton("Lit (Ctrl+5: everything off, again to restore)", &state.viewMode, 0);
        ImGui::Separator();
        ImGui::Text("Debug View");
        // The views with a key (ViewUI::toggleShortcuts) show it.
        for (int i = 0; i < (int) debugViewCount; i++) {
            const char* key = nullptr;
            switch ((DebugView) i) {
                case DebugView::Wireframe:
                    key = "1";
                    break;
                case DebugView::TriangleSize:
                    key = "2";
                    break;
                case DebugView::Overdraw:
                    key = "3";
                    break;
                case DebugView::InstanceId:
                    key = "4";
                    break;
                case DebugView::Streaming:
                    key = "5";
                    break;
                default:
                    break;
            }
            auto label = key != nullptr ? std::format("{} ({})", debugViewLabels[i], key) : std::string(debugViewLabels[i]);
            uistyle::radioButton(label.c_str(), &state.debugView, i);
        }
        ImGui::EndMenu();
    }
    // Every window, in the menu of what it shows: the scene and its loading, the renderer, the frame's cost, the settings.
    if (ImGui::BeginMenu("Scene")) {
        ImGui::MenuItem("World", "Ctrl+H", &state.showWorld);
        ImGui::MenuItem("Camera", "Ctrl+C", &state.showCamera);
        ImGui::MenuItem("Lights", nullptr, &state.showLights);
        ImGui::MenuItem("LOD", "Ctrl+L", &state.showLod);
        ImGui::MenuItem("Streaming", "Ctrl+S", &state.showStreaming);
        ImGui::MenuItem("Assets", "Ctrl+A", &state.showAssets);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Render")) {
        ImGui::MenuItem("Render Debug", nullptr, &state.showRenderDebug);
        ImGui::MenuItem("Culling", nullptr, &state.showCulling);
        ImGui::MenuItem("GPU Scene", nullptr, &state.introspection.gpuScene);
        ImGui::MenuItem("Frame Graph", nullptr, &state.showFrameGraph);
        ImGui::MenuItem("Frame Debugger", nullptr, &state.introspection.frameDebugger);
        ImGui::MenuItem("Capture", nullptr, &state.introspection.capture);
        ImGui::SeparatorText("RenderDoc");
        if (ImGui::MenuItem("Capture Frame", nullptr, false, state.introspection.renderDocAvailable)) {
            state.introspection.renderDocCaptureRequested = true;
        }
        if (ImGui::MenuItem("Open Last Capture", nullptr, false, state.introspection.renderDocAvailable)) {
            state.introspection.renderDocOpenRequested = true;
        }
        if (!state.introspection.renderDocAvailable) {
            ImGui::TextDisabled("RenderDoc not loaded (start with --renderdoc)");
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Perf")) {
        ImGui::MenuItem("Performance", "Ctrl+P", &state.showPerformance);
        ImGui::MenuItem("Counters", nullptr, &state.introspection.counters);
        ImGui::MenuItem("Memory", nullptr, &state.introspection.memory);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Settings")) {
        ImGui::MenuItem("Cvars", nullptr, &state.showCvars);
        ImGui::Separator();
        ImGui::MenuItem("Status Bar", nullptr, &state.showStatusBar);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}
