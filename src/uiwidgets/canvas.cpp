#define IMGUI_DEFINE_MATH_OPERATORS
#include "canvas.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <optional>

namespace uiwidgets {

namespace {

constexpr ImU32 panelColor = IM_COL32(0x1e, 0x22, 0x29, 0xf0);
constexpr ImU32 tipColor = IM_COL32(0x1e, 0x22, 0x29, 0xf4);
constexpr ImU32 labelColor = IM_COL32(0x17, 0x1a, 0x21, 0xe8);
constexpr ImU32 titleColor = IM_COL32(0xff, 0xff, 0xff, 0xff);
constexpr ImU32 dimTextColor = IM_COL32(0x8a, 0x91, 0x9d, 0xff);

// The minimap's largest size and its distance from the canvas's bottom right corner, in pixels.
constexpr float minimapWidth = 220.0f;
constexpr float minimapHeight = 180.0f;
constexpr float minimapMargin = 12.0f;

auto popupOpen() -> bool {
    return ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
}

} // namespace

auto Canvas::begin(const char* id, ImVec2 size, ImU32 background) -> void {
    canvasOrigin = ImGui::GetCursorScreenPos();
    canvasSize = size;
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    hovered = ImGui::IsItemHovered();
    active = ImGui::IsItemActive();
    activated = ImGui::IsItemActivated();
    released = ImGui::IsItemDeactivated();
    list = ImGui::GetWindowDrawList();
    list->PushClipRect(canvasOrigin, canvasOrigin + canvasSize, true);
    list->AddRectFilled(canvasOrigin, canvasOrigin + canvasSize, background);
}

auto Canvas::input(CanvasCamera& camera, const MinimapDesc& minimap) -> CanvasInput {
    auto& io = ImGui::GetIO();
    auto origin = canvasOrigin;
    auto size = canvasSize;

    // The minimap's rectangle, bottom right: the world's shape, at most minimapWidth by minimapHeight. An empty world is drawn as one unit
    // square, so nothing divides by zero.
    miniShown = minimap.shown;
    worldWidth = std::max(minimap.worldWidth, 1.0f);
    worldHeight = std::max(minimap.worldHeight, 1.0f);
    miniWidth = minimapWidth;
    miniHeight = miniWidth * worldHeight / worldWidth;
    if (miniHeight > minimapHeight) {
        miniHeight = minimapHeight;
        miniWidth = miniHeight * worldWidth / worldHeight;
    }
    // A world much wider than tall: at least a pixel high, as the minimap's drag divides by it.
    miniWidth = std::max(miniWidth, 1.0f);
    miniHeight = std::max(miniHeight, 1.0f);
    miniMin = ImVec2(origin.x + size.x - miniWidth - minimapMargin, origin.y + size.y - miniHeight - minimapMargin);
    miniMax = miniMin + ImVec2(miniWidth, miniHeight);

    // The wheel zooms about the mouse.
    CanvasView view{origin, size, camera.centreX, camera.centreY, camera.zoom};
    if (hovered && io.MouseWheel != 0.0f) {
        camera.flyFrames = 0;
        auto before = view.toWorld(io.MousePos);
        camera.zoom = std::clamp(camera.zoom * std::pow(1.15f, io.MouseWheel), camera.minZoom, camera.maxZoom);
        camera.centreX = before.x - (io.MousePos.x - origin.x - size.x * 0.5f) / camera.zoom;
        camera.centreY = before.y - (io.MousePos.y - origin.y - size.y * 0.5f) / camera.zoom;
    }
    // The right button drags the view; the left selects, and moves the view while held on the minimap.
    if (activated) {
        dragging = false;
        panHeld = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        dragStart = io.MousePos;
        dragCentreX = camera.centreX;
        dragCentreY = camera.centreY;
        minimapHeld = !panHeld && inMinimap(io.MousePos);
    }
    if (active && minimapHeld) {
        float u = std::clamp((io.MousePos.x - miniMin.x) / miniWidth, 0.0f, 1.0f);
        float v = std::clamp((io.MousePos.y - miniMin.y) / miniHeight, 0.0f, 1.0f);
        camera.centreX = u * worldWidth;
        camera.centreY = v * worldHeight;
        dragging = true;
    } else if (active && !panHeld && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        dragging = true;
    } else if (active && panHeld && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 3.0f)) {
        dragging = true;
        camera.flyFrames = 0;
        auto delta = io.MousePos - dragStart;
        camera.centreX = dragCentreX - delta.x / camera.zoom;
        camera.centreY = dragCentreY - delta.y / camera.zoom;
    }
    frameView = CanvasView{origin, size, camera.centreX, camera.centreY, camera.zoom};

