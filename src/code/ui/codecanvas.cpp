#define IMGUI_DEFINE_MATH_OPERATORS
#include "codecanvas.h"

#include "canvasview.h"
#include "changemarks.h"
#include "flownav.h"

#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <tuple>

namespace {

constexpr ImU32 backgroundColor = IM_COL32(0x16, 0x18, 0x1e, 0xff);
constexpr ImU32 boxColor = IM_COL32(0x22, 0x26, 0x2e, 0xff);
constexpr ImU32 boxBorderColor = IM_COL32(0x3a, 0x41, 0x50, 0xff);
constexpr ImU32 groupBorderColor = IM_COL32(0x6f, 0x63, 0x96, 0xff);
constexpr ImU32 chipColor = IM_COL32(0x36, 0x3d, 0x4a, 0xff);
constexpr ImU32 chipVendoredColor = IM_COL32(0x2c, 0x31, 0x3b, 0xff);
constexpr ImU32 nameBarColor = IM_COL32(0xaa, 0xb1, 0xbd, 0xff);
constexpr ImU32 textColor = IM_COL32(0xcd, 0xcf, 0xd2, 0xff);
constexpr ImU32 dimTextColor = IM_COL32(0x8a, 0x91, 0x9d, 0xff);
constexpr ImU32 titleColor = IM_COL32(0xff, 0xff, 0xff, 0xff);
constexpr ImU32 accentColor = IM_COL32(0x70, 0xba, 0xfa, 0xff);
constexpr ImU32 inColor = IM_COL32(0xe8, 0xc4, 0x68, 0xff);
constexpr ImU32 inheritColor = IM_COL32(0xc5, 0xa5, 0xf5, 0xff);
constexpr ImU32 linkColor = IM_COL32(0x96, 0xa0, 0xb4, 0x60);
constexpr ImU32 headerLinkColor = IM_COL32(0xc5, 0xa5, 0xf5, 0x50);
constexpr ImU32 fanInColor = IM_COL32(0x70, 0xba, 0xfa, 0xc0);
constexpr ImU32 selectionFill = IM_COL32(0x70, 0xba, 0xfa, 0x40);
constexpr ImU32 memberPanelColor = IM_COL32(0x2a, 0x30, 0x3b, 0xf8);

auto font() -> ImFont* {
    return ImGui::GetFont();
}

auto drawText(ImDrawList* list, float size, ImVec2 pos, ImU32 color, std::string_view text, const ImVec4& clip) -> void {
    list->AddText(font(), size, pos, color, text.data(), text.data() + text.size(), 0.0f, &clip);
}

auto symbolRowRect(const LayoutChip& chip, const LayoutRules& rules, size_t row) -> ImVec4 {
    float y = chip.y + rules.chipHeader + rules.barRow * (float) row + 2.0f;
    return ImVec4(chip.x + 10.0f, y, chip.x + chip.width - 10.0f, y + 12.0f);
}

auto chipCentre(const LayoutChip& chip) -> ImVec2 {
    return ImVec2(chip.x + chip.width * 0.5f, chip.y + chip.height * 0.5f);
}

auto drawCurve(ImDrawList* list, const CanvasView& view, ImVec2 from, ImVec2 to, ImU32 color, float thickness) -> std::array<ImVec2, 4> {
    auto points = verticalCurve(view.toScreen(from.x, from.y), view.toScreen(to.x, to.y));
    list->AddBezierCubic(points[0], points[1], points[2], points[3], color, thickness);
    return points;
}

auto rectOf(const CanvasView& view, float x, float y, float width, float height) -> ImVec4 {
    auto min = view.toScreen(x, y);
    auto max = view.toScreen(x + width, y + height);
    return ImVec4(min.x, min.y, max.x, max.y);
}

auto brighter(ImU32 color) -> ImU32 {
    auto c = ImGui::ColorConvertU32ToFloat4(color);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x + (1.0f - c.x) * 0.45f, c.y + (1.0f - c.y) * 0.45f, c.z + (1.0f - c.z) * 0.45f, 1.0f));
}

// A curve as drawCurve draws it, dashed: an edge a change added or removed.
auto drawDashedCurve(ImDrawList* list, const CanvasView& view, ImVec2 from, ImVec2 to, ImU32 color, float thickness) -> void {
    auto a = view.toScreen(from.x, from.y);
    auto d = view.toScreen(to.x, to.y);
    float bend = std::max(40.0f, std::abs(d.y - a.y) * 0.4f);
    float sign = d.y >= a.y ? 1.0f : -1.0f;
    ImVec2 b(a.x, a.y + bend * sign);
    ImVec2 c(d.x, d.y - bend * sign);
    float length = ImLengthSqr(d - a) > 0.0f ? std::sqrt(ImLengthSqr(d - a)) : 0.0f;
    int segments = std::clamp((int) (length / 8.0f), 8, 160);
    ImVec2 previous = a;
    for (int i = 1; i <= segments; i++) {
        auto point = ImBezierCubicCalc(a, b, c, d, (float) i / (float) segments);
        if (i % 2 == 1) {
            list->AddLine(previous, point, color, thickness);
        }
        previous = point;
    }
}

// The dimming over what a change did not touch.
constexpr ImU32 unchangedVeil = IM_COL32(0x16, 0x18, 0x1e, 0xa8);

} // namespace

auto kindColorVec(NodeKind kind) -> ImVec4 {
    return ImGui::ColorConvertU32ToFloat4(kindColor(kind));
}

auto kindColor(NodeKind kind) -> ImU32 {
    switch (kind) {
        case NodeKind::Class:
            return IM_COL32(0x70, 0xba, 0xfa, 0xff);
        case NodeKind::Struct:
            return IM_COL32(0x7f, 0xd1, 0xb9, 0xff);
        case NodeKind::Union:
            return IM_COL32(0x9f, 0xd6, 0xe8, 0xff);
        case NodeKind::Enum:
            return IM_COL32(0xc5, 0xa5, 0xf5, 0xff);
        case NodeKind::Function:
            return IM_COL32(0xf0, 0xa3, 0x5e, 0xff);
        case NodeKind::Method:
            return IM_COL32(0xe0, 0xb8, 0x8a, 0xff);
        case NodeKind::Field:
        case NodeKind::Variable:
            return IM_COL32(0x9a, 0xa1, 0xad, 0xff);
        case NodeKind::TypeAlias:
            return IM_COL32(0xb8, 0xc2, 0x7a, 0xff);
        default:
            return textColor;
    }
}

auto CodeCanvas::frameRect(CanvasState& canvas, ImVec2 size, float x, float y, float width, float height, float maxZoom) -> void {
    float zoomX = size.x * 0.8f / std::max(width, 1.0f);
    float zoomY = size.y * 0.8f / std::max(height, 1.0f);
    canvas.zoom = std::clamp(std::min({zoomX, zoomY, maxZoom}), 0.02f, 6.0f);
    canvas.centreX = x + width * 0.5f;
    canvas.centreY = y + height * 0.5f;
}

