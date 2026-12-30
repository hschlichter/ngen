#include "testrun.h"

#include "expectation.h"
#include "log.h"

#include <atomic>
#include <filesystem>
#include <format>
#include <map>

using Json = nlohmann::json;

namespace {

// Marks a run's own in the view's log: a number apart, so the same test run twice in one view finds its own.
auto nextMarkNumber() -> uint64_t {
    static std::atomic<uint64_t> number{0};
    return ++number;
}

auto isMark(const Json& event, const std::string& text) -> bool {
    return event.value("type", std::string()) == "LogMark" && event.value("text", std::string()) == text;
}

auto joined(const std::vector<std::string>& parts) -> std::string {
    std::string text;
    for (const auto& part : parts) {
        text += (text.empty() ? "" : ", ") + part;
    }
    return text;
}

} // namespace

auto checkStateName(CheckResult::State state) -> const char* {
    switch (state) {
        case CheckResult::State::Passed:
            return "passed";
        case CheckResult::State::Failed:
            return "failed";
        case CheckResult::State::Known:
            return "known";
        case CheckResult::State::Fixed:
            return "fixed";
    }
    return "passed";
}

auto testStateName(TestResult::State state) -> const char* {
    switch (state) {
        case TestResult::State::Running:
            return "running";
        case TestResult::State::Passed:
            return "passed";
        case TestResult::State::Failed:
            return "failed";
        case TestResult::State::TimedOut:
            return "timedOut";
    }
    return "running";
}

auto TestResult::json() const -> Json {
    auto list = Json::array();
    for (const auto& check : checks) {
        auto item = Json{{"where", check.where}, {"state", checkStateName(check.state)}, {"expected", check.expected}, {"actual", check.actual}};
        if (!check.known.empty()) {
            item["known"] = check.known;
        }
        list.push_back(std::move(item));
    }
    auto out = Json{{"name", name}, {"scene", scene}, {"state", testStateName(state)}, {"ms", ms}, {"checks", list}, {"screenshots", screenshots}};
    if (!error.empty()) {
        out["error"] = error;
    }
    if (!known.empty()) {
        out["known"] = known;
    }
    return out;
}

TestRun::TestRun(TestCase testCase, TestLink& testLink, std::string screenshots) : test(std::move(testCase)), link(testLink), screenshotDir(std::move(screenshots)) {
    outcome.name = test.name;
    outcome.scene = test.sceneId;
    outcome.known = test.known;
    auto number = nextMarkNumber();
    startMark = std::format("test {} started ({})", test.name, number);
    endMark = std::format("test {} ended ({})", test.name, number);
    started = std::chrono::steady_clock::now();
}

auto TestRun::send(const std::string& method, const Json& params, std::function<void(const TestLink::Answer&)> answered) -> void {
    waiting = true;
    std::weak_ptr<int> life = alive;
    auto take = [this, life, answered = std::move(answered)](const TestLink::Answer& answer) {
        if (life.expired()) {
            return;
        }
        waiting = false;
        answered(answer);
    };
    if (method == "view.scene.open") {
        link.openScene(params.value("scene", std::string()), params.value("camera", std::string()), std::move(take));
    } else {
        link.call(method, params, std::move(take));
    }
}