    CanvasInput result;
    result.view = frameView;
    result.hovered = hovered;
    result.mouseWorld = frameView.toWorld(io.MousePos);
    // A click on a line drawn last frame opens it; a click anywhere else selects what is under it.
    bool onLine = mouseLine >= 0 && mouseLine < (int32_t) drawnLines.size();
    if (released && !panHeld && !dragging && !minimapHeld) {
        if (onLine) {
            result.clickedLine = mouseLine;
        } else {
            result.clicked = true;
        }
    }
    result.doubleClicked = hovered && !onLine && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !inMinimap(io.MousePos);
    result.keys = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput && !popupOpen() && !popupWasOpen;
    return result;
}

auto Canvas::drawList() const -> ImDrawList* {
    return list;
}

auto Canvas::origin() const -> ImVec2 {
    return canvasOrigin;
}

auto Canvas::size() const -> ImVec2 {
    return canvasSize;
}

auto Canvas::view() const -> const CanvasView& {
    return frameView;
}

auto Canvas::inMinimap(ImVec2 point) const -> bool {
    return miniShown && point.x >= miniMin.x && point.x <= miniMax.x && point.y >= miniMin.y && point.y <= miniMax.y;
}

auto Canvas::clearLines() -> void {
    drawnLines.clear();
}

auto Canvas::addLine(CanvasLine line) -> void {
    drawnLines.push_back(std::move(line));
}

auto Canvas::lines() const -> const std::vector<CanvasLine>& {
    return drawnLines;
}

auto Canvas::hoverLines(float tolerance, int32_t held) -> int32_t {
    auto& io = ImGui::GetIO();
    mouseLine = -1;
    if (hovered && !dragging && !panHeld && !inMinimap(io.MousePos) && !drawnLines.empty()) {
        float best = tolerance;
        for (size_t i = 0; i < drawnLines.size(); i++) {
            float distance = distanceToLine(drawnLines[i], io.MousePos);
            if (distance < best) {
                best = distance;
                mouseLine = (int32_t) i;
            }
        }
    }
    highlighted = mouseLine;
    if (highlighted < 0 && held >= 0 && held < (int32_t) drawnLines.size()) {
        highlighted = held;
    }
    if (highlighted >= 0) {
        const auto& line = drawnLines[(size_t) highlighted];
        const auto& p = line.points;
        auto bright = brighter(line.color);
        list->AddBezierCubic(p[0], p[1], p[2], p[3], bright, line.thickness + 2.5f);
        list->AddRect(ImVec2(line.farEnd.x, line.farEnd.y), ImVec2(line.farEnd.z, line.farEnd.w), bright, 3.0f, 0, 2.5f);
    }
    return highlighted;
}

auto Canvas::hoveredLine() const -> int32_t {
    return highlighted;
}

