#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The editor's USD stage: one scene opened from the working directory with OpenUSD's default resolver, its layer stack, and the edits the
// editor makes to it (a prim's local transform, its visibility), authored into the edit target layer. Nothing here draws.
//
// The only file that includes OpenUSD is editorstage.cpp, which builds as C++20 as OpenUSD's headers require; this header has no USD types,
// so the rest of the editor builds as C++23. Prims are named by their full path.

struct EditorLayer {
    std::string identifier; // as USD names it: the file's absolute path
    std::string name;       // relative to the working directory, as an asset id
    bool dirty = false;     // edited since it was last saved
    bool editTarget = false;
};

struct EditorPrim {
    std::string path;
    std::string name;
    std::string type; // the prim's schema type name, empty for a typeless prim
    bool xformable = false;
    bool imageable = false;
    bool visible = true;   // its own visibility attribute isn't "invisible"
    bool shown = true;     // visible, and every ancestor too
    bool instance = false; // an instanceable prim: what is under it isn't editable
    bool active = true;
    bool hasChildren = false;
};

// A local transform as the editor shows it: translate, rotate (degrees about X, then Y, then Z) and scale, and the matrix they make.
struct EditorTransform {
    glm::vec3 translate = glm::vec3(0.0f);
    glm::vec3 rotate = glm::vec3(0.0f);
    glm::vec3 scale = glm::vec3(1.0f);
    glm::mat4 matrix = glm::mat4(1.0f);
};

// What one layer held for one prim and everything under it, so an edit can be undone exactly: the specs are put back as they were, and specs
// the edit created are removed, instead of authoring the old values (which would leave opinions behind). Defined in editorstage.cpp.
struct EditorSpecState;
using EditorSpecSnapshot = std::shared_ptr<const EditorSpecState>;

// The matrix of a translate, rotate (degrees, X then Y then Z) and scale, as USD's translate, rotateXYZ and scale ops make it.
auto composeTransform(const glm::vec3& translate, const glm::vec3& rotate, const glm::vec3& scale) -> glm::mat4;

class EditorStage {
public:
    EditorStage();
    ~EditorStage();
    EditorStage(const EditorStage&) = delete;
    auto operator=(const EditorStage&) -> EditorStage& = delete;

    // Opens a USD file (a path relative to the working directory). An error says why it can't.
    auto open(const std::string& path) -> std::optional<std::string>;
    auto isOpen() const -> bool;
    // Moves on with every change to what the stage holds or authors, so a window can tell when to read again.
    auto revision() const -> uint64_t;

    // The root layer and its sublayers, strongest first.
    auto layers() const -> std::vector<EditorLayer>;
    auto setEditTarget(const std::string& layer) -> std::optional<std::string>;
    auto editTarget() const -> std::string;
    auto save(const std::string& layer) -> std::optional<std::string>;
    // Saves every dirty layer of the layer stack; the names of those saved.
    auto saveDirty() -> std::vector<std::string>;

    auto prim(const std::string& path) const -> std::optional<EditorPrim>;
    // The prims under a path ("/" for the stage's root prims), in USD's order. An instance's children aren't listed.
    auto children(const std::string& path) const -> std::vector<EditorPrim>;
    // The nearest prim at or above a path that edits can be authored on: past a point of a point instancer ("<prototype>#<id>") and out of an
    // instance. Empty when there is none.
    auto editablePath(const std::string& path) const -> std::string;

    auto localTransform(const std::string& path) const -> std::optional<EditorTransform>;
    // Authors the local transform into the edit target layer: as translate, rotate and scale when the prim's transform ops allow it and they
    // make the same matrix, else as one matrix op.
    auto setLocalTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string>;
    auto setVisible(const std::string& path, bool visible) -> std::optional<std::string>;

    // The prim's specs in a layer of the layer stack (by name or identifier), as they are now; null when there is no such layer.
    auto captureSpecs(const std::string& layer, const std::string& path) const -> EditorSpecSnapshot;
    // Makes the layer hold for that prim exactly what the snapshot does.
    auto restoreSpecs(const EditorSpecSnapshot& snapshot) -> std::optional<std::string>;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
