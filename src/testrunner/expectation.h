#pragma once

#include <nlohmann/json.hpp>

#include <expected>
#include <optional>
#include <string>
#include <vector>

// What a test's check compares: a value found in a record by its path, against a comparison object. See src/testrunner/README.md,
// "Paths" and "Comparisons".

// A value in a record by its path: keys by dots (camera.meshlets.coneCulled), an index ([0]), a key in brackets and quotes for one with
// dots or slashes (["/World/Shape"]), and a filter keeping a list's entries whose field has a value ([pass=GeometryPass]). A key after a
// list takes it from every entry, giving a list. The error says where the path stopped.
auto resolvePath(const nlohmann::json& record, const std::string& path) -> std::expected<nlohmann::json, std::string>;
// Why a path doesn't parse, for reading a test; nothing when it does.
auto pathError(const std::string& path) -> std::optional<std::string>;
// Why a comparison object isn't one (an unknown name, a value of the wrong kind); nothing when it is.
auto comparisonError(const nlohmann::json& comparison) -> std::optional<std::string>;
// Compares a value, or why its path didn't resolve, with every comparison of a comparison object. Returns each comparison that didn't
// hold, as written ("eq 5"); empty when all held.
auto compareValue(const std::expected<nlohmann::json, std::string>& actual, const nlohmann::json& comparison) -> std::vector<std::string>;
