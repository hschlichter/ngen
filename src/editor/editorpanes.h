#pragma once

#include "editorassets.h"
#include "editorconsole.h"
#include "editorstage.h"

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace appshell {
class Shell;
}

class EditorSession;
class EditorViews;
class ViewControls;
class ViewPane;

// The editor's window in the app shell (src/editor/README.md): a menu bar (File, Edit, Debug: the hosted view's windows, Window: the panes), a
// toolbar (back and forward through the selections, the gizmo tool, undo, redo, save, the scene and its edit target, what runs, the pane
// buttons), the panes, and a status line (the hosted view's, the asset server's). The panes: Scene (the prim tree), 3D View (the hosted
// ngen-view, ViewPane), Properties (the selected prim's transform, visibility, the attributes the engine reads and its variant sets), Layers
// (the layer stack: edit target, dirty, save; and the assets an attribute edit wrote to), History (the edits, undone ones greyed), LOD and
// Streaming (the scene's heuristics, their thresholds and radii edited), Camera (the hosted view's camera and bookmarks) and Assets (the
// asset server: packing, requests, cache, log). Every edit goes through EditorSession, as the RPC methods' do.
//
// The panes read the stage only when it changed (EditorStage::revision) or the selection did, and keep what they read: a frame with nothing
// changed reads nothing from USD, and while the stage is busy (opening, loading) they draw what they kept, disabled, under a line saying what
// runs.
class EditorPanes {
public:
    auto declare(appshell::Shell& shell) -> void;
    auto draw(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewPane& viewPane, ViewControls& controls, EditorAssets& assets, EditorConsole& console) -> void;
    // What the panes want read this frame: the asset server's record the Assets pane shows ("requests", "cache" or none), and whether the
    // Camera pane is open.
    auto assetsDetail() const -> std::string;
    auto cameraShown() const -> bool {
        return cameraOpen;
    }
    // Set by File > Quit: the tool asks the shell to stop.
    auto quitRequested() const -> bool {
        return quit;
    }

private:
    auto drawMenuBar(appshell::Shell& shell, EditorSession& session, ViewControls& controls) -> void;
    auto drawToolbar(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewControls& controls) -> void;
    auto drawStatusLine(ViewControls& controls, EditorAssets& assets) -> void;
    // LOD (imaging and other domains) or Streaming (the streaming domain): the scene's heuristics, their values edited as attributes.
    auto drawHeuristics(EditorSession& session, bool streaming) -> void;
    auto drawCamera(EditorSession& session, ViewControls& controls) -> void;
    auto drawAssets(EditorAssets& assets) -> void;
    auto drawConsole(appshell::Shell& shell, EditorConsole& console) -> void;
    // The 3D View pane's buttons: the view's windows, its overlays and its view mode, each a popup.
    auto drawViewToolbar(ViewControls& controls) -> void;
    auto drawTree(EditorSession& session, const std::string& path, int depth) -> void;
    auto drawProperties(EditorSession& session) -> void;
    auto drawAttributes(EditorSession& session, const std::string& path) -> void;
    auto drawVariants(EditorSession& session, const std::string& path) -> void;
    auto drawLayers(EditorSession& session) -> void;
    auto drawHistory(EditorSession& session) -> void;
    auto shortcuts(EditorSession& session) -> void;
    // Forgets what was read from the stage when it changed since; nothing while it is busy.
    auto refresh(EditorSession& session) -> void;
    auto childrenOf(EditorSession& session, const std::string& path) -> const std::vector<EditorPrim>*;

    bool sceneOpen = true;
    bool viewOpen = true;
    bool propertiesOpen = true;
    bool layersOpen = true;
    bool historyOpen = true;
    bool lodOpen = false;
    bool streamingOpen = false;
    bool cameraOpen = false;
    bool assetsOpen = false;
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
    std::string lastError;
    // What was read from the stage at cachedRevision: the tree's children by parent path, the layers and the edit target, and the selected
    // prim's properties.
    uint64_t cachedRevision = std::numeric_limits<uint64_t>::max();
    bool busy = false;
    std::map<std::string, std::vector<EditorPrim>> childrenCache;
    std::vector<EditorLayer> layersCache;
    std::string editTargetCache;
    struct Properties {
        bool read = false;
        std::string path;
        std::optional<EditorPrim> prim;
        std::optional<EditorTransform> transform;
        std::vector<EditorAttribute> attributes;
        std::vector<EditorVariantSet> variantSets;
    };
    Properties properties;
    uint64_t revealRevision = 0; // the selection the tree last opened down to

    // The heuristics' value fields' text by "<path> <name>", as the attribute fields'.
    std::map<std::string, std::array<char, 1024>> heuristicText;
    std::string heuristicTyping;

    // The Camera pane: the pose being dragged (sent when let go), the new bookmark's name.
    std::array<float, 5> cameraEditing = {};
    bool cameraDragging = false;
    std::array<char, 128> bookmarkName = {};

    // The Assets pane: its tab and the history filter.
    std::string assetsTab = "Packing";
    std::array<char, 128> assetFilter = {};

    // The Console pane: the lines taken so far, its filters, the command being typed and those run (Up and Down go through them).
    std::vector<EditorConsole::Line> consoleLines;
    uint64_t consoleSeq = 0;
    bool consoleShowEditor = true;
    bool consoleShowView = true;
    bool consoleShowAsset = true;
    int consoleSeverity = 0;
    std::array<char, 128> consoleFilter = {};
    std::array<char, 1024> consoleInput = {};
    std::vector<std::string> consoleHistory;
    int consoleHistoryAt = -1;
    bool consoleScrollDown = false;
    std::string selectedAsset;

    // File > Open's path.
    std::array<char, 512> openPath = {};
};
