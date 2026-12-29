#include "testcase.h"

#include "expectation.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

using Json = nlohmann::json;

namespace {

auto parseStep(const Json& json, const std::string& where) -> std::expected<TestStep, std::string> {
    if (!json.is_object()) {
        return std::unexpected(std::format("{}: a step is an object: {{\"call\": …}}, {{\"record\": …, \"expect\": …}} or {{\"screenshot\": …}}", where));
    }
    TestStep step;
    if (json.contains("call")) {
        if (!json["call"].is_string()) {
            return std::unexpected(std::format("{}.call: a method's name", where));
        }
        step.kind = TestStep::Kind::Call;
        step.method = json["call"].get<std::string>();
        step.params = json.value("params", Json::object());
        if (!step.params.is_object()) {
            return std::unexpected(std::format("{}.params: an object", where));
        }
        if (!json.contains("expect")) {
            return step;
        }
    } else if (json.contains("screenshot")) {
        if (!json["screenshot"].is_string() || json["screenshot"].get<std::string>().empty()) {
            return std::unexpected(std::format("{}.screenshot: a name for the file", where));
        }
        step.kind = TestStep::Kind::Screenshot;
        step.screenshot = json["screenshot"].get<std::string>();
        return step;
    } else if (json.contains("record") && json["record"].is_string()) {
        step.kind = TestStep::Kind::Check;
        step.record = json["record"].get<std::string>();
    } else {
        return std::unexpected(std::format("{}: a step has \"call\", \"record\" or \"screenshot\"", where));
    }
    if (json.contains("known") && !json["known"].is_string()) {
        return std::unexpected(std::format("{}.known: the engine problem's title", where));
    }
    step.known = json.value("known", std::string());
    if (!json.contains("expect") || !json["expect"].is_object() || json["expect"].empty()) {
        return std::unexpected(std::format("{}.expect: an object of paths and their comparisons", where));
    }
    for (const auto& [path, comparison] : json["expect"].items()) {
        if (auto error = pathError(path)) {
            return std::unexpected(std::format("{}.expect: {}", where, *error));
        }
        if (auto error = comparisonError(comparison)) {
            return std::unexpected(std::format("{}.expect.{}: {}", where, path, *error));
        }
        step.checks.push_back(TestCheck{.path = path, .comparison = comparison});
    }
    return step;
}

} // namespace

auto parseTestCase(const Json& json, const std::string& expectId) -> std::expected<TestCase, std::string> {
    if (!json.is_object()) {
        return std::unexpected(std::format("{}: an object: {{\"steps\": [...], \"log\": {{...}}}}", expectId));
    }
    std::filesystem::path expect(expectId);
    TestCase test;
    test.expect = expectId;
    test.name = expect.parent_path().filename().string();
    auto scene = json.value("scene", std::string("scene.usda"));
    test.sceneId = (expect.parent_path() / scene).lexically_normal().generic_string();
    if (json.contains("timeLimit")) {
        if (!json["timeLimit"].is_number_unsigned()) {
            return std::unexpected(std::format("{}: timeLimit: seconds, a whole number", expectId));
        }
        test.timeLimit = std::chrono::seconds(json["timeLimit"].get<int64_t>());
    }
    if (json.contains("camera") && !json["camera"].is_string()) {
        return std::unexpected(std::format("{}: camera: a camera's prim path in the scene", expectId));
    }
    test.camera = json.value("camera", std::string());
    if (json.contains("known") && !json["known"].is_string()) {
        return std::unexpected(std::format("{}: known: the engine problem's title", expectId));
    }
    test.known = json.value("known", std::string());
    if (!json.contains("steps") || !json["steps"].is_array()) {
        return std::unexpected(std::format("{}: steps: a list", expectId));
    }
    for (size_t i = 0; i < json["steps"].size(); i++) {
        auto step = parseStep(json["steps"][i], std::format("{}: steps[{}]", expectId, i));
        if (!step) {
            return std::unexpected(step.error());
        }
        test.steps.push_back(std::move(*step));
    }
    auto log = json.value("log", Json::object());
    for (const auto& allow : log.value("allow", Json::array())) {
        if (!allow.is_object() || !allow.contains("type") || !allow["type"].is_string()) {
            return std::unexpected(std::format("{}: log.allow: entries are {{\"type\": <event type>, \"count\"?, \"known\"?}}", expectId));
        }
        LogAllowance allowance{.type = allow["type"].get<std::string>(), .count = allow.value("count", Json(nullptr)), .known = allow.value("known", std::string())};
        if (!allowance.count.is_null()) {
            if (auto error = comparisonError(allowance.count)) {
                return std::unexpected(std::format("{}: log.allow {}: count: {}", expectId, allowance.type, *error));
            }
        }
        test.allowed.push_back(std::move(allowance));
    }
    return test;
}

auto readTestCase(const std::string& expectId) -> std::expected<TestCase, std::string> {
    std::ifstream file(expectId);
    if (!file) {
        return std::unexpected(std::format("{}: can't be read", expectId));
    }
    std::stringstream text;
    text << file.rdbuf();
    try {
        return parseTestCase(Json::parse(text.str()), expectId);
    } catch (const Json::parse_error& error) {
        // Its message names the line and column.
        return std::unexpected(std::format("{}: {}", expectId, error.what()));
    }
}
