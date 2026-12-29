#include "expectation.h"

#include <algorithm>
#include <cmath>
#include <format>

using Json = nlohmann::json;

namespace {

struct Segment {
    enum class Kind {
        Key,
        Index,
        Filter
    };
    Kind kind = Kind::Key;
    std::string key;   // Key; Filter: the field
    size_t index = 0;  // Index
    std::string value; // Filter: the value, as written
};

auto parsePath(const std::string& path) -> std::expected<std::vector<Segment>, std::string> {
    std::vector<Segment> segments;
    size_t at = 0;
    while (at < path.size()) {
        if (path[at] == '.') {
            at++;
            continue;
        }
        if (path[at] != '[') {
            auto end = path.find_first_of(".[", at);
            if (end == std::string::npos) {
                end = path.size();
            }
            segments.push_back(Segment{.kind = Segment::Kind::Key, .key = path.substr(at, end - at), .index = 0, .value = {}});
            at = end;
            continue;
        }
        // A quoted key: everything to the closing quote, a dot or a bracket included.
        if (at + 1 < path.size() && path[at + 1] == '"') {
            auto quote = path.find('"', at + 2);
            if (quote == std::string::npos || quote + 1 >= path.size() || path[quote + 1] != ']') {
                return std::unexpected(std::format("{}: a quoted key at {} isn't closed by \"]", path, at));
            }
            segments.push_back(Segment{.kind = Segment::Kind::Key, .key = path.substr(at + 2, quote - at - 2), .index = 0, .value = {}});
            at = quote + 2;
            continue;
        }
        auto close = path.find(']', at);
        if (close == std::string::npos) {
            return std::unexpected(std::format("{}: the [ at {} isn't closed", path, at));
        }
        auto inside = path.substr(at + 1, close - at - 1);
        auto equals = inside.find('=');
        if (equals != std::string::npos) {
            segments.push_back(Segment{.kind = Segment::Kind::Filter, .key = inside.substr(0, equals), .index = 0, .value = inside.substr(equals + 1)});
        } else if (!inside.empty() && std::ranges::all_of(inside, [](char c) { return c >= '0' && c <= '9'; })) {
            segments.push_back(Segment{.kind = Segment::Kind::Index, .key = {}, .index = std::stoul(inside), .value = {}});
        } else {
            return std::unexpected(std::format("{}: [{}] is neither an index, a field=value filter nor a quoted key", path, inside));
        }
        at = close + 1;
    }
    if (segments.empty()) {
        return std::unexpected(std::string("an empty path"));
    }
    return segments;
}

// A filter's value against a field: a string as written, a number or a boolean as JSON writes it.
auto matchesFilter(const Json& field, const std::string& value) -> bool {
    if (field.is_string()) {
        return field.get<std::string>() == value;
    }
    return field.dump() == value;
}

auto isComparison(const std::string& name) -> bool {
    static const std::vector<std::string> names = {"eq", "ne", "lt", "le", "gt", "ge", "between", "approx", "contains", "same", "count", "present", "absent"};
    return std::ranges::find(names, name) != names.end();
}

auto approxEqual(const Json& actual, const Json& value, double tolerance) -> bool {
    if (actual.is_number() && value.is_number()) {
        return std::abs(actual.get<double>() - value.get<double>()) <= tolerance;
    }
    if (actual.is_array() && value.is_array() && actual.size() == value.size()) {
        for (size_t i = 0; i < actual.size(); i++) {
            if (!approxEqual(actual[i], value[i], tolerance)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

auto containsValue(const Json& actual, const Json& value) -> bool {
    if (actual.is_string() && value.is_string()) {
        return actual.get<std::string>().find(value.get<std::string>()) != std::string::npos;
    }
    if (actual.is_array()) {
        return std::ranges::find(actual, value) != actual.end();
    }
    return false;
}

// One comparison of a comparison object.
auto holds(const Json& actual, const std::string& name, const Json& value) -> bool {
    if (name == "eq") {
        return actual == value;
    }
    if (name == "ne") {
        return actual != value;
    }
    if (name == "lt" || name == "le" || name == "gt" || name == "ge") {
        if (!actual.is_number() || !value.is_number()) {
            return false;
        }
        auto a = actual.get<double>();
        auto v = value.get<double>();
        if (name == "lt") {
            return a < v;
        }
        if (name == "le") {
            return a <= v;
        }
        if (name == "gt") {
            return a > v;
        }
        return a >= v;
    }
    if (name == "between") {
        return actual.is_number() && actual.get<double>() >= value[0].get<double>() && actual.get<double>() <= value[1].get<double>();
    }
    if (name == "approx") {
        return approxEqual(actual, value["value"], value["tolerance"].get<double>());
    }
    if (name == "contains") {
        // A list of values: each must be there; a string in a list, or in a string.
        if (value.is_array() && actual.is_array()) {
            return std::ranges::all_of(value, [&actual](const Json& one) { return containsValue(actual, one); });
        }
        return containsValue(actual, value);
    }
    if (name == "same") {
        if (!actual.is_array() || !value.is_array() || actual.size() != value.size()) {
            return false;
        }
        auto left = actual.get<std::vector<Json>>();
        auto right = value.get<std::vector<Json>>();
        std::ranges::sort(left);
        std::ranges::sort(right);
        return left == right;
    }
    if (name == "count") {
        if (!actual.is_array() && !actual.is_object() && !actual.is_string()) {
            return false;
        }
        auto size = actual.is_string() ? actual.get<std::string>().size() : actual.size();
        return compareValue(Json(size), value).empty();
    }
    // present: the path resolved; absent never holds for a value.
    return name == "present";
}

} // namespace

auto resolvePath(const Json& record, const std::string& path) -> std::expected<Json, std::string> {
    auto segments = parsePath(path);
    if (!segments) {
        return std::unexpected(segments.error());
    }
    Json current = record;
    std::string sofar = "the record";
    for (const auto& segment : *segments) {
        switch (segment.kind) {
            case Segment::Kind::Key:
                if (current.is_object()) {
                    if (!current.contains(segment.key)) {
                        return std::unexpected(std::format("{} has no {}", sofar, segment.key));
                    }
                    current = current[segment.key];
                } else if (current.is_array()) {
                    auto every = Json::array();
                    for (const auto& entry : current) {
                        if (!entry.is_object() || !entry.contains(segment.key)) {
                            return std::unexpected(std::format("an entry of {} has no {}", sofar, segment.key));
                        }
                        every.push_back(entry[segment.key]);
                    }
                    current = std::move(every);
                } else {
                    return std::unexpected(std::format("{} is {}, not an object", sofar, current.dump()));
                }
                sofar = segment.key;
                break;
            case Segment::Kind::Index:
                if (!current.is_array() || segment.index >= current.size()) {
                    return std::unexpected(std::format("{} has no entry [{}]", sofar, segment.index));
                }
                current = current[segment.index];
                sofar = std::format("{}[{}]", sofar, segment.index);
                break;
            case Segment::Kind::Filter: {
                if (!current.is_array()) {
                    return std::unexpected(std::format("{} isn't a list to filter by {}={}", sofar, segment.key, segment.value));
                }
                auto kept = Json::array();
                for (const auto& entry : current) {
                    if (entry.is_object() && entry.contains(segment.key) && matchesFilter(entry[segment.key], segment.value)) {
                        kept.push_back(entry);
                    }
                }
                current = std::move(kept);
                sofar = std::format("{}[{}={}]", sofar, segment.key, segment.value);
                break;
            }
        }
    }
    return current;
}

auto pathError(const std::string& path) -> std::optional<std::string> {
    auto segments = parsePath(path);
    if (!segments) {
        return segments.error();
    }
    return std::nullopt;
}

auto comparisonError(const Json& comparison) -> std::optional<std::string> {
    if (!comparison.is_object() || comparison.empty()) {
        return std::string("a comparison is an object: {\"eq\": 5}, {\"between\": [1, 3]}, …");
    }
    for (const auto& [name, value] : comparison.items()) {
        if (!isComparison(name)) {
            return std::format("{} isn't a comparison (eq, ne, lt, le, gt, ge, between, approx, contains, same, count, present, absent)", name);
        }
        bool numbers = name == "lt" || name == "le" || name == "gt" || name == "ge";
        if (numbers && !value.is_number()) {
            return std::format("{} takes a number", name);
        }
        if (name == "between" && (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number())) {
            return std::string("between takes [low, high]");
        }
        if (name == "approx" && (!value.is_object() || !value.contains("value") || !value.contains("tolerance") || !value["tolerance"].is_number())) {
            return std::string("approx takes {value, tolerance}");
        }
        if (name == "same" && !value.is_array()) {
            return std::string("same takes a list");
        }
        if (name == "count") {
            if (auto error = comparisonError(value)) {
                return std::format("count: {}", *error);
            }
        }
        if ((name == "present" || name == "absent") && value != true) {
            return std::format("{} takes true", name);
        }
    }
    return std::nullopt;
}

auto compareValue(const std::expected<Json, std::string>& actual, const Json& comparison) -> std::vector<std::string> {
    std::vector<std::string> failed;
    for (const auto& [name, value] : comparison.items()) {
        bool held = false;
        if (!actual) {
            held = name == "absent";
        } else {
            held = holds(*actual, name, value);
        }
        if (!held) {
            failed.push_back(std::format("{} {}", name, value.dump()));
        }
    }
    return failed;
}
