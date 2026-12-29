#include "codeline.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace {

auto isKeyword(std::string_view word) -> bool {
    static const std::set<std::string_view> keywords = {
        "alignas",
        "alignof",
        "auto",
        "bool",
        "break",
        "case",
        "catch",
        "char",
        "class",
        "concept",
        "const",
        "consteval",
        "constexpr",
        "constinit",
        "continue",
        "co_await",
        "co_return",
        "co_yield",
        "decltype",
        "default",
        "delete",
        "do",
        "double",
        "else",
        "enum",
        "explicit",
        "export",
        "extern",
        "false",
        "float",
        "for",
        "friend",
        "if",
        "inline",
        "int",
        "long",
        "mutable",
        "namespace",
        "new",
        "noexcept",
        "nullptr",
        "operator",
        "private",
        "protected",
        "public",
        "requires",
        "return",
        "short",
        "signed",
        "sizeof",
        "static",
        "static_assert",
        "static_cast",
        "struct",
        "switch",
        "template",
        "this",
        "thread_local",
        "throw",
        "true",
        "try",
        "typedef",
        "typename",
        "union",
        "unsigned",
        "using",
        "virtual",
        "void",
        "volatile",
        "while",
        "uint8_t",
        "uint16_t",
        "uint32_t",
        "uint64_t",
        "int32_t",
        "int64_t",
        "size_t",
        "float",
        "override",
        "final",
    };
    return keywords.contains(word);
}

} // namespace

auto codeTokens(std::string_view line, ImU32 baseColor) -> const std::vector<CodeToken>& {
    static thread_local std::vector<CodeToken> tokens;
    tokens.clear();
    auto emit = [&](std::string_view text, ImU32 color) {
        tokens.push_back(CodeToken{.text = text, .color = color});
    };
    const ImU32 stringColor = IM_COL32(0xb8, 0xc2, 0x7a, 0xff);
    const ImU32 keywordColor = IM_COL32(0xc5, 0xa5, 0xf5, 0xff);
    const ImU32 numberColor = IM_COL32(0xf0, 0xa3, 0x5e, 0xff);
    auto first = line.find_first_not_of(" \t");
    if (first != std::string_view::npos && line[first] == '#') {
        emit(line, codePreprocessorColor);
        return tokens;
    }
    size_t i = 0;
    while (i < line.size()) {
        char c = line[i];
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            emit(line.substr(i), codeCommentColor);
            break;
        }
        if (c == '"' || c == '\'') {
            size_t end = i + 1;
            while (end < line.size() && line[end] != c) {
                end += line[end] == '\\' ? 2 : 1;
            }
            end = std::min(end + 1, line.size());
            emit(line.substr(i, end - i), stringColor);
            i = end;
            continue;
        }
        if (std::isalpha((unsigned char) c) != 0 || c == '_') {
            size_t end = i;
            while (end < line.size() && (std::isalnum((unsigned char) line[end]) != 0 || line[end] == '_')) {
                end++;
            }
            auto word = line.substr(i, end - i);
            emit(word, isKeyword(word) ? keywordColor : baseColor);
            i = end;
            continue;
        }
        if (std::isdigit((unsigned char) c) != 0) {
            size_t end = i;
            while (end < line.size() && (std::isalnum((unsigned char) line[end]) != 0 || line[end] == '.' || line[end] == '\'')) {
                end++;
            }
            emit(line.substr(i, end - i), numberColor);
            i = end;
            continue;
        }
        size_t end = i + 1;
        while (end < line.size() && std::isalnum((unsigned char) line[end]) == 0 && line[end] != '_' && line[end] != '"' && line[end] != '\'' &&
               !(line[end] == '/' && end + 1 < line.size() && line[end + 1] == '/')) {
            end++;
        }
        emit(line.substr(i, end - i), baseColor);
        i = end;
    }
    return tokens;
}
