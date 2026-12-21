#pragma once

#include "editorstage.h"

#include <cstdint>
#include <string>

namespace appshell {
class Shell;
}

class EditorSession;
class EditorViews;
class ViewPane;

// The editor's window in the app shell (src/editor/README.md): a toolbar (back and forward through the selections, the File and Edit menus,
// the scene and its edit target, the pane buttons) over five panes: Scene (the prim tree), 3D View (the hosted ngen-view, ViewPane),
// Properties (the selected prim's transform and visibility), Layers (the layer stack: edit target, dirty, save) and History (the edits,
// undone ones greyed). Every edit goes through EditorSession, as the RPC methods' do.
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
    auto drawLayers(EditorSession& session) -> void;
    auto drawHistory(EditorSession& session) -> void;
    auto shortcuts(EditorSession& session) -> void;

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
    std::string lastError;
    uint64_t revealRevision = 0; // the selection the tree last opened down to
};
