#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The editor's USD stage: one scene opened from the working directory with OpenUSD's default resolver and no payload loaded, its layer stack,
// and the edits the editor makes to it: a prim's local transform, its visibility and its variant selections, authored into the edit target
// layer, and the engine's attributes, authored where their strongest opinion is. Nothing here draws.
//
// A scene is opened through its edits layer: a small layer of the editor's own that sublayers the scene, is the stage's root and the edit
// target. Edits land there, so saving one writes a few hundred bytes; applyEdits() moves its opinions into the scene's layers, each into the
// layer holding the strongest opinion below it (the scene's root for a new one), and empties it.
//
// Opening a scene and loading or unloading payloads run on a thread of their own, which holds the stage while it works: every reader on the
// main thread sees no stage meanwhile (busy() says what runs), and poll() takes it back. Nothing reads the stage while USD changes it.
//
// The only files that include OpenUSD are editorstage.cpp and usddiagnostics.cpp, which build as C++20 as OpenUSD's headers require; their
// headers have no USD types, so the rest of the editor builds as C++23. Prims are named by their full path.

struct EditorLayer {
    std::string identifier; // as USD names it: the file's absolute path
    std::string name;       // relative to the working directory, as an asset id
    bool dirty = false;     // edited since it was last saved
    bool editTarget = false;
    bool inLayerStack = true; // false: a layer the stage reaches through an arc (a referenced asset) that an attribute edit wrote to
    bool edits = false;       // the editor's edits layer over the scene
    // Its place in the layer stack's nesting: 0 for the root and, when the root is the edits layer, for the scene it sublayers; one more
    // for each sublayer below. `parent` names the layer whose sublayer it is (empty for the root and for a layer outside the stack).
    int depth = 0;
    std::string parent;
};

// An attribute of a prim as the editor shows and edits it. Where an edit of it goes: the edits layer, when its strongest opinion is in the
// scene's layer stack and the edits layer is the edit target; else the layer holding its strongest opinion, at the prim's path in that layer
// (a referenced asset's file, for a prim the scene references); the edit target at the prim's own path when nothing authors it.
struct EditorAttribute {
    std::string name;
    std::string type;                       // its value type as USD names it: "float[]", "token", ...
    nlohmann::json value;                   // null when it has no value, or its type is one the editor doesn't read
    bool editable = false;                  // its type is one the editor converts
    size_t count = 0;                       // an array's length
    bool authored = false;                  // a layer authors it; else the value is the schema's fallback
    std::string layer;                      // where an edit goes: the layer's name (relative to the working directory)
    std::string source;                     // the layer holding its strongest opinion, where its value comes from; empty for the fallback
    std::string specPath;                   // and the prim's path in it
    std::string role;                       // its type's role as USD names it ("Color", "Point", "Normal", "Vector", ...); empty for none
    std::vector<std::string> allowedTokens; // the tokens its schema allows, for a token; empty when any is
};

// One layer's opinion on a prim: a spec for it in a layer the stage composes, strongest first as USD's prim stack has them.
struct EditorOpinion {
    std::string layer;     // the layer's name (relative to the working directory)
    std::string specPath;  // the prim's path in that layer: another path in a referenced asset's file
    std::string specifier; // def, over or class
    bool editTarget = false;
};

// The prims whose name or type holds a text: what the Scene pane's filter shows, scene.find answers.
struct EditorFind {
    std::vector<std::string> paths; // in the stage's order, at most the limit asked for
    size_t total = 0;               // every match, past the limit too
};

// A LOD heuristic as the scene authors it: one per place its thresholds are authored, however many placements reach it (an instanced asset's
// heuristic is one, its prototype's). Its values are edited as attributes, where their strongest opinion is.
struct EditorHeuristic {
    std::string path;        // the first prim on the stage that is it (an instance proxy's path for an instanced asset's)
    std::string root;        // the first LOD root naming it in lod:heuristics; empty when none does
    std::string type;        // LODDistanceHeuristic or LODScreenSizeHeuristic
    std::string domain;      // lod:domain as authored: imaging, streaming, another the engine doesn't read, or empty
    uint32_t placements = 0; // the prims on the stage that are it
    std::string layer;       // where its thresholds are authored (or would be)
    std::string specPath;
    std::vector<EditorAttribute> values; // thresholds, blendThresholds, streaming:unloadThresholds, projectionMethod: those it has
};

struct EditorVariantSet {
    std::string set;
    std::string selected; // empty: none selected
    std::vector<std::string> variants;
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
    uint32_t childCount = 0; // the children the tree lists (children())
    bool payload = false;    // it authors payloads
    bool loaded = true;      // its payloads are loaded (true for a prim with none)
    bool references = false; // it authors references
    bool variants = false;   // it has variant sets
    bool over = false;       // the edit target holds an over for it: an opinion on a prim a weaker layer or an asset defines
};

