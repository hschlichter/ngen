# App shell

`appshell` runs a windowed tool: the window, Dear ImGui with the tools' style, the frame loop, the RPC endpoint with its console and records,
the `--script` clock, screenshots, the panes and their layout kept between runs, and back and forward. A tool brings its data and its drawing.
`ngen-code`, `ngen-introspect` and `ngen-editor` run in it; ngen-view keeps its own loop on the renderer.

The shell draws through a backend. `WindowBackendSdl` draws with SDL's renderer, which needs no GPU device. A tool shows pixels it got from elsewhere as a
texture the backend makes (`Shell::createTexture`): the editor's 3D View pane shows a hosted view's frames that way. The widgets a tool draws with (a canvas,
a text view) are in [`src/uiwidgets`](../uiwidgets/README.md), and the look is in [`src/uistyle`](../uistyle/README.md).

## Rules

- **No tool code.** The shell knows panes by name and history through an interface. Nothing of `ngen-code` or `ngen-introspect` is here.
- **Everything is reachable.** What the shell shows has a record, `app.window`, and what it does has a method, `app.*`. Every tool answers
  the same names (below).
- **The main thread does all of it.** RPC calls run in the endpoint's drain at the start of a frame, so a method sees the same state as the
  window.
- **A scripted run is the same everywhere.** With `--script` or `--frames`, the run keeps no layout unless `--layout` names a file, and the
  clock counts frames from when the tool is ready.

## One frame

![One frame of the app shell, top to bottom: SDL's events; the endpoint's drain runs the RPC calls that arrived; Tool::update polls the tool's background work and says Starting, Ready or Failed; the script's commands due at this ready frame run; the backend and ImGui begin a frame; Tool::draw draws the main window and the panes through PaneSet::drawPane; PaneSet::endFrame notes which panes were drawn and docked; ImGui renders and the backend draws it; a requested screenshot is written; the frame is presented; and the ready frame counts up when the tool is ready and its clock runs. Before the first frame the shell starts SDL, ImGui, uistyle, the backend, the shared commands, the tool, the layout file and the endpoint; after the last it saves the layout and stops.](../../screenshots/appshell_frame.svg)

The diagram leaves out the wait at the top of the loop: while nothing holds the shell active it waits there, answering calls ("Idle", below).

