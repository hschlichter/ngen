#define IMGUI_DEFINE_MATH_OPERATORS
#include "codetreemap.h"

#include "changemarks.h"
#include "codecanvas.h"
#include "codeline.h"
#include "labelplacer.h"
#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <string>
#include <vector>

using uiwidgets::CanvasView;

namespace {

constexpr ImU32 backgroundColor = IM_COL32(0x16, 0x18, 0x1e, 0xff);
constexpr ImU32 groupColor = IM_COL32(0x22, 0x26, 0x2e, 0xff);
constexpr ImU32 headingColor = IM_COL32(0x2e, 0x35, 0x42, 0xff);
constexpr ImU32 tileColor = IM_COL32(0x1b, 0x1e, 0x25, 0xff);
constexpr ImU32 tileBorderColor = IM_COL32(0x3a, 0x41, 0x50, 0xff);
constexpr ImU32 pathRowColor = IM_COL32(0x3a, 0x44, 0x56, 0xff);
constexpr ImU32 groupLabelColor = IM_COL32(0x36, 0x4a, 0x66, 0xf4);
constexpr ImU32 groupBorderColor = IM_COL32(0x5a, 0x68, 0x80, 0xff);
constexpr ImU32 labelColor = IM_COL32(0x17, 0x1a, 0x21, 0xd8);
constexpr ImU32 panelColor = IM_COL32(0x1e, 0x22, 0x29, 0xe8);
constexpr ImU32 textColor = IM_COL32(0xcd, 0xcf, 0xd2, 0xff);
constexpr ImU32 dimTextColor = IM_COL32(0x8a, 0x91, 0x9d, 0xff);
constexpr ImU32 lineNumberColor = IM_COL32(0x5c, 0x64, 0x72, 0xff);
constexpr ImU32 titleColor = IM_COL32(0xff, 0xff, 0xff, 0xff);
constexpr ImU32 accentColor = IM_COL32(0x70, 0xba, 0xfa, 0xff);

// The bands' strength from the overview to the text, and the row heights in pixels between which it falls: the text is read over them.
constexpr float bandStrong = 0.78f;
constexpr float bandFaint = 0.09f;
constexpr float bandFadeFrom = 0.8f;
constexpr float bandFadeTo = 3.0f;
// From this row height a line's bar is its words, each in its colour; below it, one bar.
constexpr float wordBarsFrom = 2.0f;
constexpr float labelSize = 13.0f;
constexpr float groupLabelSize = 14.0f;
// The dimming over what a change did not touch, and the strength left to the bands of a file it did, so its lines stand out.
constexpr ImU32 unchangedVeil = IM_COL32(0x16, 0x18, 0x1e, 0xb0);
constexpr float bandsUnderChanges = 0.35f;
// An overlay's colours from the overview to the text, and what it does not colour. Where the text is read, a strip between the line numbers
// and the code keeps the colour whole.
constexpr float overlayStrong = 0.92f;
constexpr float overlayFaint = 0.13f;
constexpr ImU32 overlayRestColor = IM_COL32(0x7a, 0x84, 0x94, 0xff);
constexpr float overlayRestStrong = 0.16f;
constexpr float overlayRestFaint = 0.04f;
// A pane at least this wide keeps the legend's place free of what the camera goes to.
constexpr float widthBesideLegend = 1100.0f;

auto withAlpha(ImU32 color, float alpha) -> ImU32 {
    auto value = (ImU32) std::clamp(alpha * 255.0f, 0.0f, 255.0f);
    return (color & ~IM_COL32_A_MASK) | (value << IM_COL32_A_SHIFT);
}

auto toScreen(const CanvasView& view, const TreemapRect& rect) -> ImRect {
    return ImRect(view.toScreen(rect.x, rect.y), view.toScreen(rect.x + rect.width, rect.y + rect.height));
}

// A field, a variable or a declaration is a line or two in what holds it: found by a click, not coloured.
auto drawsBand(const TreemapBand& band) -> bool {
    return !band.declaration && band.kind != NodeKind::Field && band.kind != NodeKind::Variable;
}

// A UTF-8 text's columns: its characters, a tab as wide as Dear ImGui draws it.
auto columnsOf(std::string_view text) -> uint32_t {
    uint32_t columns = 0;
    for (char c : text) {
        if (c == '\t') {
            columns += IM_TABSIZE;
        } else if (((unsigned char) c & 0xc0) != 0x80) {
            columns++;
        }
    }
    return columns;
}

// Text on the tile's grid: every character `charWidth` after the one before. The font's own advance is whole pixels at every size, so it
// matches the grid at some sizes only; at the others each character is placed.
struct GridText {
    ImDrawList* list = nullptr;
    ImFont* font = nullptr;
    float size = 0.0f;
    float charWidth = 0.0f;
    bool matches = false;

    GridText(ImDrawList* list, ImFont* font, float size, float charWidth) : list(list), font(font), size(size), charWidth(charWidth) {
        auto* baked = font->GetFontBaked(size);
        matches = std::abs(baked->GetCharAdvance('0') * size / baked->Size - charWidth) < 0.01f;
    }

