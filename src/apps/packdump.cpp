// ngen-packdump: prints a scene pack (src/asset/pack/scenepack.h) as JSON.
//
//   ngen-packdump [--vertices] <file>...       packs read from files
//   ngen-packdump [--vertices] --id <id>...    packed assets fetched from this variant's asset server (which packs them when needed)
//
// A layer pack prints whole; a mesh prints its counts, submeshes and bounds, its cluster DAG's meshlets and triangles per depth and memory
// factor over depth 0, and every vertex, index and meshlet with --vertices; a material prints whole. With more than one mesh, a summary
// follows: the meshes by number of DAG depths, and their memory factor together. Exit codes: 0 every pack printed, 1 one couldn't be read
// or fetched, 3 usage.

#include "assetclient.h"
#include "profile.h"
#include "scenepack.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <fstream>
#include <map>
#include <print>
#include <string>
#include <vector>

namespace {

using Json = nlohmann::ordered_json;

auto valueJson(const PackValue& value) -> Json {
    Json out;
    out["type"] = value.typeName;
    if (!value.numbers.empty()) {
        out["numbers"] = value.numbers;
    }
    if (!value.strings.empty()) {
        out["strings"] = value.strings;
    }
    return out;
}

auto specifierName(PrimSpecifier specifier) -> const char* {
    switch (specifier) {
        case PrimSpecifier::Def:
            return "def";
        case PrimSpecifier::Over:
            return "over";
        case PrimSpecifier::Class:
            return "class";
    }
    return "over";
}

auto layerJson(const LayerPack& pack) -> Json {
    Json out;
    out["kind"] = "layer";
    out["upAxis"] = pack.upAxis;
    out["metersPerUnit"] = pack.metersPerUnit;
    out["defaultPrim"] = pack.defaultPrim;
    out["sublayers"] = pack.sublayers;
    auto prims = Json::array();
    for (const auto& prim : pack.prims) {
        Json p;
        p["path"] = prim.path;
        p["specifier"] = specifierName(prim.specifier);
        if (!prim.typeName.empty()) {
            p["type"] = prim.typeName;
        }
        if (!prim.apiSchemas.empty()) {
            p["apiSchemas"] = prim.apiSchemas;
        }
        if (prim.active >= 0) {
            p["active"] = prim.active == 1;
        }
        if (prim.instanceable >= 0) {
            p["instanceable"] = prim.instanceable == 1;
        }
        if (!prim.kind.empty()) {
            p["kind"] = prim.kind;
        }
        if (!prim.attributes.empty()) {
            Json attributes;
            for (const auto& attribute : prim.attributes) {
                attributes[attribute.name] = valueJson(attribute.value);
            }
            p["attributes"] = attributes;
        }
        if (!prim.relationships.empty()) {
            Json relationships;
            for (const auto& relationship : prim.relationships) {
                Json r;
                r["targets"] = relationship.targets;
                if (!relationship.bindMaterialAs.empty()) {
                    r["bindMaterialAs"] = relationship.bindMaterialAs;
                }
                relationships[relationship.name] = r;
            }
            p["relationships"] = relationships;
        }
        if (!prim.placements.empty()) {
            auto placements = Json::array();
            for (const auto& placement : prim.placements) {
                placements.push_back({
                    {"kind", placement.kind == PlacementKind::Payload ? "payload" : "reference"},
                    {"asset", placement.assetId},
                    {"prim", placement.primPath},
                });
            }
            p["placements"] = placements;
        }
        if (!prim.variantSetNames.empty()) {
            p["variantSets"] = prim.variantSetNames;
        }
        if (!prim.variantSelections.empty()) {
            auto selections = Json::object();
            for (const auto& [set, variant] : prim.variantSelections) {
                selections[set] = variant;
            }
            p["variants"] = selections;
        }
        if (prim.pointCount >= 0) {
            p["points"] = prim.pointCount;
        }
        if (!prim.meshAsset.empty()) {
            p["mesh"] = prim.meshAsset;
        }
        if (!prim.materialAsset.empty()) {
            p["material"] = prim.materialAsset;
        }
        prims.push_back(p);
    }
    out["prims"] = prims;
    auto warnings = Json::array();
    for (const auto& warning : pack.warnings) {
        warnings.push_back({{"prim", warning.path}, {"text", warning.text}});
    }
    out["warnings"] = warnings;
    return out;
}

// The bytes a mesh's geometry takes, as packed: its vertices, and its meshlets with their vertex references and triangles, and LOD bounds.
// With only depth 0, it is what the mesh would take packed flat.
auto meshBytes(const MeshPack& pack, bool depth0Only) -> uint64_t {
    uint64_t bytes = pack.vertices.size() * sizeof(PackVertex);
    for (size_t i = 0; i < pack.meshlets.size(); i++) {
        if (depth0Only && !pack.meshletLods.empty() && pack.meshletLods[i].depth != 0) {
            continue;
        }
        const auto& meshlet = pack.meshlets[i];
        bytes += sizeof(PackMeshlet) + ((uint64_t) meshlet.vertexCount * sizeof(uint32_t)) + ((uint64_t) meshlet.triangleCount * sizeof(uint32_t));
        if (!depth0Only && !pack.meshletLods.empty()) {
            bytes += sizeof(PackMeshletLod);
        }
    }
    return bytes;
}

// A mesh's cluster DAG: per depth its meshlets and triangles, and how much more the whole DAG takes than depth 0 alone.
auto clusterLodJson(const MeshPack& pack) -> Json {
    std::vector<uint64_t> meshlets(pack.clusterLodDepths, 0);
    std::vector<uint64_t> triangles(pack.clusterLodDepths, 0);
    uint64_t terminal = 0;
    for (size_t i = 0; i < pack.meshlets.size(); i++) {
        auto depth = pack.meshletLods[i].depth;
        meshlets[depth]++;
        triangles[depth] += pack.meshlets[i].triangleCount;
        if (pack.meshletLods[i].parentError == FLT_MAX) {
            terminal++;
        }
    }
    auto depths = Json::array();
    for (uint32_t d = 0; d < pack.clusterLodDepths; d++) {
        depths.push_back({{"depth", d}, {"meshlets", meshlets[d]}, {"triangles", triangles[d]}});
    }
    Json out;
    out["depths"] = pack.clusterLodDepths;
    out["perDepth"] = depths;
    out["terminalMeshlets"] = terminal;
    out["bytes"] = meshBytes(pack, false);
    out["depth0Bytes"] = meshBytes(pack, true);
    out["memoryFactor"] = (double) meshBytes(pack, false) / (double) std::max<uint64_t>(1, meshBytes(pack, true));
    return out;
}

auto meshJson(const MeshPack& pack, bool vertices) -> Json {
    Json out;
    out["kind"] = "mesh";
    out["vertices"] = pack.vertices.size();
    out["indices"] = pack.indices.size();
    out["doubleSided"] = pack.doubleSided;
    if (pack.hasDisplayColor) {
        out["displayColor"] = pack.displayColor;
    }
    out["boundsMin"] = pack.boundsMin;
    out["boundsMax"] = pack.boundsMax;
    auto submeshes = Json::array();
    for (const auto& submesh : pack.submeshes) {
        submeshes.push_back({
            {"indexOffset", submesh.indexOffset},
            {"indexCount", submesh.indexCount},
            {"subset", submesh.subsetPath},
            {"meshletOffset", submesh.meshletOffset},
            {"meshletCount", submesh.meshletCount},
            {"originalMeshletCount", submesh.originalMeshletCount},
        });
    }
    out["submeshes"] = submeshes;
    // Meshlets: how full they are says how well the mesh splits (at most meshletMaxVertices and meshletMaxTriangles each).
    uint64_t meshletTriangles = 0;
    uint64_t meshletVertices = 0;
    for (const auto& meshlet : pack.meshlets) {
        meshletTriangles += meshlet.triangleCount;
        meshletVertices += meshlet.vertexCount;
    }
    out["meshlets"] = pack.meshlets.size();
    out["meshletTriangles"] = meshletTriangles;
    out["meshletVertexRefs"] = meshletVertices;
    out["trianglesPerMeshlet"] = pack.meshlets.empty() ? 0.0 : (double) meshletTriangles / (double) pack.meshlets.size();
    if (!pack.meshletLods.empty()) {
        out["clusterLod"] = clusterLodJson(pack);
    }
    if (vertices) {
        auto meshlets = Json::array();
        for (const auto& meshlet : pack.meshlets) {
            meshlets.push_back({
                {"vertexOffset", meshlet.vertexOffset},
                {"vertexCount", meshlet.vertexCount},
                {"triangleOffset", meshlet.triangleOffset},
                {"triangleCount", meshlet.triangleCount},
                {"center", meshlet.center},
                {"radius", meshlet.radius},
                {"cone", {meshlet.cone[0], meshlet.cone[1], meshlet.cone[2], meshlet.cone[3]}},
            });
        }
        for (size_t i = 0; i < pack.meshletLods.size(); i++) {
            const auto& lod = pack.meshletLods[i];
            meshlets[i]["lod"] = {
                {"depth", lod.depth},
                {"selfCenter", lod.selfCenter},
                {"selfRadius", lod.selfRadius},
                {"selfError", lod.selfError},
                {"parentCenter", lod.parentCenter},
                {"parentRadius", lod.parentRadius},
                {"parentError", lod.parentError == FLT_MAX ? Json("terminal") : Json(lod.parentError)},
            };
        }
        out["meshletData"] = meshlets;
        auto list = Json::array();
        for (const auto& vertex : pack.vertices) {
            list.push_back({{"position", vertex.position}, {"normal", vertex.normal}, {"color", vertex.color}, {"texCoord", vertex.texCoord}});
        }
        out["vertexData"] = list;
        out["indexData"] = pack.indices;
    }
    return out;
}

auto materialJson(const MaterialPack& pack) -> Json {
    Json out;
    out["kind"] = "material";
    if (pack.hasBaseColor) {
        out["baseColor"] = pack.baseColor;
    }
    out["baseColorTexture"] = pack.baseColorTexture;
    if (!pack.baseColorTextureInput.empty()) {
        out["baseColorTextureInput"] = pack.baseColorTextureInput;
    }
    if (pack.opacityThreshold > 0.0f) {
        if (!pack.opacityTextureInput.empty()) {
            out["opacityTextureInput"] = pack.opacityTextureInput;
        }
        out["opacity"] = pack.opacity;
        out["opacityTexture"] = pack.opacityTexture;
        out["opacityChannel"] = pack.opacityChannel;
        out["opacityRaw"] = pack.opacityRaw;
        out["opacityThreshold"] = pack.opacityThreshold;
    }
    return out;
}

// One pack's JSON, or an error.
// Over every mesh printed: the meshes by their number of DAG depths, and the memory factor of all of them together.
struct ClusterLodSummary {
    std::map<uint32_t, uint64_t> meshesByDepths;
    uint64_t bytes = 0;
    uint64_t depth0Bytes = 0;
    uint64_t meshes = 0;