auto CodeCanvas::applyRequests(const CodeModel& model, CanvasState& canvas, ImVec2 size) -> void {
    const auto& layout = model.layout;
    if (canvas.fitRequested) {
        canvas.fitRequested = false;
        frameRect(canvas, size, 0.0f, 0.0f, layout.worldWidth, layout.worldHeight, 6.0f);
        // The whole graph, not 80 % of it: fitting is the overview.
        canvas.zoom = std::min(size.x / layout.worldWidth, size.y / layout.worldHeight) * 0.97f;
    }
    // A flight to a symbol's row (opening a flow, stepping in or back): the same frames every time, so a script's screenshot after it is
    // the same picture.
    if (canvas.flyRequested) {
        canvas.flyRequested = false;
        if (auto place = rowOf(model.graph, layout, canvas.flySymbol)) {
            const auto& chip = layout.chips[place->chip];
            canvas.flyZoom = std::clamp(canvas.zoom, 1.2f, 2.0f);
            // The chip in the middle, its calls' edges fanning out either side; never further left than the chip's left edge 24 pixels in.
            float chipLeft = (24.0f - size.x * 0.5f) / canvas.flyZoom;
            canvas.flyX = std::min(chip.x + chip.width * 0.5f, chip.x - chipLeft);
            canvas.flyY = (place->y0 + place->y1) * 0.5f;
            canvas.flyFrames = flyFrameCount;
        }
    }
    if (canvas.flyFrames > 0) {
        float t = 1.0f / (float) canvas.flyFrames;
        canvas.centreX += (canvas.flyX - canvas.centreX) * t;
        canvas.centreY += (canvas.flyY - canvas.centreY) * t;
        canvas.zoom *= std::pow(canvas.flyZoom / canvas.zoom, t);
        canvas.flyFrames--;
    }
    if (!canvas.frameRequested) {
        if (!canvas.fitRequested && !canvas.flyRequested && canvas.flyFrames == 0 && (canvas.panX != 0.0f || canvas.panY != 0.0f)) {
            canvas.centreX += canvas.panX / canvas.zoom;
            canvas.centreY += canvas.panY / canvas.zoom;
            canvas.panX = 0.0f;
            canvas.panY = 0.0f;
        }
        return;
    }
    canvas.frameRequested = false;
    const auto& graph = model.graph;
    auto id = canvas.frameNode;
    if (id == rootNode) {
        canvas.fitRequested = true;
        return;
    }
    const auto& node = graph.node(id);
    if (const auto* box = layout.findBox(id)) {
        frameRect(canvas, size, box->x, box->y, box->width, box->height, zoomFor(Detail::Files));
        return;
    }
    if (node.kind == NodeKind::File) {
        if (const auto* chip = layout.findChip(id)) {
            frameRect(canvas, size, chip->x - 260.0f, chip->y - 120.0f, chip->width + 520.0f, chip->height + 240.0f, 1.6f);
        }
        return;
    }
    if (isSymbol(node.kind)) {
        auto top = topLevelSymbol(graph, id);
        if (const auto* chip = layout.findChip(graph.fileOf(top))) {
            canvas.zoom = std::max(canvas.zoom, 1.6f);
            canvas.centreX = chip->x + chip->width * 0.5f;
            canvas.centreY = chip->y + chip->height * 0.5f;
        }
    }
}

auto CodeCanvas::hitTest(const CodeModel& model, float worldX, float worldY) const -> NodeId {
    const auto& layout = model.layout;
    LayoutRules rules;
    for (const auto& chip : layout.chips) {
        if (worldX < chip.x || worldX > chip.x + chip.width || worldY < chip.y || worldY > chip.y + chip.height) {
            continue;
        }
        float relative = worldY - chip.y - rules.chipHeader;
        if (relative >= 0.0f) {
            auto row = (size_t) (relative / rules.barRow);
            if (row < chip.bars.size()) {
                return chip.bars[row].symbol;
            }
        }
        return chip.file;
    }
    for (const auto& box : layout.boxes) {
        if (worldX >= box.x && worldX <= box.x + box.width && worldY >= box.y && worldY <= box.y + box.height) {
            return box.node;
        }
    }
    return rootNode;
}

auto CodeCanvas::updateMemberPanel(const CodeModel& model, const CanvasState& canvas) -> void {
    const auto& graph = model.graph;
    memberPanel = MemberPanel{};
    auto selected = canvas.selected;
    if (selected == rootNode || !isSymbol(graph.node(selected).kind) || detailFor(canvas.zoom) != Detail::Symbols) {
        return;
    }
    auto top = topLevelSymbol(graph, selected);
    std::vector<NodeId> members;
    for (auto child : graph.children(top)) {
        if (isSymbol(graph.node(child).kind)) {
            members.push_back(child);
        }
    }
    auto place = rowOf(graph, model.layout, top);
    if (members.empty() || !place) {
        return;
    }
    std::ranges::stable_sort(members, [&](NodeId a, NodeId b) {
        return graph.node(a).declaration.beginLine < graph.node(b).declaration.beginLine;
    });
    constexpr size_t mostRows = 40;
    LayoutRules rules;
    memberPanel.owner = top;
    memberPanel.ownerRow = place->unfolded;
    if (memberPanel.ownerRow) {
        memberPanel.rows.push_back(top);
    }
    // With changes, the members only the base had, each after the member it followed at the base (or first).
    std::vector<std::pair<NodeId, NodeId>> entries;
    for (auto member : members) {
        entries.emplace_back(member, rootNode);
    }
    if (marked != nullptr) {
        auto gone = marked->removedMembers.find(top);
        auto baseTop = marked->baseOf.find(top);
        if (gone != marked->removedMembers.end() && baseTop != marked->baseOf.end()) {
            const auto& base = marked->base->graph;
            std::vector<NodeId> siblings;
            for (auto child : base.children(baseTop->second)) {
                if (isSymbol(base.node(child).kind)) {
                    siblings.push_back(child);
                }
            }
            std::ranges::stable_sort(siblings, [&](NodeId a, NodeId b) {
                return base.node(a).declaration.beginLine < base.node(b).declaration.beginLine;
            });
            NodeId after = rootNode;
            for (auto sibling : siblings) {
                if (std::ranges::find(gone->second, sibling) == gone->second.end()) {
                    if (auto head = marked->headOf.find(sibling); head != marked->headOf.end()) {
                        after = head->second;
                    }
                    continue;
                }
                size_t at = 0;
                if (after != rootNode) {
                    auto it = std::ranges::find_if(entries, [after](const auto& entry) {
                        return entry.first == after;
                    });
                    at = it == entries.end() ? 0 : (size_t) (it - entries.begin()) + 1;
                }
                while (at < entries.size() && entries[at].first == rootNode) {
                    at++;
                }
                entries.insert(entries.begin() + (ptrdiff_t) at, std::pair{rootNode, sibling});
            }
        }
    }
    if (memberPanel.ownerRow) {
        memberPanel.removed.push_back(rootNode);
    }
    for (size_t i = 0; i < entries.size() && i < mostRows; i++) {
        memberPanel.rows.push_back(entries[i].first);
        memberPanel.removed.push_back(entries[i].second);
    }
    memberPanel.more = entries.size() > mostRows ? (uint32_t) (entries.size() - mostRows) : 0;
    memberPanel.x0 = place->x0 + 8.0f;
    memberPanel.x1 = place->x1 + 4.0f;
    memberPanel.y0 = memberPanel.ownerRow ? place->y0 - 2.0f : place->y1 + 3.0f;
    memberPanel.rowHeight = rules.barRow;
}

auto CodeCanvas::memberAt(float worldX, float worldY) const -> NodeId {
    if (memberPanel.owner == rootNode || worldX < memberPanel.x0 || worldX > memberPanel.x1 || worldY < memberPanel.y0 ||
        worldY > memberPanel.bottom()) {
        return rootNode;
    }
    auto row = (size_t) std::max(0.0f, (worldY - memberPanel.y0 - 2.0f) / memberPanel.rowHeight);
    // A removed member's row is the class's.
    return row < memberPanel.rows.size() && memberPanel.rows[row] != rootNode ? memberPanel.rows[row] : memberPanel.owner;
}

