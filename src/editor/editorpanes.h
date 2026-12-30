#pragma once

#include "editorassetbrowser.h"
#include "editorassets.h"
#include "editorconsole.h"
#include "editorprocesses.h"
#include "editorstage.h"
#include "textview.h"

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace appshell {
class Shell;
}

class EditorSession;
class EditorTests;
class EditorViews;
class ViewControls;
class ViewPane;

// The editor's window in the app shell (src/editor/README.md): a menu bar (File, Edit, Window: the panes), a toolbar (back and forward
// through the selections, the gizmo tool, undo, redo, save, the edits not applied, the scene, what runs, the asset server's state), and the panes (the hosted view's status on the 3D View's line). The panes: Scene (the prim tree as a table, filtered,
// with each prim's kind, composition, payloads and visibility), 3D View (the hosted ngen-view, ViewPane), Properties (the selected prim in
// sections: its transform, visibility, variant sets, the attributes the engine reads with where each comes from, and its opinions), Changes
// (the edits layer's opinions not applied, Apply, Discard), Layers (the layer stack: edit target, dirty, save; and the assets an attribute edit
// wrote to), History (the edits, undone ones greyed), LOD and
// Streaming (the scene's heuristics, their thresholds and radii edited), Camera (the hosted view's camera and the scene's cameras), Assets (the
// asset server: packing, requests, cache, log), Asset Browser (the asset catalog as a tree, a file's facts, Open for a USD layer) and Tests (EditorTests:
// the engine's tests, run in the hosted view). Every edit goes through EditorSession, as the RPC methods' do.
//
// The panes read the stage only when it changed (EditorStage::revision) or the selection did, and keep what they read: a frame with nothing
// changed reads nothing from USD, and while the stage is busy (opening, loading) they draw what they kept, disabled, under a line saying what
// runs.
class EditorPanes {
public:
    auto declare(appshell::Shell& shell, EditorAssets& assets, EditorConsole& console, EditorTests& tests) -> void;
    auto draw(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewPane& viewPane, ViewControls& controls, EditorAssets& assets, EditorConsole& console, const EditorProcesses& processes, EditorTests& tests) -> void;
    // What the panes want read this frame: whether the Assets pane shows the asset server's cache (its Cache tab, or a selected asset's
    // details), and whether the Camera pane is open.
    auto assetsCacheWanted(const EditorAssets& assets) const -> EditorAssets::CacheWanted;
    auto cameraShown() const -> bool {
        return cameraOpen;
    }
    // The Asset Browser pane's state, which its methods and record reach; whether the pane is open, so it asks for what it shows.
    auto assetBrowser() -> AssetBrowser& {
        return browser;
    }
    auto assetBrowserShown() const -> bool {
        return assetBrowserOpen;
    }
    // Set by File > Quit: the tool asks the shell to stop.
    auto quitRequested() const -> bool {
        return quit;
    }

private:
    auto drawMenuBar(appshell::Shell& shell, EditorSession& session, ViewControls& controls) -> void;
    auto drawToolbar(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewControls& controls, EditorAssets& assets) -> void;
    // LOD (imaging and other domains) or Streaming (the streaming domain): the scene's heuristics, their values edited as attributes.
    auto drawHeuristics(EditorSession& session, bool streaming) -> void;
    auto drawCamera(EditorSession& session, ViewControls& controls) -> void;
    auto drawAssets(EditorAssets& assets) -> void;
    auto drawConsole(appshell::Shell& shell, EditorConsole& console) -> void;
    // `editorIdle` and `viewIdle`: the editor's shell and its view idle, marked on their rows.
    auto drawProcesses(const EditorProcesses& processes, const EditorAssets& assets, bool editorIdle, bool viewIdle) -> void;
    // The 3D View pane's buttons: the view's windows, its overlays and its view mode, each a popup.
    auto drawViewToolbar(ViewControls& controls) -> void;
    auto drawViewStatus(ViewControls& controls, float end) -> void;
    auto drawScene(EditorSession& session, ViewControls& controls) -> void;
    auto drawTree(EditorSession& session, ViewControls& controls, const std::string& path, int depth, bool filtering) -> void;
    auto drawTreeRow(EditorSession& session, ViewControls& controls, const EditorPrim& prim, int depth, bool filtering) -> void;
    // A row's right-click menu in the Scene pane.
    auto drawPrimMenu(EditorSession& session, ViewControls& controls, const EditorPrim& prim) -> void;
    auto drawProperties(EditorSession& session) -> void;
    auto drawPrimHeader(EditorSession& session, const EditorPrim& prim) -> void;
    auto drawAttributes(EditorSession& session, const std::string& path) -> void;
    // One attribute's row; `chips` is the width of the column its chip goes in, `typing` is set to its name while its text field is typed in.
    auto drawAttribute(EditorSession& session, const std::string& path, const EditorAttribute& attribute, const std::string& label, float chips, std::string& typing) -> void;
    // The chip naming where an attribute's value comes from: "fallback", the layer's file when it isn't the edit target, or none.
    auto sourceChip(const EditorAttribute& attribute) const -> std::string;
    auto drawVariants(EditorSession& session, const std::string& path) -> void;
    auto drawComposition() -> void;
    auto drawLayers(EditorSession& session) -> void;
    // The Changes pane: the edits layer's opinions not applied, with Apply and Discard.
    auto drawChanges(EditorSession& session) -> void;
    auto drawHistory(EditorSession& session) -> void;
    auto shortcuts(EditorSession& session) -> void;
    // Forgets what was read from the stage when it changed since; nothing while it is busy.
    auto refresh(EditorSession& session) -> void;
    auto childrenOf(EditorSession& session, const std::string& path) -> const std::vector<EditorPrim>*;

