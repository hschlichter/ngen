#define IMGUI_DEFINE_MATH_OPERATORS
#include "flowpane.h"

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
const ImVec4 commentText(0.50f, 0.62f, 0.50f, 1.0f);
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

auto FlowPane::update(const CodeModel& model, const CanvasState& canvas) -> void {
    if (cachedModel != &model) {
        cachedModel = &model;
        columns.clear();
    }
    columns.resize(canvas.flowColumns.size());
    for (size_t c = 0; c < columns.size(); c++) {
        auto& column = columns[c];
        const auto& state = canvas.flowColumns[c];
        const auto* flow = model.flow.flowOf(state.function);
        if (column.function != state.function) {
            column = Column{};
            column.function = state.function;
            column.folds = foldsOf(model.graph, *flow);
            const auto& steps = flow->steps;
            column.children.assign(steps.size() + 1, {});
            for (size_t i = 0; i < steps.size(); i++) {
                if (steps[i].kind != FlowKind::Address) {
                    column.children[(size_t) (steps[i].parent + 1)].push_back((uint32_t) i);
                }
            }
            // Which threads run this function, and which threads each call hands work to: the hand-offs whose writer the call reaches, on
            // a thread this function runs on.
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
        }
        if (column.numberedFold != state.fold) {
            column.numberedFold = state.fold;
            column.numbers.assign(flow->steps.size(), 0);
            if (state.fold >= 0 && state.fold < (int32_t) column.folds.size()) {
                const auto& calls = column.folds[(size_t) state.fold].calls;
                for (size_t i = 0; i < calls.size(); i++) {
                    column.numbers[calls[i]] = (uint32_t) i + 1;
                }
            }
        }
    }
}

auto FlowPane::drawStep(const CodeModel& model, const CanvasState& canvas, uint32_t index, uint32_t stepIndex, int depth) -> void {
    const auto& graph = model.graph;
    auto& column = columns[index];
    const auto& state = canvas.flowColumns[index];
    const auto& step = model.flow.flowOf(column.function)->steps[stepIndex];
    float indent = 14.0f * (float) depth;
    ImGui::PushID((int) stepIndex);
    switch (step.kind) {
        case FlowKind::Block: {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
            auto line = step.comment.substr(0, step.comment.find('\n'));
            ImGui::TextColored(commentText, "// %s", line.c_str());
            if (ImGui::IsItemHovered() && line.size() < step.comment.size()) {
                ImGui::SetTooltip("%s", step.comment.c_str());
            }
            break;
        }
        case FlowKind::Loop:
        case FlowKind::Branch:
        case FlowKind::Else: {
            if (!step.comment.empty()) {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
                auto line = step.comment.substr(0, step.comment.find('\n'));
                ImGui::TextColored(commentText, "// %s", line.c_str());
            }
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
            ImGui::TextColored(structureText, "%s", step.text.c_str());
            break;
        }
        case FlowKind::Lambda: {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
            if (step.callee != rootNode) {
                ImGui::TextColored(dimText, "lambda, passed to %s", graph.node(step.callee).fullName.c_str());
            } else {
                ImGui::TextColored(dimText, "lambda");
            }
            break;
        }
        case FlowKind::Return: {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
            ImGui::TextColored(dimText, "%s", step.text.empty() ? "return" : step.text.c_str());
            break;
        }
        case FlowKind::Call:
        case FlowKind::Indirect:
        case FlowKind::ThreadStart: {
            bool selected = state.step == (int32_t) stepIndex;
            float lineHeight = ImGui::GetTextLineHeight();
            // A click opens the call's callee in the next column, as the canvas flies to it.
            if (ImGui::Selectable("##step", selected, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, lineHeight))) {
                clickedColumn = (int32_t) index;
                clickedStep = (int32_t) stepIndex;
                clickedStepIn = true;
            }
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
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + indent);
            auto number = column.numbers[stepIndex];
            if (number > 0) {
                ImGui::TextColored(selected ? accent : dimText, "%3u", number);
            } else {
                ImGui::TextColored(dimText, "   ");
            }
            // The threads a call hands work to, before its code: a long call is clipped by the column, its hand-offs are not.
            if (column.program != nullptr) {
                for (auto to : column.handsTo[stepIndex]) {
                    pill(threadColor(to), "to " + column.program->threads[to].name);
                }
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(step.text.c_str());
            if (step.kind == FlowKind::Indirect) {
                ImGui::SameLine();
                ImGui::TextColored(dimText, "indirect: no callee known");
            } else if (step.kind == FlowKind::ThreadStart) {
                if (column.startsThread[stepIndex] >= 0 && column.program != nullptr) {
                    auto t = (uint32_t) column.startsThread[stepIndex];
                    pill(threadColor(t), "starts " + column.program->threads[t].name);
                }
            } else if (!step.targets.empty()) {
                ImGui::SameLine();
                const auto& target = graph.node(step.targets.front());
                auto owner = graph.ownerOf(step.targets.front());
                auto more = step.targets.size() > 1 ? std::format(" +{}", step.targets.size() - 1) : std::string();
                ImGui::TextColored(dimText, "› %s [%s]%s%s", target.fullName.c_str(), graph.node(owner).name.c_str(), more.c_str(), step.isVirtual ? " virtual" : "");
            }
            break;
        }
        case FlowKind::Address:
            break;
    }
    ImGui::PopID();
    for (auto child : column.children[(size_t) stepIndex + 1]) {
        drawStep(model, canvas, index, child, depth + 1);
    }
}

