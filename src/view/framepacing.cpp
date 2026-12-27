#include "framepacing.h"

#include "cvar.h"
#include "log.h"
#include "profile.h"

#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <format>
#include <thread>

namespace {

cvar::Int maxFps{"view.fps.max", 0, "Frames a second while the view is active, at most; 0 for no cap (a window's display still holds it to its rate).", {.min = 0, .max = 1000}};
cvar::Float idleFps{"view.fps.idle", 1.0, "Frames a second while nothing holds the view active (focus, hover, input, a call, the scene working, flight, a waiting call, a script); 0 never idles.", {.min = 0.0, .max = 240.0}};
cvar::Float idleAfter{"view.fps.idleAfter", 1.0, "Seconds without a reason before the view idles.", {.min = 0.0, .max = 600.0}};
cvar::Bool vsyncOn{"view.vsync", false, "Follow the display's refresh while active: a window presents with vsync (off: as soon as a frame is done, which may tear); a hosted view renders at most at its editor's display rate (off: uncapped)."};

constexpr std::array<const char*, 8> reasonNames = {"focus", "hover", "input", "call", "scene", "flight", "waiting", "script"};

auto secondsOf(double seconds) -> std::chrono::steady_clock::duration {
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}

} // namespace

auto pacingReasonNames(uint32_t reasons) -> nlohmann::json {
    auto names = nlohmann::json::array();
    for (size_t i = 0; i < reasonNames.size(); i++) {
        if ((reasons & (1u << i)) != 0) {
            names.push_back(reasonNames[i]);
        }
    }
    return names;
}

auto FramePacing::start(bool pacedView) -> void {
    paced = pacedView;
    if (paced) {
        wakeType = SDL_RegisterEvents(1);
        if (wakeType == 0) {
            paced = false;
        }
    }
    lastFrameStart = Clock::now();
    lastActive = lastFrameStart;
    LOG_EVENT("Engine", "FramePacingStarted", "view")
        .text(paced ? std::format("frame pacing: at most {} fps active (0: no cap), vsync {}, {} fps idle after {} s", maxFps.get(), vsyncOn.get() ? "on" : "off", idleFps.get(), idleAfter.get())
                    : std::string("frame pacing: none (headless)"))
        .field("paced", paced)
        .field("max_fps", maxFps.get())
        .field("vsync", vsyncOn.get())
        .field("idle_fps", idleFps.get())
        .field("idle_after_s", idleAfter.get());
}

auto FramePacing::wake(PacingWake kind) -> void {
    if (!paced) {
        return;
    }
    SDL_Event event = {};
    event.type = wakeType;
    event.user.code = (int32_t) kind;
    SDL_PushEvent(&event);
    wakesPushed++;
}

auto FramePacing::isWake(uint32_t eventType) const -> bool {
    return paced && eventType == wakeType;
}

auto FramePacing::hold(PacingReason reason) -> void {
    holding |= (uint32_t) reason;
}

auto FramePacing::setFocused(bool value) -> void {
    focused = value;
}

auto FramePacing::setHovered(bool value) -> void {
    hovered = value;
}

auto FramePacing::setDisplayRate(float hz) -> void {
    displayRate = hz;
}

auto FramePacing::vsync() -> bool {
    return vsyncOn.get();
}

auto FramePacing::capFps() const -> double {
    double cap = (double) maxFps.get();
    if (vsyncOn.get() && displayRate > 0.0f && (cap == 0.0 || displayRate < cap)) {
        cap = displayRate;
    }
    return cap;
}

auto FramePacing::waitForFrame(const std::function<PacingDrained()>& drain, const std::function<bool()>& waiting) -> bool {
    auto now = Clock::now();
    uint32_t reasons = holding;
    if (focused) {
        reasons |= (uint32_t) PacingReason::Focus;
    }
    if (hovered) {
        reasons |= (uint32_t) PacingReason::Hover;
    }
    holding = 0;
    lastReasons = reasons;
    for (size_t i = 0; i < reasonFrames.size(); i++) {
        if ((reasons & (1u << i)) != 0) {
            reasonFrames[i]++;
        }
    }
    if (reasons != 0) {
        lastActive = now;
    }
    if (!paced) {
        framesActive++;
        lastFrameStart = now;
        return false;
    }
    bool wasIdle = false;
    bool idleNow = idleFps.get() > 0.0 && reasons == 0 && now - lastActive >= secondsOf(idleAfter.get());
    if (idleNow) {
        // Idle from here, for the records read during the wait.
        idling = true;
        waitIdle(lastFrameStart + secondsOf(1.0 / idleFps.get()), drain, waiting);
        // A reason that came during the wait makes this frame active again.
        idleNow = holding == 0;
        wasIdle = true;
    } else if (capFps() > 0.0) {
        auto due = lastFrameStart + secondsOf(1.0 / capFps());
        if (due > now) {
            PROFILE_ZONE("FramePacingWait", Wait);
            std::this_thread::sleep_until(due);
        }
    }
    idling = idleNow;
    if (idling) {
        framesIdle++;
    } else {
        framesActive++;
    }
    lastFrameStart = Clock::now();
    if (holding != 0) {
        lastActive = lastFrameStart;
    }
    return wasIdle;
}

