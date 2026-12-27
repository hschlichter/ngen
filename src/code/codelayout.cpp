#include "codelayout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace {

auto isBoxKind(NodeKind kind) -> bool {
    return kind == NodeKind::Target || kind == NodeKind::HeaderGroup;
}

auto isMiniatureKind(NodeKind kind) -> bool {
    return isType(kind) || kind == NodeKind::Function;
}

struct Dependency {
    uint32_t to = 0;
    bool headerOnly = false;
};

} // namespace

auto CodeLayout::findBox(NodeId node) const -> const LayoutBox* {
    auto it = boxOf.find(node);
    return it != boxOf.end() ? &boxes[it->second] : nullptr;
}

auto CodeLayout::findChip(NodeId file) const -> const LayoutChip* {
    auto it = chipOf.find(file);
    return it != chipOf.end() ? &chips[it->second] : nullptr;
}

auto miniatureSymbols(const CodeGraph& graph, NodeId file) -> std::vector<NodeId> {
    std::vector<NodeId> out;
    for (auto child : graph.children(file)) {
        if (isMiniatureKind(graph.node(child).kind)) {
            out.push_back(child);
        }
    }
    // Headers first, then sources, as a reader meets them; then by path, line and name, so the order is the same every time.
    auto isHeader = [](const std::string& path) {
        return path.ends_with(".h") || path.ends_with(".hpp");
    };
    std::ranges::sort(out, [&](NodeId a, NodeId b) {
        const auto& na = graph.node(a);
        const auto& nb = graph.node(b);
        auto keyA = std::make_tuple(isHeader(na.declaration.path) ? 0 : 1, std::cref(na.declaration.path), na.declaration.beginLine, std::cref(na.fullName));
        auto keyB = std::make_tuple(isHeader(nb.declaration.path) ? 0 : 1, std::cref(nb.declaration.path), nb.declaration.beginLine, std::cref(nb.fullName));
        return keyA < keyB;
    });
    return out;
}

