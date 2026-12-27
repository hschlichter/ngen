#pragma once

#include <imgui.h>

namespace uiwidgets {

// Icons drawn as lines and shapes in the draw list, in the text colour, at any size: no font or image holds them.
enum class Icon {
    Windows,    // two windows, one over the other: the windows a view opens
    Overlays,   // three stacked layers: what is drawn over the picture
    ViewMode,   // a sphere lit from one side: how the picture is shaded
    Reconnect,  // a circle of arrow: start again
    Disconnect, // a plug pulled out of its socket: stop it
    Select,     // a mouse pointer: pick, nothing to drag
    Move,       // arrows to the four sides: the move gizmo
    Rotate,     // an upright axis with an orbit round it ending in an arrowhead: the rotate gizmo
    Scale,      // a small box in a large one, an arrow from one corner to the other: the scale gizmo
    // A prim's kind, in the editor's Scene and Properties panes.
    Xform,     // three axes from a corner: a transform
    Scope,     // a folder: a group with no transform
    Prim,      // a hollow diamond: a prim with no type, or one no other icon is for
    Mesh,      // a cube: geometry
    Subset,    // a square, a quarter of it filled: a part of a mesh (a GeomSubset)
    Instancer, // four small squares: a point instancer
    Material,  // a sphere, its lower half filled, a highlight: a material
    Shader,    // a box with inputs on the left and an output on the right: a shader or a node graph
    Light,     // a sun: a light
    Camera,    // a film camera: a camera
    Lod,       // three bars, each shorter: a LOD heuristic
    // States and actions.
    Eye,       // an open eye: shown
    EyeClosed, // a closed eye: hidden
    Payload,   // a box with an arrow into it: payloads, loaded or not
    Revert,    // a curved arrow back to the left: remove what was authored
    // Layers and their changes, in the editor's Layers and Changes panes.
    Layer,      // a sheet with a folded corner: a layer
    EditsLayer, // a sheet with a pencil over it: the editor's edits layer
    Save,       // a floppy disk: save
    Target,     // a ring round a dot: the edit target
    Stale,      // a chain link broken in two: an opinion whose prim is gone
    // A log's list.
    Follow,  // an arrow down onto a line: keep to the newest
    Clear,   // a circle with a line across it: empty the list
    Details, // a window with a panel along its bottom: the details under a list
    Close,   // a cross: close what it sits on
};

// Draws the icon in the square at `min`, `size` pixels a side.
auto drawIcon(ImDrawList* drawList, ImVec2 min, float size, Icon icon, ImU32 colour) -> void;

// A square button the frame's height with the icon in it; `on` draws it as pressed (what it opens is open, what it shows is not the
// default). The tooltip shows while hovered. True when clicked.
auto iconButton(const char* id, Icon icon, const char* tooltip, bool on = false) -> bool;

// The icon as an item the text line's height (or `size` pixels), at the cursor, in a colour: in a row of text.
auto icon(Icon icon, ImU32 colour, float size = 0.0f) -> void;

// A button with no frame, the text line's height, that is only the icon in a colour; hovered, a frame shows behind it. For a row of a list
// or a tree, where a framed button would stand out. True when clicked.
auto smallIconButton(const char* id, Icon icon, ImU32 colour, const char* tooltip) -> bool;

} // namespace uiwidgets