auto TestRun::update() -> void {
    if (phase == Phase::Done) {
        return;
    }
    // The view's log from the start mark to the end mark: what came before belongs to another run, what comes after to the next.
    for (auto& event : link.takeLog()) {
        if (!startSeen) {
            startSeen = isMark(event, startMark);
            continue;
        }
        if (!log.empty() && isMark(log.back(), endMark)) {
            continue;
        }
        log.push_back(std::move(event));
    }
    if (std::chrono::steady_clock::now() - started > test.timeLimit) {
        outcome.error = std::format("past its time limit of {} s", test.timeLimit.count());
        finish(TestResult::State::TimedOut);
        return;
    }
    if (waiting) {
        return;
    }
    switch (phase) {
        case Phase::MarkStart:
            send("log.mark", {{"text", startMark}}, [this](const TestLink::Answer& answer) {
                if (!answer) {
                    outcome.error = std::format("the view didn't take log.mark: {}", answer.error());
                    finish(TestResult::State::Failed);
                    return;
                }
                phase = Phase::Open;
            });
            break;
        case Phase::Open:
            send("view.scene.open", {{"scene", test.sceneId}, {"camera", test.camera}}, [this](const TestLink::Answer& answer) {
                if (!answer) {
                    outcome.checks.push_back(CheckResult{.where = std::format("open {}", test.sceneId), .state = CheckResult::State::Failed, .expected = "the scene opened", .actual = answer.error(), .known = {}});
                    outcome.error = std::format("{} didn't open", test.sceneId);
                    phase = Phase::MarkEnd;
                    return;
                }
                phase = Phase::Steps;
            });
            break;
        case Phase::Steps:
            if (step >= test.steps.size()) {
                phase = Phase::MarkEnd;
                return;
            }
            takeStep();
            break;
        case Phase::MarkEnd:
            send("log.mark", {{"text", endMark}}, [this](const TestLink::Answer& answer) {
                if (!answer) {
                    // A step that failed is why, when one did: the view it failed in has ended.
                    if (outcome.error.empty()) {
                        outcome.error = std::format("the view didn't take log.mark: {}", answer.error());
                    }
                    finish(TestResult::State::Failed);
                    return;
                }
                phase = Phase::WaitLog;
            });
            break;
        case Phase::WaitLog:
            if (!log.empty() && isMark(log.back(), endMark)) {
                log.pop_back();
                checkLog();
                bool failed = !outcome.error.empty() || std::ranges::any_of(outcome.checks, [](const CheckResult& check) { return check.state == CheckResult::State::Failed; });
                finish(failed ? TestResult::State::Failed : TestResult::State::Passed);
            }
            break;
        case Phase::Done:
            break;
    }
}

auto TestRun::takeStep() -> void {
    const auto& current = test.steps[step];
    auto where = std::format("steps[{}]", step);
    // A step whose call fails ends the steps: the ones after it count on it.
    auto failStep = [this](const std::string& what, const std::string& error) {
        outcome.checks.push_back(CheckResult{.where = what, .state = CheckResult::State::Failed, .expected = "an answer", .actual = error, .known = {}});
        outcome.error = std::format("{} failed: {}", what, error);
        phase = Phase::MarkEnd;
    };
    switch (current.kind) {
        case TestStep::Kind::Call:
        case TestStep::Kind::Check: {
            bool record = current.kind == TestStep::Kind::Check;
            auto what = record ? std::format("{} record {}", where, current.record) : where + " " + current.method;
            auto answered = [this, failStep, index = step, what, record](const TestLink::Answer& answer) {
                if (!answer) {
                    failStep(what, answer.error());
                    return;
                }
                const auto& request = test.steps[index];
                checkValues(request, *answer, record ? request.record : what);
                step++;
            };
            if (record) {
                send("introspect.get", {{"name", current.record}}, std::move(answered));
            } else {
                send(current.method, current.params, std::move(answered));
            }
            break;
        }
        case TestStep::Kind::Screenshot: {
            if (screenshotDir.empty()) {
                step++;
                return;
            }
            std::error_code ec;
            std::filesystem::create_directories(screenshotDir, ec);
            if (ec) {
                failStep(where + " screenshot", std::format("cannot create {}: {}", screenshotDir, ec.message()));
                return;
            }
            auto path = (std::filesystem::path(screenshotDir) / (current.screenshot + ".png")).string();
            send("view.screenshot", {{"path", path}}, [this, failStep, path, what = where + " screenshot"](const TestLink::Answer& answer) {
                if (!answer) {
                    failStep(what, answer.error());
                    return;
                }
                outcome.screenshots.push_back({{"path", path}, {"width", answer->value("width", 0)}, {"height", answer->value("height", 0)}});
                step++;
            });
            break;
        }
    }
}

auto TestRun::checkValues(const TestStep& current, const Json& values, const std::string& source) -> void {
    for (const auto& check : current.checks) {
        auto actual = resolvePath(values, check.path);
        auto failures = compareValue(actual, check.comparison);
        CheckResult result{.where = std::format("{} {}", source, check.path), .state = CheckResult::State::Passed, .expected = check.comparison.dump(), .actual = actual ? *actual : Json{{"missing", actual.error()}}, .known = current.known};
        if (failures.empty()) {
            result.state = current.known.empty() ? CheckResult::State::Passed : CheckResult::State::Fixed;
        } else {
            result.state = current.known.empty() ? CheckResult::State::Failed : CheckResult::State::Known;
            result.expected = joined(failures);
        }
        outcome.checks.push_back(std::move(result));
    }
}

