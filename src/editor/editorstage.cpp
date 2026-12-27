#include "editorstage.h"

#include "engineattributes.h"

#include <glm/gtc/matrix_transform.hpp>

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec3i.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/relationshipSpec.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <thread>
#include <type_traits>

PXR_NAMESPACE_USING_DIRECTIVE

using Json = nlohmann::json;

namespace {

// Arrays longer than this are listed by their length, not their values: a point instancer's positions aren't converted every frame.
constexpr size_t maxArrayValues = 256;

auto toGlm(const GfMatrix4d& m) -> glm::mat4 {
    // GfMatrix4d is row-major for row vectors and glm column-major for column vectors: the same numbers in the same places.
    glm::mat4 out(1.0f);
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            out[c][r] = (float) m[c][r];
        }
    }
    return out;
}

auto toGf(const glm::mat4& m) -> GfMatrix4d {
    GfMatrix4d out(1.0);
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            out[c][r] = m[c][r];
        }
    }
    return out;
}

auto nearlyEqual(const glm::mat4& a, const glm::mat4& b) -> bool {
    float largest = 1.0f;
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            largest = std::max(largest, std::abs(a[c][r]));
        }
    }
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            if (std::abs(a[c][r] - b[c][r]) > 1e-5f * largest) {
                return false;
            }
        }
    }
    return true;
}

// Translate, rotate (degrees, X then Y then Z as USD's rotateXYZ applies them) and scale of a matrix without shear or mirroring. Nullopt when
// the matrix has either, so it can't be said as the three.
auto decompose(const glm::mat4& m) -> std::optional<EditorTransform> {
    EditorTransform out;
    out.matrix = m;
    out.translate = glm::vec3(m[3]);
    out.scale = glm::vec3(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
    if (out.scale.x <= 0.0f || out.scale.y <= 0.0f || out.scale.z <= 0.0f) {
        return std::nullopt;
    }
    glm::mat4 rotation(1.0f);
    rotation[0] = glm::vec4(glm::vec3(m[0]) / out.scale.x, 0.0f);
    rotation[1] = glm::vec4(glm::vec3(m[1]) / out.scale.y, 0.0f);
    rotation[2] = glm::vec4(glm::vec3(m[2]) / out.scale.z, 0.0f);
    if (glm::determinant(glm::mat3(rotation)) < 0.0f) {
        return std::nullopt;
    }
    // rotateXYZ applies X first: the rotation is Rz * Ry * Rx for column vectors, whose third row is (-sin y, sin x cos y, cos x cos y).
    float y = std::asin(std::clamp(-rotation[0][2], -1.0f, 1.0f));
    float x = std::atan2(rotation[1][2], rotation[2][2]);
    float z = std::atan2(rotation[0][1], rotation[0][0]);
    out.rotate = glm::degrees(glm::vec3(x, y, z));
    auto rebuilt = composeTransform(out.translate, out.rotate, out.scale);
    if (!nearlyEqual(rebuilt, m)) {
        return std::nullopt;
    }
    return out;
}

// A layer's identifier as the editor names it: relative to the working directory, as an asset id.
// The children the editor lists: USD's default traversal but with prims whose payloads aren't loaded, which the editor opens with, so they can
// be loaded from the tree.
auto childPredicate() -> Usd_PrimFlagsConjunction {
    return UsdPrimIsActive && UsdPrimIsDefined && !UsdPrimIsAbstract;
}

// A layer's name: its identifier relative to the working directory, by the paths alone, as OpenUSD makes identifiers (the working directory
// and the path joined): a layer reached through a link is named through it, as the scene and its edits layer are. An identifier that isn't a
// path (an anonymous layer's) is its own name.
auto layerName(const std::string& identifier) -> std::string {
    std::filesystem::path path(identifier);
    if (!path.is_absolute()) {
        return identifier;
    }
    std::error_code error;
    auto here = std::filesystem::current_path(error);
    if (error) {
        return identifier;
    }
    auto relative = path.lexically_normal().lexically_relative(here.lexically_normal());
    return relative.empty() ? identifier : relative.generic_string();
}

// The value types the editor reads and authors: each element type, alone or as an array. `visit` is called with the element type and
// whether the type is its array; false when the type is none of them.
template <typename T, typename Visit>
auto visitIf(const TfType& type, Visit& visit) -> bool {
    if (type == TfType::Find<T>()) {
        visit(std::type_identity<T>{}, false);
        return true;
    }
    if (type == TfType::Find<VtArray<T>>()) {
        visit(std::type_identity<T>{}, true);
        return true;
    }
    return false;
}

template <typename Visit>
auto visitValueType(const TfType& type, Visit&& visit) -> bool {
    return visitIf<bool>(type, visit) || visitIf<int>(type, visit) || visitIf<unsigned int>(type, visit) || visitIf<int64_t>(type, visit) ||
           visitIf<float>(type, visit) || visitIf<double>(type, visit) || visitIf<TfToken>(type, visit) || visitIf<std::string>(type, visit) ||
           visitIf<SdfAssetPath>(type, visit) || visitIf<GfVec2f>(type, visit) || visitIf<GfVec3f>(type, visit) || visitIf<GfVec4f>(type, visit) ||
           visitIf<GfVec2d>(type, visit) || visitIf<GfVec3d>(type, visit) || visitIf<GfVec4d>(type, visit) || visitIf<GfVec2i>(type, visit) ||
           visitIf<GfVec3i>(type, visit);
}

// Whether an attribute's spec says nothing once its value is cleared: no field left but its declaration (type, custom, variability). Its
// metadata (colorSpace, interpolation, customData, documentation), time samples or connections keep it.
auto holdsOnlyDeclaration(const SdfAttributeSpecHandle& spec) -> bool {
    for (const auto& field : spec->GetLayer()->ListFields(spec->GetPath())) {
        if (field != SdfFieldKeys->TypeName && field != SdfFieldKeys->Custom && field != SdfFieldKeys->Variability) {
            return false;
        }
    }
    return true;
}

// A float as the double its shortest text reads as: 49.3, not 49.29999923706055; it converts back to the same float.
auto floatJson(float value) -> double {
    return std::stod(std::format("{}", value));
}

template <typename T>
auto elementJson(const T& value) -> Json {
    if constexpr (std::is_same_v<T, TfToken>) {
        return value.GetString();
    } else if constexpr (std::is_same_v<T, std::string>) {
        return value;
    } else if constexpr (std::is_same_v<T, SdfAssetPath>) {
        return value.GetAssetPath();
    } else if constexpr (std::is_same_v<T, float>) {
        return floatJson(value);
    } else if constexpr (std::is_arithmetic_v<T>) {
        return value;
    } else {
        auto out = Json::array();
        for (size_t i = 0; i < T::dimension; i++) {
            if constexpr (std::is_same_v<typename T::ScalarType, float>) {
                out.push_back(floatJson(value[i]));
            } else {
                out.push_back(value[i]);
            }
        }
        return out;
    }
}

template <typename T>
auto numberFrom(const Json& in) -> std::optional<T> {
    if (!in.is_number()) {
        return std::nullopt;
    }
    double number = in.get<double>();
    if constexpr (std::is_integral_v<T>) {
        // A whole number the type holds: casting one it doesn't is undefined.
        if (std::floor(number) != number) {
            return std::nullopt;
        }
        // [-2^digits, 2^digits) for a signed type, [0, 2^digits) for an unsigned one: both bounds are exact as doubles.
        double above = std::ldexp(1.0, std::numeric_limits<T>::digits);
        double below = std::numeric_limits<T>::is_signed ? -above : 0.0;
        if (number < below || number >= above) {
            return std::nullopt;
        }
    } else {
        if (!std::isfinite(number) || std::abs(number) > (double) std::numeric_limits<T>::max()) {
            return std::nullopt;
        }
    }
    return (T) number;
}

template <typename T>
auto elementFrom(const Json& in) -> std::optional<T> {
    if constexpr (std::is_same_v<T, bool>) {
        if (!in.is_boolean()) {
            return std::nullopt;
        }
        return in.get<bool>();
    } else if constexpr (std::is_arithmetic_v<T>) {
        return numberFrom<T>(in);
    } else if constexpr (std::is_same_v<T, TfToken>) {
        if (!in.is_string()) {
            return std::nullopt;
        }
        return TfToken(in.get<std::string>());
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!in.is_string()) {
            return std::nullopt;
        }
        return in.get<std::string>();
    } else if constexpr (std::is_same_v<T, SdfAssetPath>) {
        if (!in.is_string()) {
            return std::nullopt;
        }
        return SdfAssetPath(in.get<std::string>());
    } else {
        if (!in.is_array() || in.size() != T::dimension) {
            return std::nullopt;
        }
        T out;
        for (size_t i = 0; i < T::dimension; i++) {
            auto part = numberFrom<typename T::ScalarType>(in[i]);
            if (!part) {
                return std::nullopt;
            }
            out[i] = *part;
        }
        return out;
    }
}

// A value as JSON, when its type is one the editor reads; `count` is an array's length. An array longer than maxArrayValues is null.
auto valueJson(const VtValue& value, const TfType& type, size_t& count) -> std::optional<Json> {
    std::optional<Json> out;
    visitValueType(type, [&]<typename T>(std::type_identity<T>, bool array) {
        out = Json(nullptr);
        if (!array) {
            if (value.IsHolding<T>()) {
                out = elementJson(value.UncheckedGet<T>());
            }
            return;
        }
        if (!value.IsHolding<VtArray<T>>()) {
            return;
        }
        const auto& values = value.UncheckedGet<VtArray<T>>();
        count = values.size();
        if (count > maxArrayValues) {
            return;
        }
        auto list = Json::array();
        for (const auto& element : values) {
            list.push_back(elementJson(element));
        }
        out = list;
    });
    return out;
}

