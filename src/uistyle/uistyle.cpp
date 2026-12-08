#include "uistyle.h"

#include <imgui.h>
#include <imgui_freetype.h>

#include <cfloat>
#include <string>

namespace {

// The fonts, compiled into the binary so a tool needs no file beside it. Both come with Dear ImGui (external/imgui/misc/fonts): DroidSans
// under the Apache License 2.0, Cousine under the SIL Open Font License 1.1.
constexpr unsigned char droidSans[] = {
#embed "DroidSans.ttf"
};
constexpr unsigned char cousine[] = {
#embed "Cousine-Regular.ttf"
};

constexpr float fontSize = 15.0f;

ImFont* mono = nullptr;

// The tooltip of the property grid's current row, shown while its last item is hovered; checked when the next row starts or the grid ends.
std::string rowTooltip;

// An sRGB colour from 0-255 channels, as ImGui's style holds them.
constexpr auto rgb(int r, int g, int b, float alpha = 1.0f) -> ImVec4 {
    return ImVec4((float) r / 255.0f, (float) g / 255.0f, (float) b / 255.0f, alpha);
}

constexpr auto withAlpha(ImVec4 color, float alpha) -> ImVec4 {
    color.w = alpha;
    return color;
}

// The palette of the Godot 4 editor's default theme: a blue-grey base colour for the panels, two shades lighter for what stands out of
// them (raised: buttons), three shades toward black for what sits behind or below them (dark2 is the background the panels stand on, dark3
// the inset fields), white at low alpha for hover and lines, and one blue accent for what is checked, selected or active.
constexpr ImVec4 base = rgb(54, 61, 74);
constexpr ImVec4 baseLight = rgb(64, 71, 85);
constexpr ImVec4 raised = rgb(70, 78, 95);
constexpr ImVec4 raisedLight = rgb(84, 93, 112);
constexpr ImVec4 dark1 = rgb(38, 43, 52);
constexpr ImVec4 dark2 = rgb(30, 34, 41);
constexpr ImVec4 dark3 = rgb(22, 24, 30);
constexpr ImVec4 accent = rgb(112, 186, 250);
constexpr ImVec4 accentLight = rgb(158, 207, 252);
constexpr ImVec4 text = rgb(205, 207, 210);
constexpr ImVec4 white = rgb(255, 255, 255);
constexpr ImVec4 clear = rgb(0, 0, 0, 0.0f);

auto applyColors(ImGuiStyle& style) -> void {
    auto* colors = style.Colors;
    colors[ImGuiCol_Text] = text;
    colors[ImGuiCol_TextDisabled] = withAlpha(text, 0.45f);
    colors[ImGuiCol_WindowBg] = base;
    colors[ImGuiCol_ChildBg] = clear;
    colors[ImGuiCol_PopupBg] = dark1;
    colors[ImGuiCol_Border] = dark3;
    colors[ImGuiCol_BorderShadow] = clear;
    // Three kinds of widget, told apart as in Godot: fields (text, numbers, sliders, a combo's value, an unchecked box) are inset, darker
    // than the window's background so they show on it and on a panel; buttons are raised, lighter than the panel; what is checked is filled
    // with the accent (uistyle::checkbox, uistyle::radioButton).
    colors[ImGuiCol_FrameBg] = dark3;
    colors[ImGuiCol_FrameBgHovered] = rgb(28, 31, 38);
    colors[ImGuiCol_FrameBgActive] = rgb(32, 36, 44);
    colors[ImGuiCol_TitleBg] = dark2;
    colors[ImGuiCol_TitleBgActive] = dark1;
    colors[ImGuiCol_TitleBgCollapsed] = dark2;
    colors[ImGuiCol_MenuBarBg] = dark2;
    colors[ImGuiCol_ScrollbarBg] = clear;
    colors[ImGuiCol_ScrollbarGrab] = withAlpha(white, 0.16f);
    colors[ImGuiCol_ScrollbarGrabHovered] = withAlpha(white, 0.26f);
    colors[ImGuiCol_ScrollbarGrabActive] = withAlpha(accent, 0.8f);
    colors[ImGuiCol_CheckMark] = accent;
    colors[ImGuiCol_SliderGrab] = withAlpha(accent, 0.75f);
    colors[ImGuiCol_SliderGrabActive] = accentLight;
    colors[ImGuiCol_Button] = raised;
    colors[ImGuiCol_ButtonHovered] = raisedLight;
    colors[ImGuiCol_ButtonActive] = rgb(66, 104, 140);
    colors[ImGuiCol_Header] = withAlpha(accent, 0.22f);
    colors[ImGuiCol_HeaderHovered] = withAlpha(white, 0.08f);
    colors[ImGuiCol_HeaderActive] = withAlpha(accent, 0.32f);
    colors[ImGuiCol_Separator] = withAlpha(white, 0.10f);
    colors[ImGuiCol_SeparatorHovered] = withAlpha(accent, 0.6f);
    colors[ImGuiCol_SeparatorActive] = accent;
    colors[ImGuiCol_ResizeGrip] = withAlpha(white, 0.06f);
    colors[ImGuiCol_ResizeGripHovered] = withAlpha(accent, 0.5f);
    colors[ImGuiCol_ResizeGripActive] = accent;
    colors[ImGuiCol_InputTextCursor] = text;
    // Tabs as in Godot's docks: the tabs behind are dark, the selected one is the panel's own colour with the accent above it. The tabs behind
    // are a shade lighter than the background, so they still show on it.
    colors[ImGuiCol_Tab] = dark1;
    colors[ImGuiCol_TabHovered] = baseLight;
    colors[ImGuiCol_TabSelected] = base;
    colors[ImGuiCol_TabSelectedOverline] = accent;
    colors[ImGuiCol_TabDimmed] = dark2;
    colors[ImGuiCol_TabDimmedSelected] = base;
    colors[ImGuiCol_TabDimmedSelectedOverline] = withAlpha(accent, 0.5f);
    colors[ImGuiCol_PlotLines] = accent;
    colors[ImGuiCol_PlotLinesHovered] = white;
    colors[ImGuiCol_PlotHistogram] = accent;
    colors[ImGuiCol_PlotHistogramHovered] = accentLight;
    // Tables as Godot's trees: no grid between cells. The header stands apart by its background, rows by the alternate rows' tint, and the
    // outer edge and the line under the header are faint. A column's edge lights while hovered or dragged, as before.
    colors[ImGuiCol_TableHeaderBg] = dark1;
    colors[ImGuiCol_TableBorderStrong] = withAlpha(white, 0.06f);
    colors[ImGuiCol_TableBorderLight] = clear;
    colors[ImGuiCol_TableRowBg] = clear;
    colors[ImGuiCol_TableRowBgAlt] = withAlpha(white, 0.025f);
    colors[ImGuiCol_TextLink] = accent;
    colors[ImGuiCol_TextSelectedBg] = withAlpha(accent, 0.35f);
    colors[ImGuiCol_TreeLines] = withAlpha(white, 0.15f);
    colors[ImGuiCol_DragDropTarget] = accent;
    colors[ImGuiCol_DragDropTargetBg] = withAlpha(accent, 0.15f);
    colors[ImGuiCol_UnsavedMarker] = text;
    colors[ImGuiCol_NavCursor] = accent;
    colors[ImGuiCol_NavWindowingHighlight] = withAlpha(white, 0.7f);
    colors[ImGuiCol_NavWindowingDimBg] = withAlpha(dark3, 0.5f);
    colors[ImGuiCol_ModalWindowDimBg] = withAlpha(dark3, 0.6f);
}

auto applySizes(ImGuiStyle& style) -> void {
    // Roomier than ImGui's defaults, with slightly rounded corners and flat widgets: borders only around windows, popups and tables.
    style.WindowPadding = ImVec2(8.0f, 8.0f);
    style.FramePadding = ImVec2(8.0f, 4.0f);
    style.CellPadding = ImVec2(6.0f, 3.0f);
    style.ItemSpacing = ImVec2(8.0f, 5.0f);
    style.ItemInnerSpacing = ImVec2(5.0f, 4.0f);
    style.IndentSpacing = 18.0f;
    // Thin scrollbars, as Godot's: a 6 px grab with round ends, on no track.
    style.ScrollbarSize = 10.0f;
    style.ScrollbarPadding = 2.0f;
    style.GrabMinSize = 10.0f;

    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = 1.0f;
    style.TabBarOverlineSize = 2.0f;
    style.SeparatorTextBorderSize = 1.0f;

    style.WindowRounding = 4.0f;
    style.ChildRounding = 3.0f;
    style.FrameRounding = 3.0f;
    style.PopupRounding = 3.0f;
    style.ScrollbarRounding = 3.0f;
    style.GrabRounding = 2.0f;
    style.TabRounding = 3.0f;

    // Godot's panels have no collapse arrow; a double-click on the title still collapses a window.
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_None;
}

// Shows the current row's tooltip if the row's last item (its widget) is hovered, and forgets it.
auto finishRow() -> void {
    if (!rowTooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s", rowTooltip.c_str());
    }
    rowTooltip.clear();
}

auto loadFonts(ImGuiIO& io, ImGuiStyle& style) -> void {
    // FreeType rasterizes the fonts, as it does in Godot, in place of ImGui's stb_truetype. Light hinting, Godot's default, snaps glyphs to
    // the pixel grid vertically only: crisp lines of text that keep the font's own spacing.
    io.Fonts->SetFontLoader(ImGuiFreeType::GetFontLoader());
    io.Fonts->FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;

    // The fonts' bytes stay in the binary for the atlas's lifetime; ImGui reads them, never frees or changes them.
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;

    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(droidSans), (int) sizeof(droidSans), fontSize, &config);
    mono = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(cousine), (int) sizeof(cousine), fontSize, &config);
    style.FontSizeBase = fontSize;
}

} // namespace

