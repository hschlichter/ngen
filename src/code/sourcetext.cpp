#include "sourcetext.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

auto SourceText::line(uint32_t number) const -> std::string_view {
    if (number == 0 || number > lineStarts.size()) {
        return {};
    }
    size_t begin = lineStarts[number - 1];
    size_t end = number < lineStarts.size() ? lineStarts[number] : text.size();
    while (end > begin && (text[end - 1] == '\n' || text[end - 1] == '\r')) {
        end--;
    }
    return std::string_view(text).substr(begin, end - begin);
}

auto makeSourceText(std::string text) -> SourceText {
    SourceText out;
    out.text = std::move(text);
    size_t start = 0;
    while (start < out.text.size()) {
        out.lineStarts.push_back((uint32_t) start);
        auto end = out.text.find('\n', start);
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return out;
}

auto countLines(std::string_view text) -> uint32_t {
    auto lines = (uint32_t) std::ranges::count(text, '\n');
    return !text.empty() && text.back() != '\n' ? lines + 1 : lines;
}

auto readFileText(const std::string& path) -> std::optional<std::string> {
    // No size, no file: a directory opens as one.
    std::error_code error;
    auto size = std::filesystem::file_size(path, error);
    std::ifstream in(path, std::ios::binary);
    if (error || !in) {
        return std::nullopt;
    }
    std::string text((size_t) size, '\0');
    in.read(text.data(), (std::streamsize) text.size());
    text.resize((size_t) in.gcount());
    return text;
}