    auto add(const MeshPack& pack) -> void {
        meshes++;
        meshesByDepths[pack.clusterLodDepths]++;
        bytes += meshBytes(pack, false);
        depth0Bytes += meshBytes(pack, true);
    }

    auto json() const -> Json {
        auto byDepths = Json::array();
        for (const auto& [depths, count] : meshesByDepths) {
            byDepths.push_back({{"depths", depths}, {"meshes", count}});
        }
        return {
            {"summary", "meshes"},
            {"meshes", meshes},
            {"meshesByDepths", byDepths},
            {"bytes", bytes},
            {"depth0Bytes", depth0Bytes},
            {"memoryFactor", (double) bytes / (double) std::max<uint64_t>(1, depth0Bytes)},
        };
    }
};

auto packJson(std::span<const std::byte> bytes, bool vertices, ClusterLodSummary& summary) -> std::expected<Json, std::string> {
    auto kind = scenePackKind(bytes);
    if (!kind) {
        return std::unexpected(kind.error());
    }
    if (*kind == ScenePackKind::Layer) {
        auto pack = readLayerPack(bytes);
        if (!pack) {
            return std::unexpected(pack.error());
        }
        return layerJson(*pack);
    }
    if (*kind == ScenePackKind::Mesh) {
        auto pack = readMeshPack(bytes);
        if (!pack) {
            return std::unexpected(pack.error());
        }
        summary.add(*pack);
        return meshJson(*pack, vertices);
    }
    auto pack = readMaterialPack(bytes);
    if (!pack) {
        return std::unexpected(pack.error());
    }
    return materialJson(*pack);
}

auto readFile(const std::string& path) -> std::optional<std::vector<std::byte>> {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return std::nullopt;
    }
    auto size = (size_t) in.tellg();
    in.seekg(0);
    std::vector<std::byte> bytes(size);
    in.read(reinterpret_cast<char*>(bytes.data()), (std::streamsize) size);
    if (!in) {
        return std::nullopt;
    }
    return bytes;
}

} // namespace

