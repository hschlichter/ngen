#include "hierarchywindow.h"

#include "uistyle.h"
#include "viewscene.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <utility>

namespace {

// Children fetched per query; a prim with more shows a button for the next page.
constexpr uint32_t childPage = 2000;

const ImVec4 proxyColor = ImVec4(0.6f, 0.6f, 0.6f, 1.0f);
const ImVec4 tagColor = ImVec4(0.55f, 0.75f, 1.0f, 1.0f);
const ImVec4 unloadedColor = ImVec4(1.0f, 0.6f, 0.3f, 1.0f);
const ImVec4 warningColor = ImVec4(1.0f, 0.8f, 0.3f, 1.0f);

// A payload's state, as its row's name and tag show it.
auto payloadColor(PayloadState state) -> ImVec4 {
    switch (state) {
        case PayloadState::Unloaded:
            return ImVec4(0.55f, 0.55f, 0.6f, 1.0f);
        case PayloadState::Loading:
            return ImVec4(1.0f, 0.85f, 0.25f, 1.0f);
        case PayloadState::Loaded:
            return ImVec4(0.45f, 0.85f, 0.45f, 1.0f);
        case PayloadState::Unloading:
            return ImVec4(1.0f, 0.5f, 0.2f, 1.0f);
        case PayloadState::Failed:
            return ImVec4(1.0f, 0.3f, 0.3f, 1.0f);
    }
    return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
}

constexpr std::array payloadStates = {PayloadState::Loaded, PayloadState::Loading, PayloadState::Unloading, PayloadState::Unloaded, PayloadState::Failed};

auto parentOf(const std::string& path) -> std::string {
    auto slash = path.rfind('/');
    if (slash == 0 || slash == std::string::npos) {
        return "/";
    }
    return path.substr(0, slash);
}

// The World may have changed: the scene composed again, a session opinion changed, or what is drawn did.
auto sceneKeyOf(const ViewScene& scene) -> uint64_t {
    const auto& snapshot = scene.snapshot();
    uint64_t key = std::hash<std::string>{}(snapshot.id);
    key ^= snapshot.revision * 0x9E3779B97F4A7C15ull;
    key ^= (uint64_t) snapshot.prims << 21;
    // The session opinions by content, so a rule or selection changed in place counts too.
    std::hash<std::string> hash;
    for (const auto& [path, sets] : snapshot.sessionVariants) {
        for (const auto& [set, variant] : sets) {
            key = key * 31 + hash(path + "\n" + set + "\n" + variant);
        }
    }
    for (const auto& [path, rule] : snapshot.loadRules.rules) {
        key = key * 31 + hash(path) + (uint64_t) rule;
    }
    key ^= snapshot.loadRules.policy == LoadPolicy::LoadNone ? 0x5555ull : 0;
    return key;
}

auto fetchChildren(HierarchyWindowState& state, ViewScene& scene, const std::string& path, uint32_t offset) -> void {
    auto& node = state.nodes[path];
    if (node.fetching) {
        return;
    }
    node.fetching = true;
    auto key = state.sceneKey;
    PrimQuery query;
    query.path = path;
    query.childOffset = offset;
    query.childCount = childPage;
    scene.queryPrim(std::move(query), [&state, path, offset, key](const PrimQueryAnswer& answer) {
        auto& node = state.nodes[path];
        node.fetching = false;
        if (!answer.found) {
            node.fetched = true;
            node.fetchedAt = key;
            node.children.clear();
            return;
        }
        node.prim = answer.prim;
        if (offset == 0) {
            node.children.clear();
        }
        for (const auto& child : answer.children) {
            bool listed = state.nodes.contains(child.path);
            auto& childNode = state.nodes[child.path];
            childNode.prim = child;
            // The root prims open when first listed; their children are fetched by drawHierarchyWindow.
            if (path == "/" && !listed) {
                childNode.expanded = true;
            }
            node.children.push_back(child.path);
        }
        node.fetched = true;
        node.fetchedAt = key;
    });
}

auto fetchDetails(HierarchyWindowState& state, ViewScene& scene) -> void {
    if (state.inspected.empty() || state.detailsFetching) {
        return;
    }
    state.detailsFetching = true;
    auto key = state.sceneKey;
    auto path = state.inspected;
    PrimQuery query;
    query.path = path;
    query.details = true;
    scene.queryPrim(std::move(query), [&state, path, key](const PrimQueryAnswer& answer) {
        state.detailsFetching = false;
        if (path != state.inspected) {
            return;
        }
        state.detailsAt = key;
        if (answer.found) {
            state.details = answer.prim;
        } else {
            state.details.reset();
        }
    });
}

// Opens the reveal path's ancestors one page at a time; once they are listed, the path is inspected and scrolled to.
auto advanceReveal(HierarchyWindowState& state, ViewScene& scene) -> void {
    if (state.reveal.empty()) {
        return;
    }
    std::vector<std::string> ancestors;
    for (auto at = parentOf(state.reveal);; at = parentOf(at)) {
        ancestors.push_back(at);
        if (at == "/") {
            break;
        }
    }
    std::ranges::reverse(ancestors);
    for (const auto& ancestor : ancestors) {
        auto& node = state.nodes[ancestor];
        node.expanded = true;
        if (!node.fetched) {
            fetchChildren(state, scene, ancestor, 0);
            return;
        }
    }
    state.inspected = state.reveal;
    state.details.reset();
    state.selected = state.revealSelection.empty() ? std::set<std::string>{state.reveal} : std::exchange(state.revealSelection, {});
    state.scrollTo = state.reveal;
    state.focusRow = state.reveal;
    state.reveal.clear();
}

auto lowered(std::string_view text) -> std::string {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return (char) std::tolower(c); });
    return out;
}

struct Row {
    std::string path;
    int depth = 0;
};

auto flatten(const HierarchyWindowState& state, const std::string& path, int depth, std::vector<Row>& rows) -> void {
    auto it = state.nodes.find(path);
    if (it == state.nodes.end()) {
        return;
    }
    for (const auto& child : it->second.children) {
        rows.push_back({.path = child, .depth = depth});
        auto childNode = state.nodes.find(child);
        if (childNode != state.nodes.end() && childNode->second.expanded) {
            flatten(state, child, depth + 1, rows);
        }
    }
}

