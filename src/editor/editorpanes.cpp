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
    switch (edit.kind) {
        case EditorEdit::Kind::Visibility:
            return std::format("{} {}", edit.visibleAfter ? "Show" : "Hide", edit.path);
        case EditorEdit::Kind::Attribute:
            return std::format("Set {}.{} in {}", edit.path, edit.name, edit.layer);
        case EditorEdit::Kind::Variant:
            return std::format("Variant {} = {} on {}", edit.name, edit.valueAfter.get<std::string>(), edit.path);
        case EditorEdit::Kind::Transform:
            break;
    }
    return std::format("Transform {}", edit.path);
}

// An attribute's value as its field shows it: a string bare, anything else as JSON.
auto valueText(const nlohmann::json& value) -> std::string {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    return value.dump();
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

auto EditorPanes::refresh(EditorSession& session) -> void {
    auto running = session.stage().busy();
    busy = running.has_value();
    if (busy) {
        return;
    }
    if (session.stage().revision() != cachedRevision) {
        cachedRevision = session.stage().revision();
        childrenCache.clear();
        layersCache = session.stage().layers();
        editTargetCache.clear();
        for (const auto& layer : layersCache) {
            if (layer.editTarget) {
                editTargetCache = layer.name;
            }
        }
        properties.read = false;
    }
    const auto& path = session.selection();
    if (!properties.read || properties.path != path) {
        properties = Properties{.read = true, .path = path};
        if (!path.empty()) {
            properties.prim = session.stage().prim(path);
        }
        if (properties.prim) {
            properties.transform = session.stage().localTransform(path);
            properties.attributes = session.stage().attributes(path);
            properties.variantSets = session.stage().variantSets(path);
        }
    }
}

auto EditorPanes::childrenOf(EditorSession& session, const std::string& path) -> const std::vector<EditorPrim>* {
    auto it = childrenCache.find(path);
    if (it != childrenCache.end()) {
        return &it->second;
    }
    if (busy) {
        return nullptr;
    }
    return &childrenCache.emplace(path, session.stage().children(path)).first->second;
}

auto EditorPanes::draw(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewPane& viewPane) -> void {
    refresh(session);
    auto& panes = shell.panes();
    appshell::beginMainWindow("ngen-editor");
    drawToolbar(shell, session, views);
    panes.dockspace(ImGui::GetContentRegionAvail());
    ImGui::End();
    shortcuts(session);

    auto busyLine = [&] {
        if (auto running = session.stage().busy()) {
            ImGui::TextDisabled("%s ... %.1f s", running->c_str(), session.stage().busyMs() / 1000.0);
        }
    };
    panes.drawPane("Scene", [&] {
        if (uistyle::beginPanel("##scene")) {
            busyLine();
            ImGui::BeginDisabled(busy);
            if (cachedRevision != std::numeric_limits<uint64_t>::max()) {
                drawTree(session, "/", 0);
                revealRevision = session.selectionRevision();
            }
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("3D View", [&] {
        viewPane.draw(shell);
    });
    panes.drawPane("Properties", [&] {
        if (uistyle::beginPanel("##properties")) {
            busyLine();
            ImGui::BeginDisabled(busy);
            drawProperties(session);
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("Layers", [&] {
        if (uistyle::beginPanel("##layers")) {
            ImGui::BeginDisabled(busy);
            drawLayers(session);
            ImGui::EndDisabled();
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
    if (auto running = session.stage().busy()) {
        auto title = std::format("{}   {} ... {:.1f} s{}", session.sceneId(), *running, session.stage().busyMs() / 1000.0, session.queuedCount() > 0 ? std::format(", {} queued", session.queuedCount()) : std::string());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(title.c_str());
    } else if (session.stage().isOpen()) {
        auto title = std::format("{}   edit target {}{}", session.sceneId(), editTargetCache, session.autosave() ? ", autosave" : "");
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

// The prims under a path, read from the stage when first drawn after it changed: only expanded nodes are read, so a large scene costs what is
// open. A prim with payloads has a button that loads or unloads them, on the stage's thread.
auto EditorPanes::drawTree(EditorSession& session, const std::string& path, int depth) -> void {
    if (depth > maxTreeDepth) {
        return;
    }
    const auto* children = childrenOf(session, path);
    if (children == nullptr) {
        return;
    }
    for (const auto& prim : *children) {
        ImGui::PushID(prim.path.c_str());
        if (prim.payload) {
            if (ImGui::SmallButton(prim.loaded ? "unload" : "load")) {
                lastError = session.load(prim.path, !prim.loaded).value_or("");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", prim.loaded ? "Its payloads are loaded: unload them to let go of what they hold" : "Its payloads aren't loaded (the editor opens with none): load them, in the background, to see and edit what is in them");
            }
            ImGui::SameLine();
        }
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
        auto label = prim.type.empty() ? prim.name : std::format("{}  ({}{}{})", prim.name, prim.type, prim.instance ? ", instance" : "", prim.loaded ? "" : ", not loaded");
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
    const auto& path = properties.path;
    const auto& prim = properties.prim;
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
    const auto& current = properties.transform;
    if (current) {
        // While a field is dragged its value is the pane's own; it is authored once, when the field is let go, as one edit.
        if (!editingActive || editingPath != path) {
            editing = *current;
            editingPath = path;
        }
        bool active = false;
        bool released = false;
        bool changed = false;
        auto field = [&](const char* label, const char* id, glm::vec3& value, float speed) {
            uistyle::property(label);
            changed = ImGui::DragFloat3(id, &value.x, speed) || changed;
            active = active || ImGui::IsItemActive();
            released = released || ImGui::IsItemDeactivatedAfterEdit();
        };
        field("Translate", "##translate", editing.translate, 0.01f);
        field("Rotate", "##rotate", editing.rotate, 0.5f);
        field("Scale", "##scale", editing.scale, 0.01f);
        editingActive = active;
        if (changed && active) {
            // The views show the drag as it goes; the edit is authored once, when the field is let go.
            session.preview(path, composeTransform(editing.translate, editing.rotate, editing.scale));
        }
        if (released) {
            lastError = session.setTransform(path, composeTransform(editing.translate, editing.rotate, editing.scale)).value_or("");
            editingActive = false;
        }
    }
    drawAttributes(session, path);
    drawVariants(session, path);
    uistyle::endProperties();
}

// The attributes the engine reads: a bool as a checkbox, anything else as text (a string bare, numbers and arrays as JSON), authored where the
// tooltip says when Enter is pressed. A long array is shown by its length.
auto EditorPanes::drawAttributes(EditorSession& session, const std::string& path) -> void {
    if (attributesPath != path) {
        attributesPath = path;
        attributeText.clear();
        attributeTyping.clear();
    }
    std::string typing;
    for (const auto& attribute : properties.attributes) {
        ImGui::PushID(attribute.name.c_str());
        auto where = std::format("{}\n{}: {} at {}", attribute.type, attribute.authored ? "Its strongest opinion, where an edit goes" : "Not authored: an edit goes to the edit target", attribute.layer, attribute.specPath);
        uistyle::property(attribute.name.c_str(), where.c_str());
        if (!attribute.editable) {
            if (attribute.count > 0) {
                ImGui::TextDisabled("%zu values", attribute.count);
            } else {
                ImGui::TextDisabled("(%s)", attribute.type.c_str());
            }
        } else if (attribute.value.is_boolean()) {
            bool on = attribute.value.get<bool>();
            if (uistyle::checkbox("##value", &on)) {
                lastError = session.setAttribute(path, attribute.name, on).value_or("");
            }
        } else {
            auto& text = attributeText[attribute.name];
            if (attributeTyping != attribute.name) {
                auto current = valueText(attribute.value);
                auto length = std::min(current.size(), text.size() - 1);
                current.copy(text.data(), length);
                text[length] = '\0';
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##value", text.data(), text.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
                auto value = attribute.value.is_string() ? nlohmann::json(std::string(text.data())) : nlohmann::json::parse(text.data(), nullptr, false);
                if (value.is_discarded()) {
                    lastError = std::format("{}: not JSON", attribute.name);
                } else {
                    lastError = session.setAttribute(path, attribute.name, value).value_or("");
                }
            }
            if (ImGui::IsItemActive()) {
                typing = attribute.name;
            }
        }
        ImGui::PopID();
    }
    attributeTyping = typing;
}

auto EditorPanes::drawVariants(EditorSession& session, const std::string& path) -> void {
    for (const auto& set : properties.variantSets) {
        ImGui::PushID(set.set.c_str());
        auto label = std::format("{} (variant)", set.set);
        uistyle::property(label.c_str(), "A variant set: the selection is authored into the edit target layer");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##variant", set.selected.empty() ? "(none)" : set.selected.c_str())) {
            for (const auto& variant : set.variants) {
                if (ImGui::Selectable(variant.c_str(), variant == set.selected) && variant != set.selected) {
                    lastError = session.setVariant(path, set.set, variant).value_or("");
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
}

auto EditorPanes::drawLayers(EditorSession& session) -> void {
    if (layersCache.empty()) {
        ImGui::TextDisabled("No scene open.");
        return;
    }
    if (ImGui::BeginTable("layers", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Edit target", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Layer");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (const auto& layer : layersCache) {
            ImGui::PushID(layer.identifier.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (layer.inLayerStack && uistyle::radioButton("##target", layer.editTarget)) {
                lastError = session.stage().setEditTarget(layer.identifier).value_or("");
            }
            ImGui::TableNextColumn();
            ImGui::Text("%s%s%s", layer.name.c_str(), layer.inLayerStack ? "" : "  (asset)", layer.dirty ? "  (edited, not saved)" : "");
            if (!layer.inLayerStack && ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Not in the layer stack: a file the scene references, which an attribute edit wrote to. Every scene using it sees the edit.");
            }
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
