#include "panes.h"

#include "log.h"
#include "uistyle.h"

#include <nlohmann/json.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>

namespace appshell {

namespace {

auto sameName(std::string_view a, std::string_view b) -> bool {
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower((unsigned char) x) == std::tolower((unsigned char) y);
    });
}

auto round1(float value) -> double {
    return std::round((double) value * 10.0) / 10.0;
}

auto readOpen(ImGuiContext* /*context*/, ImGuiSettingsHandler* /*handler*/, const char* name) -> void* {
    // Any non-null entry: the section has one, Panes.
    return std::strcmp(name, "Panes") == 0 ? reinterpret_cast<void*>(1) : nullptr;
}

} // namespace

auto PaneSet::declare(PaneDesc pane) -> void {
    panes.push_back(Pane{.desc = std::move(pane)});
}

auto PaneSet::find(std::string_view name) -> Pane* {
    for (auto& pane : panes) {
        if (sameName(pane.desc.name, name)) {
            return &pane;
        }
    }
    return nullptr;
}

auto PaneSet::find(std::string_view name) const -> const Pane* {
    for (const auto& pane : panes) {
        if (sameName(pane.desc.name, name)) {
            return &pane;
        }
    }
    return nullptr;
}

auto PaneSet::open(const Pane& pane) const -> bool {
    return pane.desc.open == nullptr || *pane.desc.open;
}

auto PaneSet::set(Pane& pane, bool value) -> void {
    if (pane.desc.open == nullptr) {
        return;
    }
    if (pane.desc.setOpen) {
        pane.desc.setOpen(value);
    } else {
        *pane.desc.open = value;
    }
}

auto PaneSet::setOpen(std::string_view name, bool value) -> bool {
    auto* pane = find(name);
    if (pane == nullptr || pane->desc.open == nullptr) {
        return false;
    }
    if (open(*pane) != value) {
        set(*pane, value);
    }
    return true;
}

auto PaneSet::isOpen(std::string_view name) const -> bool {
    const auto* pane = find(name);
    return pane != nullptr && open(*pane);
}

auto PaneSet::knows(std::string_view name) const -> bool {
    return find(name) != nullptr;
}

auto PaneSet::names() const -> std::vector<std::string> {
    std::vector<std::string> out;
    for (const auto& pane : panes) {
        out.push_back(pane.desc.name);
    }
    return out;
}

auto PaneSet::openBits() const -> uint64_t {
    uint64_t bits = 0;
    for (size_t i = 0; i < panes.size() && i < 64; i++) {
        if (open(panes[i])) {
            bits |= uint64_t(1) << i;
        }
    }
    return bits;
}

auto PaneSet::keepInLayoutFile(std::string name) -> void {
    section = std::move(name);
    ImGuiSettingsHandler handler;
    handler.TypeName = section.c_str();
    handler.TypeHash = ImHashStr(section.c_str());
    handler.ReadOpenFn = readOpen;
    handler.ReadLineFn = [](ImGuiContext* /*context*/, ImGuiSettingsHandler* handler, void* /*entry*/, const char* line) {
        auto& set = *static_cast<PaneSet*>(handler->UserData);
        std::string_view text = line;
        auto equals = text.find('=');
        if (equals == std::string_view::npos) {
            return;
        }
        auto name = text.substr(0, equals);
        bool on = text.substr(equals + 1) == "1";
        auto* pane = set.find(name);
        if (pane != nullptr && pane->desc.open != nullptr) {
            *pane->desc.open = on;
        }
        for (auto& value : set.values) {
            if (value.name == name) {
                value.set(on);
            }
        }
    };
    handler.ApplyAllFn = [](ImGuiContext* /*context*/, ImGuiSettingsHandler* handler) {
        auto& set = *static_cast<PaneSet*>(handler->UserData);
        set.savedBits = set.openBits();
        for (auto& value : set.values) {
            value.saved = value.get();
        }
    };
    handler.WriteAllFn = [](ImGuiContext* /*context*/, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
        const auto& set = *static_cast<const PaneSet*>(handler->UserData);
        out->appendf("[%s][Panes]\n", handler->TypeName);
        for (const auto& pane : set.panes) {
            if (pane.desc.open != nullptr) {
                out->appendf("%s=%d\n", pane.desc.name.c_str(), *pane.desc.open ? 1 : 0);
            }
        }
        for (const auto& value : set.values) {
            out->appendf("%s=%d\n", value.name.c_str(), value.get() ? 1 : 0);
        }
        out->append("\n");
    };
    handler.UserData = this;
    ImGui::AddSettingsHandler(&handler);
    savedBits = openBits();
}

