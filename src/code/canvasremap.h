#pragma once

#include "canvasstate.h"
#include "codeproject.h"

// A new index numbers the nodes again: the canvas's selection, drawer, follow, flow columns, threads program and history are carried to the
// new model's nodes, matched by kind and full name. What the new model doesn't have is cleared (the root, or no node). See
// src/code/README.md, "The window".
auto remapCanvas(const CodeModel& before, const CodeModel& after, CanvasState& canvas) -> void;
// Keeps the treemap's view on the line it is on when the map is laid out anew: at the same place in the column, the text at the same size.
// A view of the whole map stays one.
auto keepTreemapPlace(const TreemapLayout& from, const TreemapLayout& to, TreemapState& state) -> void;
// Shows the vendored targets in the treemap or not, the view kept on its line. `model` may be null while the first index runs.
auto showTreemapVendored(const CodeModel* model, TreemapState& state, bool show) -> void;
