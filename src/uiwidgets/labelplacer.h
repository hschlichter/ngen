#pragma once

#include <imgui.h>

#include <vector>

namespace uiwidgets {

// The screen rectangles (min x, min y, max x, max y) a frame's labels and corner panels cover, so a label that would cover one is moved or
// left out. What is drawn first is placed first.
class LabelPlacer {
public:
    // A rectangle that is drawn whatever else is placed: a corner panel.
    auto cover(const ImVec4& rect) -> void;
    auto overlaps(const ImVec4& rect) const -> bool;
    // Takes the rectangle when it covers nothing taken; returns whether it did.
    auto place(const ImVec4& rect) -> bool;

private:
    std::vector<ImVec4> taken;
};

} // namespace uiwidgets