auto main(int argc, char** argv) -> int {
    // A short-lived tool: Tracy only when NGEN_TRACY=1 asks (its start-up alone takes 200 ms).
    profile::startTracyIfAsked();
    profile::registerThread("Main");
    bool vertices = false;
    bool fromServer = false;
    std::vector<std::string> names;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--vertices") {
            vertices = true;
        } else if (arg == "--id") {
            fromServer = true;
        } else if (arg.starts_with("--")) {
            std::println(stderr, "usage: ngen-packdump [--vertices] [--id] <file or id>...");
            return 3;
        } else {
            names.push_back(arg);
        }
    }
    if (names.empty()) {
        std::println(stderr, "usage: ngen-packdump [--vertices] [--id] <file or id>...");
        return 3;
    }

    AssetClient client;
    if (fromServer) {
        // The variant is the folder the binary is in, _out/<platform>/<config>/, as for ngen-view.
        std::error_code ec;
        auto bin = std::filesystem::canonical("/proc/self/exe", ec).parent_path();
        auto variant = bin.parent_path().filename().string() + "/" + bin.filename().string();
        if (auto connected = client.connect(variant); !connected) {
            std::println(stderr, "ngen-packdump: {}", connected.error());
            return 1;
        }
        client.request(names);
        client.wait(names);
    }

    int exitCode = 0;
    ClusterLodSummary summary;
    for (const auto& name : names) {
        std::optional<std::vector<std::byte>> bytes;
        if (fromServer) {
            if (auto asset = client.take(name)) {
                bytes = std::move(asset->bytes);
            } else {
                std::println(stderr, "ngen-packdump: {} failed", name);
                for (const auto& line : client.errors(name)) {
                    std::println(stderr, "  {}", line);
                }
                exitCode = 1;
                continue;
            }
        } else {
            bytes = readFile(name);
            if (!bytes) {
                std::println(stderr, "ngen-packdump: cannot read {}", name);
                exitCode = 1;
                continue;
            }
        }
        auto json = packJson(*bytes, vertices, summary);
        if (!json) {
            std::println(stderr, "ngen-packdump: {}: {}", name, json.error());
            exitCode = 1;
            continue;
        }
        Json out;
        out["name"] = name;
        out.update(*json);
        std::println("{}", out.dump(2));
    }
    if (summary.meshes > 1) {
        std::println("{}", summary.json().dump(2));
    }
    return exitCode;
}