// JSON as a value of the type; nullopt with `error` saying why when it doesn't fit.
auto valueFrom(const Json& in, const SdfValueTypeName& typeName, std::string& error) -> std::optional<VtValue> {
    std::optional<VtValue> out;
    auto typeText = typeName.GetAsToken().GetString();
    bool known = visitValueType(typeName.GetType(), [&]<typename T>(std::type_identity<T>, bool array) {
        if (!array) {
            if (auto element = elementFrom<T>(in)) {
                out = VtValue(*element);
            } else {
                error = std::format("{} doesn't fit a {}", in.dump(), typeText);
            }
            return;
        }
        if (!in.is_array()) {
            error = std::format("a {} needs an array, not {}", typeText, in.dump());
            return;
        }
        VtArray<T> values;
        values.reserve(in.size());
        for (const auto& item : in) {
            auto element = elementFrom<T>(item);
            if (!element) {
                error = std::format("{} doesn't fit an element of a {}", item.dump(), typeText);
                return;
            }
            values.push_back(*element);
        }
        out = VtValue(values);
    });
    if (!known) {
        error = std::format("the editor doesn't author values of type {}", typeText);
    }
    return out;
}

} // namespace

auto composeTransform(const glm::vec3& translate, const glm::vec3& rotate, const glm::vec3& scale) -> glm::mat4 {
    auto radians = glm::radians(rotate);
    auto m = glm::translate(glm::mat4(1.0f), translate);
    m = glm::rotate(m, radians.z, glm::vec3(0.0f, 0.0f, 1.0f));
    m = glm::rotate(m, radians.y, glm::vec3(0.0f, 1.0f, 0.0f));
    m = glm::rotate(m, radians.x, glm::vec3(1.0f, 0.0f, 0.0f));
    return glm::scale(m, scale);
}

struct EditorSpecState {
    std::string layer; // the identifier
    SdfPath path;
    bool existed = false;
    SdfLayerRefPtr copy; // when it existed: an anonymous layer holding the prim's specs at the same path
    SdfPath missing;     // when it didn't: the highest prim at or above it that the layer had no spec for
};

struct EditorApplyState {
    struct Field {
        std::string layer; // the identifier
        SdfPath path;      // the prim
        TfToken field;
        bool had = false; // the layer held the field before
        VtValue before;
    };
    struct Spec {
        std::string layer;
        SdfPath path; // a prim the apply made (the highest one it made), or a property it made or changed
    };
    std::string edits;                             // the edits layer's identifier
    SdfLayerRefPtr editsBefore;                    // its content before
    std::vector<Field> fields;                     // a prim's fields written, as they were
    std::vector<Spec> createdPrims;                // removed on restore
    std::vector<Spec> createdProperties;           // removed on restore
    std::vector<Spec> changedProperties;           // put back from `backups` on restore
    std::map<std::string, SdfLayerRefPtr> backups; // per layer written: the properties it changed, as they were
};

namespace {

auto lowered(const std::string& text) -> std::string {
    std::string out = text;
    std::ranges::transform(out, out.begin(), [](unsigned char c) {
        return (char) std::tolower(c);
    });
    return out;
}

auto specifierName(SdfSpecifier specifier) -> const char* {
    switch (specifier) {
        case SdfSpecifierDef:
            return "def";
        case SdfSpecifierOver:
            return "over";
        case SdfSpecifierClass:
            return "class";
        case SdfNumSpecifiers:
            break;
    }
    return "def";
}

// The stage's edits layer when it is the edit target, so an edit of what the scene's layer stack authors goes there; null otherwise.
auto editsTarget(const UsdStageRefPtr& stage, const std::string& editsName) -> SdfLayerHandle {
    if (!stage || editsName.empty()) {
        return {};
    }
    auto root = stage->GetRootLayer();
    if (layerName(root->GetIdentifier()) != editsName || stage->GetEditTarget().GetLayer() != root) {
        return {};
    }
    return root;
}

auto inLayerStack(const UsdStageRefPtr& stage, const SdfLayerHandle& layer) -> bool {
    auto stack = stage->GetLayerStack(false);
    return std::ranges::find(stack, layer) != stack.end();
}

auto describeAttributeOn(const UsdStageRefPtr& stage, const UsdAttribute& attribute, const std::string& editsName) -> EditorAttribute {
    EditorAttribute out;
    out.name = attribute.GetName().GetString();
    auto typeName = attribute.GetTypeName();
    out.type = typeName.GetAsToken().GetString();
    VtValue value;
    attribute.Get(&value, UsdTimeCode::Default());
    auto json = valueJson(value, typeName.GetType(), out.count);
    out.editable = json.has_value() && out.count <= maxArrayValues;
    out.value = json ? *json : Json(nullptr);
    out.role = typeName.GetRole().GetString();
    VtTokenArray allowed;
    if (attribute.GetMetadata(SdfFieldKeys->AllowedTokens, &allowed)) {
        for (const auto& token : allowed) {
            out.allowedTokens.push_back(token.GetString());
        }
    }
    auto stack = attribute.GetPropertyStack(UsdTimeCode::Default());
    if (!stack.empty()) {
        out.authored = true;
        auto strongest = stack.front()->GetLayer();
        out.source = layerName(strongest->GetIdentifier());
        out.layer = out.source;
        out.specPath = stack.front()->GetPath().GetPrimPath().GetString();
        // What the scene's own layers author is edited in the edits layer; a referenced asset's file stays where it is.
        auto edits = editsTarget(stage, editsName);
        if (edits && (strongest == edits || inLayerStack(stage, strongest))) {
            out.layer = layerName(edits->GetIdentifier());
            out.specPath = attribute.GetPrim().GetPath().GetString();
        }
    } else {
        out.layer = layerName(stage->GetEditTarget().GetLayer()->GetIdentifier());
        out.specPath = attribute.GetPrim().GetPath().GetString();
    }
    return out;
}

// The stage's LOD heuristics, one per place one is authored (EditorStage::heuristics). Reads every prim: on the stage's thread after an open or a
// load, which hold the stage.
auto scanHeuristics(const UsdStageRefPtr& stage, const std::string& editsName) -> std::vector<EditorHeuristic> {
    std::vector<EditorHeuristic> out;
    if (!stage) {
        return out;
    }
    static const TfToken heuristicsName("lod:heuristics");
    static const TfToken domainName("lod:domain");
    static const std::array<const char*, 4> valueNames = {"thresholds", "blendThresholds", "streaming:unloadThresholds", "projectionMethod"};
    std::map<std::string, std::string> rootOf; // a heuristic's path: the first root naming it
    std::map<std::string, size_t> byAuthored;  // "<layer> <spec path>": the row
    std::vector<UsdPrim> found;
    auto range = UsdPrimRange(stage->GetPseudoRoot(), UsdTraverseInstanceProxies(childPredicate()));
    for (const auto& prim : range) {
        if (auto relationship = prim.GetRelationship(heuristicsName)) {
            SdfPathVector targets;
            relationship.GetForwardedTargets(&targets);
            for (const auto& target : targets) {
                rootOf.try_emplace(target.GetString(), prim.GetPath().GetString());
            }
        }
        auto type = prim.GetTypeName().GetString();
        if (type == "LODDistanceHeuristic" || type == "LODScreenSizeHeuristic") {
            found.push_back(prim);
        }
    }
    for (const auto& prim : found) {
        auto path = prim.GetPath().GetString();
        auto thresholds = prim.GetAttribute(TfToken("thresholds"));
        std::string layer;
        std::string specPath;
        if (thresholds) {
            auto described = describeAttributeOn(stage, thresholds, editsName);
            layer = described.layer;
            specPath = described.specPath;
        } else {
            layer = layerName(stage->GetEditTarget().GetLayer()->GetIdentifier());
            specPath = path;
        }
        auto key = layer + " " + specPath;
        auto known = byAuthored.find(key);
        if (known != byAuthored.end()) {
            auto& row = out[known->second];
            row.placements++;
            if (row.root.empty()) {
                if (auto root = rootOf.find(path); root != rootOf.end()) {
                    row.root = root->second;
                }
            }
            continue;
        }
        EditorHeuristic row;
        row.path = path;
        row.type = prim.GetTypeName().GetString();
        TfToken domain;
        if (auto attribute = prim.GetAttribute(domainName)) {
            attribute.Get(&domain);
        }
        row.domain = domain.GetString();
        row.placements = 1;
        row.layer = layer;
        row.specPath = specPath;
        if (auto root = rootOf.find(path); root != rootOf.end()) {
            row.root = root->second;
        }
        for (const auto* name : valueNames) {
            auto attribute = prim.GetAttribute(TfToken(name));
            if (attribute && attribute.HasValue()) {
                row.values.push_back(describeAttributeOn(stage, attribute, editsName));
            }
        }
        byAuthored[key] = out.size();
        out.push_back(std::move(row));
    }
    return out;
}

} // namespace

