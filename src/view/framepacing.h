#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

// Why a view renders at its full rate; with none for view.fps.idleAfter, it idles (src/view/README.md, "Pacing").
enum class PacingReason : uint32_t {
    Focus = 1u << 0,   // the window, or the host's pane, has the keyboard
    Hover = 1u << 1,   // the mouse is over the window, or the host's image
    Input = 1u << 2,   // an input event arrived
    Call = 1u << 3,    // a call that isn't a read ran
    Scene = 1u << 4,   // the scene thread works, published, or the assets changed
    Flight = 1u << 5,  // the camera flies to a target
    Waiting = 1u << 6, // a call waits on frames: ready waiters, LOD group requests, dumps, screenshots
    Script = 1u << 7,  // a --script has commands left
};

// What a wake that ended the idle wait was.
enum class PacingWake : int32_t {
    Call = 1,   // the RPC endpoint queued a call
    Scene = 2,  // the scene thread published a snapshot
    Assets = 3, // the asset server said assets changed
};

// What a drain during the idle wait did: the calls answered, those to methods that aren't reads, and those left queued.
struct PacingDrained {
    size_t calls = 0;
    size_t changes = 0;
    size_t left = 0;
};

// The view's frame limiter, at the top of the main loop. While a reason holds, and for view.fps.idleAfter after the last one, a frame starts
// at most view.fps.max a second (0: as soon as the last is submitted), and with view.vsync on at most the display's rate when the pacing
// is told it (a hosted view's, from its editor; a window's swapchain waits for its own display); otherwise view.fps.idle a second. The idle wait sleeps on SDL's queue:
// input wakes it, and so do the RPC endpoint, the scene thread and the asset client through wake(). A call that wakes it is answered at
// once; a frame follows only when the call wasn't a read, or another reason came. A headless view isn't paced: it has no window and no
// host, and its users are scripts that count frames.
class FramePacing {
public:
    // Main thread, before the loop.
    auto start(bool paced) -> void;
    // Any thread: ends an idle wait, for what the next frame should show.
    auto wake(PacingWake kind) -> void;
    // Main thread: a wake's event, which the frame's input drops.
    auto isWake(uint32_t eventType) const -> bool;
    // Main thread, during a frame: what keeps the view active.
    auto hold(PacingReason reason) -> void;
    auto setFocused(bool focused) -> void;
    auto setHovered(bool hovered) -> void;
    // Main thread, before waitForFrame: the refresh rate of the display the frames are shown on, which caps the active rate with view.vsync
    // on; 0 when not known, or when the swapchain waits for the display itself (a window).
    auto setDisplayRate(float hz) -> void;
    // view.vsync: a window's swapchain presents with vsync, and a hosted view caps at its editor's display rate.
    static auto vsync() -> bool;
    // Main thread, at the top of the loop: waits until the next frame is due. `drain` runs the queued calls and says what it did;
    // `waiting` says whether a call waits on frames. True when the view idled, so the frame's time step starts over.
    auto waitForFrame(const std::function<PacingDrained()>& drain, const std::function<bool()>& waiting) -> bool;
    auto idle() const -> bool { return idling; }
    // The reasons that held over the last frame.
    auto reasons() const -> uint32_t { return lastReasons; }
    // One line for a window: the state, what holds the view active, and the rates.
    auto summary() const -> std::string;
    // The `pacing` of the status record, and of view.status (`brief`: the state and the reasons).
    auto record(bool brief) const -> nlohmann::json;

private:
    using Clock = std::chrono::steady_clock;

    auto waitIdle(Clock::time_point deadline, const std::function<PacingDrained()>& drain, const std::function<bool()>& waiting) -> void;
    // The active rate's cap in frames a second, the lower of view.fps.max and, with view.vsync on, the display's rate; 0 for none.
    auto capFps() const -> double;

    bool paced = false;
    uint32_t wakeType = 0;
    bool focused = false;
    bool hovered = false;
    float displayRate = 0.0f;
    uint32_t holding = 0;
    uint32_t lastReasons = 0;
    bool idling = false;
    Clock::time_point lastFrameStart;
    Clock::time_point lastActive;
    std::atomic<uint64_t> wakesPushed{0};

    // Counted for the record.
    uint64_t framesActive = 0;
    uint64_t framesIdle = 0;
    uint64_t wakesInput = 0;
    uint64_t wakesCall = 0;
    uint64_t wakesScene = 0;
    uint64_t wakesWaiting = 0;
    uint64_t wakesTick = 0;
    uint64_t idleCalls = 0;         // calls answered during idle waits
    uint64_t idleCallWakes = 0;     // idle waits a call woke
    uint64_t idleCallsRendered = 0; // of those, the ones a call that isn't a read made render a frame
    // Frames each reason held, by its bit.
    std::array<uint64_t, 8> reasonFrames = {};
};

auto pacingReasonNames(uint32_t reasons) -> nlohmann::json;