    // Draws `text` from `pos`; returns its columns.
    auto draw(ImVec2 pos, ImU32 color, std::string_view text, const ImVec4& clip) const -> uint32_t {
        const char* at = text.data();
        const char* end = text.data() + text.size();
        if (matches) {
            list->AddText(font, size, pos, color, at, end, 0.0f, &clip);
            return columnsOf(text);
        }
        uint32_t column = 0;
        while (at < end) {
            unsigned int c = 0;
            at += std::max(ImTextCharFromUtf8(&c, at, end), 1);
            if (c == '\t') {
                column += IM_TABSIZE;
                continue;
            }
            float x = pos.x + (float) column * charWidth;
            if (c != ' ' && x < clip.z) {
                font->RenderChar(list, size, ImVec2(x, pos.y), color, (ImWchar) c, &clip);
            }
            column++;
        }
        return column;
    }
};

} // namespace

auto CodeTreemap::flyToRows(const TreemapLayout& layout, TreemapState& state, const TreemapRows& rows, ImVec2 size) -> void {
    const auto& tile = layout.tiles[rows.tile];
    // The rows in the first column they are in, at the code pane's text size.
    auto rect = rowRects(layout, tile, rows.firstRow, rows.lastRow).front();
    float paneHeight = size.y * tile.textScale;
    if (auto found = hunks.find(rows.tile); found != hunks.end() && rect.height > paneHeight * 0.9f) {
        for (const auto& hunk : found->second) {
            if (hunk.lastRow >= rows.firstRow && hunk.firstRow <= rows.lastRow) {
                // A few rows before the change, so it reads in its place.
                auto first = std::max(rows.firstRow, hunk.firstRow - std::min(hunk.firstRow, 6u));
                rect = rowRects(layout, tile, first, rows.lastRow).front();
                break;
            }
        }
    }
    float zoom = std::clamp(1.0f / tile.textScale, state.camera.minZoom, state.camera.maxZoom);
    float viewWidth = (size.x - aside) / zoom;
    float viewHeight = size.y / zoom;
    // A column wider than the pane starts at its left edge; rows taller than the pane at its top. The middle of the view is on the rows.
    float x = rect.width > viewWidth ? rect.x + viewWidth * 0.5f - 8.0f / zoom : rect.x + rect.width * 0.5f;
    float y = rect.height > viewHeight * 0.9f ? rect.y + viewHeight * 0.4f : rect.y + rect.height * 0.5f;
    state.camera.flyTo(x - aside * 0.5f / zoom, y, zoom);
}

auto CodeTreemap::applyRequests(const CodeModel& model, const TreemapLayout& layout, CanvasState& canvas, ImVec2 size) -> void {
    auto& state = canvas.treemap;
    auto& camera = state.camera;
    // A selection another pane or a command made is flown to, unless something else was asked for.
    if (canvas.selected != state.followed) {
        state.followed = canvas.selected;
        if (canvas.selected != rootNode && !state.showRequested) {
            state.showRequested = true;
            state.showNode = canvas.selected;
            state.showPath.clear();
        }
    }
    if (state.fitRequested) {
        state.fitRequested = false;
        camera.flyFrames = 0;
        camera.fitRect(size.x - aside, size.y, 0.0f, 0.0f, layout.worldWidth, layout.worldHeight);
        camera.centreX -= aside * 0.5f / camera.zoom;
    }
    if (state.showRequested) {
        state.showRequested = false;
        auto frame = [&](const TreemapRect& rect, float mostZoom) {
            uiwidgets::CanvasCamera end = camera;
            end.frameRect(size.x - aside, size.y, rect.x, rect.y, rect.width, rect.height, mostZoom);
            camera.flyTo(end.centreX - aside * 0.5f / end.zoom, end.centreY, end.zoom);
        };
        if (!state.showPath.empty()) {
            if (auto rows = rowOfLine(layout, state.showPath, state.showLine)) {
                flyToRows(layout, state, *rows, size);
            }
        } else if (auto group = layout.groupOf.find(state.showNode); group != layout.groupOf.end()) {
            frame(layout.groups[group->second].rect, camera.maxZoom);
        } else if (auto tile = layout.tileOf.find(state.showNode); tile != layout.tileOf.end()) {
            frame(layout.tiles[tile->second].rect, 1.0f / layout.tiles[tile->second].textScale);
        } else if (auto rows = rowsOf(model.graph, layout, state.showNode)) {
            flyToRows(layout, state, *rows, size);
        }
    }
    camera.stepFlight();
}

