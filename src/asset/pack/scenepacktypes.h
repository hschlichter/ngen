#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The scene pack types, separate from their reader and writer (scenepack.h) so that code built as C++20, the USD packer among it, can
// fill them: OpenUSD's headers don't compile as C++23, and the reader uses std::expected.

inline constexpr uint32_t scenePackFormatVersion = 8;
inline constexpr size_t scenePackHeaderSize = 32;

enum class ScenePackKind : uint32_t {
    Layer = 1,
    Mesh = 2,
    Material = 3,
};

// An authored value, kept as USD typed it: `typeName` is the USD value type ("matrix4d", "float3", "token[]", "asset", …). Numbers (bools,
// integers and every floating-point component, row by row for matrices) go in `numbers`, tokens and strings in `strings`. An asset
// path is already an asset id, resolved by the packer against the file that authors it; empty when it doesn't resolve.
struct PackValue {
    std::string typeName;
    std::vector<double> numbers;
    std::vector<std::string> strings;

    auto operator==(const PackValue&) const -> bool = default;
};

struct PackAttribute {
    std::string name;
    PackValue value;

    auto operator==(const PackAttribute&) const -> bool = default;
};

// A relationship's targets, as authored (paths in the file's namespace), and its metadata the engine reads (`bindMaterialAs`).
struct PackRelationship {
    std::string name;
    std::vector<std::string> targets;
    std::string bindMaterialAs;

    auto operator==(const PackRelationship&) const -> bool = default;
};

enum class PlacementKind : uint32_t {
    Reference = 1,
    Payload = 2,
};

// A reference or payload a prim authors. `assetId` is the referenced file's id, empty for an internal reference (a prim in the same file);
// `primPath` is the target prim, empty for the file's default prim.
struct PackPlacement {
    PlacementKind kind = PlacementKind::Reference;
    std::string assetId;
    std::string primPath;

    auto operator==(const PackPlacement&) const -> bool = default;
};

enum class PrimSpecifier : uint32_t {
    Def = 1,
    Over = 2,
    Class = 3,
};

// One prim spec of the file and the opinions on it the engine uses (src/asset/README.md lists them). A spec inside a variant is a prim spec
// of its own at its variant path ("/asset{shape=a}", "/asset{shape=a}Geom"), after the prim that authors the variant set.
struct PackPrim {
    std::string path;
    PrimSpecifier specifier = PrimSpecifier::Over;
    std::string typeName;
    // The spec's list edit of its applied API schemas: those it adds, those it deletes from weaker opinions, and whether it is explicit, so
    // weaker opinions count for nothing.
    std::vector<std::string> apiSchemas;
    std::vector<std::string> deletedApiSchemas;
    bool explicitApiSchemas = false;
    int32_t active = -1; // -1 not authored, 0 false, 1 true
    int32_t instanceable = -1;
    std::string kind;
    std::vector<PackAttribute> attributes;
    std::vector<PackRelationship> relationships;
    std::vector<PackPlacement> placements;
    std::vector<std::string> variantSetNames;                           // the variant sets the spec adds (variantSetNames), as authored
    std::vector<std::pair<std::string, std::string>> variantSelections; // `variants`: a set's name and the variant selected, by name
    int64_t pointCount = -1;                                            // the number of `points` the spec authors (a mesh's, a point cloud's), -1 when it authors none
    std::string meshAsset;                                              // set when this spec defines geometry: "<file>#<path>"
    std::string materialAsset;                                          // set when this spec defines a material

    // Whether two specs author the same: a layer pack packed again compares its specs with these to say what changed.
    auto operator==(const PackPrim&) const -> bool = default;
};

struct PackWarning {
    std::string path; // the prim, or empty for the layer
    std::string text;
};

struct LayerPack {
    std::string upAxis;         // empty when not authored
    double metersPerUnit = 0.0; // 0 when not authored
    std::string defaultPrim;
    std::vector<std::string> sublayers; // asset ids, strongest first
    std::vector<PackPrim> prims;        // in the file's order, parents before children
    std::vector<PackWarning> warnings;
};

// The engine's vertex layout (types.h `Vertex`).
struct PackVertex {
    std::array<float, 3> position;
    std::array<float, 3> normal;
    std::array<float, 3> color;
    std::array<float, 2> texCoord;
};

