// ngen-code: ngen's code as one graph on a canvas you drag and zoom (src/code/README.md). The build's targets are its foundation
// (`ngen-build --dump-targets`), libclang indexes every unit, and one layout places targets, files and symbols.
//
//   ngen-code [--frames=N] [--screenshot=PATH] [--script=PATH] [--select=NAME] [--layout=PATH]
//       the window; --script lines run console commands at frames counted from when the index is ready (the count waits while changes
//       against a base are made), --frames stops after N such frames, --screenshot writes the last frame as a PNG, --select selects a node once the index is ready,
//       --layout keeps the panes' layout in a file between runs (by default .ngen-code/layout.ini; a run with --script or --frames keeps none
//       unless given one, so it starts from the same layout every time)
//   ngen-code index | find <text> | node <name> | edges <name> <kind> in|out | source <name> | layout   [--json]
//       the command line, for agents and scripts: indexes, answers, exits (no window)
//   ngen-code diff <base> [name]   [--json]
//       the changes against a base (a revision, head, last or branch): a summary, or one node's change
//
// Both take --targets=FILE (a file `ngen-build --dump-targets` wrote, read instead of running the build), --only=TEXT (index only the
// units whose path contains the text), --fresh (parse every unit past the index cache, and store them again) and --no-cache (neither
// read nor write .ngen-code/). The variant is the binary's own: _out/<platform>/<config>/ngen-code.

#include "appshell.h"
#include "canvasremap.h"
#include "codecommands.h"
#include "codediff.h"
#include "codeproject.h"
#include "codewindow.h"
#include "jobsystem.h"
#include "log.h"
#include "profile.h"
#include "selectionhistory.h"
#include "spawner.h"
#include "windowbackendsdl.h"

#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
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
    appshell::ShellOptions shell{.name = "code", .width = 1600, .height = 960, .docking = true, .defaultLayoutFile = ".ngen-code/layout.ini"};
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
        auto shellFlag = appshell::takeShellFlag(arg, options.shell);
        if (!shellFlag) {
            return std::unexpected(shellFlag.error());
        }
        if (*shellFlag) {
            continue;
        }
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

auto runQuery(const Options& options) -> int {
    // The answer is the only thing on stdout: while indexing, the log's console lines (info on stdout) go to stderr.
    std::fflush(stdout);
    int answer = dup(STDOUT_FILENO);
    dup2(STDERR_FILENO, STDOUT_FILENO);
    auto model = buildCodeModel(options.index);
    // `diff <base> [name]`: the base indexed and compared too, still with the log off stdout.
    std::expected<std::shared_ptr<const ChangeSet>, std::string> changes = std::unexpected(std::string());
    bool diff = !options.query.empty() && options.query[0] == "diff";
    if (model && diff && options.query.size() > 1) {
        BaseCache cache;
        changes = buildChangeSet(options.index, *model, options.query[1], cache);
    }
    std::fflush(stdout);
    dup2(answer, STDOUT_FILENO);
    close(answer);
    if (!model) {
        std::println(stderr, "ngen-code: {}", model.error());
        return 1;
    }
    if (diff) {
        if (options.query.size() < 2) {
            std::println(stderr, "ngen-code diff: needs a base: a revision, head, last or branch");
            return 2;
        }
        if (!changes) {
            std::println(stderr, "ngen-code diff: {}", changes.error());
            return 1;
        }
        return runDiffQuery(**changes, options.query, options.json);
    }
    return runCodeQuery(**model, options.query, options.json);
}

// ngen-code in the app shell: the project indexes in the background; the window draws it once ready. Its history is the selections, and
// going to one selects it and flies there.
class CodeTool final : public appshell::Tool
    , public appshell::History {
public:
    explicit CodeTool(const Options& options) : options(options), project(options.index) {
    }

    auto start(appshell::Shell& shell) -> void override {
        codeWindow.declarePanes(shell, project, canvas);
        shell.setHistory(this);
        registerCodeCommands(shell.registry(), shell.console(), shell.records(), project, canvas);
        project.reindex();
    }

    auto update(appshell::Shell& shell) -> appshell::ToolState override {
        auto before = project.model();
        bool updated = project.poll();
        auto after = project.model();
        if (updated && before != nullptr && after != nullptr && before != after) {
            remapCanvas(*before, *after, canvas);
        }
        if (updated && !ready) {
            ready = true;
            if (!options.select.empty()) {
                shell.runCommand("select", options.select);
            }
        }
        if (ready) {
            return appshell::ToolState::Ready;
        }
        // The first index failed: nothing to show.
        if (!project.indexing() && !project.lastError().empty()) {
            return appshell::ToolState::Failed;
        }
        return appshell::ToolState::Starting;
    }

    // The clock also waits while changes against a base are made, so a script's commands after `diff` see them.
    auto clockRuns() const -> bool override {
        return !project.diffPending();
    }

    auto draw(appshell::Shell& shell) -> void override {
        codeWindow.draw(shell, project, canvas);
        noteSelection(canvas);
    }

    auto back() -> bool override {
        const auto* model = project.model().get();
        return model != nullptr && goBack(*model, canvas);
    }

    auto forward() -> bool override {
        const auto* model = project.model().get();
        return model != nullptr && goForward(*model, canvas);
    }

    auto backName() const -> std::string override {
        return nodeName(backNode(canvas));
    }

    auto forwardName() const -> std::string override {
        return nodeName(forwardNode(canvas));
    }

    auto at() const -> size_t override {
        return canvas.history.at();
    }

    auto size() const -> size_t override {
        return canvas.history.size();
    }

private:
    auto nodeName(NodeId id) const -> std::string {
        const auto* model = project.model().get();
        if (model == nullptr || id == rootNode) {
            return {};
        }
        return model->graph.node(id).fullName;
    }

    const Options& options;
    CodeProject project;
    CanvasState canvas;
    CodeWindow codeWindow;
    bool ready = false;
};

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
        appshell::Shell shell(options->shell);
        CodeTool tool(*options);
        status = shell.run(tool, std::make_unique<appshell::WindowBackendSdl>());
    }
    JobSystem::shutdown();
    return status;
}
