#pragma once

#include "canvas.h"
#include "canvasstate.h"
#include "codediff.h"

#include <imgui.h>

#include <string>

// What the canvas and the treemap have around their worlds, the same in both: the text while there is no model, the keys, the panels in the
// top corners, and the minimap's colours.

// The pane's area, at least as large as it can be drawn in.
auto paneSize(ImVec2 available) -> ImVec2;
// In the middle of the pane, while the first index runs.
auto drawIndexing(const uiwidgets::Canvas& surface) -> void;
// While the pane is focused: F asks for all of it (`fitRequested`), C opens the selection's code, Escape clears the selection.
auto applyPaneKeys(const uiwidgets::CanvasInput& input, const CodeGraph& graph, CanvasState& canvas, bool& fitRequested) -> void;
// Where the pane is, top left (nothing when empty), and its detail, top right. Names keep clear of both.
auto drawPaneHeader(const uiwidgets::Canvas& surface, uiwidgets::LabelPlacer& placer, const std::string& crumbs, const std::string& detail) -> void;
// A target on the minimap: `selectedColor` when it holds the selection, else its change's colour, else neutral.
auto minimapColor(NodeId node, NodeId selectedOwner, ImU32 selectedColor, const ChangeSet* changes) -> ImU32;
