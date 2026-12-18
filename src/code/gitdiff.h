#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

// What git says changed between a commit and the working tree, by file and line: `git diff -M -U0 <commit>` for the tracked files (renames
// found), and every untracked file that is not ignored, as all added. The comparison of the graphs (codediff.h) places symbols on these
// lines. See src/code/README.md, "Changes".

// A run of lines that changed, as git numbers them: `count` lines from `start`, removed at the base, added in the working tree. A hunk that
// only adds has oldCount 0 and oldStart the line after which it adds; one that only removes, the same on the new side.
struct Hunk {
    uint32_t oldStart = 0;
    uint32_t oldCount = 0;
    uint32_t newStart = 0;
    uint32_t newCount = 0;
};

struct FileDiff {
    // The path in the working tree, and at the base (the same unless git found a rename). A deleted file's path is its base path.
    std::string path;
    std::string oldPath;
    uint32_t added = 0;
    uint32_t removed = 0;
    bool created = false;
    bool deleted = false;
    bool untracked = false;
    bool binary = false;
    bool submodule = false;
    std::vector<Hunk> hunks;
};

// Every file that differs between `revision` and the working tree, sorted by path.
auto readLineDiff(const std::string& revision) -> std::expected<std::vector<FileDiff>, std::string>;

// One file's unified diff against `revision`: what the code pane shows in its Diff mode. Three lines of context, or with wholeFile every
// line, the file as one hunk with its changes in place. An untracked file reads as all added.
auto readFileDiff(const std::string& revision, const FileDiff& file, bool wholeFile = false) -> std::expected<std::string, std::string>;

// Parses `git diff -U<n>` output into files; what readLineDiff does with git's output.
auto parseGitDiff(const std::string& text) -> std::vector<FileDiff>;