namespace {

// A prim's fields that aren't opinions Apply moves: what the spec is, and its children.
auto bookkeepingField(const TfToken& field) -> bool {
    return field == SdfFieldKeys->Specifier || field == SdfFieldKeys->TypeName || field == SdfChildrenKeys->PrimChildren ||
           field == SdfChildrenKeys->PropertyChildren || field == SdfChildrenKeys->VariantSetChildren;
}

// A list edit (references, payloads, inherits, API schemas): Apply can't move one without changing what composes.
auto listEdit(const VtValue& value) -> bool {
    return value.IsHolding<SdfReferenceListOp>() || value.IsHolding<SdfPayloadListOp>() || value.IsHolding<SdfPathListOp>() ||
           value.IsHolding<SdfTokenListOp>() || value.IsHolding<SdfStringListOp>();
}

// An attribute in the edits layer that clears the strongest opinion below it (EditorStage::clearAttribute).
auto clearMarked(const SdfPropertySpecHandle& spec) -> bool {
    auto data = spec->GetField(SdfFieldKeys->CustomData);
    if (!data.IsHolding<VtDictionary>()) {
        return false;
    }
    const auto* marked = data.UncheckedGet<VtDictionary>().GetValueAtPath("ngen:clear");
    return marked != nullptr && marked->IsHolding<bool>() && marked->UncheckedGet<bool>();
}

auto anyJson(const VtValue& value) -> Json {
    if (value.IsHolding<std::string>()) {
        return value.UncheckedGet<std::string>();
    }
    if (value.IsHolding<TfToken>()) {
        return value.UncheckedGet<TfToken>().GetString();
    }
    // A matrix (a camera's xformOp:transform) as USD writes one: 4 rows of 4.
    if (value.IsHolding<GfMatrix4d>()) {
        const auto& matrix = value.UncheckedGet<GfMatrix4d>();
        auto rows = Json::array();
        for (int r = 0; r < 4; r++) {
            rows.push_back({matrix[r][0], matrix[r][1], matrix[r][2], matrix[r][3]});
        }
        return rows;
    }
    size_t count = 0;
    auto json = valueJson(value, value.GetType(), count);
    return json ? *json : Json(nullptr);
}

// A prim on the stage, or one inside a payload not loaded, which loading brings: an opinion on it isn't stale.
auto reachable(const UsdStageRefPtr& stage, const SdfPath& path) -> bool {
    if (stage->GetPrimAtPath(path)) {
        return true;
    }
    for (auto at = path.GetParentPath(); !at.IsEmpty() && at != SdfPath::AbsoluteRootPath(); at = at.GetParentPath()) {
        auto prim = stage->GetPrimAtPath(at);
        if (!prim) {
            continue;
        }
        for (auto up = prim; up && !up.IsPseudoRoot(); up = up.GetParent()) {
            if (up.HasAuthoredPayloads() && !up.IsLoaded()) {
                return true;
            }
        }
        return false;
    }
    return false;
}

// Removes a prim spec from its layer.
auto removePrimSpec(const SdfLayerHandle& layer, const SdfPath& path) -> void {
    auto spec = layer->GetPrimAtPath(path);
    if (!spec) {
        return;
    }
    auto parent = path.GetParentPath();
    if (parent == SdfPath::AbsoluteRootPath()) {
        layer->RemoveRootPrim(spec);
    } else if (auto parentSpec = layer->GetPrimAtPath(parent)) {
        parentSpec->RemoveNameChild(spec);
    }
}

// Removes the overs left with nothing in them, children first, so each goes as an inert spec and the stage recomposes nothing for it; and
// the prims the layer defines (a camera the editor added) left with nothing, unless `keepDefined` keeps one.
auto pruneEmptyOvers(const SdfLayerHandle& layer, const SdfPrimSpecHandle& spec, const std::function<bool(const SdfPath&)>& keepDefined) -> void {
    std::vector<SdfPrimSpecHandle> children;
    for (const auto& child : spec->GetNameChildren()) {
        children.push_back(child);
    }
    for (const auto& child : children) {
        pruneEmptyOvers(layer, child, keepDefined);
    }
    if (!spec->GetNameChildren().empty() || !spec->GetProperties().empty()) {
        return;
    }
    if (spec->GetSpecifier() == SdfSpecifierOver) {
        if (!spec->GetTypeName().IsEmpty()) {
            return;
        }
    } else if (keepDefined(spec->GetPath())) {
        return;
    }
    for (const auto& field : spec->ListFields()) {
        if (!bookkeepingField(field)) {
            return;
        }
    }
    removePrimSpec(layer, spec->GetPath());
}

// One opinion in the edits layer and the layer Apply puts it in.
struct PendingEntry {
    EditorPending out;
    SdfPath prim;
    TfToken name;           // the property's name, or the prim's field
    std::string variantSet; // a variant selection's set
    SdfLayerHandle destination;
};

} // namespace

struct EditorStage::Impl {
    UsdStageRefPtr stage;
    uint64_t revision = 0;
    // The work running on its own thread, which holds the stage (`working`) until poll() sees it done and takes it back.
    std::optional<EditorStageWork> work;
    std::thread worker;
    std::atomic<bool> workDone = false;
    UsdStageRefPtr working;
    std::optional<std::string> workError;
    double workMs = 0.0;
    std::chrono::steady_clock::time_point workStart;

    ~Impl() {
        if (worker.joinable()) {
            worker.join();
        }
    }

    // Hands the stage to a thread that runs `job` on it; `job` returns the stage it ends with and may set `workError`.
    template <typename Job>
    auto run(EditorStageWork started, Job job) -> void {
        work = std::move(started);
        workDone = false;
        workScanned = false;
        workEditsMade = false;
        workError.reset();
        workStart = std::chrono::steady_clock::now();
        worker = std::thread([this, held = std::move(stage), job = std::move(job)]() mutable {
            auto start = std::chrono::steady_clock::now();
            working = job(std::move(held));
            workMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            workDone.store(true, std::memory_order_release);
        });
        stage = nullptr;
    }
    // Layers outside the layer stack that an attribute edit wrote to, by identifier: listed with the stack's, so they are seen and saved.
    std::map<std::string, SdfLayerRefPtr> outside;
    // The edits layer and the scene, as asset ids (relative to the working directory); the edits layer's empty when the scene was opened
    // without one. Set on the main thread when an open starts.
    std::string editsName;
    std::string sceneName;
    // Work that read the heuristics again (an open, a load), so poll() takes them; a save doesn't.
    bool workScanned = false;
    // The open made the edits layer (it wasn't there).
    bool workEditsMade = false;
    // The stage's heuristics: read on the stage's thread after an open or a load (workHeuristics, taken by poll()), their values read again
    // after an edit under them, and all of them again when an edit may have changed which prims there are (a variant).
    std::vector<EditorHeuristic> heuristicRows;
    std::vector<EditorHeuristic> workHeuristics;
    double workHeuristicsMs = 0.0;
    double heuristicsMs = 0.0;
    bool heuristicsStale = false;
    uint64_t heuristicsRevision = 0;

    // Reads again the values of the heuristics at or under a path, on the stage or where they are authored.
    auto refreshHeuristics(const SdfPath& under) -> void {
        bool changed = false;
        for (auto& row : heuristicRows) {
            bool at = SdfPath::IsValidPathString(row.path) && SdfPath(row.path).HasPrefix(under);
            bool authored = SdfPath::IsValidPathString(row.specPath) && SdfPath(row.specPath).HasPrefix(under);
            if (!at && !authored) {
                continue;
            }
            auto prim = primAt(row.path);
            if (!prim) {
                continue;
            }
            for (auto& value : row.values) {
                if (auto attribute = prim.GetAttribute(TfToken(value.name))) {
                    value = describeAttribute(attribute);
                }
            }
            changed = true;
        }
        if (changed) {
            heuristicsRevision++;
        }
    }

