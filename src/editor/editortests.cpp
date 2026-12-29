#include "editortests.h"

#include "appshell.h"
#include "consolecommands.h"
#include "editorassets.h"
#include "editorsession.h"
#include "editortext.h"
#include "editorviews.h"
#include "icons.h"
#include "log.h"
#include "rpcrecords.h"
#include "rpcregistry.h"
#include "uistyle.h"
#include "viewpane.h"

// The PNG reader for the screenshots shown; stb_image's own functions some builds leave unused.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma clang diagnostic pop

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <sstream>

using Json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr const char* resultsFile = ".ngen-editor/tests/results.json";
constexpr const char* shotsDirectory = ".ngen-editor/tests";

auto nowNs() -> uint64_t {
    return (uint64_t) std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// A verdict's colour in the pane: passed and fixed green, known amber, failed, timed out and refused red, the rest dim.
auto verdictColor(const std::string& state) -> ImVec4 {
    if (state == "passed" || state == "fixed") {
        return uistyle::addedColor;
    }
    if (state == "known") {
        return uistyle::changedColor;
    }
    if (state == "failed" || state == "timedOut" || state == "refused") {
        return uistyle::errorColor;
    }
    if (state == "running") {
        return uistyle::lodColor;
    }
    return ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
}

auto countChecks(const Json& result, const char* state) -> size_t {
    if (!result.is_object()) {
        return 0;
    }
    return (size_t) std::ranges::count_if(result.value("checks", Json::array()), [state](const Json& check) { return check.value("state", std::string()) == state; });
}

auto previousOf(const std::string& path) -> std::string {
    auto at = fs::path(path);
    return (at.parent_path() / "previous" / at.filename()).generic_string();
}

// The screenshot of a test's run before, kept beside this run's: the PNG a screenshot is about to replace moves to previous/ beside it.
auto keepPrevious(const std::string& path) -> void {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        return;
    }
    auto previous = fs::path(previousOf(path));
    fs::create_directories(previous.parent_path(), ec);
    fs::rename(path, previous, ec);
}

} // namespace

EditorTestLink::EditorTestLink(EditorSession& editorSession, ViewPane& pane) : session(editorSession), viewPane(pane) {
}

auto EditorTestLink::call(const std::string& method, const Json& params, Answered answered) -> void {
    if (method == "view.screenshot") {
        keepPrevious(params.value("path", std::string()));
    }
    rpc.call(method, params, std::move(answered));
}

auto EditorTestLink::openScene(const std::string& sceneId, const std::string& camera, Answered answered) -> void {
    if (auto error = session.open(sceneId)) {
        failures.push_back([answered, text = std::format("the editor can't open {}: {}", sceneId, *error)] { answered(std::unexpected(text)); });
        return;
    }
    auto view = std::make_shared<ViewAnswer>();
    viewPane.openScene(session.viewSceneId(), session.openRevision(), camera, [view](const rpc::Json&, const std::string& error) {
        std::lock_guard lock(view->mutex);
        view->answered = true;
        view->error = error;
    });
    opening = Opening{.scene = sceneId, .answered = std::move(answered), .view = view};
}

auto EditorTestLink::poll() -> void {
    rpc.poll();
    auto refusedAtOnce = std::exchange(failures, {});
    for (const auto& answer : refusedAtOnce) {
        answer();
    }
    if (!opening || session.opening()) {
        return;
    }
    std::string viewError;
    {
        std::lock_guard lock(opening->view->mutex);
        if (!opening->view->answered) {
            return;
        }
        viewError = opening->view->error;
    }
    auto open = std::move(*opening);
    opening.reset();
    if (!viewError.empty()) {
        open.answered(std::unexpected(std::format("view.scene.open: {}", viewError)));
        return;
    }
    if (session.sceneId() != open.scene || !session.stage().isOpen()) {
        open.answered(std::unexpected(std::format("the editor couldn't open {} (EditorSceneOpenFailed in its log says why)", open.scene)));
        return;
    }
    auto opinions = session.pending().size();
    if (opinions > 0) {
        refusal = std::format("{}'s edits layer holds {} opinion{}: Apply or Discard them in the Changes pane before its test runs", open.scene, opinions, opinions == 1 ? "" : "s");
        open.answered(std::unexpected(refusal));
        return;
    }
    open.answered(Json::object());
}

