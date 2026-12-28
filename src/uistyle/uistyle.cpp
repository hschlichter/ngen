#include "uistyle.h"

#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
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

// The palette: a blue-grey base colour for the panels, two shades lighter for what stands out of
// them (raised: buttons), three shades toward black for what sits behind or below them (dark2 is the background the panels stand on, dark3
// the inset fields), white at low alpha for hover and lines, and one blue accent for what is checked, selected or active.
struct Palette {
    ImVec4 base = rgb(54, 61, 74);
    ImVec4 baseLight = rgb(64, 71, 85);
    ImVec4 raised = rgb(70, 78, 95);
    ImVec4 raisedLight = rgb(84, 93, 112);
    ImVec4 dark1 = rgb(38, 43, 52);
    ImVec4 dark2 = rgb(30, 34, 41);
    ImVec4 dark3 = rgb(22, 24, 30);
    ImVec4 fieldHovered = rgb(28, 31, 38);
    ImVec4 fieldActive = rgb(32, 36, 44);
    ImVec4 buttonActive = rgb(66, 104, 140);
    ImVec4 accent = rgb(112, 186, 250);
    ImVec4 accentLight = rgb(158, 207, 252);
};

// The hosted view's palette (applyHosted): near black, the windows a little see-through, so they read as overlays on the picture the editor
// shows, and a teal accent, the colour the editor frames that picture in, apart from the editor's blue.
constexpr auto hostedPalette() -> Palette {
    return Palette{
        .base = rgb(18, 20, 22, 0.94f),
        .baseLight = rgb(28, 31, 34),
        .raised = rgb(36, 40, 44),
        .raisedLight = rgb(48, 54, 59),
        .dark1 = rgb(12, 13, 15),
        .dark2 = rgb(8, 9, 10, 0.90f),
        .dark3 = rgb(4, 5, 6),
        .fieldHovered = rgb(14, 17, 19),
        .fieldActive = rgb(18, 22, 25),
        .buttonActive = rgb(40, 110, 130),
        .accent = rgb(64, 170, 200),
        .accentLight = rgb(120, 200, 222),
    };
}

Palette palette;
// Ctrl+W closes the focused window; not in a hosted view, whose editor owns the Ctrl chords.
bool closeShortcut = true;
constexpr ImVec4 text = rgb(205, 207, 210);
constexpr ImVec4 white = rgb(255, 255, 255);
constexpr ImVec4 clear = rgb(0, 0, 0, 0.0f);

