#pragma once

#include "jobsystem.h"
#include "rpctestlink.h"
#include "testrun.h"

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class ConsoleCommands;
class EditorAssets;
class EditorSession;
class EditorViews;
class RpcRecords;
class RpcRegistry;
class ViewPane;

namespace appshell {
class Shell;
}

// The Tests pane's link to the hosted view. Calls and the view's log go over a connection of its own (RpcTestLink, as ngen-test's); the open
// goes through the editor, so the stage and the view agree: the session opens the test's scene, and the hosted view opens it through its
// edits layer at the test's camera (ViewPane::openScene), answered once both are done. A scene whose edits layer holds opinions is refused,
// as they would change what the test sees.
class EditorTestLink : public TestLink {
public:
    EditorTestLink(EditorSession& session, ViewPane& viewPane);

    auto connect(uint16_t port) -> std::expected<void, std::string> {
        return rpc.connect(port);
    }
    // False once the view's connection closed (the view ended).
    auto connected() const -> bool {
        return rpc.connected();
    }
    // On the main thread, before TestRun::update: the answers that arrived, and the open's once the editor and the view are done with it.
    auto poll() -> void;
    auto call(const std::string& method, const nlohmann::json& params, Answered answered) -> void override;
    auto openScene(const std::string& sceneId, const std::string& camera, Answered answered) -> void override;
    auto takeLog() -> std::vector<nlohmann::json> override {
        return rpc.takeLog();
    }
    // Why the open was refused (the scene's edits layer holds opinions), taken once its test is done; empty when it wasn't.
    auto takeRefusal() -> std::string {
        return std::exchange(refusal, {});
    }

private:
    // The view's answer to the open, set on the endpoint's I/O thread.
    struct ViewAnswer {
        std::mutex mutex;
        bool answered = false;
        std::string error;
    };
    struct Opening {
        std::string scene;
        Answered answered;
        std::shared_ptr<ViewAnswer> view;
    };

    EditorSession& session;
    ViewPane& viewPane;
    std::optional<Opening> opening;
    std::vector<std::function<void()>> failures; // an open the editor refused at once, answered at the next poll
    std::string refusal;
    RpcTestLink rpc;
};

// The Tests pane (src/editor/README.md, "The Tests pane"): every test the asset catalog lists (each expect.json under its roots, listed again when it
// changes), each one's last result, and runs of one or more of them in the hosted view, as ngen-test runs them in its own: a TestRun at a
// time over an EditorTestLink, which opens each test's scene in the editor. For the run the view renders at ngen-test's size (2560 by 1440),
// and at the size it had after. A test that times out, or ends the view, has the view started again without a scene, as its scene may hang
// or end the next one too. The last results are kept in .ngen-editor/tests/results.json, and a test's screenshots in
// .ngen-editor/tests/<name>/, those of the run before in previous/ under it, shown side by side. On the main thread only.
class EditorTests {
public:
    // The size a run renders at: ngen-test's headless view's, so counts that depend on it agree.
    static constexpr uint32_t runWidth = 2560;
    static constexpr uint32_t runHeight = 1440;

    // One test the catalog lists: its state (idle before a run, queued, running, or the last result's: passed, failed, timedOut, known,
    // fixed, stopped, refused) and its last result (TestResult::json() with `verdict` and `finishedNs`; null before its first).
    struct Test {
        std::string name;
        std::string expect;
        std::string state = "idle";
        nlohmann::json result;
    };

    EditorTests() = default;
    EditorTests(const EditorTests&) = delete;
    auto operator=(const EditorTests&) -> EditorTests& = delete;
    ~EditorTests();

