#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

// Back and forward through a tool's selections, as a browser through pages. Plain state with no ImGui, so a tool's commands keep it
// without a window; the shell's back and forward reach it through the tool's History (appshell.h).
namespace appshell {

template <typename Id>
class SelectionHistory {
public:
    // The most selections kept; the oldest go first.
    static constexpr size_t mostKept = 200;

    // Records the selection when it changed since the last call: a new selection drops what was ahead of the one shown, as a browser does.
    // `none` (a cleared selection) is not recorded. Call once a frame, and before a move.
    auto note(Id selected, Id none) -> void {
        if (selected == none) {
            return;
        }
        if (!ids.empty() && ids[position] == selected) {
            return;
        }
        if (!ids.empty()) {
            ids.resize(position + 1);
        }
        ids.push_back(selected);
        if (ids.size() > mostKept) {
            ids.erase(ids.begin());
        }
        position = ids.size() - 1;
    }
    // Moves to the one before (or after) the one shown and returns it; none when there is nothing there.
    auto back() -> std::optional<Id> {
        if (ids.empty() || position == 0) {
            return std::nullopt;
        }
        position--;
        return ids[position];
    }
    auto forward() -> std::optional<Id> {
        if (position + 1 >= ids.size()) {
            return std::nullopt;
        }
        position++;
        return ids[position];
    }
    // What back (or forward) would select, without moving.
    auto peekBack() const -> std::optional<Id> {
        if (ids.empty() || position == 0) {
            return std::nullopt;
        }
        return ids[position - 1];
    }
    auto peekForward() const -> std::optional<Id> {
        if (position + 1 >= ids.size()) {
            return std::nullopt;
        }
        return ids[position + 1];
    }
    // Renumbers the selections kept, when the ids they are change (a tool's model built again): `map` gives an id's new one, or none when
    // it is gone, and those go. The one shown stays shown when it is kept, else the one before it.
    template <typename Map>
    auto remap(const Map& map) -> void {
        std::vector<Id> kept;
        size_t shown = 0;
        for (size_t i = 0; i < ids.size(); i++) {
            auto mapped = map(ids[i]);
            if (!mapped) {
                continue;
            }
            if (!kept.empty() && kept.back() == *mapped) {
                continue;
            }
            kept.push_back(*mapped);
            if (i <= position) {
                shown = kept.size() - 1;
            }
        }
        ids = std::move(kept);
        position = ids.empty() ? 0 : shown;
    }
    // The one shown, from 0, and how many are kept.
    auto at() const -> size_t {
        return position;
    }
    auto size() const -> size_t {
        return ids.size();
    }

private:
    std::vector<Id> ids;
    size_t position = 0;
};

} // namespace appshell
