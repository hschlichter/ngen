#define IMGUI_DEFINE_MATH_OPERATORS
#include "codewindow.h"

#include "flowlayer.h"
#include "flownav.h"
#include "selectionhistory.h"
#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <string_view>

namespace {

constexpr ImVec4 dimText(0.54f, 0.57f, 0.62f, 1.0f);
constexpr ImVec4 accent(0.44f, 0.73f, 0.98f, 1.0f);
constexpr ImVec4 incoming(0.91f, 0.77f, 0.41f, 1.0f);
constexpr size_t listLimit = 200;

auto kindLabel(const Node& node) -> std::string {
    if (node.kind == NodeKind::Target) {
        switch (node.targetKind) {
            case TargetKind::Program:
                return "program";
            case TargetKind::StaticLibrary:
                return "static library";
            case TargetKind::SharedLibrary:
                return "shared library";
            case TargetKind::None:
                break;
        }
        return "target";
    }
    if (node.kind == NodeKind::HeaderGroup) {
        return "header group";
    }
    return std::string(nodeKindName(node.kind));
}

// C++ keywords the drawer colours; enough to read by, not a lexer.
auto isKeyword(std::string_view word) -> bool {
    static const std::set<std::string_view> keywords = {
        "alignas",
        "alignof",
        "auto",
        "bool",
        "break",
        "case",
        "catch",
        "char",
        "class",
        "concept",
        "const",
        "consteval",
        "constexpr",
        "constinit",
        "continue",
        "co_await",
        "co_return",
        "co_yield",
        "decltype",
        "default",
        "delete",
        "do",
        "double",
        "else",
        "enum",
        "explicit",
        "export",
        "extern",
        "false",
        "float",
        "for",
        "friend",
        "if",
        "inline",
        "int",
        "long",
        "mutable",
        "namespace",
        "new",
        "noexcept",
        "nullptr",
        "operator",
        "private",
        "protected",
        "public",
        "requires",
        "return",
        "short",
        "signed",
        "sizeof",
        "static",
        "static_assert",
        "static_cast",
        "struct",
        "switch",
        "template",
        "this",
        "thread_local",
        "throw",
        "true",
        "try",
        "typedef",
        "typename",
        "union",
        "unsigned",
        "using",
        "virtual",
        "void",
        "volatile",
        "while",
        "uint8_t",
        "uint16_t",
        "uint32_t",
        "uint64_t",
        "int32_t",
        "int64_t",
        "size_t",
        "float",
        "override",
        "final",
    };
    return keywords.contains(word);
}

// One line of code in colour: comments, strings, preprocessor lines, keywords and numbers.
auto drawCodeLine(std::string_view line, ImU32 baseColor) -> void {
    auto* list = ImGui::GetWindowDrawList();
    auto* font = ImGui::GetFont();
    float size = ImGui::GetFontSize();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    auto emit = [&](std::string_view text, ImU32 color) {
        list->AddText(font, size, pos, color, text.data(), text.data() + text.size());
        pos.x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(), text.data() + text.size()).x;
    };
    const ImU32 commentColor = IM_COL32(0x7a, 0x86, 0x78, 0xff);
    const ImU32 stringColor = IM_COL32(0xb8, 0xc2, 0x7a, 0xff);
    const ImU32 keywordColor = IM_COL32(0xc5, 0xa5, 0xf5, 0xff);
    const ImU32 numberColor = IM_COL32(0xf0, 0xa3, 0x5e, 0xff);
    const ImU32 preprocessorColor = IM_COL32(0x7f, 0xd1, 0xb9, 0xff);
    auto first = line.find_first_not_of(" \t");
    if (first != std::string_view::npos && line[first] == '#') {
        emit(line, preprocessorColor);
        ImGui::Dummy(ImVec2(1.0f, size));
        return;
    }
    size_t i = 0;
    while (i < line.size()) {
        char c = line[i];
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            emit(line.substr(i), commentColor);
            break;
        }
        if (c == '"' || c == '\'') {
            size_t end = i + 1;
            while (end < line.size() && line[end] != c) {
                end += line[end] == '\\' ? 2 : 1;
            }
            end = std::min(end + 1, line.size());
            emit(line.substr(i, end - i), stringColor);
            i = end;
            continue;
        }
        if (std::isalpha((unsigned char) c) != 0 || c == '_') {
            size_t end = i;
            while (end < line.size() && (std::isalnum((unsigned char) line[end]) != 0 || line[end] == '_')) {
                end++;
            }
            auto word = line.substr(i, end - i);
            emit(word, isKeyword(word) ? keywordColor : baseColor);
            i = end;
            continue;
        }
        if (std::isdigit((unsigned char) c) != 0) {
            size_t end = i;
            while (end < line.size() && (std::isalnum((unsigned char) line[end]) != 0 || line[end] == '.' || line[end] == '\'')) {
                end++;
            }
            emit(line.substr(i, end - i), numberColor);
            i = end;
            continue;
        }
        size_t end = i + 1;
        while (end < line.size() && std::isalnum((unsigned char) line[end]) == 0 && line[end] != '_' && line[end] != '"' && line[end] != '\'' &&
               !(line[end] == '/' && end + 1 < line.size() && line[end + 1] == '/')) {
            end++;
        }
        emit(line.substr(i, end - i), baseColor);
        i = end;
    }
    ImGui::Dummy(ImVec2(1.0f, size));
}

} // namespace

