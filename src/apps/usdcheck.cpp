// ngen-usdcheck: opens a scene with OpenUSD and prints USD's fingerprint of it (src/world/fingerprint.h), the reference ngen-worldcheck's
// is compared with. It loads what the World loads: the payloads the load rules load (every one by default), except those under a LOD
// root's levels other than the one it wants (lod:default:index, or --lod) and its coarsest, which no rule decides.
//
//   ngen-usdcheck [--lod <root path>=<level>]... [--variant <prim path>:<set>=<variant>]... [--load <path>]... [--load-only <path>]...
//                 [--unload <path>]... [--unloaded] [--transforms] [--instancing] [--instancers] [--lod-heuristics] [--lod-picks <file>]
//                 [--output <file>] <scene file>
//
// --variant authors a variant selection in the session layer, as the view's session opinion is. --load, --load-only and --unload add load
// rules (All, Only, None) and --unloaded opens with no payload loaded, decided by the same rules as the composer's (src/world/loadrules.h).
//
// --lod-heuristics prints every LOD root's heuristics (fingerprintHeuristicLine). --lod-picks reads lines "<root path> <heuristic index>
// <x> <y> <z> <screen size>" (a camera position in the stage's units, and a screen size) and prints, per line, the root and heuristic, its
// type, the measure (for a distance heuristic UsdLod's distance from that position under the root's world transform, else the screen size
// given) and UsdLod's fractional level for it (ComputeLOD), the reference the engine's pick is compared with.
// --instancers prints every PointInstancer's points (fingerprintPointLine) instead of the fingerprint, from
// UsdGeomPointInstancer::ComputeInstanceTransformsAtTime without the prototypes' own transforms.
//
// The scene file is read from disk, relative to the working directory: the asset server's, where an asset id is the path. Exit codes: 0
// printed, 1 the stage didn't open, 3 usage.
//
// Built as C++20, as OpenUSD's headers require.

#include "fingerprint.h"
#include "loadrules.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/pointBased.h>
#include <pxr/usd/usdGeom/pointInstancer.h>
#include <pxr/usd/usdLod/distanceHeuristic.h>
#include <pxr/usd/usdLod/rootAPI.h>
#include <pxr/usd/usdLod/screenSizeHeuristic.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// Ends the process once the fingerprint is written: OpenUSD destroys a stage's data on worker threads, and static destructors running
// while those tasks do now and then abort the process ("pure virtual method called"). _Exit skips that teardown.
[[noreturn]] auto finish(int code) -> void {
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(code);
}

auto usage() -> int {
    std::fputs("usage: ngen-usdcheck [--lod <root path>=<level>]... [--variant <prim path>:<set>=<variant>]... [--load <path>]... [--load-only <path>]... [--unload <path>]... [--unloaded] [--transforms] [--instancing] [--instancers] [--lod-heuristics] [--lod-picks <file>] [--output <file>] <scene file>\n", stderr);
    return 3;
}

// A prim's world transform. UsdGeomXformCache isn't used: its inline destructor, compiled here as C++20, frees what the library didn't
// allocate (a layout mismatch with the library's build); ComputeLocalToWorldTransform is compiled in the library.
auto worldTransform(const UsdPrim& prim) -> GfMatrix4d {
    for (UsdPrim at = prim; at && !at.IsPseudoRoot(); at = at.GetParent()) {
        if (UsdGeomImageable imageable{at}) {
            return imageable.ComputeLocalToWorldTransform(UsdTimeCode::Default());
        }
    }
    return GfMatrix4d(1.0);
}

auto everyPrim() -> Usd_PrimFlagsPredicate {
    return UsdTraverseInstanceProxies(UsdPrimAllPrimsPredicate);
}