auto PaneSet::keepValue(std::string name, std::function<bool()> get, std::function<void(bool)> set) -> void {
    bool now = get();
    values.push_back(Value{.name = std::move(name), .get = std::move(get), .set = std::move(set), .saved = now});
}

auto PaneSet::dockspace(ImVec2 size) -> void {
    auto id = ImGui::GetID("##panes");
    // The layout kept from the last run (the layout file's dock nodes, read before the first frame): the panes that were open dock where
    // they were, so they are not docked again where they start.
    if (!layoutBuilt && !resetRequested && ImGui::DockBuilderGetNode(id) != nullptr) {
        layoutRestored = true;
        layoutBuilt = true;
        restoring = true;
        const char* file = ImGui::GetIO().IniFilename;
        LOG_EVENT("Engine", "LayoutRestored", file != nullptr ? file : "").text(std::format("layout restored from {}", file != nullptr ? file : ""));
    }
    // Built once the dock space has a size: a window minimized or not yet laid out has none, and the splits are shares of it.
    if ((!layoutBuilt || resetRequested) && size.x >= 1.0f && size.y >= 1.0f) {
        buildLayout(id, size);
    }
    dockOpenedPanes(id);
    // A pane closes by its tab's close button: the dock nodes have none of their own, nor the window menu.
    ImGui::DockSpace(id, size, ImGuiDockNodeFlags_NoCloseButton | ImGuiDockNodeFlags_NoWindowMenuButton);
}

// The layout a tool starts with: the Left panes as tabs at the left, the Right ones at the right, the Centre ones between them. Below panes
// dock when they open (dockOpenedPanes).
auto PaneSet::buildLayout(ImGuiID dockspace, ImVec2 size) -> void {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    auto first = [&](PaneDock dock) -> const Pane* {
        for (const auto& pane : panes) {
            if (pane.desc.dock == dock) {
                return &pane;
            }
        }
        return nullptr;
    };
    const auto* firstLeft = first(PaneDock::Left);
    const auto* firstRight = first(PaneDock::Right);
    ImGuiID left = 0;
    ImGuiID rest = dockspace;
    float leftWidth = 0.0f;
    // A side's share of the width, kept short of all of it in a window narrower than the panes' widths.
    auto share = [](float width, float of) {
        return std::clamp(width / std::max(of, 1.0f), 0.05f, 0.8f);
    };
    if (firstLeft != nullptr) {
        leftWidth = std::min(firstLeft->desc.extent, size.x * share(firstLeft->desc.extent, size.x));
        ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, share(firstLeft->desc.extent, size.x), &left, &rest);
    }
    ImGuiID right = 0;
    ImGuiID centre = rest;
    if (firstRight != nullptr) {
        ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, share(firstRight->desc.extent, size.x - leftWidth), &right, &centre);
    }
    for (const auto& pane : panes) {
        if (pane.desc.dock == PaneDock::Left) {
            ImGui::DockBuilderDockWindow(pane.desc.name.c_str(), left);
        } else if (pane.desc.dock == PaneDock::Centre) {
            ImGui::DockBuilderDockWindow(pane.desc.name.c_str(), centre);
        } else if (pane.desc.dock == PaneDock::Right) {
            ImGui::DockBuilderDockWindow(pane.desc.name.c_str(), right);
        }
    }
    ImGui::DockBuilderFinish(dockspace);
    for (auto& pane : panes) {
        if (pane.desc.startsOpen && pane.desc.open != nullptr) {
            *pane.desc.open = true;
        }
    }
    // Of panes that share a node as tabs, the first open one is in front; Dear ImGui would show the last docked.
    for (auto dock : {PaneDock::Left, PaneDock::Centre, PaneDock::Right}) {
        Pane* front = nullptr;
        size_t openHere = 0;
        for (auto& pane : panes) {
            if (pane.desc.dock == dock && open(pane)) {
                openHere++;
                if (front == nullptr) {
                    front = &pane;
                }
            }
        }
        if (openHere > 1 && !std::ranges::any_of(panes, [&](const Pane& pane) {
                return pane.desc.dock == dock && pane.frontPending;
            })) {
            front->frontPending = true;
        }
    }
    resetRequested = false;
    // Every pane docks where it starts when it next opens; those docked here are, though their windows are made only when drawn.
    paneDocked.clear();
    paneShown.clear();
    dockPending.clear();
    for (const auto& pane : panes) {
        if (pane.desc.open != nullptr && pane.desc.dock != PaneDock::Below) {
            paneShown[pane.desc.name] = *pane.desc.open;
        }
    }
    layoutBuilt = true;
}