EditorTests::~EditorTests() = default;

auto EditorTests::start() -> void {
    std::ifstream file(resultsFile);
    if (!file) {
        return;
    }
    auto json = Json::parse(file, nullptr, false);
    if (!json.is_object() || !json.contains("tests") || !json["tests"].is_object()) {
        return;
    }
    // A result is an object; anything else in a file edited by hand is left out.
    for (const auto& [name, result] : json["tests"].items()) {
        if (result.is_object()) {
            kept[name] = result;
        }
    }
}

auto EditorTests::find(const std::string& name) -> Test* {
    auto found = std::ranges::find_if(listed, [&name](const Test& test) { return test.name == name; });
    return found == listed.end() ? nullptr : &*found;
}

auto EditorTests::list(EditorAssets& assets) -> void {
    auto asked = assets.call("asset.catalog", {{"match", "expect.json"}, {"limit", 5000}}, [this](const EditorAssets::Answer& answer) {
        listing = false;
        if (!answer) {
            listError = answer.error();
            return;
        }
        listError.clear();
        listedOnce = true;
        std::vector<Test> fresh;
        for (const auto& entry : answer->value("entries", Json::array())) {
            auto expect = entry.value("path", std::string());
            auto name = fs::path(expect).parent_path().filename().string();
            Test test{.name = name, .expect = expect};
            if (auto* before = find(name)) {
                test.state = before->state;
                test.result = before->result;
            } else if (kept.contains(name)) {
                test.result = kept[name];
                test.state = test.result.value("verdict", std::string("idle"));
            }
            fresh.push_back(std::move(test));
        }
        std::ranges::sort(fresh, [](const Test& a, const Test& b) { return a.name < b.name; });
        listed = std::move(fresh);
    });
    if (asked) {
        listing = true;
        listWanted = false;
        lastList = std::chrono::steady_clock::now();
    }
}

auto EditorTests::update(appshell::Shell& shell, EditorAssets& assets, EditorSession& session, EditorViews& views, ViewPane& viewPane) -> void {
    // The tests listed again at any change to the catalog, at most once a second, and at a new connection to the asset server.
    auto changes = assets.catalogChanges();
    auto connections = assets.connections();
    if (changes != changesSeen || connections != connectionSeen) {
        changesSeen = changes;
        connectionSeen = connections;
        listWanted = true;
    }
    if (listWanted && !listing && std::chrono::steady_clock::now() - lastList >= std::chrono::seconds(1)) {
        list(assets);
    }
    if (!runActive) {
        return;
    }
    if (!sizeSet) {
        sizeBefore = viewPane.fixedSize();
        viewPane.setFixedSize(runWidth, runHeight);
        sizeSet = true;
        shell.publish("tests.changed", {{"running", true}, {"queued", Json(std::vector<std::string>(queue.begin(), queue.end()))}});
    }
    if (current) {
        link->poll();
        current->update();
        if (current->done() || stopAsked) {
            finish(shell, viewPane);
        }
        return;
    }
    if (stopAsked) {
        endRun(shell, viewPane);
        return;
    }
    startNext(shell, session, views, viewPane);
}

