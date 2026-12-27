#include "gitdiff.h"

#include "basetree.h"
#include "spawner.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>

namespace {

// Untracked files larger than this are not read for their lines.
constexpr uintmax_t untrackedReadLimit = 8u << 20;

auto parseNumber(std::string_view text, uint32_t& out) -> std::string_view {
    auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    if (error != std::errc()) {
        out = 0;
        return text;
    }
    return text.substr((size_t) (ptr - text.data()));
}

// "-12,3" or "+7": a start and a count, the count 1 when it is left out.
auto parseRange(std::string_view text, uint32_t& start, uint32_t& count) -> void {
    text.remove_prefix(1);
    text = parseNumber(text, start);
    count = 1;
    if (!text.empty() && text.front() == ',') {
        parseNumber(text.substr(1), count);
    }
}

// A path as git writes it in a diff's header lines: in double quotes with C escapes (\t, \", \\, \303 for a byte) when it has a byte git
// quotes, else as it is, with the tab git puts after a name that has a space. `rest` is moved past the path.
auto takeGitPath(std::string_view& rest) -> std::string {
    std::string out;
    if (rest.empty() || rest.front() != '"') {
        auto tab = rest.find('\t');
        out = std::string(rest.substr(0, tab));
        rest = tab == std::string_view::npos ? std::string_view() : rest.substr(tab + 1);
        return out;
    }
    size_t i = 1;
    while (i < rest.size() && rest[i] != '"') {
        char c = rest[i];
        if (c != '\\' || i + 1 >= rest.size()) {
            out += c;
            i++;
            continue;
        }
        char escaped = rest[i + 1];
        if (escaped >= '0' && escaped <= '7') {
            int value = 0;
            size_t digits = 0;
            while (digits < 3 && i + 1 + digits < rest.size() && rest[i + 1 + digits] >= '0' && rest[i + 1 + digits] <= '7') {
                value = value * 8 + (rest[i + 1 + digits] - '0');
                digits++;
            }
            out += (char) value;
            i += 1 + digits;
            continue;
        }
        switch (escaped) {
            case 'a':
                out += '\a';
                break;
            case 'b':
                out += '\b';
                break;
            case 't':
                out += '\t';
                break;
            case 'n':
                out += '\n';
                break;
            case 'v':
                out += '\v';
                break;
            case 'f':
                out += '\f';
                break;
            case 'r':
                out += '\r';
                break;
            default:
                out += escaped;
                break;
        }
        i += 2;
    }
    rest = i + 1 < rest.size() ? rest.substr(i + 1) : std::string_view();
    return out;
}

// A path git wrote with its prefix (a/ or b/), without it; empty for /dev/null.
auto withoutPrefix(const std::string& path) -> std::string {
    if (path.starts_with("a/") || path.starts_with("b/")) {
        return path.substr(2);
    }
    return std::string();
}

auto readText(const std::string& path, std::string& out) -> bool {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

auto lineCount(const std::string& text) -> uint32_t {
    auto lines = (uint32_t) std::ranges::count(text, '\n');
    if (!text.empty() && text.back() != '\n') {
        lines++;
    }
    return lines;
}

auto runGit(const std::string& command) -> std::expected<std::string, std::string> {
    return runCommandOutput(command);
}

} // namespace

auto parseGitDiff(const std::string& text) -> std::vector<FileDiff> {
    std::vector<FileDiff> files;
    FileDiff* file = nullptr;
    bool inHunk = false;
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string_view line(text.data() + start, end - start);
        start = end + 1;
        if (line.starts_with("diff --git ")) {
            files.emplace_back();
            file = &files.back();
            inHunk = false;
            // "diff --git a/<old> b/<new>": the paths are set again by the lines below when git gives them. Quoted, each is taken as it
            // ends; unquoted, they are split at " b/".
            auto rest = line.substr(11);
            if (!rest.empty() && rest.front() == '"') {
                file->oldPath = withoutPrefix(takeGitPath(rest));
                if (!rest.empty() && rest.front() == ' ') {
                    rest.remove_prefix(1);
                }
                file->path = withoutPrefix(takeGitPath(rest));
            } else {
                auto separator = rest.find(" b/");
                if (separator != std::string_view::npos && rest.starts_with("a/")) {
                    file->oldPath = std::string(rest.substr(2, separator - 2));
                    auto newPart = rest.substr(separator + 1);
                    file->path = withoutPrefix(takeGitPath(newPart));
                }
            }
            continue;
        }
        if (file == nullptr) {
            continue;
        }
        if (!inHunk) {
            if (line.starts_with("new file mode")) {
                file->created = true;
            } else if (line.starts_with("deleted file mode")) {
                file->deleted = true;
            } else if (line.starts_with("rename from ")) {
                auto rest = line.substr(12);
                file->oldPath = takeGitPath(rest);
            } else if (line.starts_with("rename to ")) {
                auto rest = line.substr(10);
                file->path = takeGitPath(rest);
            } else if (line.starts_with("index ") && line.find(" 160000") != std::string_view::npos) {
                file->submodule = true;
            } else if (line.starts_with("Binary files ")) {
                file->binary = true;
            } else if (line.starts_with("--- ")) {
                auto rest = line.substr(4);
                auto path = withoutPrefix(takeGitPath(rest));
                if (!path.empty()) {
                    file->oldPath = path;
                }
            } else if (line.starts_with("+++ ")) {
                auto rest = line.substr(4);
                auto path = withoutPrefix(takeGitPath(rest));
                if (!path.empty()) {
                    file->path = path;
                }
            }
        }
        if (line.starts_with("@@ ")) {
            inHunk = true;
            // "@@ -<old> +<new> @@ <context>"
            auto plus = line.find(" +", 3);
            auto close = line.find(" @@", 3);
            if (plus == std::string_view::npos || close == std::string_view::npos) {
                continue;
            }
            Hunk hunk;
            parseRange(line.substr(3, plus - 3), hunk.oldStart, hunk.oldCount);
            parseRange(line.substr(plus + 1, close - plus - 1), hunk.newStart, hunk.newCount);
            file->hunks.push_back(hunk);
            continue;
        }
        if (inHunk && !line.empty()) {
            if (line.front() == '+') {
                file->added++;
            } else if (line.front() == '-') {
                file->removed++;
            }
        }
    }
    for (auto& each : files) {
        if (each.deleted) {
            each.path = each.oldPath;
        }
        if (each.created) {
            each.oldPath = each.path;
        }
    }
    std::ranges::sort(files, [](const FileDiff& a, const FileDiff& b) {
        return a.path < b.path;
    });
    return files;
}

