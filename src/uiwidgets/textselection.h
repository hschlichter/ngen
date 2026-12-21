#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace uiwidgets {

// The rows selected in a text view, without ImGui, so a tool's state and its commands hold it: rows count from 1, and 0 is no selection.
// The anchor is the row a drag or a Shift-click extends from.
struct TextSelection {
    uint32_t first = 0;
    uint32_t last = 0;
    int32_t anchor = -1;
    bool dragging = false;
    // What the rows are (a file, a diff): when it changes, the selection is cleared.
    std::string rowsKey;

    auto empty() const -> bool {
        return first == 0;
    }
    auto contains(uint32_t row) const -> bool {
        return row >= first && row <= last;
    }
    auto count() const -> uint32_t {
        return first == 0 ? 0 : last - first + 1;
    }
    auto select(int32_t from, int32_t to) -> void {
        first = (uint32_t) std::min(from, to);
        last = (uint32_t) std::max(from, to);
    }
    auto clear() -> void {
        first = 0;
        last = 0;
        anchor = -1;
    }
};

} // namespace uiwidgets
