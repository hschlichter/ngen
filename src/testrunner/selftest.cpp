#include "selftest.h"

#include "expectation.h"
#include "testcase.h"

#include <format>

using Json = nlohmann::json;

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
    return failures;
}
