#include "treemapchanges.h"

#include <algorithm>

namespace {

auto changeOfHunk(const Hunk& hunk) -> Change {
    if (hunk.newCount == 0) {
        return Change::Removed;
    }
    return hunk.oldCount == 0 ? Change::Added : Change::Changed;
}

} // namespace

auto treemapHunks(const TreemapLayout& layout, const ChangeSet& changes) -> TreemapHunks {
    std::unordered_map<std::string, const FileDiff*> files;
    for (const auto& file : changes.lines) {
        files.emplace(file.path, &file);
    }
    TreemapHunks out;
    for (uint32_t i = 0; i < layout.tiles.size(); i++) {
        for (const auto& path : layout.tiles[i].paths) {
            auto found = files.find(path.path);
            if (found == files.end()) {
                continue;
            }
            for (const auto& hunk : found->second->hunks) {
                // A file edited since it was indexed can have hunks past the lines the map has. A hunk that only removes is at the line
                // before it, 0 at the file's start: the path's heading row.
                auto first = std::min(hunk.newStart, path.lines);
                auto last = std::min(hunk.newStart + std::max(hunk.newCount, 1u) - 1, path.lines);
                out[i].push_back(TreemapHunk{
                    .firstRow = path.firstRow + first,
                    .lastRow = path.firstRow + last,
                    .change = changeOfHunk(hunk),
                    .added = hunk.newCount,
                    .removed = hunk.oldCount,
                });
            }
        }
    }
    return out;
}

auto lineChangeOf(const ChangeSet& changes, const std::string& path, uint32_t line) -> Change {
    const auto* file = fileDiffOf(changes, path);
    if (file == nullptr) {
        return Change::None;
    }
    for (const auto& hunk : file->hunks) {
        if (line >= hunk.newStart && line < hunk.newStart + std::max(hunk.newCount, 1u)) {
            return changeOfHunk(hunk);
        }
    }
    return Change::None;
}
