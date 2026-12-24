#pragma once

#include "world.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

// Composes a World from layer packs (src/asset/pack/scenepack.h), as USD composes a stage from layers, for what the engine composes:
// the layer stack (sublayers, strongest first, per attribute), references and payloads to other files and inside a file, with namespace
// mapping and relationship targets mapped through them, variant sets and their selections, instancing (one prototype per distinct set of
// arcs), and UsdLod roots. What packs report as unsupported (inherits, specializes, relocates, layer offsets) isn't composed. See
// src/world/README.md.
//
// The composer doesn't fetch anything. The caller feeds it packs and calls compose(), which says which packs it still needs; composing
// again once they have arrived goes deeper:
//
//     WorldComposer composer("assets/layered/root.usda");
//     auto needed = composer.compose(); // the root layer
//     // ... fetch them, addPack each, compose again, until nothing is needed
//
// A pack that isn't there yet composes as a gap: the arc to it adds nothing until it arrives.
class WorldComposer {
public:
    explicit WorldComposer(std::string rootAssetId);
    ~WorldComposer();
    WorldComposer(const WorldComposer&) = delete;
    auto operator=(const WorldComposer&) -> WorldComposer& = delete;

    // A layer pack has arrived. An error when the bytes aren't one; the id then counts as failed (markFailed). One that replaces a pack held
    // releases the kept contents the change reaches: those that read the layer at or above a prim whose spec changed (src/world/README.md,
    // "A pack that changes").
    auto addPack(const std::string& assetId, std::span<const std::byte> bytes) -> std::optional<std::string>;
    // What the last addPack changed, when it replaced a pack held: the prim paths (in the layer's namespace) whose specs differ, sorted, with
    // the parents of specs added or removed. nullopt when the layer's own fields changed (every prim may read them), or the pack wasn't held.
    auto lastChange() const -> const std::optional<std::vector<std::string>>&;
    // An asset the asset server couldn't provide: arcs to it compose as if they weren't authored.
    auto markFailed(const std::string& assetId) -> void;

    // Composes the world from the packs held. Returns the layer packs it names and doesn't hold: sublayers, references, and the payloads
    // it wants (every payload except those under a LOD root's levels that aren't loaded). Empty when the world is complete.
    auto compose() -> std::vector<std::string>;

    // The level a LOD root wants, by its full path (instances expanded); lod:default:index until set. Takes effect at the next compose,
    // which says what the level needs.
    auto setLodLevel(const std::string& rootPath, uint32_t level) -> void;
    // After levels changed (setLodLevel, resetLodLevel, setResidentLevels) and nothing else: links the levels again without composing the
    // stage, composing the level contents not kept yet. Returns the packs those need, as compose() does.
    auto relink() -> std::vector<std::string>;
    // The levels a LOD root loads, set by the reader (ngen-view's residency), in place of the default: the level it wants and its coarsest.
    // Takes effect at the next compose or relink.
    auto setResidentLevels(const std::string& rootPath, std::set<uint32_t> levels) -> void;
    // Back to the default: the level it wants and its coarsest.
    auto resetResidentLevels(const std::string& rootPath) -> void;
    // Forgets a level set by hand, so the root wants lod:default:index again. Takes effect at the next compose.
    auto resetLodLevel(const std::string& rootPath) -> void;

    // Session opinions, kept until the composer is destroyed, never saved; each takes effect at the next compose, which says what it needs.
    // A variant selection for a prim by its full path: the strongest selection of the set, as a session layer's `variants`. One below an
    // instance is ignored (USD ignores session opinions there) and reported in messages().
    auto setVariantSelection(const std::string& path, const std::string& set, const std::string& variant) -> void;
    auto resetVariantSelection(const std::string& path, const std::string& set) -> void;
    auto resetVariantSelections() -> void;
    // Which payloads outside LOD levels load (loadrules.h, as UsdStageLoadRules): a rule per prim path, and the open policy for prims no
    // rule covers. A streaming LOD level's payloads stay residency's; a rule inside one, or below an instance, is reported and ignored.
    auto setLoadRule(const std::string& path, LoadRule rule) -> void;
    auto resetLoadRule(const std::string& path) -> void;
    auto resetLoadRules() -> void;
    auto setLoadPolicy(LoadPolicy policy) -> void;
    auto loadRules() const -> const LoadRules&;

    auto world() const -> const World&;
    // What the last compose couldn't compose, one line per arc or prim: a reference with no default prim to name, a target that isn't
    // there, a cycle.
    auto messages() const -> const std::vector<std::string>&;

    // The last compose() or relink(): contents composed (prototypes and LOD level contents; one complete from before is reused, not
    // composed), held (kept across composes), reached (what the World draws from) and released (held, and reached no more).
    struct Stats {
        uint32_t prototypesComposed = 0;
        uint32_t levelsComposed = 0;
        uint32_t prototypesHeld = 0;
        uint32_t levelsHeld = 0;
        uint32_t contentsReached = 0;
        uint32_t released = 0;
        // Contents released by layer packs that arrived changed since the compose before (addPack): those reached by what changed, and
        // the users of the prototypes among them. allDropped: a pack's own fields changed (sublayers, default prim, up axis, units),
        // so every kept content went.
        uint32_t invalidated = 0;
        bool allDropped = false;
        // The contents it completed (composed with every pack they named), each with the composes it took since it was first composed.
        struct Completed {
            ContentKind kind = ContentKind::Prototype;
            std::string path; // its root's composed path
            uint32_t rounds = 1;
        };
        std::vector<Completed> completed;
        double stageMs = 0.0;   // composing the stage itself
        double resolveMs = 0.0; // linking levels, composing what wasn't kept
        double finishMs = 0.0;  // bindings and messages
    };
    auto stats() const -> const Stats&;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
