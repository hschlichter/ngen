// ngen-code: ngen's code as one graph on a canvas you drag and zoom (src/code/README.md). The build's targets are its foundation
// (`ngen-build --dump-targets`), libclang indexes every unit, and one layout places targets, files and symbols.
//
//   ngen-code [--frames=N] [--screenshot=PATH] [--script=PATH] [--select=NAME]
//       the window; --script lines run console commands at frames counted from when the index is ready, --frames stops after N such
//       frames, --screenshot writes the last frame as a PNG, --select selects a node once the index is ready
//   ngen-code index | find <text> | node <name> | edges <name> <kind> in|out | source <name> | layout   [--json]
//       the command line, for agents and scripts: indexes, answers, exits (no window)
//
// Both take --targets=FILE (a file `ngen-build --dump-targets` wrote, read instead of running the build), --only=TEXT (index only the
// units whose path contains the text), --fresh (parse every unit past the index cache, and store them again) and --no-cache (neither
// read nor write .ngen-code/). The variant is the binary's own: _out/<platform>/<config>/ngen-code.

#include "codecommands.h"
#include "codeproject.h"
#include "codewindow.h"
#include "consolecommands.h"
#include "jobsystem.h"
#include "log.h"
#include "profile.h"
#include "rpcendpoint.h"
#include "rpcregistry.h"
#include "selectionhistory.h"
#include "sessionscript.h"
#include "spawner.h"
#include "uistyle.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <charconv>
#include <cstdio>
#include <filesystem>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {

struct Options {
    IndexOptions index;
    std::vector<std::string> query;
    bool json = false;
    int frames = 0;
    std::string screenshot;
    std::string script;
    std::string select;
};

auto flagValue(std::string_view arg, std::string_view flag) -> std::string {
    return std::string(arg.substr(flag.size()));
}

auto parseOptions(int argc, char** argv) -> std::expected<Options, std::string> {
    Options options;
    // The variant this binary was built for: its directory is _out/<platform>/<config>/.
    std::error_code ec;
    auto exe = std::filesystem::canonical("/proc/self/exe", ec);
    if (!ec) {
        options.index.config = exe.parent_path().filename().string();
        options.index.platform = exe.parent_path().parent_path().filename().string();
    }
    for (int i = 1; i < argc; i++) {
        std::string_view arg = argv[i];
        if (arg == "--fresh") {
            options.index.fresh = true;
        } else if (arg == "--no-cache") {
            options.index.cacheFolder.clear();
        } else if (arg == "--json") {
            options.json = true;
        } else if (arg.starts_with("--targets=")) {
            options.index.targetsFile = flagValue(arg, "--targets=");
        } else if (arg.starts_with("--only=")) {
            options.index.only = flagValue(arg, "--only=");
        } else if (arg.starts_with("--platform=")) {
            options.index.platform = flagValue(arg, "--platform=");
        } else if (arg.starts_with("--config=")) {
            options.index.config = flagValue(arg, "--config=");
        } else if (arg.starts_with("--frames=")) {
            auto value = arg.substr(std::string_view("--frames=").size());
            auto [ptr, error] = std::from_chars(value.data(), value.data() + value.size(), options.frames);
            if (error != std::errc() || ptr != value.data() + value.size() || options.frames < 1) {
                return std::unexpected("--frames needs a positive number");
            }
        } else if (arg.starts_with("--screenshot=")) {
            options.screenshot = flagValue(arg, "--screenshot=");
        } else if (arg.starts_with("--script=")) {
            options.script = flagValue(arg, "--script=");
        } else if (arg.starts_with("--select=")) {
            options.select = flagValue(arg, "--select=");
        } else if (arg.starts_with("--")) {
            return std::unexpected(std::format("unknown argument '{}'", arg));
        } else {
            options.query.emplace_back(arg);
        }
    }
    return options;
}

// The renderer's current frame as an RGBA PNG.
auto writeScreenshot(SDL_Renderer* renderer, const std::string& path) -> bool {
    auto* surface = SDL_RenderReadPixels(renderer, nullptr);
    if (surface == nullptr) {
        return false;
    }
    auto* rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_ABGR8888);
    SDL_DestroySurface(surface);
    if (rgba == nullptr) {
        return false;
    }
    bool written = stbi_write_png(path.c_str(), rgba->w, rgba->h, 4, rgba->pixels, rgba->pitch) != 0;
    SDL_DestroySurface(rgba);
    return written;
}

auto runQuery(const Options& options) -> int {
    // The answer is the only thing on stdout: while indexing, the log's console lines (info on stdout) go to stderr.
    std::fflush(stdout);
    int answer = dup(STDOUT_FILENO);
    dup2(STDERR_FILENO, STDOUT_FILENO);
    auto model = buildCodeModel(options.index);
    std::fflush(stdout);
    dup2(answer, STDOUT_FILENO);
    close(answer);
    if (!model) {
        std::println(stderr, "ngen-code: {}", model.error());
        return 1;
    }
    return runCodeQuery(**model, options.query, options.json);
}

