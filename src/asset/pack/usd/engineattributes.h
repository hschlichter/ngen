#pragma once

#include <set>
#include <string>

// The USD attributes the engine reads: what the USD packer keeps in a layer pack (src/asset/README.md, "Scene packs"), and so what
// ngen-editor edits as an attribute (src/editor/README.md). Plain strings, no OpenUSD.
inline auto isEngineAttribute(const std::string& name) -> bool {
    static const std::set<std::string> names = {
        "xformOpOrder",
        "visibility",
        "purpose",
        "extentsHint",
        "extent",
        "thresholds",
        "blendThresholds",
        "projectionMethod",
        "center", // a LODDistanceHeuristic's
        // UsdGeomPointInstancer's per-point arrays.
        "positions",
        "orientations",
        "orientationsf",
        "scales",
        "protoIndices",
        "ids",
        "invisibleIds",
        "treatAsPoint", // a SphereLight's: light from its center, whatever its radius
        "poleAxis",     // a DomeLight_1's: which axis its lat-long image's pole is on
    };
    return names.contains(name) || name.starts_with("xformOp:") || name.starts_with("lod:") || name.starts_with("streaming:") || name.starts_with("inputs:");
}