auto EditorTests::startNext(appshell::Shell& shell, EditorSession& session, EditorViews& views, ViewPane& viewPane) -> void {
    if (queue.empty()) {
        endRun(shell, viewPane);
        return;
    }
    // A view to run in: one that ended by itself is started again, without its scene, which may have ended it.
    auto pid = viewPane.viewPid();
    if (pid == 0) {
        const auto* process = viewPane.viewProcess();
        if (process != nullptr && process->state() == ViewProcess::State::Stopped && !process->wanted()) {
            viewPane.restartWithoutScene();
        }
        waitingFor = "the hosted view to start";
        return;
    }
    if (viewPane.shownSize() != std::pair<uint32_t, uint32_t>(runWidth, runHeight)) {
        waitingFor = std::format("the view to render at {} by {}", runWidth, runHeight);
        return;
    }
    if (!link || linkPid != pid || !link->connected()) {
        uint16_t port = 0;
        for (const auto& view : views.views()) {
            if (view.pid == pid) {
                port = view.port;
            }
        }
        if (port == 0) {
            waitingFor = std::format("the view's endpoint (pid {}) to be listed", pid);
            return;
        }
        if (std::chrono::steady_clock::now() < linkRetryAt) {
            return;
        }
        link = std::make_unique<EditorTestLink>(session, viewPane);
        linkPid = pid;
        if (auto connected = link->connect(port); !connected) {
            waitingFor = std::format("a connection to the view (pid {}), tried again each second: {}", pid, connected.error());
            linkRetryAt = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            link.reset();
            return;
        }
    }
    waitingFor.clear();
    auto name = queue.front();
    queue.pop_front();
    auto* test = find(name);
    if (test == nullptr) {
        return;
    }
    auto testCase = readTestCase(test->expect);
    if (!testCase) {
        TestResult unreadable{.name = name, .scene = {}, .state = TestResult::State::Failed, .error = testCase.error(), .checks = {}, .screenshots = Json::array(), .ms = 0.0};
        logTestResult(unreadable);
        test->result = unreadable.json();
        test->result["verdict"] = "failed";
        test->result["finishedNs"] = nowNs();
        test->state = "failed";
        kept[name] = test->result;
        runCounts.failed++;
        save();
        shell.publish("tests.changed", {{"name", name}, {"state", test->state}});
        return;
    }
    auto directory = fs::path(shotsDirectory) / name;
    test->state = "running";
    currentName = name;
    LOG_EVENT("Test", "TestStarted", name).text(std::format("running {} ({}) in the hosted view (pid {})", name, testCase->sceneId, pid)).field("pid", (int64_t) pid);
    current = std::make_unique<TestRun>(std::move(*testCase), *link, directory.generic_string());
    shell.publish("tests.changed", {{"name", name}, {"state", test->state}});
}

auto EditorTests::finish(appshell::Shell& shell, ViewPane& viewPane) -> void {
    auto result = current->result();
    bool stopped = !current->done();
    auto refusal = link->takeRefusal();
    std::string verdict;
    if (stopped) {
        verdict = "stopped";
        result.error = "stopped by tests.stop";
        LOG_EVENT("Test", "TestStopped", currentName).text(std::format("stopped {} at step {}", currentName, current->stepIndex()));
    } else if (!refusal.empty()) {
        verdict = "refused";
        result.error = refusal;
        LOG_WARNING("Test", "TestRefused", currentName).text(std::format("refused {}: {}", currentName, refusal));
    } else {
        verdict = testVerdict(result);
        logTestResult(result);
    }
    // A test stopped before its scene was ready leaves the view composing a scene that may never be.
    bool broken = result.state == TestResult::State::TimedOut || !link->connected() || (stopped && current->opening());
    current.reset();
    if (auto* test = find(currentName)) {
        test->result = result.json();
        test->result["verdict"] = verdict;
        test->result["finishedNs"] = nowNs();
        test->state = verdict;
        kept[currentName] = test->result;
    }
    if (verdict == "passed" || verdict == "fixed") {
        runCounts.passed++;
    } else if (verdict == "known") {
        runCounts.known++;
    } else if (verdict == "timedOut") {
        runCounts.timedOut++;
    } else if (verdict == "failed") {
        runCounts.failed++;
    } else {
        runCounts.other++;
    }
    save();
    shell.publish("tests.changed", {{"name", currentName}, {"state", verdict}});
    // A view that hangs past a test's limit, ended, or was left opening a scene, is started again for the next test, without the scene that
    // may hang or end it again.
    if (broken) {
        link.reset();
        linkPid = 0;
        viewPane.restartWithoutScene();
        LOG_EVENT("Test", "ViewRestarted", currentName).text(std::format("the hosted view was started again after {}, with no scene", currentName));
    }
    currentName.clear();
}

auto EditorTests::endRun(appshell::Shell& shell, ViewPane& viewPane) -> void {
    for (auto& test : listed) {
        if (test.state == "queued") {
            test.state = test.result.is_object() ? test.result.value("verdict", std::string("idle")) : std::string("idle");
        }
    }
    queue.clear();
    runActive = false;
    stopAsked = false;
    waitingFor.clear();
    // The link's log subscription would gather the view's events until the next run: it goes with the run.
    link.reset();
    linkPid = 0;
    if (sizeSet) {
        viewPane.setFixedSize(sizeBefore.first, sizeBefore.second);
        sizeSet = false;
    }
    auto total = runCounts.passed + runCounts.failed + runCounts.timedOut + runCounts.known + runCounts.other;
    LOG_EVENT("Test", "TestsRun", "editor")
        .text(std::format("{} tests: {} passed, {} failed, {} timed out, {} known, {} stopped or refused; results in {}", total, runCounts.passed, runCounts.failed, runCounts.timedOut, runCounts.known, runCounts.other, resultsFile))
        .field("passed", (int64_t) runCounts.passed)
        .field("known", (int64_t) runCounts.known)
        .field("failed", (int64_t) runCounts.failed)
        .field("timedOut", (int64_t) runCounts.timedOut);
    shell.publish("tests.changed", {{"running", false}});
}

