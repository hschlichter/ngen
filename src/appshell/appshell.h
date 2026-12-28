#pragma once

#include "consolecommands.h"
#include "panes.h"
#include "rpcendpoint.h"
#include "rpcrecords.h"
#include "rpcregistry.h"
#include "sessionscript.h"
#include "shellpacing.h"
#include "windowbackend.h"

#include <SDL3/SDL_events.h>

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The shell every windowed tool runs in (src/appshell/README.md): the window, Dear ImGui with the tools' style, the frame loop, the RPC
// endpoint with its registry, console commands and records, the --script clock, screenshots, and the layout file. A tool brings its data and
// its drawing (Tool); its main parses its own arguments and calls Shell::run.
namespace appshell {

struct ShellOptions {
    // The tool's name, as in ngen-<name>: the window's title, the endpoint's kind and the log events' name.
    std::string name;
    int width = 1600;
    int height = 960;
    // Dear ImGui's docking, for a tool whose panes dock.
    bool docking = false;
    // Stop after this many frames counted from when the tool is ready; 0 runs until the window closes.
    uint32_t frames = 0;
    // Written from the last frame of a run with frames.
    std::string screenshot;
    // Console commands at frames counted from when the tool is ready (SessionScript's lines).
    std::string script;
    // The file Dear ImGui keeps the window's layout in (--layout). Empty: defaultLayoutFile for a person's run, none for a run with a script
    // or frames, so a scripted run starts from the same layout every time.
    std::string layoutFile;
    // The layout file of a person's run, in the working directory: .ngen-<name>/layout.ini, say. Empty keeps no layout.
    std::string defaultLayoutFile;
};

// Takes one of the shell's flags (--frames=N, --screenshot=PATH, --script=PATH, --layout=PATH) into `options`. False for an argument that is
// not one of them; an error for one with a bad value.
auto takeShellFlag(std::string_view arg, ShellOptions& options) -> std::expected<bool, std::string>;

// What the tool is doing, each frame.
enum class ToolState : uint8_t {
    // Its data is not ready (an index runs): the script's clock and the frames wait.
    Starting,
    Ready,
    // It cannot start (the first index failed). A person's window stays; a scripted run stops with status 1.
    Failed,
};

class Shell;

// Back and forward through a tool's selections, for the shell's app.history.* methods, the arrows (drawHistoryArrows) and app.window. The
// tool keeps the selections (SelectionHistory) and says what going to one does (ngen-code: select it and fly there).
class History {
public:
    virtual ~History() = default;
    // Goes to the selection before (or after) the one shown; false when there is none.
    virtual auto back() -> bool = 0;
    virtual auto forward() -> bool = 0;
    // What back (or forward) would select, as the tool names it; empty when there is nothing.
    virtual auto backName() const -> std::string = 0;
    virtual auto forwardName() const -> std::string = 0;
    // The one shown, from 0, and how many are kept.
    virtual auto at() const -> size_t = 0;
    virtual auto size() const -> size_t = 0;
};

// The toolbar's back and forward arrows, with the mouse's back and forward buttons and Alt+Left and Alt+Right.
auto drawHistoryArrows(History& history) -> void;

// Begins the tool's main window, filling the viewport: its toolbar, the panes' dockspace and its status line go in it. End it with
// ImGui::End.
auto beginMainWindow(const char* name) -> void;

// A tool in the shell. All calls on the main thread.
class Tool {
public:
    virtual ~Tool() = default;
    // Once, after the window and ImGui exist and before the endpoint starts and the first frame: register methods, records and console
    // commands, and ImGui settings handlers that read the layout file.
    virtual auto start(Shell& shell) -> void = 0;
    // Once a frame, after the endpoint's calls ran and before the script's commands: poll background work.
    virtual auto update(Shell& shell) -> ToolState = 0;
    // False while the script's clock must wait although the tool is ready (ngen-code: while changes against a base are made).
    virtual auto clockRuns() const -> bool;
    // Between ImGui::NewFrame and ImGui::Render.
    virtual auto draw(Shell& shell) -> void = 0;
    // After update: true when the next frame should come at the display's rate though nothing else holds the shell active (a new frame
    // from a process the tool shows, work in progress). Holds that one frame; the shell idles otherwise (src/appshell/README.md, "Idle").
    virtual auto wantsFrame() const -> bool;
};

class Shell {
public:
    explicit Shell(ShellOptions options);
    Shell(const Shell&) = delete;
    auto operator=(const Shell&) -> Shell& = delete;
    ~Shell();