// The levels of a LOD root that load: the desired one and the coarsest.
auto loadedLevels(const UsdPrim& prim, size_t levelCount, const std::map<std::string, unsigned>& levels) -> std::set<size_t> {
    std::set<size_t> out;
    if (levelCount == 0) {
        return out;
    }
    int defaultIndex = 0;
    UsdLodRootAPI(prim).GetLodDefaultIndexAttr().Get(&defaultIndex);
    size_t desired = (size_t) std::max(defaultIndex, 0);
    if (auto it = levels.find(prim.GetPath().GetString()); it != levels.end()) {
        desired = it->second;
    }
    out.insert(std::min(desired, levelCount - 1));
    out.insert(levelCount - 1);
    return out;
}

// A root's lod:heuristics targets that author thresholds, in order: the heuristics the World keeps, numbered alike.
auto rootHeuristics(const UsdPrim& root) -> std::vector<UsdPrim> {
    std::vector<UsdPrim> out;
    SdfPathVector targets;
    UsdLodRootAPI(root).GetLodHeuristicsRel().GetForwardedTargets(&targets);
    for (const auto& target : targets) {
        auto prim = root.GetStage()->GetPrimAtPath(target);
        if (prim && prim.GetAttribute(TfToken("thresholds")).HasAuthoredValue()) {
            out.push_back(prim);
        }
    }
    return out;
}

// A boundable's authored extent, when finite and not empty.
auto validExtent(const UsdPrim& prim, VtArray<GfVec3f>& extent) -> bool {
    if (!prim || !prim.GetAttribute(TfToken("extent")).Get(&extent) || extent.size() < 2) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        if (!std::isfinite(extent[0][i]) || !std::isfinite(extent[1][i]) || extent[0][i] > extent[1][i]) {
            return false;
        }
    }
    return true;
}

// A heuristic's boundingVolume extent, as UsdLod's queries read it: the first target with a valid one.
auto boundingVolume(const UsdPrim& heuristic, const UsdRelationship& relationship, VtArray<GfVec3f>& extent) -> bool {
    SdfPathVector targets;
    relationship.GetForwardedTargets(&targets);
    for (const auto& target : targets) {
        if (validExtent(heuristic.GetStage()->GetPrimAtPath(target), extent)) {
            return true;
        }
    }
    return false;
}

auto heuristicLine(const std::string& rootPath, size_t index, const UsdPrim& prim) -> std::string {
    VtArray<float> thresholds;
    VtArray<float> blends;
    prim.GetAttribute(TfToken("thresholds")).Get(&thresholds);
    prim.GetAttribute(TfToken("blendThresholds")).Get(&blends);
    VtArray<float> unloads;
    prim.GetAttribute(TfToken("streaming:unloadThresholds")).Get(&unloads);
    TfToken domain;
    prim.GetAttribute(TfToken("lod:domain")).Get(&domain);
    std::vector<double> bounds;
    auto add = [&](const GfVec3f& v) {
        bounds.push_back(v[0]);
        bounds.push_back(v[1]);
        bounds.push_back(v[2]);
    };
    VtArray<GfVec3f> extent;
    if (prim.IsA<UsdLodDistanceHeuristic>()) {
        UsdLodDistanceHeuristic heuristic(prim);
        GfVec3f center(0.0f);
        heuristic.GetCenterAttr().Get(&center);
        add(center);
        if (boundingVolume(prim, heuristic.GetBoundingVolumeRel(), extent)) {
            add(extent[0]);
            add(extent[1]);
        }
    } else if (prim.IsA<UsdLodScreenSizeHeuristic>()) {
        UsdLodScreenSizeHeuristic heuristic(prim);
        if (!boundingVolume(prim, heuristic.GetBoundingVolumeRel(), extent) && !validExtent(prim, extent)) {
            extent = VtArray<GfVec3f>{GfVec3f(-1.0f), GfVec3f(1.0f)};
        }
        add(extent[0]);
        add(extent[1]);
    }
    return fingerprintHeuristicLine(rootPath, index, prim.GetTypeName().GetString(), domain.GetString(), std::vector<double>(thresholds.begin(), thresholds.end()), std::vector<double>(blends.begin(), blends.end()), std::vector<double>(unloads.begin(), unloads.end()), bounds);
}

