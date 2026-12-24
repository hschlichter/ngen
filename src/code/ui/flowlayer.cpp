#define IMGUI_DEFINE_MATH_OPERATORS
#include "flowlayer.h"

#include "codelayout.h"
#include "flownav.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <string>

namespace {

constexpr ImU32 followColor = IM_COL32(0x70, 0xba, 0xfa, 0x80);
constexpr ImU32 stepColor = IM_COL32(0x70, 0xba, 0xfa, 0xff);
constexpr ImU32 textColor = IM_COL32(0xcd, 0xcf, 0xd2, 0xff);
constexpr ImU32 dimTextColor = IM_COL32(0x8a, 0x91, 0x9d, 0xff);
constexpr ImU32 pillBackground = IM_COL32(0x17, 0x1a, 0x21, 0xe8);
constexpr ImU32 unfoldedColor = IM_COL32(0x2a, 0x30, 0x3b, 0xff);

constexpr std::array<ImU32, 10> threadColors = {
    IM_COL32(0x70, 0xba, 0xfa, 0xff),
    IM_COL32(0xf0, 0xa3, 0x5e, 0xff),
    IM_COL32(0x7f, 0xd1, 0x8b, 0xff),
    IM_COL32(0xe8, 0x7a, 0xa8, 0xff),
    IM_COL32(0xc5, 0xa5, 0xf5, 0xff),
    IM_COL32(0xe8, 0xd4, 0x68, 0xff),
    IM_COL32(0x6f, 0xd6, 0xd6, 0xff),
    IM_COL32(0xd9, 0x8c, 0x6a, 0xff),
    IM_COL32(0xa8, 0xc8, 0x6a, 0xff),
    IM_COL32(0x9a, 0xa1, 0xad, 0xff),
};

auto withAlpha(ImU32 color, uint8_t alpha) -> ImU32 {
    return (color & ~IM_COL32_A_MASK) | ((ImU32) alpha << IM_COL32_A_SHIFT);
}

auto curvePoints(const uiwidgets::CanvasView& view, ImVec2 from, ImVec2 to) -> std::array<ImVec2, 4> {
    auto a = view.toScreen(from.x, from.y);
    auto d = view.toScreen(to.x, to.y);
    float bend = std::max(40.0f, std::abs(d.x - a.x) * 0.35f);
    return {a, ImVec2(a.x + bend, a.y), ImVec2(d.x - bend, d.y), d};
}

auto bezier(const std::array<ImVec2, 4>& p, float t) -> ImVec2 {
    float u = 1.0f - t;
    return p[0] * (u * u * u) + p[1] * (3.0f * u * u * t) + p[2] * (3.0f * u * t * t) + p[3] * (t * t * t);
}

// A curve from a row's right end to another's left end; dashed for a call made only before or after the loop.
auto drawEdge(ImDrawList* list, const uiwidgets::CanvasView& view, ImVec2 from, ImVec2 to, ImU32 color, float thickness, bool dashed) -> void {
    auto points = curvePoints(view, from, to);
    if (!dashed) {
        list->AddBezierCubic(points[0], points[1], points[2], points[3], color, thickness);
        return;
    }
    constexpr int segments = 40;
    for (int i = 0; i < segments; i += 2) {
        auto a = bezier(points, (float) i / segments);
        auto b = bezier(points, (float) (i + 1) / segments);
        list->AddLine(a, b, color, thickness);
    }
}

auto drawPill(ImDrawList* list, ImVec2 pos, ImU32 color, const std::string& text) -> ImVec2 {
    auto* font = ImGui::GetFont();
    float size = 12.0f;
    auto textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
    ImVec2 max = pos + textSize + ImVec2(10.0f, 4.0f);
    list->AddRectFilled(pos, max, pillBackground, 8.0f);
    list->AddRect(pos, max, color, 8.0f, 0, 1.2f);
    list->AddText(font, size, pos + ImVec2(5.0f, 2.0f), color, text.c_str());
    return max;
}

auto rowMid(const RowPlace& place, bool right) -> ImVec2 {
    return ImVec2(right ? place.x1 : place.x0, (place.y0 + place.y1) * 0.5f);
}

} // namespace

auto threadColor(uint32_t thread) -> ImU32 {
    return threadColors[thread % threadColors.size()];
}