auto CodeTreemap::drawRows(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile, TreemapDetail detail) -> void {
    const auto& view = surface.view();
    const auto& rules = layout.rules;
    auto* list = surface.drawList();
    float scale = tile.textScale * view.zoom;
    float rowHeight = rules.lineHeight * scale;
    float charWidth = rules.charWidth * scale;
    float columnWidth = rules.columnWidth() * scale;
    float fontSize = rules.fontSize * scale;
    float rowOffset = (rowHeight - fontSize) * 0.5f;
    auto origin = view.toScreen(tile.rect.x, tile.rect.y);
    GridText grid(list, uistyle::monoFont(), fontSize, charWidth);
    float right = view.origin.x + view.size.x;
    float bottom = view.origin.y + view.size.y;
    // The bars come in over the bands as the rows grow.
    float barAlpha = std::clamp((rowHeight - 0.6f) * 0.5f, 0.05f, 0.85f);
    // Whole pixels, so no bar falls between two rows of them.
    float barHeight = std::max(1.0f, std::round(rowHeight * 0.6f));

    for (uint32_t column = 0; column < tile.columns; column++) {
        float left = origin.x + (float) column * columnWidth;
        if (left > right || left + columnWidth < view.origin.x) {
            continue;
        }
        float codeLeft = left + (float) rules.gutterChars * charWidth;
        float codeRight = codeLeft + (float) rules.codeChars * charWidth;
        uint32_t columnFirst = column * tile.rowsPerColumn;
        uint32_t columnRows = std::min(tile.rowsPerColumn, tile.rows - columnFirst);
        auto first = (uint32_t) std::max(0.0f, std::floor((view.origin.y - origin.y) / rowHeight));
        auto last = (uint32_t) std::max(0.0f, std::ceil((bottom - origin.y) / rowHeight));
        // The files of the rows: one path's text is looked up once per run of its lines.
        const TreemapPath* textPath = nullptr;
        const SourceText* source = nullptr;
        ImVec4 clip(left, view.origin.y, codeRight, bottom);
        for (uint32_t inColumn = first; inColumn < std::min(last, columnRows); inColumn++) {
            auto at = lineAt(tile, columnFirst + inColumn);
            if (at.path == nullptr) {
                continue;
            }
            float top = origin.y + (float) inColumn * rowHeight;
            if (at.line == 0) {
                list->AddRectFilled(ImVec2(left, top), ImVec2(codeRight, top + rowHeight), pathRowColor);
                if (detail == TreemapDetail::Text) {
                    grid.draw(ImVec2(left + charWidth, top + rowOffset), titleColor, at.path->path, clip);
                }
                continue;
            }
            if (at.path != textPath) {
                textPath = at.path;
                auto found = model.sources.find(at.path->path);
                source = found != model.sources.end() ? &found->second : nullptr;
            }
            if (source == nullptr) {
                continue;
            }
            auto line = source->line(at.line);
            auto start = line.find_first_not_of(" \t");
            if (detail == TreemapDetail::Lines) {
                if (start == std::string_view::npos) {
                    continue;
                }
                float barTop = std::floor(top + (rowHeight - barHeight) * 0.5f);
                if (rowHeight >= wordBarsFrom) {
                    uint32_t character = 0;
                    for (const auto& token : codeTokens(line, textColor)) {
                        if (character >= rules.codeChars) {
                            break;
                        }
                        // The words of a comment, a string or a preprocessor line are apart too.
                        size_t at0 = 0;
                        while (at0 < token.text.size()) {
                            auto wordStart = token.text.find_first_not_of(" \t", at0);
                            auto wordEnd = std::min(token.text.find_first_of(" \t", wordStart), token.text.size());
                            if (wordStart == std::string_view::npos) {
                                character += columnsOf(token.text.substr(at0));
                                break;
                            }
                            character += columnsOf(token.text.substr(at0, wordStart - at0));
                            auto next = character + columnsOf(token.text.substr(wordStart, wordEnd - wordStart));
                            if (character < rules.codeChars) {
                                list->AddRectFilled(ImVec2(codeLeft + (float) character * charWidth, barTop),
                                                    ImVec2(codeLeft + (float) std::min(next, rules.codeChars) * charWidth, barTop + barHeight),
                                                    withAlpha(token.color, barAlpha));
                            }
                            character = next;
                            at0 = wordEnd;
                        }
                    }
                    state.linesAsBars++;
                    continue;
                }
                auto indent = std::min(columnsOf(line.substr(0, start)), rules.codeChars);
                auto end = std::min(indent + columnsOf(line.substr(start)), rules.codeChars);
                ImU32 color = textColor;
                if (line.substr(start).starts_with("//")) {
                    color = codeCommentColor;
                } else if (line[start] == '#') {
                    color = codePreprocessorColor;
                }
                list->AddRectFilled(ImVec2(codeLeft + (float) indent * charWidth, barTop),
                                    ImVec2(codeLeft + (float) end * charWidth, barTop + barHeight),
                                    withAlpha(color, barAlpha));
                state.linesAsBars++;
                continue;
            }
            // Line numbers, right-aligned before the code.
            std::array<char, 16> number{};
            auto written = std::format_to_n(number.data(), number.size(), "{:>5}", at.line);
            grid.draw(ImVec2(left, top + rowOffset), lineNumberColor, std::string_view(number.data(), written.out), clip);
            uint32_t character = 0;
            for (const auto& token : codeTokens(line, textColor)) {
                if (character >= rules.codeChars) {
                    break;
                }
                character += grid.draw(ImVec2(codeLeft + (float) character * charWidth, top + rowOffset), token.color, token.text, clip);
            }
            state.linesAsText++;
        }
    }
}

