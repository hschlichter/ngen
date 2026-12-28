// ngen-test: runs the engine's tests, each an expect.json beside a test scene, against one headless view (src/testrunner/README.md).
//
//   ngen-test [names...] [--view=<pid>] [--output=FILE] [--validation] [--self-test]
//
// The tests are those the asset catalog lists (every expect.json under its roots), or the named ones (a test's name is its folder's). It
// needs the asset server running in its working directory, as the view does. It starts the view and opens each test's scene in it in turn,
// starting it again after a test that ends it or runs past its time limit; --view runs them in a running view instead. It writes the results
// as JSON and the screenshots under .ngen-test/<run>/<test>/, and exits 0 when no test failed (a known check counts as passing), 1 when one
// did, 2 when the tests couldn't run, 3 on a usage error.

#include "childprocess.h"
#include "log.h"
#include "rpcclient.h"
#include "rpcdiscovery.h"
#include "rpctestlink.h"
#include "selftest.h"
#include "testcase.h"
#include "testrun.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

constexpr int exitPassed = 0;
constexpr int exitFailed = 1;
constexpr int exitCouldNotRun = 2;
constexpr int exitUsage = 3;
// How long a view started has to list its endpoint, and a catalog to finish its walk.
constexpr auto startLimit = std::chrono::seconds(60);

struct Options {
    std::vector<std::string> names;
    int viewPid = 0;
    std::string output = "test-results.json";
    bool validation = false;
    bool selfTest = false;
};

auto parseOptions(int argc, char** argv) -> std::optional<Options> {
    Options options;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg.starts_with("--view=")) {
            options.viewPid = std::atoi(arg.c_str() + 7);
        } else if (arg.starts_with("--output=")) {
            options.output = arg.substr(9);
        } else if (arg == "--validation") {
            options.validation = true;
        } else if (arg == "--self-test") {
            options.selfTest = true;
        } else if (arg.starts_with("-")) {
            std::println(stderr, "ngen-test: unknown flag {}\nusage: ngen-test [names...] [--view=<pid>] [--output=FILE] [--validation] [--self-test]", arg);
            return std::nullopt;
        } else {
            options.names.push_back(arg);
        }
    }
    return options;
}

auto findEndpoint(const std::string& kind, int pid) -> std::optional<RpcEndpointInfo> {
    for (const auto& endpoint : listRpcEndpoints()) {
        if (endpoint.kind == kind && (pid == 0 || endpoint.pid == pid)) {
            return endpoint;
        }
    }
    return std::nullopt;
}

