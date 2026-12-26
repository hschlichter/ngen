#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>

namespace appshell {

// Why the shell draws at the display's rate. Input and typing hold it for idleAfter seconds after the last; a call and the tool's reason hold
// only the next frame.
enum class ShellReason : uint32_t {
    Input = 1u << 0,  // an input event arrived, or a mouse button is held
    Typing = 1u << 1, // a text field has the keyboard (its cursor blinks)
    Call = 1u << 2,   // a call that isn't a read ran
    Tool = 1u << 3,   // the tool asked for the frame (Tool::wantsFrame)
};

// What a drain during the idle wait did: the calls answered, those to methods that aren't reads, and those left queued.
struct ShellDrained {
    size_t calls = 0;
    size_t changes = 0;
    size_t left = 0;
};

// The shell's frame limiter, at the top of the loop (src/appshell/README.md, "Idle"). With no reason, it waits on SDL's queue and draws
// idleFps frames a second: input ends the wait at once, and so does a call the endpoint queues (wake), which the wait answers; only a call
// that isn't a read draws a frame. A scripted run isn't paced: its frames are its clock.
class ShellPacing {
public:
    // Main thread, before the loop.
    auto start(bool paced) -> void;
    // Any thread: ends an idle wait with a frame, for the tool (the Tool reason).
    auto wake() -> void;
    // Any thread: calls are queued; the idle wait answers them, and draws a frame only for one that isn't a read.
    auto wakeForCalls() -> void;
    // Main thread: a wake's event, which the frame's events leave out.
    auto isWake(uint32_t eventType) const -> bool;
    // Main thread, during a frame.
    auto hold(ShellReason reason) -> void;
    // Main thread, at the top of the loop: waits until the next frame is due. `drain` runs the queued calls and says what it did.
    auto waitForFrame(const std::function<ShellDrained()>& drain) -> void;
    auto idle() const -> bool { return idling; }
    auto idleFps() const -> double { return fpsIdle; }
    auto idleAfterSeconds() const -> double { return idleAfterS; }
    // 0 never idles.
    auto setIdleFps(double fps) -> void { fpsIdle = fps; }
    auto setIdleAfterSeconds(double seconds) -> void { idleAfterS = seconds; }
    // app.window's pacing.
    auto record() const -> nlohmann::json;

private:
    using Clock = std::chrono::steady_clock;

    auto waitIdle(Clock::time_point deadline, const std::function<ShellDrained()>& drain) -> void;
    auto push(int32_t code) -> void;

    bool paced = false;
    uint32_t wakeType = 0;
    double fpsIdle = 10.0;
    double idleAfterS = 1.0;
    uint32_t holding = 0;
    uint32_t lastReasons = 0;
    bool idling = false;
    Clock::time_point lastFrameStart;
    Clock::time_point lastInput;
    uint64_t framesActive = 0;
    uint64_t framesIdle = 0;
    uint64_t wakesInput = 0;
    uint64_t wakesCall = 0;
    uint64_t wakesTool = 0;
    uint64_t wakesTick = 0;
    std::atomic<uint64_t> wakesPushed = 0;
    uint64_t idleCalls = 0;         // calls answered during idle waits
    uint64_t idleCallWakes = 0;     // idle waits a call woke
    uint64_t idleCallsRendered = 0; // of those, the ones a call that isn't a read made draw a frame
    std::array<uint64_t, 4> reasonFrames = {};
};

} // namespace appshell