auto EditorTests::run(const std::vector<std::string>& names, EditorSession& session) -> std::optional<std::string> {
    if (runActive) {
        return "a run is under way: tests.stop ends it";
    }
    if (!listedOnce) {
        return "the asset catalog hasn't listed the tests yet";
    }
    std::vector<std::string> chosen;
    for (const auto& name : names) {
        if (find(name) == nullptr) {
            return std::format("no test {}: the catalog lists no {}/expect.json", name, name);
        }
        chosen.push_back(name);
    }
    if (chosen.empty()) {
        for (const auto& test : listed) {
            chosen.push_back(test.name);
        }
    }
    if (chosen.empty()) {
        return "the catalog lists no tests";
    }
    // Each test opens its scene in the editor: what isn't saved in the scene open now would go.
    if (auto busy = session.stage().busy()) {
        return std::format("the stage is busy ({}): run the tests once it is done", *busy);
    }
    if (session.stage().isOpen()) {
        for (const auto& layer : session.stage().layers()) {
            if (layer.dirty) {
                return std::format("{} has edits not saved, which opening a test's scene would drop: save them first", layer.name);
            }
        }
    }
    for (const auto& name : chosen) {
        find(name)->state = "queued";
        queue.push_back(name);
    }
    runActive = true;
    stopAsked = false;
    runCounts = {};
    LOG_EVENT("Test", "TestsListed", "editor").text(std::format("{} tests to run in the hosted view, at {} by {}", chosen.size(), runWidth, runHeight)).field("tests", (int64_t) chosen.size());
    return std::nullopt;
}

auto EditorTests::stop() -> void {
    if (runActive) {
        stopAsked = true;
    }
}

auto EditorTests::result(const std::string& name) const -> std::optional<Json> {
    for (const auto& test : listed) {
        if (test.name == name) {
            return test.result;
        }
    }
    return std::nullopt;
}

auto EditorTests::setView(const Json& params) -> std::optional<std::string> {
    if (params.contains("select")) {
        auto name = params["select"].get<std::string>();
        if (!name.empty() && find(name) == nullptr) {
            return std::format("no test {}: the catalog lists no {}/expect.json", name, name);
        }
        selected = name;
    }
    if (params.contains("detailsHeight") && params["detailsHeight"].get<double>() < 0.0) {
        return "detailsHeight: pixels, 0 or more";
    }
    if (params.contains("details")) {
        detailsShown = params["details"].get<bool>();
    }
    if (params.contains("detailsHeight")) {
        detailsHeight = params["detailsHeight"].get<float>();
    }
    return std::nullopt;
}

auto EditorTests::save() const -> void {
    std::error_code ec;
    fs::create_directories(fs::path(resultsFile).parent_path(), ec);
    std::ofstream file(resultsFile);
    file << Json{{"tests", kept}}.dump(2) << "\n";
}

auto EditorTests::record() const -> Json {
    auto tests = Json::array();
    for (const auto& test : listed) {
        auto entry = Json{{"name", test.name}, {"expect", test.expect}, {"state", test.state}};
        if (test.result.is_object()) {
            entry["checks"] = test.result.value("checks", Json::array()).size();
            entry["failed"] = countChecks(test.result, "failed");
            entry["known"] = countChecks(test.result, "known");
            entry["fixed"] = countChecks(test.result, "fixed");
            entry["ms"] = test.result.value("ms", 0.0);
            entry["finishedNs"] = test.result.value("finishedNs", (uint64_t) 0);
            if (test.result.contains("error")) {
                entry["error"] = test.result["error"];
            }
        }
        tests.push_back(std::move(entry));
    }
    auto run = Json{
        {"active", runActive},
        {"queue", Json(std::vector<std::string>(queue.begin(), queue.end()))},
        {"current", currentName.empty() ? Json(nullptr) : Json{{"name", currentName}, {"step", current ? current->stepIndex() : 0}}},
        {"waitingFor", waitingFor},
        {"size", Json::array({runWidth, runHeight})},
        {"viewPid", linkPid},
        {"counts", {{"passed", runCounts.passed}, {"failed", runCounts.failed}, {"timedOut", runCounts.timedOut}, {"known", runCounts.known}, {"other", runCounts.other}}},
    };
    return {
        {"listed", listedOnce},
        {"listError", listError},
        {"results", resultsFile},
        {"tests", tests},
        {"run", run},
        {"selected", selected},
        {"details", detailsShown},
        {"detailsHeight", detailsHeight},
    };
}