// One opinion in the edits layer, as applyEdits() would move it.
struct EditorPending {
    std::string path;      // the prim
    std::string field;     // an attribute's name, or a prim's field: "variantSelection:<set>", "active", ...
    bool property = false; // an attribute or a relationship
    nlohmann::json value;  // null when the editor doesn't read its type
    nlohmann::json before; // what composes without it: the next weaker opinion's value, else the schema's fallback; null when neither
    bool clear = false;    // a clear: Apply removes the opinion from `layer` instead of writing one
    std::string layer;     // where Apply puts it: the layer holding the strongest opinion below the edits layer, or the scene's root
    bool stale = false;    // no prim is on the stage at its path, nor inside a payload not loaded: Apply leaves it in the edits layer
    std::string error;     // what Apply can't move (a list edit such as references): Apply refuses while one is there
};

// What applyEdits() or discardEdits() changed, so it can be undone: the values the destination layers held for every field written, the
// specs it created, and the edits layer as it was. Defined in editorstage.cpp.
struct EditorApplyState;
using EditorApplySnapshot = std::shared_ptr<const EditorApplyState>;

struct EditorApplied {
    EditorApplySnapshot snapshot;
    size_t opinions = 0;             // moved (or, for a discard, dropped)
    size_t stale = 0;                // left in the edits layer
    std::vector<std::string> layers; // written, by name
};

// Work on the stage that ran on its own thread: a scene opened, a prim's payloads loaded or unloaded, or layers saved.
struct EditorStageWork {
    enum class Kind : uint8_t {
        Open,
        Load,
        Unload,
        Save,
    };
    Kind kind = Kind::Open;
    std::string path; // the scene, or the prim; the layers saved, for a save
    std::optional<std::string> error;
    double ms = 0.0;
    bool editsMade = false; // an open made the edits layer, which wasn't there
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

    // Opens a USD file (a path relative to the working directory) with no payload loaded, on a thread of its own; the stage open before is
    // let go there too. With `editsLayer` (a path relative to the working directory), the stage opens on that layer, made when it isn't
    // there: it sublayers the scene and takes the scene's stage metadata (up axis, units, default prim). An error when the file isn't there
    // or work runs; whether it opened, poll() says.
    auto beginOpen(const std::string& path, const std::string& editsLayer = std::string()) -> std::optional<std::string>;
    // Saves layers (names or identifiers) on the stage's thread, as an open does: a large scene's layer takes seconds to write.
    auto beginSave(const std::vector<std::string>& layers) -> std::optional<std::string>;
    // Loads or unloads a prim's payloads, and those under it, on a thread of its own.
    auto beginLoad(const std::string& path, bool load) -> std::optional<std::string>;
    // On the main thread, each frame: the work that finished since the last call, its stage taken back.
    auto poll() -> std::optional<EditorStageWork>;
    // What runs ("opening <scene>", "loading <prim>"), nullopt when the stage is idle; and for how long.
    auto busy() const -> std::optional<std::string>;
    auto busyMs() const -> double;
    auto isOpen() const -> bool;
    // Moves on with every change to what the stage holds or authors, so a window can tell when to read again.
    auto revision() const -> uint64_t;

    // The root layer and its sublayers, strongest first, then the layers outside the layer stack that an attribute edit wrote to.
    auto layers() const -> std::vector<EditorLayer>;
    auto setEditTarget(const std::string& layer) -> std::optional<std::string>;
    auto editTarget() const -> std::string;
    auto save(const std::string& layer) -> std::optional<std::string>;
    // The edits layer's name, empty when the scene was opened without one.
    auto editsLayer() const -> std::string;
    // The opinions in the edits layer, in its order, with where Apply puts each.
    auto pendingEdits() const -> std::vector<EditorPending>;
    // Moves every pending opinion that isn't stale into its layer and removes it from the edits layer; checks every field moved composes to
    // the value it had. An error, with nothing changed, when an opinion can't be moved or a field composes differently. (This header builds
    // as C++20 too, so no std::expected.)
    auto applyEdits(EditorApplied& applied) -> std::optional<std::string>;
    // Drops opinions from the edits layer: every one when `prim` is empty (the edits layer is emptied, its sublayers kept), else the prim's,
    // or only its `field` when one is named.
    auto discardEdits(EditorApplied& discarded, const std::string& prim = "", const std::string& field = "") -> std::optional<std::string>;
    // Puts back what an apply or a discard changed.
    auto restoreApplied(const EditorApplySnapshot& snapshot) -> std::optional<std::string>;
    // Saves every dirty layer layers() lists; the names of those saved.
    auto saveDirty() -> std::vector<std::string>;

