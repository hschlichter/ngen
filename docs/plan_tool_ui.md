# Tool UI: an app shell and widgets every windowed tool shares

**Status. Landed.** Decisions 1–7 and the open questions locked 2026-12-21 with Henrik, as recommended ("go as you lean"); landed 2026-12-21.
Recorded as [ADR 96](adr/0096_tools_in_an_app_shell_with_shared_widgets.md) and [ADR 97](adr/0097_app_names_every_tool_answers.md).

ngen will have more windowed tools than `ngen-code` and `ngen-introspect` (an editor first). Today each tool builds its window, its loop and its
panes itself, and what `ngen-code` grew (docked panes, a layout kept between runs, back and forward, a canvas, a text view with copy) is tied to
code. This plan separates the UI into layers: a shell that runs any tool's window, widgets that any ImGui window can use, and the tool's own
panes. `ngen-code` and `ngen-introspect` move onto them; ngen-view stays on its own loop.

Supersedes one part of [ADR 40](adr/0040_program_mains_in_src_apps.md) (and [plan_apps_folder.md](plan_apps_folder.md)): the shared shell was to
be `src/apps/tool/`, on the RHI's device and swapchain. It was never made.

## Current state

- **Shared already.** The look and its widgets: `src/uistyle` (style, fonts, panels, property grid, checkboxes, spin sliders). The RPC registry, the
  console and the records: `src/rpc` (`RpcRegistry`, `ConsoleCommands`, `RpcRecords`, `RpcEndpoint`, `registerRpcBuiltins`, `registerRpcRecords`).
  The script runner: `src/session/sessionscript.*`.
- **Copied between the two tools.** `src/apps/code.cpp` (`runWindow`) and `src/apps/introspect.cpp` (`runWindow`) each create the SDL window and
  SDL renderer, set up ImGui and its SDL backends, call `uistyle::apply()`, run the event and frame loop, take `--frames` and `--screenshot`, and
  have the same `writeScreenshot`. Only `ngen-code` has an RPC endpoint, `--script` and a layout file.
- **Generic, but inside `ngen-code`.**
  - The panes: `CodeWindow::beginPane`, `buildLayout`, `dockClosedPanes` and `drawPaneButtons` (`src/code/ui/codewindow.cpp`), with each pane's
    open flag a field of `CanvasState` (`outlineOpen`, `inspectorOpen`, `changesOpen`, `flowOpen`, `drawerOpen`) and `panesDrawn` for the record
    ([ADR 93](adr/0093_code_panes_dock_on_imgui_docking_branch.md)).
  - The layout between runs: `src/code/ui/layoutsettings.*`, an ImGui ini section `[NgenCode][Panes]` listing those flags by member pointer
    ([ADR 95](adr/0095_code_layout_kept_between_runs.md)).
  - Back and forward: `src/code/selectionhistory.*`, on `CanvasState::history` of `NodeId`.
  - The canvas mechanics: `CanvasView` (`src/code/ui/canvasview.h`), the camera requests in `CanvasState` (fit, frame, fly, pan) applied by
    `CodeCanvas::applyRequests`, the input (right-drag pan, wheel zoom, click, double click), the minimap, the hover and click on drawn lines
    and their exit labels (`src/code/ui/canvasedge.*`, `CanvasState::drawnEdges`), and the label placement that keeps labels off each other and
    off the breadcrumb (`covered`, `taken` in `CodeCanvas::draw`).
  - The text view: `CodeWindow::selectLines`, `copySelection`, `drawSelectionBar` (line selection by drag or Shift-click, Ctrl+C with the
    location `path:first-last`).
  - The commands for all of the above: `code.pane`, `code.layout.reset`, `code.screenshot`, `code.record`, `code.history.back` and
    `code.history.forward` (`src/code/codecommands.cpp`), and the panes, layout and history fields of the `code.canvas` record.
- **`CanvasState` holds everything:** the camera, the selection, the panes, the layout file, the history, the drawn edges, and the code-only
  state (flow columns, drawer, changes view). The `code` library has no ImGui, so the commands run without a window; that rule stays.
- **Names every process answers** exist: `rpc.describe`, `rpc.ping`, `rpc.version`, `introspect.list`, `introspect.get`, and ngen-view's
  `introspect.record`.