auto EditorTests::releaseShots(appshell::Shell& shell) -> void {
    for (auto& shot : shots) {
        shell.destroyTexture(shot.texture);
    }
    shots.clear();
}

auto EditorTests::drawShot(appshell::Shell& shell, const std::string& path, float width) -> void {
    auto found = std::ranges::find_if(shots, [&path](const Shot& shot) { return shot.path == path; });
    if (found == shots.end()) {
        Shot shot;
        shot.path = path;
        std::error_code ec;
        if (!fs::exists(path, ec)) {
            shot.error = "none kept";
        } else {
            shot.pixels = std::make_shared<Shot::Pixels>();
            shot.loading = true;
            auto pixels = shot.pixels;
            shot.fence = JobSystem::submit(
                [pixels, path] {
                    int channels = 0;
                    auto* rgba = stbi_load(path.c_str(), &pixels->width, &pixels->height, &channels, 4);
                    if (rgba == nullptr) {
                        pixels->error = std::format("can't read it: {}", stbi_failure_reason());
                        return;
                    }
                    // The shell's textures take B, G, R, A.
                    auto count = (size_t) pixels->width * (size_t) pixels->height;
                    pixels->bgra.resize(count * 4);
                    for (size_t i = 0; i < count; i++) {
                        pixels->bgra[i * 4 + 0] = rgba[i * 4 + 2];
                        pixels->bgra[i * 4 + 1] = rgba[i * 4 + 1];
                        pixels->bgra[i * 4 + 2] = rgba[i * 4 + 0];
                        pixels->bgra[i * 4 + 3] = rgba[i * 4 + 3];
                    }
                    stbi_image_free(rgba);
                },
                "TestScreenshotRead",
                JobKind::Background);
        }
        shots.push_back(std::move(shot));
        found = shots.end() - 1;
    }
    auto& shot = *found;
    if (shot.loading && shot.fence.ready()) {
        shot.loading = false;
        if (!shot.pixels->error.empty()) {
            shot.error = shot.pixels->error;
        } else {
            shot.texture = shell.createTexture((uint32_t) shot.pixels->width, (uint32_t) shot.pixels->height);
            shot.width = shot.pixels->width;
            shot.height = shot.pixels->height;
            if (shot.texture == ImTextureID_Invalid || !shell.updateTexture(shot.texture, shot.pixels->bgra.data(), (uint32_t) shot.width * 4)) {
                shot.error = "can't make a texture for it";
            }
        }
        shot.pixels.reset();
    }
    if (!shot.error.empty()) {
        ImGui::TextDisabled("%s", shot.error.c_str());
        return;
    }
    if (shot.loading || shot.texture == ImTextureID_Invalid) {
        ImGui::TextDisabled("reading %s", path.c_str());
        return;
    }
    auto height = width * (float) shot.height / (float) std::max(shot.width, 1);
    ImGui::Image(shot.texture, ImVec2(width, height));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s, %d by %d", path.c_str(), shot.width, shot.height);
    }
}

