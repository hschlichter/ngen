#include "codeexcerpt.h"

#include <algorithm>
#include <format>

namespace {

auto lineRange(uint32_t first, uint32_t last) -> std::string {
    return first == last ? std::format("{}", first) : std::format("{}-{}", first, last);
}

} // namespace

auto fenceLanguage(std::string_view path) -> std::string {
    auto dot = path.rfind('.');
    auto slash = path.rfind('/');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    auto extension = std::string(path.substr(dot + 1));
    for (std::string_view cpp : {"h", "hpp", "hh", "hxx", "cpp", "cc", "cxx", "inl", "ipp"}) {
        if (extension == cpp) {
            return "cpp";
        }
    }
    return extension;
}

auto codeExcerpt(std::string_view path, uint32_t first, const std::vector<std::string_view>& lines) -> std::string {
    if (lines.empty()) {
        return {};
    }
    auto last = first + (uint32_t) lines.size() - 1;
    std::string out = std::format("{}:{}\n```{}\n", path, lineRange(first, last), fenceLanguage(path));
    for (auto line : lines) {
        out += line;
        out += '\n';
    }
    out += "```\n";
    return out;
}

auto diffExcerpt(std::string_view path, std::string_view base, const std::vector<ExcerptDiffLine>& rows) -> std::string {
    if (rows.empty()) {
        return {};
    }
    // The working tree's lines the rows span; the base's when every row is a removed line.
    uint32_t first = UINT32_MAX;
    uint32_t last = 0;
    for (const auto& row : rows) {
        if (row.newLine != 0) {
            first = std::min(first, row.newLine);
            last = std::max(last, row.newLine);
        }
    }
    std::string where;
    if (first != UINT32_MAX) {
        where = std::format("{}:{}, changes against {}", path, lineRange(first, last), base);
    } else {
        for (const auto& row : rows) {
            if (row.oldLine != 0) {
                first = std::min(first, row.oldLine);
                last = std::max(last, row.oldLine);
            }
        }
        where = first != UINT32_MAX ? std::format("{}, lines {} at {}, removed", path, lineRange(first, last), base)
                                    : std::format("{}, changes against {}", path, base);
    }
    std::string out = where + "\n```diff\n";
    for (const auto& row : rows) {
        if (row.kind == '@') {
            out += row.text;
        } else {
            out += row.kind;
            out += row.text;
        }
        out += '\n';
    }
    out += "```\n";
    return out;
}
