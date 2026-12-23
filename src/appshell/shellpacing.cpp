#include "shellpacing.h"

#include "profile.h"

#include <SDL3/SDL_events.h>

#include <algorithm>

namespace appshell {

namespace {

constexpr std::array<const char*, 4> reasonNames = {"input", "typing", "call", "tool"};
constexpr uint32_t lingering = (uint32_t) ShellReason::Input | (uint32_t) ShellReason::Typing;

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
    if (!paced) {
        return;
    }
    SDL_Event event = {};
    event.type = wakeType;
    SDL_PushEvent(&event);
    wakesPushed++;
}

auto ShellPacing::isWake(uint32_t eventType) const -> bool {
    return paced && eventType == wakeType;
}

auto ShellPacing::hold(ShellReason reason) -> void {
    holding |= (uint32_t) reason;
}

auto ShellPacing::waitForFrame(const std::function<size_t()>& drain) -> void {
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

auto ShellPacing::waitIdle(Clock::time_point deadline, const std::function<size_t()>& drain) -> void {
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
        // Wakes: taken off the queue here, so they never reach the frame's events; each means calls are queued.
        std::array<SDL_Event, 32> wakes = {};
        bool woken = false;
        while (SDL_PeepEvents(wakes.data(), (int) wakes.size(), SDL_GETEVENT, wakeType, wakeType) > 0) {
            woken = true;
        }
        if (!woken) {
            continue;
        }
        idleCalls++;
        if (drain() > 0) {
            idleCallsRendered++;
            wakesCall++;
            hold(ShellReason::Call);
            return;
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
        {"wakes", {{"input", wakesInput}, {"call", wakesCall}, {"tick", wakesTick}, {"pushed", wakesPushed.load()}}},
        {"idleCalls", idleCalls},
        {"idleCallsRendered", idleCallsRendered},
    };
}

} // namespace appshell
