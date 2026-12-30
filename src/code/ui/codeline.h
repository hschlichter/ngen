#pragma once

#include <imgui.h>

#include <string_view>
#include <vector>

// A line of code split into coloured tokens, as the code pane and the treemap draw it: comments, strings, preprocessor lines, keywords and
// numbers. Enough to read by, not a lexer: a line inside a block comment is coloured as code.

struct CodeToken {
    std::string_view text;
    ImU32 color = 0;
};

inline constexpr ImU32 codeCommentColor = IM_COL32(0x7a, 0x86, 0x78, 0xff);
inline constexpr ImU32 codePreprocessorColor = IM_COL32(0x7f, 0xd1, 0xb9, 0xff);

// The tokens in order; together they are the whole line. Views into `line`, valid until the next call on this thread.
auto codeTokens(std::string_view line, ImU32 baseColor) -> const std::vector<CodeToken>&;