// A range of the index buffer drawn with one material: a GeomSubset's faces, or the mesh's faces outside every subset (`subsetPath` empty).
// The material is the binding the engine resolves for the subset, or for the mesh. Its meshlets are a range of the mesh's, built from its
// faces alone, so a meshlet never mixes materials.
struct PackSubmesh {
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    std::string subsetPath;
    uint32_t meshletOffset = 0;
    uint32_t meshletCount = 0;
};

// At most this many vertices and triangles per meshlet: one mesh shader workgroup of 64 threads draws one meshlet.
inline constexpr uint32_t meshletMaxVertices = 64;
inline constexpr uint32_t meshletMaxTriangles = 124;

// A small piece of a submesh, drawn and culled as one: up to meshletMaxVertices vertices and meshletMaxTriangles triangles, with bounds.
struct PackMeshlet {
    uint32_t vertexOffset = 0;   // into MeshPack::meshletVertices
    uint32_t triangleOffset = 0; // into MeshPack::meshletTriangles
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    std::array<float, 3> center = {0.0f, 0.0f, 0.0f}; // bounding sphere, in the mesh's space
    float radius = 0.0f;
    std::array<int8_t, 4> cone = {0, 0, 0, 0}; // normal cone: axis xyz and cos(half angle), each as value * 127 (a cutoff of 127 culls nothing)
};

// Vertices are welded (bitwise-identical vertices merged). The meshlets index the vertices through meshletVertices (mesh vertex indices) and
// draw meshletTriangles: one word per triangle, three meshlet-local vertex indices in its low three bytes.
struct MeshPack {
    std::vector<PackVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<PackSubmesh> submeshes;
    std::vector<PackMeshlet> meshlets;
    std::vector<uint32_t> meshletVertices;
    std::vector<uint32_t> meshletTriangles;
    bool doubleSided = false;
    std::string uvSet;
    std::vector<std::string> uvSets;
    bool hasDisplayColor = false; // the colour a prim with no material shows (primvars:displayColor)
    std::array<float, 3> displayColor = {1.0f, 1.0f, 1.0f};
    std::array<float, 3> boundsMin = {0.0f, 0.0f, 0.0f};
    std::array<float, 3> boundsMax = {0.0f, 0.0f, 0.0f};
};

// A value can come from an interface input on the material. The pack keeps its default and the name for composition.
struct PackMaterialValue {
    std::string name;
    PackValue value;
    std::string interfaceInput;
};

// Only authored surface inputs have entries. Texture parameters include the UV transform and primvar reader.
struct PackMaterialInput {
    PackMaterialValue source;
    std::string output;
    std::string channel;
    std::vector<PackMaterialValue> parameters;
    std::string diagnostic;
    std::string interfaceDiagnostic;

    auto message() const -> std::string {
        std::string text = diagnostic;
        if (!interfaceDiagnostic.empty()) {
            if (!text.empty()) {
                text += " ";
            }
            text += interfaceDiagnostic;
        }
        if (output == "rgb" && channel == "r") {
            text = "The scalar input uses the red channel of outputs:rgb." + (text.empty() ? std::string{} : " " + text);
        }
        auto file = parameter("file");
        bool linearExr = file && !file->value.strings.empty() && file->value.strings.front().ends_with(".exr");
        if (file && !linearExr && (source.name == "normal" || source.name == "roughness" || source.name == "metallic" || source.name == "occlusion")) {
            auto space = parameter("sourceColorSpace");
            if (!space || space->value.strings.empty() || space->value.strings.front() != "raw") {
                if (!text.empty()) {
                    text += " ";
                }
                text += "The data texture uses sRGB. Use raw values for this input.";
            }
        }
        for (auto axis : {"wrapS", "wrapT"}) {
            auto field = parameter(axis);
            if (field && !field->value.strings.empty() && field->value.strings.front() == "black") {
                if (!text.empty()) {
                    text += " ";
                }
                text += std::string(axis) + " uses repeat instead of black.";
            }
        }
        return text;
    }

    auto parameter(const std::string& name) const -> const PackMaterialValue* {
        for (const auto& entry : parameters) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }
};

struct MaterialPack {
    std::vector<PackMaterialInput> inputs;

    auto input(const std::string& name) const -> const PackMaterialInput* {
        for (const auto& entry : inputs) {
            if (entry.source.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }

    auto scalar(const std::string& name, float fallback) const -> float {
        auto entry = input(name);
        return entry && entry->source.value.numbers.size() == 1 ? (float) entry->source.value.numbers.front() : fallback;
    }
};
