#pragma once

#include "canvasstate.h"
#include "codeproject.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ConsoleCommands;
class RpcRecords;
class RpcRegistry;

// ngen-code's records, RPC methods and console commands (src/code/README.md, "Commands"). The window and the command line answer from the
// same functions, so what an agent reads is what the window shows.

// A node by its full name, its short name, or "#<id>". Of several matches, targets and files win over types, types over functions.
auto resolveNode(const CodeGraph& graph, std::string_view name) -> std::optional<NodeId>;

auto registerCodeCommands(RpcRegistry& registry, ConsoleCommands& console, RpcRecords& records, CodeProject& project, CanvasState& canvas)
    -> void;

// The command line without a window: `index`, `find <text>`, `node <name>`, `edges <name> <kind> in|out`, `source <name>`, `layout`. Prints
// JSON with `--json`, text otherwise. Returns the process's exit code.
auto runCodeQuery(const CodeModel& model, const std::vector<std::string>& args, bool json) -> int;

struct ChangeSet;

// `diff <base>` (the summary) and `diff <base> <name>` (one node's change: a node of the working tree, else one only the base has).
auto runDiffQuery(const ChangeSet& changes, const std::vector<std::string>& args, bool json) -> int;
