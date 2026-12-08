#pragma once

struct ImFont;

// The look of every Dear ImGui window in the tools (src/uistyle/README.md): colours, sizes and fonts after the Godot 4 editor.
namespace uistyle {

// Sets the style and loads the fonts into the current ImGui context. Call once, after ImGui::CreateContext() and before the first frame.
auto apply() -> void;

// The monospace font, for text that lines up by characters (hex dumps, padded columns): ImGui::PushFont(uistyle::monoFont(), 0.0f).
// Null before apply().
auto monoFont() -> ImFont*;

} // namespace uistyle