auto CodeWindow::nodeRow(const CodeModel& model, CanvasState& canvas, NodeId id, const char* suffix) -> void {
    const auto& node = model.graph.node(id);
    ImGui::PushID((int) id);
    if (isSymbol(node.kind)) {
        auto pos = ImGui::GetCursorScreenPos();
        float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(pos + ImVec2(0.0f, h * 0.25f), pos + ImVec2(h * 0.5f, h * 0.75f), kindColor(node.kind), 2.0f);
        ImGui::Dummy(ImVec2(h * 0.5f, h));
        ImGui::SameLine();
    }
    auto label = suffix != nullptr && suffix[0] != 0 ? std::format("{}  {}", node.fullName, suffix) : node.fullName;
    if (ImGui::Selectable(label.c_str(), canvas.selected == id, ImGuiSelectableFlags_AllowDoubleClick)) {
        canvas.selected = id;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            openNode(model, canvas, id);
        }
    }
    ImGui::PopID();
}

auto CodeWindow::draw(CodeProject& project, CanvasState& canvas) -> void {
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoDocking;
    uistyle::beginWindow("ngen-code", nullptr, flags);
    const auto* model = project.model().get();

    drawToolbar(project, canvas);
    float statusHeight = ImGui::GetFrameHeightWithSpacing();
    ImVec2 dockSize(ImGui::GetContentRegionAvail().x, std::max(120.0f, ImGui::GetContentRegionAvail().y - statusHeight));
    auto dockspace = ImGui::GetID("##panes");
    if (!layoutBuilt || canvas.layoutResetRequested) {
        buildLayout(dockspace, dockSize, canvas);
    }
    dockClosedPanes(dockspace, canvas, model);
    // A pane closes by its tab's close button: the dock nodes have none of their own, nor the window menu.
    ImGui::DockSpace(dockspace, dockSize, ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton);
    drawStatus(project, canvas);
    ImGui::End();

    canvas.panesDrawn.clear();
    auto paneFlags = ImGuiWindowFlags_NoCollapse;
    if (canvas.outlineOpen) {
        if (beginPane("Outline", &canvas.outlineOpen, paneFlags, canvas)) {
            if (uistyle::beginPanel("##outline") && model != nullptr) {
                drawOutline(*model, canvas);
            }
            uistyle::endPanel();
        }
        ImGui::End();
    }
    // The canvas has no close button: the panes are around it. It fills its window, drawing its own background.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    bool canvasShown = beginPane("Canvas", nullptr, paneFlags | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse, canvas);
    ImGui::PopStyleVar();
    if (canvasShown) {
        canvasView.draw(model, canvas, ImGui::GetContentRegionAvail());
    }
    ImGui::End();
    if (!canvas.flowColumns.empty() && model != nullptr) {
        bool open = true;
        if (beginPane("Flow", &open, paneFlags | ImGuiWindowFlags_NoScrollbar, canvas)) {
            if (uistyle::beginPanel("##flowpane", ImVec2(0.0f, 0.0f), ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                flowPane.draw(*model, canvas);
            }
            uistyle::endPanel();
        }
        ImGui::End();
        if (!open) {
            closeFlow(canvas);
        }
    }
    if (canvas.drawerOpen && model != nullptr) {
        if (beginPane("Code", &canvas.drawerOpen, paneFlags | ImGuiWindowFlags_NoScrollbar, canvas)) {
            drawDrawer(*model, canvas);
        }
        ImGui::End();
    }
    if (canvas.inspectorOpen) {
        if (beginPane("Inspector", &canvas.inspectorOpen, paneFlags, canvas)) {
            if (uistyle::beginPanel("##inspector") && model != nullptr) {
                drawInspector(*model, canvas);
            }
            uistyle::endPanel();
        }
        ImGui::End();
    }
}

auto CodeWindow::beginPane(const char* name, bool* open, ImGuiWindowFlags flags, CanvasState& canvas) -> bool {
    bool shown = uistyle::beginWindow(name, open, flags);
    auto size = ImGui::GetWindowSize();
    bool docked = ImGui::IsWindowDocked();
    canvas.panesDrawn.push_back(CanvasState::PaneDrawn{.name = name, .docked = docked, .width = size.x, .height = size.y});
    paneDocked[name] = docked;
    return shown;
}

// The layout the window starts with: the outline on the left, the inspector on the right, the canvas between them. The flow pane and
// the code drawer dock under the canvas when they open (dockClosedPanes).
auto CodeWindow::buildLayout(ImGuiID dockspace, ImVec2 size, CanvasState& canvas) -> void {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    ImGuiID left = 0;
    ImGuiID rest = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 250.0f / size.x, &left, &rest);
    ImGuiID right = 0;
    ImGuiID centre = 0;
    ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 340.0f / std::max(1.0f, size.x - 250.0f), &right, &centre);
    ImGui::DockBuilderDockWindow("Outline", left);
    ImGui::DockBuilderDockWindow("Canvas", centre);
    ImGui::DockBuilderDockWindow("Inspector", right);
    ImGui::DockBuilderFinish(dockspace);
    canvas.outlineOpen = true;
    canvas.inspectorOpen = true;
    canvas.layoutResetRequested = false;
    // Every pane docks where it starts when it next opens.
    paneDocked.clear();
    paneShown.clear();
    layoutBuilt = true;
}