auto EditorTests::drawDetails(appshell::Shell& shell) -> void {
    auto* test = find(selected);
    if (test == nullptr) {
        ImGui::TextDisabled("Select a test to see its checks, its log's allowances and its screenshots");
        return;
    }
    ImGui::TextUnformatted(test->name.c_str());
    ImGui::SameLine();
    uistyle::chip(test->state.c_str(), verdictColor(test->state));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", test->expect.c_str());
    const auto& result = test->result;
    if (!result.is_object()) {
        ImGui::TextDisabled("Not run yet: Run runs it in the 3D View");
        return;
    }
    ImGui::TextDisabled("%s, %.1f s, finished %s", result.value("scene", std::string()).c_str(), result.value("ms", 0.0) / 1000.0, dateText(result.value("finishedNs", (uint64_t) 0)).c_str());
    if (result.contains("known")) {
        ImGui::TextColored(uistyle::changedColor, "known: %s", result["known"].get<std::string>().c_str());
    }
    if (result.contains("error")) {
        ImGui::TextColored(uistyle::errorColor, "%s", result["error"].get<std::string>().c_str());
    }
    // The checks: the record's paths, the steps that failed and the log's allowances, each with what was expected and what came.
    const auto& checks = result.value("checks", Json::array());
    auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV;
    if (!checks.empty() && ImGui::BeginTable("##testchecks", 4, flags)) {
        ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.5f);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableSetupColumn("Expected", ImGuiTableColumnFlags_WidthStretch, 0.3f);
        ImGui::TableSetupColumn("Actual", ImGuiTableColumnFlags_WidthStretch, 0.3f);
        ImGui::TableHeadersRow();
        for (const auto& check : checks) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            auto state = check.value("state", std::string());
            ImGui::TextColored(verdictColor(state), "%s", state.c_str());
            if (check.contains("known") && ImGui::IsItemHovered()) {
                ImGui::SetTooltip("known: %s", check["known"].get<std::string>().c_str());
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", check.value("where", std::string()).c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextWrapped("%s", check.value("expected", std::string()).c_str());
            ImGui::TableSetColumnIndex(3);
            auto actual = check.contains("actual") ? check["actual"].dump() : std::string();
            ImGui::TextWrapped("%s", actual.c_str());
        }
        ImGui::EndTable();
    }
    // The screenshots, this run's beside the run's before, read when the details first show them.
    auto shotsKey = std::format("{} {}", test->name, result.value("finishedNs", (uint64_t) 0));
    if (shotsKey != shotsFor) {
        releaseShots(shell);
        shotsFor = shotsKey;
    }
    for (const auto& screenshot : result.value("screenshots", Json::array())) {
        auto path = screenshot.value("path", std::string());
        ImGui::Spacing();
        ImGui::TextUnformatted(fs::path(path).filename().string().c_str());
        auto half = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        ImGui::BeginGroup();
        ImGui::TextDisabled("this run");
        drawShot(shell, path, half);
        ImGui::EndGroup();
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextDisabled("the run before");
        drawShot(shell, previousOf(path), half);
        ImGui::EndGroup();
    }
}

