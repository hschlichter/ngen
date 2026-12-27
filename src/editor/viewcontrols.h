#pragma once

#include "editorviews.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// What the editor sets and reads of the 3D View pane's hosted view, over its methods (src/editor/README.md, "The 3D View"): the gizmo tool
// the toolbar picks (view.gizmo.tool), the view's debugging windows the 3D View's Windows button opens (view.ui.windows, view.ui.window), the line the
// status bar shows (view.status), and the camera and the scene's cameras the Camera pane drives (view.camera.*, the camera cvars). The editor keeps
// the tool: a new view is given it once it attaches. The view's overlays and view modes are cvars: all of them are read twice a second (the
// 3D View pane's Overlays and View Mode buttons, the Camera pane's switches) and set with cvar.set.
//
// Calls go out on the main thread and their answers come back on the endpoint's I/O thread, kept under a lock; a kind of call is not sent
// again while one is unanswered.
class ViewControls {
public:
    struct Window {
        std::string name;
        std::string title;
        std::string menu;
        bool open = false;
    };
    struct State {
        int pid = 0; // the hosted view's, 0 while none is attached
        std::string tool = "select";
        nlohmann::json status; // view.status: frameMs, fps, scene, text
        std::vector<Window> windows;
        nlohmann::json camera;                              // view.camera.get: x, y, z, yaw, pitch, transform
        nlohmann::json cvars = nlohmann::json::object();    // every cvar's value, by name (cvar.get)
        nlohmann::json cvarInfo = nlohmann::json::object(); // every cvar as cvar.get answers it (default, description, choices), by name
        std::vector<nlohmann::json> sceneCameras;           // view.camera.list: path, x, y, z, yaw, pitch, transform
        std::string lastError;                              // the last call that failed, and why
        uint64_t callsSent = 0;
        uint64_t callsFailed = 0;
    };

    // Once a frame, on the main thread: what the view shows, asked for again when it is due (the camera's only while `cameraShown`); a view
    // newly attached is given the tool.
    auto update(EditorViews& views, int pid, bool cameraShown) -> void;
    auto snapshot() const -> State;

    // The tool, set in the view at once when one is attached: select, translate, rotate or scale.
    auto setTool(const std::string& tool) -> std::optional<std::string>;
    auto tool() const -> std::string;
    auto openWindow(const std::string& name, bool open) -> void;
    // Calls a method of the view and asks for the camera again after: view.camera.set, frame, use.
    auto call(const std::string& method, const nlohmann::json& params) -> void;
    // What a request's `done` is given: the result, or the error's message (empty on success).
    using Done = std::function<void(const nlohmann::json& result, const std::string& error)>;
    // Calls a method of the view and runs `done` on the main thread, in the next update(), with its answer; false, and `done` not run, when
    // no view is attached. `wake` (setWake) is called when the answer arrives, so an idle editor takes it at once.
    auto request(const std::string& method, const nlohmann::json& params, Done done) -> bool;
    auto setWake(std::function<void()> wake) -> void;
    // The scene's cameras are asked for again at the next update (after an edit that adds or removes one).
    auto refreshCameras() -> void;
    // Sets cvars of the view ({name: value}), held here at once so a toggle shows its new state before the next read. Never dropped as a
    // repeat of an unanswered call.
    auto setCvars(const nlohmann::json& values) -> void;
    auto record() const -> nlohmann::json;

private:
    // Sends a call of a kind unless one of that kind is unanswered; `take` runs with the result, under the lock. False when nothing was sent.
    auto ask(const std::string& kind, const std::string& method, const nlohmann::json& params, std::function<void(const nlohmann::json&)> take) -> bool;

    EditorViews* views = nullptr;
    mutable std::mutex mutex;
    State state;
    std::vector<std::string> pending; // the kinds of call unanswered
    int toolSentTo = 0;               // the view the tool was last sent to
    std::chrono::steady_clock::time_point lastStatus;
    std::chrono::steady_clock::time_point lastWindows;
    std::chrono::steady_clock::time_point lastCamera;
    std::chrono::steady_clock::time_point lastCameras;
    // The answers of request(), with their `done`, waiting for the main thread.
    std::vector<std::function<void()>> answered;
    std::function<void()> wakeMain;
    std::chrono::steady_clock::time_point lastCvars;
    uint64_t cvarSets = 0; // counts the sets, each its own kind of call
};
