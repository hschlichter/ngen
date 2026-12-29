#include "treemaplayout.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace {

struct Weighted {
    uint32_t index = 0;
    // World area it needs, its borders included.
    float area = 0.0f;
    const std::string* name = nullptr;
};

// Squarified: rows of rectangles along the shorter side, each row taking the next largest as long as that brings its rectangles nearer to
// squares. Fills `rect`; the areas are scaled to it.
auto squarify(std::vector<Weighted> items, TreemapRect rect, const std::function<void(uint32_t, const TreemapRect&)>& place) -> void {
    std::ranges::sort(items, [](const Weighted& a, const Weighted& b) {
        if (a.area != b.area) {
            return a.area > b.area;
        }
        return *a.name < *b.name;
    });
    double total = 0.0;
    for (const auto& item : items) {
        total += item.area;
    }
    if (total <= 0.0) {
        return;
    }
    double scale = (double) rect.width * (double) rect.height / total;
    double x = rect.x;
    double y = rect.y;
    double width = rect.width;
    double height = rect.height;
    size_t next = 0;
    while (next < items.size()) {
        double side = std::max(std::min(width, height), 1e-6);
        double sum = 0.0;
        double worst = 0.0;
        size_t end = next;
        while (end < items.size()) {
            double largest = items[next].area * scale;
            double smallest = items[end].area * scale;
            double grown = sum + smallest;
            double ratio = std::max(side * side * largest / (grown * grown), grown * grown / (side * side * smallest));
            if (end > next && ratio > worst) {
                break;
            }
            worst = ratio;
            sum = grown;
            end++;
        }
        bool across = width >= height;
        // The last row takes what is left, so rounding leaves no sliver.
        double thickness = end == items.size() ? (across ? width : height) : sum / side;
        double at = 0.0;
        for (size_t i = next; i < end; i++) {
            double length = items[i].area * scale / sum * side;
            TreemapRect out;
            if (across) {
                out = TreemapRect{(float) x, (float) (y + at), (float) thickness, (float) length};
            } else {
                out = TreemapRect{(float) (x + at), (float) y, (float) length, (float) thickness};
            }
            place(items[i].index, out);
            at += length;
        }
        if (across) {
            x += thickness;
            width -= thickness;
        } else {
            y += thickness;
            height -= thickness;
        }
        next = end;
    }
}

// `size` of border along a side, less when the side is small.
auto border(float side, float size, float smallShare) -> float {
    return std::min(size, side * smallShare);
}

// The text at the largest scale at which every row fits: more columns make the text narrower, fewer make it shorter.
auto fitText(TreemapTile& tile, const TreemapRules& rules) -> void {
    uint32_t rows = std::max(tile.rows, 1u);
    float best = 0.0f;
    for (uint32_t columns = 1; columns <= rows; columns++) {
        uint32_t perColumn = (rows + columns - 1) / columns;
        float byWidth = tile.rect.width / ((float) columns * rules.columnWidth());
        float byHeight = tile.rect.height / ((float) perColumn * rules.lineHeight);
        float scale = std::min(byWidth, byHeight);
        if (scale > best) {
            best = scale;
            tile.columns = columns;
            tile.rowsPerColumn = perColumn;
        }
        // From here on more columns only make the text narrower.
        if (byWidth <= byHeight) {
            break;
        }
    }
    tile.textScale = best;
    // Columns are filled to the tile's bottom before the next one starts.
    auto fits = (uint32_t) std::floor(tile.rect.height / (best * rules.lineHeight) + 1e-3f);
    tile.rowsPerColumn = std::max(tile.rowsPerColumn, fits);
    tile.columns = (rows + tile.rowsPerColumn - 1) / tile.rowsPerColumn;
}

auto rowsOfRange(const TreemapTile& tile, const SourceRange& range) -> std::optional<std::pair<uint32_t, uint32_t>> {
    for (const auto& path : tile.paths) {
        if (path.path != range.path || range.beginLine == 0 || range.beginLine > path.lines) {
            continue;
        }
        auto last = std::clamp(range.endLine, range.beginLine, path.lines);
        return std::pair{path.firstRow + range.beginLine, path.firstRow + last};
    }
    return std::nullopt;
}

} // namespace

