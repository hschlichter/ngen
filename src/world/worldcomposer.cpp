#include "worldcomposer.h"

#include "primpath.h"
#include "profile.h"
#include "scenepack.h"
#include "xformops.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// How composition works here, after USD's prim indexing (pxr/usd/pcp):
//
// A composed prim's index is a tree of nodes. A node is a site, a prim path in a layer stack, that contributes opinions; the root node
// is the root layer stack at the prim's own path. A reference or payload adds a child node under the node whose spec authors it: the
// index of the target prim in its file's layer stack, mapped from the target's path to the authoring prim's. Opinions are read from the
// nodes in strength order, the tree depth first, a node before its children; within a node, its layer stack's layers strongest first.
// A selected variant adds a child node, at its variant path, under the node that authors the set. Siblings are ordered as USD orders them:
// variants before references, references before payloads, an arc authored deeper in namespace before one inherited from an ancestor, then
// in authored order.
//
// A child prim's index is its parent's with every node's path extended by the child's name (a node without a spec there keeps only its
// own arcs), plus the arcs authored at the child's path. Paths a node authors (relationship targets) map to the composed namespace
// through the nodes above it; an internal reference maps paths outside its target unchanged, as in USD.
//
// An instance (instanceable, with arcs) shares a prototype with every instance of the same arcs: the prototype is composed once from the
// instance's index, and the instance's children are the prototype's. As in USD, the prototype keeps only the nodes an arc authored on the
// instance itself brings (with specs); every other node, the local layer stack and arcs from the instance's ancestors among them, is
// inert below the instance.

