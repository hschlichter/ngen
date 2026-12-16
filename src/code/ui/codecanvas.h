#pragma once

#include "canvasstate.h"
#include "codeproject.h"
#include "flowcard.h"
#include "flowlayer.h"

#include <imgui.h>

#include <string>

// The canvas: the whole code graph drawn with ImGui's draw lists, dragged and zoomed. What it draws follows the zoom (CanvasState's
// detail): boxes with file miniatures, then file names, then symbols. A selection draws its edges across the canvas. Draws only what is
// on screen.

auto kindColor(NodeKind kind) -> ImU32;
auto kindColorVec(NodeKind kind) -> ImVec4;

class CodeCanvas {
public:
    // Draws into the current window's remaining area `size` and handles its input. `model` may be null while the first index runs.
    auto draw(const CodeModel* model, CanvasState& canvas, ImVec2 size) -> void;

private:
    auto applyRequests(const CodeModel& model, CanvasState& canvas, ImVec2 size) -> void;
    auto hitTest(const CodeModel& model, float worldX, float worldY) const -> NodeId;
    auto frameRect(CanvasState& canvas, ImVec2 size, float x, float y, float width, float height, float maxZoom) -> void;

    FlowLayer flowLayer;
    FlowCard flowCard;
    bool dragging = false;
    // The press started on the minimap: the view follows the mouse until release.
    bool minimapHeld = false;
    ImVec2 dragStart;
    float dragCentreX = 0.0f;
    float dragCentreY = 0.0f;
};
