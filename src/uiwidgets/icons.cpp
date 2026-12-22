#include "icons.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>

namespace uiwidgets {

namespace {

// A point of the icon's unit square on screen.
struct Square {
    ImVec2 min;
    float size = 0.0f;

    auto at(float x, float y) const -> ImVec2 {
        return ImVec2(min.x + x * size, min.y + y * size);
    }
};

auto drawWindows(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The window behind: only what the front one leaves showing, its top and right edges, and its title bar.
    std::array<ImVec2, 5> back = {square.at(0.30f, 0.38f), square.at(0.30f, 0.10f), square.at(0.92f, 0.10f), square.at(0.92f, 0.62f), square.at(0.70f, 0.62f)};
    drawList->AddPolyline(back.data(), (int) back.size(), colour, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.30f, 0.10f), square.at(0.92f, 0.22f), colour);
    // The window in front, with its title bar.
    drawList->AddRect(square.at(0.08f, 0.38f), square.at(0.70f, 0.90f), colour, 0.0f, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.08f, 0.38f), square.at(0.70f, 0.50f), colour);
}

auto drawOverlays(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The top layer filled, the two under it as their front edges.
    drawList->AddQuadFilled(square.at(0.50f, 0.10f), square.at(0.92f, 0.31f), square.at(0.50f, 0.52f), square.at(0.08f, 0.31f), colour);
    std::array<ImVec2, 3> middle = {square.at(0.08f, 0.50f), square.at(0.50f, 0.71f), square.at(0.92f, 0.50f)};
    drawList->AddPolyline(middle.data(), (int) middle.size(), colour, ImDrawFlags_None, thickness);
    std::array<ImVec2, 3> bottom = {square.at(0.08f, 0.69f), square.at(0.50f, 0.90f), square.at(0.92f, 0.69f)};
    drawList->AddPolyline(bottom.data(), (int) bottom.size(), colour, ImDrawFlags_None, thickness);
}

auto drawViewMode(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A sphere lit from the right: its outline, its left half in shadow (filled).
    auto centre = square.at(0.5f, 0.5f);
    float radius = 0.40f * square.size;
    drawList->AddCircle(centre, radius, colour, 0, thickness);
    drawList->PathArcTo(centre, radius, std::numbers::pi_v<float> * 0.5f, std::numbers::pi_v<float> * 1.5f);
    drawList->PathFillConvex(colour);
}

// A filled arrowhead with its point at `tip`, pointing along `direction` (a unit vector), `length` long and as wide.
auto arrowhead(ImDrawList* drawList, ImVec2 tip, ImVec2 direction, float length, ImU32 colour) -> void {
    auto base = ImVec2(tip.x - direction.x * length, tip.y - direction.y * length);
    auto side = ImVec2(-direction.y * length * 0.5f, direction.x * length * 0.5f);
    drawList->AddTriangleFilled(tip, ImVec2(base.x + side.x, base.y + side.y), ImVec2(base.x - side.x, base.y - side.y), colour);
}

auto drawReconnect(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // Most of a circle, clockwise on screen from just right of the top, and an arrowhead where it ends.
    auto centre = square.at(0.5f, 0.52f);
    float radius = 0.33f * square.size;
    float start = -std::numbers::pi_v<float> * 0.5f + 0.6f;
    float end = start + 2.0f * std::numbers::pi_v<float> - 1.6f;
    drawList->PathArcTo(centre, radius, start, end);
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    auto tip = ImVec2(centre.x + std::cos(end) * radius, centre.y + std::sin(end) * radius);
    // Along the circle where it ends, and away from its centre.
    auto along = ImVec2(-std::sin(end), std::cos(end));
    auto out = ImVec2(std::cos(end), std::sin(end));
    float head = 0.26f * square.size;
    auto point = ImVec2(tip.x + along.x * head, tip.y + along.y * head);
    auto outer = ImVec2(tip.x + out.x * head * 0.6f, tip.y + out.y * head * 0.6f);
    auto inner = ImVec2(tip.x - out.x * head * 0.6f, tip.y - out.y * head * 0.6f);
    drawList->AddTriangleFilled(point, outer, inner, colour);
}

auto drawSelect(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A mouse pointer leaning left: its head a triangle, its tail a bar down and to the right.
    drawList->AddTriangleFilled(square.at(0.22f, 0.04f), square.at(0.22f, 0.80f), square.at(0.78f, 0.60f), colour);
    drawList->AddQuadFilled(square.at(0.38f, 0.62f), square.at(0.54f, 0.56f), square.at(0.72f, 0.90f), square.at(0.56f, 0.96f), colour);
    (void) thickness;
}

