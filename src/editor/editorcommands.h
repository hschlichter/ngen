#pragma once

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
// menu), assets.repack and `repack`; the
// `hostedview` record (what the editor sets and reads of the 3D View's view), `assetserver` (the link to the asset server) and `heuristics`
// (the scene's LOD heuristics, as the LOD and Streaming panes list them).
auto registerEditorToolCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, EditorSession& session, ViewControls& controls, EditorAssets& assets, EditorConsole& logConsole, const EditorProcesses& processes) -> void;
