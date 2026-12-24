#pragma once

#include <cstddef>
#include <optional>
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
