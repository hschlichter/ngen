#include "assetclient.h"
#include "assetid.h"
#include "consolecommands.h"
#include "framepacing.h"
#include "gizmorender.h"
#include "ground.h"
#include "hostedview.h"
#include "imguibackendvulkan.h"
#include "jobsystem.h"
#include "log.h"
#include "profile.h"
#include "rendercvars.h"
#include "renderdoccapture.h"
#include "renderer.h"
#include "renderthread.h"
#include "rendertools.h"
#include "rhidevicevulkan.h"
#include "rpcendpoint.h"
#include "rpcregistry.h"
#include "sessionscript.h"
#include "stallwatch.h"
#include "toolcommands.h"
#include "toolshooks.h"
#include "uicommands.h"
#include "uihooks.h"
#include "uirender.h"
#include "uistyle.h"
#include "viewcommands.h"
#include "viewdumps.h"
#include "viewframe.h"
#include "viewhooks.h"
#include "viewscene.h"
#include "viewui.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <glm/glm.hpp>
#include <imgui.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

// Build the RhiWindow contract from an SDL window. This is the only place where the
// window layer (SDL) and the graphics backend meet; the RHI itself never sees SDL.
static auto makeRhiWindowSdl(SDL_Window* window) -> RhiWindow {
    RhiWindow rhiWindow;

    uint32_t extensionCount = 0;
    const auto* const* extensions = SDL_Vulkan_GetInstanceExtensions(&extensionCount);
    rhiWindow.instanceExtensions.assign(extensions, extensions + extensionCount);

    rhiWindow.createSurface = [window](void* nativeInstance, void** nativeSurface) -> bool {
        auto instance = (VkInstance) nativeInstance;
        auto* surface = (VkSurfaceKHR*) nativeSurface;
        if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, surface)) {
            LOG_ERROR("Engine", "SurfaceCreateFailed", "window").text(std::format("SDL_Vulkan_CreateSurface failed: {}", SDL_GetError()));
            return false;
        }
        return true;
    };

    return rhiWindow;
}

namespace {

// The window layer's input, as the view's controls take it: the right button held for mouse look, the keys as a camera move, Left Alt held
// for orbiting, and the window's size as the log last reported it.
struct WindowInput {
    int loggedWidth = 0;
    int loggedHeight = 0;
    bool mouseLook = false;
    CameraMove move;
    bool orbitHeld = false;
    // With no window SDL keeps no keyboard or mouse state, so the view keeps it from the events (a hosted view's come from the editor).
    std::array<bool, SDL_SCANCODE_COUNT> keysHeld = {};
    glm::vec2 mouse = {0.0f, 0.0f};
};

// SDL's events this frame (a hosted view's are the editor's): quitting and resizing; then the hooks (the UI's ImGui and shortcuts, the tools'
// gizmos and keys), which may take an event; then the view's controls. Z deselects, R selects the parent, F frames the selection, G toggles
// following the ground, Left Alt starts orbiting, the right button looks, the wheel sets the fly speed, a left click picks. Then the keys
// held, as a camera move. With no window, points are pixels.
auto pollInput(SDL_Window* window, ViewFrame& frame, ViewHooks& hooks, WindowInput& input, FramePacing& pacing) -> void {
    static const uint32_t pollZoneId = profile::registerSourceLocation("PollEvents", profile::Group::Frame);
    profile::beginZone(pollZoneId);
    uint64_t polledEvents = 0;
    // A framebuffer pixel from a point in the window (they differ on high-density displays).
    auto toPixel = [&](float pointX, float pointY) -> glm::uvec2 {
        int pointsW = (int) frame.width;
        int pointsH = (int) frame.height;
        if (window != nullptr) {
            SDL_GetWindowSize(window, &pointsW, &pointsH);
        }
        return {(uint32_t) std::max(0.0f, pointX * (float) frame.width / (float) std::max(pointsW, 1)),
                (uint32_t) std::max(0.0f, pointY * (float) frame.height / (float) std::max(pointsH, 1))};
    };
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        // The frame pacing's wakes are its own; the frame is what they woke.
        if (pacing.isWake(ev.type)) {
            continue;
        }
        polledEvents++;
        // Focus and hover are the window's, or the host's pane's (view.host.input's focus, blur, enter and leave); every other event is input.
        if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED || ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            pacing.setFocused(ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
        } else if (ev.type == SDL_EVENT_WINDOW_MOUSE_ENTER || ev.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
            pacing.setHovered(ev.type == SDL_EVENT_WINDOW_MOUSE_ENTER);
        } else {
            pacing.hold(PacingReason::Input);
        }
        if (window == nullptr && (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) && ev.key.scancode < SDL_SCANCODE_COUNT) {
            input.keysHeld[ev.key.scancode] = ev.key.down;
        }
        if (window == nullptr && ev.type == SDL_EVENT_MOUSE_MOTION) {
            input.mouse = {ev.motion.x, ev.motion.y};
        }
        if (ev.type == SDL_EVENT_QUIT) {
            LOG_EVENT("Engine", "QuitRequested", "view").text("quitting");
            frame.quit = true;
        }
        if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            bool sizeChanged = ev.window.data1 != input.loggedWidth || ev.window.data2 != input.loggedHeight;
            if (sizeChanged) {
                input.loggedWidth = ev.window.data1;
                input.loggedHeight = ev.window.data2;
                LOG_EVENT("Engine", "WindowResized", "window")
                    .text(std::format("window resized to {}x{} pixels", ev.window.data1, ev.window.data2))
                    .field("width", ev.window.data1)
                    .field("height", ev.window.data2);
            }
        }
        if (hooks.event(frame, ev)) {
            continue;
        }

