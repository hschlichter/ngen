#include "editorstage.h"

#include <glm/gtc/matrix_transform.hpp>

#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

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

struct EditorStage::Impl {
    UsdStageRefPtr stage;
    uint64_t revision = 0;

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
        return {};
    }

    auto describe(const UsdPrim& prim) const -> EditorPrim {
        EditorPrim out;
        out.path = prim.GetPath().GetString();
        out.name = prim.GetName().GetString();
        out.type = prim.GetTypeName().GetString();
        out.xformable = prim.IsA<UsdGeomXformable>();
        out.instance = prim.IsInstance();
        out.active = prim.IsActive();
        out.hasChildren = !prim.IsInstance() && !prim.GetChildren().empty();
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

auto EditorStage::open(const std::string& path) -> std::optional<std::string> {
    if (!std::filesystem::exists(path)) {
        return std::format("{} doesn't exist (paths are relative to the working directory)", path);
    }
    auto stage = UsdStage::Open(path);
    if (!stage) {
        return std::format("OpenUSD can't open {}", path);
    }
    impl->stage = stage;
    impl->revision++;
    return std::nullopt;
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
    return out;
}

auto EditorStage::setEditTarget(const std::string& layer) -> std::optional<std::string> {
    for (const auto& entry : layers()) {
        if (entry.identifier == layer || entry.name == layer) {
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
    return std::format("{} isn't a layer of the stage's layer stack", layer);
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
    for (const auto& child : parent.GetChildren()) {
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
    impl->revision++;
    return std::nullopt;
}
