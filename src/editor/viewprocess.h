#pragma once

#include "childprocess.h"
#include "rpcprotocol.h"
#include "sharedframes.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class EditorViews;

// The view the 3D View pane hosts, as a process (src/editor/README.md): it starts ngen-view with the frames they share (--host), reads the
// view's end from its pidfd, finds the view's endpoint by its pid in the discovery files and has EditorViews connect to it and subscribe.
// A scene the editor opens is opened in the running view (view.scene.open, sent from open() alone), which keeps its process. Nothing here
// waits for the view.
class ViewProcess {
public:
    enum class State : uint8_t {
        Stopped,
        Starting, // started, not subscribed to yet
        Running,  // the editor is connected and subscribed: its methods can be called
    };
    struct Options {
        std::string viewBinary;            // ngen-view, beside the editor
        std::string viewLog;               // the view's output: .ngen-editor/view.log
        std::vector<std::string> viewArgs; // more of the view's flags (--validation)
    };

    // Why a view the editor stopped is stopped (exitReason): asked to by Disconnect, or for a new one.
    static constexpr std::string_view disconnectedReason = "disconnected by the editor";
    static constexpr std::string_view restartReason = "stopped by the editor";

    explicit ViewProcess(Options options);
    ViewProcess(const ViewProcess&) = delete;
    auto operator=(const ViewProcess&) -> ViewProcess& = delete;
    ~ViewProcess();

    // Once a frame: the view's end, its endpoint found and connected to, a scene the editor opened (open(), with no camera), and a start when
    // one is wanted. `opened` counts the editor's opens (EditorSession::openRevision): a new count is an open, the same scene again among
    // them. `camera` is the one a new view starts with (--camera).
    auto update(EditorViews& views, const std::string& scene, uint64_t opened, const std::optional<std::string>& camera) -> void;
    // The view's answer to an open: its result, or the error's message.
    using Answer = std::function<void(const rpc::Json& result, const std::string& error)>;
    // Opens the editor's scene in the view (view.scene.open; the empty scene is view.scene.close), at the camera the scene authors at
    // `camera` unless it is empty. The running view opens it and `answered` gets its answer once the scene is ready, on the endpoint's I/O
    // thread. A view not attached yet restarts with the scene, and a stopped one starts with it; `answered` is then told so at once.
    // `opened` is the editor's open this is (as update's), so update() doesn't open it again.
    auto open(EditorViews& views, const std::string& scene, uint64_t opened, const std::string& camera, Answer answered) -> void;
    // After restart(): the new view starts with no scene, until the next open, Reconnect or restart: after a test whose scene the view hung
    // on. The editor's scene stays.
    auto forgetScene() -> void;
    // A new view with the editor's scene, stopping the one there is: it's asked to quit (view.quit, or SIGTERM before it attached), and
    // killed if it hasn't ended 2 s later.
    auto restart(EditorViews& views) -> void;
    // Stops the view there is, as restart does, and starts none until restart: the pane is disconnected.
    auto stop(EditorViews& views) -> void;

    [[nodiscard]] auto state() const -> State { return current; }
    [[nodiscard]] auto wanted() const -> bool { return wantView; }
    [[nodiscard]] auto pid() const -> int { return view.pid(); }
    // The newest view's frames; null before the first view.
    auto frames() -> sharedframes::Reader*;
    // A new set of frames: the reader is another one.
    [[nodiscard]] auto framesGeneration() const -> uint64_t { return generation; }
    [[nodiscard]] auto exitReason() const -> const std::string& { return exit; }
    [[nodiscard]] auto lastOutput() const -> const std::string& { return output; }
    [[nodiscard]] auto startError() const -> const std::string& { return error; }
    [[nodiscard]] auto starts() const -> uint64_t { return startCount; }
    [[nodiscard]] auto scene() const -> const std::string& { return viewScene; }
    [[nodiscard]] auto options() const -> const Options& { return opts; }
    [[nodiscard]] auto framesBytes() const -> size_t;
    [[nodiscard]] auto framesMax() const -> std::array<uint32_t, 2>;

private:
    struct Frames {
        explicit Frames(sharedframes::Memory memory) : memory(std::move(memory)), reader(this->memory) {}
        sharedframes::Memory memory;
        sharedframes::Reader reader;
    };
    struct Stopping {
        ChildProcess process;
        std::chrono::steady_clock::time_point killAt;
    };

    auto spawn(const std::optional<std::string>& camera) -> void;
    // While Starting: the view's discovery file, looked for every 100 ms, and EditorViews connected to the port it names.
    auto findEndpoint(EditorViews& views) -> void;
    auto ended(const std::string& reason) -> void;
    // Asks the running view to quit (view.quit, or SIGTERM before it attached), and kills it if it hasn't ended 2 s later.
    auto stopRunning(EditorViews& views, const std::string& reason) -> void;

    Options opts;
    ChildProcess view;
    std::vector<Stopping> stopping;
    std::unique_ptr<Frames> shared;
    uint64_t generation = 0;
    State current = State::Stopped;
    bool wantView = true;
    std::string editorScene;   // the editor's scene as update() or open() last had it
    uint64_t editorOpened = 0; // the editor's open it is
    std::string viewScene;     // the scene the view was asked to open, or starts with
    std::string exit;
    std::string output;
    std::string error;
    uint64_t startCount = 0;
    std::chrono::steady_clock::time_point lastLook;
};

auto stateName(ViewProcess::State state) -> const char*;