    // Reads the last results kept (.ngen-editor/tests/results.json).
    auto start() -> void;
    // Once a frame, on the main thread: the catalog's tests listed again when it changed, and the run moved on.
    auto update(appshell::Shell& shell, EditorAssets& assets, EditorSession& session, EditorViews& views, ViewPane& viewPane) -> void;
    auto draw(appshell::Shell& shell, EditorSession& session) -> void;
    // Queues the tests by name (every one listed when empty) and starts the run; an error, and nothing queued, for a name the catalog doesn't
    // list, or while the scene open has layers not saved (opening a test's scene would lose them).
    auto run(const std::vector<std::string>& names, EditorSession& session) -> std::optional<std::string>;
    // Ends the test running as stopped and runs no more.
    auto stop() -> void;
    auto running() const -> bool {
        return runActive;
    }
    auto tests() const -> const std::vector<Test>& {
        return listed;
    }
    // A test's last result (null before its first), or nullopt for a name the catalog doesn't list.
    auto result(const std::string& name) const -> std::optional<nlohmann::json>;
    // Whether the details under the list are shown, which the layout file keeps.
    auto detailsOpen() const -> bool {
        return detailsShown;
    }
    auto setDetailsOpen(bool open) -> void {
        detailsShown = open;
    }
    // tests.view's params: select (a test by name, empty for none), details (shown or not), detailsHeight. An error for a bad one, and
    // nothing changes.
    auto setView(const nlohmann::json& params) -> std::optional<std::string>;
    // The tests record.
    auto record() const -> nlohmann::json;

private:
    // A screenshot shown in the details: its PNG decoded by a background job, then held as a texture until the selection or result changes.
    struct Shot {
        std::string path;
        struct Pixels {
            std::vector<uint8_t> bgra;
            int width = 0;
            int height = 0;
            std::string error;
        };
        std::shared_ptr<Pixels> pixels;
        JobFence fence;
        bool loading = false;
        ImTextureID texture = ImTextureID_Invalid;
        int width = 0;
        int height = 0;
        std::string error;
    };

    auto find(const std::string& name) -> Test*;
    auto list(EditorAssets& assets) -> void;
    // Starts the next test queued once the view runs at the run's size; ends the run when none is left.
    auto startNext(appshell::Shell& shell, EditorSession& session, EditorViews& views, ViewPane& viewPane) -> void;
    auto finish(appshell::Shell& shell, ViewPane& viewPane) -> void;
    auto endRun(appshell::Shell& shell, ViewPane& viewPane) -> void;
    auto save() const -> void;
    auto drawDetails(appshell::Shell& shell) -> void;
    auto drawShot(appshell::Shell& shell, const std::string& path, float width) -> void;
    auto releaseShots(appshell::Shell& shell) -> void;

    std::vector<Test> listed;                       // by name
    nlohmann::json kept = nlohmann::json::object(); // the last results by name, as results.json holds them, for tests not listed yet
    uint64_t changesSeen = 0;
    uint64_t connectionSeen = 0;
    bool listing = false;
    bool listedOnce = false;
    std::string listError;
    std::chrono::steady_clock::time_point lastList;
    bool listWanted = true;

    // The run: the tests queued, the one running, the link to the view it runs in, the size the view had before.
    bool runActive = false;
    std::deque<std::string> queue;
    std::unique_ptr<TestRun> current;
    std::string currentName;
    std::unique_ptr<EditorTestLink> link;
    int linkPid = 0;
    std::chrono::steady_clock::time_point linkRetryAt; // a connection to the view that failed is tried again a second later
    std::pair<uint32_t, uint32_t> sizeBefore;
    bool sizeSet = false;   // the view set to the run's size, sizeBefore kept
    std::string waitingFor; // why the next test hasn't started: the view starting, its size
    bool stopAsked = false;
    struct Counts {
        size_t passed = 0;
        size_t failed = 0;
        size_t timedOut = 0;
        size_t known = 0;
        size_t other = 0; // stopped or refused
    };
    Counts runCounts;

    std::string selected;
    bool detailsShown = true;
    float detailsHeight = 0.0f;
    std::string shotsFor; // the test and result the shots were loaded for
    std::vector<Shot> shots;
    std::string lastError;
};

// tests.list, tests.run, tests.stop, tests.result, tests.view; console tests, test-run, test-stop, tests-view; the tests record.
auto registerTestsCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, EditorTests& tests, EditorSession& session) -> void;
