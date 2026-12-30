#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <unordered_map>
#include <vector>

// Which commits changed each file lately, from git: what the treemap's Churn overlay counts.

struct FileHistory {
    uint32_t days = 0;
    // Commits in the window.
    uint32_t commits = 0;
    // By a file's path now, the commits that changed it, as numbers from 0, the newest first. Renames are followed.
    std::unordered_map<std::string, std::vector<uint32_t>> commitsOf;
};

// The last `days` days of the current branch. Blocks on git; any thread.
auto readFileHistory(uint32_t days) -> std::expected<FileHistory, std::string>;
// Parses `git log -z -M --name-status --format=%x01%H`.
auto parseFileHistory(const std::string& text) -> FileHistory;
