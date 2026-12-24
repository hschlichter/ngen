#include "labelplacer.h"

namespace uiwidgets {

auto LabelPlacer::cover(const ImVec4& rect) -> void {
    taken.push_back(rect);
}

auto LabelPlacer::overlaps(const ImVec4& rect) const -> bool {
    for (const auto& other : taken) {
        if (rect.x < other.z && rect.z > other.x && rect.y < other.w && rect.w > other.y) {
            return true;
        }
    }
    return false;
}

auto LabelPlacer::place(const ImVec4& rect) -> bool {
    if (overlaps(rect)) {
        return false;
    }
    taken.push_back(rect);
    return true;
}

} // namespace uiwidgets
