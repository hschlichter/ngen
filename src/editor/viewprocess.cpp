#include "viewprocess.h"

#include "editorviews.h"
#include "log.h"
#include "rpcdiscovery.h"

#include <nlohmann/json.hpp>

#include <SDL3/SDL_video.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>

namespace {

// The file's last line that has text, without its time stamp.
auto lastLine(const std::string& path) -> std::string {
    std::ifstream in(path);
    std::string line;
    std::string last;
    while (std::getline(in, line)) {
        if (line.find_first_not_of(" \t") != std::string::npos) {
            last = line;
        }
    }
    // "21:54:23.989  text": the view's log lines start with the time.
    if (last.size() > 14 && last[2] == ':' && last[12] == ' ') {
        last = last.substr(14);
    }
    return last;
}

// The largest frame the pane can ask for: the largest display, in pixels. The frames' memory is sized for it; its pages are only allocated
// as frames are written.
auto largestDisplay() -> std::array<uint32_t, 2> {
    uint32_t width = 3840;
    uint32_t height = 2160;
    int count = 0;
    auto* displays = SDL_GetDisplays(&count);
    for (int i = 0; displays != nullptr && i < count; i++) {
        const auto* mode = SDL_GetDesktopDisplayMode(displays[i]);
        if (mode == nullptr) {
            continue;
        }
        auto density = std::max(mode->pixel_density, 1.0f);
        width = std::max(width, (uint32_t) ((float) mode->w * density));
        height = std::max(height, (uint32_t) ((float) mode->h * density));
    }
    SDL_free(displays);
    return {width, height};
}

} // namespace

auto stateName(ViewProcess::State state) -> const char* {
    switch (state) {
        case ViewProcess::State::Stopped:
            return "Stopped";
        case ViewProcess::State::Starting:
            return "Starting";
        case ViewProcess::State::Running:
            return "Running";
    }
    return "Stopped";
}

ViewProcess::ViewProcess(Options options) : opts(std::move(options)) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(opts.viewLog).parent_path(), ec);
}

ViewProcess::~ViewProcess() = default;

auto ViewProcess::frames() -> sharedframes::Reader* {
    return shared ? &shared->reader : nullptr;
}

auto ViewProcess::framesBytes() const -> size_t {
    return shared ? shared->memory.bytes() : 0;
}

auto ViewProcess::framesMax() const -> std::array<uint32_t, 2> {
    if (!shared) {
        return {0, 0};
    }
    return {shared->memory.header().maxWidth, shared->memory.header().maxHeight};
}

auto ViewProcess::ended(const std::string& reason) -> void {
    bool failed = !reason.starts_with("exit 0");
    if (failed) {
        LOG_WARNING("Editor", "ViewStopped", "viewprocess").text(std::format("the view (pid {}) ended: {}", view.pid(), reason)).field("pid", (int64_t) view.pid()).field("reason", reason);
    } else {
        LOG_EVENT("Editor", "ViewStopped", "viewprocess").text(std::format("the view (pid {}) ended: {}", view.pid(), reason)).field("pid", (int64_t) view.pid()).field("reason", reason);
    }
    // A view that never attached says why in its output.
    if (current == State::Starting) {
        output = lastLine(opts.viewLog);
    }
    exit = reason;
    current = State::Stopped;
    // A view that ended by itself stays ended: its last frame shows, dimmed, until Reconnect.
    wantView = false;
}

auto ViewProcess::findEndpoint(EditorViews& views) -> void {
    if (views.connected(view.pid())) {
        return;
    }
    auto now = std::chrono::steady_clock::now();
    if (now - lastLook < std::chrono::milliseconds(100)) {
        return;
    }
    lastLook = now;
    for (const auto& endpoint : listRpcEndpoints()) {
        if (endpoint.kind != "view" || endpoint.pid != view.pid()) {
            continue;
        }
        if (auto failed = views.connect(endpoint.pid, endpoint.port)) {
            error = *failed;
        }
        return;
    }
}

auto ViewProcess::update(EditorViews& views, const std::string& scene, uint64_t opened, const std::optional<std::string>& camera) -> void {
    auto now = std::chrono::steady_clock::now();
    std::erase_if(stopping, [&](Stopping& old) {
        if (old.process.poll()) {
            return true;
        }
        if (now > old.killAt) {
            LOG_WARNING("Editor", "ViewKilled", "viewprocess").text(std::format("the view (pid {}) didn't quit when asked; killed", old.process.pid())).field("pid", (int64_t) old.process.pid());
            old.process.kill();
            old.killAt = now + std::chrono::hours(1);
        }
        return false;
    });
    if (current != State::Stopped) {
        if (auto reason = view.poll()) {
            ended(*reason);
        }
    }
    if (current == State::Starting) {
        findEndpoint(views);
    }
    if (current == State::Starting && views.attached(view.pid())) {
        current = State::Running;
        LOG_EVENT("Editor", "HostedViewAttached", "viewprocess").text(std::format("the hosted view (pid {}) is connected and subscribed to", view.pid())).field("pid", (int64_t) view.pid());
    }
    if (opened != editorOpened) {
        open(views, scene, opened, std::string(), nullptr);
    }
    if (wantView && current == State::Stopped) {
        spawn(camera);
    }
}

