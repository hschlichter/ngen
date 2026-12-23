#pragma once

#include "textselection.h"

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <string_view>

namespace uiwidgets {

// What a text view's user asked to copy: the selected rows with their location, or only the location.
enum class CopyRequest {
    None,
    WithLocation,
    Location,
};

// The right click's menu items, for the two copies: a tool whose rows have no location names its own (the rows as shown, as data).
struct CopyMenu {
    const char* withLocation = "Copy with location";
    const char* location = "Copy location";
};

// A scrolling view of text rows in the monospace font, each one line high with no spacing between them, of which only those on screen
// are drawn. A drag or a Shift-click selects rows, Escape clears them, Ctrl+C and a right click's menu ask to copy them. The tool draws
// each row and makes what is copied. One frame, in order:
//
//   begin -> (scrollToRow) -> rows -> select -> end
class TextView {
public:
    // A row's drawing: its index from 0, and its rectangle on screen (to the view's right edge). The cursor is at the row's start.
    using DrawRow = std::function<void(uint32_t row, ImVec2 min, ImVec2 max)>;

    // Begins the view's child window `id` with a horizontal scrollbar, `size` as ImGui::BeginChild's (0 fills the space left). Returns
    // whether its rows show; call end() either way.
    auto begin(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f)) -> bool;
    auto lineHeight() const -> float;
    // Scrolls so that `row` (from 0) is at the top.
    auto scrollToRow(float row) -> void;
    // Draws the rows on screen: `background` under the selection's fill, `foreground` over it.
    auto rows(uint32_t count, const TextSelection& selection, const DrawRow& background, const DrawRow& foreground) -> void;
    // The selection's input, after rows. `rowsKey` names what the rows are: when it changes, the selection is cleared. Past the view's top or
    // bottom a drag scrolls a line a frame. Returns what the user asked to copy this frame.
    auto select(TextSelection& selection, std::string_view rowsKey, const CopyMenu& menu = {}) -> CopyRequest;
    auto end() -> void;

private:
    bool open = false;
    float rowHeight = 0.0f;
    float originY = 0.0f;
    uint32_t rowCount = 0;
};

// The bar after a view's toolbar, its text in `hintColor`: how many rows are selected and a Copy button, or how to select. Returns whether
// Copy was pressed.
auto drawSelectionBar(const TextSelection& selection, ImVec4 hintColor) -> bool;

} // namespace uiwidgets
