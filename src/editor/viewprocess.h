#pragma once

#include "childprocess.h"
#include "sharedframes.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class EditorViews;

// The view the 3D View pane hosts, as a process (src/editor/README.md): it starts ngen-view with the frames they share (--host), reads the
// view's end from its pidfd, and sees it attach (EditorViews). Nothing here waits for the view.
class ViewProcess {
public:
    enum class State : uint8_t {
        Stopped,
        Starting, // started, not attached yet
        Running,  // attached: its methods can be called
    };
    struct Options {
        std::string viewBinary;            // ngen-view, beside the editor
        std::string viewLog;               // the view's output: .ngen-editor/view.log
        std::vector<std::string> viewArgs; // more of the view's flags (--validation)
    };

    explicit ViewProcess(Options options);
    ViewProcess(const ViewProcess&) = delete;
    auto operator=(const ViewProcess&) -> ViewProcess& = delete;
    ~ViewProcess();

    // Once a frame: the view's end, its attach, a scene the editor opened (the view restarts with it), and a start when one is wanted.
    // `camera` is the one a new view starts with (--camera).
    auto update(EditorViews& views, uint16_t editorPort, const std::string& scene, const std::optional<std::string>& camera) -> void;
    // A new view, stopping the one there is: it's asked to quit (view.quit, or SIGTERM before it attached), and killed if it hasn't ended
    // 2 s later.
    auto restart(EditorViews& views) -> void;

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

    auto spawn(uint16_t editorPort, const std::optional<std::string>& camera) -> void;
    auto ended(const std::string& reason) -> void;

    Options opts;
    ChildProcess view;
    std::vector<Stopping> stopping;
    std::unique_ptr<Frames> shared;
    uint64_t generation = 0;
    State current = State::Stopped;
    bool wantView = true;
    std::string viewScene;
    std::string exit;
    std::string output;
    std::string error;
    uint64_t startCount = 0;
};

auto stateName(ViewProcess::State state) -> const char*;