auto layoutGraph(const CodeGraph& graph, const LayoutRules& rules) -> CodeLayout {
    CodeLayout layout;

    // Boxes: every target and header group, in name order so ties fall the same way every time.
    std::vector<NodeId> boxNodes;
    for (auto child : graph.children(rootNode)) {
        if (isBoxKind(graph.node(child).kind)) {
            boxNodes.push_back(child);
        }
    }
    std::ranges::sort(boxNodes, [&](NodeId a, NodeId b) {
        return graph.node(a).fullName < graph.node(b).fullName;
    });
    for (auto node : boxNodes) {
        layout.boxOf[node] = (uint32_t) layout.boxes.size();
        LayoutBox box;
        box.node = node;
        layout.boxes.push_back(box);
    }
    auto boxCount = (uint32_t) layout.boxes.size();

    // Dependencies between boxes: links, and includes into a header group (which links nothing, so includes are all it has).
    std::vector<std::vector<Dependency>> deps(boxCount);
    for (uint32_t i = 0; i < boxCount; i++) {
        auto node = layout.boxes[i].node;
        std::set<uint32_t> seen;
        for (const auto* edge : graph.edgesOf(node, EdgeKind::Links, Direction::Out)) {
            auto it = layout.boxOf.find(edge->to);
            if (it != layout.boxOf.end() && it->second != i && seen.insert(it->second).second) {
                deps[i].push_back(Dependency{.to = it->second, .headerOnly = false});
            }
        }
        std::set<uint32_t> groups;
        for (auto file : graph.children(node)) {
            for (const auto* edge : graph.edgesOf(file, EdgeKind::Includes, Direction::Out)) {
                auto owner = graph.ownerOf(edge->to);
                if (graph.node(owner).kind != NodeKind::HeaderGroup) {
                    continue;
                }
                auto it = layout.boxOf.find(owner);
                if (it != layout.boxOf.end() && it->second != i) {
                    groups.insert(it->second);
                }
            }
        }
        for (auto group : groups) {
            if (seen.insert(group).second) {
                deps[i].push_back(Dependency{.to = group, .headerOnly = true});
            }
        }
    }

    // Rows by the longest path down to a box that depends on nothing. A dependency that closes a cycle is left out of the count.
    std::vector<int> depth(boxCount, -1);
    std::vector<uint8_t> onStack(boxCount, 0);
    std::function<int(uint32_t)> depthOf = [&](uint32_t i) -> int {
        if (depth[i] >= 0) {
            return depth[i];
        }
        onStack[i] = 1;
        int best = 0;
        for (const auto& dep : deps[i]) {
            if (onStack[dep.to] != 0) {
                continue;
            }
            best = std::max(best, depthOf(dep.to) + 1);
        }
        onStack[i] = 0;
        depth[i] = best;
        return best;
    };
    int maxDepth = 0;
    for (uint32_t i = 0; i < boxCount; i++) {
        maxDepth = std::max(maxDepth, depthOf(i));
    }
    // Programs are where the code starts: all of them in the top row, linked or not.
    for (uint32_t i = 0; i < boxCount; i++) {
        if (graph.node(layout.boxes[i].node).targetKind == TargetKind::Program) {
            depth[i] = maxDepth;
        }
    }

    // A dependency another path already covers is not drawn by default.
    auto reaches = [&](uint32_t from, uint32_t to, uint32_t skip) {
        std::vector<uint8_t> seen(boxCount, 0);
        std::vector<uint32_t> stack;
        for (const auto& dep : deps[from]) {
            if (dep.to != skip) {
                stack.push_back(dep.to);
            }
        }
        while (!stack.empty()) {
            auto at = stack.back();
            stack.pop_back();
            if (at == to) {
                return true;
            }
            if (seen[at] != 0) {
                continue;
            }
            seen[at] = 1;
            for (const auto& dep : deps[at]) {
                stack.push_back(dep.to);
            }
        }
        return false;
    };

    // File chips in each box: masonry columns, files in folder and name order.
    for (auto& box : layout.boxes) {
        std::vector<NodeId> files;
        for (auto child : graph.children(box.node)) {
            if (graph.node(child).kind == NodeKind::File) {
                files.push_back(child);
            }
        }
        std::ranges::sort(files, [&](NodeId a, NodeId b) {
            return graph.node(a).fullName < graph.node(b).fullName;
        });
        if (files.empty()) {
            box.width = 260.0f;
            box.height = 110.0f;
            continue;
        }
        auto columns = (uint32_t) std::clamp((int) std::ceil(std::sqrt((double) files.size() * 0.8)), 1, 8);
        std::vector<float> columnHeights(columns, 0.0f);
        for (auto file : files) {
            auto symbols = miniatureSymbols(graph, file);
            auto barCount = std::min((uint32_t) symbols.size(), rules.maxBars);
            uint32_t rows = barCount + (symbols.size() > rules.maxBars ? 1u : 0u);
            float height = rules.chipHeader + rules.barRow * (float) rows + (rows > 0 ? 6.0f : 0.0f);

            auto column = (uint32_t) std::distance(columnHeights.begin(), std::ranges::min_element(columnHeights));
            LayoutChip chip;
            chip.file = file;
            chip.owner = box.node;
            chip.x = rules.boxPadding + (float) column * (rules.chipWidth + rules.chipGap);
            chip.y = rules.boxHeader + columnHeights[column];
            chip.width = rules.chipWidth;
            chip.height = height;
            for (uint32_t b = 0; b < barCount; b++) {
                const auto& symbol = graph.node(symbols[b]);
                float width = 18.0f + 22.0f * std::log2((float) symbol.lines + 1.0f);
                chip.bars.push_back(LayoutBar{
                    .symbol = symbols[b],
                    .kind = symbol.kind,
                    .width = std::min(rules.chipWidth - 24.0f, width),
                });
            }
            chip.moreSymbols = (uint32_t) symbols.size() - barCount;
            chip.fanIn = (uint32_t) graph.edgesOf(file, EdgeKind::Includes, Direction::In).size();
            columnHeights[column] += height + rules.chipGap;
            layout.chipOf[file] = (uint32_t) layout.chips.size();
            box.chips.push_back((uint32_t) layout.chips.size());
            layout.chips.push_back(std::move(chip));
        }
        box.width = rules.boxPadding * 2.0f + (float) columns * rules.chipWidth + (float) (columns - 1) * rules.chipGap;
        box.height = rules.boxHeader + *std::ranges::max_element(columnHeights) - rules.chipGap + rules.boxPadding;
    }

    // Rows top to bottom, each ordered by the barycentre of its neighbours, programs first to start.
    std::vector<std::vector<uint32_t>> rows((size_t) maxDepth + 1);
    for (uint32_t i = 0; i < boxCount; i++) {
        rows[(size_t) (maxDepth - depth[i])].push_back(i);
    }
    std::erase_if(rows, [](const std::vector<uint32_t>& row) {
        return row.empty();
    });
    for (auto& row : rows) {
        std::ranges::stable_sort(row, [&](uint32_t a, uint32_t b) {
            bool programA = graph.node(layout.boxes[a].node).targetKind == TargetKind::Program;
            bool programB = graph.node(layout.boxes[b].node).targetKind == TargetKind::Program;
            if (programA != programB) {
                return programA;
            }
            return graph.node(layout.boxes[a].node).fullName < graph.node(layout.boxes[b].node).fullName;
        });
    }
    std::vector<std::set<uint32_t>> neighbours(boxCount);
    for (uint32_t i = 0; i < boxCount; i++) {
        for (const auto& dep : deps[i]) {
            neighbours[i].insert(dep.to);
            neighbours[dep.to].insert(i);
        }
    }
    std::vector<float> order(boxCount, 0.0f);
    for (uint32_t sweep = 0; sweep < rules.barycentreSweeps; sweep++) {
        for (const auto& row : rows) {
            for (size_t i = 0; i < row.size(); i++) {
                order[row[i]] = (float) i / (float) std::max<size_t>(1, row.size() - 1);
            }
        }
        auto sweepRow = [&](std::vector<uint32_t>& row) {
            std::vector<float> key(boxCount, 0.0f);
            for (auto box : row) {
                float sum = 0.0f;
                for (auto other : neighbours[box]) {
                    sum += order[other];
                }
                key[box] = neighbours[box].empty() ? order[box] : sum / (float) neighbours[box].size();
            }
            std::ranges::stable_sort(row, [&](uint32_t a, uint32_t b) {
                return key[a] < key[b];
            });
        };
        if (sweep % 2 == 0) {
            for (auto& row : rows) {
                sweepRow(row);
            }
        } else {
            for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
                sweepRow(*it);
            }
        }
    }

    // Positions: rows centred on x = 0, a long row wrapped onto lines, then everything shifted so the world starts at the margin.
    float y = 0.0f;
    for (uint32_t r = 0; r < rows.size(); r++) {
        std::vector<std::vector<uint32_t>> lines(1);
        float lineWidth = 0.0f;
        for (auto box : rows[r]) {
            float width = layout.boxes[box].width;
            if (!lines.back().empty() && lineWidth + rules.columnGap + width > rules.maxRowWidth) {
                lines.emplace_back();
                lineWidth = 0.0f;
            }
            lineWidth += (lines.back().empty() ? 0.0f : rules.columnGap) + width;
            lines.back().push_back(box);
        }
        for (const auto& line : lines) {
            float total = 0.0f;
            float lineHeight = 0.0f;
            for (auto box : line) {
                total += layout.boxes[box].width;
                lineHeight = std::max(lineHeight, layout.boxes[box].height);
            }
            total += rules.columnGap * (float) (line.size() - 1);
            float x = -total / 2.0f;
            for (auto box : line) {
                layout.boxes[box].x = std::round(x);
                layout.boxes[box].y = std::round(y);
                layout.boxes[box].row = r;
                x += layout.boxes[box].width + rules.columnGap;
            }
            y += lineHeight + rules.columnGap;
        }
        y += rules.rowGap - rules.columnGap;
    }
    layout.rows = (uint32_t) rows.size();
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    for (uint32_t i = 0; i < boxCount; i++) {
        const auto& box = layout.boxes[i];
        if (i == 0) {
            minX = box.x;
            minY = box.y;
            maxX = box.x + box.width;
            maxY = box.y + box.height;
        }
        minX = std::min(minX, box.x);
        minY = std::min(minY, box.y);
        maxX = std::max(maxX, box.x + box.width);
        maxY = std::max(maxY, box.y + box.height);
    }
    for (auto& box : layout.boxes) {
        box.x += rules.margin - minX;
        box.y += rules.margin - minY;
        for (auto chip : box.chips) {
            layout.chips[chip].x += box.x;
            layout.chips[chip].y += box.y;
        }
    }
    layout.worldWidth = maxX - minX + rules.margin * 2.0f;
    layout.worldHeight = maxY - minY + rules.margin * 2.0f;

    // Edges leave the bottom of a box and enter the top of the next, each at its own port, ports ordered by the other end's position.
    std::vector<std::vector<uint32_t>> outs(boxCount);
    std::vector<std::vector<uint32_t>> ins(boxCount);
    for (uint32_t i = 0; i < boxCount; i++) {
        for (const auto& dep : deps[i]) {
            outs[i].push_back(dep.to);
            ins[dep.to].push_back(i);
        }
    }
    auto centreX = [&](uint32_t box) {
        return layout.boxes[box].x + layout.boxes[box].width / 2.0f;
    };
    auto byCentre = [&](uint32_t a, uint32_t b) {
        if (centreX(a) != centreX(b)) {
            return centreX(a) < centreX(b);
        }
        return a < b;
    };
    for (uint32_t i = 0; i < boxCount; i++) {
        std::ranges::sort(outs[i], byCentre);
        std::ranges::sort(ins[i], byCentre);
    }
    for (uint32_t a = 0; a < boxCount; a++) {
        for (const auto& dep : deps[a]) {
            uint32_t b = dep.to;
            const auto& boxA = layout.boxes[a];
            const auto& boxB = layout.boxes[b];
            auto outIndex = (float) std::distance(outs[a].begin(), std::ranges::find(outs[a], b));
            auto inIndex = (float) std::distance(ins[b].begin(), std::ranges::find(ins[b], a));
            Point p0{boxA.x + boxA.width * (outIndex + 1.0f) / ((float) outs[a].size() + 1.0f), boxA.y + boxA.height};
            Point p3{boxB.x + boxB.width * (inIndex + 1.0f) / ((float) ins[b].size() + 1.0f), boxB.y};
            if (p3.y <= p0.y) {
                p0.y = boxA.y + boxA.height / 2.0f;
                p3.y = boxB.y + boxB.height / 2.0f;
            }
            float bend = std::max(120.0f, (p3.y - p0.y) * 0.45f);
            LayoutEdge edge;
            edge.from = boxA.node;
            edge.to = boxB.node;
            edge.headerOnly = dep.headerOnly;
            edge.drawnByDefault = !reaches(a, b, b);
            edge.p0 = p0;
            edge.p1 = Point{p0.x, p0.y + bend};
            edge.p2 = Point{p3.x, p3.y - bend};
            edge.p3 = p3;
            layout.edges.push_back(edge);
        }
    }
    return layout;
}

