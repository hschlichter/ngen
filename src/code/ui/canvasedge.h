#pragma once

#include <imgui.h>

#include <array>
#include <optional>

// An edge's shape on screen as the canvas drew it this frame, for its hover and its exit label: a cubic Bézier, and the rectangles (min x,
// min y, max x, max y) of the box the near end is in, of the near end itself and of the far end. A hover is not taken over either end,
// where the edge meets what a click there would select.
struct EdgeShape {
    std::array<ImVec2, 4> points;
    // The curve runs from the near end (an edge out of the selection) or to it (an edge into it).
    bool nearAtStart = true;
    ImVec4 nearBox;
    ImVec4 nearEnd;
    ImVec4 farEnd;
    ImU32 color = 0;
    float thickness = 1.0f;
};

auto bezierAt(const std::array<ImVec2, 4>& points, float t) -> ImVec2;
// The control points drawCurve uses between two screen points: vertical tangents, bent by at least 40 pixels.
auto verticalCurve(ImVec2 from, ImVec2 to) -> std::array<ImVec2, 4>;
// The mouse's distance in pixels from the curve, leaving out the parts over its two ends; FLT_MAX when it is all over them.
auto distanceToEdge(const EdgeShape& shape, ImVec2 point) -> float;
// Where the curve, followed from its near end, is first `margin` pixels outside the near end's box; none when it never leaves.
auto exitPoint(const EdgeShape& shape, float margin) -> std::optional<ImVec2>;
