# 95. ngen-code keeps its panes' layout between runs; every pane opens on its own

Date: 2026-12-17

## Status

Accepted

Supersedes [ADR 93](0093_code_panes_dock_on_imgui_docking_branch.md) in one part: the layout built at start-up and not saved.

## Context

ADR 93 docked ngen-code's panes and built the same layout at every start, because a saved layout would make headless runs depend on a file.
Using the window showed the cost: panes moved, closed or resized are back where they started at the next run. The flow pane and the code
drawer had a second limit: open only while they held something (a flow's columns, a node with code), so neither could be opened, or kept
open, with nothing selected, and closing a flow closed its pane. Henrik asked for both on 2026-12-17, after review of the toolbar's pane
buttons: the flow and code panes open with nothing selected, and the layout is remembered.

## Decision

- **The layout is kept in Dear ImGui's ini file**: the windows and the dock nodes they are in, as ImGui writes them, plus a section of its
  own, `[NgenCode][Panes]`, with which panes are open (the window opens and closes them, not ImGui). A run in a terminal keeps it in
  `.ngen-code/layout.ini` in the working folder, beside the index cache, which the repository ignores already. Written when the run ends and
  whenever ImGui marks its settings changed (a pane moved, docked or resized, or opened or closed).
- **A scripted run keeps none** unless `--layout=PATH` names a file: `--script` and `--frames` runs start from the layout the window builds, so
  their records and screenshots are the same on any machine. `--layout` is also how a check looks at a kept layout.
- **The window restores a kept layout instead of building one**: when the ini file has the dockspace's node, the panes that were open dock
  where they were (`CodeWindow::draw`, then `dockClosedPanes` leaves them). *Reset* builds the starting layout again.
- **Every pane is open until closed**, the flow pane and the drawer too (`CanvasState::flowOpen`, `drawerOpen`). Empty, each says what
  fills it; the empty flow pane offers the selected function's flow, the empty drawer shows the selection's code once something with code is
  selected. Escape in the flow pane empties it, leaving the pane where it is; its tab's close button closes it.

Rejected:

- `imgui.ini` beside the binary: binaries are copied around (the tools are rooted at their working folder), and two worktrees would share
  one layout.
- A layout per user in `~/.config`: one layout for every checkout, and a second place the tool writes to.
- Keeping the layout in scripted runs too: a script's records and screenshots would depend on how a person left the window.

## Consequences

- Easier: the window comes back as it was left; the flow pane and the drawer can be placed and kept before anything is selected.
- Harder: what a person sees at start depends on a file; *Reset*, `code.layout.reset` or deleting `.ngen-code/layout.ini` returns to the
  start. The ini's dock nodes are ImGui's format and can change with an ImGui update (ImGui ignores what it cannot read). The window's own size
  and place are not kept.

## Verification

- `src/apps/code.cpp`: `--layout`, the default file, `io.IniFilename`, the save before the canvas goes; log events `CodeLayoutRestored`,
  `CodeLayoutSaved`.
- `src/code/ui/layoutsettings.*`: `registerLayoutSettings` (the `[NgenCode][Panes]` section), `noteLayoutChanges`.
- `src/code/ui/codewindow.cpp`: `draw` (restoring), `buildLayout`, `dockClosedPanes`, `drawPaneButtons`, `drawDrawer`'s empty state;
  `src/code/ui/flowpane.cpp`: `drawEmpty`; `src/code/flownav.*`: `closeFlow`, `clearFlow`.
- Records: `code.canvas`'s `layout` (`file`, `restored`) and `flow_open`; `code.pane` takes `flow` and `code`.
- Since [ADR 96](0096_tools_in_an_app_shell_with_shared_widgets.md) (2026-12-21), the layout is the app shell's, for every tool on it:
  `ShellOptions::defaultLayoutFile` and `--layout` (`src/appshell/appshell.*`), the `[NgenCode][Panes]` section and the restore in
  `appshell::PaneSet` (`src/appshell/panes.*`); `layoutsettings.*` is gone. The log events are `LayoutRestored` and `LayoutSaved` in
  category `Engine`, and `app.window`'s `layout` replaces `code.canvas`'s ([ADR 97](0097_app_names_every_tool_answers.md)).
  `ngen-introspect` keeps its layout the same way, in `.ngen-introspect/layout.ini`.
- Checked headless with `--layout`: a first run opened the flow and code panes empty and closed the outline; with the drawer's node edited to
  200 pixels in the file, a second run restored it (`restored: true`, the outline closed, the drawer 200 pixels high).

Where the code differs from the request: nothing.
