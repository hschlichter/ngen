#pragma once

#include "rpcprotocol.h"
#include "sharedframes.h"
#include "viewprocess.h"

#include <SDL3/SDL_video.h>
#include <imgui.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>

class EditorViews;

namespace appshell {
class Shell;
}

// The editor's 3D View pane (src/editor/README.md): an ngen-view in a process of its own (ViewProcess), whose frames arrive in memory the two
// share (src/sharedframes); the newest is uploaded into a texture and shown. The editor never waits for the view: one that hangs leaves its
// last frame as it was, one that ended (crashed, or stopped) its last frame dimmed and a Reconnect button (Disconnect while one runs), and a
// new view starts at the camera of that frame. Keys and the mouse over the image
// go to the view (view.host.input), which takes them as its window's. The upload is the profiler's ViewUpload zone; the time between frames
// shown and from input to the frame that took it are plots.
class ViewPane {
public:
    ViewPane() = default;
    ViewPane(const ViewPane&) = delete;
    ViewPane& operator=(const ViewPane&) = delete;

    // Registers the viewpane.* methods, console commands and record. The first view starts at the first update.
    auto start(appshell::Shell& shell, EditorViews& views, ViewProcess::Options options) -> void;
    // Once a frame before drawing: the view's process, the newest frame into the texture, the size asked for. `scene` is the scene the editor
    // has open (the edits layer over the scene), and `opened` counts the editor's opens: the view opens the scene at each new one.
    // The view's frames shown since the pane started: a new one since the last look means the view drew.
    auto shownFrames() const -> uint64_t {
        return framesShown;
    }
    auto update(appshell::Shell& shell, const std::string& scene, uint64_t opened) -> void;
    // The pane's contents: the frame, the view's state, Reconnect; forwards the input over the image. The texture lives as long as the
    // shell's renderer, and the view ends by itself when the editor has (HostedView watches its parent), so nothing is stopped at the end.
    // `toolbar` draws the buttons at the start of the pane's line, which act on the view (the editor's: its windows, overlays, view mode);
    // `status` the view's numbers after its name while it runs, ending before `end` (an x in the window's coordinates, where Reconnect
    // starts).
    auto draw(appshell::Shell& shell, const std::function<void()>& toolbar, const std::function<void(float end)>& status) -> void;

    // viewpane.reconnect: stops the view there is and starts a new one.
    auto reconnect() -> void;
    // viewpane.disconnect: stops the view there is and starts none until Reconnect.
    auto disconnect() -> void;
    // viewpane.resize: the frames' size in pixels, for a script; 0 by 0 follows the pane again.
    auto setFixedSize(uint32_t width, uint32_t height) -> void;
    auto fixedSize() const -> std::pair<uint32_t, uint32_t> {
        return {fixedWidth, fixedHeight};
    }
    // The size of the frame shown, 0 by 0 before the first.
    auto shownSize() const -> std::pair<uint32_t, uint32_t> {
        return shown ? std::pair<uint32_t, uint32_t>(shown->width, shown->height) : std::pair<uint32_t, uint32_t>(0, 0);
    }
    // Opens the editor's scene in the hosted view at a camera the scene authors (ViewProcess::open): a test's run. `opened` as update's.
    auto openScene(const std::string& scene, uint64_t opened, const std::string& camera, ViewProcess::Answer answered) -> void;
    // Stops the view there is and starts one with no scene: after a test whose scene the view hung on.
    auto restartWithoutScene() -> void;
    auto record() const -> rpc::Json;
    // The hosted view's pid while it runs and is attached; 0 otherwise.
    auto viewPid() const -> int;
    // The hosted view's process, whatever its state; null before the pane starts one.
    auto viewProcess() const -> const ViewProcess* {
        return process ? &*process : nullptr;
    }

private:
    auto takeFrame(appshell::Shell& shell) -> void;
    auto forwardInput(appshell::Shell& shell, ImVec2 imageMin, ImVec2 imageSize, bool hovered, bool focused) -> void;
    auto send(rpc::Json events) -> void;
    [[nodiscard]] auto running() const -> bool;

    EditorViews* views = nullptr;
    appshell::Shell* shell = nullptr;
    std::optional<ViewProcess> process;

    // The frame shown, in the texture: what it says, and the frames' generation it came from.
    ImTextureID texture = ImTextureID_Invalid;
    uint32_t textureWidth = 0;
    uint32_t textureHeight = 0;
    std::optional<sharedframes::FrameInfo> shown;
    uint64_t readerGeneration = 0;

    // The pane's image size, in pixels, this frame and the one before (a resize waits for the pane to hold still for a frame).
    uint32_t paneWidth = 0;
    uint32_t paneHeight = 0;
    uint32_t paneWidthBefore = 0;
    uint32_t paneHeightBefore = 0;
    uint32_t fixedWidth = 0;
    uint32_t fixedHeight = 0;

    // What a new view is given: the camera of the newest frame.
    std::optional<std::string> camera;

    // Input: the mouse buttons pressed over the image (the view keeps them while they're held), the keys sent down, whether the mouse was
    // over the image last frame (the view's ImGui is told when it leaves), the window whose text input the pane started for the view's
    // ImGui, and when each input message went.
    uint32_t buttonsHeld = 0;
    std::set<uint32_t> keysDown;
    bool hoveredBefore = false;
    // What the view was last told of the pane's focus and the mouse over its image (focus, blur, enter, leave), as a window's view hears
    // it from its window; a new view starts told neither.
    bool focusTold = false;
    bool hoverTold = false;
    SDL_Window* textInputWindow = nullptr;
    uint64_t inputSeq = 0;
    uint64_t inputEventsSent = 0;
    std::deque<std::pair<uint64_t, std::chrono::steady_clock::time_point>> inputSent;
    uint64_t lastInputMeasured = 0;

    // How the pane keeps up: frames shown and the view's frames it never showed.
    uint64_t framesShown = 0;
    uint64_t framesRefused = 0; // frames the shared frames' reader refused: their size didn't fit the slot
    float displayRate = 0.0f;   // the refresh rate of the display the pane is on, told the view through the shared frames
    uint64_t framesSkipped = 0;
    std::chrono::steady_clock::time_point lastShown;
};