// ImGui drops a dock node whose only window closes, and a window that opens again with no node floats. A pane that was docked when it
// closed docks again where it starts: the outline and the inspector at the dockspace's left and right, the flow pane and the code drawer
// under the canvas, the flow pane above the drawer. One that floated when it closed floats again.
auto CodeWindow::dockClosedPanes(ImGuiID dockspace, CanvasState& canvas, const CodeModel* model) -> void {
    struct Pane {
        const char* name;
        bool open;
    };
    std::array<Pane, 4> panes{{
        {"Outline", canvas.outlineOpen},
        {"Inspector", canvas.inspectorOpen},
        {"Flow", !canvas.flowColumns.empty() && model != nullptr},
        {"Code", canvas.drawerOpen && model != nullptr},
    }};
    auto* root = ImGui::DockBuilderGetNode(dockspace);
    if (root == nullptr) {
        return;
    }
    for (const auto& pane : panes) {
        bool wasShown = paneShown[pane.name];
        paneShown[pane.name] = pane.open;
        if (!pane.open || wasShown) {
            continue;
        }
        auto docked = paneDocked.find(pane.name);
        if (docked != paneDocked.end() && !docked->second) {
            continue;
        }
        const auto* window = ImGui::FindWindowByName(pane.name);
        if (window != nullptr && window->DockId != 0) {
            const auto* node = ImGui::DockBuilderGetNode(window->DockId);
            if (node != nullptr && !node->IsSplitNode() && node->Windows.Size > 0) {
                continue;
            }
        }
        std::string_view name = pane.name;
        ImGuiID target = dockspace;
        ImGuiDir direction = ImGuiDir_Down;
        float extent = 0.0f;
        float space = 0.0f;
        if (name == "Outline" || name == "Inspector") {
            direction = name == "Outline" ? ImGuiDir_Left : ImGuiDir_Right;
            extent = name == "Outline" ? 250.0f : 340.0f;
            space = root->Size.x;
        } else {
            // Under the canvas. The drawer goes under the flow pane when that is docked, splitting the node that holds the canvas and
            // the flow pane, so it takes its height from both.
            const auto* canvasWindow = ImGui::FindWindowByName("Canvas");
            if (canvasWindow == nullptr || canvasWindow->DockNode == nullptr) {
                continue;
            }
            const ImGuiDockNode* anchor = canvasWindow->DockNode;
            if (name == "Code" && !canvas.flowColumns.empty()) {
                if (const auto* flow = ImGui::FindWindowByName("Flow"); flow != nullptr && flow->DockNode != nullptr) {
                    anchor = flow->DockNode;
                    if (anchor->ParentNode != nullptr && anchor->ParentNode->SplitAxis == ImGuiAxis_Y) {
                        anchor = anchor->ParentNode;
                    }
                }
            }
            target = anchor->ID;
            extent = name == "Code" ? canvas.drawerHeight : canvas.flowPaneHeight;
            space = anchor->Size.y;
        }
        if (space <= 0.0f) {
            continue;
        }
        ImGuiID at = 0;
        ImGui::DockBuilderSplitNode(target, direction, std::clamp(extent / space, 0.15f, 0.6f), &at, nullptr);
        ImGui::DockBuilderDockWindow(pane.name, at);
        ImGui::DockBuilderFinish(dockspace);
    }
}