auto CodeTreemap::drawTile(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile) -> void {
    const auto& view = surface.view();
    auto* list = surface.drawList();
    auto rect = toScreen(view, tile.rect);
    float rowHeight = layout.rules.lineHeight * tile.textScale * view.zoom;
    auto detail = treemapDetailFor(rowHeight);
    list->AddRectFilled(rect.Min, rect.Max, tileColor);
    state.tilesDrawn++;
    state.tilesByDetail[(size_t) detail]++;

    // The symbols, each a band over its rows. The bands keep a line between them once there is room for it.
    float fade = std::clamp((rowHeight - bandFadeFrom) / (bandFadeTo - bandFadeFrom), 0.0f, 1.0f);
    float alpha = bandStrong + (bandFaint - bandStrong) * fade;
    // A file can be changed with no line of its own changed: a method of its class did, in another file.
    auto change = marked != nullptr ? changeOf(*marked, tile.file) : Change::None;
    auto tileHunks = marked != nullptr ? hunks.find(layout.tileOf.at(tile.file)) : hunks.end();
    if (overlay != nullptr) {
        drawOverlay(model, layout, state, tile);
    }
    if (change != Change::None) {
        alpha *= bandsUnderChanges + (1.0f - bandsUnderChanges) * fade;
    }
    float columnGap = (float) layout.rules.gapChars * layout.rules.charWidth * tile.textScale * view.zoom;
    ImRect screen(view.origin, view.origin + view.size);
    for (const auto& band : tile.bands) {
        if (overlay != nullptr || !drawsBand(band) || (float) (band.lastRow - band.firstRow + 1) * rowHeight < 1.0f) {
            continue;
        }
        for (const auto& part : rowRects(layout, tile, band.firstRow, band.lastRow)) {
            auto box = toScreen(view, part);
            box.Max.x -= columnGap;
            if (box.GetHeight() > 3.0f) {
                box.Max.y -= 1.0f;
            }
            if (!box.Overlaps(screen)) {
                continue;
            }
            list->AddRectFilled(box.Min, box.Max, withAlpha(kindColor(band.kind), alpha));
            state.bandsDrawn++;
        }
    }
    if (tileHunks != hunks.end()) {
        drawHunks(layout, state, tile, tileHunks->second);
    }
    if (detail != TreemapDetail::Tiles) {
        drawRows(model, layout, state, tile, detail);
    }
    if (marked != nullptr && change == Change::None) {
        list->AddRectFilled(rect.Min, rect.Max, unchangedVeil);
    }
    if (rect.GetWidth() > 6.0f && rect.GetHeight() > 6.0f) {
        list->AddRect(rect.Min, rect.Max, change != Change::None ? changeColor(change, 0.8f) : tileBorderColor);
    }
}

auto CodeTreemap::drawOverlay(const CodeModel& model, const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile) -> void {
    const auto& view = surface.view();
    auto* list = surface.drawList();
    float scale = tile.textScale * view.zoom;
    float rowHeight = layout.rules.lineHeight * scale;
    float charWidth = layout.rules.charWidth * scale;
    float columnGap = (float) layout.rules.gapChars * charWidth;
    float fade = std::clamp((rowHeight - bandFadeFrom) / (bandFadeTo - bandFadeFrom), 0.0f, 1.0f);
    ImRect screen(view.origin, view.origin + view.size);
    auto colorOf = [&](const OverlayItem& item, NodeKind kind, float strength) {
        auto color = overlayColor(overlay->overlay, kind, item);
        color.w *= strength;
        return ImGui::ColorConvertFloat4ToU32(color);
    };
    auto itemOf = [&](NodeId id) -> const OverlayItem* {
        auto found = overlay->items.find(id);
        return found != overlay->items.end() && overlayShows(state, found->second.value) ? &found->second : nullptr;
    };
    float strength = overlayStrong + (overlayFaint - overlayStrong) * fade;
    if (const auto* file = itemOf(tile.file)) {
        auto rect = toScreen(view, tile.rect);
        list->AddRectFilled(rect.Min, rect.Max, colorOf(*file, NodeKind::File, strength));
        state.overlayDrawn++;
        return;
    }
    // The last row of the outermost coloured band: a band in it without a colour of its own is part of it.
    uint32_t coloredTo = 0;
    bool colored = false;
    for (const auto& band : tile.bands) {
        const auto* item = band.declaration ? nullptr : itemOf(band.symbol);
        bool inColored = colored && band.firstRow <= coloredTo;
        if (item == nullptr && (inColored || !drawsBand(band))) {
            continue;
        }
        float height = (float) (band.lastRow - band.firstRow + 1) * rowHeight;
        if (height < (item == nullptr ? 1.0f : 0.5f) && !(item != nullptr && sparse)) {
            continue;
        }
        if (item != nullptr) {
            coloredTo = inColored ? std::max(coloredTo, band.lastRow) : band.lastRow;
            colored = true;
        }
        bool drawn = false;
        for (const auto& part : rowRects(layout, tile, band.firstRow, band.lastRow)) {
            auto box = toScreen(view, part);
            box.Max.x -= columnGap;
            if (box.GetHeight() > 3.0f) {
                box.Max.y -= 1.0f;
            } else if (item != nullptr && sparse) {
                box.Max.y = std::max(box.Max.y, box.Min.y + 2.0f);
            }
            if (!box.Overlaps(screen)) {
                continue;
            }
            if (item == nullptr) {
                list->AddRectFilled(box.Min, box.Max, withAlpha(overlayRestColor, overlayRestStrong + (overlayRestFaint - overlayRestStrong) * fade));
                continue;
            }
            drawn = true;
            list->AddRectFilled(box.Min, box.Max, colorOf(*item, band.kind, strength));
            if (fade > 0.0f) {
                float left = box.Min.x + ((float) layout.rules.gutterChars - 0.75f) * charWidth;
                list->AddRectFilled(ImVec2(left, box.Min.y), ImVec2(left + std::max(1.0f, charWidth * 0.5f), box.Max.y), colorOf(*item, band.kind, fade));
            }
        }
        state.overlayDrawn += drawn ? 1 : 0;
    }
}