namespace uistyle {

auto apply() -> void {
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle();
    applyColors(style);
    applySizes(style);
    loadFonts(ImGui::GetIO(), style);
}

auto monoFont() -> ImFont* {
    return mono;
}

auto beginWindow(const char* name, bool* open, ImGuiWindowFlags flags) -> bool {
    // The window's background is read when the window begins, so the colour can be popped at once.
    ImGui::PushStyleColor(ImGuiCol_WindowBg, dark2);
    bool visible = ImGui::Begin(name, open, flags);
    ImGui::PopStyleColor();
    return visible;
}

auto beginPanel(const char* id, ImVec2 size, ImGuiWindowFlags flags, ImGuiChildFlags childFlags) -> bool {
    // ChildBg is read when the child begins, so the colour can be popped at once.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, base);
    bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding | childFlags, flags);
    ImGui::PopStyleColor();
    return visible;
}

auto endPanel() -> void {
    ImGui::EndChild();
}

auto beginSplit(const char* id, int columns) -> bool {
    // A table takes its border colours when it begins, so clearing them here hides this table's borders and no other's.
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, clear);
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, clear);
    bool visible = ImGui::BeginTable(id, columns, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV);
    ImGui::PopStyleColor(2);
    return visible;
}

auto checkbox(const char* label, bool* value) -> bool {
    // The colours are read while the box is drawn, so they follow the value from before this frame's click; the next frame shows the click.
    bool on = *value;
    if (on) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, accent);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, accentLight);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, accentLight);
        ImGui::PushStyleColor(ImGuiCol_CheckMark, dark3);
    }
    bool clicked = ImGui::Checkbox(label, value);
    if (on) {
        ImGui::PopStyleColor(4);
    }
    return clicked;
}

auto radioButton(const char* label, bool active) -> bool {
    // ImGui's dot nearly fills the circle, so a dark dot would leave only an accent rim; a light one shows the accent around it.
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, accent);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, accentLight);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, accentLight);
        ImGui::PushStyleColor(ImGuiCol_CheckMark, white);
    }
    bool clicked = ImGui::RadioButton(label, active);
    if (active) {
        ImGui::PopStyleColor(4);
    }
    return clicked;
}

auto radioButton(const char* label, int* value, int buttonValue) -> bool {
    bool clicked = radioButton(label, *value == buttonValue);
    if (clicked) {
        *value = buttonValue;
    }
    return clicked;
}

auto beginProperties(const char* id) -> bool {
    rowTooltip.clear();
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp)) {
        return false;
    }
    ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.4f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
    return true;
}

auto property(const char* label, std::string_view tooltip) -> void {
    finishRow();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, withAlpha(text, 0.7f));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    if (!tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%.*s", (int) tooltip.size(), tooltip.data());
    }
    rowTooltip = tooltip;
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

auto endProperties() -> void {
    finishRow();
    ImGui::EndTable();
}

} // namespace uistyle
