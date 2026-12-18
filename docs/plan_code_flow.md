# Code flow: following what a function does, from the graph

**Status. Landed.** Decisions 1–5 locked 2026-12-16 as recommended, with the graph first and no timings (direction from review of the
mockups); the open questions locked the same day as decisions 6–8, each as recommended. Built and verified 2026-12-16, every hand-off checked
by hand (Results); recorded as [ADR 89](adr/0089_code_flow_from_the_index.md).

`ngen-code` shows where code is and what it links to. This plan adds what it does, in order: pick `main` in `src/apps/view.cpp` and follow its
start-up, its main loop and its shut-down, step into any call, and see which threads it starts and where work passes from one thread to another.
The graph stays the main stage. The flow opens in place on the canvas, at the function's row, and each step leads to the place on the canvas
of the function it calls.

Mockups (private claude.ai artifact, real layout from `code.layout` and real calls from libclang):
https://claude.ai/artifact/SVoRWQZNu96oUvppVQCmwB. Boards 10–13 ("Graph first") are this plan. Boards 6–9 are the first attempt, kept as a
record: a separate flow view with timings, rejected because it was cluttered and left the graph.

Builds on [plan_code_browser.md](plan_code_browser.md) (the graph, the index, the canvas and the runtime surface it adds to).

## Current state

- **The index records references, not calls.** `clangindex.cpp` records a `References` edge from the enclosing symbol for every `CallExpr`,
  `DeclRefExpr` and `MemberRefExpr` (`src/code/clangindex.cpp:273`), deduplicated by (from, to, site file). Order, line, the statement around
  a call, and loops and branches are not kept. Calls inside a lambda count as the enclosing function's.
- **`main` is one node for every program.** All programs' `main` share the USR `c:@F@main#I#**C#`, so `CodeProject` merges them by USR into one
  node, placed at `src/apps/packershader.cpp:32` with 507 outgoing references (observed: `code.node #411`). `src/apps/view`'s chip has no
  `main` row. A flow that starts from `main` needs one node per program.
- **Members draw in their class's row.** A chip lists top-level symbols only; a method is drawn in its class's row (`symbolRowRect`,
  `src/code/ui/codecanvas.cpp:69`). `ViewFrame::sendSceneInputs` is on the canvas as the `ViewFrame` row in `viewframe`'s chip. A chip shows a
  fixed number of rows and "+N more" (`viewscene`: 10 rows, 12 more; `ViewScene` itself is under "+12 more").
- **libclang hides some calls.** In a check with libclang's Python binding over `view.cpp` (scratch script, not in the repository), a call whose
  value is discarded, such as `renderer.addExtension(…)`, and the calls in `if (!renderer.init(…))`, came as `UNEXPOSED_EXPR`, with the callee
  only on the `MEMBER_REF_EXPR` below. The index already takes `MemberRefExpr` and `DeclRefExpr`, so it has these references; flow extraction
  must take them as calls too.
- **What `main`'s flow is, extracted** (the same check): 121 top-level statements; start-up `view.cpp:186–535` in 11 blocks, each under a
  comment (`// SDL init and window`, `// Job system`, …); the loop `while (!frame.quit)` at `view.cpp:541–615` with 24 project calls; shut-down
  `view.cpp:617–647`. Seven of the 24 calls are virtual (`ViewHooks::*`) through `ViewHooks& hooks = uiHooks;` (`view.cpp:463`).
- **Threads are started in code ngen-code can see.** `std::jthread` in `RenderThread::start` (`renderthread.cpp:11`) and the `ViewScene`
  constructor (`viewscene.cpp:78`), `std::thread` in `RpcServer` (`rpcserver.cpp:50`), `LogStream` (`logstream.cpp:49`) and the job system's
  workers (`jobsystem.cpp`). Each entry function names its thread with `profile::registerThread("Render")` and the like.
- **Hand-offs go through members under a lock.** `submitSceneChanges` writes `pendingChanges` and `submitted` under `uploadMutex`; `threadLoop`
  takes them under the same mutex (`renderthread.cpp:43–57`, `86–96`). The same pattern holds for the snapshot (`snapshotMutex`), the cull
  result (`cullResultMutex`), `ViewScene::post` → `run` (`requests`, `mutex`) and `ViewScene::publish` → `update` (`published`, `mutex`). The
  upload budget goes through an atomic (`uploadBudgetWanted`).

