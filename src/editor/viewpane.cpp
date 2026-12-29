#include "viewpane.h"

#include "appshell.h"
#include "editorviews.h"
#include "icons.h"
#include "log.h"
#include "profile.h"
#include "rpcregistry.h"
#include "uistyle.h"

#include <nlohmann/json.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>

using rpc::Json;

namespace {

// The colour of what is the hosted view's: the frame around its image and its line, as its own windows' accent (its hosted style).
constexpr ImU32 hostedViewAccent = IM_COL32(64, 170, 200, 255);

constexpr uint32_t buttonCount = 8;

auto cameraText(const std::array<float, 5>& camera) -> std::string {
    return std::format("{},{},{},{},{}", camera[0], camera[1], camera[2], camera[3], camera[4]);
}

auto mouseButtonBit(uint8_t button) -> uint32_t {
    return button < buttonCount ? 1u << button : 0u;
}

auto msBetween(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) -> double {
    return std::chrono::duration<double, std::milli>(to - from).count();
}

// The image's place in the pane: as large as fits, its aspect kept.
auto fitImage(ImVec2 min, ImVec2 size, float width, float height) -> std::pair<ImVec2, ImVec2> {
    auto scale = std::min(size.x / width, size.y / height);
    auto fitted = ImVec2(width * scale, height * scale);
    auto at = ImVec2(min.x + (size.x - fitted.x) * 0.5f, min.y + (size.y - fitted.y) * 0.5f);
    return {at, fitted};
}

} // namespace

auto ViewPane::start(appshell::Shell& appShell, EditorViews& editorViews, ViewProcess::Options options) -> void {
    shell = &appShell;
    views = &editorViews;
    process.emplace(std::move(options));

    auto& registry = appShell.registry();
    registry.add(
        {
            .name = "viewpane.reconnect",
            .summary = "Start a new view in the 3D View pane, stopping the one there is; it starts at the camera of the last frame shown.",
            .params = {},
            .result = "{}",
        },
        [this](const Json&, RpcResponder responder) {
            reconnect();
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "viewpane.disconnect",
            .summary = "Stop the view in the 3D View pane and start none: the pane keeps its last frame, dimmed, until viewpane.reconnect.",
            .params = {},
            .result = "{}",
        },
        [this](const Json&, RpcResponder responder) {
            disconnect();
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "viewpane.resize",
            .summary = "The size in pixels the view renders at; 0 by 0 follows the pane's size again.",
            .params = {requiredField("width", RpcType::Int, "pixels"), requiredField("height", RpcType::Int, "pixels")},
            .result = "{}",
        },
        [this](const Json& params, RpcResponder responder) {
            auto width = params["width"].get<int64_t>();
            auto height = params["height"].get<int64_t>();
            if (width < 0 || height < 0 || width > 16384 || height > 16384 || (width == 0) != (height == 0)) {
                responder.fail(rpc::appError, "width and height are 1..16384 pixels, or both 0");
                return;
            }
            setFixedSize((uint32_t) width, (uint32_t) height);
            responder.respond(Json::object());
        });
    auto& console = appShell.console();
    console.add("view-reconnect", "viewpane.reconnect", ConsoleCommands::none);
    console.add("view-disconnect", "viewpane.disconnect", ConsoleCommands::none);
    console.add("view-resize", "viewpane.resize", [](const std::string& args) -> std::expected<Json, std::string> {
        uint32_t width = 0;
        uint32_t height = 0;
        if (std::sscanf(args.c_str(), "%u %u", &width, &height) != 2) {
            return std::unexpected("needs a width and a height in pixels (0 0 follows the pane)");
        }
        return Json{{"width", width}, {"height", height}};
    });

    appShell.records().add("viewpane",
                           "the 3D View pane: its view's process and state, how the last one ended, the frames they share, the frame shown, frames "
                           "shown and skipped, input sent, and the camera a new view starts at",
                           [this](RpcResponder responder) {
                               responder.respond(record());
                           });
}