        bool plainKey = ev.type == SDL_EVENT_KEY_DOWN && (ev.key.mod & SDL_KMOD_CTRL) == 0 && !ev.key.repeat;
        if (plainKey && ev.key.key == SDLK_Z) {
            frame.deselect();
            continue;
        }
        if (plainKey && ev.key.key == SDLK_R) {
            frame.selectParent();
            continue;
        }
        if (plainKey && ev.key.key == SDLK_F) {
            frame.frameSelected();
            continue;
        }
        if (plainKey && ev.key.key == SDLK_G) {
            viewcvars::follow.set(!viewcvars::follow.get());
            continue;
        }
        if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.scancode == SDL_SCANCODE_LALT && !ev.key.repeat) {
            glm::vec2 point = input.mouse;
            if (window != nullptr) {
                SDL_GetMouseState(&point.x, &point.y);
            }
            frame.startOrbit(toPixel(point.x, point.y));
            continue;
        }

        if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_RIGHT) {
            input.mouseLook = true;
        }
        if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_RIGHT) {
            input.mouseLook = false;
        }
        if (ev.type == SDL_EVENT_MOUSE_MOTION && input.mouseLook) {
            frame.look(ev.motion.xrel, ev.motion.yrel);
        }
        if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
            frame.wheel(ev.wheel.y);
            continue;
        }
        if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
            frame.pick(toPixel(ev.button.x, ev.button.y));
        }
    }
    profile::zoneValue(polledEvents);
    profile::endZone();

    // The keys as a camera move: WASD across, E/Q up and down, Shift fast; none while Ctrl is held, which the shortcuts use.
    const auto* keys = window != nullptr ? SDL_GetKeyboardState(nullptr) : input.keysHeld.data();
    input.move = {};
    if (!keys[SDL_SCANCODE_LCTRL] && !keys[SDL_SCANCODE_RCTRL]) {
        input.move = {
            .forward = (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f),
            .right = (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f),
            .up = (keys[SDL_SCANCODE_E] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_Q] ? 1.0f : 0.0f),
            .fast = keys[SDL_SCANCODE_LSHIFT],
        };
    }
    input.orbitHeld = keys[SDL_SCANCODE_LALT];
    // A key held moves the camera with no new event.
    if (input.move.forward != 0.0f || input.move.right != 0.0f || input.move.up != 0.0f || input.orbitHeld) {
        pacing.hold(PacingReason::Input);
    }
    if (window != nullptr) {
        SDL_GetMouseState(&frame.mouse.x, &frame.mouse.y);
    } else {
        frame.mouse = input.mouse;
    }
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    // Tracy's client, on a background thread (its start-up takes 200 ms): ready to connect to while the view starts.
    profile::startTracy();
    // Flags are parsed first; the rest of argv (the scene) is collected into `positional`.
    std::vector<const char*> positional;
    bool enableValidation = false;
    bool forceRenderDebug = false;
    bool loadRenderDoc = false; // --renderdoc: load librenderdoc.so before the device so frames can be captured // --render-debug: keep the render debug snapshot and draw log on without the window
    bool failOnValidation = false;
    bool screenshotsShowUi = false;
    uint64_t maxFrames = 0;
    // --geometry-limit=<MiB>: the most each geometry pool buffer takes, below the device's limit; meshes past it wait, undrawn.
    bool rpcEnabled = true; // --no-rpc: no endpoint, no discovery file
    // --no-wait-ready: script frames (and --frames, --screenshot) count from start-up instead of from the scene first being ready.
    bool waitForReady = true;
    // --unloaded: the scene opens with no payload loaded (the open policy LoadNone), as usdview --unloaded; view.payload.policy changes it.
    bool unloaded = false;
    SessionScript session;
    std::string sessionError;
    std::string startCamera;
    std::string startFrameTarget;
    // --headless: no window; the view renders into images of its own (RhiDevice::createOffscreenSwapchain), at the window's size.
    bool headless = false;
    // --host=<fd>: the editor that started this view hosts it; the fd is the frames they share. Headless.
    int hostFd = -1;
    // --bookmarks=<file>: where the camera bookmarks are kept; <scene>.cameras.txt by default.
    std::string bookmarksFile;
    auto flagValue = [](std::string_view arg, std::string_view flag) -> std::string {
        return std::string(arg.substr(flag.size()));
    };
    // A flag's whole value as a number; nullopt, said on stderr, when it isn't one.
    auto numberValue = [](std::string_view arg, std::string_view flag) -> std::optional<uint64_t> {
        auto text = arg.substr(flag.size());
        uint64_t value = 0;
        auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc() || end != text.data() + text.size()) {
            std::println(stderr, "ngen-view: {} takes a number, not '{}'", flag, text);
            return std::nullopt;
        }
        return value;
    };
    positional.push_back(argv[0]);
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--renderdoc") {
            loadRenderDoc = true;
        } else if (arg == "--validation") {
            enableValidation = true;
        } else if (arg == "--no-rpc") {
            rpcEnabled = false;
        } else if (arg == "--render-debug") {
            forceRenderDebug = true;
        } else if (arg == "--show-ui") {
            screenshotsShowUi = true;
        } else if (arg == "--no-wait-ready") {
            waitForReady = false;
        } else if (arg == "--unloaded") {
            unloaded = true;
        } else if (arg == "--fail-on-validation") {
            failOnValidation = true;
            enableValidation = true;
        } else if (arg.starts_with("--geometry-limit=")) {
            auto mib = numberValue(arg, "--geometry-limit=");
            if (!mib) {
                return 1;
            }
            (void) rendercvars::geometryLimitMiB.set((int64_t) *mib);
        } else if (arg.starts_with("--frames=")) {
            auto frames = numberValue(arg, "--frames=");
            if (!frames) {
                return 1;
            }
            maxFrames = *frames;
        } else if (arg.starts_with("--camera=")) {
            // A pose, or the path of a camera the scene authors; either before the scene loads, outside the script's clock.
            startCamera = flagValue(arg, "--camera=");
        } else if (arg.starts_with("--camera-frame=")) {
            // What the camera frames while the scene arrives: the scene, or what is drawn at and under a prim.
            startFrameTarget = flagValue(arg, "--camera-frame=");
        } else if (arg.starts_with("--select=")) {
            session.add(0, "select", flagValue(arg, "--select="));
        } else if (arg.starts_with("--view=")) {
            session.add(0, "view", flagValue(arg, "--view="));
        } else if (arg.starts_with("--overlay=")) {
            session.add(0, "overlay", flagValue(arg, "--overlay="));
        } else if (arg.starts_with("--screenshot=")) {
            // Taken on the last frame of --frames, or frame 3 when unbounded; resolved below.
            session.add(UINT64_MAX, "screenshot", flagValue(arg, "--screenshot="));
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg.starts_with("--host=")) {
            auto fd = numberValue(arg, "--host=");
            if (!fd) {
                return 1;
            }
            if (*fd > (uint64_t) std::numeric_limits<int>::max()) {
                std::println(stderr, "ngen-view: --host= takes a file descriptor, not {}", *fd);
                return 1;
            }
            hostFd = (int) *fd;
        } else if (arg.starts_with("--bookmarks=")) {
            bookmarksFile = flagValue(arg, "--bookmarks=");
        } else if (arg.starts_with("--script=")) {
            if (!session.loadFile(flagValue(arg, "--script=").c_str(), sessionError)) {
                std::println(stderr, "--script: {}", sessionError);
                return 1;
            }
        } else {
            positional.push_back(argv[i]);
        }
    }
    {
        // --screenshot without a frame: last frame of --frames, else frame 3 (after the first
        // frames in flight have settled).
        std::vector<SessionCommand> deferred;
        session.takeDue(UINT64_MAX, deferred);
        std::vector<SessionCommand> keep;
        for (auto& c : deferred) {
            if (c.frame == UINT64_MAX) {
                c.frame = maxFrames > 0 ? maxFrames : 3;
            }
            keep.push_back(std::move(c));
        }
        for (auto& c : keep) {
            session.add(c.frame, c.name, c.args);
        }
    }
    LOG_EVENT("Engine", "ProcessStarted", "view")
        .text(std::format("ngen-view started, pid {}", getpid()))
        .field("pid", (int64_t) getpid())
        .field("scene", positional.size() >= 2 ? positional[1] : "");
    if (!session.empty()) {
        LOG_EVENT("Engine", "ScriptLoaded", "view")
            .text(std::format("session script: {} commands, the last at frame {}", session.size(), session.lastFrame()))
            .field("commands", (int64_t) session.size())
            .field("last_frame", (int64_t) session.lastFrame());
    }

    // The frame limiter (src/view/README.md, "Pacing"): before the asset client and the scene, whose threads wake it, so it outlives them.
    FramePacing pacing;

    // Every asset comes streamed from this variant's asset server, running in the same working directory (asset ids are
    // relative to it); the view doesn't start without one. The variant is
    // the directory the binary lives in, _out/<platform>/<config>/. The shader request goes out now and is waited for
    // just before the renderer needs the shaders, so packing overlaps loading the scene. The scene's packs, meshes,
    // materials and textures come through the same client, by asset id.
    AssetClient assetClient;
    std::error_code binError;
    auto binDirectory = std::filesystem::canonical("/proc/self/exe", binError).parent_path();
    {
        auto variant = binDirectory.parent_path().filename().string() + "/" + binDirectory.filename().string();
        auto connected = assetClient.connect(variant, "ngen-view");
        if (!connected) {
            std::println(stderr, "ngen-view: {}", connected.error());
            return 1;
        }
        LOG_EVENT("Engine", "AssetServerConnected", connected->label)
            .text(std::format("asset server {} connected: pid {}, port {}", connected->label, connected->pid, connected->port))
            .field("pid", (int64_t) connected->pid)
            .field("port", (int64_t) connected->port);
    }
    std::string sceneId;
    if (positional.size() >= 2) {
        sceneId = assetIdForPath(positional[1]);
        if (sceneId.empty()) {
            std::println(stderr, "ngen-view: {} is not an asset id; give the scene's path relative to the asset server's directory", positional[1]);
            return 1;
        }
    }

    // A hosted view (src/view/hostedview.h): the frames it shares with the editor that started it. Headless; the editor's 3D View pane shows
    // the frames and gives the input.
    bool hosted = hostFd >= 0;
    if (hosted) {
        headless = true;
    }
    HostedView hostedView;
    if (hosted) {
        auto opened = hostedView.open(hostFd);
        if (!opened) {
            LOG_ERROR("Engine", "HostFramesFailed", "hostedview").text(std::format("--host={}: {}", hostFd, opened.error()));
            return 1;
        }
    }

    // SDL and the window. A headless view has SDL's events and no video: its input (a hosted view's) and SIGTERM's quit come as events.
    SDL_Window* window = nullptr;
    // The size the log last reported; SDL also sends a size event for the size the window starts with.
    int loggedWindowWidth = 2560;
    int loggedWindowHeight = 1440;
    if (!SDL_Init(headless ? SDL_INIT_EVENTS : SDL_INIT_VIDEO)) {
        LOG_ERROR("Engine", "SdlInitFailed", "window").text(std::format("SDL_Init failed: {}", SDL_GetError()));
        return 1;
    }
    if (hosted) {
        auto size = hostedView.size();
        loggedWindowWidth = (int) size.width;
        loggedWindowHeight = (int) size.height;
    }
    if (!headless) {
        auto windowProps = SDL_CreateProperties();
        SDL_SetStringProperty(windowProps, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "ngen");
        SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 2560);
        SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 1440);
        SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_VULKAN_BOOLEAN, 1);
        SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, 1);
        window = SDL_CreateWindowWithProperties(windowProps);
        if (window == nullptr) {
            LOG_ERROR("Engine", "WindowCreateFailed", "window").text(std::format("SDL_CreateWindowWithProperties failed: {}", SDL_GetError()));
            return 1;
        }
        SDL_DestroyProperties(windowProps);
    }
    if (window != nullptr) {
        SDL_GetWindowSizeInPixels(window, &loggedWindowWidth, &loggedWindowHeight);
        const char* driver = SDL_GetCurrentVideoDriver();
        LOG_EVENT("Engine", "WindowCreated", "window")
            .text(std::format("window created: {}x{} pixels, SDL video driver {}", loggedWindowWidth, loggedWindowHeight, driver != nullptr ? driver : "none"))
            .field("width", loggedWindowWidth)
            .field("height", loggedWindowHeight)
            .field("driver", driver != nullptr ? driver : "");
    }

    // Job system
    JobSystem::init();
    LOG_EVENT("Engine", "JobSystemStarted", "jobs").text(std::format("job system: {} workers", JobSystem::workerCount())).field("workers", (int64_t) JobSystem::workerCount());

    // A thread that stays in one profiler zone longer than profile.stall.seconds is reported in the log with the zones it has open.
    profile::startStallWatch();

    // RHI device. The window layer (SDL) hands the backend what it needs through
    // hooks; the RHI never includes SDL.
    // Failure after this point must stop the workers and SDL explicitly: SDL3 turns
    // SIGTERM into a quit event that nobody would poll, and lingering threads keep the
    // process alive.
    auto failAfterInit = [&] -> int {
        profile::stopStallWatch();
        JobSystem::shutdown();
        if (window != nullptr) {
            SDL_DestroyWindow(window);
        }
        SDL_Quit();
        return 1;
    };

    // RenderDoc must hook the graphics API before the device exists.
    RenderDocCapture renderDoc;
    renderDoc.load(loadRenderDoc);

    RhiDeviceVulkan rhiDevice;
    // The device's diagnostics, validation messages among them, go into the log.
    RhiDeviceOptions deviceOptions = {
        .enableValidation = enableValidation,
        .onMessage =
            [](RhiMessageSeverity severity, std::string_view message) {
                switch (severity) {
                    case RhiMessageSeverity::Info:
                        LOG_EVENT("Render", "RhiMessage", "rhi").text(message);
                        break;
                    case RhiMessageSeverity::Warning:
                        LOG_WARNING("Render", "RhiMessage", "rhi").text(message);
                        break;
                    case RhiMessageSeverity::Error:
                        LOG_ERROR("Render", "RhiMessage", "rhi").text(message);
                        break;
                }
            },
    };
    // A headless view's device has no window: it renders into images of its own.
    if (!rhiDevice.init(headless ? RhiWindow{} : makeRhiWindowSdl(window), deviceOptions)) {
        return failAfterInit();
    }

    // Renderer
    RhiExtent2D initialExtent = {.width = (uint32_t) loggedWindowWidth, .height = (uint32_t) loggedWindowHeight};
    ImGuiBackendVulkan imguiBackend(window);
    Renderer renderer;
    // What joins the renderer's frame from outside its core, in order: the instrumentation, the tools' gizmos, the UI (last on the
    // backbuffer). The UI shows the renderer's previews.
    RenderTools renderTools;
    GizmoRender gizmoRender;
    UiRender uiRender(imguiBackend);
    renderer.addExtension(renderTools, "RenderTools");
    renderer.addExtension(gizmoRender, "Gizmos");
    renderer.addExtension(uiRender, "Ui");
    renderer.setPreviewTextures(&imguiBackend);
    // A hosted view's frames, the UI in them, go to the editor.
    if (hosted) {
        renderer.addExtension(hostedView.publisher(), "HostedView");
    }
    renderTools.setValidationEnabled(enableValidation);
    renderTools.setScreenshotsShowUi(screenshotsShowUi);
    StatusBarGatherer statusBar;
    auto rendererInitStart = std::chrono::steady_clock::now();
    // A window's swapchain, or a headless view's images of its own.
    RhiOffscreenSwapchain* offscreen = headless ? rhiDevice.createOffscreenSwapchain(initialExtent) : nullptr;
    RhiSwapchain* swapchain = headless ? offscreen : rhiDevice.createSwapchain(initialExtent);
    if (!renderer.init(&rhiDevice, &assetClient, swapchain)) {
        LOG_ERROR("Render", "RendererInitFailed", "renderer").text("renderer init failed");
        rhiDevice.waitIdle();
        return failAfterInit();
    }
    // The GPU the driver's busy figure is read for (profile::gpuDriverBusyPercent).
    profile::setGpuDevice(rhiDevice.limits().vendorId, rhiDevice.limits().deviceId);
    {
        auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - rendererInitStart).count();
        LOG_EVENT("Render", "RendererInitialized", "renderer").text(std::format("renderer initialized in {:.0f} ms", ms)).field("ms", ms);
    }
    renderer.setGeometryLimit((uint64_t) rendercvars::geometryLimitMiB.get() * 1024 * 1024);

    // The passes have registered their pipelines: their shaders go out in one request, and each pipeline is made when its shaders arrive.
    // Nothing waits for them: the frame is the clear colour and the UI until the lit path's pipelines are there.
    renderer.requestShaders();

    // The scene, composed from its packs as they arrive; no scene argument is an empty scene. What it publishes, and what the asset server
    // says changed, wakes an idle view.
    ViewScene scene(assetClient);
    scene.setPublishedCallback([&pacing] {
        pacing.wake(PacingWake::Scene);
    });
    assetClient.setChangedCallback([&pacing] {
        pacing.wake(PacingWake::Assets);
    });
    if (unloaded) {
        scene.setLoadPolicy(LoadPolicy::LoadNone);
    }
    scene.open(sceneId);

    // Render thread
    RenderThread renderThread;
    renderThread.start(&renderer);

    // The engine's frame: the camera (its up axis the scene's), the selection, readiness, culling, the snapshot.
    ViewFrame frame(scene, renderer, renderThread, assetClient);

    // The tools and the UI join the frame through their hooks; the UI's windows draw and edit the tools' state and the camera modes'.
    ToolsState tools;
    ViewUI viewUI;
    if (!bookmarksFile.empty()) {
        frame.bookmarks.setPath(bookmarksFile);
    } else if (positional.size() > 1) {
        frame.bookmarks.setPath(std::string(positional[1]) + ".cameras.txt");
    }
    viewUI.setAssetPrimCount([&scene](const std::string& assetId) { return scene.primCountUsing(assetId); });
    viewUI.bindTools(tools, frame.cameraModes, frame.bookmarks);
    // Hosted, the view's UI is the engine's debugging over the editor's picture: no menu or status bar, the hosted style, and the editor's
    // shortcuts (src/view/README.md, "Hosted by the editor").
    if (hosted) {
        viewUI.setHosted(true);
        uistyle::applyHosted();
    }
    ToolsHooks toolsHooks(tools, gizmoRender);
    // The UI's hooks wrap the tools': ImGui takes the events it wants first, hosted or not.
    UiHooks uiHooks(UiHooks::Parts{
        .ui = viewUI,
        .tools = toolsHooks,
        .imgui = imguiBackend,
        .uiRender = uiRender,
        .renderTools = renderTools,
        .device = rhiDevice,
        .renderDoc = renderDoc,
    });
    ViewHooks& hooks = uiHooks;

    // Answers waiting for the scene to be ready (view.waitReady, view.lod.set, view.repack, view.purposes), and LOD-group records
    // waiting for the groups' states to be read back.
    std::vector<ReadyWaiter> readyWaiters;
    std::vector<LodGroupRequest> lodGroupRequests;
    ScriptClock script = {.waitForReady = waitForReady, .lastFrame = maxFrames};
    // Dumps and captures that finish frames later, for console commands and RPC calls alike.
    ViewDumps dumps(
        [&scene]() -> const RenderWorld& { return scene.renderWorld(); },
        [&scene](uint32_t prim) -> std::string { return scene.primPath(prim); },
        frame.latestCull,
        rhiDevice.limits().pipelineStatistics);

    // Every command is an RPC method; script lines and live calls run the same code.
    RpcRegistry registry;
    registerRpcBuiltins(registry, "view");
    ViewContext viewContext = {
        .cam = frame.cam,
        .scene = scene,
        .selectedPath = frame.selectedPath,
        .picking = frame.picking,
        .goTo = frame.goTo,
        .renderer = renderer,
        .renderThread = renderThread,
        .renderDoc = renderDoc,
        .renderTools = renderTools,
        .dumps = dumps,
        .latestCull = frame.latestCull,
        .assets = assetClient,
        .frameSceneView = [&frame] { frame.frameScene(); },
        .quit = frame.quit,
        .frameCounter = frame.frameCounter,
        .readyWaiters = readyWaiters,
        .readiness = frame.readiness,
        .script = script,
        .lodGroupRequests = lodGroupRequests,
        .viewAspect = frame.viewAspect,
        .lodPops = frame.lodPops,
        .flight = frame.flight,
        .cameraModes = frame.cameraModes,
        .bookmarks = frame.bookmarks,
        .startCamera = frame.startCamera,
        .autoFrame = frame.autoFrame,
        .notices = frame.notices,
        .sceneLabel = positional.size() >= 2 ? std::string(positional[1]) : std::string("(new scene)"),
    };
    if (hosted) {
        viewContext.hosted = &hostedView;
    }
    viewContext.pacing = &pacing;
    viewUI.setPacing(&pacing);
    // Each layer adds its methods, console commands and records: the engine's, the tools', the UI's.
    ConsoleCommands console;
    RpcRecords records;
    registerViewCommands(registry, console, records, viewContext);
    if (hosted) {
        registerHostCommands(registry, hostedView);
    }
    registerToolCommands(registry, console, records, viewContext, tools);
    registerUiCommands(registry, console, records, viewUI, viewContext);
    registerRpcRecords(registry, records);
    // The endpoint is tooling: debug and release only (NGEN_INTROSPECTION), off with --no-rpc.
    RpcEndpoint endpoint;
    // A call queued wakes an idle view, which answers it at once.
    endpoint.setOnQueued([&pacing] {
        pacing.wake(PacingWake::Call);
    });
