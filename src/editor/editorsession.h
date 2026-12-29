#pragma once

#include "editorstage.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// One edit, as the history keeps it: what it changed, on which layer, from what to what.
struct EditorEdit {
    enum class Kind : uint8_t {
        Transform,
        Visibility,
        Attribute,
        Variant,
        Clear,        // an attribute's opinion removed from the layer of its strongest opinion, or cleared in the edits layer
        Apply,        // the edits layer's opinions moved into the scene's layers
        Discard,      // the edits layer's opinions dropped
        CameraAdd,    // a Camera defined under /Cameras, at transformAfter
        CameraRemove, // a camera removed from every layer of the scene's own that holds it (removedFrom)
    };
    Kind kind = Kind::Transform;
    std::string path;
    std::string layer;    // the layer it was authored into: the edit target, or for an attribute the layer of its strongest opinion
    std::string specPath; // the prim's path in that layer: `path`, but in a referenced asset's file
    glm::mat4 transformBefore = glm::mat4(1.0f);
    glm::mat4 transformAfter = glm::mat4(1.0f);
    bool visibleBefore = true;
    bool visibleAfter = true;
    std::string name; // an attribute's name, or a variant set's
    nlohmann::json valueBefore;
    nlohmann::json valueAfter;
    // The layer's specs for the prim before and after the edit: what undo and redo put back.
    EditorSpecSnapshot specsBefore;
    EditorSpecSnapshot specsAfter;
    // An apply's or a discard's: what it changed (undo puts it back; redo applies or discards again), the opinions it moved or dropped, and
    // the layers it wrote.
    EditorApplySnapshot applied;
    size_t opinions = 0;
    std::vector<std::string> layersWritten;
    // A camera removal's: each layer it removed the camera from, with that layer's specs for it before and after.
    struct LayerSpecs {
        std::string layer;
        EditorSpecSnapshot before;
        EditorSpecSnapshot after;
    };
    std::vector<LayerSpecs> removedFrom;
};

// The editor's state and every edit it makes: the stage, the undo history, the selection, and saving. The windows and the RPC methods call
// the same functions, so a human's edit and an agent's are the same edit (src/editor/README.md).
//
// A scene opens through its edits layer (.ngen-editor/edits/<the scene's id>, EditorStage), the edit target: an edit lands there. With
// autosave on (the default), each edit, undo and redo saves the layer it wrote, so the asset server notices the file and every view shows the
// edit; with it off, edits stay in memory until save(). Saving means applying: save() moves the edits layer's opinions into the scene's layers
// (applyEdits, one edit in the history) and saves every dirty layer on the stage's thread.
//
// The stage opens, and payloads load, on a thread of their own (EditorStage::busy). An edit or a selection made meanwhile, or aimed at a prim
// inside a payload not loaded (which it starts loading), is queued and made once the stage is back: the call succeeds, and queued() says why
// it waits. Every transform an edit, undo or redo sets is kept for the attached views to show at once (takePreviews).
class EditorSession {
public:
    static constexpr size_t historyDepth = 100;

    EditorSession() = default;
    EditorSession(const EditorSession&) = delete;
    auto operator=(const EditorSession&) -> EditorSession& = delete;
    // Saves what is still waiting to be saved on the stage's thread, here, once the stage's work is done.
    ~EditorSession();

