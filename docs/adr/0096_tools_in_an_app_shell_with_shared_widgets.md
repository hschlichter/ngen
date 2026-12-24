# 96. Windowed tools run in an app shell and draw with shared widgets; the shell draws through a backend, SDL's renderer for now

Date: 2026-12-21

## Status

Accepted

Supersedes [ADR 40](0040_program_mains_in_src_apps.md) in one part: the shared shell for the windowed tools in `src/apps/tool/`, on the RHI's
device and swapchain, which was never made.

## Context

`ngen-code` and `ngen-introspect` each built their window themselves: the SDL window and renderer, Dear ImGui and its backends, the style, the
event and frame loop, `--frames` and `--screenshot`, the same PNG writer. Only `ngen-code` had an RPC endpoint, `--script` and a layout file.
What `ngen-code` had grown beyond that was generic but tied to code: docked panes and their layout kept between runs
([ADR 93](0093_code_panes_dock_on_imgui_docking_branch.md), [ADR 95](0095_code_layout_kept_between_runs.md)), back and forward, a canvas with
its camera, minimap, lines a click opens and their labels, and a text view with a row selection and copy. More windowed tools are coming,
the editor first. Henrik asked on 2026-12-21 for the UI to be general enough for every tool to come, with the right separation.

## Decision

Decided with Henrik on 2026-12-21, from four questions and three open ones, each as recommended ("go as you lean"), in
[plan_tool_ui.md](../plan_tool_ui.md).

- **Two libraries, `appshell` and `uiwidgets`**, beside `uistyle`, which stays the look only. The line between them is what ngen-view could
  use: the widgets need Dear ImGui alone, so a view window can take the canvas or the text view without SDL window code or RPC wiring.
- **The shell draws through a backend interface** (`appshell::WindowBackend`), with SDL's renderer behind it now (`WindowBackendSdl`). No
  tool draws 3D yet, so none needs a GPU device; a Vulkan backend comes when the editor needs a 3D viewport.
- **A tool is a `Tool` the shell runs**: `start` registers its methods, records and panes; `update` polls its background work and says
  `Starting`, `Ready` or `Failed`, and the script's clock waits for `Ready`; `draw` draws. Its `main` parses its own flags and calls
  `Shell::run`.
- **Panes are declared** (`PaneDesc`: name, where they dock at the start, the open flag, what opening does, size, flags) and the shell does
  the rest: the dock layout, a closed pane docking where it was, the buttons and *Reset*, the layout kept in the ini file, `app.pane`.
- **A widget's state is a plain struct without ImGui** (`CanvasCamera`, `TextSelection`, and the shell's `SelectionHistory`), so a tool's
  state and commands hold it without a window; its drawing is a class beside it (`Canvas`, `TextView`).
- **The canvas owns no content.** It takes the input and draws the minimap, the hovered line, the lines' labels and the tip; the tool draws
  its world into the canvas's draw list and adds the lines it wants hoverable (`CanvasLine`). A click comes back as a line's index, and the
  tool opens what the index stands for (`ngen-code`'s `DrawnEdge`).
- **`ngen-code` and `ngen-introspect` move onto them; ngen-view does not.** Two users show what is generic. `ngen-introspect` gains an
  endpoint and so lists itself (its row marked *this window*), and its two tabs become three panes: Processes, Record, and Log as a tab
  beside Record.

Rejected:

- SDL's renderer hard-wired into the shell: the editor would rework the shell for its viewport.
- A Vulkan device and swapchain per tool now, as ADR 40's `src/apps/tool/` planned: a GPU device before any tool draws 3D.
- One tool-UI library: ngen-view could not take the canvas without the window code.
- The widgets inside `uistyle`: its rule, the look only, would go.
- `ngen-code` alone on the shell: one user does not show what is generic. ngen-view too: it would need the Vulkan backend now, and its frame
  loop is the renderer's.
- The names `toolshell` and `uikit`.

## Consequences

- Easier: a new windowed tool is a `Tool`, its panes and its drawing; the window, the endpoint, `--script`, screenshots, the layout, back and
  forward and the methods every tool answers ([ADR 97](0097_app_names_every_tool_answers.md)) come with the shell.
- Easier: `ngen-introspect` is driven and read like any process: its panes, its window record, its screenshots.
- Easier: a view window can use the canvas or the text view.
- Harder: two more libraries, and a program on them links `uiwidgets` and `appshell` itself (the build's links do not pass through a library
  to a program).
- Harder: the pane set builds its layout with Dear ImGui's internal dock builder (`imgui_internal.h`), as `ngen-code` did; an ImGui update can
  change it.
- Harder: ngen-view still has its own loop and windows, so the editor's view will join the shell through a backend that does not exist yet.

## Verification

- `src/appshell/`: `appshell.*` (`ShellOptions`, `takeShellFlag`, `Tool`, `ToolState`, `History`, `Shell::run`), `windowbackend.h`,
  `windowbackendsdl.*`, `panes.*` (`PaneDesc`, `PaneDock`, `PaneSet`), `history.h`, `shellcommands.cpp`.
- `src/uiwidgets/`: `canvas.*`, `canvascamera.h`, `canvasview.h`, `canvasline.*`, `labelplacer.*`, `textview.*`, `textselection.h`.
- `src/apps/code.cpp` (`CodeTool`), `src/code/ui/codewindow.*` (`declarePanes`, `draw`, the drawer on `TextView`), `src/code/ui/codecanvas.*`
  (on `Canvas`), `src/code/canvasstate.h` (`camera`, `drawerSelection`, `history`). `src/apps/introspect.cpp` (`IntrospectTool`),
  `src/introspect/introspectwindow.*` (`start`, the three panes, the `introspect.window` record).
- `build.cpp`: the `appshell` and `uiwidgets` libraries; the `code` library includes `src/appshell` and `src/uiwidgets` for the header-only
  state and links neither.
- Checked headless against `9984f90` after each step: `ngen-code`'s scripted pictures (Targets, Symbols, a flow, a hovered and an opened
  edge, the code pane with a selection, Diff mode whole and in hunks, closed panes, back, *Reset*) are pixel-identical above the status line,
  which shows times; its records are equal once the fields that moved to `app.window` are taken out, and `app.window` has them with the same
  values. A layout written with the Inspector closed is restored by the next run. `ngen-introspect` lists itself, `app.pane` closes its Log
  pane, and its layout is kept and restored. `rg` finds no SDL or RPC in `src/uiwidgets` and no ImGui in `src/code/*.{h,cpp}` outside comments.
- Differs from plan:
  - `WindowBackend` has six calls (`start`, `beginFrame`, `render`, `writeScreenshot`, `present`, `stop`), not four with
    `renderAndPresent(screenshotPath)`: the shell reads a frame back between rendering and presenting, and a frame can write several.
  - A pane's open flag stays the tool's (`PaneDesc::open` points at it, `setOpen` says what opening does), because `ngen-code`'s commands and
    its flow pane open panes by their own rules. The shell reads and writes it.
  - `PaneDock` is `Left`, `Right`, `Centre` and `Below` (under the first open pane named in `under`): panes on one side share a node as tabs,
    so no `LeftTab`. A pane is drawn with `drawPane(name, contents)`, not between `beginPane` and `endPane`.
  - The ini section is in `panes.*`, not a `layoutsettings.*` of its own.
  - `Tool::update` returns a `ToolState`, not a bool, so a scripted run can stop when the tool cannot start.
  - Back and forward is an interface the tool implements (`History`), over `SelectionHistory<Id>`.
