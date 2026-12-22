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