    // Starts opening a scene, named as its asset id (sceneIdFor); update() says when it is open (EditorSceneOpened). Refused while the
    // stage is busy, and for a path outside the working directory.
    auto open(const std::string& path) -> std::optional<std::string>;
    // Each frame, on the main thread: takes back the stage from finished work and makes the calls queued for it.
    auto update() -> void;
    // Whether the scene asked for is still opening.
    auto opening() const -> bool { return isOpening; }
    // Loads or unloads the payloads at and under a prim (queued while the stage is busy).
    auto load(const std::string& path, bool on) -> std::optional<std::string>;
    // Why the last edit, selection or load call was queued instead of made ("loading /World/R_0_0"); nullopt when it was made.
    auto queued() const -> const std::optional<std::string>& { return lastQueued; }
    auto queuedCount() const -> size_t { return waiting.size(); }
    auto stage() -> EditorStage& { return editorStage; }
    auto stage() const -> const EditorStage& { return editorStage; }
    // The scene as it was asked for.
    auto sceneId() const -> const std::string& { return scene; }
    // What the views open: the edits layer over the scene (it sublayers the scene).
    auto viewSceneId() const -> const std::string& { return viewScene; }
    // The opens begun, the same scene again among them: a new count is a new open for the views.
    auto openRevision() const -> uint64_t { return openedRevision; }
    // The edits layer, as an asset id; empty for a scene opened without one (a file in the edits directory itself).
    auto editsLayer() const -> const std::string& { return edits; }
    // The edits layer for a scene: .ngen-editor/edits/<the scene's id>; empty for a scene already in that directory.
    static auto editsLayerFor(const std::string& scene) -> std::string;
    // A scene path as its asset id: normalized, relative to the working directory and inside it; an error for one that isn't.
    static auto sceneIdFor(const std::string& path) -> std::expected<std::string, std::string>;

    auto setTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string>;
    // A transform from its parts, each kept as the prim has it when left out; read when the edit is made, so it may be queued.
    auto setTransformParts(const std::string& path, std::optional<glm::vec3> translate, std::optional<glm::vec3> rotate, std::optional<glm::vec3> scale)
        -> std::optional<std::string>;
    auto setVisible(const std::string& path, bool visible) -> std::optional<std::string>;
    // An attribute the engine reads, authored where its strongest opinion is (EditorAttribute): a heuristic's thresholds in the asset that
    // authors them, so every placement of the asset takes them. Refused for an attribute the engine doesn't read.
    auto setAttribute(const std::string& path, const std::string& name, const nlohmann::json& value) -> std::optional<std::string>;
    // Removes an attribute's strongest opinion (the engine's attributes only), so the next weaker one or the schema's fallback shows.
    // Refused when no layer authors it.
    auto clearAttribute(const std::string& path, const std::string& name) -> std::optional<std::string>;
    // A variant selection, in the edit target.
    auto setVariant(const std::string& path, const std::string& set, const std::string& variant) -> std::optional<std::string>;
    // Adds a camera, /Cameras/<name> (EditorStage::cameraPath), in the edit target at a transform in the stage's frame and units, as one edit;
    // a camera of that name gets the new transform. Returns the camera's path, or the error.
    auto addCamera(const std::string& name, const glm::mat4& transform) -> std::expected<std::string, std::string>;
    // Removes a camera (a path, or a name under /Cameras) from every layer of the scene's own that holds it, as one edit. Refused for one a
    // reference or payload brings (EditorStage::cameraLayers).
    auto removeCamera(const std::string& camera) -> std::optional<std::string>;
    // Moves the edits layer's opinions into the scene's layers (EditorStage::applyEdits), as one edit; with autosave, saves what it wrote on
    // the stage's thread.
    auto applyEdits() -> std::optional<std::string>;
    // Drops the edits layer's opinions, as one edit: every one, or a prim's (`prim`), or one of its fields (`field` too).
    auto discardEdits(const std::string& prim = "", const std::string& field = "") -> std::optional<std::string>;
    // Saves the layers, by name, on the stage's thread, as they are: no apply.
    auto saveLayers(const std::vector<std::string>& layers) -> void {
        saveOnThread(layers);
    }
    // The edits layer's opinions, read again when the stage changed and is idle; stale ones are counted too.
    auto pending() const -> const std::vector<EditorPending>& { return pendingFound; }
    auto pendingStale() const -> size_t { return pendingStaleCount; }
    auto undo() -> std::optional<std::string>;
    auto redo() -> std::optional<std::string>;
    auto undoEntries() const -> const std::vector<EditorEdit>& { return undoStack; }
    auto redoEntries() const -> const std::vector<EditorEdit>& { return redoStack; }

