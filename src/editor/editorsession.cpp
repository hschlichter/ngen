#include "editorsession.h"

#include "engineattributes.h"
#include "log.h"

#include <algorithm>
#include <chrono>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <thread>
#include <tuple>
#include <utility>

namespace {

auto msSince(std::chrono::steady_clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

auto describe(const EditorEdit& edit) -> std::string {
    switch (edit.kind) {
        case EditorEdit::Kind::Visibility:
            return std::format("{} {}", edit.visibleAfter ? "show" : "hide", edit.path);
        case EditorEdit::Kind::Attribute:
            return std::format("set {}.{} to {}", edit.path, edit.name, edit.valueAfter.dump());
        case EditorEdit::Kind::Variant:
            return std::format("select {} {} on {}", edit.name, edit.valueAfter.get<std::string>(), edit.path);
        case EditorEdit::Kind::Clear:
            return std::format("clear {}.{}", edit.path, edit.name);
        case EditorEdit::Kind::Apply:
            return std::format("apply {} opinion{}", edit.opinions, edit.opinions == 1 ? "" : "s");
        case EditorEdit::Kind::Discard:
            if (edit.path != "/") {
                return edit.name.empty() ? std::format("discard the edits on {}", edit.path) : std::format("discard the edit of {}.{}", edit.path, edit.name);
            }
            return std::format("discard {} opinion{}", edit.opinions, edit.opinions == 1 ? "" : "s");
        case EditorEdit::Kind::CameraAdd:
            return std::format("add camera {}", edit.path);
        case EditorEdit::Kind::CameraRemove:
            return std::format("remove camera {}", edit.path);
        case EditorEdit::Kind::Transform:
            break;
    }
    return std::format("transform {}", edit.path);
}

auto kindName(EditorEdit::Kind kind) -> const char* {
    switch (kind) {
        case EditorEdit::Kind::Visibility:
            return "visibility";
        case EditorEdit::Kind::Attribute:
            return "attribute";
        case EditorEdit::Kind::Variant:
            return "variant";
        case EditorEdit::Kind::Clear:
            return "clear";
        case EditorEdit::Kind::Apply:
            return "apply";
        case EditorEdit::Kind::Discard:
            return "discard";
        case EditorEdit::Kind::CameraAdd:
            return "cameraAdd";
        case EditorEdit::Kind::CameraRemove:
            return "cameraRemove";
        case EditorEdit::Kind::Transform:
            break;
    }
    return "transform";
}

} // namespace

auto EditorSession::editsLayerFor(const std::string& scene) -> std::string {
    constexpr std::string_view directory = ".ngen-editor/edits/";
    if (scene.starts_with(directory)) {
        return {};
    }
    return std::format("{}{}", directory, scene);
}

auto EditorSession::sceneIdFor(const std::string& path) -> std::expected<std::string, std::string> {
    // A scene is an asset id: a path in the working directory, relative to it, as the views and the asset server name it. Named the one way
    // ("./a/b.usda" and "a/c/../b.usda" are "a/b.usda"), so its edits layer and its layers' names agree.
    auto normal = std::filesystem::path(path).lexically_normal();
    if (normal.empty() || normal == ".") {
        return std::unexpected("no scene named");
    }
    if (normal.is_absolute()) {
        return std::unexpected(std::format("{}: a scene is a path relative to the working directory, not an absolute one", path));
    }
    if (*normal.begin() == "..") {
        return std::unexpected(std::format("{}: the scene is outside the working directory; a scene is a path in it", path));
    }
    return normal.generic_string();
}

auto EditorSession::open(const std::string& asked) -> std::optional<std::string> {
    auto id = sceneIdFor(asked);
    if (!id) {
        LOG_ERROR("Editor", "EditorSceneOpenFailed", asked).text(id.error());
        return id.error();
    }
    const auto& path = *id;
    auto editsPath = editsLayerFor(path);
    if (auto error = editorStage.beginOpen(path, editsPath)) {
        LOG_ERROR("Editor", "EditorSceneOpenFailed", path).text(*error);
        return error;
    }
    scene = path;
    edits = editsPath;
    viewScene = edits.empty() ? path : edits;
    openedRevision++;
    pendingFound.clear();
    pendingStaleCount = 0;
    isOpening = true;
    undoStack.clear();
    redoStack.clear();
    waiting.clear();
    selected.clear();
    selectedRevision++;
    return std::nullopt;
}

auto EditorSession::update() -> void {
    if (auto done = editorStage.poll()) {
        if (done->kind == EditorStageWork::Kind::Open) {
            isOpening = false;
            if (done->error) {
                LOG_ERROR("Editor", "EditorSceneOpenFailed", done->path).text(*done->error);
            } else {
                if (done->editsMade) {
                    LOG_EVENT("Editor", "EditsLayerMade", edits).text(std::format("made the edits layer {} over {}", edits, done->path)).field("scene", done->path);
                }
                auto layers = editorStage.layers();
                LOG_EVENT("Editor", "EditorSceneOpened", done->path)
                    .text(std::format("opened {} with no payload loaded: {} layers in its layer stack, edit target {}, in {:.0f} ms", done->path, layers.size(), editorStage.editTarget(), done->ms))
                    .field("layers", (int64_t) layers.size())
                    .field("editsLayer", edits)
                    .field("ms", done->ms);
            }
        } else if (done->kind == EditorStageWork::Kind::Save) {
            if (done->error) {
                LOG_ERROR("Editor", "LayerSaveFailed", done->path).text(*done->error);
            } else {
                layerSaves++;
                LOG_EVENT("Editor", "LayersSaved", done->path).text(std::format("saved {} in {:.0f} ms, on the stage's thread", done->path, done->ms)).field("ms", done->ms);
            }
        } else {
            bool load = done->kind == EditorStageWork::Kind::Load;
            LOG_EVENT("Editor", load ? "PayloadLoaded" : "PayloadUnloaded", done->path)
                .text(std::format("{} {}'s payloads in {:.0f} ms", load ? "loaded" : "unloaded", done->path, done->ms))
                .field("ms", done->ms);
        }
    }
    // The edits layer's opinions, read again when the stage changed and is idle.
    if (!editorStage.busy() && editorStage.isOpen() && editorStage.revision() != pendingRevision) {
        pendingRevision = editorStage.revision();
        pendingFound = editorStage.pendingEdits();
        pendingStaleCount = (size_t) std::ranges::count_if(pendingFound, [](const EditorPending& entry) {
            return entry.stale;
        });
    }
    // The filter's matches, found again when the stage changed (an edit, a load) and is idle.
    if (!filterText.empty() && !editorStage.busy() && editorStage.revision() != filterRevision) {
        setFilter(filterText);
    }
    // The calls queued for the stage, in order, until one starts work on it again.
    while (!waiting.empty() && !editorStage.busy()) {
        auto next = std::move(waiting.front());
        waiting.pop_front();
        // A call that must wait again (a payload inside the one it waited for) goes back to the front, keeping the calls' order.
        drainingQueued = true;
        auto error = next.call();
        drainingQueued = false;
        if (error) {
            LOG_WARNING("Editor", "QueuedCallFailed", next.what).text(std::format("{}, queued, failed: {}", next.what, *error));
        }
    }
    startSaves();
}

auto EditorSession::load(const std::string& path, bool on) -> std::optional<std::string> {
    lastQueued.reset();
    if (auto running = editorStage.busy()) {
        lastQueued = *running;
        waiting.push_back({.what = std::format("{} {}", on ? "load" : "unload", path), .call = [this, path, on] { return load(path, on); }});
        return std::nullopt;
    }
    auto prim = editorStage.prim(path);
    if (!prim) {
        return std::format("no prim at {}", path);
    }
    return editorStage.beginLoad(path, on);
}

auto EditorSession::deferred(const std::string& path, const std::string& what, std::function<std::optional<std::string>()> call) -> bool {
    lastQueued.reset();
    if (auto running = editorStage.busy()) {
        lastQueued = *running;
    } else if (auto payload = editorStage.unloadedPayloadAbove(path); !payload.empty()) {
        if (auto error = editorStage.beginLoad(payload, true)) {
            return false;
        }
        lastQueued = std::format("loading {}", payload);
    } else {
        return false;
    }
    LOG_EVENT("Editor", "EditQueued", path).text(std::format("{} waits for the stage, {}", what, *lastQueued)).field("reason", *lastQueued);
    if (drainingQueued) {
        waiting.push_front({.what = what, .call = std::move(call)});
    } else {
        waiting.push_back({.what = what, .call = std::move(call)});
    }
    return true;
}

auto EditorSession::preview(const std::string& path, const glm::mat4& local) -> void {
    previews.emplace_back(path, local);
}

auto EditorSession::takePreviews() -> std::vector<std::pair<std::string, glm::mat4>> {
    return std::exchange(previews, {});
}

auto EditorSession::setTransformParts(const std::string& path, std::optional<glm::vec3> translate, std::optional<glm::vec3> rotate, std::optional<glm::vec3> scale)
    -> std::optional<std::string> {
    if (deferred(path, std::format("transform {}", path), [this, path, translate, rotate, scale] { return setTransformParts(path, translate, rotate, scale); })) {
        return std::nullopt;
    }
    auto current = editorStage.localTransform(path);
    if (!current) {
        return std::format("no prim at {} takes a transform", path);
    }
    auto local = composeTransform(translate.value_or(current->translate), rotate.value_or(current->rotate), scale.value_or(current->scale));
    return setTransform(path, local);
}

auto EditorSession::setTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string> {
    if (deferred(path, std::format("transform {}", path), [this, path, local] { return setTransform(path, local); })) {
        return std::nullopt;
    }
    auto before = editorStage.localTransform(path);
    if (!before) {
        return std::format("no prim at {} takes a transform", path);
    }
    return record({
        .kind = EditorEdit::Kind::Transform,
        .path = path,
        .layer = editorStage.editTarget(),
        .specPath = path,
        .transformBefore = before->matrix,
        .transformAfter = local,
    });
}

auto EditorSession::setVisible(const std::string& path, bool visible) -> std::optional<std::string> {
    if (deferred(path, std::format("{} {}", visible ? "show" : "hide", path), [this, path, visible] { return setVisible(path, visible); })) {
        return std::nullopt;
    }
    auto prim = editorStage.prim(path);
    if (!prim || !prim->imageable) {
        return std::format("no prim at {} has a visibility", path);
    }
    return record({
        .kind = EditorEdit::Kind::Visibility,
        .path = path,
        .layer = editorStage.editTarget(),
        .specPath = path,
        .visibleBefore = prim->visible,
        .visibleAfter = visible,
    });
}

auto EditorSession::setAttribute(const std::string& path, const std::string& name, const nlohmann::json& value) -> std::optional<std::string> {
    if (!isEngineAttribute(name)) {
        return std::format("{} isn't one of the attributes a layer pack keeps, which are those the editor edits", name);
    }
    if (deferred(path, std::format("set {}.{}", path, name), [this, path, name, value] { return setAttribute(path, name, value); })) {
        return std::nullopt;
    }
    auto attribute = editorStage.attribute(path, name);
    if (!attribute) {
        return std::format("{} has no attribute {}", path, name);
    }
    return record({
        .kind = EditorEdit::Kind::Attribute,
        .path = path,
        .layer = attribute->layer,
        .specPath = attribute->specPath,
        .name = name,
        .valueBefore = attribute->value,
        .valueAfter = value,
    });
}

auto EditorSession::clearAttribute(const std::string& path, const std::string& name) -> std::optional<std::string> {
    if (!isEngineAttribute(name)) {
        return std::format("{} isn't one of the attributes a layer pack keeps, which are those the editor edits", name);
    }
    if (deferred(path, std::format("clear {}.{}", path, name), [this, path, name] { return clearAttribute(path, name); })) {
        return std::nullopt;
    }
    auto attribute = editorStage.attribute(path, name);
    if (!attribute) {
        return std::format("{} has no attribute {}", path, name);
    }
    if (!attribute->authored) {
        return std::format("{}.{} isn't authored: its value is the schema's fallback", path, name);
    }
    return record({
        .kind = EditorEdit::Kind::Clear,
        .path = path,
        .layer = attribute->layer,
        .specPath = attribute->specPath,
        .name = name,
        .valueBefore = attribute->value,
        .valueAfter = nullptr,
    });
}

auto EditorSession::setFilter(const std::string& text) -> void {
    filterText = text;
    filterFound = editorStage.find(text, filterLimit);
    filterFoundGeneration++;
    // While the stage is busy there is none to search: update() finds them once it is back.
    filterRevision = editorStage.busy() ? std::numeric_limits<uint64_t>::max() : editorStage.revision();
}

auto EditorSession::setVariant(const std::string& path, const std::string& set, const std::string& variant) -> std::optional<std::string> {
    if (deferred(path, std::format("select {} {} on {}", set, variant, path), [this, path, set, variant] { return setVariant(path, set, variant); })) {
        return std::nullopt;
    }
    std::string before;
    for (const auto& entry : editorStage.variantSets(path)) {
        if (entry.set == set) {
            before = entry.selected;
        }
    }
    return record({
        .kind = EditorEdit::Kind::Variant,
        .path = path,
        .layer = editorStage.editTarget(),
        .specPath = path,
        .name = set,
        .valueBefore = before,
        .valueAfter = variant,
    });
}

auto EditorSession::addCamera(const std::string& name, const glm::mat4& transform) -> std::expected<std::string, std::string> {
    auto path = EditorStage::cameraPath(name);
    if (path.empty()) {
        return std::unexpected(std::string("a camera needs a name"));
    }
    auto later = [this, name, transform]() -> std::optional<std::string> {
        auto added = addCamera(name, transform);
        if (!added) {
            return added.error();
        }
        return std::nullopt;
    };
    if (deferred(path, std::format("add camera {}", path), later)) {
        return path;
    }
    // The specs of /Cameras are what undo puts back: the scope and every camera in it, as the edit target had them.
    auto error = record({
        .kind = EditorEdit::Kind::CameraAdd,
        .path = path,
        .layer = editorStage.editTarget(),
        .specPath = EditorStage::camerasPath,
        .transformAfter = transform,
    });
    if (error) {
        return std::unexpected(*error);
    }
    return path;
}

auto EditorSession::removeCamera(const std::string& camera) -> std::optional<std::string> {
    auto path = camera.starts_with('/') ? camera : EditorStage::cameraPath(camera);
    if (path.empty()) {
        return "which camera: a path, or a name under /Cameras";
    }
    if (deferred(path, std::format("remove camera {}", path), [this, path] { return removeCamera(path); })) {
        return std::nullopt;
    }
    std::vector<std::string> layers;
    if (auto error = editorStage.cameraLayers(path, layers)) {
        return error;
    }
    EditorEdit edit{.kind = EditorEdit::Kind::CameraRemove, .path = path, .specPath = path};
    for (const auto& layer : layers) {
        edit.layer += (edit.layer.empty() ? "" : ", ") + layer;
        edit.removedFrom.push_back({.layer = layer});
    }
    return record(std::move(edit));
}

auto EditorSession::applyEdits() -> std::optional<std::string> {
    if (deferred("/", "apply", [this] { return applyEdits(); })) {
        return std::nullopt;
    }
    if (edits.empty()) {
        return "the scene was opened without an edits layer";
    }
    return record({.kind = EditorEdit::Kind::Apply, .path = "/", .layer = edits, .specPath = "/"});
}

auto EditorSession::discardEdits(const std::string& prim, const std::string& field) -> std::optional<std::string> {
    if (deferred(prim.empty() ? "/" : prim, "discard", [this, prim, field] { return discardEdits(prim, field); })) {
        return std::nullopt;
    }
    if (edits.empty()) {
        return "the scene was opened without an edits layer";
    }
    // A discard of everything is at "/"; of a prim's opinions at the prim, of one field with its name.
    return record({.kind = EditorEdit::Kind::Discard, .path = prim.empty() ? "/" : prim, .layer = edits, .specPath = prim.empty() ? "/" : prim, .name = field});
}

auto EditorSession::record(EditorEdit edit) -> std::optional<std::string> {
    if (auto error = apply(edit, true, "EditAuthored")) {
        return error;
    }
    undoStack.push_back(std::move(edit));
    if (undoStack.size() > historyDepth) {
        undoStack.erase(undoStack.begin());
    }
    redoStack.clear();
    return std::nullopt;
}

auto EditorSession::undo() -> std::optional<std::string> {
    if (deferred("/", "undo", [this] { return undo(); })) {
        return std::nullopt;
    }
    if (undoStack.empty()) {
        return "nothing to undo";
    }
    auto edit = undoStack.back();
    if (auto error = apply(edit, false, "EditUndone")) {
        return error;
    }
    undoStack.pop_back();
    redoStack.push_back(std::move(edit));
    return std::nullopt;
}

auto EditorSession::redo() -> std::optional<std::string> {
    if (deferred("/", "redo", [this] { return redo(); })) {
        return std::nullopt;
    }
    if (redoStack.empty()) {
        return "nothing to redo";
    }
    auto edit = redoStack.back();
    if (auto error = apply(edit, true, "EditRedone")) {
        return error;
    }
    redoStack.pop_back();
    undoStack.push_back(std::move(edit));
    return std::nullopt;
}

// Applies an edit to the layer it was made on, then saves that layer when autosave is on. The first time, it authors the edit's value, with
// the layer's specs for the prim captured before and after; an undo puts the specs from before back (removing what the edit created) and a
// redo those from after, so the layer ends up exactly as it was, whatever the edit target is now.
auto EditorSession::apply(EditorEdit& edit, bool forward, const char* event) -> std::optional<std::string> {
    std::optional<std::string> error;
    auto start = std::chrono::steady_clock::now();
    double captureMs = 0.0;
    if (edit.kind == EditorEdit::Kind::Apply || edit.kind == EditorEdit::Kind::Discard) {
        // Forward applies or discards what the edits layer holds now (the same as the first time, after an undo); back puts it all back.
        if (forward) {
            EditorApplied applied;
            if (edit.kind == EditorEdit::Kind::Apply) {
                error = editorStage.applyEdits(applied);
            } else {
                error = editorStage.discardEdits(applied, edit.path == "/" ? std::string() : edit.path, edit.name);
            }
            if (!error) {
                edit.applied = applied.snapshot;
                edit.opinions = applied.opinions;
                edit.layersWritten = applied.layers;
            }
        } else {
            error = editorStage.restoreApplied(edit.applied);
        }
        if (error) {
            LOG_WARNING("Editor", edit.kind == EditorEdit::Kind::Apply ? "ApplyFailed" : "DiscardFailed", edits).text(std::format("{} failed: {}", describe(edit), *error)).field("kind", kindName(edit.kind));
            return error;
        }
        std::string written;
        for (const auto& layer : edit.layersWritten) {
            written += (written.empty() ? "" : ", ") + layer;
        }
        LOG_EVENT("Editor", forward ? (edit.kind == EditorEdit::Kind::Apply ? "EditsApplied" : "EditsDiscarded") : "EditUndone", edits)
            .text(std::format("{}{}: {}", forward ? "" : "undid ", describe(edit), written))
            .field("kind", kindName(edit.kind))
            .field("opinions", (int64_t) edit.opinions)
            .field("layers", written)
            .field("ms", msSince(start));
        if (autosaveOn) {
            saveOnThread(edit.layersWritten);
        }
        return std::nullopt;
    }
    if (edit.kind == EditorEdit::Kind::CameraRemove) {
        return applyRemoval(edit, forward, event);
    }
    if (forward && !edit.specsAfter) {
        edit.specsBefore = editorStage.captureSpecs(edit.layer, edit.specPath);
        captureMs = msSince(start);
        switch (edit.kind) {
            case EditorEdit::Kind::Transform:
                error = editorStage.setLocalTransform(edit.path, edit.transformAfter);
                break;
            case EditorEdit::Kind::Visibility:
                error = editorStage.setVisible(edit.path, edit.visibleAfter);
                break;
            case EditorEdit::Kind::Attribute:
                error = editorStage.setAttribute(edit.path, edit.name, edit.valueAfter, edit.layer, edit.specPath);
                break;
            case EditorEdit::Kind::Variant:
                error = editorStage.setVariant(edit.path, edit.name, edit.valueAfter.get<std::string>());
                break;
            case EditorEdit::Kind::Clear:
                error = editorStage.clearAttribute(edit.path, edit.name, edit.layer, edit.specPath);
                break;
            case EditorEdit::Kind::CameraAdd:
                error = editorStage.addCamera(edit.path, edit.transformAfter);
                break;
            case EditorEdit::Kind::Apply:
            case EditorEdit::Kind::Discard:
            case EditorEdit::Kind::CameraRemove:
                break;
        }
        if (!error) {
            auto afterStart = std::chrono::steady_clock::now();
            edit.specsAfter = editorStage.captureSpecs(edit.layer, edit.specPath);
            captureMs += msSince(afterStart);
        } else if (edit.specsBefore) {
            // A failed edit may have authored part of itself: the layer goes back to what it was, as no edit is recorded.
            if (auto restoreError = editorStage.restoreSpecs(edit.specsBefore)) {
                LOG_WARNING("Editor", "EditNotRestored", edit.path).text(std::format("{} failed, and its layer couldn't be put back: {}", describe(edit), *restoreError));
            }
        }
    } else {
        error = editorStage.restoreSpecs(forward ? edit.specsAfter : edit.specsBefore);
    }
    if (error) {
        LOG_WARNING("Editor", "EditFailed", edit.path).text(std::format("{} failed: {}", describe(edit), *error)).field("kind", kindName(edit.kind));
        return error;
    }
    LOG_EVENT("Editor", event, edit.path)
        .text(std::format("{}{} on {}{}", forward ? "" : "undid ", describe(edit), edit.layer, edit.specPath == edit.path ? std::string() : std::format(" (at {})", edit.specPath)))
        .field("kind", kindName(edit.kind))
        .field("layer", edit.layer)
        .field("ms", msSince(start))
        .field("captureMs", captureMs);
    if (edit.kind == EditorEdit::Kind::Transform) {
        preview(edit.path, forward ? edit.transformAfter : edit.transformBefore);
    }
    if (autosaveOn) {
        // The edits layer is small and saved at once; a scene's own layer (the edit target chosen in Layers) on the stage's thread.
        if (edit.layer == edits || edits.empty()) {
            saveLayer(edit.layer);
        } else {
            saveOnThread({edit.layer});
        }
    }
    return std::nullopt;
}

// A camera removal, from each layer that held it: the first time it captures each layer's specs and removes the camera; an undo puts each
// layer's back, a redo removes it again. With autosave, each layer is saved as an edit's is.
auto EditorSession::applyRemoval(EditorEdit& edit, bool forward, const char* event) -> std::optional<std::string> {
    auto start = std::chrono::steady_clock::now();
    std::optional<std::string> error;
    if (forward && !edit.removedFrom.empty() && !edit.removedFrom.front().after) {
        for (auto& layer : edit.removedFrom) {
            layer.before = editorStage.captureSpecs(layer.layer, edit.path);
            error = editorStage.removePrim(layer.layer, edit.path);
            if (error) {
                break;
            }
            layer.after = editorStage.captureSpecs(layer.layer, edit.path);
        }
        if (error) {
            // Those removed already are put back, as no edit is recorded.
            for (auto& layer : edit.removedFrom) {
                if (layer.after) {
                    std::ignore = editorStage.restoreSpecs(layer.before);
                    layer.after = nullptr;
                }
            }
        }
    } else {
        for (auto& layer : edit.removedFrom) {
            error = editorStage.restoreSpecs(forward ? layer.after : layer.before);
            if (error) {
                break;
            }
        }
    }
    if (error) {
        LOG_WARNING("Editor", "EditFailed", edit.path).text(std::format("{} failed: {}", describe(edit), *error)).field("kind", kindName(edit.kind));
        return error;
    }
    LOG_EVENT("Editor", event, edit.path)
        .text(std::format("{}{} from {}", forward ? "" : "undid ", describe(edit), edit.layer))
        .field("kind", kindName(edit.kind))
        .field("layer", edit.layer)
        .field("ms", msSince(start));
    if (autosaveOn) {
        for (const auto& layer : edit.removedFrom) {
            if (layer.layer == edits || edits.empty()) {
                saveLayer(layer.layer);
            } else {
                saveOnThread({layer.layer});
            }
        }
    }
    return std::nullopt;
}

auto EditorSession::saveLayer(const std::string& layer) -> void {
    auto start = std::chrono::steady_clock::now();
    if (auto error = editorStage.save(layer)) {
        LOG_ERROR("Editor", "LayerSaveFailed", layer).text(*error);
        return;
    }
    layerSaves++;
    LOG_EVENT("Editor", "LayerSaved", layer).text(std::format("saved {} in {:.1f} ms", layer, msSince(start))).field("ms", msSince(start));
}

auto EditorSession::saveOnThread(const std::vector<std::string>& layers) -> void {
    for (const auto& layer : layers) {
        if (std::ranges::find(threadSaves, layer) == threadSaves.end()) {
            threadSaves.push_back(layer);
        }
    }
}

auto EditorSession::startSaves() -> void {
    // Saving while the stage is busy waits for it, as an edit does; the calls queued before it are made first.
    if (threadSaves.empty() || editorStage.busy() || !waiting.empty()) {
        return;
    }
    auto layers = std::exchange(threadSaves, {});
    if (auto error = editorStage.beginSave(layers)) {
        LOG_ERROR("Editor", "LayerSaveFailed", "save").text(*error);
    }
}

EditorSession::~EditorSession() {
    if (threadSaves.empty()) {
        return;
    }
    // The stage's work finishes first (a load, a save), then what waits is saved here: the editor is closing.
    while (editorStage.busy()) {
        editorStage.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    for (const auto& layer : threadSaves) {
        saveLayer(layer);
    }
}

auto EditorSession::saveDirty() -> std::vector<std::string> {
    std::vector<std::string> dirty;
    for (const auto& layer : editorStage.layers()) {
        if (layer.dirty) {
            dirty.push_back(layer.name);
        }
    }
    saveOnThread(dirty);
    return dirty;
}

auto EditorSession::save() -> std::vector<std::string> {
    if (auto running = editorStage.busy()) {
        lastQueued = *running;
        waiting.push_back({.what = "save", .call = [this] {
                               save();
                               return std::optional<std::string>();
                           }});
        return {};
    }
    // Saving applies: the edits layer's opinions become the scene's.
    auto pendingNow = editorStage.pendingEdits();
    bool applicable = std::ranges::any_of(pendingNow, [](const EditorPending& entry) {
        return !entry.stale;
    });
    if (applicable) {
        bool autosaved = autosaveOn;
        autosaveOn = false;
        auto error = applyEdits();
        autosaveOn = autosaved;
        if (error) {
            LOG_WARNING("Editor", "SaveFailed", scene).text(std::format("saving applies the edits layer first, which failed: {}", *error));
            return {};
        }
    }
    return saveDirty();
}

auto EditorSession::setAutosave(bool on) -> void {
    if (on == autosaveOn) {
        return;
    }
    autosaveOn = on;
    LOG_EVENT("Editor", "AutosaveChanged", on ? "on" : "off").text(on ? "autosave on: every edit saves its layer" : "autosave off: edits stay in memory until saved");
}

auto EditorSession::select(const std::string& path) -> std::optional<std::string> {
    // A prim inside a payload not loaded: selected once it is, the selection kept as it is meanwhile.
    if (!path.empty() && deferred(path, std::format("select {}", path), [this, path] { return select(path); })) {
        return std::nullopt;
    }
    std::string next;
    if (!path.empty()) {
        next = editorStage.editablePath(path);
        if (next.empty()) {
            return std::format("no prim at or above {}", path);
        }
    }
    if (next == selected) {
        return std::nullopt;
    }
    selected = next;
    selectedRevision++;
    LOG_EVENT("Editor", "SelectionChanged", selected.empty() ? "(none)" : selected)
        .text(selected.empty() ? std::string("selection cleared") : (selected == path ? std::format("selected {}", selected) : std::format("selected {} for {}", selected, path)))
        .field("prim", selected)
        .field("asked", path);
    return std::nullopt;
}
