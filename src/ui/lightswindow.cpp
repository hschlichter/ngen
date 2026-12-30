#include "lightswindow.h"

#include "framelights.h"
#include "primquery.h"
#include "rendercvars.h"
#include "uistyle.h"

#include <imgui.h>

#include <algorithm>
#include <format>
#include <string_view>

namespace {

auto setMode(LightingMode mode) -> void {
    (void) rendercvars::lightingMode.set((size_t) mode);
}

auto vectorText(const glm::vec3& v) -> std::string {
    return std::format("{:.3f} {:.3f} {:.3f}", v.x, v.y, v.z);
}

auto stateColor(std::string_view state) -> ImVec4 {
    if (state == "active") {
        return {0.45f, 0.80f, 0.45f, 1.0f};
    }
    if (state == "excluded" || state == "unsupported") {
        return {0.95f, 0.70f, 0.25f, 1.0f};
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

auto shapeOf(const LightRow& row) -> const char* {
    return row.light != nullptr ? lightShapeName(row.light->light.shape) : "DistantLight";
}

auto textProperty(const char* label, const std::string& text, std::string_view tooltip = {}) -> void {
    uistyle::property(label, tooltip);
    ImGui::TextUnformatted(text.c_str());
}

auto drawDetails(const LightRow& row, bool current) -> void {
    ImGui::TextUnformatted(row.light != nullptr ? row.light->path.c_str() : "Preview sun (the view's own; no prim)");
    if (!row.reason.empty()) {
        ImGui::TextWrapped("%s: %s", row.state, row.reason.c_str());
    }
    if (!uistyle::beginProperties("##light")) {
        return;
    }
    if (row.light != nullptr) {
        const auto& light = row.light->light;
        textProperty("Colour", vectorText(light.color));
        textProperty("Intensity", std::format("{:g}", light.intensity));
        textProperty("Exposure", std::format("{:g}", light.exposure));
        if (light.shape != LightShape::Dome) {
            textProperty("Normalize", light.normalize ? "on" : "off", "On: the light's size changes its look, not its power.");
        }
        if (light.shape == LightShape::Sphere) {
            textProperty("Radius", std::format("{:g}, in the light's space", light.radius));
            textProperty("Treat as point", light.treatAsPoint ? "on" : "off");
        }
        for (const auto& input : light.ignoredInputs) {
            textProperty("Not read", input);
        }
        if (!row.light->note.empty()) {
            textProperty("Approximated", row.light->note);
        }
        if (light.shape == LightShape::Dome) {
            textProperty("Image", light.texture.empty() ? std::string("none") : light.texture);
        }
    }
    if (row.placed) {
        const auto& placed = *row.placed;
        textProperty("Strength scale", std::format("{:g}", placed.strengthScale), "What the light's shape and normalization make of colour x intensity x 2^exposure.");
        textProperty("Strength", vectorText(lightStrength(placed)), placed.type == LightType::Point ? "The light arriving at a surface that faces it from one metre away." : "The light arriving at a surface that faces it.");
        if (placed.type == LightType::Directional) {
            textProperty("Direction", vectorText(lightDirection(placed)), "Toward the light.");
            textProperty("Angle", std::format("{:g} degrees", placed.angle));
            const char* shadows = "off";
            if (row.shadowOwner) {
                shadows = "on: the cascades are fitted to it";
            } else if (placed.shadowEnable) {
                shadows = lightStrength(placed) == glm::vec3(0.0f) ? "on, but it gives no light" : "on, but another light has the cascades";
            }
            textProperty("Shadows", shadows);
        } else {
            textProperty("Position", vectorText(glm::vec3(placed.worldTransform[3])), "World metres.");
            textProperty("Falloff clamp", std::format("{:g} m", std::max(placed.radius, 0.01f)), "Closer than this the light gets no stronger.");
            textProperty("Shadows", "none: only distant lights cast them");
        }
    }
    std::string inFrame = "no";
    if (!current) {
        inFrame = "not known: the last frame was lit by earlier lights or another mode";
    } else if (row.inFrame) {
        inFrame = row.index ? std::format("light {}", *row.index) : std::string("the sky");
    }
    textProperty("In the frame", inFrame);
    uistyle::endProperties();
}

} // namespace

void drawLightsWindow(bool& show, LightsWindowState& state, const LightsReport& report) {
    if (!show) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(760, 640), ImGuiCond_FirstUseEver);
    if (!uistyle::beginWindow("Lights", &show)) {
        ImGui::End();
        return;
    }
    uistyle::beginPanel("##summary", ImVec2(0.0f, 0.0f), 0, ImGuiChildFlags_AutoResizeY);
    for (size_t i = 0; i < lightingModeLabels.size(); i++) {
        if (i > 0) {
            ImGui::SameLine();
        }
        if (uistyle::radioButton(std::format("{} lighting", lightingModeLabels[i]).c_str(), (size_t) report.mode == i)) {
            setMode((LightingMode) i);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", i == 0 ? "Only the scene's own lights." : "A fixed sun and fill in place of all the scene's lights. The scene doesn't change.");
        }
    }
    ImGui::Text("Scene: %u direct lights, sky: %s%s%s", report.direct, report.environment, report.environmentPath.empty() ? "" : " ", report.environmentPath.c_str());
    if (report.current) {
        const auto& rendered = report.rendered;
        const char* owner = !rendered.shadowIndex ? "no light" : (report.shadowOwner.empty() ? "the preview sun" : report.shadowOwner.c_str());
        ImGui::Text("Frame %llu: %u direct lights, %u shadow cascades from %s", (unsigned long long) report.frame, rendered.direct, rendered.cascades, owner);
    } else {
        ImGui::TextDisabled("Frame %llu: lit by earlier lights or another mode", (unsigned long long) report.frame);
    }
    uistyle::endPanel();

    const LightRow* selected = nullptr;
    float detailsHeight = ImGui::GetTextLineHeightWithSpacing() * 13.0f;
    uistyle::beginPanel("##lights", ImVec2(0.0f, -detailsHeight));
    if (report.rows.empty()) {
        ImGui::TextDisabled("The scene has no lights.");
    } else if (ImGui::BeginTable("##table", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Light", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Shape", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Strength", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Shadows", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin((int) report.rows.size());
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                const auto& row = report.rows[(size_t) i];
                auto path = row.light != nullptr ? row.light->path : std::string();
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                auto label = path.empty() ? std::string("Preview sun") : path;
                if (ImGui::Selectable(label.c_str(), state.selected == path, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    state.selected = path;
                    if (!path.empty() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        state.selectPrim = path;
                    }
                }
                if (ImGui::IsItemHovered() && !row.reason.empty()) {
                    ImGui::SetTooltip("%s", row.reason.c_str());
                }
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(shapeOf(row));
                ImGui::TableNextColumn();
                ImGui::TextColored(stateColor(row.state), "%s", row.state);
                ImGui::TableNextColumn();
                if (row.placed) {
                    ImGui::TextUnformatted(vectorText(lightStrength(*row.placed)).c_str());
                }
                ImGui::TableNextColumn();
                if (row.shadowOwner) {
                    ImGui::TextUnformatted("cascades");
                }
            }
        }
        ImGui::EndTable();
    }
    uistyle::endPanel();
    for (const auto& row : report.rows) {
        if ((row.light != nullptr ? row.light->path : std::string()) == state.selected) {
            selected = &row;
            break;
        }
    }
    uistyle::beginPanel("##details");
    if (selected != nullptr) {
        drawDetails(*selected, report.current);
    } else {
        ImGui::TextDisabled("Select a light. A double click selects its prim in the view.");
    }
    uistyle::endPanel();
    ImGui::End();
}

void drawLightingMarker(LightingMode mode, bool sceneUnlit, bool sceneHasLights) {
    bool preview = mode == LightingMode::Preview;
    if (!preview && !sceneUnlit) {
        return;
    }
    const auto* viewport = ImGui::GetMainViewport();
    constexpr float margin = 10.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x * 0.5f), viewport->WorkPos.y + margin), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.75f);
    auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##LightingMarker", nullptr, flags)) {
        ImGui::AlignTextToFramePadding();
        if (preview) {
            ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.35f, 1.0f), "Preview lighting");
            ImGui::SameLine();
            if (ImGui::Button("Use the scene's lights")) {
                setMode(LightingMode::Scene);
            }
        } else {
            ImGui::TextUnformatted(sceneHasLights ? "None of the scene's lights can be drawn" : "The scene has no lights");
            ImGui::SameLine();
            if (ImGui::Button("Preview lighting")) {
                setMode(LightingMode::Preview);
            }
        }
    }
    ImGui::End();
}