    auto options() const -> const ShellOptions& {
        return opts;
    }
    // The layout file this run keeps, from the options; empty when it keeps none.
    auto layoutFile() const -> const std::string& {
        return layout;
    }
    auto registry() -> RpcRegistry& {
        return rpcRegistry;
    }
    auto console() -> ConsoleCommands& {
        return consoleCommands;
    }
    auto records() -> RpcRecords& {
        return rpcRecords;
    }
    auto panes() -> PaneSet& {
        return paneSet;
    }
    // The tool's history, for back and forward; none by default.
    auto setHistory(History* tool) -> void {
        selections = tool;
    }
    auto history() -> History* {
        return selections;
    }
    // Runs a console command at once, as a script's line does.
    auto runCommand(const std::string& name, const std::string& args) -> void;
    // Writes the frame being drawn as a PNG once it is rendered; `responder`, when valid, is answered then: {path}, or the error.
    auto requestScreenshot(std::string path, RpcResponder responder = {}) -> void;
    // Ends the run after this frame, as closing the window does (a tool's Quit).
    auto requestQuit() -> void {
        quitRequested = true;
    }
    // This frame's SDL events, as ImGui got them, for a pane that passes them on (the editor's 3D View to the view it hosts).
    auto frameEvents() const -> std::span<const SDL_Event> {
        return events;
    }
    // The port the shell's RPC endpoint listens on; 0 before it started.
    auto rpcPort() const -> uint16_t {
        return endpoint.port();
    }
    // Sends a topic's notification to the connections subscribed to it (rpc.subscribe): a tool's own topics (the editor's tests.changed).
    auto publish(const std::string& topic, const rpc::Json& params) -> size_t {
        return endpoint.publish(topic, params);
    }
    // Textures a tool fills from the CPU (WindowBackend::createTexture), while the window runs; the backend frees those left when it stops.
    auto createTexture(uint32_t width, uint32_t height) -> ImTextureID;
    auto updateTexture(ImTextureID texture, const void* pixels, uint32_t pitch) -> bool;
    auto destroyTexture(ImTextureID texture) -> void;
    // Main thread: the refresh rate of the display the window is on, in hertz; 0 offscreen, or when SDL doesn't know it.
    auto displayRate() const -> float;
    // Whether the shell idles: nothing held it active, so it draws its idle frames a second.
    auto idle() const -> bool {
        return pacing.idle();
    }
    // Any thread: ends the shell's idle wait, so a frame comes now rather than at the next idle frame.
    auto wake() -> void {
        pacing.wake();
    }
    // Frames counted since the tool was ready, as the script's clock counts them.
    auto readyFrames() const -> uint64_t {
        return readyFrame;
    }

    // Opens the window, starts ImGui with the tools' style and the backend, starts the tool and the endpoint, and runs frames until the
    // window closes, the script says quit or the frames are done. Returns the exit status: 0, 1 when a screenshot failed or the tool could
    // not start in a scripted run, 3 for a bad script.
    auto run(Tool& tool, std::unique_ptr<WindowBackend> backend) -> int;

private:
    auto scripted() const -> bool;
    auto registerShellCommands() -> void;
    auto windowJson() const -> rpc::Json;

    ShellOptions opts;
    std::string layout;
    RpcRegistry rpcRegistry;
    ConsoleCommands consoleCommands;
    RpcRecords rpcRecords;
    RpcEndpoint endpoint;
    ShellPacing pacing;
    SessionScript script;
    struct PendingScreenshot {
        std::string path;
        RpcResponder responder;
    };
    std::vector<PendingScreenshot> screenshots;
    uint64_t readyFrame = 0;
    PaneSet paneSet;
    History* selections = nullptr;
    bool quitRequested = false;
    std::vector<SDL_Event> events;
    WindowBackend* activeBackend = nullptr;
    SDL_Window* activeWindow = nullptr; // while run() has it
    // For app.window: the window's size in pixels, the frames drawn and the last frame's time, whether the tool is ready, the clock runs.
    int windowWidth = 0;
    int windowHeight = 0;
    // The window as the OS has it, read each frame: it has the keyboard; it is minimized; it is hidden behind other windows.
    bool windowFocused = false;
    bool windowMinimized = false;
    bool windowOccluded = false;
    uint64_t framesDrawn = 0;
    double frameMs = 0.0;
    bool toolReady = false;
    bool clockRunning = false;
};

} // namespace appshell
