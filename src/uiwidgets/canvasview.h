#pragma once

#include <imgui.h>

namespace uiwidgets {

// A canvas's camera for one frame: world units to screen pixels and back, for the canvas and what a tool draws on it.
struct CanvasView {
    ImVec2 origin;
    ImVec2 size;
    float centreX = 0.0f;
    float centreY = 0.0f;
    float zoom = 1.0f;

    auto toScreen(float x, float y) const -> ImVec2 {
        return ImVec2(origin.x + size.x * 0.5f + (x - centreX) * zoom, origin.y + size.y * 0.5f + (y - centreY) * zoom);
    }
    // A world rectangle on screen: its min in x and y, its max in z and w.
    auto rectToScreen(float x, float y, float width, float height) const -> ImVec4 {
        auto min = toScreen(x, y);
        auto max = toScreen(x + width, y + height);
        return ImVec4(min.x, min.y, max.x, max.y);
    }
    auto toWorld(ImVec2 point) const -> ImVec2 {
        return ImVec2(centreX + (point.x - origin.x - size.x * 0.5f) / zoom, centreY + (point.y - origin.y - size.y * 0.5f) / zoom);
    }
    auto visible(float x, float y, float width, float height) const -> bool {
        auto rect = rectToScreen(x, y, width, height);
        return rect.z >= origin.x && rect.x <= origin.x + size.x && rect.w >= origin.y && rect.y <= origin.y + size.y;
    }
    auto contains(ImVec2 point) const -> bool {
        return point.x >= origin.x && point.x <= origin.x + size.x && point.y >= origin.y && point.y <= origin.y + size.y;
    }
};

} // namespace uiwidgets
