#pragma once

#include "consolecommands.h"
#include "rpcrecords.h"
#include "rpcregistry.h"

class ViewUI;
struct ViewContext;

// The UI's commands: view.window and its console command `window` open and close a window by name, optionally at a tab
// (src/ui/tabrequest.h); the `windows` record says which are open.
// view.world.inspect (`world-inspect`) opens the World window at a prim; the `worldwindow` record is its state. For an editor hosting the
// view: view.ui.windows lists the windows the menu bar opens, view.ui.window opens one, view.status answers what the status bar shows.
// `ui` and `view` outlive the registry.
auto registerUiCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewUI& ui, const ViewContext& view) -> void;