auto CodeTreemap::updateHunks(const TreemapLayout& layout, const std::shared_ptr<const ChangeSet>& changes) -> void {
    if (marked == changes && hunksLayout == &layout) {
        return;
    }
    marked = changes;
    hunksLayout = &layout;
    hunks.clear();
    if (marked != nullptr) {
        hunks = treemapHunks(layout, *marked);
    }
}

auto CodeTreemap::drawHunks(const TreemapLayout& layout, TreemapState& state, const TreemapTile& tile, const std::vector<TreemapHunk>& tileHunks) -> void {
    const auto& view = surface.view();
    auto* list = surface.drawList();
    float scale = tile.textScale * view.zoom;
    float rowHeight = layout.rules.lineHeight * scale;
    float columnGap = (float) layout.rules.gapChars * layout.rules.charWidth * scale;
    bool text = treemapDetailFor(rowHeight) == TreemapDetail::Text;
    // Solid in the overview, where a change is a pixel or two; a tint once the text is read over it.
    float fade = std::clamp((rowHeight - bandFadeFrom) / (bandFadeTo - bandFadeFrom), 0.0f, 1.0f);
    float alpha = 0.95f + (0.2f - 0.95f) * fade;
    ImRect screen(view.origin, view.origin + view.size);
    for (const auto& hunk : tileHunks) {
        bool drawn = false;
        for (const auto& part : rowRects(layout, tile, hunk.firstRow, hunk.lastRow)) {
            auto box = toScreen(view, part);
            box.Max.x -= columnGap;
            if (hunk.change == Change::Removed) {
                // Between two rows: where the lines were, and how many once there is room to say it.
                box.Min.y = box.Max.y - 1.0f;
                box.Max.y += 1.0f;
            } else if (box.GetHeight() < 2.0f) {
                box.Max.y = box.Min.y + 2.0f;
            }
            if (!box.Overlaps(screen)) {
                continue;
            }
            drawn = true;
            if (hunk.change == Change::Removed) {
                list->AddRectFilled(box.Min, box.Max, changeColor(Change::Removed, 0.95f));
                if (text) {
                    auto count = std::format("−{}", hunk.removed);
                    float size = std::min(layout.rules.fontSize * scale, 14.0f);
                    float width = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, count.c_str()).x;
                    ImVec2 at(box.Max.x - width - 6.0f, box.Min.y - size - 1.0f);
                    list->AddRectFilled(at - ImVec2(3.0f, 0.0f), at + ImVec2(width + 3.0f, size + 1.0f), labelColor, 2.0f);
                    list->AddText(ImGui::GetFont(), size, at, changeColor(Change::Removed), count.c_str());
                }
                continue;
            }
            // Under an overlay the colour is the overlay's: the change keeps its bar at the edge.
            float bar = std::clamp(rowHeight * 0.3f, overlay != nullptr ? 2.0f : 1.0f, 4.0f);
            if (overlay == nullptr) {
                list->AddRectFilled(box.Min, box.Max, changeColor(hunk.change, alpha));
            }
            list->AddRectFilled(box.Min, ImVec2(box.Min.x + bar, box.Max.y), changeColor(hunk.change));
        }
        state.hunksDrawn += drawn ? 1 : 0;
    }
}

auto CodeTreemap::drawSelection(const CodeModel& model, const TreemapLayout& layout, NodeId selected) -> void {
    if (selected == rootNode) {
        return;
    }
    const auto& view = surface.view();
    auto* list = surface.drawList();
    auto outline = [&](const TreemapRect& world, bool filled) {
        auto rect = toScreen(view, world);
        // A few lines in the overview are less than a pixel: the outline still shows where they are.
        ImVec2 grow(std::max(0.0f, 6.0f - rect.GetWidth()) * 0.5f, std::max(0.0f, 6.0f - rect.GetHeight()) * 0.5f);
        rect.Expand(grow);
        if (filled) {
            list->AddRectFilled(rect.Min, rect.Max, withAlpha(accentColor, 0.12f));
        }
        list->AddRect(rect.Min, rect.Max, accentColor, 0.0f, 0, 2.0f);
    };
    if (auto group = layout.groupOf.find(selected); group != layout.groupOf.end()) {
        outline(layout.groups[group->second].rect, false);
        return;
    }
    if (auto tile = layout.tileOf.find(selected); tile != layout.tileOf.end()) {
        outline(layout.tiles[tile->second].rect, false);
        return;
    }
    // The definition, and the declaration when it is elsewhere.
    const auto& node = model.graph.node(selected);
    for (const auto* range : {&node.definition, &node.declaration}) {
        auto found = layout.tileOf.find(range->file);
        if (found == layout.tileOf.end()) {
            continue;
        }
        const auto& tile = layout.tiles[found->second];
        for (const auto& band : tile.bands) {
            if (band.symbol != selected || band.declaration != (range == &node.declaration)) {
                continue;
            }
            for (const auto& part : rowRects(layout, tile, band.firstRow, band.lastRow)) {
                outline(part, true);
            }
        }
    }
}