// Dear ImGui drops a dock node whose only window closes, and a window that opens again with no node floats. A pane that was docked when it
// closed docks again where it starts: a side or centre pane as a tab beside another open pane there, or at its side; a Below pane as a tab
// beside another open Below pane with the same `under`, or under the first pane of `under` that is open and docked. One that floated when it
// closed floats again.
auto PaneSet::dockOpenedPanes(ImGuiID dockspace) -> void {
    auto* root = ImGui::DockBuilderGetNode(dockspace);
    if (root == nullptr) {
        return;
    }
    // Restored panes are where the layout file put them (`restored` below).
    struct RestoreDone {
        bool& restoring;
        ~RestoreDone() {
            restoring = false;
        }
    } restoreDone{restoring};
    for (const auto& pane : panes) {
        if (pane.desc.open == nullptr) {
            continue;
        }
        const auto& name = pane.desc.name;
        bool isOpen = *pane.desc.open;
        // Restored, a pane is where the layout file put it; one the file has no window for (a pane newer than the file) docks as one opened.
        bool restored = restoring && ImGui::FindWindowSettingsByID(ImHashStr(name.c_str())) != nullptr;
        bool wasShown = paneShown[name] || restored;
        paneShown[name] = isOpen;
        if (!isOpen || wasShown) {
            continue;
        }
        // A pane that floated when it closed floats again; one waiting to dock was drawn floating only while it waited.
        auto docked = paneDocked.find(name);
        if (docked != paneDocked.end() && !docked->second && !dockPending.contains(name)) {
            continue;
        }
        const auto* window = ImGui::FindWindowByName(name.c_str());
        if (window != nullptr && window->DockId != 0) {
            const auto* node = ImGui::DockBuilderGetNode(window->DockId);
            if (node != nullptr && !node->IsSplitNode() && node->Windows.Size > 0) {
                continue;
            }
        }
        if (pane.desc.dock != PaneDock::Below) {
            // A tab beside another open pane docked on the same side.
            bool joined = false;
            for (const auto& other : panes) {
                if (&other == &pane || other.desc.dock != pane.desc.dock || !open(other)) {
                    continue;
                }
                const auto* otherWindow = ImGui::FindWindowByName(other.desc.name.c_str());
                if (otherWindow != nullptr && otherWindow->DockNode != nullptr) {
                    ImGui::DockBuilderDockWindow(name.c_str(), otherWindow->DockNode->ID);
                    ImGui::DockBuilderFinish(dockspace);
                    joined = true;
                    break;
                }
            }
            if (joined) {
                continue;
            }
            if (pane.desc.dock == PaneDock::Centre) {
                if (const auto* central = ImGui::DockBuilderGetCentralNode(dockspace); central != nullptr) {
                    ImGui::DockBuilderDockWindow(name.c_str(), central->ID);
                    ImGui::DockBuilderFinish(dockspace);
                }
                continue;
            }
        }
        if (pane.desc.dock == PaneDock::Below) {
            // A tab beside another open Below pane with the same `under`: they share one node under it, as side panes share their side.
            bool joined = false;
            for (const auto& other : panes) {
                if (&other == &pane || other.desc.dock != PaneDock::Below || other.desc.under != pane.desc.under || !open(other)) {
                    continue;
                }
                const auto* otherWindow = ImGui::FindWindowByName(other.desc.name.c_str());
                if (otherWindow != nullptr && otherWindow->DockNode != nullptr) {
                    ImGui::DockBuilderDockWindow(name.c_str(), otherWindow->DockNode->ID);
                    ImGui::DockBuilderFinish(dockspace);
                    joined = true;
                    break;
                }
            }
            if (joined) {
                continue;
            }
        }
        ImGuiID target = dockspace;
        ImGuiID belowNode = 0;
        ImGuiDir direction = ImGuiDir_Down;
        float extent = pane.desc.extent;
        float space = 0.0f;
        if (pane.desc.dock == PaneDock::Left || pane.desc.dock == PaneDock::Right) {
            direction = pane.desc.dock == PaneDock::Right ? ImGuiDir_Right : ImGuiDir_Left;
            space = root->Size.x;
        } else {
            // Under the first pane of `under` that is open and docked. Under another Below pane, it splits the column they share, so it
            // takes its height from both.
            const ImGuiDockNode* anchor = nullptr;
            bool wait = false;
            for (const auto& underName : pane.desc.under) {
                const auto* under = find(underName);
                if (under == nullptr || !open(*under)) {
                    continue;
                }
                const auto* underWindow = ImGui::FindWindowByName(under->desc.name.c_str());
                if (underWindow != nullptr && underWindow->DockNode != nullptr) {
                    anchor = underWindow->DockNode;
                    if (under->desc.dock == PaneDock::Below) {
                        belowNode = anchor->ID;
                        if (anchor->ParentNode != nullptr && anchor->ParentNode->SplitAxis == ImGuiAxis_Y) {
                            anchor = anchor->ParentNode;
                        }
                    }
                    break;
                }
                // Not in its node yet (it opened this frame, or nothing is laid out yet): tried again next frame, so the pane does not float
                // at Dear ImGui's default size. One that floats is passed over.
                auto underDocked = paneDocked.find(under->desc.name);
                if (under->desc.dock != PaneDock::Below || underDocked == paneDocked.end() || underDocked->second) {
                    wait = true;
                    break;
                }
            }
            if (wait) {
                paneShown[name] = false;
                dockPending.insert(name);
                continue;
            }
            if (anchor == nullptr) {
                continue;
            }
            target = anchor->ID;
            space = anchor->Size.y;
            extent = std::max(extent, space * pane.desc.minShare);
        }
        if (space <= 0.0f) {
            paneShown[name] = false;
            dockPending.insert(name);
            continue;
        }
        dockPending.erase(name);
        ImGuiID at = 0;
        float share = std::clamp(extent / space, 0.15f, 0.6f);
        ImGui::DockBuilderSplitNode(target, direction, share, &at, nullptr);
        ImGui::DockBuilderDockWindow(name.c_str(), at);
        // Under another Below pane: the panes above share what is left, half each.
        if (belowNode != 0) {
            if (auto* belowDock = ImGui::DockBuilderGetNode(belowNode); belowDock != nullptr) {
                ImGui::DockBuilderSetNodeSize(belowNode, ImVec2(belowDock->Size.x, space * (1.0f - share) * 0.5f));
            }
        }
        ImGui::DockBuilderFinish(dockspace);
    }
}

