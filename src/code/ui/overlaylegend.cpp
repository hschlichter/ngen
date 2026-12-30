#define IMGUI_DEFINE_MATH_OPERATORS
#include "overlaylegend.h"

#include "codecanvas.h"
#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>

namespace {

constexpr ImVec4 legendColor(0x1e / 255.0f, 0x22 / 255.0f, 0x29 / 255.0f, 0.96f);
constexpr float legendMargin = 12.0f;
constexpr float legendWidth = OverlayLegend::extent - 2.0f * legendMargin;
constexpr float legendPadding = 8.0f;
// Under the breadcrumbs, whether they are shown or not, so the picker stays where it is.
constexpr float legendTop = 42.0f;
constexpr float pickerWidth = 136.0f;
constexpr float histogramHeight = 56.0f;
constexpr size_t mostRows = 10;

// One hue, darker to lighter as the value grows, so the order reads without a legend and with any colour vision.
constexpr std::array<ImVec4, 5> ramp{
    ImVec4(0x4a / 255.0f, 0x30 / 255.0f, 0x22 / 255.0f, 1.0f),
    ImVec4(0x85 / 255.0f, 0x45 / 255.0f, 0x20 / 255.0f, 1.0f),
    ImVec4(0xc9 / 255.0f, 0x66 / 255.0f, 0x24 / 255.0f, 1.0f),
    ImVec4(0xf9 / 255.0f, 0x9c / 255.0f, 0x45 / 255.0f, 1.0f),
    ImVec4(0xff / 255.0f, 0xe3 / 255.0f, 0xb8 / 255.0f, 1.0f),
};
// Usage's zero is no small value but another thing: nothing refers to it.
constexpr ImVec4 unusedColor(0x63 / 255.0f, 0xc7 / 255.0f, 0xd6 / 255.0f, 1.0f);
// The canvas's colours for the selection's edges, out and in, and for both.
constexpr ImVec4 usesColor(0x70 / 255.0f, 0xba / 255.0f, 0xfa / 255.0f, 1.0f);
constexpr ImVec4 usedByColor(0xe8 / 255.0f, 0xc4 / 255.0f, 0x68 / 255.0f, 1.0f);
constexpr ImVec4 bothColor(0xd4 / 255.0f, 0x8a / 255.0f, 0xe0 / 255.0f, 1.0f);
constexpr ImVec4 barColor(0x9a / 255.0f, 0xa1 / 255.0f, 0xad / 255.0f, 1.0f);

auto rampColor(float at) -> ImVec4 {
    float position = std::clamp(at, 0.0f, 1.0f) * (float) (ramp.size() - 1);
    auto index = std::min((size_t) position, ramp.size() - 2);
    return ImLerp(ramp[index], ramp[index + 1], position - (float) index);
}

auto binColor(TreemapOverlay overlay, uint32_t value) -> ImVec4 {
    if (overlay == TreemapOverlay::Types) {
        return barColor;
    }
    return overlayColor(overlay, NodeKind::Function, OverlayItem{.value = value, .relation = relationUsedBy});
}

auto binName(const OverlayBin& bin) -> std::string {
    return bin.from == bin.to ? std::format("{}", bin.from) : std::format("{}–{}", bin.from, bin.to);
}

// `text` cut at its start to fit: a qualified name's end tells it apart.
auto fitEnd(const std::string& text, float width) -> std::string {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) {
        return text;
    }
    size_t start = 0;
    std::string cut;
    do {
        start++;
        while (start < text.size() && ((unsigned char) text[start] & 0xc0) == 0x80) {
            start++;
        }
        cut = "…" + text.substr(start);
    } while (start < text.size() && ImGui::CalcTextSize(cut.c_str()).x > width);
    return cut;
}

} // namespace

auto overlayColor(TreemapOverlay overlay, NodeKind kind, const OverlayItem& item) -> ImVec4 {
    float strength = overlayStrength(overlay, item.value);
    if (overlay == TreemapOverlay::Types) {
        auto color = kindColorVec(kind);
        color.w = 0.3f + 0.7f * strength;
        return color;
    }
    if (overlay == TreemapOverlay::Relations) {
        auto color = item.relation == relationUses ? usesColor : (item.relation & relationUses) != 0 ? bothColor
                                                                                                     : usedByColor;
        color.w = 0.3f + 0.7f * strength;
        return color;
    }
    if (overlay == TreemapOverlay::Usage && item.value == 0) {
        return unusedColor;
    }
    return rampColor(strength);
}