auto applyColors(ImGuiStyle& style) -> void {
    auto* colors = style.Colors;
    colors[ImGuiCol_Text] = text;
    colors[ImGuiCol_TextDisabled] = withAlpha(text, 0.45f);
    colors[ImGuiCol_WindowBg] = palette.base;
    colors[ImGuiCol_ChildBg] = clear;
    colors[ImGuiCol_PopupBg] = palette.dark1;
    colors[ImGuiCol_Border] = palette.dark3;
    colors[ImGuiCol_BorderShadow] = clear;
    // Three kinds of widget, told apart: fields (text, numbers, sliders, a combo's value, an unchecked box) are inset, darker
    // than the window's background so they show on it and on a panel; buttons are raised, lighter than the panel; what is checked is filled
    // with the accent (uistyle::checkbox, uistyle::radioButton).
    colors[ImGuiCol_FrameBg] = palette.dark3;
    colors[ImGuiCol_FrameBgHovered] = palette.fieldHovered;
    colors[ImGuiCol_FrameBgActive] = palette.fieldActive;
    colors[ImGuiCol_TitleBg] = palette.dark2;
    colors[ImGuiCol_TitleBgActive] = palette.dark1;
    colors[ImGuiCol_TitleBgCollapsed] = palette.dark2;
    colors[ImGuiCol_MenuBarBg] = palette.dark2;
    colors[ImGuiCol_ScrollbarBg] = clear;
    colors[ImGuiCol_ScrollbarGrab] = withAlpha(white, 0.16f);
    colors[ImGuiCol_ScrollbarGrabHovered] = withAlpha(white, 0.26f);
    colors[ImGuiCol_ScrollbarGrabActive] = withAlpha(palette.accent, 0.8f);
    colors[ImGuiCol_CheckMark] = palette.accent;
    colors[ImGuiCol_SliderGrab] = withAlpha(palette.accent, 0.75f);
    colors[ImGuiCol_SliderGrabActive] = palette.accentLight;
    colors[ImGuiCol_Button] = palette.raised;
    colors[ImGuiCol_ButtonHovered] = palette.raisedLight;
    colors[ImGuiCol_ButtonActive] = palette.buttonActive;
    colors[ImGuiCol_Header] = withAlpha(palette.accent, 0.22f);
    colors[ImGuiCol_HeaderHovered] = withAlpha(white, 0.08f);
    colors[ImGuiCol_HeaderActive] = withAlpha(palette.accent, 0.32f);
    colors[ImGuiCol_Separator] = withAlpha(white, 0.10f);
    colors[ImGuiCol_SeparatorHovered] = withAlpha(palette.accent, 0.6f);
    colors[ImGuiCol_SeparatorActive] = palette.accent;
    colors[ImGuiCol_ResizeGrip] = withAlpha(white, 0.06f);
    colors[ImGuiCol_ResizeGripHovered] = withAlpha(palette.accent, 0.5f);
    colors[ImGuiCol_ResizeGripActive] = palette.accent;
    colors[ImGuiCol_InputTextCursor] = text;
    // Tabs: the tabs behind are dark, the selected one is the panel's own colour with the accent above it. The tabs behind
    // are a shade lighter than the background, so they still show on it.
    colors[ImGuiCol_Tab] = palette.dark1;
    colors[ImGuiCol_TabHovered] = palette.baseLight;
    colors[ImGuiCol_TabSelected] = palette.base;
    colors[ImGuiCol_TabSelectedOverline] = palette.accent;
    colors[ImGuiCol_TabDimmed] = palette.dark2;
    colors[ImGuiCol_TabDimmedSelected] = palette.base;
    colors[ImGuiCol_TabDimmedSelectedOverline] = withAlpha(palette.accent, 0.5f);
    // Docking, in the tools that dock their panes: where a dragged pane would land, and a dockspace with nothing in it.
    colors[ImGuiCol_DockingPreview] = withAlpha(palette.accent, 0.35f);
    colors[ImGuiCol_DockingEmptyBg] = palette.dark2;
    colors[ImGuiCol_PlotLines] = palette.accent;
    colors[ImGuiCol_PlotLinesHovered] = white;
    colors[ImGuiCol_PlotHistogram] = palette.accent;
    colors[ImGuiCol_PlotHistogramHovered] = palette.accentLight;
    // Tables as trees: no grid between cells. The header stands apart by its background, rows by the alternate rows' tint, and the
    // outer edge and the line under the header are faint. A column's edge lights while hovered or dragged, as before.
    colors[ImGuiCol_TableHeaderBg] = palette.dark1;
    colors[ImGuiCol_TableBorderStrong] = withAlpha(white, 0.06f);
    colors[ImGuiCol_TableBorderLight] = clear;
    colors[ImGuiCol_TableRowBg] = clear;
    colors[ImGuiCol_TableRowBgAlt] = withAlpha(white, 0.025f);
    colors[ImGuiCol_TextLink] = palette.accent;
    colors[ImGuiCol_TextSelectedBg] = withAlpha(palette.accent, 0.35f);
    colors[ImGuiCol_TreeLines] = withAlpha(white, 0.15f);
    colors[ImGuiCol_DragDropTarget] = palette.accent;
    colors[ImGuiCol_DragDropTargetBg] = withAlpha(palette.accent, 0.15f);
    colors[ImGuiCol_UnsavedMarker] = text;
    colors[ImGuiCol_NavCursor] = palette.accent;
    colors[ImGuiCol_NavWindowingHighlight] = withAlpha(white, 0.7f);
    colors[ImGuiCol_NavWindowingDimBg] = withAlpha(palette.dark3, 0.5f);
    colors[ImGuiCol_ModalWindowDimBg] = withAlpha(palette.dark3, 0.6f);
}

