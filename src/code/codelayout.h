#pragma once

#include "codegraph.h"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

// Where everything in the code graph sits on the canvas, in world units. One set of rules at every level, deterministic (ties broken by
// name), so the same graph always gives the same picture and repeated structure looks repeated. The rules are in src/code/README.md,
// "The layout".

struct LayoutRules {
    float chipWidth = 220.0f;
    float chipGap = 12.0f;
    float boxPadding = 20.0f;
    float boxHeader = 64.0f;
    float chipHeader = 34.0f;
    float barRow = 16.0f;
    uint32_t maxBars = 10;
    float rowGap = 420.0f;
    // A row wider than this wraps onto more lines, in the same order.
    float maxRowWidth = 7000.0f;
    float columnGap = 200.0f;
    float margin = 200.0f;
    uint32_t barycentreSweeps = 8;
};

struct Point {
    float x = 0.0f;
    float y = 0.0f;
};

// One symbol in a file's miniature: a bar coloured by kind, its length by the log of its lines.
struct LayoutBar {
    NodeId symbol = 0;
    NodeKind kind = NodeKind::Class;
    float width = 0.0f;
};

struct LayoutChip {
    NodeId file = 0;
    NodeId owner = 0;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    std::vector<LayoutBar> bars;
    // Symbols past the last bar.
    uint32_t moreSymbols = 0;
    // Files that include this one: drawn as the width of the chip's left edge.
    uint32_t fanIn = 0;
};

struct LayoutBox {
    NodeId node = 0;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    // 0 is the top row.
    uint32_t row = 0;
    std::vector<uint32_t> chips;
};

struct LayoutEdge {
    NodeId from = 0;
    NodeId to = 0;
    // A target that includes a header group's files without linking anything for them.
    bool headerOnly = false;
    // False when another path through the rows already covers the link; drawn when either end is selected.
    bool drawnByDefault = true;
    Point p0;
    Point p1;
    Point p2;
    Point p3;
};

struct CodeLayout {
    std::vector<LayoutBox> boxes;
    std::vector<LayoutChip> chips;
    std::vector<LayoutEdge> edges;
    uint32_t rows = 0;
    float worldWidth = 0.0f;
    float worldHeight = 0.0f;
    std::unordered_map<NodeId, uint32_t> boxOf;
    std::unordered_map<NodeId, uint32_t> chipOf;

    auto findBox(NodeId node) const -> const LayoutBox*;
    auto findChip(NodeId file) const -> const LayoutChip*;
};

auto layoutGraph(const CodeGraph& graph, const LayoutRules& rules) -> CodeLayout;
// The symbols a file's miniature shows, in declaration order: its types and functions, members left out.
auto miniatureSymbols(const CodeGraph& graph, NodeId file) -> std::vector<NodeId>;
// The symbol a member draws in: its top-level type or function, the one with a row in its file's chip.
auto topLevelSymbol(const CodeGraph& graph, NodeId id) -> NodeId;

// A symbol's row in a chip, in world units: its bar's row, or the "+N more" row it unfolds into when its file shows more symbols than
// bars.
struct RowPlace {
    uint32_t chip = 0;
    uint32_t row = 0;
    bool unfolded = false;
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
};

// Where a symbol (a member: its top-level symbol) draws; nothing when its file has no chip or the symbol no row.
auto rowOf(const CodeGraph& graph, const CodeLayout& layout, NodeId symbol) -> std::optional<RowPlace>;
