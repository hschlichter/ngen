#pragma once

#include "codediff.h"
#include "treemaplayout.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// What a change against a base did to the lines the treemap shows: git's hunks as rows of the tiles.

struct TreemapHunk {
    // The rows with added or changed lines, both ends included. For lines only removed, the row they were under.
    uint32_t firstRow = 0;
    uint32_t lastRow = 0;
    // Added: lines the base does not have. Changed: lines in place of the base's. Removed: the base's lines, with nothing in their place.
    Change change = Change::Changed;
    uint32_t added = 0;
    uint32_t removed = 0;
};

// Each changed tile's hunks by its index, in row order.
using TreemapHunks = std::unordered_map<uint32_t, std::vector<TreemapHunk>>;

auto treemapHunks(const TreemapLayout& layout, const ChangeSet& changes) -> TreemapHunks;
// What the change did to a line of the head's: Added, Changed, Removed (the base's lines were under it), or None.
auto lineChangeOf(const ChangeSet& changes, const std::string& path, uint32_t line) -> Change;