auto FlowLayer::placeOf(const CodeModel& model, NodeId symbol) -> std::optional<RowPlace> {
    auto top = topLevelSymbol(model.graph, symbol);
    if (auto it = places.find(top); it != places.end()) {
        return it->second;
    }
    auto place = rowOf(model.graph, model.layout, top);
    if (!place) {
        return std::nullopt;
    }
    if (place->unfolded) {
        LayoutRules rules;
        auto extra = unfoldedInChip[place->chip]++;
        place->row += extra;
        place->y0 += rules.barRow * (float) extra;
        place->y1 += rules.barRow * (float) extra;
    }
    places.emplace(top, *place);
    return place;
}

auto FlowLayer::drawFollow(const CodeModel& model, const CanvasState& canvas, const uiwidgets::CanvasView& view, ImDrawList* list, std::vector<DrawnEdge>& edges, std::vector<uiwidgets::CanvasLine>& lines) -> uint32_t {
    places.clear();
    unfoldedInChip.clear();
    const auto& graph = model.graph;
    const auto* column = canvas.focusedFlow();
    auto followed = column != nullptr ? column->function : canvas.follow;
    const auto* flow = followed != rootNode ? model.flow.flowOf(followed) : nullptr;
    if (flow == nullptr) {
        return 0;
    }
    auto detail = detailFor(view.zoom);
    auto outline = outlineOf(graph, *flow);
    // The calls inside the main loop; with no main loop, every call counts as the loop's.
    std::set<uint32_t> inLoop;
    bool hasLoop = outline.loopStep >= 0;
    for (size_t i = 0; hasLoop && i < flow->steps.size(); i++) {
        for (auto parent = flow->steps[i].parent; parent >= 0; parent = flow->steps[(size_t) parent].parent) {
            if (parent == outline.loopStep) {
                inLoop.insert((uint32_t) i);
                break;
            }
        }
    }
    // The open flow's numbers label the rows its calls land on.
    std::map<uint32_t, uint32_t> numbers;
    if (column != nullptr) {
        for (size_t i = 0; i < outline.calls.size(); i++) {
            numbers[outline.calls[i]] = (uint32_t) i + 1;
        }
    }
    struct Destination {
        uint32_t steps = 0;
        bool loop = false;
        bool selected = false;
        bool threadStart = false;
        std::string numbers;
        // The step a click on the edge selects: the selected one when it lands here, else the first numbered call that does.
        int32_t step = -1;
    };
    std::map<NodeId, Destination> destinations;
    for (size_t i = 0; i < flow->steps.size(); i++) {
        const auto& step = flow->steps[i];
        std::vector<NodeId> targets;
        if (step.kind == FlowKind::Call) {
            targets = step.targets;
        } else if (step.kind == FlowKind::ThreadStart && step.callee != rootNode) {
            targets.push_back(step.callee);
        }
        for (auto target : targets) {
            auto key = detail == Detail::Targets ? graph.ownerOf(target) : topLevelSymbol(graph, target);
            auto& destination = destinations[key];
            destination.steps++;
            destination.loop = destination.loop || inLoop.contains((uint32_t) i) || !hasLoop;
            destination.selected = destination.selected || (column != nullptr && (int32_t) i == column->step);
            destination.threadStart = destination.threadStart || step.kind == FlowKind::ThreadStart;
            bool numbered = outline.numbers[i] != 0;
            bool chosen = column != nullptr && (int32_t) i == column->step;
            if (numbered && (destination.step < 0 || chosen)) {
                destination.step = (int32_t) i;
            }
            if (auto it = numbers.find((uint32_t) i); it != numbers.end() && destination.numbers.size() < 24) {
                destination.numbers += (destination.numbers.empty() ? "" : ",") + std::to_string(it->second);
            }
        }
    }

    uint32_t drawn = 0;
    if (detail == Detail::Targets) {
        const auto* fromBox = model.layout.findBox(graph.ownerOf(followed));
        if (fromBox == nullptr) {
            return 0;
        }
        ImVec2 from(fromBox->x + fromBox->width * 0.5f, fromBox->y + fromBox->height * 0.5f);
        for (const auto& [owner, destination] : destinations) {
            const auto* box = model.layout.findBox(owner);
            if (box == nullptr) {
                continue;
            }
            auto color = destination.selected ? stepColor : followColor;
            auto min = view.toScreen(box->x, box->y);
            auto max = view.toScreen(box->x + box->width, box->y + box->height);
            list->AddRect(min, max, color, 4.0f, 0, destination.selected ? 3.0f : 1.5f);
            if (box != fromBox) {
                float thickness = std::min(7.0f, 1.5f + std::log2(1.0f + (float) destination.steps));
                ImVec2 to(box->x + box->width * 0.5f, box->y + box->height * 0.5f);
                drawEdge(list, view, from, to, color, thickness, !destination.loop);
                drawn++;
                auto fromMin = view.toScreen(fromBox->x, fromBox->y);
                auto fromMax = view.toScreen(fromBox->x + fromBox->width, fromBox->y + fromBox->height);
                ImVec4 fromRect(fromMin.x, fromMin.y, fromMax.x, fromMax.y);
                edges.push_back(DrawnEdge{.kind = "call",
                                          .outgoing = true,
                                          .near = followed,
                                          .far = owner,
                                          .label = edgeLabel(model, followed, owner),
                                          .flowFunction = followed,
                                          .flowStep = destination.step});
                lines.push_back(uiwidgets::CanvasLine{.points = curvePoints(view, from, to),
                                                      .nearAtStart = true,
                                                      .nearBox = fromRect,
                                                      .nearEnd = fromRect,
                                                      .farEnd = ImVec4(min.x, min.y, max.x, max.y),
                                                      .color = color,
                                                      .thickness = thickness});
            }
            if (destination.threadStart) {
                drawPill(list, min + ImVec2(4.0f, 4.0f), threadColor(1), "starts a thread");
            }
        }
        return drawn;
    }

    auto source = placeOf(model, followed);
    // Rows unfolded for symbols the flow touches, drawn before the edges that land on them.
    auto drawUnfolded = [&](NodeId symbol, const RowPlace& place) {
        if (!place.unfolded) {
            return;
        }
        const auto& node = graph.node(topLevelSymbol(graph, symbol));
        auto min = view.toScreen(place.x0 - 4.0f, place.y0 - 2.0f);
        auto max = view.toScreen(place.x1 + 4.0f, place.y1 + 2.0f);
        list->AddRectFilled(min, max, unfoldedColor, 2.0f);
        list->AddRect(min, max, followColor, 2.0f);
        float size = std::max(11.5f * view.zoom, 11.0f);
        ImVec4 clip(min.x, min.y - 4.0f, max.x, max.y + 4.0f);
        list->AddText(ImGui::GetFont(), size, view.toScreen(place.x0 + 2.0f, place.y0) + ImVec2(0.0f, -2.0f), textColor, node.name.c_str(), nullptr, 0.0f, &clip);
    };
    if (source) {
        drawUnfolded(followed, *source);
    }
    for (const auto& [symbol, destination] : destinations) {
        auto place = placeOf(model, symbol);
        if (!place) {
            continue;
        }
        drawUnfolded(symbol, *place);
        auto color = destination.selected ? stepColor : followColor;
        auto min = view.toScreen(place->x0 - 4.0f, place->y0 - 2.0f);
        auto max = view.toScreen(place->x1 + 4.0f, place->y1 + 2.0f);
        list->AddRect(min, max, color, 2.0f, 0, destination.selected ? 2.5f : 1.2f);
        if (source && symbol != topLevelSymbol(graph, followed)) {
            float thickness = destination.selected ? 3.0f : std::min(5.0f, 1.2f + std::log2(1.0f + (float) destination.steps));
            drawEdge(list, view, rowMid(*source, true), rowMid(*place, false), color, thickness, !destination.loop);
            drawn++;
            ImVec4 nearBox(0.0f, 0.0f, 0.0f, 0.0f);
            if (const auto* box = model.layout.findBox(graph.ownerOf(followed))) {
                auto boxMin = view.toScreen(box->x, box->y);
                auto boxMax = view.toScreen(box->x + box->width, box->y + box->height);
                nearBox = ImVec4(boxMin.x, boxMin.y, boxMax.x, boxMax.y);
            }
            auto sourceMin = view.toScreen(source->x0 - 4.0f, source->y0 - 2.0f);
            auto sourceMax = view.toScreen(source->x1 + 4.0f, source->y1 + 2.0f);
            edges.push_back(DrawnEdge{.kind = "call",
                                      .outgoing = true,
                                      .near = followed,
                                      .far = symbol,
                                      .label = edgeLabel(model, followed, symbol),
                                      .flowFunction = followed,
                                      .flowStep = destination.step});
            lines.push_back(uiwidgets::CanvasLine{.points = curvePoints(view, rowMid(*source, true), rowMid(*place, false)),
                                                  .nearAtStart = true,
                                                  .nearBox = nearBox,
                                                  .nearEnd = ImVec4(sourceMin.x, sourceMin.y, sourceMax.x, sourceMax.y),
                                                  .farEnd = ImVec4(min.x, min.y, max.x, max.y),
                                                  .color = color,
                                                  .thickness = thickness});
        }
        if (!destination.numbers.empty() && detail == Detail::Symbols) {
            auto text = destination.numbers;
            auto* font = ImGui::GetFont();
            auto textSize = font->CalcTextSizeA(11.0f, FLT_MAX, 0.0f, text.c_str());
            ImVec2 pos(min.x - textSize.x - 8.0f, (min.y + max.y - textSize.y) * 0.5f);
            list->AddRectFilled(pos - ImVec2(3.0f, 1.0f), pos + textSize + ImVec2(3.0f, 1.0f), destination.selected ? stepColor : pillBackground, 3.0f);
            list->AddText(font, 11.0f, pos, destination.selected ? IM_COL32(0x10, 0x12, 0x16, 0xff) : textColor, text.c_str());
        }
        // The selected step's callee off screen: a marker at the canvas's edge, pointing at it.
        if (destination.selected) {
            ImVec2 centre = (min + max) * 0.5f;
            if (!view.contains(centre)) {
                ImVec2 middle = view.origin + view.size * 0.5f;
                ImVec2 direction = centre - middle;
                float scaleX = direction.x != 0.0f ? (view.size.x * 0.5f - 24.0f) / std::abs(direction.x) : FLT_MAX;
                float scaleY = direction.y != 0.0f ? (view.size.y * 0.5f - 24.0f) / std::abs(direction.y) : FLT_MAX;
                ImVec2 at = middle + direction * std::min(scaleX, scaleY);
                list->AddCircleFilled(at, 7.0f, stepColor);
                auto name = graph.node(symbol).name + (direction.x >= 0.0f ? "  ›" : "");
                auto textSize = ImGui::CalcTextSize(name.c_str());
                ImVec2 textPos = at + ImVec2(direction.x >= 0.0f ? -textSize.x - 14.0f : 14.0f, -textSize.y * 0.5f);
                list->AddRectFilled(textPos - ImVec2(4.0f, 2.0f), textPos + textSize + ImVec2(4.0f, 2.0f), pillBackground, 3.0f);
                list->AddText(textPos, stepColor, name.c_str());
            }
        }
    }
    return drawn;
}

