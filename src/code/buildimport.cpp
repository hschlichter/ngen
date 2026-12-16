#include "buildimport.h"

#include "spawner.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdio>
#include <format>
#include <fstream>
#include <sstream>

namespace {

auto targetKindOf(const std::string& kind) -> TargetKind {
    if (kind == "program") {
        return TargetKind::Program;
    }
    if (kind == "static-library") {
        return TargetKind::StaticLibrary;
    }
    if (kind == "shared-library") {
        return TargetKind::SharedLibrary;
    }
    return TargetKind::None;
}

} // namespace

auto parseBuildModel(const std::string& text) -> std::expected<BuildModel, std::string> {
    // The build system prints its own progress when it rebuilds the graph stage; the JSON starts at the first line that is "{".
    size_t start = 0;
    while (start < text.size() && text[start] != '{') {
        auto next = text.find('\n', start);
        if (next == std::string::npos) {
            return std::unexpected("no JSON in the build's target dump");
        }
        start = next + 1;
    }
    nlohmann::json json = nlohmann::json::parse(text.begin() + (std::ptrdiff_t) start, text.end(), nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        return std::unexpected("the build's target dump is not JSON");
    }
    if (json.value("format", 0) != 1) {
        return std::unexpected("the build's target dump has an unknown format");
    }

    BuildModel model;
    model.variant = json.value("variant", "");
    model.projectRoot = json.value("project_root", "");

    std::map<std::string, std::string> aliasTargets;
    for (const auto& entry : json["targets"]) {
        if (entry.value("kind", "") == "alias") {
            aliasTargets[entry.value("name", "")] = entry.value("selects", "");
        }
    }
    for (const auto& entry : json["targets"]) {
        auto kind = targetKindOf(entry.value("kind", ""));
        if (kind == TargetKind::None) {
            continue;
        }
        BuildTarget target;
        target.name = entry.value("name", "");
        target.kind = kind;
        target.sources = entry.value("sources", std::vector<std::string>{});
        for (const auto& link : entry.value("links", std::vector<std::string>{})) {
            if (auto alias = aliasTargets.find(link); alias != aliasTargets.end()) {
                target.links.push_back(alias->second);
                target.linkAliases[alias->second] = link;
            } else {
                target.links.push_back(link);
            }
        }
        if (entry.contains("compile")) {
            for (const auto& [source, arguments] : entry["compile"].items()) {
                target.compile[source] = arguments.get<std::vector<std::string>>();
            }
        }
        target.vendored = !target.sources.empty();
        for (const auto& source : target.sources) {
            if (!source.starts_with("external/")) {
                target.vendored = false;
            }
        }
        model.targets.push_back(std::move(target));
    }
    return model;
}

auto importBuild(const std::string& platform, const std::string& config) -> std::expected<BuildModel, std::string> {
    auto command = std::format("./_out/ngen-build -p '{}' -c '{}' --dump-targets 2>&1", platform, config);
    auto result = runCommand(command);
    if (!result) {
        return std::unexpected("cannot run ./_out/ngen-build");
    }
    if (result->status != 0) {
        return std::unexpected(std::format("./_out/ngen-build --dump-targets failed: {}", result->output.substr(0, 400)));
    }
    return parseBuildModel(result->output);
}

auto importBuildFile(const std::string& path) -> std::expected<BuildModel, std::string> {
    std::ifstream in(path);
    if (!in) {
        return std::unexpected(std::format("cannot read {}", path));
    }
    std::stringstream text;
    text << in.rdbuf();
    return parseBuildModel(text.str());
}
