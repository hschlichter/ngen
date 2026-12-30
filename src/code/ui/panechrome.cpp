#define IMGUI_DEFINE_MATH_OPERATORS
#include "panechrome.h"

#include "changemarks.h"
#include "codecolors.h"

#include <imgui_internal.h>

#include <algorithm>

auto paneSize(ImVec2 available) -> ImVec2 {
    return ImVec2(std::max(available.x, 64.0f), std::max(available.y, 64.0f));
}

auto drawIndexing(const uiwidgets::Canvas& surface) -> void {
    const char* text = "Indexing the code...";
    surface.drawList()->AddText(surface.origin() + (surface.size() - ImGui::CalcTextSize(text)) * 0.5f, dimTextColor, text);
}

auto applyPaneKeys(const uiwidgets::CanvasInput& input, const CodeGraph& graph, CanvasState& canvas, bool& fitRequested) -> void {
    if (!input.keys) {
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F)) {
        fitRequested = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_C) && canvas.selected != rootNode && isSymbol(graph.node(canvas.selected).kind)) {
        canvas.showCode(canvas.selected);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        canvas.selected = rootNode;
    }
}

auto drawPaneHeader(const uiwidgets::Canvas& surface, uiwidgets::LabelPlacer& placer, const std::string& crumbs, const std::string& detail) -> void {
    constexpr float margin = 8.0f;
    constexpr ImVec2 padding(8.0f, 4.0f);
    auto panel = [&](ImVec2 at, ImVec2 textSize, const std::string& text) {
        auto end = at + textSize + padding * 2.0f;
        surface.drawList()->AddRectFilled(at, end, panelColor, 4.0f);
        surface.drawList()->AddText(at + padding, textColor, text.c_str());
        placer.cover(ImVec4(at.x, at.y, end.x, end.y));
    };
    auto corner = surface.origin() + ImVec2(margin, margin);
    if (!crumbs.empty()) {
        panel(corner, ImGui::CalcTextSize(crumbs.c_str()), crumbs);
    }
    auto size = ImGui::CalcTextSize(detail.c_str());
    // The right corner's margin is a little wider than the left one's.
    panel(ImVec2(surface.origin().x + surface.size().x - size.x - 2.0f * padding.x - 12.0f, corner.y), size, detail);
}

auto minimapColor(NodeId node, NodeId selectedOwner, ImU32 selectedColor, const ChangeSet* changes) -> ImU32 {
    if (node == selectedOwner) {
        return selectedColor;
    }
    auto change = changes != nullptr ? changeOf(*changes, node) : Change::None;
    return change != Change::None ? changeColor(change) : IM_COL32(0x46, 0x4e, 0x5f, 0xff);
}