auto FlowLayer::updateMasks(const CodeModel& model, const ProgramThreads& program) -> void {
    if (maskModel == &model && maskProgram == &program) {
        return;
    }
    maskModel = &model;
    maskProgram = &program;
    fileMask.clear();
    symbolMask.clear();
    for (const auto& [function, mask] : program.threadMask) {
        fileMask[model.graph.fileOf(function)] |= mask;
        symbolMask[topLevelSymbol(model.graph, function)] |= mask;
    }
}

auto FlowLayer::overlayProgram(const CodeModel& model, const CanvasState& canvas) -> const ProgramThreads* {
    const auto& graph = model.graph;
    auto focus = canvas.flowFunction() != rootNode ? canvas.flowFunction() : canvas.selected;
    return threadsProgramFor(model, canvas, focus != rootNode && isSymbol(graph.node(focus).kind) ? focus : rootNode);
}

auto FlowLayer::drawThreads(const CodeModel& model, const CanvasState& canvas, const uiwidgets::CanvasView& view, ImDrawList* list) -> void {
    const auto& graph = model.graph;
    const auto* program = overlayProgram(model, canvas);
    if (program == nullptr) {
        return;
    }
    updateMasks(model, *program);
    auto detail = detailFor(view.zoom);
    LayoutRules rules;

    // Chips: a band along the bottom, a part per thread that runs the file's code; at Symbols, ticks left of each row.
    for (const auto& chip : model.layout.chips) {
        auto it = fileMask.find(chip.file);
        if (it == fileMask.end() || !view.visible(chip.x, chip.y, chip.width, chip.height)) {
            continue;
        }
        auto mask = it->second;
        auto count = std::popcount(mask);
        float bandHeight = std::max(5.0f, 3.0f / view.zoom);
        float part = chip.width / (float) count;
        int index = 0;
        for (uint32_t t = 0; t < program->threads.size(); t++) {
            if ((mask & (uint64_t{1} << t)) == 0) {
                continue;
            }
            float x = chip.x + part * (float) index;
            list->AddRectFilled(view.toScreen(x, chip.y + chip.height - bandHeight), view.toScreen(x + part, chip.y + chip.height), threadColor(t));
            index++;
        }
        if (detail != Detail::Symbols) {
            continue;
        }
        for (size_t row = 0; row < chip.bars.size(); row++) {
            auto symbolIt = symbolMask.find(chip.bars[row].symbol);
            if (symbolIt == symbolMask.end()) {
                continue;
            }
            float y = chip.y + rules.chipHeader + rules.barRow * (float) row + 2.0f;
            int tick = 0;
            for (uint32_t t = 0; t < program->threads.size(); t++) {
                if ((symbolIt->second & (uint64_t{1} << t)) == 0) {
                    continue;
                }
                float x = chip.x + 1.5f + 2.0f * (float) tick;
                list->AddRectFilled(view.toScreen(x, y), view.toScreen(x + 1.5f, y + 12.0f), threadColor(t));
                tick++;
            }
        }
    }

    // Entry pills: where each thread starts running.
    for (uint32_t t = 0; t < program->threads.size(); t++) {
        const auto& thread = program->threads[t];
        if (detail == Detail::Targets) {
            const auto* chip = model.layout.findChip(graph.fileOf(thread.entry));
            if (chip != nullptr && view.visible(chip->x, chip->y, chip->width, chip->height)) {
                drawPill(list, view.toScreen(chip->x + chip->width, chip->y) + ImVec2(4.0f, 0.0f), threadColor(t), "› " + thread.name);
            }
            continue;
        }
        auto place = placeOf(model, thread.entry);
        if (!place || !view.visible(place->x0, place->y0, place->x1 - place->x0, place->y1 - place->y0)) {
            continue;
        }
        auto pos = view.toScreen(place->x1 + 6.0f, place->y0);
        drawPill(list, pos + ImVec2(0.0f, -4.0f), threadColor(t), "› " + thread.name);
    }

    // Hand-offs: a badge on each writer's row; a dashed line to the reader for those the selection or the open flow touches.
    NodeId selectedTop = canvas.selected != rootNode && isSymbol(graph.node(canvas.selected).kind) ? topLevelSymbol(graph, canvas.selected) : rootNode;
    NodeId selectedFile = canvas.selected != rootNode ? graph.fileOf(canvas.selected) : rootNode;
    NodeId flowTop = canvas.flowFunction() != rootNode ? topLevelSymbol(graph, canvas.flowFunction()) : rootNode;
    std::map<NodeId, std::pair<uint32_t, uint32_t>> badges;
    // Labels are left out where they would cover one already drawn.
    std::vector<ImVec4> labels;
    for (const auto& handOff : program->handOffs) {
        if (handOff.shared) {
            continue;
        }
        auto writerTop = topLevelSymbol(graph, handOff.writer);
        auto readerTop = topLevelSymbol(graph, handOff.reader);
        auto& badge = badges[writerTop];
        badge.first++;
        badge.second = handOff.from;
        bool touched = (selectedTop != rootNode && (writerTop == selectedTop || readerTop == selectedTop)) ||
                       (selectedTop == rootNode && selectedFile != rootNode && (graph.fileOf(writerTop) == selectedFile || graph.fileOf(readerTop) == selectedFile)) ||
                       (flowTop != rootNode && (writerTop == flowTop || readerTop == flowTop));
        // Writer and reader in one type: the badge and the inspector say it, a line would loop on its own row.
        if (!touched || detail == Detail::Targets || writerTop == readerTop) {
            continue;
        }
        auto writer = placeOf(model, handOff.writer);
        auto reader = placeOf(model, handOff.reader);
        if (!writer || !reader) {
            continue;
        }
        auto color = threadColor(handOff.from);
        drawEdge(list, view, rowMid(*writer, true), rowMid(*reader, false), withAlpha(color, 0xd0), 2.0f, true);
        auto points = curvePoints(view, rowMid(*writer, true), rowMid(*reader, false));
        auto middle = bezier(points, 0.5f);
        std::string members;
        for (auto member : handOff.members) {
            members += (members.empty() ? "" : ", ") + graph.node(member).name;
            if (members.size() > 40) {
                break;
            }
        }
        auto label = std::format("{} › {}: {}", program->threads[handOff.from].name, program->threads[handOff.to].name, members);
        auto labelSize = ImGui::GetFont()->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, label.c_str()) + ImVec2(10.0f, 4.0f);
        ImVec2 labelPos = middle - ImVec2(labelSize.x * 0.5f, labelSize.y * 0.5f);
        ImVec4 rect(labelPos.x, labelPos.y, labelPos.x + labelSize.x, labelPos.y + labelSize.y);
        bool covers = false;
        for (const auto& other : labels) {
            if (rect.x < other.z && rect.z > other.x && rect.y < other.w && rect.w > other.y) {
                covers = true;
                break;
            }
        }
        if (!covers) {
            labels.push_back(rect);
            drawPill(list, labelPos, color, label);
        }
    }
    if (detail != Detail::Targets) {
        for (const auto& [writer, badge] : badges) {
            auto place = placeOf(model, writer);
            if (!place || !view.visible(place->x0, place->y0, place->x1 - place->x0, place->y1 - place->y0)) {
                continue;
            }
            auto at = view.toScreen(place->x1, place->y0) + ImVec2(-4.0f, 0.0f);
            auto text = std::format("›{}", badge.first);
            auto textSize = ImGui::CalcTextSize(text.c_str());
            list->AddRectFilled(at - ImVec2(textSize.x + 6.0f, 1.0f), at + ImVec2(0.0f, textSize.y), pillBackground, 3.0f);
            list->AddText(at - ImVec2(textSize.x + 3.0f, 0.0f), threadColor(badge.second), text.c_str());
        }
    }
}