namespace {

// Paths are composed paths ("/World/Tree") or node sites, which may hold variant selections as Sdf writes them: a variant's prim is
// "/asset{shape=a}", and its children follow without a slash ("/asset{shape=a}Geom").

auto childPath(const std::string& parent, const std::string& name) -> std::string {
    if (parent == "/") {
        return "/" + name;
    }
    if (parent.ends_with('}')) {
        return parent + name;
    }
    return parent + "/" + name;
}

// Where a path's last element starts: after its last slash, or after the variant selection before it.
auto lastElementStart(const std::string& path) -> size_t {
    auto slash = path.rfind('/');
    auto brace = path.rfind('}');
    if (brace != std::string::npos && (slash == std::string::npos || brace > slash) && brace + 1 < path.size()) {
        return brace + 1;
    }
    return slash + 1;
}

// Whether a site's prefix covers a path: the path is the prefix or under it, a variant's prim ("/asset{shape=a}") and what is in it
// ("/asset{shape=a}Geom") counting as under the prim that owns the set.
auto siteCovers(const std::string& prefix, const std::string& path) -> bool {
    if (prefix == "/") {
        return true;
    }
    if (!path.starts_with(prefix)) {
        return false;
    }
    if (path.size() == prefix.size() || prefix.ends_with('}')) {
        return true;
    }
    char next = path[prefix.size()];
    return next == '/' || next == '{';
}

auto parentPath(const std::string& path) -> std::string {
    if (path.ends_with('}')) {
        // A variant's prim: its parent is the prim that owns the set.
        return path.substr(0, path.rfind('{'));
    }
    auto start = lastElementStart(path);
    if (start <= 1) {
        return "/";
    }
    if (path[start - 1] == '}') {
        return path.substr(0, start);
    }
    return path.substr(0, start - 1);
}

auto lastElement(const std::string& path) -> std::string {
    return path.substr(lastElementStart(path));
}

// A site's path with its variant selections taken out: the prim it is a site for.
auto withoutVariants(const std::string& path) -> std::string {
    std::string out;
    int depth = 0;
    for (char c : path) {
        if (c == '{') {
            depth++;
            continue;
        }
        if (c == '}') {
            depth--;
            if (depth == 0 && !out.empty() && out.back() != '/') {
                out += '/';
            }
            continue;
        }
        if (depth == 0) {
            out += c;
        }
    }
    if (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

auto elementCount(const std::string& path) -> int {
    if (path == "/") {
        return 0;
    }
    return (int) std::ranges::count(path, '/');
}

auto replacePrefix(const std::string& path, const std::string& from, const std::string& to) -> std::string {
    if (path == from) {
        return to;
    }
    auto rest = from == "/" ? path.substr(1) : path.substr(from.size() + 1);
    return childPath(to, rest);
}

// Prim types that take transform operations (UsdGeomXformable and its subclasses).
const std::set<std::string> xformableTypes = {
    "Xform",
    "Mesh",
    "Cube",
    "Sphere",
    "Cylinder",
    "Cylinder_1",
    "Cone",
    "Capsule",
    "Capsule_1",
    "Plane",
    "Points",
    "BasisCurves",
    "NurbsCurves",
    "HermiteCurves",
    "NurbsPatch",
    "TetMesh",
    "PointInstancer",
    "Camera",
    "Volume",
    "SkelRoot",
    "Skeleton",
    "DistantLight",
    "SphereLight",
    "RectLight",
    "DiskLight",
    "CylinderLight",
    "DomeLight",
    "DomeLight_1",
    "PortalLight",
    "GeometryLight",
    "PluginLight",
};

// Prim types whose `points` USD counts (UsdGeomPointBased and its subclasses).
const std::set<std::string> pointBasedTypes = {"Mesh", "Points", "BasisCurves", "NurbsCurves", "HermiteCurves", "NurbsPatch", "TetMesh"};

const std::map<std::string, LightShape> lightTypes = {
    {"DistantLight", LightShape::Distant},
    {"SphereLight", LightShape::Sphere},
    {"RectLight", LightShape::Rect},
    {"DiskLight", LightShape::Disk},
    {"CylinderLight", LightShape::Cylinder},
    {"DomeLight", LightShape::Dome},
    {"DomeLight_1", LightShape::Dome},
};

struct LayerData {
    std::string id;
    LayerPack pack;
    std::unordered_map<std::string, uint32_t> primByPath;
    std::unordered_map<std::string, std::vector<std::string>> childNames; // by parent path, in the file's order; "/" holds the root prims
    // The variants authored per variant set: by "<site path>\n<set>", in the file's order ("/asset{shape=a}" is variant a of shape at /asset).
    std::unordered_map<std::string, std::vector<std::string>> variantNames;

    auto prim(const std::string& path) const -> const PackPrim* {
        auto it = primByPath.find(path);
        if (it == primByPath.end()) {
            return nullptr;
        }
        return &pack.prims[it->second];
    }
};

struct LayerStack {
    std::string id;                       // the root layer's asset id
    std::vector<const LayerData*> layers; // strongest first
    bool complete = true;                 // every sublayer was held when it was built
};

// In strength order among a node's arcs (LIVRPS, of what is composed): variants, then references, then payloads.
enum class ArcKind : uint8_t {
    Root = 0,
    Variant = 1,
    Reference = 2,
    Payload = 3,
};

struct Node {
    const LayerStack* stack = nullptr;
    std::string path; // the site: a prim path in the stack's namespace
    ArcKind arc = ArcKind::Root;
    int namespaceDepth = 0; // path elements of the authoring node's path where the arc was authored
    int arcNumber = 0;      // the arc's position among those authored there
    // Maps this node's namespace to its parent's: paths under mapSource go under mapTarget; with rootIdentity (an internal arc) every
    // other path maps to itself.
    std::string mapSource;
    std::string mapTarget;
    bool rootIdentity = false;
    bool inert = false;  // contributes no opinions here or below: a node an instance's prototype doesn't keep
    bool direct = false; // the arc was authored at this prim's path, not inherited from an ancestor's index
    bool hasSpecs = false;
    std::vector<Node> children; // strongest first
    // The sites this node's arcs named and found no prim at: a content composed with the node read them, so a spec added there later
    // reaches it as a changed site does.
    std::vector<std::pair<const LayerStack*, std::string>> missed;
};

auto strongerSibling(const Node& a, const Node& b) -> bool {
    if (a.arc != b.arc) {
        return a.arc < b.arc;
    }
    if (a.namespaceDepth != b.namespaceDepth) {
        return a.namespaceDepth > b.namespaceDepth;
    }
    return a.arcNumber < b.arcNumber;
}

struct PrimIndex {
    Node root;
    std::vector<std::string> payloadIds; // the payloads authored on the prim
    bool payloadsLoaded = false;
    bool payloadsPending = false; // loaded, and a payload's layer pack is not held yet
    bool payloadsFailed = false;  // loaded, and a payload's pack failed
};

// A node that contributes opinions, and the nodes from it up to the root's child, to map its paths to the composed namespace.
struct Contribution {
    const Node* node = nullptr;
    std::vector<const Node*> chain;
};

auto collectContributions(const Node& node, std::vector<const Node*>& above, std::vector<Contribution>& out) -> void {
    if (node.hasSpecs && !node.inert) {
        Contribution contribution;
        contribution.node = &node;
        if (node.arc != ArcKind::Root) {
            contribution.chain.push_back(&node);
        }
        for (auto it = above.rbegin(); it != above.rend(); ++it) {
            if ((*it)->arc != ArcKind::Root) {
                contribution.chain.push_back(*it);
            }
        }
        out.push_back(std::move(contribution));
    }
    above.push_back(&node);
    for (const auto& child : node.children) {
        collectContributions(child, above, out);
    }
    above.pop_back();
}

auto contributions(const Node& root) -> std::vector<Contribution> {
    std::vector<Contribution> out;
    std::vector<const Node*> above;
    collectContributions(root, above, out);
    return out;
}

// A path a node's spec authors, in the composed namespace; nullopt when an arc on the way doesn't map it (outside a reference's target).
auto mapToComposed(const std::string& path, const Contribution& contribution) -> std::optional<std::string> {
    std::string mapped = path;
    for (const Node* node : contribution.chain) {
        if (primpath::isAtOrUnder(mapped, node->mapSource)) {
            mapped = replacePrefix(mapped, node->mapSource, node->mapTarget);
        } else if (!node->rootIdentity) {
            return std::nullopt;
        }
    }
    return mapped;
}

// A spec, and the contribution it comes through.
struct Opinion {
    const PackPrim* spec = nullptr;
    const Contribution* contribution = nullptr;
};

auto opinions(const std::vector<Contribution>& contributions) -> std::vector<Opinion> {
    std::vector<Opinion> out;
    for (const auto& contribution : contributions) {
        for (const LayerData* layer : contribution.node->stack->layers) {
            if (const PackPrim* spec = layer->prim(contribution.node->path)) {
                out.push_back({.spec = spec, .contribution = &contribution});
            }
        }
    }
    return out;
}

auto findAttribute(const std::vector<Opinion>& opinions, const std::string& name) -> const PackValue* {
    for (const auto& opinion : opinions) {
        for (const auto& attribute : opinion.spec->attributes) {
            if (attribute.name == name) {
                return &attribute.value;
            }
        }
    }
    return nullptr;
}

struct RelationshipOpinion {
    const PackRelationship* relationship = nullptr;
    const Contribution* contribution = nullptr;
};

auto findRelationship(const std::vector<Opinion>& opinions, const std::string& name) -> RelationshipOpinion {
    for (const auto& opinion : opinions) {
        for (const auto& relationship : opinion.spec->relationships) {
            if (relationship.name == name) {
                return {.relationship = &relationship, .contribution = opinion.contribution};
            }
        }
    }
    return {};
}

auto token(const PackValue* value) -> std::string {
    if (value == nullptr || value->strings.empty()) {
        return {};
    }
    return value->strings[0];
}

// An attribute's value as text, for a material input's value in its key: an asset id, tokens and strings joined, numbers comma-separated.
auto valueText(const PackValue& value) -> std::string {
    std::string text;
    if (!value.strings.empty()) {
        for (const auto& string : value.strings) {
            text += text.empty() ? string : "," + string;
        }
        return text;
    }
    for (double number : value.numbers) {
        text += std::format("{}{}", text.empty() ? "" : ",", number);
    }
    return text;
}

auto number(const PackValue* value, double fallback) -> double {
    if (value == nullptr || value->numbers.empty()) {
        return fallback;
    }
    return value->numbers[0];
}

auto color(const PackValue* value, glm::vec3 fallback) -> glm::vec3 {
    if (value == nullptr || value->numbers.size() < 3) {
        return fallback;
    }
    return {(float) value->numbers[0], (float) value->numbers[1], (float) value->numbers[2]};
}

// Whether a light's authored input (its name without "inputs:") is one the engine doesn't read and that would change the light: a multiplier
// of 1 or a colour temperature that is switched off changes nothing.
template <typename Attribute>
auto ignoresLightInput(LightShape shape, const std::string& input, const Attribute& attribute) -> bool {
    static const std::set<std::string> read = {"color", "intensity", "exposure", "normalize", "shadow:enable", "shadow:color"};
    if (read.contains(input)) {
        return false;
    }
    if (input == "angle") {
        return shape != LightShape::Distant;
    }
    if (input == "radius") {
        return shape != LightShape::Sphere;
    }
    if (input == "texture:file" || input == "texture:format") {
        return shape != LightShape::Dome;
    }
    if (input == "diffuse" || input == "specular") {
        return number(attribute("inputs:" + input), 1.0) != 1.0;
    }
    if (input == "enableColorTemperature" || input == "colorTemperature") {
        return number(attribute("inputs:enableColorTemperature"), 0.0) != 0.0;
    }
    return true;
}

// Where a composed prim's binding or heuristic points, to resolve once the content is composed.
struct PendingTarget {
    WorldContent* content = nullptr;
    PrimId prim = noPrim;
    std::string path;
    bool outside = false; // the path is the stage's, outside the prototype holding the prim
};

struct ContentInfo;

// The content being composed: the stage, a prototype, or a LOD level's content.
struct ContentContext {
    WorldContent* content = nullptr;
    std::string base;            // the composed path of the content's root: "/" for the stage, its first use's path for the others
    std::string key;             // the content's cache key; empty for the stage
    ContentInfo* info = nullptr; // the composer's bookkeeping for it
};

// A LOD level, composed as a content of its own at resolution: its root's index and its name, to compute its index (loaded or not).
struct LevelSlot {
    std::shared_ptr<const Node> rootIndex;
    std::string name;
    std::string composedPath;
    bool parentLoads = true;                  // the root's content loads payloads: the level can't load more than its root
    std::array<int32_t, 2> linked = {-1, -1}; // the content resolved unloaded [0] and loaded [1], once it was complete
};

// What the composer keeps for a content across composes.
struct ContentInfo {
    std::string key;
    std::string base;
    std::string sharedKey;        // the prototype it belongs to (a prototype's own key, or the one a level in it is in); empty for the stage's own
    std::string ownerPath;        // its root's path in that prototype ("/" for the prototype itself)
    bool complete = false;        // composed with every pack it named held (or failed): reused as it is
    bool released = false;        // reached no more and emptied: composed again when reached
    uint64_t generation = 0;      // the compose that last composed it
    uint64_t firstGeneration = 0; // the compose that first composed it (since it was last complete or released)
    std::vector<std::string> messages;
    std::vector<PendingTarget> bindings; // its material bindings, resolved every compose (a target may be in another content)
    std::shared_ptr<const Node> index;   // a prototype's kept nodes, to compose it again
    bool loads = true;
    std::unordered_map<PrimId, LevelSlot> slots; // its LOD roots' levels, by level prim
    std::vector<int32_t> prototypesUsed;         // instances in it
    // The sites it read: per layer stack (by its root layer's id), the paths of the nodes of the prims it composed, each covering the paths
    // under it. A changed spec at or under one of them reaches the content.
    std::unordered_map<std::string, std::vector<std::string>> sites;
};

// The prim paths whose specs differ between a layer pack held and the one replacing it, sorted, with the parents of the specs added or
// removed (their children changed); nullopt when the layer's own fields changed, which every content composed with it may read.
auto changedPaths(const LayerPack& before, const LayerPack& after) -> std::optional<std::vector<std::string>> {
    if (before.upAxis != after.upAxis || before.metersPerUnit != after.metersPerUnit || before.defaultPrim != after.defaultPrim || before.sublayers != after.sublayers) {
        return std::nullopt;
    }
    std::unordered_map<std::string_view, const PackPrim*> old;
    old.reserve(before.prims.size());
    for (const auto& prim : before.prims) {
        old.emplace(prim.path, &prim);
    }
    std::set<std::string> changed;
    for (const auto& prim : after.prims) {
        auto it = old.find(prim.path);
        if (it == old.end()) {
            changed.insert(prim.path);
            changed.insert(parentPath(prim.path));
            continue;
        }
        if (!(*it->second == prim)) {
            changed.insert(prim.path);
        }
        old.erase(it);
    }
    for (const auto& [path, prim] : old) {
        changed.insert(std::string(path));
        changed.insert(parentPath(std::string(path)));
    }
    return std::vector<std::string>(changed.begin(), changed.end());
}

// One content's composition in progress: the gaps it hit (packs named and not held), its messages and the targets to resolve once it is
// composed.
struct Window {
    size_t gaps = 0;
    std::vector<std::string> messages;
    std::vector<PendingTarget> bindings;
    std::vector<PendingTarget> heuristics;
    std::vector<PendingTarget> prototypes; // PointInstancers' prototypes, each instancer's in authored order
};

auto relativePath(const ContentContext& context, const std::string& composedPath) -> std::string {
    if (context.base == "/") {
        return composedPath;
    }
    if (composedPath == context.base) {
        return "/";
    }
    return composedPath.substr(context.base.size());
}

auto msSince(std::chrono::steady_clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

auto layerData(const std::string& assetId, LayerPack pack) -> LayerData {
    LayerData data;
    data.id = assetId;
    data.pack = std::move(pack);
    for (uint32_t i = 0; i < data.pack.prims.size(); i++) {
        const auto& path = data.pack.prims[i].path;
        data.primByPath[path] = i;
        // A variant's own prim spec ("/asset{shape=a}") is a site, not a child; what is under it is its children ("/asset{shape=a}Geom").
        if (!path.ends_with('}')) {
            data.childNames[parentPath(path)].push_back(lastElement(path));
        } else if (auto open = path.rfind('{'); open != std::string::npos) {
            auto selection = path.substr(open + 1, path.size() - open - 2);
            if (auto equals = selection.find('='); equals != std::string::npos) {
                data.variantNames[path.substr(0, open) + "\n" + selection.substr(0, equals)].push_back(selection.substr(equals + 1));
            }
        }
    }
    return data;
}

} // namespace

struct WorldComposer::Impl {
    std::string rootId;
    std::unordered_map<std::string, LayerData> layers;
    std::unordered_set<std::string> failed;
    std::unordered_map<std::string, uint32_t> lodLevels;
    std::unordered_map<std::string, std::set<uint32_t>> residentLevels; // setResidentLevels', by root path
    // Session opinions: variant selections by prim path, then set (the strongest, as a session layer's), and the payload load rules.
    std::map<std::string, std::map<std::string, std::string>> sessionVariants;
    LoadRules loadRules;
    // Levels set by hand on LOD roots inside prototypes: by prototype key, then the root's path in the prototype. A prototype loads
    // every level any of its instances wants.
    std::map<std::string, std::map<std::string, std::set<uint32_t>>> prototypeLevels;

    // Kept across composes: the World's prototypes and level contents (World::contents), by key, with what the composer knows of each. A refreshed pack drops them all.
    std::unordered_map<std::string, int32_t> prototypeByKey;
    std::unordered_map<std::string, int32_t> levelByKey;
    std::deque<ContentInfo> contentInfo; // beside World::contents, index for index
    ContentInfo stageInfo;
    uint64_t generation = 0;
    uint64_t versions = 0;      // the last WorldContent::version given
    WorldComposer::Stats stats; // the last compose's

    // Layer stacks by their root layer, kept across composes (the kept contents' prim indexes point at them): rebuilt in place, at the same
    // address, when one missed a sublayer or a pack changed.
    std::unordered_map<std::string, std::unique_ptr<LayerStack>> stacks;
    bool stacksDirty = false;
    // Released by changed packs since the last compose, for its Stats.
    uint32_t invalidated = 0;
    bool allDropped = false;
    // What the last addPack changed in the pack it replaced (WorldComposer::lastChange).
    std::optional<std::vector<std::string>> lastChanged;

    // One compose's state.
    std::set<std::string> missing;
    struct Memo {
        Node node;
        bool gap = false; // a pack it named wasn't held: whatever uses it has a gap too
    };
    std::unordered_map<std::string, Memo> indexMemo;
    std::unordered_set<std::string> computing;
    std::vector<std::string> messages;
    std::vector<Window> windows;       // the contents being composed, innermost last
    std::vector<ContentInfo*> reached; // what the last resolution reached, stage first
    std::vector<std::string> stageMessages;
    uint64_t gapEvents = 0; // every gap hit, for the prim index memo
    // What a LOD heuristic prim authors, by its content and prim, for the roots that name it.
    struct HeuristicData {
        std::string type;
        std::string path; // in its content
        std::vector<float> thresholds;
        std::vector<float> blendThresholds;
        std::optional<glm::vec3> center;     // a distance heuristic's
        std::string domain;                  // lod:domain
        std::vector<float> unloadThresholds; // streaming:unloadThresholds
        std::optional<std::array<glm::vec3, 2>> extent;
        std::vector<PendingTarget> boundingVolumes;
        LodProjection projection = LodProjection::Sphere;
    };
    std::map<std::pair<const WorldContent*, PrimId>, HeuristicData> heuristics;
    // Every other prim's authored extent, by its content and prim: the boundables a heuristic's boundingVolume may name.
    std::map<std::pair<const WorldContent*, PrimId>, std::array<glm::vec3, 2>> extents;

    World world;

    auto window() -> Window& {
        return windows.back();
    }

    auto message(std::string text) -> void {
        window().messages.push_back(std::move(text));
    }

    auto markGap() -> void {
        gapEvents++;
        if (!windows.empty()) {
            window().gaps++;
        }
    }

    auto need(const std::string& id) -> void {
        if (!failed.contains(id)) {
            missing.insert(id);
            markGap();
        }
    }

    auto appendLayers(const std::string& id, LayerStack& stack, std::vector<std::string>& visiting) -> void {
        if (std::ranges::find(visiting, id) != visiting.end()) {
            if (!windows.empty()) {
                message(std::format("{}: sublayer cycle through {}", stack.id, id));
            }
            return;
        }
        auto it = layers.find(id);
        if (it == layers.end()) {
            need(id);
            stack.complete = false;
            return;
        }
        stack.layers.push_back(&it->second);
        visiting.push_back(id);
        for (const auto& sublayer : it->second.pack.sublayers) {
            appendLayers(sublayer, stack, visiting);
        }
        visiting.pop_back();
    }

    // The layer stack rooted at a file; null while the file itself isn't held.
    auto stack(const std::string& id) -> const LayerStack* {
        if (auto it = stacks.find(id); it != stacks.end()) {
            if (it->second == nullptr) {
                need(id);
            } else if (!it->second->complete) {
                markGap();
            }
            return it->second.get();
        }
        if (!layers.contains(id)) {
            need(id);
            stacks[id] = nullptr;
            return nullptr;
        }
        auto built = std::make_unique<LayerStack>();
        built->id = id;
        std::vector<std::string> visiting;
        appendLayers(id, *built, visiting);
        auto* out = built.get();
        stacks[id] = std::move(built);
        return out;
    }

    static auto hasSpecsAt(const LayerStack& stack, const std::string& path) -> bool {
        return std::ranges::any_of(stack.layers, [&path](const LayerData* layer) { return layer->prim(path) != nullptr; });
    }

    // The references and payloads a node's layer stack authors at its path, strongest layer first, each once.
    static auto authoredArcs(const LayerStack& stack, const std::string& path) -> std::vector<PackPlacement> {
        std::vector<PackPlacement> out;
        for (const LayerData* layer : stack.layers) {
            const PackPrim* spec = layer->prim(path);
            if (spec == nullptr) {
                continue;
            }
            for (const auto& placement : spec->placements) {
                bool seen = std::ranges::any_of(out, [&placement](const PackPlacement& other) {
                    return other.kind == placement.kind && other.assetId == placement.assetId && other.primPath == placement.primPath;
                });
                if (!seen) {
                    out.push_back(placement);
                }
            }
        }
        return out;
    }

    static auto extend(const Node& node, const std::string& name) -> std::optional<Node> {
        Node out;
        out.stack = node.stack;
        out.path = childPath(node.path, name);
        out.arc = node.arc;
        out.namespaceDepth = node.namespaceDepth;
        out.arcNumber = node.arcNumber;
        out.mapSource = node.mapSource;
        out.mapTarget = node.mapTarget;
        out.rootIdentity = node.rootIdentity;
        out.inert = node.inert;
        out.direct = false;
        out.hasSpecs = !node.inert && hasSpecsAt(*node.stack, out.path);
        for (const auto& child : node.children) {
            if (auto extended = extend(child, name)) {
                out.children.push_back(std::move(*extended));
            }
        }
        if (!out.hasSpecs && out.children.empty() && node.arc != ArcKind::Root) {
            return std::nullopt;
        }
        return out;
    }

    static auto preorder(Node& node, std::vector<Node*>& out) -> void {
        out.push_back(&node);
        for (auto& child : node.children) {
            preorder(child, out);
        }
    }

    // The arcs authored at the prim's path, each under the node whose spec authors it. Nodes are visited in reverse pre-order, so adding
    // children to one never moves a node still to be visited.
    auto addDirectArcs(PrimIndex& index, const std::string& composedPath, bool loadPayloads) -> void {
        std::vector<Node*> nodes;
        preorder(index.root, nodes);
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
            Node* node = *it;
            if (!node->hasSpecs || node->inert) {
                continue;
            }
            addArcsAt(*node, index, composedPath, loadPayloads);
        }
    }

    // The references and payloads one node's layer stack authors at its path, as its children in strength order.
    auto addArcsAt(Node& at, PrimIndex& index, const std::string& composedPath, bool loadPayloads) -> void {
        Node* node = &at;
        int arcNumber = 0;
        for (const auto& placement : authoredArcs(*node->stack, node->path)) {
            arcNumber++;
            bool internal = placement.assetId.empty();
            ArcKind kind = placement.kind == PlacementKind::Payload ? ArcKind::Payload : ArcKind::Reference;
            if (kind == ArcKind::Payload) {
                index.payloadIds.push_back(internal ? node->stack->id : placement.assetId);
                if (!loadPayloads) {
                    continue;
                }
                index.payloadsLoaded = true;
            }
            const LayerStack* target = internal ? node->stack : stack(placement.assetId);
            if (kind == ArcKind::Payload) {
                if (target == nullptr && failed.contains(placement.assetId)) {
                    index.payloadsFailed = true;
                } else if (target == nullptr) {
                    index.payloadsPending = true;
                }
            }
            if (target == nullptr || target->layers.empty()) {
                continue;
            }
            std::string targetPath = placement.primPath;
            if (targetPath.empty()) {
                const auto& defaultPrim = target->layers.front()->pack.defaultPrim;
                if (defaultPrim.empty()) {
                    message(std::format("{}: {} @{}@ names no prim, and the file has no default prim", composedPath, kind == ArcKind::Payload ? "payload" : "reference", target->id));
                    continue;
                }
                targetPath = "/" + defaultPrim;
            }
            if (!hasSpecsAt(*target, targetPath)) {
                message(std::format("{}: {} target {} isn't in @{}@", composedPath, kind == ArcKind::Payload ? "payload" : "reference", targetPath, target->id));
                node->missed.emplace_back(target, targetPath);
                continue;
            }
            auto key = memoKey(*target, targetPath, loadPayloads);
            if (computing.contains(key)) {
                message(std::format("{}: arc cycle through @{}@<{}>", composedPath, target->id, targetPath));
                continue;
            }
            // The target's own variant sets are chosen over the whole index of the prim composed, as Pcp does: a selection where it
            // is referenced beats the target's own.
            Node arc = indexAt(*target, targetPath, loadPayloads, false);
            arc.arc = kind;
            arc.namespaceDepth = elementCount(node->path);
            arc.arcNumber = arcNumber;
            arc.mapSource = targetPath;
            arc.mapTarget = withoutVariants(node->path);
            arc.rootIdentity = internal;
            arc.direct = true;
            auto position = std::ranges::find_if(node->children, [&arc](const Node& sibling) { return strongerSibling(arc, sibling); });
            node->children.insert(position, std::move(arc));
        }
    }

    static auto
    memoKey(const LayerStack& stack, const std::string& path, bool loadPayloads) -> std::string {
        return std::format("{}\n{}\n{}", stack.id, path, loadPayloads ? 1 : 0);
    }

    // `session`: the prim is the stage's own or a level's outside any prototype, so the session's variant selections apply to it. USD
    // ignores session opinions below an instance.
    auto childIndex(const Node& parent, const std::string& name, const std::string& composedPath, bool loadPayloads, bool session, bool resolveVariants = true) -> PrimIndex {
        PrimIndex index;
        index.root = *extend(parent, name);
        addDirectArcs(index, composedPath, loadPayloads);
        if (resolveVariants) {
            addVariantArcs(index, composedPath, loadPayloads, session);
        }
        return index;
    }

    // A variant set's selection for the prim composed at `composedPath`: the session's when it applies and sets one, else the index's.
    auto selectionFor(const Node& root, const std::string& set, const std::string& composedPath, bool session) const -> std::string {
        if (session) {
            if (auto sets = sessionVariants.find(composedPath); sets != sessionVariants.end()) {
                if (auto variant = sets->second.find(set); variant != sets->second.end()) {
                    return variant->second;
                }
            }
        }
        return variantSelection(root, set);
    }

    // The variants a node's layer stack authors for a set at its path, strongest layer first, each once.
    static auto authoredVariants(const LayerStack& stack, const std::string& path, const std::string& set, std::vector<std::string>& out) -> void {
        for (const LayerData* layer : stack.layers) {
            auto it = layer->variantNames.find(path + "\n" + set);
            if (it == layer->variantNames.end()) {
                continue;
            }
            for (const auto& name : it->second) {
                if (std::ranges::find(out, name) == out.end()) {
                    out.push_back(name);
                }
            }
        }
    }

    // Whether the prim composed at `path` loads its payloads: in the stage's own content by the load rules (one prim's rule doesn't decide
    // its descendants'), elsewhere as its parent does (a prototype loads what its instance's rules give its descendants; a LOD level is
    // residency's).
    auto payloadsLoad(const ContentContext& context, const std::string& path, bool parentLoads) const -> bool {
        if (context.key.empty()) {
            return loadRules.loads(path);
        }
        return parentLoads;
    }

    static auto sessionApplies(const ContentContext& context) -> bool {
        return context.info == nullptr || context.info->sharedKey.empty();
    }

    // The variant sets a node's layer stack authors at its path (variantSetNames), strongest layer first, each once.
    static auto authoredVariantSets(const LayerStack& stack, const std::string& path) -> std::vector<std::string> {
        std::vector<std::string> out;
        for (const LayerData* layer : stack.layers) {
            const PackPrim* spec = layer->prim(path);
            if (spec == nullptr) {
                continue;
            }
            for (const auto& name : spec->variantSetNames) {
                if (std::ranges::find(out, name) == out.end()) {
                    out.push_back(name);
                }
            }
        }
        return out;
    }

    // A variant set's selection: the strongest `variants` opinion for it anywhere in the prim's index, as Pcp chooses it; empty for none.
    static auto variantSelection(const Node& root, const std::string& set) -> std::string {
        for (const auto& contribution : contributions(root)) {
            for (const LayerData* layer : contribution.node->stack->layers) {
                const PackPrim* spec = layer->prim(contribution.node->path);
                if (spec == nullptr) {
                    continue;
                }
                for (const auto& [name, variant] : spec->variantSelections) {
                    if (name == set) {
                        return variant;
                    }
                }
            }
        }
        return {};
    }

    static auto hasVariantArc(const Node& node, const std::string& set) -> bool {
        auto prefix = std::format("{}{{{}=", node.path, set);
        return std::ranges::any_of(node.children, [&prefix](const Node& child) { return child.arc == ArcKind::Variant && child.path.starts_with(prefix); });
    }

    // Every variant set authored at the prim, on any node of its index: its selected variant as a child of the node that authors the set,
    // before its references and payloads. A variant's own arcs come with it and may author more sets (nested, or in what a variant
    // references), so the index is scanned again until no variant is added.
    auto addVariantArcs(PrimIndex& index, const std::string& composedPath, bool loadPayloads, bool session) -> void {
        std::set<std::string> reported;
        bool added = true;
        while (added) {
            added = false;
            std::vector<Node*> nodes;
            preorder(index.root, nodes);
            for (Node* node : nodes) {
                if (!node->hasSpecs || node->inert) {
                    continue;
                }
                int setNumber = 0;
                for (const auto& set : authoredVariantSets(*node->stack, node->path)) {
                    setNumber++;
                    if (hasVariantArc(*node, set)) {
                        continue;
                    }
                    auto selection = selectionFor(index.root, set, composedPath, session);
                    if (selection.empty()) {
                        continue;
                    }
                    auto path = std::format("{}{{{}={}}}", node->path, set, selection);
                    if (!hasSpecsAt(*node->stack, path)) {
                        if (reported.insert(path).second) {
                            message(std::format("{}: variant set {} selects {}, which @{}@ doesn't author", composedPath, set, selection, node->stack->id));
                        }
                        continue;
                    }
                    Node variant;
                    variant.stack = node->stack;
                    variant.path = path;
                    variant.arc = ArcKind::Variant;
                    variant.namespaceDepth = elementCount(node->path);
                    variant.arcNumber = setNumber;
                    variant.mapSource = withoutVariants(node->path);
                    variant.mapTarget = variant.mapSource;
                    variant.rootIdentity = true;
                    variant.direct = true;
                    variant.hasSpecs = true;
                    addArcsAt(variant, index, composedPath, loadPayloads);
                    auto position = std::ranges::find_if(node->children, [&variant](const Node& sibling) { return strongerSibling(variant, sibling); });
                    node->children.insert(position, std::move(variant));
                    added = true;
                    break;
                }
                if (added) {
                    // Inserting moved nodes in that subtree: collect them again.
                    break;
                }
            }
        }
    }

    // A prim's index in a layer stack, as that stack composes it on its own: what an arc to it brings. Its ancestors' variants are
    // chosen there (the site above an arc's target isn't the referencing prim's); its own are left to the prim composed when
    // resolveVariants is false.
    auto indexAt(const LayerStack& stack, const std::string& path, bool loadPayloads, bool resolveVariants) -> Node {
        auto key = memoKey(stack, path, loadPayloads) + (resolveVariants ? "\nv" : "");
        if (auto it = indexMemo.find(key); it != indexMemo.end()) {
            if (it->second.gap) {
                markGap();
            }
            return it->second.node;
        }
        auto gapsBefore = gapEvents;
        auto computingKey = memoKey(stack, path, loadPayloads);
        computing.insert(computingKey);
        Node result;
        if (path == "/") {
            result.stack = &stack;
            result.path = "/";
            result.hasSpecs = true;
        } else {
            Node parent = indexAt(stack, parentPath(path), loadPayloads, true);
            result = std::move(childIndex(parent, lastElement(path), std::format("@{}@<{}>", stack.id, path), loadPayloads, false, resolveVariants).root);
        }
        computing.erase(computingKey);
        indexMemo[key] = Memo{.node = result, .gap = gapEvents != gapsBefore};
        return result;
    }

    // What a prototype keeps of an instance's index (Pcp_ChildNodeIsInstanceable): a node with specs in the subtree of an arc authored on the
    // instance, and everything below it. Every other node turns inert, its arcs kept for what they bring.
    static auto disableNonInstanceable(Node& node, bool directAbove) -> void {
        bool inDirectSubtree = directAbove || node.direct;
        if (inDirectSubtree && node.hasSpecs) {
            return;
        }
        node.inert = true;
        node.hasSpecs = false;
        for (auto& child : node.children) {
            disableNonInstanceable(child, inDirectSubtree);
        }
    }

    // The nodes a prototype keeps, as a key: instances with the same key share a prototype.
    static auto prototypeKey(const Node& node, bool loadPayloads) -> std::string {
        std::string key = loadPayloads ? "1" : "0";
        std::function<void(const Node&)> append = [&](const Node& n) {
            if (n.inert) {
                for (const auto& child : n.children) {
                    append(child);
                }
                return;
            }
            key += std::format("({} {} {}", (int) n.arc, n.stack->id, n.path);
            for (const auto& child : n.children) {
                append(child);
            }
            key += ")";
        };
        for (const auto& child : node.children) {
            append(child);
        }
        return key;
    }

    // Where resolution has reached: a content, and how its LOD roots find their levels.
    struct Reach {
        WorldContent* content = nullptr;
        ContentInfo* info = nullptr;
        std::string base;      // the composed path of the content's root
        std::string sharedKey; // the prototype it is in, or empty for the stage's own
        std::string ownerPath; // its root's path in that prototype
    };

    // The levels a LOD root loads: those the reader set (setResidentLevels), else the one it wants and its coarsest; in a prototype every
    // level its instances want, and their coarsest.
    auto loadedLevels(const Reach& at, const std::string& relative, uint32_t levelCount, uint32_t defaultIndex) -> std::set<uint32_t> {
        std::set<uint32_t> out;
        if (levelCount == 0) {
            return out;
        }
        uint32_t desired = std::min(defaultIndex, levelCount - 1);
        if (at.sharedKey.empty()) {
            auto path = primpath::join(at.base, relative);
            if (auto resident = residentLevels.find(path); resident != residentLevels.end() && !resident->second.empty()) {
                for (uint32_t level : resident->second) {
                    out.insert(std::min(level, levelCount - 1));
                }
                return out;
            }
            if (auto it = lodLevels.find(path); it != lodLevels.end()) {
                desired = std::min(it->second, levelCount - 1);
            }
        } else if (auto proto = prototypeLevels.find(at.sharedKey); proto != prototypeLevels.end()) {
            if (auto levels = proto->second.find(primpath::join(at.ownerPath, relative)); levels != proto->second.end()) {
                for (uint32_t level : levels->second) {
                    out.insert(std::min(level, levelCount - 1));
                }
            }
        }
        out.insert(desired);
        out.insert(levelCount - 1);
        return out;
    }

    static auto childNames(const Node& root) -> std::vector<std::string> {
        std::vector<std::string> names;
        std::unordered_set<std::string> seen;
        for (const auto& contribution : contributions(root)) {
            for (const LayerData* layer : contribution.node->stack->layers) {
                auto it = layer->childNames.find(contribution.node->path);
                if (it == layer->childNames.end()) {
                    continue;
                }
                for (const auto& name : it->second) {
                    if (seen.insert(name).second) {
                        names.push_back(name);
                    }
                }
            }
        }
        return names;
    }

    // A child of a LOD root that UsdLod counts as an item: its strongest specifier defines it (def, not over or class) and it is active;
    // with neither said here but payloads authored, its payload may define it, so it counts.
    static auto isLodItem(const PrimIndex& index) -> bool {
        auto contributing = contributions(index.root);
        auto specs = opinions(contributing);
        bool defined = false;
        bool abstract = false;
        int32_t active = -1;
        for (const auto& opinion : specs) {
            if (!defined && opinion.spec->specifier != PrimSpecifier::Over) {
                defined = true;
                abstract = opinion.spec->specifier == PrimSpecifier::Class;
            }
            if (active < 0) {
                active = opinion.spec->active;
            }
        }
        if (active == 0 || abstract) {
            return false;
        }
        return defined || !index.payloadIds.empty();
    }

    auto composeChildren(ContentContext& context, PrimId parent, const Node& parentRoot, const std::string& composedPath, bool loadPayloads) -> void {
        auto names = childNames(parentRoot);
        bool session = sessionApplies(context);
        if (!context.content->lodRoots.contains(parent)) {
            // A prim with payloads is part of this content, loaded with it, as USD loads it (a LOD level is the content that streams).
            for (const auto& name : names) {
                auto path = childPath(composedPath, name);
                bool loads = payloadsLoad(context, path, loadPayloads);
                composePrim(context, parent, name, childIndex(parentRoot, name, path, loads, session), path, loads);
            }
            return;
        }
        // A LOD root's levels are its children UsdLod counts as LOD items: defined, active and not abstract. (UsdLod also asks them to be
        // loaded; here loading a level is the engine's, so a level counts loaded or not, and one defined only by its payload counts.) The
        // root streams when a level has payloads: a level is then a stand-in prim, linked at resolution to the level's own content (the
        // level prim and everything under it, loaded or not), so which level loads never changes the content the root is in. Without
        // payloads its levels are a LOD group's, composed in place. Any other child is a prim of the root's content.
        auto rootIndex = std::make_shared<const Node>(parentRoot);
        auto& content = *context.content;
        std::vector<bool> items;
        bool streams = false;
        for (const auto& name : names) {
            auto path = childPath(composedPath, name);
            windows.emplace_back();
            auto probe = childIndex(parentRoot, name, path, false, session);
            auto probed = std::move(windows.back());
            windows.pop_back();
            window().gaps += probed.gaps;
            bool item = isLodItem(probe);
            items.push_back(item);
            if (item && !probe.payloadIds.empty()) {
                streams = true;
            }
        }
        std::vector<PrimId> levels;
        for (size_t i = 0; i < names.size(); i++) {
            const auto& name = names[i];
            auto path = childPath(composedPath, name);
            if (!items[i] || !streams) {
                windows.emplace_back();
                bool loads = payloadsLoad(context, path, loadPayloads);
                auto index = childIndex(parentRoot, name, path, loads, session);
                auto composed = std::move(windows.back());
                windows.pop_back();
                window().gaps += composed.gaps;
                window().messages.insert(window().messages.end(), composed.messages.begin(), composed.messages.end());
                auto id = (PrimId) content.prims.size();
                composePrim(context, parent, name, std::move(index), path, loads);
                if (items[i] && id < content.prims.size()) {
                    content.prims[id].lodItem = true;
                    levels.push_back(id);
                }
                continue;
            }
            auto id = (PrimId) content.prims.size();
            levels.push_back(id);
            Prim standIn;
            standIn.name = name;
            standIn.parent = parent;
            standIn.defined = true;
            standIn.lodItem = true;
            content.prims.push_back(std::move(standIn));
            content.prims[parent].children.push_back(id);
            content.byPath[relativePath(context, path)] = id;
            // A streaming level's payloads are residency's, not the load rules': in the stage's own content its root's rule doesn't bound it.
            bool parentLoads = context.key.empty() ? true : loadPayloads;
            context.info->slots[id] = LevelSlot{.rootIndex = rootIndex, .name = name, .composedPath = path, .parentLoads = parentLoads};
        }
        auto& root = content.lodRoots.at(parent);
        root.levels = std::move(levels);
        root.streams = streams;
        if (!root.levels.empty()) {
            root.defaultIndex = std::min(root.defaultIndex, (uint32_t) root.levels.size() - 1);
        }
        if (!streams) {
            root.loaded.clear();
            for (uint32_t level = 0; level < root.levels.size(); level++) {
                root.loaded.push_back(level);
            }
        }
    }

    auto pendingTarget(const ContentContext& context, PrimId id, const RelationshipOpinion& opinion) -> std::optional<PendingTarget> {
        if (opinion.relationship == nullptr || opinion.relationship->targets.empty()) {
            return std::nullopt;
        }
        return pendingTargetAt(context, id, opinion.relationship->targets[0], *opinion.contribution);
    }

    // Every target of a relationship, in authored order.
    auto pendingTargets(const ContentContext& context, PrimId id, const RelationshipOpinion& opinion) -> std::vector<PendingTarget> {
        std::vector<PendingTarget> targets;
        if (opinion.relationship == nullptr) {
            return targets;
        }
        for (const auto& path : opinion.relationship->targets) {
            if (auto target = pendingTargetAt(context, id, path, *opinion.contribution)) {
                targets.push_back(*target);
            }
        }
        return targets;
    }

    auto pendingTargetAt(const ContentContext& context, PrimId id, const std::string& authored, const Contribution& contribution) -> std::optional<PendingTarget> {
        auto mapped = mapToComposed(authored, contribution);
        if (!mapped) {
            return std::nullopt;
        }
        PendingTarget target;
        target.content = context.content;
        target.prim = id;
        if (context.key.empty() || primpath::isAtOrUnder(*mapped, context.base)) {
            target.path = relativePath(context, *mapped);
        } else {
            target.path = *mapped;
            target.outside = true;
        }
        return target;
    }

    auto composePrim(ContentContext& context, PrimId parent, const std::string& name, PrimIndex index, const std::string& composedPath, bool loadPayloads) -> void {
        if (!context.key.empty()) {
            noteSites(*context.info, index.root);
        }
        auto contributing = contributions(index.root);
        auto specs = opinions(contributing);

        Prim prim;
        prim.name = name;
        prim.parent = parent;
        // Strongest opinion first: the first one to add or delete a schema decides, and an explicit list ends it. One that does both adds.
        std::vector<std::string> apiSchemas;
        std::vector<std::string> deletedApiSchemas;
        bool apiSchemasDecided = false;
        int32_t active = -1;
        int32_t instanceable = -1;
        for (const auto& opinion : specs) {
            const PackPrim& spec = *opinion.spec;
            for (const auto& attribute : spec.attributes) {
                if (!attribute.name.starts_with("inputs:")) {
                    continue;
                }
                auto name = attribute.name.substr(7);
                if (std::ranges::none_of(prim.materialInputs, [&name](const auto& input) { return input.first == name; })) {
                    prim.materialInputs.emplace_back(name, valueText(attribute.value));
                }
            }
            if (!prim.defined && spec.specifier != PrimSpecifier::Over) {
                prim.defined = true;
                prim.abstract = spec.specifier == PrimSpecifier::Class;
            }
            if (prim.typeName.empty()) {
                prim.typeName = spec.typeName;
            }
            if (active < 0) {
                active = spec.active;
            }
            if (instanceable < 0) {
                instanceable = spec.instanceable;
            }
            if (!apiSchemasDecided) {
                for (const auto& schema : spec.apiSchemas) {
                    if (!std::ranges::contains(apiSchemas, schema) && !std::ranges::contains(deletedApiSchemas, schema)) {
                        apiSchemas.push_back(schema);
                    }
                }
                for (const auto& schema : spec.deletedApiSchemas) {
                    if (!std::ranges::contains(apiSchemas, schema)) {
                        deletedApiSchemas.push_back(schema);
                    }
                }
                apiSchemasDecided = spec.explicitApiSchemas;
            }
            if (prim.pointCount < 0 && spec.pointCount >= 0) {
                prim.pointCount = spec.pointCount;
            }
            if (prim.meshAsset.empty()) {
                prim.meshAsset = spec.meshAsset;
            }
            if (prim.materialAsset.empty()) {
                prim.materialAsset = spec.materialAsset;
            }
        }
        bool session = sessionApplies(context);
        for (const auto& contribution : contributing) {
            for (const auto& set : authoredVariantSets(*contribution.node->stack, contribution.node->path)) {
                auto state = std::ranges::find_if(prim.variantSets, [&set](const VariantSetState& existing) { return existing.set == set; });
                if (state == prim.variantSets.end()) {
                    VariantSetState added;
                    added.set = set;
                    added.selected = selectionFor(index.root, set, composedPath, session);
                    if (session) {
                        if (auto sets = sessionVariants.find(composedPath); sets != sessionVariants.end()) {
                            added.session = sets->second.contains(set);
                        }
                    }
                    prim.variantSets.push_back(std::move(added));
                    state = prim.variantSets.end() - 1;
                }
                authoredVariants(*contribution.node->stack, contribution.node->path, set, state->variants);
            }
        }
        prim.active = active != 0;
        std::vector<std::string> authoredInputs;
        if (prim.typeName != "Material") {
            // inputs:* on anything else (a light's) aren't a material's interface.
            for (const auto& [name, value] : prim.materialInputs) {
                authoredInputs.push_back(name);
            }
            prim.materialInputs.clear();
        }
        if (!pointBasedTypes.contains(prim.typeName)) {
            prim.pointCount = -1;
        } else if (prim.pointCount < 0) {
            prim.pointCount = 0;
        }

        auto attribute = [&specs](const std::string& attributeName) -> const PackValue* {
            return findAttribute(specs, attributeName);
        };
        prim.xformable = xformableTypes.contains(prim.typeName);
        if (prim.xformable) {
            if (const PackValue* order = attribute("xformOpOrder")) {
                prim.localTransform = evaluateXformOps(order->strings, attribute, prim.resetsXformStack);
            }
        }
        prim.invisible = token(attribute("visibility")) == "invisible";
        auto purpose = token(attribute("purpose"));
        if (purpose == "default") {
            prim.purpose = Purpose::Default;
        } else if (purpose == "render") {
            prim.purpose = Purpose::Render;
        } else if (purpose == "proxy") {
            prim.purpose = Purpose::Proxy;
        } else if (purpose == "guide") {
            prim.purpose = Purpose::Guide;
        }

        auto& content = *context.content;
        auto id = (PrimId) content.prims.size();
        auto binding = findRelationship(specs, "material:binding");
        if (auto target = pendingTarget(context, id, binding)) {
            prim.binding = MaterialBinding{.targetPath = target->path, .materialAsset = {}, .strongerThanDescendants = binding.relationship->bindMaterialAs == "strongerThanDescendants"};
            context.info->bindings.push_back(*target);
        }
        content.prims.push_back(std::move(prim));
        if (parent != noPrim) {
            content.prims[parent].children.push_back(id);
        }
        content.byPath[relativePath(context, composedPath)] = id;

        const auto& typeName = content.prims[id].typeName;
        if (auto light = lightTypes.find(typeName); light != lightTypes.end()) {
            Light l;
            l.shape = light->second;
            l.color = color(attribute("inputs:color"), l.color);
            // DistantLight's own fallback, in place of LightAPI's 1: about the sun's strength at the fallback angle once its size counts.
            l.intensity = (float) number(attribute("inputs:intensity"), l.shape == LightShape::Distant ? 50000.0 : 1.0);
            l.exposure = (float) number(attribute("inputs:exposure"), l.exposure);
            l.normalize = number(attribute("inputs:normalize"), 0.0) != 0.0;
            l.angle = (float) number(attribute("inputs:angle"), l.angle);
            l.radius = (float) number(attribute("inputs:radius"), l.radius);
            l.treatAsPoint = l.shape == LightShape::Sphere && number(attribute("treatAsPoint"), 0.0) != 0.0;
            l.shaped = std::ranges::find(apiSchemas, "ShapingAPI") != apiSchemas.end();
            for (const auto& input : authoredInputs) {
                l.shaped = l.shaped || input.starts_with("shaping:");
                if (ignoresLightInput(l.shape, input, attribute)) {
                    l.ignoredInputs.push_back("inputs:" + input);
                }
            }
            std::ranges::sort(l.ignoredInputs);
            l.shadowEnable = number(attribute("inputs:shadow:enable"), 1.0) != 0.0;
            l.shadowColor = color(attribute("inputs:shadow:color"), l.shadowColor);
            if (l.shape == LightShape::Dome) {
                l.texture = token(attribute("inputs:texture:file"));
                if (auto format = token(attribute("inputs:texture:format")); !format.empty()) {
                    l.textureFormat = format;
                }
                if (typeName == "DomeLight") {
                    l.poleAxis = "Y";
                } else if (auto pole = token(attribute("poleAxis")); !pole.empty()) {
                    l.poleAxis = pole;
                }
            }
            content.lights[id] = l;
        }
        if (typeName == "PointInstancer") {
            content.pointInstancers[id] = pointInstancer(composedPath, attribute);
            for (const auto& prototype : pendingTargets(context, id, findRelationship(specs, "prototypes"))) {
                window().prototypes.push_back(prototype);
            }
        }
        if (!index.payloadIds.empty()) {
            PayloadPlacement placement;
            placement.assetIds = index.payloadIds;
            placement.loaded = index.payloadsLoaded;
            placement.pending = index.payloadsPending;
            placement.failed = index.payloadsFailed;
            if (const PackValue* hint = attribute("extentsHint"); hint != nullptr && hint->numbers.size() >= 6) {
                const auto& n = hint->numbers;
                placement.extentsHint = std::array<glm::vec3, 2>{glm::vec3((float) n[0], (float) n[1], (float) n[2]), glm::vec3((float) n[3], (float) n[4], (float) n[5])};
            }
            content.payloads[id] = std::move(placement);
        }
        const PackValue* authoredExtent = attribute("extent");
        if (const PackValue* values = attribute("thresholds")) {
            auto& heuristic = heuristics[{&content, id}];
            heuristic.type = content.prims[id].typeName;
            heuristic.path = content.path(id);
            heuristic.domain = token(attribute("lod:domain"));
            heuristic.boundingVolumes = pendingTargets(context, id, findRelationship(specs, "boundingVolume"));
            for (double v : values->numbers) {
                heuristic.thresholds.push_back((float) v);
            }
            if (const PackValue* blends = attribute("blendThresholds")) {
                for (double v : blends->numbers) {
                    heuristic.blendThresholds.push_back((float) v);
                }
            }
            if (const PackValue* unloads = attribute("streaming:unloadThresholds")) {
                for (double v : unloads->numbers) {
                    heuristic.unloadThresholds.push_back((float) v);
                }
            }
            if (const PackValue* point = attribute("center"); point != nullptr && point->numbers.size() >= 3) {
                const auto& n = point->numbers;
                heuristic.center = glm::vec3((float) n[0], (float) n[1], (float) n[2]);
            }
            if (const PackValue* box = attribute("extent"); box != nullptr && box->numbers.size() >= 6) {
                const auto& n = box->numbers;
                heuristic.extent = std::array<glm::vec3, 2>{glm::vec3((float) n[0], (float) n[1], (float) n[2]), glm::vec3((float) n[3], (float) n[4], (float) n[5])};
            }
            if (token(attribute("projectionMethod")) == "projectedExtent") {
                heuristic.projection = LodProjection::Extent;
            }
        } else if (authoredExtent != nullptr && authoredExtent->numbers.size() >= 6) {
            // A boundable's extent, for a heuristic whose boundingVolume names it.
            const auto& n = authoredExtent->numbers;
            extents[{&content, id}] = std::array<glm::vec3, 2>{glm::vec3((float) n[0], (float) n[1], (float) n[2]), glm::vec3((float) n[3], (float) n[4], (float) n[5])};
        }
        bool isLodRoot = std::ranges::find(apiSchemas, "LODRootAPI") != apiSchemas.end();
        if (isLodRoot) {
            LodRoot root;
            root.defaultIndex = (uint32_t) std::max(0.0, number(attribute("lod:default:index"), 0.0));
            content.lodRoots[id] = std::move(root);
            for (const auto& heuristic : pendingTargets(context, id, findRelationship(specs, "lod:heuristics"))) {
                window().heuristics.push_back(heuristic);
            }
        }

        if (!content.prims[id].active) {
            return;
        }
        if (instanceable == 1) {
            // An instance only when a node is left for its prototype, as USD's Pcp_PrimIndexIsInstanceable.
            Node kept = index.root;
            disableNonInstanceable(kept, false);
            if (keepsAnyNode(kept)) {
                if (isLodRoot) {
                    message(std::format("{}: a LOD root that is an instance; its levels aren't selected", composedPath));
                }
                // Linked once complete: until then the instance has no children here, and this content isn't complete either.
                // What is inside the instance loads as the rules give its descendants: no rule of the session's applies inside it.
                bool interiorLoads = context.key.empty() ? loadRules.descendantsLoad(composedPath) : loadPayloads;
                auto used = prototype(kept, composedPath, interiorLoads);
                context.content->prims[id].prototype = used;
                if (used >= 0) {
                    context.info->prototypesUsed.push_back(used);
                }
                return;
            }
        }
        composeChildren(context, id, index.root, composedPath, loadPayloads);
    }

    static auto keepsAnyNode(const Node& node) -> bool {
        if (!node.inert) {
            return true;
        }
        return std::ranges::any_of(node.children, [](const Node& child) { return keepsAnyNode(child); });
    }

    // A content's composition is over: whether it had every pack it named, its messages, and its heuristics found in it.
    auto finishContent(const ContentContext& context) -> void {
        auto done = std::move(windows.back());
        windows.pop_back();
        context.info->complete = done.gaps == 0;
        context.info->messages = std::move(done.messages);
        if (context.info->complete) {
            stats.completed.push_back({.kind = context.content->kind, .path = context.base, .rounds = (uint32_t) (generation - context.info->firstGeneration + 1)});
        }
        resolveHeuristics(done.heuristics);
        resolvePrototypes(done.prototypes, context.info->messages);
    }

    // A root's heuristics, every lod:heuristics target found in its content, in authored order, each with its bounds resolved as UsdLod's
    // queries read them and why the engine doesn't read it when it doesn't. Which one measures the root is the reader's choice.
    auto resolveHeuristics(const std::vector<PendingTarget>& pending) -> void {
        PROFILE_ZONE_DETAIL("ResolveHeuristics", Scene);
        std::set<std::pair<const WorldContent*, PrimId>> cleared;
        for (const auto& target : pending) {
            auto& root = target.content->lodRoots.at(target.prim);
            if (cleared.insert({target.content, target.prim}).second) {
                root.heuristics.clear();
            }
            if (target.outside) {
                continue;
            }
            auto it = target.content->byPath.find(target.path);
            if (it == target.content->byPath.end()) {
                continue;
            }
            auto found = heuristics.find({target.content, it->second});
            if (found == heuristics.end()) {
                continue;
            }
            const auto& data = found->second;
            // A boundingVolume naming a boundable with a valid extent bounds the root, in the root's space as UsdLod's queries read it.
            std::optional<std::array<glm::vec3, 2>> volume;
            for (const auto& named : data.boundingVolumes) {
                if (named.outside) {
                    continue;
                }
                auto prim = named.content->byPath.find(named.path);
                if (prim == named.content->byPath.end()) {
                    continue;
                }
                auto extent = extents.find({named.content, prim->second});
                if (extent != extents.end() && validBox(extent->second)) {
                    volume = extent->second;
                    break;
                }
            }
            LodHeuristic heuristic{
                .type = data.type,
                .path = data.path,
                .domain = data.domain,
                .domainKind = data.domain == "imaging" ? LodDomain::Imaging : data.domain == "streaming" ? LodDomain::Streaming
                                                                                                         : LodDomain::Other,
                .thresholds = data.thresholds,
                .blendThresholds = data.blendThresholds,
                .unloadThresholds = data.unloadThresholds,
                .projection = data.projection,
            };
            bool ascending = std::ranges::is_sorted(data.thresholds);
            bool descending = std::ranges::is_sorted(data.thresholds, std::greater<float>());
            if (data.type == "LODDistanceHeuristic") {
                heuristic.kind = LodHeuristicKind::Distance;
                heuristic.center = data.center.value_or(glm::vec3(0.0f));
                heuristic.box = volume;
                if (!ascending) {
                    heuristic.unusable = "thresholds aren't ascending";
                } else if (!std::isfinite(heuristic.center.x) || !std::isfinite(heuristic.center.y) || !std::isfinite(heuristic.center.z)) {
                    heuristic.unusable = "its center isn't finite";
                }
            } else if (data.type == "LODScreenSizeHeuristic") {
                heuristic.kind = LodHeuristicKind::ScreenSize;
                heuristic.extent = volume.value_or(data.extent.value_or(heuristic.extent));
                if (!descending) {
                    heuristic.unusable = "thresholds aren't descending";
                } else if (!validBox(heuristic.extent)) {
                    heuristic.unusable = "its extent is empty or not finite";
                }
            } else {
                heuristic.unusable = std::format("{} isn't a heuristic the engine reads", data.type);
            }
            if (heuristic.unusable.empty() && heuristic.domainKind == LodDomain::Other) {
                if (data.domain == "physics") {
                    heuristic.unusable = "its domain is 'physics', not read: the engine has no physics";
                } else if (data.domain == "audio") {
                    heuristic.unusable = "its domain is 'audio', not read: the engine has no audio";
                } else {
                    heuristic.unusable = std::format("its domain is '{}', which the engine doesn't read (imaging, streaming)", data.domain);
                }
            }
            if (heuristic.unusable.empty() && heuristic.domainKind == LodDomain::Streaming && !data.unloadThresholds.empty()) {
                bool distance = heuristic.kind == LodHeuristicKind::Distance;
                if (data.unloadThresholds.size() != data.thresholds.size()) {
                    heuristic.unusable = std::format("its {} unload thresholds don't match its {} load thresholds", data.unloadThresholds.size(), data.thresholds.size());
                } else if (!(distance ? std::ranges::is_sorted(data.unloadThresholds) : std::ranges::is_sorted(data.unloadThresholds, std::greater<float>()))) {
                    heuristic.unusable = std::format("unload thresholds aren't {}", distance ? "ascending" : "descending");
                } else {
                    for (size_t k = 0; k < data.thresholds.size(); k++) {
                        bool coarserSide = distance ? data.unloadThresholds[k] >= data.thresholds[k] : data.unloadThresholds[k] <= data.thresholds[k];
                        if (!coarserSide) {
                            heuristic.unusable = std::format("unload threshold {} ({:g}) is before its load threshold ({:g})", k, data.unloadThresholds[k], data.thresholds[k]);
                            break;
                        }
                    }
                }
            }
            if (heuristic.unusable.empty() && data.thresholds.empty()) {
                heuristic.unusable = "it has no thresholds";
            }
            root.heuristics.push_back(std::move(heuristic));
        }
    }

    // An instancer's prototypes, once its content is composed: each target in order, noPrim for one not in the content.
    auto resolvePrototypes(const std::vector<PendingTarget>& pending, std::vector<std::string>& messagesOut) -> void {
        PROFILE_ZONE_DETAIL("ResolvePrototypes", Scene);
        for (const auto& target : pending) {
            auto& data = target.content->pointInstancers.at(target.prim);
            auto found = target.outside ? target.content->byPath.end() : target.content->byPath.find(target.path);
            if (found == target.content->byPath.end()) {
                messagesOut.push_back(std::format("{}: a PointInstancer's prototype {} isn't in its content; its points aren't drawn", target.content->path(target.prim), target.path));
                data.prototypes.push_back(noPrim);
                continue;
            }
            data.prototypes.push_back(found->second);
            // Every point draws a prototype's streaming LOD roots at their default level (a level per point isn't loaded): said once per
            // instancer. A LOD-group root's level is the renderer's, per point.
            for (const auto& [rootId, root] : target.content->lodRoots) {
                if (!root.streams) {
                    continue;
                }
                bool under = false;
                for (PrimId at = rootId; at != noPrim && !under; at = target.content->prims[at].parent) {
                    under = at == found->second;
                }
                if (under) {
                    messagesOut.push_back(std::format("{}: a PointInstancer's prototype {} has a LOD root ({}); every point draws its default level",
                                                      target.content->path(target.prim),
                                                      target.path,
                                                      target.content->path(rootId)));
                    break;
                }
            }
        }
    }

    // A PointInstancer's points from its composed arrays, as UsdGeomPointInstancer::ComputeInstanceTransformsAtTime computes them without
    // the prototype's own transform: translate * rotate * scale. Arrays whose length isn't protoIndices' make no points, with a message.
    auto pointInstancer(const std::string& composedPath, const std::function<const PackValue*(const std::string&)>& attribute) -> PointInstancerData {
        PointInstancerData data;
        const PackValue* indices = attribute("protoIndices");
        if (indices == nullptr || indices->numbers.empty()) {
            return data;
        }
        auto count = indices->numbers.size();
        const PackValue* positions = attribute("positions");
        const PackValue* orientations = attribute("orientations");
        if (orientations == nullptr) {
            orientations = attribute("orientationsf");
        }
        const PackValue* scales = attribute("scales");
        const PackValue* ids = attribute("ids");
        auto matches = [count](const PackValue* value, size_t components) {
            return value == nullptr || value->numbers.size() == count * components;
        };
        if (positions == nullptr || !matches(positions, 3) || !matches(orientations, 4) || !matches(scales, 3) || !matches(ids, 1)) {
            message(std::format("{}: a PointInstancer whose positions, orientations, scales or ids don't match its {} protoIndices; it has no points", composedPath, count));
            return data;
        }
        data.protoIndices.reserve(count);
        data.transforms.reserve(count);
        for (size_t i = 0; i < count; i++) {
            data.protoIndices.push_back((uint32_t) std::max(0.0, indices->numbers[i]));
            const auto& p = positions->numbers;
            glm::dmat4 transform = glm::translate(glm::dmat4(1.0), glm::dvec3(p[i * 3], p[i * 3 + 1], p[i * 3 + 2]));
            if (orientations != nullptr) {
                const auto& q = orientations->numbers;
                // As USD's GfMatrix4d::SetRotate: the quaternion as authored, not normalized (a half-precision one isn't quite unit).
                auto rotation = glm::dquat(q[i * 4], q[i * 4 + 1], q[i * 4 + 2], q[i * 4 + 3]);
                transform = transform * glm::mat4_cast(rotation);
            }
            if (scales != nullptr) {
                const auto& s = scales->numbers;
                transform = glm::scale(transform, glm::dvec3(s[i * 3], s[i * 3 + 1], s[i * 3 + 2]));
            }
            data.transforms.push_back(transform);
        }
        if (ids != nullptr) {
            for (double id : ids->numbers) {
                data.ids.push_back((int64_t) id);
            }
        }
        data.visible.assign(count, 1);
        if (const PackValue* invisible = attribute("invisibleIds"); invisible != nullptr && !invisible->numbers.empty()) {
            std::unordered_set<int64_t> hidden;
            for (double id : invisible->numbers) {
                hidden.insert((int64_t) id);
            }
            for (size_t i = 0; i < count; i++) {
                auto id = data.ids.empty() ? (int64_t) i : data.ids[i];
                if (hidden.contains(id)) {
                    data.visible[i] = 0;
                }
            }
        }
        return data;
    }

    // Finite, not empty (min at most max on every axis), and not the "empty" box some tools author (FLT_MAX to -FLT_MAX, or near it).
    static auto validBox(const std::array<glm::vec3, 2>& box) -> bool {
        for (int axis = 0; axis < 3; axis++) {
            if (!std::isfinite(box[0][axis]) || !std::isfinite(box[1][axis]) || box[0][axis] > box[1][axis] || box[1][axis] - box[0][axis] > 1e30f) {
                return false;
            }
        }
        return true;
    }

    // The prototype of an instance's kept nodes: found by their key and reused, or composed now (again, in place, when the last time
    // missed packs).
    // The prototype of an instance's kept nodes, by their key: its index once it is complete (composed now, again in place when the last
    // time missed packs), or -1 with a gap in the content composing the instance, which is then incomplete and composed again.
    auto prototype(const Node& kept, const std::string& composedPath, bool loadPayloads) -> int32_t {
        auto key = prototypeKey(kept, loadPayloads);
        int32_t id = -1;
        if (auto it = prototypeByKey.find(key); it != prototypeByKey.end()) {
            id = it->second;
            const auto& info = contentInfo[(size_t) id];
            if (info.complete && !info.released) {
                return id;
            }
            if (info.generation == generation) {
                markGap();
                return -1;
            }
        } else {
            id = (int32_t) world.contents.size();
            prototypeByKey[key] = id;
            world.contents.emplace_back();
            contentInfo.emplace_back();
        }
        composePrototype(id, std::make_shared<const Node>(kept), key, composedPath, loadPayloads);
        if (!contentInfo[(size_t) id].complete) {
            markGap();
            return -1;
        }
        return id;
    }

    // When a content composed now was first composed: an incomplete one composed again keeps its first compose; a new or released one starts now.
    auto firstGenerationOf(const ContentInfo& info) const -> uint64_t {
        if (info.generation == 0 || info.complete || info.released) {
            return generation;
        }
        return info.firstGeneration;
    }

    auto composePrototype(int32_t id, std::shared_ptr<const Node> kept, const std::string& key, const std::string& composedPath, bool loadPayloads) -> void {
        PROFILE_ZONE_DETAIL("ComposePrototype", Scene);
        auto& content = world.contents[(size_t) id];
        auto& info = contentInfo[(size_t) id];
        auto first = firstGenerationOf(info);
        content = WorldContent();
        content.kind = ContentKind::Prototype;
        info = ContentInfo{.key = key, .base = composedPath, .sharedKey = key, .ownerPath = "/", .generation = generation, .firstGeneration = first, .index = kept, .loads = loadPayloads};
        content.sourcePath = composedPath;
        content.version = ++versions;
        Prim root;
        root.defined = true;
        content.prims.push_back(root);
        content.byPath["/"] = 0;
        ContentContext context{.content = &content, .base = composedPath, .key = key, .info = &info};
        windows.emplace_back();
        // Its root's children are read at the kept nodes' sites.
        noteSites(info, *kept);
        composeChildren(context, 0, *kept, composedPath, loadPayloads);
        finishContent(context);
        stats.prototypesComposed++;
    }

    // A content's key from its index: every node's arc, site and namespace mapping, root included.
    static auto nodeKey(const Node& node) -> std::string {
        std::string key;
        std::function<void(const Node&)> append = [&](const Node& n) {
            key += std::format("({} {} {} {} {} {}", (int) n.arc, n.stack != nullptr ? n.stack->id : std::string(), n.path, n.mapSource, n.mapTarget, n.inert ? 1 : 0);
            for (const auto& child : n.children) {
                append(child);
            }
            key += ")";
        };
        append(node);
        return key;
    }

    // The content of a LOD level, loaded or not: the level prim (its prim 0) and everything under it. Reused by its key, composed now
    // (again, in place, when the last time missed packs); its index once complete, else -1 (the stand-in links to nothing yet).
    auto linkedContent(LevelSlot& slot, bool loads, const Reach& at, const std::string& ownerPath) -> int32_t {
        auto& linked = slot.linked[loads ? 1 : 0];
        if (linked >= 0 && !contentInfo[(size_t) linked].released) {
            return linked;
        }
        // A level not composed yet: composed here, one zone per level.
        PROFILE_ZONE_DETAIL("ComposeLevel", Scene);
        // The level's own window: what its index misses is the level's gap, not its root's.
        windows.emplace_back();
        PrimIndex index;
        {
            PROFILE_ZONE_DETAIL("LevelIndex", Scene);
            index = childIndex(*slot.rootIndex, slot.name, slot.composedPath, loads, at.sharedKey.empty());
        }
        auto key = std::format("{}{}", loads ? "1" : "0", nodeKey(index.root));
        int32_t id = -1;
        if (auto it = levelByKey.find(key); it != levelByKey.end()) {
            id = it->second;
            const auto& info = contentInfo[(size_t) id];
            if ((info.complete && !info.released) || info.generation == generation) {
                windows.pop_back();
                if (info.complete && !info.released) {
                    linked = id;
                    return id;
                }
                return -1;
            }
        } else {
            id = (int32_t) world.contents.size();
            levelByKey[key] = id;
            world.contents.emplace_back();
            contentInfo.emplace_back();
        }
        auto& content = world.contents[(size_t) id];
        auto& info = contentInfo[(size_t) id];
        auto first = firstGenerationOf(info);
        content = WorldContent();
        content.kind = ContentKind::Level;
        info = ContentInfo{.key = key, .base = slot.composedPath, .sharedKey = at.sharedKey, .ownerPath = ownerPath, .generation = generation, .firstGeneration = first, .loads = loads};
        content.sourcePath = slot.composedPath;
        content.version = ++versions;
        ContentContext context{.content = &content, .base = slot.composedPath, .key = key, .info = &info};
        {
            PROFILE_ZONE_DETAIL("ComposeLevelPrims", Scene);
            composePrim(context, noPrim, slot.name, std::move(index), slot.composedPath, loads);
            PROFILE_ZONE_VALUE(content.prims.size());
        }
        if (!content.prims.empty()) {
            content.prims[0].lodItem = true;
        }
        {
            PROFILE_ZONE_DETAIL("FinishLevel", Scene);
            finishContent(context);
        }
        stats.levelsComposed++;
        if (!info.complete) {
            return -1;
        }
        linked = id;
        return id;
    }

    // From the stage down: every LOD root's loaded levels linked to their contents, and every content reached composed when it isn't
    // complete. What a compose draws is what this reaches.
    auto resolve() -> void {
        PROFILE_ZONE_DETAIL("Resolve", Scene);
        reached.clear();
        std::vector<Reach> pending = {Reach{.content = &world.stage, .info = &stageInfo, .base = "/", .sharedKey = {}, .ownerPath = "/"}};
        std::unordered_set<const WorldContent*> seen;
        while (!pending.empty()) {
            auto at = pending.back();
            pending.pop_back();
            if (!seen.insert(at.content).second) {
                continue;
            }
            reached.push_back(at.info);
            // A content with LOD roots: its roots' loaded levels and linked contents, one zone per content (the value: its roots).
            static const uint32_t contentLocation = profile::registerSourceLocation("ResolveContent", profile::Group::Scene, profile::Level::Detail);
            profile::ScopedZone contentZone(contentLocation, !at.content->lodRoots.empty());
            if (!at.content->lodRoots.empty()) {
                PROFILE_ZONE_VALUE(at.content->lodRoots.size());
            }
            for (int32_t id : at.info->prototypesUsed) {
                auto& info = contentInfo[(size_t) id];
                pending.push_back(Reach{.content = &world.contents[(size_t) id], .info = &info, .base = info.base, .sharedKey = info.key, .ownerPath = "/"});
            }
            for (auto& [id, root] : at.content->lodRoots) {
                if (!root.streams) {
                    // Every LOD-group level is in the content already.
                    continue;
                }
                auto relative = at.content->path(id);
                auto levels = loadedLevels(at, relative, (uint32_t) root.levels.size(), root.defaultIndex);
                root.loaded.assign(levels.begin(), levels.end());
                for (uint32_t i = 0; i < root.levels.size(); i++) {
                    auto standIn = root.levels[i];
                    auto slot = at.info->slots.find(standIn);
                    if (slot == at.info->slots.end()) {
                        continue;
                    }
                    bool loads = slot->second.parentLoads && levels.contains(i);
                    auto levelRelative = at.content->path(standIn);
                    auto ownerPath = primpath::join(at.ownerPath, levelRelative);
                    auto linked = linkedContent(slot->second, loads, at, ownerPath);
                    at.content->prims[standIn].linkedContent = linked;
                    if (linked < 0) {
                        at.content->payloads.erase(standIn);
                        continue;
                    }
                    auto& level = world.contents[(size_t) linked];
                    if (auto payload = level.payloads.find(0); payload != level.payloads.end()) {
                        at.content->payloads[standIn] = payload->second;
                    } else {
                        at.content->payloads.erase(standIn);
                    }
                    pending.push_back(Reach{.content = &level, .info = &contentInfo[(size_t) linked], .base = primpath::join(at.base, levelRelative), .sharedKey = at.sharedKey, .ownerPath = ownerPath});
                }
            }
        }
        // The contents reached; those without LOD roots have no zone of their own, their walk is Resolve's own time.
        PROFILE_ZONE_VALUE(reached.size());
    }

    // Every reached content's material bindings, in it or anywhere in the World, and the messages of what was reached.
    auto finishCompose() -> void {
        PROFILE_ZONE_DETAIL("FinishCompose", Scene);
        {
            PROFILE_ZONE_DETAIL("GatherMessages", Scene);
            messages = stageMessages;
            for (const auto* info : reached) {
                if (info != &stageInfo) {
                    messages.insert(messages.end(), info->messages.begin(), info->messages.end());
                }
            }
        }
        static const uint32_t bindingsLocation = profile::registerSourceLocation("ResolveBindings", profile::Group::Scene, profile::Level::Detail);
        profile::beginZone(bindingsLocation);
        size_t bindings = 0;
        for (auto* info : reached) {
            bindings += info->bindings.size();
            for (const auto& pending : info->bindings) {
                const WorldContent* lookIn = pending.content;
                std::optional<PrimId> found;
                if (!pending.outside) {
                    if (auto it = pending.content->byPath.find(pending.path); it != pending.content->byPath.end()) {
                        found = it->second;
                    } else if (info->sharedKey.empty()) {
                        if (auto located = locate(primpath::join(info->base, pending.path))) {
                            lookIn = located->content;
                            found = located->id;
                        }
                    }
                } else if (auto located = locateOutside(*info, pending.path)) {
                    lookIn = located->content;
                    found = located->id;
                }
                if (!found) {
                    messages.push_back(std::format("{}{}: material binding names {}, which isn't there", pending.content->sourcePath == "/" ? "" : pending.content->sourcePath + " ", pending.content->path(pending.prim), pending.path));
                    continue;
                }
                pending.content->prims[pending.prim].binding->materialAsset = materialInstanceKey(lookIn->prims[*found]);
            }
        }
        profile::zoneValue(bindings);
        profile::endZone();
        PROFILE_ZONE_DETAIL("CountHeld", Scene);
        PROFILE_ZONE_VALUE(world.contents.size());
        // Held: composed and not released (a released content keeps its index, empty).
        auto held = [this](ContentKind kind) {
            uint32_t count = 0;
            for (size_t i = 0; i < world.contents.size(); i++) {
                if (world.contents[i].kind == kind && !contentInfo[i].released) {
                    count++;
                }
            }
            return count;
        };
        stats.prototypesHeld = held(ContentKind::Prototype);
        stats.levelsHeld = held(ContentKind::Level);
        stats.contentsReached = (uint32_t) reached.size();
    }

    // Empties a kept content in place (its index stays its own, a new version), to be composed again when reached: a level by resolve(),
    // which links every level each compose, a prototype by the content composing an instance of it.
    auto release(size_t i) -> void {
        auto& info = contentInfo[i];
        auto& content = world.contents[i];
        auto kind = content.kind;
        content = WorldContent();
        content.kind = kind;
        content.version = ++versions;
        info.complete = false;
        info.released = true;
        info.slots.clear();
        info.prototypesUsed.clear();
        info.bindings.clear();
        info.messages.clear();
        info.sites.clear();
    }

    // A site a content read, where one it read already doesn't cover it.
    static auto noteSite(ContentInfo& info, const LayerStack& stack, const std::string& path) -> void {
        auto& prefixes = info.sites[stack.id];
        bool covered = std::ranges::any_of(prefixes, [&path](const std::string& prefix) { return siteCovers(prefix, path); });
        if (!covered) {
            prefixes.push_back(path);
        }
    }

    // A node's site, the sites its arcs found empty, and those of the nodes under it, where they aren't covered already; inert nodes (an instance's opinions its prototype
    // doesn't keep) add none.
    static auto noteSites(ContentInfo& info, const Node& node) -> void {
        if (!node.inert && node.stack != nullptr) {
            noteSite(info, *node.stack, node.path);
            for (const auto& [stack, path] : node.missed) {
                noteSite(info, *stack, path);
            }
        }
        for (const auto& child : node.children) {
            noteSites(info, child);
        }
    }

    // A layer pack held arrived changed at these paths (sorted): the kept contents that read the layer at or above one of them are released,
    // and the contents using a released prototype, which only they compose again. Returns how many were released.
    auto invalidate(const std::string& assetId, const std::vector<std::string>& changed) -> uint32_t {
        PROFILE_ZONE_DETAIL("Invalidate", Scene);
        if (changed.empty()) {
            return 0;
        }
        std::unordered_set<std::string> stacksWith;
        for (const auto& [id, built] : stacks) {
            if (built != nullptr && std::ranges::any_of(built->layers, [&assetId](const LayerData* layer) { return layer->id == assetId; })) {
                stacksWith.insert(id);
            }
        }
        auto reaches = [&changed](const std::string& prefix) {
            for (auto it = std::ranges::lower_bound(changed, prefix); it != changed.end() && it->starts_with(prefix); ++it) {
                if (siteCovers(prefix, *it)) {
                    return true;
                }
            }
            return false;
        };
        std::vector<bool> marked(contentInfo.size(), false);
        for (size_t i = 0; i < contentInfo.size(); i++) {
            const auto& info = contentInfo[i];
            if (info.released) {
                continue;
            }
            for (const auto& [stackId, prefixes] : info.sites) {
                if (stacksWith.contains(stackId) && std::ranges::any_of(prefixes, reaches)) {
                    marked[i] = true;
                    break;
                }
            }
        }
        bool grew = true;
        while (grew) {
            grew = false;
            for (size_t i = 0; i < contentInfo.size(); i++) {
                if (marked[i] || contentInfo[i].released) {
                    continue;
                }
                if (std::ranges::any_of(contentInfo[i].prototypesUsed, [&marked](int32_t id) { return marked[(size_t) id]; })) {
                    marked[i] = true;
                    grew = true;
                }
            }
        }
        uint32_t released = 0;
        for (size_t i = 0; i < contentInfo.size(); i++) {
            if (marked[i]) {
                release(i);
                released++;
            }
        }
        return released;
    }

    // Forgets every kept prototype and level content: the next compose composes them again.
    auto dropKept() -> void {
        prototypeByKey.clear();
        levelByKey.clear();
        contentInfo.clear();
        world.contents.clear();
    }

    // What of the session's opinions the last compose couldn't apply, after its other messages.
    auto addSessionMessages() -> void {
        for (const auto& [path, sets] : sessionVariants) {
            auto located = locate(path);
            if (!located) {
                messages.push_back(std::format("{}: a session variant selection names a prim that isn't composed", path));
                continue;
            }
            if (!located->sharedKey.empty()) {
                messages.push_back(std::format("{}: a session variant selection below an instance; USD ignores session opinions there", path));
                continue;
            }
            const auto& prim = located->content->prims[located->id];
            for (const auto& [set, variant] : sets) {
                auto state = std::ranges::find_if(prim.variantSets, [&set](const VariantSetState& existing) { return existing.set == set; });
                if (state == prim.variantSets.end()) {
                    messages.push_back(std::format("{}: a session variant selection for {}, a set the prim doesn't have", path, set));
                } else if (std::ranges::find(state->variants, variant) == state->variants.end()) {
                    messages.push_back(std::format("{}: a session variant selection of {} for {}, a variant the set doesn't author", path, variant, set));
                }
            }
        }
        for (const auto& [path, rule] : loadRules.rules) {
            auto located = locate(path);
            if (!located) {
                continue;
            }
            if (located->content->kind == ContentKind::Level) {
                messages.push_back(std::format("{}: a load rule inside a LOD level; the level's payloads are residency's, the rule is ignored", path));
            } else if (!located->sharedKey.empty() && located->pathInOwner != "/") {
                messages.push_back(std::format("{}: a load rule below an instance; the instance's rules decide inside it, the rule is ignored", path));
            }
        }
    }

    struct Located {
        WorldContent* content = nullptr;
        PrimId id = 0;
        std::string sharedKey;   // the prototype it is in; empty for the stage's own
        std::string pathInOwner; // its path in that prototype
    };

    // Where a binding outside its content points. A level in a prototype names the prototype's prims at the path of the instance the
    // prototype was composed for, which isn't linked while its own content composes: those are looked up in the prototype.
    auto locateOutside(const ContentInfo& info, const std::string& path) -> std::optional<Located> {
        if (!info.sharedKey.empty()) {
            if (auto it = prototypeByKey.find(info.sharedKey); it != prototypeByKey.end()) {
                auto& prototype = world.contents[(size_t) it->second];
                const auto& base = contentInfo[(size_t) it->second].base;
                if (primpath::isAtOrUnder(path, base)) {
                    auto inPrototype = path == base ? std::string("/") : path.substr(base.size());
                    return locate(inPrototype, Located{.content = &prototype, .id = 0, .sharedKey = info.sharedKey, .pathInOwner = "/"});
                }
            }
        }
        return locate(path);
    }

    // The content and prim at a full path, stepping into prototypes at instances and into level contents at levels; from the stage, or
    // from a prototype's root with a path in it.
    auto locate(const std::string& path, std::optional<Located> from = std::nullopt) -> std::optional<Located> {
        Located at = from.value_or(Located{.content = &world.stage, .id = 0, .sharedKey = {}, .pathInOwner = "/"});
        if (path == "/") {
            return at;
        }
        size_t start = 1;
        while (true) {
            auto end = path.find('/', start);
            auto name = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (auto proto = at.content->prims[at.id].prototype; proto >= 0) {
                at.content = &world.contents[(size_t) proto];
                at.id = 0;
                at.sharedKey = contentInfo[(size_t) proto].key;
                at.pathInOwner = "/";
            }
            const auto& children = at.content->prims[at.id].children;
            auto child = std::ranges::find_if(children, [&](PrimId c) { return at.content->prims[c].name == name; });
            if (child == children.end()) {
                return std::nullopt;
            }
            at.id = *child;
            at.pathInOwner = childPath(at.pathInOwner, name);
            if (auto level = at.content->prims[at.id].linkedContent; level >= 0) {
                at.content = &world.contents[(size_t) level];
                at.id = 0;
            }
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
        return at;
    }

    // Levels desired or kept on roots inside prototypes, for the next resolution; true when they add a level a prototype doesn't load yet.
    auto updatePrototypeLevels() -> bool {
        PROFILE_ZONE_DETAIL("UpdatePrototypeLevels", Scene);
        bool changed = false;
        auto add = [&](const std::string& path, uint32_t level) {
            auto located = locate(path);
            if (!located || located->sharedKey.empty()) {
                return;
            }
            if (prototypeLevels[located->sharedKey][located->pathInOwner].insert(level).second) {
                changed = true;
            }
        };
        for (const auto& [path, level] : lodLevels) {
            add(path, level);
        }
        for (const auto& [path, levels] : residentLevels) {
            for (uint32_t level : levels) {
                add(path, level);
            }
        }
        return changed;
    }

    // Kept contents the last resolution didn't reach are let go at once: emptied in place (their index stays theirs, a new version), to be
    // composed again if reached. What is being composed (incomplete, composed this round) and the prototypes it uses yet are held too, so
    // a level that waits for packs doesn't compose its prototypes again every round. The stage's are never kept, so never let go.
    auto releaseUnreached() -> void {
        PROFILE_ZONE_DETAIL("ReleaseUnreached", Scene);
        static const uint32_t markLocation = profile::registerSourceLocation("MarkHeld", profile::Group::Scene, profile::Level::Detail);
        profile::beginZone(markLocation);
        std::unordered_set<const ContentInfo*> held(reached.begin(), reached.end());
        std::vector<const ContentInfo*> pending(reached.begin(), reached.end());
        for (const auto& info : contentInfo) {
            if (!info.complete && !info.released && info.generation == generation && held.insert(&info).second) {
                pending.push_back(&info);
            }
        }
        while (!pending.empty()) {
            const auto* info = pending.back();
            pending.pop_back();
            for (int32_t id : info->prototypesUsed) {
                const auto* used = &contentInfo[(size_t) id];
                if (held.insert(used).second) {
                    pending.push_back(used);
                }
            }
        }
        profile::zoneValue(held.size());
        profile::endZone();
        PROFILE_ZONE_DETAIL("ReleaseContents", Scene);
        auto releasedBefore = stats.released;
        for (size_t i = 0; i < contentInfo.size(); i++) {
            auto& info = contentInfo[i];
            if (held.contains(&info) || info.released) {
                continue;
            }
            release(i);
            stats.released++;
        }
        PROFILE_ZONE_VALUE(stats.released - releasedBefore);
    }

    auto composeOnce() -> void {
        PROFILE_ZONE_DETAIL("ComposeOnce", Scene);
        generation++;
        missing.clear();
        // Stacks that missed a sublayer (or all, after a pack changed) are rebuilt in place; a root layer that wasn't held is asked for again.
        std::erase_if(stacks, [](const auto& entry) { return entry.second == nullptr; });
        for (auto& [id, built] : stacks) {
            if (built->complete && !stacksDirty) {
                continue;
            }
            built->layers.clear();
            built->complete = true;
            std::vector<std::string> visiting;
            appendLayers(id, *built, visiting);
        }
        stacksDirty = false;
        indexMemo.clear();
        computing.clear();
        heuristics.clear();
        extents.clear();
        windows.clear();
        stageMessages.clear();
        // The stage is composed again every time; prototypes and level contents are kept, and their indices with them.
        auto kept = std::move(world.contents);
        world = World();
        world.contents = std::move(kept);
        world.lodLevels = lodLevels;
        world.sessionVariants = sessionVariants;
        world.loadRules = loadRules;
        world.stage.sourcePath = "/";
        world.stage.version = ++versions;
        Prim root;
        root.defined = true;
        world.stage.prims.push_back(root);
        world.stage.byPath["/"] = 0;
        stageInfo = ContentInfo{.key = {}, .base = "/", .sharedKey = {}, .ownerPath = "/", .generation = generation};

        auto stageStart = std::chrono::steady_clock::now();
        windows.emplace_back();
        const LayerStack* rootStack = stack(rootId);
        if (rootStack != nullptr) {
            for (const LayerData* layer : rootStack->layers) {
                world.layerStack.push_back(layer->id);
            }
            const auto& rootPack = rootStack->layers.front()->pack;
            if (!rootPack.upAxis.empty()) {
                world.upAxis = rootPack.upAxis;
            }
            if (rootPack.metersPerUnit > 0.0) {
                world.metersPerUnit = rootPack.metersPerUnit;
            }
            Node pseudoRoot;
            pseudoRoot.stack = rootStack;
            pseudoRoot.path = "/";
            pseudoRoot.hasSpecs = true;
            ContentContext context{.content = &world.stage, .base = "/", .key = {}, .info = &stageInfo};
            composeChildren(context, 0, pseudoRoot, "/", true);
        }
        stats.stageMs += msSince(stageStart);
        auto stageWindow = std::move(windows.back());
        windows.pop_back();
        stageMessages = std::move(stageWindow.messages);
        resolveHeuristics(stageWindow.heuristics);
        resolvePrototypes(stageWindow.prototypes, stageMessages);
        if (rootStack == nullptr) {
            reached.clear();
            finishCompose();
            return;
        }
        auto resolveStart = std::chrono::steady_clock::now();
        resolve();
        stats.resolveMs += msSince(resolveStart);
        auto finishStart = std::chrono::steady_clock::now();
        finishCompose();
        stats.finishMs += msSince(finishStart);
    }
};

WorldComposer::WorldComposer(std::string rootAssetId)
    : m_impl(std::make_unique<Impl>()) {
    m_impl->rootId = std::move(rootAssetId);
}

WorldComposer::~WorldComposer() = default;

auto WorldComposer::addPack(const std::string& assetId, std::span<const std::byte> bytes) -> std::optional<std::string> {
    PROFILE_ZONE_DETAIL("AddLayerPack", Scene);
    auto pack = readLayerPack(bytes);
    if (!pack) {
        m_impl->failed.insert(assetId);
        return std::format("{}: {}", assetId, pack.error());
    }
    m_impl->lastChanged.reset();
    if (auto held = m_impl->layers.find(assetId); held != m_impl->layers.end()) {
        // A pack that changed: the contents that read what changed go; a change to the layer's own fields reaches every content.
        auto changed = changedPaths(held->second.pack, *pack);
        m_impl->lastChanged = changed;
        if (changed) {
            m_impl->invalidated += m_impl->invalidate(assetId, *changed);
        } else {
            m_impl->invalidated += (uint32_t) m_impl->contentInfo.size();
            m_impl->allDropped = true;
            m_impl->dropKept();
        }
        m_impl->stacksDirty = true;
    }
    m_impl->layers.insert_or_assign(assetId, layerData(assetId, std::move(*pack)));
    return std::nullopt;
}

auto WorldComposer::lastChange() const -> const std::optional<std::vector<std::string>>& {
    return m_impl->lastChanged;
}

auto WorldComposer::markFailed(const std::string& assetId) -> void {
    m_impl->failed.insert(assetId);
}

auto WorldComposer::compose() -> std::vector<std::string> {
    PROFILE_ZONE("WorldCompose", Scene);
    // A level set inside a prototype is only found once the prototype is composed: resolve again while that adds levels to load.
    m_impl->stats = {};
    m_impl->stats.invalidated = std::exchange(m_impl->invalidated, 0);
    m_impl->stats.allDropped = std::exchange(m_impl->allDropped, false);
    m_impl->composeOnce();
    for (int pass = 0; pass < 8 && m_impl->updatePrototypeLevels(); pass++) {
        m_impl->resolve();
        m_impl->finishCompose();
    }
    m_impl->releaseUnreached();
    m_impl->addSessionMessages();
    return {m_impl->missing.begin(), m_impl->missing.end()};
}

auto WorldComposer::relink() -> std::vector<std::string> {
    PROFILE_ZONE("WorldRelink", Scene);
    m_impl->stats = {};
    m_impl->missing.clear();
    m_impl->world.lodLevels = m_impl->lodLevels;
    auto start = std::chrono::steady_clock::now();
    m_impl->resolve();
    for (int pass = 0; pass < 8 && m_impl->updatePrototypeLevels(); pass++) {
        m_impl->resolve();
    }
    m_impl->stats.resolveMs = msSince(start);
    m_impl->finishCompose();
    m_impl->releaseUnreached();
    m_impl->addSessionMessages();
    return {m_impl->missing.begin(), m_impl->missing.end()};
}

auto WorldComposer::setResidentLevels(const std::string& rootPath, std::set<uint32_t> levels) -> void {
    if (levels.empty()) {
        m_impl->residentLevels.erase(rootPath);
    } else {
        m_impl->residentLevels[rootPath] = std::move(levels);
    }
}

auto WorldComposer::resetResidentLevels(const std::string& rootPath) -> void {
    m_impl->residentLevels.erase(rootPath);
}

auto WorldComposer::setLodLevel(const std::string& rootPath, uint32_t level) -> void {
    m_impl->lodLevels[rootPath] = level;
}

auto WorldComposer::resetLodLevel(const std::string& rootPath) -> void {
    m_impl->lodLevels.erase(rootPath);
}

auto WorldComposer::setVariantSelection(const std::string& path, const std::string& set, const std::string& variant) -> void {
    auto& sets = m_impl->sessionVariants[path];
    if (auto it = sets.find(set); it != sets.end() && it->second == variant) {
        return;
    }
    sets[set] = variant;
    // A selection below a kept content's root changes what it composes, but not the key it is kept by: none is kept.
    m_impl->dropKept();
}

auto WorldComposer::resetVariantSelection(const std::string& path, const std::string& set) -> void {
    auto sets = m_impl->sessionVariants.find(path);
    if (sets == m_impl->sessionVariants.end() || !sets->second.contains(set)) {
        return;
    }
    sets->second.erase(set);
    if (sets->second.empty()) {
        m_impl->sessionVariants.erase(sets);
    }
    m_impl->dropKept();
}

auto WorldComposer::resetVariantSelections() -> void {
    if (m_impl->sessionVariants.empty()) {
        return;
    }
    m_impl->sessionVariants.clear();
    m_impl->dropKept();
}

auto WorldComposer::setLoadRule(const std::string& path, LoadRule rule) -> void {
    m_impl->loadRules.rules[path] = rule;
}

auto WorldComposer::resetLoadRule(const std::string& path) -> void {
    m_impl->loadRules.rules.erase(path);
}

auto WorldComposer::resetLoadRules() -> void {
    m_impl->loadRules.rules.clear();
}

auto WorldComposer::setLoadPolicy(LoadPolicy policy) -> void {
    m_impl->loadRules.policy = policy;
}

auto WorldComposer::loadRules() const -> const LoadRules& {
    return m_impl->loadRules;
}

auto WorldComposer::world() const -> const World& {
    return m_impl->world;
}

auto WorldComposer::messages() const -> const std::vector<std::string>& {
    return m_impl->messages;
}

auto WorldComposer::stats() const -> const Stats& {
    return m_impl->stats;
}