auto CodeTreemap::drawLabels(const CodeModel& model, const TreemapLayout& layout, const CanvasState& canvas) -> void {
    const auto& view = surface.view();
    const auto& graph = model.graph;
    auto* list = surface.drawList();
    auto* font = ImGui::GetFont();
    auto origin = view.origin;
    auto size = view.size;
    uiwidgets::LabelPlacer placer;

    // Top left, what is at the middle of the view; top right, the detail.
    auto panel = [&](ImVec2 at, const std::string& text) {
        auto extent = ImGui::CalcTextSize(text.c_str());
        list->AddRectFilled(at, at + extent + ImVec2(16.0f, 8.0f), panelColor, 4.0f);
        list->AddText(at + ImVec2(8.0f, 4.0f), textColor, text.c_str());
        placer.cover(ImVec4(at.x, at.y, at.x + extent.x + 16.0f, at.y + extent.y + 8.0f));
    };
    std::string crumbs = "ngen";
    auto middle = pointAt(layout, view.centreX, view.centreY);
    std::vector<NodeId> trail;
    for (auto id = middle.node; id != rootNode; id = graph.node(id).parent) {
        // A method defined in a .cpp is in its class, whose file is the header's; the tile's file is the same stem or another.
        if (!isSymbol(graph.node(id).kind)) {
            break;
        }
        trail.push_back(id);
    }
    if (middle.tile != nullptr) {
        crumbs += "  ›  " + graph.node(middle.tile->owner).name;
        auto line = middle.row ? lineAt(*middle.tile, *middle.row) : TreemapLine{};
        crumbs += "  ›  ";
        crumbs += line.path != nullptr ? std::format("{}:{}", line.path->path, std::max(line.line, 1u)) : graph.node(middle.tile->file).fullName;
    } else if (middle.node != rootNode) {
        crumbs += "  ›  " + graph.node(middle.node).name;
    }
    for (auto it = trail.rbegin(); it != trail.rend(); ++it) {
        crumbs += "  ›  " + graph.node(*it).name;
    }
    auto detail = treemapDetailFor(layout.rules.lineHeight * layout.medianTextScale * view.zoom);
    // The zoom as the text's size against the code pane's.
    auto detailText = std::format("{} · {:.0f} %", treemapDetailName(detail), layout.medianTextScale * view.zoom * 100.0f);
    if (detail != TreemapDetail::Tiles) {
        panel(origin + ImVec2(8.0f, 8.0f), crumbs);
    }
    panel(ImVec2(origin.x + size.x - ImGui::CalcTextSize(detailText.c_str()).x - 28.0f, origin.y + 8.0f), detailText);
    // The overlay's picker and legend are drawn over the map, and their corner has no names.
    placer.cover(legend.place(overlay, origin, size));

    // A name's change: its glyph and counts, in the change's colour.
    auto countsOf = [&](NodeId node) -> std::string {
        const auto* change = marked != nullptr ? nodeChangeOf(*marked, node) : nullptr;
        return change != nullptr ? std::format("  {} +{} −{}", changeGlyph(change->change), change->linesAdded, change->linesRemoved) : std::string();
    };
    auto nameColor = [&](NodeId node) -> ImU32 {
        if (node == canvas.selected) {
            return accentColor;
        }
        if (marked == nullptr) {
            return titleColor;
        }
        auto change = changeOf(*marked, node);
        return change != Change::None ? changeColor(change) : dimTextColor;
    };

    // The groups' names: in the heading strip once it is tall enough, else over the tiles' top left corner. The larger groups first.
    ImRect screen(origin, origin + size);
    std::vector<uint32_t> groupOrder;
    for (uint32_t i = 0; i < layout.groups.size(); i++) {
        if (toScreen(view, layout.groups[i].rect).Overlaps(screen)) {
            groupOrder.push_back(i);
        }
    }
    std::ranges::stable_sort(groupOrder, [&](uint32_t a, uint32_t b) {
        return layout.groups[a].lines > layout.groups[b].lines;
    });
    for (auto index : groupOrder) {
        const auto& group = layout.groups[index];
        auto rect = toScreen(view, group.rect);
        float strip = group.heading * view.zoom;
        const auto& name = graph.node(group.node).name;
        auto counts = countsOf(group.node);
        bool inStrip = strip >= groupLabelSize + 2.0f;
        float fontSize = inStrip ? std::clamp(strip * 0.7f, groupLabelSize, 22.0f) : groupLabelSize;
        auto extent = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, (name + counts).c_str());
        if (rect.GetWidth() < extent.x + 10.0f && !counts.empty()) {
            counts.clear();
            extent = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, name.c_str());
        }
        // A group too small for its name goes without: its files' names and the hover tell it.
        if (rect.GetWidth() < extent.x + 10.0f || rect.GetHeight() < extent.y * 2.0f) {
            continue;
        }
        float left = std::clamp(origin.x + 2.0f, rect.Min.x, rect.Max.x - extent.x - 10.0f);
        ImVec4 box(left, rect.Min.y, left + extent.x + 10.0f, rect.Min.y + (inStrip ? strip : extent.y + 2.0f));
        if (!inStrip) {
            // In sight while the group is.
            float top = std::clamp(origin.y, rect.Min.y, rect.Max.y - extent.y - 2.0f);
            box = ImVec4(left, top, left + extent.x + 10.0f, top + extent.y + 2.0f);
        }
        if (!placer.place(box)) {
            continue;
        }
        if (!inStrip) {
            list->AddRectFilled(ImVec2(box.x, box.y), ImVec2(box.z, box.w), groupLabelColor, 2.0f);
        }
        ImVec2 at(box.x + 5.0f, box.y + (box.w - box.y - extent.y) * 0.5f);
        list->AddText(font, fontSize, at, nameColor(group.node), (name + counts).c_str());
    }

    // The files' names, the larger tiles first, until their text is read: the path rows and the breadcrumb name them then.
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < layout.tiles.size(); i++) {
        const auto& tile = layout.tiles[i];
        bool text = treemapDetailFor(layout.rules.lineHeight * tile.textScale * view.zoom) == TreemapDetail::Text;
        if (!text && toScreen(view, tile.rect).Overlaps(screen)) {
            order.push_back(i);
        }
    }
    std::ranges::stable_sort(order, [&](uint32_t a, uint32_t b) {
        return layout.tiles[a].rows > layout.tiles[b].rows;
    });
    for (auto index : order) {
        const auto& tile = layout.tiles[index];
        auto rect = toScreen(view, tile.rect);
        auto label = graph.node(tile.file).name;
        auto counts = countsOf(tile.file);
        auto extent = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, (label + counts).c_str());
        if (rect.GetWidth() < extent.x + 10.0f) {
            extent = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label.c_str());
        } else {
            label += counts;
        }
        if (rect.GetWidth() < extent.x + 10.0f || rect.GetHeight() < extent.y + 6.0f) {
            continue;
        }
        float left = std::clamp(origin.x + 4.0f, rect.Min.x + 2.0f, rect.Max.x - extent.x - 8.0f);
        float top = std::clamp(origin.y + 4.0f, rect.Min.y + 2.0f, rect.Max.y - extent.y - 4.0f);
        ImVec4 box(left, top, left + extent.x + 6.0f, top + extent.y + 2.0f);
        if (!placer.place(box)) {
            // Under the group's name, which has the corner of its first file.
            float shift = groupLabelSize + 4.0f;
            box.y += shift;
            box.w += shift;
            if (box.w > rect.Max.y - 2.0f || !placer.place(box)) {
                continue;
            }
        }
        list->AddRectFilled(ImVec2(box.x, box.y), ImVec2(box.z, box.w), labelColor, 3.0f);
        list->AddText(font, labelSize, ImVec2(box.x + 3.0f, box.y + 1.0f), nameColor(tile.file), label.c_str());
    }
}

