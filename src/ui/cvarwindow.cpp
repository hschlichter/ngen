#include "cvarwindow.h"
#include "uistyle.h"

#include "cvar.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

// A value's group: the first two parts of its name ("render.shadow" for "render.shadow.cascades").
auto groupOf(const std::string& name) -> std::string_view {
    auto first = name.find('.');
    if (first == std::string::npos) {
        return name;
    }
    auto second = name.find('.', first + 1);
    return std::string_view(name).substr(0, second == std::string::npos ? first : second);
}

auto drawEditor(cvar::Value& value) -> void {
    auto label = std::format("##{}", value.name());
    ImGui::SetNextItemWidth(-FLT_MIN);
    switch (value.type()) {
        case cvar::Type::Bool: {
            auto& typed = static_cast<cvar::Bool&>(value);
            bool on = typed.get();
            if (uistyle::checkbox(label.c_str(), &on)) {
                typed.set(on);
            }
            break;
        }
        case cvar::Type::Int: {
            auto& typed = static_cast<cvar::Int&>(value);
            int64_t number = typed.get();
            const auto& range = typed.range();
            bool edited = false;
            if (range.min && range.max) {
                auto min = (int64_t) *range.min;
                auto max = (int64_t) *range.max;
                edited = uistyle::sliderScalar(label.c_str(), ImGuiDataType_S64, &number, &min, &max);
            } else {
                // No range: a drag field moving 0.5 % of the value per pixel, as the magnitude is the cvar's own; a click types.
                auto speed = (float) std::max((double) std::llabs(number) * 0.005, 0.1);
                edited = ImGui::DragScalar(label.c_str(), ImGuiDataType_S64, &number, speed);
            }
            if (edited) {
                (void) typed.set(number);
            }
            break;
        }
        case cvar::Type::Float: {
            auto& typed = static_cast<cvar::Float&>(value);
            double number = typed.get();
            const auto& range = typed.range();
            bool edited = false;
            if (range.min && range.max) {
                double min = *range.min;
                double max = *range.max;
                // A range over three orders of magnitude (a distance) slides logarithmically; a range from 0 can't.
                auto flags = min > 0.0 && max / min >= 1000.0 ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;
                edited = uistyle::sliderScalar(label.c_str(), ImGuiDataType_Double, &number, &min, &max, "%.3g", flags);
            } else {
                // No range: a drag field moving 0.5 % of the value per pixel, as the magnitude is the cvar's own; a click types.
                auto speed = (float) std::max(std::abs(number) * 0.005, 0.001);
                edited = ImGui::DragScalar(label.c_str(), ImGuiDataType_Double, &number, speed, nullptr, nullptr, "%.3g");
            }
            if (edited) {
                (void) typed.set(number);
            }
            break;
        }
        case cvar::Type::Enum: {
            auto& typed = static_cast<cvar::Enum&>(value);
            if (ImGui::BeginCombo(label.c_str(), typed.choice().c_str())) {
                const auto& choices = typed.choices();
                for (size_t i = 0; i < choices.size(); i++) {
                    if (ImGui::Selectable(choices[i].c_str(), i == typed.get())) {
                        (void) typed.set(i);
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        case cvar::Type::Vec3: {
            auto& typed = static_cast<cvar::Vec3&>(value);
            auto v = typed.get();
            if (ImGui::DragFloat3(label.c_str(), v.data(), 0.005f, 0.0f, 0.0f, "%.3f")) {
                typed.set(v);
            }
            break;
        }
    }
}

} // namespace

auto drawCvarWindow(bool& show, CvarWindowState& state) -> void {
    if (!show) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(620, 520), ImGuiCond_FirstUseEver);
    if (!uistyle::beginWindow("Cvars", &show)) {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##filter", "filter by name", state.filter.data(), state.filter.size());
    ImGui::SameLine();
    uistyle::checkbox("changed only", &state.onlyChanged);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu values", cvar::all().size());

    std::string_view filter(state.filter.data());
    // Groups in name order, each value under its own group: two-part names ("render.prepass") sort between three-part groups.
    std::vector<std::string_view> groups;
    for (auto* value : cvar::all()) {
        auto group = groupOf(value->name());
        if (std::ranges::find(groups, group) == groups.end()) {
            groups.push_back(group);
        }
    }
    std::ranges::sort(groups);
    uistyle::beginPanel("##values");
    if (ImGui::BeginTable("##cvars", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("reset", ImGuiTableColumnFlags_WidthFixed, 50.0f);
        for (auto group : groups) {
            auto shown = [&](const cvar::Value* value) {
                const auto& name = value->name();
                return groupOf(name) == group && (filter.empty() || name.find(filter) != std::string::npos) && (!state.onlyChanged || !value->isDefault());
            };
            if (std::ranges::none_of(cvar::all(), shown)) {
                continue;
            }
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            bool open = ImGui::TreeNodeEx(std::string(group).c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen);
            ImGui::TableSetColumnIndex(2);
            if (ImGui::SmallButton(std::format("all##{}", group).c_str())) {
                for (auto* value : cvar::all()) {
                    if (groupOf(value->name()) == group) {
                        value->reset();
                    }
                }
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Put every value in %s back to its default.", std::string(group).c_str());
            }
            if (!open) {
                continue;
            }
            for (auto* value : cvar::all()) {
                if (!shown(value)) {
                    continue;
                }
                const auto& name = value->name();
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                auto shortName = std::string_view(name).substr(std::min(name.size(), group.size() + 1));
                if (value->isDefault()) {
                    ImGui::Text("  %.*s", (int) shortName.size(), shortName.data());
                } else {
                    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "* %.*s", (int) shortName.size(), shortName.data());
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s\n\n%s (%s), default %s", value->description().c_str(), name.c_str(), cvar::typeName(value->type()), value->defaultText().c_str());
                }
                ImGui::TableSetColumnIndex(1);
                drawEditor(*value);
                ImGui::TableSetColumnIndex(2);
                if (!value->isDefault() && ImGui::SmallButton(std::format("reset##{}", name).c_str())) {
                    value->reset();
                }
            }
        }
        ImGui::EndTable();
    }
    uistyle::endPanel();
    ImGui::End();
}

auto cvarBool(std::string_view name) -> cvar::Bool* {
    auto* value = cvar::find(name);
    return value != nullptr && value->type() == cvar::Type::Bool ? static_cast<cvar::Bool*>(value) : nullptr;
}

auto cvarFloat(std::string_view name) -> cvar::Float* {
    auto* value = cvar::find(name);
    return value != nullptr && value->type() == cvar::Type::Float ? static_cast<cvar::Float*>(value) : nullptr;
}

auto cvarCheckbox(const char* label, std::string_view name) -> bool {
    auto* value = cvarBool(name);
    bool on = value != nullptr && value->get();
    ImGui::BeginDisabled(value == nullptr);
    if (uistyle::checkbox(label, &on) && value != nullptr) {
        value->set(on);
    }
    ImGui::EndDisabled();
    if (value != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s\n\n%s", value->description().c_str(), value->name().c_str());
    }
    return on;
}

auto cvarProperty(const char* label, std::string_view name) -> bool {
    auto* value = cvarBool(name);
    auto tooltip = value != nullptr ? std::format("{}\n\n{}", value->description(), value->name()) : std::string();
    uistyle::property(label, tooltip);
    bool on = value != nullptr && value->get();
    ImGui::BeginDisabled(value == nullptr);
    if (uistyle::checkbox(std::format("##{}", name).c_str(), &on) && value != nullptr) {
        value->set(on);
    }
    ImGui::EndDisabled();
    return on;
}

auto cvarMenuItem(const char* label, const char* shortcut, std::string_view name, bool enabled) -> bool {
    auto* value = cvarBool(name);
    bool on = value != nullptr && value->get();
    if (ImGui::MenuItem(label, shortcut, &on, enabled && value != nullptr) && value != nullptr) {
        value->set(on);
    }
    return on;
}
