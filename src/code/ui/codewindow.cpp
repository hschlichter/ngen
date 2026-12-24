#define IMGUI_DEFINE_MATH_OPERATORS
#include "codewindow.h"

#include "changemarks.h"
#include "codeexcerpt.h"
#include "diffjson.h"
#include "flowlayer.h"
#include "flownav.h"
#include "log.h"
#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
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

auto CodeWindow::nodeRow(const CodeModel& model, CanvasState& canvas, NodeId id, const char* suffix, const ChangeSet* marks) -> void {
    const auto& node = model.graph.node(id);
    ImGui::PushID((int) id);
    // Its change: the glyph in its colour, or a space so the names line up.
    const NodeChange* change = marks != nullptr ? nodeChangeOf(*marks, id) : nullptr;
    if (marks != nullptr) {
        auto kind = change != nullptr ? change->change : Change::None;
        ImGui::TextColored(changeColorVec(kind), "%s", kind == Change::None ? " " : changeGlyph(kind));
        ImGui::SameLine();
    }
    if (isSymbol(node.kind)) {
        auto pos = ImGui::GetCursorScreenPos();
        float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(pos + ImVec2(0.0f, h * 0.25f), pos + ImVec2(h * 0.5f, h * 0.75f), kindColor(node.kind), 2.0f);
        ImGui::Dummy(ImVec2(h * 0.5f, h));
        ImGui::SameLine();
    }
    auto label = suffix != nullptr && suffix[0] != 0 ? std::format("{}  {}", node.fullName, suffix) : node.fullName;
    if (change != nullptr) {
        ImGui::PushStyleColor(ImGuiCol_Text, changeColorVec(change->change));
    }
    if (ImGui::Selectable(label.c_str(), canvas.selected == id, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap)) {
        canvas.selected = id;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            openNode(model, canvas, id);
        }
    }
    if (change != nullptr) {
        ImGui::PopStyleColor();
        // The line counts after the name, over the row's selectable.
        if (change->linesAdded > 0 || change->linesRemoved > 0) {
            auto rowMin = ImGui::GetItemRectMin();
            ImGui::SameLine();
            ImGui::SetCursorScreenPos(ImVec2(rowMin.x + ImGui::CalcTextSize(label.c_str()).x, rowMin.y));
            lineCounts(change->linesAdded, change->linesRemoved);
        }
    }
    ImGui::PopID();
}

auto CodeWindow::declarePanes(appshell::Shell& shell, CodeProject& project, CanvasState& canvas) -> void {
    auto& panes = shell.panes();
    panes.declare({.name = "Outline", .dock = appshell::PaneDock::Left, .open = &canvas.outlineOpen, .extent = 250.0f, .startsOpen = true, .tooltip = "The targets by row, and what was found"});
    panes.declare({.name = "Changes",
                   .dock = appshell::PaneDock::Left,
                   .open = &canvas.changesOpen,
                   .extent = 250.0f,
                   .focusWhenOpened = true,
                   .tooltip = "Compare with a base: HEAD, the last commit, the branch against main or a revision, and its changes"});
    // The canvas has no close button: the panes are around it. It fills its window, drawing its own background.
    panes.declare({.name = "Canvas", .dock = appshell::PaneDock::Centre, .fillsWindow = true, .flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse});
    // The flow pane opens on the selected function's flow when it has one, empty otherwise; it takes half the canvas's column, at least its
    // height.
    panes.declare({.name = "Flow",
                   .dock = appshell::PaneDock::Below,
                   .open = &canvas.flowOpen,
                   .setOpen =
                       [&project, &canvas](bool open) {
                           const auto* model = project.model().get();
                           if (!open) {
                               closeFlow(canvas);
                           } else if (model != nullptr && canvas.selected != rootNode && model->flow.flowOf(canvas.selected) != nullptr) {
                               openFlow(*model, canvas, canvas.selected);
                           } else {
                               canvas.flowOpen = true;
                           }
                       },
                   .extent = canvas.flowPaneHeight,
                   .minShare = 0.5f,
                   .under = {"Canvas"},
                   .flags = ImGuiWindowFlags_NoScrollbar,
                   .tooltip = "A function's calls, under the canvas: the selected one's when it has calls"});
    // The code drawer opens on the selection's code, empty with nothing selected; under the flow pane when that is docked.
    panes.declare({.name = "Code",
                   .dock = appshell::PaneDock::Below,
                   .open = &canvas.drawerOpen,
                   .setOpen =
                       [&canvas](bool open) {
                           if (open) {
                               canvas.showCode(canvas.selected);
                           } else {
                               canvas.drawerOpen = false;
                           }
                       },
                   .extent = canvas.drawerHeight,
                   .under = {"Flow", "Canvas"},
                   .flags = ImGuiWindowFlags_NoScrollbar,
                   .tooltip = "The selection's code, under the canvas (C)"});
    panes.declare({.name = "Inspector",
                   .dock = appshell::PaneDock::Right,
                   .open = &canvas.inspectorOpen,
                   .extent = 340.0f,
                   .startsOpen = true,
                   .tooltip = "The selection: where it is, its edges, its flow and threads, its change"});
}