auto applySizes(ImGuiStyle& style) -> void {
    // Roomier than ImGui's defaults, with slightly rounded corners and flat widgets: borders only around windows, popups and tables.
    style.WindowPadding = ImVec2(8.0f, 8.0f);
    style.FramePadding = ImVec2(8.0f, 4.0f);
    style.CellPadding = ImVec2(6.0f, 3.0f);
    style.ItemSpacing = ImVec2(8.0f, 5.0f);
    style.ItemInnerSpacing = ImVec2(5.0f, 4.0f);
    style.IndentSpacing = 18.0f;
    // Thin scrollbars: a 6 px grab with round ends, on no track.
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

    // Windows have no collapse arrow; a double-click on the title still collapses a window.
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_None;
}

// A number of any ImGui data type, as a double.
auto toDouble(ImGuiDataType type, const void* value) -> double {
    switch (type) {
        case ImGuiDataType_S8:
            return (double) *(const int8_t*) value;
        case ImGuiDataType_U8:
            return (double) *(const uint8_t*) value;
        case ImGuiDataType_S16:
            return (double) *(const int16_t*) value;
        case ImGuiDataType_U16:
            return (double) *(const uint16_t*) value;
        case ImGuiDataType_S32:
            return (double) *(const int32_t*) value;
        case ImGuiDataType_U32:
            return (double) *(const uint32_t*) value;
        case ImGuiDataType_S64:
            return (double) *(const int64_t*) value;
        case ImGuiDataType_U64:
            return (double) *(const uint64_t*) value;
        case ImGuiDataType_Float:
            return (double) *(const float*) value;
        case ImGuiDataType_Double:
            return *(const double*) value;
        default:
            return 0.0;
    }
}

// Where a value sits in its range, 0 to 1: in ratio for a logarithmic range of positive numbers, as ImGui's drag moves it.
auto rangeRatio(double value, double min, double max, bool logarithmic) -> float {
    if (max <= min) {
        return 0.0f;
    }
    double ratio = (value - min) / (max - min);
    if (logarithmic && min > 0.0 && value > 0.0) {
        ratio = std::log(value / min) / std::log(max / min);
    }
    return (float) std::clamp(ratio, 0.0, 1.0);
}