auto OverlayLegend::place(const OverlayData* data, ImVec2 origin, ImVec2 size) -> ImVec4 {
    rect = {};
    rows = 0;
    legendShown = false;
    float width = pickerWidth + 2.0f * legendPadding;
    float height = ImGui::GetFrameHeight() + 2.0f * legendPadding;
    if (width + 2.0f * legendMargin > size.x || legendTop + height > size.y) {
        return rect;
    }
    if (data != nullptr) {
        float fullWidth = std::min(legendWidth, size.x - 2.0f * legendMargin);
        float line = ImGui::GetTextLineHeightWithSpacing();
        // The picker, the description's two lines, then a note's, or the key, the histogram and its labels.
        float fullHeight = 2.0f * legendPadding + ImGui::GetFrameHeightWithSpacing() + 2.0f * line;
        fullHeight += data->note.empty() ? histogramHeight + 2.25f * line : 3.0f * line;
        // Of the pane's height the legend takes a part: the ranking gives way first.
        float most = size.y * 0.6f;
        if (fullWidth >= 200.0f && fullHeight <= most) {
            legendShown = true;
            width = fullWidth;
            height = fullHeight;
            if (data->note.empty()) {
                float room = most - height - line * 0.5f;
                rows = std::min({mostRows, data->ranked.size(), (size_t) std::max(0.0f, room / line)});
                height += rows > 0 ? (float) rows * line + line * 0.5f : 0.0f;
            }
        }
    }
    auto at = origin + ImVec2(legendMargin, legendTop);
    rect = ImVec4(at.x, at.y, at.x + width, at.y + height);
    return rect;
}

auto OverlayLegend::drawKey(const CodeModel& model, const OverlayData& data) -> void {
    auto entry = [](const ImVec4& color, const std::string& text) {
        auto at = ImGui::GetCursorScreenPos();
        float height = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(at + ImVec2(0.0f, 3.0f), at + ImVec2(height - 6.0f, height - 3.0f), ImGui::ColorConvertFloat4ToU32(color), 2.0f);
        ImGui::Dummy(ImVec2(height - 6.0f, height));
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::TextUnformatted(text.c_str());
        ImGui::SameLine(0.0f, 12.0f);
    };
    if (data.overlay == TreemapOverlay::Types) {
        for (auto kind : {NodeKind::Class, NodeKind::Struct, NodeKind::Enum}) {
            auto count = std::ranges::count_if(data.items, [&](const auto& each) {
                return model.graph.node(each.first).kind == kind;
            });
            entry(kindColorVec(kind), std::format("{} {}", count, nodeKindName(kind)));
        }
    } else if (data.overlay == TreemapOverlay::Relations) {
        uint32_t uses = 0;
        uint32_t usedBy = 0;
        uint32_t both = 0;
        for (const auto& [id, item] : data.items) {
            uses += item.relation == relationUses ? 1 : 0;
            usedBy += item.relation == relationUsedBy ? 1 : 0;
            both += item.relation == (relationUses | relationUsedBy) ? 1 : 0;
        }
        entry(usedByColor, std::format("{} use it", usedBy));
        entry(usesColor, std::format("{} it uses", uses));
        entry(bothColor, std::format("{} both", both));
    } else if (data.overlay == TreemapOverlay::Usage) {
        entry(unusedColor, "no reference");
        entry(rampColor(0.2f), "few");
        entry(rampColor(1.0f), "many files");
    } else {
        entry(rampColor(0.0f), "few");
        entry(rampColor(1.0f), std::format("many {}", overlayInfo(data.overlay).unit));
    }
    ImGui::NewLine();
}

