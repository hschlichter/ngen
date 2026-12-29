#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <expected>
#include <string>
#include <vector>

// A test as its expect.json says it: the scene it opens, the steps it takes and the warnings its log may hold. See src/testrunner/README.md,
// "expect.json".

// A path into a record or a call result and the expected value.
struct TestCheck {
    std::string path;
    nlohmann::json comparison; // {"eq": 5}, {"between": [1, 3]}, …: every one must hold
};

struct TestStep {
    enum class Kind {
        Call,
        Check,
        Screenshot
    };
    Kind kind = Kind::Call;
    std::string method;            // Call: a method of the view, as any caller calls it
    nlohmann::json params;         // Call
    std::string record;            // Check: the record read (introspect.get)
    std::vector<TestCheck> checks; // Check or Call
    std::string known;             // Check or Call: a pass reports the known problem as fixed
    std::string screenshot;        // Screenshot: its name, the file <name>.png
};

// A warning or error the test's log may hold, by its event type: as often as `count` says (any number when null), or, when `known` names
// the engine problem that logs it, reported as known while it is logged and as fixed once it isn't.
struct LogAllowance {
    std::string type;
    nlohmann::json count;
    std::string known;
};

struct TestCase {
    std::string name;    // its folder's name
    std::string expect;  // expect.json's asset id
    std::string sceneId; // the scene beside expect.json, scene.usda unless "scene" names another
    std::string camera;  // a camera the scene authors to open it at; empty: where the view's camera is
    std::chrono::seconds timeLimit{60};
    std::vector<TestStep> steps;
    std::vector<LogAllowance> allowed;
    // The engine problem that keeps the whole test from passing (a scene that never opens): failing or timing out, it reports known;
    // passing, fixed.
    std::string known;
};

// Reads a test from its expect.json, an asset id read from the working directory (the asset server's). An error names the line, or the
// field, that is wrong.
auto readTestCase(const std::string& expectId) -> std::expected<TestCase, std::string>;
// The same from its JSON.
auto parseTestCase(const nlohmann::json& json, const std::string& expectId) -> std::expected<TestCase, std::string>;
