#pragma once

#include "codegraph.h"

#include <expected>
#include <map>
#include <string>
#include <vector>

// The build's model of the project, as `ngen-build --dump-targets` prints it: the code graph's foundation.

struct BuildTarget {
    std::string name;
    TargetKind kind = TargetKind::None;
    std::vector<std::string> sources;
    // Linked targets, aliases resolved to the target they select in the variant.
    std::vector<std::string> links;
    // The alias a link was written through, by the target it resolved to ("rhivulkan" -> "rhi-backend").
    std::map<std::string, std::string> linkAliases;
    // Each source's compile arguments, the compiler first and the source last.
    std::map<std::string, std::vector<std::string>> compile;
    bool vendored = false;
};

struct BuildModel {
    std::string variant;
    std::string projectRoot;
    std::vector<BuildTarget> targets;
};

// Runs `./_out/ngen-build --dump-targets -p <platform> -c <config>` in the working directory and reads what it prints.
auto importBuild(const std::string& platform, const std::string& config) -> std::expected<BuildModel, std::string>;
// Reads a file `--dump-targets` wrote.
auto importBuildFile(const std::string& path) -> std::expected<BuildModel, std::string>;
// Reads the text `--dump-targets` printed; lines before the JSON (the build system rebuilding itself) are skipped.
auto parseBuildModel(const std::string& text) -> std::expected<BuildModel, std::string>;
