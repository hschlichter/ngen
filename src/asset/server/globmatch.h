#pragma once

#include <string_view>

// Whether `text` matches `pattern`, where '*' matches any run of characters (slashes too).
inline auto globMatch(std::string_view pattern, std::string_view text) -> bool {
    size_t p = 0;
    size_t t = 0;
    size_t starAt = std::string_view::npos;
    size_t starText = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            starAt = p++;
            starText = t;
        } else if (p < pattern.size() && pattern[p] == text[t]) {
            p++;
            t++;
        } else if (starAt != std::string_view::npos) {
            p = starAt + 1;
            t = ++starText;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        p++;
    }
    return p == pattern.size();
}
