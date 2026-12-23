#include "viewnotices.h"

auto ViewNotices::setPublish(Publish publish) -> void {
    publisher = std::move(publish);
}

auto ViewNotices::update(const std::string& selectedPath) -> void {
    if (selectedPath == known) {
        return;
    }
    known = selectedPath;
    current.selectionsPublished++;
    if (publisher) {
        current.delivered += publisher("view.selection.changed", {{"prim", selectedPath}});
    }
}

auto ViewNotices::selectedByCall(const std::string& path) -> void {
    known = path;
    current.selectionsByCall++;
}

auto ViewNotices::transformReleased(const std::string& path, const glm::mat4& local) -> void {
    auto matrix = nlohmann::json::array();
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            matrix.push_back(local[c][r]);
        }
    }
    current.releasesPublished++;
    if (publisher) {
        current.delivered += publisher("view.gizmo.released", {{"prim", path}, {"matrix", matrix}});
    }
}
