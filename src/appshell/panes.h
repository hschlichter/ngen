#pragma once

#include "rpcprotocol.h"

#include <imgui.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace appshell {

// Where a pane docks when the layout is built and when it opens again after closing docked.
enum class PaneDock : uint8_t {
    // At the dockspace's left or right edge, `extent` pixels wide; panes with the same side are tabs in one node.
    Left,
    Right,
    // Between the sides; panes docked here are tabs in one node.
    Centre,
    // Under one of the panes in `under`, `extent` pixels tall: the first of them that is open and docked. Below panes with the same `under`
    // are tabs in one node.
    Below,
};

// One of a tool's panes: a window in the dockspace that a person drags by its tab to dock elsewhere or float, and closes by its tab.
struct PaneDesc {
    std::string name;
    PaneDock dock = PaneDock::Centre;
    // The tool's flag for whether the pane is open, so the tool's commands open and close it without a window. Null: always open, no close
    // button and no pane button.
    bool* open = nullptr;
    // What opening or closing it does besides the flag (a flow pane that opens on the selected function); empty sets the flag.
    std::function<void(bool open)> setOpen;
    // Its width (Left, Right) or height (Below) in pixels when it docks; Below takes at least `minShare` of the node it splits.
    float extent = 0.0f;
    float minShare = 0.0f;
    // Below: the panes it docks under, in order of preference.
    std::vector<std::string> under;
    // Opened at the start and by a layout reset.
    bool startsOpen = false;
    // Comes to the front of its tabs when it opens.
    bool focusWhenOpened = false;
    // Draws to its window's edges (a canvas): no window padding.
    bool fillsWindow = false;
    ImGuiWindowFlags flags = 0;
    // The pane button's tooltip.
    std::string tooltip;
};

// A tool's panes in one dockspace (src/appshell/README.md): the layout built at the start or kept between runs in the layout file, a pane
// that opens again docked where it starts, the buttons that show and hide them, and reset. The tool declares its panes once, draws the
// dockspace in its main window and then each pane's contents through drawPane, in the same order every frame.
class PaneSet {
public:
    auto declare(PaneDesc pane) -> void;
    auto empty() const -> bool {
        return panes.empty();
    }
    // Keeps which panes are open in the layout file, in a section [<section>][Panes] beside Dear ImGui's windows and dock nodes. Before the
    // first frame, which reads the file.
    auto keepInLayoutFile(std::string section) -> void;
    // Keeps a switch of the tool's in the same section, by name (a pane's details shown, say): `set` with what the file holds before the
    // first frame, `get` read after each frame and the file written when it changed. On the main thread.
    auto keepValue(std::string name, std::function<bool()> get, std::function<void(bool)> set) -> void;

    // The dockspace, in the current window, `size` big: builds the layout the first time (or restores the kept one) and after a reset, and
    // docks panes that opened again.
    auto dockspace(ImVec2 size) -> void;
    // A pane's window and its contents, when it is open. Call for every pane each frame, after dockspace().
    auto drawPane(const std::string& name, const std::function<void()>& contents) -> void;
    // After the panes: notes a pane opened or closed, so the layout file is written.
    auto endFrame() -> void;

    // By name, any case. False when there is no such pane or it cannot close.
    auto setOpen(std::string_view name, bool open) -> bool;
    auto isOpen(std::string_view name) const -> bool;
    auto knows(std::string_view name) const -> bool;
    auto names() const -> std::vector<std::string>;
    auto requestReset() -> void {
        resetRequested = true;
    }
    // Brings a pane to the front of the tabs it shares a node with, once it is docked there. A built layout brings the first open pane of
    // each node; this picks another (ngen-introspect's --log).
    auto bringToFront(std::string_view name) -> void;
    // This run's layout came from the layout file.
    auto restored() const -> bool {
        return layoutRestored;
    }
    // A button per pane that closes, lit while it is open, and Reset, at the right end of the current line.
    auto drawButtons() -> void;
    // The panes as drawn last frame: name, open, closable, docked, size.
    auto json() const -> rpc::Json;

private:
    struct Pane {
        PaneDesc desc;
        bool docked = false;
        bool drawn = false;
        float width = 0.0f;
        float height = 0.0f;
        // Open last frame, for focusWhenOpened.
        bool wasOpen = false;
        // Comes to the front of its tabs once it is docked.
        bool frontPending = false;
    };
    auto find(std::string_view name) -> Pane*;
    auto find(std::string_view name) const -> const Pane*;
    auto open(const Pane& pane) const -> bool;
    auto set(Pane& pane, bool open) -> void;
    auto buildLayout(ImGuiID dockspace, ImVec2 size) -> void;
    auto dockOpenedPanes(ImGuiID dockspace) -> void;
    auto openBits() const -> uint64_t;

    std::vector<Pane> panes;
    std::string section;
    bool layoutBuilt = false;
    bool restoring = false;
    bool layoutRestored = false;
    bool resetRequested = false;
    uint64_t savedBits = 0;
    // keepValue's switches, and what was last written of each.
    struct Value {
        std::string name;
        std::function<bool()> get;
        std::function<void(bool)> set;
        bool saved = false;
    };
    std::vector<Value> values;
    // Each pane by name: whether it was open last frame, and whether it was docked when last drawn.
    std::map<std::string, bool> paneShown;
    std::map<std::string, bool> paneDocked;
    // Panes that opened before the node they dock under was ready: they dock on a later frame.
    std::set<std::string> dockPending;
};

} // namespace appshell
