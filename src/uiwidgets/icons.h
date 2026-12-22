#pragma once

#include <imgui.h>

namespace uiwidgets {

// Icons drawn as lines and shapes in the draw list, in the text colour, at any size: no font or image holds them.
enum class Icon {
    Windows,   // two windows, one over the other: the windows a view opens
    Overlays,  // three stacked layers: what is drawn over the picture
    ViewMode,  // a sphere lit from one side: how the picture is shaded
    Reconnect, // a circle of arrow: start again
    Select,    // a mouse pointer: pick, nothing to drag
    Move,      // arrows to the four sides: the move gizmo
    Rotate,    // two curved arrows round a centre: the rotate gizmo
    Scale,     // a small box in a large one, an arrow from one corner to the other: the scale gizmo
};

// Draws the icon in the square at `min`, `size` pixels a side.
auto drawIcon(ImDrawList* drawList, ImVec2 min, float size, Icon icon, ImU32 colour) -> void;

// A square button the frame's height with the icon in it; `on` draws it as pressed (what it opens is open, what it shows is not the
// default). The tooltip shows while hovered. True when clicked.
auto iconButton(const char* id, Icon icon, const char* tooltip, bool on = false) -> bool;

} // namespace uiwidgets
