#include "appshell.h"

#include "log.h"
#include "profile.h"
#include "uistyle.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <cctype>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <print>

namespace appshell {

auto takeShellFlag(std::string_view arg, ShellOptions& options) -> std::expected<bool, std::string> {
    auto value = [&](std::string_view flag) {
        return std::string(arg.substr(flag.size()));
    };
    if (arg.starts_with("--frames=")) {
        auto text = arg.substr(std::string_view("--frames=").size());
        auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), options.frames);
        if (error != std::errc() || ptr != text.data() + text.size() || options.frames < 1) {
            return std::unexpected("--frames needs a positive number");
        }
        return true;
    }
    if (arg.starts_with("--screenshot=")) {
        options.screenshot = value("--screenshot=");
        return true;
    }
    if (arg.starts_with("--script=")) {
        options.script = value("--script=");
        return true;
    }
    if (arg.starts_with("--layout=")) {
        options.layoutFile = value("--layout=");
        return true;
    }
    return false;
}

auto Tool::clockRuns() const -> bool {
    return true;
}

auto Tool::wantsFrame() const -> bool {
    return false;
}

auto Shell::createTexture(uint32_t width, uint32_t height) -> ImTextureID {
    return activeBackend != nullptr ? activeBackend->createTexture(width, height) : ImTextureID_Invalid;
}

auto Shell::updateTexture(ImTextureID texture, const void* pixels, uint32_t pitch) -> bool {
    return activeBackend != nullptr && activeBackend->updateTexture(texture, pixels, pitch);
}

auto Shell::destroyTexture(ImTextureID texture) -> void {
    if (activeBackend != nullptr) {
        activeBackend->destroyTexture(texture);
    }
}

auto beginMainWindow(const char* name) -> void {
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoDocking;
    uistyle::beginWindow(name, nullptr, flags);
}

auto drawHistoryArrows(History& history) -> void {
    auto backName = history.backName();
    auto forwardName = history.forwardName();
    ImGui::BeginDisabled(backName.empty());
    bool goingBack = ImGui::ArrowButton("##back", ImGuiDir_Left);
    ImGui::EndDisabled();
    if (!backName.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Back to %s (Alt+Left)", backName.c_str());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(forwardName.empty());
    bool goingForward = ImGui::ArrowButton("##forward", ImGuiDir_Right);
    ImGui::EndDisabled();
    if (!forwardName.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Forward to %s (Alt+Right)", forwardName.c_str());
    }
    auto& io = ImGui::GetIO();
    bool typing = io.WantTextInput;
    goingBack = goingBack || ImGui::IsMouseClicked(3) || (!typing && io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow));
    goingForward = goingForward || ImGui::IsMouseClicked(4) || (!typing && io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow));
    if (goingBack) {
        history.back();
    } else if (goingForward) {
        history.forward();
    }
}

Shell::Shell(ShellOptions options) : opts(std::move(options)) {
    layout = opts.layoutFile;
    if (layout.empty() && !scripted()) {
        layout = opts.defaultLayoutFile;
    }
}

Shell::~Shell() = default;

auto Shell::scripted() const -> bool {
    return !opts.script.empty() || opts.frames > 0;
}

auto Shell::runCommand(const std::string& name, const std::string& args) -> void {
    consoleCommands.run(rpcRegistry, name, args);
}

auto Shell::requestScreenshot(std::string path, RpcResponder responder) -> void {
    screenshots.push_back({.path = std::move(path), .responder = std::move(responder)});
}

auto Shell::displayRate() const -> float {
    if (activeWindow == nullptr) {
        return 0.0f;
    }
    auto display = SDL_GetDisplayForWindow(activeWindow);
    if (display == 0) {
        return 0.0f;
    }
    const auto* mode = SDL_GetCurrentDisplayMode(display);
    if (mode == nullptr) {
        return 0.0f;
    }
    return mode->refresh_rate;
}