## Scope

In:
- One node per program for a function defined in several targets (`main`), so each program's `main` is its own.
- Flow extraction in the index: per function definition, its statements in order: calls (with line and the call as written), loops, branches,
  blocks with the comment above them, returns, and thread starts.
- Threads: entry functions found from thread starts; what each thread reaches through calls; hand-offs between threads through shared members.
- On the canvas: **Follow** (where a function's calls go, at any level), the **flow card** (the steps, opened in place at the function's row),
  **stepping in** (the camera goes to the callee, the card follows) and back, and a **Threads** overlay (files painted by the threads that run
  them, entry functions and hand-offs marked).
- Records, RPC methods, console commands and command-line verbs for all of it.

Out:
- **Timings.** No profiler data in this plan, in any view.
- A static callee for calls through function pointers and `std::function` (decision 7).
- Flow across processes (RPC calls to the asset server), and data flow beyond the members of a hand-off.
- Editing.

## Decisions

### 1. Where the flow is shown

- **A. On the graph, in place** (chosen). Follow draws the function's calls as edges to where they land (board 10). The flow card opens at the
  function's row and lists the steps; the selected step's edge goes to its callee, or to a marker at the canvas edge that points the way to
  it (board 11).
- **B. A Flow mode beside Graph** (boards 6–9). A list reads in order, but it leaves the graph, and with libraries, hand-offs and virtual calls
  on every row it was cluttered.

**Locked: A** (2026-12-16), because the graph is where reading starts and where drilling down starts.

### 2. Stepping into a call

- **A. The camera follows the call** (chosen). Choosing a step selects its callee; the canvas flies to the callee's row and the card follows,
  showing the callee's steps. A trail at the top of the canvas (`main › Main loop › 8 · frame.sendSceneInputs()`) goes back (board 12). A row
  the flow touches unfolds from "+N more".
- **B. Columns, one per call level** (board 7). The caller stays visible, but the columns cover the graph.

**Locked: A**, because the position on the canvas says where the callee lives.

**Revisited 2026-12-16, after use:** the card lost the caller on every step in and covered the canvas. Stepping in now opens a column to the
right in a pane under the canvas, as board 7 has, and the canvas still flies to the callee
([ADR 90](adr/0090_flow_pane_columns_per_call_level.md)).

### 3. When the flow is extracted

- **A. While indexing** (chosen), in the same walk, stored in the index cache with the rest of a unit's result. A flow is then a lookup.
- **B. On demand**, parsing a function's unit again when its flow is opened: about a second for `view.cpp`, and a second parser path.

**Locked: A.** The cost is cache size (Verification measures it).

### 4. Hand-offs between threads

- **A. Found from shared members** (chosen): a member written in a function one thread reaches and read in a function another thread reaches,
  both under the same mutex, or the member is atomic. Shown as inferred, with the member and lock names so each one can be checked.
- **B. Authored**, as annotations in the code. Exact, but it is more to keep up, and it misses hand-offs nobody annotated.

**Locked: A.**

### 5. Timings

Not part of this plan (2026-12-16). The profiler's zones carry `file` and `line`, so they could join the flow later; that is a separate plan if
it is wanted.

### 6. What a worker runs

A lambda given to `JobSystem::submit` or `JobSystem::parallelFor` runs on a worker. **Locked** (2026-12-16): the model names the job system's
entry points, so such a lambda's calls are painted with the Workers thread, not the thread that submits it. The job system is ngen's own, so
naming it is cheaper than a general rule.

### 7. Calls through function pointers and `std::function`

**Locked** (2026-12-16): such a call is an *indirect* step with no edge. As a hint, it lists the functions the same function names without
calling them (a handler passed on, `&RpcServer::ioLoop`).

### 8. Names of the folds outside `main`

**Locked** (2026-12-16): a function with a top-level loop folds into "Before the loop", the loop's condition, and "After the loop"; a
program's `main` uses Start-up and Shut-down.

