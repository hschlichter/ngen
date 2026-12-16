#pragma once

#include "canvasstate.h"
#include "codecanvas.h"
#include "codeproject.h"

#include <string>
#include <vector>

// ngen-code's window: a toolbar (find, level of detail, fit, all links, reindex), the outline of targets by row, the canvas, the
// inspector of the selection, the code drawer under the canvas, and a status line saying where the data comes from.

class CodeWindow {
public:
    // Fills the program's window. Main thread, once a frame.
    auto draw(CodeProject& project, CanvasState& canvas) -> void;

private:
    auto drawToolbar(CodeProject& project, CanvasState& canvas) -> void;
    auto drawOutline(const CodeModel& model, CanvasState& canvas) -> void;
    auto drawInspector(const CodeModel& model, CanvasState& canvas) -> void;
    auto drawDrawerSplitter(CanvasState& canvas, float gap) -> void;
    auto drawDrawer(const CodeModel& model, CanvasState& canvas, float height) -> void;
    auto drawStatus(const CodeProject& project, const CanvasState& canvas) -> void;
    // A row naming a node: click selects it, double-click frames it.
    auto nodeRow(const CodeModel& model, CanvasState& canvas, NodeId id, const char* suffix) -> void;

    CodeCanvas canvasView;
    std::string findText;
    std::vector<NodeId> findResults;
    // The file the drawer shows, read when the drawer's node changes.
    NodeId drawerLoaded = 0;
    std::string drawerPath;
    std::vector<std::string> drawerLines;
    uint32_t drawerFocusLine = 0;
    uint32_t drawerFocusEnd = 0;
    bool drawerScroll = false;
};