auto CodeWindow::draw(appshell::Shell& shell, CodeProject& project, CanvasState& canvas) -> void {
    auto& panes = shell.panes();
    appshell::beginMainWindow("ngen-code");
    const auto* model = project.model().get();
    // The changes against the base, for the drawer's Diff mode; the marks on the canvas, the flow pane and the inspector unless hidden.
    auto changesHeld = project.changes();
    const auto* changes = changesHeld.get();
    changesShown = changesHeld;
    const auto* marks = shownChanges(changes, canvas.showChanges);

    drawToolbar(shell, project, canvas);
    float statusHeight = ImGui::GetFrameHeightWithSpacing();
    ImVec2 dockSize(ImGui::GetContentRegionAvail().x, std::max(120.0f, ImGui::GetContentRegionAvail().y - statusHeight));
    panes.dockspace(dockSize);
    drawStatus(project, canvas);
    ImGui::End();

    panes.drawPane("Outline", [&] {
        if (uistyle::beginPanel("##outline") && model != nullptr) {
            drawOutline(*model, canvas, marks);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Changes", [&] {
        if (uistyle::beginPanel("##changes")) {
            changesPane.draw(project, canvas);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Canvas", [&] {
        canvasView.draw(model, canvas, ImGui::GetContentRegionAvail(), marks);
    });
    // The canvas, drawn above, and the outline select: the flow pane and the drawer show what they selected.
    if (model != nullptr) {
        followSelection(*model, canvas);
    }
    panes.drawPane("Flow", [&] {
        if (uistyle::beginPanel("##flowpane", ImVec2(0.0f, 0.0f), ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) && model != nullptr) {
            flowPane.draw(*model, canvas, marks);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Code", [&] {
        if (model != nullptr) {
            drawDrawer(*model, canvas, changes);
        }
    });
    panes.drawPane("Inspector", [&] {
        if (uistyle::beginPanel("##inspector") && model != nullptr) {
            drawInspector(*model, canvas, marks);
        }
        uistyle::endPanel();
    });
}

auto CodeWindow::drawToolbar(appshell::Shell& shell, CodeProject& project, CanvasState& canvas) -> void {
    const auto* model = project.model().get();
    // Back and forward through the selections: the arrows, the mouse's back and forward buttons, Alt+Left and Alt+Right.
    if (model != nullptr && shell.history() != nullptr) {
        appshell::drawHistoryArrows(*shell.history());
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
    // The panes, at the toolbar's right end: a button each that shows or hides it (lit while shown), and Reset.
    shell.panes().drawButtons();
}

auto CodeWindow::drawOutline(const CodeModel& model, CanvasState& canvas, const ChangeSet* marks) -> void {
    const auto& graph = model.graph;
    if (!findText.empty()) {
        ImGui::TextColored(accent, "FIND");
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%zu results", findResults.size());
        for (auto id : findResults) {
            nodeRow(model, canvas, id, kindLabel(graph.node(id)).c_str(), marks);
        }
        ImGui::Separator();
    }
    // Against a base, the targets and header groups the change touched come first, where they are seen without scrolling.
    if (marks != nullptr) {
        std::vector<NodeId> changed;
        for (const auto& box : model.layout.boxes) {
            if (nodeChangeOf(*marks, box.node) != nullptr) {
                changed.push_back(box.node);
            }
        }
        ImGui::TextColored(accent, "CHANGED");
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%zu %s against %s", changed.size(), changed.size() == 1 ? "target" : "targets", marks->tree.label.c_str());
        for (auto id : changed) {
            nodeRow(model, canvas, id, nullptr, marks);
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
            nodeRow(model, canvas, box->node, nullptr, marks);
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
    ImGui::TextColored(dimText, "Drag with the right button to pan, wheel to zoom, click to select, double-click to zoom in or open the code; on a function, its flow. F fits "
                                "all. In a flow: Enter steps in, Backspace steps back, Up and Down move through the steps.");
    ImGui::PopTextWrapPos();
}

auto CodeWindow::drawInspector(const CodeModel& model, CanvasState& canvas, const ChangeSet* changes) -> void {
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
    if (changes != nullptr) {
        drawChangeSection(*changes, canvas, id);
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

auto CodeWindow::drawChangeSection(const ChangeSet& changes, CanvasState& canvas, NodeId id) -> void {
    const auto& head = changes.head->graph;
    const auto* change = nodeChangeOf(changes, id);
    auto kind = change != nullptr ? change->change : Change::None;
    if (changeFor != changesShown || changeNode != id) {
        changeFor = changesShown;
        changeNode = id;
        changeJson = nodeChangeJson(changes, id, rootNode);
    }
    const auto& json = changeJson;
    ImGui::PushStyleColor(ImGuiCol_Text, changeColorVec(kind));
    bool open = ImGui::CollapsingHeader(std::format("{} CHANGE · {}###CHANGE", changeGlyph(kind), kind == Change::None ? "unchanged" : changeName(kind)).c_str(),
                                        ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::PopStyleColor();
    if (!open) {
        return;
    }
    if (kind != Change::None) {
        ImGui::TextColored(dimText, "Lines");
        lineCounts(json.value("lines_added", 0u), json.value("lines_removed", 0u));
        if (json.value("signature", false)) {
            ImGui::SameLine();
            ImGui::TextColored(uistyle::changedColor, "~ signature changed");
        }
    }
    for (const auto& path : json["paths"]) {
        ImGui::TextColored(dimText, "%s", path["path"].get<std::string>().c_str());
        lineCounts(path["added"].get<uint32_t>(), path["removed"].get<uint32_t>());
        ImGui::SameLine();
        auto hunks = path["hunks"].size();
        ImGui::TextColored(dimText, "· %zu %s here", hunks, hunks == 1 ? "hunk" : "hunks");
        ImGui::SameLine();
        ImGui::PushID(path["path"].get<std::string>().c_str());
        if (ImGui::SmallButton("Diff")) {
            canvas.showCode(id, path["path"].get<std::string>());
            canvas.drawerMode = DrawerMode::Diff;
        }
        ImGui::PopID();
    }
    // Its members the change touched, and those only the base had.
    std::vector<NodeId> members;
    std::vector<NodeId> stack(head.children(id).begin(), head.children(id).end());
    while (!stack.empty()) {
        auto member = stack.back();
        stack.pop_back();
        if (changes.changed.contains(member) && isSymbol(head.node(member).kind)) {
            members.push_back(member);
        }
        for (auto child : head.children(member)) {
            stack.push_back(child);
        }
    }
    std::ranges::sort(members, [&head](NodeId a, NodeId b) {
        return head.node(a).fullName < head.node(b).fullName;
    });
    if (!members.empty() || !json["removed_members"].empty()) {
        ImGui::TextColored(dimText, "Members");
        for (size_t i = 0; i < members.size() && i < listLimit; i++) {
            const auto* memberChange = nodeChangeOf(changes, members[i]);
            changeMark(memberChange->change);
            auto counts = std::format("+{} −{}", memberChange->linesAdded, memberChange->linesRemoved);
            nodeRow(*changes.head, canvas, members[i], counts.c_str());
        }
        for (const auto& gone : json["removed_members"]) {
            changeMark(Change::Removed);
            struckText(uistyle::removedColor, gone["name"].get<std::string>());
        }
    }
    // Edges added and removed.
    for (const auto& [key, lists] : json["edges"].items()) {
        auto label = key;
        std::ranges::replace(label, '_', ' ');
        ImGui::TextColored(dimText, "%s", label.c_str());
        lineCounts((uint32_t) lists["added"].size(), (uint32_t) lists["removed"].size());
        if (key.starts_with("references")) {
            continue;
        }
        for (const auto& name : lists["added"]) {
            changeMark(Change::Added);
            ImGui::TextUnformatted(name.get<std::string>().c_str());
        }
        for (const auto& name : lists["removed"]) {
            changeMark(Change::Removed);
            struckText(uistyle::removedColor, name.get<std::string>());
        }
    }
    // Calls added, removed and moved.
    if (json.contains("calls")) {
        const auto& calls = json["calls"];
        ImGui::TextColored(dimText, "Calls");
        lineCounts((uint32_t) calls["added"].size(), (uint32_t) calls["removed"].size());
        for (const auto& name : calls["added"]) {
            changeMark(Change::Added);
            ImGui::TextUnformatted(name.get<std::string>().c_str());
        }
        for (const auto& name : calls["removed"]) {
            changeMark(Change::Removed);
            struckText(uistyle::removedColor, name.get<std::string>());
        }
        for (const auto& name : calls["moved"]) {
            changeMark(Change::Changed);
            ImGui::Text("%s", name.get<std::string>().c_str());
            ImGui::SameLine();
            ImGui::TextColored(dimText, "moved");
        }
    }
    // What uses it, and how many of those the change touched too.
    if (json.contains("used_by") && !json["used_by"].empty()) {
        size_t touched = 0;
        for (const auto& user : json["used_by"]) {
            touched += user["change"].get<std::string>() != "none" ? 1 : 0;
        }
        ImGui::TextColored(dimText, "Used by %zu, %zu of them changed too", json["used_by"].size(), touched);
        for (const auto& user : json["used_by"]) {
            auto userChange = user["change"].get<std::string>();
            if (userChange == "none") {
                continue;
            }
            changeMark(userChange == "added" ? Change::Added : Change::Changed);
            ImGui::TextUnformatted(user["name"].get<std::string>().c_str());
        }
    }
}

auto CodeWindow::drawDrawer(const CodeModel& model, CanvasState& canvas, const ChangeSet* changes) -> void {
    const auto& graph = model.graph;
    auto id = canvas.drawerNode;
    if (id >= graph.nodeCount()) {
        canvas.showCode(rootNode);
        id = rootNode;
    }
    auto files = codeFilesOf(graph, id);
    if (id == rootNode || files.empty()) {
        if (uistyle::beginPanel("##drawer")) {
            ImGui::TextColored(accent, "CODE");
            ImGui::SameLine();
            ImGui::TextColored(dimText, "Nothing to show. Select a symbol or a file: its code opens here.");
        }
        uistyle::endPanel();
        return;
    }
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
            if (const auto* fileDiff = changes != nullptr ? fileDiffOf(*changes, each.path) : nullptr) {
                name += std::format("  +{} −{}", fileDiff->added, fileDiff->removed);
            }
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
        // Against a base: the file as it is, or its diff.
        if (changes != nullptr) {
            ImGui::SameLine();
            if (uistyle::radioButton("Current", canvas.drawerMode == DrawerMode::Current)) {
                canvas.drawerMode = DrawerMode::Current;
            }
            ImGui::SameLine();
            if (uistyle::radioButton("Diff", canvas.drawerMode == DrawerMode::Diff)) {
                canvas.drawerMode = DrawerMode::Diff;
            }
            if (canvas.drawerMode == DrawerMode::Diff) {
                drawDiff(model, canvas, *changes, fileDiffOf(*changes, drawerPath));
                uistyle::endPanel();
                return;
            }
        }
        canvas.drawerHunk = -1;
        canvas.drawerHunks = 0;
        if (uiwidgets::drawSelectionBar(canvas.drawerSelection, dimText)) {
            copySelection(canvas, uiwidgets::CopyRequest::WithLocation);
        }
        if (textView.begin("##code")) {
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
                    textView.scrollToRow((float) stepLine - 6.0f);
                }
            }
            if (drawerScroll) {
                drawerScroll = false;
                textView.scrollToRow((float) (stepLine != 0 ? stepLine - 2 : drawerFocusLine) - 4.0f);
            }
            // The node's own lines faintly, the focused flow step's more strongly; each line's number, then its code.
            auto background = [&](uint32_t row, ImVec2 min, ImVec2 max) {
                auto number = row + 1;
                bool focused = number >= drawerFocusLine && drawerFocusEnd != 0 && number <= drawerFocusEnd;
                if (focused) {
                    ImGui::GetWindowDrawList()->AddRectFilled(min, max, IM_COL32(0x70, 0xba, 0xfa, 0x22));
                }
                if (stepLine != 0 && number >= stepLine && number <= stepEnd) {
                    ImGui::GetWindowDrawList()->AddRectFilled(min, max, IM_COL32(0x70, 0xba, 0xfa, 0x55));
                }
            };
            auto foreground = [&](uint32_t row, ImVec2, ImVec2) {
                ImGui::TextColored(dimText, "%5u", row + 1);
                ImGui::SameLine();
                drawCodeLine(drawerLines[row], IM_COL32(0xcd, 0xcf, 0xd2, 0xff));
            };
            textView.rows((uint32_t) drawerLines.size(), canvas.drawerSelection, background, foreground);
            auto view = "current " + drawerPath;
            auto request = textView.select(canvas.drawerSelection, view);
            if (view != excerptView || canvas.drawerSelection.first != excerptFirst || canvas.drawerSelection.last != excerptLast) {
                excerptView = view;
                excerptFirst = canvas.drawerSelection.first;
                excerptLast = canvas.drawerSelection.last;
                std::vector<std::string_view> lines;
                for (auto number = excerptFirst; number != 0 && number <= excerptLast && number <= drawerLines.size(); number++) {
                    lines.push_back(drawerLines[number - 1]);
                }
                canvas.drawerExcerpt = codeExcerpt(drawerPath, excerptFirst, lines);
            }
            copySelection(canvas, request);
        }
        textView.end();
    }
    uistyle::endPanel();
}

auto CodeWindow::drawDiff(const CodeModel& model, CanvasState& canvas, const ChangeSet& changes, const FileDiff* file) -> void {
    (void) model;
    if (file == nullptr) {
        canvas.drawerHunk = -1;
        canvas.drawerHunks = 0;
        ImGui::TextColored(dimText, "%s is the same as at the base.", drawerPath.c_str());
        return;
    }
    // Read and parse git's diff once per file, base and mode.
    bool whole = !canvas.drawerChangesOnly;
    if (diffPath != drawerPath || diffRevision != changes.tree.revision || diffWhole != whole) {
        diffPath = drawerPath;
        diffRevision = changes.tree.revision;
        diffWhole = whole;
        diffLines.clear();
        diffHunks.clear();
        diffHunkSpans.clear();
        diffError.clear();
        diffNode = rootNode;
        auto text = readFileDiff(changes.tree.revision, *file, whole);
        if (!text) {
            diffError = text.error();
        } else {
            uint32_t oldLine = 0;
            uint32_t newLine = 0;
            size_t start = 0;
            bool inHunks = false;
            while (start < text->size()) {
                auto end = text->find('\n', start);
                if (end == std::string::npos) {
                    end = text->size();
                }
                std::string_view line(text->data() + start, end - start);
                start = end + 1;
                if (line.starts_with("@@")) {
                    // "@@ -a[,b] +c[,d] @@ context"
                    inHunks = true;
                    uint32_t oldStart = 0;
                    uint32_t newStart = 0;
                    uint32_t newCount = 1;
                    auto minus = line.find('-');
                    auto plus = line.find('+');
                    if (minus != std::string_view::npos) {
                        std::from_chars(line.data() + minus + 1, line.data() + line.size(), oldStart);
                    }
                    if (plus != std::string_view::npos) {
                        auto [ptr, ec] = std::from_chars(line.data() + plus + 1, line.data() + line.size(), newStart);
                        if (ec == std::errc() && ptr < line.data() + line.size() && *ptr == ',') {
                            std::from_chars(ptr + 1, line.data() + line.size(), newCount);
                        }
                    }
                    oldLine = oldStart;
                    newLine = newStart;
                    // The whole file is one hunk: its head says nothing, and the changes in it are what n and p step through.
                    if (!whole) {
                        diffHunks.push_back((uint32_t) diffLines.size());
                        diffHunkSpans.emplace_back(newStart, newCount);
                        diffLines.push_back(DiffLine{.kind = '@', .oldLine = 0, .newLine = 0, .text = std::string(line)});
                    }
                    continue;
                }
                if (!inHunks || line.empty()) {
                    continue;
                }
                DiffLine entry{.kind = line[0], .oldLine = 0, .newLine = 0, .text = std::string(line.substr(1))};
                if (entry.kind == '+') {
                    entry.newLine = newLine++;
                } else if (entry.kind == '-') {
                    entry.oldLine = oldLine++;
                } else if (entry.kind == ' ') {
                    entry.oldLine = oldLine++;
                    entry.newLine = newLine++;
                }
                diffLines.push_back(std::move(entry));
            }
            if (whole) {
                // Each stretch of added and removed lines is a change: where it starts, and its lines in the working tree's file (a
                // removal alone, the line after it).
                for (size_t i = 0; i < diffLines.size(); i++) {
                    bool changed = diffLines[i].kind == '+' || diffLines[i].kind == '-';
                    bool before = i > 0 && (diffLines[i - 1].kind == '+' || diffLines[i - 1].kind == '-');
                    if (!changed || before) {
                        continue;
                    }
                    uint32_t first = 0;
                    uint32_t count = 0;
                    size_t end = i;
                    for (; end < diffLines.size() && (diffLines[end].kind == '+' || diffLines[end].kind == '-'); end++) {
                        if (diffLines[end].kind == '+') {
                            first = first == 0 ? diffLines[end].newLine : first;
                            count++;
                        }
                    }
                    if (first == 0) {
                        first = end < diffLines.size() ? diffLines[end].newLine : diffLines[i].oldLine;
                    }
                    diffHunks.push_back((uint32_t) i);
                    diffHunkSpans.emplace_back(first, count);
                }
            }
        }
    }
    if (!diffError.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", diffError.c_str());
        return;
    }
    auto hunkCount = (int32_t) diffHunks.size();
    canvas.drawerHunks = (uint32_t) hunkCount;
    // A new node opens at its first hunk: the first that meets its lines, else the first after them, else the file's first.
    if (diffNode != canvas.drawerNode) {
        diffNode = canvas.drawerNode;
        int32_t at = -1;
        for (int32_t h = 0; h < hunkCount && at < 0; h++) {
            auto [first, count] = diffHunkSpans[(size_t) h];
            auto last = first + std::max(count, 1u) - 1;
            if (drawerFocusEnd != 0 && last >= drawerFocusLine && first <= drawerFocusEnd) {
                at = h;
            }
        }
        for (int32_t h = 0; h < hunkCount && at < 0; h++) {
            if (diffHunkSpans[(size_t) h].first >= drawerFocusLine) {
                at = h;
            }
        }
        canvas.drawerHunk = hunkCount > 0 ? std::max(at, 0) : -1;
        diffScrollTo = canvas.drawerHunk;
    }
    // Steps through the hunks: requests from the commands, n and p (or the arrows) while the drawer has focus.
    int32_t step = canvas.drawerHunkStep;
    canvas.drawerHunkStep = 0;
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_N) || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
            step = 1;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_P) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
            step = -1;
        }
    }
    if (canvas.drawerHunkGoTo >= 0) {
        canvas.drawerHunk = std::min(canvas.drawerHunkGoTo, hunkCount - 1);
        canvas.drawerHunkGoTo = -1;
        diffScrollTo = canvas.drawerHunk;
    }
    if (step != 0 && hunkCount > 0) {
        canvas.drawerHunk = std::clamp(canvas.drawerHunk + step, 0, hunkCount - 1);
        diffScrollTo = canvas.drawerHunk;
    }
    ImGui::BeginDisabled(canvas.drawerHunk <= 0);
    if (ImGui::ArrowButton("##hunkup", ImGuiDir_Up)) {
        canvas.drawerHunk--;
        diffScrollTo = canvas.drawerHunk;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(canvas.drawerHunk + 1 >= hunkCount);
    if (ImGui::ArrowButton("##hunkdown", ImGuiDir_Down)) {
        canvas.drawerHunk++;
        diffScrollTo = canvas.drawerHunk;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextColored(dimText, "%s %d of %d · n and p step · against %s", whole ? "change" : "hunk", canvas.drawerHunk + 1, hunkCount, changes.tree.label.c_str());
    lineCounts(file->added, file->removed);
    ImGui::SameLine();
    uistyle::checkbox("Changes only", &canvas.drawerChangesOnly);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Only the changes, with three lines around each (git's hunks); off, the whole file with the changes in place");
    }
    if (uiwidgets::drawSelectionBar(canvas.drawerSelection, dimText)) {
        copySelection(canvas, uiwidgets::CopyRequest::WithLocation);
    }
    if (textView.begin("##diff")) {
        // A change in the whole file shows a few lines above it; a hunk starts with its head.
        if (diffScrollTo >= 0 && diffScrollTo < hunkCount) {
            float above = whole ? 6.0f : 1.0f;
            textView.scrollToRow((float) diffHunks[(size_t) diffScrollTo] - above);
            diffScrollTo = -1;
        }
        const ImU32 addedFill = changeColor(Change::Added, 0.16f);
        const ImU32 removedFill = changeColor(Change::Removed, 0.16f);
        const ImU32 hunkFill = IM_COL32(0x70, 0xba, 0xfa, 0x22);
        // The hunk or change shown: a bar along its lines.
        uint32_t shownHead = canvas.drawerHunk >= 0 && canvas.drawerHunk < hunkCount ? diffHunks[(size_t) canvas.drawerHunk] : UINT32_MAX;
        uint32_t shownEnd = shownHead;
        if (shownHead != UINT32_MAX) {
            shownEnd = shownHead + 1;
            while (shownEnd < diffLines.size() && (whole ? diffLines[shownEnd].kind == '+' || diffLines[shownEnd].kind == '-' : diffLines[shownEnd].kind != '@')) {
                shownEnd++;
            }
        }
        const ImU32 nodeFill = IM_COL32(0x70, 0xba, 0xfa, 0x14);
        float lineHeight = textView.lineHeight();
        auto background = [&](uint32_t row, ImVec2 min, ImVec2 max) {
            const auto& line = diffLines[row];
            if (line.kind == '+' || line.kind == '-' || line.kind == '@') {
                ImU32 fill = line.kind == '+' ? addedFill : line.kind == '-' ? removedFill
                                                                             : hunkFill;
                ImGui::GetWindowDrawList()->AddRectFilled(min, max, fill);
            } else if (line.kind == ' ' && drawerFocusEnd != 0 && line.newLine >= drawerFocusLine && line.newLine <= drawerFocusEnd) {
                // The drawer's node's own lines, faintly, as in Current mode.
                ImGui::GetWindowDrawList()->AddRectFilled(min, max, nodeFill);
            }
        };
        auto foreground = [&](uint32_t row, ImVec2 min, ImVec2) {
            const auto& line = diffLines[row];
            if (row >= shownHead && row < shownEnd) {
                ImGui::GetWindowDrawList()->AddRectFilled(min, min + ImVec2(3.0f, lineHeight), IM_COL32(0x70, 0xba, 0xfa, 0xff));
            }
            if (line.kind == '@') {
                ImGui::TextColored(accent, "%s", line.text.c_str());
                return;
            }
            auto number = [](uint32_t value) {
                return value == 0 ? std::string("     ") : std::format("{:>5}", value);
            };
            ImGui::TextColored(dimText, "%s %s", number(line.oldLine).c_str(), number(line.newLine).c_str());
            ImGui::SameLine();
            // The monospace font has no minus sign: a hyphen, as git writes it.
            const char* glyph = line.kind == '+' ? "+" : line.kind == '-' ? "-"
                                                                          : " ";
            ImGui::TextColored(changeColorVec(line.kind == '+' ? Change::Added : line.kind == '-' ? Change::Removed
                                                                                                  : Change::None),
                               "%s",
                               glyph);
            ImGui::SameLine();
            if (line.kind == '\\') {
                ImGui::TextColored(dimText, "%s", line.text.c_str());
            } else {
                drawCodeLine(line.text, IM_COL32(0xcd, 0xcf, 0xd2, 0xff));
            }
        };
        textView.rows((uint32_t) diffLines.size(), canvas.drawerSelection, background, foreground);
        auto view = std::format("diff {} {} {}", drawerPath, changes.tree.revision, whole ? "whole" : "changes");
        auto request = textView.select(canvas.drawerSelection, view);
        if (view != excerptView || canvas.drawerSelection.first != excerptFirst || canvas.drawerSelection.last != excerptLast) {
            excerptView = view;
            excerptFirst = canvas.drawerSelection.first;
            excerptLast = canvas.drawerSelection.last;
            std::vector<ExcerptDiffLine> rows;
            for (auto row = excerptFirst; row != 0 && row <= excerptLast && row <= diffLines.size(); row++) {
                const auto& line = diffLines[row - 1];
                rows.push_back(ExcerptDiffLine{.kind = line.kind, .oldLine = line.oldLine, .newLine = line.newLine, .text = line.text});
            }
            canvas.drawerExcerpt = diffExcerpt(drawerPath, std::format("{} ({})", changes.tree.label, changes.tree.revision.substr(0, 10)), rows);
        }
        copySelection(canvas, request);
    }
    textView.end();
}

auto CodeWindow::copySelection(const CanvasState& canvas, uiwidgets::CopyRequest request) -> void {
    if (request == uiwidgets::CopyRequest::None || canvas.drawerExcerpt.empty()) {
        return;
    }
    // The excerpt's first line is its location.
    auto location = canvas.drawerExcerpt.substr(0, canvas.drawerExcerpt.find('\n'));
    if (request == uiwidgets::CopyRequest::Location) {
        ImGui::SetClipboardText(location.c_str());
    } else {
        ImGui::SetClipboardText(canvas.drawerExcerpt.c_str());
    }
    LOG_EVENT("Code", "CodeCopied", location).text(std::format("copied {}{}", location, request == uiwidgets::CopyRequest::Location ? " (the location)" : ""));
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
                       canvas.camera.zoom,
                       std::string(detailName(detailFor(canvas.camera.zoom))).c_str(),
                       canvas.visibleBoxes,
                       canvas.visibleChips,
                       canvas.visibleEdges,
                       canvas.drawMs);
    if (!project.baseAsked().empty()) {
        ImGui::SameLine();
        auto changes = project.changes();
        if (changes != nullptr) {
            uint32_t added = 0;
            uint32_t removed = 0;
            for (const auto& file : changes->lines) {
                added += file.added;
                removed += file.removed;
            }
            ImGui::TextColored(uistyle::changedColor,
                               "· changes against %s (%s): %zu files +%u −%u%s",
                               changes->tree.label.c_str(),
                               changes->tree.revision.substr(0, 10).c_str(),
                               changes->lines.size(),
                               added,
                               removed,
                               canvas.showChanges ? "" : ", hidden");
        } else if (!project.diffError().empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "· no changes against %s: see the Changes pane", project.baseAsked().c_str());
        } else {
            ImGui::TextColored(dimText, "· comparing with %s: %s", project.baseAsked().c_str(), std::string(diffStageName(project.diffStage())).c_str());
        }
    }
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