auto EditorTests::draw(appshell::Shell& shell, EditorSession& session) -> void {
    bool none = listed.empty();
    ImGui::BeginDisabled(runActive || none);
    if (ImGui::Button("Run all")) {
        auto error = run({}, session);
        lastError = error.value_or(std::string());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(selected.empty());
    if (ImGui::Button("Run")) {
        auto error = run({selected}, session);
        lastError = error.value_or(std::string());
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!runActive);
    if (ImGui::Button("Stop")) {
        stop();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    float statusX = ImGui::GetCursorPosX();
    if (!listError.empty()) {
        ImGui::TextColored(uistyle::errorColor, "can't list the tests: %s", listError.c_str());
    } else if (!listedOnce) {
        ImGui::TextDisabled("listing the tests the asset catalog has");
    } else if (runActive) {
        auto done = runCounts.passed + runCounts.failed + runCounts.timedOut + runCounts.known + runCounts.other;
        auto total = done + queue.size() + (current ? 1 : 0);
        if (current) {
            ImGui::TextDisabled("running %s, step %zu (%zu of %zu), at %u by %u", currentName.c_str(), current->stepIndex() + 1, done + 1, total, runWidth, runHeight);
        } else {
            ImGui::TextDisabled("waiting for %s", waitingFor.c_str());
        }
    } else {
        std::map<std::string, size_t> states;
        for (const auto& test : listed) {
            states[test.state]++;
        }
        std::string summary = std::format("{} tests", listed.size());
        for (const auto& [state, count] : states) {
            summary += std::format(", {} {}", count, state);
        }
        ImGui::TextDisabled("%s", summary.c_str());
    }
    ImGui::SameLine(std::max(statusX, ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
    if (uiwidgets::iconButton("##testsdetailstoggle", uiwidgets::Icon::Details, detailsShown ? "Close the details under the list" : "Show the selected test's details under the list", detailsShown)) {
        detailsShown = !detailsShown;
    }
    if (!lastError.empty()) {
        ImGui::TextColored(uistyle::errorColor, "%s", lastError.c_str());
    }

    // The list over the selected test's details, a splitter between them, as the Asset Browser's.
    float splitterHeight = std::floor(ImGui::GetFontSize() * 0.5f);
    float itemSpacing = ImGui::GetStyle().ItemSpacing.y;
    float detailsMin = ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().WindowPadding.y;
    float detailsFirst = ImGui::GetTextLineHeightWithSpacing() * 14.0f + 2.0f * ImGui::GetStyle().WindowPadding.y;
    float listMin = 4.0f * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ScrollbarSize;
    float below = ImGui::GetContentRegionAvail().y;
    float wanted = detailsHeight > 0.0f ? detailsHeight : detailsFirst;
    float shownDetailsHeight = std::max(detailsMin, std::min(wanted, below - listMin - splitterHeight - 2.0f * itemSpacing));
    float listHeight = detailsShown ? below - shownDetailsHeight - splitterHeight - 2.0f * itemSpacing : below;
    std::string runNow;
    if (uistyle::beginPanel("##testslist", ImVec2(0.0f, listHeight))) {
        auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##tests", 6, flags)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Test", ImGuiTableColumnFlags_WidthStretch, 0.4f);
            ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthStretch, 0.12f);
            ImGui::TableSetupColumn("Checks", ImGuiTableColumnFlags_WidthStretch, 0.1f);
            ImGui::TableSetupColumn("Failed", ImGuiTableColumnFlags_WidthStretch, 0.1f);
            ImGui::TableSetupColumn("Known", ImGuiTableColumnFlags_WidthStretch, 0.1f);
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 0.18f);
            ImGui::TableHeadersRow();
            for (const auto& test : listed) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                bool isSelected = test.name == selected;
                if (ImGui::Selectable(test.name.c_str(), isSelected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    selected = test.name;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !runActive) {
                        runNow = test.name;
                    }
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s: a double click runs it", test.expect.c_str());
                }
                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(verdictColor(test.state), "%s", test.state.c_str());
                if (!test.result.is_object()) {
                    continue;
                }
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%zu", test.result.value("checks", Json::array()).size());
                ImGui::TableSetColumnIndex(3);
                auto failed = countChecks(test.result, "failed");
                if (failed > 0) {
                    ImGui::TextColored(uistyle::errorColor, "%zu", failed);
                } else {
                    ImGui::TextDisabled("0");
                }
                ImGui::TableSetColumnIndex(4);
                ImGui::Text("%zu", countChecks(test.result, "known"));
                ImGui::TableSetColumnIndex(5);
                ImGui::TextDisabled("%.1f s", test.result.value("ms", 0.0) / 1000.0);
            }
            ImGui::EndTable();
        }
    }
    uistyle::endPanel();
    if (detailsShown) {
        uistyle::detailsSplitter("##testssplitter", splitterHeight, shownDetailsHeight, detailsMin, detailsHeight);
        if (uistyle::beginPanel("##testsdetails", ImVec2(0.0f, shownDetailsHeight))) {
            auto start = ImGui::GetCursorPos();
            ImGui::SetCursorPos(ImVec2(start.x + ImGui::GetContentRegionAvail().x - ImGui::GetFontSize(), start.y + ImGui::GetStyle().FramePadding.y));
            if (uiwidgets::smallIconButton("##testsdetailsclose", uiwidgets::Icon::Close, ImGui::GetColorU32(ImGuiCol_TextDisabled), "Close the details; the details button opens them again")) {
                detailsShown = false;
            }
            ImGui::SetCursorPos(start);
            drawDetails(shell);
        }
        uistyle::endPanel();
    } else if (!shots.empty()) {
        releaseShots(shell);
        shotsFor.clear();
    }
    if (!runNow.empty()) {
        auto error = run({runNow}, session);
        lastError = error.value_or(std::string());
    }
}

