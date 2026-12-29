#pragma once

#include "testcase.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// What a host gives a test run to reach the view it tests: ngen-test over a connection of its own (RpcTestLink), the editor over its hosted
// view's. Answers and log events are given on the host's thread, the one that calls TestRun::update.
class TestLink {
public:
    using Answer = std::expected<nlohmann::json, std::string>;
    using Answered = std::function<void(const Answer& answer)>;

    virtual ~TestLink() = default;
    // Calls a method of the view.
    virtual auto call(const std::string& method, const nlohmann::json& params, Answered answered) -> void = 0;
    // Opens a scene in the view, at a camera it authors unless `camera` is empty, answered when it is ready.
    virtual auto openScene(const std::string& sceneId, const std::string& camera, Answered answered) -> void = 0;
    // The view's log events received since the last take, in seq order, as log.events gives them ({seq, severity, type, text, …}).
    virtual auto takeLog() -> std::vector<nlohmann::json> = 0;
};

// One comparison's outcome: a check's path, a step that failed, or the log's.
struct CheckResult {
    enum class State {
        Passed,
        Failed,
        Known,
        Fixed
    };
    std::string where; // "lodgroups groups.alive", "steps[2] view.camera.use", "log ShadowGrowth"
    State state = State::Passed;
    std::string expected; // the comparisons that didn't hold, or what was expected
    nlohmann::json actual;
    std::string known; // the engine problem, for Known and Fixed
};

struct TestResult {
    enum class State {
        Running,
        Passed,
        Failed,
        TimedOut
    };
    std::string name;
    std::string scene;
    State state = State::Running;
    std::string error; // why it stopped before its last step: a call that failed, its time limit
    std::string known; // the test's known problem (TestCase::known): a test that fails or times out with one counts as passing
    std::vector<CheckResult> checks;
    nlohmann::json screenshots = nlohmann::json::array(); // the files written: {path, width, height}, the size the view rendered at
    double ms = 0.0;

    auto json() const -> nlohmann::json;
};

auto checkStateName(CheckResult::State state) -> const char*;
auto testStateName(TestResult::State state) -> const char*;
// What a finished test counts as: its state's name (passed, failed, timedOut), or for a test with a known problem (TestResult::known) known
// when it failed or timed out and fixed when it passed.
auto testVerdict(const TestResult& result) -> const char*;
// Logs a finished test (category Test): TestPassed, TestFailed, TestTimedOut, TestKnown or TestFixed, after a line per check that failed
// (TestCheckFailed, with its path, expected and actual), is known (TestCheckKnown) or is fixed (TestCheckFixed).
auto logTestResult(const TestResult& result) -> void;

// Runs one test against a view: marks the start in the view's log, opens the scene, takes each step, marks the end, and checks the log
// between the marks once the end mark has arrived. Never waits: update() takes what was answered and sends the next call. A step's call
// that fails ends the steps, the log still checked; past its time limit the run ends as timed out, the view left as it is for the host.
class TestRun {
public:
    // `screenshotDir`: where a screenshot step writes <name>.png; none are taken when empty.
    TestRun(TestCase test, TestLink& link, std::string screenshotDir);
    TestRun(const TestRun&) = delete;
    auto operator=(const TestRun&) -> TestRun& = delete;

    // On the host's thread, after the link gave what arrived.
    auto update() -> void;
    auto done() const -> bool { return phase == Phase::Done; }
    auto result() const -> const TestResult& { return outcome; }
    // The step taken now, for a host that shows the run: its index, or the step count while the log is checked.
    auto stepIndex() const -> size_t { return step; }
    // Whether the scene's open was sent and hasn't been answered yet: a host that ends the run then leaves the view busy with a scene that
    // may never be ready.
    auto opening() const -> bool { return phase == Phase::Open && waiting; }

private:
    enum class Phase {
        MarkStart,
        Open,
        Steps,
        MarkEnd,
        WaitLog,
        Done
    };

    // Sends a call whose answer goes to `answered` on a later update, unless the run ended first.
    auto send(const std::string& method, const nlohmann::json& params, std::function<void(const TestLink::Answer&)> answered) -> void;
    auto takeStep() -> void;
    auto checkValues(const TestStep& step, const nlohmann::json& values, const std::string& source) -> void;
    auto checkLog() -> void;
    auto finish(TestResult::State state) -> void;

    TestCase test;
    TestLink& link;
    std::string screenshotDir;
    TestResult outcome;
    Phase phase = Phase::MarkStart;
    size_t step = 0;
    bool waiting = false;
    std::string startMark;
    std::string endMark;
    bool startSeen = false;
    std::vector<nlohmann::json> log; // the view's events from the start mark on
    std::chrono::steady_clock::time_point started;
    // Answers a run that ended no longer takes: the callbacks hold it weakly.
    std::shared_ptr<int> alive = std::make_shared<int>(0);
};
