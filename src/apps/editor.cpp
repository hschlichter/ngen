// ngen-editor: the USD editor (src/editor/README.md), in the app shell. It opens a scene from its working directory, edits it with undo and
// saves it. Its 3D View pane runs a view as a process of its own (ngen-view --host), shows the frames it shares and drives it through the
// view's methods and topics; the view shows an edit once its layer is saved and repacked.
//
//   ngen-editor [scene] [--validation] [--frames=N] [--screenshot=PATH] [--script=PATH] [--layout=PATH]
//       scene: a USD file, relative to the working directory (an asset id); --validation: the Vulkan validation layer in the view the 3D
//       View pane hosts; the shell's flags as every tool has them

#include "appshell.h"
#include "editorassets.h"
#include "editorcommands.h"
#include "editorconsole.h"
#include "editorpanes.h"
#include "editorprocesses.h"
#include "editorsession.h"
#include "editortests.h"
#include "editorviews.h"
#include "history.h"
#include "jobsystem.h"
#include "log.h"
#include "profile.h"
#include "profilecommands.h"
#include "usddiagnostics.h"
#include "viewcontrols.h"
#include "viewpane.h"
#include "windowbackendsdl.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <print>
#include <string>
#include <string_view>

namespace {

// Where the 3D View pane finds ngen-view (beside the editor, from the same variant) and keeps its output.
auto viewProcessOptions() -> ViewProcess::Options {
    std::error_code ec;
    auto binDirectory = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
    return {
        .viewBinary = (binDirectory / "ngen-view").string(),
        .viewLog = ".ngen-editor/view.log",
    };
}

// Where the editor finds ngen-asset-server when its directory has none (beside the editor, from the same variant) and keeps its output.
auto assetServerOptions() -> EditorAssets::ServerOptions {
    std::error_code ec;
    auto binDirectory = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
    return {
        .binary = (binDirectory / "ngen-asset-server").string(),
        .log = ".ngen-editor/asset-server.log",
    };
}

// The editor in the app shell: its window from the first frame, Starting while the scene opens on its own thread; the session holds the stage,
// the panes draw it, the views are told the selection and shown the transforms edited.
class EditorTool final : public appshell::Tool
    , public appshell::History {
public:
    EditorTool(std::string scene, ViewProcess::Options viewOptions) : scene(std::move(scene)), viewOptions(std::move(viewOptions)) {}

    auto start(appshell::Shell& shell) -> void override {
        installUsdDiagnostics();
        // Before the view: it exits without an asset server.
        assets.startServerIfNone(assetServerOptions());
        if (!scene.empty()) {
            // A scene that can't be opened is reported in the log and the window; the editor runs on, and scene.open can try again.
            session.open(scene);
        }
        registerEditorMethods(shell.registry(), session);
        registerEditorConsoleCommands(shell.console());
        registerEditorRecords(shell.records(), session, views);
        registerEditorToolCommands(shell.registry(), shell.console(), shell.records(), session, controls, assets, console, processes);
        registerAssetBrowserCommands(shell.registry(), shell.console(), shell.records(), panes.assetBrowser());
        tests.start();
        registerTestsCommands(shell.registry(), shell.console(), shell.records(), tests, session);
        controls.setWake([&shell] {
            shell.wake();
        });
        // The profiler's records: the 3D View pane's upload is a zone, its frames shown and input to shown are plots.
        profile::registerProfileRecords(shell.records());
        panes.declare(shell, assets, console, tests);
        shell.setHistory(this);
        viewPane.start(shell, views, viewOptions);
    }

    auto update(appshell::Shell& shell) -> appshell::ToolState override {
        // The frame's steps as zones (the zones record), so where the editor's time goes can be read while it runs.
        PROFILE_ZONE("EditorUpdate", Ui);
        {
            PROFILE_ZONE("SessionUpdate", Ui);
            session.update();
        }
        {
            PROFILE_ZONE("ViewsUpdate", Io);
            views.update(session);
        }
        // The view starts once the asset server the editor started answers: it exits without one.
        if (!assets.serverStarting()) {
            PROFILE_ZONE("ViewPaneUpdate", Ui);
            viewPane.update(shell, session.viewSceneId(), session.openRevision());
        }
        {
            // After the view pane: a test's open asks the view itself, the scene the pane gave the view already the editor's.
            PROFILE_ZONE("TestsUpdate", Ui);
            tests.update(shell, assets, session, views, viewPane);
        }
        // A new frame from the view within the last viewFrameLinger, or the stage at work: the next frame comes at the display's rate, so
        // the view's picture and the progress keep up though nothing is touched. The linger keeps the editor active between the frames of
        // a view that renders at the display's rate, or below it, where a frame of the editor's often finds none new.
        auto now = std::chrono::steady_clock::now();
        auto viewFrames = viewPane.shownFrames();
        if (viewFrames != viewFramesSeen) {
            lastViewFrame = now;
        }
        viewFramesSeen = viewFrames;
        bool viewFrameRecent = lastViewFrame != std::chrono::steady_clock::time_point{} && now - lastViewFrame < viewFrameLinger;
        busyFrame = viewFrameRecent || session.stage().busy().has_value() || assets.serverStarting() || tests.running();
        {
            PROFILE_ZONE("ControlsUpdate", Io);
            controls.update(views, viewPane.viewPid(), panes.cameraShown());
        }
        {
            PROFILE_ZONE("AssetsUpdate", Io);
            assets.update(panes.assetsCacheWanted(assets));
            panes.assetBrowser().update(assets, panes.assetBrowserShown());
        }
        {
            PROFILE_ZONE("ConsoleUpdate", Io);
            console.update(viewPane.viewPid());
        }
        {
            PROFILE_ZONE("ProcessesUpdate", Ui);
            processes.update(viewPane.viewProcess(), assets);
        }
        selections.note(session.selection(), std::string());
        return session.opening() ? appshell::ToolState::Starting : appshell::ToolState::Ready;
    }

    auto wantsFrame() const -> bool override {
        return busyFrame;
    }

    auto draw(appshell::Shell& shell) -> void override {
        PROFILE_ZONE("EditorDraw", Ui);
        panes.draw(shell, session, views, viewPane, controls, assets, console, processes, tests);
        if (panes.quitRequested()) {
            shell.requestQuit();
        }
    }

    auto back() -> bool override {
        auto to = selections.back();
        if (!to) {
            return false;
        }
        session.select(*to);
        return true;
    }

    auto forward() -> bool override {
        auto to = selections.forward();
        if (!to) {
            return false;
        }
        session.select(*to);
        return true;
    }

    auto backName() const -> std::string override {
        return selections.peekBack().value_or(std::string());
    }

    auto forwardName() const -> std::string override {
        return selections.peekForward().value_or(std::string());
    }

    auto at() const -> size_t override {
        return selections.at();
    }

    auto size() const -> size_t override {
        return selections.size();
    }

private:
    std::string scene;
    ViewProcess::Options viewOptions;
    EditorSession session;
    // Declared before the views, so they go after them: the views' endpoint thread answers the hosted view's calls into the controls.
    ViewControls controls;
    EditorAssets assets;
    EditorConsole console;
    EditorProcesses processes;
    EditorTests tests;
    EditorViews views;
    EditorPanes panes;
    ViewPane viewPane;
    appshell::SelectionHistory<std::string> selections;
    // The view's frames shown at the last update, when the last new one came, and whether this frame asks the shell for the next at the
    // display's rate. The linger is the shell's idle frame time (10 a second), so a view rendering at least that often keeps the editor
    // active; one idling at a frame a second doesn't.
    static constexpr auto viewFrameLinger = std::chrono::milliseconds(100);
    uint64_t viewFramesSeen = 0;
    std::chrono::steady_clock::time_point lastViewFrame;
    bool busyFrame = false;
};

} // namespace

