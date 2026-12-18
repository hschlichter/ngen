# Plan: number fields as Godot's spin sliders

**Status. Landed.**

## Current state

After [plan_imgui_godot_style.md](plan_imgui_godot_style.md) and [plan_imgui_property_grid.md](plan_imgui_property_grid.md), the tools'
number fields are still ImGui's: a range slider (`ImGui::SliderFloat`, `SliderInt`, `SliderScalar`) draws an accent grab over the value it
shows, and a click jumps the value to where the mouse is; an open-ended number is a typed field (`InputFloat`, `InputScalar`,
`InputDouble`) or, in three places, a drag field (`DragFloat`, `DragFloat3`, `DragFloatRange2`).

Godot has one control for all of them, the spin slider: the value in a field; dragging left or right changes it; a click without a drag
opens it for typing; a ranged one has a thin bar along its bottom showing where the value sits in the range.

There are 15 range sliders (Render Debug, Culling, Capture, GPU Scene, Streaming, introspect's refresh interval, the Cvars window's ranged
values) and 4 typed number fields (LOD bias and hysteresis, the Streaming window's flight speed, the Cvars window's open-ended values).

## Scope

In:

- `uistyle::sliderScalar()`, `sliderFloat()`, `sliderInt()`: the ranged spin slider, in place of every `ImGui::Slider*` in `src/ui` and
  `src/introspect`.
- The typed number fields become drag fields: drag to change, click to type.
- A click without a drag on any drag field opens it for typing (`io.ConfigDragClickToInputText`), so the three existing drag fields behave
  the same.

Out:

- Up/down arrows on open-ended fields (Godot shows them on hover). ImGui's `InputFloat` step buttons are not used anywhere.
- Text fields, combos, colour editors: not number fields.
- `src/editor` (not built).

## Decisions

- **Godot's behaviour, not only its look.** Dragging moves the value relative to where it was grabbed, the field's width covering the whole
  range; a click without a drag types. A slider no longer jumps to where it is clicked. The alternative, keeping ImGui's slider and drawing
  only the bar, is less code but behaves unlike the look. Decided by Henrik.
- **Ranged and open-ended fields.** Godot's typed number fields are spin sliders too. Each open-ended field gets a drag speed suited to its
  values. Decided by Henrik.
- **Built on `ImGui::DragScalar`.** ImGui's drag behaviour already accumulates the mouse's movement into the value, clamps to the range, and
  works in ratio space for `ImGuiSliderFlags_Logarithmic`: a speed of `(max - min) / width` makes the field's width the whole range, linear or
  logarithmic. `io.ConfigDragClickToInputText` (marked beta in `imgui.h`) gives click-to-type. The wrapper adds the speed and draws the bar.
  The alternative, a widget of our own, would copy ImGui's drag, typing and clamping. Mine; pushback welcome.
- **The Cvars window's open-ended values drag in proportion to their size** (0.5 % of the value per pixel, at least one unit of the type's
  precision), because a cvar's magnitude is unknown: a budget in bytes and a fraction share the editor. Mine; pushback welcome.

## Steps

1. `src/uistyle/uistyle.h`, `uistyle.cpp`:

   ```cpp
   // A number in a range, as Godot's spin slider: the value in a field, a thin accent bar along its bottom showing where the value sits in
   // the range. Dragging left or right changes it, the field's width covering the whole range (in ratio, with ImGuiSliderFlags_Logarithmic);
   // a click without a drag opens it for typing. Same arguments and return as ImGui::SliderScalar, ImGui::SliderFloat, ImGui::SliderInt.
   auto sliderScalar(const char* label, ImGuiDataType type, void* value, const void* min, const void* max, const char* format = nullptr,
                     ImGuiSliderFlags flags = 0) -> bool;
   auto sliderFloat(const char* label, float* value, float min, float max, const char* format = "%.3f", ImGuiSliderFlags flags = 0) -> bool;
   auto sliderInt(const char* label, int* value, int min, int max, const char* format = "%d", ImGuiSliderFlags flags = 0) -> bool;
   ```

   `apply()` sets `io.ConfigDragClickToInputText`. The bar: 2 px high, along the field's bottom inside its rounding, a faint track and the
   accent up to the value (the lighter accent while hovered or dragged).
2. Every `ImGui::SliderFloat`, `SliderInt`, `SliderScalar` in `src/ui` and `src/introspect` calls the wrapper.
3. `src/ui/lodwindow.cpp`: bias (`DragFloat`, 0.01 per pixel) and hysteresis (0.2 percentage points per pixel); `src/ui/streamingwindow.cpp`: flight speed
   (1 m/s per pixel); `src/ui/cvarwindow.cpp`: open-ended Int and Float values (`DragScalar`, in proportion to the value).
4. `src/uistyle/README.md`: the number fields. The style plan's follow-up for them points here.

## Visibility

- Records, RPC methods, console commands: none added or changed. Only how a number is edited in the UI changes; every value is reachable as
  it was.
- Windows: every window with a number field changes look and behaviour. No window is added.
- The flow: drawn in the UI's frame as before; `src/uistyle/README.md` describes the control.

## Verification

- Screenshots on Sponza with Render Debug's View tab, Culling and the Cvars window open: every ranged number shows its value in a field with
  a bar along its bottom at the value's place in the range (Split lambda 0.50 half full; Shadow distance on its logarithmic scale), and no
  grab over the value.
- `ngen-view assets/three_cubes.usda --frames=80 --screenshot=…` without `--show-ui` is byte-identical to before: only the UI changed.
- The log of a run has no warnings or errors; the build has no warnings; `format` applied.
- Dragging, and a click opening a field for typing: not reachable headless; checked by Henrik in the window.

## Deferred / follow-ups

- **Arrows on open-ended fields** (Godot's hover arrows). Trigger: dragging proves too coarse or too fine for a field.
- **A drag speed per cvar** (a step declared with the value). Trigger: a cvar whose proportional drag is awkward.
