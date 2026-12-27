#include "buildimport.h"

#include "spawner.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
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

auto parseBuildModelJson(const std::string& text) -> std::expected<BuildModel, std::string> {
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
    if (!json.contains("targets") || !json["targets"].is_array()) {
        return std::unexpected("the build's target dump has no targets");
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
                // A unit is compiled by its arguments, the compiler first: one with none can't be.
                auto list = arguments.get<std::vector<std::string>>();
                if (list.empty()) {
                    continue;
                }
                target.compile[source] = std::move(list);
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

} // namespace

auto parseBuildModel(const std::string& text) -> std::expected<BuildModel, std::string> {
    // A field of the wrong type (a name that isn't a string, arguments that aren't a list) throws while it is read.
    try {
        return parseBuildModelJson(text);
    } catch (const nlohmann::json::exception& error) {
        return std::unexpected(std::format("the build's target dump is malformed: {}", error.what()));
    }
}

auto importBuild(const std::string& platform, const std::string& config, const std::string& root) -> std::expected<BuildModel, std::string> {
    // Its stderr is kept apart from the targets' JSON on stdout.
    std::string command;
    if (root.empty()) {
        command = std::format("./_out/ngen-build -p {} -c {} --dump-targets", shellQuoted(platform), shellQuoted(config));
    } else {
        // The build system writes its graph stage and runner into the tree's _out/, and needs the folder to exist.
        std::error_code error;
        auto buildSystem = std::filesystem::absolute("_out/ngen-build", error).string();
        command = std::format("cd {} && mkdir -p _out && {} -p {} -c {} --dump-targets", shellQuoted(root), shellQuoted(buildSystem), shellQuoted(platform), shellQuoted(config));
    }
    auto output = runCommandOutput(command);
    if (!output) {
        return std::unexpected(output.error());
    }
    return parseBuildModel(*output);
}

auto rebaseBuildModel(const BuildModel& model, const std::string& root, const std::vector<std::string>& extraSources) -> BuildModel {
    BuildModel out;
    out.variant = model.variant;
    out.projectRoot = root;
    for (const auto& target : model.targets) {
        BuildTarget rebased = target;
        rebased.sources.clear();
        rebased.compile.clear();
        for (const auto& source : target.sources) {
            std::error_code error;
            if (!std::filesystem::exists(std::filesystem::path(root) / source, error)) {
                continue;
            }
            rebased.sources.push_back(source);
            if (auto arguments = target.compile.find(source); arguments != target.compile.end()) {
                rebased.compile[source] = arguments->second;
            }
        }
        // A target none of whose sources the tree has is not in it.
        if (!target.sources.empty() && rebased.sources.empty()) {
            continue;
        }
        out.targets.push_back(std::move(rebased));
    }
    // A source only the other tree has: the target that compiles sources in its folder takes it, compiled as that target's first source.
    for (const auto& source : extraSources) {
        auto folder = std::filesystem::path(source).parent_path().string();
        for (const auto& target : model.targets) {
            bool inFolder = std::ranges::any_of(target.sources, [&folder](const std::string& each) {
                return std::filesystem::path(each).parent_path().string() == folder;
            });
            auto rebased = std::ranges::find_if(out.targets, [&target](const BuildTarget& each) {
                return each.name == target.name;
            });
            if (!inFolder || target.compile.empty() || rebased == out.targets.end()) {
                continue;
            }
            rebased->sources.push_back(source);
            auto arguments = target.compile.begin()->second;
            arguments.back() = source;
            rebased->compile[source] = std::move(arguments);
            break;
        }
    }
    return out;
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
