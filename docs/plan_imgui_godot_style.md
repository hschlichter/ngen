# Plan: a Godot-like Dear ImGui style

**Status. Landed.**

## Current state

`ngen-view` (`src/imguibackendvulkan.cpp`) and `ngen-introspect` (`src/apps/introspect.cpp`) each call `ImGui::StyleColorsDark()` after
`ImGui::CreateContext()` and set nothing else. Every window draws in ImGui's default dark-blue style with its embedded ProggyClean bitmap font at
13 px. Windows are slightly translucent, widgets are square, and the selected tab has no marker. The vendored ImGui is 1.92.8, which adds fonts at
any size on demand and has a colour for the line over the selected tab (`ImGuiCol_TabSelectedOverline`).

## Scope

In:

- A style that looks and feels like the Godot 4 editor: blue-grey opaque panels, darker input fields, the editor's blue accent for checks,
  sliders, selection and the selected tab's overline, about 3 px rounded corners, flat widgets, roomier padding and a proportional sans font.
- One place that sets it, the new `uistyle` library (`src/uistyle/`), which both tools call. It depends on ImGui, and on FreeType from
  step 8.
- The font: DroidSans, already in the ImGui submodule (`external/imgui/misc/fonts/DroidSans.ttf`, Apache 2.0), compiled into the binary with
  `#embed`, so the binaries still work copied anywhere. Cousine (the same folder, SIL Open Font License 1.1) as a monospace font for the few places that line
  text up by characters: the capture window's hex dump and the GPU Scene window's index lists.
- Before and after screenshots in `screenshots/`, linked from the root `README.md`.

Out:

- Keeping the old style selectable. Decided: the Godot-like style replaces `StyleColorsDark` outright (no `ui.style` cvar).
- Godot's icons, its logo and its docking layout. Only the look of ImGui's widgets changes.
- DPI scaling of the font. Neither tool scales its UI today.

## Decisions

- **Font: DroidSans, embedded.** Alternatives: vendor Noto Sans or Inter (closer to Godot 4, but a new dependency), or keep ProggyClean
  (no work, but much less like Godot). DroidSans is the font Noto Sans grew from and is already vendored. Decided by Henrik.
- **Replace, not switch.** A cvar would have given agents a way to change the style and a way back, at the cost of a second style to keep.
  Decided by Henrik: one style.
- **Both tools.** `ngen-introspect` links only `rpccore`, `cvar`, `profile` and ImGui, so the style cannot live in `src/ui` (the view's UI,
  which pulls the renderer). A small `uistyle` library both link keeps them the same. Decided by Henrik.