// A checkbox (square) or a radio button (round), the size of the text rather than ImGui's (the widgets' full height): off, inset like a
// field; on, filled with the accent, with a dark tick or dot. The item is the widgets' full height and its text sits on their baseline, so a
// row keeps its height and lines up with what is beside it. Returns whether it was pressed this frame.
auto toggle(const char* label, bool on, bool round) -> bool {
    const auto& style = ImGui::GetStyle();
    float height = ImGui::GetFrameHeight();
    float size = ImGui::GetFontSize();
    const char* labelEnd = ImGui::FindRenderedTextEnd(label);
    float textWidth = ImGui::CalcTextSize(label, labelEnd).x;
    float width = size + (textWidth > 0.0f ? style.ItemInnerSpacing.x + textWidth : 0.0f);

    ImGui::AlignTextToFramePadding();
    auto pos = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(label, ImVec2(width, height));
    bool hovered = ImGui::IsItemHovered();
    bool held = ImGui::IsItemActive();

    ImVec4 fill;
    if (on) {
        fill = hovered || held ? palette.accentLight : palette.accent;
    } else if (held) {
        fill = ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive);
    } else if (hovered) {
        fill = ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered);
    } else {
        fill = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    }
    // An unchecked toggle's fill barely lightens on hover, so hovering also outlines it in the accent; the label turns white either way.
    bool outlined = hovered && !on;
    auto outline = ImGui::GetColorU32(ImVec4(palette.accent.x, palette.accent.y, palette.accent.z, 0.8f));
    auto boxMin = ImVec2(pos.x, pos.y + (height - size) * 0.5f);
    auto boxMax = ImVec2(boxMin.x + size, boxMin.y + size);
    auto* drawList = ImGui::GetWindowDrawList();
    if (round) {
        auto centre = ImVec2(boxMin.x + size * 0.5f, boxMin.y + size * 0.5f);
        drawList->AddCircleFilled(centre, size * 0.5f, ImGui::GetColorU32(fill));
        if (outlined) {
            drawList->AddCircle(centre, size * 0.5f - 0.5f, outline, 0, 1.0f);
        }
        if (on) {
            drawList->AddCircleFilled(centre, size * 0.2f, ImGui::GetColorU32(palette.dark3));
        }
    } else {
        drawList->AddRectFilled(boxMin, boxMax, ImGui::GetColorU32(fill), style.FrameRounding);
        if (outlined) {
            drawList->AddRect(ImVec2(boxMin.x + 0.5f, boxMin.y + 0.5f), ImVec2(boxMax.x - 0.5f, boxMax.y - 0.5f), outline, style.FrameRounding, 0, 1.0f);
        }
        if (on) {
            float pad = std::max(1.0f, std::floor(size / 5.0f));
            ImGui::RenderCheckMark(drawList, ImVec2(boxMin.x + pad, boxMin.y + pad), ImGui::GetColorU32(palette.dark3), size - pad * 2.0f);
        }
    }
    if (textWidth > 0.0f) {
        auto labelColor = hovered || held ? IM_COL32_WHITE : ImGui::GetColorU32(ImGuiCol_Text);
        drawList->AddText(ImVec2(boxMax.x + style.ItemInnerSpacing.x, pos.y + style.FramePadding.y), labelColor, label, labelEnd);
    }
    return pressed;
}

// Shows the current row's tooltip if the row's last item (its widget) is hovered, and forgets it.
auto finishRow() -> void {
    if (!rowTooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s", rowTooltip.c_str());
    }
    rowTooltip.clear();
}

auto loadFonts(ImGuiIO& io, ImGuiStyle& style) -> void {
    // FreeType rasterizes the fonts in place of ImGui's stb_truetype. Light hinting snaps glyphs to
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
    // Number fields as spin sliders: a click without a drag opens a drag field for typing (sliderScalar is a drag field too).
    ImGui::GetIO().ConfigDragClickToInputText = true;
}

auto applyHosted() -> void {
    palette = hostedPalette();
    closeShortcut = false;
    applyColors(ImGui::GetStyle());
}

auto hostedAccent() -> ImVec4 {
    return hostedPalette().accent;
}

auto monoFont() -> ImFont* {
    return mono;
}

auto beginWindow(const char* name, bool* open, ImGuiWindowFlags flags) -> bool {
    // The window's background is read when the window begins, so the colour can be popped at once.
    ImGui::PushStyleColor(ImGuiCol_WindowBg, palette.dark2);
    bool visible = ImGui::Begin(name, open, flags);
    ImGui::PopStyleColor();
    // Ctrl+W closes a window that can be closed. The shortcut routes to the focused window (a panel's focus counts for its window), so only
    // that one closes.
    if (open != nullptr && closeShortcut && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_W)) {
        *open = false;
    }
    return visible;
}

auto toggleChip(const char* text, ImVec4 color, bool on, std::string_view tooltip) -> bool {
    chip(text, on ? color : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), tooltip);
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    return ImGui::IsItemClicked();
}