auto TestRun::checkLog() -> void {
    // Each warning and error between the marks is allowed by its type, or fails the test once per type.
    std::map<std::string, size_t> counts;
    std::map<std::string, std::pair<size_t, std::string>> unexpected; // by type: how many, and the first one's text
    for (const auto& event : log) {
        auto severity = event.value("severity", std::string());
        if (severity != "warning" && severity != "error") {
            continue;
        }
        auto type = event.value("type", std::string());
        bool allowed = std::ranges::any_of(test.allowed, [&type](const LogAllowance& allow) { return allow.type == type; });
        if (allowed) {
            counts[type]++;
            continue;
        }
        auto& [count, text] = unexpected[type];
        if (count == 0) {
            text = event.value("text", std::string());
        }
        count++;
    }
    for (const auto& [type, found] : unexpected) {
        outcome.checks.push_back(CheckResult{.where = std::format("log {}", type), .state = CheckResult::State::Failed, .expected = "not logged", .actual = Json{{"count", found.first}, {"first", found.second}}, .known = {}});
    }
    for (const auto& allow : test.allowed) {
        auto count = counts[allow.type];
        CheckResult result{.where = std::format("log {}", allow.type), .state = CheckResult::State::Passed, .expected = allow.count.is_null() ? std::string("any number") : allow.count.dump(), .actual = Json{{"count", count}}, .known = allow.known};
        if (!allow.known.empty()) {
            result.state = count > 0 ? CheckResult::State::Known : CheckResult::State::Fixed;
            result.expected = "not logged";
        } else if (!allow.count.is_null()) {
            auto failures = compareValue(Json(count), allow.count);
            if (!failures.empty()) {
                result.state = CheckResult::State::Failed;
                result.expected = joined(failures);
            }
        }
        outcome.checks.push_back(std::move(result));
    }
}

auto TestRun::finish(TestResult::State state) -> void {
    outcome.state = state;
    outcome.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    phase = Phase::Done;
    waiting = false;
    // Answers to calls still out go nowhere.
    alive = std::make_shared<int>(0);
}

auto testVerdict(const TestResult& result) -> const char* {
    if (!result.known.empty()) {
        return result.state == TestResult::State::Passed ? "fixed" : "known";
    }
    return testStateName(result.state);
}

auto logTestResult(const TestResult& result) -> void {
    size_t failed = 0;
    size_t known = 0;
    size_t fixed = 0;
    for (const auto& check : result.checks) {
        if (check.state == CheckResult::State::Failed) {
            failed++;
            LOG_WARNING("Test", "TestCheckFailed", result.name).text(std::format("  {} {}: expected {}, actual {}", result.name, check.where, check.expected, check.actual.dump()));
        } else if (check.state == CheckResult::State::Known) {
            known++;
            LOG_EVENT("Test", "TestCheckKnown", result.name).text(std::format("  {} {}: known ({}), actual {}", result.name, check.where, check.known, check.actual.dump()));
        } else if (check.state == CheckResult::State::Fixed) {
            fixed++;
            LOG_EVENT("Test", "TestCheckFixed", result.name).text(std::format("  {} {}: fixed, it passes ({})", result.name, check.where, check.known));
        }
    }
    auto counts = std::format("{} checks, {} failed, {} known, {} fixed, {:.1f} s", result.checks.size(), failed, known, fixed, result.ms / 1000.0);
    auto error = result.error.empty() ? std::string() : std::format("; {}", result.error);
    if (!result.known.empty() && result.state == TestResult::State::Passed) {
        LOG_EVENT("Test", "TestFixed", result.name).text(std::format("fixed {}: it passes ({}): {}", result.name, result.known, counts));
        return;
    }
    if (!result.known.empty()) {
        LOG_EVENT("Test", "TestKnown", result.name).text(std::format("known {}: {} ({}): {}{}", result.name, testStateName(result.state), result.known, counts, error));
        return;
    }
    switch (result.state) {
        case TestResult::State::Passed:
            LOG_EVENT("Test", "TestPassed", result.name).text(std::format("passed {}: {}", result.name, counts)).field("checks", (int64_t) result.checks.size()).field("known", (int64_t) known).field("fixed", (int64_t) fixed);
            break;
        case TestResult::State::TimedOut:
            LOG_WARNING("Test", "TestTimedOut", result.name).text(std::format("timed out {}: {}{}", result.name, counts, error));
            break;
        case TestResult::State::Failed:
        case TestResult::State::Running:
            LOG_WARNING("Test", "TestFailed", result.name).text(std::format("failed {}: {}{}", result.name, counts, error)).field("failed", (int64_t) failed);
            break;
    }
}
