#pragma once

#include "renderworld.h"
#include "world.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// A prim's transforms as the view draws it: local, and world before the unit scale.
struct ContentPrimTransform {
    glm::mat4 local = glm::mat4(1.0f);
    glm::mat4 world = glm::mat4(1.0f);
    bool xformable = false;
    bool resetsXformStack = false;
    bool absolute = false; // relative to a content's root: a !resetXformStack! in it, so where the content is placed doesn't apply
};

// A content's prims' transforms relative to its root, by path relative to the root.
using ContentTransforms = std::unordered_map<std::string, ContentPrimTransform>;

// A camera the scene authors (a UsdGeom Camera prim): its full path and its world transform in metres. It looks down its local -Z with
// local +Y up, as USD's cameras do.
struct SceneCamera {
    std::string path;
    glm::mat4 worldTransform = glm::mat4(1.0f);
};

// What a placement waits for before it can be drawn whole: the meshes, material packs and textures its prims want and the asset server
// hasn't answered, and the LOD roots in it whose coarsest level is still composing (not linked yet). Summed over what is placed in it: its
// instances and point instancers, and each LOD root in it by its coarsest level, the level it draws while a finer one loads.
struct PlacementWait {
    uint32_t meshes = 0;
    uint32_t materials = 0;
    uint32_t textures = 0;
    uint32_t composing = 0;

    auto total() const -> uint32_t { return meshes + materials + textures + composing; }
    auto operator+=(const PlacementWait& other) -> PlacementWait& {
        meshes += other.meshes;
        materials += other.materials;
        textures += other.textures;
        composing += other.composing;
        return *this;
    }
    auto operator==(const PlacementWait&) const -> bool = default;
};

// A LOD root as drawn: its full path (instances expanded), its levels' names finest first, the level it defaults to, wants and draws, and the
// levels loaded. `drawn` is empty while no level is loaded.
struct SceneLodRoot {
    std::string path;
    std::vector<std::string> levels;
    std::vector<std::vector<std::string>> levelPayloads; // per level, the asset ids of its payloads; empty for a level without
    std::vector<LodHeuristic> heuristics;                // every one it names (LodRoot::heuristics); which one measures it is the view's preference
    std::string key;                                     // its authored root (lodRootKey), which the view's threshold overrides name
    uint32_t depth = 1;                                  // how many LOD roots it is in, itself counted (1 for a root under none): the LOD Level view's hue
    uint32_t defaultIndex = 0;
    uint32_t desired = 0;
    std::optional<uint32_t> drawn;
    std::vector<uint32_t> loaded;
    bool setByHand = false;
    glm::mat4 worldTransform = glm::mat4(1.0f); // the root's, in metres: places the heuristic's extent
    // While it wants a level it doesn't draw yet: what that level's placement waits for, or one level composing while it isn't linked yet.
    std::optional<PlacementWait> waiting;
    // Its slot + 1 among the placed streaming roots (RenderMeshInstance::streamRoot), 0 when it has none (not drawn).
    uint32_t streamSlot = 0;
    // Per level, what its placement waits for while it is loaded and linked; none for a level not loaded or still composing.
    std::vector<std::optional<PlacementWait>> levelWaits;
};

// A payload placement reached while drawing: the prim with payloads, the asset ids, whether they are loaded, and the bounds authored for it
// (extentsHint) in world metres; none when it authors none.
struct ScenePayload {
    std::string path;
    std::vector<std::string> assetIds;
    bool loaded = false;
    std::optional<AABB> worldBounds;
};

// A PointInstancer reached while drawing: its full path, its points and those shown, its prototypes' full paths, and the prims its shown
// points draw (each point draws its prototype's drawn prims).
struct SceneInstancer {
    std::string path;
    uint32_t points = 0;
    uint32_t visiblePoints = 0;
    std::vector<std::string> prototypes;
    uint64_t primsDrawn = 0;
};

// A prim reached while drawing that has variant sets: its full path, and each set with the variant it composed to (empty for none), the
// variants authored and whether a session opinion selects it.
struct SceneVariantPrim {
    std::string path;
    std::vector<VariantSetState> sets;
};