auto OverlayLegend::drawHistogram(CanvasState& canvas, const OverlayData& data, float width) -> void {
    auto& state = canvas.treemap;
    const auto& info = overlayInfo(data.overlay);
    auto* list = ImGui::GetWindowDrawList();
    auto origin = ImGui::GetCursorScreenPos();
    float line = ImGui::GetTextLineHeight();
    ImGui::InvisibleButton("##histogram", ImVec2(width, histogramHeight + line + 4.0f));
    auto count = (int32_t) data.bins.size();
    // A short histogram's bars stay bars.
    float step = std::min(width / (float) count, 28.0f);
    uint32_t most = 1;
    for (const auto& bin : data.bins) {
        most = std::max(most, bin.count);
    }
    auto barAt = [&](float x) {
        return std::clamp((int32_t) std::floor((x - origin.x) / step), 0, count - 1);
    };
    float mouse = ImGui::GetIO().MousePos.x;
    bool over = ImGui::IsItemHovered() && mouse < origin.x + step * (float) count;
    if (ImGui::IsItemActivated()) {
        dragFrom = over ? barAt(mouse) : -1;
        if (dragFrom < 0) {
            state.overlayFrom.reset();
            state.overlayTo.reset();
        } else {
            // A click on the only bar kept lets all through again.
            const auto& bin = data.bins[(size_t) dragFrom];
            if (state.overlayFrom == bin.from && state.overlayTo == bin.to) {
                state.overlayFrom.reset();
                state.overlayTo.reset();
                dragFrom = -1;
            }
        }
    }
    if (ImGui::IsItemActive() && dragFrom >= 0 && dragFrom < count) {
        auto to = barAt(mouse);
        state.overlayFrom = data.bins[(size_t) std::min(dragFrom, to)].from;
        state.overlayTo = data.bins[(size_t) std::max(dragFrom, to)].to;
    }

    float base = origin.y + histogramHeight;
    float labelEnd = 0.0f;
    for (int32_t i = 0; i < count; i++) {
        const auto& bin = data.bins[(size_t) i];
        float left = origin.x + step * (float) i;
        // The tail is what an overlay is for: a bin with anything in it shows.
        float height = bin.count > 0 ? std::max(3.0f, histogramHeight * (float) bin.count / (float) most) : 0.0f;
        auto color = binColor(data.overlay, bin.from);
        bool shown = (!state.overlayFrom || bin.to >= *state.overlayFrom) && (!state.overlayTo || bin.from <= *state.overlayTo);
        color.w *= shown ? 1.0f : 0.2f;
        list->AddRectFilled(ImVec2(left, base - height), ImVec2(left + step - 2.0f, base), ImGui::ColorConvertFloat4ToU32(color), std::min(3.0f, height * 0.5f), ImDrawFlags_RoundCornersTop);
        // The bins' first values, as many as there is room for.
        auto label = std::format("{}", bin.from);
        float labelWidth = ImGui::CalcTextSize(label.c_str()).x;
        if (left >= labelEnd) {
            list->AddText(ImVec2(left, base + 3.0f), ImGui::GetColorU32(shown ? ImGuiCol_Text : ImGuiCol_TextDisabled), label.c_str());
            labelEnd = left + labelWidth + 8.0f;
        }
    }
    list->AddLine(ImVec2(origin.x, base + 0.5f), ImVec2(origin.x + step * (float) count - 2.0f, base + 0.5f), ImGui::GetColorU32(ImGuiCol_Border));
    if (over && !ImGui::IsItemActive()) {
        const auto& bin = data.bins[(size_t) barAt(mouse)];
        ImGui::SetTooltip("%s %s\n%u %s, %llu lines of code\nClick or drag to show only these",
                          binName(bin).c_str(),
                          std::string(info.unit).c_str(),
                          bin.count,
                          std::string(info.items).c_str(),
                          (unsigned long long) bin.lines);
    }
}

auto OverlayLegend::drawPicker(TreemapState& state) -> void {
    ImGui::SetNextItemWidth(pickerWidth);
    auto preview = state.overlay == TreemapOverlay::None ? std::string("Overlay") : std::string(overlayInfo(state.overlay).title);
    if (ImGui::BeginCombo("##overlay", preview.c_str(), ImGuiComboFlags_HeightLargest)) {
        for (const auto& info : overlayInfos()) {
            if (ImGui::Selectable(std::string(info.title).c_str(), info.overlay == state.overlay)) {
                state.setOverlay(info.overlay);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", std::string(info.description).c_str());
            }
        }
        ImGui::EndCombo();
    } else if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Colour the treemap by a measure of the code");
    }
}

