#include "editorpanes.h"

#include "appshell.h"
#include "editorsession.h"
#include "editorviews.h"
#include "uistyle.h"
#include "viewpane.h"

#include <imgui.h>

#include <format>

namespace {

// Tree depth past which children aren't drawn; a scene that deep is read through prim.children.
constexpr int maxTreeDepth = 64;

const ImVec4 errorText = ImVec4(1.0f, 0.45f, 0.4f, 1.0f);

auto describe(const EditorEdit& edit) -> std::string {
    if (edit.kind == EditorEdit::Kind::Visibility) {
        return std::format("{} {}", edit.visibleAfter ? "Show" : "Hide", edit.path);
    }
    return std::format("Transform {}", edit.path);
}

} // namespace

auto EditorPanes::declare(appshell::Shell& shell) -> void {
    auto& panes = shell.panes();
    panes.declare({.name = "Scene",
                   .dock = appshell::PaneDock::Left,
                   .open = &sceneOpen,
                   .extent = 340.0f,
                   .startsOpen = true,
                   .tooltip = "The stage's prims as a tree: click to select, the box to show or hide"});
    panes.declare({.name = "3D View",
                   .dock = appshell::PaneDock::Centre,
                   .open = &viewOpen,
                   .startsOpen = true,
                   .flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse,
                   .tooltip = "The scene as ngen-view renders it: a view running as a process of its own, so the editor stands when it crashes"});
    panes.declare({.name = "Properties",
                   .dock = appshell::PaneDock::Right,
                   .open = &propertiesOpen,
                   .extent = 380.0f,
                   .startsOpen = true,
                   .tooltip = "The selected prim: its transform and visibility, authored into the edit target"});
    panes.declare({.name = "Layers",
                   .dock = appshell::PaneDock::Below,
                   .open = &layersOpen,
                   .extent = 300.0f,
                   .under = {"Scene"},
                   .startsOpen = true,
                   .tooltip = "The layer stack, strongest first: the edit target, what is edited and not saved"});
    panes.declare({.name = "History",
                   .dock = appshell::PaneDock::Below,
                   .open = &historyOpen,
                   .extent = 380.0f,
                   .under = {"Properties"},
                   .startsOpen = true,
                   .tooltip = "The edits, oldest first; undone ones greyed until a new edit drops them"});
}

auto EditorPanes::draw(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewPane& viewPane) -> void {
    auto& panes = shell.panes();
    appshell::beginMainWindow("ngen-editor");
    drawToolbar(shell, session, views);
    panes.dockspace(ImGui::GetContentRegionAvail());
    ImGui::End();
    shortcuts(session);

    panes.drawPane("Scene", [&] {
        if (uistyle::beginPanel("##scene") && session.stage().isOpen()) {
            drawTree(session, "/", 0);
            revealRevision = session.selectionRevision();
        }
        uistyle::endPanel();
    });
    panes.drawPane("3D View", [&] {
        viewPane.draw(shell);
    });
    panes.drawPane("Properties", [&] {
        if (uistyle::beginPanel("##properties")) {
            drawProperties(session);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Layers", [&] {
        if (uistyle::beginPanel("##layers")) {
            drawLayers(session);
        }
        uistyle::endPanel();
    });
    panes.drawPane("History", [&] {
        if (uistyle::beginPanel("##history")) {
            drawHistory(session);
        }
        uistyle::endPanel();
    });
}

auto EditorPanes::drawToolbar(appshell::Shell& shell, EditorSession& session, const EditorViews& views) -> void {
    if (shell.history() != nullptr) {
        appshell::drawHistoryArrows(*shell.history());
        ImGui::SameLine();
    }
    if (ImGui::Button("File")) {
        ImGui::OpenPopup("##file");
    }
    if (ImGui::BeginPopup("##file")) {
        if (ImGui::MenuItem("Save", "Ctrl+S", false, session.stage().isOpen())) {
            session.save();
        }
        bool autosave = session.autosave();
        if (ImGui::MenuItem("Autosave", nullptr, &autosave)) {
            session.setAutosave(autosave);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) {
            quit = true;
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Edit")) {
        ImGui::OpenPopup("##edit");
    }
    if (ImGui::BeginPopup("##edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !session.undoEntries().empty())) {
            lastError = session.undo().value_or("");
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !session.redoEntries().empty())) {
            lastError = session.redo().value_or("");
        }
        if (ImGui::MenuItem("Deselect", "Esc", false, !session.selection().empty())) {
            session.select("");
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (session.stage().isOpen()) {
        auto title = std::format("{}   edit target {}{}", session.sceneId(), session.stage().editTarget(), session.autosave() ? ", autosave" : "");
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(title.c_str());
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("No scene open: ngen-editor <scene>, or scene.open");
    }
    auto attached = views.views();
    ImGui::SameLine();
    ImGui::TextDisabled("%zu %s attached", attached.size(), attached.size() == 1 ? "view" : "views");
    if (ImGui::IsItemHovered() && !attached.empty()) {
        std::string list;
        for (const auto& view : attached) {
            list += std::format("ngen-view pid {}, port {}: {} selections sent\n", view.pid, view.port, view.selectionsSent);
        }
        ImGui::SetTooltip("%s", list.c_str());
    }
    if (!lastError.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(errorText, "%s", lastError.c_str());
    }
    shell.panes().drawButtons();
}

auto EditorPanes::shortcuts(EditorSession& session) -> void {
    if (ImGui::GetIO().WantTextInput) {
        return;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z) && !session.undoEntries().empty()) {
        lastError = session.undo().value_or("");
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) && !session.redoEntries().empty()) {
        lastError = session.redo().value_or("");
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S) && session.stage().isOpen()) {
        session.save();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !session.selection().empty()) {
        session.select("");
    }
}