auto drawTags(const PrimInfo& prim, const LoadRules& rules) -> void {
    if (!prim.typeName.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", prim.typeName.c_str());
    }
    auto tag = [](const ImVec4& color, const char* text) {
        ImGui::SameLine();
        ImGui::TextColored(color, "%s", text);
    };
    if (prim.instance) {
        tag(tagColor, "instance");
    }
    if (prim.hasPayload) {
        auto payload = payloadState(prim, rules);
        ImGui::SameLine();
        ImGui::TextColored(payloadColor(payload), "payload %s", payloadStateName(payload));
        if (rules.rules.contains(prim.path)) {
            tag(tagColor, "rule");
        }
    }
    for (const auto& variantSet : prim.variantSets) {
        if (variantSet.session) {
            tag(tagColor, "variant");
            break;
        }
    }
    if (prim.lodRoot) {
        tag(tagColor, prim.lodStreams ? "LOD root" : "LOD group");
    }
    if (prim.lodLevel && !prim.lodLevelLinked) {
        tag(unloadedColor, "level not loaded");
    }
    if (prim.pointInstancer) {
        tag(tagColor, "instancer");
    }
    if (!prim.active) {
        tag(proxyColor, "inactive");
    }
    if (!prim.defined) {
        tag(proxyColor, "over");
    }
}

// Makes a row the inspected prim, the one selected and the view's selection, as a click does.
auto inspectRow(HierarchyWindowState& state, const std::string& path) -> void {
    state.inspected = path;
    state.details.reset();
    state.selected = {path};
    state.selectRequest = path;
}

auto drawTree(HierarchyWindowState& state, ViewScene& scene) -> void {
    const auto& rules = scene.loadRules();
    std::vector<Row> rows;
    std::string filter = lowered(state.filterText.data());
    bool treeFocused = ImGui::IsWindowFocused();
    if (treeFocused) {
        state.focusedPane = HierarchyWindowState::Pane::Tree;
    }
    // Left on a closed row (or a leaf) steps to its parent, Right on an open one into its first child; ImGui opens and closes rows itself.
    // The tree as it was last frame decides, so a row the same key opens or closes isn't stepped through at once.
    if (treeFocused && filter.empty() && !ImGui::GetIO().WantTextInput && !state.navPath.empty()) {
        auto node = state.nodes.find(state.navPath);
        if (node != state.nodes.end()) {
            bool open = node->second.expanded && node->second.prim.childCount > 0;
            auto parent = parentOf(state.navPath);
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && !open && parent != "/") {
                state.focusRow = parent;
                inspectRow(state, parent);
            } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && open && !node->second.children.empty()) {
                state.focusRow = node->second.children.front();
                inspectRow(state, state.focusRow);
            }
        }
    }
    if (filter.empty()) {
        flatten(state, "/", 0, rows);
    } else {
        // Filtering lists every prim fetched so far whose name matches, by full path.
        for (const auto& [path, node] : state.nodes) {
            if (path != "/" && lowered(node.prim.name).find(filter) != std::string::npos) {
                rows.push_back({.path = path, .depth = 0});
            }
        }
        std::ranges::sort(rows, {}, &Row::path);
    }
    if (!state.scrollTo.empty()) {
        auto found = std::ranges::find(rows, state.scrollTo, &Row::path);
        if (found != rows.end()) {
            float line = ImGui::GetTextLineHeightWithSpacing();
            ImGui::SetScrollY(std::max(0.0f, (float) (found - rows.begin()) * line - ImGui::GetWindowHeight() * 0.4f));
        }
        state.scrollTo.clear();
    }
    // Multi-selection over the rows listed, by row index (ImGui's BeginMultiSelect); the selection itself is kept by path.
    auto applyRequests = [&](ImGuiMultiSelectIO* io) {
        for (const ImGuiSelectionRequest& request : io->Requests) {
            if (request.Type == ImGuiSelectionRequestType_SetAll) {
                state.selected.clear();
                if (request.Selected) {
                    for (const auto& row : rows) {
                        state.selected.insert(row.path);
                    }
                }
            } else if (request.Type == ImGuiSelectionRequestType_SetRange) {
                for (auto i = request.RangeFirstItem; i <= request.RangeLastItem && i < (ImGuiSelectionUserData) rows.size(); i++) {
                    if (request.Selected) {
                        state.selected.insert(rows[(size_t) i].path);
                    } else {
                        state.selected.erase(rows[(size_t) i].path);
                    }
                }
            }
        }
    };
    auto* multiSelect = ImGui::BeginMultiSelect(ImGuiMultiSelectFlags_ClearOnEscape | ImGuiMultiSelectFlags_BoxSelect1d, (int) state.selected.size(), (int) rows.size());
    applyRequests(multiSelect);
    ImGuiListClipper clipper;
    clipper.Begin((int) rows.size());
    if (multiSelect->RangeSrcItem != -1) {
        clipper.IncludeItemByIndex((int) multiSelect->RangeSrcItem);
    }
    if (!state.focusRow.empty()) {
        auto found = std::ranges::find(rows, state.focusRow, &Row::path);
        if (found != rows.end()) {
            clipper.IncludeItemByIndex((int) (found - rows.begin()));
        }
    }
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
            const auto& row = rows[(size_t) i];
            auto& node = state.nodes[row.path];
            const auto& prim = node.prim;
            ImGui::PushID(row.path.c_str());
            float indent = (float) row.depth * ImGui::GetTreeNodeToLabelSpacing();
            if (indent > 0.0f) {
                ImGui::Indent(indent);
            }
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (prim.childCount == 0) {
                flags |= ImGuiTreeNodeFlags_Leaf;
            }
            if (state.selected.contains(row.path)) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            ImGui::SetNextItemSelectionUserData(i);
            ImGui::SetNextItemOpen(node.expanded);
            // A prim with a payload is named in its payload's colour; one inside an instance is grey.
            bool coloured = prim.hasPayload || prim.instanceProxy;
            if (prim.hasPayload) {
                ImGui::PushStyleColor(ImGuiCol_Text, payloadColor(payloadState(prim, rules)));
            } else if (prim.instanceProxy) {
                ImGui::PushStyleColor(ImGuiCol_Text, proxyColor);
            }
            std::string label = filter.empty() ? prim.name : row.path;
            bool open = ImGui::TreeNodeEx("##row", flags, "%s", label.c_str());
            if (coloured) {
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemToggledOpen()) {
                node.expanded = open;
                if (open && !node.fetched) {
                    fetchChildren(state, scene, row.path, 0);
                }
            } else if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                // The prim clicked last is inspected and is the view's selection; Ctrl and Shift add to what is selected here.
                state.inspected = row.path;
                state.details.reset();
                state.selectRequest = row.path;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    state.frameRequest = true;
                }
            }
            // The keyboard cursor: moved to a row asked for (in the tree's focus, or kept for when the tree gets it), and followed: the
            // row it moves to is inspected and is the view's selection.
            if (row.path == state.focusRow) {
                state.focusRow.clear();
                if (treeFocused) {
                    ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
                    ImGui::SetNavCursorVisible(true);
                } else {
                    ImGui::GetCurrentWindow()->NavLastIds[ImGuiNavLayer_Main] = ImGui::GetItemID();
                }
                state.navPath = row.path;
                if (!ImGui::IsItemVisible()) {
                    ImGui::SetScrollHereY(0.5f);
                }
            } else if (treeFocused && ImGui::IsItemFocused() && state.navPath != row.path) {
                state.navPath = row.path;
                if (row.path != state.inspected) {
                    state.inspected = row.path;
                    state.details.reset();
                    state.selectRequest = row.path;
                }
            }
            drawTags(prim, rules);
            if (node.expanded && node.fetched && node.children.size() < prim.childCount) {
                ImGui::SameLine();
                auto more = std::format("{} of {}: next {}##more", node.children.size(), prim.childCount, childPage);
                if (ImGui::SmallButton(more.c_str())) {
                    fetchChildren(state, scene, row.path, (uint32_t) node.children.size());
                }
            }
            if (node.expanded && node.fetching && node.children.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("(fetching)");
            }
            if (indent > 0.0f) {
                ImGui::Unindent(indent);
            }
            ImGui::PopID();
        }
    }
    multiSelect = ImGui::EndMultiSelect();
    applyRequests(multiSelect);
}