auto layoutTreemap(const CodeGraph& graph, const SourceTexts& sources, const TreemapRules& rules) -> TreemapLayout {
    TreemapLayout layout;
    layout.rules = rules;

    // The groups and tiles, and the area each needs: a tile's from its rows, a group's from its tiles.
    std::vector<Weighted> groupItems;
    std::vector<std::vector<Weighted>> tileItems;
    double worldArea = 0.0;
    for (auto owner : graph.children(rootNode)) {
        const auto& ownerNode = graph.node(owner);
        if (ownerNode.vendored && !rules.vendored) {
            continue;
        }
        TreemapGroup group;
        group.node = owner;
        std::vector<Weighted> items;
        double inner = 0.0;
        for (auto file : graph.children(owner)) {
            const auto& fileNode = graph.node(file);
            if (fileNode.kind != NodeKind::File) {
                continue;
            }
            // A target can compile a third party's file (uistyle, Dear ImGui's FreeType loader).
            if (fileNode.fullName.starts_with("external/") && !rules.vendored) {
                continue;
            }
            TreemapTile tile;
            tile.file = file;
            tile.owner = owner;
            for (const auto& path : fileNode.paths) {
                auto source = sources.find(path);
                if (source == sources.end() || source->second.lineCount() == 0) {
                    continue;
                }
                tile.paths.push_back(TreemapPath{.path = path, .firstRow = tile.rows, .lines = source->second.lineCount()});
                tile.rows += 1 + source->second.lineCount();
                group.lines += source->second.lineCount();
            }
            if (tile.paths.empty()) {
                continue;
            }
            float text = (float) tile.rows * rules.columnWidth() * rules.lineHeight / rules.fill;
            float side = std::sqrt(text) + 2.0f * rules.gap;
            auto index = (uint32_t) layout.tiles.size();
            items.push_back(Weighted{.index = index, .area = side * side, .name = &fileNode.fullName});
            inner += side * side;
            layout.rows += tile.rows;
            group.tiles.push_back(index);
            layout.tileOf[file] = index;
            layout.tiles.push_back(std::move(tile));
        }
        if (items.empty()) {
            continue;
        }
        // A square with its heading strip and the area of its tiles under it: s * (s - heading) = inner, or the smaller strip of a small one.
        double side = std::sqrt(inner / (1.0 - rules.smallShare));
        if (side * rules.smallShare > rules.heading) {
            side = (rules.heading + std::sqrt((double) rules.heading * rules.heading + 4.0 * inner)) * 0.5;
        }
        side += 2.0 * rules.gap;
        auto index = (uint32_t) layout.groups.size();
        groupItems.push_back(Weighted{.index = index, .area = (float) (side * side), .name = &ownerNode.fullName});
        worldArea += side * side;
        layout.groupOf[owner] = index;
        layout.groups.push_back(std::move(group));
        tileItems.push_back(std::move(items));
    }
    if (layout.groups.empty()) {
        return layout;
    }

    layout.worldHeight = (float) std::sqrt(worldArea / rules.aspect);
    layout.worldWidth = layout.worldHeight * rules.aspect;
    squarify(groupItems, TreemapRect{0.0f, 0.0f, layout.worldWidth, layout.worldHeight}, [&](uint32_t index, const TreemapRect& cell) {
        auto& group = layout.groups[index];
        float margin = border(std::min(cell.width, cell.height), rules.gap, rules.smallShare * 0.25f);
        group.rect = TreemapRect{cell.x + margin, cell.y + margin, cell.width - 2.0f * margin, cell.height - 2.0f * margin};
        group.heading = border(group.rect.height, rules.heading, rules.smallShare);
        TreemapRect inside{group.rect.x, group.rect.y + group.heading, group.rect.width, group.rect.height - group.heading};
        squarify(tileItems[index], inside, [&](uint32_t tileIndex, const TreemapRect& tileCell) {
            auto& tile = layout.tiles[tileIndex];
            float gap = border(std::min(tileCell.width, tileCell.height), rules.gap, rules.smallShare * 0.25f);
            tile.rect = TreemapRect{tileCell.x + gap, tileCell.y + gap, tileCell.width - 2.0f * gap, tileCell.height - 2.0f * gap};
            fitText(tile, rules);
        });
    });

    // The symbols' bands. By path and not by parent: a method defined in a .cpp is a child of its class, whose own lines are in the header.
    for (const auto& node : graph.allNodes()) {
        if (!isSymbol(node.kind)) {
            continue;
        }
        auto add = [&](const SourceRange& range, bool declaration) {
            auto found = layout.tileOf.find(range.file);
            if (found == layout.tileOf.end()) {
                return;
            }
            auto& tile = layout.tiles[found->second];
            if (auto rows = rowsOfRange(tile, range)) {
                tile.bands.push_back(TreemapBand{.symbol = node.id, .kind = node.kind, .firstRow = rows->first, .lastRow = rows->second, .declaration = declaration});
            }
        };
        add(node.definition, false);
        if (node.declaration.path != node.definition.path || node.declaration.beginLine != node.definition.beginLine) {
            add(node.declaration, true);
        }
    }
    std::vector<std::pair<float, uint32_t>> scales;
    for (auto& tile : layout.tiles) {
        std::ranges::sort(tile.bands, [](const TreemapBand& a, const TreemapBand& b) {
            if (a.firstRow != b.firstRow) {
                return a.firstRow < b.firstRow;
            }
            if (a.lastRow != b.lastRow) {
                return a.lastRow > b.lastRow;
            }
            return a.symbol < b.symbol;
        });
        layout.bands += (uint32_t) tile.bands.size();
        scales.emplace_back(tile.textScale, tile.rows);
    }
    std::ranges::sort(scales, std::greater{});
    uint64_t seen = 0;
    for (const auto& [scale, rows] : scales) {
        seen += rows;
        if (seen * 2 >= layout.rows) {
            layout.medianTextScale = scale;
            break;
        }
    }
    return layout;
}

