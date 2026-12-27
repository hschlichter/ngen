#include "appshell.h"

#include "log.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <format>
#include <fstream>
#include <optional>

// The methods, console commands and record every tool in the shell answers, under app.* (the window) and introspect.record (a record
// taken at a frame, as ngen-view names it).

namespace appshell {

namespace {

using Json = rpc::Json;

auto trim(const std::string& text) -> std::string {
    auto begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos) {
        return {};
    }
    auto end = text.find_last_not_of(" \t");
    return text.substr(begin, end - begin + 1);
}

// "<name>", "<name> open", "<name> close"; a name may have spaces ("3D View"), so the state is the last word when it is one.
auto paneParser(const std::string& args) -> std::expected<Json, std::string> {
    auto text = trim(args);
    Json out = Json::object();
    auto space = text.rfind(' ');
    std::string name = text;
    if (space != std::string::npos) {
        auto state = text.substr(space + 1);
        if (state == "open" || state == "close") {
            name = trim(text.substr(0, space));
            out["open"] = state == "open";
        }
    }
    if (name.empty()) {
        return std::unexpected("pane <name> [open|close]");
    }
    out["name"] = name;
    return out;
}

// A parameter given and not null: the registry checks its type, and takes null for not given.
auto given(const Json& params, const char* name) -> bool {
    return params.contains(name) && !params[name].is_null();
}

// "", "<idleFps>", "<idleFps> <idleAfter>"
auto pacingParser(const std::string& args) -> std::expected<Json, std::string> {
    auto text = trim(args);
    Json out = Json::object();
    if (text.empty()) {
        return out;
    }
    auto space = text.find(' ');
    try {
        out["idleFps"] = std::stod(text.substr(0, space));
        if (space != std::string::npos) {
            out["idleAfter"] = std::stod(trim(text.substr(space + 1)));
        }
    } catch (const std::exception&) {
        return std::unexpected("pacing [<idle fps> [<idle after seconds>]]");
    }
    return out;
}

auto pathParser(const std::string& args) -> std::expected<Json, std::string> {
    auto path = trim(args);
    if (path.empty()) {
        return std::unexpected("needs a path");
    }
    return Json{{"path", path}};
}

// "<record>" or "<record> <path>"
auto recordParser(const std::string& args) -> std::expected<Json, std::string> {
    auto text = trim(args);
    if (text.empty()) {
        return std::unexpected("needs a record name");
    }
    auto space = text.find(' ');
    if (space == std::string::npos) {
        return Json{{"name", text}};
    }
    return Json{{"name", text.substr(0, space)}, {"path", trim(text.substr(space + 1))}};
}

auto round1(double value) -> double {
    return std::round(value * 10.0) / 10.0;
}

} // namespace

auto Shell::windowJson() const -> rpc::Json {
    Json out{
        {"tool", opts.name},
        {"size", Json::array({windowWidth, windowHeight})},
        {"frames_drawn", framesDrawn},
        {"frame_ms", round1(frameMs)},
        // The window as the OS has it: whether it has the keyboard, and whether it is minimized or hidden behind others.
        {"focused", windowFocused},
        {"minimized", windowMinimized},
        {"occluded", windowOccluded},
        // The refresh rate of the display the window is on, in hertz; 0 offscreen or unknown.
        {"displayRate", displayRate()},
        // Idle or active, and why: the shell draws idleFps frames a second when nothing holds it.
        {"pacing", pacing.record()},
        {"ready", toolReady},
        // The script's clock: frames counted since the tool was ready, and whether it runs (it waits while the tool's data is made).
        {"script", Json{{"file", opts.script.empty() ? Json(nullptr) : Json(opts.script)}, {"frame", readyFrame}, {"clock_runs", clockRunning}}},
        {"panes", paneSet.json()},
        // Where the layout is kept between runs (null: not kept, as in a scripted run), and whether this run's came from there.
        {"layout", Json{{"file", layout.empty() ? Json(nullptr) : Json(layout)}, {"restored", paneSet.restored()}}},
    };
    if (selections != nullptr) {
        auto back = selections->backName();
        auto forward = selections->forwardName();
        out["history"] = Json{{"at", selections->at()},
                              {"count", selections->size()},
                              {"back", back.empty() ? Json(nullptr) : Json(back)},
                              {"forward", forward.empty() ? Json(nullptr) : Json(forward)}};
    }
    return out;
}