auto loadRuleName(LoadRule rule) -> const char* {
    switch (rule) {
        case LoadRule::All:
            return "load";
        case LoadRule::Only:
            return "load only";
        case LoadRule::None:
            return "unload";
    }
    return "load (all)";
}

// A value of the inspector, as an item the keyboard moves through: a click or Space selects it, Ctrl+C copies the one under the keyboard
// cursor (else the one selected), and its context menu copies it. As wide as its text, so a button can follow it on the row.
auto valueItem(HierarchyWindowState& state, const std::string& text, std::optional<ImVec4> color = std::nullopt) -> void {
    int id = state.valueCount++;
    auto key = std::format("{}\n{}", id, text);
    ImGui::PushID(id);
    if (color) {
        ImGui::PushStyleColor(ImGuiCol_Text, *color);
    }
    ImGui::AlignTextToFramePadding();
    bool selected = state.selectedValue == key;
    if (ImGui::Selectable(std::format("{}##value", text).c_str(), selected, ImGuiSelectableFlags_None, ImVec2(ImGui::CalcTextSize(text.c_str()).x, 0.0f))) {
        state.selectedValue = key;
        state.selectedText = text;
    }
    if (color) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemFocused()) {
        state.focusedText = text;
    }
    if (ImGui::BeginPopupContextItem("##copy")) {
        if (ImGui::MenuItem("Copy")) {
            ImGui::SetClipboardText(text.c_str());
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

// A row of the inspector's property grid whose value is text.
auto textProperty(HierarchyWindowState& state, const char* label, const std::string& value, std::string_view tooltip = {}) -> void {
    uistyle::property(label, tooltip);
    valueItem(state, value);
}

// A row naming an asset, with a button that shows it in the Assets window.
auto assetProperty(HierarchyWindowState& state, const char* label, const std::string& asset) -> void {
    if (asset.empty()) {
        return;
    }
    uistyle::property(label);
    valueItem(state, asset);
    ImGui::SameLine();
    ImGui::PushID(label);
    if (ImGui::SmallButton("Assets")) {
        // A material instance's key names its pack before any '?'.
        state.assetRequest = asset.substr(0, asset.find('?'));
    }
    ImGui::PopID();
}

// The width a combo leaves for a button after it on the same row.
auto widthBeside(const char* button) -> float {
    const auto& style = ImGui::GetStyle();
    return ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(button).x - style.FramePadding.x * 2.0f - style.ItemSpacing.x;
}

// The variant sets several selected prims have, by name: each prim's own state of the set, the variants any of them offers (in the order
// first seen) and the selections they hold.
struct SharedVariantSet {
    std::vector<std::pair<std::string, const VariantSetState*>> prims;
    std::vector<std::string> variants;
    std::set<std::string> selected;
    size_t session = 0;
};

// The load rule choices of the inspector's Load combo, in its order: none (the open policy or a rule above decides), then the rules.
constexpr std::array<std::optional<LoadRule>, 4> loadChoices = {std::nullopt, LoadRule::All, LoadRule::Only, LoadRule::None};

auto loadChoiceName(std::optional<LoadRule> rule) -> const char* {
    return rule ? loadRuleName(*rule) : "no rule";
}

// A row's combo of load rules for `paths`: `current` is their rule when they share one ("(mixed)" otherwise). Choosing sets it on every one.
auto loadRuleCombo(ViewScene& scene, const std::vector<std::string>& paths, std::optional<std::optional<LoadRule>> current) -> void {
    const char* preview = current ? loadChoiceName(*current) : "(mixed)";
    if (!ImGui::BeginCombo("##load", preview)) {
        return;
    }
    for (auto choice : loadChoices) {
        bool chosen = current && *current == choice;
        if (ImGui::Selectable(loadChoiceName(choice), chosen) && !chosen) {
            for (const auto& path : paths) {
                if (choice) {
                    scene.setLoadRule(path, *choice);
                } else {
                    scene.resetLoadRule(path);
                }
            }
        }
    }
    ImGui::EndCombo();
}

auto ruleAt(const LoadRules& rules, const std::string& path) -> std::optional<LoadRule> {
    auto rule = rules.rules.find(path);
    if (rule == rules.rules.end()) {
        return std::nullopt;
    }
    return rule->second;
}

// A variant picked in the window: an edit for the editor when the view is attached to one, else the view's session selection.
auto pickVariant(HierarchyWindowState& state, ViewScene& scene, const std::string& path, const std::string& set, const std::string& variant) -> void {
    if (state.editorAttached) {
        state.variantRequests.push_back({.path = path, .set = set, .variant = variant});
        return;
    }
    scene.setVariantSelection(path, set, variant);
}

// A row of a variant set: a combo of `variants` whose preview is `preview`, and a Reset button beside it when `session`.
// Returns the variant chosen, and sets `reset` when Reset is pressed.
auto variantRow(const std::string& label, std::string_view tooltip, std::string preview, const std::vector<std::string>& variants, const std::string& selected, bool session, bool& reset) -> std::optional<std::string> {
    std::optional<std::string> picked;
    uistyle::property(label.c_str(), tooltip);
    if (session) {
        ImGui::SetNextItemWidth(widthBeside("Reset"));
    }
    if (ImGui::BeginCombo("##set", preview.c_str())) {
        for (const auto& variant : variants) {
            bool chosen = variant == selected;
            if (ImGui::Selectable(variant.c_str(), chosen) && !chosen) {
                picked = variant;
            }
        }
        ImGui::EndCombo();
    }
    if (session) {
        ImGui::SameLine();
        reset = ImGui::Button("Reset");
    }
    return picked;
}

// With several prims selected: what applies to them all. The load rule of every one whose payload the rules decide, and the variant sets
// they have, each a combo that selects the variant for every one offering it (instance proxies left out: USD ignores session opinions there).
auto drawSelection(HierarchyWindowState& state, ViewScene& scene) -> void {
    const auto& rules = scene.loadRules();
    std::vector<std::string> withPayload;
    std::map<std::string, SharedVariantSet> sharedSets;
    for (const auto& path : state.selected) {
        auto node = state.nodes.find(path);
        if (node == state.nodes.end()) {
            continue;
        }
        const auto& prim = node->second.prim;
        if (prim.hasPayload && prim.loadRulesApply) {
            withPayload.push_back(path);
        }
        if (prim.instanceProxy) {
            continue;
        }
        for (const auto& variantSet : prim.variantSets) {
            auto& shared = sharedSets[variantSet.set];
            shared.prims.emplace_back(path, &variantSet);
            for (const auto& variant : variantSet.variants) {
                if (std::ranges::find(shared.variants, variant) == shared.variants.end()) {
                    shared.variants.push_back(variant);
                }
            }
            shared.selected.insert(variantSet.selected);
            if (variantSet.session) {
                shared.session++;
            }
        }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%zu selected", state.selected.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Frame all")) {
        state.frameRequest = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(F)");
    if (!uistyle::beginProperties("##selection")) {
        return;
    }
    uistyle::property("Payloads", "The selected prims whose payload the session load rules decide (not inside an instance or a LOD level), by state.");
    ImGui::AlignTextToFramePadding();
    if (withPayload.empty()) {
        ImGui::TextDisabled("none the rules decide");
    }
    bool first = true;
    for (auto payload : payloadStates) {
        auto count = std::ranges::count_if(withPayload, [&](const std::string& path) { return payloadState(state.nodes[path].prim, rules) == payload; });
        if (count == 0) {
            continue;
        }
        if (!first) {
            ImGui::SameLine();
        }
        first = false;
        ImGui::TextColored(payloadColor(payload), "%lld %s", (long long) count, payloadStateName(payload));
    }
    if (!withPayload.empty()) {
        // Their rule when every one has the same, else none ("(mixed)").
        auto firstRule = ruleAt(rules, withPayload.front());
        std::optional<std::optional<LoadRule>> shared(std::in_place, firstRule);
        for (const auto& path : withPayload) {
            if (ruleAt(rules, path) != firstRule) {
                shared.reset();
                break;
            }
        }
        uistyle::property("Load rule", "Set on every selected prim with a payload the rules decide. No rule: the open policy, or a rule above, decides.");
        loadRuleCombo(scene, withPayload, shared);
    }
    for (const auto& [name, shared] : sharedSets) {
        ImGui::PushID(name.c_str());
        std::string preview = shared.selected.size() > 1 ? std::string("(mixed)") : (shared.selected.begin()->empty() ? std::string("(none)") : *shared.selected.begin());
        if (shared.session > 0) {
            preview += std::format(" (session on {})", shared.session);
        }
        std::string selected = shared.selected.size() == 1 ? *shared.selected.begin() : std::string();
        bool reset = false;
        auto label = std::format("{} ({} of {})", name, shared.prims.size(), state.selected.size());
        auto tooltip = state.editorAttached ? "A variant set the selected prims have. A choice applies to every one that offers the variant, authored by the editor."
                                            : "A variant set the selected prims have. A choice applies to every one that offers the variant, as a session selection.";
        auto picked = variantRow(label, tooltip, preview, shared.variants, selected, shared.session > 0, reset);
        for (const auto& [path, variantSet] : shared.prims) {
            if (picked && variantSet->selected != *picked && std::ranges::find(variantSet->variants, *picked) != variantSet->variants.end()) {
                pickVariant(state, scene, path, name, *picked);
            }
            if (reset && variantSet->session) {
                scene.resetVariantSelection(path, name);
            }
        }
        ImGui::PopID();
    }
    uistyle::endProperties();
    ImGui::SeparatorText("Inspected (its controls apply to it alone)");
}

// What the prim is, in a line: its type, specifier, state and children.
auto primSummary(const PrimInfo& prim) -> std::string {
    std::string text = prim.typeName.empty() ? std::string("no type") : prim.typeName;
    text += prim.defined ? (prim.abstract ? ", class" : ", def") : ", over only";
    if (!prim.active) {
        text += ", inactive";
    }
    if (prim.instance) {
        text += ", instance";
    }
    if (prim.instanceProxy) {
        text += ", instance proxy (the prototype's, shared)";
    }
    if (prim.purpose) {
        text += std::format(", purpose {}", purposeName(*prim.purpose));
    }
    if (prim.invisible) {
        text += ", invisible";
    }
    text += std::format(", {} {}", prim.childCount, prim.childCount == 1 ? "child" : "children");
    if (prim.pointCount >= 0) {
        text += std::format(", {} points", prim.pointCount);
    }
    if (prim.pointInstancer) {
        text += std::format(", instancing {} points", prim.instancerPoints);
    }
    return text;
}

auto vectorText(const glm::vec3& v) -> std::string {
    return std::format("{:.3f}, {:.3f}, {:.3f}", v.x, v.y, v.z);
}

// A section of the inspector, open until closed by hand.
auto section(const char* name) -> bool {
    return ImGui::CollapsingHeader(name, ImGuiTreeNodeFlags_DefaultOpen);
}

// A transform's rows: position, rotation (Euler angles in degrees, XYZ) and scale, as the gizmos decompose it (shear dropped).
auto transformRows(HierarchyWindowState& state, const char* label, const glm::dmat4& matrix) -> void {
    auto t = decomposeTransform(glm::mat4(matrix));
    textProperty(state, std::format("{} position", label).c_str(), vectorText(t.position));
    textProperty(state, std::format("{} rotation", label).c_str(), vectorText(glm::degrees(glm::eulerAngles(t.rotation))), "Euler angles in degrees, X then Y then Z.");
    textProperty(state, std::format("{} scale", label).c_str(), vectorText(t.scale));
}

auto drawComposition(HierarchyWindowState& state, ViewScene& scene, const PrimInfo& prim) -> void {
    if (prim.variantSets.empty() && !prim.payload) {
        return;
    }
    if (!section("Composition") || !uistyle::beginProperties("##composition")) {
        return;
    }
    ImGui::BeginDisabled(prim.instanceProxy);
    for (const auto& variantSet : prim.variantSets) {
        ImGui::PushID(variantSet.set.c_str());
        std::string preview = variantSet.selected.empty() ? std::string("(none)") : variantSet.selected;
        if (variantSet.session) {
            preview += " (session)";
        }
        std::string_view tooltip = prim.instanceProxy ? "Inside an instance: USD ignores session opinions here." : (variantSet.session ? "A session selection: the strongest opinion, never saved." : "A variant set, as authored.");
        if (state.editorAttached && !variantSet.session) {
            tooltip = "A variant set: a choice is authored by the editor, in its edit target.";
        }
        bool reset = false;
        auto picked = variantRow(variantSet.set, tooltip, preview, variantSet.variants, variantSet.selected, variantSet.session, reset);
        if (picked) {
            pickVariant(state, scene, prim.path, variantSet.set, *picked);
        }
        if (reset) {
            scene.resetVariantSelection(prim.path, variantSet.set);
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    if (prim.payload) {
        auto payload = payloadState(prim, scene.loadRules());
        uistyle::property("Payload");
        valueItem(state, payloadStateName(payload), payloadColor(payload));
        const char* why = nullptr;
        if (payload == PayloadState::Loading && prim.payloadPending) {
            why = "its layer pack is on its way";
        } else if (payload == PayloadState::Failed) {
            why = "a payload's pack failed: the log says why";
        } else if (payload == PayloadState::Loading || payload == PayloadState::Unloading) {
            why = "the rules changed; the scene composes again";
        }
        if (why != nullptr) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", why);
        }
        const char* ruleTooltip = prim.loadRulesApply ? "A session load rule on this prim: load (it and what is under it), load only (it alone), unload. No rule: the open policy, or a rule above, decides." : "Inside an instance or a LOD level: the instance or residency decides, not the load rules.";
        uistyle::property("Load rule", ruleTooltip);
        ImGui::BeginDisabled(!prim.loadRulesApply);
        loadRuleCombo(scene, {prim.path}, std::optional<std::optional<LoadRule>>(std::in_place, ruleAt(scene.loadRules(), prim.path)));
        ImGui::EndDisabled();
        for (size_t i = 0; i < prim.payload->assetIds.size(); i++) {
            textProperty(state, i == 0 ? "Payload assets" : "", prim.payload->assetIds[i]);
        }
        if (prim.payload->extentsHint) {
            const auto& hint = *prim.payload->extentsHint;
            textProperty(state, "Extents hint", std::format("{} to {}", vectorText(hint[0]), vectorText(hint[1])), "The bounds authored for the payload (extentsHint), in the stage's units.");
        }
    }
    if (prim.prototypeIndex >= 0) {
        textProperty(state, "Prototype", std::format("#{}, first composed for {}", prim.prototypeIndex, prim.prototypeSource), "An instance's children are its prototype's, shared by every instance of the same prototype.");
    }
    uistyle::endProperties();
}

auto drawTransform(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    if (!section("Transform") || !uistyle::beginProperties("##transform")) {
        return;
    }
    if (prim.xformable) {
        transformRows(state, "Local", prim.localTransform);
        textProperty(state, "Resets parents", prim.resetsXformStack ? "yes (!resetXformStack!)" : "no", "Whether its transform ignores its ancestors' (!resetXformStack! in xformOpOrder).");
    } else {
        textProperty(state, "Local", "none: its type takes no transform");
    }
    transformRows(state, "World", prim.worldTransform);
    uistyle::endProperties();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("In the stage's units, as composed; a gizmo's edit is the view's own and is not included.");
    ImGui::PopStyleColor();
}

auto drawImaging(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    if (!section("Imaging") || !uistyle::beginProperties("##imaging")) {
        return;
    }
    std::string visibility = prim.visible ? "visible" : (prim.invisible ? "invisible (authored here)" : "invisible (an ancestor is)");
    textProperty(state, "Visibility", visibility, "Inherited: a prim is hidden when it or an ancestor authors invisible.");
    std::string purpose = purposeName(prim.effectivePurpose);
    purpose += prim.purpose ? " (authored here)" : " (inherited)";
    textProperty(state, "Purpose", purpose, "The purpose in force: its own, else the nearest ancestor's, else default.");
    uistyle::endProperties();
}

auto drawMaterial(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    bool any = !prim.meshAsset.empty() || !prim.materialAsset.empty() || !prim.boundMaterial.empty() || !prim.materialInputs.empty();
    if (!any) {
        return;
    }
    if (!section("Material and assets") || !uistyle::beginProperties("##material")) {
        return;
    }
    assetProperty(state, "Mesh", prim.meshAsset);
    assetProperty(state, "Material (is)", prim.materialAsset);
    assetProperty(state, "Bound material", prim.boundMaterial);
    if (!prim.boundMaterial.empty()) {
        std::string source;
        if (prim.ownBinding && !(prim.strongBinding && prim.ownBinding->materialAsset != prim.boundMaterial)) {
            source = std::format("its own binding, to {}", prim.ownBinding->targetPath);
        } else {
            source = "an ancestor's binding";
        }
        if (prim.strongBinding) {
            source += " (strongerThanDescendants)";
        }
        textProperty(state, "Bound by", source, "Where the binding in force comes from. A strongerThanDescendants binding above wins over a descendant's own.");
    }
    for (const auto& [name, value] : prim.materialInputs) {
        textProperty(state, name.c_str(), value, "A material input as composed: the value that sets its network where it is used.");
    }
    uistyle::endProperties();
}

auto drawLight(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    if (!prim.lightInputs || !section("Light") || !uistyle::beginProperties("##light")) {
        return;
    }
    const auto& light = *prim.lightInputs;
    textProperty(state, "Shape", lightShapeName(light.shape));
    uistyle::property("Colour");
    ImGui::ColorButton("##colour", ImVec4(light.color.r, light.color.g, light.color.b, 1.0f), ImGuiColorEditFlags_NoTooltip);
    ImGui::SameLine();
    valueItem(state, vectorText(light.color));
    textProperty(state, "Intensity", std::format("{:.3f}", light.intensity));
    textProperty(state, "Exposure", std::format("{:.3f}", light.exposure));
    if (light.shape == LightShape::Distant) {
        textProperty(state, "Angle", std::format("{:.3f} degrees", light.angle));
    }
    textProperty(state, "Shadow", light.shadowEnable ? "on" : "off");
    if (light.shape == LightShape::Dome) {
        textProperty(state, "Texture", light.texture.empty() ? std::string("none") : light.texture);
        textProperty(state, "Format", light.textureFormat);
        textProperty(state, "Pole axis", light.poleAxis);
    }
    uistyle::endProperties();
}

auto drawLod(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    if (!prim.lodRoot && !prim.lodLevel) {
        return;
    }
    if (!section("LOD") || !uistyle::beginProperties("##lod")) {
        return;
    }
    if (prim.lodLevel) {
        textProperty(state, "LOD level", prim.lodLevelLinked ? "composed" : "not composed yet", "A streaming LOD level: residency loads it, not the load rules; the Streaming window shows it.");
    }
    if (prim.lodRoot) {
        uistyle::property("LOD root");
        valueItem(state, prim.lodStreams ? "streaming (levels are payloads)" : "LOD group (levels picked on the GPU)");
        ImGui::SameLine();
        if (ImGui::SmallButton("LOD window")) {
            state.lodWindowRequest = true;
        }
        for (size_t i = 0; i < prim.lodLevelNames.size(); i++) {
            std::string marks;
            auto mark = [&marks](const char* text) {
                marks += marks.empty() ? text : std::string(", ") + text;
            };
            if (i == prim.lodDefault) {
                mark("default");
            }
            if (std::ranges::find(prim.lodLoaded, (uint32_t) i) != prim.lodLoaded.end()) {
                mark("loaded");
            }
            if (prim.lodDesired && *prim.lodDesired == i) {
                mark("wanted");
            }
            if (prim.lodDrawn && *prim.lodDrawn == i) {
                mark("drawn");
            }
            auto value = std::format("{}{}", prim.lodLevelNames[i], marks.empty() ? std::string() : std::format(" ({})", marks));
            textProperty(state, std::format("Level {}", i).c_str(), value);
        }
        for (const auto& heuristic : prim.lodHeuristics) {
            std::string thresholds;
            for (float t : heuristic.thresholds) {
                thresholds += std::format("{}{:g}", thresholds.empty() ? "" : ", ", t);
            }
            auto value = std::format("thresholds {}{}", thresholds.empty() ? std::string("none") : thresholds, heuristic.usable() ? std::string() : std::format(" (unusable: {})", heuristic.unusable));
            textProperty(state, heuristic.type.c_str(), value, heuristic.path);
        }
    }
    uistyle::endProperties();
}

auto drawInstancer(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    if (!prim.pointInstancer || !section("Point instancer") || !uistyle::beginProperties("##instancer")) {
        return;
    }
    textProperty(state, "Points", std::format("{}, {} shown", prim.instancerPoints, prim.instancerVisible));
    for (size_t i = 0; i < prim.instancerPrototypes.size(); i++) {
        const auto& [path, points] = prim.instancerPrototypes[i];
        textProperty(state, std::format("Prototype {}", i).c_str(), std::format("{}: {} points", path, points));
    }
    uistyle::endProperties();
}

auto drawDrawn(HierarchyWindowState& state, const PrimInfo& prim) -> void {
    if (!section("Drawn under it")) {
        return;
    }
    if (!state.drawn || state.drawn->path != prim.path) {
        ImGui::TextDisabled("reading");
        return;
    }
    const auto& drawn = *state.drawn;
    if (!uistyle::beginProperties("##drawn")) {
        return;
    }
    textProperty(state, "Prims drawn", std::format("{}", drawn.prims), "The prims at or under it that draw something, as placed now.");
    textProperty(state, "Instances", std::format("{}", drawn.instances), "Mesh instances: one per mesh per placement.");
    if (drawn.bounds) {
        const auto& b = *drawn.bounds;
        textProperty(state, "Bounds min (m)", vectorText(b[0]));
        textProperty(state, "Bounds max (m)", vectorText(b[1]));
        textProperty(state, "Size (m)", vectorText(b[1] - b[0]));
    } else {
        textProperty(state, "Bounds", "nothing drawn");
    }
    uistyle::property("Assets used", "Meshes, the USD files defining them, materials and their textures.");
    valueItem(state, std::format("{}", drawn.assets));
    if (drawn.assets > 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Show in Assets")) {
            state.assetsUnderRequest = prim.path;
        }
    }
    uistyle::endProperties();
}

auto drawInspector(HierarchyWindowState& state, ViewScene& scene) -> void {
    if (ImGui::IsWindowFocused()) {
        state.focusedPane = HierarchyWindowState::Pane::Inspector;
    }
    // Ctrl+C copies the value under the keyboard cursor, else the one selected: last frame's, as the values are drawn below. The focused
    // inspector's route wins over the Camera window's global Ctrl+C.
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C, ImGuiInputFlags_RouteFocused)) {
        const auto& text = !state.focusedText.empty() ? state.focusedText : state.selectedText;
        if (!text.empty()) {
            ImGui::SetClipboardText(text.c_str());
        }
    }
    state.focusedText.clear();
    state.valueCount = 0;
    if (state.selected.size() > 1) {
        drawSelection(state, scene);
    }
    if (state.inspected.empty()) {
        ImGui::TextDisabled("Click a prim to inspect it.");
        return;
    }
    if (!state.details) {
        ImGui::TextDisabled("%s: fetching", state.inspected.c_str());
        return;
    }
    const auto& prim = *state.details;
    valueItem(state, prim.path);
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy")) {
        ImGui::SetClipboardText(prim.path.c_str());
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Frame")) {
        state.selected = {prim.path};
        state.selectRequest = prim.path;
        state.frameRequest = true;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", primSummary(prim).c_str());
    ImGui::PopStyleColor();

    drawComposition(state, scene, prim);
    drawTransform(state, prim);
    drawImaging(state, prim);
    drawMaterial(state, prim);
    drawLight(state, prim);
    drawLod(state, prim);
    drawInstancer(state, prim);
    drawDrawn(state, prim);

    if (!prim.messages.empty() && section("Composer messages")) {
        for (const auto& message : prim.messages) {
            ImGui::PushStyleColor(ImGuiCol_Text, warningColor);
            ImGui::TextWrapped("%s", message.c_str());
            ImGui::PopStyleColor();
        }
    }
}

