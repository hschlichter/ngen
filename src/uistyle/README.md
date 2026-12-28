# uistyle

The look of every Dear ImGui window in the tools: colours, sizes and fonts. `ngen-view` and `ngen-introspect`
both use it, so the two tools look the same. It depends on ImGui and on FreeType (`external/freetype`), which rasterizes the fonts.

![ngen-view's windows in the style](../../screenshots/ui_style_godot_01.png)

## Where it sits

`uistyle::apply()` runs once at start-up, right after `ImGui::CreateContext()` and before the first frame: in `ImGuiBackendVulkan::init`
for the view (`src/imguibackendvulkan.cpp`) and in `Shell::run` for the tools in the app shell, `ngen-code` and `ngen-introspect`
(`src/appshell/appshell.cpp`). It replaces ImGui's style,
sets FreeType as the atlas's font loader and adds the fonts to the atlas. A view the editor hosts (`ngen-view --host`) then calls
`uistyle::applyHosted()` once, which swaps the palette for the hosted one (below) and turns Ctrl+W off. Nothing changes it afterwards. No
record shows the style and no method changes it; the view's `view.ui.windows` says whether it is hosted.

## The style

- **Palette.** A blue-grey theme: the base colour `#363d4a` for panels, a lighter shade for buttons (`#464e5f`), three
  shades toward black for what sits behind or below them (`#262b34` popups, table headers and the tabs behind; `#1e2229` title bars, the menu
  bar and the background behind panels; `#16181e` input fields and borders), white at low alpha for hover, separators and scrollbars, and the
  accent `#70bafa` for checks, sliders, selection, plots and the line over the selected tab. Text is `#cdcfd2`.
- **The hosted palette** (`applyHosted`, a hosted view's): the same roles near black (`#121416` panels at 94 % opacity, `#08090a` behind
  them at 90 %, `#040506` fields), so the view's windows read as overlays on the picture the editor shows around them, and a teal accent
  `#40aac8` (`uistyle::hostedAccent()`), the colour the editor frames that picture in, apart from the editor's blue.
- **Changes.** Added `#73c991`, changed `#e2c08d`, removed `#f2777a` (`uistyle::addedColor`, `changedColor`, `removedColor`), for a tool that
  marks what a change did. Each is drawn with its glyph (`+`, `~`, `−`), so a change is never told by colour alone. An error's text is
  `uistyle::errorColor` (`#ff7366`): a failed call, a refused open, a process that ended badly.
- **Prims' kinds.** Groups `#9aa8b8`, geometry `#e6a46a`, point instancers `#c294e8`, shading `#e486b4`, lights `#f0d264`, cameras
  `#84cc8c`, LOD heuristics `#8caafa` (`uistyle::groupColor`, `geometryColor`, …), the colours of the editor's prim icons; each is drawn
  with its icon (`uiwidgets::Icon`), so a kind is never told by colour alone.
- **Axes.** X `#f06464`, Y `#78d26e`, Z `#6496ff` (`uistyle::axisXColor`, …), the gizmos' red, green and blue a little softer.
  `uistyle::dragAxes()` draws three numbers as X, Y and Z drag fields side by side, each marked by a bar of its colour on its left edge, and
  says whether a value changed, one is held, and one was let go after a change (where an edit is authored).
- **Chips.** `uistyle::chip(text, colour, tooltip)`: a short word in a colour on a tint of it, rounded, the text line's height, as a badge in
  a row (`inst`, `ref`, `over`) or a layer's name beside a value; `chipWidth()` the room it takes. `uistyle::toggleChip()` is a chip that
  switches what a list shows: in its colour while on, dim while off (the editor's Assets, Console and Asset Browser panes' filters).
- **Fields, buttons and toggles look different**. Fields (text, numbers, sliders, a combo's value, an unchecked box) are inset:
  darker than the window's background, so they show on it and on a panel. Buttons are raised: lighter than the panel. A checked box or radio
  button is filled with the accent. `uistyle::checkbox()` and `uistyle::radioButton()` draw them, as ImGui has no colour for a checked box
  and sizes its own to the widgets' full height (23 px): the box or circle is the size of the text, with a dark tick or dot when
  on, inside an item of the widgets' height so a row keeps its height and baseline. Hovered, an unchecked one gets an accent outline (its
  fill barely lightens on the dark field colour) and a checked one the lighter accent; the label turns white. Every checkbox and radio
  button in the tools uses them in place of `ImGui::Checkbox` and `ImGui::RadioButton`, with the same arguments. A combo is an inset value
  with a raised arrow.
- **Tabs.** The selected tab has the panel's colour, so it joins the panel below it, and the accent line above it. A docked window's first
  panel starts right under its tab bar and spans the window's width, past the window's top and side padding, with square top corners
  (`beginPanel`), so the tab and its panel are one shape; the bottom padding stays, the gap to the pane below. ImGui draws that line only
  for a tab bar that asks for it: pass `ImGuiTabBarFlags_DrawSelectedOverline` to `ImGui::BeginTabBar`, as every tab bar in the tools does.
- **Shapes.** Windows round their corners by 4 px, widgets by 3 px. Widgets are flat: only windows, popups, child frames and tables have
  borders. The padding is roomier than ImGui's default. Windows have no collapse arrow; a double-click on the title still collapses one.
- **Panels are opaque.** ImGui's default windows are slightly translucent; these are not.
- **Number fields as spin sliders.** A number shows in a field; dragging left or right changes it, and a click without a drag
  opens it for typing (`io.ConfigDragClickToInputText`, set by `apply()`). A number in a range has a thin accent bar along the field's
  bottom showing where the value sits, in place of ImGui's slider grab over the value. `uistyle::sliderScalar()`, `sliderFloat()` and
  `sliderInt()` take ImGui's slider arguments and are ImGui drag fields whose speed makes the field's width the whole range (in ratio for a
  logarithmic one); every ranged number in the tools uses them. Open-ended numbers are ImGui's drag fields (`ImGui::DragFloat`,
  `DragScalar`) with a speed for their values; the Cvars window's move 0.5 % of the value per pixel, as a cvar's magnitude is its own.
