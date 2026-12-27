#pragma once

#include "canvasstate.h"
#include "codeproject.h"

// A new index numbers the nodes again: the canvas's selection, drawer, follow, flow columns, threads program and history are carried to the
// new model's nodes, matched by kind and full name. What the new model doesn't have is cleared (the root, or no node). See
// src/code/README.md, "The window".
auto remapCanvas(const CodeModel& before, const CodeModel& after, CanvasState& canvas) -> void;
