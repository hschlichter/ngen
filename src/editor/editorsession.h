#pragma once

#include "editorstage.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// One edit, as the history keeps it: what it changed, on which layer, from what to what.
struct EditorEdit {
    enum class Kind : uint8_t {
        Transform,
        Visibility,
    };
    Kind kind = Kind::Transform;
    std::string path;
    std::string layer; // the edit target it was authored into
    glm::mat4 transformBefore = glm::mat4(1.0f);
    glm::mat4 transformAfter = glm::mat4(1.0f);
    bool visibleBefore = true;
    bool visibleAfter = true;
    // The layer's specs for the prim before and after the edit: what undo and redo put back.
    EditorSpecSnapshot specsBefore;
    EditorSpecSnapshot specsAfter;
};

// The editor's state and every edit it makes: the stage, the undo history, the selection, and saving. The windows and the RPC methods call
// the same functions, so a human's edit and an agent's are the same edit (src/editor/README.md).
//
// With autosave on (the default), each edit, undo and redo saves the layer it wrote, so the asset server notices the file and every view
// shows the edit; with it off, edits stay in memory until save().
class EditorSession {
public:
    static constexpr size_t historyDepth = 100;

    auto open(const std::string& path) -> std::optional<std::string>;
    auto stage() -> EditorStage& { return editorStage; }
    auto stage() const -> const EditorStage& { return editorStage; }
    // The scene as it was asked for: the views showing the same id are this editor's.
    auto sceneId() const -> const std::string& { return scene; }

    auto setTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string>;
    auto setVisible(const std::string& path, bool visible) -> std::optional<std::string>;
    auto undo() -> std::optional<std::string>;
    auto redo() -> std::optional<std::string>;
    auto undoEntries() const -> const std::vector<EditorEdit>& { return undoStack; }
    auto redoEntries() const -> const std::vector<EditorEdit>& { return redoStack; }

    // Saves every dirty layer; the names of those saved.
    auto save() -> std::vector<std::string>;
    auto autosave() const -> bool { return autosaveOn; }
    auto setAutosave(bool on) -> void;
    auto saves() const -> uint64_t { return layerSaves; }

    // Selects the nearest prim at or above `path` that edits can be authored on (selection() then has it); an empty path deselects. Fails
    // when there is no prim at or above the path.
    auto select(const std::string& path) -> std::optional<std::string>;
    auto selection() const -> const std::string& { return selected; }
    // Moves on each time the selection changes, so the views can be told.
    auto selectionRevision() const -> uint64_t { return selectedRevision; }

private:
    // `event` is the log event it is told as: EditAuthored, EditUndone or EditRedone.
    auto apply(EditorEdit& edit, bool forward, const char* event) -> std::optional<std::string>;
    auto saveLayer(const std::string& layer) -> void;

    EditorStage editorStage;
    std::string scene;
    std::vector<EditorEdit> undoStack;
    std::vector<EditorEdit> redoStack;
    std::string selected;
    uint64_t selectedRevision = 0;
    bool autosaveOn = true;
    uint64_t layerSaves = 0;
};