auto Shell::run(Tool& tool, std::unique_ptr<WindowBackend> backend) -> int {
    const auto& name = opts.name;
    if (!opts.script.empty()) {
        std::string error;
        if (!script.loadFile(opts.script.c_str(), error)) {
            std::println(stderr, "ngen-{}: --script: {}", name, error);
            return 3;
        }
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("Engine", "WindowFailed", name).text(std::format("SDL_Init: {}", SDL_GetError()));
        return 1;
    }
    auto title = std::format("ngen-{}", name);
    auto* window = SDL_CreateWindow(title.c_str(), opts.width, opts.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        LOG_ERROR("Engine", "WindowFailed", name).text(std::format("SDL_CreateWindow: {}", SDL_GetError()));
        SDL_Quit();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (opts.docking) {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    }
    // Without a layout file, nothing is read or written: no imgui.ini in the working directory.
    io.IniFilename = nullptr;
    if (!layout.empty()) {
        std::error_code ec;
        auto folder = std::filesystem::path(layout).parent_path();
        if (!folder.empty()) {
            std::filesystem::create_directories(folder, ec);
        }
        io.IniFilename = layout.c_str();
    }
    uistyle::apply();
    auto started = backend->start(window);
    if (!started) {
        LOG_ERROR("Engine", "WindowFailed", name).text(started.error());
        ImGui::DestroyContext();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    activeBackend = backend.get();
    activeWindow = window;
    int pixelWidth = 0;
    int pixelHeight = 0;
    SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight);
    LOG_EVENT("Engine", "WindowCreated", name)
        .text(std::format("window created: {}x{} pixels, SDL video driver {}", pixelWidth, pixelHeight, SDL_GetCurrentVideoDriver()));

    registerRpcBuiltins(rpcRegistry, name);
    registerShellCommands();
    tool.start(*this);
    // Which panes are open is kept in the layout file beside Dear ImGui's windows, in the tool's own section: [NgenCode][Panes].
    if (!layout.empty() && !paneSet.empty()) {
        auto section = std::format("Ngen{}", name);
        section[4] = (char) std::toupper((unsigned char) section[4]);
        paneSet.keepInLayoutFile(section);
    }
    registerRpcRecords(rpcRegistry, rpcRecords);
    // A scripted run isn't paced: its frames are its clock. A call queued while the shell idles wakes it.
    pacing.start(!scripted());
    endpoint.setOnQueued([this] {
        pacing.wakeForCalls();
    });
#ifdef NGEN_INTROSPECTION
    endpoint.start(&rpcRegistry, name, "ngen");
#endif

    int status = 0;
    bool quit = false;
    bool ready = false;
    std::vector<SessionCommand> due;
    LOG_EVENT("Engine", "MainLoopStarted", name).text(std::format("main loop started, {:.0f} ms after start", logging::msSinceStart()));
    auto frameStart = std::chrono::steady_clock::now();
    while (!quit) {
        // Waits while nothing holds the shell active, answering the calls that come meanwhile.
        pacing.waitForFrame([this] {
            auto drained = endpoint.drainWoken();
            return ShellDrained{.calls = drained.calls, .changes = drained.changes, .left = drained.left};
        });
        // The frame's steps are profiler zones (a tool's own inside them), so where a tool's time goes can be read while it runs.
        PROFILE_FRAME_MARK();
        SDL_Event event;
        events.clear();
        while (SDL_PollEvent(&event)) {
            if (pacing.isWake(event.type)) {
                continue;
            }
            pacing.hold(ShellReason::Input);
            ImGui_ImplSDL3_ProcessEvent(&event);
            events.push_back(event);
            if (event.type == SDL_EVENT_QUIT) {
                quit = true;
            }
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) {
                quit = true;
            }
        }
        {
            PROFILE_ZONE("ShellCalls", Io);
            auto drained = endpoint.drain();
            if (drained.changes > 0) {
                pacing.hold(ShellReason::Call);
            }
            // Calls left by the drain's budget: their wakes were taken with this frame's events, so the next wait is woken for them.
            if (drained.left > 0) {
                pacing.wakeForCalls();
            }
        }
        auto state = tool.update(*this);
        if (tool.wantsFrame()) {
            pacing.hold(ShellReason::Tool);
        }
        ready = state == ToolState::Ready;
        toolReady = ready;
        clockRunning = ready && tool.clockRuns();
        SDL_GetWindowSizeInPixels(window, &windowWidth, &windowHeight);
        auto windowFlags = SDL_GetWindowFlags(window);
        windowFocused = SDL_GetKeyboardFocus() == window;
        windowMinimized = (windowFlags & SDL_WINDOW_MINIMIZED) != 0;
        windowOccluded = (windowFlags & SDL_WINDOW_OCCLUDED) != 0;
        // A tool that cannot start: the window stays for a person; a scripted run stops.
        if (state == ToolState::Failed && scripted()) {
            status = 1;
            quit = true;
        }

        // The script's clock starts when the tool is ready, so frame numbers mean the same on any machine.
        if (ready) {
            due.clear();
            script.takeDue(readyFrame, due);
            for (const auto& command : due) {
                if (command.name == "quit") {
                    quit = true;
                    continue;
                }
                runCommand(command.name, command.args);
            }
        }

        {
            PROFILE_ZONE("ShellNewFrame", Ui);
            backend->beginFrame();
            ImGui::NewFrame();
        }
        tool.draw(*this);
        paneSet.endFrame();
        // A text field's cursor blinks, and a held button drags or repeats: both want frames though no event comes.
        if (io.WantTextInput) {
            pacing.hold(ShellReason::Typing);
        }
        if (ImGui::IsAnyMouseDown()) {
            pacing.hold(ShellReason::Input);
        }
        {
            PROFILE_ZONE("ImGuiRender", Ui);
            ImGui::Render();
        }
        {
            PROFILE_ZONE("ShellRender", Ui);
            backend->render();
        }

        // The last frame: --frames counted, or the run ends after it (the script's quit, the window closed, a tool's Quit, a tool that
        // failed), so --screenshot is written with or without --frames.
        bool last = (ready && opts.frames > 0 && readyFrame + 1 >= opts.frames) || quit || quitRequested;
        if (last && !opts.screenshot.empty()) {
            requestScreenshot(opts.screenshot);
        }
        for (auto& screenshot : screenshots) {
            const auto& path = screenshot.path;
            auto written = backend->writeScreenshot(path);
            if (written) {
                LOG_EVENT("Engine", "ScreenshotWritten", path).text(std::format("screenshot written: {}", path));
                if (screenshot.responder.valid()) {
                    screenshot.responder.respond(rpc::Json{{"path", path}});
                }
            } else {
                // The backend's error names the file.
                LOG_ERROR("Engine", "ScreenshotFailed", path).text(written.error());
                if (screenshot.responder.valid()) {
                    screenshot.responder.fail(rpc::appError, written.error());
                }
                status = 1;
            }
        }
        screenshots.clear();
        {
            // Waits for the display's refresh while vsync holds it: a Wait zone, not the tool's work.
            PROFILE_ZONE("ShellPresent", Wait);
            backend->present();
        }
        if (quitRequested) {
            quit = true;
        }
        if (ready && tool.clockRuns()) {
            readyFrame++;
        }
        if (last) {
            quit = true;
        }
        framesDrawn++;
        auto now = std::chrono::steady_clock::now();
        frameMs = std::chrono::duration<double, std::milli>(now - frameStart).count();
        frameStart = now;
    }
    // The layout is written while the tool, which its settings handlers read, is alive; not again when the context goes.
    if (io.IniFilename != nullptr) {
        size_t bytes = 0;
        const char* settings = ImGui::SaveIniSettingsToMemory(&bytes);
        std::ofstream file(io.IniFilename, std::ios::binary | std::ios::trunc);
        file.write(settings, (std::streamsize) bytes);
        file.close();
        if (file) {
            LOG_EVENT("Engine", "LayoutSaved", layout).text(std::format("layout saved to {}", layout));
        } else {
            LOG_ERROR("Engine", "LayoutSaveFailed", layout).text(std::format("cannot write the layout to {}", layout));
        }
        io.IniFilename = nullptr;
    }
    endpoint.finishLog(std::chrono::seconds(1));
    endpoint.stop();

    backend->stop();
    activeBackend = nullptr;
    activeWindow = nullptr;
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return status;
}

} // namespace appshell
