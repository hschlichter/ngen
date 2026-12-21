#pragma once

class ConsoleCommands;
class EditorSession;
class EditorViews;
class RpcRecords;
class RpcRegistry;

// The editor's RPC methods: scene.*, layer.*, prim.*, selection.set, edit.* and view.editor.attach. Its windows call the same EditorSession functions, so every
// edit a human makes, an agent can make (src/editor/README.md has the list).
auto registerEditorMethods(RpcRegistry& registry, EditorSession& session, EditorViews& views) -> void;
// The console commands for --script: open, save, autosave, edit-target, select, transform, visible, undo, redo.
auto registerEditorConsoleCommands(ConsoleCommands& console) -> void;
// The `editor` and `history` records.
auto registerEditorRecords(RpcRecords& records, const EditorSession& session, const EditorViews& views) -> void;