**Revisited 2026-12-17, after use:** the code in the pane and `main`'s own folds did not read as one look. The pane now shows every function
alike, its calls by name in groups headed in words, with no folds; the code stays in the code drawer
([ADR 91](adr/0091_flow_reads_as_named_calls_in_groups.md)).

## Steps

1. **One node per program for `main`.** In `CodeProject`'s merge (`src/code/codeproject.cpp:188`), a function with definitions in more than one
   target gets one node per target, keyed by (USR, target). A reference resolves to the node of the referring unit's target when there is one.
   `code.find main` then lists one `main` per program; the name shown is `main` with its target (`main · ngen-view`). The cache version
   (`cacheVersion`) goes up.

2. **Flow extraction** in `src/code/clangindex.*`. While walking a function definition, record its statements as a flat list in source order:

   ```cpp
   enum class FlowKind : uint8_t {
       Call,
       Loop,
       Branch,
       Else,
       Block,
       Return,
       ThreadStart,
   };

   struct FlowItem {
       FlowKind kind = FlowKind::Call;
       // The enclosing Loop, Branch, Else or Block; -1 at the function's top level.
       int32_t parent = -1;
       uint32_t line = 0;
       uint32_t endLine = 0;
       // Call and ThreadStart: the callee, or the thread's entry function.
       std::string calleeUsr;
       // The call as written, or the condition of a loop or branch, up to 80 characters.
       std::string text;
       // The comment block right above the statement, if any.
       std::string comment;
       bool isVirtual = false;
   };

   struct IndexedFlow {
       std::string functionUsr;
       std::vector<FlowItem> items;
   };
   ```

   A call is a `CallExpr` with a referenced function, or a `MemberRefExpr` or `DeclRefExpr` to a function whose call libclang does not expose,
   one per source position. Only calls to the project's functions are steps; calls into the standard library and `external/` are not. Comments
   come from `clang_tokenize` over the lines between a statement and the one before it. A `std::thread` or `std::jthread` constructed with a
   lambda or a member function records a `ThreadStart` whose entry is the first project call in the lambda (`threadLoop`, `run`); the lambda's
   other calls are not the enclosing function's steps. `UnitResult` gains `std::vector<IndexedFlow> flows`; `indexcache.*` writes and reads it.

3. **Members and locks for hand-offs**, in the same walk: per function, the members it reads and writes, each with the mutexes held at that
   point (a `lock_guard`, `unique_lock` or `scoped_lock` in an enclosing block, on a member mutex), and whether the member is `std::atomic`. A
   write is the left side of an assignment, a compound assignment, `std::exchange` or `std::move` from it, or a non-const member call on it.

4. **The model** in `src/code/codeflow.*` (new, no ImGui): `FlowTable` (function node → its items), the virtual calls resolved to their
   overrides (from `Inherits` edges and the override's USR), and `ThreadModel` per program: its entries (`main`, then each `ThreadStart`
   reached from it), each thread's name (the string literal given to `profile::registerThread` in the entry, else the entry's name), the
   functions and files each thread reaches through calls, and the hand-offs between threads (decision 4). `CodeModel` holds both.

