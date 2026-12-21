#pragma once

#include <imgui.h>

#include <array>
#include <optional>
#include <string>

namespace uiwidgets {

// A line the canvas drew this frame that a hover highlights and a click opens: a cubic Bézier on screen, and the rectangles (min x, min y,
// max x, max y) of the box its near end is in, of the near end itself and of the far end. A hover is not taken over either end, where the
// line meets what a click there would select. Its label names the far end where the line leaves the near end's box.
struct CanvasLine {
    std::array<ImVec2, 4> points;
    // The curve runs from the near end or to it.
    bool nearAtStart = true;
    ImVec4 nearBox;
    ImVec4 nearEnd;
    ImVec4 farEnd;
    ImU32 color = 0;
    float thickness = 1.0f;
    // Empty: no label.
    std::string label;
    // Written by Canvas::placeLineLabels: whether the line leaves the near end's box on screen, and whether its label was drawn (one that
    // would cover another label is not).
    bool leaves = false;
    bool labelShown = false;
};

auto bezierAt(const std::array<ImVec2, 4>& points, float t) -> ImVec2;
// The control points of a curve between two screen points with vertical tangents, bent by at least 40 pixels.
auto verticalCurve(ImVec2 from, ImVec2 to) -> std::array<ImVec2, 4>;
// The mouse's distance in pixels from the curve, leaving out the parts over its two ends; FLT_MAX when it is all over them.
auto distanceToLine(const CanvasLine& line, ImVec2 point) -> float;
// Where the curve, followed from its near end, is first `margin` pixels outside the near end's box; none when it never leaves.
auto exitPoint(const CanvasLine& line, float margin) -> std::optional<ImVec2>;
// A colour nearly half way to white, opaque: a hovered line and its far end.
auto brighter(ImU32 color) -> ImU32;

} // namespace uiwidgets
