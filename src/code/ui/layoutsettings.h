#pragma once

#include "canvasstate.h"

// The panes' layout between runs. Dear ImGui's ini file (io.IniFilename) keeps the windows and the dock nodes they are in; a section of its
// own beside them, [NgenCode][Panes], keeps which panes are open, since the window opens and closes them. Registered before the first
// frame, which reads the file; the window then restores the layout instead of building the one it starts with (CodeWindow::draw).
auto registerLayoutSettings(CanvasState& canvas) -> void;
// Marks the ini file to be written when a pane opened or closed since the last call; ImGui does the same for a pane moved or docked.
auto noteLayoutChanges(const CanvasState& canvas) -> void;