auto ViewPane::running() const -> bool {
    return process && process->state() == ViewProcess::State::Running;
}

auto ViewPane::viewPid() const -> int {
    if (!running() || views == nullptr || !views->attached(process->pid())) {
        return 0;
    }
    return process->pid();
}

auto ViewPane::record() const -> Json {
    Json shownJson = nullptr;
    if (shown) {
        shownJson = {
            {"seq", shown->seq},
            {"frame", shown->frame},
            {"width", shown->width},
            {"height", shown->height},
            {"camera", cameraText(shown->camera)},
            {"inputSeq", shown->inputSeq},
            {"cursor", shown->cursor},
            {"wantsText", shown->wantsText != 0},
        };
    }
    const auto& p = *process;
    auto max = p.framesMax();
    return {
        {"state", stateName(p.state())},
        {"pid", p.pid()},
        {"exit", p.exitReason()},
        {"error", p.startError()},
        {"lastOutput", p.lastOutput()},
        {"starts", p.starts()},
        {"log", p.options().viewLog},
        {"scene", p.scene()},
        {"frames", {{"generation", p.framesGeneration()}, {"bytes", p.framesBytes()}, {"max", Json::array({max[0], max[1]})}}},
        {"shown", shownJson},
        {"framesShown", framesShown},
        {"framesRefused", framesRefused},
        {"displayRate", displayRate},
        {"framesSkipped", framesSkipped},
        {"inputEventsSent", inputEventsSent},
        {"fixedSize", fixedWidth > 0 ? Json::array({fixedWidth, fixedHeight}) : Json(nullptr)},
        {"paneSize", Json::array({paneWidth, paneHeight})},
        {"camera", camera ? Json(*camera) : Json(nullptr)},
    };
}

auto ViewPane::reconnect() -> void {
    process->restart(*views);
}

auto ViewPane::disconnect() -> void {
    process->stop(*views);
}

auto ViewPane::openScene(const std::string& scene, uint64_t opened, const std::string& camera, ViewProcess::Answer answered) -> void {
    process->open(*views, scene, opened, camera, std::move(answered));
}

auto ViewPane::restartWithoutScene() -> void {
    process->restart(*views);
    process->forgetScene();
}

auto ViewPane::setFixedSize(uint32_t width, uint32_t height) -> void {
    fixedWidth = width;
    fixedHeight = height;
}

auto ViewPane::send(Json events) -> void {
    if (events.empty() || !running()) {
        return;
    }
    inputSeq++;
    inputEventsSent += events.size();
    inputSent.emplace_back(inputSeq, std::chrono::steady_clock::now());
    if (inputSent.size() > 256) {
        inputSent.pop_front();
    }
    views->call(process->pid(), "view.host.input", {{"events", std::move(events)}, {"seq", inputSeq}});
}

