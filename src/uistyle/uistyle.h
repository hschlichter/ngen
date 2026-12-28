#pragma once

#include <imgui.h>

#include <string_view>

// The look of every Dear ImGui window in the tools (src/uistyle/README.md): colours, sizes and fonts.
namespace uistyle {

// The colours of a change, the same in every tool: added, changed and removed. Each goes with a glyph (+, ~, −) wherever it is drawn, so
// a change is never told by colour alone.
inline constexpr ImVec4 addedColor(0x73 / 255.0f, 0xc9 / 255.0f, 0x91 / 255.0f, 1.0f);
inline constexpr ImVec4 changedColor(0xe2 / 255.0f, 0xc0 / 255.0f, 0x8d / 255.0f, 1.0f);
inline constexpr ImVec4 removedColor(0xf2 / 255.0f, 0x77 / 255.0f, 0x7a / 255.0f, 1.0f);

// The colour of an error's text in a tool: a failed call, a refused open, a process that ended badly.
inline constexpr ImVec4 errorColor(1.0f, 0.45f, 0.4f, 1.0f);

// The colours of a prim's kind, in the editor's Scene and Properties panes, each drawn with its icon so the kind is never told by colour
// alone: groups (Xform, Scope), geometry, point instancers, shading (materials, shaders), lights, cameras and LOD heuristics.
inline constexpr ImVec4 groupColor(0x9a / 255.0f, 0xa8 / 255.0f, 0xb8 / 255.0f, 1.0f);
inline constexpr ImVec4 geometryColor(0xe6 / 255.0f, 0xa4 / 255.0f, 0x6a / 255.0f, 1.0f);
inline constexpr ImVec4 instancerColor(0xc2 / 255.0f, 0x94 / 255.0f, 0xe8 / 255.0f, 1.0f);
inline constexpr ImVec4 shadingColor(0xe4 / 255.0f, 0x86 / 255.0f, 0xb4 / 255.0f, 1.0f);
inline constexpr ImVec4 lightColor(0xf0 / 255.0f, 0xd2 / 255.0f, 0x64 / 255.0f, 1.0f);
inline constexpr ImVec4 cameraColor(0x84 / 255.0f, 0xcc / 255.0f, 0x8c / 255.0f, 1.0f);
inline constexpr ImVec4 lodColor(0x8c / 255.0f, 0xaa / 255.0f, 0xfa / 255.0f, 1.0f);

// The axes' colours, as the gizmos draw them, a little softer: X red, Y green, Z blue.
inline constexpr ImVec4 axisXColor(0xf0 / 255.0f, 0x64 / 255.0f, 0x64 / 255.0f, 1.0f);
inline constexpr ImVec4 axisYColor(0x78 / 255.0f, 0xd2 / 255.0f, 0x6e / 255.0f, 1.0f);
inline constexpr ImVec4 axisZColor(0x64 / 255.0f, 0x96 / 255.0f, 0xff / 255.0f, 1.0f);

// Sets the style and loads the fonts into the current ImGui context. Call once, after ImGui::CreateContext() and before the first frame.
auto apply() -> void;
// The hosted view's look, after apply(): a view the editor shows in its 3D View pane draws near black, its windows a little see-through, with
// a teal accent (hostedAccent, the colour the editor frames the picture in), so what is the view's reads apart from the editor around it.
// Ctrl+W no longer closes a window there: the editor owns the Ctrl chords.
auto applyHosted() -> void;
auto hostedAccent() -> ImVec4;

// The monospace font, for text that lines up by characters (hex dumps, padded columns): ImGui::PushFont(uistyle::monoFont(), 0.0f).
// Null before apply().
auto monoFont() -> ImFont*;

// Windows are laid out as panels: the window's background is dark, toolbars and tab bars stand on it, and each part of the
// window (a list, an inspector, a tab's contents) is a panel, a child window in the panel colour with rounded corners and padding. The
// background shows as a gap between panels, so the parts stand apart.

// Begins a window laid out as panels: ImGui::Begin with the dark background. End it with ImGui::End, whatever it returns. With an open flag
// (a close button), Ctrl+W closes the window while it is focused.
auto beginWindow(const char* name, bool* open = nullptr, ImGuiWindowFlags flags = 0) -> bool;

// Begins a panel; always call endPanel(), whatever it returns (as ImGui::EndChild after ImGui::BeginChild). A zero size fills what is left;
// ImGuiChildFlags_AutoResizeY in childFlags fits the panel's height to its contents, for a panel above another.
auto beginPanel(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f), ImGuiWindowFlags flags = 0, ImGuiChildFlags childFlags = 0) -> bool;
auto endPanel() -> void;

