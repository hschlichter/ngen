#define IMGUI_DEFINE_MATH_OPERATORS
#include "canvasline.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace uiwidgets {

namespace {

constexpr int samples = 48;

auto inside(const ImVec4& rect, ImVec2 point, float margin) -> bool {
    return point.x >= rect.x - margin && point.x <= rect.z + margin && point.y >= rect.y - margin && point.y <= rect.w + margin;
}

auto segmentDistance(ImVec2 a, ImVec2 b, ImVec2 point) -> float {
    ImVec2 ab = b - a;
    float lengthSquared = ab.x * ab.x + ab.y * ab.y;
    float t = 0.0f;
    if (lengthSquared > 0.0f) {
        ImVec2 ap = point - a;
        t = std::clamp((ap.x * ab.x + ap.y * ab.y) / lengthSquared, 0.0f, 1.0f);
    }
    ImVec2 closest = a + ab * t;
    ImVec2 d = point - closest;
    return std::sqrt(d.x * d.x + d.y * d.y);
}

} // namespace

auto bezierAt(const std::array<ImVec2, 4>& points, float t) -> ImVec2 {
    float u = 1.0f - t;
    return points[0] * (u * u * u) + points[1] * (3.0f * u * u * t) + points[2] * (3.0f * u * t * t) + points[3] * (t * t * t);
}

auto verticalCurve(ImVec2 from, ImVec2 to) -> std::array<ImVec2, 4> {
    float bend = std::max(40.0f, std::abs(to.y - from.y) * 0.4f);
    float sign = to.y >= from.y ? 1.0f : -1.0f;
    return {from, ImVec2(from.x, from.y + bend * sign), ImVec2(to.x, to.y - bend * sign), to};
}

auto distanceToLine(const CanvasLine& shape, ImVec2 point) -> float {
    if (inside(shape.nearEnd, point, 0.0f) || inside(shape.farEnd, point, 0.0f)) {
        return FLT_MAX;
    }
    float best = FLT_MAX;
    ImVec2 previous = shape.points[0];
    for (int i = 1; i <= samples; i++) {
        auto next = bezierAt(shape.points, (float) i / (float) samples);
        best = std::min(best, segmentDistance(previous, next, point));
        previous = next;
    }
    return best;
}

auto exitPoint(const CanvasLine& shape, float margin) -> std::optional<ImVec2> {
    for (int i = 0; i <= samples; i++) {
        float t = (float) i / (float) samples;
        auto point = bezierAt(shape.points, shape.nearAtStart ? t : 1.0f - t);
        if (!inside(shape.nearBox, point, margin)) {
            return point;
        }
    }
    return std::nullopt;
}

auto brighter(ImU32 color) -> ImU32 {
    auto c = ImGui::ColorConvertU32ToFloat4(color);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x + (1.0f - c.x) * 0.45f, c.y + (1.0f - c.y) * 0.45f, c.z + (1.0f - c.z) * 0.45f, 1.0f));
}

} // namespace uiwidgets
