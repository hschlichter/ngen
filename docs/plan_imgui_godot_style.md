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
- One place that sets it, the new `uistyle` library (`src/uistyle/`), which both tools call. It depends only on ImGui.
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
7. `AGENTS.md` folder structure, root `README.md` (library list and screenshots), `GLOSSARY.md` if a term is added.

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
- The capture window's hex dump and the GPU Scene window's lists line up in columns (monospace font).

## Deferred / follow-ups

- **A style window or cvars for the style.** Trigger: someone wants to tune the style at runtime, or an agent needs to read it. ImGui's own
  `ShowStyleEditor` could open from Windows > Introspection.
- **DPI scaling.** Trigger: running on a high-DPI display where 15 px is too small; `style.FontScaleDpi` and `ScaleAllSizes` from the display
  scale SDL reports.
- **Godot-like icons** in buttons and the tree. Trigger: an icon font is vendored for another reason.
