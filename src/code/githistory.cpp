#include "githistory.h"

#include "spawner.h"

#include <algorithm>
#include <format>
#include <string_view>

auto parseFileHistory(const std::string& text) -> FileHistory {
    FileHistory history;
    // From a path at an older commit to the file's path now.
    std::unordered_map<std::string, std::string> renamed;
    size_t start = 0;
    auto next = [&]() -> std::string_view {
        auto end = std::min(text.find('\0', start), text.size());
        std::string_view token(text.data() + start, end - start);
        start = std::min(end + 1, text.size());
        return token;
    };
    while (start < text.size()) {
        auto token = next();
        // A line break ends the format's part, before the first status.
        while (!token.empty() && token.front() == '\n') {
            token.remove_prefix(1);
        }
        if (token.empty()) {
            continue;
        }
        if (token.front() == '\x01') {
            history.commits++;
            continue;
        }
        if (history.commits == 0) {
            continue;
        }
        char status = token.front();
        std::string path(next());
        std::string older;
        if (status == 'R' || status == 'C') {
            older = std::move(path);
            path = std::string(next());
        }
        if (auto found = renamed.find(path); found != renamed.end()) {
            path = found->second;
        }
        auto& commits = history.commitsOf[path];
        if (commits.empty() || commits.back() != history.commits - 1) {
            commits.push_back(history.commits - 1);
        }
        if (status == 'R') {
            renamed[older] = path;
        }
    }
    return history;
}

auto readFileHistory(uint32_t days) -> std::expected<FileHistory, std::string> {
    auto output = runCommandOutput(std::format("git log -z -M --name-status --no-color --format=%x01%H --since='{} days ago'", days));
    if (!output) {
        return std::unexpected(output.error());
    }
    auto history = parseFileHistory(*output);
    history.days = days;
    return history;
}