- **Tables without a grid**, as trees. No lines between cells: the header stands apart by its background (`#262b34`), rows by the
  alternate rows' tint, and the table's outer edge and the line under the header are faint. A column's edge lights while hovered or
  dragged. The style does this for every table (`TableBorderLight` is clear, `TableBorderStrong` faint), so the tables keep their
  `ImGuiTableFlags_Borders`.
- **Thin scrollbars.** A 6 px grab with round ends, on no track.
- **Panels on a background.** A window's parts stand apart instead of running into one grey. The window's
  background is dark (`#1e2229`). Toolbars, header lines and tab bars stand on it, and each part of the window (a list, an inspector, a
  tab's contents, a timeline) is a panel in the panel colour with rounded corners and padding. The background shows as a gap between panels.
  - `uistyle::beginWindow()` in place of `ImGui::Begin`: the window with the dark background. A window with a close button (an open flag)
    also closes on Ctrl+W while it is focused: the shortcut routes to the focused window only.
  - `uistyle::beginPanel()` / `endPanel()`: a panel, a child window. A zero size fills what is left of the window;
    `ImGuiChildFlags_AutoResizeY` fits it to its contents, for a panel above another. Take a height the panel's contents need (a list's
    share of the window) before the panel begins: inside a panel fitted to its contents, the space left is last frame's. A window that fits
    itself to its contents when it first opens (`SetNextWindowSize` with a height of 0) does not see a fitted panel's height in time, so
    such a window gets a real first height instead.
  - `uistyle::beginSplit()`: panels side by side, one per column of a resizable table whose borders are hidden, so the gap between two
    panels drags to resize them. A table takes its border colours when it begins, so the tables inside the panels keep theirs.
  - `uistyle::detailsSplitter()`: a horizontal splitter between a list and the details under it, a line with a grip; dragging it sets the
    details' height, a double click gives them their first. ngen-editor's Assets, Console and Asset Browser panes use it.

  Every window of `ngen-view` and `ngen-introspect` is laid out this way except the frame budget overlay, which stands over the viewport
  on its own.

