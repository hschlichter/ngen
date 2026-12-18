#define IMGUI_DEFINE_MATH_OPERATORS
#include "flowpane.h"

#include "changemarks.h"
#include "diffjson.h"
#include "flowlayer.h"
#include "flownav.h"
#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace {

const ImVec4 dimText(0.54f, 0.57f, 0.62f, 1.0f);
const ImVec4 accent(0.44f, 0.73f, 0.98f, 1.0f);
const ImVec4 structureText(0.77f, 0.65f, 0.96f, 1.0f);
constexpr ImU32 connectorColor = IM_COL32(0x70, 0xba, 0xfa, 0xd0);
constexpr ImU32 focusBorder = IM_COL32(0x70, 0xba, 0xfa, 0xff);

// Whether the mouse press just taken went to a scrollbar, of the window it was in.
auto pressedScrollbar() -> bool {
    auto* window = ImGui::GetCurrentContext()->ActiveIdWindow;
    auto id = ImGui::GetActiveID();
    if (window == nullptr || id == 0) {
        return false;
    }
    return id == ImGui::GetWindowScrollbarID(window, ImGuiAxis_X) || id == ImGui::GetWindowScrollbarID(window, ImGuiAxis_Y);
}

// A small rounded label after the current item, in a thread's colour.
auto pill(ImU32 color, const std::string& text) -> void {
    ImGui::SameLine();
    auto pos = ImGui::GetCursorScreenPos();
    auto size = ImGui::CalcTextSize(text.c_str());
    auto* list = ImGui::GetWindowDrawList();
    list->AddRect(pos + ImVec2(0.0f, -1.0f), pos + size + ImVec2(10.0f, 1.0f), color, 7.0f);
    list->AddText(pos + ImVec2(5.0f, 0.0f), color, text.c_str());
    ImGui::Dummy(size + ImVec2(10.0f, 0.0f));
}

} // namespace

auto FlowPane::updateChanges(Column& column, const CodeModel& model, const ChangeSet* changes) -> void {
    auto revision = changes != nullptr ? changes->tree.revision : std::string();
    if (column.changesFor == changes && column.changesRevision == revision) {
        return;
    }
    column.changesFor = changes;
    column.changesRevision = revision;
    column.change = nullptr;
    column.removedAfter.clear();
    column.movedFrom.clear();
    column.rowChanged.clear();
    if (changes == nullptr) {
        return;
    }
    auto it = changes->flows.find(column.function);
    if (it == changes->flows.end()) {
        return;
    }
    const auto& change = it->second;
    column.change = &change;
    const auto& head = model.graph;
    const auto& base = changes->base->graph;
    const auto* headFlow = model.flow.flowOf(column.function);
    const auto* baseFlow = changes->base->flow.flowOf(change.baseFunction);
    column.movedFrom.assign(headFlow->steps.size(), 0);
    // The base's number of each of its calls.
    std::map<int32_t, uint32_t> baseNumber;
    if (baseFlow != nullptr) {
        auto baseOutline = outlineOf(base, *baseFlow);
        for (size_t i = 0; i < baseOutline.calls.size(); i++) {
            baseNumber[(int32_t) baseOutline.calls[i]] = (uint32_t) i + 1;
        }
    }
    // Removed calls after the head call before them; a moved call's base half, by the name it calls, for its head half to find.
    std::map<std::string, std::vector<int32_t>> movedAway;
    int32_t lastHead = -1;
    for (const auto& call : change.calls) {
        if (call.headStep >= 0) {
            lastHead = call.headStep;
        }
        if (call.change != Change::Removed || baseFlow == nullptr) {
            continue;
        }
        if (call.moved) {
            movedAway[callName(base, baseFlow->steps[(size_t) call.baseStep])].push_back(call.baseStep);
        } else {
            column.removedAfter[lastHead].push_back(call.baseStep);
        }
    }
    for (const auto& call : change.calls) {
        if (call.change != Change::Added || !call.moved) {
            continue;
        }
        auto& from = movedAway[callName(head, headFlow->steps[(size_t) call.headStep])];
        if (!from.empty()) {
            column.movedFrom[(size_t) call.headStep] = baseNumber[from.front()];
            from.erase(from.begin());
        }
    }
    // Changed only keeps a row the change touched, a call a removed call follows, and the groups they are in.
    const auto& rows = column.outline.rows;
    column.rowChanged.assign(rows.size(), 0);
    for (size_t r = rows.size(); r-- > 0;) {
        const auto& row = rows[r];
        bool touched = false;
        if (row.kind == FlowRowKind::Group) {
            touched = r < change.rowChange.size() && change.rowChange[r] != Change::None;
        } else if (row.kind != FlowRowKind::Stop && row.step < change.stepChange.size()) {
            touched = change.stepChange[row.step] != Change::None || change.stepMoved[row.step] != 0 || column.removedAfter.contains((int32_t) row.step);
        }
        if (touched) {
            column.rowChanged[r] = 1;
        }
        if (column.rowChanged[r] != 0 && row.parent >= 0) {
            column.rowChanged[(size_t) row.parent] = 1;
        }
    }
}