    // Applies the edits layer when it holds opinions, then saves every dirty layer on the stage's thread; the names of those being saved
    // (LayersSaved says when they are).
    auto save() -> std::vector<std::string>;
    auto autosave() const -> bool { return autosaveOn; }
    auto setAutosave(bool on) -> void;
    auto saves() const -> uint64_t { return layerSaves; }

    // A local transform for the attached views to show now, before its layer is saved and repacked: the Properties pane's while a field is
    // dragged. Edits, undos and redos of transforms add theirs.
    auto preview(const std::string& path, const glm::mat4& local) -> void;
    auto takePreviews() -> std::vector<std::pair<std::string, glm::mat4>>;

    // Selects the nearest prim at or above `path` that edits can be authored on (selection() then has it); an empty path deselects. Fails
    // when there is no prim at or above the path.
    auto select(const std::string& path) -> std::optional<std::string>;
    auto selection() const -> const std::string& { return selected; }
    // Moves on each time the selection changes, so the views can be told.
    auto selectionRevision() const -> uint64_t { return selectedRevision; }

    // The Scene pane's filter: the prims whose name or type holds the text (EditorStage::find), found again when the stage changes. Empty
    // text shows the whole tree.
    static constexpr size_t filterLimit = 2000;
    auto setFilter(const std::string& text) -> void;
    auto filter() const -> const std::string& { return filterText; }
    auto filterMatches() const -> const EditorFind& { return filterFound; }
    // Moves on each time the matches are found again.
    auto filterGeneration() const -> uint64_t { return filterFoundGeneration; }

private:
    struct Queued {
        std::string what; // the call, as the log tells it
        std::function<std::optional<std::string>()> call;
    };
    // Whether a call on `path` must wait: the stage is busy, or the path is inside a payload not loaded, which then starts loading. Sets
    // lastQueued; the call is queued.
    auto deferred(const std::string& path, const std::string& what, std::function<std::optional<std::string>()> call) -> bool;
    // `event` is the log event it is told as: EditAuthored, EditUndone or EditRedone.
    auto apply(EditorEdit& edit, bool forward, const char* event) -> std::optional<std::string>;
    auto applyRemoval(EditorEdit& edit, bool forward, const char* event) -> std::optional<std::string>;
    // Applies a new edit and puts it on the undo stack, dropping the redo stack.
    auto record(EditorEdit edit) -> std::optional<std::string>;
    auto saveLayer(const std::string& layer) -> void;
    // Saves layers on the stage's thread (EditorStage::beginSave): a scene's layer can be hundreds of megabytes. The save starts at the end
    // of the next update(), so a call that asked for it (an edit's autosave) answers from the stage first.
    auto saveOnThread(const std::vector<std::string>& layers) -> void;
    // The saves asked for, started once the stage is idle and its queued calls are made.
    auto startSaves() -> void;
    // Every dirty layer, saved on the stage's thread.
    auto saveDirty() -> std::vector<std::string>;

    EditorStage editorStage;
    std::string scene;
    std::string viewScene;
    std::string edits;
    std::vector<EditorPending> pendingFound;
    size_t pendingStaleCount = 0;
    uint64_t pendingRevision = 0; // the stage's revision pendingFound was read at
    std::vector<EditorEdit> undoStack;
    std::vector<EditorEdit> redoStack;
    std::string selected;
    uint64_t selectedRevision = 0;
    uint64_t openedRevision = 0;
    bool autosaveOn = true;
    uint64_t layerSaves = 0;
    bool isOpening = false;
    std::deque<Queued> waiting;
    bool drainingQueued = false; // update() is making a queued call: one that must wait again goes to the front
    std::vector<std::string> threadSaves;
    std::optional<std::string> lastQueued;
    std::vector<std::pair<std::string, glm::mat4>> previews;
    std::string filterText;
    EditorFind filterFound;
    uint64_t filterFoundGeneration = 0;
    uint64_t filterRevision = 0; // the stage's revision filterFound was found at
};