// The toolbar above the tree: the open policy, the session opinions held, the legend, the path box and the filter.
auto drawHeader(HierarchyWindowState& state, ViewScene& scene) -> void {
    ImGui::TextDisabled("The World the scene thread composed. The controls are session opinions sent to it, never saved.");
    bool loadNone = scene.loadRules().policy == LoadPolicy::LoadNone;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Payloads no rule covers:");
    ImGui::SameLine();
    if (uistyle::radioButton("load", !loadNone) && loadNone) {
        scene.setLoadPolicy(LoadPolicy::LoadAll);
    }
    ImGui::SameLine();
    if (uistyle::radioButton("don't load", loadNone) && !loadNone) {
        scene.setLoadPolicy(LoadPolicy::LoadNone);
    }
    size_t selections = 0;
    for (const auto& [path, sets] : scene.sessionVariants()) {
        selections += sets.size();
    }
    size_t rules = scene.loadRules().rules.size();
    ImGui::SameLine();
    ImGui::TextDisabled("| %zu variant selections, %zu load rules", selections, rules);
    if (selections + rules > 0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset all")) {
            scene.resetVariantSelection({}, {});
            scene.resetLoadRule({});
        }
        if (ImGui::TreeNode("Session opinions")) {
            for (const auto& [path, sets] : scene.sessionVariants()) {
                for (const auto& [set, variant] : sets) {
                    ImGui::BulletText("%s: %s = %s", path.c_str(), set.c_str(), variant.c_str());
                }
            }
            for (const auto& [path, rule] : scene.loadRules().rules) {
                ImGui::BulletText("%s: %s", path.c_str(), loadRuleName(rule));
            }
            ImGui::TreePop();
        }
    }
    const auto& snapshot = scene.snapshot();
    auto sceneLine = std::format("Scene: {} prims, {} prototypes, {} up, {} m per unit, {} layers###scene", snapshot.prims, snapshot.prototypes, snapshot.upAxis, snapshot.metersPerUnit, snapshot.layerStack->size());
    if (ImGui::TreeNode(sceneLine.c_str())) {
        for (const auto& layer : *snapshot.layerStack) {
            ImGui::BulletText("%s", layer.c_str());
        }
        ImGui::TreePop();
    }
    ImGui::TextDisabled("Payloads:");
    for (auto payload : payloadStates) {
        ImGui::SameLine();
        ImGui::TextColored(payloadColor(payload), "%s", payloadStateName(payload));
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
    bool go = ImGui::InputTextWithHint("##path", "/full/prim/path", state.pathText.data(), state.pathText.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    go = ImGui::Button("Go") || go;
    if (go && state.pathText[0] == '/') {
        state.reveal = state.pathText.data();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "filter fetched names", state.filterText.data(), state.filterText.size());
}

} // namespace

