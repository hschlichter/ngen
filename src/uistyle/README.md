# uistyle

The look of every Dear ImGui window in the tools: colours, sizes and fonts, after the Godot 4 editor. `ngen-view` and `ngen-introspect`
both use it, so the two tools look the same. It depends only on ImGui.

![ngen-view's windows in the style](../../screenshots/ui_style_godot_01.png)

## Where it sits

`uistyle::apply()` runs once at start-up, right after `ImGui::CreateContext()` and before the first frame: in `ImGuiBackendVulkan::init`
for the view (`src/imguibackendvulkan.cpp`) and in `runWindow` for introspect (`src/apps/introspect.cpp`). It replaces ImGui's style and
adds the fonts to the atlas. Nothing changes it afterwards. No record shows the style and no method changes it.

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
- **Panels on a background.** A window that fills the screen and lays out its own parts, as `ngen-introspect` does, takes
  `uistyle::backgroundColor()` (`#1e2229`) as its background and puts each part in a panel: `uistyle::beginPanel()` / `endPanel()`, a child
  window in the panel colour with rounded corners and padding. The background shows as a gap between panels and behind the tabs, as in
  Godot's editor, so the parts do not run into one grey. Floating windows over the viewport need neither.

`Header` is one colour for both selected rows and collapsing headers, so collapsing headers are tinted with the accent too.

## Fonts

Both fonts come with Dear ImGui (`external/imgui/misc/fonts`). `#embed` compiles them into the binary, so a tool needs no file beside it and
still works copied anywhere. `#embed` is a clang extension in C++. `build.cpp` turns off its warning (`c23-extensions`) for `uistyle.cpp`
only, and gives that file `--embed-dir=external/imgui/misc/fonts`. The depfile lists the fonts, so a changed font rebuilds the object.

- **DroidSans**, 15 px: the default font. Licensed under the Apache License 2.0.
- **Cousine**, 15 px: monospace, from `uistyle::monoFont()`. Use it for text that lines up by characters, such as hex dumps and padded
  columns: `ImGui::PushFont(uistyle::monoFont(), 0.0f)` keeps the current size. Licensed under the SIL Open Font License 1.1.

## Changing it

Colours are in `applyColors`, sizes and roundings in `applySizes`, fonts in `loadFonts` (`uistyle.cpp`). To see a change, run the view
headless with `--show-ui` and the windows open, as the `run-headless` skill describes, and compare the screenshot with one from before.
Without `--show-ui` the screenshot leaves the UI out, so it must not change at all.
