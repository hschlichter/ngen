#pragma once

#include <expected>
#include <functional>
#include <string>

class ConsoleCommands;
class EditorAssets;
class EditorConsole;
class EditorProcesses;
class EditorSession;
class EditorViews;
class ViewControls;
class RpcRecords;
class RpcRegistry;

// The editor's RPC methods: scene.*, layer.*, prim.*, selection.set and edit.*. Its windows call the same EditorSession functions, so every
// edit a human makes, an agent can make (src/editor/README.md has the list).
auto registerEditorMethods(RpcRegistry& registry, EditorSession& session) -> void;
// The console commands for --script: open, save, autosave, edit-target, select, transform, visible, attr, clear, variant, load, find, filter,
// undo, redo.
auto registerEditorConsoleCommands(ConsoleCommands& console) -> void;
// The `editor` and `history` records.
auto registerEditorRecords(RpcRecords& records, const EditorSession& session, const EditorViews& views) -> void;
// The tools' methods, console commands and records: editor.tool and `tool` (the 3D View's gizmo tool), editor.debugWindow (the Debug
// menu), assets.repack and `repack`, camera.add and `camera-add`, camera.remove and `camera-remove`; the
// `hostedview` record (what the editor sets and reads of the 3D View's view), `assetserver` (the link to the asset server) and `heuristics`
// (the scene's LOD heuristics, as the LOD and Streaming panes list them).
auto registerEditorToolCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, EditorSession& session, ViewControls& controls, EditorAssets& assets, EditorConsole& logConsole, const EditorProcesses& processes) -> void;

// Adds a camera to the scene where the 3D View's camera is: asks the view for its transform (view.camera.get) and makes the edit when it
// answers, on the main thread (EditorSession::addCamera). `done` gets the camera's path, or why none was added. camera.add and the Camera
// pane's Add current use it.
auto addCameraAtView(EditorSession& session, ViewControls& controls, const std::string& name, std::function<void(const std::expected<std::string, std::string>&)> done) -> void;
