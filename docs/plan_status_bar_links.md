# Plan: the status bar's sections open their windows

**Status. Landed.**

## Current state

ngen-view's status bar ([plan_status_bar.md](plan_status_bar.md), `src/ui/statusbar.cpp`) is one line of text along the bottom: the timings
(fps, frame and GPU time), the camera's drawn and the scene's triangles and the fly speed on the left; CPU and GPU memory and the asset
counts on the right. Each number is a summary of a window that shows it in full, but the bar does not lead there: the window is opened
from the Windows menu, a shortcut or `view.window`.

## Scope

In:

- Each section of the bar is a link: hovered, it is highlighted and its tooltip names the window; clicked, it opens the window, or brings it
  to the front when it is open.

  | Section | Window (`view.window` name) |
  |---|---|
  | fps, frame and GPU time | Performance (`performance`) |
  | triangles | Culling (`culling`) |
  | camera speed | Camera (`camera`) |
  | CPU and GPU memory | Memory (`memory`) |
  | asset counts | Assets (`assets`) |

Out:

- Closing a window from the bar: a click never closes, so a second click is harmless.
- The editor's status bar (`src/editor`, not built). It keeps compiling: it ignores what the bar returns.

## Decisions

- **Open and bring to front, not toggle.** The bar is a way to a window, as a link is; toggling would close a window that was open behind
  others. Mine; pushback welcome.
- **The bar returns the clicked window; `ViewUI` opens it.** `drawStatusBar` knows no window flags; `ViewUI` opens by name with
  `windowFlag()`, as `view.window` does, so the bar and the method open windows the same way.

## Steps

1. `src/ui/statusbar.h`, `.cpp`:

   ```cpp
   // A window a status bar section leads to: its name as view.window takes it, and its title.
   struct StatusBarLink {
       const char* window;
       const char* title;
   };

   // Returns the link of the section clicked this frame, or null.
   auto drawStatusBar(const StatusBarData& data) -> const StatusBarLink*;
   ```

   Each section is an `ImGui::Selectable` the size of its text, with a tooltip; separators between them stay text. The right-hand sections
   are measured first so they end at the bar's right edge, as now. The asset counts keep their red when an asset failed.
2. `src/ui/viewui.cpp`: when the bar returns a link, `*windowFlag(link->window) = true` and `ImGui::SetWindowFocus(link->title)`.

## Visibility

- Records, RPC methods, console commands: none added or changed. The windows were reachable before (`view.window`, the `windows` record);
  the bar only adds a way to them for a human.
- Windows: the status bar's sections become links. No window is added.

## Verification

- A screenshot with `--show-ui` shows the bar as before: the same text in the same places.
- `ngen-view assets/three_cubes.usda --frames=80 --screenshot=…` without `--show-ui` is byte-identical to before.
- The log of a run has no warnings or errors; the build has no warnings; `format` applied.
- Hovering and clicking: not reachable headless; checked by Henrik in the window.
