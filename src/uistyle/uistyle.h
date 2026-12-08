#pragma once

#include <imgui.h>

// The look of every Dear ImGui window in the tools (src/uistyle/README.md): colours, sizes and fonts after the Godot 4 editor.
namespace uistyle {

// Sets the style and loads the fonts into the current ImGui context. Call once, after ImGui::CreateContext() and before the first frame.
auto apply() -> void;

// The monospace font, for text that lines up by characters (hex dumps, padded columns): ImGui::PushFont(uistyle::monoFont(), 0.0f).
// Null before apply().
auto monoFont() -> ImFont*;

// Windows are laid out as Godot's editor is: the window's background is dark, toolbars and tab bars stand on it, and each part of the
// window (a list, an inspector, a tab's contents) is a panel, a child window in the panel colour with rounded corners and padding. The
// background shows as a gap between panels, so the parts stand apart.

// Begins a window laid out as panels: ImGui::Begin with the dark background. End it with ImGui::End, whatever it returns.
auto beginWindow(const char* name, bool* open = nullptr, ImGuiWindowFlags flags = 0) -> bool;

// Begins a panel; always call endPanel(), whatever it returns (as ImGui::EndChild after ImGui::BeginChild). A zero size fills what is left;
// ImGuiChildFlags_AutoResizeY in childFlags fits the panel's height to its contents, for a panel above another.
auto beginPanel(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f), ImGuiWindowFlags flags = 0, ImGuiChildFlags childFlags = 0) -> bool;
auto endPanel() -> void;

// Begins a split: panels side by side, one in each column of a resizable table whose borders are not drawn, so the gap between two panels
// is what drags to resize them (lit while hovered). Set up the columns and the row as for any table, put a panel in each cell and end it
// with ImGui::EndTable. Tables inside the panels draw their borders as usual.
auto beginSplit(const char* id, int columns) -> bool;

} // namespace uistyle