auto Shell::registerShellCommands() -> void {
    auto& registry = rpcRegistry;
    rpcRecords.add("app.window", "The tool's window: its size, frames and frame time, the window as the OS has it and its display's refresh rate, its pacing (idle or active and why), the script's clock, the panes (open, docked, size), the layout file, back and forward", [this](RpcResponder responder) {
        responder.respond(windowJson());
    });
    registry.add(
        {
            .name = "app.pane",
            .summary = "Show or hide a pane by name, as its button does; no open toggles it",
            .params = {requiredField("name", RpcType::String, "the pane, as app.window names it (any case)"),
                       optionalField("open", RpcType::Bool, "show or hide it; no open toggles it")},
            .result = "the app.window record",
        },
        [this](const rpc::Json& params, RpcResponder responder) {
            auto name = params.value("name", "");
            if (!paneSet.knows(name)) {
                std::string known;
                for (const auto& each : paneSet.names()) {
                    known += known.empty() ? each : ", " + each;
                }
                responder.fail(rpc::appError, std::format("no pane {}: {}", name, known));
                return;
            }
            bool wanted = given(params, "open") ? params["open"].get<bool>() : !paneSet.isOpen(name);
            if (!paneSet.setOpen(name, wanted)) {
                responder.fail(rpc::appError, std::format("the {} pane is always open", name));
                return;
            }
            responder.respond(windowJson());
        });
    registry.add(
        {
            .name = "app.pacing",
            .summary = "Set how the shell idles: the frames a second it draws when nothing holds it active (0 never idles), and the seconds after "
                       "the last input before it does; no params answers them",
            .params = {optionalField("idleFps", RpcType::Float, "frames a second while idle, 0.1 to 240; 0 never idles"),
                       optionalField("idleAfter", RpcType::Float, "seconds after the last input or typing, 0 to 600")},
            .result = "app.window's pacing",
        },
        [this](const rpc::Json& params, RpcResponder responder) {
            // Both are checked before either is set, so a call that fails changes nothing.
            std::optional<double> fps;
            std::optional<double> seconds;
            if (given(params, "idleFps")) {
                fps = params["idleFps"].get<double>();
                // Below a tenth of a frame a second, an idle frame's time doesn't fit the clock.
                bool valid = std::isfinite(*fps) && (*fps == 0.0 || (*fps >= 0.1 && *fps <= 240.0));
                if (!valid) {
                    responder.fail(rpc::invalidParams, "idleFps is 0, or 0.1 to 240");
                    return;
                }
            }
            if (given(params, "idleAfter")) {
                seconds = params["idleAfter"].get<double>();
                if (!std::isfinite(*seconds) || *seconds < 0.0 || *seconds > 600.0) {
                    responder.fail(rpc::invalidParams, "idleAfter is 0 to 600 seconds");
                    return;
                }
            }
            if (fps) {
                pacing.setIdleFps(*fps);
            }
            if (seconds) {
                pacing.setIdleAfterSeconds(*seconds);
            }
            responder.respond(pacing.record());
        });
    registry.add(
        {
            .name = "app.layout.reset",
            .summary = "Put every pane back where it starts, as Reset does",
            .params = {},
            .result = "{}",
        },
        [this](const rpc::Json& /*params*/, RpcResponder responder) {
            paneSet.requestReset();
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "app.screenshot",
            .summary = "Write the window as a PNG after the next frame; answers once it is written, or fails saying why it couldn't be",
            .params = {requiredField("path", RpcType::String, "the PNG to write")},
            .result = "{path}",
        },
        [this](const rpc::Json& params, RpcResponder responder) {
            auto path = params.value("path", "");
            if (path.empty()) {
                responder.fail(rpc::invalidParams, "path is empty");
                return;
            }
            requestScreenshot(path, std::move(responder));
        });
    auto move = [this](bool back) {
        return [this, back](const rpc::Json& /*params*/, RpcResponder responder) {
            if (selections == nullptr) {
                responder.fail(rpc::appError, std::format("ngen-{} keeps no history", opts.name));
                return;
            }
            bool moved = back ? selections->back() : selections->forward();
            if (!moved) {
                responder.fail(rpc::appError, back ? "nothing to go back to" : "nothing to go forward to");
                return;
            }
            responder.respond(windowJson());
        };
    };
    registry.add(
        {
            .name = "app.history.back",
            .summary = "Go to what was selected before the one shown (the toolbar's back arrow, Alt+Left)",
            .params = {},
            .result = "the app.window record",
        },
        move(true));
    registry.add(
        {
            .name = "app.history.forward",
            .summary = "Go to what was selected after the one shown (the toolbar's forward arrow, Alt+Right)",
            .params = {},
            .result = "the app.window record",
        },
        move(false));
    // A record taken at a frame, as ngen-view's introspect.record takes it: the same line in the file, so a script's records read the same
    // from every process.
    registry.add(
        {
            .name = "introspect.record",
            .summary = "Append a record to a file as one JSON line, {record, requested_frame, frame, ts_ns, value}, or write it into the log",
            .params = {requiredField("name", RpcType::String, "the record, from introspect.list"),
                       optionalField("path", RpcType::String, "the file the line is appended to; none logs the record")},
            .result = "{path, frame} once the line is written; the record when it is logged",
        },
        [this](const rpc::Json& params, RpcResponder responder) {
            auto name = params.value("name", "");
            auto path = params.value("path", "");
            auto requested = readyFrame;
            rpcRecords.get(name, RpcResponder([this, name, path, requested, responder](const RpcReply& reply) mutable {
                               if (!reply.ok) {
                                   responder.fail(reply.code, reply.message);
                                   return;
                               }
                               const auto& value = *reply.result;
                               if (path.empty()) {
                                   LOG_EVENT("Engine", "Record", name).text(value.dump());
                                   responder.respond(value);
                                   return;
                               }
                               nlohmann::ordered_json line;
                               line["record"] = name;
                               line["requested_frame"] = requested;
                               line["frame"] = readyFrame;
                               line["ts_ns"] = logging::now();
                               line["value"] = value;
                               std::ofstream out(path, std::ios::app);
                               out << line.dump() << "\n";
                               if (!out) {
                                   responder.fail(rpc::appError, std::format("cannot write {}", path));
                                   return;
                               }
                               LOG_EVENT("Engine", "RecordWritten", path).text(std::format("record {} written to {}", name, path));
                               responder.respond(Json{{"path", path}, {"frame", readyFrame}});
                           }));
        });
    consoleCommands.add("pane", "app.pane", paneParser);
    consoleCommands.add("layout-reset", "app.layout.reset", ConsoleCommands::none);
    consoleCommands.add("pacing", "app.pacing", pacingParser);
    consoleCommands.add("screenshot", "app.screenshot", pathParser);
    consoleCommands.add("go-back", "app.history.back", ConsoleCommands::none);
    consoleCommands.add("go-forward", "app.history.forward", ConsoleCommands::none);
    consoleCommands.add("record", "introspect.record", recordParser);
}

} // namespace appshell