    // After work on the stage's thread: its heuristics, read there.
    auto scanOnWorker(const UsdStageRefPtr& scanned) -> void {
        auto start = std::chrono::steady_clock::now();
        workHeuristics = scanHeuristics(scanned, editsName);
        workScanned = true;
        workHeuristicsMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    auto primAt(const std::string& path) const -> UsdPrim {
        if (!stage || !SdfPath::IsValidPathString(path)) {
            return {};
        }
        return stage->GetPrimAtPath(SdfPath(path));
    }

    auto layerStack() const -> SdfLayerHandleVector {
        if (!stage) {
            return {};
        }
        return stage->GetLayerStack(false);
    }

    auto findLayer(const std::string& layer) const -> SdfLayerHandle {
        for (const auto& handle : layerStack()) {
            if (handle->GetIdentifier() == layer || layerName(handle->GetIdentifier()) == layer) {
                return handle;
            }
        }
        if (!stage) {
            return {};
        }
        for (const auto& handle : stage->GetUsedLayers()) {
            if (handle->GetIdentifier() == layer || layerName(handle->GetIdentifier()) == layer) {
                return handle;
            }
        }
        return {};
    }

    // The edits layer: the stage's root when the scene was opened with one.
    auto editsHandle() const -> SdfLayerHandle {
        if (!stage || editsName.empty()) {
            return {};
        }
        auto root = stage->GetRootLayer();
        if (layerName(root->GetIdentifier()) != editsName) {
            return {};
        }
        return root;
    }

    // The opinions in the edits layer, each with the layer Apply puts it in: the strongest below the edits layer that holds the same field
    // (a clear: the value it clears), else the scene's root.
    auto pending() const -> std::vector<PendingEntry> {
        std::vector<PendingEntry> out;
        auto edits = editsHandle();
        if (!edits) {
            return out;
        }
        auto stack = stage->GetLayerStack(false);
        auto scene = findLayer(sceneName);
        auto below = [&](const std::function<bool(const SdfLayerHandle&)>& holds) -> SdfLayerHandle {
            for (const auto& layer : stack) {
                if (layer != edits && holds(layer)) {
                    return layer;
                }
            }
            return scene;
        };
        std::function<void(const SdfPrimSpecHandle&)> visit = [&](const SdfPrimSpecHandle& spec) {
            auto path = spec->GetPath();
            bool stale = !reachable(stage, path);
            auto add = [&](PendingEntry entry) {
                entry.prim = path;
                entry.out.path = path.GetString();
                entry.out.stale = stale;
                if (entry.destination) {
                    entry.out.layer = layerName(entry.destination->GetIdentifier());
                }
                out.push_back(std::move(entry));
            };
            for (const auto& field : spec->ListFields()) {
                if (bookkeepingField(field)) {
                    continue;
                }
                if (field == SdfFieldKeys->VariantSelection) {
                    for (const auto& [set, variant] : spec->GetVariantSelections()) {
                        PendingEntry entry;
                        entry.name = field;
                        entry.variantSet = set;
                        entry.out.field = std::format("variantSelection:{}", set);
                        entry.out.value = variant;
                        entry.destination = below([&path, &set](const SdfLayerHandle& layer) {
                            auto other = layer->GetPrimAtPath(path);
                            if (!other) {
                                return false;
                            }
                            auto selections = other->GetVariantSelections();
                            return selections.find(set) != selections.end();
                        });
                        add(std::move(entry));
                    }
                    continue;
                }
                auto value = spec->GetField(field);
                PendingEntry entry;
                entry.name = field;
                entry.out.field = field.GetString();
                entry.out.value = anyJson(value);
                if (listEdit(value)) {
                    entry.out.error = std::format("{} on {} is a list edit, which Apply can't move: edit it in its layer", field.GetString(), path.GetString());
                }
                entry.destination = below([&path, &field](const SdfLayerHandle& layer) {
                    return layer->HasField(path, field);
                });
                add(std::move(entry));
            }
            if (!spec->GetVariantSets().empty()) {
                PendingEntry entry;
                entry.name = SdfChildrenKeys->VariantSetChildren;
                entry.out.field = "variantSets";
                entry.out.error = std::format("{} has variant sets in the edits layer, which Apply can't move: author them in a layer of the scene", path.GetString());
                add(std::move(entry));
            }
            for (const auto& property : spec->GetProperties()) {
                PendingEntry entry;
                entry.name = property->GetNameToken();
                entry.out.field = property->GetName();
                entry.out.property = true;
                auto propertyPath = property->GetPath();
                if (auto attribute = edits->GetAttributeAtPath(propertyPath)) {
                    entry.out.clear = clearMarked(property);
                    entry.out.value = attribute->HasDefaultValue() ? anyJson(attribute->GetDefaultValue()) : Json(nullptr);
                } else if (auto relationship = edits->GetRelationshipAtPath(propertyPath)) {
                    auto targets = Json::array();
                    for (const auto& target : relationship->GetTargetPathList().GetAppliedItems()) {
                        targets.push_back(target.GetString());
                    }
                    entry.out.value = targets;
                }
                bool clear = entry.out.clear;
                entry.destination = below([&propertyPath, clear](const SdfLayerHandle& layer) {
                    if (clear) {
                        return layer->HasField(propertyPath, SdfFieldKeys->Default);
                    }
                    return static_cast<bool>(layer->GetPropertyAtPath(propertyPath));
                });
                add(std::move(entry));
            }
            for (const auto& child : spec->GetNameChildren()) {
                visit(child);
            }
        };
        for (const auto& root : edits->GetRootPrims()) {
            visit(root);
        }
        for (auto& entry : out) {
            if (!entry.out.stale) {
                entry.out.before = valueBelow(entry, edits);
            }
        }
        return out;
    }

    // What an opinion of the edits layer hides: the value of the strongest opinion below it, in the layer stack or across an arc; for an
    // attribute no layer below authors, the schema's fallback. Null when there is neither, or for a relationship.
    auto valueBelow(const PendingEntry& entry, const SdfLayerHandle& edits) const -> Json {
        auto prim = stage->GetPrimAtPath(entry.prim);
        if (!prim) {
            return nullptr;
        }
        if (entry.out.property) {
            auto attribute = prim.GetAttribute(entry.name);
            if (!attribute) {
                return nullptr;
            }
            for (const auto& spec : attribute.GetPropertyStack(UsdTimeCode::Default())) {
                if (spec->GetLayer() != edits && spec->HasDefaultValue()) {
                    return anyJson(spec->GetDefaultValue());
                }
            }
            VtValue fallback;
            if (prim.GetPrimDefinition().GetAttributeFallbackValue(entry.name, &fallback)) {
                return anyJson(fallback);
            }
            return nullptr;
        }
        for (const auto& spec : prim.GetPrimStack()) {
            if (spec->GetLayer() == edits) {
                continue;
            }
            if (!entry.variantSet.empty()) {
                auto selections = spec->GetVariantSelections();
                auto found = selections.find(entry.variantSet);
                if (found != selections.end()) {
                    return found->second;
                }
                continue;
            }
            if (spec->HasField(entry.name)) {
                return anyJson(spec->GetField(entry.name));
            }
        }
        return nullptr;
    }

    // What the stage composes for an opinion's field, at the default time.
    auto composed(const PendingEntry& entry) const -> VtValue {
        auto prim = stage->GetPrimAtPath(entry.prim);
        if (!prim) {
            return {};
        }
        if (entry.out.property) {
            if (auto attribute = prim.GetAttribute(entry.name)) {
                VtValue value;
                attribute.Get(&value, UsdTimeCode::Default());
                return value;
            }
            if (auto relationship = prim.GetRelationship(entry.name)) {
                SdfPathVector targets;
                relationship.GetTargets(&targets);
                return VtValue(targets);
            }
            return {};
        }
        if (!entry.variantSet.empty()) {
            return VtValue(prim.GetVariantSet(entry.variantSet).GetVariantSelection());
        }
        VtValue value;
        prim.GetMetadata(entry.name, &value);
        return value;
    }

    // Moves one opinion from the edits layer into its destination, noting in `state` what the destination held before.
    auto moveOpinion(const SdfLayerHandle& edits, const PendingEntry& entry, EditorApplyState& state) -> void {
        const auto& destination = entry.destination;
        auto id = destination->GetIdentifier();
        // The prim's spec in the destination: made when it has none, an over, or what the edits layer defines.
        if (!destination->GetPrimAtPath(entry.prim)) {
            auto missing = entry.prim;
            for (auto parent = missing.GetParentPath(); parent != SdfPath::AbsoluteRootPath() && !destination->GetPrimAtPath(parent); parent = parent.GetParentPath()) {
                missing = parent;
            }
            state.createdPrims.push_back({.layer = id, .path = missing});
            SdfCreatePrimInLayer(destination, entry.prim);
            for (auto at = entry.prim; at.HasPrefix(missing); at = at.GetParentPath()) {
                auto defined = edits->GetPrimAtPath(at);
                auto made = destination->GetPrimAtPath(at);
                if (defined && made && defined->GetSpecifier() != SdfSpecifierOver) {
                    made->SetSpecifier(defined->GetSpecifier());
                    made->SetTypeName(defined->GetTypeName());
                }
                if (at == missing) {
                    break;
                }
            }
        }
        auto primSpec = destination->GetPrimAtPath(entry.prim);
        auto editsPrim = edits->GetPrimAtPath(entry.prim);
        if (entry.out.property) {
            auto path = entry.prim.AppendProperty(entry.name);
            auto existing = destination->GetPropertyAtPath(path);
            if (existing) {
                bool noted = std::ranges::any_of(state.changedProperties, [&id, &path](const EditorApplyState::Spec& spec) {
                    return spec.layer == id && spec.path == path;
                });
                if (!noted) {
                    auto& backup = state.backups[id];
                    if (!backup) {
                        backup = SdfLayer::CreateAnonymous("editorapply.usda");
                    }
                    SdfCreatePrimInLayer(backup, entry.prim);
                    SdfCopySpec(destination, path, backup, path);
                    state.changedProperties.push_back({.layer = id, .path = path});
                }
            } else if (!entry.out.clear) {
                state.createdProperties.push_back({.layer = id, .path = path});
            }
            if (entry.out.clear) {
                auto attribute = destination->GetAttributeAtPath(path);
                if (attribute && attribute->HasDefaultValue()) {
                    attribute->ClearDefaultValue();
                    if (holdsOnlyDeclaration(attribute)) {
                        primSpec->RemoveProperty(attribute);
                    }
                }
            } else if (!existing) {
                SdfCopySpec(edits, path, destination, path);
            } else {
                for (const auto& field : edits->ListFields(path)) {
                    if (field == SdfFieldKeys->TypeName || field == SdfFieldKeys->Custom || field == SdfFieldKeys->Variability || TfStringEndsWith(field.GetString(), "Children")) {
                        continue;
                    }
                    destination->SetField(path, field, edits->GetField(path, field));
                }
            }
            editsPrim->RemoveProperty(edits->GetPropertyAtPath(path));
            return;
        }
        bool noted = std::ranges::any_of(state.fields, [&id, &entry](const EditorApplyState::Field& field) {
            return field.layer == id && field.path == entry.prim && field.field == entry.name;
        });
        if (!noted) {
            state.fields.push_back({
                .layer = id,
                .path = entry.prim,
                .field = entry.name,
                .had = destination->HasField(entry.prim, entry.name),
                .before = destination->GetField(entry.prim, entry.name),
            });
        }
        if (!entry.variantSet.empty()) {
            primSpec->SetVariantSelection(entry.variantSet, entry.out.value.get<std::string>());
            editsPrim->GetVariantSelections().erase(entry.variantSet);
            return;
        }
        destination->SetField(entry.prim, entry.name, edits->GetField(entry.prim, entry.name));
        edits->EraseField(entry.prim, entry.name);
    }

    // A clear of the strongest opinion below the edits layer, which only Apply can remove from its layer: the edits layer authors the value
    // the next weaker opinion gives (a value block when only the fallback is left), marked as a clear.
    auto clearBelowEdits(const UsdPrim& prim, const std::string& name) -> std::optional<std::string> {
        auto edits = editsHandle();
        auto attribute = prim.GetAttribute(TfToken(name));
        if (!edits || !attribute) {
            return std::format("{} has no attribute {}", prim.GetPath().GetString(), name);
        }
        std::vector<SdfPropertySpecHandle> below;
        for (const auto& spec : attribute.GetPropertyStack(UsdTimeCode::Default())) {
            if (spec->GetLayer() != edits) {
                below.push_back(spec);
            }
        }
        if (below.empty()) {
            return std::format("no layer below the edits layer authors {}.{}", prim.GetPath().GetString(), name);
        }
        if (!inLayerStack(stage, below.front()->GetLayer())) {
            return std::format("{}.{} is authored in {}, a referenced asset's file: clear it there", prim.GetPath().GetString(), name, layerName(below.front()->GetLayer()->GetIdentifier()));
        }
        // What shows once the opinion is gone: the next weaker value, else the schema's fallback (authored as a value, since a blocked
        // attribute reads as having none), else a block.
        std::optional<VtValue> shown;
        for (size_t i = 1; i < below.size(); i++) {
            if (below[i]->HasDefaultValue()) {
                shown = below[i]->GetDefaultValue();
                break;
            }
        }
        if (!shown) {
            VtValue fallback;
            if (prim.GetPrimDefinition().GetAttributeFallbackValue(TfToken(name), &fallback)) {
                shown = fallback;
            } else {
                shown = VtValue(SdfValueBlock());
            }
        }
        auto path = prim.GetPath();
        {
            SdfChangeBlock block;
            auto primSpec = SdfCreatePrimInLayer(edits, path);
            if (!primSpec) {
                return std::format("OpenUSD can't make a spec for {} in the edits layer", path.GetString());
            }
            auto spec = edits->GetAttributeAtPath(path.AppendProperty(TfToken(name)));
            if (!spec) {
                spec = SdfAttributeSpec::New(primSpec, name, attribute.GetTypeName(), attribute.GetVariability(), attribute.IsCustom());
            }
            if (!spec || !spec->SetDefaultValue(*shown)) {
                return std::format("OpenUSD can't author the clear of {}.{} in the edits layer", path.GetString(), name);
            }
            spec->SetCustomData("ngen", VtValue(VtDictionary{{"clear", VtValue(true)}}));
        }
        refreshHeuristics(path);
        revision++;
        return std::nullopt;
    }

    auto describeAttribute(const UsdAttribute& attribute) const -> EditorAttribute {
        return describeAttributeOn(stage, attribute, editsName);
    }

    auto describe(const UsdPrim& prim) const -> EditorPrim {
        EditorPrim out;
        out.path = prim.GetPath().GetString();
        out.name = prim.GetName().GetString();
        out.type = prim.GetTypeName().GetString();
        out.xformable = prim.IsA<UsdGeomXformable>();
        out.instance = prim.IsInstance();
        out.active = prim.IsActive();
        if (!prim.IsInstance()) {
            for (const auto& child : prim.GetFilteredChildren(childPredicate())) {
                (void) child;
                out.childCount++;
            }
        }
        out.hasChildren = out.childCount > 0;
        out.payload = prim.HasAuthoredPayloads();
        out.loaded = !out.payload || prim.IsLoaded();
        out.references = prim.HasAuthoredReferences();
        out.variants = prim.HasVariantSets();
        if (auto spec = stage->GetEditTarget().GetPrimSpecForScenePath(prim.GetPath())) {
            out.over = spec->GetSpecifier() == SdfSpecifierOver;
        }
        UsdGeomImageable imageable(prim);
        if (imageable) {
            out.imageable = true;
            TfToken visibility;
            imageable.GetVisibilityAttr().Get(&visibility);
            out.visible = visibility != UsdGeomTokens->invisible;
            out.shown = imageable.ComputeVisibility() != UsdGeomTokens->invisible;
        }
        return out;
    }
};

EditorStage::EditorStage() : impl(std::make_unique<Impl>()) {
}

EditorStage::~EditorStage() = default;

namespace {

// The scene's stage metadata, which a stage reads from its root layer only: the edits layer carries the scene's.
auto stageMetadataKeys() -> std::vector<TfToken> {
    return {
        UsdGeomTokens->upAxis,
        UsdGeomTokens->metersPerUnit,
        TfToken("kilogramsPerUnit"),
        SdfFieldKeys->DefaultPrim,
        SdfFieldKeys->TimeCodesPerSecond,
        SdfFieldKeys->FramesPerSecond,
        SdfFieldKeys->StartTimeCode,
        SdfFieldKeys->EndTimeCode,
    };
}

// Makes the edits layer when it isn't there, and keeps it a layer over the scene: its one sublayer the scene (by a path relative to it), its
// stage metadata the scene's. Saved when that changed anything; the opinions in it are kept. `scene` needs only its metadata read.
auto prepareEditsLayer(const SdfLayerRefPtr& scene, const std::string& scenePath, const std::string& editsPath, bool& made) -> std::optional<std::string> {
    std::error_code error;
    auto file = std::filesystem::absolute(editsPath, error);
    std::filesystem::create_directories(file.parent_path(), error);
    if (error) {
        return std::format("can't make the directory of the edits layer {}: {}", editsPath, error.message());
    }
    made = !std::filesystem::exists(file);
    auto layer = made ? SdfLayer::CreateNew(editsPath) : SdfLayer::FindOrOpen(editsPath);
    if (!layer) {
        return std::format("OpenUSD can't {} the edits layer {}", made ? "make" : "open", editsPath);
    }
    // The scene named from the edits layer's folder by the two paths alone, as the asset server names files: nothing on disk is looked up,
    // so a scene reached through a link is named through it.
    auto sublayer = std::filesystem::path(scenePath).lexically_normal().lexically_relative(std::filesystem::path(editsPath).parent_path().lexically_normal()).generic_string();
    if (sublayer.empty()) {
        return std::format("can't name {} relative to the edits layer {}", scenePath, editsPath);
    }
    if (layer->GetSubLayerPaths().size() != 1 || layer->GetSubLayerPaths()[0] != sublayer) {
        layer->SetSubLayerPaths({sublayer});
    }
    auto root = SdfPath::AbsoluteRootPath();
    for (const auto& key : stageMetadataKeys()) {
        if (scene->HasField(root, key)) {
            auto value = scene->GetField(root, key);
            if (layer->GetField(root, key) != value) {
                layer->SetField(root, key, value);
            }
        } else if (layer->HasField(root, key)) {
            layer->EraseField(root, key);
        }
    }
    if (layer->IsDirty() && !layer->Save()) {
        return std::format("OpenUSD can't save the edits layer {}", editsPath);
    }
    return std::nullopt;
}

} // namespace

auto EditorStage::beginOpen(const std::string& path, const std::string& editsLayer) -> std::optional<std::string> {
    if (auto running = busy()) {
        return std::format("the stage is busy {}", *running);
    }
    if (!std::filesystem::exists(path)) {
        return std::format("{} doesn't exist (paths are relative to the working directory)", path);
    }
    // The edits layer is made here, before the open, from the scene's metadata alone (no prim is read): a view started with the open asks
    // for it at once.
    bool made = false;
    if (!editsLayer.empty()) {
        auto header = SdfLayer::OpenAsAnonymous(path, true);
        if (!header) {
            return std::format("OpenUSD can't read {}", path);
        }
        if (auto error = prepareEditsLayer(header, path, editsLayer, made)) {
            return error;
        }
    }
    impl->outside.clear();
    impl->editsName = editsLayer;
    impl->sceneName = path;
    impl->revision++;
    impl->run({.kind = EditorStageWork::Kind::Open, .path = path}, [this, path, editsLayer, made](UsdStageRefPtr old) -> UsdStageRefPtr {
        // A stage with payloads loaded takes seconds to let go: here, not on the main thread.
        old.Reset();
        impl->workEditsMade = made;
        auto root = editsLayer.empty() ? path : editsLayer;
        auto stage = UsdStage::Open(root, UsdStage::LoadNone);
        if (!stage) {
            impl->workError = std::format("OpenUSD can't open {}", root);
            return nullptr;
        }
        impl->scanOnWorker(stage);
        return stage;
    });
    return std::nullopt;
}

auto EditorStage::beginSave(const std::vector<std::string>& names) -> std::optional<std::string> {
    if (auto running = busy()) {
        return std::format("the stage is busy {}", *running);
    }
    std::vector<SdfLayerRefPtr> handles;
    std::string list;
    for (const auto& name : names) {
        auto handle = impl->findLayer(name);
        if (!handle) {
            return std::format("{} isn't a layer the stage uses", name);
        }
        handles.emplace_back(handle);
        list += (list.empty() ? "" : ", ") + layerName(handle->GetIdentifier());
    }
    impl->revision++;
    impl->run({.kind = EditorStageWork::Kind::Save, .path = list}, [this, handles](UsdStageRefPtr stage) -> UsdStageRefPtr {
        for (const auto& handle : handles) {
            if (!handle->Save()) {
                impl->workError = std::format("OpenUSD can't save {}", layerName(handle->GetIdentifier()));
            }
        }
        return stage;
    });
    return std::nullopt;
}

auto EditorStage::beginLoad(const std::string& path, bool load) -> std::optional<std::string> {
    if (auto running = busy()) {
        return std::format("the stage is busy {}", *running);
    }
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::format("no prim at {}", path);
    }
    if (prim.IsInstanceProxy()) {
        return std::format("{} is inside an instance: load the instance", path);
    }
    auto at = prim.GetPath();
    impl->run({.kind = load ? EditorStageWork::Kind::Load : EditorStageWork::Kind::Unload, .path = path}, [this, at, load](UsdStageRefPtr stage) -> UsdStageRefPtr {
        if (load) {
            stage->Load(at);
        } else {
            stage->Unload(at);
        }
        impl->scanOnWorker(stage);
        return stage;
    });
    return std::nullopt;
}

