# Plan: labels on the left, a property grid for the settings windows

**Status. Landed.**

## Current state

The tools' ImGui windows have the Godot-like style of [plan_imgui_godot_style.md](plan_imgui_godot_style.md): panels on a dark background,
gridless tables, FreeType text. What still reads most as Dear ImGui is where labels go: ImGui puts a widget's label to its right
(`[ 0.75 ]  Split lambda`), and the windows set a fixed item width per widget so the labels line up. Godot's inspector puts each setting on
a row of a two-column grid, the name on the left and the widget filling the right.

The Cvars window (`src/ui/cvarwindow.cpp`) already lays its values out that way, with a table of its own. The other settings are
checkboxes and sliders with labels on the right, often several to a line: Render Debug's View tab (twelve view-mode radio buttons, a line
of overlay checkboxes, the shadow, ambient and sampler settings), Culling's switches, the Camera window's modes and debug camera, and the
LOD window's settings strip.

## Scope

In:

- A property grid in `uistyle`: `beginProperties()`, `property()`, `endProperties()`.
- The settings forms on it: Render Debug's View tab, Culling's switches and depth pyramid, the Camera window's modes and debug camera, the
  LOD window's controls and layers.
- One row per setting, checkboxes included. Render Debug's twelve view modes become one "View mode" combo.
- Help markers (`(?)`) in those forms become the row's tooltip, shown while its label or its widget is hovered.

Out:

- Toolbars: filter fields, `Live`, `Pause`, `Detail`, the list filters ("under selection", "late", …), Capture's image controls, the
  Streaming window's layer switches. Godot keeps its toolbars inline too.
- The Cvars window: its table is already a property grid, with group rows and a reset column the helper does not need.
- Godot-like widgets (number fields dragged with a thin bar, checkbox icons) and docking: follow-ups of the style plan.

## Decisions

- **Scope: the settings forms**, not toolbars and not every labelled widget. Toolbars as forms would be tall and unlike Godot, whose
  toolbars are inline. The LOD settings strip grows taller as a grid; its list keeps less of the window. Decided by Henrik.
- **One row per toggle; the view modes in a combo.** Godot's inspector gives every property a row and picks one of many from a dropdown.
  Picking a view mode takes two clicks instead of one. The alternative, a group per row (label "Overlays", its checkboxes wrapping on the
  right), is shorter but less like Godot. Decided by Henrik.
- **A table-based helper over wrapped widgets.** `property(label)` draws the label and leaves the cursor in the value column with the item
  width set, so any ImGui widget follows with a `##` id. The alternative, `uistyle::checkbox(label, …)`, `uistyle::sliderFloat(label, …)`,
  would copy ImGui's widget API one function at a time. Mine; pushback welcome.
- **The tooltip belongs to the row.** Godot shows a property's help when its name is hovered. `property(label, tooltip)` shows the tooltip
  while the label or the row's last widget is hovered; the help markers go. Mine; pushback welcome.
- **LOD's controls and layers side by side**, two grids in one table row, so the settings panel grows by half as much. Mine; pushback
  welcome.

## Steps

1. `src/uistyle/uistyle.h`, `uistyle.cpp`:

   ```cpp
   // Begins a property grid, as Godot's inspector lays out settings: one row per setting, its name on the left in a dimmer colour, its
   // widget filling the right. Rows come from property(); end the grid with endProperties() when this returns true.
   auto beginProperties(const char* id) -> bool;

   // Starts a row: draws the label and leaves the cursor in the value column, with the next item's width set to fill it. Give the widget
   // a "##" label. The tooltip, when not empty, shows while the label or the row's last item is hovered.
   auto property(const char* label, std::string_view tooltip = {}) -> void;

   auto endProperties() -> void;
   ```

   A two-column table without borders: the label column 40 % of the width, the value column the rest. The label is aligned to the
   widgets' text (`AlignTextToFramePadding`) in the text colour at 70 %. The row's tooltip is kept until the next `property()` or
   `endProperties()`, which checks the row's last item.
2. `src/ui/cvarwindow.h`, `.cpp`: `cvarProperty(label, name)`, a row with a checkbox over a Bool cvar, its description as the tooltip.
3. `src/ui/renderdebugwindow.cpp`, `drawViewTab`: "View mode" a combo; Overlays, Shadows, Ambient and Texture sampling each a section
   (`SeparatorText`) with a grid; every checkbox a row; the fixed item widths go.
4. `src/ui/cullingwindow.cpp`: the switches and the overlay view a grid, the help markers their tooltips; "Depth pyramid" a row with the
   checkbox and the level slider, moved up from between the statistics into the grid. The statistics below stay as they are, their help
   markers too.
5. `src/ui/camerawindow.cpp`: Follow ground, Height (m), Debug camera, the four main/debug radio pairs and Trail as rows.
6. `src/ui/lodwindow.cpp`: `drawControls` and `drawLayers` each a grid, side by side; the reset and Triangle Size view buttons and the
   legend below them.
7. `src/uistyle/README.md`: the property grid, and which windows use it.

## Visibility

- Records, RPC methods, console commands: none added or changed. Only where labels are drawn changes; every setting is reachable as it was
  (the cvars, the LOD tool's requests, the render debug flags).
- Windows: Render Debug, Culling, Camera and LOD change layout. No window is added.
- The flow: drawn in the UI's frame as before; `src/uistyle/README.md` describes the grid.

## Verification

- Screenshots on Sponza at `/root/PhysCamera001` with `--show-ui`: Culling, Camera and LOD show their settings as rows, names on the left,
  widgets filling the right, no `(?)` markers. Render Debug's View tab (selected for the screenshot only) shows the "View mode" combo and
  one row per setting.
- `ngen-view assets/three_cubes.usda --frames=80 --screenshot=…` without `--show-ui` is byte-identical to before: only the UI changed.
- The log of a run has no warnings or errors.
- The build has no warnings; `format` applied.
- The tooltips: not reachable headless; checked by Henrik in the window.

## Deferred / follow-ups

- **The Cvars window on the helper.** Trigger: the helper grows group rows and a trailing column, or the Cvars table needs changing anyway.
- **Toolbars and the Streaming window's switches.** Trigger: a toolbar gets long enough to wrap, or reads as a form.
