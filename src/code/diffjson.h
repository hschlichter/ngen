#pragma once

#include "codediff.h"

#include <nlohmann/json.hpp>

// The changes against a base as JSON and as text: what the `code.changes` record, the `code.change` method and `ngen-code diff` print. The
// summary leaves out what differs from run to run (timings, what the cache served) unless `withIndex`, so two runs print the same bytes.

auto changesJson(const ChangeSet& changes, bool withIndex) -> nlohmann::json;
// One node's change: a head node, or with `head` 0 a node only the base has.
auto nodeChangeJson(const ChangeSet& changes, NodeId head, NodeId base) -> nlohmann::json;
auto printChanges(const ChangeSet& changes) -> void;
auto printNodeChange(const nlohmann::json& change) -> void;
// The name a call is shown by: what it lands on, or the call as written.
auto callName(const CodeGraph& graph, const FlowStep& step) -> std::string;