// Begins a split: panels side by side, one in each column of a resizable table whose borders are not drawn, so the gap between two panels
// is what drags to resize them (lit while hovered). Set up the columns and the row as for any table, put a panel in each cell and end it
// with ImGui::EndTable. Tables inside the panels draw their borders as usual.
auto beginSplit(const char* id, int columns) -> bool;

// A splitter across a pane above the details under its list: a line, brighter while hovered or dragged, with a grip in the middle; dragging
// it up makes the details taller. Sets `wanted` (the details' height) while dragged, and to 0 (their first height) on a double click.
auto detailsSplitter(const char* id, float splitterHeight, float detailsHeight, float detailsMin, float& wanted) -> void;

// A checkbox and radio buttons in the style: the size of the text, inset like a field while off, filled with the accent while on (a
// dark tick or dot), so what is on stands out from fields and buttons; outlined in the accent while hovered. Same arguments and return as
// ImGui::Checkbox and ImGui::RadioButton; use them in their place.
auto checkbox(const char* label, bool* value) -> bool;
auto radioButton(const char* label, bool active) -> bool;
auto radioButton(const char* label, int* value, int buttonValue) -> bool;

// A number in a range, as a spin slider: the value in a field, a thin accent bar along its bottom showing where the value sits in the
// range. Dragging left or right changes it, the field's width covering the whole range (in ratio, with ImGuiSliderFlags_Logarithmic); a
// click without a drag opens it for typing. Same arguments and return as ImGui::SliderScalar, ImGui::SliderFloat and ImGui::SliderInt; use
// them in their place. Open-ended numbers are ImGui's drag fields, which apply() also makes open for typing on a click.
auto sliderScalar(const char* label, ImGuiDataType type, void* value, const void* min, const void* max, const char* format = nullptr, ImGuiSliderFlags flags = 0) -> bool;
auto sliderFloat(const char* label, float* value, float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0) -> bool;
auto sliderInt(const char* label, int* value, int min, int max, const char* format = "%d", ImGuiSliderFlags flags = 0) -> bool;

// A chip: a short word in a colour on a tint of it, rounded, the text line's height; a badge in a row (instance, ref, over) or a layer's name
// beside a value. The tooltip shows while hovered.
auto chip(const char* text, ImVec4 color, std::string_view tooltip = {}) -> void;
// A chip that switches what a list shows: in its colour while on, dim while off, a hand under the mouse. True when clicked.
auto toggleChip(const char* text, ImVec4 color, bool on, std::string_view tooltip) -> bool;
// The width chip() takes for the text.
auto chipWidth(const char* text) -> float;

// Three numbers as three drag fields side by side, filling the width, each marked on its left by its axis's colour (X, Y, Z). What the
// fields did this frame: a value changed, one is being dragged or typed in, one was let go after a change (when an edit is authored).
struct AxesEdit {
    bool changed = false;
    bool active = false;
    bool released = false;
};
auto dragAxes(const char* id, float* values, float speed, const char* format = "%.3f") -> AxesEdit;

// Begins a property grid, an inspector's layout of settings: one row per setting, its name on the left in a dimmer colour, its widget
// filling the right. Rows come from property(); end the grid with endProperties() when this returns true.
auto beginProperties(const char* id) -> bool;

// Starts a row of a property grid: draws the label and leaves the cursor in the value column, with the next item's width set to fill it.
// Give the widget a "##" label. The tooltip, when not empty, shows while the label or the row's last item is hovered.
auto property(const char* label, std::string_view tooltip = {}) -> void;

auto endProperties() -> void;

} // namespace uistyle