auto topLevelSymbol(const CodeGraph& graph, NodeId id) -> NodeId {
    while (id != rootNode && graph.node(id).parent != rootNode && graph.node(graph.node(id).parent).kind != NodeKind::File) {
        id = graph.node(id).parent;
    }
    return id;
}

auto rowOf(const CodeGraph& graph, const CodeLayout& layout, NodeId symbol) -> std::optional<RowPlace> {
    if (symbol == rootNode || !isSymbol(graph.node(symbol).kind)) {
        return std::nullopt;
    }
    auto top = topLevelSymbol(graph, symbol);
    auto chipIt = layout.chipOf.find(graph.fileOf(top));
    if (chipIt == layout.chipOf.end()) {
        return std::nullopt;
    }
    LayoutRules rules;
    const auto& chip = layout.chips[chipIt->second];
    RowPlace place;
    place.chip = chipIt->second;
    bool found = false;
    for (size_t row = 0; row < chip.bars.size(); row++) {
        if (chip.bars[row].symbol == top) {
            place.row = (uint32_t) row;
            found = true;
            break;
        }
    }
    if (!found) {
        if (chip.moreSymbols == 0) {
            return std::nullopt;
        }
        place.row = (uint32_t) chip.bars.size();
        place.unfolded = true;
    }
    place.x0 = chip.x + 10.0f;
    place.y0 = chip.y + rules.chipHeader + rules.barRow * (float) place.row + 2.0f;
    place.x1 = chip.x + chip.width - 10.0f;
    place.y1 = place.y0 + 12.0f;
    return place;
}
