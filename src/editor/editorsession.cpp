#include "editorsession.h"

#include "log.h"

#include <chrono>
#include <format>

namespace {

auto msSince(std::chrono::steady_clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

auto describe(const EditorEdit& edit) -> std::string {
    if (edit.kind == EditorEdit::Kind::Visibility) {
        return std::format("{} {}", edit.visibleAfter ? "show" : "hide", edit.path);
    }
    return std::format("transform {}", edit.path);
}

auto kindName(EditorEdit::Kind kind) -> const char* {
    return kind == EditorEdit::Kind::Visibility ? "visibility" : "transform";
}

} // namespace

auto EditorSession::open(const std::string& path) -> std::optional<std::string> {
    auto start = std::chrono::steady_clock::now();
    if (auto error = editorStage.open(path)) {
        LOG_ERROR("Editor", "EditorSceneOpenFailed", path).text(*error);
        return error;
    }
    scene = path;
    undoStack.clear();
    redoStack.clear();
    selected.clear();
    selectedRevision++;
    auto layers = editorStage.layers();
    LOG_EVENT("Editor", "EditorSceneOpened", path)
        .text(std::format("opened {}: {} layers in its layer stack, edit target {}, in {:.0f} ms", path, layers.size(), editorStage.editTarget(), msSince(start)))
        .field("layers", (int64_t) layers.size())
        .field("ms", msSince(start));
    return std::nullopt;
}

auto EditorSession::setTransform(const std::string& path, const glm::mat4& local) -> std::optional<std::string> {
    auto before = editorStage.localTransform(path);
    if (!before) {
        return std::format("no prim at {} takes a transform", path);
    }
    EditorEdit edit = {
        .kind = EditorEdit::Kind::Transform,
        .path = path,
        .layer = editorStage.editTarget(),
        .transformBefore = before->matrix,
        .transformAfter = local,
    };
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

auto EditorSession::setVisible(const std::string& path, bool visible) -> std::optional<std::string> {
    auto prim = editorStage.prim(path);
    if (!prim || !prim->imageable) {
        return std::format("no prim at {} has a visibility", path);
    }
    EditorEdit edit = {
        .kind = EditorEdit::Kind::Visibility,
        .path = path,
        .layer = editorStage.editTarget(),
        .visibleBefore = prim->visible,
        .visibleAfter = visible,
    };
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
    if (forward && !edit.specsAfter) {
        edit.specsBefore = editorStage.captureSpecs(edit.layer, edit.path);
        if (edit.kind == EditorEdit::Kind::Transform) {
            error = editorStage.setLocalTransform(edit.path, edit.transformAfter);
        } else {
            error = editorStage.setVisible(edit.path, edit.visibleAfter);
        }
        if (!error) {
            edit.specsAfter = editorStage.captureSpecs(edit.layer, edit.path);
        }
    } else {
        error = editorStage.restoreSpecs(forward ? edit.specsAfter : edit.specsBefore);
    }
    if (error) {
        LOG_WARNING("Editor", "EditFailed", edit.path).text(std::format("{} failed: {}", describe(edit), *error)).field("kind", kindName(edit.kind));
        return error;
    }
    LOG_EVENT("Editor", event, edit.path)
        .text(std::format("{}{} on {}", forward ? "" : "undid ", describe(edit), edit.layer))
        .field("kind", kindName(edit.kind))
        .field("layer", edit.layer);
    if (autosaveOn) {
        saveLayer(edit.layer);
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

auto EditorSession::save() -> std::vector<std::string> {
    std::vector<std::string> saved;
    for (const auto& layer : editorStage.layers()) {
        if (layer.dirty) {
            saveLayer(layer.name);
            saved.push_back(layer.name);
        }
    }
    return saved;
}

auto EditorSession::setAutosave(bool on) -> void {
    if (on == autosaveOn) {
        return;
    }
    autosaveOn = on;
    LOG_EVENT("Editor", "AutosaveChanged", on ? "on" : "off").text(on ? "autosave on: every edit saves its layer" : "autosave off: edits stay in memory until saved");
}

auto EditorSession::select(const std::string& path) -> std::optional<std::string> {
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
