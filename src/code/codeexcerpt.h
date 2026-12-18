#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A piece of a file as it is pasted into a chat or a review: where it is (path and lines), then its lines in a fenced block. What the code
// drawer copies, and code.drawer.copy answers.

// The fenced block's language, by the file's extension: cpp for C++ sources and headers, else the extension, else none.
auto fenceLanguage(std::string_view path) -> std::string;
// "path:first-last" (or "path:first" for one line), then the lines, from `first`, in a block.
auto codeExcerpt(std::string_view path, uint32_t first, const std::vector<std::string_view>& lines) -> std::string;

// A row of a diff as the drawer shows it: ' ' context, '+' added, '-' removed, '@' a hunk's head, '\\' git's note; the line in the base's
// file and in the working tree's (0 where it has none).
struct ExcerptDiffLine {
    char kind = ' ';
    uint32_t oldLine = 0;
    uint32_t newLine = 0;
    std::string_view text;
};
// "path:first-last, changes against <base>" with the working tree's lines the rows span (the base's, when they are all removed lines), then
// the rows in a diff block, each with its +, - or space.
auto diffExcerpt(std::string_view path, std::string_view base, const std::vector<ExcerptDiffLine>& rows) -> std::string;
