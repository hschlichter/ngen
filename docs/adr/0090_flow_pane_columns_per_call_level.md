# 90. ngen-code's flow is read in a pane under the canvas, one column per call level

Date: 2026-12-16

## Status

Accepted; its place under the canvas, with a splitter, superseded by [ADR 93](0093_code_panes_dock_on_imgui_docking_branch.md)

Supersedes [ADR 89](0089_code_flow_from_the_index.md) in one part: the flow card beside the function's row.

## Context

ADR 89 showed a function's flow on a card floating over the canvas beside the function's row. Stepping into a call flew the camera to the
callee's row and moved the card there, showing only the callee; a trail and a back button led out. In use, the card did not work well,
mostly when stepping in. Each step in replaced what was read with the callee, and the card moved with the camera, so the caller and the call
that led there were gone. The card also covered the canvas it was meant to explain.

Board 7 of the flow mockups (`FlowStepIn`) had shown the other way, columns one per call level, rejected then because the columns covered
the graph.

## Decision

Decided by Henrik on 2026-12-16, after using the card:

- **A pane under the canvas**, above the code drawer, with a splitter, as the drawer has. The canvas keeps its whole width, and the pane its
  height; neither covers the other.
- **One column per call level**, as board 7 has. A click on a call steps into it: it opens its callee in a column to the right, joined to
  the call by a line. The caller stays in sight, with the call that led there selected. Two columns fit side by side, and the pane scrolls
  sideways to keep the focused one in sight.
- **The canvas still follows**: stepping in selects the callee, follows its calls and flies to its row, as before. The graph still says
  where the callee lives.
- **A focused column**: the keys, the canvas's Follow edges, the code drawer and the commands act on it. Left focuses the column before;
  Backspace closes the last one. Choosing another step in a column closes the columns right of it, because they showed the old step's callee.

Rejected: keeping the card (it loses the caller on every step in and covers the canvas); the pane to the right of the canvas (each column
narrows the canvas); the pane over the canvas, as a Flow mode (it hides the graph while reading); stepping in without flying the canvas (the
callee is often off screen).

## Consequences

- Easier: reading down a call chain, with every level up to the root in the pane and the trail.
- Easier: the canvas is not covered; the flight places the callee's chip in the middle.
- Harder: the pane takes height from the canvas while open (340 pixels to start, dragged smaller or larger).
- Harder: a column holds less than the card did: half the pane's width, 360 to 560 pixels; long calls are clipped, their hand-offs are not.

## Verification

- Sources: `src/code/README.md` ("Flow and threads"), the flow mockups (board 7, `FlowStepIn`).
- Code:
  - State: `src/code/canvasstate.h` (`FlowColumn`, `CanvasState::flowColumns`, `flowFocus`, `flowPaneHeight`, `focusedFlow`).
  - Moves: `src/code/flownav.*` (`openFlow`, `focusFlowColumn`, `selectFlowStepIndex` closing the columns right, `stepIn` opening one,
    `stepBack` closing the last).
  - Pane: `src/code/ui/flowpane.*` (`FlowPane`); `src/code/ui/codewindow.cpp` (the pane between the canvas and the drawer,
    `CodeWindow::drawSplitter`).
  - Runtime access: `src/code/codecommands.cpp` (the `code.flow` record's `columns` and `focus`; `code.flow.focus` and the `column` console
    command).
