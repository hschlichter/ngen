#pragma once

#include "canvasstate.h"
#include "codediff.h"
#include "codeproject.h"

#include <imgui.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// The flow pane, under the canvas: one column per call level, left to right. The first column is the function opened; stepping into a call
// opens its callee in a column to the right, joined to the call by a line. Each column reads alike for every function: its calls by name,
// numbered, in groups headed in words (loops, branches, comment-led blocks), with what each call lands on and the threads it hands work to;
// the code stays in the code drawer. A click on a group opens or closes it; a click on a call opens its callee in the next column, as Enter
// and Right do for the selected call; Left focuses the column before, Backspace closes the last column, Up and Down move through the calls,
// Escape closes the pane. A drag sideways scrolls the columns. With changes against a base, each column marks its calls and groups the
// change added or changed with their glyph, shows the calls it removed struck out where they were and where a moved call came from, and
// counts them under its title; Changed only leaves out the rest.

class FlowPane {
public:
    // Draws the pane into the current window's remaining area and takes its keys while the pane has focus.
    auto draw(const CodeModel& model, CanvasState& canvas, const ChangeSet* changes) -> void;

private:
    // What a column shows, worked out once per function.
    struct Column {
        NodeId function = 0;
        FlowOutline outline;
        // Per step: the threads (indices into the program's) its calls hand work to, and the thread a ThreadStart starts (-1 for none).
        std::vector<std::vector<uint32_t>> handsTo;
        std::vector<int32_t> startsThread;
        std::vector<uint32_t> runsOn;
        const ProgramThreads* program = nullptr;
        int32_t scrolledStep = -2;
        // The row to scroll to once drawn (the main loop's, when the column opens), or -1.
        int32_t scrollToRow = -1;
        // Where the column was drawn this frame: its title's left end, and the selected step's right end (clamped to the steps' area), for
        // the line from a call to its callee's column.
        ImVec2 titleAnchor;
        ImVec2 stepAnchor;
        bool stepDrawn = false;
        // Its change against the base, worked out once per change set: the calls removed after each head step (-1: before the first),
        // the base's number of the call each moved step came from (0 for none), and the rows Changed only keeps.
        const ChangeSet* changesFor = nullptr;
        std::string changesRevision;
        const FlowChange* change = nullptr;
        std::map<int32_t, std::vector<int32_t>> removedAfter;
        std::vector<uint32_t> movedFrom;
        std::vector<uint8_t> rowChanged;
    };

    auto update(const CodeModel& model, const CanvasState& canvas, const ChangeSet* changes) -> void;
    auto updateChanges(Column& column, const CodeModel& model, const ChangeSet* changes) -> void;
    // The calls the change removed after a step, struck out at its depth.
    auto drawEmpty(const CodeModel& model, CanvasState& canvas) -> void;
    auto drawRemoved(const Column& column, const ChangeSet& changes, int32_t after, uint32_t depth) -> void;
    auto drawColumn(const CodeModel& model, const CanvasState& canvas, uint32_t index, ImVec2 size) -> void;
    auto drawGroup(const CodeModel& model, const CanvasState& canvas, uint32_t index, uint32_t row, bool open) -> void;
    auto drawCall(const CodeModel& model, const CanvasState& canvas, uint32_t index, uint32_t row) -> void;
    auto handleKeys(const CodeModel& model, CanvasState& canvas) -> bool;

    const CodeModel* cachedModel = nullptr;
    std::vector<Column> columns;
    uint32_t scrolledFocus = UINT32_MAX;
    size_t scrolledCount = 0;
    // A click, taken after the columns are drawn: it can close columns while they are drawn.
    int32_t clickedColumn = -1;
    // The click was on the column's title: its function opens in the code pane too.
    bool clickedTitle = false;
    int32_t clickedStep = -1;
    int32_t clickedGroup = -1;
    bool clickedStepIn = false;
    // A sideways drag of the columns: under way, moved past the drag threshold (the press is then no click), and the scroll it began at.
    bool panning = false;
    bool panned = false;
    float panStartScroll = 0.0f;
};