// What a placement takes from a content: its prims that draw, light, frame (a camera), root LOD, have variant sets or place points, in walk
// order, with transforms relative to the content's root, and where its instances and levels sit. Built once per content version and the state
// the content inherits where it is placed (purpose and material binding); built afresh where a gizmo's opinion is under the placement.
struct WalkItem {
    enum class Kind : uint8_t {
        Prim,     // a prim that draws, lights, frames, roots LOD, has variant sets or places payloads
        Instance, // an instance: its prototype is placed here
        Level,    // one level of a LOD root in the content (the root's item is before it)
        // A PointInstancer: each shown point places its prototype's walk (a walk rooted at the prototype, in the same content) at the
        // instancer's world transform times the point's.
        PointInstancer,
    };
    Kind kind = Kind::Prim;
    std::string path;                  // relative to the content's root ("/" for a level content's root, the level prim)
    glm::mat4 world = glm::mat4(1.0f); // relative to the content's root
    bool absolute = false;
    const Prim* prim = nullptr; // a Prim's, in the content
    PrimId id = noPrim;
    Purpose purpose = Purpose::Default;
    std::string material; // the binding in force here
    bool strongBinding = false;
    int32_t content = -1; // an Instance's prototype
    bool camera = false;
    bool payload = false;
    bool lodRoot = false;
    bool light = false;
    bool variants = false; // it has variant sets (the `variants` record)
    bool subsets = false;  // its mesh's GeomSubsets may bind their own materials
    PrimId root = noPrim;  // a Level's LOD root, in the content
    uint32_t level = 0;
    // LOD groups: the item is a LOD-group root (a group where it is placed), or is under one of its levels: the root's item in this
    // walk and the level (the nearest root's, for one inside another's level).
    bool lodGroupRoot = false;
    int32_t lodRootItem = -1;
    uint32_t lodLevel = 0;
};

struct ContentWalk {
    uint64_t version = 0;
    std::vector<WalkItem> items;
    std::shared_ptr<const ContentTransforms> transforms;
    std::vector<uint32_t> meshItems;     // the items that draw a mesh
    std::vector<std::string> meshAssets; // their meshes, each once: a walk outlives the composition its prims point into
    std::vector<uint32_t> rowItems;      // the items a record lists: cameras, prims with variant sets or payloads, LOD roots
};

// A walk where a placement uses it: at a full path and a world transform (before the unit scale). A placement has one; a PointInstancer's
// placement has one per shown point, of that point's prototype's walk.
struct PlacementSegment {
    std::shared_ptr<const ContentWalk> walk;
    std::string path;
    glm::mat4 world = glm::mat4(1.0f);
};

struct Placement;

// A LOD root where a placement uses it: the level it draws, and a placement per loaded level (by level index; none for a level not loaded
// or not linked yet). Only the drawn level's placement owns slots. Pending while it doesn't draw the level it wants.
struct PlacedRoot {
    uint32_t segment = 0;
    uint32_t item = 0; // the root's item in the segment's walk
    std::string path;
    std::optional<uint32_t> drawn;
    bool pending = false;
    bool listed = false; // in the `lod` record and the heuristic's: not a root in a point's prototype
    SceneLodRoot row;
    std::vector<std::shared_ptr<Placement>> levels;
};

// A content placed in the world: the stage, a prototype at an instance, a LOD level at its root, or a PointInstancer's points. It owns the
// draws of its own prims (slots in RenderWorld::meshInstances, prim indices for their paths) while drawn, and its children: the instances and
// point instancers in it, and its LOD roots' levels. Shared with published snapshots: the scene thread copies a node before it changes one
// another snapshot can see.
struct Placement {
    enum class Kind : uint8_t {
        Stage,
        Prototype,
        Level,
        Instancer,
    };
    Kind kind = Kind::Stage;
    int32_t content = -1;              // in World::contents; the stage's -1; an Instancer's, the content holding the PointInstancer
    Kind contentKind = Kind::Stage;    // an Instancer's content's kind
    PrimId instancer = noPrim;         // an Instancer's PointInstancer, in its content
    uint64_t version = 0;              // the content's, as placed
    std::string path;                  // full path of the content's root prim ("/" for the stage)
    glm::mat4 world = glm::mat4(1.0f); // before the unit scale
    Purpose purpose = Purpose::Default;
    std::string material;
    bool strong = false;
    uint32_t lodTag = 0;     // the drawn level + 1 of the nearest LOD root above, for the instances
    uint32_t lodDepth = 0;   // how many LOD roots it is under (1 under a root that is under none), for the instances
    uint32_t streamRoot = 0; // the nearest streaming root's slot + 1, for the instances (RenderMeshInstance::streamRoot)
    bool drawn = true;       // false: a loaded level not drawn (the floor under a finer one, a finer one loading), and everything in it
    std::vector<PlacementSegment> segments;
    std::vector<uint32_t> slots;     // its instances
    std::vector<uint32_t> prims;     // prim indices of its drawn prims and lights
    std::vector<uint32_t> lodGroups; // the LOD groups of the LOD-group roots in it, by group slot
    // Under a level of a LOD-group root of the placement above (an instance in an asset's level): that group slot + 1 and the level, which
    // its instances are tagged with; 0 for none.
    uint32_t lodGroup = 0;
    uint32_t lodGroupLevel = 0;
    std::vector<RenderLight> lights;  // its distant lights
    std::vector<uint32_t> domes;      // prim indices of its dome lights
    std::vector<std::string> waiting; // assets its prims want that aren't held: meshes, material packs, textures
    PlacementWait ownWait;            // `waiting` by kind
    PlacementWait wait;               // it and what is placed in it (PlacementWait): a level is ready to draw when this is 0
    uint32_t pending = 0;             // waiting assets and pending roots, in it and below: a pass looks into it while not 0
    // Not drawn: the library entries its prims would draw with (mesh and material handle indices), held so drawing it uploads nothing.
    std::vector<uint32_t> heldMeshes;
    std::vector<uint32_t> heldMaterials;
    std::vector<std::shared_ptr<Placement>> children;
    std::vector<PlacedRoot> roots;
    // What the records list of it while drawn.
    std::vector<SceneCamera> cameras;
    std::vector<ScenePayload> payloads;
    std::vector<SceneVariantPrim> variantPrims;
    std::optional<SceneInstancer> instancerRow; // an Instancer's, without primsDrawn (counted when the records are gathered)
};