auto FlowPane::drawRemoved(const Column& column, const ChangeSet& changes, int32_t after, uint32_t depth) -> void {
    auto it = column.removedAfter.find(after);
    if (it == column.removedAfter.end() || column.change == nullptr) {
        return;
    }
    const auto* baseFlow = changes.base->flow.flowOf(column.change->baseFunction);
    if (baseFlow == nullptr) {
        return;
    }
    for (auto step : it->second) {
        auto rowMin = ImGui::GetCursorScreenPos();
        changeRowFill(rowMin, rowMin + ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight()), Change::Removed);
        ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + 16.0f * (float) depth);
        changeMark(Change::Removed);
        ImGui::TextColored(dimText, "   ");
        ImGui::SameLine();
        struckText(uistyle::removedColor, callName(changes.base->graph, baseFlow->steps[(size_t) step]));
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Called at line %u at the base; the change removed it", baseFlow->steps[(size_t) step].line);
        }
    }
}

auto FlowPane::update(const CodeModel& model, const CanvasState& canvas, const ChangeSet* changes) -> void {
    if (cachedModel != &model) {
        cachedModel = &model;
        columns.clear();
    }
    columns.resize(canvas.flowColumns.size());
    for (size_t c = 0; c < columns.size(); c++) {
        auto& column = columns[c];
        const auto& state = canvas.flowColumns[c];
        if (column.function == state.function) {
            updateChanges(column, model, changes);
            continue;
        }
        const auto* flow = model.flow.flowOf(state.function);
        column = Column{};
        column.function = state.function;
        column.outline = outlineOf(model.graph, *flow);
        column.scrollToRow = column.outline.loopHeadRow;
        const auto& steps = flow->steps;
        // Which threads run this function, and which threads each call hands work to: the hand-offs whose writer the call reaches, on a
        // thread this function runs on.
        column.program = threadsProgramFor(model, canvas, state.function);
        column.handsTo.assign(steps.size(), {});
        column.startsThread.assign(steps.size(), -1);
        if (column.program != nullptr) {
            const auto& program = *column.program;
            uint64_t mask = 0;
            if (auto it = program.threadMask.find(state.function); it != program.threadMask.end()) {
                mask = it->second;
            }
            for (uint32_t t = 0; t < program.threads.size(); t++) {
                if ((mask & (uint64_t{1} << t)) != 0) {
                    column.runsOn.push_back(t);
                }
                if (program.threads[t].startedIn == state.function && program.threads[t].startStep >= 0 &&
                    program.threads[t].startStep < (int32_t) steps.size()) {
                    column.startsThread[(size_t) program.threads[t].startStep] = (int32_t) t;
                }
            }
            for (size_t i = 0; i < steps.size(); i++) {
                column.handsTo[i] = stepHandsTo(model, program, state.function, steps[i]);
            }
        }
        updateChanges(column, model, changes);
    }
}

