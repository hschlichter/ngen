#include "editorpanes.h"

#include "profile.h"

#include "appshell.h"
#include "editorsession.h"
#include "editortests.h"
#include "editortext.h"
#include "editorviews.h"
#include "icons.h"
#include "uistyle.h"
#include "viewcontrols.h"
#include "viewpane.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

namespace {

// Tree depth past which children aren't drawn; a scene that deep is read through prim.children.
constexpr int maxTreeDepth = 64;

auto describe(const EditorEdit& edit) -> std::string {
    switch (edit.kind) {
        case EditorEdit::Kind::Visibility:
            return std::format("{} {}", edit.visibleAfter ? "Show" : "Hide", edit.path);
        case EditorEdit::Kind::Attribute:
            return std::format("Set {}.{} in {}", edit.path, edit.name, edit.layer);
        case EditorEdit::Kind::Variant:
            return std::format("Variant {} = {} on {}", edit.name, edit.valueAfter.get<std::string>(), edit.path);
        case EditorEdit::Kind::Clear:
            return std::format("Clear {}.{} in {}", edit.path, edit.name, edit.layer);
        case EditorEdit::Kind::Apply:
            return std::format("Apply {} edit{} to the scene", edit.opinions, edit.opinions == 1 ? "" : "s");
        case EditorEdit::Kind::Discard:
            return std::format("Discard {} edit{}", edit.opinions, edit.opinions == 1 ? "" : "s");
        case EditorEdit::Kind::CameraAdd:
            return std::format("Add camera {}", edit.path);
        case EditorEdit::Kind::CameraRemove:
            return std::format("Remove camera {} from {}", edit.path, edit.layer);
        case EditorEdit::Kind::Transform:
            break;
    }
    return std::format("Transform {}", edit.path);
}

// A value as a list shows it, short: a string bare, a number to 3 places, a vector as (x, y, z), a long array by its length, none as "none".
auto displayValue(const nlohmann::json& value) -> std::string {
    auto number = [](const nlohmann::json& element) -> std::string {
        if (element.is_number_integer()) {
            return std::to_string(element.get<int64_t>());
        }
        // -0 reads as 0: a rotation authored as -0 is no rotation.
        auto text = std::format("{:.3f}", element.get<double>() + 0.0);
        while (text.ends_with('0')) {
            text.pop_back();
        }
        if (text.ends_with('.')) {
            text.pop_back();
        }
        if (text == "-0") {
            text = "0";
        }
        return text;
    };
    if (value.is_null()) {
        return "none";
    }
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (value.is_number()) {
        return number(value);
    }
    if (value.is_array()) {
        bool numbers = std::ranges::all_of(value, [](const nlohmann::json& element) {
            return element.is_number();
        });
        if (numbers && value.size() <= 4) {
            std::string text = "(";
            for (size_t i = 0; i < value.size(); i++) {
                text += (i > 0 ? ", " : "") + number(value[i]);
            }
            return text + ")";
        }
        bool strings = std::ranges::all_of(value, [](const nlohmann::json& element) {
            return element.is_string();
        });
        if (strings) {
            std::string text;
            for (const auto& element : value) {
                text += (text.empty() ? "" : ", ") + element.get<std::string>();
            }
            if (text.size() <= 28) {
                return text;
            }
        }
        if (value.size() > 1) {
            return std::format("{} values", value.size());
        }
    }
    auto text = value.dump();
    if (text.size() > 32) {
        text = text.substr(0, 29) + "...";
    }
    return text;
}

// An arrow from a value to the one replacing it, `width` pixels wide, in the dim text colour.
auto valueArrow(float width) -> void {
    auto at = ImGui::GetCursorScreenPos();
    float height = ImGui::GetTextLineHeight();
    ImGui::Dummy(ImVec2(width, height));
    auto colour = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    float y = at.y + height * 0.5f;
    float head = width * 0.3f;
    auto* drawList = ImGui::GetWindowDrawList();
    drawList->AddLine(ImVec2(at.x + width * 0.1f, y), ImVec2(at.x + width * 0.9f - head * 0.5f, y), colour, std::max(1.0f, height * 0.08f));
    drawList->AddTriangleFilled(ImVec2(at.x + width * 0.9f, y), ImVec2(at.x + width * 0.9f - head, y - head * 0.55f), ImVec2(at.x + width * 0.9f - head, y + head * 0.55f), colour);
}

// An opinion's field as the Properties pane names it: a variant selection by its set.
auto fieldLabel(const EditorPending& entry) -> std::string {
    constexpr std::string_view variant = "variantSelection:";
    if (entry.field.starts_with(variant)) {
        return std::format("variant {}", entry.field.substr(variant.size()));
    }
    return entry.field;
}

// An attribute's value as its field shows it: a string bare, anything else as JSON.
auto valueText(const nlohmann::json& value) -> std::string {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    return value.dump();
}

} // namespace

