# 93. ngen-code's panes dock, on Dear ImGui's docking branch; a double click opens one pane

Date: 2026-12-17

## Status

Accepted; the layout built at start-up and not saved superseded by [ADR 95](0095_code_layout_kept_between_runs.md)

Supersedes [ADR 90](0090_flow_pane_columns_per_call_level.md) in one part: the flow pane's place under the canvas, with a splitter.

## Context

ngen-code's window was one ImGui window: the outline, the canvas and the inspector in a resizable table, the flow pane and the code drawer
stacked under the canvas with splitters. The outline and the inspector could not be closed, and no pane could move. A double click on a
function opened both its flow and its code, two panes at once taking the canvas's height. The vendored Dear ImGui was the `master` branch
(v1.92.7 and three commits), which has no docking.

## Decision

Decided with Henrik on 2026-12-17, from his notes (back and forward, the double click, Escape, closable and dockable panes), with the
recommendations taken.

- **`external/imgui` follows the `docking` branch at `v1.92.7-docking`**: the same version as before with docking. The branch's head was
  2,521 commits newer, a Vulkan backend rewrite among them, which ngen-view would have taken too. The three commits after v1.92.7 on master
  (a Metal fix, an `InputTextMultiline` fix, the version bump) are dropped; ngen uses neither. Docking is enabled in ngen-code only; with
  `ImGuiConfigFlags_DockingEnable` off, ngen-view and ngen-introspect behave as before.
- **Each pane is a window in a dockspace** (Outline, Canvas, Flow, Code, Inspector): dragged by its tab it docks elsewhere or floats. All but
  the canvas close by their tab, and *View* shows them again or resets the layout (since replaced by a button per pane and *Reset* at the
  toolbar's right end). The layout is built at start-up and not saved (no
  `imgui.ini`, as before). A pane docked when it closed docks where it starts when it opens again, because ImGui drops the dock node of a
  window that closes alone and would float it.
- **A double click opens one pane**: a function with steps its flow, another symbol its code, a target or file is framed. A function's code
  opens with C, *Show code* or the toolbar's *Code*.
- **Back and forward** go through the selections, as a browser through pages, kept in `CanvasState` so the commands reach them.
- **Escape on the canvas clears the selection.**

Rejected:

- Panes moved between fixed slots (left, right, bottom) by a menu: less to vendor, but every arrangement would be code to write, and
  floating and tabs would not come with it.
- The docking branch's head: newer, but it changes ngen-view's ImGui Vulkan backend for no need of its own.
- Saving the layout in `imgui.ini`: a file beside the binary or in the working folder, and headless runs would depend on it.

## Consequences

- Easier: panes close, move, float and stack as tabs; the canvas gets the height a closed pane leaves; the double click does one thing.
- Harder: the vendored ImGui is a branch, so an update takes a `vX.Y.Z-docking` tag, not a master one. `dockClosedPanes` reaches into
  `imgui_internal.h` (the dock builder, `FindWindowByName`), which can change between versions. The branch's Vulkan backend keeps its buffers per viewport,
  in `ImDrawData::OwnerViewport`, which ngen-view's frame snapshot had set to null for the render thread: the snapshot now carries the main
  viewport, whose backend data is set once at start-up (`ImGuiFrameSnapshot::ownerViewport`); without it ngen-view crashed on its first
  frame. The drawer's height is no longer a command
  parameter; `code.canvas` reports each pane's size as drawn.

## Verification

- `external/imgui` at `v1.92.7-docking` (`b1bcb12a6`); `src/apps/code.cpp` sets `ImGuiConfigFlags_DockingEnable`.
- `src/code/ui/codewindow.*`: `draw` (the dockspace, the panes), `beginPane`, `buildLayout`, `dockClosedPanes`; the toolbar's arrows and
  its pane buttons (`drawPaneButtons`).
- `src/code/selectionhistory.*`: `noteSelection`, `goBack`, `goForward`. `src/code/flownav.*`: `openNode`.
- `src/code/ui/codecanvas.cpp`: the double click through `openNode`; C, F and Escape.
- `src/code/codecommands.cpp`: `code.history.back` / `forward` (`go-back`, `go-forward`), `code.pane` (`pane`), `code.layout.reset`
  (`layout-reset`); `code.canvas`'s `panes`, `outline_open`, `inspector_open` and `history`.
- `src/ui/imguibackend.*`: `ImGuiFrameSnapshot::ownerViewport`. ngen-view runs `three_cubes.usda` and `layered/root.usda` for 120 frames
  with validation, exit 0.
- Since [ADR 96](0096_tools_in_an_app_shell_with_shared_widgets.md) (2026-12-21), the panes, their buttons and back and forward are the app
  shell's: `CodeWindow::declarePanes` declares the panes to `appshell::PaneSet` (`src/appshell/panes.*`), which builds the layout and docks a
  closed pane where it was; the arrows are `appshell::drawHistoryArrows`; the methods are `app.pane`, `app.layout.reset` and
  `app.history.*` ([ADR 97](0097_app_names_every_tool_answers.md)), and the panes and history are in `app.window`. `selectionhistory.*`
  keeps `noteSelection`, `goBack` and `goForward`, over `appshell::SelectionHistory`.
- Checked headless: the flow pane and the drawer dock under the canvas at 340 and 320 pixels, close, and dock there again when opened; the
  outline and the inspector close and come back; back twice and forward once select GeometryPass, Renderer::render, GeometryPass.
