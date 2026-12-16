#define IMGUI_DEFINE_MATH_OPERATORS
#include "flowcard.h"

#include "codelayout.h"
#include "flowlayer.h"
#include "flownav.h"
#include "uistyle.h"

#include <algorithm>
#include <format>
#include <imgui.h>

namespace {

const ImVec4 dimText(0.54f, 0.57f, 0.62f, 1.0f);
const ImVec4 accent(0.44f, 0.73f, 0.98f, 1.0f);
const ImVec4 structureText(0.77f, 0.65f, 0.96f, 1.0f);
const ImVec4 commentText(0.50f, 0.62f, 0.50f, 1.0f);
constexpr ImU32 leaderColor = IM_COL32(0x70, 0xba, 0xfa, 0x90);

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

auto FlowCard::update(const CodeModel& model, const CanvasState& canvas) -> void {
    const auto* flow = model.flow.flowOf(canvas.flowNode);
    if (cachedModel != &model || cachedFunction != canvas.flowNode) {
        cachedModel = &model;
        cachedFunction = canvas.flowNode;
        numberedFold = -2;
        scrolledStep = -2;
        folds = foldsOf(model.graph, *flow);
        const auto& steps = flow->steps;
        children.assign(steps.size() + 1, {});
        for (size_t i = 0; i < steps.size(); i++) {
            if (steps[i].kind != FlowKind::Address) {
                children[(size_t) (steps[i].parent + 1)].push_back((uint32_t) i);
            }
        }
        // Which threads run this function, and which threads each call hands work to: the hand-offs whose writer the call reaches, on a
        // thread this function runs on.
        program = threadsProgramFor(model, canvas, canvas.flowNode);
        handsTo.assign(steps.size(), {});
        startsThread.assign(steps.size(), -1);
        runsOn.clear();
        if (program != nullptr) {
            uint64_t mask = 0;
            if (auto it = program->threadMask.find(canvas.flowNode); it != program->threadMask.end()) {
                mask = it->second;
            }
            for (uint32_t t = 0; t < program->threads.size(); t++) {
                if ((mask & (uint64_t{1} << t)) != 0) {
                    runsOn.push_back(t);
                }
                if (program->threads[t].startedIn == canvas.flowNode && program->threads[t].startStep >= 0 &&
                    program->threads[t].startStep < (int32_t) steps.size()) {
                    startsThread[(size_t) program->threads[t].startStep] = (int32_t) t;
                }
            }
            for (size_t i = 0; i < steps.size(); i++) {
                handsTo[i] = stepHandsTo(model, *program, canvas.flowNode, steps[i]);
            }
        }
    }
    if (numberedFold != canvas.flowFold) {
        numberedFold = canvas.flowFold;
        numbers.assign(flow->steps.size(), 0);
        if (canvas.flowFold >= 0 && canvas.flowFold < (int32_t) folds.size()) {
            const auto& calls = folds[(size_t) canvas.flowFold].calls;
            for (size_t i = 0; i < calls.size(); i++) {
                numbers[calls[i]] = (uint32_t) i + 1;
            }
        }
    }
}

auto FlowCard::drawStep(const CodeModel& model, CanvasState& canvas, uint32_t index, int depth) -> void {
    const auto& graph = model.graph;
    const auto& step = model.flow.flowOf(canvas.flowNode)->steps[index];
    float indent = 14.0f * (float) depth;
    ImGui::PushID((int) index);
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
            bool selected = canvas.flowStep == (int32_t) index;
            float lineHeight = ImGui::GetTextLineHeight();
            if (ImGui::Selectable("##step", selected, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, lineHeight))) {
                canvas.flowStep = (int32_t) index;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    pendingStepIn = true;
                }
            }
            if (selected && scrolledStep != canvas.flowStep) {
                scrolledStep = canvas.flowStep;
                ImGui::SetScrollHereY(0.4f);
            }
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + indent);
            auto number = numbers[index];
            if (number > 0) {
                ImGui::TextColored(selected ? accent : dimText, "%3u", number);
            } else {
                ImGui::TextColored(dimText, "   ");
            }
            // The threads a call hands work to, before its code: a long call is clipped by the card, its hand-offs are not.
            if (program != nullptr) {
                for (auto to : handsTo[index]) {
                    pill(threadColor(to), "to " + program->threads[to].name);
                }
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(step.text.c_str());
            if (step.kind == FlowKind::Indirect) {
                ImGui::SameLine();
                ImGui::TextColored(dimText, "indirect: no callee known");
            } else if (step.kind == FlowKind::ThreadStart) {
                if (startsThread[index] >= 0 && program != nullptr) {
                    auto t = (uint32_t) startsThread[index];
                    pill(threadColor(t), "starts " + program->threads[t].name);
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
    for (auto child : children[(size_t) index + 1]) {
        drawStep(model, canvas, child, depth + 1);
    }
}

auto FlowCard::draw(const CodeModel& model, CanvasState& canvas, const CanvasView& view) -> void {
    if (canvas.flowNode == rootNode) {
        return;
    }
    const auto* flow = model.flow.flowOf(canvas.flowNode);
    if (flow == nullptr) {
        closeFlow(canvas);
        return;
    }
    update(model, canvas);
    const auto& graph = model.graph;
    auto& io = ImGui::GetIO();

    // Keys, while the canvas or the card has focus.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput) {
        const std::vector<uint32_t>* calls = nullptr;
        if (canvas.flowFold >= 0 && canvas.flowFold < (int32_t) folds.size()) {
            calls = &folds[(size_t) canvas.flowFold].calls;
        }
        if (calls != nullptr && !calls->empty() && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow))) {
            auto it = std::ranges::find(*calls, (uint32_t) canvas.flowStep);
            size_t position = it != calls->end() ? (size_t) (it - calls->begin()) : 0;
            if (it != calls->end() && ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
                position = std::min(position + 1, calls->size() - 1);
            } else if (it != calls->end()) {
                position = position > 0 ? position - 1 : 0;
            }
            canvas.flowStep = (int32_t) (*calls)[position];
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
            stepIn(model, canvas);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
            stepBack(model, canvas);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            closeFlow(canvas);
            return;
        }
        update(model, canvas);
    }

    // Beside the function's chip, right of it, or left when the right has no room, or pinned to the canvas's right edge.
    float height = std::min(view.size.y - 56.0f, 600.0f);
    auto place = rowOf(graph, model.layout, canvas.flowNode);
    ImVec2 pos(view.origin.x + view.size.x - width - 12.0f, view.origin.y + 44.0f);
    ImVec2 rowEnd;
    bool rowShown = false;
    if (place) {
        const auto& chip = model.layout.chips[place->chip];
        auto chipRight = view.toScreen(chip.x + chip.width, 0.0f).x;
        auto chipLeft = view.toScreen(chip.x, 0.0f).x;
        rowEnd = view.toScreen(place->x1, (place->y0 + place->y1) * 0.5f);
        rowShown = view.contains(rowEnd);
        if (rowShown) {
            pos = ImVec2(chipRight + 28.0f, rowEnd.y - 70.0f);
            if (pos.x + width > view.origin.x + view.size.x - 8.0f) {
                pos.x = chipLeft - 28.0f - width;
            }
            if (pos.x < view.origin.x + 8.0f) {
                pos.x = view.origin.x + view.size.x - width - 12.0f;
            }
        }
    }
    pos.y = std::clamp(pos.y, view.origin.y + 44.0f, std::max(view.origin.y + 44.0f, view.origin.y + view.size.y - height - 8.0f));
    if (rowShown) {
        float edge = pos.x > rowEnd.x ? pos.x : pos.x + width;
        auto* list = ImGui::GetWindowDrawList();
        list->AddLine(rowEnd, ImVec2(edge, std::clamp(rowEnd.y, pos.y + 12.0f, pos.y + height - 12.0f)), leaderColor, 1.5f);
        list->AddCircleFilled(rowEnd, 4.0f, leaderColor);
    }

    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0x1b, 0x1f, 0x26, 0xf4));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
    if (ImGui::BeginChild("##flowcard", ImVec2(width, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        if (!canvas.flowTrail.empty()) {
            const auto& from = graph.node(canvas.flowTrail.back().function);
            if (ImGui::SmallButton(std::format("‹ back to {}", from.fullName).c_str())) {
                stepBack(model, canvas);
                update(model, canvas);
            }
            ImGui::SameLine();
            ImGui::TextColored(dimText, "depth %zu", canvas.flowTrail.size());
        }
        ImGui::TextColored(accent, "FLOW");
        ImGui::SameLine(width - 60.0f);
        if (ImGui::SmallButton("Close")) {
            closeFlow(canvas);
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            return;
        }
        ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.2f);
        ImGui::TextUnformatted(graph.node(canvas.flowNode).fullName.c_str());
        ImGui::PopFont();
        const auto& node = graph.node(canvas.flowNode);
        std::string threads;
        if (program != nullptr) {
            for (auto t : runsOn) {
                threads += (threads.empty() ? "" : ", ") + program->threads[t].name;
            }
        }
        ImGui::TextColored(dimText, "%s:%u%s", node.definition.path.c_str(), node.definition.beginLine, threads.empty() ? "" : std::format(" · runs on {}", threads).c_str());
        for (size_t i = 0; i < folds.size(); i++) {
            if (i > 0) {
                ImGui::SameLine();
            }
            bool on = canvas.flowFold == (int32_t) i;
            if (on) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            }
            auto label = std::format("{} · {}##fold{}", folds[i].title.size() > 28 ? folds[i].title.substr(0, 26) + "…" : folds[i].title, folds[i].calls.size(), i);
            if (ImGui::SmallButton(label.c_str())) {
                canvas.flowFold = (int32_t) i;
                canvas.flowStep = -1;
                update(model, canvas);
            }
            if (on) {
                ImGui::PopStyleColor();
            }
        }
        if (canvas.flowFold >= 0 && canvas.flowFold < (int32_t) folds.size() && !folds[(size_t) canvas.flowFold].comment.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(commentText, "// %s", folds[(size_t) canvas.flowFold].comment.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Separator();
        if (ImGui::BeginChild("##steps", ImVec2(0.0f, -ImGui::GetTextLineHeightWithSpacing()), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            if (canvas.flowFold >= 0 && canvas.flowFold < (int32_t) folds.size()) {
                for (auto root : folds[(size_t) canvas.flowFold].roots) {
                    drawStep(model, canvas, root, 0);
                }
            }
        }
        ImGui::EndChild();
        if (pendingStepIn) {
            pendingStepIn = false;
            stepIn(model, canvas);
        }
        ImGui::TextColored(dimText, "Enter steps in · Backspace back · Up, Down: steps · hand-offs inferred");
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}