auto registerTestsCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, EditorTests& tests, EditorSession& session) -> void {
    registry.add(
        {
            .name = "tests.list",
            .summary = "The tests the asset catalog lists (each expect.json under its roots), with each one's state: idle, queued, running, or its last result's",
            .params = {},
            .result = "{tests: [{name, expect, state}]}",
        },
        [&tests](const Json&, RpcResponder responder) {
            auto list = Json::array();
            for (const auto& test : tests.tests()) {
                list.push_back({{"name", test.name}, {"expect", test.expect}, {"state", test.state}});
            }
            responder.respond({{"tests", list}});
        });
    registry.add(
        {
            .name = "tests.run",
            .summary = "Run tests in the 3D View's hosted view, one after another, each opening its scene in the editor; answers once they are queued "
                       "(the tests record and the tests.changed topic follow the run). Refused while a run is under way, for a test scene whose edits "
                       "layer holds opinions (that test only), and while the scene open has layers not saved.",
            .params = {optionalField("names", RpcType::Array, "the tests by name (their folder's); every test listed when left out or empty")},
            .result = "{queued: [name]}",
        },
        [&tests, &session](const Json& params, RpcResponder responder) {
            std::vector<std::string> names;
            for (const auto& name : params.value("names", Json::array())) {
                if (!name.is_string()) {
                    responder.fail(rpc::invalidParams, "names: a list of test names");
                    return;
                }
                names.push_back(name.get<std::string>());
            }
            if (auto error = tests.run(names, session)) {
                responder.fail(rpc::appError, *error);
                return;
            }
            auto queued = Json::array();
            for (const auto& test : tests.tests()) {
                if (test.state == "queued") {
                    queued.push_back(test.name);
                }
            }
            responder.respond({{"queued", queued}});
        });
    registry.add(
        {
            .name = "tests.stop",
            .summary = "End the run: the test running ends as stopped, and no more run",
            .params = {},
            .result = "{}",
        },
        [&tests](const Json&, RpcResponder responder) {
            tests.stop();
            responder.respond(Json::object());
        });
    registry.add(
        {
            .name = "tests.result",
            .summary = "A test's last result: its verdict, every check with its expected and actual value, its screenshots, when it finished",
            .params = {requiredField("name", RpcType::String, "the test's name (its folder's)")},
            .result = "the result as ngen-test's results file holds a test, with verdict and finishedNs; null before its first run",
        },
        [&tests](const Json& params, RpcResponder responder) {
            auto name = params["name"].get<std::string>();
            auto found = tests.result(name);
            if (!found) {
                responder.fail(rpc::appError, std::format("no test {}: the catalog lists no {}/expect.json", name, name));
                return;
            }
            responder.respond(*found);
        });
    registry.add(
        {
            .name = "tests.view",
            .summary = "Set what the Tests pane shows, as its rows and details button do: the test selected, whose checks and screenshots the details show",
            .params = {optionalField("select", RpcType::String, "a test by name; empty selects none"),
                       optionalField("details", RpcType::Bool, "show the details under the list, or close them"),
                       optionalField("detailsHeight", RpcType::Float, "the details' height under the list in pixels, as dragging the splitter sets it; 0 gives them their first height")},
            .result = "the tests record after the change",
        },
        [&tests](const Json& params, RpcResponder responder) {
            if (auto error = tests.setView(params)) {
                responder.fail(rpc::invalidParams, *error);
                return;
            }
            responder.respond(tests.record());
        });
    console.add("tests", "tests.list", ConsoleCommands::none);
    console.add("tests-view", "tests.view", [](const std::string& args) -> std::expected<Json, std::string> {
        // A test's name selects it; "none" selects none.
        auto name = std::string(args);
        std::erase_if(name, [](char c) { return c == ' '; });
        return Json{{"select", name == "none" ? std::string() : name}};
    });
    console.add("test-run", "tests.run", [](const std::string& args) -> std::expected<Json, std::string> {
        // The names, separated by spaces; none runs every test.
        auto names = Json::array();
        std::istringstream words(args);
        std::string name;
        while (words >> name) {
            names.push_back(name);
        }
        return Json{{"names", names}};
    });
    console.add("test-stop", "tests.stop", ConsoleCommands::none);
    records.add("tests",
                "the Tests pane: whether the catalog's tests are listed, each test's state and its last result's counts (checks, failed, known, fixed, time, "
                "finished), the run (active, the queue, the test running and its step, what the next waits for, the size it renders at, the view, its "
                "counts), the selected test and whether the details are shown",
                [&tests](RpcResponder responder) {
                    responder.respond(tests.record());
                });
}
