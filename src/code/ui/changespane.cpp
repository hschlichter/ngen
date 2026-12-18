#define IMGUI_DEFINE_MATH_OPERATORS
#include "changespane.h"

#include "changemarks.h"
#include "codecanvas.h"
#include "diffjson.h"
#include "flownav.h"
#include "uistyle.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <string>

namespace {

constexpr ImVec4 dimText(0.54f, 0.57f, 0.62f, 1.0f);
constexpr ImVec4 accent(0.44f, 0.73f, 0.98f, 1.0f);
constexpr ImVec4 errorText(1.0f, 0.45f, 0.4f, 1.0f);
constexpr size_t listLimit = 300;

// A node of the graph a change is in, by its full name: the head's for what the change added, the base's for what it removed.
auto nameIn(const ChangeSet& changes, Change change, NodeId id) -> const std::string& {
    const auto& graph = change == Change::Removed ? changes.base->graph : changes.head->graph;
    return graph.node(id).fullName;
}

// Selects a node and moves the canvas to it: a symbol's row, or a target or file framed.
auto selectAndFly(const CodeGraph& graph, CanvasState& canvas, NodeId id) -> void {
    canvas.selected = id;
    if (isSymbol(graph.node(id).kind)) {
        canvas.flyRequested = true;
        canvas.flySymbol = id;
        return;
    }
    canvas.frameRequested = true;
    canvas.frameNode = id;
}

// A symbol's kind as a small square in its colour, before its name.
auto kindSwatch(NodeKind kind) -> void {
    auto pos = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddRectFilled(pos + ImVec2(0.0f, h * 0.3f), pos + ImVec2(7.0f, h * 0.3f + 7.0f), kindColor(kind), 1.5f);
    ImGui::Dummy(ImVec2(7.0f, h));
    ImGui::SameLine();
}

auto header(const char* title, size_t count, bool open = true) -> bool {
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    bool shown = ImGui::CollapsingHeader(std::format("{} · {}###{}", title, count, title).c_str(), open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    ImGui::PopStyleColor();
    return shown;
}

} // namespace

auto ChangesPane::update(const std::shared_ptr<const ChangeSet>& made) -> void {
    if (cached == made) {
        return;
    }
    cached = made;
    const auto& changes = *made;
    owners.clear();
    removedFiles.clear();
    filesByChange.clear();
    flows.clear();
    const auto& head = changes.head->graph;
    const auto& base = changes.base->graph;

    // The base's symbols by the head file their file matches.
    std::map<NodeId, std::vector<NodeId>> removedByFile;
    for (const auto& change : changes.removed) {
        const auto& node = base.node(change.base);
        if (isSymbol(node.kind)) {
            auto file = changes.headOf.find(base.fileOf(change.base));
            if (file != changes.headOf.end()) {
                removedByFile[file->second].push_back(change.base);
            }
            continue;
        }
        removedFiles.push_back(change.base);
        if (node.kind == NodeKind::File) {
            filesByChange.emplace_back(change.base, Change::Removed);
        }
    }
    std::map<NodeId, std::map<NodeId, File>> byOwner;
    for (const auto& [id, change] : changes.changed) {
        const auto& node = head.node(id);
        if (node.kind == NodeKind::Target || node.kind == NodeKind::HeaderGroup) {
            byOwner[id];
        } else if (node.kind == NodeKind::File) {
            byOwner[head.ownerOf(id)][id].id = id;
            if (change.change == Change::Added) {
                filesByChange.emplace_back(id, Change::Added);
            }
        } else if (isSymbol(node.kind)) {
            auto file = head.fileOf(id);
            auto& entry = byOwner[head.ownerOf(file)][file];
            entry.id = file;
            entry.symbols.push_back(id);
        }
    }
    for (auto& [file, ids] : removedByFile) {
        auto& entry = byOwner[head.ownerOf(file)][file];
        entry.id = file;
        entry.removed = ids;
    }
    // Symbols in the order they are declared, as the canvas lists them.
    auto declared = [](const CodeGraph& graph) {
        return [&graph](NodeId a, NodeId b) {
            const auto& left = graph.node(a).declaration;
            const auto& right = graph.node(b).declaration;
            if (left.path != right.path) {
                return left.path < right.path;
            }
            return left.beginLine < right.beginLine;
        };
    };
    for (auto& [owner, files] : byOwner) {
        Owner entry{.id = owner, .files = {}};
        for (auto& [file, each] : files) {
            std::ranges::sort(each.symbols, declared(head));
            std::ranges::sort(each.removed, declared(base));
            // Named by its files that changed (all of them when none did: a file only its includes changed), in its folder.
            auto code = codeFilesOf(head, file);
            for (const auto& path : code) {
                if (const auto* diff = fileDiffOf(changes, path.path)) {
                    each.paths.push_back(diff);
                }
            }
            for (const auto& path : code) {
                if (!each.paths.empty() && fileDiffOf(changes, path.path) == nullptr) {
                    continue;
                }
                auto name = std::filesystem::path(path.path).filename().string();
                each.label += (each.label.empty() ? "" : ", ") + name;
                if (each.folder.empty()) {
                    each.folder = std::filesystem::path(path.path).parent_path().string() + "/";
                }
            }
            if (each.label.empty()) {
                each.label = head.node(file).name;
            }
            entry.files.push_back(std::move(each));
        }
        std::ranges::sort(entry.files, [&head](const File& a, const File& b) {
            return head.node(a.id).fullName < head.node(b.id).fullName;
        });
        owners.push_back(std::move(entry));
    }
    std::ranges::sort(owners, [&head](const Owner& a, const Owner& b) {
        return head.node(a.id).fullName < head.node(b.id).fullName;
    });
    std::ranges::sort(filesByChange, [&changes](const auto& a, const auto& b) {
        return nameIn(changes, a.second, a.first) < nameIn(changes, b.second, b.first);
    });
    for (const auto& [function, change] : changes.flows) {
        flows.push_back(&change);
    }
    std::ranges::sort(flows, [&head](const FlowChange* a, const FlowChange* b) {
        return head.node(a->function).fullName < head.node(b->function).fullName;
    });
}

auto ChangesPane::nodeRow(const ChangeSet& changes, CanvasState& canvas, NodeId id, const char* label) -> void {
    const auto& graph = changes.head->graph;
    const auto* change = nodeChangeOf(changes, id);
    const auto kind = graph.node(id).kind;
    ImGui::PushID((int) id);
    // Each level its own look: a target on a dark band, as its box is darker than the panel on the canvas; a file on a band lighter than
    // the panel, as its chip is lighter than its box; a symbol with its kind's colour, as its bar has.
    bool owner = kind == NodeKind::Target || kind == NodeKind::HeaderGroup;
    bool file = kind == NodeKind::File;
    if (owner || file) {
        auto min = ImGui::GetCursorScreenPos() - ImVec2(4.0f, 1.0f);
        auto max = ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x, min.y + ImGui::GetTextLineHeight() + 2.0f);
        auto* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(min, max, owner ? IM_COL32(0x22, 0x26, 0x2e, 0xff) : IM_COL32(0x45, 0x4e, 0x5e, 0xff), 3.0f);
        if (owner) {
            list->AddRect(min, max, IM_COL32(0x3a, 0x41, 0x50, 0xff), 3.0f);
        }
    }
    changeMark(change != nullptr ? change->change : Change::None);
    if (isSymbol(kind)) {
        kindSwatch(kind);
    }
    if (owner || file) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0xff, 0xff, 0xff, 0xff));
    }
    auto size = ImGui::CalcTextSize(label);
    if (ImGui::Selectable(label, canvas.selected == id, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap, ImVec2(size.x, 0.0f))) {
        selectAndFly(graph, canvas, id);
        // A change is read as a diff: the code drawer, which follows the selection, shows it in Diff mode, at the node's first change.
        canvas.drawerMode = DrawerMode::Diff;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            openNode(*changes.head, canvas, id);
        }
    }
    if (owner || file) {
        ImGui::PopStyleColor();
    }
    rowHovered = ImGui::IsItemHovered();
    if (change != nullptr && (change->linesAdded > 0 || change->linesRemoved > 0)) {
        lineCounts(change->linesAdded, change->linesRemoved);
    }
    if (change != nullptr && change->signature) {
        ImGui::SameLine();
        ImGui::TextColored(dimText, "signature");
    }
    ImGui::PopID();
}

