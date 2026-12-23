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
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/imageable.h>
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
#include <map>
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

auto layerName(const std::string& identifier) -> std::string {
    std::error_code error;
    auto relative = std::filesystem::relative(identifier, std::filesystem::current_path(), error);
    return error || relative.empty() ? identifier : relative.generic_string();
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
        if (std::floor(number) != number) {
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

auto describeAttributeOn(const UsdStageRefPtr& stage, const UsdAttribute& attribute) -> EditorAttribute {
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
        out.layer = layerName(stack.front()->GetLayer()->GetIdentifier());
        out.specPath = stack.front()->GetPath().GetPrimPath().GetString();
    } else {
        out.layer = layerName(stage->GetEditTarget().GetLayer()->GetIdentifier());
        out.specPath = attribute.GetPrim().GetPath().GetString();
    }
    return out;
}

// The stage's LOD heuristics, one per place one is authored (EditorStage::heuristics). Reads every prim: on the stage's thread after an open or a
// load, which hold the stage.
auto scanHeuristics(const UsdStageRefPtr& stage) -> std::vector<EditorHeuristic> {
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
            auto described = describeAttributeOn(stage, thresholds);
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
                row.values.push_back(describeAttributeOn(stage, attribute));
            }
        }
        byAuthored[key] = out.size();
        out.push_back(std::move(row));
    }
    return out;
}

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
        workHeuristics = scanHeuristics(scanned);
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
            if (handle->GetIdentifier() == layer) {
                return handle;
            }
            std::error_code error;
            auto relative = std::filesystem::relative(handle->GetIdentifier(), std::filesystem::current_path(), error);
            if (!error && relative.generic_string() == layer) {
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

    auto describeAttribute(const UsdAttribute& attribute) const -> EditorAttribute {
        return describeAttributeOn(stage, attribute);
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

auto EditorStage::beginOpen(const std::string& path) -> std::optional<std::string> {
    if (auto running = busy()) {
        return std::format("the stage is busy {}", *running);
    }
    if (!std::filesystem::exists(path)) {
        return std::format("{} doesn't exist (paths are relative to the working directory)", path);
    }
    impl->outside.clear();
    impl->revision++;
    impl->run({.kind = EditorStageWork::Kind::Open, .path = path}, [this, path](UsdStageRefPtr old) -> UsdStageRefPtr {
        // A stage with payloads loaded takes seconds to let go: here, not on the main thread.
        old.Reset();
        auto stage = UsdStage::Open(path, UsdStage::LoadNone);
        if (!stage) {
            impl->workError = std::format("OpenUSD can't open {}", path);
        }
        impl->scanOnWorker(stage);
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
    impl->heuristicRows = std::move(impl->workHeuristics);
    impl->workHeuristics.clear();
    impl->heuristicsMs = impl->workHeuristicsMs;
    impl->heuristicsStale = false;
    impl->heuristicsRevision++;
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
    for (const auto& layer : impl->layerStack()) {
        EditorLayer entry;
        entry.identifier = layer->GetIdentifier();
        std::error_code error;
        auto relative = std::filesystem::relative(entry.identifier, std::filesystem::current_path(), error);
        entry.name = error || relative.empty() ? entry.identifier : relative.generic_string();
        entry.dirty = layer->IsDirty();
        entry.editTarget = layer == target;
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
    auto parts = decompose(local);
    UsdGeomXformCommonAPI common(prim);
    if (parts && common) {
        GfVec3d translation;
        GfVec3f rotation;
        GfVec3f scale;
        GfVec3f pivot;
        UsdGeomXformCommonAPI::RotationOrder order;
        common.GetXformVectors(&translation, &rotation, &scale, &pivot, &order, UsdTimeCode::Default());
        if (pivot == GfVec3f(0.0f)) {
            bool set = common.SetTranslate(GfVec3d(parts->translate.x, parts->translate.y, parts->translate.z));
            set = set && common.SetRotate(GfVec3f(parts->rotate.x, parts->rotate.y, parts->rotate.z), UsdGeomXformCommonAPI::RotationOrderXYZ);
            set = set && common.SetScale(GfVec3f(parts->scale.x, parts->scale.y, parts->scale.z));
            authored = set && nearlyEqual(readBack(), local);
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
        impl->heuristicRows = scanHeuristics(impl->stage);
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
    if (!spec || !spec->HasDefaultValue()) {
        return std::format("{} holds no value for {}", layerName(handle->GetIdentifier()), propertyPath.GetString());
    }
    {
        SdfChangeBlock block;
        spec->ClearDefaultValue();
        // Nothing else of it in this layer: the spec goes too, as if it had never been authored here.
        if (!spec->HasInfo(SdfFieldKeys->TimeSamples) && !spec->HasConnectionPaths()) {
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