- **Labels on the left.** An inspector puts each setting on a row: its name on the left, its widget filling the right. ImGui puts a
  label to the right of its widget, which is the layout that reads most as ImGui. The settings windows (Render Debug's View tab, Culling,
  Camera, LOD) and the World window's inspector use a property grid instead:
  - `uistyle::beginProperties()` / `endProperties()`: a two-column table without borders, the names 40 % of its width.
  - `uistyle::property(label, tooltip)`: starts a row. It draws the name, dimmer than the text and aligned to the widgets' text, and leaves
    the cursor in the value column with the next item's width set to fill it, so any widget follows with a `##` id. The tooltip shows while
    the name or the row's last widget is hovered, in place of a `(?)` marker.
  - `cvarProperty(label, name)` (`src/ui/cvarwindow.h`): a row with a checkbox over a Bool cvar, its description as the tooltip.

  Each setting is a row, checkboxes too, and a choice among many is a combo. Toolbars (filters, `Live`, `Pause`) stay inline.
  The Cvars window lays its values out the same way with a table of its own.

  ![The property grid in Render Debug, Camera, LOD and Culling](../../screenshots/ui_style_property_grid_01.png)

`Header` is one colour for both selected rows and collapsing headers, so collapsing headers are tinted with the accent too.

## Fonts

FreeType rasterizes the fonts in place of ImGui's built-in stb_truetype: `apply()` sets ImGui's FreeType font loader
(`external/imgui/misc/freetype/imgui_freetype.cpp`, compiled into `uistyle`) with light hinting. Light hinting snaps glyphs
to the pixel grid vertically only, so the baseline and the x-height are sharp and the font keeps its own spacing. The loader is set at run
time, not with `IMGUI_ENABLE_FREETYPE`, so the `imgui` library is built the same with or without it.

`build.cpp` builds FreeType (a submodule at `external/freetype`, 2.15.0) as the `freetype` static library, compiled as C11. It builds only
the modules TrueType fonts need (the SFNT container, the TrueType driver, PostScript glyph names, the auto-hinter and the anti-aliasing
rasterizer); `freetypemodules.h` lists them in place of FreeType's list of every format. A program that links `uistyle` links `freetype`
too, as it links `imgui`: the build passes no library's links on.

Both fonts come with Dear ImGui (`external/imgui/misc/fonts`). `#embed` compiles them into the binary, so a tool needs no file beside it and
still works copied anywhere. `#embed` is a clang extension in C++. `build.cpp` turns off its warning (`c23-extensions`) for `uistyle.cpp`
only, and gives that file `--embed-dir=external/imgui/misc/fonts`. The depfile lists the fonts, so a changed font rebuilds the object.

- **DroidSans**, 15 px: the default font. Licensed under the Apache License 2.0.
- **Cousine**, 15 px: monospace, from `uistyle::monoFont()`. Use it for text that lines up by characters, such as hex dumps and padded
  columns: `ImGui::PushFont(uistyle::monoFont(), 0.0f)` keeps the current size. Licensed under the SIL Open Font License 1.1.

FreeType is used under the FreeType License (`external/freetype/docs/FTL.TXT`), which asks for this credit in the documentation of a
program built with it: portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved.

## Changing it

Colours are in `applyColors`, sizes and roundings in `applySizes`, fonts and their hinting (`FontLoaderFlags`) in `loadFonts`
(`uistyle.cpp`). To see a change, run the view
headless with `--show-ui` and the windows open, as the `run-headless` skill describes, and compare the screenshot with one from before.
Without `--show-ui` the screenshot leaves the UI out, so it must not change at all.