// Every expect.json the asset catalog lists, once its walk at start finished.
auto listTests(const RpcEndpointInfo& server) -> std::expected<std::vector<std::string>, std::string> {
    RpcClient client;
    if (auto connected = client.connect(server.port); !connected) {
        return std::unexpected(std::format("can't reach the asset server: {}", connected.error()));
    }
    auto deadline = std::chrono::steady_clock::now() + startLimit;
    while (true) {
        auto response = client.call("asset.catalog", {{"match", "expect.json"}, {"limit", 5000}});
        if (!response) {
            return std::unexpected(std::format("asset.catalog: {}", response.error()));
        }
        const auto& message = response->message;
        if (!message.contains("result")) {
            return std::unexpected(std::format("asset.catalog: {}", message.dump()));
        }
        const auto& result = message["result"];
        if (result.value("walked", false) || std::chrono::steady_clock::now() > deadline) {
            std::vector<std::string> tests;
            for (const auto& entry : result.value("entries", Json::array())) {
                tests.push_back(entry.value("path", std::string()));
            }
            return tests;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

// The view the tests run in: one ngen-test started (`process` running), or one named by --view.
struct View {
    ChildProcess process;
    std::unique_ptr<RpcTestLink> link;
    int pid = 0;
};

// `number`: the views this run started before, so each one's output has a file of its own.
auto startView(const fs::path& runDir, bool validation, int number) -> std::expected<View, std::string> {
    View view;
    auto binary = fs::canonical("/proc/self/exe").parent_path() / "ngen-view";
    std::vector<std::string> args = {"--headless"};
    if (validation) {
        args.push_back("--validation");
    }
    auto logPath = (runDir / std::format("view{}.log", number)).string();
    if (auto started = view.process.start({.binary = binary.string(), .args = args, .logPath = logPath, .passFd = -1, .passAs = 3}); !started) {
        return std::unexpected(started.error());
    }
    view.pid = view.process.pid();
    auto deadline = std::chrono::steady_clock::now() + startLimit;
    while (true) {
        if (auto ended = view.process.poll()) {
            return std::unexpected(std::format("ngen-view ended at start-up ({}); its output is in {}", *ended, logPath));
        }
        if (auto endpoint = findEndpoint("view", view.pid)) {
            view.link = std::make_unique<RpcTestLink>();
            if (auto connected = view.link->connect(endpoint->port); !connected) {
                return std::unexpected(std::format("can't reach ngen-view {}: {}", view.pid, connected.error()));
            }
            LOG_EVENT("Test", "ViewStarted", std::to_string(view.pid)).text(std::format("ngen-view {} started, headless{}, its output in {}", view.pid, validation ? " with validation" : "", logPath)).field("pid", (int64_t) view.pid);
            return view;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            view.process.kill();
            return std::unexpected(std::format("ngen-view {} listed no endpoint in {} s", view.pid, startLimit.count()));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

auto attachView(int pid) -> std::expected<View, std::string> {
    auto endpoint = findEndpoint("view", pid);
    if (!endpoint) {
        return std::unexpected(std::format("no ngen-view {} in this directory", pid));
    }
    View view;
    view.pid = pid;
    view.link = std::make_unique<RpcTestLink>();
    if (auto connected = view.link->connect(endpoint->port); !connected) {
        return std::unexpected(std::format("can't reach ngen-view {}: {}", pid, connected.error()));
    }
    return view;
}

// Ends a view ngen-test started: asked to, then made to.
auto stopView(View& view) -> void {
    view.link.reset();
    if (!view.process.running()) {
        return;
    }
    view.process.terminate();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!view.process.poll()) {
        if (std::chrono::steady_clock::now() > deadline) {
            view.process.kill();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

auto report(const TestResult& result) -> void {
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

auto runName() -> std::string {
    auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
    localtime_r(&now, &local);
    return std::format("{:04}{:02}{:02}-{:02}{:02}{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
}

} // namespace

auto main(int argc, char** argv) -> int {
    auto options = parseOptions(argc, argv);
    if (!options) {
        return exitUsage;
    }
    if (options->selfTest) {
        auto failures = runSelfTest();
        for (const auto& failure : failures) {
            std::println(stderr, "self-test: {}", failure);
        }
        std::println("self-test: {}", failures.empty() ? "every case came out right" : std::format("{} cases came out wrong", failures.size()));
        return failures.empty() ? exitPassed : exitFailed;
    }
    auto server = findEndpoint("asset", 0);
    if (!server) {
        LOG_ERROR("Test", "NoAssetServer", "ngen-test").text("no asset server in this directory: start one here first (./ngen-cli asset-server &)");
        return exitCouldNotRun;
    }
    auto listed = listTests(*server);
    if (!listed) {
        LOG_ERROR("Test", "TestsNotListed", "ngen-test").text(listed.error());
        return exitCouldNotRun;
    }
    std::vector<TestCase> tests;
    // A test whose expect.json can't be read fails; the rest run.
    std::vector<TestResult> unreadable;
    for (const auto& expect : *listed) {
        auto name = fs::path(expect).parent_path().filename().string();
        bool named = options->names.empty() || std::ranges::find(options->names, name) != options->names.end();
        if (!named) {
            continue;
        }
        auto test = readTestCase(expect);
        if (!test) {
            unreadable.push_back(TestResult{.name = name, .scene = {}, .state = TestResult::State::Failed, .error = test.error(), .checks = {}, .screenshots = Json::array(), .ms = 0.0});
            continue;
        }
        tests.push_back(std::move(*test));
    }
    for (const auto& name : options->names) {
        bool found = std::ranges::any_of(tests, [&name](const TestCase& test) { return test.name == name; }) || std::ranges::any_of(unreadable, [&name](const TestResult& result) { return result.name == name; });
        if (!found) {
            LOG_ERROR("Test", "TestNotFound", name).text(std::format("no test {}: the catalog lists no {}/expect.json", name, name));
            return exitCouldNotRun;
        }
    }
    auto runDir = fs::path(".ngen-test") / runName();
    std::error_code ec;
    fs::create_directories(runDir, ec);
    LOG_EVENT("Test", "TestsListed", "ngen-test").text(std::format("{} tests to run, results under {}", tests.size() + unreadable.size(), runDir.string())).field("tests", (int64_t) (tests.size() + unreadable.size()));

    std::optional<View> view;
    int viewsStarted = 0;
    auto results = Json::array();
    size_t passed = 0;
    size_t failed = 0;
    size_t timedOut = 0;
    size_t knownTests = 0; // failed or timed out by a known problem (TestCase::known)
    for (const auto& result : unreadable) {
        report(result);
        results.push_back(result.json());
        failed++;
    }
    for (const auto& test : tests) {
        if (!view) {
            auto ready = options->viewPid != 0 ? attachView(options->viewPid) : startView(runDir, options->validation, ++viewsStarted);
            if (!ready) {
                LOG_ERROR("Test", "ViewNotStarted", "ngen-test").text(ready.error());
                return exitCouldNotRun;
            }
            view = std::move(*ready);
        }
        LOG_EVENT("Test", "TestStarted", test.name).text(std::format("running {} ({})", test.name, test.sceneId));
        TestRun run(test, *view->link, (runDir / test.name).string());
        fs::create_directories(runDir / test.name, ec);
        while (!run.done()) {
            view->link->poll();
            run.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto& result = run.result();
        report(result);
        results.push_back(result.json());
        if (result.state == TestResult::State::Passed) {
            passed++;
        } else if (!result.known.empty()) {
            knownTests++;
        } else if (result.state == TestResult::State::TimedOut) {
            timedOut++;
        } else {
            failed++;
        }
        // A view that ended, or hangs past a test's limit, is started again for the next test; one named by --view isn't ngen-test's to.
        bool broken = result.state == TestResult::State::TimedOut || !view->link->connected();
        if (broken && options->viewPid == 0) {
            stopView(*view);
            view.reset();
            LOG_EVENT("Test", "ViewRestarted", test.name).text(std::format("ngen-view stopped after {}; the next test starts another", test.name));
        } else if (broken) {
            LOG_WARNING("Test", "ViewBroken", test.name).text(std::format("ngen-view {} {} after {}; the tests after it may fail", options->viewPid, view->link->connected() ? "hangs" : "ended", test.name));
        }
    }
    if (view && options->viewPid == 0) {
        stopView(*view);
    }
    auto summary = Json{{"tests", results.size()}, {"passed", passed}, {"failed", failed}, {"timedOut", timedOut}, {"known", knownTests}};
    std::ofstream file(options->output);
    file << Json{{"run", runDir.string()}, {"validation", options->validation}, {"summary", summary}, {"tests", results}}.dump(2) << "\n";
    LOG_EVENT("Test", "TestsRun", "ngen-test")
        .text(std::format("{} tests: {} passed, {} failed, {} timed out, {} known; results in {}", results.size(), passed, failed, timedOut, knownTests, options->output))
        .field("passed", (int64_t) passed)
        .field("known", (int64_t) knownTests)
        .field("failed", (int64_t) failed)
        .field("timedOut", (int64_t) timedOut);
    return failed + timedOut == 0 ? exitPassed : exitFailed;
}
