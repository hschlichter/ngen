#pragma once

#include "world.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Reading one prim of a World and a page of its children, for the Hierarchy window and the view.prims.* methods. Paths are full, with
// instances expanded (a prim inside an instance is an instance proxy) and LOD levels stepped into, as World::visit gives them. See
// src/view/README.md, "The World window".

struct PrimQuery {
    std::string path = "/";
    bool details = false;     // the prim's inspector fields: variant sets, payloads, assets, the binding in force, messages
    uint32_t childOffset = 0; // the page of its children wanted
    uint32_t childCount = 0;  // 0: no children
};

struct PrimInfo {
    std::string path;
    std::string name;
    std::string typeName;
    bool defined = false;
    bool abstract = false;
    bool active = true;
    bool instance = false;          // its children come from a prototype
    bool instanceProxy = false;     // under an instance: what it shows is the prototype's, shared by every instance
    std::optional<Purpose> purpose; // authored
    bool invisible = false;         // authored
    bool lodRoot = false;
    bool lodStreams = false; // a streaming root (its levels are payloads), else a LOD group
    uint32_t lodLevelCount = 0;
    bool lodLevel = false;       // one of a streaming root's levels
    bool lodLevelLinked = false; // its content is composed and linked; else only its stand-in is there
    bool pointInstancer = false;
    uint32_t instancerPoints = 0;
    bool light = false;
    bool hasPayload = false;
    bool payloadLoaded = false;
    bool payloadPending = false; // loaded, and a payload's layer pack is not held yet
    bool payloadFailed = false;  // loaded, and a payload's pack failed
    bool loadRulesApply = false; // in the stage, not a LOD level: the session load rules decide its payloads (else its instance or residency)
    uint32_t childCount = 0;
    std::vector<VariantSetState> variantSets;
    // With details:
    std::optional<PayloadPlacement> payload;
    std::string meshAsset;
    std::string materialAsset; // the material it is
    std::string boundMaterial; // the binding in force here (materialInstanceKey), its own or an ancestor's
    int64_t pointCount = -1;
    std::vector<std::string> messages; // what the composer reported for this path
    // Its transforms, in the stage's units, as World::visit composes them: the world one is its parent's when its type takes none.
    bool xformable = false;
    bool resetsXformStack = false;
    glm::dmat4 localTransform = glm::dmat4(1.0);
    glm::dmat4 worldTransform = glm::dmat4(1.0);
    // What it inherits, as World::visit gives it: hidden when it or an ancestor is invisible (a LOD item's own visibility aside), and the
    // purpose of the nearest prim authoring one.
    bool visible = true;
    Purpose effectivePurpose = Purpose::Default;
    // The binding in force: authored on the prim itself (ownBinding), else an ancestor's; strong when it is an ancestor's
    // strongerThanDescendants binding, which a descendant's own doesn't override.
    std::optional<MaterialBinding> ownBinding;
    bool strongBinding = false;
    std::vector<std::pair<std::string, std::string>> materialInputs; // a material's own inputs, by name without "inputs:"
    std::optional<Light> lightInputs;
    // A LOD root's: its levels' names, finest first, the default, the levels loaded, the level wanted and drawn, its heuristics.
    std::vector<std::string> lodLevelNames;
    uint32_t lodDefault = 0;
    std::vector<uint32_t> lodLoaded;
    std::optional<uint32_t> lodDesired;
    std::optional<uint32_t> lodDrawn;
    std::vector<LodHeuristic> lodHeuristics;
    // A PointInstancer's: per prototype its full path and how many points use it, and the points shown.
    std::vector<std::pair<std::string, uint32_t>> instancerPrototypes;
    uint32_t instancerVisible = 0;
    // An instance's prototype: its index in World::contents and the instance it was first composed for.
    int32_t prototypeIndex = -1;
    std::string prototypeSource;
};

struct PrimQueryAnswer {
    bool found = false;
    PrimInfo prim;
    uint32_t childOffset = 0;
    std::vector<PrimInfo> children; // the page asked for, without details
};

// The prim at `query.path` in `world`, and the page of its children asked for. `messages` are the composer's, matched by their path.
auto queryPrim(const World& world, const std::vector<std::string>& messages, const PrimQuery& query) -> PrimQueryAnswer;

// A payload as the hierarchy shows it: the World's, against the session load rules in force. Loading: the rules load it and the World
// doesn't yet, or it is loaded and its layer pack is on its way; unloading: the rules don't load it and the World still does. Until the
// scene thread composes again (and the prim is read again), a changed rule shows as one of those.
enum class PayloadState : uint8_t {
    Unloaded,
    Loading,
    Loaded,
    Unloading,
    Failed,
};

// The state of the payload of `prim` (one with hasPayload) under `rules`.
auto payloadState(const PrimInfo& prim, const LoadRules& rules) -> PayloadState;
auto payloadStateName(PayloadState state) -> const char*;

// A light's shape as UsdLux names its type ("DistantLight", "SphereLight", ...).
auto lightShapeName(LightShape shape) -> const char*;

// A purpose's name as USD writes it ("default", "render", "proxy", "guide").
auto purposeName(Purpose purpose) -> const char*;
