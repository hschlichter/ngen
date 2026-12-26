#include "hostedview.h"
#include "viewcommands.h"

#include <SDL3/SDL_timer.h>
#include <nlohmann/json.hpp>

#include <format>
#include <optional>
#include <string>
#include <vector>

using rpc::Json;

namespace {

// An event of view.host.input, {k, x, y, dx, dy, button, key, scancode, mod, repeat, text}, as the SDL event a window would have sent;
// nothing for an unknown k. focus, blur, enter and leave are the window's: the pane took or lost the keyboard, the mouse came over the image
// or left it.
auto decodeEvent(const Json& in, HostedView& hosted) -> std::optional<SDL_Event> {
    if (!in.is_object()) {
        return std::nullopt;
    }
    auto k = in.value("k", std::string());
    float x = in.value("x", 0.0f);
    float y = in.value("y", 0.0f);
    SDL_Event event = {};
    event.common.timestamp = SDL_GetTicksNS();
    if (k == "move") {
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.x = x;
        event.motion.y = y;
        event.motion.xrel = in.value("dx", 0.0f);
        event.motion.yrel = in.value("dy", 0.0f);
    } else if (k == "down" || k == "up") {
        bool down = k == "down";
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.button = (uint8_t) in.value("button", 0);
        event.button.down = down;
        event.button.clicks = 1;
        event.button.x = x;
        event.button.y = y;
    } else if (k == "wheel") {
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.x = in.value("dx", 0.0f);
        event.wheel.y = in.value("dy", 0.0f);
        event.wheel.mouse_x = x;
        event.wheel.mouse_y = y;
        event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    } else if (k == "keydown" || k == "keyup") {
        bool down = k == "keydown";
        event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.key = in.value("key", 0u);
        event.key.scancode = (SDL_Scancode) in.value("scancode", 0u);
        event.key.mod = (SDL_Keymod) in.value("mod", 0);
        event.key.down = down;
        event.key.repeat = in.value("repeat", false);
    } else if (k == "text") {
        event.type = SDL_EVENT_TEXT_INPUT;
        event.text.text = hosted.keepText(in.value("text", std::string()));
    } else if (k == "focus") {
        event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    } else if (k == "blur") {
        event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    } else if (k == "enter") {
        event.type = SDL_EVENT_WINDOW_MOUSE_ENTER;
    } else if (k == "leave") {
        event.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
    } else {
        return std::nullopt;
    }
    return event;
}

} // namespace

auto hostStatusJson(const HostedView& hosted) -> Json {
    auto stats = hosted.stats();
    return {
        {"editorPid", stats.editorPid},
        {"editorGone", stats.editorGone},
        {"maxSize", Json::array({stats.maxWidth, stats.maxHeight})},
        {"size", Json::array({stats.width, stats.height})},
        {"published", stats.published},
        {"unpublished", stats.unpublished},
        {"taken", stats.taken},
        {"inputEvents", stats.inputEvents},
        {"inputSeq", stats.inputSeq},
    };
}

auto registerHostCommands(RpcRegistry& registry, HostedView& hosted) -> void {
    registry.add(
        {
            .name = "view.host.input",
            .summary = "Input for a view the editor hosts, as its 3D View pane sends it, in image pixels: events {k: move|down|up|wheel|keydown|keyup|text|focus|blur|enter|leave, "
                       "x, y, dx, dy, button, key, scancode, mod, repeat, text}, SDL's numbers (button 1 is the left, key an SDL_Keycode, scancode an "
                       "SDL_Scancode). seq: the sender's count, which the frames that took it carry back.",
            .params = {requiredField("events", RpcType::Array, "the events, in order"), optionalField("seq", RpcType::Int, "the sender's input count")},
            .result = "{taken}",
        },
        [&hosted](const Json& params, RpcResponder responder) {
            std::vector<SDL_Event> events;
            for (const auto& in : params["events"]) {
                if (auto event = decodeEvent(in, hosted)) {
                    events.push_back(*event);
                }
            }
            if (events.empty() && !params["events"].empty()) {
                responder.fail(rpc::appError, "no event in events has a known k");
                return;
            }
            hosted.pushInput(events, params.value("seq", (uint64_t) 0));
            responder.respond({{"taken", events.size()}});
        });
}