auto ViewPane::takeFrame(appshell::Shell& appShell) -> void {
    auto* reader = process->frames();
    if (reader == nullptr) {
        return;
    }
    if (process->framesGeneration() != readerGeneration) {
        readerGeneration = process->framesGeneration();
        // A new view's first frame isn't a skip from the last view's, and it hasn't been told the pane's focus or hover. No frame of its
        // is shown yet: the texture keeps the last view's until one is.
        shown.reset();
        lastShown = {};
        focusTold = false;
        hoverTold = false;
    }
    // The size the view renders at: the pane's once it held still for a frame, or the one a script fixed.
    // A fixed size is asked for even while the pane isn't drawn.
    bool steady = paneWidth == paneWidthBefore && paneHeight == paneHeightBefore;
    if (fixedWidth > 0) {
        reader->setWanted(fixedWidth, fixedHeight);
    } else if (steady && paneWidth > 0) {
        reader->setWanted(paneWidth, paneHeight);
    }
    // The rate the pane shows frames at, which the view caps its own at with view.vsync on.
    displayRate = appShell.displayRate();
    reader->setDisplayRate(displayRate);
    auto refusedBefore = reader->refused();
    auto frame = reader->take();
    if (reader->refused() != refusedBefore) {
        framesRefused++;
        if (framesRefused == 1) {
            LOG_ERROR("Editor", "ViewFrameRefused", "viewpane")
                .text("a frame from the view has a size that doesn't fit the shared frames; refused, and counted in the viewpane record's framesRefused");
        }
    }
    if (!frame) {
        return;
    }
    const auto& info = *frame->info;
    if (texture == ImTextureID_Invalid || textureWidth != info.width || textureHeight != info.height) {
        appShell.destroyTexture(texture);
        texture = appShell.createTexture(info.width, info.height);
        textureWidth = info.width;
        textureHeight = info.height;
        if (texture == ImTextureID_Invalid) {
            LOG_ERROR("Editor", "ViewTextureFailed", "viewpane").text(std::format("cannot make a {}x{} texture for the view's frames", info.width, info.height));
            return;
        }
    }
    {
        PROFILE_ZONE("ViewUpload", Ui);
        appShell.updateTexture(texture, frame->pixels, info.width * 4);
    }
    auto now = std::chrono::steady_clock::now();
    if (shown && lastShown != std::chrono::steady_clock::time_point{}) {
        PROFILE_PLOT("3D View frame interval ms", Ui, Number, msBetween(lastShown, now));
        framesSkipped += info.seq - shown->seq - 1;
    }
    lastShown = now;
    if (info.inputSeq > lastInputMeasured) {
        lastInputMeasured = info.inputSeq;
        for (const auto& [seq, sent] : inputSent) {
            if (seq == info.inputSeq) {
                PROFILE_PLOT("3D View input to frame ms", Ui, Number, msBetween(sent, now));
            }
        }
    }
    shown = info;
    camera = cameraText(info.camera);
    framesShown++;
}

auto ViewPane::update(appshell::Shell& appShell, const std::string& scene, uint64_t opened) -> void {
    process->update(*views, scene, opened, camera);
    takeFrame(appShell);
}

