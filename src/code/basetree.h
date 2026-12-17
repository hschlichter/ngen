#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

// A base commit checked out to be indexed: a git worktree of the repository, detached at the commit, kept between runs and moved when the
// base moves (a checkout rewrites only the files that differ). `external/` in it is the working directory's where it is the same: a
// submodule at the same commit, and every folder git does not track (a local build of a dependency), is a symbolic link to the working
// directory's; a submodule at another commit is a worktree of the submodule's own repository at that commit. Every command runs through
// the spawner (runCommand). See src/code/README.md, "Changes".

struct BaseTree {
    // What was asked (a revision, or head, last, branch), the commit it resolved to, and how it reads.
    std::string asked;
    std::string revision;
    std::string label;
    std::filesystem::path root;
    // The worktree was made by this call, not moved.
    bool made = false;
    // `external/` entries linked to the working directory's, those checked out at the base's commit, and submodules whose commit at the
    // base is not in their repository (linked, so the base is indexed against the working directory's).
    std::vector<std::string> linked;
    std::vector<std::string> checkedOut;
    std::vector<std::string> missing;
};

// The commit a base names, and its label: `head` is HEAD (what is not committed), `last` HEAD~1 (the last commit and what is not
// committed), `branch` the merge base of HEAD and main (this branch), anything else a revision git resolves.
auto resolveBase(const std::string& asked) -> std::expected<BaseTree, std::string>;

// Makes the worktree at `folder`/tree, or moves it, to the commit `asked` names, and lays out its `external/`.
auto prepareBaseTree(const std::filesystem::path& folder, const std::string& asked) -> std::expected<BaseTree, std::string>;

// A shell word: `text` in single quotes.
auto shellQuoted(const std::string& text) -> std::string;