auto FlowPane::drawGroup(const CodeModel& model, const CanvasState& canvas, uint32_t index, uint32_t rowIndex, bool open) -> void {
    const auto& graph = model.graph;
    auto& column = columns[index];
    const auto& row = column.outline.rows[rowIndex];
    const auto* flow = model.flow.flowOf(column.function);
    float lineHeight = ImGui::GetTextLineHeight();
    float indent = 16.0f * (float) row.depth;
    ImGui::PushID((int) rowIndex);
    if (ImGui::Selectable("##group", false, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, lineHeight))) {
        clickedColumn = (int32_t) index;
        clickedGroup = (int32_t) rowIndex;
    }
    bool hovered = ImGui::IsItemHovered();
    if (column.scrollToRow == (int32_t) rowIndex) {
        column.scrollToRow = -1;
        ImGui::SetScrollHereY(0.0f);
    }
    // A group the change added is tinted as an added call is; one that holds changes, faintly.
    auto change = Change::None;
    if (column.change != nullptr) {
        change = rowIndex < column.change->rowChange.size() ? column.change->rowChange[rowIndex] : Change::None;
        changeRowFill(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), change, change == Change::Added);
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + indent);
    if (column.change != nullptr) {
        ImGui::TextColored(changeColorVec(change), "%s", change == Change::None ? " " : changeGlyph(change));
        ImGui::SameLine();
    }
    // The arrow, then a mark for what the group is: a ring for a loop, a diamond for a branch or its otherwise, a square for a lambda.
    auto* list = ImGui::GetWindowDrawList();
    auto pos = ImGui::GetCursorScreenPos();
    auto centre = pos + ImVec2(6.0f, lineHeight * 0.5f);
    auto arrowColor = ImGui::GetColorU32(dimText);
    if (open) {
        list->AddTriangleFilled(centre + ImVec2(-4.0f, -2.0f), centre + ImVec2(4.0f, -2.0f), centre + ImVec2(0.0f, 3.0f), arrowColor);
    } else {
        list->AddTriangleFilled(centre + ImVec2(-2.0f, -4.0f), centre + ImVec2(-2.0f, 4.0f), centre + ImVec2(3.0f, 0.0f), arrowColor);
    }
    auto markCentre = centre + ImVec2(16.0f, 0.0f);
    auto markColor = ImGui::GetColorU32(structureText);
    switch (row.group) {
        case FlowGroupKind::Loop:
            list->AddCircle(markCentre, 4.5f, markColor, 12, 1.5f);
            break;
        case FlowGroupKind::Branch:
        case FlowGroupKind::Otherwise:
            list->AddQuad(markCentre + ImVec2(0.0f, -5.0f), markCentre + ImVec2(5.0f, 0.0f), markCentre + ImVec2(0.0f, 5.0f), markCentre + ImVec2(-5.0f, 0.0f), markColor, 1.5f);
            break;
        case FlowGroupKind::Lambda:
            list->AddRect(markCentre - ImVec2(4.0f, 4.0f), markCentre + ImVec2(4.0f, 4.0f), markColor, 1.0f, 0, 1.5f);
            break;
        case FlowGroupKind::Block:
            break;
    }
    ImGui::Dummy(ImVec2(row.group == FlowGroupKind::Block ? 16.0f : 28.0f, lineHeight));
    ImGui::SameLine();
    ImGui::TextUnformatted(row.title.c_str());
    if (row.calls > 0) {
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%u %s", row.calls, row.calls == 1 ? "call" : "calls");
    }
    if (hovered) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        if (!row.comment.empty()) {
            ImGui::TextUnformatted(row.comment.c_str());
        } else {
            ImGui::TextUnformatted(row.title.c_str());
        }
        std::string decided;
        for (auto step : row.condition) {
            auto callee = flow->steps[step].callee;
            decided += (decided.empty() ? "" : ", ") + (callee != rootNode ? graph.node(callee).name : std::string("an indirect call"));
        }
        if (!decided.empty()) {
            ImGui::TextColored(dimText, "Decided by %s", decided.c_str());
        }
        ImGui::TextColored(dimText, "A %s at line %u; the code drawer shows it", std::string(flowGroupKindName(row.group)).c_str(), flow->steps[row.step].line);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

