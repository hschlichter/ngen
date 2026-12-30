#pragma once

#include "codegraph.h"

#include <imgui.h>

#include <algorithm>

// The colours the panes share, so that the graph, the treemap and the lists read as one tool. A colour only one pane has stays in its file;
// the changes' are in changemarks.h, the code text's in codeline.h.

// A colour with another alpha, 0 to 1.
constexpr auto withAlpha(ImU32 color, float alpha) -> ImU32 {
    return (color & ~IM_COL32_A_MASK) | ((ImU32) (std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f) << IM_COL32_A_SHIFT);
}

// As ImGui's widgets take it.
constexpr auto colorVec(ImU32 color) -> ImVec4 {
    return ImVec4((float) ((color >> IM_COL32_R_SHIFT) & 0xff) / 255.0f,
                  (float) ((color >> IM_COL32_G_SHIFT) & 0xff) / 255.0f,
                  (float) ((color >> IM_COL32_B_SHIFT) & 0xff) / 255.0f,
                  (float) ((color >> IM_COL32_A_SHIFT) & 0xff) / 255.0f);
}

inline constexpr ImU32 textColor = IM_COL32(0xcd, 0xcf, 0xd2, 0xff);
inline constexpr ImU32 dimTextColor = IM_COL32(0x8a, 0x91, 0x9d, 0xff);
inline constexpr ImU32 titleColor = IM_COL32(0xff, 0xff, 0xff, 0xff);
// The selection, and what goes out of it; what comes in to it.
inline constexpr ImU32 accentColor = IM_COL32(0x70, 0xba, 0xfa, 0xff);
inline constexpr ImU32 incomingColor = IM_COL32(0xe8, 0xc4, 0x68, 0xff);
// What has no colour of its own to say.
inline constexpr ImU32 neutralColor = IM_COL32(0x9a, 0xa1, 0xad, 0xff);

// The same, for ImGui's text.
inline constexpr ImVec4 dimText = colorVec(dimTextColor);
inline constexpr ImVec4 accentText = colorVec(accentColor);
inline constexpr ImVec4 incomingText = colorVec(incomingColor);

// The world the canvas and the treemap draw: behind it, a target's box, and its border.
inline constexpr ImU32 backgroundColor = IM_COL32(0x16, 0x18, 0x1e, 0xff);
inline constexpr ImU32 boxColor = IM_COL32(0x22, 0x26, 0x2e, 0xff);
inline constexpr ImU32 boxBorderColor = IM_COL32(0x3a, 0x41, 0x50, 0xff);
// Over it: a panel in a corner, and what is behind a name.
inline constexpr ImU32 panelColor = IM_COL32(0x1e, 0x22, 0x29, 0xe8);
inline constexpr ImU32 labelColor = IM_COL32(0x17, 0x1a, 0x21, 0xd8);
// The dimming over what a change did not touch.
inline constexpr ImU32 unchangedVeil = withAlpha(backgroundColor, 0.66f);

// A node's kind.
auto kindColor(NodeKind kind) -> ImU32;
auto kindColorVec(NodeKind kind) -> ImVec4;