auto CodeCanvas::draw(const CodeModel* model, CanvasState& canvas, ImVec2 size, const ChangeSet* changes) -> void {
    auto start = std::chrono::steady_clock::now();
    marked = changes;
    auto& io = ImGui::GetIO();
    size.x = std::max(size.x, 64.0f);
    size.y = std::max(size.y, 64.0f);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();
    bool activated = ImGui::IsItemActivated();
    bool released = ImGui::IsItemDeactivated();
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(origin, origin + size, true);
    list->AddRectFilled(origin, origin + size, backgroundColor);
    canvas.viewportWidth = size.x;
    canvas.viewportHeight = size.y;
    canvas.frame++;
    canvas.frameMs = io.DeltaTime * 1000.0;

    if (model == nullptr) {
        const char* text = "Indexing the code...";
        auto textSize = ImGui::CalcTextSize(text);
        list->AddText(origin + (size - textSize) * 0.5f, dimTextColor, text);
        list->PopClipRect();
        return;
    }
    applyRequests(*model, canvas, size);
    const auto& graph = model->graph;
    const auto& layout = model->layout;
    LayoutRules rules;

    // The minimap's rectangle, bottom right; a press there moves the view while held.
    float miniWidth = 220.0f;
    float miniHeight = miniWidth * layout.worldHeight / std::max(layout.worldWidth, 1.0f);
    if (miniHeight > 180.0f) {
        miniHeight = 180.0f;
        miniWidth = miniHeight * layout.worldWidth / std::max(layout.worldHeight, 1.0f);
    }
    ImVec2 miniMin(origin.x + size.x - miniWidth - 12.0f, origin.y + size.y - miniHeight - 12.0f);
    ImVec2 miniMax = miniMin + ImVec2(miniWidth, miniHeight);
    auto inMinimap = [&](ImVec2 point) {
        return point.x >= miniMin.x && point.x <= miniMax.x && point.y >= miniMin.y && point.y <= miniMax.y;
    };

    // Input: wheel zooms about the cursor, a right-button drag pans, a click selects, a double-click frames or opens the code.
    CanvasView view{origin, size, canvas.centreX, canvas.centreY, canvas.zoom};
    if (hovered && io.MouseWheel != 0.0f) {
        canvas.flyFrames = 0;
        auto before = view.toWorld(io.MousePos);
        canvas.zoom = std::clamp(canvas.zoom * std::pow(1.15f, io.MouseWheel), 0.02f, 6.0f);
        canvas.centreX = before.x - (io.MousePos.x - origin.x - size.x * 0.5f) / canvas.zoom;
        canvas.centreY = before.y - (io.MousePos.y - origin.y - size.y * 0.5f) / canvas.zoom;
    }
    // The right button drags the view; the left selects, and moves the view while held on the minimap.
    if (activated) {
        dragging = false;
        panHeld = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        dragStart = io.MousePos;
        dragCentreX = canvas.centreX;
        dragCentreY = canvas.centreY;
        minimapHeld = !panHeld && inMinimap(io.MousePos);
    }
    if (active && minimapHeld) {
        float u = std::clamp((io.MousePos.x - miniMin.x) / miniWidth, 0.0f, 1.0f);
        float v = std::clamp((io.MousePos.y - miniMin.y) / miniHeight, 0.0f, 1.0f);
        canvas.centreX = u * layout.worldWidth;
        canvas.centreY = v * layout.worldHeight;
        dragging = true;
    } else if (active && !panHeld && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
        // A left press that moved is no click.
        dragging = true;
    } else if (active && panHeld && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 3.0f)) {
        dragging = true;
        canvas.flyFrames = 0;
        auto delta = io.MousePos - dragStart;
        canvas.centreX = dragCentreX - delta.x / canvas.zoom;
        canvas.centreY = dragCentreY - delta.y / canvas.zoom;
    }
    view = CanvasView{origin, size, canvas.centreX, canvas.centreY, canvas.zoom};
    // The member panel drawn last frame is over the chips: a click there picks a member.
    updateMemberPanel(*model, canvas);
    auto pick = [&](ImVec2 world) {
        auto member = memberAt(world.x, world.y);
        return member != rootNode ? member : hitTest(*model, world.x, world.y);
    };
    // A click on an edge drawn last frame opens it; a click anywhere else selects what is under it.
    bool onEdge = mouseEdge >= 0 && mouseEdge < (int32_t) canvas.drawnEdges.size();
    if (released && !panHeld && !dragging && !minimapHeld) {
        if (onEdge) {
            openEdge(*model, canvas, canvas.drawnEdges[(size_t) mouseEdge]);
        } else {
            auto world = view.toWorld(io.MousePos);
            canvas.selected = pick(world);
        }
    }
    if (hovered && !onEdge && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !inMinimap(io.MousePos)) {
        auto world = view.toWorld(io.MousePos);
        auto hit = pick(world);
        if (hit != rootNode) {
            openNode(*model, canvas, hit);
        }
    }
    // Keys while the canvas is focused: F fits, C opens the selection's code, Escape clears the selection.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_F)) {
            canvas.fitRequested = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_C) && canvas.selected != rootNode && isSymbol(graph.node(canvas.selected).kind)) {
            canvas.showCode(canvas.selected);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            canvas.selected = rootNode;
        }
    }

    auto detail = detailFor(canvas.zoom);
    float zoom = canvas.zoom;
    auto selected = canvas.selected;
    NodeId selectedOwner = selected != rootNode ? graph.ownerOf(selected) : rootNode;
    NodeId selectedFile = selected != rootNode ? graph.fileOf(selected) : rootNode;
    bool selectedIsBox = selected != rootNode && selected == selectedOwner;
    bool selectedIsFile = selected != rootNode && graph.node(selected).kind == NodeKind::File;
    bool selectedIsSymbol = selected != rootNode && isSymbol(graph.node(selected).kind);
    NodeId selectedTop = selectedIsSymbol ? topLevelSymbol(graph, selected) : rootNode;
    uint32_t visibleBoxes = 0;
    uint32_t visibleChips = 0;
    uint32_t visibleEdges = 0;

    canvas.drawnEdges.clear();
    edgeShapes.clear();
    auto addEdge = [&](DrawnEdge edge, EdgeShape shape) {
        canvas.drawnEdges.push_back(std::move(edge));
        edgeShapes.push_back(shape);
    };
    // The box a node is in, on screen.
    auto boxRectOf = [&](NodeId id) {
        const auto* box = layout.findBox(graph.ownerOf(id));
        return box != nullptr ? rectOf(view, box->x, box->y, box->width, box->height) : ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    };

    // Links between boxes, under everything. Those another path covers wait for a selection.
    for (const auto& edge : layout.edges) {
        bool touches = selectedIsBox && (edge.from == selected || edge.to == selected);
        if (touches) {
            continue;
        }
        if (!edge.drawnByDefault && !canvas.showCoveredLinks) {
            continue;
        }
        auto a = view.toScreen(edge.p0.x, edge.p0.y);
        auto b = view.toScreen(edge.p1.x, edge.p1.y);
        auto c = view.toScreen(edge.p2.x, edge.p2.y);
        auto d = view.toScreen(edge.p3.x, edge.p3.y);
        float minX = std::min({a.x, b.x, c.x, d.x});
        float maxX = std::max({a.x, b.x, c.x, d.x});
        float minY = std::min({a.y, b.y, c.y, d.y});
        float maxY = std::max({a.y, b.y, c.y, d.y});
        if (maxX < origin.x || minX > origin.x + size.x || maxY < origin.y || minY > origin.y + size.y) {
            continue;
        }
        float dim = selectedIsBox ? 0.35f : 1.0f;
        auto color = edge.headerOnly ? headerLinkColor : linkColor;
        auto faded = ImGui::ColorConvertFloat4ToU32(ImGui::ColorConvertU32ToFloat4(color) * ImVec4(1.0f, 1.0f, 1.0f, dim));
        list->AddBezierCubic(a, b, c, d, faded, 1.5f);
        visibleEdges++;
    }

    // Boxes, then their chips. A box whose header is too small on screen for its name gets a label above it, drawn after everything else.
    std::vector<uint32_t> labelled;
    for (uint32_t boxIndex = 0; boxIndex < layout.boxes.size(); boxIndex++) {
        const auto& box = layout.boxes[boxIndex];
        if (!view.visible(box.x, box.y, box.width, box.height)) {
            continue;
        }
        visibleBoxes++;
        const auto& node = graph.node(box.node);
        auto min = view.toScreen(box.x, box.y);
        auto max = view.toScreen(box.x + box.width, box.y + box.height);
        bool group = node.kind == NodeKind::HeaderGroup;
        list->AddRectFilled(min, max, boxColor, 6.0f * zoom);
        list->AddRect(min, max, group ? groupBorderColor : boxBorderColor, 6.0f * zoom, 0, box.node == selected ? 0.0f : 1.5f);
        auto boxChange = changes != nullptr ? changeOf(*changes, box.node) : Change::None;
        if (boxChange != Change::None) {
            list->AddRectFilled(min, ImVec2(max.x, min.y + std::max(3.0f, 6.0f * zoom)), changeColor(boxChange), 6.0f * zoom, ImDrawFlags_RoundCornersTop);
        }
        if (box.node == selected) {
            list->AddRect(min, max, accentColor, 6.0f * zoom, 0, 3.0f);
        } else if (box.node == selectedOwner) {
            list->AddRect(min, max, IM_COL32(0x70, 0xba, 0xfa, 0x80), 6.0f * zoom, 0, 1.5f);
        }
        ImVec4 clip(min.x, min.y, max.x, max.y);
        float titleSize = std::clamp(26.0f * zoom, 12.0f, 40.0f);
        std::string kind = group ? "headers" : node.targetKind == TargetKind::Program ? "program"
                                                                                      : "library";
        if (node.vendored) {
            kind += ", vendored";
        }
        if (rules.boxHeader * zoom < titleSize) {
            labelled.push_back(boxIndex);
        } else {
            drawText(list, titleSize, min + ImVec2(std::max(8.0f, 20.0f * zoom), std::max(4.0f, 12.0f * zoom)), titleColor, node.name, clip);
        }
        if (rules.boxHeader * zoom >= titleSize && max.y - min.y > titleSize * 2.6f) {
            float subSize = std::clamp(15.0f * zoom, 10.0f, 22.0f);
            auto files = graph.children(box.node).size();
            auto sub = std::format("{} · {} files · {} lines", kind, files, node.lines);
            drawText(list, subSize, min + ImVec2(std::max(8.0f, 20.0f * zoom), std::max(4.0f, 12.0f * zoom) + titleSize * 1.15f), dimTextColor, sub, clip);
        }

        for (auto chipIndex : box.chips) {
            const auto& chip = layout.chips[chipIndex];
            if (!view.visible(chip.x, chip.y, chip.width, chip.height)) {
                continue;
            }
            visibleChips++;
            const auto& file = graph.node(chip.file);
            auto cmin = view.toScreen(chip.x, chip.y);
            auto cmax = view.toScreen(chip.x + chip.width, chip.y + chip.height);
            list->AddRectFilled(cmin, cmax, file.vendored ? chipVendoredColor : chipColor, 3.0f * zoom);
            if (chip.fanIn > 0) {
                float edgeWidth = std::min(12.0f, 2.0f + 2.0f * std::log2(1.0f + (float) chip.fanIn));
                list->AddRectFilled(cmin, view.toScreen(chip.x + edgeWidth, chip.y + chip.height), fanInColor, 3.0f * zoom, ImDrawFlags_RoundCornersLeft);
            }
            if (chip.file == selectedFile) {
                list->AddRect(cmin, cmax, accentColor, 3.0f * zoom, 0, chip.file == selected ? 2.5f : 1.5f);
            }
            // A changed file: a stripe along its top in its change's colour. An unchanged one in a changed box is dimmed once drawn (an
            // unchanged box is dimmed whole).
            const auto* fileChange = changes != nullptr ? nodeChangeOf(*changes, chip.file) : nullptr;
            bool veil = changes != nullptr && boxChange != Change::None && fileChange == nullptr;
            if (fileChange != nullptr) {
                list->AddRectFilled(cmin, ImVec2(cmax.x, cmin.y + std::max(2.0f, 5.0f * zoom)), changeColor(fileChange->change), 3.0f * zoom, ImDrawFlags_RoundCornersTop);
            }
            if (cmax.x - cmin.x < 6.0f) {
                if (veil) {
                    list->AddRectFilled(cmin, cmax, unchangedVeil, 3.0f * zoom);
                }
                continue;
            }
            ImVec4 chipClip(cmin.x, cmin.y, cmax.x, cmax.y);
            if (detail == Detail::Targets) {
                float nameWidth = std::min(chip.width - 24.0f, 8.0f * (float) file.name.size());
                list->AddRectFilled(view.toScreen(chip.x + 10.0f, chip.y + 12.0f), view.toScreen(chip.x + 10.0f + nameWidth, chip.y + 21.0f), nameBarColor);
            } else {
                // Never smaller than reads: at the bottom of Files detail the name is larger than its world size, clipped to the chip.
                float nameSize = std::max(15.0f * zoom, 10.0f);
                drawText(list, nameSize, view.toScreen(chip.x + 12.0f, chip.y + 9.0f), titleColor, file.name, chipClip);
                std::string extensions;
                for (const auto& path : file.paths) {
                    auto dot = path.rfind('.');
                    extensions += dot == std::string::npos ? std::string() : path.substr(dot);
                    extensions += " ";
                }
                auto nameWidth = font()->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, file.name.c_str()).x;
                drawText(list, std::max(11.0f * zoom, 8.0f), view.toScreen(chip.x + 12.0f, chip.y + 11.0f) + ImVec2(nameWidth + 6.0f * zoom, 2.0f * zoom), dimTextColor, extensions, chipClip);
                // Its change, at its right end: the glyph and the line counts.
                if (fileChange != nullptr) {
                    float countSize = std::max(11.0f * zoom, 9.5f);
                    auto removedText = std::format("−{}", fileChange->linesRemoved);
                    auto addedText = std::format("{} +{}", changeGlyph(fileChange->change), fileChange->linesAdded);
                    float removedWidth = font()->CalcTextSizeA(countSize, FLT_MAX, 0.0f, removedText.c_str()).x;
                    float addedWidth = font()->CalcTextSizeA(countSize, FLT_MAX, 0.0f, (addedText + " ").c_str()).x;
                    auto right = view.toScreen(chip.x + chip.width - 8.0f, chip.y + 11.0f) + ImVec2(0.0f, 2.0f * zoom);
                    drawText(list, countSize, right - ImVec2(removedWidth, 0.0f), changeColor(Change::Removed), removedText, chipClip);
                    drawText(list, countSize, right - ImVec2(removedWidth + addedWidth, 0.0f), changeColor(fileChange->change == Change::Added ? Change::Added : Change::Changed), addedText, chipClip);
                }
            }
            for (size_t row = 0; row < chip.bars.size(); row++) {
                const auto& bar = chip.bars[row];
                auto rect = symbolRowRect(chip, rules, row);
                if (bar.symbol == selectedTop) {
                    list->AddRectFilled(view.toScreen(rect.x - 4.0f, rect.y - 2.0f), view.toScreen(rect.z + 4.0f, rect.w + 2.0f), selectionFill, 2.0f);
                }
                auto barChange = changes != nullptr ? changeOf(*changes, bar.symbol) : Change::None;
                if (detail == Detail::Symbols) {
                    const auto& symbol = graph.node(bar.symbol);
                    if (barChange != Change::None) {
                        list->AddRectFilled(view.toScreen(rect.x - 4.0f, rect.y - 1.0f), view.toScreen(rect.z + 4.0f, rect.w + 1.0f), changeColor(barChange, 0.16f), 2.0f);
                    }
                    list->AddRectFilled(view.toScreen(rect.x, rect.y + 2.0f), view.toScreen(rect.x + 8.0f, rect.y + 10.0f), kindColor(bar.kind), 1.5f);
                    // Names never smaller than 11 pixels: a bar row is 16 world units, so from zoom 0.8 up they fit in their row.
                    float nameSize = std::max(11.5f * zoom, 11.0f);
                    float rowHeight = rules.barRow * zoom;
                    auto namePos = view.toScreen(rect.x + 13.0f, rect.y) + ImVec2(0.0f, (rowHeight - nameSize) * 0.5f - 2.0f * zoom);
                    drawText(list, nameSize, namePos, textColor, symbol.name, chipClip);
                    auto lines = std::format("{}", symbol.lines);
                    float linesSize = std::max(10.0f * zoom, 9.5f);
                    auto linesWidth = font()->CalcTextSizeA(linesSize, FLT_MAX, 0.0f, lines.c_str()).x;
                    drawText(list, linesSize, view.toScreen(rect.z, rect.y) + ImVec2(-linesWidth, (rowHeight - linesSize) * 0.5f - 2.0f * zoom), dimTextColor, lines, chipClip);
                    if (barChange != Change::None) {
                        const char* glyph = changeGlyph(barChange);
                        auto glyphWidth = font()->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, glyph).x;
                        drawText(list, nameSize, view.toScreen(rect.z, rect.y) + ImVec2(-linesWidth - glyphWidth - 6.0f, (rowHeight - nameSize) * 0.5f - 2.0f * zoom), changeColor(barChange), glyph, chipClip);
                    }
                } else {
                    // Smaller than names: a changed symbol's bar takes its change's colour.
                    auto color = barChange != Change::None ? changeColor(barChange) : kindColor(bar.kind);
                    list->AddRectFilled(view.toScreen(rect.x, rect.y), view.toScreen(rect.x + bar.width, rect.w), color, 1.0f * zoom);
                }
            }
            if (chip.moreSymbols > 0 && detail != Detail::Targets) {
                auto rect = symbolRowRect(chip, rules, chip.bars.size());
                drawText(list, 10.5f * zoom, view.toScreen(rect.x, rect.y), dimTextColor, std::format("+{} more", chip.moreSymbols), chipClip);
            }
            if (veil) {
                list->AddRectFilled(cmin, cmax, unchangedVeil, 3.0f * zoom);
            }
        }
        if (changes != nullptr && boxChange == Change::None) {
            list->AddRectFilled(min, max, unchangedVeil, 6.0f * zoom);
        }
    }

    // The selection's edges, over everything.
    if (selectedIsBox) {
        for (const auto& edge : layout.edges) {
            if (edge.from != selected && edge.to != selected) {
                continue;
            }
            auto color = edge.from == selected ? accentColor : inColor;
            std::array<ImVec2, 4> points = {view.toScreen(edge.p0.x, edge.p0.y), view.toScreen(edge.p1.x, edge.p1.y), view.toScreen(edge.p2.x, edge.p2.y), view.toScreen(edge.p3.x, edge.p3.y)};
            list->AddBezierCubic(points[0], points[1], points[2], points[3], color, 2.5f);
            visibleEdges++;
            bool outgoing = edge.from == selected;
            auto other = outgoing ? edge.to : edge.from;
            auto home = boxRectOf(selected);
            addEdge(DrawnEdge{.kind = "link", .outgoing = outgoing, .near = selected, .far = other, .label = edgeLabel(*model, selected, other)},
                    EdgeShape{.points = points, .nearAtStart = outgoing, .nearBox = home, .nearEnd = home, .farEnd = boxRectOf(other), .color = color, .thickness = 2.5f});
        }
    }
    // Edges from the selection's chip to other chips, each with what a click on it does (`edgeFor`, by the far file).
    auto drawChipEdges = [&](const std::set<NodeId>& files, NodeId from, ImU32 color, bool outgoing, auto edgeFor) {
        const auto* fromChip = layout.findChip(from);
        if (fromChip == nullptr) {
            return;
        }
        auto fromRect = rectOf(view, fromChip->x, fromChip->y, fromChip->width, fromChip->height);
        for (auto file : files) {
            const auto* chip = layout.findChip(file);
            if (chip == nullptr || file == from) {
                continue;
            }
            std::array<ImVec2, 4> points;
            if (outgoing) {
                points = drawCurve(list, view, chipCentre(*fromChip), chipCentre(*chip), color, 2.0f);
            } else {
                points = drawCurve(list, view, chipCentre(*chip), chipCentre(*fromChip), color, 2.0f);
            }
            auto cmin = view.toScreen(chip->x, chip->y);
            auto cmax = view.toScreen(chip->x + chip->width, chip->y + chip->height);
            list->AddRect(cmin, cmax, color, 3.0f * zoom, 0, 1.5f);
            visibleEdges++;
            addEdge(edgeFor(file), EdgeShape{.points = points, .nearAtStart = outgoing, .nearBox = boxRectOf(from), .nearEnd = fromRect, .farEnd = ImVec4(cmin.x, cmin.y, cmax.x, cmax.y), .color = color, .thickness = 2.0f});
        }
    };
    if (selectedIsFile) {
        std::set<NodeId> outs;
        std::set<NodeId> ins;
        for (const auto* edge : graph.edgesOf(selected, EdgeKind::Includes, Direction::Out)) {
            outs.insert(edge->to);
        }
        for (const auto* edge : graph.edgesOf(selected, EdgeKind::Includes, Direction::In)) {
            ins.insert(edge->from);
        }
        auto include = [&](bool outgoing) {
            return [&, outgoing](NodeId file) {
                return DrawnEdge{.kind = "include", .outgoing = outgoing, .near = selected, .far = file, .label = edgeLabel(*model, selected, file)};
            };
        };
        drawChipEdges(outs, selected, accentColor, true, include(true));
        drawChipEdges(ins, selected, inColor, false, include(false));
    }
    // A followed function draws its calls; its references would draw the same chips again.
    bool following = selected != rootNode && (selected == canvas.flowFunction() || selected == canvas.follow);
    if (selectedIsSymbol && !following) {
        std::set<NodeId> outs;
        std::set<NodeId> ins;
        std::set<NodeId> bases;
        if (!graph.children(selected).empty()) {
            // A class stands for its members: their uses and users, those between them left out.
            for (const auto& edge : edgesWithMembers(graph, selected, EdgeKind::References, Direction::Out)) {
                outs.insert(graph.fileOf(edge.other));
            }
            for (const auto& edge : edgesWithMembers(graph, selected, EdgeKind::References, Direction::In)) {
                ins.insert(graph.fileOf(edge.other));
            }
        } else {
            for (const auto* edge : graph.edgesOf(selected, EdgeKind::References, Direction::Out)) {
                outs.insert(graph.fileOf(edge->to));
            }
            for (const auto* edge : graph.edgesOf(selected, EdgeKind::References, Direction::In)) {
                ins.insert(edge->site != rootNode ? edge->site : graph.fileOf(edge->from));
            }
        }
        std::map<NodeId, NodeId> baseIn;
        for (const auto* edge : graph.edgesOf(selected, EdgeKind::Inherits, Direction::Out)) {
            bases.insert(graph.fileOf(edge->to));
            baseIn.emplace(graph.fileOf(edge->to), edge->to);
        }
        if (referencesModel != model || referencesOf != selected) {
            referencesModel = model;
            referencesOf = selected;
            references.clear();
        }
        auto reference = [&](bool outgoing) {
            return [&, outgoing](NodeId file) {
                auto key = std::make_pair(file, outgoing);
                auto it = references.find(key);
                if (it == references.end()) {
                    it = references.emplace(key, referenceEdge(*model, selected, file, outgoing)).first;
                }
                return it->second;
            };
        };
        auto base = [&](NodeId file) {
            auto far = baseIn.at(file);
            return DrawnEdge{.kind = "base", .outgoing = true, .near = selected, .far = far, .label = edgeLabel(*model, selected, far)};
        };
        auto home = graph.fileOf(selected);
        drawChipEdges(outs, home, accentColor, true, reference(true));
        drawChipEdges(ins, home, inColor, false, reference(false));
        drawChipEdges(bases, home, inheritColor, true, base);
    }

    // The edges the change added to the selection, dashed in the added colour, and those it removed, dashed in the removed colour, each
    // with its glyph at the far end: a box's links, a file's includes, a symbol's references and bases. A removed edge whose far end is
    // gone draws to the file that end was in, when the file is still there.
    if (changes != nullptr && selected != rootNode && (selectedIsBox || selectedIsFile || selectedIsSymbol)) {
        const auto& base = changes->base->graph;
        auto headOfBase = [&](NodeId id) {
            auto it = changes->headOf.find(id);
            return it != changes->headOf.end() ? it->second : rootNode;
        };
        auto anchor = [&](NodeId id, ImVec2& out) {
            if (selectedIsBox) {
                for (const auto& box : layout.boxes) {
                    if (box.node == id) {
                        out = ImVec2(box.x + box.width * 0.5f, box.y + box.height * 0.5f);
                        return true;
                    }
                }
                return false;
            }
            const auto* chip = layout.findChip(graph.node(id).kind == NodeKind::File ? id : graph.fileOf(id));
            if (chip == nullptr) {
                return false;
            }
            out = chipCentre(*chip);
            return true;
        };
        std::vector<EdgeKind> kinds;
        if (selectedIsBox) {
            kinds = {EdgeKind::Links};
        } else if (selectedIsFile) {
            kinds = {EdgeKind::Includes};
        } else {
            kinds = {EdgeKind::References, EdgeKind::Inherits};
        }
        ImVec2 home;
        if (anchor(selected, home)) {
            std::set<std::tuple<float, float, int, int>> drawn;
            for (auto kind : kinds) {
                for (auto direction : {Direction::Out, Direction::In}) {
                    for (const auto* edge : edgeChangesOf(*changes, selected, kind, direction)) {
                        auto other = direction == Direction::Out ? edge->to : edge->from;
                        if (edge->change == Change::Removed) {
                            auto mapped = headOfBase(other);
                            if (mapped == rootNode && !selectedIsBox) {
                                mapped = headOfBase(base.fileOf(other));
                            }
                            other = mapped;
                        }
                        ImVec2 end;
                        if (other == rootNode || !anchor(other, end) || (end.x == home.x && end.y == home.y)) {
                            continue;
                        }
                        if (!drawn.insert({end.x, end.y, (int) edge->change, (int) direction}).second) {
                            continue;
                        }
                        auto color = changeColor(edge->change);
                        if (direction == Direction::Out) {
                            drawDashedCurve(list, view, home, end, color, 2.0f);
                        } else {
                            drawDashedCurve(list, view, end, home, color, 2.0f);
                        }
                        auto at = view.toScreen(end.x, end.y);
                        list->AddText(font(), 18.0f, at + ImVec2(6.0f, -22.0f), color, changeGlyph(edge->change));
                        visibleEdges++;
                    }
                }
            }
        }
    }

    // The flow and the threads, over the selection's edges.
    visibleEdges += flowLayer.drawFollow(*model, canvas, view, list, canvas.drawnEdges, edgeShapes);

    // The edge under the mouse, within 6 pixels and not over either end, or the one a command holds: drawn brighter and thicker, its far
    // end outlined. Its name and what a click does show by the mouse, after the labels.
    mouseEdge = -1;
    if (hovered && !dragging && !panHeld && !inMinimap(io.MousePos) && !edgeShapes.empty()) {
        // Over a symbol's row the mouse must be closer, so a row a line crosses can still be clicked.
        auto world = view.toWorld(io.MousePos);
        auto under = memberAt(world.x, world.y);
        if (under == rootNode) {
            under = hitTest(*model, world.x, world.y);
        }
        bool overRow = under != rootNode && isSymbol(graph.node(under).kind);
        float best = overRow ? 3.0f : 6.0f;
        for (size_t i = 0; i < edgeShapes.size(); i++) {
            float distance = distanceToEdge(edgeShapes[i], io.MousePos);
            if (distance < best) {
                best = distance;
                mouseEdge = (int32_t) i;
            }
        }
    }
    canvas.hoveredEdge = mouseEdge;
    if (canvas.hoveredEdge < 0 && canvas.heldEdge >= 0 && canvas.heldEdge < (int32_t) edgeShapes.size()) {
        canvas.hoveredEdge = canvas.heldEdge;
    }
    if (canvas.hoveredEdge >= 0) {
        const auto& shape = edgeShapes[(size_t) canvas.hoveredEdge];
        const auto& p = shape.points;
        auto bright = brighter(shape.color);
        list->AddBezierCubic(p[0], p[1], p[2], p[3], bright, shape.thickness + 2.5f);
        list->AddRect(ImVec2(shape.farEnd.x, shape.farEnd.y), ImVec2(shape.farEnd.z, shape.farEnd.w), bright, 3.0f, 0, 2.5f);
    }
    if (canvas.showThreads) {
        flowLayer.drawThreads(*model, canvas, view, list);
    }

    // The selected class's members, unfolded under its row, over the chips and the edges.
    updateMemberPanel(*model, canvas);
    canvas.unfoldedClass = memberPanel.owner;
    canvas.unfoldedMembers = (uint32_t) std::ranges::count_if(memberPanel.rows, [](NodeId id) {
                                 return id != rootNode;
                             }) -
                             (memberPanel.ownerRow ? 1u : 0u) + memberPanel.more;
    if (memberPanel.owner != rootNode) {
        const auto& panel = memberPanel;
        auto min = view.toScreen(panel.x0 - 4.0f, panel.y0);
        auto max = view.toScreen(panel.x1, panel.bottom());
        list->AddRectFilled(min, max, memberPanelColor, 3.0f * zoom);
        list->AddRect(min, max, accentColor, 3.0f * zoom, 0, 1.2f);
        ImVec4 clip(min.x, min.y, max.x, max.y);
        float nameSize = std::max(11.5f * zoom, 11.0f);
        float rowHeight = panel.rowHeight * zoom;
        for (size_t i = 0; i < panel.rows.size(); i++) {
            auto id = panel.rows[i];
            float y = panel.y0 + 2.0f + panel.rowHeight * (float) i;
            bool owner = panel.ownerRow && i == 0;
            float x = owner ? panel.x0 : panel.x0 + 8.0f;
            auto namePos = view.toScreen(x + 12.0f, y) + ImVec2(0.0f, (rowHeight - nameSize) * 0.5f);
            // A member only the base had: its name struck out in the removed colour, after its glyph.
            if (id == rootNode && changes != nullptr) {
                const auto& gone = changes->base->graph.node(panel.removed[i]);
                auto color = changeColor(Change::Removed);
                list->AddRectFilled(view.toScreen(x, y + 4.0f), view.toScreen(x + 7.0f, y + 11.0f), changeColor(Change::Removed, 0.35f), 1.5f);
                drawText(list, nameSize, namePos, color, gone.name, clip);
                float width = font()->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, gone.name.c_str()).x;
                float middle = namePos.y + nameSize * 0.55f;
                list->AddLine(ImVec2(namePos.x, middle), ImVec2(namePos.x + width, middle), color, 1.0f);
                const char* glyph = changeGlyph(Change::Removed);
                auto glyphWidth = font()->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, glyph).x;
                drawText(list, nameSize, view.toScreen(panel.x1 - 6.0f, y) + ImVec2(-glyphWidth, (rowHeight - nameSize) * 0.5f), color, glyph, clip);
                continue;
            }
            const auto& member = graph.node(id);
            auto memberChange = changes != nullptr ? changeOf(*changes, id) : Change::None;
            if (memberChange != Change::None) {
                list->AddRectFilled(view.toScreen(panel.x0 - 2.0f, y), view.toScreen(panel.x1 - 2.0f, y + panel.rowHeight), changeColor(memberChange, 0.16f), 2.0f);
            }
            if (id == selected) {
                list->AddRectFilled(view.toScreen(panel.x0 - 2.0f, y), view.toScreen(panel.x1 - 2.0f, y + panel.rowHeight), selectionFill, 2.0f);
            }
            list->AddRectFilled(view.toScreen(x, y + 4.0f), view.toScreen(x + 7.0f, y + 11.0f), kindColor(member.kind), 1.5f);
            drawText(list, nameSize, namePos, owner ? titleColor : textColor, member.name, clip);
            float linesWidth = 0.0f;
            if (member.lines > 1) {
                auto lines = std::format("{}", member.lines);
                float linesSize = std::max(10.0f * zoom, 9.5f);
                linesWidth = font()->CalcTextSizeA(linesSize, FLT_MAX, 0.0f, lines.c_str()).x;
                drawText(list, linesSize, view.toScreen(panel.x1 - 6.0f, y) + ImVec2(-linesWidth, (rowHeight - linesSize) * 0.5f), dimTextColor, lines, clip);
            }
            if (memberChange != Change::None) {
                const char* glyph = changeGlyph(memberChange);
                auto glyphWidth = font()->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, glyph).x;
                drawText(list, nameSize, view.toScreen(panel.x1 - 6.0f, y) + ImVec2(-linesWidth - glyphWidth - 6.0f, (rowHeight - nameSize) * 0.5f), changeColor(memberChange), glyph, clip);
            }
        }
        if (panel.more > 0) {
            float y = panel.y0 + 2.0f + panel.rowHeight * (float) panel.rows.size();
            drawText(list, std::max(10.5f * zoom, 10.0f), view.toScreen(panel.x0 + 8.0f, y), dimTextColor, std::format("+{} more members", panel.more), clip);
        }
    }

    // What the canvas draws over its top corners (the breadcrumb, the level of detail, the threads' legend), over the member panel. Box
    // labels stay out of it.
    std::vector<ImVec4> covered;
    if (canvas.showThreads) {
        auto legend = flowLayer.drawThreadLegend(*model, canvas, view, list);
        if (legend) {
            covered.push_back(*legend);
        }
    }

    // The breadcrumb, top left: project › owner › file › symbol.
    {
        std::vector<NodeId> trail;
        for (auto id = selected; id != rootNode; id = graph.node(id).parent) {
            trail.push_back(id);
        }
        std::string crumbs = "ngen";
        for (auto it = trail.rbegin(); it != trail.rend(); ++it) {
            crumbs += "  ›  ";
            crumbs += graph.node(*it).name;
        }
        auto textSize = ImGui::CalcTextSize(crumbs.c_str());
        list->AddRectFilled(origin + ImVec2(8.0f, 8.0f), origin + ImVec2(24.0f, 16.0f) + textSize, IM_COL32(0x1e, 0x22, 0x29, 0xe0), 4.0f);
        covered.emplace_back(origin.x + 8.0f, origin.y + 8.0f, origin.x + 24.0f + textSize.x, origin.y + 16.0f + textSize.y);
        list->AddText(origin + ImVec2(16.0f, 12.0f), textColor, crumbs.c_str());
        auto detailText = std::format("{} · {:.0f} %", detailName(detail), zoom * 100.0f);
        auto detailSize = ImGui::CalcTextSize(detailText.c_str());
        ImVec2 detailPos(origin.x + size.x - detailSize.x - 20.0f, origin.y + 12.0f);
        list->AddRectFilled(detailPos - ImVec2(8.0f, 4.0f), detailPos + detailSize + ImVec2(8.0f, 4.0f), IM_COL32(0x1e, 0x22, 0x29, 0xe0), 4.0f);
        covered.emplace_back(detailPos.x - 8.0f, detailPos.y - 4.0f, detailPos.x + detailSize.x + 8.0f, detailPos.y + detailSize.y + 4.0f);
        list->AddText(detailPos, textColor, detailText.c_str());
    }

    // Box labels, above their boxes: the selected box's first, then the larger boxes; one that would cover a drawn label, the breadcrumb, the
    // level of detail or the threads' legend is left out.
    {
        std::stable_sort(labelled.begin(), labelled.end(), [&](uint32_t a, uint32_t b) {
            const auto& boxA = layout.boxes[a];
            const auto& boxB = layout.boxes[b];
            if ((boxA.node == selected) != (boxB.node == selected)) {
                return boxA.node == selected;
            }
            return boxA.width * boxA.height > boxB.width * boxB.height;
        });
        std::vector<ImVec4> taken = covered;
        float labelSize = 13.0f;
        auto overlaps = [&](const ImVec4& rect) {
            for (const auto& other : taken) {
                if (rect.x < other.z && rect.z > other.x && rect.y < other.w && rect.w > other.y) {
                    return true;
                }
            }
            return false;
        };
        // Where each drawn edge leaves the box of its near end: a label naming its far end, after the selected box's own label and before
        // the other boxes'. One that would cover another label is left out; the hovered edge's goes first.
        bool exitLabelsPlaced = false;
        auto placeExitLabels = [&]() {
            exitLabelsPlaced = true;
            std::vector<size_t> order;
            for (size_t i = 0; i < edgeShapes.size(); i++) {
                order.push_back(i);
            }
            std::stable_partition(order.begin(), order.end(), [&](size_t i) {
                return (int32_t) i == canvas.hoveredEdge;
            });
            for (auto i : order) {
                auto& edge = canvas.drawnEdges[i];
                const auto& shape = edgeShapes[i];
                if (edge.label.empty() || shape.nearBox.z <= shape.nearBox.x) {
                    continue;
                }
                if (!exitPoint(shape, 14.0f)) {
                    continue;
                }
                edge.leaves = true;
                auto text = std::format("{} {}", edge.outgoing ? "to" : "from", edge.label);
                auto textSize = font()->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, text.c_str());
                // Just outside the box, or further along the line when that is taken, so labels of lines leaving side by side spread out.
                std::optional<ImVec4> placed;
                for (float margin : {14.0f, 40.0f, 70.0f, 105.0f, 145.0f}) {
                    auto exit = exitPoint(shape, margin);
                    if (!exit || !view.contains(*exit)) {
                        continue;
                    }
                    ImVec4 rect(exit->x - textSize.x * 0.5f - 4.0f, exit->y - textSize.y * 0.5f - 2.0f, exit->x + textSize.x * 0.5f + 4.0f, exit->y + textSize.y * 0.5f + 2.0f);
                    if (!overlaps(rect)) {
                        placed = rect;
                        break;
                    }
                }
                if (!placed) {
                    continue;
                }
                auto rect = *placed;
                taken.push_back(rect);
                edge.exitLabel = true;
                bool lit = (int32_t) i == canvas.hoveredEdge;
                list->AddRectFilled(ImVec2(rect.x, rect.y), ImVec2(rect.z, rect.w), IM_COL32(0x17, 0x1a, 0x21, 0xe8), 3.0f);
                list->AddRect(ImVec2(rect.x, rect.y), ImVec2(rect.z, rect.w), lit ? brighter(shape.color) : shape.color, 3.0f, 0, lit ? 1.5f : 1.0f);
                list->AddText(font(), 12.0f, ImVec2(rect.x + 4.0f, rect.y + 2.0f), lit ? IM_COL32_WHITE : titleColor, text.c_str());
            }
        };
        for (auto boxIndex : labelled) {
            const auto& box = layout.boxes[boxIndex];
            if (box.node != selected && !exitLabelsPlaced) {
                placeExitLabels();
            }
            const auto& node = graph.node(box.node);
            auto textSize = font()->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, node.name.c_str());
            auto min = view.toScreen(box.x, box.y);
            ImVec4 rect(min.x - 3.0f, min.y - textSize.y - 5.0f, min.x + textSize.x + 3.0f, min.y - 1.0f);
            // A label is wider than its box when zoomed out: one at the canvas's right edge moves left to stay on the canvas.
            float shift = std::min(0.0f, view.origin.x + view.size.x - 4.0f - rect.z);
            shift = std::max(shift, view.origin.x + 4.0f - rect.x);
            rect.x += shift;
            rect.z += shift;
            bool covers = false;
            for (const auto& other : taken) {
                if (rect.x < other.z && rect.z > other.x && rect.y < other.w && rect.w > other.y) {
                    covers = true;
                    break;
                }
            }
            if (covers) {
                continue;
            }
            taken.push_back(rect);
            list->AddRectFilled(ImVec2(rect.x, rect.y), ImVec2(rect.z, rect.w), IM_COL32(0x17, 0x1a, 0x21, 0xd0), 3.0f);
            ImU32 color = box.node == selected ? accentColor : titleColor;
            list->AddText(font(), labelSize, ImVec2(rect.x + 3.0f, rect.y + 2.0f), color, node.name.c_str());
        }
        if (!exitLabelsPlaced) {
            placeExitLabels();
        }
    }

    // The hovered edge's far end and what a click on it does, by the mouse (or, held by a command, where it leaves its box).
    if (canvas.hoveredEdge >= 0) {
        const auto& edge = canvas.drawnEdges[(size_t) canvas.hoveredEdge];
        const auto& shape = edgeShapes[(size_t) canvas.hoveredEdge];
        auto title = std::format("{} {}", edge.outgoing ? "to" : "from", edge.label);
        std::string action;
        if (edge.flowFunction != rootNode && edge.flowStep >= 0) {
            uint32_t number = 0;
            if (const auto* flow = model->flow.flowOf(edge.flowFunction)) {
                number = outlineOf(graph, *flow).numbers[(size_t) edge.flowStep];
            }
            action = std::format("click: the flow of {}, call {}", graph.node(edge.flowFunction).fullName, number);
        } else {
            action = std::format("click: go to {}", graph.node(edge.far).name);
        }
        ImVec2 at = io.MousePos + ImVec2(16.0f, 18.0f);
        if (canvas.hoveredEdge != mouseEdge) {
            at = exitPoint(shape, 14.0f).value_or(bezierAt(shape.points, 0.5f)) + ImVec2(12.0f, 14.0f);
        }
        auto titleSize = font()->CalcTextSizeA(13.0f, FLT_MAX, 0.0f, title.c_str());
        auto actionSize = font()->CalcTextSizeA(11.5f, FLT_MAX, 0.0f, action.c_str());
        ImVec2 boxSize(std::max(titleSize.x, actionSize.x) + 16.0f, titleSize.y + actionSize.y + 12.0f);
        at.x = std::min(at.x, origin.x + size.x - boxSize.x - 4.0f);
        at.y = std::min(at.y, origin.y + size.y - boxSize.y - 4.0f);
        list->AddRectFilled(at, at + boxSize, IM_COL32(0x1e, 0x22, 0x29, 0xf4), 4.0f);
        list->AddRect(at, at + boxSize, brighter(shape.color), 4.0f, 0, 1.2f);
        list->AddText(font(), 13.0f, at + ImVec2(8.0f, 5.0f), IM_COL32_WHITE, title.c_str());
        list->AddText(font(), 11.5f, at + ImVec2(8.0f, 7.0f + titleSize.y), dimTextColor, action.c_str());
    }

    // The minimap: every box, and the view's rectangle.
    {
        list->AddRectFilled(miniMin - ImVec2(4.0f, 4.0f), miniMax + ImVec2(4.0f, 4.0f), IM_COL32(0x1e, 0x22, 0x29, 0xf0), 4.0f);
        float scale = miniWidth / layout.worldWidth;
        for (const auto& box : layout.boxes) {
            auto color = box.node == selectedOwner ? accentColor : IM_COL32(0x46, 0x4e, 0x5f, 0xff);
            if (box.node != selectedOwner && changes != nullptr && changeOf(*changes, box.node) != Change::None) {
                color = changeColor(changeOf(*changes, box.node));
            }
            list->AddRectFilled(miniMin + ImVec2(box.x, box.y) * scale, miniMin + ImVec2(box.x + box.width, box.y + box.height) * scale, color);
        }
        auto topLeft = view.toWorld(origin);
        auto bottomRight = view.toWorld(origin + size);
        ImVec2 vmin(std::max(miniMin.x + topLeft.x * scale, miniMin.x), std::max(miniMin.y + topLeft.y * scale, miniMin.y));
        ImVec2 vmax(std::min(miniMin.x + bottomRight.x * scale, miniMax.x), std::min(miniMin.y + bottomRight.y * scale, miniMax.y));
        list->AddRect(vmin, vmax, accentColor, 0.0f, 0, 1.5f);
    }

    list->PopClipRect();
    canvas.visibleBoxes = visibleBoxes;
    canvas.visibleChips = visibleChips;
    canvas.visibleEdges = visibleEdges;
    canvas.drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
