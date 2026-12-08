# uistyle

The look of every Dear ImGui window in the tools: colours, sizes and fonts, after the Godot 4 editor. `ngen-view` and `ngen-introspect`
both use it, so the two tools look the same. It depends on ImGui and on FreeType (`external/freetype`), which rasterizes the fonts.

![ngen-view's windows in the style](../../screenshots/ui_style_godot_01.png)

## Where it sits

`uistyle::apply()` runs once at start-up, right after `ImGui::CreateContext()` and before the first frame: in `ImGuiBackendVulkan::init`
for the view (`src/imguibackendvulkan.cpp`) and in `runWindow` for introspect (`src/apps/introspect.cpp`). It replaces ImGui's style,
sets FreeType as the atlas's font loader and adds the fonts to the atlas. Nothing changes it afterwards. No record shows the style and no method changes it.

## The style

- **Palette.** The Godot 4 editor's default theme: the base colour `#363d4a` for panels, three shades of it toward black for what sits
  behind or below them (`#262b34` input fields, buttons, popups, table headers and the tabs behind; `#1e2229` title bars, the menu bar and the background behind panels;
  `#16181e` borders), white at low alpha for hover, separators and scrollbars, and the accent `#70bafa` for checks, sliders, selection, plots
  and the line over the selected tab. Text is `#cdcfd2`.
- **Tabs.** The selected tab has the panel's colour, so it joins the panel below it, and the accent line above it. ImGui draws that line only
  for a tab bar that asks for it: pass `ImGuiTabBarFlags_DrawSelectedOverline` to `ImGui::BeginTabBar`, as every tab bar in the tools does.
- **Shapes.** Windows round their corners by 4 px, widgets by 3 px. Widgets are flat: only windows, popups, child frames and tables have
  borders. The padding is roomier than ImGui's default. Windows have no collapse arrow; a double-click on the title still collapses one.
- **Panels are opaque.** ImGui's default windows are slightly translucent; these are not.
- **Tables without a grid**, as Godot's trees. No lines between cells: the header stands apart by its background (`#262b34`), rows by the
  alternate rows' tint, and the table's outer edge and the line under the header are faint. A column's edge lights while hovered or
  dragged. The style does this for every table (`TableBorderLight` is clear, `TableBorderStrong` faint), so the tables keep their
  `ImGuiTableFlags_Borders`.
- **Thin scrollbars.** A 6 px grab with round ends, on no track.
- **Panels on a background.** As in Godot's editor, a window's parts stand apart instead of running into one grey. The window's
  background is dark (`#1e2229`). Toolbars, header lines and tab bars stand on it, and each part of the window (a list, an inspector, a
  tab's contents, a timeline) is a panel in the panel colour with rounded corners and padding. The background shows as a gap between panels.
  - `uistyle::beginWindow()` in place of `ImGui::Begin`: the window with the dark background.
  - `uistyle::beginPanel()` / `endPanel()`: a panel, a child window. A zero size fills what is left of the window;
    `ImGuiChildFlags_AutoResizeY` fits it to its contents, for a panel above another. Take a height the panel's contents need (a list's
    share of the window) before the panel begins: inside a panel fitted to its contents, the space left is last frame's. A window that fits
    itself to its contents when it first opens (`SetNextWindowSize` with a height of 0) does not see a fitted panel's height in time, so
    such a window gets a real first height instead.
  - `uistyle::beginSplit()`: panels side by side, one per column of a resizable table whose borders are hidden, so the gap between two
    panels drags to resize them. A table takes its border colours when it begins, so the tables inside the panels keep theirs.

  Every window of `ngen-view` and `ngen-introspect` is laid out this way except the frame budget overlay, which stands over the viewport
  on its own.

`Header` is one colour for both selected rows and collapsing headers, so collapsing headers are tinted with the accent too.

## Fonts

FreeType rasterizes the fonts, as it does in Godot, in place of ImGui's built-in stb_truetype: `apply()` sets ImGui's FreeType font loader
(`external/imgui/misc/freetype/imgui_freetype.cpp`, compiled into `uistyle`) with light hinting, Godot's default. Light hinting snaps glyphs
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
