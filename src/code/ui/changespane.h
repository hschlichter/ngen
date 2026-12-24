#pragma once

#include "canvasstate.h"
#include "codediff.h"
#include "codeproject.h"

#include <array>
#include <memory>
#include <vector>

// The Changes pane, docked as a tab with the outline: what to compare the working tree with (HEAD, the last commit, the branch against main
// or a revision), how far the comparison is, then the change in one of two views. Lines: by target, file and symbol, with each one's line
// counts, the symbols the base had struck out, and the files no graph holds. Structure: what the change did to the graph (links, files,
// includes, symbols by kind, submodules moved, flows, threads and hand-offs, files a target newly reaches). A row selects its node and flies
// to it; a double click opens it, as in the outline.

class ChangesPane {
public:
    auto draw(CodeProject& project, CanvasState& canvas) -> void;

private:
    auto drawCompare(CodeProject& project, CanvasState& canvas) -> void;
    auto drawLines(const ChangeSet& changes, CanvasState& canvas) -> void;
    auto drawStructure(const ChangeSet& changes, CanvasState& canvas) -> void;
    // A row naming a head node with its change: a click selects it and flies to it, a double click opens it.
    auto nodeRow(const ChangeSet& changes, CanvasState& canvas, NodeId id, const char* label) -> void;
    // Whether the last nodeRow's name is under the mouse.
    bool rowHovered = false;
    auto update(const std::shared_ptr<const ChangeSet>& changes) -> void;

    std::array<char, 128> revision{};
    // The Lines view's rows, worked out once per change set: each changed target or header group, its changed files, each file's changed
    // symbols and those only the base had.
    struct File {
        NodeId id = 0;
        std::vector<NodeId> symbols;
        std::vector<NodeId> removed;
        // Its files by name, those that changed ("basetree.cpp, basetree.h"), the folder they are in, and each changed path with its
        // line counts, for the tooltip.
        std::string label;
        std::string folder;
        std::vector<const FileDiff*> paths;
    };
    struct Owner {
        NodeId id = 0;
        std::vector<File> files;
    };
    // Held, so a change set made later is never taken for this one at the same address.
    std::shared_ptr<const ChangeSet> cached;
    std::vector<Owner> owners;
    // Files, targets and groups only the base has.
    std::vector<NodeId> removedFiles;
    // Head files added and base files removed, by the target they are in.
    std::vector<std::pair<NodeId, Change>> filesByChange;
    // Flows changed, by function name.
    std::vector<const FlowChange*> flows;
};