- **ngen-view's UI** (`src/ui`) draws through `ImGuiBackend` on the RHI (Vulkan) from its render thread, and has its own windows and menu bar.

## Scope

**In**

- A widgets library, `uiwidgets` (`src/uiwidgets/`): ImGui only, no SDL, no RPC. The canvas widget and the text view, each a plain state with
  no ImGui (for commands) and a drawing part (ImGui).
- An app shell library, `appshell` (`src/appshell/`): the window and its backend interface, the SDL renderer backend, ImGui's setup, the frame
  loop, offscreen runs, the common flags, the script clock, screenshots, the RPC endpoint and console, a pane set (docking, close, the buttons,
  the layout kept between runs, reset), back and forward, and the commands and record every tool answers under one prefix.
- `ngen-code` on both: `CodeWindow` keeps its panes' contents, `CodeCanvas` keeps the drawing of the code graph, `CanvasState` keeps only code's
  state.
- `ngen-introspect` on the shell: its copied window code goes; it gains the pane set, the layout file, an RPC endpoint and the shared commands.
- READMEs for both libraries, `AGENTS.md` folder structure, `GLOSSARY.md`, the code and introspect READMEs, and ADRs.

**Out**

- ngen-view on the shell or the widgets (see Deferred).
- A Vulkan backend for the shell (see Deferred).
- New features in either tool, apart from what the shell gives introspect (panes, layout, endpoint).
- Changes to `uistyle`'s look.

## Decisions

Locked 2026-12-21 with Henrik.

1. **The shell draws through a backend interface; SDL's renderer implements it now.** `appshell::WindowBackend` has four calls: start on a
   window, begin a frame, render and present, read the last frame's pixels. A Vulkan backend comes when the editor needs a 3D viewport; until
   then no tool needs a GPU device. Rejected: SDL's renderer hard-wired (the editor would rework the shell); Vulkan now (a device and swapchain
   per tool before any tool draws 3D, as [plan_apps_folder.md](plan_apps_folder.md) planned).
2. **Two libraries: `uiwidgets` and `appshell`.** The criterion is what ngen-view could use: the widgets need ImGui alone, so a view window can
   use the canvas or the text view without SDL window code or RPC wiring. `uistyle` stays the look only. Rejected: one tool-UI library (the view
   could not take the canvas alone); the widgets inside `uistyle` (its rule, only the look, would go).
3. **One shared prefix for what every tool answers.** The window's methods are `app.*`: `app.pane`, `app.layout.reset`, `app.screenshot`,
   `app.history.back`, `app.history.forward`, and the record `app.window`. A record taken at a frame keeps the name ngen-view already uses,
   `introspect.record`, beside `introspect.list` and `introspect.get`. `ngen-code`'s `code.pane`, `code.layout.reset`, `code.screenshot`,
   `code.record` and `code.history.*` are renamed, with no aliases; the console words (`pane`, `layout-reset`, `screenshot`, `record`, `go-back`,
   `go-forward`) stay. Rejected: the shell registering them under each tool's prefix (each tool's names would differ).
