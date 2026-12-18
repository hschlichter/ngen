#pragma once

#include "consolecommands.h"
#include "rpcrecords.h"
#include "rpcregistry.h"

class ViewUI;

// The UI's commands: view.window and its console command `window` open and close a window by name, optionally at a tab
// (src/ui/tabrequest.h); the `windows` record says which are open.
// view.hierarchy.inspect (`hierarchy-inspect`) opens the Hierarchy window at a prim; the `hierarchywindow` record is its state. `ui` outlives
// the registry.
auto registerUiCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, ViewUI& ui) -> void;