auto PaneSet::drawPane(const std::string& name, const std::function<void()>& contents) -> void {
    auto* pane = find(name);
    if (pane == nullptr) {
        return;
    }
    if (!open(*pane)) {
        pane->drawn = false;
        pane->wasOpen = false;
        return;
    }
    // A pane that comes to the front of its tabs when it opens, or once it is docked after a layout was built.
    if (pane->desc.focusWhenOpened && !pane->wasOpen) {
        ImGui::SetNextWindowFocus();
    }
    if (pane->frontPending) {
        const auto* window = ImGui::FindWindowByName(name.c_str());
        if (window != nullptr && window->DockNode != nullptr) {
            ImGui::SetNextWindowFocus();
            pane->frontPending = false;
        }
    }
    if (pane->desc.fillsWindow) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    }
    bool stays = true;
    bool shown = uistyle::beginWindow(name.c_str(), pane->desc.open != nullptr ? &stays : nullptr, ImGuiWindowFlags_NoCollapse | pane->desc.flags);
    if (pane->desc.fillsWindow) {
        ImGui::PopStyleVar();
    }
    auto size = ImGui::GetWindowSize();
    pane->docked = ImGui::IsWindowDocked();
    pane->drawn = true;
    pane->width = size.x;
    pane->height = size.y;
    paneDocked[name] = pane->docked;
    if (shown) {
        contents();
    }
    ImGui::End();
    if (!stays) {
        set(*pane, false);
    }
    pane->wasOpen = open(*pane);
}

