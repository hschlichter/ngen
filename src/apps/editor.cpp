// ngen-editor: the USD editor (src/editor/README.md), in the app shell. It opens a scene from its working directory, edits it with undo and
// saves it; a view started with --editor=<the editor's port> attaches to it, and shows an edit once its layer is saved and repacked.
//
//   ngen-editor [scene] [--frames=N] [--screenshot=PATH] [--script=PATH] [--layout=PATH]
//       scene: a USD file, relative to the working directory (an asset id); the shell's flags as every tool has them

#include "appshell.h"
#include "editorcommands.h"
#include "editorpanes.h"
#include "editorsession.h"
#include "editorviews.h"
#include "history.h"
#include "log.h"
#include "profile.h"
#include "usddiagnostics.h"
#include "windowbackendsdl.h"

#include <memory>
#include <print>
#include <string>
#include <string_view>

namespace {

// The editor in the app shell: ready from the first frame; the session holds the stage, the panes draw it, the views are told the selection.
class EditorTool final : public appshell::Tool
    , public appshell::History {
public:
    explicit EditorTool(std::string scene) : scene(std::move(scene)) {}

    auto start(appshell::Shell& shell) -> void override {
        installUsdDiagnostics();
        if (!scene.empty()) {
            // A scene that can't be opened is reported in the log and the window; the editor runs on, and scene.open can try again.
            session.open(scene);
        }
        registerEditorMethods(shell.registry(), session, views);
        registerEditorConsoleCommands(shell.console());
        registerEditorRecords(shell.records(), session, views);
        panes.declare(shell);
        shell.setHistory(this);
    }

    auto update(appshell::Shell& /*shell*/) -> appshell::ToolState override {
        views.update(session);
        selections.note(session.selection(), std::string());
        return appshell::ToolState::Ready;
    }

    auto draw(appshell::Shell& shell) -> void override {
        panes.draw(shell, session, views);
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
    EditorSession session;
    EditorViews views;
    EditorPanes panes;
    appshell::SelectionHistory<std::string> selections;
};

} // namespace

auto main(int argc, char** argv) -> int {
    // A tool: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    appshell::ShellOptions options{.name = "editor", .width = 1600, .height = 960, .docking = true, .defaultLayoutFile = ".ngen-editor/layout.ini"};
    std::string scene;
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
        if (!arg.starts_with("--") && scene.empty()) {
            scene = std::string(arg);
            continue;
        }
        std::println(stderr, "usage: ngen-editor [scene] [--frames=N] [--screenshot=PATH] [--script=PATH] [--layout=PATH]");
        return 3;
    }
    appshell::Shell shell(options);
    EditorTool tool(scene);
    return shell.run(tool, std::make_unique<appshell::WindowBackendSdl>());
}
