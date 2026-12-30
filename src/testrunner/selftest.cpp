#include "selftest.h"

#include "expectation.h"
#include "testcase.h"
#include "testrun.h"

#include <format>
#include <utility>

using Json = nlohmann::json;

namespace {

class ReplyLink final : public TestLink {
public:
    auto call(const std::string& method, const Json& params, Answered answered) -> void override {
        if (method == "log.mark") {
            events.push_back({{"type", "LogMark"}, {"text", params.at("text")}});
            answered(Json::object());
        } else if (method == "echo") {
            answered(params);
        } else {
            answered(std::unexpected(std::string("unknown method")));
        }
    }

    auto openScene(const std::string&, const std::string&, Answered answered) -> void override {
        answered(Json::object());
    }

    auto takeLog() -> std::vector<Json> override {
        return std::exchange(events, {});
    }

private:
    std::vector<Json> events;
};

auto checkReplies(std::vector<std::string>& failures) -> void {
    auto test = parseTestCase(Json::parse(R"({"steps": [
        {"call": "echo"},
        {"call": "echo", "params": {"prim": "A"}, "expect": {"prim": {"eq": "B"}}},
        {"call": "echo", "expect": {"missing": {"present": true}}},
        {"call": "echo", "known": "wrong value", "params": {"x": 1}, "expect": {"x": {"eq": 2}}},
        {"call": "echo", "known": "corrected value", "params": {"x": 2}, "expect": {"x": {"eq": 2}}},
        {"call": "echo", "params": {"texels": [{"value": [0.502, 0, 1, 0.04]}]},
         "expect": {"texels[0].value": {"approx": {"value": [0.5, 0, 1, 0.04], "tolerance": 0.004}}}}
    ]})"),
                              "replies/expect.json");
    if (!test) {
        failures.push_back(test.error());
        return;
    }
    ReplyLink link;
    TestRun run(std::move(*test), link, {});
    for (int i = 0; i < 20 && !run.done(); i++) {
        run.update();
    }
    const auto& result = run.result();
    const auto& checks = result.checks;
    using State = CheckResult::State;
    if (result.state != TestResult::State::Failed || !result.error.empty() || checks.size() != 5) {
        failures.push_back(std::format("Unexpected call results: {}", result.json().dump()));
        return;
    }
    if (checks[0].state != State::Failed || checks[0].where != "steps[1] echo prim" || checks[0].actual != "A" || checks[1].state != State::Failed || !checks[1].actual.contains("missing")) {
        failures.push_back("The runner did not report the wrong value and the missing path.");
    }
    if (checks[2].state != State::Known || checks[3].state != State::Fixed || checks[4].state != State::Passed) {
        failures.push_back("The runner did not check the replies after the mismatch.");
    }
}

} // namespace

auto runSelfTest() -> std::vector<std::string> {
    std::vector<std::string> failures;
    auto record = Json::parse(R"({
        "camera": {"meshlets": {"coneCulled": 12}},
        "cascades": [{"drawn": 4}, {"drawn": 9}],
        "draws": [{"pass": "GeometryPass", "prim": "/World/A"}, {"pass": "ShadowPass", "prim": "/World/A"}, {"pass": "GeometryPass", "prim": "/World/B"}],
        "variants": {"/World/Shape": {"shape": "sphere"}},
        "position": [1.0, 2.0, 3.0],
        "name": "lod_groups"
    })");
    struct Case {
        std::string path;
        Json comparison;
        bool holds = true;
    };
    std::vector<Case> cases = {
        {"camera.meshlets.coneCulled", {{"eq", 12}}, true},
        {"camera.meshlets.coneCulled", {{"eq", 12.0}}, true},
        {"camera.meshlets.coneCulled", {{"gt", 12}}, false},
        {"camera.meshlets.coneCulled", {{"between", {10, 12}}}, true},
        {"cascades[1].drawn", {{"eq", 9}}, true},
        {"cascades[2].drawn", {{"absent", true}}, true},
        {"cascades.drawn", {{"eq", {4, 9}}}, true},
        {"draws[pass=GeometryPass].prim", {{"same", {"/World/B", "/World/A"}}}, true},
        {"draws[pass=GeometryPass]", {{"count", {{"eq", 2}}}}, true},
        {"draws.prim", {{"contains", "/World/B"}}, true},
        {"draws.prim", {{"contains", {"/World/A", "/World/C"}}}, false},
        {R"(variants["/World/Shape"].shape)", {{"eq", "sphere"}}, true},
        {"position", {{"approx", {{"value", {1.0, 2.001, 3.0}}, {"tolerance", 0.01}}}}, true},
        {"position", {{"approx", {{"value", {1.0, 2.1, 3.0}}, {"tolerance", 0.01}}}}, false},
        {"name", {{"contains", "groups"}}, true},
        {"missing", {{"present", true}}, false},
        {"missing", {{"absent", true}}, true},
        {"name", {{"absent", true}}, false},
    };
    for (const auto& one : cases) {
        auto failed = compareValue(resolvePath(record, one.path), one.comparison);
        if (failed.empty() != one.holds) {
            failures.push_back(std::format("{} {}: expected it to {}", one.path, one.comparison.dump(), one.holds ? "hold" : "fail"));
        }
    }
    for (const auto& bad : {std::string("a[x"), std::string("a[\"b]"), std::string("a[b]")}) {
        if (!pathError(bad)) {
            failures.push_back(std::format("{}: expected a path error", bad));
        }
    }
    for (const auto& bad : {Json{{"eqq", 1}}, Json{{"lt", "a"}}, Json{{"between", {1}}}, Json::object()}) {
        if (!comparisonError(bad)) {
            failures.push_back(std::format("{}: expected a comparison error", bad.dump()));
        }
    }
    auto test = parseTestCase(Json::parse(R"({"steps": [{"record": "scene", "expect": {"meshInstances": {"eq": 4}}}], "log": {"allow": [{"type": "X", "count": {"le": 2}}]}})"), "assets/tests/one/expect.json");
    if (!test || test->name != "one" || test->sceneId != "assets/tests/one/scene.usda" || test->steps.size() != 1 || test->allowed.size() != 1) {
        failures.push_back(std::format("parseTestCase: {}", test ? std::string("read wrong") : test.error()));
    }
    auto knownTest = parseTestCase(Json::parse(R"({"known": "a hang", "timeLimit": 20, "steps": []})"), "assets/tests/one/expect.json");
    if (!knownTest || knownTest->known != "a hang" || knownTest->timeLimit != std::chrono::seconds(20)) {
        failures.push_back("parseTestCase: a test's known problem or time limit isn't read");
    }
    auto broken = parseTestCase(Json::parse(R"({"steps": [{"record": "scene", "expect": {"a": {"eqq": 1}}}]})"), "assets/tests/one/expect.json");
    if (broken || broken.error().find("steps[0].expect.a") == std::string::npos) {
        failures.push_back("parseTestCase: a bad comparison isn't named by its field");
    }
    for (const auto& invalid : {Json::object(), Json(nullptr), Json{{"prim", {{"eqq", 1}}}}, Json{{"a[x", {{"eq", 1}}}}}) {
        auto call = Json{{"call", "echo"}, {"expect", invalid}};
        auto parsed = parseTestCase({{"steps", Json::array({call})}}, "replies/expect.json");
        if (parsed || !parsed.error().contains("steps[0].expect")) {
            failures.push_back(std::format("Expected a call comparison error for {}", invalid.dump()));
        }
    }
    checkReplies(failures);
    return failures;
}