auto CodeWindow::drawToolbar(CodeProject& project, CanvasState& canvas) -> void {
    const auto* model = project.model().get();
    // Back and forward through the selections: the arrows, the mouse's back and forward buttons, Alt+Left and Alt+Right.
    if (model != nullptr) {
        auto back = backNode(canvas);
        auto forward = forwardNode(canvas);
        ImGui::BeginDisabled(back == rootNode);
        bool goingBack = ImGui::ArrowButton("##back", ImGuiDir_Left);
        ImGui::EndDisabled();
        if (back != rootNode && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Back to %s (Alt+Left)", model->graph.node(back).fullName.c_str());
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(forward == rootNode);
        bool goingForward = ImGui::ArrowButton("##forward", ImGuiDir_Right);
        ImGui::EndDisabled();
        if (forward != rootNode && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Forward to %s (Alt+Right)", model->graph.node(forward).fullName.c_str());
        }
        auto& io = ImGui::GetIO();
        bool typing = io.WantTextInput;
        goingBack = goingBack || ImGui::IsMouseClicked(3) || (!typing && io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow));
        goingForward = goingForward || ImGui::IsMouseClicked(4) || (!typing && io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow));
        if (goingBack) {
            goBack(*model, canvas);
        } else if (goingForward) {
            goForward(*model, canvas);
        }
        ImGui::SameLine();
    }
    std::array<char, 256> buffer{};
    std::strncpy(buffer.data(), findText.c_str(), buffer.size() - 1);
    ImGui::SetNextItemWidth(320.0f);
    if (ImGui::InputTextWithHint("##find", "Find a target, file or symbol", buffer.data(), buffer.size())) {
        findText = buffer.data();
        findResults.clear();
        if (model != nullptr && !findText.empty()) {
            findResults = model->graph.search(findText, 60);
        }
    }
    if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter) && !findResults.empty()) {
        canvas.selected = findResults.front();
        canvas.frameRequested = true;
        canvas.frameNode = findResults.front();
    }
    ImGui::SameLine();
    auto current = detailFor(canvas.zoom);
    for (auto detail : {Detail::Targets, Detail::Files, Detail::Symbols}) {
        ImGui::SameLine();
        bool on = current == detail;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        auto label = std::string(detailName(detail));
        label[0] = (char) std::toupper((unsigned char) label[0]);
        if (ImGui::Button(label.c_str())) {
            canvas.zoom = zoomFor(detail);
            canvas.fitRequested = false;
            if (detail == Detail::Targets) {
                canvas.fitRequested = true;
            }
        }
        if (on) {
            ImGui::PopStyleColor();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Fit all")) {
        canvas.fitRequested = true;
    }
    ImGui::SameLine();
    uistyle::checkbox("All links", &canvas.showCoveredLinks);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Also draw links another path already covers (hidden until a target is selected)");
    }
    ImGui::SameLine();
    uistyle::checkbox("Threads", &canvas.showThreads);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Paint the code by the threads that run it: the selected function's program, or the one with most threads");
    }
    // Follow and the flow pane work on a function with steps: the selection, or the one followed.
    bool hasFlow = model != nullptr && canvas.selected != rootNode && model->flow.flowOf(canvas.selected) != nullptr;
    ImGui::SameLine();
    if (canvas.follow != rootNode) {
        if (ImGui::Button("Unfollow")) {
            canvas.follow = rootNode;
        }
    } else {
        ImGui::BeginDisabled(!hasFlow);
        if (ImGui::Button("Follow")) {
            canvas.follow = canvas.selected;
        }
        ImGui::EndDisabled();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Draw the selected function's calls as edges to where they land");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasFlow);
    if (ImGui::Button("Open flow")) {
        openFlow(*model, canvas, canvas.selected);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Open the selected function's steps under the canvas (or double-click it)");
    }
    ImGui::SameLine();
    // The panes: show or hide them, or put them all back where they start.
    if (ImGui::Button("View")) {
        ImGui::OpenPopup("##view");
    }
    if (ImGui::BeginPopup("##view")) {
        ImGui::MenuItem("Outline", nullptr, &canvas.outlineOpen);
        ImGui::MenuItem("Inspector", nullptr, &canvas.inspectorOpen);
        bool flowOpen = !canvas.flowColumns.empty();
        if (ImGui::MenuItem("Flow", nullptr, flowOpen, flowOpen || hasFlow)) {
            if (flowOpen) {
                closeFlow(canvas);
            } else {
                openFlow(*model, canvas, canvas.selected);
            }
        }
        bool canShowCode = model != nullptr && canvas.selected != rootNode && isSymbol(model->graph.node(canvas.selected).kind);
        if (ImGui::MenuItem("Code", "C", canvas.drawerOpen, canvas.drawerOpen || canShowCode)) {
            if (canvas.drawerOpen) {
                canvas.drawerOpen = false;
            } else {
                canvas.showCode(canvas.selected);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Reset layout")) {
            canvas.layoutResetRequested = true;
        }
        ImGui::EndPopup();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Show or hide the panes; drag a pane by its tab to dock it elsewhere");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(project.indexing());
    if (ImGui::Button("Reindex")) {
        project.reindex();
    }
    ImGui::EndDisabled();
    if (project.indexing()) {
        ImGui::SameLine();
        float fraction = project.unitsTotal() > 0 ? (float) project.unitsDone() / (float) project.unitsTotal() : 0.0f;
        auto text = std::format("indexing {} / {} units", project.unitsDone(), project.unitsTotal());
        ImGui::ProgressBar(fraction, ImVec2(260.0f, 0.0f), text.c_str());
    }
    if (!project.lastError().empty()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", project.lastError().c_str());
    }
}

auto CodeWindow::drawOutline(const CodeModel& model, CanvasState& canvas) -> void {
    const auto& graph = model.graph;
    if (!findText.empty()) {
        ImGui::TextColored(accent, "FIND");
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%zu results", findResults.size());
        for (auto id : findResults) {
            nodeRow(model, canvas, id, kindLabel(graph.node(id)).c_str());
        }
        ImGui::Separator();
    }
    ImGui::TextColored(accent, "TARGETS BY ROW");
    std::map<uint32_t, std::vector<const LayoutBox*>> rows;
    for (const auto& box : model.layout.boxes) {
        rows[box.row].push_back(&box);
    }
    for (auto& [row, boxes] : rows) {
        std::ranges::sort(boxes, [](const LayoutBox* a, const LayoutBox* b) {
            return a->x < b->x;
        });
        ImGui::TextColored(dimText, "Row %u", row + 1);
        ImGui::Indent(8.0f);
        for (const auto* box : boxes) {
            nodeRow(model, canvas, box->node, nullptr);
        }
        ImGui::Unindent(8.0f);
    }
    ImGui::Spacing();
    ImGui::TextColored(accent, "ENCODING");
    for (auto kind : {NodeKind::Class, NodeKind::Struct, NodeKind::Union, NodeKind::Enum, NodeKind::Function}) {
        auto pos = ImGui::GetCursorScreenPos();
        float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(pos + ImVec2(0.0f, h * 0.3f), pos + ImVec2(28.0f, h * 0.7f), kindColor(kind), 2.0f);
        ImGui::Dummy(ImVec2(32.0f, h));
        ImGui::SameLine();
        ImGui::TextUnformatted(std::string(nodeKindName(kind)).c_str());
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(dimText, "Box: a target or a header group. Chip: a file (header and source). Bar: a type or function; its length "
                                "grows with its lines. A thick left edge: many files include it. Rows: link layers, programs on top.");
    ImGui::TextColored(dimText, "Drag to pan, wheel to zoom, click to select, double-click to zoom in or open the code; on a function, its flow. F fits "
                                "all. In a flow: Enter steps in, Backspace steps back, Up and Down move through the steps.");
    ImGui::PopTextWrapPos();
}

auto CodeWindow::drawInspector(const CodeModel& model, CanvasState& canvas) -> void {
    const auto& graph = model.graph;
    const auto& stats = model.stats;
    if (canvas.selected == rootNode) {
        ImGui::TextColored(accent, "THE INDEX");
        if (uistyle::beginProperties("##index")) {
            uistyle::property("Variant");
            ImGui::TextUnformatted(stats.variant.c_str());
            uistyle::property("Front end");
            ImGui::TextUnformatted(stats.libclang.c_str());
            uistyle::property("Targets");
            ImGui::Text("%u (%u vendored)", stats.targets, stats.vendoredTargets);
            uistyle::property("Header groups");
            ImGui::Text("%u", stats.headerGroups);
            uistyle::property("Files");
            ImGui::Text("%u", stats.files);
            uistyle::property("Symbols");
            ImGui::Text("%u", stats.symbols);
            uistyle::property("Links");
            ImGui::Text("%u (%u drawn)", stats.links, stats.edgesDrawnByDefault);
            uistyle::property("Includes");
            ImGui::Text("%u", stats.includes);
            uistyle::property("References");
            ImGui::Text("%u", stats.references);
            uistyle::property("Inherits");
            ImGui::Text("%u", stats.inherits);
            uistyle::property("Units");
            ImGui::Text("%u, %u with errors", stats.units, stats.unitsWithErrors);
            uistyle::property("Index cache");
            if (stats.cacheFolder.empty()) {
                ImGui::TextUnformatted("off");
            } else {
                ImGui::Text("%u from the cache, %u parsed", stats.unitsFromCache, stats.unitsParsed);
            }
            uistyle::property("Unit time");
            ImGui::Text("%.1f s (%.1f s of work)", stats.parseMs / 1000.0, stats.parseCpuMs / 1000.0);
            uistyle::property("Import, merge");
            ImGui::Text("%.0f ms, %.0f ms", stats.importMs, stats.mergeMs);
            uistyle::property("Layout");
            ImGui::Text("%.0f ms, %u rows", stats.layoutMs, stats.rows);
            uistyle::endProperties();
        }
        for (const auto& failure : stats.failures) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s: %s", failure.source.c_str(), failure.firstError.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(dimText, "Select a box, a file or a symbol on the canvas. Its edges draw across the canvas: out in blue, in in yellow.");
        ImGui::PopTextWrapPos();
        return;
    }

    auto id = canvas.selected;
    const auto& node = graph.node(id);
    ImGui::TextColored(accent, "%s", kindLabel(node).c_str());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.25f);
    ImGui::TextUnformatted(node.fullName.c_str());
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    if (ImGui::Button("Frame")) {
        canvas.frameRequested = true;
        canvas.frameNode = id;
    }
    if (isSymbol(node.kind) || node.kind == NodeKind::File) {
        ImGui::SameLine();
        if (ImGui::Button("Show code")) {
            canvas.showCode(id);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        canvas.selected = rootNode;
        return;
    }

    if (uistyle::beginProperties("##node")) {
        if (node.parent != rootNode) {
            uistyle::property("In");
            ImGui::TextUnformatted(graph.node(node.parent).fullName.c_str());
        }
        for (const auto& path : node.paths) {
            uistyle::property("Path");
            ImGui::TextUnformatted(path.c_str());
        }
        if (isSymbol(node.kind)) {
            uistyle::property("Declared");
            ImGui::Text("%s:%u", node.declaration.path.c_str(), node.declaration.beginLine);
            if (node.definition.path != node.declaration.path || node.definition.beginLine != node.declaration.beginLine) {
                uistyle::property("Defined");
                ImGui::Text("%s:%u", node.definition.path.c_str(), node.definition.beginLine);
            }
        }
        uistyle::property("Lines");
        ImGui::Text("%u", node.lines);
        if (node.vendored) {
            uistyle::property("Vendored");
            ImGui::TextUnformatted("yes: files only, symbols not indexed");
        }
        if (node.kind == NodeKind::Target) {
            for (const auto& target : model.build.targets) {
                if (target.name == node.name) {
                    uistyle::property("Sources");
                    ImGui::Text("%zu", target.sources.size());
                    for (const auto& [resolved, alias] : target.linkAliases) {
                        uistyle::property("Alias");
                        ImGui::Text("%s -> %s", alias.c_str(), resolved.c_str());
                    }
                }
            }
        }
        uistyle::endProperties();
    }

    auto section = [&](const char* title, const std::vector<NodeId>& ids, const ImVec4& color, const std::map<NodeId, std::string>& suffixes) {
        if (ids.empty()) {
            return;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        bool open = ImGui::CollapsingHeader(std::format("{} · {}###{}", title, ids.size(), title).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::PopStyleColor();
        if (!open) {
            return;
        }
        for (size_t i = 0; i < ids.size() && i < listLimit; i++) {
            auto it = suffixes.find(ids[i]);
            nodeRow(model, canvas, ids[i], it != suffixes.end() ? it->second.c_str() : nullptr);
        }
        if (ids.size() > listLimit) {
            ImGui::TextColored(dimText, "+%zu more", ids.size() - listLimit);
        }
    };
    auto collect = [&](EdgeKind kind, Direction direction) {
        std::vector<NodeId> ids;
        std::set<NodeId> seen;
        for (const auto* edge : graph.edgesOf(id, kind, direction)) {
            auto other = direction == Direction::Out ? edge->to : edge->from;
            if (seen.insert(other).second) {
                ids.push_back(other);
            }
        }
        std::ranges::sort(ids, [&](NodeId a, NodeId b) {
            return graph.node(a).fullName < graph.node(b).fullName;
        });
        return ids;
    };
    std::map<NodeId, std::string> none;

    if (node.kind == NodeKind::Target || node.kind == NodeKind::HeaderGroup) {
        section("LINKS", collect(EdgeKind::Links, Direction::Out), accent, none);
        section("LINKED BY", collect(EdgeKind::Links, Direction::In), incoming, none);
        std::vector<NodeId> groups;
        std::vector<NodeId> includers;
        for (const auto& edge : model.layout.edges) {
            if (edge.headerOnly && edge.from == id) {
                groups.push_back(edge.to);
            }
            if (edge.headerOnly && edge.to == id) {
                includers.push_back(edge.from);
            }
        }
        section("INCLUDES HEADERS OF", groups, accent, none);
        section("HEADERS INCLUDED BY", includers, incoming, none);
        drawProgramThreads(model, canvas, id);
        std::vector<NodeId> files(graph.children(id).begin(), graph.children(id).end());
        section("FILES", files, ImGui::GetStyleColorVec4(ImGuiCol_Text), none);
    } else if (node.kind == NodeKind::File) {
        section("INCLUDES", collect(EdgeKind::Includes, Direction::Out), accent, none);
        section("INCLUDED BY", collect(EdgeKind::Includes, Direction::In), incoming, none);
        std::vector<NodeId> symbols(graph.children(id).begin(), graph.children(id).end());
        section("SYMBOLS", symbols, ImGui::GetStyleColorVec4(ImGuiCol_Text), none);
    } else {
        drawFlowSections(model, canvas, id);
        std::vector<NodeId> members(graph.children(id).begin(), graph.children(id).end());
        section("MEMBERS", members, ImGui::GetStyleColorVec4(ImGuiCol_Text), none);
        section("BASES", collect(EdgeKind::Inherits, Direction::Out), ImVec4(0.77f, 0.65f, 0.96f, 1.0f), none);
        section("DERIVED", collect(EdgeKind::Inherits, Direction::In), ImVec4(0.77f, 0.65f, 0.96f, 1.0f), none);
        // A class stands for its members: what they use and who uses them, each with the members it goes through. Uses between its own
        // members are left out.
        if (!graph.children(id).empty()) {
            auto rolled = [&](Direction direction) {
                std::vector<NodeId> ids;
                std::map<NodeId, std::string> via;
                for (const auto& edge : edgesWithMembers(graph, id, EdgeKind::References, direction)) {
                    ids.push_back(edge.other);
                    std::string text;
                    for (size_t i = 0; i < edge.via.size() && i < 3; i++) {
                        text += (text.empty() ? "via " : ", ") + (edge.via[i] == id ? std::string("itself") : graph.node(edge.via[i]).name);
                    }
                    if (edge.via.size() > 3) {
                        text += std::format(" +{}", edge.via.size() - 3);
                    }
                    via[edge.other] = text;
                }
                return std::pair{ids, via};
            };
            auto [uses, usesVia] = rolled(Direction::Out);
            auto [users, usersVia] = rolled(Direction::In);
            ImGui::TextColored(dimText, "With its members: what they use and who uses them.");
            section("USES", uses, accent, usesVia);
            section("USED BY", users, incoming, usersVia);
            return;
        }
        section("USES", collect(EdgeKind::References, Direction::Out), accent, none);
        // Who uses it, with the files the uses are written in.
        std::map<NodeId, std::set<std::string>> sites;
        std::set<NodeId> siteFiles;
        for (const auto* edge : graph.edgesOf(id, EdgeKind::References, Direction::In)) {
            auto file = edge->site != rootNode ? edge->site : graph.fileOf(edge->from);
            sites[edge->from].insert(graph.node(file).name);
            siteFiles.insert(file);
        }
        std::map<NodeId, std::string> suffixes;
        for (const auto& [from, files] : sites) {
            std::string text;
            for (const auto& file : files) {
                text += text.empty() ? "in " : ", ";
                text += file;
            }
            suffixes[from] = text;
        }
        auto users = collect(EdgeKind::References, Direction::In);
        if (!users.empty()) {
            ImGui::TextColored(dimText, "Used in %zu files", siteFiles.size());
        }
        section("USED BY", users, incoming, suffixes);
    }
}

auto CodeWindow::drawProgramThreads(const CodeModel& model, CanvasState& canvas, NodeId id) -> void {
    const auto& graph = model.graph;
    const auto* program = model.flow.programOf(id);
    if (program == nullptr) {
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    bool open = ImGui::CollapsingHeader(std::format("THREADS · {}###THREADS", program->threads.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::PopStyleColor();
    if (open) {
        if (ImGui::SmallButton(canvas.showThreads && canvas.threadsProgram == id ? "Hide on the canvas" : "Show on the canvas")) {
            bool shown = canvas.showThreads && canvas.threadsProgram == id;
            canvas.showThreads = !shown;
            canvas.threadsProgram = id;
        }
        for (uint32_t t = 0; t < program->threads.size(); t++) {
            const auto& thread = program->threads[t];
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(threadColor(t)), "%s", thread.name.c_str());
            ImGui::SameLine();
            ImGui::TextColored(dimText, "%zu functions, entry", thread.reached.size());
            ImGui::SameLine();
            nodeRow(model, canvas, thread.entry, nullptr);
        }
    }
    size_t shared = 0;
    for (const auto& handOff : program->handOffs) {
        shared += handOff.shared ? 1 : 0;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, incoming);
    open = ImGui::CollapsingHeader(std::format("HAND-OFFS · {}###PROGRAMHANDOFFS", program->handOffs.size() - shared).c_str());
    ImGui::PopStyleColor();
    if (!open) {
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    for (const auto& handOff : program->handOffs) {
        if (handOff.shared) {
            continue;
        }
        std::string members;
        for (auto member : handOff.members) {
            members += (members.empty() ? "" : ", ") + graph.node(member).name;
        }
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(threadColor(handOff.from)), "%s › %s", program->threads[handOff.from].name.c_str(), program->threads[handOff.to].name.c_str());
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%s › %s: %s", graph.node(handOff.writer).fullName.c_str(), graph.node(handOff.reader).fullName.c_str(), members.c_str());
    }
    ImGui::TextColored(dimText, "%zu more through functions most threads run (the profiler's, the log's). Inferred from the code.", shared);
    ImGui::PopTextWrapPos();
}

auto CodeWindow::drawFlowSections(const CodeModel& model, CanvasState& canvas, NodeId id) -> void {
    const auto& graph = model.graph;
    const auto* flow = model.flow.flowOf(id);
    auto header = [](const char* title, size_t count, const ImVec4& color) {
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        bool open = ImGui::CollapsingHeader(std::format("{} · {}###{}", title, count, title).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::PopStyleColor();
        return open;
    };

    if (flow != nullptr && header("FLOW", flow->steps.size(), accent)) {
        auto outline = outlineOf(graph, *flow);
        size_t groups = std::ranges::count_if(outline.rows, [](const FlowRow& row) {
            return row.kind == FlowRowKind::Group;
        });
        ImGui::TextColored(dimText, "Calls");
        ImGui::SameLine();
        ImGui::Text("%zu, in %zu %s", outline.calls.size(), groups, groups == 1 ? "group" : "groups");
        if (outline.loopRow >= 0) {
            const auto& loop = outline.rows[(size_t) outline.loopRow];
            ImGui::TextColored(dimText, "Main loop");
            ImGui::SameLine();
            ImGui::Text("%s · %u calls", outline.loopTitle.c_str(), loop.calls);
        }
        if (canvas.flowFunction() != id && ImGui::SmallButton("Open flow")) {
            openFlow(model, canvas, id);
        }
        if (canvas.flowFunction() != id) {
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(canvas.follow == id ? "Unfollow" : "Follow")) {
            canvas.follow = canvas.follow == id ? rootNode : id;
        }
    }

    // The step selected in this function's flow pane column: where it is and where it lands.
    const auto* column = canvas.focusedFlow();
    if (flow != nullptr && column != nullptr && column->function == id && column->step >= 0 && column->step < (int32_t) flow->steps.size()) {
        const auto& step = flow->steps[(size_t) column->step];
        if (header("STEP", (size_t) flowStepNumber(model, canvas), accent)) {
            if (uistyle::beginProperties("##step")) {
                uistyle::property("Code");
                ImGui::TextUnformatted(step.text.c_str());
                uistyle::property("Line");
                ImGui::Text("%s:%u", flow->path.c_str(), step.line);
                uistyle::property("Kind");
                ImGui::Text("%s%s", std::string(flowKindName(step.kind)).c_str(), step.isVirtual ? ", virtual" : "");
                if (step.receiver != rootNode) {
                    uistyle::property("Object");
                    ImGui::TextUnformatted(graph.node(step.receiver).fullName.c_str());
                }
                uistyle::endProperties();
            }
            ImGui::TextColored(dimText, "Runs");
            for (auto target : step.targets) {
                nodeRow(model, canvas, target, nullptr);
            }
        }
    }

    // Who calls it, from the flows: each caller once, with how many of its steps call it.
    if (calledFromNode != id || calledFromModel != &model) {
        calledFromNode = id;
        calledFromModel = &model;
        calledFrom.clear();
        std::map<NodeId, uint32_t> counts;
        for (const auto& [function, other] : model.flow.flows) {
            for (const auto& step : other.steps) {
                if (std::ranges::find(step.targets, id) != step.targets.end()) {
                    counts[function]++;
                }
            }
        }
        for (const auto& [function, count] : counts) {
            calledFrom.emplace_back(function, count);
        }
        std::ranges::sort(calledFrom, [&](const auto& a, const auto& b) {
            return graph.node(a.first).fullName < graph.node(b.first).fullName;
        });
    }
    if (!calledFrom.empty() && header("CALLED FROM", calledFrom.size(), incoming)) {
        for (size_t i = 0; i < calledFrom.size() && i < listLimit; i++) {
            auto suffix = calledFrom[i].second > 1 ? std::format("{} steps", calledFrom[i].second) : std::string();
            nodeRow(model, canvas, calledFrom[i].first, suffix.c_str());
        }
    }

    // The threads that run it, and the hand-offs it writes or reads, in every program it runs in.
    std::vector<std::pair<const ProgramThreads*, uint32_t>> runs;
    std::vector<std::pair<const ProgramThreads*, const HandOff*>> handOffs;
    for (const auto& program : model.flow.programs) {
        if (auto it = program.threadMask.find(id); it != program.threadMask.end()) {
            for (uint32_t t = 0; t < program.threads.size(); t++) {
                if ((it->second & (uint64_t{1} << t)) != 0) {
                    runs.emplace_back(&program, t);
                }
            }
        }
        for (const auto& handOff : program.handOffs) {
            if (handOff.writer == id || handOff.reader == id) {
                handOffs.emplace_back(&program, &handOff);
            }
        }
    }
    if (!runs.empty() && header("RUNS ON", runs.size(), accent)) {
        const ProgramThreads* last = nullptr;
        for (const auto& [program, t] : runs) {
            if (program != last) {
                if (last != nullptr) {
                    ImGui::NewLine();
                }
                ImGui::TextColored(dimText, "%s", graph.node(program->program).name.c_str());
                last = program;
            }
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(threadColor(t)), "%s", program->threads[t].name.c_str());
        }
    }
    if (!handOffs.empty() && header("HAND-OFFS", handOffs.size(), incoming)) {
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& [program, handOff] : handOffs) {
            std::string members;
            for (auto member : handOff->members) {
                members += (members.empty() ? "" : ", ") + graph.node(member).name;
            }
            std::string guard = "atomic";
            if (!handOff->locks.empty()) {
                guard = "under ";
                for (auto lock : handOff->locks) {
                    guard += graph.node(lock).name + " ";
                }
            }
            bool writes = handOff->writer == id;
            auto other = writes ? handOff->reader : handOff->writer;
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(threadColor(handOff->from)), "%s › %s", program->threads[handOff->from].name.c_str(), program->threads[handOff->to].name.c_str());
            ImGui::SameLine();
            ImGui::TextColored(dimText,
                               "%s %s %s, %s%s",
                               writes ? "writes" : "reads",
                               members.c_str(),
                               writes ? std::format("for {}", graph.node(other).fullName).c_str() : std::format("from {}", graph.node(other).fullName).c_str(),
                               guard.c_str(),
                               handOff->shared ? " (shared by most threads)" : "");
        }
        ImGui::TextColored(dimText, "Inferred from the code: a member written on one thread and read on another under a common lock or atomically.");
        ImGui::PopTextWrapPos();
    }
}

auto CodeWindow::drawDrawer(const CodeModel& model, CanvasState& canvas) -> void {
    const auto& graph = model.graph;
    auto id = canvas.drawerNode;
    if (id >= graph.nodeCount()) {
        canvas.drawerOpen = false;
        return;
    }
    auto files = codeFilesOf(graph, id);
    auto file = drawerCodeFile(graph, canvas);
    if (drawerLoaded != id || drawerPath != file.path || drawerLines.empty()) {
        drawerLoaded = id;
        drawerPath = file.path;
        drawerFocusLine = file.focusLine;
        drawerFocusEnd = file.focusEnd;
        drawerLines.clear();
        std::ifstream in(model.build.projectRoot + "/" + drawerPath);
        std::string line;
        while (std::getline(in, line)) {
            drawerLines.push_back(line);
        }
        drawerScroll = true;
    }
    if (uistyle::beginPanel("##drawer")) {
        ImGui::TextColored(accent, "CODE");
        // A tab per file the node's code is in: a file's header and source, a class's header and the source its members are defined in.
        for (const auto& each : files) {
            ImGui::SameLine();
            bool on = each.path == drawerPath;
            if (on) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            }
            auto name = std::filesystem::path(each.path).filename().string();
            if (ImGui::SmallButton(std::format("{}##file{}", name, each.path).c_str())) {
                canvas.drawerFile = each.path;
            }
            if (on) {
                ImGui::PopStyleColor();
            }
        }
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%s:%u", drawerPath.c_str(), drawerFocusLine);
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%s", graph.node(id).fullName.c_str());
        ImGui::PushFont(uistyle::monoFont(), 0.0f);
        if (ImGui::BeginChild("##code", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            float lineHeight = ImGui::GetTextLineHeight();
            // The focused flow column's selected step, when the drawer shows its function.
            uint32_t stepLine = 0;
            uint32_t stepEnd = 0;
            const auto* column = canvas.focusedFlow();
            if (column != nullptr && column->function == id && column->step >= 0) {
                if (const auto* flow = model.flow.flowOf(id); flow != nullptr && column->step < (int32_t) flow->steps.size()) {
                    stepLine = flow->steps[(size_t) column->step].line;
                    stepEnd = std::max(stepLine, flow->steps[(size_t) column->step].endLine);
                }
            }
            if (stepLine != drawerStepLine) {
                drawerStepLine = stepLine;
                if (stepLine != 0) {
                    ImGui::SetScrollY(std::max(0.0f, ((float) stepLine - 6.0f) * lineHeight));
                }
            }
            if (drawerScroll) {
                drawerScroll = false;
                ImGui::SetScrollY(std::max(0.0f, ((float) (stepLine != 0 ? stepLine - 2 : drawerFocusLine) - 4.0f) * lineHeight));
            }
            ImGuiListClipper clipper;
            clipper.Begin((int) drawerLines.size(), lineHeight);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                    auto number = (uint32_t) i + 1;
                    bool focused = number >= drawerFocusLine && drawerFocusEnd != 0 && number <= drawerFocusEnd;
                    auto pos = ImGui::GetCursorScreenPos();
                    if (focused) {
                        ImGui::GetWindowDrawList()->AddRectFilled(pos, pos + ImVec2(ImGui::GetWindowWidth() + ImGui::GetScrollX(), lineHeight), IM_COL32(0x70, 0xba, 0xfa, 0x22));
                    }
                    if (stepLine != 0 && number >= stepLine && number <= stepEnd) {
                        ImGui::GetWindowDrawList()->AddRectFilled(pos, pos + ImVec2(ImGui::GetWindowWidth() + ImGui::GetScrollX(), lineHeight), IM_COL32(0x70, 0xba, 0xfa, 0x55));
                    }
                    ImGui::TextColored(dimText, "%5u", number);
                    ImGui::SameLine();
                    drawCodeLine(drawerLines[(size_t) i], IM_COL32(0xcd, 0xcf, 0xd2, 0xff));
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopFont();
    }
    uistyle::endPanel();
}

auto CodeWindow::drawStatus(const CodeProject& project, const CanvasState& canvas) -> void {
    const auto* model = project.model().get();
    if (model == nullptr) {
        ImGui::TextColored(dimText, "Reading the build's targets and indexing with libclang...");
        return;
    }
    const auto& stats = model->stats;
    ImGui::TextColored(dimText,
                       "%s · build.cpp › ngen-build --dump-targets › libclang (%u units, %u with errors) › layout · %u targets · %u files · %u "
                       "symbols · zoom %.2f (%s) · %u boxes, %u chips, %u edges on screen · drawn in %.1f ms",
                       stats.variant.c_str(),
                       stats.units,
                       stats.unitsWithErrors,
                       stats.targets,
                       stats.files,
                       stats.symbols,
                       canvas.zoom,
                       std::string(detailName(detailFor(canvas.zoom))).c_str(),
                       canvas.visibleBoxes,
                       canvas.visibleChips,
                       canvas.visibleEdges,
                       canvas.drawMs);
    if (canvas.flowFunction() != rootNode || canvas.follow != rootNode || canvas.showThreads) {
        std::string flow;
        if (canvas.flowFunction() != rootNode) {
            flow = std::format("flow {}", model->graph.node(canvas.flowFunction()).fullName);
            if (auto number = flowStepNumber(*model, canvas); number > 0) {
                flow += std::format(", step {}", number);
            }
            if (canvas.flowColumns.size() > 1) {
                flow += std::format(", column {} of {}", canvas.flowFocus + 1, canvas.flowColumns.size());
            }
        } else if (canvas.follow != rootNode) {
            flow = std::format("following {}", model->graph.node(canvas.follow).fullName);
        }
        if (canvas.showThreads) {
            auto focus = canvas.flowFunction() != rootNode ? canvas.flowFunction() : canvas.selected;
            const auto* program = threadsProgramFor(*model, canvas, focus != rootNode && isSymbol(model->graph.node(focus).kind) ? focus : rootNode);
            if (program != nullptr) {
                flow += std::format("{}threads of {} (inferred hand-offs)", flow.empty() ? "" : " · ", model->graph.node(program->program).name);
            }
        }
        ImGui::SameLine();
        ImGui::TextColored(accent, "· %s", flow.c_str());
    }
}