auto FlowLayer::drawThreadLegend(const CodeModel& model, const CanvasState& canvas, const uiwidgets::CanvasView& view, ImDrawList* list) -> std::optional<ImVec4> {
    const auto& graph = model.graph;
    const auto* program = overlayProgram(model, canvas);
    if (program == nullptr) {
        return std::nullopt;
    }
    auto* font = ImGui::GetFont();
    float lineHeight = 17.0f;
    float width = 0.0f;
    auto title = std::format("Threads of {}", graph.node(program->program).name);
    width = std::max(width, font->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, title.c_str()).x);
    for (const auto& thread : program->threads) {
        width = std::max(width, font->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, thread.name.c_str()).x + 18.0f);
    }
    ImVec2 pos(view.origin.x + view.size.x - width - 28.0f, view.origin.y + 44.0f);
    ImVec2 max(pos.x + width + 16.0f, pos.y + lineHeight * (float) (program->threads.size() + 1) + 10.0f);
    list->AddRectFilled(pos, max, IM_COL32(0x1e, 0x22, 0x29, 0xe8), 4.0f);
    list->AddText(font, 13.0f, pos + ImVec2(8.0f, 5.0f), dimTextColor, title.c_str());
    for (uint32_t t = 0; t < program->threads.size(); t++) {
        ImVec2 row = pos + ImVec2(8.0f, 5.0f + lineHeight * (float) (t + 1));
        list->AddRectFilled(row + ImVec2(0.0f, 3.0f), row + ImVec2(10.0f, 13.0f), threadColor(t), 2.0f);
        list->AddText(font, 13.0f, row + ImVec2(16.0f, 0.0f), textColor, program->threads[t].name.c_str());
    }
    return ImVec4(pos.x, pos.y, max.x, max.y);
}