auto ViewPane::forwardInput(appshell::Shell& appShell, ImVec2 imageMin, ImVec2 imageSize, bool hovered, bool focused) -> void {
    // The view's ImGui wants typed text (its console, a text field): SDL sends text only while text input is on, which the editor's own
    // ImGui turns on only for its own fields.
    bool viewWantsText = running() && shown && shown->wantsText != 0 && focused;
    if (viewWantsText && textInputWindow == nullptr) {
        textInputWindow = SDL_GetKeyboardFocus();
        if (textInputWindow != nullptr && !SDL_TextInputActive(textInputWindow)) {
            SDL_StartTextInput(textInputWindow);
        } else {
            textInputWindow = nullptr;
        }
    } else if (!viewWantsText && textInputWindow != nullptr) {
        SDL_StopTextInput(textInputWindow);
        textInputWindow = nullptr;
    }
    if (!running() || !shown) {
        buttonsHeld = 0;
        keysDown.clear();
        hoveredBefore = false;
        focusTold = false;
        hoverTold = false;
        return;
    }
    auto pixelsX = (float) shown->width / std::max(imageSize.x, 1.0f);
    auto pixelsY = (float) shown->height / std::max(imageSize.y, 1.0f);
    auto at = [&](Json event, float x, float y) {
        event["x"] = (x - imageMin.x) * pixelsX;
        event["y"] = (y - imageMin.y) * pixelsY;
        return event;
    };
    bool typing = ImGui::GetIO().WantTextInput;
    Json events = Json::array();
    for (const auto& event : appShell.frameEvents()) {
        switch (event.type) {
            case SDL_EVENT_MOUSE_MOTION: {
                if (!hovered && buttonsHeld == 0) {
                    break;
                }
                events.push_back(at({{"k", "move"}, {"dx", event.motion.xrel}, {"dy", event.motion.yrel}}, event.motion.x, event.motion.y));
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                if (!hovered) {
                    break;
                }
                buttonsHeld |= mouseButtonBit(event.button.button);
                events.push_back(at({{"k", "down"}, {"button", event.button.button}}, event.button.x, event.button.y));
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                if ((buttonsHeld & mouseButtonBit(event.button.button)) == 0) {
                    break;
                }
                buttonsHeld &= ~mouseButtonBit(event.button.button);
                events.push_back(at({{"k", "up"}, {"button", event.button.button}}, event.button.x, event.button.y));
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: {
                if (!hovered) {
                    break;
                }
                events.push_back(at({{"k", "wheel"}, {"dx", event.wheel.x}, {"dy", event.wheel.y}}, event.wheel.mouse_x, event.wheel.mouse_y));
                break;
            }
            case SDL_EVENT_KEY_DOWN: {
                if (!focused || typing) {
                    break;
                }
                keysDown.insert(event.key.scancode);
                events.push_back({{"k", "keydown"}, {"key", event.key.key}, {"scancode", event.key.scancode}, {"mod", event.key.mod}, {"repeat", event.key.repeat}});
                break;
            }
            case SDL_EVENT_TEXT_INPUT: {
                if (!viewWantsText || typing) {
                    break;
                }
                events.push_back({{"k", "text"}, {"text", event.text.text}});
                break;
            }
            case SDL_EVENT_KEY_UP: {
                if (!keysDown.contains(event.key.scancode)) {
                    break;
                }
                keysDown.erase(event.key.scancode);
                events.push_back({{"k", "keyup"}, {"key", event.key.key}, {"scancode", event.key.scancode}, {"mod", event.key.mod}});
                break;
            }
            default:
                break;
        }
    }
    // The mouse left the image: the view's ImGui stops showing what was under it.
    if (hoveredBefore && !hovered && buttonsHeld == 0) {
        events.push_back({{"k", "move"}, {"x", -1.0f}, {"y", -1.0f}});
    }
    hoveredBefore = hovered || buttonsHeld != 0;
    // The pane's focus and the mouse over the image, as a window's focus and hover: the view's frame pacing keeps it active while either
    // holds.
    if (focused != focusTold) {
        events.push_back({{"k", focused ? "focus" : "blur"}});
        focusTold = focused;
    }
    if (hoveredBefore != hoverTold) {
        events.push_back({{"k", hoveredBefore ? "enter" : "leave"}});
        hoverTold = hoveredBefore;
    }
    // The pane lost the keyboard with keys held: the view lets them go, or its camera would keep moving.
    if (!focused && !keysDown.empty()) {
        for (auto scancode : keysDown) {
            auto key = SDL_GetKeyFromScancode((SDL_Scancode) scancode, SDL_KMOD_NONE, false);
            events.push_back({{"k", "keyup"}, {"key", key}, {"scancode", scancode}});
        }
        keysDown.clear();
    }
    send(std::move(events));
}

auto ViewPane::draw(appshell::Shell& appShell, const std::function<void()>& toolbar, const std::function<void(float end)>& status) -> void {
    auto state = process->state();
    bool alive = state != ViewProcess::State::Stopped;

    // The pane's line: the buttons that act on the view, its state and its numbers, and Reconnect. What is inside the frame (the line's
    // colour) is the running engine, for debugging; what is outside is the editor.
    float button = ImGui::GetFrameHeight();
    float reconnectX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button;
    ImGui::BeginDisabled(!running());
    toolbar();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (alive) {
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(hostedViewAccent), "ngen-view, pid %d", process->pid());
        if (ImGui::IsItemHovered()) {
            auto frame = shown ? std::format("\n\nIts frame shown: {}x{}, frame {}.", shown->width, shown->height, shown->frame) : std::string();
            ImGui::SetTooltip("The running engine: what is inside the frame is ngen-view's, for debugging (the buttons before this open its windows, "
                              "its overlays and its view modes; its numbers after it open the window that shows them). The editor, outside it, "
                              "edits the scene.%s",
                              frame.c_str());
        }
        ImGui::SameLine();
        status(reconnectX - ImGui::GetStyle().ItemSpacing.x);
    } else if (process->wanted()) {
        ImGui::TextDisabled("Starting the view...");
    } else if (!process->startError().empty()) {
        ImGui::TextColored(uistyle::removedColor, "%s", process->startError().c_str());
    } else if (process->exitReason() == "disconnected by the editor") {
        ImGui::TextDisabled("Disconnected: Reconnect, at the right, starts a view again");
    } else if (!process->exitReason().empty()) {
        ImGui::TextColored(uistyle::removedColor, "The view stopped: %s", process->exitReason().c_str());
        if (!process->lastOutput().empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("  %s", process->lastOutput().c_str());
        }
    } else {
        ImGui::TextDisabled("The view is stopped.");
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), reconnectX));
    // Disconnect while a view runs or starts; Reconnect once none does.
    if (alive) {
        if (uiwidgets::iconButton("disconnect", uiwidgets::Icon::Disconnect, "Disconnect: stop the view; its last frame stays, dimmed, until Reconnect")) {
            disconnect();
        }
    } else if (uiwidgets::iconButton("reconnect", uiwidgets::Icon::Reconnect, "Reconnect: start a new view at the camera of the last frame")) {
        reconnect();
    }

    auto avail = ImGui::GetContentRegionAvail();
    avail.x = std::max(avail.x, 1.0f);
    avail.y = std::max(avail.y, 1.0f);
    auto scale = ImGui::GetIO().DisplayFramebufferScale;
    paneWidthBefore = paneWidth;
    paneHeightBefore = paneHeight;
    paneWidth = (uint32_t) std::max(1.0f, avail.x * scale.x);
    paneHeight = (uint32_t) std::max(1.0f, avail.y * scale.y);

    auto paneMin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##view", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    // Focused only while the editor's window has the keyboard too: ImGui keeps its focused pane when the window loses focus.
    bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && SDL_GetKeyboardFocus() != nullptr;
    auto paneMax = ImVec2(paneMin.x + avail.x, paneMin.y + avail.y);
    auto* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(paneMin, paneMax, IM_COL32(12, 12, 14, 255));
    // The image fills the pane, but for a size a script fixed: then it fits, its aspect kept.
    auto imageMin = paneMin;
    auto imageSize = avail;
    if (shown && texture != ImTextureID_Invalid) {
        if (fixedWidth > 0) {
            auto fitted = fitImage(paneMin, avail, (float) shown->width / scale.x, (float) shown->height / scale.y);
            imageMin = fitted.first;
            imageSize = fitted.second;
        }
        // A view that stopped leaves its last frame, dimmed.
        auto tint = alive ? IM_COL32_WHITE : IM_COL32(110, 110, 110, 255);
        auto imageMax = ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y);
        drawList->AddImage(texture, imageMin, imageMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint);
    }
    drawList->AddRect(ImVec2(imageMin.x - 1.0f, imageMin.y - 1.0f), ImVec2(imageMin.x + imageSize.x + 1.0f, imageMin.y + imageSize.y + 1.0f), alive ? hostedViewAccent : IM_COL32(90, 90, 90, 255), 0.0f, 0, 2.0f);
    bool hovered = ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect(imageMin, ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y));
    if (!alive || !shown) {
        const char* line = alive || process->wanted() ? "Starting the view..." : "The view is not running. Reconnect starts a new one.";
        auto size = ImGui::CalcTextSize(line);
        drawList->AddText(ImVec2(paneMin.x + (avail.x - size.x) * 0.5f, paneMin.y + (avail.y - size.y) * 0.5f), IM_COL32(220, 220, 220, 255), line);
    }
    // Over the image, the mouse cursor is the one the view's ImGui asks for (a window's edge, a text field).
    if (running() && hovered && shown && shown->cursor > ImGuiMouseCursor_Arrow && shown->cursor < ImGuiMouseCursor_COUNT) {
        ImGui::SetMouseCursor((ImGuiMouseCursor) shown->cursor);
    }
    forwardInput(appShell, imageMin, imageSize, hovered, focused);
}