auto detailsSplitter(const char* id, float splitterHeight, float detailsHeight, float detailsMin, float& wanted) -> void {
    auto splitterMin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(ImGui::GetContentRegionAvail().x, splitterHeight));
    bool splitterHovered = ImGui::IsItemHovered();
    bool splitterActive = ImGui::IsItemActive();
    if (splitterHovered || splitterActive) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    }
    if (splitterHovered && !splitterActive) {
        ImGui::SetTooltip("Drag to resize the details; a double click gives them their first height");
    }
    if (splitterActive && ImGui::GetIO().MouseDelta.y != 0.0f) {
        wanted = std::max(detailsMin, detailsHeight - ImGui::GetIO().MouseDelta.y);
    }
    if (splitterHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        wanted = 0.0f;
    }
    auto splitterColor = ImGui::GetColorU32(splitterActive ? ImGuiCol_SeparatorActive : (splitterHovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator));
    float splitterY = std::floor(splitterMin.y + splitterHeight * 0.5f);
    float splitterWidth = ImGui::GetItemRectSize().x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(splitterMin.x, splitterY), ImVec2(splitterMin.x + splitterWidth, splitterY), splitterColor, splitterHovered || splitterActive ? 2.0f : 1.0f);
    // A grip in the middle, in the dim text's colour until hovered: three short pairs of lines.
    auto gripColor = splitterHovered || splitterActive ? splitterColor : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    float gripX = splitterMin.x + splitterWidth * 0.5f;
    for (int i = -1; i <= 1; i++) {
        float x = gripX + (float) i * ImGui::GetFontSize() * 0.35f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x - 4.0f, splitterY - 2.0f), ImVec2(x + 4.0f, splitterY - 2.0f), gripColor, 1.0f);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x - 4.0f, splitterY + 2.0f), ImVec2(x + 4.0f, splitterY + 2.0f), gripColor, 1.0f);
    }
}

auto beginPanel(const char* id, ImVec2 size, ImGuiWindowFlags flags, ImGuiChildFlags childFlags) -> bool {
    // The first panel of a docked window, under its tab bar, starts at the tabs, past the window's top padding, with square top corners: the
    // selected tab, in the panel's colour, runs into it as one shape.
    auto* window = ImGui::GetCurrentWindow();
    bool underTabs = window->DockIsActive && !window->DockNode->IsHiddenTabBar() && ImGui::GetCursorPos().y == ImGui::GetCursorStartPos().y;
    if (underTabs) {
        // As wide as the window and the tab bar, past the side padding too (a window without a horizontal scrollbar takes it); the bottom
        // keeps its padding, the gap to the pane below.
        const auto& padding = ImGui::GetStyle().WindowPadding;
        auto avail = ImGui::GetContentRegionAvail();
        auto width = ImGui::CalcItemSize(size, avail.x, avail.y).x;
        if (size.x <= 0.0f) {
            width += 2.0f * padding.x;
            size.x = width;
        }
        ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() - padding.x, ImGui::GetCursorPosY() - padding.y));
        // Under the panel's rounded top corners, in the panel's colour: the window's draw list is drawn before the panel's.
        auto top = ImGui::GetCursorScreenPos();
        window->DrawList->AddRectFilled(top, ImVec2(top.x + width, top.y + ImGui::GetStyle().ChildRounding + 1.0f), ImGui::GetColorU32(palette.base));
    }
    // ChildBg is read when the child begins, so the colour can be popped at once.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, palette.base);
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
    bool pressed = toggle(label, *value, false);
    if (pressed) {
        *value = !*value;
        ImGui::MarkItemEdited(ImGui::GetItemID());
    }
    return pressed;
}

auto radioButton(const char* label, bool active) -> bool {
    bool pressed = toggle(label, active, true);
    if (pressed) {
        ImGui::MarkItemEdited(ImGui::GetItemID());
    }
    return pressed;
}

auto radioButton(const char* label, int* value, int buttonValue) -> bool {
    bool clicked = radioButton(label, *value == buttonValue);
    if (clicked) {
        *value = buttonValue;
    }
    return clicked;
}

