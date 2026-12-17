#include "layoutsettings.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cstring>
#include <string_view>

namespace {

struct PaneFlag {
    const char* name;
    bool CanvasState::* open;
};

constexpr std::array<PaneFlag, 5> paneFlags{{
    {"Outline", &CanvasState::outlineOpen},
    {"Changes", &CanvasState::changesOpen},
    {"Inspector", &CanvasState::inspectorOpen},
    {"Flow", &CanvasState::flowOpen},
    {"Code", &CanvasState::drawerOpen},
}};

// One bit per pane, open or not, as noteLayoutChanges last saw them.
uint32_t lastOpen = 0;

auto openBits(const CanvasState& canvas) -> uint32_t {
    uint32_t bits = 0;
    for (size_t i = 0; i < paneFlags.size(); i++) {
        if (canvas.*(paneFlags[i].open)) {
            bits |= 1u << i;
        }
    }
    return bits;
}

auto readOpen(ImGuiContext* /*context*/, ImGuiSettingsHandler* /*handler*/, const char* name) -> void* {
    // Any non-null entry: the section has one, Panes.
    return std::strcmp(name, "Panes") == 0 ? reinterpret_cast<void*>(1) : nullptr;
}

auto readLine(ImGuiContext* /*context*/, ImGuiSettingsHandler* handler, void* /*entry*/, const char* line) -> void {
    auto& canvas = *static_cast<CanvasState*>(handler->UserData);
    std::string_view text = line;
    auto equals = text.find('=');
    if (equals == std::string_view::npos) {
        return;
    }
    auto name = text.substr(0, equals);
    bool open = text.substr(equals + 1) == "1";
    for (const auto& pane : paneFlags) {
        if (name == pane.name) {
            canvas.*(pane.open) = open;
        }
    }
}

auto applyAll(ImGuiContext* /*context*/, ImGuiSettingsHandler* handler) -> void {
    lastOpen = openBits(*static_cast<const CanvasState*>(handler->UserData));
}

auto writeAll(ImGuiContext* /*context*/, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) -> void {
    const auto& canvas = *static_cast<const CanvasState*>(handler->UserData);
    out->appendf("[%s][Panes]\n", handler->TypeName);
    for (const auto& pane : paneFlags) {
        out->appendf("%s=%d\n", pane.name, canvas.*(pane.open) ? 1 : 0);
    }
    out->append("\n");
}

} // namespace

auto registerLayoutSettings(CanvasState& canvas) -> void {
    ImGuiSettingsHandler handler;
    handler.TypeName = "NgenCode";
    handler.TypeHash = ImHashStr("NgenCode");
    handler.ReadOpenFn = readOpen;
    handler.ReadLineFn = readLine;
    handler.ApplyAllFn = applyAll;
    handler.WriteAllFn = writeAll;
    handler.UserData = &canvas;
    ImGui::AddSettingsHandler(&handler);
    lastOpen = openBits(canvas);
}

auto noteLayoutChanges(const CanvasState& canvas) -> void {
    auto bits = openBits(canvas);
    if (bits != lastOpen) {
        lastOpen = bits;
        ImGui::MarkIniSettingsDirty();
    }
}