// The payloads still to load. In the stage's own namespace (`byRules`) each payload prim loads by the load rules; inside an instance it loads
// as the instance's rules give its descendants, and inside a streaming LOD level as the level does (`allowed`), as the composer decides.
auto collectLoads(const UsdPrim& prim, bool allowed, bool byRules, const std::map<std::string, unsigned>& levels, const LoadRules& rules, SdfPathSet& out) -> void {
    if (!byRules && !allowed) {
        return;
    }
    std::string path = prim.GetPath().GetString();
    bool loadsHere = byRules ? rules.loads(path) : allowed;
    if (prim.HasAuthoredPayloads() && !prim.IsLoaded() && loadsHere) {
        out.insert(prim.GetPath());
        return;
    }
    std::vector<UsdPrim> children;
    for (const auto& child : prim.GetFilteredChildren(everyPrim())) {
        children.push_back(child);
    }
    bool childByRules = byRules;
    bool childAllowed = allowed;
    if (byRules && !prim.IsPseudoRoot() && prim.IsInstance()) {
        childByRules = false;
        childAllowed = rules.descendantsLoad(path);
    }
    if (!prim.IsPseudoRoot() && prim.HasAPI<UsdLodRootAPI>()) {
        // The levels are the children UsdLod counts as LOD items: active, defined and not abstract; one not loaded yet whose payload may
        // define it counts too, as the engine counts it. A root streams when a level has payloads: its levels load as residency says, no
        // rule deciding; else they are a LOD group's, loaded as any child. Any other child loads as the root's children do.
        std::vector<UsdPrim> items;
        bool streams = false;
        for (const auto& child : children) {
            if (child.IsActive() && !child.IsAbstract() && (child.IsDefined() || child.HasAuthoredPayloads())) {
                items.push_back(child);
                streams = streams || child.HasAuthoredPayloads();
            } else {
                collectLoads(child, childAllowed, childByRules, levels, rules, out);
            }
        }
        auto loaded = loadedLevels(prim, items.size(), levels);
        for (size_t i = 0; i < items.size(); i++) {
            if (streams) {
                collectLoads(items[i], childAllowed && loaded.contains(i), false, levels, rules, out);
            } else {
                collectLoads(items[i], childAllowed, childByRules, levels, rules, out);
            }
        }
        return;
    }
    for (const auto& child : children) {
        collectLoads(child, childAllowed, childByRules, levels, rules, out);
    }
}

} // namespace