auto FlowPane::drawColumn(const CodeModel& model, const CanvasState& canvas, uint32_t index, ImVec2 size) -> void {
    const auto& graph = model.graph;
    auto& column = columns[index];
    const auto& state = canvas.flowColumns[index];
    const auto& node = graph.node(column.function);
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
        if (ImGui::IsItemClicked()) {
            clickedColumn = (int32_t) index;
        }
        std::string threads;
        if (column.program != nullptr) {
            for (auto t : column.runsOn) {
                threads += (threads.empty() ? "" : ", ") + column.program->threads[t].name;
            }
        }
        ImGui::TextColored(dimText,
                           "%s:%u · %s%s",
                           node.definition.path.c_str(),
                           node.definition.beginLine,
                           graph.node(graph.ownerOf(column.function)).name.c_str(),
                           threads.empty() ? "" : std::format(" · runs on {}", threads).c_str());
        for (size_t i = 0; i < column.folds.size(); i++) {
            if (i > 0) {
                ImGui::SameLine();
            }
            bool on = state.fold == (int32_t) i;
            if (on) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            }
            const auto& title = column.folds[i].title;
            auto label = std::format("{} · {}##fold{}", title.size() > 28 ? title.substr(0, 26) + "…" : title, column.folds[i].calls.size(), i);
            if (ImGui::SmallButton(label.c_str())) {
                clickedColumn = (int32_t) index;
                clickedFold = (int32_t) i;
            }
            if (on) {
                ImGui::PopStyleColor();
            }
        }
        if (state.fold >= 0 && state.fold < (int32_t) column.folds.size() && !column.folds[(size_t) state.fold].comment.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(commentText, "// %s", column.folds[(size_t) state.fold].comment.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Separator();
        if (ImGui::BeginChild("##steps", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            if (state.fold >= 0 && state.fold < (int32_t) column.folds.size()) {
                for (auto root : column.folds[(size_t) state.fold].roots) {
                    drawStep(model, canvas, index, root, 0);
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
    if (column == nullptr) {
        return true;
    }
    const auto* flow = model.flow.flowOf(column->function);
    auto folds = foldsOf(model.graph, *flow);
    bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    if ((down || up) && column->fold >= 0 && column->fold < (int32_t) folds.size()) {
        const auto& calls = folds[(size_t) column->fold].calls;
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
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        closeFlow(canvas);
        return false;
    }
    return true;
}

auto FlowPane::draw(const CodeModel& model, CanvasState& canvas) -> void {
    for (const auto& state : canvas.flowColumns) {
        if (model.flow.flowOf(state.function) == nullptr) {
            closeFlow(canvas);
            return;
        }
    }
    if (canvas.flowColumns.empty()) {
        return;
    }
    auto& io = ImGui::GetIO();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput) {
        if (!handleKeys(model, canvas)) {
            return;
        }
    }
    update(model, canvas);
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
    const char* hint = "Click or Enter steps in · Left, Backspace back · Up, Down: steps · hand-offs inferred";
    float closeWidth = ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    float hintX = ImGui::GetContentRegionMax().x - closeWidth - ImGui::GetStyle().ItemSpacing.x - ImGui::CalcTextSize(hint).x;
    ImGui::SameLine();
    if (ImGui::GetCursorPosX() < hintX) {
        ImGui::SetCursorPosX(hintX);
        ImGui::TextColored(dimText, "%s", hint);
        ImGui::SameLine();
    }
    ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - closeWidth);
    if (ImGui::SmallButton("Close")) {
        closeFlow(canvas);
        return;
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
        if (clickedFold >= 0) {
            auto* column = canvas.focusedFlow();
            if (column->fold != clickedFold) {
                column->fold = clickedFold;
                column->step = -1;
                canvas.flowColumns.resize(canvas.flowFocus + 1);
            }
        }
        if (clickedStep >= 0) {
            selectFlowStepIndex(model, canvas, clickedStep);
        }
        if (clickedStepIn) {
            stepIn(model, canvas);
        }
    }
    clickedColumn = -1;
    clickedStep = -1;
    clickedFold = -1;
    clickedStepIn = false;
}