auto ViewProcess::open(EditorViews& views, const std::string& scene, uint64_t opened, const std::string& camera, Answer answered) -> void {
    editorScene = scene;
    editorOpened = opened;
    viewScene = scene;
    // The running view opens it in place of its own; a view not attached yet can't be asked, and starts again with it.
    if (current == State::Running) {
        auto method = viewScene.empty() ? std::string("view.scene.close") : std::string("view.scene.open");
        auto params = rpc::Json::object();
        if (!viewScene.empty()) {
            params["scene"] = viewScene;
        }
        if (!viewScene.empty() && !camera.empty()) {
            params["camera"] = camera;
        }
        auto pid = view.pid();
        auto sent = views.request(pid, method, params, [pid, method, answered](const rpc::Json& result, const std::string& failed) {
            if (!failed.empty()) {
                LOG_WARNING("Editor", "ViewCallFailed", method).text(std::format("view pid {}: {} failed: {}", pid, method, failed)).field("pid", (int64_t) pid);
            }
            if (answered) {
                answered(result, failed);
            }
        });
        if (sent) {
            LOG_EVENT("Editor", "ViewSceneOpenAsked", "viewprocess")
                .text(std::format("asked the view (pid {}) to open {}{}", pid, viewScene.empty() ? std::string("the empty scene") : viewScene, camera.empty() ? std::string() : std::format(" at {}", camera)))
                .field("pid", (int64_t) pid)
                .field("scene", viewScene)
                .field("camera", camera);
            return;
        }
        restart(views);
    } else if (current == State::Starting) {
        restart(views);
    }
    if (answered) {
        answered(nullptr, "the view isn't running: it starts with the scene");
    }
}

auto ViewProcess::forgetScene() -> void {
    viewScene.clear();
}

auto ViewProcess::restart(EditorViews& views) -> void {
    viewScene = editorScene;
    error.clear();
    wantView = true;
    if (current == State::Stopped) {
        return;
    }
    stopRunning(views, std::string(restartReason));
}

auto ViewProcess::stop(EditorViews& views) -> void {
    wantView = false;
    if (current == State::Stopped) {
        return;
    }
    stopRunning(views, std::string(disconnectedReason));
}

auto ViewProcess::stopRunning(EditorViews& views, const std::string& reason) -> void {
    // The view quits by its own hand when asked; before the editor connected to it, it can't be asked.
    if (!views.call(view.pid(), "view.quit", rpc::Json::object())) {
        view.terminate();
    }
    LOG_EVENT("Editor", "ViewStopRequested", "viewprocess").text(std::format("asked the view (pid {}) to quit", view.pid())).field("pid", (int64_t) view.pid());
    stopping.push_back({.process = std::move(view), .killAt = std::chrono::steady_clock::now() + std::chrono::seconds(2)});
    view = ChildProcess();
    current = State::Stopped;
    exit = reason;
}

auto ViewProcess::spawn(const std::optional<std::string>& camera) -> void {
    wantView = false;
    auto largest = largestDisplay();
    auto memory = sharedframes::Memory::create(largest[0], largest[1]);
    if (!memory) {
        error = std::format("cannot make the frames the view shares: {}", memory.error());
        LOG_ERROR("Editor", "ViewStartFailed", "viewprocess").text(error);
        return;
    }
    constexpr int passAs = 3;
    std::vector<std::string> args;
    if (!viewScene.empty()) {
        args.push_back(viewScene);
    }
    args.push_back(std::format("--host={}", passAs));
    if (camera) {
        args.push_back(std::format("--camera={}", *camera));
    }
    args.insert(args.end(), opts.viewArgs.begin(), opts.viewArgs.end());
    auto started = view.start({.binary = opts.viewBinary, .args = args, .logPath = opts.viewLog, .passFd = memory->fd(), .passAs = passAs});
    if (!started) {
        error = started.error();
        LOG_ERROR("Editor", "ViewStartFailed", "viewprocess").text(error);
        return;
    }
    shared = std::make_unique<Frames>(std::move(*memory));
    generation++;
    current = State::Starting;
    exit.clear();
    output.clear();
    startCount++;
    LOG_EVENT("Editor", "ViewStarted", "viewprocess")
        .text(std::format("started the view, pid {}, frames up to {}x{}, its output in {}", view.pid(), largest[0], largest[1], opts.viewLog))
        .field("pid", (int64_t) view.pid())
        .field("log", opts.viewLog);
}