auto main(int argc, char** argv) -> int {
    // A tool: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    appshell::ShellOptions options{.name = "editor", .width = 1600, .height = 960, .docking = true, .defaultLayoutFile = ".ngen-editor/layout.ini"};
    std::string scene;
    auto viewOptions = viewProcessOptions();
    for (int i = 1; i < argc; i++) {
        std::string_view arg = argv[i];
        auto shellFlag = appshell::takeShellFlag(arg, options);
        if (!shellFlag) {
            std::println(stderr, "ngen-editor: {}", shellFlag.error());
            return 3;
        }
        if (*shellFlag) {
            continue;
        }
        if (arg == "--validation") {
            viewOptions.viewArgs.emplace_back("--validation");
            continue;
        }
        if (!arg.starts_with("--") && scene.empty()) {
            scene = std::string(arg);
            continue;
        }
        std::println(stderr, "usage: ngen-editor [scene] [--validation] [--frames=N] [--screenshot=PATH] [--script=PATH] [--layout=PATH]");
        return 3;
    }
    appshell::Shell shell(options);
    EditorTool tool(scene, viewOptions);
    // Two workers for the editor's background jobs (the Processes pane's samples); the frame runs no jobs of its own.
    JobSystem::init(2);
    auto result = shell.run(tool, std::make_unique<appshell::WindowBackendSdl>());
    JobSystem::shutdown();
    return result;
}