auto CodeTreemap::draw(const CodeModel* model, CanvasState& canvas, ImVec2 size, const std::shared_ptr<const ChangeSet>& changes) -> void {
    auto start = std::chrono::steady_clock::now();
    auto& state = canvas.treemap;
    size.x = std::max(size.x, 64.0f);
    size.y = std::max(size.y, 64.0f);
    surface.begin("##treemap", size, backgroundColor);
    auto* list = surface.drawList();
    state.viewportWidth = size.x;
    state.viewportHeight = size.y;
    state.frame++;
    state.tilesDrawn = 0;
    std::ranges::fill(state.tilesByDetail, 0u);
    state.bandsDrawn = 0;
    state.linesAsBars = 0;
    state.linesAsText = 0;
    state.hunksDrawn = 0;
    state.overlayDrawn = 0;
    if (model == nullptr) {
        const char* text = "Indexing the code...";
        list->AddText(surface.origin() + (size - ImGui::CalcTextSize(text)) * 0.5f, dimTextColor, text);
        surface.end();
        return;
    }
    const auto& layout = treemapOf(*model, state.vendored);
    const auto& graph = model->graph;
    updateHunks(layout, changes);
    overlay = overlayOf(*model, state, canvas.selected);
    sparse = state.overlay == TreemapOverlay::Relations || state.overlayFrom || state.overlayTo;
    state.marked = marked != nullptr;
    state.tilesChanged = 0;
    state.hunks = 0;
    if (marked != nullptr) {
        for (const auto& tile : layout.tiles) {
            state.tilesChanged += changeOf(*marked, tile.file) != Change::None ? 1 : 0;
        }
        for (const auto& [tile, each] : hunks) {
            state.hunks += (uint32_t) each.size();
        }
    }
    // The legend coming or going moves a view of the whole map, so none of it is under the legend.
    float beside = overlay != nullptr && size.x >= widthBesideLegend ? OverlayLegend::extent : 0.0f;
    if (beside != aside) {
        aside = beside;
        bool whole = size.x >= layout.worldWidth * state.camera.zoom && size.y >= layout.worldHeight * state.camera.zoom;
        state.fitRequested = state.fitRequested || (whole && !state.showRequested && state.camera.flyFrames == 0);
    }
    applyRequests(*model, layout, canvas, size);
    // The whole map in view needs no minimap.
    bool minimap = size.x < layout.worldWidth * state.camera.zoom || size.y < layout.worldHeight * state.camera.zoom;
    auto input = surface.input(state.camera, uiwidgets::MinimapDesc{.worldWidth = layout.worldWidth, .worldHeight = layout.worldHeight, .shown = minimap});
    const auto& view = surface.view();
    surface.clearLines();

    // A click selects, and the map stays where it is; a double click shows what it is on.
    if (input.clicked || input.doubleClicked) {
        canvas.selected = pointAt(layout, input.mouseWorld.x, input.mouseWorld.y).node;
        state.followed = canvas.selected;
        if (input.doubleClicked && canvas.selected != rootNode) {
            state.showRequested = true;
            state.showNode = canvas.selected;
            state.showPath.clear();
        }
    }
    if (input.keys) {
        if (ImGui::IsKeyPressed(ImGuiKey_F)) {
            state.fitRequested = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_C) && canvas.selected != rootNode && isSymbol(graph.node(canvas.selected).kind)) {
            canvas.showCode(canvas.selected);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            canvas.selected = rootNode;
        }
    }

    for (const auto& group : layout.groups) {
        if (!view.visible(group.rect.x, group.rect.y, group.rect.width, group.rect.height)) {
            continue;
        }
        auto rect = toScreen(view, group.rect);
        list->AddRectFilled(rect.Min, rect.Max, groupColor);
        list->AddRectFilled(rect.Min, ImVec2(rect.Max.x, rect.Min.y + group.heading * view.zoom), headingColor);
        for (auto index : group.tiles) {
            const auto& tile = layout.tiles[index];
            if (view.visible(tile.rect.x, tile.rect.y, tile.rect.width, tile.rect.height)) {
                drawTile(*model, layout, state, tile);
            }
        }
        // The group's outline, over the thin gaps between its files.
        list->AddRect(rect.Min, rect.Max, groupBorderColor);
    }
    drawSelection(*model, layout, canvas.selected);
    drawLabels(*model, layout, canvas);

    // What is under the mouse, at every zoom: where the text is read, the line that names a long function is often off the screen.
    if (input.hovered && !surface.inMinimap(ImGui::GetIO().MousePos) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        auto point = pointAt(layout, input.mouseWorld.x, input.mouseWorld.y);
        if (point.node != rootNode) {
            const auto& node = graph.node(point.node);
            auto text = std::format("{}\n{}, {} lines", node.fullName, nodeKindName(node.kind), node.lines);
            if (isSymbol(node.kind) && point.tile != nullptr) {
                text += "\nin " + graph.node(point.tile->file).fullName;
            }
            if (const auto* change = marked != nullptr ? nodeChangeOf(*marked, point.node) : nullptr) {
                text += std::format("\n{} against {}: +{} −{}", changeName(change->change), marked->tree.label, change->linesAdded, change->linesRemoved);
            }
            if (overlay != nullptr) {
                // A symbol's own measure, else its file's.
                auto measure = overlayText(*model, *overlay, point.node);
                if (measure.empty() && point.tile != nullptr) {
                    measure = overlayText(*model, *overlay, point.tile->file);
                }
                text += measure.empty() ? "" : "\n" + measure;
            }
            ImGui::SetTooltip("%s", text.c_str());
        }
    }

    std::vector<uiwidgets::MinimapItem> items;
    items.reserve(layout.groups.size());
    // The groups touch at the minimap's scale: a little of each side is left out to tell them apart.
    float inset = layout.worldWidth * 0.0025f;
    auto selectedOwner = canvas.selected != rootNode ? graph.ownerOf(canvas.selected) : rootNode;
    for (const auto& group : layout.groups) {
        auto color = group.node == selectedOwner ? withAlpha(accentColor, 0.6f) : IM_COL32(0x46, 0x4e, 0x5f, 0xff);
        if (group.node != selectedOwner && marked != nullptr && changeOf(*marked, group.node) != Change::None) {
            color = changeColor(changeOf(*marked, group.node));
        }
        items.push_back(uiwidgets::MinimapItem{.x = group.rect.x + inset, .y = group.rect.y + inset, .width = group.rect.width - 2.0f * inset, .height = group.rect.height - 2.0f * inset, .color = color});
    }
    surface.drawMinimap(items, accentColor);
    surface.end();
    legend.draw(*model, canvas, overlay);
    state.drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
