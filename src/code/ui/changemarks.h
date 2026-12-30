#pragma once

#include "codediff.h"

#include <imgui.h>

#include <string>
#include <string_view>

// How the panes mark a change against a base: its colour (uistyle's added, changed and removed) and its glyph, drawn together so a change is
// never told by colour alone.

// A changed row's background, between min and max: tinted in its change's colour with a bar at its left edge. Strong for a row that changed
// itself, weak for one that holds a change (a group).
auto changeRowFill(ImVec2 min, ImVec2 max, Change change, bool strong = true) -> void;

auto changeColorVec(Change change) -> ImVec4;
auto changeColor(Change change, float alpha = 1.0f) -> ImU32;
// The glyph in its colour, then the cursor on the same line after it.
auto changeMark(Change change) -> void;
// Text in a colour with a line through it: something the base had that the working tree does not.
auto struckText(const ImVec4& color, std::string_view text) -> void;
// The change's line counts as "+N −M" in their colours, on the same line as the item before.
auto lineCounts(uint32_t added, uint32_t removed) -> void;
// The same as one text, for a label or a tip in one colour.
auto lineCountsText(uint32_t added, uint32_t removed) -> std::string;
// The changes the canvas, the treemap, the flow pane and the inspector mark: the project's when the marks are shown, else null.
auto shownChanges(const ChangeSet* changes, bool show) -> const ChangeSet*;