    bool sceneOpen = true;
    bool viewOpen = true;
    bool propertiesOpen = true;
    bool changesOpen = true;
    bool layersOpen = true;
    bool historyOpen = true;
    bool lodOpen = false;
    bool streamingOpen = false;
    bool cameraOpen = false;
    bool assetsOpen = false;
    bool assetBrowserOpen = false;
    AssetBrowser browser;
    bool processesOpen = false;
    bool testsOpen = false;
    bool consoleOpen = false;
    bool quit = false;
    // The transform fields while a drag in them is under way; authored when the field is let go.
    std::string editingPath;
    EditorTransform editing;
    bool editingActive = false;
    // The attribute fields' text, by attribute name, for the prim in attributesPath; a field's text is read again from the stage unless it
    // was being typed in last frame (attributeTyping).
    std::string attributesPath;
    std::map<std::string, std::array<char, 1024>> attributeText;
    std::string attributeTyping;
    // A drag or a pick in an attribute's field: its value is the pane's own (attributePending) until nothing is held, then it is authored.
    std::string attributeEditName;
    std::optional<std::pair<std::string, nlohmann::json>> attributePending;
    // The Scene pane's filter as typed, and the matches and the prims above them, as of the session's filterGeneration.
    std::array<char, 256> sceneFilter = {};
    bool sceneFilterTyping = false;
    uint64_t filterSeen = std::numeric_limits<uint64_t>::max();
    std::set<std::string> filterMatches;
    std::set<std::string> filterAncestors;
    std::string lastError;
    // What was read from the stage at cachedRevision: the tree's children by parent path, the layers and the edit target, and the selected
    // prim's properties.
    uint64_t cachedRevision = std::numeric_limits<uint64_t>::max();
    bool busy = false;
    std::map<std::string, std::vector<EditorPrim>> childrenCache;
    std::vector<EditorLayer> layersCache;
    std::string editTargetCache;
    std::string editsLayerCache;
    // The Changes pane: the prims its changes are on, read at changesRevision (their kind, for the icon); the layer it shows only the changes
    // going to (empty: all); and whether it is asked for, opened or brought to the front at the next frame.
    uint64_t changesRevision = std::numeric_limits<uint64_t>::max();
    std::map<std::string, std::optional<EditorPrim>> changesPrims;
    std::string changesLayer;
    bool changesWanted = false;
    bool assetsWanted = false;
    struct Properties {
        bool read = false;
        std::string path;
        std::optional<EditorPrim> prim;
        std::optional<EditorTransform> transform;
        std::vector<EditorAttribute> attributes;
        std::vector<EditorVariantSet> variantSets;
        std::vector<EditorOpinion> opinions;
    };
    Properties properties;
    uint64_t revealRevision = 0; // the selection the tree last opened down to

    // The heuristics' value fields' text by "<path> <name>", as the attribute fields'.
    std::map<std::string, std::array<char, 1024>> heuristicText;
    std::string heuristicTyping;

    // The Camera pane: the pose being dragged (sent when let go), the new camera's name.
    std::array<float, 5> cameraEditing = {};
    bool cameraDragging = false;
    std::array<char, 128> cameraName = {};
    std::string cameraMessage; // why the last camera added or removed in the Camera pane wasn't

    // The Assets pane: the filter as typed, the tab drawn last (assets.view may choose another), the list's order (held while the mouse is
    // over it) and whether it was.
    std::array<char, 128> assetFilter = {};
    std::string assetsTabDrawn = "activity";
    std::vector<std::string> assetOrder;
    bool assetListHovered = false;
    // The Activity tab's order, kind counts and rows, made again only when the assets (EditorAssets::generation), the filter or the kinds
    // shown change: sorting thousands of assets each frame was most of the editor's frame.
    uint64_t assetOrderGeneration = UINT64_MAX;
    std::string assetRowsKey;
    std::array<size_t, EditorAssets::kindCount> assetCounts = {};
    std::vector<const std::string*> assetRows;

    // The Console pane: the lines taken so far, a command with its answer's rows under it; the rows the filters let through, rebuilt each
    // frame (an entry and which of its rows: -1 the line itself, else its answer's row); the filters, the selection, the command being typed
    // and those run (Up and Down go through them).
    struct ConsoleEntry {
        EditorConsole::Line line;
        std::vector<std::string> answer;
        std::string answerSeverity;
        std::string answerText;
    };
    struct ConsoleRow {
        uint32_t entry = 0;
        int32_t answerRow = -1;
    };
    std::vector<ConsoleEntry> consoleEntries;
    std::vector<ConsoleRow> consoleRows;
    uint64_t consoleSeq = 0;
    size_t consoleTypeWidth = 12;
    std::string consoleCopied;
    std::array<char, 128> consoleFilter = {};
    uiwidgets::TextView consoleView;
    uiwidgets::TextSelection consoleSelection;
    uint64_t consoleClears = 0;
    uint64_t consoleTrimmed = 0;
    float consoleScrollY = 0.0f;
    size_t consoleRowsWhenLeft = 0;
    std::array<char, 1024> consoleInput = {};
    std::vector<std::string> consoleHistory;
    int consoleHistoryAt = -1;
    bool consoleScrollDown = false;

    // File > Open's path.
    std::array<char, 512> openPath = {};
};
