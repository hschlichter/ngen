#define IMGUI_DEFINE_MATH_OPERATORS
#include "changemarks.h"

#include "uistyle.h"

#include <imgui_internal.h>

#include <format>

auto changeColorVec(Change change) -> ImVec4 {
    switch (change) {
        case Change::Added:
            return uistyle::addedColor;
        case Change::Changed:
            return uistyle::changedColor;
        case Change::Removed:
            return uistyle::removedColor;
        case Change::None:
            break;
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

auto changeColor(Change change, float alpha) -> ImU32 {
    auto color = changeColorVec(change);
    color.w *= alpha;
    return ImGui::ColorConvertFloat4ToU32(color);
}

auto changeMark(Change change) -> void {
    ImGui::TextColored(changeColorVec(change), "%s", changeGlyph(change));
    ImGui::SameLine();
}

auto changeRowFill(ImVec2 min, ImVec2 max, Change change, bool strong) -> void {
    if (change == Change::None) {
        return;
    }
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(min, max, changeColor(change, strong ? 0.2f : 0.08f));
    list->AddRectFilled(min, ImVec2(min.x + 3.0f, max.y), changeColor(change, strong ? 1.0f : 0.5f));
}

auto struckText(const ImVec4& color, std::string_view text) -> void {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
    auto min = ImGui::GetItemRectMin();
    auto max = ImGui::GetItemRectMax();
    float y = (min.y + max.y) * 0.5f + 1.0f;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), ImGui::ColorConvertFloat4ToU32(color), 1.0f);
}

auto lineCounts(uint32_t added, uint32_t removed) -> void {
    ImGui::SameLine();
    ImGui::TextColored(uistyle::addedColor, "+%u", added);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextColored(uistyle::removedColor, "−%u", removed);
}

auto lineCountsText(uint32_t added, uint32_t removed) -> std::string {
    return std::format("+{} −{}", added, removed);
}

auto shownChanges(const ChangeSet* changes, bool show) -> const ChangeSet* {
    return show ? changes : nullptr;
}