// ImGui's keyboard navigation runs only while the window has the focus, so the arrows move through the tree and the inspector there and
// every other window, and the viewport's keys, stay as they are. Set at the end of a frame, it applies from the next.
auto setKeyboardNav(HierarchyWindowState& state, bool on) -> void {
    if (on == state.keyboardNav) {
        return;
    }
    state.keyboardNav = on;
    auto& io = ImGui::GetIO();
    if (on) {
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    }
}

auto drawHierarchyWindow(bool& show, HierarchyWindowState& state, ViewScene& scene, const std::string& selectedPath) -> void {
    if (!show) {
        setKeyboardNav(state, false);
        state.focusedPane = HierarchyWindowState::Pane::None;
        return;
    }
    // The World changed: what is open and the inspected prim are fetched again (shown as they were until the answers arrive).
    auto key = sceneKeyOf(scene);
    if (key != state.sceneKey) {
        state.sceneKey = key;
        auto& root = state.nodes["/"];
        root.expanded = true;
        for (auto& [path, node] : state.nodes) {
            if ((node.expanded || path == "/") && node.fetchedAt != key) {
                fetchChildren(state, scene, path, 0);
            }
        }
        if (!state.inspected.empty()) {
            fetchDetails(state, scene);
        }
    }
    // The view's selection is revealed when it changes, unless the window is revealing a prim of its own (view.hierarchy.inspect and select)
    // or is about to make one the view's selection: that selection then counts as seen.
    if (!state.reveal.empty() || state.selectRequest) {
        state.followedSelection = selectedPath;
    } else if (!selectedPath.empty() && selectedPath != state.followedSelection) {
        state.followedSelection = selectedPath;
        if (selectedPath != state.inspected) {
            state.reveal = selectedPath;
        }
    }
    // The root prims are open: their children are fetched once they are listed.
    if (auto root = state.nodes.find("/"); root != state.nodes.end()) {
        for (const auto& path : root->second.children) {
            auto& node = state.nodes[path];
            if (node.expanded && !node.fetched && !node.fetching) {
                fetchChildren(state, scene, path, 0);
            }
        }
    }
    advanceReveal(state, scene);
    if (!state.inspected.empty() && !state.detailsFetching && (!state.details || state.details->path != state.inspected || state.detailsAt != state.sceneKey)) {
        fetchDetails(state, scene);
    }

    // What is drawn under the inspected prim: read again when it changes, and at most twice a second while the scene does.
    if (!state.inspected.empty()) {
        double now = ImGui::GetTime();
        bool stale = !state.drawn || state.drawn->path != state.inspected || (state.drawn->at != state.sceneKey && now - state.drawn->when > 0.5);
        if (stale) {
            HierarchyWindowState::Drawn drawn;
            drawn.path = state.inspected;
            drawn.at = state.sceneKey;
            drawn.when = now;
            auto bounds = scene.bounds(state.inspected);
            if (bounds.valid()) {
                drawn.bounds = std::array<glm::vec3, 2>{bounds.min, bounds.max};
            }
            auto count = scene.drawnUnder(state.inspected);
            drawn.prims = count.prims;
            drawn.instances = count.instances;
            drawn.assets = scene.assetsUnder(state.inspected).size();
            state.drawn = std::move(drawn);
        }
    }
    ImGui::SetNextWindowSize(ImVec2(600, 760), ImGuiCond_FirstUseEver);
    if (!uistyle::beginWindow("Hierarchy", &show)) {
        ImGui::End();
        setKeyboardNav(state, false);
        state.focusedPane = HierarchyWindowState::Pane::None;
        return;
    }
    bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    bool typing = ImGui::GetIO().WantTextInput;
    // F frames what is selected here, as F does in the viewport (keys don't reach the view while a window has the keyboard).
    if (focused && !typing && ImGui::IsKeyPressed(ImGuiKey_F, false) && !ImGui::GetIO().KeyCtrl) {
        state.frameRequest = true;
    }
    // Tab switches the keyboard between the tree and the inspector; the panels' items are no tab stops, so ImGui's own tabbing stays out.
    auto lastPane = state.focusedPane;
    state.focusedPane = HierarchyWindowState::Pane::None;
    if (focused && !typing && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
        state.focusPane = lastPane == HierarchyWindowState::Pane::Tree ? HierarchyWindowState::Pane::Inspector : HierarchyWindowState::Pane::Tree;
    }
    // Three panels: the toolbar, the tree, the inspector. The gap between the tree and the inspector drags to resize them.
    uistyle::beginPanel("##header", ImVec2(0.0f, 0.0f), ImGuiWindowFlags_None, ImGuiChildFlags_AutoResizeY);
    drawHeader(state, scene);
    uistyle::endPanel();

    const auto& style = ImGui::GetStyle();
    float gap = style.ItemSpacing.y;
    constexpr float smallest = 60.0f;
    float available = ImGui::GetContentRegionAvail().y;
    if (state.inspectorHeight <= 0.0f) {
        state.inspectorHeight = ImGui::GetWindowHeight() / 3.0f;
    }
    state.inspectorHeight = std::clamp(state.inspectorHeight, smallest, std::max(smallest, available - smallest - gap));
    if (state.focusPane == HierarchyWindowState::Pane::Tree) {
        ImGui::SetNextWindowFocus();
        state.focusPane = HierarchyWindowState::Pane::None;
    }
    uistyle::beginPanel("##tree", ImVec2(0.0f, available - state.inspectorHeight - gap));
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
    drawTree(state, scene);
    ImGui::PopItemFlag();
    uistyle::endPanel();
    // The splitter is the gap between the two panels: it is placed over the gap, and the inspector starts one gap below the tree.
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - gap);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    ImGui::InvisibleButton("##splitter", ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), gap));
    ImGui::PopItemFlag();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - gap);
    bool hovered = ImGui::IsItemHovered();
    bool dragged = ImGui::IsItemActive();
    if (hovered || dragged) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        // Lit while hovered or dragged, as a split's column edge is.
        auto lineMin = ImGui::GetItemRectMin();
        auto lineMax = ImGui::GetItemRectMax();
        float middle = (lineMin.y + lineMax.y) * 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(lineMin.x, middle), ImVec2(lineMax.x, middle), ImGui::GetColorU32(dragged ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered), 2.0f);
    }
    if (dragged) {
        state.inspectorHeight -= ImGui::GetIO().MouseDelta.y;
    }
    if (state.focusPane == HierarchyWindowState::Pane::Inspector) {
        ImGui::SetNextWindowFocus();
        state.focusPane = HierarchyWindowState::Pane::None;
    }
    uistyle::beginPanel("##inspector");
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
    drawInspector(state, scene);
    ImGui::PopItemFlag();
    uistyle::endPanel();
    setKeyboardNav(state, ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows));
    ImGui::End();
}
