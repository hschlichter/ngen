#pragma once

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
class ViewPane;

// The editor's window in the app shell (src/editor/README.md): a toolbar (back and forward through the selections, the File and Edit menus,
// the scene and its edit target, the pane buttons) over five panes: Scene (the prim tree), 3D View (the hosted ngen-view, ViewPane),
// Properties (the selected prim's transform, visibility, the attributes the engine reads and its variant sets), Layers (the layer stack: edit
// target, dirty, save; and the assets an attribute edit wrote to) and History (the edits, undone ones greyed). Every edit goes through EditorSession, as the RPC methods' do.
//
// The panes read the stage only when it changed (EditorStage::revision) or the selection did, and keep what they read: a frame with nothing
// changed reads nothing from USD, and while the stage is busy (opening, loading) they draw what they kept, disabled, under a line saying what
// runs.
class EditorPanes {
public:
    auto declare(appshell::Shell& shell) -> void;
    auto draw(appshell::Shell& shell, EditorSession& session, const EditorViews& views, ViewPane& viewPane) -> void;
    // Set by File > Quit: the tool asks the shell to stop.
    auto quitRequested() const -> bool {
        return quit;
    }

private:
    auto drawToolbar(appshell::Shell& shell, EditorSession& session, const EditorViews& views) -> void;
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
};