auto EditorStage::poll() -> std::optional<EditorStageWork> {
    if (!impl->work || !impl->workDone.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    impl->worker.join();
    impl->stage = std::move(impl->working);
    impl->working = nullptr;
    auto done = std::move(*impl->work);
    impl->work.reset();
    done.error = impl->workError;
    done.ms = impl->workMs;
    done.editsMade = impl->workEditsMade;
    if (impl->workScanned) {
        impl->heuristicRows = std::move(impl->workHeuristics);
        impl->workHeuristics.clear();
        impl->heuristicsMs = impl->workHeuristicsMs;
        impl->heuristicsStale = false;
        impl->heuristicsRevision++;
    }
    impl->revision++;
    return done;
}

auto EditorStage::busy() const -> std::optional<std::string> {
    if (!impl->work) {
        return std::nullopt;
    }
    switch (impl->work->kind) {
        case EditorStageWork::Kind::Load:
            return std::format("loading {}", impl->work->path);
        case EditorStageWork::Kind::Unload:
            return std::format("unloading {}", impl->work->path);
        case EditorStageWork::Kind::Save:
            return std::format("saving {}", impl->work->path);
        case EditorStageWork::Kind::Open:
            break;
    }
    return std::format("opening {}", impl->work->path);
}

auto EditorStage::busyMs() const -> double {
    if (!impl->work) {
        return 0.0;
    }
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - impl->workStart).count();
}

auto EditorStage::isOpen() const -> bool {
    return impl->stage != nullptr;
}

auto EditorStage::revision() const -> uint64_t {
    return impl->revision;
}

