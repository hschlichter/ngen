#pragma once

#include <imgui.h>

// The look of every Dear ImGui window in the tools (src/uistyle/README.md): colours, sizes and fonts after the Godot 4 editor.
namespace uistyle {

// Sets the style and loads the fonts into the current ImGui context. Call once, after ImGui::CreateContext() and before the first frame.
auto apply() -> void;

// The monospace font, for text that lines up by characters (hex dumps, padded columns): ImGui::PushFont(uistyle::monoFont(), 0.0f).
// Null before apply().
auto monoFont() -> ImFont*;

// For a window that fills the screen and lays out panels of its own, as Godot's editor does: the window takes backgroundColor() as its
// background, and its parts stand on it as panels, each a child window in the panel colour with rounded corners and the window's padding.
// Separate panels with the item spacing between them, so the background shows as a gap.
auto backgroundColor() -> ImVec4;

// Begins a panel; always call endPanel(), whatever it returns (as ImGui::EndChild after ImGui::BeginChild).
auto beginPanel(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f), ImGuiWindowFlags flags = 0) -> bool;
auto endPanel() -> void;

} // namespace uistyle