auto OverlayLegend::draw(const CodeModel& model, CanvasState& canvas, const OverlayData* data) -> void {
    if (rect.z <= rect.x) {
        return;
    }
    ImGui::SetCursorScreenPos(ImVec2(rect.x, rect.y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, legendColor);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(legendPadding, legendPadding));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0f);
    bool open = ImGui::BeginChild("##overlaylegend", ImVec2(rect.z - rect.x, rect.w - rect.y), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    if (open) {
        drawPicker(canvas.treemap);
        if (data != nullptr && legendShown) {
            drawLegend(model, canvas, *data);
        }
    }
    ImGui::EndChild();
}

auto OverlayLegend::drawLegend(const CodeModel& model, CanvasState& canvas, const OverlayData& data) -> void {
    auto& state = canvas.treemap;
    const auto& info = overlayInfo(data.overlay);
    float width = ImGui::GetContentRegionAvail().x;
    // What is kept, at the picker's right.
    std::string kept;
    if (state.overlayFrom || state.overlayTo) {
        uint32_t shown = 0;
        for (const auto& [id, item] : data.items) {
            shown += overlayShows(state, item.value) ? 1 : 0;
        }
        auto from = state.overlayFrom.value_or(0);
        kept = state.overlayTo ? std::format("{}–{}: {} of {}", from, *state.overlayTo, shown, data.items.size()) : std::format("from {}: {} of {}", from, shown, data.items.size());
    } else if (data.note.empty()) {
        kept = std::format("{} {}", data.items.size(), info.items);
    }
    ImGui::SameLine(width - ImGui::CalcTextSize(kept.c_str()).x + legendPadding);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", kept.c_str());
    // Two lines, whatever its length, so the rest stays in its place.
    float top = ImGui::GetCursorPosY();
    auto description = data.overlay == TreemapOverlay::Relations && data.subject != rootNode ? "What " + model.graph.node(data.subject).name + " uses, and what uses it, up to three steps away" : std::string(info.description);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", description.c_str());
    ImGui::SetCursorPosY(top + 2.0f * ImGui::GetTextLineHeightWithSpacing());
    if (!data.note.empty()) {
        ImGui::TextUnformatted(data.note.c_str());
    }
    ImGui::PopTextWrapPos();
    if (data.note.empty()) {
        drawKey(model, data);
        drawHistogram(canvas, data, width);
        float line = ImGui::GetTextLineHeightWithSpacing();
        if (rows > 0) {
            ImGui::Dummy(ImVec2(0.0f, line * 0.25f));
        }
        size_t drawn = 0;
        for (auto id : data.ranked) {
            if (drawn == rows) {
                break;
            }
            const auto& item = data.items.at(id);
            if (!overlayShows(state, item.value)) {
                continue;
            }
            drawn++;
            ImGui::PushID((int) id);
            auto at = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##row", id == canvas.selected, 0, ImVec2(0.0f, ImGui::GetTextLineHeight()))) {
                // Relations is about the selection: going to one of its rows keeps it.
                if (data.overlay != TreemapOverlay::Relations) {
                    canvas.selected = id;
                }
                state.show(id);
                state.followed = canvas.selected;
            }
            bool hovered = ImGui::IsItemHovered();
            auto color = overlayColor(data.overlay, model.graph.node(id).kind, item);
            auto* list = ImGui::GetWindowDrawList();
            float height = ImGui::GetTextLineHeight();
            list->AddRectFilled(at + ImVec2(0.0f, 3.0f), at + ImVec2(height - 6.0f, height - 3.0f), ImGui::ColorConvertFloat4ToU32(color), 2.0f);
            auto value = std::format("{}", item.value);
            float valueWidth = ImGui::CalcTextSize(value.c_str()).x;
            const auto& name = model.graph.node(id).fullName;
            list->AddText(at + ImVec2(height, 0.0f), ImGui::GetColorU32(ImGuiCol_Text), fitEnd(name, width - height - valueWidth - 10.0f).c_str());
            list->AddText(at + ImVec2(width - valueWidth, 0.0f), ImGui::GetColorU32(ImGuiCol_TextDisabled), value.c_str());
            if (hovered) {
                ImGui::SetTooltip("%s\n%s", name.c_str(), overlayText(model, data, id).c_str());
            }
            ImGui::PopID();
        }
    }
}
