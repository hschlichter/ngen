#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace uiwidgets {

// The frames a camera flight takes: the same every time, so a script's screenshot after one is the same picture.
inline constexpr uint32_t flyFrameCount = 15;

// A canvas's camera, without ImGui, so a tool's state and its commands hold it: the world point at the viewport's centre, the screen pixels
// per world unit, a flight under way and a move a command asked for. The canvas widget changes it by the mouse; the tool by requests,
// before the widget's input each frame.
struct CanvasCamera {
    float centreX = 0.0f;
    float centreY = 0.0f;
    float zoom = 0.1f;
    float minZoom = 0.02f;
    float maxZoom = 6.0f;
    // A move of the view by screen pixels, right and down, as a drag the other way would make; taken by takePan() once no flight runs.
    float panX = 0.0f;
    float panY = 0.0f;
    // The flight: frames left, and where it ends.
    uint32_t flyFrames = 0;
    float flyX = 0.0f;
    float flyY = 0.0f;
    float flyZoom = 1.0f;

    // Shows a world rectangle in 80 % of a viewport, zoomed in no further than `mostZoom`.
    auto frameRect(float viewWidth, float viewHeight, float x, float y, float width, float height, float mostZoom) -> void {
        float zoomX = viewWidth * 0.8f / std::max(width, 1.0f);
        float zoomY = viewHeight * 0.8f / std::max(height, 1.0f);
        zoom = std::clamp(std::min({zoomX, zoomY, mostZoom}), minZoom, maxZoom);
        centreX = x + width * 0.5f;
        centreY = y + height * 0.5f;
    }

    // Shows the whole of a world rectangle, nearly filling the viewport: the overview. It may zoom out past minZoom to show it all, never in
    // past maxZoom; an empty rectangle or viewport (a collapsed pane) keeps a zoom that can be divided by.
    auto fitRect(float viewWidth, float viewHeight, float x, float y, float width, float height) -> void {
        frameRect(viewWidth, viewHeight, x, y, width, height, maxZoom);
        float fit = std::min(viewWidth / std::max(width, 1.0f), viewHeight / std::max(height, 1.0f)) * 0.97f;
        if (std::isfinite(fit) && fit > 0.0f) {
            zoom = std::min(fit, maxZoom);
        }
    }

    // Starts a flight to a world point and zoom, over flyFrameCount frames.
    auto flyTo(float x, float y, float endZoom) -> void {
        flyX = x;
        flyY = y;
        flyZoom = endZoom;
        flyFrames = flyFrameCount;
    }

    // One frame of the flight under way: a share of what is left, so it slows as it lands.
    auto stepFlight() -> void {
        if (flyFrames == 0) {
            return;
        }
        float t = 1.0f / (float) flyFrames;
        centreX += (flyX - centreX) * t;
        centreY += (flyY - centreY) * t;
        zoom *= std::pow(flyZoom / zoom, t);
        flyFrames--;
    }

    // Takes the pan a command asked for, once no flight runs, so it moves from where a flight ends.
    auto takePan() -> void {
        if (flyFrames != 0 || (panX == 0.0f && panY == 0.0f)) {
            return;
        }
        centreX += panX / zoom;
        centreY += panY / zoom;
        panX = 0.0f;
        panY = 0.0f;
    }
};

} // namespace uiwidgets