auto main(int argc, char** argv) -> int {
    bool transforms = false;
    bool instancing = false;
    bool instancers = false;
    bool heuristics = false;
    std::string picks;
    std::string output;
    std::string scene;
    std::map<std::string, unsigned> levels;
    std::vector<std::array<std::string, 3>> variants; // prim path, set, variant
    LoadRules rules;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--transforms") {
            transforms = true;
        } else if (arg == "--instancing") {
            instancing = true;
        } else if (arg == "--instancers") {
            instancers = true;
        } else if (arg == "--lod-heuristics") {
            heuristics = true;
        } else if (arg == "--lod-picks" && i + 1 < argc) {
            picks = argv[++i];
        } else if (arg == "--output" && i + 1 < argc) {
            output = argv[++i];
        } else if (arg == "--lod" && i + 1 < argc) {
            std::string value = argv[++i];
            auto equals = value.rfind('=');
            if (equals == std::string::npos) {
                return usage();
            }
            levels[value.substr(0, equals)] = (unsigned) std::stoul(value.substr(equals + 1));
        } else if (arg == "--variant" && i + 1 < argc) {
            std::string value = argv[++i];
            auto colon = value.rfind(':');
            auto equals = value.rfind('=');
            if (colon == std::string::npos || equals == std::string::npos || equals < colon) {
                return usage();
            }
            variants.push_back({value.substr(0, colon), value.substr(colon + 1, equals - colon - 1), value.substr(equals + 1)});
        } else if (arg == "--load" && i + 1 < argc) {
            rules.rules[argv[++i]] = LoadRule::All;
        } else if (arg == "--load-only" && i + 1 < argc) {
            rules.rules[argv[++i]] = LoadRule::Only;
        } else if (arg == "--unload" && i + 1 < argc) {
            rules.rules[argv[++i]] = LoadRule::None;
        } else if (arg == "--unloaded") {
            rules.policy = LoadPolicy::LoadNone;
        } else if (arg.starts_with("--") || !scene.empty()) {
            return usage();
        } else {
            scene = arg;
        }
    }
    if (scene.empty()) {
        return usage();
    }

    auto started = std::chrono::steady_clock::now();
    auto stage = UsdStage::Open(scene, UsdStage::LoadNone);
    if (!stage) {
        std::fprintf(stderr, "ngen-usdcheck: cannot open %s\n", scene.c_str());
        finish(1);
    }
    for (const auto& [path, set, variant] : variants) {
        SdfPrimSpecHandle spec = SdfCreatePrimInLayer(stage->GetSessionLayer(), SdfPath(path));
        if (spec) {
            spec->SetVariantSelection(set, variant);
        }
    }
    size_t loads = 0;
    for (;;) {
        SdfPathSet toLoad;
        collectLoads(stage->GetPseudoRoot(), true, true, levels, rules, toLoad);
        if (toLoad.empty()) {
            break;
        }
        loads += toLoad.size();
        stage->LoadAndUnload(toLoad, SdfPathSet(), UsdLoadWithoutDescendants);
    }
    auto opened = std::chrono::steady_clock::now();

    std::vector<std::string> lines;
    size_t meshes = 0;
    long long totalPoints = 0;
    std::function<void(const UsdPrim&)> visit = [&](const UsdPrim& prim) {
        if (!prim.IsPseudoRoot()) {
            long long points = 0;
            if (prim.IsA<UsdGeomPointBased>()) {
                VtArray<GfVec3f> values;
                if (UsdGeomPointBased(prim).GetPointsAttr().Get(&values)) {
                    points = (long long) values.size();
                }
            }
            if (prim.GetTypeName() == "Mesh") {
                meshes++;
            }
            totalPoints += points;
            if (transforms) {
                GfMatrix4d m = worldTransform(prim);
                double matrix[16];
                for (int i = 0; i < 4; i++) {
                    for (int j = 0; j < 4; j++) {
                        matrix[(i * 4) + j] = m[i][j];
                    }
                }
                lines.push_back(fingerprintLine(prim.GetPath().GetString(), prim.GetTypeName().GetString(), points, matrix));
            } else {
                lines.push_back(fingerprintLine(prim.GetPath().GetString(), prim.GetTypeName().GetString(), points, nullptr));
            }
        }
        for (const auto& child : prim.GetFilteredChildren(everyPrim())) {
            visit(child);
        }
    };
    visit(stage->GetPseudoRoot());

    if (heuristics) {
        lines.clear();
        for (const auto& prim : stage->Traverse(everyPrim())) {
            if (!prim.HasAPI<UsdLodRootAPI>()) {
                continue;
            }
            auto found = rootHeuristics(prim);
            for (size_t i = 0; i < found.size(); i++) {
                lines.push_back(heuristicLine(prim.GetPath().GetString(), i, found[i]));
            }
        }
        std::ranges::sort(lines);
    } else if (!picks.empty()) {
        lines.clear();
        std::ifstream in(picks);
        std::string rootPath;
        size_t index = 0;
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        double size = 0.0;
        while (in >> rootPath >> index >> x >> y >> z >> size) {
            auto root = stage->GetPrimAtPath(SdfPath(rootPath));
            auto found = root ? rootHeuristics(root) : std::vector<UsdPrim>{};
            if (index >= found.size()) {
                lines.push_back(std::format("{}#{}\tmissing", rootPath, index));
                continue;
            }
            const auto& prim = found[index];
            if (prim.IsA<UsdLodDistanceHeuristic>()) {
                UsdLodDistanceHeuristic heuristic(prim);
                GfVec3d eye(x, y, z);
                auto transform = worldTransform(root);
                double distance = heuristic.ComputeDistance(eye, transform);
                float level = heuristic.ComputeLOD(eye, transform);
                lines.push_back(std::format("{}#{}\t{}\t{:.6f}\t{:.6f}", rootPath, index, prim.GetTypeName().GetString(), distance, level));
            } else if (prim.IsA<UsdLodScreenSizeHeuristic>()) {
                float level = UsdLodScreenSizeHeuristic(prim).ComputeLOD(size);
                lines.push_back(std::format("{}#{}\t{}\t{:.6f}\t{:.6f}", rootPath, index, prim.GetTypeName().GetString(), size, level));
            } else {
                lines.push_back(std::format("{}#{}\t{}\tunread", rootPath, index, prim.GetTypeName().GetString()));
            }
        }
    } else if (instancers) {
        lines.clear();
        for (const auto& prim : stage->Traverse(everyPrim())) {
            if (!prim.IsA<UsdGeomPointInstancer>()) {
                continue;
            }
            UsdGeomPointInstancer instancer(prim);
            VtArray<GfMatrix4d> transforms;
            if (!instancer.ComputeInstanceTransformsAtTime(&transforms, UsdTimeCode::Default(), UsdTimeCode::Default(), UsdGeomPointInstancer::ExcludeProtoXform, UsdGeomPointInstancer::IgnoreMask)) {
                continue;
            }
            VtArray<int> protoIndices;
            instancer.GetProtoIndicesAttr().Get(&protoIndices);
            VtArray<int64_t> ids;
            instancer.GetIdsAttr().Get(&ids);
            SdfPathVector prototypes;
            instancer.GetPrototypesRel().GetForwardedTargets(&prototypes);
            auto mask = instancer.ComputeMaskAtTime(UsdTimeCode::Default());
            GfMatrix4d instancerWorld = worldTransform(prim);
            for (size_t i = 0; i < transforms.size(); i++) {
                std::string prototype;
                if (i < protoIndices.size() && protoIndices[i] >= 0 && (size_t) protoIndices[i] < prototypes.size() && stage->GetPrimAtPath(prototypes[(size_t) protoIndices[i]])) {
                    prototype = prototypes[(size_t) protoIndices[i]].GetString();
                }
                GfMatrix4d m = transforms[i] * instancerWorld;
                double matrix[16];
                for (int row = 0; row < 4; row++) {
                    for (int column = 0; column < 4; column++) {
                        matrix[(row * 4) + column] = m[row][column];
                    }
                }
                auto id = i < ids.size() ? ids[i] : (int64_t) i;
                bool visible = mask.empty() || mask[i];
                lines.push_back(fingerprintPointLine(prim.GetPath().GetString(), id, prototype, visible, matrix));
            }
        }
        std::ranges::sort(lines);
    } else if (instancing) {
        size_t instances = 0;
        for (const auto& prim : stage->Traverse()) {
            if (prim.IsInstance()) {
                instances++;
            }
        }
        lines.clear();
        lines.push_back(std::format("instances\t{}", instances));
        lines.push_back(std::format("prototypes\t{}", stage->GetPrototypes().size()));
    } else {
        std::ranges::sort(lines);
    }

    auto ms = [](auto from, auto to) {
        return (long long) std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count();
    };
    std::fprintf(stderr,
                 "ngen-usdcheck: %s: %zu payloads loaded, %zu prototypes, %zu meshes, %lld points; opened in %lld ms\n",
                 scene.c_str(),
                 loads,
                 stage->GetPrototypes().size(),
                 meshes,
                 totalPoints,
                 ms(started, opened));

    std::string text;
    for (const auto& line : lines) {
        text += line;
        text += '\n';
    }
    if (output.empty()) {
        std::fputs(text.c_str(), stdout);
        finish(0);
    }
    std::ofstream out(output, std::ios::trunc);
    out << text;
    out.close();
    if (!out) {
        std::fprintf(stderr, "ngen-usdcheck: cannot write %s\n", output.c_str());
        finish(1);
    }
    finish(0);
}
