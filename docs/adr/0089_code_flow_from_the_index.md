# 89. ngen-code shows a function's flow on the graph, extracted in the index pass; threads and hand-offs are inferred from the code

Date: 2026-12-16

## Status

Accepted. The flow card is superseded by [ADR 90](0090_flow_pane_columns_per_call_level.md): the flow is read in a pane under the canvas,
one column per call level. The folds are superseded by [ADR 91](0091_flow_reads_as_named_calls_in_groups.md): calls by name in groups
headed in words, the same for every function.

## Context

`ngen-code` shows ngen's code as one graph on a canvas: targets, files and symbols, and the links, includes, references and inheritance
between them. It showed where code is and what it depends on, not what it does: the index recorded a `References` edge per use, without
order, line, loops or branches, so `view.cpp`'s start-up, main loop and shut-down could not be read from it. Which threads a program starts
and where work passes between them was not shown anywhere but the profiler's timeline of a running process.

Two mockups were reviewed. A separate Flow mode with timings, beside the graph, read as a list but left the graph and was cluttered with
libraries, hand-offs and virtual calls on every row. The graph is where reading and drilling down start.

## Decision

Locked with Henrik on 2026-12-16:

- **The flow is shown on the graph, in place.** Follow draws a function's calls as edges to where they land; the flow card opens beside the
  function's row with its steps, folded at its loop (Start-up, the loop, Shut-down for `main`). Stepping into a call flies the camera to the
  callee's row and opens its card, with a trail back. The canvas position says where the callee lives.
- **The flow is extracted while indexing**, in the same libclang walk as the graph, and stored in the index cache with the unit's result. A
  flow is then a lookup; there is one parser path. The cost is cache size (+13 %).
- **Threads are found from each program's `main`** through the flow's calls: each `std::thread`/`std::jthread` start is a thread, named by the
  literal given to `profile::registerThread`; the job system's entry points (`JobSystem::submit`, `parallelFor`, `workerLoop`) are named in the
  model, so a job's calls are the workers'. Indirect calls are steps with no edge.
- **Hand-offs are inferred from shared members**: written in a function only one thread reaches, read or taken in one only another reaches,
  under a lock both hold or atomically. They are shown as inferred, with members and locks, so each can be checked. Those through functions
  most threads run (the profiler's, the log's) are marked shared and kept off the canvas.
- **No timings.** The profiler's zones carry file and line and could join the flow later, in a plan of their own.

Rejected: a Flow mode beside the graph (leaves the graph, cluttered); columns per call level (cover the graph); parsing a function's unit
again when its flow opens (about a second a function, a second parser path); hand-offs authored as annotations (more to keep up, misses
those nobody annotated); a general rule for what runs a job's lambda (the job system is ngen's own; naming it is cheaper).

## Consequences

- Easier: reading a program from `main` down, on the canvas, from a script or over RPC (`code.flow`, `code.threads`), without running it.
- Easier: a thread's reach and its hand-offs are listed for review; a lock missing from one side shows as a hand-off absent.
- Harder: the hand-offs are approximate. Of ngen-view's 106, checked by hand on 2026-12-16: 73 hold (the 35 shared ones among them), 16
  hold but are incidental (a read for a record, a shut-down ordered by a join, two consumers of one queue), 6 start on the wrong thread (a
  callback registered in a lambda counts on the registering thread), and 11 mix two objects of one class (`RpcServer`'s two instances).
- Harder: thread names set at runtime are not seen; such a thread is named after its entry function.
- Harder: the index walk and its cache format carry the flow; a change to the walk bumps the cache version and costs a full parse.

## Verification

- Sources: [plan_code_flow.md](../plan_code_flow.md), `src/code/README.md` ("Flow and threads", "Limits").
- Code:
  - Extraction: `src/code/clangindex.h` (`FlowItem`, `IndexedFlow`, `MemberAccess`); `src/code/clangindex.cpp` (`visitFlowNode`,
    `finishFlow`, `noteMemberUse`, `noteMemberCall`); `src/code/indexcache.cpp` (`cacheVersion`, flows written with each unit).
  - Model: `src/code/codeflow.h` (`FlowModel`, `ProgramThreads`, `HandOff`); `src/code/codeflow.cpp` (`buildFlowModel`, `foldsOf`,
    `reachFrom`, `buildThreads`); `src/code/codeproject.cpp` (`mergeModel`: one `main` node per definition place).
  - Canvas: `src/code/ui/flowpane.*` (`FlowPane`, the card's successor, ADR 90), `src/code/ui/flowlayer.*` (`FlowLayer::drawFollow`, `drawThreads`),
    `src/code/flownav.*` (`openFlow`, `stepIn`, `stepBack`, `stepHandsTo`).
  - Runtime access: `src/code/codecommands.cpp` (`code.flow`, `code.threads` records and methods; `flow`, `step`, `back`, `follow`,
    `threads` console commands).
- Differs from plan: `main` split by definition place rather than (USR, target); comments read from the file's text; more step kinds
  (lambda, indirect, address); thread starts also from containers of threads and `std::make_unique`; overrides from
  `clang_getOverriddenCursors`; F stays Fit all (Follow is a button and a command); shared hand-offs marked.
