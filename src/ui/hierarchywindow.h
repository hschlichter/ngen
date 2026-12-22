#pragma once

#include "primquery.h"

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class ViewScene;

// The Hierarchy window's state: the prims fetched so far, by full path, which rows are open, the prim inspected and the requests it made
// this frame for the view to carry out. What it shows comes from ViewScene::queryPrim, a prim and a page of children at a time.
struct HierarchyWindowState {
    struct Node {
        PrimInfo prim;                     // without details
        std::vector<std::string> children; // full paths, in order, as far as fetched
        bool expanded = false;
        bool fetching = false;  // a children query in flight
        bool fetched = false;   // the first page arrived
        uint64_t fetchedAt = 0; // the scene key it was fetched under
    };
    std::unordered_map<std::string, Node> nodes;
    std::string inspected;
    std::optional<PrimInfo> details; // the inspected prim's, with details
    bool detailsFetching = false;
    uint64_t detailsAt = 0;
    uint64_t sceneKey = 0; // changes when the World may have: what is fetched under another key is fetched again
    std::array<char, 1024> pathText = {};
    std::array<char, 128> filterText = {};
    std::string followedSelection; // the view's selection last revealed
    std::string reveal;            // a path whose ancestors are being opened, a page at a time
    std::string scrollTo;          // a row to scroll to once it is listed
    // The rows selected (Ctrl and Shift click, box select), by full path; the inspected prim is the one clicked last.
    std::set<std::string> selected;
    std::set<std::string> revealSelection; // what is selected once the reveal is done (view.hierarchy.select); empty: the revealed prim alone
    // What the view draws at or under the inspected prim (bounds in metres, drawn prims and instances, assets used), read on the main thread
    // when the inspected prim changes, and again at most twice a second while the scene changes.
    struct Drawn {
        std::string path;
        uint64_t at = 0;
        double when = 0.0;
        std::optional<std::array<glm::vec3, 2>> bounds;
        size_t prims = 0;
        size_t instances = 0;
        size_t assets = 0;
    };
    std::optional<Drawn> drawn;
    float inspectorHeight = 0.0f;
    // The keyboard: ImGui's navigation runs while the window has the focus. The tree row the keyboard cursor was on last frame, a row to move
    // it to once that row is drawn (Left to the parent, Right to the first child, the end of a reveal), and the pane Tab asked to focus.
    enum class Pane : uint8_t {
        None,
        Tree,
        Inspector,
    };
    // The inspector's values are items the keyboard moves through: the one selected (by its place in the inspector and its text) and its
    // text, the text under the keyboard cursor this frame, and how many values were drawn so far this frame (each value's id).
    std::string selectedValue;
    std::string selectedText;
    std::string focusedText;
    int valueCount = 0;
    std::string navPath;
    std::string focusRow;
    Pane focusPane = Pane::None;
    Pane focusedPane = Pane::None; // the pane with the keyboard focus last frame
    bool keyboardNav = false;      // the window turned ImGui's keyboard navigation on // the lower pane's, dragged by the splitter; a third of the window when first drawn

    // What the window asked for this frame, for the caller.
    std::optional<std::string> selectRequest;      // make this prim the view's selection (drawn, or something drawn under it)
    bool frameRequest = false;                     // frame what is selected here, together
    std::optional<std::string> assetRequest;       // show this asset in the Assets window
    std::optional<std::string> assetsUnderRequest; // show the assets drawn at or under this prim in the Assets window
    bool lodWindowRequest = false;                 // open the LOD window
    // Attached to an editor (set by the caller), a variant picked is an edit the editor authors, not the view's session selection.
    bool editorAttached = false;
    struct VariantPick {
        std::string path;
        std::string set;
        std::string variant;
    };
    std::vector<VariantPick> variantRequests;
};

// The Hierarchy window: the World's prims as a tree (instances expanded and greyed, LOD levels stepped into, children fetched a page at a
// time; Ctrl and Shift click and box select select several), a path box and a name filter, and below a splitter an inspector of the prim
// clicked: its type and state, its transforms, visibility and purpose in force, binding and material inputs, light, LOD state, instancer
// prototypes and what the view draws under it, its variant sets (each a combo that sets a session variant selection), its payload (its state and a combo of
// session load rules: no rule, load, load only, unload; with several selected, for every one that has a payload), its LOD role, assets, the binding in force, and what the
// composer reported for it. F, with the window focused, frames what is selected. While it has the focus the arrows move through the tree (the
// row under the cursor is inspected and selected; Right opens a row, then steps into it; Left closes it, then steps to its parent) and the
// inspector's controls and values, and Tab switches between the two. A value is selected by a click or Space and copied by Ctrl+C or its
// context menu. The header holds the open policy and the session opinions
// held, with a reset. `selectedPath` is the view's selection, revealed in the tree when it changes.
auto drawHierarchyWindow(bool& show, HierarchyWindowState& state, ViewScene& scene, const std::string& selectedPath) -> void;