auto drawMove(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // A cross with an arrowhead at each end.
    float head = 0.24f * square.size;
    drawList->AddLine(square.at(0.5f, 0.18f), square.at(0.5f, 0.82f), colour, thickness);
    drawList->AddLine(square.at(0.18f, 0.5f), square.at(0.82f, 0.5f), colour, thickness);
    arrowhead(drawList, square.at(0.5f, 0.0f), ImVec2(0.0f, -1.0f), head, colour);
    arrowhead(drawList, square.at(0.5f, 1.0f), ImVec2(0.0f, 1.0f), head, colour);
    arrowhead(drawList, square.at(0.0f, 0.5f), ImVec2(-1.0f, 0.0f), head, colour);
    arrowhead(drawList, square.at(1.0f, 0.5f), ImVec2(1.0f, 0.0f), head, colour);
}

auto drawRotate(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // An axis upright through the middle, and an orbit round it seen from a little above, most of the way round, with an arrowhead where it
    // ends at the front.
    drawList->AddLine(square.at(0.5f, 0.02f), square.at(0.5f, 0.98f), colour, thickness);
    auto centre = square.at(0.5f, 0.55f);
    float radiusX = 0.46f * square.size;
    float radiusY = 0.22f * square.size;
    float pi = std::numbers::pi_v<float>;
    float start = pi * 0.75f;
    float end = start + pi * 1.55f;
    constexpr int segments = 24;
    for (int i = 0; i <= segments; i++) {
        float angle = start + (end - start) * (float) i / (float) segments;
        drawList->PathLineTo(ImVec2(centre.x + std::cos(angle) * radiusX, centre.y + std::sin(angle) * radiusY));
    }
    drawList->PathStroke(colour, ImDrawFlags_None, thickness);
    auto tip = ImVec2(centre.x + std::cos(end) * radiusX, centre.y + std::sin(end) * radiusY);
    auto along = ImVec2(-std::sin(end) * radiusX, std::cos(end) * radiusY);
    float length = std::sqrt(along.x * along.x + along.y * along.y);
    float head = 0.30f * square.size;
    auto direction = ImVec2(along.x / length, along.y / length);
    arrowhead(drawList, ImVec2(tip.x + direction.x * head * 0.6f, tip.y + direction.y * head * 0.6f), direction, head, colour);
}

auto drawScale(ImDrawList* drawList, const Square& square, ImU32 colour, float thickness) -> void {
    // The large box's outline, the small box filled in its lower left corner, and an arrow from the small one's corner to the large one's.
    drawList->AddRect(square.at(0.06f, 0.06f), square.at(0.94f, 0.94f), colour, 0.0f, ImDrawFlags_None, thickness);
    drawList->AddRectFilled(square.at(0.06f, 0.56f), square.at(0.44f, 0.94f), colour);
    drawList->AddLine(square.at(0.44f, 0.56f), square.at(0.70f, 0.30f), colour, thickness);
    arrowhead(drawList, square.at(0.80f, 0.20f), ImVec2(0.7071f, -0.7071f), 0.26f * square.size, colour);
}

} // namespace

auto drawIcon(ImDrawList* drawList, ImVec2 min, float size, Icon icon, ImU32 colour) -> void {
    Square square{.min = min, .size = size};
    float thickness = std::max(1.0f, size * 0.09f);
    switch (icon) {
        case Icon::Windows:
            drawWindows(drawList, square, colour, thickness);
            break;
        case Icon::Overlays:
            drawOverlays(drawList, square, colour, thickness);
            break;
        case Icon::ViewMode:
            drawViewMode(drawList, square, colour, thickness);
            break;
        case Icon::Reconnect:
            drawReconnect(drawList, square, colour, thickness);
            break;
        case Icon::Select:
            drawSelect(drawList, square, colour, thickness);
            break;
        case Icon::Move:
            drawMove(drawList, square, colour, thickness);
            break;
        case Icon::Rotate:
            drawRotate(drawList, square, colour, thickness);
            break;
        case Icon::Scale:
            drawScale(drawList, square, colour, thickness);
            break;
    }
}

auto iconButton(const char* id, Icon icon, const char* tooltip, bool on) -> bool {
    float side = ImGui::GetFrameHeight();
    if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    auto label = std::string("##") + id;
    bool clicked = ImGui::Button(label.c_str(), ImVec2(side, side));
    if (on) {
        ImGui::PopStyleColor();
    }
    float padding = std::floor(side * 0.2f);
    auto min = ImGui::GetItemRectMin();
    drawIcon(ImGui::GetWindowDrawList(), ImVec2(min.x + padding, min.y + padding), side - 2.0f * padding, icon, ImGui::GetColorU32(ImGuiCol_Text));
    if (tooltip != nullptr && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tooltip);
    }
    return clicked;
}

} // namespace uiwidgets