auto FramePacing::waitIdle(Clock::time_point deadline, const std::function<PacingDrained()>& drain, const std::function<bool()>& waiting) -> void {
    PROFILE_ZONE("FramePacingWait", Wait);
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
        // Input (any event but a wake, and SDL's poll sentinel, which marks the end of a poll and isn't an event): the frame takes it.
        auto has = [](uint32_t first, uint32_t last) {
            return first <= last && SDL_HasEvents(first, last);
        };
        bool input = has(SDL_EVENT_FIRST, SDL_EVENT_POLL_SENTINEL - 1) || has(SDL_EVENT_POLL_SENTINEL + 1, wakeType - 1) || has(wakeType + 1, SDL_EVENT_LAST);
        if (input) {
            wakesInput++;
            hold(PacingReason::Input);
            return;
        }
        // Wakes: taken off the queue here, so they never reach the frame's input.
        std::array<SDL_Event, 32> wakes = {};
        bool scene = false;
        bool call = false;
        while (true) {
            int count = SDL_PeepEvents(wakes.data(), (int) wakes.size(), SDL_GETEVENT, wakeType, wakeType);
            if (count <= 0) {
                break;
            }
            for (int i = 0; i < count; i++) {
                if (wakes[i].user.code == (int32_t) PacingWake::Call) {
                    call = true;
                } else {
                    scene = true;
                }
            }
        }
        if (scene) {
            wakesScene++;
            hold(PacingReason::Scene);
            return;
        }
        if (call) {
            auto drained = drain();
            idleCallWakes++;
            idleCalls += drained.calls;
            if (drained.changes > 0) {
                idleCallsRendered++;
                wakesCall++;
                hold(PacingReason::Call);
                return;
            }
            if (waiting()) {
                wakesWaiting++;
                hold(PacingReason::Waiting);
                return;
            }
            // Reads still queued after the drain's budget: woken again, so they are answered once input and the deadline are seen to.
            if (drained.left > 0) {
                wake(PacingWake::Call);
            }
        }
    }
}

auto FramePacing::summary() const -> std::string {
    if (!paced) {
        return "Pacing: none (headless: as fast as it renders)";
    }
    std::string reasons;
    for (const auto& name : pacingReasonNames(lastReasons)) {
        reasons += reasons.empty() ? "" : ", ";
        reasons += name.get<std::string>();
    }
    auto cap = capFps() > 0.0 ? std::format("at most {:.4g} fps", capFps()) : std::string("no cap");
    // A window's swapchain waits for the display itself; a hosted view caps at the rate its editor told it.
    if (vsyncOn.get()) {
        cap += displayRate > 0.0f ? std::format(", vsync {:.4g} Hz", displayRate) : std::string(", vsync");
    } else {
        cap += ", no vsync";
    }
    auto rate = idleFps.get() > 0.0 ? std::format("{:g} fps idle after {:g} s", idleFps.get(), idleAfter.get()) : std::string("never idle");
    if (idling) {
        return std::format("Pacing: idle ({}); active {}", rate, cap);
    }
    return std::format("Pacing: active for {} ({}); {}", reasons.empty() ? std::string("the last second") : reasons, cap, rate);
}

auto FramePacing::record(bool brief) const -> nlohmann::json {
    nlohmann::json out = {
        {"state", !paced ? "unpaced" : (idling ? "idle" : "active")},
        {"reasons", pacingReasonNames(lastReasons)},
    };
    if (brief) {
        return out;
    }
    out["paced"] = paced;
    out["sinceReasonMs"] = std::chrono::duration<double, std::milli>(Clock::now() - lastActive).count();
    out["focused"] = focused;
    out["hovered"] = hovered;
    out["maxFps"] = maxFps.get();
    out["vsync"] = vsyncOn.get();
    out["displayRate"] = displayRate;
    out["capFps"] = capFps();
    out["idleFps"] = idleFps.get();
    out["idleAfterS"] = idleAfter.get();
    out["framesActive"] = framesActive;
    out["framesIdle"] = framesIdle;
    out["wakes"] = {
        {"input", wakesInput},
        {"call", wakesCall},
        {"scene", wakesScene},
        {"waiting", wakesWaiting},
        {"tick", wakesTick},
        {"pushed", wakesPushed.load()},
    };
    auto byReason = nlohmann::json::object();
    for (size_t i = 0; i < reasonFrames.size(); i++) {
        byReason[reasonNames[i]] = reasonFrames[i];
    }
    out["reasonFrames"] = byReason;
    out["idleCalls"] = idleCalls;
    out["idleCallWakes"] = idleCallWakes;
    out["idleCallsRendered"] = idleCallsRendered;
    return out;
}