auto readLineDiff(const std::string& revision) -> std::expected<std::vector<FileDiff>, std::string> {
    auto output = runGit(std::format("git diff -M -U0 --no-color --no-ext-diff --src-prefix=a/ --dst-prefix=b/ {}", shellQuoted(revision)));
    if (!output) {
        return std::unexpected(output.error());
    }
    auto files = parseGitDiff(*output);

    auto untracked = runGit("git ls-files --others --exclude-standard -z");
    if (!untracked) {
        return std::unexpected(untracked.error());
    }
    size_t start = 0;
    while (start < untracked->size()) {
        auto end = untracked->find('\0', start);
        if (end == std::string::npos) {
            end = untracked->size();
        }
        FileDiff file;
        file.path = untracked->substr(start, end - start);
        file.oldPath = file.path;
        file.created = true;
        file.untracked = true;
        start = end + 1;
        if (file.path.empty()) {
            continue;
        }
        std::error_code error;
        auto size = std::filesystem::file_size(file.path, error);
        std::string text;
        if (error || size > untrackedReadLimit || !readText(file.path, text) || text.find('\0') != std::string::npos) {
            file.binary = true;
        } else {
            file.added = lineCount(text);
            file.hunks.push_back(Hunk{.oldStart = 0, .oldCount = 0, .newStart = 1, .newCount = file.added});
        }
        files.push_back(std::move(file));
    }
    std::ranges::sort(files, [](const FileDiff& a, const FileDiff& b) {
        return a.path < b.path;
    });
    return files;
}

auto readFileDiff(const std::string& revision, const FileDiff& file, bool wholeFile) -> std::expected<std::string, std::string> {
    if (file.untracked) {
        std::string text;
        if (!readText(file.path, text)) {
            return std::unexpected(std::format("cannot read {}", file.path));
        }
        auto lines = lineCount(text);
        std::string out = std::format("@@ -0,0 +1,{} @@\n", lines);
        size_t begin = 0;
        while (begin < text.size()) {
            auto end = text.find('\n', begin);
            if (end == std::string::npos) {
                end = text.size();
            }
            out += "+";
            out.append(text, begin, end - begin);
            out += "\n";
            begin = end + 1;
        }
        return out;
    }
    std::string paths = shellQuoted(file.path);
    if (file.oldPath != file.path) {
        paths = shellQuoted(file.oldPath) + " " + paths;
    }
    // Context longer than any file: git writes the whole file as one hunk.
    int context = wholeFile ? 100000000 : 3;
    return runGit(std::format("git diff -M -U{} --no-color --no-ext-diff --src-prefix=a/ --dst-prefix=b/ {} -- {}", context, shellQuoted(revision), paths));
}
