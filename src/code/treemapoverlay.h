#pragma once

#include "codeproject.h"
#include "treemapstate.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The treemap's overlays: one measure of every function, type or file at a time, for the pane to colour the map by, with its histogram and its
// ranking. Computed from a model without ImGui, so the commands and the command line give the same values as the window. See
// src/code/README.md, "Overlays".

struct OverlayInfo {
    TreemapOverlay overlay = TreemapOverlay::None;
    // What a command calls it, and what the window does.
    std::string_view name;
    std::string_view title;
    // What it counts, and what has a count.
    std::string_view unit;
    std::string_view items;
    std::string description;
    // The values with the weakest and the strongest colour. The scale between them is logarithmic and the same in every index, so a colour
    // means the same on every day.
    uint32_t low = 0;
    uint32_t high = 1;
};

auto overlayInfos() -> const std::vector<OverlayInfo>&;
auto overlayInfo(TreemapOverlay overlay) -> const OverlayInfo&;
// By a command's name; false when there is none.
auto parseOverlay(std::string_view name, TreemapOverlay& out) -> bool;
// The overlays' names, for a message.
auto overlayNames() -> std::string;

// How far from the selection Relations follows what uses it.
inline constexpr uint32_t relationSteps = 3;

// How a node stands to the selection, for Relations; both when it is on both sides.
enum OverlayRelation : uint8_t {
    relationNone = 0,
    relationUses = 1,
    relationUsedBy = 2,
};

struct OverlayItem {
    // Lines, branches, fields, files, commits, or for Relations the steps from the node to the selection it uses (1 for what the selection
    // uses and that does not use it).
    uint32_t value = 0;
    // Branching: the deepest nesting. Types: the methods.
    uint32_t extra = 0;
    uint8_t relation = relationNone;
};

// The items with a value of `from` to `to`, both included.
struct OverlayBin {
    uint32_t from = 0;
    uint32_t to = 0;
    uint32_t count = 0;
    // Their lines of code.
    uint64_t lines = 0;
};

struct OverlayData {
    TreemapOverlay overlay = TreemapOverlay::None;
    // Relations: the node it is about.
    NodeId subject = rootNode;
    std::unordered_map<NodeId, OverlayItem> items;
    // The largest value first (for Relations, the nearest), then by name.
    std::vector<NodeId> ranked;
    // Without gaps, from the smallest value there can be to the largest there is.
    std::vector<OverlayBin> bins;
    // Why there is nothing to show; empty when there is.
    std::string note;
};

// `subject` is the selection; only Relations uses it.
auto makeOverlay(const CodeModel& model, TreemapOverlay overlay, NodeId subject) -> OverlayData;
// The data of the overlay the state asks for, made once per model, overlay and (for Relations) selection; null without an overlay.
auto overlayOf(const CodeModel& model, TreemapState& state, NodeId selected) -> const OverlayData*;

// 0 to 1: how strong a value's colour is on the overlay's scale.
auto overlayStrength(TreemapOverlay overlay, uint32_t value) -> float;
// Whether the state's range lets a value through.
auto overlayShows(const TreemapState& state, uint32_t value) -> bool;
// How many of the items it lets through.
auto overlayShownCount(const OverlayData& data, const TreemapState& state) -> uint32_t;
// Whose value says what is at a place on the map: the node there, else its file; the root when neither has one.
auto overlayNodeFor(const OverlayData& data, NodeId node, NodeId file) -> NodeId;
// Two values and those between them: "4–5", or "4" when they are one.
auto overlayRangeText(uint32_t from, uint32_t to) -> std::string;
// The largest count of a bin, at least 1: what the histogram's height stands for.
auto overlayFullestBin(const OverlayData& data) -> uint32_t;
// How a node stands to the selection, said of the node: "uses it", "used by it" or "both".
auto overlayRelationName(uint8_t relation) -> std::string_view;
// An item in words: "886 lines", "used from 3 files".
auto overlayText(const CodeModel& model, const OverlayData& data, NodeId node) -> std::string;