- **`#embed` over a generated header.** clang (the project's compiler) supports `#embed` in C++ as an extension and lists the embedded file in
  the depfile, so editing the font rebuilds the object. The alternative, ImGui's `binary_to_compressed_c` output checked in, is a 200 KB
  generated source. `build.cpp` turns off `c23-extensions` for `uistyle.cpp` only and gives it `--embed-dir=external/imgui/misc/fonts`.
- **Tables without a grid, by style alone** (after review, to look less like ImGui). Every table in the tools has alternate rows, so the
  style can clear the lines between cells (`TableBorderLight`) and make the outer edge and the header line faint (`TableBorderStrong`)
  without a table losing its row structure. The alternative, dropping `ImGuiTableFlags_Borders` at each of the ~25 call sites, would
  remove the outer edge too, but spreads the look over every window. Henrik chose to do tables; the style-only way was picked while
  doing it, pushback welcome.
- **Fields, buttons and toggles apart, with wrappers for the toggles** (after review). Colours alone make fields inset and buttons raised;
  ImGui has no colour for a checked box, so filling it takes a wrapper at each of the ~70 checkbox and radio calls. Decided by Henrik.
- **FreeType for the fonts** (after review). Godot rasterizes with FreeType; ImGui's stb_truetype gives softer text. Vendored as a
  submodule (`external/freetype`, 2.15.0), as every dependency is, built as a static library with only the TrueType modules. Light
  hinting, Godot's default. ImGui's FreeType loader is set at run time (`ImFontAtlas::SetFontLoader`) rather than with
  `IMGUI_ENABLE_FREETYPE`, which would change how the `imgui` library itself is built for every program that links it. Decided by Henrik.

## Steps

1. `src/uistyle/uistyle.h`, `uistyle.cpp`:

   ```cpp
   namespace uistyle {

   // Sets the style and loads the fonts into the current ImGui context. Call once, after ImGui::CreateContext() and before the first frame.
   auto apply() -> void;

   // The monospace font, for text that lines up by characters. Null before apply().
   auto monoFont() -> ImFont*;

   } // namespace uistyle
   ```

   `apply()` sets every `ImGuiCol_` from a small palette derived from the Godot 4 editor theme's base colour `#363d4a` and accent `#70bafa`
   (three darker shades of the base for backgrounds, white at low alpha for hover and separators), the sizes and roundings, and loads DroidSans
   at 15 px as the default font and Cousine at the same size.
2. `src/uistyle/README.md`: what the style is, the palette, the fonts and their licences, how to change it.
3. `build.cpp`: the `uistyle` static library; `ngen-view` and `ngen-introspect` link it.
4. `src/imguibackendvulkan.cpp`, `src/apps/introspect.cpp`: `uistyle::apply()` in place of `ImGui::StyleColorsDark()`.
5. `src/ui/capturewindow.cpp`, `src/ui/gpuscenewindow.cpp`: push `uistyle::monoFont()` around the hex dump and the padded index lists. The
   `ui` library links `uistyle`.
6. Panels on a background, after review: every window's parts ran into one grey. `uistyle::beginWindow()` gives a window the dark
   background, toolbars and tab bars stand on it, and each part (a list, an inspector, a tab's contents) is a panel
   (`uistyle::beginPanel()` / `endPanel()`, a child window in the panel colour). Panels side by side use `uistyle::beginSplit()`, a
   resizable table with its borders hidden, whose column border would otherwise draw a line through the gap. Every window of both tools,
   except the frame budget overlay. The tabs behind take the darker field colour so they show on the background. Culling and Debug View
   fitted their height to their contents when first opened, which a fitted panel defeats; they get a real first height.
7. Tables without a grid and thin scrollbars, in `applyColors` and `applySizes`: `TableBorderLight` clear, `TableBorderStrong` white at
   6 %, `ScrollbarSize` 10 with a 2 px padding.
8. FreeType: the `external/freetype` submodule; the `freetype` static library in `build.cpp` (C11, `FT2_BUILD_LIBRARY`,
   `FT_CONFIG_MODULES_H` pointing at `src/uistyle/freetypemodules.h`, the base, `truetype`, `sfnt`, `psnames`, `autofit`, `smooth` and
   `gzip` sources); `imgui_freetype.cpp` compiled into `uistyle`; `loadFonts` sets `ImGuiFreeType::GetFontLoader()` with
   `ImGuiFreeTypeLoaderFlags_LightHinting`. Every program and library that links `uistyle` links `freetype`.
9. `AGENTS.md` folder structure, root `README.md` (library list and screenshots), `GLOSSARY.md` if a term is added.
10. Fields, buttons and toggles apart, after review: all three were `dark1`, so they blended. `FrameBg` is `dark3` (inset, darker than the
    window's background), `Button` a raised shade lighter than the panel (`70,78,95`, hovered `84,93,112`). `uistyle::checkbox()` and
    `uistyle::radioButton()` (the same arguments as ImGui's) fill a checked box or radio with the accent, with a dark tick or dot;
    every `ImGui::Checkbox` and `ImGui::RadioButton` in `src/ui` and `src/introspect` calls them instead.
11. Smaller toggles, after review: ImGui sizes a checkbox or radio to the widgets' full height (23 px), which felt too big. The wrappers
    draw their own, the box or circle the size of the text (15 px) as in Godot, inside an invisible button of the widgets' height so a row
    keeps its height and baseline.
12. Toggle hover, after review: an unchecked toggle's hovered fill (`28,31,38` over `22,24,30`) was too faint to see. Hovered, an unchecked
    box or circle gets a 1 px accent outline and the label turns white; a checked one already lightens to `accentLight`.

## Visibility

- Records, RPC methods, console commands: none added or changed. The style is fixed in code, by the decision above, so no record shows it and
  nothing changes it at runtime. That is a named gap: an agent cannot read or change the style.
- Windows: every window of `ngen-view` and `ngen-introspect` changes look. No window is added.
- The flow: `uistyle::apply()` runs once at start-up, in `ImGuiBackendVulkan::init` for the view and in `runWindow` for introspect, after the
  ImGui context is made; `src/uistyle/README.md` says so.

## Verification

- `ngen-view` on Sponza at `/root/PhysCamera001` with the Cvars, Camera, LOD and Performance windows open (`--show-ui`, the same `imgui.ini`
  layout) shows the new style; the screenshot is compared with the one taken before the change.
- `ngen-introspect --select=asset/status` shows the new style: the tabs on the dark background, the processes and record panels apart, the
  background between them and no line through the gap. `--log` shows the log in a panel.
- Every `ngen-view` window (the two layouts above, plus Frame Debugger, Assets, Counters, Culling, Capture, Streaming and Debug View) shows
  its parts as panels on the dark background; Culling and Debug View open at a usable height.
- `ngen-view assets/three_cubes.usda --frames=80 --screenshot=…` without `--show-ui` is byte-identical before and after: only the UI changed.
- The log of a run has no new warnings or errors; `ImGuiInitialized` is logged as before.
- The capture window's hex dump and the GPU Scene window's lists line up in columns (monospace font): seen on Sponza in screenshots of
  the Capture window's hex view of `drawCommands` and GPU Scene's Culling and Compaction tabs, opened by temporary edits to the windows'
  first state, since a script can't start a capture or pick a tab.
- `ngen-view` builds in release and gamerelease, with no warnings from this change; with `--show-ui` on three_cubes, the windows are
  pixel-identical to debug's (only the status bar's live numbers differ), and the logs have no warnings or errors.
- Fields, buttons and checked toggles are told apart in every screenshot: fields darker than the background, buttons lighter than the panel,
  checked boxes and radios filled with the accent.
- Toggles are the size of the text, and a hovered unchecked one shows its accent outline: seen in a screenshot with hover forced on, and
  checked by Henrik in the window.
- Hover and press colours of fields, buttons, tabs and rows: not reachable headless; checked by Henrik in the window.
- Dragging the gap between two split panels resizes them, and so does dragging the Frame Debugger's panel edge: not reachable headless;
  checked by Henrik in the window.
- Tables show no lines between cells; headers and alternate rows still set them apart (the GPU Scene, Render Debug, Memory, Assets and
  Counters tables in the screenshots).
- Text is rasterized by FreeType: at 3x, the baseline and x-height of the tab labels fall on whole pixels where stb_truetype blurred them.
  `freetype` builds with no warnings.

## Deferred / follow-ups

- **A style window or cvars for the style.** Trigger: someone wants to tune the style at runtime, or an agent needs to read it. ImGui's own
  `ShowStyleEditor` could open from Windows > Introspection.
- **DPI scaling.** Trigger: running on a high-DPI display where 15 px is too small; `style.FontScaleDpi` and `ScaleAllSizes` from the display
  scale SDL reports.
- **Godot-like icons** in buttons and the tree. Trigger: an icon font is vendored for another reason.
- **Chevrons** and **docking** (the windows as tabbed panels around the viewport, the ImGui docking branch). Each looks less like ImGui,
  each changes many windows or how input reaches the viewport. Trigger: Henrik picks one; each gets its own plan. Labels on the left landed
  with [plan_imgui_property_grid.md](plan_imgui_property_grid.md), number fields with [plan_imgui_number_fields.md](plan_imgui_number_fields.md),
  filled toggles with step 10.
