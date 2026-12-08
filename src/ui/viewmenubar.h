#pragma once

#include "introspectionflags.h"

// ngen-view's menu bar: File (Quit), Edit (selection and tools), View (purposes, overlays, buffer and debug views), then one menu per
// domain holding its windows: Scene, Render (the RenderDoc capture with it), Perf and Settings. The flags are ViewUI's; the menus edit them in place.
struct ViewMenuBarState {
    bool hasSelection;
    int& tool; // ViewTool
    bool& requestDeselect;
    bool& requestSelectParent;
    bool& requestFrameSelected;
    bool& showGrid;
    bool& showOrigin;
    bool& showGizmo;
    bool& showAABBs;
    bool& showSelectedAABB;
    bool& showLightGizmos;
    bool& showGuides;
    bool& showProxies;
    bool& depthPrepass;
    int& viewMode;
    int& debugView; // DebugView
    bool& showBufferOverlay;
    bool& showShadowOverlay;
    bool& antiAliasing;
    bool& showFrameGraph;
    bool& showPerformance;
    bool& showCvars;
    bool& showStatusBar;
    bool& showRenderDebug;
    bool& showCamera;
    bool& showCulling;
    bool& showAssets;
    bool& showHierarchy;
    bool& showLod;
    bool& showStreaming;
    IntrospectionFlags& introspection;
    bool& requestQuit;
};

auto drawViewMenuBar(ViewMenuBarState& state) -> void;
