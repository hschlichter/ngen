#pragma once

#include "canvasstate.h"
#include "codeproject.h"

// Back and forward through the selections, as a browser through pages, on CanvasState alone (no ImGui): what the app shell's arrows, the
// mouse's back and forward buttons, Alt+Left and Alt+Right and app.history.* do in ngen-code, through its History. See src/code/README.md,
// "The window".

// Records the selection when it changed since the last call: a new selection drops what was ahead of the one shown, as a browser does. A
// cleared selection is not recorded. Call once a frame.
auto noteSelection(CanvasState& canvas) -> void;
// Selects the one before (or after) the one shown and flies the camera to it; false when there is none.
auto goBack(const CodeModel& model, CanvasState& canvas) -> bool;
auto goForward(const CodeModel& model, CanvasState& canvas) -> bool;
// What going back (or forward) would select; 0 when there is nothing.
auto backNode(const CanvasState& canvas) -> NodeId;
auto forwardNode(const CanvasState& canvas) -> NodeId;
