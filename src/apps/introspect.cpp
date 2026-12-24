// ngen-introspect: sees into the running processes (ngen-view, ngen-asset-server, …) found through .ngen-discovery/
// in the working directory, and calls them. See src/introspect/README.md.
//
//   ngen-introspect [--select=TARGET/RECORD] [--log] [--frames=N] [--screenshot=PATH] [--script=PATH]
//       the window; --select shows a record once its process is there, --log opens the Log tab, --frames stops
//       after N frames, --screenshot writes the last frame as a PNG, --script runs console commands at frames
//   ngen-introspect list | get | describe | call | log …   the command line, for agents and scripts (no window)

#include "appshell.h"
#include "introspectcommands.h"
#include "introspectsession.h"
#include "introspectwindow.h"
#include "profile.h"
#include "windowbackendsdl.h"

#include <expected>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct WindowOptions {
    appshell::ShellOptions shell{.name = "introspect", .width = 1280, .height = 800, .docking = true, .defaultLayoutFile = ".ngen-introspect/layout.ini"};
    std::string selectTarget;
    std::string selectRecord;
    bool log = false;
};

auto parseWindowOptions(const std::vector<std::string>& args) -> std::expected<WindowOptions, std::string> {
    WindowOptions options;
    for (const auto& arg : args) {
        std::string_view text = arg;
        auto shellFlag = appshell::takeShellFlag(text, options.shell);
        if (!shellFlag) {
            return std::unexpected(shellFlag.error());
        }
        if (*shellFlag) {
            continue;
        }
        if (text.starts_with("--select=")) {
            auto value = text.substr(std::string_view("--select=").size());
            auto slash = value.find('/');
            if (slash == std::string_view::npos || slash == 0 || slash + 1 == value.size()) {
                return std::unexpected("--select needs <target>/<record>, such as view/culling");
            }
            options.selectTarget = std::string(value.substr(0, slash));
            options.selectRecord = std::string(value.substr(slash + 1));
        } else if (text == "--log") {
            options.log = true;
        } else {
            return std::unexpected("unknown argument '" + arg + "'");
        }
    }
    return options;
}

// ngen-introspect in the app shell: ready from the first frame; the session polls the discovery directory as the window draws.
class IntrospectTool final : public appshell::Tool {
public:
    explicit IntrospectTool(const WindowOptions& options) : session({.log = true}), window(session) {
        if (options.log) {
            window.showLog();
        }
        if (!options.selectTarget.empty()) {
            window.selectWhenAvailable(options.selectTarget, options.selectRecord);
        }
    }

    auto start(appshell::Shell& shell) -> void override {
        window.start(shell);
    }

    auto update(appshell::Shell& /*shell*/) -> appshell::ToolState override {
        return appshell::ToolState::Ready;
    }

    auto draw(appshell::Shell& shell) -> void override {
        window.draw(shell);
    }

private:
    IntrospectSession session;
    IntrospectWindow window;
};

} // namespace

auto main(int argc, char** argv) -> int {
    // A short-lived tool: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    std::vector<std::string> args(argv + 1, argv + argc);
    if (!args.empty() && !args[0].starts_with("--")) {
        return runIntrospectCommand(args);
    }
    auto options = parseWindowOptions(args);
    if (!options) {
        std::println(stderr, "ngen-introspect: {}", options.error());
        return 3;
    }
    appshell::Shell shell(options->shell);
    IntrospectTool tool(*options);
    return shell.run(tool, std::make_unique<appshell::WindowBackendSdl>());
}