auto FlowPane::drawCall(const CodeModel& model, const CanvasState& canvas, uint32_t index, uint32_t rowIndex) -> void {
    const auto& graph = model.graph;
    auto& column = columns[index];
    const auto& state = canvas.flowColumns[index];
    const auto& row = column.outline.rows[rowIndex];
    const auto* flow = model.flow.flowOf(column.function);
    const auto& step = flow->steps[row.step];
    float lineHeight = ImGui::GetTextLineHeight();
    float indent = 16.0f * (float) row.depth;
    ImGui::PushID((int) rowIndex);
    if (row.kind == FlowRowKind::Stop) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent + 34.0f);
        ImGui::TextColored(dimText, "stops here");
        ImGui::PopID();
        return;
    }
    bool selected = state.step == (int32_t) row.step;
    // A click opens the call's callee in the next column, as the canvas flies to it.
    if (ImGui::Selectable("##call", selected, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, lineHeight))) {
        clickedColumn = (int32_t) index;
        clickedStep = (int32_t) row.step;
        clickedStepIn = true;
    }
    bool hovered = ImGui::IsItemHovered();
    if (selected) {
        auto rowMin = ImGui::GetItemRectMin();
        auto rowMax = ImGui::GetItemRectMax();
        column.stepAnchor = ImVec2(rowMax.x, (rowMin.y + rowMax.y) * 0.5f);
        column.stepDrawn = true;
        if (column.scrolledStep != state.step) {
            column.scrolledStep = state.step;
            ImGui::SetScrollHereY(0.4f);
        }
    }
    // Its change: added, or moved from where the base called it; the row is tinted and the callee's name coloured.
    bool moved = false;
    auto change = Change::None;
    if (column.change != nullptr) {
        change = row.step < column.change->stepChange.size() ? column.change->stepChange[row.step] : Change::None;
        moved = row.step < column.change->stepMoved.size() && column.change->stepMoved[row.step] != 0;
        if (moved) {
            change = Change::Changed;
        }
        changeRowFill(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), change);
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + indent);
    if (column.change != nullptr) {
        ImGui::TextColored(changeColorVec(change), "%s", change == Change::None ? " " : changeGlyph(change));
        ImGui::SameLine();
    }
    ImGui::TextColored(selected ? accent : dimText, "%3u", row.number);
    ImGui::SameLine();
    // The callee by name; its class or namespace and its library dimmed after it.
    NodeId target = !step.targets.empty() ? step.targets.front() : step.callee;
    if (step.kind == FlowKind::Indirect || target == rootNode) {
        ImGui::TextColored(dimText, "an indirect call, no callee known");
    } else {
        const auto& node = graph.node(target);
        auto scope = node.fullName.size() > node.name.size() + 2 ? node.fullName.substr(0, node.fullName.size() - node.name.size() - 2) : std::string();
        bool constructor = !scope.empty() && scope.ends_with(node.name);
        auto name = constructor ? "new " + node.name : node.name;
        if (change != Change::None) {
            ImGui::TextColored(changeColorVec(change), "%s", name.c_str());
        } else {
            ImGui::TextUnformatted(name.c_str());
        }
        ImGui::SameLine();
        auto library = graph.node(graph.ownerOf(target)).name;
        std::string where = constructor || scope == library ? std::string() : scope;
        where += (where.empty() ? "" : " · ") + library;
        ImGui::TextColored(dimText, "%s", where.c_str());
    }
    if (step.kind == FlowKind::ThreadStart && column.startsThread[row.step] >= 0 && column.program != nullptr) {
        auto t = (uint32_t) column.startsThread[row.step];
        pill(threadColor(t), "starts " + column.program->threads[t].name);
    }
    if (column.program != nullptr) {
        for (auto to : column.handsTo[row.step]) {
            pill(threadColor(to), "to " + column.program->threads[to].name);
        }
    }
    if (step.isVirtual) {
        ImGui::SameLine();
        ImGui::TextColored(structureText, "virtual");
    }
    if (moved) {
        auto from = column.movedFrom[row.step];
        pill(ImGui::ColorConvertFloat4ToU32(uistyle::changedColor), from > 0 ? std::format("moved from call {}", from) : std::string("moved"));
    }
    if (step.targets.size() > 1) {
        ImGui::SameLine();
        ImGui::TextColored(dimText, "+%zu", step.targets.size() - 1);
    }
    if (hovered && target != rootNode) {
        ImGui::BeginTooltip();
        for (auto each : step.targets.empty() ? std::vector<NodeId>{target} : step.targets) {
            ImGui::TextUnformatted(graph.node(each).fullName.c_str());
        }
        ImGui::TextColored(dimText, "Called at line %u; the code drawer shows it", step.line);
        ImGui::EndTooltip();
    }
    ImGui::PopID();
}

