#include "sourcetext.h"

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
