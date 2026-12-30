#pragma once

#include "codegraph.h"
#include "sourcetext.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// The code as a treemap: a rectangle per target and header group, a tile per file in it, and the file's source in the tile. A tile's area
// follows its lines, so the text comes out nearly the same size in every tile, and the whole map reads at one zoom. Deterministic (ties
// broken by name) and without ImGui. The rules are in src/code/README.md, "The treemap".

struct TreemapRules {
    // The world's shape. Its size follows from the lines, so that text is about fontSize world units tall in every tile.
    float aspect = 4.0f / 3.0f;
    // A text column: the line numbers, the code, and the space before the next column, in characters. A longer line is clipped.
    uint32_t gutterChars = 6;
    uint32_t codeChars = 120;
    uint32_t gapChars = 2;
    // The monospace font's metrics at fontSize, as the pane draws it: this library has no font.
    float fontSize = 15.0f;
    float charWidth = 8.0f;
    float lineHeight = 18.0f;
    // Around a tile, and around a group. Smaller where the rectangle is small (smallShare of its shorter side).
    float gap = 12.0f;
    float groupGap = 24.0f;
    // A group's heading strip: room for its name where the text is read. Zoomed out, the pane draws the name over the tiles.
    float heading = 54.0f;
    float smallShare = 0.03f;
    // The share of a tile its text is expected to fill, for the size of the world.
    float fill = 0.82f;
    // Vendored targets too, and files under external/ that another target compiles.
    bool vendored = false;

    auto columnChars() const -> uint32_t {
        return gutterChars + codeChars + gapChars;
    }
    auto columnWidth() const -> float {
        return (float) columnChars() * charWidth;
    }
};

struct TreemapRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;

    auto contains(float px, float py) const -> bool {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
};

// One of a file's paths in its tile: a heading row with the path, then its lines (line n is row firstRow + n).
struct TreemapPath {
    std::string path;
    uint32_t firstRow = 0;
    uint32_t lines = 0;
};

// A symbol's rows in a tile, both ends included.
struct TreemapBand {
    NodeId symbol = 0;
    NodeKind kind = NodeKind::Class;
    uint32_t firstRow = 0;
    uint32_t lastRow = 0;
    // Where the symbol is only declared: its definition is elsewhere.
    bool declaration = false;
};

// A file: a rectangle its rows fill in columns, top to bottom, then left to right.
struct TreemapTile {
    NodeId file = 0;
    NodeId owner = 0;
    TreemapRect rect;
    // The largest scale of the rules' text at which every row fits, and the columns and the rows per column it gives.
    float textScale = 1.0f;
    uint32_t columns = 1;
    uint32_t rowsPerColumn = 1;
    uint32_t rows = 0;
    // Header first, as in Node::paths.
    std::vector<TreemapPath> paths;
    // By first row, an outer one before those inside it.
    std::vector<TreemapBand> bands;

    // A row's height and a text column's width in the tile, in world units.
    auto rowHeight(const TreemapRules& rules) const -> float {
        return rules.lineHeight * textScale;
    }
    auto columnWidth(const TreemapRules& rules) const -> float {
        return rules.columnWidth() * textScale;
    }
};

// A target or a header group: its heading strip, then its tiles.
struct TreemapGroup {
    NodeId node = 0;
    TreemapRect rect;
    float heading = 0.0f;
    uint32_t lines = 0;
    std::vector<uint32_t> tiles;
};

struct TreemapLayout {
    TreemapRules rules;
    float worldWidth = 0.0f;
    float worldHeight = 0.0f;
    std::vector<TreemapGroup> groups;
    std::vector<TreemapTile> tiles;
    std::unordered_map<NodeId, uint32_t> groupOf;
    std::unordered_map<NodeId, uint32_t> tileOf;
    uint32_t rows = 0;
    uint32_t bands = 0;
    // The text scale half of the rows are at or above.
    float medianTextScale = 1.0f;

    // A row's height at that scale, in world units: what the detail of the whole map goes by.
    auto medianRowHeight() const -> float {
        return rules.lineHeight * medianTextScale;
    }
};

auto layoutTreemap(const CodeGraph& graph, const SourceTexts& sources, const TreemapRules& rules) -> TreemapLayout;

// The heading row `row` is (0-based) or the line it shows: the path, and the line from 1 (0 for the heading).
struct TreemapLine {
    const TreemapPath* path = nullptr;
    uint32_t line = 0;
};
auto lineAt(const TreemapTile& tile, uint32_t row) -> TreemapLine;

// A world point on the map: the innermost node (a symbol, else its file, else its group; the root off the map), and in a tile, the row.
struct TreemapPoint {
    NodeId node = rootNode;
    const TreemapTile* tile = nullptr;
    std::optional<uint32_t> row;
};
auto pointAt(const TreemapLayout& layout, float x, float y) -> TreemapPoint;

// The rows of a node in its tile: a symbol's definition, or its declaration when the definition has none. Nothing for a file, a group and a
// node the map does not show.
struct TreemapRows {
    uint32_t tile = 0;
    uint32_t firstRow = 0;
    uint32_t lastRow = 0;
};
auto rowsOf(const CodeGraph& graph, const TreemapLayout& layout, NodeId symbol) -> std::optional<TreemapRows>;
// A path's line, as a row of its tile.
auto rowOfLine(const TreemapLayout& layout, const std::string& path, uint32_t line) -> std::optional<TreemapRows>;
// The rectangles rows cover: one per column they touch, in reading order.
auto rowRects(const TreemapLayout& layout, const TreemapTile& tile, uint32_t firstRow, uint32_t lastRow) -> std::vector<TreemapRect>;