auto Canvas::placeLineLabels(LabelPlacer& placer) -> void {
    auto* font = ImGui::GetFont();
    std::vector<size_t> order;
    for (size_t i = 0; i < drawnLines.size(); i++) {
        order.push_back(i);
    }
    std::stable_partition(order.begin(), order.end(), [&](size_t i) {
        return (int32_t) i == highlighted;
    });
    for (auto i : order) {
        auto& line = drawnLines[i];
        if (line.label.empty() || line.nearBox.z <= line.nearBox.x) {
            continue;
        }
        if (!exitPoint(line, 14.0f)) {
            continue;
        }
        line.leaves = true;
        auto textSize = font->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, line.label.c_str());
        // Just outside the box, or further along the line when that is taken, so labels of lines leaving side by side spread out.
        std::optional<ImVec4> placed;
        for (float margin : {14.0f, 40.0f, 70.0f, 105.0f, 145.0f}) {
            auto exit = exitPoint(line, margin);
            if (!exit || !frameView.contains(*exit)) {
                continue;
            }
            ImVec4 rect(exit->x - textSize.x * 0.5f - 4.0f, exit->y - textSize.y * 0.5f - 2.0f, exit->x + textSize.x * 0.5f + 4.0f, exit->y + textSize.y * 0.5f + 2.0f);
            if (!placer.overlaps(rect)) {
                placed = rect;
                break;
            }
        }
        if (!placed) {
            continue;
        }
        auto rect = *placed;
        placer.cover(rect);
        line.labelShown = true;
        bool lit = (int32_t) i == highlighted;
        list->AddRectFilled(ImVec2(rect.x, rect.y), ImVec2(rect.z, rect.w), labelColor, 3.0f);
        list->AddRect(ImVec2(rect.x, rect.y), ImVec2(rect.z, rect.w), lit ? brighter(line.color) : line.color, 3.0f, 0, lit ? 1.5f : 1.0f);
        list->AddText(font, 12.0f, ImVec2(rect.x + 4.0f, rect.y + 2.0f), lit ? IM_COL32_WHITE : titleColor, line.label.c_str());
    }
}

auto Canvas::drawLineTip(std::string_view title, std::string_view action) -> void {
    if (highlighted < 0) {
        return;
    }
    auto& io = ImGui::GetIO();
    auto* font = ImGui::GetFont();
    const auto& line = drawnLines[(size_t) highlighted];
    ImVec2 at = io.MousePos + ImVec2(16.0f, 18.0f);
    if (highlighted != mouseLine) {
        at = exitPoint(line, 14.0f).value_or(bezierAt(line.points, 0.5f)) + ImVec2(12.0f, 14.0f);
    }
    const char* titleEnd = title.data() + title.size();
    const char* actionEnd = action.data() + action.size();
    auto titleSize = font->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, title.data(), titleEnd);
    auto actionSize = font->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, action.data(), actionEnd);
    ImVec2 boxSize(std::max(titleSize.x, actionSize.x) + 16.0f, titleSize.y + actionSize.y + 12.0f);
    at.x = std::min(at.x, canvasOrigin.x + canvasSize.x - boxSize.x - 4.0f);
    at.y = std::min(at.y, canvasOrigin.y + canvasSize.y - boxSize.y - 4.0f);
    list->AddRectFilled(at, at + boxSize, tipColor, 4.0f);
    list->AddRect(at, at + boxSize, brighter(line.color), 4.0f, 0, 1.2f);
    list->AddText(font, 13.0f, at + ImVec2(8.0f, 5.0f), IM_COL32_WHITE, title.data(), titleEnd);
    list->AddText(font, 11.5f, at + ImVec2(8.0f, 7.0f + titleSize.y), dimTextColor, action.data(), actionEnd);
}

auto Canvas::drawMinimap(std::span<const MinimapItem> items, ImU32 viewColor) -> void {
    if (!miniShown) {
        return;
    }
    list->AddRectFilled(miniMin - ImVec2(4.0f, 4.0f), miniMax + ImVec2(4.0f, 4.0f), panelColor, 4.0f);
    float scale = miniWidth / worldWidth;
    for (const auto& item : items) {
        list->AddRectFilled(miniMin + ImVec2(item.x, item.y) * scale, miniMin + ImVec2(item.x + item.width, item.y + item.height) * scale, item.color);
    }
    auto topLeft = frameView.toWorld(canvasOrigin);
    auto bottomRight = frameView.toWorld(canvasOrigin + canvasSize);
    ImVec2 vmin(std::max(miniMin.x + topLeft.x * scale, miniMin.x), std::max(miniMin.y + topLeft.y * scale, miniMin.y));
    ImVec2 vmax(std::min(miniMin.x + bottomRight.x * scale, miniMax.x), std::min(miniMin.y + bottomRight.y * scale, miniMax.y));
    list->AddRect(vmin, vmax, viewColor, 0.0f, 0, 1.5f);
}

auto Canvas::end() -> void {
    popupWasOpen = popupOpen();
    list->PopClipRect();
}

} // namespace uiwidgets