auto PaneSet::bringToFront(std::string_view name) -> void {
    auto* pane = find(name);
    if (pane == nullptr) {
        return;
    }
    for (auto& other : panes) {
        if (other.desc.dock == pane->desc.dock) {
            other.frontPending = false;
        }
    }
    pane->frontPending = true;
}

auto PaneSet::endFrame() -> void {
    if (section.empty()) {
        return;
    }
    auto bits = openBits();
    bool valuesChanged = false;
    for (auto& value : values) {
        bool now = value.get();
        if (now != value.saved) {
            value.saved = now;
            valuesChanged = true;
        }
    }
    if (bits != savedBits || valuesChanged) {
        savedBits = bits;
        ImGui::MarkIniSettingsDirty();
    }
}

auto PaneSet::drawButtons() -> void {
    const auto& style = ImGui::GetStyle();
    float width = ImGui::CalcTextSize("Reset").x + style.FramePadding.x * 2.0f;
    for (const auto& pane : panes) {
        if (pane.desc.open != nullptr) {
            width += ImGui::CalcTextSize(pane.desc.name.c_str()).x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
        }
    }
    ImGui::SameLine();
    float right = ImGui::GetContentRegionMax().x - width;
    if (ImGui::GetCursorPosX() < right) {
        ImGui::SetCursorPosX(right);
    }
    bool first = true;
    for (auto& pane : panes) {
        if (pane.desc.open == nullptr) {
            continue;
        }
        if (!first) {
            ImGui::SameLine();
        }
        first = false;
        bool isOpen = open(pane);
        if (isOpen) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        bool clicked = ImGui::Button(pane.desc.name.c_str());
        if (isOpen) {
            ImGui::PopStyleColor();
        }
        if (!pane.desc.tooltip.empty() && ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", pane.desc.tooltip.c_str());
        }
        if (clicked) {
            set(pane, !isOpen);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset")) {
        resetRequested = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Put every pane back where it starts; drag a pane by its tab to dock it elsewhere");
    }
}

auto PaneSet::json() const -> rpc::Json {
    rpc::Json out = rpc::Json::array();
    for (const auto& pane : panes) {
        rpc::Json each{{"name", pane.desc.name}, {"open", open(pane)}, {"closable", pane.desc.open != nullptr}};
        if (pane.drawn) {
            each["docked"] = pane.docked;
            each["width"] = round1(pane.width);
            each["height"] = round1(pane.height);
        }
        out.push_back(each);
    }
    return out;
}

} // namespace appshell