auto FlowPane::drawColumn(const CodeModel& model, const CanvasState& canvas, uint32_t index, ImVec2 size) -> void {
    const auto& graph = model.graph;
    auto& column = columns[index];
    const auto& state = canvas.flowColumns[index];
    const auto& node = graph.node(column.function);
    const auto& outline = column.outline;
    bool focused = canvas.flowFocus == index;
    column.stepDrawn = false;

    ImGui::PushID((int) index);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, focused ? IM_COL32(0x22, 0x27, 0x30, 0xff) : IM_COL32(0x1b, 0x1f, 0x26, 0xff));
    ImGui::PushStyleColor(ImGuiCol_Border, focused ? focusBorder : ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0f);
    if (ImGui::BeginChild("##column", size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        column.titleAnchor = ImGui::GetCursorScreenPos() + ImVec2(-ImGui::GetStyle().WindowPadding.x, ImGui::GetTextLineHeight() * 0.6f);
        ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.15f);
        ImGui::TextUnformatted(node.fullName.c_str());
        ImGui::PopFont();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Open %s in the code pane", node.name.c_str());
        }
        if (ImGui::IsItemClicked()) {
            clickedColumn = (int32_t) index;
            clickedTitle = true;
        }
        std::string threads;
        if (column.program != nullptr) {
            for (auto t : column.runsOn) {
                threads += (threads.empty() ? "" : ", ") + column.program->threads[t].name;
            }
        }
        ImGui::TextColored(dimText,
                           "%s · %zu %s%s",
                           graph.node(graph.ownerOf(column.function)).name.c_str(),
                           outline.calls.size(),
                           outline.calls.size() == 1 ? "call" : "calls",
                           threads.empty() ? "" : std::format(" · runs on {}", threads).c_str());
        if (column.change != nullptr) {
            ImGui::TextColored(changeColorVec(Change::Changed), "%s", changeGlyph(Change::Changed));
            ImGui::SameLine();
            ImGui::TextColored(dimText, "calls");
            lineCounts(column.change->added, column.change->removed);
            if (column.change->moved > 0) {
                ImGui::SameLine();
                ImGui::TextColored(uistyle::changedColor, "~%u moved", column.change->moved);
            }
        } else if (column.changesFor != nullptr) {
            ImGui::TextColored(dimText, "unchanged against the base");
        }
        ImGui::Separator();
        if (ImGui::BeginChild("##rows", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            // A row shows when every group it is in is open.
            // With Changed only, the rows the change did not touch are left out too.
            std::vector<uint8_t> hidden(outline.rows.size(), 0);
            bool changedOnly = canvas.flowChangedOnly && column.change != nullptr;
            if (column.change != nullptr && column.changesFor != nullptr) {
                drawRemoved(column, *column.changesFor, -1, 0);
            }
            for (size_t r = 0; r < outline.rows.size(); r++) {
                const auto& row = outline.rows[r];
                auto parent = row.parent;
                if (parent >= 0 && (hidden[(size_t) parent] != 0 || std::ranges::binary_search(state.closed, (uint32_t) parent))) {
                    hidden[r] = 1;
                    continue;
                }
                if (changedOnly && column.rowChanged[r] == 0) {
                    hidden[r] = 1;
                    continue;
                }
                if (row.kind == FlowRowKind::Group) {
                    drawGroup(model, canvas, index, (uint32_t) r, !std::ranges::binary_search(state.closed, (uint32_t) r));
                } else {
                    drawCall(model, canvas, index, (uint32_t) r);
                    if (column.change != nullptr && row.kind != FlowRowKind::Stop) {
                        drawRemoved(column, *column.changesFor, (int32_t) row.step, row.depth);
                    }
                }
            }
            // A selected step scrolled out of sight: the line to its callee starts at the edge it went past.
            if (state.step >= 0 && !column.stepDrawn) {
                auto clipMin = ImGui::GetWindowPos();
                auto clipMax = clipMin + ImGui::GetWindowSize();
                column.stepAnchor = ImVec2(clipMax.x, clipMin.y + 8.0f);
                if (column.scrolledStep == state.step) {
                    column.stepAnchor.y = ImGui::GetScrollY() > 0.0f ? clipMin.y + 8.0f : clipMax.y - 8.0f;
                }
            }
            if (column.stepDrawn) {
                auto clipMin = ImGui::GetWindowPos();
                auto clipMax = clipMin + ImGui::GetWindowSize();
                column.stepAnchor.x = std::min(column.stepAnchor.x, clipMax.x);
                column.stepAnchor.y = std::clamp(column.stepAnchor.y, clipMin.y + 4.0f, clipMax.y - 4.0f);
            }
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::PopID();
}

auto FlowPane::handleKeys(const CodeModel& model, CanvasState& canvas) -> bool {
    auto* column = canvas.focusedFlow();
    // With Alt held the arrows go back and forward through the selections (the window's toolbar).
    if (column == nullptr || ImGui::GetIO().KeyAlt) {
        return true;
    }
    const auto* flow = model.flow.flowOf(column->function);
    auto outline = outlineOf(model.graph, *flow);
    bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    if (down || up) {
        const auto& calls = outline.calls;
        if (!calls.empty()) {
            auto it = std::ranges::find(calls, (uint32_t) column->step);
            size_t position = 0;
            if (it != calls.end()) {
                position = (size_t) (it - calls.begin());
                if (down) {
                    position = std::min(position + 1, calls.size() - 1);
                } else {
                    position = position > 0 ? position - 1 : 0;
                }
            }
            selectFlowStepIndex(model, canvas, (int32_t) calls[position]);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
        stepIn(model, canvas);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && canvas.flowFocus > 0) {
        focusFlowColumn(model, canvas, canvas.flowFocus - 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
        stepBack(model, canvas);
    }
    // Escape takes the flow out; the pane stays where it is, empty.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        clearFlow(canvas);
        return false;
    }
    return true;
}

// The pane with no flow: what opens one, and the selection's flow when it has one.
auto FlowPane::drawEmpty(const CodeModel& model, CanvasState& canvas) -> void {
    ImGui::TextColored(accent, "FLOW");
    ImGui::SameLine();
    ImGui::TextColored(dimText, "No flow open. Double-click a function on the canvas, or select one and open its flow here.");
    if (canvas.selected == rootNode || model.flow.flowOf(canvas.selected) == nullptr) {
        return;
    }
    if (ImGui::Button(std::format("Open the flow of {}", model.graph.node(canvas.selected).fullName).c_str())) {
        openFlow(model, canvas, canvas.selected);
    }
}

auto FlowPane::draw(const CodeModel& model, CanvasState& canvas, const ChangeSet* changes) -> void {
    // A reindex can take a column's function away: the pane is left empty.
    for (const auto& state : canvas.flowColumns) {
        if (model.flow.flowOf(state.function) == nullptr) {
            clearFlow(canvas);
            break;
        }
    }
    if (canvas.flowColumns.empty()) {
        drawEmpty(model, canvas);
        return;
    }
    auto& io = ImGui::GetIO();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput) {
        if (!handleKeys(model, canvas)) {
            return;
        }
    }
    update(model, canvas, changes);
    const auto& graph = model.graph;

    // The trail: every column's function, the focused one lit; a click focuses it.
    ImGui::TextColored(accent, "FLOW");
    for (uint32_t c = 0; c < canvas.flowColumns.size(); c++) {
        ImGui::SameLine();
        if (c > 0) {
            ImGui::TextColored(dimText, "›");
            ImGui::SameLine();
        }
        bool focused = canvas.flowFocus == c;
        if (focused) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::SmallButton(std::format("{}##trail{}", graph.node(canvas.flowColumns[c].function).name, c).c_str())) {
            clickedColumn = (int32_t) c;
        }
        if (focused) {
            ImGui::PopStyleColor();
        }
    }
    if (changes != nullptr) {
        ImGui::SameLine();
        uistyle::checkbox("Changed only", &canvas.flowChangedOnly);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Show only the calls and groups the change touched, and the calls it removed");
        }
    }
    const char* hint = "Click or Enter steps in · Left, Backspace back · Up, Down: calls · hand-offs inferred";
    // The pane closes by its tab's close button; Escape empties it.
    float hintX = ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(hint).x;
    ImGui::SameLine();
    if (ImGui::GetCursorPosX() < hintX) {
        ImGui::SetCursorPosX(hintX);
        ImGui::TextColored(dimText, "%s", hint);
    } else {
        ImGui::NewLine();
    }

    // The columns, side by side, scrolled sideways to keep the focused one in sight. Two fit the pane: the focused column and its caller.
    if (ImGui::BeginChild("##columns", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        float gap = 40.0f;
        float width = std::clamp((ImGui::GetContentRegionAvail().x - gap) * 0.5f, 360.0f, 560.0f);
        float height = ImGui::GetContentRegionAvail().y;
        if ((width + gap) * (float) columns.size() - gap > ImGui::GetContentRegionAvail().x) {
            height -= ImGui::GetStyle().ScrollbarSize;
        }
        for (uint32_t c = 0; c < columns.size(); c++) {
            if (c > 0) {
                ImGui::SameLine(0.0f, gap);
            }
            drawColumn(model, canvas, c, ImVec2(width, height));
            bool moved = scrolledFocus != canvas.flowFocus || scrolledCount != columns.size();
            if (c == canvas.flowFocus && moved) {
                scrolledFocus = canvas.flowFocus;
                scrolledCount = columns.size();
                auto itemMin = ImGui::GetItemRectMin();
                auto itemMax = ImGui::GetItemRectMax();
                auto windowMin = ImGui::GetWindowPos();
                auto windowMax = windowMin + ImGui::GetWindowSize();
                if (itemMax.x > windowMax.x) {
                    ImGui::SetScrollHereX(1.0f);
                } else if (itemMin.x < windowMin.x) {
                    ImGui::SetScrollHereX(0.0f);
                }
            }
        }
        // A drag sideways, begun anywhere in the columns but on a scrollbar, scrolls them; a press that moved past the drag threshold is not
        // a click.
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
            panning = !pressedScrollbar();
            panned = false;
            panStartScroll = ImGui::GetScrollX();
        }
        if (panning && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            float delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).x;
            if (std::abs(delta) > 0.0f) {
                panned = true;
            }
            if (panned) {
                ImGui::SetScrollX(std::clamp(panStartScroll - delta, 0.0f, ImGui::GetScrollMaxX()));
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
        } else {
            panning = false;
        }

        // A call's line to its callee's column.
        auto* list = ImGui::GetWindowDrawList();
        for (size_t c = 0; c + 1 < columns.size(); c++) {
            if (canvas.flowColumns[c].step < 0) {
                continue;
            }
            auto from = columns[c].stepAnchor;
            auto to = columns[c + 1].titleAnchor;
            float bend = (to.x - from.x) * 0.5f;
            list->AddBezierCubic(from, from + ImVec2(bend, 0.0f), to - ImVec2(bend, 0.0f), to, connectorColor, 1.5f);
            list->AddCircleFilled(from, 3.0f, connectorColor);
        }
    }
    ImGui::EndChild();

    // Clicks change the columns, so they are taken after the columns are drawn.
    if (clickedColumn >= 0 && !panned) {
        focusFlowColumn(model, canvas, (uint32_t) clickedColumn);
        // A column's title opens its function in the code pane.
        if (clickedTitle) {
            canvas.showCode(canvas.flowColumns[(size_t) clickedColumn].function);
        }
        if (clickedGroup >= 0) {
            const auto& closed = canvas.focusedFlow()->closed;
            setFlowGroup(model, canvas, (uint32_t) clickedGroup, std::ranges::binary_search(closed, (uint32_t) clickedGroup));
        }
        if (clickedStep >= 0) {
            selectFlowStepIndex(model, canvas, clickedStep);
        }
        if (clickedStepIn) {
            stepIn(model, canvas);
        }
    }
    clickedColumn = -1;
    clickedTitle = false;
    clickedStep = -1;
    clickedGroup = -1;
    clickedStepIn = false;
}