auto ChangesPane::drawCompare(CodeProject& project, CanvasState& canvas) -> void {
    ImGui::TextColored(accent, "COMPARE WITH");
    // The choices on the lines under the heading, wrapped to the pane's width.
    float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    struct Choice {
        const char* label;
        const char* base;
        const char* tooltip;
    };
    const Choice choices[] = {
        {"HEAD", "head", "The working tree against its last commit: what is not committed yet"},
        {"Last commit", "last", "The working tree against HEAD~1: the last commit and what is not committed"},
        {"Branch", "branch", "The working tree against where this branch left main (git merge-base HEAD main)"},
    };
    for (const auto& choice : choices) {
        float width = ImGui::CalcTextSize(choice.label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (!first) {
            ImGui::SameLine();
            if (ImGui::GetCursorScreenPos().x + width > rightEdge) {
                ImGui::NewLine();
            }
        }
        first = false;
        bool on = project.baseAsked() == choice.base;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::SmallButton(choice.label)) {
            project.setBase(choice.base);
            canvas.showChanges = true;
        }
        if (on) {
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", choice.tooltip);
        }
    }
    const auto& style = ImGui::GetStyle();
    float buttons = ImGui::CalcTextSize("Compare").x + ImGui::CalcTextSize("Off").x + style.FramePadding.x * 4.0f + style.ItemSpacing.x * 2.0f;
    ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - buttons));
    bool entered = ImGui::InputTextWithHint("##revision", "a revision: a hash, a tag, main~3", revision.data(), revision.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(revision[0] == 0);
    if ((ImGui::SmallButton("Compare") || entered) && revision[0] != 0) {
        project.setBase(revision.data());
        canvas.showChanges = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(project.baseAsked().empty());
    if (ImGui::SmallButton("Off")) {
        project.clearBase();
    }
    ImGui::EndDisabled();

    if (project.baseAsked().empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(dimText,
                           "No base. Comparing checks the base out in a worktree under .ngen-code/base and indexes it there, its units from the "
                           "index cache where they read what the working tree's did; then marks what changed on the canvas, in the flow pane "
                           "and in the inspector.");
        ImGui::PopTextWrapPos();
        return;
    }
    auto changes = project.changes();
    if (!project.diffError().empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(errorText, "%s", project.diffError().c_str());
        ImGui::PopTextWrapPos();
    } else if (changes == nullptr) {
        auto stage = project.diffStage();
        if (stage == DiffStage::Indexing && project.baseUnitsTotal() > 0) {
            float fraction = (float) project.baseUnitsDone() / (float) project.baseUnitsTotal();
            auto text = std::format("indexing the base: {} / {} units", project.baseUnitsDone(), project.baseUnitsTotal());
            ImGui::ProgressBar(fraction, ImVec2(-1.0f, 0.0f), text.c_str());
        } else {
            ImGui::TextColored(dimText, "%s %s...", std::string(diffStageName(stage)).c_str(), project.baseAsked().c_str());
        }
        return;
    }
    if (changes == nullptr) {
        return;
    }
    const auto& tree = changes->tree;
    const auto& stats = changes->base->stats;
    if (uistyle::beginProperties("##base")) {
        uistyle::property("Base", "What was asked for, and the commit it names");
        ImGui::Text("%s · %s", tree.label.c_str(), tree.revision.substr(0, 12).c_str());
        uistyle::property("Build model",
                          "The base's targets: from the base's own build (ngen-build --dump-targets in its worktree), or the working tree's "
                          "when the base's build cannot list them, kept to the sources the base has");
        ImGui::TextUnformatted(stats.buildModelFrom == "head" ? "the working tree's, rebased" : "the base's build");
        uistyle::property("Base index", "Its units: from its own cache, from the working tree's (the seed), or parsed");
        ImGui::Text("%u units: %u cached, %u from the seed, %u parsed", stats.units, stats.unitsFromCache - stats.unitsFromSeed, stats.unitsFromSeed, stats.unitsParsed);
        uistyle::property("Submodules", "external/: linked to the working tree's where the base has the same commit, checked out where not");
        ImGui::Text("%zu linked, %zu checked out", tree.linked.size(), tree.checkedOut.size());
        if (!tree.missing.empty()) {
            uistyle::property("Missing");
            std::string names;
            for (const auto& name : tree.missing) {
                names += (names.empty() ? "" : ", ") + name;
            }
            ImGui::TextColored(errorText, "%s: the base's commit is not fetched; linked to the working tree's", names.c_str());
        }
        uistyle::endProperties();
    }
}

auto ChangesPane::drawLines(const ChangeSet& changes, CanvasState& canvas) -> void {
    const auto& head = changes.head->graph;
    const auto& base = changes.base->graph;
    uint32_t added = 0;
    uint32_t removed = 0;
    for (const auto& file : changes.lines) {
        added += file.added;
        removed += file.removed;
    }
    ImGui::Text("%zu files", changes.lines.size());
    lineCounts(added, removed);
    ImGui::SameLine();
    ImGui::TextColored(dimText, "· %zu outside the graph", changes.outside.size());
    if (owners.empty() && removedFiles.empty() && changes.outside.empty()) {
        ImGui::TextColored(dimText, "Nothing changed against the base.");
        return;
    }
    // Each target, then its folders as headings, each file under its folder by the names of its files that changed, then its symbols.
    for (const auto& owner : owners) {
        ImGui::Spacing();
        nodeRow(changes, canvas, owner.id, head.node(owner.id).fullName.c_str());
        ImGui::SameLine();
        ImGui::TextColored(dimText, "%s", std::string(nodeKindName(head.node(owner.id).kind)).c_str());
        ImGui::Indent(14.0f);
        std::string folder;
        for (const auto& file : owner.files) {
            if (file.folder != folder) {
                folder = file.folder;
                ImGui::TextColored(dimText, "%s", folder.c_str());
            }
            nodeRow(changes, canvas, file.id, file.label.c_str());
            if (rowHovered && !file.paths.empty()) {
                ImGui::BeginTooltip();
                for (const auto* path : file.paths) {
                    ImGui::TextUnformatted(path->path.c_str());
                    lineCounts(path->added, path->removed);
                }
                ImGui::EndTooltip();
            }
            ImGui::Indent(14.0f);
            for (size_t i = 0; i < file.symbols.size() && i < listLimit; i++) {
                auto id = file.symbols[i];
                auto label = std::format("{}  {}", head.node(id).fullName, nodeKindName(head.node(id).kind));
                nodeRow(changes, canvas, id, label.c_str());
            }
            for (auto id : file.removed) {
                changeMark(Change::Removed);
                kindSwatch(base.node(id).kind);
                struckText(uistyle::removedColor, std::format("{}  {}", base.node(id).fullName, nodeKindName(base.node(id).kind)));
            }
            ImGui::Unindent(14.0f);
        }
        ImGui::Unindent(14.0f);
    }
    if (!removedFiles.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(accent, "ONLY IN THE BASE");
        for (auto id : removedFiles) {
            changeMark(Change::Removed);
            struckText(uistyle::removedColor, std::format("{}  {}", base.node(id).fullName, nodeKindName(base.node(id).kind)));
        }
    }
    if (!changes.outside.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(accent, "OUTSIDE THE GRAPH");
        ImGui::SameLine();
        ImGui::TextColored(dimText, "documents, submodules, files no unit reads");
        for (auto index : changes.outside) {
            const auto& file = changes.lines[index];
            auto change = file.created || file.untracked ? Change::Added : file.deleted ? Change::Removed
                                                                                        : Change::Changed;
            changeMark(change);
            ImGui::TextUnformatted(file.path.c_str());
            if (file.submodule) {
                ImGui::SameLine();
                ImGui::TextColored(dimText, "submodule");
            } else if (!file.binary) {
                lineCounts(file.added, file.removed);
            }
        }
    }
}

auto ChangesPane::drawStructure(const ChangeSet& changes, CanvasState& canvas) -> void {
    const auto& head = changes.head->graph;
    const auto& base = changes.base->graph;

    // Nodes by kind: added, changed, removed.
    std::map<std::string, std::array<uint32_t, 3>> kinds;
    for (const auto& [id, change] : changes.changed) {
        kinds[std::string(nodeKindName(head.node(id).kind))][change.change == Change::Added ? 0 : 1]++;
    }
    for (const auto& change : changes.removed) {
        kinds[std::string(nodeKindName(base.node(change.base).kind))][2]++;
    }
    if (header("NODES", kinds.size()) && ImGui::BeginTable("##kinds", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("+", 0, 44.0f);
        ImGui::TableSetupColumn("~", 0, 44.0f);
        ImGui::TableSetupColumn("−", 0, 44.0f);
        ImGui::TableHeadersRow();
        for (const auto& [kind, counts] : kinds) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(kind.c_str());
            for (size_t i = 0; i < 3; i++) {
                ImGui::TableNextColumn();
                auto change = i == 0 ? Change::Added : i == 1 ? Change::Changed
                                                              : Change::Removed;
                if (counts[i] > 0) {
                    ImGui::TextColored(changeColorVec(change), "%s%u", changeGlyph(change), counts[i]);
                } else {
                    ImGui::TextColored(dimText, "0");
                }
            }
        }
        ImGui::EndTable();
    }

    // Edges one by one, but references: those are counted.
    std::map<EdgeKind, std::vector<const EdgeChange*>> edges;
    uint32_t referencesAdded = 0;
    uint32_t referencesRemoved = 0;
    for (const auto& edge : changes.edges) {
        if (edge.kind == EdgeKind::References) {
            (edge.change == Change::Removed ? referencesRemoved : referencesAdded)++;
            continue;
        }
        edges[edge.kind].push_back(&edge);
    }
    for (auto kind : {EdgeKind::Links, EdgeKind::Includes, EdgeKind::Inherits}) {
        const auto& list = edges[kind];
        auto title = kind == EdgeKind::Links ? "LINKS" : kind == EdgeKind::Includes ? "INCLUDES"
                                                                                    : "INHERITS";
        if (list.empty() || !header(title, list.size())) {
            continue;
        }
        for (size_t i = 0; i < list.size() && i < listLimit; i++) {
            const auto* edge = list[i];
            changeMark(edge->change);
            auto text = std::format("{} › {}", nameIn(changes, edge->change, edge->from), nameIn(changes, edge->change, edge->to));
            if (edge->change == Change::Removed) {
                struckText(uistyle::removedColor, text);
                continue;
            }
            ImGui::PushID((int) i);
            if (ImGui::Selectable(text.c_str(), canvas.selected == edge->from)) {
                selectAndFly(head, canvas, edge->from);
            }
            ImGui::PopID();
        }
    }
    ImGui::TextColored(dimText, "References");
    ImGui::SameLine();
    ImGui::TextColored(uistyle::addedColor, "+%u", referencesAdded);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextColored(uistyle::removedColor, "−%u", referencesRemoved);

    if (!filesByChange.empty() && header("FILES ADDED AND REMOVED", filesByChange.size())) {
        for (const auto& [id, change] : filesByChange) {
            if (change == Change::Removed) {
                changeMark(change);
                struckText(uistyle::removedColor, base.node(id).fullName);
                continue;
            }
            nodeRow(changes, canvas, id, head.node(id).fullName.c_str());
        }
    }
    std::vector<const FileDiff*> submodules;
    for (const auto& file : changes.lines) {
        if (file.submodule) {
            submodules.push_back(&file);
        }
    }
    if (!submodules.empty() && header("SUBMODULES MOVED", submodules.size())) {
        for (const auto* file : submodules) {
            changeMark(Change::Changed);
            ImGui::TextUnformatted(file->path.c_str());
            ImGui::SameLine();
            ImGui::TextColored(dimText, "vendored: its files are in the graph, not its symbols");
        }
    }
    if (!flows.empty() && header("FLOWS", flows.size())) {
        for (const auto* flow : flows) {
            ImGui::PushID((int) flow->function);
            changeMark(Change::Changed);
            const auto& name = head.node(flow->function).fullName;
            auto size = ImGui::CalcTextSize(name.c_str());
            if (ImGui::Selectable(name.c_str(), canvas.flowFunction() == flow->function, ImGuiSelectableFlags_AllowOverlap, ImVec2(size.x, 0.0f))) {
                openFlow(*changes.head, canvas, flow->function);
            }
            ImGui::SameLine();
            ImGui::TextColored(dimText, "calls");
            lineCounts(flow->added, flow->removed);
            if (flow->moved > 0) {
                ImGui::SameLine();
                ImGui::TextColored(uistyle::changedColor, "~%u moved", flow->moved);
            }
            ImGui::PopID();
        }
    }
    if (!changes.threads.empty() && header("THREADS", changes.threads.size())) {
        for (const auto& thread : changes.threads) {
            changeMark(thread.change);
            ImGui::Text("%s", thread.name.c_str());
            ImGui::SameLine();
            ImGui::TextColored(dimText, "in %s", thread.program.c_str());
        }
    }
    if (!changes.handOffs.empty() && header("HAND-OFFS", changes.handOffs.size(), false)) {
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& handOff : changes.handOffs) {
            changeMark(handOff.change);
            ImGui::Text("%s › %s", handOff.from.c_str(), handOff.to.c_str());
            ImGui::SameLine();
            ImGui::TextColored(dimText, "%s › %s in %s", nameIn(changes, handOff.change, handOff.writer).c_str(), nameIn(changes, handOff.change, handOff.reader).c_str(), handOff.program.c_str());
        }
        ImGui::TextColored(dimText, "Inferred, as the hand-offs are.");
        ImGui::PopTextWrapPos();
    }
    if (!changes.reaches.empty() && header("NEW REACHES", changes.reaches.size())) {
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& reach : changes.reaches) {
            changeMark(Change::Added);
            ImGui::Text("%s now includes %s", head.node(reach.target).name.c_str(), head.node(reach.file).fullName.c_str());
            std::string from;
            for (auto file : reach.from) {
                from += (from.empty() ? "" : ", ") + head.node(file).name;
            }
            ImGui::TextColored(dimText, "    from %s", from.c_str());
        }
        ImGui::PopTextWrapPos();
    }
}

auto ChangesPane::draw(CodeProject& project, CanvasState& canvas) -> void {
    drawCompare(project, canvas);
    auto changes = project.changes();
    if (changes == nullptr) {
        return;
    }
    update(changes);
    ImGui::Separator();
    uistyle::checkbox("Marks", &canvas.showChanges);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Mark the changes on the canvas, in the flow pane and in the inspector");
    }
    ImGui::SameLine();
    if (uistyle::radioButton("Lines", canvas.changesView == ChangesView::Lines)) {
        canvas.changesView = ChangesView::Lines;
    }
    ImGui::SameLine();
    if (uistyle::radioButton("Structure", canvas.changesView == ChangesView::Structure)) {
        canvas.changesView = ChangesView::Structure;
    }
    if (canvas.changesView == ChangesView::Lines) {
        drawLines(*changes, canvas);
    } else {
        drawStructure(*changes, canvas);
    }
}