auto EditorStage::layers() const -> std::vector<EditorLayer> {
    std::vector<EditorLayer> out;
    if (!impl->stage) {
        return out;
    }
    auto target = impl->stage->GetEditTarget().GetLayer();
    // The nesting, walked from the root through each layer's sublayers: the depth and the parent of each layer reached.
    struct Place {
        int depth = 0;
        std::string parent;
    };
    std::map<std::string, Place> places;
    auto root = impl->stage->GetRootLayer();
    bool editsRoot = impl->editsHandle() == root;
    std::function<void(const SdfLayerHandle&, int)> walk = [&](const SdfLayerHandle& layer, int depth) {
        for (const auto& path : layer->GetSubLayerPaths()) {
            auto sublayer = SdfLayer::FindRelativeToLayer(layer, path);
            if (!sublayer || places.contains(sublayer->GetIdentifier())) {
                continue;
            }
            // The scene under its edits layer stays at the root's depth: the edits layer is the editor's, over the scene.
            int below = editsRoot && layer == root ? depth : depth + 1;
            places[sublayer->GetIdentifier()] = {.depth = below, .parent = layerName(layer->GetIdentifier())};
            walk(sublayer, below);
        }
    };
    places[root->GetIdentifier()] = {};
    walk(root, 0);
    for (const auto& layer : impl->layerStack()) {
        EditorLayer entry;
        entry.identifier = layer->GetIdentifier();
        entry.name = layerName(entry.identifier);
        entry.dirty = layer->IsDirty();
        entry.editTarget = layer == target;
        entry.edits = !impl->editsName.empty() && layer == impl->stage->GetRootLayer() && entry.name == impl->editsName;
        if (auto place = places.find(entry.identifier); place != places.end()) {
            entry.depth = place->second.depth;
            entry.parent = place->second.parent;
        }
        out.push_back(std::move(entry));
    }
    for (const auto& [identifier, layer] : impl->outside) {
        bool listed = std::ranges::any_of(out, [&identifier](const EditorLayer& entry) {
            return entry.identifier == identifier;
        });
        if (listed) {
            continue;
        }
        out.push_back({.identifier = identifier, .name = layerName(identifier), .dirty = layer->IsDirty(), .editTarget = false, .inLayerStack = false});
    }
    return out;
}

auto EditorStage::setEditTarget(const std::string& layer) -> std::optional<std::string> {
    for (const auto& entry : layers()) {
        if (entry.inLayerStack && (entry.identifier == layer || entry.name == layer)) {
            auto handle = SdfLayer::Find(entry.identifier);
            impl->stage->SetEditTarget(UsdEditTarget(handle));
            impl->revision++;
            return std::nullopt;
        }
    }
    return std::format("{} isn't a layer of the stage's layer stack", layer);
}

auto EditorStage::editTarget() const -> std::string {
    for (const auto& entry : layers()) {
        if (entry.editTarget) {
            return entry.name;
        }
    }
    return {};
}

auto EditorStage::save(const std::string& layer) -> std::optional<std::string> {
    for (const auto& entry : layers()) {
        if (entry.identifier == layer || entry.name == layer) {
            auto handle = SdfLayer::Find(entry.identifier);
            if (!handle || !handle->Save()) {
                return std::format("OpenUSD can't save {}", entry.name);
            }
            impl->revision++;
            return std::nullopt;
        }
    }
    return std::format("{} isn't a layer the editor lists", layer);
}

auto EditorStage::saveDirty() -> std::vector<std::string> {
    std::vector<std::string> saved;
    for (const auto& entry : layers()) {
        if (entry.dirty && !save(entry.identifier)) {
            saved.push_back(entry.name);
        }
    }
    return saved;
}

auto EditorStage::prim(const std::string& path) const -> std::optional<EditorPrim> {
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::nullopt;
    }
    return impl->describe(prim);
}

auto EditorStage::children(const std::string& path) const -> std::vector<EditorPrim> {
    std::vector<EditorPrim> out;
    if (!impl->stage) {
        return out;
    }
    auto parent = path == "/" ? impl->stage->GetPseudoRoot() : impl->primAt(path);
    if (!parent || parent.IsInstance()) {
        return out;
    }
    for (const auto& child : parent.GetFilteredChildren(childPredicate())) {
        out.push_back(impl->describe(child));
    }
    return out;
}

auto EditorStage::editablePath(const std::string& path) const -> std::string {
    if (!impl->stage) {
        return {};
    }
    auto cut = path.substr(0, path.find('#'));
    if (!SdfPath::IsValidPathString(cut)) {
        return {};
    }
    auto at = SdfPath(cut);
    while (!at.IsEmpty() && at != SdfPath::AbsoluteRootPath()) {
        auto prim = impl->stage->GetPrimAtPath(at);
        if (prim && !prim.IsInstanceProxy()) {
            return at.GetString();
        }
        at = at.GetParentPath();
    }
    return {};
}

auto EditorStage::unloadedPayloadAbove(const std::string& path) const -> std::string {
    if (!impl->stage) {
        return {};
    }
    auto cut = path.substr(0, path.find('#'));
    if (!SdfPath::IsValidPathString(cut) || impl->stage->GetPrimAtPath(SdfPath(cut))) {
        return {};
    }
    auto at = SdfPath(cut).GetParentPath();
    UsdPrim nearest;
    while (!at.IsEmpty() && at != SdfPath::AbsoluteRootPath()) {
        nearest = impl->stage->GetPrimAtPath(at);
        if (nearest) {
            break;
        }
        at = at.GetParentPath();
    }
    for (auto prim = nearest; prim && !prim.IsPseudoRoot(); prim = prim.GetParent()) {
        if (prim.HasAuthoredPayloads() && !prim.IsLoaded()) {
            return prim.GetPath().GetString();
        }
    }
    return {};
}

auto EditorStage::localTransform(const std::string& path) const -> std::optional<EditorTransform> {
    UsdGeomXformable xformable(impl->primAt(path));
    if (!xformable) {
        return std::nullopt;
    }
    GfMatrix4d local(1.0);
    bool resets = false;
    xformable.GetLocalTransformation(&local, &resets, UsdTimeCode::Default());
    auto matrix = toGlm(local);
    if (auto parts = decompose(matrix)) {
        return parts;
    }
    EditorTransform out;
    out.matrix = matrix;
    out.translate = glm::vec3(matrix[3]);
    return out;
}