auto lineAt(const TreemapTile& tile, uint32_t row) -> TreemapLine {
    for (const auto& path : tile.paths) {
        if (row >= path.firstRow && row <= path.firstRow + path.lines) {
            return TreemapLine{.path = &path, .line = row - path.firstRow};
        }
    }
    return {};
}

auto pointAt(const TreemapLayout& layout, float x, float y) -> TreemapPoint {
    TreemapPoint out;
    for (const auto& group : layout.groups) {
        if (!group.rect.contains(x, y)) {
            continue;
        }
        out.node = group.node;
        for (auto index : group.tiles) {
            const auto& tile = layout.tiles[index];
            if (!tile.rect.contains(x, y)) {
                continue;
            }
            out.node = tile.file;
            out.tile = &tile;
            auto column = (uint32_t) ((x - tile.rect.x) / (layout.rules.columnWidth() * tile.textScale));
            auto inColumn = (uint32_t) ((y - tile.rect.y) / (layout.rules.lineHeight * tile.textScale));
            uint32_t row = column * tile.rowsPerColumn + inColumn;
            if (inColumn >= tile.rowsPerColumn || row >= tile.rows) {
                return out;
            }
            out.row = row;
            // Outer bands come before those inside them, so the last that has the row is the innermost.
            for (const auto& band : tile.bands) {
                if (band.firstRow > row) {
                    break;
                }
                if (band.lastRow >= row) {
                    out.node = band.symbol;
                }
            }
            return out;
        }
        return out;
    }
    return out;
}

auto rowsOf(const CodeGraph& graph, const TreemapLayout& layout, NodeId symbol) -> std::optional<TreemapRows> {
    const auto& node = graph.node(symbol);
    if (!isSymbol(node.kind)) {
        return std::nullopt;
    }
    for (const auto* range : {&node.definition, &node.declaration}) {
        auto found = layout.tileOf.find(range->file);
        if (found == layout.tileOf.end()) {
            continue;
        }
        if (auto rows = rowsOfRange(layout.tiles[found->second], *range)) {
            return TreemapRows{.tile = found->second, .firstRow = rows->first, .lastRow = rows->second};
        }
    }
    return std::nullopt;
}

auto rowOfLine(const TreemapLayout& layout, const std::string& path, uint32_t line) -> std::optional<TreemapRows> {
    for (uint32_t i = 0; i < layout.tiles.size(); i++) {
        for (const auto& each : layout.tiles[i].paths) {
            if (each.path == path && line <= each.lines) {
                return TreemapRows{.tile = i, .firstRow = each.firstRow + line, .lastRow = each.firstRow + line};
            }
        }
    }
    return std::nullopt;
}

auto rowRects(const TreemapLayout& layout, const TreemapTile& tile, uint32_t firstRow, uint32_t lastRow) -> std::vector<TreemapRect> {
    std::vector<TreemapRect> out;
    float columnWidth = layout.rules.columnWidth() * tile.textScale;
    float rowHeight = layout.rules.lineHeight * tile.textScale;
    for (uint32_t column = firstRow / tile.rowsPerColumn; column <= lastRow / tile.rowsPerColumn; column++) {
        uint32_t columnFirst = column * tile.rowsPerColumn;
        uint32_t first = std::max(firstRow, columnFirst) - columnFirst;
        uint32_t last = std::min(lastRow, columnFirst + tile.rowsPerColumn - 1) - columnFirst;
        out.push_back(TreemapRect{
            tile.rect.x + (float) column * columnWidth,
            tile.rect.y + (float) first * rowHeight,
            columnWidth,
            (float) (last - first + 1) * rowHeight,
        });
    }
    return out;
}
