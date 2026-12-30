#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The project's source as it was when it was indexed: what the treemap draws. Kept in the CodeModel, so the text and the symbols' lines are
// of one state of the tree.

struct SourceText {
    std::string text;
    // Where each line starts in the text.
    std::vector<uint32_t> lineStarts;

    auto lineCount() const -> uint32_t {
        return (uint32_t) lineStarts.size();
    }
    // A line from 1, without its line break; empty past the end.
    auto line(uint32_t number) const -> std::string_view;
};

// By project-relative path.
using SourceTexts = std::unordered_map<std::string, SourceText>;

// A text split into lines. A line break at the end starts no line of its own.
auto makeSourceText(std::string text) -> SourceText;
// The same count without the split: a last line without a line break is a line.
auto countLines(std::string_view text) -> uint32_t;
// A whole file as it is, or nothing when it cannot be read.
auto readFileText(const std::string& path) -> std::optional<std::string>;