4. **`ngen-code` and `ngen-introspect` move; ngen-view does not.** Two users show what is generic; one alone would not. Rejected: `ngen-code`
   alone; ngen-view too (it would need the Vulkan backend now and touches the view's frame loop).

Locked with the open questions, as proposed:

5. **A widget's state is a plain struct in a header without ImGui**, and its drawing is a class beside it. `CanvasCamera` is written by
   commands in the `code` library and read by `uiwidgets::Canvas` when it draws, as `CanvasState` is today. The `code` library includes the
   state headers and links `uiwidgets`, but its own files still include no ImGui.
6. **The canvas widget owns no content.** It owns the camera, the input, the minimap frame, the flights, the line hover and click, and label
   placement. The tool draws its content into the canvas's draw list through `CanvasView`, adds the lines it wants hoverable as
   `uiwidgets::CanvasLine` (shape, ends, colour, label, the tool's own index), and gives the action text. A click comes back as the line's
   index; the tool opens it. `DrawnEdge` stays in `ngen-code` as the payload behind each index.
7. **Panes are declared, not hand-wired.** A tool lists its panes once (`appshell::PaneDesc`: name, where it docks at the start, closable,
   the window flags). The shell owns each pane's open flag, the dock building, the redocking of a closed pane, the buttons, the ini section
   and `app.pane`. The tool asks `shell.pane("Flow").open` and draws a pane's contents between `beginPane` and `endPane`.

## Steps

Each phase builds and passes its verification on its own.

### Phase 1: the shell runs both tools' windows

1. `src/appshell/windowbackend.h`:

   ```cpp
   namespace appshell {

   // Draws ImGui into a window. The shell owns the window and the ImGui context; the backend owns the GPU side.
   class WindowBackend {
   public:
       virtual ~WindowBackend() = default;
       virtual auto start(SDL_Window* window) -> std::expected<void, std::string> = 0;
       virtual auto beginFrame() -> void = 0;
       // Renders ImGui's draw data and presents it; `screenshotPath`, when not empty, is written from this frame first.
       virtual auto renderAndPresent(const std::string& screenshotPath) -> std::expected<void, std::string> = 0;
       virtual auto stop() -> void = 0;
   };

   } // namespace appshell
   ```

   `src/appshell/windowbackendsdl.{h,cpp}`: `WindowBackendSdl`, SDL's renderer, from the two `runWindow`s and `writeScreenshot`.
2. `src/appshell/appshell.{h,cpp}`:

   ```cpp
   namespace appshell {

   struct ShellOptions {
       std::string name;
       int width = 1600;
       int height = 960;
       uint32_t frames = 0;
       std::string screenshot;
       std::string script;
       std::string layoutFile;
   };

   // Takes --frames, --screenshot, --script and --layout from a tool's arguments; returns false for an argument that is not one of them.
   auto takeShellFlag(std::string_view arg, ShellOptions& options) -> std::expected<bool, std::string>;

   class Tool {
   public:
       virtual ~Tool() = default;
       // Once a frame before drawing, on the main thread: poll background work. True once the tool's data is ready; the script's clock and
       // --frames count from then.
       virtual auto update() -> bool = 0;
       // False while the script's clock must wait (ngen-code: while a diff is made).
       virtual auto clockRuns() const -> bool;
       virtual auto draw(Shell& shell) -> void = 0;
   };

   class Shell {
   public:
       explicit Shell(ShellOptions options);
       auto registry() -> RpcRegistry&;
       auto console() -> ConsoleCommands&;
       auto records() -> RpcRecords&;
       // SDL, the backend, ImGui, uistyle, the endpoint (kind = options.name), the script; then the loop until a quit. Returns the exit status.
       auto run(Tool& tool, std::unique_ptr<WindowBackend> backend) -> int;
   };

   } // namespace appshell
   ```

3. `build.cpp`: the `appshell` library (links `uistyle`, `imgui`, `rpc`, `session`, `log`, SDL3). `ngen-code` and `ngen-introspect` link it.
4. `src/apps/code.cpp` and `src/apps/introspect.cpp`: `runWindow` becomes a `Tool` and a `Shell::run`. Each `main` keeps its own flags and its
   command line. `ngen-introspect` gains `--script` and an endpoint of kind `introspect` by this, with `registerRpcBuiltins` and the records.

### Phase 2: panes, layout, history and the shared commands

1. `src/appshell/panes.{h,cpp}`: `PaneDesc {name, dock, closable, flags, startsOpen}` with `dock` one of `Left`, `LeftTab`, `Centre`, `Bottom`,
   `Right`; `PaneSet` with `declare`, `beginPane(name)`, `endPane()`, `open(name)`, `setOpen(name, bool)`, `resetLayout()`, `drawButtons()`;
   the dock building, the redocking of a closed pane and `panesDrawn`, from `CodeWindow`.
2. `src/appshell/layoutsettings.{h,cpp}`: from `src/code/ui/layoutsettings.*`, over `PaneSet` instead of `CanvasState`'s fields. The ini
   section is `[<Tool name>][Panes]`.
3. `src/appshell/history.h`: `SelectionHistory<Id>` with `note`, `back`, `forward`, `backId`, `forwardId`, from `src/code/selectionhistory.*`.
   The tool says what a move does (ngen-code: select and fly).
4. `src/appshell/shellcommands.cpp`: `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`, `app.history.forward`,
   `introspect.record`, the record `app.window` (Visibility), and the console words.
5. `ngen-code`: `CodeWindow` declares Outline, Changes, Canvas, Flow, Code and Inspector; `CanvasState` loses the open flags, `panesDrawn`,
   `layoutFile`, `layoutRestored`, `layoutResetRequested`, `history` and `historyAt`, `screenshotPath`; `codecommands.cpp` loses the methods
   the shell now has.
6. `ngen-introspect`: `IntrospectWindow` declares its panes (open question 2) and draws through the shell's pane set.

### Phase 3: the widgets

1. `src/uiwidgets/canvascamera.h` (no ImGui): `CanvasCamera` with the centre, zoom, the requests (`fitRect`, `frameRect`, `flyTo`, `panBy`)
   and `flyFrameCount`; `canvasview.h` from `src/code/ui/`.
2. `src/uiwidgets/canvas.{h,cpp}`: `Canvas::begin(camera, size, MinimapDesc)` applies the requests and takes the input (pan, wheel, click,
   double click), returns the frame's `CanvasView`, draw list and the click; `Canvas::addLine(CanvasLine)`; `Canvas::end()` does the hover, the
   highlight, the exit labels and the action box, and draws the minimap. `src/uiwidgets/labelplacer.{h,cpp}`: the covered rectangles, placing a
   label at the first free candidate. `canvasedge.*` moves here as `canvasline.*`.
3. `src/uiwidgets/textview.{h,cpp}` with `TextSelection` (no ImGui) in `textselection.h`: rows given by the tool (text, line number, kind),
   the selection by drag and Shift-click, Escape, Ctrl+C and the context menu, the copy with `path:first-last`, the selection bar.
4. `ngen-code`: `CodeCanvas` draws boxes, chips, symbols, Follow and threads into `uiwidgets::Canvas`; `CanvasState` holds a `CanvasCamera` and
   a `TextSelection` for the drawer. `CodeWindow::drawDrawer` and `drawDiff` give their rows to `TextView`.

### Phase 4: documentation and records of the decisions

1. `src/appshell/README.md` and `src/uiwidgets/README.md`: what each holds, its rules (no tool code; widgets without SDL or RPC), the flow of
   one frame, how a tool is built on them. `src/code/README.md` and `src/introspect/README.md`: what moved, the renamed methods.
2. `AGENTS.md` folder structure: `src/appshell/` and `src/uiwidgets/`; the `src/apps/tool/` sentence goes.
3. `GLOSSARY.md`: *app shell*, *pane* (now any tool's), *canvas line*; *drawn edge* and *exit label* point at the widget's terms.
4. ADRs: the shell and its backend interface, superseding ADR 40's shell part; the shared `app.*` names; ADR 93 and 95 gain their new code
   places in Verification.

## Visibility

- **Records.** `app.window`, in every tool on the shell: the window's size, the frame and its time, the panes (name, open, docked, size, closable),
  the layout file and whether this run restored it, the history (position, length, what back and forward select), the script's clock and
  whether it runs. `code.canvas` loses those fields and keeps the camera, the detail, the drawn edges and the code pane. `ngen-introspect` gets
  records for the first time: `app.window`, and `introspect.window` (the selected process and record, the Log tab's filters and row counts).
- **RPC methods and console commands.** New: `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`, `app.history.forward`,
  `introspect.record` in both tools. Renamed in `ngen-code` with no aliases: `code.pane`, `code.layout.reset`, `code.screenshot`, `code.record`,
  `code.history.back`, `code.history.forward`. The console words do not change. `ngen-introspect` gets `--script` and a console.
- **Windows.** No new window. `ngen-introspect`'s window gains closable, dockable panes and the pane buttons; `ngen-code`'s looks the same.
- **Where in the flow.** The shell's README shows one frame: events, the endpoint's drain, `Tool::update`, the script's commands, ImGui's frame,
  `Tool::draw`, render and present, the screenshot.

## Verification

- **ngen-code's pictures do not change.** The headless scripts used for the README's screenshots (`code_targets.png`, `code_symbols.png`,
  `code_flow.png`, `code_threads.png`, `code_changes.png`) and the edge scripts (`edge-hover`, `edge-open`) give byte-identical PNGs before and
  after each phase, with `screenshot` and `record` in place of the renamed methods only.
- **ngen-code's records do not change** apart from the moved fields: `code.canvas`, `code.selection`, `code.flow` and `code.threads` lines
  are equal before and after, once the fields that moved to `app.window` are taken out; `app.window` has those fields with the same values.
- **ngen-introspect runs from a scratch folder** (its working directory, so no processes are discovered): `--frames=30 --screenshot` writes
  a PNG; after phase 1 it is byte-identical to before; after phase 2 it shows the panes (open question 2).
- **ngen-introspect answers its own methods:** a second `ngen-introspect list` sees kind `introspect`, `get app.window` lists its panes, and
  `call app.pane {name, open}` closes and opens one.
- **The layout is kept:** a run with `--layout=<file>` that closes the Inspector writes `[NgenCode][Panes]` with `Inspector=0`; the next run
  starts without it and logs `LayoutRestored` (the shell's event, category `Engine`, in place of `CodeLayoutRestored`).
- **The libraries keep their layers:** `rg -l 'SDL|rpc' src/uiwidgets` finds nothing; `rg -l 'imgui' src/code/*.{h,cpp}` finds nothing;
  `rg -l 'NodeId|CodeModel|Introspect' src/appshell src/uiwidgets` finds nothing.
- **A clean log:** the headless runs log no warnings and no errors.

## Open questions, locked

Locked 2026-12-21 as I leaned.

1. **ngen-introspect lists itself.** With an endpoint it is a process like any other, so an agent can drive its window; its row is marked as
   this window.
2. **ngen-introspect's tabs become three panes**: Processes, Record and Log, with Log docked as a tab beside the first two. Its screenshot
   differs from today's from phase 2.
3. **The libraries are `appshell` and `uiwidgets`**, after `uistyle`'s pattern. Rejected: `toolshell` and `uikit`.

## Results

Landed in four phases on 2026-12-21, each checked headless against `9984f90` before the next.

- **Pictures.** `ngen-code`'s scripted screenshots (Targets, Symbols, a flow, a hovered and an opened edge, the code pane with a selection,
  closed panes, back, *Reset*) and, in a copy of the tree made a git repository with one change, Diff mode whole and in hunks with a
  selection, are pixel-identical above the status line, which shows times. `ngen-introspect`'s differ from before by its own row after
  phase 1 and by the panes after phase 2.
- **Records.** `code.canvas`, `code.selection` and the rest are equal once the fields that moved are taken out; `app.window` has them with the
  same values (the history's back and forward by full name).
- **Layout and methods.** A run with `--layout` that closed the Inspector wrote `Inspector=0`, and the next run restored it (`restored: true`,
  `LayoutRestored`). `ngen-introspect` listed itself, `app.pane` closed its Log pane, an unknown pane failed listing the three, and its layout
  was kept and restored.
- **Layers.** `rg` finds no SDL or RPC in `src/uiwidgets`, no ImGui in `src/code/*.{h,cpp}`, and no tool type in `src/appshell` or
  `src/uiwidgets`, outside comments.
- **Clean logs**, apart from the parse errors of the test change in the diff check, made on purpose.

Where the code differs from the steps: the backend has six calls; a pane's open flag stays the tool's, behind a pointer, with a `setOpen`
for what opening does; panes dock `Left`, `Right`, `Centre` or `Below` and are drawn with `drawPane(name, contents)`; the ini section is part
of `panes.*`; `Tool::update` returns a `ToolState`; back and forward is the `History` interface; `introspect.record` writes ngen-view's line,
`{record, requested_frame, frame, ts_ns, value}`. ADR 96 lists each with its reason.

Also fixed on the way: the code pane's *Changes only* tooltip showed on the selection bar's last item instead of the checkbox.

## Deferred / follow-ups

- ~~**The Vulkan backend**~~ (`WindowBackendVulkan`, over the RHI and ngen-view's `ImGuiBackendVulkan`): not needed. The editor's 3D View
  shows the hosted view's frames as an SDL texture ([plan_editor_view_pixels.md](plan_editor_view_pixels.md)); a Vulkan backend was built for
  it and removed.
- **ngen-view's windows on the widgets:** when a view window needs a canvas or a text view; the frame graph's node view
  (`src/ui/framegraphnodeview.cpp`) is the first candidate.
- ~~**`ngen-introspect`'s README pictures**~~ (`introspect_hero.png`, `log_hero.png`): done. `screenshots/heroes/make.sh` takes them over
  RPC (`app.screenshot`) once the window shows the processes, because its frames outrun them.
- **ngen-view on the shell:** with the editor split ([plan_editor_split.md](plan_editor_split.md)), when the view's frame loop is reworked.