**In the profiler** (`src/profile/README.md`) a frame is marked at the top of the loop, and its steps are zones on the Main track: `ShellIdle` (group Wait:
the idle wait, "Idle" below), `ShellCalls` (the drain), `ShellNewFrame`, `ImGuiRender`, `ShellRender` (the backend drawing ImGui's lists) and `ShellPresent`
(group Wait: it waits for the display's refresh while vsync holds it), with the tool's own zones inside `Tool::update` and `Tool::draw`. A tool's `zones`
record then says where a frame's time goes while it runs.

A run starts the window and ImGui, then `Tool::start`, where the tool registers its methods, records, console commands and panes. The
endpoint starts after that, so the first call finds everything registered. `Shell::run` returns 0, 1 when the window or the backend can't be made
(`WindowFailed`, logged), a screenshot failed or a scripted tool failed to start, or 3 for a bad script.

## A tool in the shell

```cpp
class MyTool final : public appshell::Tool {
public:
    auto start(appshell::Shell& shell) -> void override {
        shell.panes().declare({.name = "List", .dock = appshell::PaneDock::Left, .open = &listOpen, .extent = 300.0f, .startsOpen = true});
        shell.panes().declare({.name = "Detail", .dock = appshell::PaneDock::Centre, .fillsWindow = true});
        shell.registry().add(/* the tool's methods */);
    }
    auto update(appshell::Shell& shell) -> appshell::ToolState override {
        return appshell::ToolState::Ready;
    }
    auto draw(appshell::Shell& shell) -> void override {
        appshell::beginMainWindow("ngen-mytool");
        shell.panes().drawButtons();
        shell.panes().dockspace(ImGui::GetContentRegionAvail());
        ImGui::End();
        shell.panes().drawPane("List", [&] { /* ... */ });
        shell.panes().drawPane("Detail", [&] { /* ... */ });
    }

private:
    bool listOpen = true;
};

int main(int argc, char** argv) {
    appshell::ShellOptions options{.name = "mytool", .docking = true, .defaultLayoutFile = ".ngen-mytool/layout.ini"};
    // ... appshell::takeShellFlag for each argument, then the tool's own flags.
    appshell::Shell shell(options);
    MyTool tool;
    return shell.run(tool, std::make_unique<appshell::WindowBackendSdl>());
}
```

| Part | What the tool gives | What the shell does |
|---|---|---|
| `ShellOptions` | name, window size, docking, the default layout file | `--frames`, `--screenshot` (written at the run's last frame: the `--frames`th, or the one a quit ends the run after), `--script`, `--layout` (`takeShellFlag`) |
| `Tool::update` | `Starting` while its data loads, `Ready`, or `Failed` | holds the script's clock until `Ready`; a scripted run that fails exits with 1 |
| `Tool::clockRuns` | false while the clock must wait (ngen-code: while a diff is made) | holds the clock |
| `PaneDesc` | name, where it docks at the start, its open flag (none: always open), what opening does, its size, flags, tooltip | the dock layout, a closed pane docking where it was, the buttons, Reset, the ini section, `app.pane` |
| `History` | back, forward, what each would select, the position and count | the arrows, the mouse's back and forward buttons, Alt+Left and Alt+Right, `app.history.*` |
| `SelectionHistory<Id>` | the id of each selection | keeps the last 200; a new selection drops those ahead (`history.h`, header-only) |

What the shell gives a tool beside the panes:

- `Shell::createTexture`, `updateTexture`, `destroyTexture`: a texture of the backend's, filled from the CPU, that ImGui draws as an image. The
  pixels are BGRA, 8 bits a channel, sRGB-encoded, as the backend takes them (SDL's `ARGB8888`). A texture lives until `destroyTexture`; the
  backend frees those left when it stops.
- `Shell::frameEvents`: the SDL events of this frame, for a tool that forwards input (the 3D View pane).
- `Shell::rpcPort`: the endpoint's port, for a tool that tells a child process where it is.
- `Shell::publish(topic, params)`: a notification of the tool's own topic to the connections subscribed to it (`rpc.subscribe`), from the
  main thread: ngen-editor's `tests.changed`.

## Panes

A pane is one of the tool's docked windows. `PaneDock` says where it docks when a layout is built: `Left` or `Right` (beside the centre, by its
`extent` in pixels), `Centre`, or `Below` the first open pane named in `under`. Panes on the same side share a node as tabs, and so do Below
panes with the same `under` (ngen-editor's LOD, Streaming, Assets, Asset Browser, Console, Processes and Tests under its 3D View); the first open one
is in front, and `bringToFront` picks another. A pane closed and opened again docks where it was when it was closed docked. A pane with no open
flag has no close button (ngen-code's canvas).

**The layout is kept between runs** in Dear ImGui's ini file: the windows and dock nodes as ImGui writes them, and a section of the shell's own,
`[Ngen<Name>][Panes]`, with which panes are open and the tool's own switches it asks to keep there (`PaneSet::keepValue`: whether
ngen-editor's panes' details are open, say). A person's run keeps it in `ShellOptions::defaultLayoutFile`; a scripted run keeps none
unless `--layout` names one. When the ini file holds the dockspace's node, the panes open where they were and the shell logs `LayoutRestored`;
a pane the file has no window for (one newer than the file) docks where it starts, as a pane opened again does. Otherwise the shell builds
the layout from the descriptions. *Reset* (`app.layout.reset`) builds it again. The shell logs `LayoutSaved` at the end.

## Idle

A tool nobody touches doesn't draw at the display's rate. `ShellPacing` (`shellpacing.*`), at the top of the loop, keeps the shell *active*
while a reason holds: `input` (an event, or a mouse button held) and `typing` (a text field has the keyboard) hold it for `idleAfter`
seconds (1) after the last; `call` (a call to a method not marked `reads` ran) and `tool` (`Tool::wantsFrame`: the editor's view
sent a frame in the last 100 ms, its stage at work) hold only the next frame; the tool says how long its own reason lasts. With none, the shell is *idle*: it waits on SDL's queue and draws `idleFps`
frames a second (10), so live data (a console's lines, a process's graph) still moves. Input ends the wait at once. A call the endpoint
queues wakes it too (`RpcEndpoint::setOnQueued` pushes an event of the pacing's own, which the frame's events leave out); the wait answers
the calls queued (`RpcEndpoint::drainWoken`), and draws a frame only when one wasn't a read, so an agent reading records costs no frames.
Reads that keep coming are answered for at most 16 ms a wake (`RpcEndpoint::wokenBudgetNs`); those left wake the wait again, after it has
looked at input and its deadline, so the idle frames still come. A frame's own drain that leaves calls queued wakes the next wait for them
too. `Shell::wake` ends the wait with a frame, from any thread (the `tool` reason; its event is told from a call's by its code). A scripted
run (`--script`, `--frames`) isn't paced: its frames are its clock.

`app.pacing {idleFps?, idleAfter?}` (console `pacing [<idle fps> [<idle after seconds>]]`) sets both, checking both before it sets either: 0.1 to 240 frames a
second, 0 never idles; 0 to 600 seconds. `app.window`'s `pacing` has the state (`active`, `idle`, `unpaced`), the last frame's reasons, the rates, the time
since the last input, the frames active and idle, the frames each reason held, the waits' ends (`wakes`: input, call, tool, tick, and the wake events pushed)
and the calls answered while idle (`idleCalls`), the waits they woke (`idleCallWakes`) and how many of those drew a frame (`idleCallsRendered`). The wait is
the `ShellIdle` zone (group Wait).

## Records, methods and console commands

Every tool in the shell answers these, beside `rpc.describe`, `rpc.ping`, `rpc.version`, `introspect.list` and `introspect.get`.

| Method | Console | What it does |
|---|---|---|
| record `app.window` | | the tool, the window's size, frames drawn and the last frame's time (`frames_drawn`, `frame_ms`), the window as the OS has it (`focused`: it has the keyboard; `minimized`; `occluded`: hidden behind others), `displayRate` (the refresh rate of the display it is on, in hertz, 0 offscreen; `Shell::displayRate`, which the editor passes to its hosted view), its `pacing` ("Idle", above), whether the tool is ready, the script (file, ready frame, whether its clock runs), the panes (name, open, closable, docked, size), the layout file and whether it was restored, the history (position, count, what back and forward select) |
| `app.pane {name, open?}` | `pane <name> [open\|close]` | shows or hides a pane; without `open`, toggles it. The console's name may have spaces (`pane 3D View open`). An unknown name fails and lists the panes |
| `app.layout.reset` | `layout-reset` | builds the starting layout again |
| `app.pacing {idleFps?, idleAfter?}` | `pacing [<idle fps> [<idle after seconds>]]` | sets how the shell idles ("Idle", above); answers `app.window`'s `pacing` |
| `app.screenshot {path}` | `screenshot <path>` | writes the next frame as a PNG, and answers once it is written (or fails saying why it couldn't be) |
| `app.history.back`, `app.history.forward` | `go-back`, `go-forward` | goes back or forward; fails when the tool keeps no history or there is nothing to go to |
| `introspect.record {name, path?}` | `record <record> [path]` | appends `{record, requested_frame, frame, ts_ns, value}` to a file as one JSON line (`frame` the script's ready frame when the record was answered, `requested_frame` when it was asked for), or logs it |

| Log event (category `Engine`) | When |
|---|---|
| `WindowCreated`, `MainLoopStarted` | the window and the backend started; the endpoint started and the first frame begins |
| `LayoutRestored`, `LayoutSaved`, `LayoutSaveFailed` (an error) | the layout file was read at the start, or written at the end, or could not be |
| `ScreenshotWritten`, `ScreenshotFailed` (an error) | a screenshot was written, or could not be |
| `Record`, `RecordWritten` | `introspect.record` logged a record, or wrote it to a file |

## Files

| File | What it holds |
|---|---|
| `appshell.*` | `ShellOptions`, `takeShellFlag`, `Tool`, `ToolState`, `History`, `drawHistoryArrows`, `beginMainWindow`, `Shell` and its loop |
| `windowbackend.h`, `windowbackendsdl.*` | the backend interface; SDL's renderer, its ImGui backends, the textures a tool fills, and the PNG writer |
| `panes.*` | `PaneDesc`, `PaneDock`, `PaneSet`: the dock layout, the buttons, the ini section, the panes' record |
| `history.h` | `SelectionHistory<Id>`, header-only and without ImGui, so a tool's state without ImGui keeps it |
| `shellcommands.cpp` | `app.window`, `app.*`, `introspect.record` and their console words |
