#pragma once

#include "canvascamera.h"
#include "canvasline.h"
#include "canvasview.h"
#include "labelplacer.h"

#include <imgui.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace uiwidgets {

// The world the minimap shows, from (0, 0).
struct MinimapDesc {
    float worldWidth = 1.0f;
    float worldHeight = 1.0f;
    // Without it, the mouse reaches what would be under it and drawMinimap draws nothing: a tool whose whole world is in view.
    bool shown = true;
};

// A rectangle the minimap draws, in world units.
struct MinimapItem {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    ImU32 color = 0;
};

// What the mouse and the keys did on the canvas this frame.
struct CanvasInput {
    // The view after this frame's zoom and drag.
    CanvasView view;
    bool hovered = false;
    // A left click (a press and a release with no drag) off the minimap and off the lines: the tool selects what is under mouseWorld.
    bool clicked = false;
    // A left click on a line drawn last frame: its index; -1 for none.
    int32_t clickedLine = -1;
    // A double click off the minimap and off the lines.
    bool doubleClicked = false;
    ImVec2 mouseWorld;
    // The canvas's window has the keys: it is focused, no text input is, and no popup is open. Nor was one last frame: the Escape that closes a
    // popup is the popup's.
    bool keys = false;
};

// A canvas: a world drawn with ImGui's draw lists that the mouse zooms and drags, with a minimap, lines a hover highlights and a click
// opens, their labels where they leave their box, and the tip by the mouse on the hovered one. The tool draws the world itself; the canvas
// takes the input and draws what every canvas shares. One frame, in order:
//
//   begin -> (the tool's requests to the camera) -> input -> clearLines -> the tool draws, addLine for each line it draws -> hoverLines
//   -> the tool's overlays -> placeLineLabels (with the tool's own labels) -> drawLineTip -> drawMinimap -> end
//
// Without SDL and RPC; the tool's state keeps the camera.
class Canvas {
public:
    // The canvas's area: an invisible button over `size` at the cursor, clipped to it and filled with `background`.
    auto begin(const char* id, ImVec2 size, ImU32 background) -> void;
    // The mouse: the wheel zooms about it, the right button drags the view, a left press on the minimap moves the view while held, a left
    // click selects or opens the line under it. Stops a flight the mouse moves the view in.
    auto input(CanvasCamera& camera, const MinimapDesc& minimap) -> CanvasInput;
    auto drawList() const -> ImDrawList*;
    auto origin() const -> ImVec2;
    auto size() const -> ImVec2;
    auto view() const -> const CanvasView&;
    auto inMinimap(ImVec2 point) const -> bool;

    // The lines of last frame stay until clearLines, so a click this frame opens what was under the mouse.
    auto clearLines() -> void;
    auto addLine(CanvasLine line) -> void;
    auto lines() const -> const std::vector<CanvasLine>&;
    // Finds the line under the mouse within `tolerance` pixels, or else takes `held` (a line a command holds, -1 for none), and draws it
    // brighter and thicker with its far end outlined. Returns it, -1 for none.
    auto hoverLines(float tolerance, int32_t held) -> int32_t;
    auto hoveredLine() const -> int32_t;
    // Each line's label, just outside where it leaves its near end's box, or further along the line when that is taken; the hovered
    // line's first. A label that would cover another is left out.
    auto placeLineLabels(LabelPlacer& placer) -> void;
    // The hovered line's tip: its title and what a click does, by the mouse (or where it leaves its box, when a command holds it).
    auto drawLineTip(std::string_view title, std::string_view action) -> void;
    // The minimap, bottom right: the items and the view's rectangle in `viewColor`.
    auto drawMinimap(std::span<const MinimapItem> items, ImU32 viewColor) -> void;
    auto end() -> void;

private:
    ImDrawList* list = nullptr;
    ImVec2 canvasOrigin;
    ImVec2 canvasSize;
    CanvasView frameView;
    bool hovered = false;
    bool active = false;
    bool activated = false;
    bool released = false;
    // The minimap's rectangle on screen.
    ImVec2 miniMin;
    ImVec2 miniMax;
    bool miniShown = true;
    float miniWidth = 0.0f;
    float miniHeight = 0.0f;
    float worldWidth = 1.0f;
    float worldHeight = 1.0f;
    // A press that moved is no click.
    bool dragging = false;
    // The press is the right button's: a drag pans, a release selects nothing.
    bool panHeld = false;
    // The press started on the minimap: the view follows the mouse until release.
    bool minimapHeld = false;
    ImVec2 dragStart;
    float dragCentreX = 0.0f;
    float dragCentreY = 0.0f;
    std::vector<CanvasLine> drawnLines;
    // The line under the mouse last frame (a click on it opens it), and the one highlighted this frame; -1 for none.
    int32_t mouseLine = -1;
    int32_t highlighted = -1;
    // At the end of last frame.
    bool popupWasOpen = false;
};

} // namespace uiwidgets
