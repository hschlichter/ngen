#define IMGUI_DEFINE_MATH_OPERATORS
#include "textview.h"

#include "uistyle.h"

#include <algorithm>

namespace uiwidgets {

auto TextView::begin(const char* id, ImVec2 size) -> bool {
    ImGui::PushFont(uistyle::monoFont(), 0.0f);
    open = ImGui::BeginChild(id, size, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    if (open) {
        // Rows with no spacing between them, so each is exactly the height the clipper is given: a row taller than that makes the content's
        // height depend on the rows drawn, and the view jumps when scrolled at its end.
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
        rowHeight = ImGui::GetTextLineHeight();
    }
    return open;
}

auto TextView::lineHeight() const -> float {
    return rowHeight;
}

auto TextView::scrollToRow(float row) -> void {
    ImGui::SetScrollY(std::max(0.0f, row * rowHeight));
}

auto TextView::rows(uint32_t count, const TextSelection& selection, const DrawRow& background, const DrawRow& foreground) -> void {
    rowCount = count;
    originY = ImGui::GetCursorScreenPos().y;
    const ImU32 selectedFill = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
    ImGuiListClipper clipper;
    clipper.Begin((int) count, rowHeight);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
            auto row = (uint32_t) i;
            auto pos = ImGui::GetCursorScreenPos();
            ImVec2 rowEnd = pos + ImVec2(ImGui::GetWindowWidth() + ImGui::GetScrollX(), rowHeight);
            background(row, pos, rowEnd);
            if (selection.contains(row + 1)) {
                ImGui::GetWindowDrawList()->AddRectFilled(pos, rowEnd, selectedFill);
            }
            foreground(row, pos, rowEnd);
        }
    }
}

auto TextView::select(TextSelection& selection, std::string_view rowsKey, const CopyMenu& menu) -> CopyRequest {
    if (rowsKey != selection.rowsKey) {
        selection.rowsKey = std::string(rowsKey);
        selection.first = 0;
        selection.last = 0;
        selection.anchor = -1;
        selection.dragging = false;
    }
    if (rowCount == 0) {
        return CopyRequest::None;
    }
    // A selection a command made starts at its first row.
    if (selection.first != 0 && selection.anchor < 0) {
        selection.anchor = (int32_t) selection.first;
    }
    auto& io = ImGui::GetIO();
    auto rowAt = [&](float y) {
        return (int32_t) std::clamp((y - originY) / rowHeight, 0.0f, (float) rowCount - 1.0f) + 1;
    };
    // Over the rows, not the scrollbars.
    bool hovered = ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive();
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        auto row = rowAt(io.MousePos.y);
        if (!io.KeyShift || selection.anchor < 0) {
            selection.anchor = row;
        }
        selection.select(selection.anchor, row);
        selection.dragging = true;
    }
    if (selection.dragging) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            selection.select(selection.anchor, rowAt(io.MousePos.y));
            float top = ImGui::GetWindowPos().y;
            float bottom = top + ImGui::GetWindowHeight();
            if (io.MousePos.y < top) {
                ImGui::SetScrollY(ImGui::GetScrollY() - rowHeight);
            } else if (io.MousePos.y > bottom) {
                ImGui::SetScrollY(ImGui::GetScrollY() + rowHeight);
            }
        } else {
            selection.dragging = false;
        }
    }
    auto request = CopyRequest::None;
    if (ImGui::IsWindowFocused() && selection.first != 0) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) {
            request = CopyRequest::WithLocation;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            selection.clear();
        }
    }
    // A right click copies: on a row outside the selection, it selects that row first.
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        auto row = (uint32_t) rowAt(io.MousePos.y);
        if (!selection.contains(row)) {
            selection.anchor = (int32_t) row;
            selection.select((int32_t) row, (int32_t) row);
        }
        ImGui::OpenPopup("##copylines");
    }
    if (ImGui::BeginPopup("##copylines")) {
        ImGui::PushFont(nullptr, 0.0f);
        if (ImGui::MenuItem(menu.withLocation, "Ctrl+C")) {
            request = CopyRequest::WithLocation;
        }
        if (ImGui::MenuItem(menu.location)) {
            request = CopyRequest::Location;
        }
        ImGui::PopFont();
        ImGui::EndPopup();
    }
    return request;
}

auto TextView::end() -> void {
    if (open) {
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::PopFont();
    open = false;
}

auto drawSelectionBar(const TextSelection& selection, ImVec4 hintColor) -> bool {
    ImGui::SameLine();
    auto dim = hintColor;
    if (selection.empty()) {
        ImGui::TextColored(dim, "· drag over lines to select, Ctrl+C copies them with their location");
        return false;
    }
    auto count = selection.count();
    ImGui::TextColored(dim, "· %u %s selected", count, count == 1 ? "line" : "lines");
    ImGui::SameLine();
    bool pressed = ImGui::SmallButton("Copy");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Copy the lines with their file and line numbers, in a fenced block, to paste into a chat (Ctrl+C)");
    }
    return pressed;
}

} // namespace uiwidgets