auto runWindow(const Options& options) -> int {
    SessionScript script;
    if (!options.script.empty()) {
        std::string error;
        if (!script.loadFile(options.script.c_str(), error)) {
            std::println(stderr, "ngen-code: --script: {}", error);
            return 3;
        }
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("Engine", "WindowFailed", "code").text(std::format("SDL_Init: {}", SDL_GetError()));
        return 1;
    }
    auto* window = SDL_CreateWindow("ngen-code", 1600, 960, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        LOG_ERROR("Engine", "WindowFailed", "code").text(std::format("SDL_CreateWindow: {}", SDL_GetError()));
        SDL_Quit();
        return 1;
    }
    auto* renderer = SDL_CreateRenderer(window, nullptr);
    if (renderer == nullptr) {
        LOG_ERROR("Engine", "WindowFailed", "code").text(std::format("SDL_CreateRenderer: {}", SDL_GetError()));
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    int pixelWidth = 0;
    int pixelHeight = 0;
    SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight);
    LOG_EVENT("Engine", "WindowCreated", "code")
        .text(std::format("window created: {}x{} pixels, SDL video driver {}", pixelWidth, pixelHeight, SDL_GetCurrentVideoDriver()));

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    // The panes' layout is built at start-up, not kept between runs.
    io.IniFilename = nullptr;
    uistyle::apply();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    int status = 0;
    {
        CodeProject project(options.index);
        CanvasState canvas;
        CodeWindow codeWindow;
        RpcRegistry registry;
        registerRpcBuiltins(registry, "code");
        ConsoleCommands console;
        RpcRecords records;
        registerCodeCommands(registry, console, records, project, canvas);
        registerRpcRecords(registry, records);
        RpcEndpoint endpoint;
#ifdef NGEN_INTROSPECTION
        endpoint.start(&registry, "code", "ngen");
#endif
        project.reindex();

        bool quit = false;
        bool ready = false;
        uint64_t readyFrame = 0;
        std::vector<SessionCommand> due;
        LOG_EVENT("Engine", "MainLoopStarted", "code").text(std::format("main loop started, {:.0f} ms after start", logging::msSinceStart()));
        while (!quit) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                ImGui_ImplSDL3_ProcessEvent(&event);
                if (event.type == SDL_EVENT_QUIT) {
                    quit = true;
                }
                if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) {
                    quit = true;
                }
            }
            endpoint.drain();
            if (project.poll() && !ready) {
                ready = true;
                if (!options.select.empty()) {
                    console.run(registry, "select", options.select);
                }
            }
            if (!ready && !project.indexing() && !project.lastError().empty()) {
                // The first index failed: nothing to show. The window stays for a person; a scripted run stops.
                if (options.frames > 0 || !options.script.empty()) {
                    status = 1;
                    quit = true;
                }
            }

            // The script's clock starts when the index is ready, so frame numbers mean the same on any machine.
            if (ready) {
                due.clear();
                script.takeDue(readyFrame, due);
                for (const auto& command : due) {
                    if (command.name == "quit") {
                        quit = true;
                        continue;
                    }
                    console.run(registry, command.name, command.args);
                }
            }

            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            codeWindow.draw(project, canvas);
            noteSelection(canvas);
            ImGui::Render();
            SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
            SDL_SetRenderDrawColor(renderer, 20, 20, 24, 255);
            SDL_RenderClear(renderer);
            ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);

            bool last = ready && options.frames > 0 && readyFrame + 1 >= (uint64_t) options.frames;
            std::vector<std::string> shots;
            if (!canvas.screenshotPath.empty()) {
                shots.push_back(canvas.screenshotPath);
                canvas.screenshotPath.clear();
            }
            if (last && !options.screenshot.empty()) {
                shots.push_back(options.screenshot);
            }
            for (const auto& path : shots) {
                if (writeScreenshot(renderer, path)) {
                    LOG_EVENT("Engine", "ScreenshotWritten", path).text(std::format("screenshot written: {}", path));
                } else {
                    LOG_ERROR("Engine", "ScreenshotFailed", path).text(std::format("cannot write {}: {}", path, SDL_GetError()));
                    status = 1;
                }
            }
            SDL_RenderPresent(renderer);
            if (ready) {
                readyFrame++;
            }
            if (last) {
                quit = true;
            }
        }
        endpoint.finishLog(std::chrono::seconds(1));
        endpoint.stop();
    }

    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return status;
}

} // namespace

auto main(int argc, char** argv) -> int {
    // Before any thread or GPU device exists: the commands the index runs (ngen-build) are forked from the spawner, not from this process.
    startSpawner();
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    auto options = parseOptions(argc, argv);
    if (!options) {
        std::println(stderr, "ngen-code: {}", options.error());
        return 3;
    }
    JobSystem::init();
    int status = 0;
    if (!options->query.empty()) {
        status = runQuery(*options);
    } else {
        LOG_EVENT("Engine", "ProcessStarted", "code").text(std::format("ngen-code started, pid {}", getpid())).field("pid", (int64_t) getpid());
        status = runWindow(*options);
    }
    JobSystem::shutdown();
    return status;
}