    auto prim(const std::string& path) const -> std::optional<EditorPrim>;
    // The prims under a path ("/" for the stage's root prims), in USD's order. An instance's children aren't listed.
    auto children(const std::string& path) const -> std::vector<EditorPrim>;
    // The nearest prim at or above a path that edits can be authored on: past a point of a point instancer ("<prototype>#<id>") and out of an
    // instance. Empty when there is none.
    auto editablePath(const std::string& path) const -> std::string;
    // When no prim is at a path: the nearest prim above it whose payloads aren't loaded, which loading may bring the path in with. Empty
    // otherwise.
    auto unloadedPayloadAbove(const std::string& path) const -> std::string;

    auto localTransform(const std::string& path) const -> std::optional<EditorTransform>;
    // Authors the local transform into the edit target layer: as translate, rotate and scale when the prim's transform ops allow it and they
    // make the same matrix, else as one matrix op.
    auto setLocalTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string>;
    auto setVisible(const std::string& path, bool visible) -> std::optional<std::string>;

    // The prim's attributes the engine reads (isEngineAttribute) that have a value, but its transform's and its visibility, which have edits
    // of their own; by name.
    auto attributes(const std::string& path) const -> std::vector<EditorAttribute>;
    // One attribute of the prim, the engine's or not; nullopt when the prim has no such attribute.
    auto attribute(const std::string& path, const std::string& name) const -> std::optional<EditorAttribute>;
    // Authors an attribute's value (JSON: a number, a string, a bool, or an array of them, as its type takes) into `layer` at `specPath`,
    // where attribute() says an edit goes. The type is the attribute's on the stage; an error says when the value doesn't fit it.
    auto setAttribute(const std::string& path, const std::string& name, const nlohmann::json& value, const std::string& layer, const std::string& specPath) -> std::optional<std::string>;
    // Removes an attribute's opinion from `layer` at `specPath`: its default value, and the attribute's spec when nothing else is left in it,
    // so the next weaker opinion or the schema's fallback shows. An error when the layer holds none. When `layer` is the edits layer and it
    // holds no value, the strongest opinion below it is cleared there: the edits layer authors the value the next weaker opinion gives (a
    // value block when only the fallback is left), marked as a clear, and Apply removes the opinion from its layer.
    auto clearAttribute(const std::string& path, const std::string& name, const std::string& layer, const std::string& specPath) -> std::optional<std::string>;
    // The layers holding an opinion on the prim, strongest first.
    auto opinions(const std::string& path) const -> std::vector<EditorOpinion>;
    // The loaded prims (no payload opened for it, an instance's children not walked) whose name or type holds `text`, case ignored; at most
    // `limit` paths.
    auto find(const std::string& text, size_t limit) const -> EditorFind;

    // The scene's LOD heuristics, in what is loaded, instances included; a heuristic authored once is listed once. Read on the stage's thread
    // after an open or a load (every prim is read); an edit reads again the values under it, and a variant selection all of them, when next
    // asked for.
    auto heuristics() const -> const std::vector<EditorHeuristic>&;
    // Moves on when the list or a value in it changed; how long the last full read took.
    auto heuristicsRevision() const -> uint64_t;
    auto heuristicsMs() const -> double;

    auto variantSets(const std::string& path) const -> std::vector<EditorVariantSet>;
    // Selects a variant of one of the prim's variant sets, in the edit target layer.
    auto setVariant(const std::string& path, const std::string& set, const std::string& variant) -> std::optional<std::string>;

    // Where the scene's cameras are defined: /Cameras, a Scope at the root.
    static constexpr const char* camerasPath = "/Cameras";
    // The path of the camera of this name under /Cameras: the name made a USD identifier (anything else becomes '_'); empty for an empty name.
    static auto cameraPath(const std::string& name) -> std::string;
    // Defines /Cameras/<name> (a Camera, its path from cameraPath) in the edit target, with /Cameras (a Scope) when the stage has none, placed
    // at `transform` in the stage's frame and units (looking down its -Z). A camera there already gets the new transform.
    auto addCamera(const std::string& path, const glm::mat4& transform) -> std::optional<std::string>;
    // The layers of the scene's own layer stack that hold specs for a camera, by name, strongest first, into `layers`; an error when the prim
    // isn't a camera, or a reference or payload brings it (naming that file), as the editor removes only what the scene's own layers say.
    auto cameraLayers(const std::string& path, std::vector<std::string>& layers) const -> std::optional<std::string>;
    // Removes a prim's spec, and what is below it, from one layer (by name or identifier).
    auto removePrim(const std::string& layer, const std::string& path) -> std::optional<std::string>;

    // The prim's specs in a layer the stage uses (by name or identifier), as they are now; null when there is no such layer.
    auto captureSpecs(const std::string& layer, const std::string& path) const -> EditorSpecSnapshot;
    // Makes the layer hold for that prim exactly what the snapshot does.
    auto restoreSpecs(const EditorSpecSnapshot& snapshot) -> std::optional<std::string>;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