#ifdef NGEN_INTROSPECTION
    if (rpcEnabled) {
        if (endpoint.start(&registry, "view", viewContext.sceneLabel)) {
            frame.notices.setPublish([&endpoint](const std::string& topic, const nlohmann::json& params) {
                return endpoint.publish(topic, params);
            });
        }
    }
#else
    (void) rpcEnabled;
#endif

    // The start camera: a pose at once, a camera the scene authors when the scene names it (ViewFrame::startCamera). Either ends the
    // framing, so the scene loads what that camera sees and the script's clock starts there.
    if (startCamera.starts_with("/")) {
        frame.startCamera = startCamera;
    } else if (!startCamera.empty()) {
        console.run(registry, "camera", startCamera);
        frame.autoFrame = false;
    }
    if (startFrameTarget != "scene") {
        frame.frameTarget = startFrameTarget;
    }

    // Main loop: the engine's steps in order, the commands after the scene update, the hooks between the steps.
    profile::registerThread("Main");
    // A view with a window or a host is paced; a headless one runs as fast as it can, for its script.
    pacing.start(window != nullptr || hosted);
    WindowInput input = {.loggedWidth = loggedWindowWidth, .loggedHeight = loggedWindowHeight};
    LOG_EVENT("Engine", "MainLoopStarted", "view").text(std::format("main loop started, {:.0f} ms after start", logging::msSinceStart())).field("since_start_ms", logging::msSinceStart());
    while (!frame.quit) {
        PROFILE_FRAME_MARK();
        PROFILE_ZONE("MainFrame", Frame);
        // The frame starts when it is due: at once while something holds the view active, up to view.fps.max (and a hosted view's editor's
        // display rate with view.vsync on); once a second while idle, or when input, a call that changes something or the scene wakes it. A
        // hosted view ends with its editor.
        if (hosted) {
            pacing.setDisplayRate(hostedView.displayRate());
        }
        bool idled = pacing.waitForFrame(
            [&endpoint] {
                auto drained = endpoint.drainWoken();
                return PacingDrained{.calls = drained.calls, .changes = drained.changes, .left = drained.left};
            },
            [&] {
                return !readyWaiters.empty() || !lodGroupRequests.empty() || dumps.pending();
            });
        if (idled) {
            frame.restartTime();
        }
        if (hosted) {
            if (hostedView.editorGone()) {
                LOG_EVENT("Engine", "HostClosed", "hostedview").text("the editor that hosted the view is gone; quitting");
                frame.quit = true;
                break;
            }
        }
        frame.updateScene();
        {
            PROFILE_ZONE_DETAIL("Hooks.afterScene", Frame);
            hooks.afterScene(frame);
        }
        if (!scene.idle() || !frame.readiness.ready) {
            pacing.hold(PacingReason::Scene);
        }
        auto drained = runFrameCommands(viewContext, session, registry, console, endpoint);
        if (drained.changes > 0) {
            pacing.hold(PacingReason::Call);
        }
        // Calls left by the drain's budget: their wakes were taken with this frame's input, so the next wait is woken for them.
        if (drained.left > 0) {
            pacing.wake(PacingWake::Call);
        }
        if (!session.empty() || script.lastFrame > 0) {
            pacing.hold(PacingReason::Script);
        }
        if (!readyWaiters.empty() || !lodGroupRequests.empty() || dumps.pending()) {
            pacing.hold(PacingReason::Waiting);
        }
        // The selection, when the view changed it by its own hand, to those subscribed (the editor hosting the view).
        frame.notices.update(frame.selectedPath);
        frame.advanceTime(SDL_GetTicksNS());
        if (frame.flight.flying()) {
            pacing.hold(PacingReason::Flight);
        }
        frame.resetCameras();
        {
            PROFILE_ZONE_DETAIL("Hooks.cameras", Frame);
            hooks.cameras(frame);
        }

        int width = (int) initialExtent.width;
        int height = (int) initialExtent.height;
        if (hosted) {
            auto size = hostedView.followSize(*offscreen);
            width = (int) size.width;
            height = (int) size.height;
        }
        if (window != nullptr) {
            SDL_GetWindowSizeInPixels(window, &width, &height);
        } else {
            imguiBackend.setDisplaySize((uint32_t) width, (uint32_t) height);
        }
        frame.setViewport(width, height);
        frame.sendSceneInputs();
        frame.updateReadiness();
        {
            PROFILE_ZONE_DETAIL("AnswerReadyWaiters", Frame);
            answerReadyWaiters(viewContext);
        }

        pollInput(window, frame, hooks, input, pacing);
        frame.moveCamera(input.move, input.orbitHeld);
        frame.cull();
        // LOD-group records answer once a readback carries every group's state; while one waits, the frames read them back.
        {
            PROFILE_ZONE_DETAIL("ServiceLodGroupRequests", Frame);
            frame.readLodStates = serviceLodGroupRequests(viewContext);
        }
        frame.countLodPops();
        frame.fitCascades();
        {
            PROFILE_ZONE_DETAIL("Hooks.afterCamera", Frame);
            hooks.afterCamera(frame);
        }

        frame.debugDraw.newFrame();
        {
            PROFILE_ZONE_DETAIL("Hooks.debugDraw", Frame);
            hooks.debugDraw(frame);
        }
        frame.drawCameraModes();

        {
            PROFILE_ZONE_DETAIL("Readbacks", Frame);
            frame.readbacks = {};
            renderTools.startFrame();
            renderTools.request().renderDebug = forceRenderDebug;
            hooks.wantReadbacks(frame);
            dumps.wantReadbacks(frame.readbacks, renderTools);
            frame.readBack();
            dumps.takeReadbacks(frame.readbacks, renderTools);
            hooks.takeReadbacks(frame);
        }

        hooks.drawUi(frame);

        auto snapshot = frame.buildSnapshot();
        snapshot.vsync = FramePacing::vsync();
        {
            PROFILE_ZONE_DETAIL("Hooks.fillSnapshot", Frame);
            renderTools.fillSnapshot(snapshot);
            hooks.fillSnapshot(frame, snapshot);
        }
        if (hosted) {
            std::array<float, 5> camera = {frame.cam.position.x, frame.cam.position.y, frame.cam.position.z, frame.cam.yaw, frame.cam.pitch};
            hostedView.fillSnapshot(snapshot, frame.frameCounter, camera, (int) ImGui::GetMouseCursor(), ImGui::GetIO().WantTextInput);
        }
        {
            PROFILE_ZONE("SubmitSnapshot", Wait);
            renderThread.submitSnapshot(std::move(snapshot));
        }
        frame.plotFrame();
    }

    auto validationErrors = rhiDevice.validationErrorCount();

    renderThread.stop();
    profile::stopStallWatch();
    JobSystem::shutdown();
    bool pipelinesFailed = renderer.pipelinesFailed();
    renderer.destroy();
    rhiDevice.destroy();
    if (window != nullptr) {
        SDL_DestroyWindow(window);
    }
    SDL_Quit();

    // The endpoint goes last, so subscribers get the log up to here: the last events are sent before the
    // connections close, waiting up to a second for a subscriber to take them.
    bool failed = failOnValidation && (validationErrors > 0 || pipelinesFailed);
    if (failOnValidation && validationErrors > 0) {
        LOG_ERROR("Engine", "ValidationFailed", "view").text(std::format("validation errors: {}", validationErrors)).field("count", (int64_t) validationErrors);
    }
    if (failOnValidation && pipelinesFailed) {
        LOG_ERROR("Engine", "PipelinesFailed", "view").text("a pipeline failed: its shader didn't pack or the device couldn't create it (the reason is above)");
    }
    LOG_EVENT("Engine", "ProcessExiting", "view")
        .text(std::format("exiting after {} frames", frame.frameCounter))
        .field("frames", (int64_t) frame.frameCounter)
        .field("validation_errors", (int64_t) validationErrors);
    endpoint.finishLog(std::chrono::seconds(1));
    endpoint.stop();

    if (failed) {
        return 2;
    }
    return 0;
}