auto EditorPanes::declare(appshell::Shell& shell, EditorAssets& assets, EditorConsole& console, EditorTests& tests) -> void {
    auto& panes = shell.panes();
    panes.declare({.name = "Scene",
                   .dock = appshell::PaneDock::Left,
                   .open = &sceneOpen,
                   .extent = 340.0f,
                   .startsOpen = true,
                   .tooltip = "The stage's prims as a tree, filtered by name or type: click to select, the eye to show or hide, right-click for more"});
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
                   .tooltip = "The selected prim: its transform, visibility, variants, the attributes the engine reads and where each comes from, and the layers holding an opinion on it"});
    panes.declare({.name = "Changes",
                   .dock = appshell::PaneDock::Below,
                   .open = &changesOpen,
                   .extent = 300.0f,
                   .under = {"Scene"},
                   .startsOpen = true,
                   .focusWhenOpened = true,
                   .tooltip = "The edits not applied: the opinions in the edits layer, the layer each goes to, Apply and Discard"});
    panes.declare({.name = "Layers",
                   .dock = appshell::PaneDock::Below,
                   .open = &layersOpen,
                   .extent = 300.0f,
                   .under = {"Scene"},
                   .startsOpen = true,
                   .tooltip = "The layer stack, strongest first: the edits layer, the edit target, what is edited and not saved"});
    panes.declare({.name = "History",
                   .dock = appshell::PaneDock::Below,
                   .open = &historyOpen,
                   .extent = 380.0f,
                   .under = {"Properties"},
                   .startsOpen = true,
                   .tooltip = "The edits, oldest first; undone ones greyed until a new edit drops them"});
    panes.declare({.name = "LOD",
                   .dock = appshell::PaneDock::Below,
                   .open = &lodOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The scene's LOD heuristics: their thresholds, authored where the heuristic is"});
    panes.declare({.name = "Streaming",
                   .dock = appshell::PaneDock::Below,
                   .open = &streamingOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The scene's streaming heuristics: their load and unload radii, authored where the heuristic is"});
    panes.declare({.name = "Camera",
                   .dock = appshell::PaneDock::Right,
                   .open = &cameraOpen,
                   .extent = 380.0f,
                   .focusWhenOpened = true,
                   .tooltip = "The 3D View's camera: its pose, framing, and the scene's cameras (Use, add, remove)"});
    panes.declare({.name = "Assets",
                   .dock = appshell::PaneDock::Below,
                   .open = &assetsOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The asset server as it works: every asset asked for and its steps as they happen (queued, packing, packed or from the cache, sent), its clients, the cache"});
    panes.declare({.name = "Asset Browser",
                   .dock = appshell::PaneDock::Below,
                   .open = &assetBrowserOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The files under the asset server's catalog roots, as a tree: each one's type, a USD layer's doc, kind and the files it names; Open makes a USD layer the scene"});
    // Whether each pane's details are open, kept between runs as the panes are.
    panes.keepValue(
        "Assets details",
        [&assets] { return assets.shownNow().details; },
        [&assets](bool open) {
            auto shown = assets.shownNow();
            shown.details = open;
            assets.setShown(shown);
        });
    panes.keepValue(
        "Asset Browser details",
        [this] { return browser.detailsOpen(); },
        [this](bool open) { browser.setDetailsOpen(open); });
    panes.keepValue(
        "Console details",
        [&console] { return console.shownNow().details; },
        [&console](bool open) {
            auto shown = console.shownNow();
            shown.details = open;
            console.setShown(shown);
        });
    panes.declare({.name = "Console",
                   .dock = appshell::PaneDock::Below,
                   .open = &consoleOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The log of the editor, its 3D View's ngen-view and the asset server, as one list; the editor's console commands"});
    panes.declare({.name = "Processes",
                   .dock = appshell::PaneDock::Below,
                   .open = &processesOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The processes the editor works with, running or not, and what each costs: CPU, memory, GPU and GPU memory"});
    panes.declare({.name = "Tests",
                   .dock = appshell::PaneDock::Below,
                   .open = &testsOpen,
                   .extent = 300.0f,
                   .under = {"3D View"},
                   .focusWhenOpened = true,
                   .tooltip = "The engine's tests (each expect.json the asset catalog lists): their last results, Run and Run all in the 3D View, each test's checks and screenshots"});
    panes.keepValue(
        "Tests details",
        [&tests] { return tests.detailsOpen(); },
        [&tests](bool open) { tests.setDetailsOpen(open); });
}

auto EditorPanes::assetsCacheWanted(const EditorAssets& assets) const -> EditorAssets::CacheWanted {
    EditorAssets::CacheWanted wanted;
    if (!assetsOpen) {
        return wanted;
    }
    auto shown = assets.shownNow();
    if (shown.tab == "cache") {
        wanted.page = true;
        wanted.text = shown.text;
        wanted.offset = shown.cacheOffset;
    }
    if (shown.details) {
        wanted.entry = shown.selected;
    }
    return wanted;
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
        editsLayerCache.clear();
        for (const auto& layer : layersCache) {
            if (layer.editTarget) {
                editTargetCache = layer.name;
            }
            if (layer.edits) {
                editsLayerCache = layer.name;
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
            properties.opinions = session.stage().opinions(path);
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

auto EditorPanes::draw(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewPane& viewPane, ViewControls& controls, EditorAssets& assets, EditorConsole& console, const EditorProcesses& processes, EditorTests& tests) -> void {
    refresh(session);
    auto& panes = shell.panes();
    // The menu bar takes the top of the viewport; the main window fills what is left.
    {
        PROFILE_ZONE("EditorToolbar", Ui);
        drawMenuBar(shell, session, controls);
        appshell::beginMainWindow("ngen-editor");
        drawToolbar(shell, session, views, controls, assets);
    }
    // The Changes pane asked for (the toolbar's count, a layer's pending changes): opened, or brought to the front of its tabs.
    if (changesWanted) {
        changesWanted = false;
        if (panes.isOpen("Changes")) {
            ImGui::SetWindowFocus("Changes");
        } else {
            panes.setOpen("Changes", true);
        }
    }
    // The Assets pane asked for (the toolbar's asset server chip).
    if (assetsWanted) {
        assetsWanted = false;
        if (panes.isOpen("Assets")) {
            ImGui::SetWindowFocus("Assets");
        } else {
            panes.setOpen("Assets", true);
        }
    }
    auto avail = ImGui::GetContentRegionAvail();
    panes.dockspace(ImVec2(avail.x, std::max(1.0f, avail.y)));
    ImGui::End();
    shortcuts(session);

    auto busyLine = [&] {
        if (auto running = session.stage().busy()) {
            ImGui::TextDisabled("%s ... %.1f s", running->c_str(), session.stage().busyMs() / 1000.0);
        }
    };
    panes.drawPane("Scene", [&] {
        PROFILE_ZONE("PaneScene", Ui);
        if (uistyle::beginPanel("##scene")) {
            busyLine();
            ImGui::BeginDisabled(busy);
            if (cachedRevision != std::numeric_limits<uint64_t>::max()) {
                drawScene(session, controls);
                revealRevision = session.selectionRevision();
            }
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("3D View", [&] {
        PROFILE_ZONE("Pane3DView", Ui);
        viewPane.draw(
            shell,
            [&] {
                drawViewToolbar(controls);
            },
            [&](float end) {
                drawViewStatus(controls, end);
            });
    });
    panes.drawPane("Properties", [&] {
        PROFILE_ZONE("PaneProperties", Ui);
        if (uistyle::beginPanel("##properties")) {
            busyLine();
            ImGui::BeginDisabled(busy);
            drawProperties(session);
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("Changes", [&] {
        PROFILE_ZONE("PaneChanges", Ui);
        if (uistyle::beginPanel("##changes")) {
            ImGui::BeginDisabled(busy);
            drawChanges(session);
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("Layers", [&] {
        PROFILE_ZONE("PaneLayers", Ui);
        if (uistyle::beginPanel("##layers")) {
            ImGui::BeginDisabled(busy);
            drawLayers(session);
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("History", [&] {
        PROFILE_ZONE("PaneHistory", Ui);
        if (uistyle::beginPanel("##history")) {
            drawHistory(session);
        }
        uistyle::endPanel();
    });
    panes.drawPane("LOD", [&] {
        PROFILE_ZONE("PaneLOD", Ui);
        if (uistyle::beginPanel("##lod")) {
            busyLine();
            ImGui::BeginDisabled(busy);
            drawHeuristics(session, false);
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("Streaming", [&] {
        PROFILE_ZONE("PaneStreaming", Ui);
        if (uistyle::beginPanel("##streaming")) {
            busyLine();
            ImGui::BeginDisabled(busy);
            drawHeuristics(session, true);
            ImGui::EndDisabled();
        }
        uistyle::endPanel();
    });
    panes.drawPane("Camera", [&] {
        PROFILE_ZONE("PaneCamera", Ui);
        if (uistyle::beginPanel("##camera")) {
            drawCamera(session, controls);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Assets", [&] {
        PROFILE_ZONE("PaneAssets", Ui);
        if (uistyle::beginPanel("##assets")) {
            drawAssets(assets);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Asset Browser", [&] {
        PROFILE_ZONE("PaneAssetBrowser", Ui);
        if (uistyle::beginPanel("##assetbrowser")) {
            browser.draw(session);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Console", [&] {
        PROFILE_ZONE("PaneConsole", Ui);
        if (uistyle::beginPanel("##console")) {
            drawConsole(shell, console);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Processes", [&] {
        PROFILE_ZONE("PaneProcesses", Ui);
        if (uistyle::beginPanel("##processes")) {
            auto view = controls.snapshot();
            bool viewIdle = view.status.is_object() && view.status.contains("pacing") && view.status["pacing"].value("state", std::string()) == "idle";
            drawProcesses(processes, assets, shell.idle(), viewIdle);
        }
        uistyle::endPanel();
    });
    panes.drawPane("Tests", [&] {
        PROFILE_ZONE("PaneTests", Ui);
        if (uistyle::beginPanel("##tests")) {
            tests.draw(shell, session);
        }
        uistyle::endPanel();
    });
}

auto EditorPanes::drawMenuBar(appshell::Shell& shell, EditorSession& session, ViewControls& controls) -> void {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    bool openRequested = false;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open...")) {
            openRequested = true;
        }
        if (ImGui::MenuItem("Save", "Ctrl+S", false, session.stage().isOpen())) {
            session.save();
        }
        bool applicable = session.pending().size() > session.pendingStale();
        if (ImGui::MenuItem("Apply edits", nullptr, false, applicable)) {
            lastError = session.applyEdits().value_or("");
        }
        if (ImGui::MenuItem("Discard edits", nullptr, false, !session.pending().empty())) {
            lastError = session.discardEdits().value_or("");
        }
        bool autosave = session.autosave();
        if (ImGui::MenuItem("Autosave", nullptr, &autosave)) {
            session.setAutosave(autosave);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) {
            quit = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !session.undoEntries().empty())) {
            lastError = session.undo().value_or("");
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !session.redoEntries().empty())) {
            lastError = session.redo().value_or("");
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Deselect", "Esc", false, !session.selection().empty())) {
            session.select("");
        }
        if (ImGui::MenuItem("Frame Selected", nullptr, false, !session.selection().empty())) {
            controls.call("view.camera.frame", {{"target", session.selection()}});
        }
        if (ImGui::MenuItem("Frame Scene")) {
            controls.call("view.camera.frame", {{"target", "scene"}});
        }
        ImGui::EndMenu();
    }
    // The hosted view's windows, by the menu they are in there: they open in the 3D View's frame, as the running engine's.
    auto view = controls.snapshot();
    if (ImGui::BeginMenu("Window")) {
        auto& panes = shell.panes();
        for (const auto& name : panes.names()) {
            bool open = panes.isOpen(name);
            if (ImGui::MenuItem(name.c_str(), nullptr, &open)) {
                panes.setOpen(name, open);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Reset Layout")) {
            panes.requestReset();
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
    if (openRequested) {
        copyText(session.sceneId(), openPath);
        ImGui::OpenPopup("Open scene");
    }
    if (ImGui::BeginPopupModal("Open scene", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("A USD file, relative to the editor's directory:");
        ImGui::SetNextItemWidth(480.0f);
        bool entered = ImGui::InputText("##path", openPath.data(), openPath.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Open") || entered) {
            lastError = session.open(openPath.data()).value_or("");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

auto EditorPanes::drawToolbar(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewControls& controls, EditorAssets& assets) -> void {
    float toolbarLeft = ImGui::GetCursorPosX();
    float toolbarWidth = ImGui::GetContentRegionAvail().x;
    if (shell.history() != nullptr) {
        appshell::drawHistoryArrows(*shell.history());
        ImGui::SameLine();
    }
    // The gizmo tool: the 3D View draws it on the selection, and a drag there is authored as a transform edit.
    struct Tool {
        const char* name;
        uiwidgets::Icon icon;
        const char* tooltip;
    };
    static constexpr std::array<Tool, 4> tools = {{
        {"select", uiwidgets::Icon::Select, "Select: click to select in the 3D View; no gizmo"},
        {"translate", uiwidgets::Icon::Move, "Move: the move gizmo on the selection in the 3D View"},
        {"rotate", uiwidgets::Icon::Rotate, "Rotate: the rotate gizmo on the selection in the 3D View"},
        {"scale", uiwidgets::Icon::Scale, "Scale: the scale gizmo on the selection in the 3D View"},
    }};
    auto current = controls.tool();
    for (const auto& tool : tools) {
        ImGui::SameLine();
        if (uiwidgets::iconButton(tool.name, tool.icon, tool.tooltip, current == tool.name)) {
            lastError = controls.setTool(tool.name).value_or("");
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::BeginDisabled(session.undoEntries().empty());
    if (ImGui::Button("Undo")) {
        lastError = session.undo().value_or("");
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(session.redoEntries().empty());
    if (ImGui::Button("Redo")) {
        lastError = session.redo().value_or("");
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!session.stage().isOpen());
    if (ImGui::Button("Save")) {
        session.save();
    }
    ImGui::SetItemTooltip("Apply the edits layer to the scene's layers, then save every edited layer");
    ImGui::EndDisabled();
    if (auto unapplied = session.pending().size() - session.pendingStale(); unapplied > 0) {
        ImGui::SameLine();
        auto text = std::format("{} edit{} not applied", unapplied, unapplied == 1 ? "" : "s");
        uistyle::chip(text.c_str(), uistyle::changedColor, "In the edits layer, shown by the views: Save, or Apply in Changes, moves them into the scene's layers. Click to open Changes");
        if (ImGui::IsItemClicked()) {
            changesWanted = true;
        }
    }
    ImGui::SameLine();
    if (auto running = session.stage().busy()) {
        auto title = std::format("{}   {} ... {:.1f} s{}", session.sceneId(), *running, session.stage().busyMs() / 1000.0, session.queuedCount() > 0 ? std::format(", {} queued", session.queuedCount()) : std::string());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(title.c_str());
    } else if (session.stage().isOpen()) {
        auto target = editTargetCache == editsLayerCache ? std::string() : std::format("   edit target {}", editTargetCache);
        auto title = std::format("{}{}{}", session.sceneId(), target, session.autosave() ? ", autosave" : "");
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
        ImGui::TextColored(uistyle::errorColor, "%s", lastError.c_str());
    }

    // At the right: the editor's link to the asset server, dim while it is idle, in the changed colour while it packs, red while it isn't
    // connected. A click opens the Assets pane.
    auto server = assets.snapshot();
    std::string serverText = "asset server";
    auto serverColor = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    std::string serverTooltip;
    if (!server.connected) {
        serverText = "no asset server";
        serverColor = uistyle::removedColor;
        serverTooltip = server.error.empty() ? std::string("connecting") : server.error;
    } else {
        auto running = server.status.is_object() ? server.status.value("tasksRunning", (int64_t) 0) : 0;
        auto queued = server.status.is_object() ? server.status.value("tasksQueued", (int64_t) 0) : 0;
        auto runs = server.status.is_object() ? server.status.value("packerRuns", (int64_t) 0) : 0;
        if (running > 0 || queued > 0) {
            serverText = queued > 0 ? std::format("packing {} · {} queued", running, queued) : std::format("packing {}", running);
            serverColor = uistyle::changedColor;
        }
        serverTooltip = std::format("The asset server, pid {}, port {}{}: {} packing, {} queued, {} packer runs since it started. Click to open the Assets pane", server.pid, server.port, server.pid == server.startedPid ? ", started by the editor (it runs on when the editor ends)" : "", running, queued, runs);
    }
    float chipWidth = uistyle::chipWidth(serverText.c_str());
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), toolbarLeft + toolbarWidth - chipWidth));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().FramePadding.y);
    uistyle::chip(serverText.c_str(), serverColor, serverTooltip);
    if (ImGui::IsItemClicked()) {
        assetsWanted = true;
    }
    // The panes open and close from the Window menu, not here.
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

namespace {

// A prim's kind as the panes draw it: its icon and the colour of its kind.
struct PrimKind {
    uiwidgets::Icon icon;
    ImVec4 color;
};

auto primKind(const std::string& type) -> PrimKind {
    static const std::set<std::string> geometry = {"Mesh", "Cube", "Sphere", "Cylinder", "Cone", "Capsule", "Plane", "BasisCurves", "NurbsCurves", "HermiteCurves", "Points", "NurbsPatch", "TetMesh"};
    if (type == "Xform") {
        return {uiwidgets::Icon::Xform, uistyle::groupColor};
    }
    if (type == "Scope") {
        return {uiwidgets::Icon::Scope, uistyle::groupColor};
    }
    if (geometry.contains(type)) {
        return {uiwidgets::Icon::Mesh, uistyle::geometryColor};
    }
    if (type == "GeomSubset") {
        return {uiwidgets::Icon::Subset, uistyle::geometryColor};
    }
    if (type == "PointInstancer") {
        return {uiwidgets::Icon::Instancer, uistyle::instancerColor};
    }
    if (type == "Material") {
        return {uiwidgets::Icon::Material, uistyle::shadingColor};
    }
    if (type == "Shader" || type == "NodeGraph") {
        return {uiwidgets::Icon::Shader, uistyle::shadingColor};
    }
    if (type.contains("Light")) {
        return {uiwidgets::Icon::Light, uistyle::lightColor};
    }
    if (type == "Camera") {
        return {uiwidgets::Icon::Camera, uistyle::cameraColor};
    }
    if (type.starts_with("LOD") || type.ends_with("Heuristic")) {
        return {uiwidgets::Icon::Lod, uistyle::lodColor};
    }
    return {uiwidgets::Icon::Prim, uistyle::groupColor};
}

auto dimText() -> ImVec4 {
    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

// The prim's composition as chips on one line: instance, payload (in the Properties pane, where the Scene pane has its column), references,
// variant sets, an over in the edit target. Each is drawn after a SameLine but the first; false when there was none.
auto compositionChips(const EditorPrim& prim, bool payload) -> bool {
    bool any = false;
    auto next = [&any] {
        if (any) {
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        }
        any = true;
    };
    if (prim.instance) {
        next();
        uistyle::chip("inst", uistyle::instancerColor, "An instance: it shares its prototype with every instance of the same asset; what is under it isn't editable here");
    }
    if (payload && prim.payload) {
        next();
        uistyle::chip(prim.loaded ? "payload" : "unloaded", prim.loaded ? uistyle::changedColor : dimText(), prim.loaded ? "Its payloads are loaded" : "Its payloads aren't loaded: the editor opens with none");
    }
    if (prim.references) {
        next();
        uistyle::chip("ref", uistyle::lodColor, "It references another file: what it holds comes from there, under what this prim authors");
    }
    if (prim.variants) {
        next();
        uistyle::chip("var", uistyle::cameraColor, "It has variant sets: their selections are in the Properties pane");
    }
    if (prim.over) {
        next();
        uistyle::chip("over", uistyle::changedColor, "The edit target overrides it: an opinion on a prim a weaker layer or a referenced file defines");
    }
    return any;
}

// A layer's file name, for a chip; the edits layer, named as its scene is, by what it is.
auto layerShortName(const std::string& layer) -> std::string {
    if (layer.find(".ngen-editor/edits/") != std::string::npos) {
        return "edits layer";
    }
    auto slash = layer.find_last_of('/');
    return slash == std::string::npos ? layer : layer.substr(slash + 1);
}

} // namespace

// The Scene pane: a filter line, then the tree as a table, one prim a row: its kind's icon, its name and its composition's chips (the tree),
// its type, its payloads and its visibility.
auto EditorPanes::drawScene(EditorSession& session, ViewControls& controls) -> void {
    // The filter's text follows the session's when not typed in here: an agent sets it with scene.filter.
    if (!sceneFilterTyping && session.filter() != sceneFilter.data()) {
        copyText(session.filter(), sceneFilter);
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##filter", "Filter: a name or a type", sceneFilter.data(), sceneFilter.size())) {
        session.setFilter(sceneFilter.data());
    }
    sceneFilterTyping = ImGui::IsItemActive();
    bool filtering = !session.filter().empty();
    if (filtering) {
        if (filterSeen != session.filterGeneration()) {
            filterSeen = session.filterGeneration();
            filterMatches.clear();
            filterAncestors.clear();
            for (const auto& path : session.filterMatches().paths) {
                filterMatches.insert(path);
                for (auto slash = path.find_last_of('/'); slash != std::string::npos && slash > 0; slash = path.find_last_of('/', slash - 1)) {
                    filterAncestors.insert(path.substr(0, slash));
                }
            }
        }
        const auto& found = session.filterMatches();
        if (found.total == 0) {
            ImGui::TextDisabled("No loaded prim's name or type holds \"%s\"", session.filter().c_str());
        } else if (found.total > found.paths.size()) {
            ImGui::TextDisabled("%zu matches, the first %zu shown", found.total, found.paths.size());
        } else {
            ImGui::TextDisabled("%zu %s", found.total, found.total == 1 ? "match" : "matches");
        }
    }
    auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_NoBordersInBody;
    if (!ImGui::BeginTable("##scenetree", 4, tableFlags, ImVec2(0.0f, ImGui::GetContentRegionAvail().y))) {
        return;
    }
    float iconColumn = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.x * 2.0f;
    ImGui::TableSetupScrollFreeze(0, 1);
    // The name takes the width the chips leave. The type is hidden at first, the icon telling the kind and the row's tooltip the type: the
    // header's right-click menu shows it.
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoHide, 1.0f);
    ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultHide, 0.4f);
    ImGui::TableSetupColumn("Payload", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoHeaderLabel | ImGuiTableColumnFlags_NoResize, iconColumn);
    ImGui::TableSetupColumn("Visible", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoHeaderLabel | ImGuiTableColumnFlags_NoResize, iconColumn);
    ImGui::TableHeadersRow();
    drawTree(session, controls, "/", 0, filtering);
    ImGui::EndTable();
}

// The prims under a path, read from the stage when first drawn after it changed: only expanded nodes are read, so a large scene costs what is
// open. While filtering, only the matches and the prims above them are drawn, opened down to the matches. A run of closed siblings longer
// than a screenful is clipped to the rows in sight (a node can have thousands of children), each run with a clipper of its own; open nodes
// are drawn whole, so the tree keeps its lines.
auto EditorPanes::drawTree(EditorSession& session, ViewControls& controls, const std::string& path, int depth, bool filtering) -> void {
    if (depth > maxTreeDepth) {
        return;
    }
    const auto* children = childrenOf(session, path);
    if (children == nullptr) {
        return;
    }
    std::vector<const EditorPrim*> rows;
    rows.reserve(children->size());
    for (const auto& prim : *children) {
        bool match = filtering && filterMatches.contains(prim.path);
        bool above = filtering && filterAncestors.contains(prim.path);
        if (filtering && !match && !above) {
            continue;
        }
        rows.push_back(&prim);
    }
    bool reveal = revealRevision != session.selectionRevision();
    const auto& selection = session.selection();
    // Whether a row's node is open this frame: as ImGui keeps it, or opened down to a new selection or a filter's match.
    auto opens = [&](const EditorPrim& prim) {
        if (!prim.hasChildren) {
            return false;
        }
        if (reveal && selection.starts_with(prim.path + "/")) {
            return true;
        }
        if (filtering && filterAncestors.contains(prim.path)) {
            return true;
        }
        ImGui::PushID(prim.path.c_str());
        auto id = ImGui::GetID("##node");
        ImGui::PopID();
        return ImGui::TreeNodeGetOpen(id);
    };
    constexpr size_t clippedRun = 64;
    size_t at = 0;
    while (at < rows.size()) {
        if (opens(*rows[at])) {
            drawTreeRow(session, controls, *rows[at], depth, filtering);
            at++;
            continue;
        }
        auto end = at;
        while (end < rows.size() && !opens(*rows[end])) {
            end++;
        }
        if (end - at < clippedRun) {
            for (auto row = at; row < end; row++) {
                drawTreeRow(session, controls, *rows[row], depth, filtering);
            }
        } else {
            ImGuiListClipper clipper;
            clipper.Begin((int) (end - at));
            // A new selection's row is drawn though it is out of sight, so the list scrolls to it.
            for (auto row = at; row < end; row++) {
                if (reveal && rows[row]->path == selection) {
                    clipper.IncludeItemByIndex((int) (row - at));
                }
            }
            while (clipper.Step()) {
                for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
                    drawTreeRow(session, controls, *rows[at + (size_t) row], depth, filtering);
                }
            }
        }
        at = end;
    }
}

// One prim's row: its node, icon, name, chips, type, payload and visibility buttons, and its children when open.
auto EditorPanes::drawTreeRow(EditorSession& session, ViewControls& controls, const EditorPrim& prim, int depth, bool filtering) -> void {
    bool match = filtering && filterMatches.contains(prim.path);
    bool above = filtering && filterAncestors.contains(prim.path);
    ImGui::PushID(prim.path.c_str());
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_NavLeftJumpsToParent;
    if (!prim.hasChildren) {
        flags |= ImGuiTreeNodeFlags_Leaf;
    }
    if (prim.path == session.selection()) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    // A new selection, from a view or an agent, opens the tree down to it and scrolls to it.
    bool reveal = revealRevision != session.selectionRevision();
    if ((reveal && session.selection().starts_with(prim.path + "/")) || above) {
        ImGui::SetNextItemOpen(true);
    }
    bool open = ImGui::TreeNodeEx("##node", flags, "%s", "");
    if (reveal && prim.path == session.selection()) {
        ImGui::SetScrollHereY(0.5f);
    }
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        lastError = session.select(prim.path).value_or("");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s\n%s%s", prim.path.c_str(), prim.type.empty() ? "no type" : prim.type.c_str(), prim.hasChildren ? std::format(", {} {}", prim.childCount, prim.childCount == 1 ? "child" : "children").c_str() : "");
    }
    if (ImGui::BeginPopupContextItem("##menu")) {
        drawPrimMenu(session, controls, prim);
        ImGui::EndPopup();
    }
    // The name dimmed when the prim isn't shown, or is only above a match.
    bool dim = !prim.shown || (filtering && !match);
    auto kind = primKind(prim.type);
    ImGui::SameLine(0.0f, 0.0f);
    uiwidgets::icon(kind.icon, ImGui::GetColorU32(dim ? ImVec4(kind.color.x, kind.color.y, kind.color.z, 0.5f) : kind.color));
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (dim) {
        ImGui::TextDisabled("%s", prim.name.c_str());
    } else {
        ImGui::TextUnformatted(prim.name.c_str());
    }
    if (prim.hasChildren && !open) {
        ImGui::SameLine();
        ImGui::TextDisabled("%u", prim.childCount);
    }
    // The composition's chips after the name, so a row without any gives the name the whole width.
    if (prim.instance || prim.references || prim.variants || prim.over) {
        ImGui::SameLine();
        compositionChips(prim, false);
    }
    ImGui::TableSetColumnIndex(1);
    ImGui::TextDisabled("%s", prim.type.c_str());
    ImGui::TableSetColumnIndex(2);
    if (prim.payload) {
        auto color = prim.loaded ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(dimText());
        if (uiwidgets::smallIconButton("##payload", uiwidgets::Icon::Payload, color, prim.loaded ? "Its payloads are loaded: click to unload them and let go of what they hold" : "Its payloads aren't loaded (the editor opens with none): click to load them, in the background, to see and edit what is in them")) {
            lastError = session.load(prim.path, !prim.loaded).value_or("");
        }
    }
    ImGui::TableSetColumnIndex(3);
    if (prim.imageable) {
        auto color = prim.visible ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(dimText());
        if (uiwidgets::smallIconButton("##visible", prim.visible ? uiwidgets::Icon::Eye : uiwidgets::Icon::EyeClosed, color, prim.visible ? "Shown: click to hide it, authored into the edit target layer" : "Hidden: click to show it, authored into the edit target layer")) {
            lastError = session.setVisible(prim.path, !prim.visible).value_or("");
        }
    }
    if (open) {
        drawTree(session, controls, prim.path, depth + 1, filtering);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

auto EditorPanes::drawPrimMenu(EditorSession& session, ViewControls& controls, const EditorPrim& prim) -> void {
    if (ImGui::MenuItem("Select")) {
        lastError = session.select(prim.path).value_or("");
    }
    if (ImGui::MenuItem("Frame")) {
        lastError = session.select(prim.path).value_or("");
        controls.call("view.camera.frame", {{"target", prim.path}});
    }
    auto slash = prim.path.find_last_of('/');
    if (ImGui::MenuItem("Select Parent", nullptr, false, slash != std::string::npos && slash > 0)) {
        lastError = session.select(prim.path.substr(0, slash)).value_or("");
    }
    ImGui::Separator();
    if (prim.imageable && ImGui::MenuItem(prim.visible ? "Hide" : "Show")) {
        lastError = session.setVisible(prim.path, !prim.visible).value_or("");
    }
    if (prim.payload && ImGui::MenuItem(prim.loaded ? "Unload Payloads" : "Load Payloads")) {
        lastError = session.load(prim.path, !prim.loaded).value_or("");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Copy Path")) {
        ImGui::SetClipboardText(prim.path.c_str());
    }
}

// The Properties pane: a header (the kind's icon, the name, the path as breadcrumbs, the type and the composition's chips), then sections:
// Transform, Display, Variants, the attributes by namespace, and Composition (the layers holding an opinion on the prim).
auto EditorPanes::drawProperties(EditorSession& session) -> void {
    const auto& path = properties.path;
    const auto& prim = properties.prim;
    if (!prim) {
        ImGui::TextDisabled("Nothing selected: click a prim in the Scene pane or in a view.");
        return;
    }
    drawPrimHeader(session, *prim);
    auto section = [](const char* title) {
        return ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen);
    };
    const auto& current = properties.transform;
    if (current && section("Transform")) {
        if (uistyle::beginProperties("##transform")) {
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
                auto edit = uistyle::dragAxes(id, &value.x, speed);
                changed = changed || edit.changed;
                active = active || edit.active;
                released = released || edit.released;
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
            uistyle::endProperties();
        }
    }
    if (prim->imageable && section("Display")) {
        if (uistyle::beginProperties("##display")) {
            uistyle::property("Visible", "Authored into the edit target layer");
            bool visible = prim->visible;
            if (uistyle::checkbox("##visible", &visible)) {
                lastError = session.setVisible(path, visible).value_or("");
            }
            if (prim->visible && !prim->shown) {
                ImGui::SameLine();
                ImGui::TextDisabled("hidden by a prim above it");
            }
            uistyle::endProperties();
        }
    }
    if (!properties.variantSets.empty() && section("Variants")) {
        if (uistyle::beginProperties("##variants")) {
            drawVariants(session, path);
            uistyle::endProperties();
        }
    }
    drawAttributes(session, path);
    if (!properties.opinions.empty() && section("Composition")) {
        drawComposition();
    }
}

auto EditorPanes::drawPrimHeader(EditorSession& session, const EditorPrim& prim) -> void {
    auto kind = primKind(prim.type);
    float big = ImGui::GetFontSize() * 1.3f;
    ImGui::PushFont(nullptr, big);
    uiwidgets::icon(kind.icon, ImGui::GetColorU32(kind.color));
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x * 2.0f);
    ImGui::TextUnformatted(prim.name.c_str());
    ImGui::PopFont();
    // The path as breadcrumbs: each prim above it a link that selects it, wrapped when the line is full.
    float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    std::string at;
    size_t start = 1;
    bool first = true;
    while (start < prim.path.size()) {
        auto end = prim.path.find('/', start);
        if (end == std::string::npos) {
            break;
        }
        auto name = prim.path.substr(start, end - start);
        at = prim.path.substr(0, end);
        auto width = ImGui::CalcTextSize(name.c_str()).x + ImGui::CalcTextSize(" / ").x;
        if (!first) {
            ImGui::SameLine(0.0f, 0.0f);
            if (ImGui::GetCursorScreenPos().x + width > right) {
                ImGui::NewLine();
            }
        }
        ImGui::PushID(at.c_str());
        if (ImGui::TextLink(name.c_str())) {
            lastError = session.select(at).value_or("");
        }
        ImGui::PopID();
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextDisabled(" / ");
        first = false;
        start = end + 1;
    }
    if (!first) {
        ImGui::SameLine(0.0f, 0.0f);
    }
    ImGui::TextUnformatted(prim.name.c_str());
    ImGui::TextDisabled("%s", prim.type.empty() ? "no type" : prim.type.c_str());
    if (prim.childCount > 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("· %u %s", prim.childCount, prim.childCount == 1 ? "child" : "children");
    }
    ImGui::SameLine();
    compositionChips(prim, true);
    ImGui::Spacing();
}

// The attributes the engine reads, a section per namespace (lod:, streaming:, inputs:, the rest as Attributes), each row named without its
// namespace. A value is drawn bright when authored, dim when it is the schema's fallback; a chip names the layer when it is authored somewhere
// other than the edit target (where an edit of it goes), and a button removes the opinion. Numbers and vectors are drag fields, colours
// swatches, tokens with allowed values a list, a bool a checkbox, anything else text (a string bare, arrays as JSON, authored on Enter); a
// long array is shown by its length. A drag or a pick is authored once nothing is held any more, as one edit.
auto EditorPanes::drawAttributes(EditorSession& session, const std::string& path) -> void {
    if (attributesPath != path) {
        attributesPath = path;
        attributeText.clear();
        attributeTyping.clear();
        attributeEditName.clear();
        attributePending.reset();
    }
    std::vector<std::pair<std::string, std::vector<const EditorAttribute*>>> groups;
    for (const auto& attribute : properties.attributes) {
        auto colon = attribute.name.find(':');
        auto group = colon == std::string::npos ? std::string("Attributes") : attribute.name.substr(0, colon + 1);
        auto it = std::ranges::find_if(groups, [&group](const auto& entry) {
            return entry.first == group;
        });
        if (it == groups.end()) {
            groups.push_back({group, {}});
            it = groups.end() - 1;
        }
        it->second.push_back(&attribute);
    }
    std::string typing;
    for (const auto& [group, attributes] : groups) {
        if (!ImGui::CollapsingHeader(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            continue;
        }
        if (!uistyle::beginProperties(group.c_str())) {
            continue;
        }
        // The chips and the buttons line up in a column on the right: room for the widest chip of the section and the button.
        float chips = 0.0f;
        for (const auto* attribute : attributes) {
            auto chip = sourceChip(*attribute);
            if (!chip.empty()) {
                chips = std::max(chips, uistyle::chipWidth(chip.c_str()));
            }
        }
        for (const auto* attribute : attributes) {
            drawAttribute(session, path, *attribute, group == "Attributes" ? attribute->name : attribute->name.substr(group.size()), chips, typing);
        }
        uistyle::endProperties();
    }
    attributeTyping = typing;
    // A drag or a pick, authored when let go.
    if (attributePending && !ImGui::IsAnyItemActive()) {
        lastError = session.setAttribute(path, attributePending->first, attributePending->second).value_or("");
        attributePending.reset();
        attributeEditName.clear();
    }
}

auto EditorPanes::sourceChip(const EditorAttribute& attribute) const -> std::string {
    if (!attribute.authored) {
        return "fallback";
    }
    if (!editsLayerCache.empty() && attribute.source == editsLayerCache) {
        return "edit";
    }
    if (!attribute.source.empty() && attribute.source != editTargetCache) {
        return layerShortName(attribute.source);
    }
    return std::string();
}

auto EditorPanes::drawAttribute(EditorSession& session, const std::string& path, const EditorAttribute& attribute, const std::string& label, float chips, std::string& typing) -> void {
    ImGui::PushID(attribute.name.c_str());
    auto where = std::format("{}  {}{}\n{}: {} at {}", attribute.name, attribute.type, attribute.role.empty() ? std::string() : std::format(" ({})", attribute.role), attribute.authored ? "Its strongest opinion, where an edit goes" : "Not authored, the schema's fallback: an edit goes to the edit target", attribute.layer, attribute.specPath);
    uistyle::property(label.c_str(), where.c_str());
    // What follows the value: a chip naming where it comes from, unless that is the edit target, and the button removing the opinion.
    auto chip = sourceChip(attribute);
    float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    float trailing = ImGui::GetTextLineHeight() + spacing;
    if (chips > 0.0f) {
        trailing += chips + spacing;
    }
    auto valueAt = ImGui::GetCursorScreenPos();
    float width = std::max(ImGui::GetFontSize() * 4.0f, ImGui::GetContentRegionAvail().x - trailing);
    ImGui::SetNextItemWidth(width);
    if (!attribute.authored) {
        ImGui::PushStyleColor(ImGuiCol_Text, dimText());
    }
    const auto& value = attribute.value;
    auto numbers = [](const nlohmann::json& array) {
        return std::ranges::all_of(array, [](const nlohmann::json& element) {
            return element.is_number();
        });
    };
    // A colour or a vector is one value of numbers: an array of colours (color3f[] with three entries) is neither.
    bool isColor = attribute.role == "Color" && value.is_array() && (value.size() == 3 || value.size() == 4) && numbers(value);
    bool isVector = value.is_array() && value.size() == 3 && numbers(value);
    auto pend = [&](nlohmann::json next) {
        attributeEditName = attribute.name;
        attributePending = std::make_pair(attribute.name, std::move(next));
    };
    if (!attribute.editable) {
        if (attribute.count > 0) {
            ImGui::TextDisabled("%zu values", attribute.count);
        } else {
            ImGui::TextDisabled("(%s)", attribute.type.c_str());
        }
    } else if (value.is_boolean()) {
        bool on = value.get<bool>();
        if (uistyle::checkbox("##value", &on)) {
            lastError = session.setAttribute(path, attribute.name, on).value_or("");
        }
    } else if (value.is_string() && !attribute.allowedTokens.empty()) {
        auto selected = value.get<std::string>();
        if (ImGui::BeginCombo("##value", selected.c_str())) {
            for (const auto& token : attribute.allowedTokens) {
                if (ImGui::Selectable(token.c_str(), token == selected) && token != selected) {
                    lastError = session.setAttribute(path, attribute.name, token).value_or("");
                }
            }
            ImGui::EndCombo();
        }
    } else if (value.is_number()) {
        double number = attributeEditName == attribute.name && attributePending ? attributePending->second.get<double>() : value.get<double>();
        bool integer = value.is_number_integer();
        if (ImGui::DragScalar("##value", ImGuiDataType_Double, &number, integer ? 1.0f : std::max(0.001, std::abs(number) * 0.005), nullptr, nullptr, integer ? "%.0f" : "%.4g")) {
            pend(integer ? nlohmann::json((int64_t) std::llround(number)) : nlohmann::json(number));
        }
    } else if (isColor || isVector) {
        std::array<float, 4> values = {0.0f, 0.0f, 0.0f, 1.0f};
        const auto& source = attributeEditName == attribute.name && attributePending ? attributePending->second : value;
        for (size_t i = 0; i < source.size() && i < 4; i++) {
            values[i] = source[i].get<float>();
        }
        bool changed = false;
        if (isColor) {
            // A swatch that opens the picker, and the numbers beside it.
            auto flags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs | (value.size() == 4 ? ImGuiColorEditFlags_AlphaBar : ImGuiColorEditFlags_NoAlpha);
            changed = value.size() == 4 ? ImGui::ColorEdit4("##value", values.data(), flags) : ImGui::ColorEdit3("##value", values.data(), flags);
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            if (value.size() == 4) {
                ImGui::TextDisabled("%.3g, %.3g, %.3g, %.3g", values[0], values[1], values[2], values[3]);
            } else {
                ImGui::TextDisabled("%.3g, %.3g, %.3g", values[0], values[1], values[2]);
            }
        } else {
            changed = uistyle::dragAxes("##value", values.data(), 0.01f, "%.4g").changed;
        }
        if (changed) {
            auto next = nlohmann::json::array();
            for (size_t i = 0; i < value.size(); i++) {
                next.push_back(values[i]);
            }
            pend(std::move(next));
        }
    } else {
        auto& text = attributeText[attribute.name];
        if (attributeTyping != attribute.name) {
            copyText(valueText(value), text);
        }
        if (ImGui::InputText("##value", text.data(), text.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
            auto next = value.is_string() ? nlohmann::json(std::string(text.data())) : nlohmann::json::parse(text.data(), nullptr, false);
            if (next.is_discarded()) {
                lastError = std::format("{}: not JSON", attribute.name);
            } else {
                lastError = session.setAttribute(path, attribute.name, next).value_or("");
            }
        }
        if (ImGui::IsItemActive()) {
            typing = attribute.name;
        }
    }
    if (!attribute.authored) {
        ImGui::PopStyleColor();
    }
    // The chip and the button on the line's text, in their column.
    auto onText = [&](float x) {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(ImVec2(valueAt.x + x, valueAt.y + ImGui::GetStyle().FramePadding.y));
    };
    if (!chip.empty()) {
        onText(width + spacing);
        if (attribute.authored && attribute.source == editsLayerCache) {
            uistyle::chip(chip.c_str(), uistyle::changedColor, "Edited, not applied: the edits layer holds it, and Save moves it into the scene's layers");
        } else if (attribute.authored && attribute.layer != editTargetCache) {
            auto tip = std::format("Authored in {} at {}, a file the scene references: an edit of it goes there", attribute.layer, attribute.specPath);
            uistyle::chip(chip.c_str(), uistyle::lodColor, tip);
        } else if (attribute.authored) {
            auto tip = std::format("Its strongest opinion is in {}: an edit goes to {}, and Save moves it there", attribute.source, attribute.layer);
            uistyle::chip(chip.c_str(), dimText(), tip);
        } else {
            uistyle::chip(chip.c_str(), dimText(), "No layer authors it: the value is the schema's fallback, and an edit goes to the edit target");
        }
    }
    if (attribute.authored) {
        onText(width + spacing + (chips > 0.0f ? chips + spacing : 0.0f));
        auto tip = attribute.source == attribute.layer ? std::format("Remove this opinion from {}: the next weaker opinion, or the schema's fallback, shows", attribute.layer)
                                                       : std::format("Remove the opinion in {}: the edits layer shows the next weaker one, and Save removes it from {}", attribute.source, attribute.source);
        if (uiwidgets::smallIconButton("##clear", uiwidgets::Icon::Revert, ImGui::GetColorU32(ImGuiCol_Text), tip.c_str())) {
            lastError = session.clearAttribute(path, attribute.name).value_or("");
        }
    }
    ImGui::PopID();
}

auto EditorPanes::drawVariants(EditorSession& session, const std::string& path) -> void {
    for (const auto& set : properties.variantSets) {
        ImGui::PushID(set.set.c_str());
        uistyle::property(set.set.c_str(), "A variant set: the selection is authored into the edit target layer");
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

// The layers holding an opinion on the prim, strongest first: the edit target marked, the specifier, and the path in the layer when it isn't
// the prim's own (a referenced file's).
auto EditorPanes::drawComposition() -> void {
    if (!ImGui::BeginTable("##opinions", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        return;
    }
    ImGui::TableSetupColumn("layer", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("specifier", ImGuiTableColumnFlags_WidthFixed);
    for (const auto& opinion : properties.opinions) {
        ImGui::PushID(&opinion);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(layerShortName(opinion.layer).c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\nat %s", opinion.layer.c_str(), opinion.specPath.c_str());
        }
        if (opinion.editTarget) {
            ImGui::SameLine();
            uistyle::chip("edit target", uistyle::changedColor, "Edits are authored here");
        }
        if (opinion.specPath != properties.path) {
            ImGui::TextDisabled("  at %s", opinion.specPath.c_str());
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", opinion.specifier.c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}

auto EditorPanes::drawLayers(EditorSession& session) -> void {
    if (layersCache.empty()) {
        ImGui::TextDisabled("No scene open.");
        return;
    }
    auto pendingFor = [&session](const std::string& layer) {
        return std::ranges::count_if(session.pending(), [&layer](const EditorPending& entry) {
            return !entry.stale && entry.layer == layer;
        });
    };
    size_t inStack = std::ranges::count_if(layersCache, [](const EditorLayer& layer) {
        return layer.inLayerStack;
    });
    ImGui::TextDisabled("%zu layers, strongest first", inStack);
    ImGui::SetItemTooltip("The layer stack: what each layer says about a prim overrides what the layers below it say. Saves this run: %llu", (unsigned long long) session.saves());
    auto drawRows = [&](bool stack) {
        if (!ImGui::BeginTable(stack ? "##stack" : "##outside", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            return;
        }
        ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthFixed, ImGui::GetTextLineHeight());
        ImGui::TableSetupColumn("Save", ImGuiTableColumnFlags_WidthFixed, ImGui::GetTextLineHeight());
        float indent = ImGui::GetStyle().IndentSpacing;
        for (const auto& layer : layersCache) {
            if (layer.inLayerStack != stack) {
                continue;
            }
            ImGui::PushID(layer.identifier.c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // Indented by its depth, with a guide from its parent's column.
            if (layer.depth > 0) {
                auto at = ImGui::GetCursorScreenPos();
                float x = at.x + indent * ((float) layer.depth - 0.5f);
                float y = at.y + ImGui::GetTextLineHeight() * 0.5f;
                auto guide = ImGui::GetColorU32(ImGuiCol_TreeLines);
                ImGui::GetWindowDrawList()->AddLine(ImVec2(x, at.y - ImGui::GetStyle().CellPadding.y), ImVec2(x, y), guide);
                ImGui::GetWindowDrawList()->AddLine(ImVec2(x, y), ImVec2(x + indent * 0.4f, y), guide);
                ImGui::Indent(indent * (float) layer.depth);
            }
            bool selected = ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
            (void) selected;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                std::string text = layer.identifier;
                if (!layer.parent.empty()) {
                    text += std::format("\nA sublayer of {}", layer.parent);
                }
                if (layer.edits) {
                    text += "\nThe edits layer: the editor's, over the scene. Edits land here until Save applies them; the views open it";
                } else if (!layer.inLayerStack) {
                    text += "\nNot in the layer stack: a file the scene references, which an attribute edit wrote to; every scene using it sees the edit";
                } else if (layer.name == session.sceneId()) {
                    text += "\nThe scene's own root layer: a new opinion goes here on Apply";
                }
                if (layer.dirty) {
                    text += "\nEdited and not saved";
                }
                ImGui::SetTooltip("%s", text.c_str());
            }
            if (ImGui::BeginPopupContextItem("##menu")) {
                if (ImGui::MenuItem("Set as edit target", nullptr, false, layer.inLayerStack && !layer.editTarget)) {
                    lastError = session.stage().setEditTarget(layer.identifier).value_or("");
                }
                if (ImGui::MenuItem("Save", nullptr, false, layer.dirty)) {
                    session.saveLayers({layer.name});
                }
                if (ImGui::MenuItem("Show its changes", nullptr, false, pendingFor(layer.name) > 0)) {
                    changesLayer = layer.name;
                    changesWanted = true;
                }
                if (ImGui::MenuItem("Copy path")) {
                    ImGui::SetClipboardText(layer.name.c_str());
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine(0.0f, 0.0f);
            auto icon = layer.edits ? uiwidgets::Icon::EditsLayer : uiwidgets::Icon::Layer;
            auto colour = layer.edits ? uistyle::changedColor : (layer.inLayerStack ? uistyle::groupColor : uistyle::lodColor);
            uiwidgets::icon(icon, ImGui::GetColorU32(colour));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::TextUnformatted(layer.edits ? "edits layer" : layerShortName(layer.name).c_str());
            if (layer.dirty) {
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                auto at = ImGui::GetCursorScreenPos();
                float radius = ImGui::GetTextLineHeight() * 0.18f;
                ImGui::Dummy(ImVec2(radius * 2.0f, ImGui::GetTextLineHeight()));
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + radius, at.y + ImGui::GetTextLineHeight() * 0.5f), radius, ImGui::GetColorU32(uistyle::changedColor));
            }
            if (layer.name == session.sceneId()) {
                ImGui::SameLine();
                uistyle::chip("scene", uistyle::groupColor, "The scene's root layer");
            }
            if (auto count = pendingFor(layer.name); count > 0) {
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                auto text = std::format("{} pending", count);
                uistyle::chip(text.c_str(), uistyle::changedColor, "Changes Apply moves into this layer: click to show them");
                if (ImGui::IsItemClicked()) {
                    changesLayer = layer.name;
                    changesWanted = true;
                }
            }
            if (layer.depth > 0) {
                ImGui::Unindent(indent * (float) layer.depth);
            }
            ImGui::TableSetColumnIndex(1);
            if (layer.editTarget) {
                uiwidgets::icon(uiwidgets::Icon::Target, ImGui::GetColorU32(ImGuiCol_CheckMark));
                ImGui::SetItemTooltip("The edit target: edits are authored here (right-click a layer to set another)");
            }
            ImGui::TableSetColumnIndex(2);
            if (layer.dirty && uiwidgets::smallIconButton("##save", uiwidgets::Icon::Save, ImGui::GetColorU32(ImGuiCol_Text), "Save this layer's file")) {
                session.saveLayers({layer.name});
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    };
    drawRows(true);
    bool outside = std::ranges::any_of(layersCache, [](const EditorLayer& layer) {
        return !layer.inLayerStack;
    });
    if (outside) {
        ImGui::SeparatorText("Referenced files edited");
        drawRows(false);
    }
}

auto EditorPanes::drawChanges(EditorSession& session) -> void {
    if (session.editsLayer().empty()) {
        ImGui::TextDisabled(session.stage().isOpen() ? "This scene was opened without an edits layer." : "No scene open.");
        return;
    }
    const auto& pending = session.pending();
    // The prims the opinions are on, read again when the stage changed: their kind, for the icon.
    if (!busy && session.stage().revision() != changesRevision) {
        changesRevision = session.stage().revision();
        changesPrims.clear();
        for (const auto& entry : pending) {
            if (!entry.stale && !changesPrims.contains(entry.path)) {
                changesPrims[entry.path] = session.stage().prim(entry.path);
            }
        }
    }
    auto stale = session.pendingStale();
    auto unapplied = pending.size() - stale;
    // The header: the count large, Apply and Discard at the right.
    float big = ImGui::GetFontSize() * 1.3f;
    ImGui::PushFont(nullptr, big);
    ImGui::AlignTextToFramePadding();
    if (unapplied == 0) {
        ImGui::TextDisabled("No changes");
    } else {
        ImGui::Text("%zu change%s", unapplied, unapplied == 1 ? "" : "s");
    }
    ImGui::PopFont();
    auto& style = ImGui::GetStyle();
    float buttons = ImGui::CalcTextSize("Apply").x + ImGui::CalcTextSize("Discard").x + style.FramePadding.x * 4.0f + style.ItemSpacing.x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - buttons));
    ImGui::BeginDisabled(unapplied == 0);
    auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(accent.x * 1.15f, accent.y * 1.15f, accent.z * 1.15f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(accent.x * 0.85f, accent.y * 0.85f, accent.z * 0.85f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    if (ImGui::Button("Apply")) {
        lastError = session.applyEdits().value_or("");
    }
    ImGui::PopStyleColor(4);
    ImGui::SetItemTooltip("Move each change into the layer holding the strongest opinion below it (the scene's root for a new one), checked to "
                          "compose the same; undoable. Save applies too");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(pending.empty());
    if (ImGui::Button("Discard")) {
        lastError = session.discardEdits().value_or("");
    }
    ImGui::SetItemTooltip("Drop every change in the edits layer, stale ones too; undoable");
    ImGui::EndDisabled();
    if (pending.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Edits land in the edits layer and wait here until Save applies them to the scene's layers.");
        ImGui::TextDisabled("%s", session.editsLayer().c_str());
        ImGui::PopTextWrapPos();
        return;
    }
    // What Apply writes: the files the changes go to.
    std::vector<std::string> files;
    for (const auto& entry : pending) {
        if (!entry.stale && std::ranges::find(files, entry.layer) == files.end()) {
            files.push_back(entry.layer);
        }
    }
    if (!files.empty()) {
        std::string names;
        for (const auto& file : files) {
            names += (names.empty() ? "" : ", ") + layerShortName(file);
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Apply writes %s", names.c_str());
        ImGui::PopTextWrapPos();
    }
    if (!changesLayer.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Only those going to %s", layerShortName(changesLayer).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Show all")) {
            changesLayer.clear();
        }
    }
    auto drawOpinion = [&](const EditorPending& entry) {
        ImGui::PushID(entry.field.c_str());
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        auto rowMin = ImGui::GetCursorScreenPos();
        float cellWidth = ImGui::GetContentRegionAvail().x;
        ImGui::Indent();
        auto label = fieldLabel(entry);
        if (!entry.error.empty()) {
            ImGui::TextColored(uistyle::errorColor, "%s", label.c_str());
        } else {
            ImGui::TextUnformatted(label.c_str());
        }
        auto before = displayValue(entry.before);
        auto after = displayValue(entry.value);
        // Before -> after on a line of its own under the field, so every change reads the same however long its values are.
        float inner = ImGui::GetStyle().ItemInnerSpacing.x;
        float arrow = ImGui::GetTextLineHeight();
        ImGui::Indent();
        ImGui::TextDisabled("%s", before.c_str());
        ImGui::SameLine(0.0f, inner);
        valueArrow(arrow);
        ImGui::SameLine(0.0f, inner);
        ImGui::TextUnformatted(after.c_str());
        if (entry.clear) {
            ImGui::SameLine();
            uistyle::chip("cleared", uistyle::removedColor, "A clear: Apply removes the opinion from its layer, so what is weaker shows");
        }
        ImGui::Unindent();
        ImGui::Unindent();
        // The tooltip over the whole cell, not only its last item.
        auto rowMax = ImVec2(rowMin.x + cellWidth, ImGui::GetItemRectMax().y);
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(rowMin, rowMax)) {
            ImGui::SetTooltip("%s on %s\nbefore: %s\nafter: %s%s", entry.field.c_str(), entry.path.c_str(), entry.before.dump().c_str(), entry.value.dump().c_str(), entry.error.empty() ? "" : ("\n" + entry.error).c_str());
        }
        ImGui::TableSetColumnIndex(1);
        if (entry.stale) {
            uiwidgets::icon(uiwidgets::Icon::Stale, ImGui::GetColorU32(dimText()));
            ImGui::SetItemTooltip("Stale: the scene has no prim at %s. Apply leaves it; Discard drops it", entry.path.c_str());
        } else if (!entry.layer.empty()) {
            auto file = layerShortName(entry.layer);
            uistyle::chip(file.c_str(), dimText(), std::format("Apply moves it into {}", entry.layer));
        }
        ImGui::TableSetColumnIndex(2);
        if (uiwidgets::smallIconButton("##discard", uiwidgets::Icon::Revert, ImGui::GetColorU32(ImGuiCol_Text), "Discard this change: what is below it shows again")) {
            lastError = session.discardEdits(entry.path, entry.field).value_or("");
        }
        ImGui::PopID();
    };
    auto drawGroup = [&](bool staleOnes) {
        if (!ImGui::BeginTable(staleOnes ? "##stale" : "##changes", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            return;
        }
        // Not clipped: a change's values, on the line under its field, may run on under the empty part of the next column.
        ImGui::TableSetupColumn("Change", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoClip);
        ImGui::TableSetupColumn("Goes to", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Discard", ImGuiTableColumnFlags_WidthFixed, ImGui::GetTextLineHeight());
        // A row per prim, in the order the edits layer holds them, its changes under it.
        std::vector<std::string> prims;
        for (const auto& entry : pending) {
            if (entry.stale != staleOnes || (!changesLayer.empty() && entry.layer != changesLayer)) {
                continue;
            }
            if (std::ranges::find(prims, entry.path) == prims.end()) {
                prims.push_back(entry.path);
            }
        }
        for (const auto& path : prims) {
            ImGui::PushID(path.c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            auto found = changesPrims.find(path);
            const EditorPrim* prim = found != changesPrims.end() && found->second ? &*found->second : nullptr;
            auto flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            if (path == session.selection()) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            bool open = ImGui::TreeNodeEx("##prim", flags, "%s", "");
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && !staleOnes) {
                lastError = session.select(path).value_or("");
            }
            size_t count = std::ranges::count_if(pending, [&path, staleOnes](const EditorPending& entry) {
                return entry.path == path && entry.stale == staleOnes;
            });
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                ImGui::SetTooltip("%s\n%s, %zu change%s", path.c_str(), prim != nullptr && !prim->type.empty() ? prim->type.c_str() : (staleOnes ? "not on the stage" : "no type"), count, count == 1 ? "" : "s");
            }
            if (ImGui::BeginPopupContextItem("##menu")) {
                if (ImGui::MenuItem("Select", nullptr, false, !staleOnes)) {
                    lastError = session.select(path).value_or("");
                }
                if (ImGui::MenuItem("Discard its changes")) {
                    lastError = session.discardEdits(path).value_or("");
                }
                if (ImGui::MenuItem("Copy path")) {
                    ImGui::SetClipboardText(path.c_str());
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine(0.0f, 0.0f);
            if (staleOnes) {
                uiwidgets::icon(uiwidgets::Icon::Stale, ImGui::GetColorU32(dimText()));
            } else {
                auto kind = primKind(prim != nullptr ? prim->type : std::string());
                uiwidgets::icon(kind.icon, ImGui::GetColorU32(kind.color));
            }
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            auto name = path.substr(path.find_last_of('/') + 1);
            if (staleOnes) {
                ImGui::TextDisabled("%s", path.c_str());
            } else {
                ImGui::TextUnformatted(name.c_str());
            }
            if (!open) {
                ImGui::SameLine();
                ImGui::TextDisabled("%zu", count);
            }
            ImGui::TableSetColumnIndex(2);
            if (uiwidgets::smallIconButton("##discardprim", uiwidgets::Icon::Revert, ImGui::GetColorU32(dimText()), "Discard every change on this prim")) {
                lastError = session.discardEdits(path).value_or("");
            }
            if (open) {
                for (const auto& entry : pending) {
                    if (entry.path == path && entry.stale == staleOnes && (changesLayer.empty() || entry.layer == changesLayer)) {
                        drawOpinion(entry);
                    }
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    };
    drawGroup(false);
    if (stale > 0) {
        auto title = std::format("Stale ({})###stale", stale);
        if (ImGui::CollapsingHeader(title.c_str())) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("On prims the scene no longer has (it changed on disk): Apply leaves them, Discard drops them.");
            ImGui::PopTextWrapPos();
            drawGroup(true);
        }
    }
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