5. **The canvas** in `src/code/ui/`:
   - `flowcard.*`: the card. It is anchored at the function's row and folds the flow at the top level: the statements before the first top-level
     loop, each top-level loop, and the statements after it. In a program's `main` they are titled Start-up, the loop's condition, and Shut-down.
     Inside a fold, a comment-led block is one named step and each call is one step. A step shows its call as written, the target it lands in,
     and a hand-off mark when it crosses threads.
   - Follow (`F`, the inspector's Follow button, or a double-click on the row): edges from the function's row to where its calls land, wider for
     more steps and dashed for calls made only before or after the loop, at every level of detail (board 10). Thread starts are marked on the
     target that starts them.
   - Stepping in: a click or `Enter` on a step selects its callee, flies the camera there, unfolds its row if it is under "+N more", and opens
     its card. `Backspace` or the trail's back button returns. A callee off the canvas gets a marker at the edge, in its direction.
   - The **Threads** checkbox in the toolbar: chips painted with the threads that reach their functions, entry pills, hand-off marks, and the
     inspector's THREADS and HAND-OFFS sections when a program is selected (board 13).
   - `codecanvas.*` draws the overlays; `codewindow.*` adds the checkbox, the trail and the keys.

6. **Runtime access** in `src/code/codecommands.*` and `src/apps/code.cpp` (Visibility).

7. **Documentation.** `src/code/README.md` gains "Flow and threads": what a step is, how hand-offs are inferred, and their limits. `GLOSSARY.md`
   gains *flow*, *step*, *hand-off* and *entry function*, and notes that *flow* here is not the engine's flow that library READMEs describe.

## Visibility

- **Records:** `code.flow`, the open card: function, trail, selected step, fold states. `code.threads`, the overlay: on or off, the program, its
  threads (name, entry, start site) and hand-offs (threads, functions, members, lock).
- **RPC methods:** `code.flow {name}` returns a function's flow items; `code.flow.open {name}`, `code.flow.step {index}`, `code.flow.back`;
  `code.follow {name?}` shows or clears Follow; `code.threads {program}` returns the thread model; `code.threads.show {show}`.
- **Console commands:** `flow <name>`, `step <n>`, `back`, `follow [name]`, `threads [on|off]`.
- **Command line:** `ngen-code flow <name>` prints a function's flow as indented text; `ngen-code threads <program>` prints threads and
  hand-offs. Both work without a window, as `find` and `node` do.
- **Log:** `IndexFinished` gains `flows`, `calls`, `thread_starts` and `handoffs` fields. No event per frame.
- **Window:** the flow card, Follow edges, the trail and the Threads overlay on the canvas; FLOW, STEP, THREADS and HAND-OFFS sections in the
  inspector.

## Verification

1. `code.find main` lists one `main` per program that defines one, and `main · ngen-view` is declared at `src/apps/view.cpp:185`. The
   `src/apps/view` chip has a `main` row.
2. `ngen-code flow "main · ngen-view"` prints three top-level folds. Start-up has 11 comment-named steps, from "Tracy's client…" to "The start
   camera…". The loop's 24 calls are, in order, the 24 project calls of `view.cpp:544–614`. Shut-down includes `RenderThread::stop` and
   `JobSystem::shutdown`.
3. The flow includes the calls libclang hides: the three `Renderer::addExtension` calls (`view.cpp:406–408`), and `RhiDeviceVulkan::init` and
   `Renderer::init` inside their `if` conditions.
4. The seven `hooks.*` steps resolve to `UiHooks`, and `UiHooks::afterScene`'s flow calls `ToolsHooks::afterScene` (`uihooks.cpp:40`).
5. `code.threads ngen-view` lists Main, Render, Scene, the job workers, RPC I/O, Log I/O and the asset client's I/O thread. Their entries are
   `main`, `RenderThread::threadLoop`, `ViewScene::run` and the loops in `jobsystem.cpp`, `rpcserver.cpp` and `logstream.cpp`. Every thread
   name in a `--frames` run of ngen-view's `profile` record is on the list (the `GPU` track is not a thread), or the README's limits name it.
6. `code.threads ngen-view` lists the six hand-offs in Current state, with their members and locks. Any other hand-off it lists is checked by
   hand and kept or named as a false positive in the README's limits.
7. A cached run and a `--no-cache` run print the same `ngen-code flow` and `ngen-code threads` output. The cache folder's size before and
   after the change is recorded here; it grows by less than half.
8. Screenshots from a `--script` (`select`, `follow`, `flow`, `step 8`, `threads on`, `screenshot`) show what boards 10–13 show: Follow edges
   from `ngen-view` to its targets, the card at `main`'s row, the camera at `ViewFrame` with its card after `step 8`, and the painted chips.
   The log has no warnings or errors.

## Open questions

None: the three were locked as decisions 6–8.

## Deferred / follow-ups

- **Timings on steps**, by joining the profiler's zones (`file`, `line`) to flow items. Trigger: asked for.
- **Flow across processes**: an RPC call as a step that leads to the method's handler in the other program. Trigger: following a request into
  `ngen-asset-server` becomes a use case.
- **Hand-offs through lock-free queues and condition variables alone.** Trigger: one is missed by verification 6.

## Results (2026-12-16)

Run on linux-vulkan/release, 24 threads, 191 units, 0 with errors.

1. **`main` per program.** `find main` lists 31 nodes, `main · ngen-cli` to `main · ngen-example-pushconstants`; `node "main · ngen-view"`
   is declared at `src/apps/view.cpp:185`, and the `src/apps/view` chip has a `main` row (screenshot).
2. **`main · ngen-view`'s folds.** Start-up 62 calls, `while (!frame.quit)` 33, Shut-down 9. The plan's counts were wrong: start-up has 20
   comment-led blocks, from "Tracy's client…" to "The endpoint is tooling…" (every `//` comment above a statement that calls something, not only
   the 11 section headers the Python check counted), and the start camera's comment is on its `if`. The loop's 33 steps are, in order, the 33
   project calls of `view.cpp:541–615` (`PROFILE_FRAME_MARK`, a macro, and `SDL_GetWindowSizeInPixels`, outside the project, are not); the
   check that counted 24 missed the calls libclang shows only as `MemberRefExpr`. Shut-down has `RenderThread::stop` and
   `JobSystem::shutdown`.
3. **Hidden calls.** The three `Renderer::addExtension` calls, and `RhiDeviceVulkan::init` and `Renderer::init` in their `if` conditions, are
   steps.
4. **Virtual calls.** Eight `hooks.*` steps (not seven: `fillSnapshot` was missed) resolve to `UiHooks::*`, through
   `ViewHooks& hooks = uiHooks;`. `UiHooks::afterScene`'s step 8 is `tools.afterScene(frame)` → `ToolsHooks::afterScene` (`uihooks.cpp:40`).
5. **Threads.** `threads ngen-view`: Main (`main`), Workers (`JobSystem::workerLoop`), Scene (`ViewScene::run`), Render
   (`RenderThread::threadLoop`), Log I/O (`LogStream::loop`, started through `std::make_unique<LogStream>`), two `RpcServer::ioLoop` threads,
   and Tracy's and the stall watch's. A 70-frame ngen-view run's `profile` record has the tracks Main, Scene, Render, Log I/O, RPC I/O, Asset
   I/O, Worker 0–22 and GPU: RPC I/O and Asset I/O are the two `RpcServer` threads, named at runtime, and the README's limits say so; the
   workers are one thread here; GPU is not a thread.
6. **Hand-offs.** The six in Current state are listed with their members and locks: `submitSceneChanges` › `threadLoop` (`pendingChanges`,
   `submitted`, `uploadMutex`), `submitSnapshot` › `threadLoop` (`snapshotMutex`), `threadLoop` › `latestCullResult` (`cullResultMutex`),
   `ViewScene::post` › `run` (`requests`, `mutex`), `ViewScene::publish` › `update` (`published`, `mutex`), `setUploadBudget` › `threadLoop`
   (`uploadBudgetWanted`, atomic). Every other one was checked by hand against the source. The first check found two faults in how accesses
   were classified, both fixed: an element assigned (`connections[id] = …`, `pendingCalls[{id, callId}] = …`) counted as a read, and a lookup
   in a non-const member function (`connections.find(id)`, `ready.find(id)`) as a write. Together they turned `RpcServer`'s calls and
   `AssetClient`'s answers the wrong way round. After the fix, of ngen-view's 106:
   - **73 hold**, work or a value passed under the lock or atomic shown: the 35 shared ones (each thread's open profiler zones and track
     name, read by the stall watch's `check`); the job system's queue and stop flag; `ViewScene`'s requests, camera, retired snapshots,
     answers, published snapshot, `idle` state and changes; the profiler's over-budget reset; the pipeline registry's entries registered on
     Main and read on Render; every `RenderThread` one (stop, snapshot and its slot, scene changes, upload budget, geometry limit, shader
     reloads, drawn-up-to, stats, cull result, captures); `RpcServer` started, connected, and `call` › `handleFrame` and `closeConnection`
     from the threads that ask the asset server; the endpoint's I/O thread draining what `LogStream` and `finishLog` wait on.
   - **16 hold but are incidental**, shared state rather than work passed: reads for a record (`JobSystem::stats`,
     `ViewScene::requestCounts`, `profile::overBudget`), the scene thread resetting the camera Main posted (`cameraAspect`), the pipeline
     registry's and `RpcServer`'s shut-down (ordered by the threads' join, not the lock), the job queue's two consumers (`workerLoop` and
     `tryExecuteFrameJob`, both ways), and `AssetClient::take` and `find` sharing `ready`.
   - **6 start on the wrong thread**: `AssetClient`'s `onMessage` and `ViewScene`'s answered callback are registered in lambdas, so they count
     on Main where Asset I/O runs them.
   - **11 mix two objects**: `RpcServer` is the endpoint's (thread `· start`) and the asset client's (`· startWithoutListening`); the walk
     cannot tell instances apart, so each one's hand-offs also show on the other's thread.

   The README's limits name the last three kinds.
7. **Cache.** `flow "main · ngen-view"` and `threads ngen-view` print byte-identical output with the cache and with `--no-cache`. The cache
   folder went from 27,580,831 to 31,274,350 bytes (+13.4 %).
8. **Headless.** A script (`select ngen-view`, `follow main · ngen-view`, `zoom targets`, `flow main · ngen-view`, `step 8 in`, `threads on`,
   with screenshots and records) shows the Follow edges to `main`'s targets, the card at `main`'s row with the loop open, the camera at
   `ViewFrame` after stepping into `frame.sendSceneInputs()` with its card and the trail back to `main`, and the chips painted by thread.
   `code.flow` after the step: `ViewFrame::sendSceneInputs`, runs on Main, trail `main · ngen-view`. The log has no warnings or errors.

## Where the code differs from this plan

- **`main` is split by definition place, not by (USR, target).** A USR defined in more than one place gets a node per place, and each unit's
  references go to the one it can see; the node's `usr` is still the shared one.
- **Comments are read from the file's text** between a statement and the one before it, not with `clang_tokenize`. A comment-led block ends
  at a blank line, and a comment above `{ … }` names that block alone. A comment above a loop or branch stays on it.
- **More step kinds.** `Lambda` (with the function it is passed to), `Indirect` (decision 7) and `Address` (a function named, not called,
  kept as a hint) join the plan's seven; `FlowItem` keeps the receiver's class for a virtual call. `else if` is an `Else` beside its `if`,
  not a branch inside an else. A `return` inside a lambda is not a step of its own.
- **Thread starts** also come from `emplace_back`/`push_back` on a container of threads and `std::make_unique<T>` (whose constructor starts
  one: `LogStream`). The entry is the last project call in the lambda; the lambda's calls stay under the thread start in the card.
- **Virtual calls resolve through `clang_getOverriddenCursors`**, kept per symbol in the index, not through `Inherits` edges and USRs.
- **Folds take the loop with the most calls** at the top level or inside comment-led blocks there: `main`'s argument loop comes first, and
  "Main loop:" is a comment above `profile::registerThread("Main")` with the `while` under it.
- **Shared hand-offs.** Hand-offs through a function more than half the threads run (and at least three) are marked shared: the profiler's
  and the log's. They are counted and listed in the inspector, not drawn.
- **Names.** `FlowModel` and `ProgramThreads` for `FlowTable` and `ThreadModel`. `flownav.*` holds the moves (open, step, step in, back) for
  the window and the commands alike.
- **Keys.** F stays Fit all; Follow is the toolbar's and the inspector's button and `follow`. A double click on a function's row opens its
  card (and the drawer). A click on a step selects it; a double click or Enter steps in.
- **More runtime surface.** `code.flow.close` and `flow-close`; `step` takes `<n>`, `#<index>`, `in` and `<n> in`; `threads on [program]`;
  log events `CodeFlowFinished`, `CodeFlowOpened`, `CodeFlowSteppedIn` and `CodeFollowed`, beside the counts on `CodeIndexFinished`.
- **The inspector's sections** for a function are FLOW, STEP, CALLED FROM, RUNS ON and HAND-OFFS; for a program THREADS and HAND-OFFS.
- **Element writes and lookups.** `member[…] = …` writes the member; `find`, `count`, `contains`, `at`, `begin`, `end`, `size`, `empty`,
  `front`, `back`, `data`, the bounds and `load` read it, whichever overload is chosen.
- **The index cache's version** went to 4, as the walk changed after the earlier versions' entries were written.

