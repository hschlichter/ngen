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

// Runs `./_out/ngen-build --dump-targets -p <platform> -c <config>` and reads what it prints: in the working directory, or with `root`, in
// that tree (the working directory's ngen-build, run there, builds that tree's build.cpp into its own _out/).
auto importBuild(const std::string& platform, const std::string& config, const std::string& root = {}) -> std::expected<BuildModel, std::string>;
// Another tree's build model made from this one's: the same targets and arguments (they are project-relative), the root set to `root`,
// the sources the tree does not have dropped, and each of `extraSources` the tree has given to the target whose sources share its folder,
// with the arguments of that target's first source. For a tree whose build cannot describe its targets.
auto rebaseBuildModel(const BuildModel& model, const std::string& root, const std::vector<std::string>& extraSources) -> BuildModel;
// Reads a file `--dump-targets` wrote.
auto importBuildFile(const std::string& path) -> std::expected<BuildModel, std::string>;
// Reads the text `--dump-targets` printed; lines before the JSON (the build system rebuilding itself) are skipped.
auto parseBuildModel(const std::string& text) -> std::expected<BuildModel, std::string>;
