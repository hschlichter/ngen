#include "shellpacing.h"

#include "profile.h"

#include <SDL3/SDL_events.h>

#include <algorithm>

namespace appshell {

namespace {

constexpr std::array<const char*, 4> reasonNames = {"input", "typing", "call", "tool"};
constexpr uint32_t lingering = (uint32_t) ShellReason::Input | (uint32_t) ShellReason::Typing;

// A wake event's code: calls are queued, or the tool asked for a frame.
constexpr int32_t wakeCalls = 1;
constexpr int32_t wakeTool = 2;

auto secondsOf(double seconds) -> std::chrono::steady_clock::duration {
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}

auto reasonList(uint32_t reasons) -> nlohmann::json {
    auto names = nlohmann::json::array();
    for (size_t i = 0; i < reasonNames.size(); i++) {
        if ((reasons & (1u << i)) != 0) {
            names.push_back(reasonNames[i]);
        }
    }
    return names;
}

} // namespace

auto ShellPacing::start(bool pacedShell) -> void {
    paced = pacedShell;
    if (paced) {
        wakeType = SDL_RegisterEvents(1);
        if (wakeType == 0) {
            paced = false;
        }
    }
    lastFrameStart = Clock::now();
    lastInput = lastFrameStart;
}

auto ShellPacing::wake() -> void {
    push(wakeTool);
}

auto ShellPacing::wakeForCalls() -> void {
    push(wakeCalls);
}

auto ShellPacing::push(int32_t code) -> void {
    if (!paced) {
        return;
    }
    SDL_Event event = {};
    event.type = wakeType;
    event.user.code = code;
    SDL_PushEvent(&event);
    wakesPushed++;
}

auto ShellPacing::isWake(uint32_t eventType) const -> bool {
    return paced && eventType == wakeType;
}

auto ShellPacing::hold(ShellReason reason) -> void {
    holding |= (uint32_t) reason;
}

auto ShellPacing::waitForFrame(const std::function<ShellDrained()>& drain) -> void {
    auto now = Clock::now();
    uint32_t reasons = holding;
    holding = 0;
    lastReasons = reasons;
    for (size_t i = 0; i < reasonFrames.size(); i++) {
        if ((reasons & (1u << i)) != 0) {
            reasonFrames[i]++;
        }
    }
    if ((reasons & lingering) != 0) {
        lastInput = now;
    }
    bool idleNow = paced && fpsIdle > 0.0 && reasons == 0 && now - lastInput >= secondsOf(idleAfterS);
    if (idleNow) {
        // Idle from here, for the records read during the wait.
        idling = true;
        waitIdle(lastFrameStart + secondsOf(1.0 / fpsIdle), drain);
        // A reason that came during the wait makes this frame active.
        idleNow = holding == 0;
    }
    idling = idleNow;
    if (idling) {
        framesIdle++;
    } else {
        framesActive++;
    }
    lastFrameStart = Clock::now();
}

auto ShellPacing::waitIdle(Clock::time_point deadline, const std::function<ShellDrained()>& drain) -> void {
    PROFILE_ZONE("ShellIdle", Wait);
    while (true) {
        auto now = Clock::now();
        if (now >= deadline) {
            wakesTick++;
            return;
        }
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        if (!SDL_WaitEventTimeout(nullptr, (int32_t) std::max<int64_t>(1, left))) {
            continue;
        }
        // Input: any event but a wake and SDL's poll sentinel, which marks the end of a poll and isn't an event.
        auto has = [](uint32_t first, uint32_t last) {
            return first <= last && SDL_HasEvents(first, last);
        };
        bool input = has(SDL_EVENT_FIRST, SDL_EVENT_POLL_SENTINEL - 1) || has(SDL_EVENT_POLL_SENTINEL + 1, wakeType - 1) || has(wakeType + 1, SDL_EVENT_LAST);
        if (input) {
            wakesInput++;
            hold(ShellReason::Input);
            return;
        }
        // Wakes: taken off the queue here, so they never reach the frame's events: calls queued, or the tool asking for a frame.
        std::array<SDL_Event, 32> wakes = {};
        bool calls = false;
        bool tool = false;
        while (true) {
            int count = SDL_PeepEvents(wakes.data(), (int) wakes.size(), SDL_GETEVENT, wakeType, wakeType);
            if (count <= 0) {
                break;
            }
            for (int i = 0; i < count; i++) {
                if (wakes[i].user.code == wakeTool) {
                    tool = true;
                } else {
                    calls = true;
                }
            }
        }
        if (tool) {
            wakesTool++;
            hold(ShellReason::Tool);
            return;
        }
        if (!calls) {
            continue;
        }
        auto drained = drain();
        idleCallWakes++;
        idleCalls += drained.calls;
        if (drained.changes > 0) {
            idleCallsRendered++;
            wakesCall++;
            hold(ShellReason::Call);
            return;
        }
        // Reads still queued after the drain's budget: woken again, so they are answered once input and the deadline are seen to.
        if (drained.left > 0) {
            wakeForCalls();
        }
    }
}

auto ShellPacing::record() const -> nlohmann::json {
    return {
        {"state", !paced ? "unpaced" : (idling ? "idle" : "active")},
        {"reasons", reasonList(lastReasons)},
        {"idleFps", fpsIdle},
        {"idleAfterS", idleAfterS},
        {"sinceInputMs", std::chrono::duration<double, std::milli>(Clock::now() - lastInput).count()},
        {"framesActive", framesActive},
        {"framesIdle", framesIdle},
        {"reasonFrames", {{"input", reasonFrames[0]}, {"typing", reasonFrames[1]}, {"call", reasonFrames[2]}, {"tool", reasonFrames[3]}}},
        {"wakes", {{"input", wakesInput}, {"call", wakesCall}, {"tool", wakesTool}, {"tick", wakesTick}, {"pushed", wakesPushed.load()}}},
        {"idleCalls", idleCalls},
        {"idleCallWakes", idleCallWakes},
        {"idleCallsRendered", idleCallsRendered},
    };
}

} // namespace appshell