// A LOD root as authored, the key of the view's threshold overrides: the content it is in (World::contents' index, -1 for the stage) and its
// path in that content. Every instance of an instanceable asset shares its prototype's, so one key tunes them all; a root reached through
// a plain reference is the stage's, its own.
auto lodRootKey(int32_t content, const std::string& pathInContent) -> std::string;

// The records of a tree's drawn placements, in tree order.
struct PlacementRecords {
    std::vector<SceneCamera> cameras;
    std::vector<SceneLodRoot> lodRoots;
    std::vector<ScenePayload> payloads;
    std::vector<SceneInstancer> instancers;
    std::vector<SceneVariantPrim> variantPrims;
};
auto gatherRecords(const Placement& tree) -> PlacementRecords;

// Free indices (instance slots, prim indices, LOD group slots), taken lowest first so a scene placed afresh fills them in tree order: a bit per
// index and the lowest word that may hold one. Freeing and taking allocate nothing.
class LowestFreeList {
public:
    auto insert(uint32_t index) -> void {
        auto word = index / 64;
        if (word >= bits.size()) {
            bits.resize(word + 1, 0);
        }
        auto bit = uint64_t{1} << (index % 64);
        if ((bits[word] & bit) != 0) {
            return;
        }
        bits[word] |= bit;
        count++;
        hint = std::min<size_t>(hint, word);
    }
    auto takeLowest() -> std::optional<uint32_t> {
        for (auto word = hint; word < bits.size(); word++) {
            if (bits[word] != 0) {
                auto bit = (uint32_t) std::countr_zero(bits[word]);
                bits[word] &= ~(uint64_t{1} << bit);
                count--;
                hint = word;
                return (uint32_t) ((word * 64) + bit);
            }
        }
        hint = bits.size();
        return std::nullopt;
    }
    auto size() const -> size_t { return count; }
    auto empty() const -> bool { return count == 0; }

private:
    std::vector<uint64_t> bits;
    size_t hint = 0;
    size_t count = 0;
};

// What indices held before a pass changed them, each once: a mark per index and the entries in the order touched.
template <typename T>
class TouchedList {
public:
    auto touch(uint32_t index, const T& before) -> void {
        if (index >= marked.size()) {
            marked.resize(std::max<size_t>(index + 1, marked.size() * 2), 0);
        }
        if (marked[index] != 0) {
            return;
        }
        marked[index] = 1;
        list.emplace_back(index, before);
    }
    auto entries() const -> const std::vector<std::pair<uint32_t, T>>& { return list; }
    auto empty() const -> bool { return list.empty(); }
    auto clear() -> void {
        for (const auto& [index, before] : list) {
            marked[index] = 0;
        }
        list.clear();
    }

private:
    std::vector<uint8_t> marked;
    std::vector<std::pair<uint32_t, T>> list;
};

// A prim's transform in a published tree, world before the unit scale; none when no drawn placement holds it (inactive, invisible, in a
// level not drawn).
auto findTransform(const Placement& tree, const std::string& path) -> std::optional<ContentPrimTransform>;

// The world bounds of what published trees draw at or under a path, each placement's whole bounds kept from one tree to the next. A node once
// published is never changed in place: the scene thread changes in place only a node nothing else holds, and the latest published snapshot
// holds every node of the tree it works on. So a node seen before, still alive, has the bounds it had: a tree that changed in a few places is
// walked again only there, and only under the path. The nodes are watched, not held (holding one would keep its old subtree alive), and those
// gone are forgotten once the kept set has doubled. The main thread's.
class PlacementBounds {
public:
    auto under(const std::shared_ptr<const Placement>& tree, const RenderWorld& drawn, const ChunkedList<std::string>& primPaths, const std::string& path) -> AABB;

private:
    // A placement's instances and everything drawn in it.
    auto whole(const std::shared_ptr<const Placement>& node, const RenderWorld& drawn) -> AABB;
    // What a placement draws at or under the path: all of it at or under, its prims there and what is placed there when the path is in it.
    auto part(const std::shared_ptr<const Placement>& node, const RenderWorld& drawn, const ChunkedList<std::string>& primPaths, const std::string& path, AABB& out) -> void;
    auto letGo() -> void;

    struct Kept {
        std::weak_ptr<const Placement> node; // expired: freed, and the address may hold another node
        AABB bounds;
    };
    std::unordered_map<const Placement*, Kept> kept;
    size_t keptAfterLetGo = 0;
};