auto sliderScalar(const char* label, ImGuiDataType type, void* value, const void* min, const void* max, const char* format, ImGuiSliderFlags flags) -> bool {
    double low = toDouble(type, min);
    double high = toDouble(type, max);
    // ImGui's drag moves the value by speed per pixel, in ratio over the range when logarithmic; this speed makes the field's width the whole
    // range either way.
    float width = ImGui::CalcItemWidth();
    auto speed = (float) ((high - low) / std::max(1.0f, width));
    bool changed = ImGui::DragScalar(label, type, value, speed, min, max, format, flags);

    // The bar, over the field's bottom edge inside its rounding: a faint track, the accent up to the value.
    auto frameMin = ImGui::GetItemRectMin();
    auto frameMax = ImVec2(frameMin.x + width, ImGui::GetItemRectMax().y);
    float inset = std::max(ImGui::GetStyle().FrameRounding, 2.0f);
    float left = frameMin.x + inset;
    float right = frameMax.x - inset;
    float bottom = frameMax.y - 1.0f;
    float top = bottom - 2.0f;
    float ratio = rangeRatio(toDouble(type, value), low, high, (flags & ImGuiSliderFlags_Logarithmic) != 0);
    bool lit = ImGui::IsItemHovered() || ImGui::IsItemActive();
    auto* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), ImGui::GetColorU32(withAlpha(white, 0.08f)), 1.0f);
    drawList->AddRectFilled(ImVec2(left, top), ImVec2(left + (right - left) * ratio, bottom), ImGui::GetColorU32(lit ? palette.accentLight : palette.accent), 1.0f);
    return changed;
}

auto sliderFloat(const char* label, float* value, float min, float max, const char* format, ImGuiSliderFlags flags) -> bool {
    return sliderScalar(label, ImGuiDataType_Float, value, &min, &max, format, flags);
}

auto sliderInt(const char* label, int* value, int min, int max, const char* format, ImGuiSliderFlags flags) -> bool {
    return sliderScalar(label, ImGuiDataType_S32, value, &min, &max, format, flags);
}

auto chipWidth(const char* text) -> float {
    return ImGui::CalcTextSize(text).x + 2.0f * std::floor(ImGui::GetFontSize() * 0.35f);
}

auto chip(const char* text, ImVec4 color, std::string_view tooltip) -> void {
    auto size = ImVec2(chipWidth(text), ImGui::GetTextLineHeight());
    auto min = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    auto* drawList = ImGui::GetWindowDrawList();
    auto max = ImVec2(min.x + size.x, min.y + size.y);
    drawList->AddRectFilled(min, max, ImGui::GetColorU32(withAlpha(color, 0.16f)), size.y * 0.3f);
    drawList->AddText(ImVec2(min.x + std::floor(ImGui::GetFontSize() * 0.35f), min.y), ImGui::GetColorU32(color), text);
    if (!tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%.*s", (int) tooltip.size(), tooltip.data());
    }
}

auto dragAxes(const char* id, float* values, float speed, const char* format) -> AxesEdit {
    AxesEdit out;
    constexpr std::array<ImVec4, 3> colors = {axisXColor, axisYColor, axisZColor};
    constexpr std::array<const char*, 3> ids = {"##x", "##y", "##z"};
    float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    float width = std::floor((ImGui::CalcItemWidth() - 2.0f * spacing) / 3.0f);
    ImGui::PushID(id);
    for (int i = 0; i < 3; i++) {
        if (i > 0) {
            ImGui::SameLine(0.0f, spacing);
        }
        ImGui::SetNextItemWidth(width);
        out.changed = ImGui::DragFloat(ids[i], &values[i], speed, 0.0f, 0.0f, format) || out.changed;
        out.active = out.active || ImGui::IsItemActive();
        out.released = out.released || ImGui::IsItemDeactivatedAfterEdit();
        // The axis's mark: a bar down the field's left edge, inside its rounding.
        auto min = ImGui::GetItemRectMin();
        auto max = ImGui::GetItemRectMax();
        float bar = std::max(2.0f, std::floor(ImGui::GetFontSize() * 0.18f));
        ImGui::GetWindowDrawList()->AddRectFilled(min, ImVec2(min.x + bar, max.y), ImGui::GetColorU32(colors[i]), ImGui::GetStyle().FrameRounding, ImDrawFlags_RoundCornersLeft);
    }
    ImGui::PopID();
    return out;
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