auto EditorStage::setLocalTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string> {
    auto prim = impl->primAt(path);
    UsdGeomXformable xformable(prim);
    if (!xformable) {
        return std::format("no prim at {} takes a transform", path);
    }
    if (prim.IsInstanceProxy()) {
        return std::format("{} is inside an instance: edit the instance", path);
    }
    UsdEditContext context(impl->stage);
    auto readBack = [&xformable] {
        GfMatrix4d matrix(1.0);
        bool resets = false;
        xformable.GetLocalTransformation(&matrix, &resets, UsdTimeCode::Default());
        return toGlm(matrix);
    };
    bool authored = false;
    bool tried = false;
    auto parts = decompose(local);
    UsdGeomXformCommonAPI common(prim);
    // What the edit target says of the common API's attributes before it is tried, so a try that doesn't read back leaves nothing behind.
    struct Before {
        SdfPath path;
        bool existed = false;
        VtValue value;
    };
    std::vector<Before> before;
    auto target = impl->stage->GetEditTarget();
    auto layer = target.GetLayer();
    if (parts && common) {
        GfVec3d translation;
        GfVec3f rotation;
        GfVec3f scale;
        GfVec3f pivot;
        UsdGeomXformCommonAPI::RotationOrder order;
        common.GetXformVectors(&translation, &rotation, &scale, &pivot, &order, UsdTimeCode::Default());
        if (pivot == GfVec3f(0.0f)) {
            for (const char* name : {"xformOp:translate", "xformOp:rotateXYZ", "xformOp:scale", "xformOpOrder"}) {
                auto specPath = target.MapToSpecPath(prim.GetPath()).AppendProperty(TfToken(name));
                auto spec = layer->GetAttributeAtPath(specPath);
                before.push_back({.path = specPath, .existed = static_cast<bool>(spec), .value = spec ? spec->GetDefaultValue() : VtValue()});
            }
            tried = true;
            bool set = common.SetTranslate(GfVec3d(parts->translate.x, parts->translate.y, parts->translate.z));
            set = set && common.SetRotate(GfVec3f(parts->rotate.x, parts->rotate.y, parts->rotate.z), UsdGeomXformCommonAPI::RotationOrderXYZ);
            set = set && common.SetScale(GfVec3f(parts->scale.x, parts->scale.y, parts->scale.z));
            authored = set && nearlyEqual(readBack(), local);
        }
    }
    if (!authored && tried) {
        SdfChangeBlock block;
        for (const auto& entry : before) {
            auto spec = layer->GetAttributeAtPath(entry.path);
            if (!spec) {
                continue;
            }
            if (!entry.existed) {
                if (auto owner = layer->GetPrimAtPath(entry.path.GetPrimPath())) {
                    owner->RemoveProperty(spec);
                }
            } else if (entry.value.IsEmpty()) {
                spec->ClearDefaultValue();
            } else {
                spec->SetDefaultValue(entry.value);
            }
        }
    }
    if (!authored) {
        xformable.ClearXformOpOrder();
        auto op = xformable.AddTransformOp();
        if (!op || !op.Set(toGf(local))) {
            return std::format("OpenUSD can't author a transform on {}", path);
        }
    }
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::setVisible(const std::string& path, bool visible) -> std::optional<std::string> {
    auto prim = impl->primAt(path);
    UsdGeomImageable imageable(prim);
    if (!imageable) {
        return std::format("no prim at {} has a visibility", path);
    }
    if (prim.IsInstanceProxy()) {
        return std::format("{} is inside an instance: edit the instance", path);
    }
    UsdEditContext context(impl->stage);
    if (!imageable.CreateVisibilityAttr().Set(visible ? UsdGeomTokens->inherited : UsdGeomTokens->invisible)) {
        return std::format("OpenUSD can't author visibility on {}", path);
    }
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::attributes(const std::string& path) const -> std::vector<EditorAttribute> {
    std::vector<EditorAttribute> out;
    auto prim = impl->primAt(path);
    if (!prim) {
        return out;
    }
    for (const auto& attribute : prim.GetAttributes()) {
        auto name = attribute.GetName().GetString();
        if (!isEngineAttribute(name) || name == "visibility" || name == "xformOpOrder" || name.starts_with("xformOp:") || !attribute.HasValue()) {
            continue;
        }
        out.push_back(impl->describeAttribute(attribute));
    }
    return out;
}

auto EditorStage::heuristics() const -> const std::vector<EditorHeuristic>& {
    if (impl->heuristicsStale && impl->stage) {
        auto start = std::chrono::steady_clock::now();
        impl->heuristicRows = scanHeuristics(impl->stage, impl->editsName);
        impl->heuristicsMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        impl->heuristicsStale = false;
        impl->heuristicsRevision++;
    }
    return impl->heuristicRows;
}

auto EditorStage::heuristicsRevision() const -> uint64_t {
    return impl->heuristicsRevision;
}

auto EditorStage::heuristicsMs() const -> double {
    return impl->heuristicsMs;
}

auto EditorStage::attribute(const std::string& path, const std::string& name) const -> std::optional<EditorAttribute> {
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::nullopt;
    }
    auto attribute = prim.GetAttribute(TfToken(name));
    if (!attribute) {
        return std::nullopt;
    }
    return impl->describeAttribute(attribute);
}

auto EditorStage::setAttribute(const std::string& path, const std::string& name, const Json& value, const std::string& layer, const std::string& specPath)
    -> std::optional<std::string> {
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::format("no prim at {}", path);
    }
    auto attribute = prim.GetAttribute(TfToken(name));
    if (!attribute) {
        return std::format("{} has no attribute {}", path, name);
    }
    auto handle = impl->findLayer(layer);
    if (!handle) {
        return std::format("{} isn't a layer the stage uses", layer);
    }
    if (!SdfPath::IsValidPathString(specPath)) {
        return std::format("{} isn't a prim path", specPath);
    }
    std::string error;
    auto converted = valueFrom(value, attribute.GetTypeName(), error);
    if (!converted) {
        return std::format("{}.{}: {}", path, name, error);
    }
    auto at = SdfPath(specPath);
    auto propertyPath = at.AppendProperty(TfToken(name));
    {
        SdfChangeBlock block;
        auto primSpec = SdfCreatePrimInLayer(handle, at);
        if (!primSpec) {
            return std::format("OpenUSD can't make a spec for {} in {}", specPath, layerName(handle->GetIdentifier()));
        }
        auto spec = handle->GetAttributeAtPath(propertyPath);
        if (!spec) {
            spec = SdfAttributeSpec::New(primSpec, name, attribute.GetTypeName(), attribute.GetVariability(), attribute.IsCustom());
        }
        if (!spec || !spec->SetDefaultValue(*converted)) {
            return std::format("OpenUSD can't author {} in {}", propertyPath.GetString(), layerName(handle->GetIdentifier()));
        }
    }
    auto stack = impl->layerStack();
    bool inStack = std::ranges::any_of(stack, [&handle](const SdfLayerHandle& entry) {
        return entry == handle;
    });
    if (!inStack) {
        impl->outside[handle->GetIdentifier()] = SdfLayerRefPtr(handle);
    }
    impl->refreshHeuristics(at);
    impl->refreshHeuristics(prim.GetPath());
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::clearAttribute(const std::string& path, const std::string& name, const std::string& layer, const std::string& specPath) -> std::optional<std::string> {
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::format("no prim at {}", path);
    }
    auto handle = impl->findLayer(layer);
    if (!handle) {
        return std::format("{} isn't a layer the stage uses", layer);
    }
    if (!SdfPath::IsValidPathString(specPath)) {
        return std::format("{} isn't a prim path", specPath);
    }
    auto at = SdfPath(specPath);
    auto propertyPath = at.AppendProperty(TfToken(name));
    auto spec = handle->GetAttributeAtPath(propertyPath);
    auto edits = impl->editsHandle();
    if (edits && handle == edits && (!spec || !spec->HasDefaultValue())) {
        return impl->clearBelowEdits(prim, name);
    }
    if (!spec || !spec->HasDefaultValue()) {
        return std::format("{} holds no value for {}", layerName(handle->GetIdentifier()), propertyPath.GetString());
    }
    {
        SdfChangeBlock block;
        spec->ClearDefaultValue();
        // Nothing else of it in this layer: the spec goes too, as if it had never been authored here.
        if (holdsOnlyDeclaration(spec)) {
            if (auto primSpec = handle->GetPrimAtPath(at)) {
                primSpec->RemoveProperty(spec);
            }
        }
    }
    impl->refreshHeuristics(at);
    impl->refreshHeuristics(prim.GetPath());
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::opinions(const std::string& path) const -> std::vector<EditorOpinion> {
    std::vector<EditorOpinion> out;
    auto prim = impl->primAt(path);
    if (!prim) {
        return out;
    }
    auto target = impl->stage->GetEditTarget().GetLayer();
    for (const auto& spec : prim.GetPrimStack()) {
        out.push_back({
            .layer = layerName(spec->GetLayer()->GetIdentifier()),
            .specPath = spec->GetPath().GetString(),
            .specifier = specifierName(spec->GetSpecifier()),
            .editTarget = spec->GetLayer() == target && spec->GetPath() == prim.GetPath(),
        });
    }
    return out;
}

auto EditorStage::find(const std::string& text, size_t limit) const -> EditorFind {
    EditorFind out;
    if (!impl->stage || text.empty()) {
        return out;
    }
    auto wanted = lowered(text);
    for (const auto& prim : UsdPrimRange(impl->stage->GetPseudoRoot(), childPredicate())) {
        if (prim.IsPseudoRoot()) {
            continue;
        }
        if (lowered(prim.GetName().GetString()).find(wanted) == std::string::npos && lowered(prim.GetTypeName().GetString()).find(wanted) == std::string::npos) {
            continue;
        }
        out.total++;
        if (out.paths.size() < limit) {
            out.paths.push_back(prim.GetPath().GetString());
        }
    }
    return out;
}

auto EditorStage::variantSets(const std::string& path) const -> std::vector<EditorVariantSet> {
    std::vector<EditorVariantSet> out;
    auto prim = impl->primAt(path);
    if (!prim) {
        return out;
    }
    auto sets = prim.GetVariantSets();
    for (const auto& name : sets.GetNames()) {
        auto set = sets.GetVariantSet(name);
        out.push_back({.set = name, .selected = set.GetVariantSelection(), .variants = set.GetVariantNames()});
    }
    return out;
}

auto EditorStage::setVariant(const std::string& path, const std::string& set, const std::string& variant) -> std::optional<std::string> {
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::format("no prim at {}", path);
    }
    if (prim.IsInstanceProxy()) {
        return std::format("{} is inside an instance: edit the instance", path);
    }
    auto sets = prim.GetVariantSets();
    if (!sets.HasVariantSet(set)) {
        return std::format("{} has no variant set {}", path, set);
    }
    auto variantSet = sets.GetVariantSet(set);
    auto names = variantSet.GetVariantNames();
    if (std::ranges::find(names, variant) == names.end()) {
        return std::format("{}'s variant set {} has no variant {}", path, set, variant);
    }
    UsdEditContext context(impl->stage);
    if (!variantSet.SetVariantSelection(variant)) {
        return std::format("OpenUSD can't select {} in {}'s {}", variant, path, set);
    }
    // Another variant may hold other heuristics: they are read again when next asked for.
    impl->heuristicsStale = true;
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::editsLayer() const -> std::string {
    return impl->editsHandle() ? impl->editsName : std::string();
}

auto EditorStage::pendingEdits() const -> std::vector<EditorPending> {
    std::vector<EditorPending> out;
    for (auto& entry : impl->pending()) {
        out.push_back(std::move(entry.out));
    }
    return out;
}

auto EditorStage::applyEdits(EditorApplied& applied) -> std::optional<std::string> {
    auto edits = impl->editsHandle();
    if (!edits) {
        return "the scene was opened without an edits layer";
    }
    auto entries = impl->pending();
    std::vector<size_t> moving;
    applied = EditorApplied();
    for (size_t i = 0; i < entries.size(); i++) {
        const auto& entry = entries[i];
        if (!entry.out.error.empty()) {
            return entry.out.error;
        }
        if (entry.out.stale) {
            applied.stale++;
            continue;
        }
        if (!entry.destination) {
            return std::format("no layer of the scene to put {} on {} in", entry.out.field, entry.out.path);
        }
        moving.push_back(i);
    }
    if (moving.empty()) {
        return applied.stale > 0 ? std::string("every opinion in the edits layer is on a prim the scene no longer has: discard them") : std::string("the edits layer holds nothing to apply");
    }
    std::vector<VtValue> before;
    for (auto i : moving) {
        before.push_back(impl->composed(entries[i]));
    }
    auto state = std::make_shared<EditorApplyState>();
    state->edits = edits->GetIdentifier();
    state->editsBefore = SdfLayer::CreateAnonymous("editoredits.usda");
    state->editsBefore->TransferContent(edits);
    std::set<std::string> written;
    {
        SdfChangeBlock block;
        for (auto i : moving) {
            impl->moveOpinion(edits, entries[i], *state);
            written.insert(layerName(entries[i].destination->GetIdentifier()));
        }
        std::vector<SdfPrimSpecHandle> roots;
        for (const auto& root : edits->GetRootPrims()) {
            roots.push_back(root);
        }
        // A prim the edits layer defined is defined in its destination now: the empty def left behind goes.
        auto stack = impl->layerStack();
        auto definedBelow = [&edits, &stack](const SdfPath& path) {
            return std::ranges::any_of(stack, [&edits, &path](const SdfLayerHandle& layer) {
                return layer != edits && static_cast<bool>(layer->GetPrimAtPath(path));
            });
        };
        for (const auto& root : roots) {
            pruneEmptyOvers(edits, root, [&definedBelow](const SdfPath& path) {
                return !definedBelow(path);
            });
        }
    }
    // Every field moved composes to the value it had: else nothing is kept.
    for (size_t k = 0; k < moving.size(); k++) {
        const auto& entry = entries[moving[k]];
        if (impl->composed(entry) != before[k]) {
            restoreApplied(state);
            return std::format("{} on {} would compose differently once in {}: nothing was applied", entry.out.field, entry.out.path, entry.out.layer);
        }
    }
    applied.snapshot = state;
    applied.opinions = moving.size();
    applied.layers.assign(written.begin(), written.end());
    applied.layers.push_back(impl->editsName);
    impl->heuristicsStale = true;
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::discardEdits(EditorApplied& discarded, const std::string& prim, const std::string& field) -> std::optional<std::string> {
    auto edits = impl->editsHandle();
    if (!edits) {
        return "the scene was opened without an edits layer";
    }
    bool all = prim.empty();
    auto entries = impl->pending();
    if (!all) {
        std::erase_if(entries, [&prim, &field](const PendingEntry& entry) {
            return entry.out.path != prim || (!field.empty() && entry.out.field != field);
        });
        if (entries.empty()) {
            return field.empty() ? std::format("the edits layer holds nothing on {}", prim) : std::format("the edits layer holds no {} on {}", field, prim);
        }
    } else if (entries.empty() && edits->GetRootPrims().empty()) {
        return "the edits layer holds nothing to discard";
    }
    auto state = std::make_shared<EditorApplyState>();
    state->edits = edits->GetIdentifier();
    state->editsBefore = SdfLayer::CreateAnonymous("editoredits.usda");
    state->editsBefore->TransferContent(edits);
    {
        SdfChangeBlock block;
        // The opinions first and the emptied overs after, so each over goes as an inert spec; what is left (a prim the edits layer defines) last.
        for (const auto& entry : entries) {
            auto editsPrim = edits->GetPrimAtPath(entry.prim);
            if (!editsPrim) {
                continue;
            }
            if (entry.out.property) {
                if (auto property = edits->GetPropertyAtPath(entry.prim.AppendProperty(entry.name))) {
                    editsPrim->RemoveProperty(property);
                }
            } else if (!entry.variantSet.empty()) {
                editsPrim->GetVariantSelections().erase(entry.variantSet);
            } else if (entry.name != SdfChildrenKeys->VariantSetChildren) {
                edits->EraseField(entry.prim, entry.name);
            }
        }
        std::vector<SdfPrimSpecHandle> roots;
        for (const auto& root : edits->GetRootPrims()) {
            roots.push_back(root);
        }
        // A prim the edits layer defines with nothing left in it (a camera added, its edits discarded) goes too.
        for (const auto& root : roots) {
            pruneEmptyOvers(edits, root, [](const SdfPath&) {
                return false;
            });
        }
        // Emptied: what is left (a prim the edits layer defines) goes too.
        if (all) {
            roots.clear();
            for (const auto& root : edits->GetRootPrims()) {
                roots.push_back(root);
            }
            for (const auto& root : roots) {
                edits->RemoveRootPrim(root);
            }
        }
    }
    discarded = EditorApplied();
    discarded.snapshot = state;
    discarded.opinions = entries.size();
    discarded.layers = {impl->editsName};
    impl->heuristicsStale = true;
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::restoreApplied(const EditorApplySnapshot& snapshot) -> std::optional<std::string> {
    if (!snapshot) {
        return "nothing to restore";
    }
    auto edits = SdfLayer::Find(snapshot->edits);
    if (!edits) {
        return std::format("the edits layer {} isn't open", snapshot->edits);
    }
    {
        SdfChangeBlock block;
        for (const auto& spec : snapshot->changedProperties) {
            auto layer = SdfLayer::Find(spec.layer);
            auto backup = snapshot->backups.find(spec.layer);
            if (layer && backup != snapshot->backups.end()) {
                SdfCopySpec(backup->second, spec.path, layer, spec.path);
            }
        }
        for (const auto& spec : snapshot->createdProperties) {
            auto layer = SdfLayer::Find(spec.layer);
            if (!layer) {
                continue;
            }
            auto prim = layer->GetPrimAtPath(spec.path.GetPrimPath());
            auto property = layer->GetPropertyAtPath(spec.path);
            if (prim && property) {
                prim->RemoveProperty(property);
            }
        }
        for (auto it = snapshot->fields.rbegin(); it != snapshot->fields.rend(); ++it) {
            auto layer = SdfLayer::Find(it->layer);
            if (!layer || !layer->GetPrimAtPath(it->path)) {
                continue;
            }
            if (it->had) {
                layer->SetField(it->path, it->field, it->before);
            } else {
                layer->EraseField(it->path, it->field);
            }
        }
        for (auto it = snapshot->createdPrims.rbegin(); it != snapshot->createdPrims.rend(); ++it) {
            if (auto layer = SdfLayer::Find(it->layer)) {
                removePrimSpec(layer, it->path);
            }
        }
        // The edits layer as it was: what is in it now goes, its specs from before come back.
        std::vector<SdfPrimSpecHandle> roots;
        for (const auto& root : edits->GetRootPrims()) {
            roots.push_back(root);
        }
        for (const auto& root : roots) {
            edits->RemoveRootPrim(root);
        }
        for (const auto& root : snapshot->editsBefore->GetRootPrims()) {
            SdfCopySpec(snapshot->editsBefore, root->GetPath(), edits, root->GetPath());
        }
    }
    impl->heuristicsStale = true;
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::cameraPath(const std::string& name) -> std::string {
    if (name.empty()) {
        return {};
    }
    return std::format("{}/{}", camerasPath, TfMakeValidIdentifier(name));
}

auto EditorStage::addCamera(const std::string& path, const glm::mat4& transform) -> std::optional<std::string> {
    if (!impl->stage) {
        return "no scene is open";
    }
    if (!SdfPath::IsValidPathString(path) || SdfPath(path).GetParentPath() != SdfPath(camerasPath)) {
        return std::format("{} isn't a camera under {}", path, camerasPath);
    }
    UsdEditContext context(impl->stage);
    auto scope = impl->stage->GetPrimAtPath(SdfPath(camerasPath));
    if (!scope || !scope.IsDefined()) {
        if (!UsdGeomScope::Define(impl->stage, SdfPath(camerasPath))) {
            return std::format("OpenUSD can't define {}", camerasPath);
        }
    }
    auto camera = UsdGeomCamera::Define(impl->stage, SdfPath(path));
    if (!camera) {
        return std::format("OpenUSD can't define a camera at {}", path);
    }
    // The transform is the camera's world: its local is that under what /Cameras places it at (nothing, as a Scope; an Xform someone made it).
    auto parentToWorld = camera.ComputeParentToWorldTransform(UsdTimeCode::Default());
    auto local = toGf(transform) * parentToWorld.GetInverse();
    camera.ClearXformOpOrder();
    auto op = camera.AddTransformOp();
    if (!op || !op.Set(local)) {
        return std::format("OpenUSD can't author a transform on {}", path);
    }
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::cameraLayers(const std::string& path, std::vector<std::string>& layers) const -> std::optional<std::string> {
    layers.clear();
    auto prim = impl->primAt(path);
    if (!prim) {
        return std::format("no prim at {}", path);
    }
    if (!UsdGeomCamera(prim)) {
        return std::format("{} isn't a Camera", path);
    }
    if (prim.IsInstanceProxy()) {
        return std::format("{} is inside an instance: it comes from the instance's prototype", path);
    }
    auto stack = impl->stage->GetLayerStack(true);
    for (const auto& spec : prim.GetPrimStack()) {
        auto layer = spec->GetLayer();
        if (std::ranges::find(stack, layer) == stack.end()) {
            layers.clear();
            return std::format("{} comes from {} (a reference or payload): remove it in that file", path, layerName(layer->GetIdentifier()));
        }
        auto name = layerName(layer->GetIdentifier());
        if (std::ranges::find(layers, name) == layers.end()) {
            layers.push_back(name);
        }
    }
    return std::nullopt;
}

auto EditorStage::removePrim(const std::string& layer, const std::string& path) -> std::optional<std::string> {
    auto handle = impl->findLayer(layer);
    if (!handle) {
        return std::format("the layer {} isn't open", layer);
    }
    if (!SdfPath::IsValidPathString(path) || !handle->GetPrimAtPath(SdfPath(path))) {
        return std::format("{} holds nothing at {}", layer, path);
    }
    removePrimSpec(handle, SdfPath(path));
    impl->revision++;
    return std::nullopt;
}

auto EditorStage::captureSpecs(const std::string& layer, const std::string& path) const -> EditorSpecSnapshot {
    auto handle = impl->findLayer(layer);
    if (!handle || !SdfPath::IsValidPathString(path)) {
        return nullptr;
    }
    auto state = std::make_shared<EditorSpecState>();
    state->layer = handle->GetIdentifier();
    state->path = SdfPath(path);
    state->existed = static_cast<bool>(handle->GetPrimAtPath(state->path));
    if (state->existed) {
        state->copy = SdfLayer::CreateAnonymous("editorundo.usda");
        auto parent = state->path.GetParentPath();
        if (parent != SdfPath::AbsoluteRootPath()) {
            SdfCreatePrimInLayer(state->copy, parent);
        }
        SdfCopySpec(handle, state->path, state->copy, state->path);
        return state;
    }
    state->missing = state->path;
    auto parent = state->path.GetParentPath();
    while (parent != SdfPath::AbsoluteRootPath() && !handle->GetPrimAtPath(parent)) {
        state->missing = parent;
        parent = parent.GetParentPath();
    }
    return state;
}

auto EditorStage::restoreSpecs(const EditorSpecSnapshot& snapshot) -> std::optional<std::string> {
    if (!snapshot) {
        return "nothing to restore";
    }
    auto handle = SdfLayer::Find(snapshot->layer);
    if (!handle) {
        return std::format("the layer {} isn't open", snapshot->layer);
    }
    SdfChangeBlock block;
    if (snapshot->existed) {
        auto parent = snapshot->path.GetParentPath();
        if (parent != SdfPath::AbsoluteRootPath()) {
            SdfCreatePrimInLayer(handle, parent);
        }
        if (!SdfCopySpec(snapshot->copy, snapshot->path, handle, snapshot->path)) {
            return std::format("OpenUSD can't put back the specs of {}", snapshot->path.GetString());
        }
    } else if (auto spec = handle->GetPrimAtPath(snapshot->missing)) {
        // The layer had nothing here: what the edit created goes, with the overs it made above the prim.
        auto parentPath = snapshot->missing.GetParentPath();
        if (parentPath == SdfPath::AbsoluteRootPath()) {
            handle->RemoveRootPrim(spec);
        } else {
            handle->GetPrimAtPath(parentPath)->RemoveNameChild(spec);
        }
    }
    // Undoing a variant selection may change which heuristics there are; anything else changes values at most.
    auto restored = impl->stage ? impl->stage->GetPrimAtPath(snapshot->path) : UsdPrim();
    if (restored && restored.HasVariantSets()) {
        impl->heuristicsStale = true;
    } else {
        impl->refreshHeuristics(snapshot->path);
    }
    impl->revision++;
    return std::nullopt;
}