// The prims under a path, read from the stage as they are drawn: only expanded nodes are read, so a large scene costs what is open.
auto EditorPanes::drawTree(EditorSession& session, const std::string& path, int depth) -> void {
    if (depth > maxTreeDepth) {
        return;
    }
    for (const auto& prim : session.stage().children(path)) {
        ImGui::PushID(prim.path.c_str());
        if (prim.imageable) {
            bool visible = prim.visible;
            if (uistyle::checkbox("##visible", &visible)) {
                lastError = session.setVisible(prim.path, visible).value_or("");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Visibility, authored into the edit target layer");
            }
            ImGui::SameLine();
        }
        auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (!prim.hasChildren) {
            flags |= ImGuiTreeNodeFlags_Leaf;
        }
        if (prim.path == session.selection()) {
            flags |= ImGuiTreeNodeFlags_Selected;
        }
        auto label = prim.type.empty() ? prim.name : std::format("{}  ({}{})", prim.name, prim.type, prim.instance ? ", instance" : "");
        if (!prim.shown) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        }
        // A new selection, from a view or an agent, opens the tree down to it and scrolls to it.
        bool reveal = revealRevision != session.selectionRevision();
        if (reveal && session.selection().starts_with(prim.path + "/")) {
            ImGui::SetNextItemOpen(true);
        }
        bool open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
        if (reveal && prim.path == session.selection()) {
            ImGui::SetScrollHereY(0.5f);
        }
        if (!prim.shown) {
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            lastError = session.select(prim.path).value_or("");
        }
        if (open) {
            drawTree(session, prim.path, depth + 1);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

auto EditorPanes::drawProperties(EditorSession& session) -> void {
    const auto& path = session.selection();
    auto prim = path.empty() ? std::nullopt : session.stage().prim(path);
    if (!prim) {
        ImGui::TextDisabled("Nothing selected: click a prim in the Scene pane or in a view.");
        return;
    }
    ImGui::TextUnformatted(prim->path.c_str());
    ImGui::TextDisabled("%s%s", prim->type.empty() ? "(no type)" : prim->type.c_str(), prim->instance ? ", instance" : "");
    ImGui::Spacing();
    if (!uistyle::beginProperties("##prim")) {
        return;
    }
    if (prim->imageable) {
        uistyle::property("Visible", "Authored into the edit target layer");
        bool visible = prim->visible;
        if (uistyle::checkbox("##visible", &visible)) {
            lastError = session.setVisible(path, visible).value_or("");
        }
    }
    auto current = session.stage().localTransform(path);
    if (current) {
        // While a field is dragged its value is the pane's own; it is authored once, when the field is let go, as one edit.
        if (!editingActive || editingPath != path) {
            editing = *current;
            editingPath = path;
        }
        bool active = false;
        bool released = false;
        auto field = [&](const char* label, const char* id, glm::vec3& value, float speed) {
            uistyle::property(label);
            ImGui::DragFloat3(id, &value.x, speed);
            active = active || ImGui::IsItemActive();
            released = released || ImGui::IsItemDeactivatedAfterEdit();
        };
        field("Translate", "##translate", editing.translate, 0.01f);
        field("Rotate", "##rotate", editing.rotate, 0.5f);
        field("Scale", "##scale", editing.scale, 0.01f);
        editingActive = active;
        if (released) {
            lastError = session.setTransform(path, composeTransform(editing.translate, editing.rotate, editing.scale)).value_or("");
            editingActive = false;
        }
    }
    uistyle::endProperties();
}

auto EditorPanes::drawLayers(EditorSession& session) -> void {
    if (!session.stage().isOpen()) {
        ImGui::TextDisabled("No scene open.");
        return;
    }
    if (ImGui::BeginTable("layers", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Edit target", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Layer");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (const auto& layer : session.stage().layers()) {
            ImGui::PushID(layer.identifier.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (uistyle::radioButton("##target", layer.editTarget)) {
                lastError = session.stage().setEditTarget(layer.identifier).value_or("");
            }
            ImGui::TableNextColumn();
            ImGui::Text("%s%s", layer.name.c_str(), layer.dirty ? "  (edited, not saved)" : "");
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!layer.dirty);
            if (ImGui::SmallButton("Save")) {
                session.save();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Saves: %llu", (unsigned long long) session.saves());
}

auto EditorPanes::drawHistory(EditorSession& session) -> void {
    const auto& undo = session.undoEntries();
    const auto& redo = session.redoEntries();
    if (undo.empty() && redo.empty()) {
        ImGui::TextDisabled("No edits yet.");
        return;
    }
    for (const auto& edit : undo) {
        ImGui::BulletText("%s", describe(edit).c_str());
    }
    for (auto it = redo.rbegin(); it != redo.rend(); ++it) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::BulletText("%s (undone)", describe(*it).c_str());
        ImGui::PopStyleColor();
    }
}
