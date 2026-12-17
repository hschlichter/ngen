# Code browser

`ngen-code` shows ngen's C++ code as one graph on a canvas you drag and zoom: targets as boxes, files as chips inside them, symbols as bars
inside the chips, and the links, includes, references and inheritance between them as edges. Structure is what the build says it is, so the
graph starts from the build's targets, not from folders. The patterns (the fan of examples, the passes, the packers, the hub headers, the rows
of the link order) are there to see because the layout follows the structure and nothing else.

![ngen-code at Targets detail: every target in its row by link order, renderer selected with its links out in blue and in in yellow](../../screenshots/code_targets.png)

It reads and shows; it does not edit. It has a window (SDL renderer and Dear ImGui, like `ngen-introspect`) and a command line for agents.

## Where it sits

ngen-code is a developer tool beside the engine, not part of its frame. It reads the build's description of the project and the sources,
and nothing at runtime: no process, no asset, no record of another program.

```
build.cpp ─▶ ngen-build --dump-targets ─▶ BuildModel ─▶ libclang, one job per unit ─▶ merge ─▶ CodeGraph, FlowModel ─▶ layout ─▶ canvas
```

1. **Import** (`buildimport.*`): `./_out/ngen-build -p <platform> -c <config> --dump-targets` prints one variant's targets as JSON: kind,
   sources, links (aliases resolved), and each source's compile arguments, the same as `compile_commands.json` without `-MMD`, `-MF` and
   `-o` (`src/build/README.md`). A target is vendored when all its sources are under `external/`; vendored targets are boxes but are not
   indexed.
2. **Index** (`clangindex.*`): each source of a non-vendored target is parsed once with libclang (`clang_parseTranslationUnit2FullArgv`) with
   its own compile arguments, as one background job (`src/jobs/README.md`). The walk keeps symbols declared in the project (not in
   `external/` or `_out/`), keyed by USR, and the references, includes and bases that point at them, and each function's flow (below). A
   unit whose inputs have not changed comes from the index cache instead (below).
3. **Merge** (`codeproject.cpp`): the units' results become one `CodeGraph`: a symbol seen by many units is one node, and an edge seen many
   times is one edge. The flows are resolved to its nodes, and the threads and hand-offs found from them (`codeflow.*`, the `FlowModel`).
4. **Layout** (`codelayout.*`): rows, order and sizes, computed once per index.
5. **Canvas** (`ui/`): the window draws the layout at the zoom's level of detail and the selection's edges.

The index runs on a thread of its own (`CodeProject::reindex`); the window keeps drawing and shows progress, and takes the new model when the
thread is done.

## The graph

`CodeGraph` (`codegraph.h`) is nodes and edges, nothing else. Every node but the project has one parent; *contains* is that parent, not an
edge.

| Node | Is | Parent |
|---|---|---|
| Project | the root, `ngen` | — |
| Target | a library or program from the build | the project |
| HeaderGroup | a folder of headers no target compiles a source in (`src/rhi`, `src/scene`) | the project |
| File | one *stem*: `framegraph.h` and `framegraph.cpp` are one file, `src/renderer/framegraph` | a target or a header group |
| Class, Struct, Union, Enum | a type defined in the project | its file, or the type it is nested in |
| Function, Method, Field, Variable, TypeAlias | a named declaration outside function bodies | its file, or its type |

| Edge | From → to | Where it comes from |
|---|---|---|
| Links | target → target | the build's links, aliases resolved to what the variant selects |
| Includes | file → file | `clang_getInclusions`, between project files, a stem's own header left out |
| References | symbol → symbol, with the file it is used in | calls, uses of a declaration, member and type references in the walk |
| Inherits | type → base type | base specifiers |

The rules that decide where a node goes:

- **A file belongs to the target that compiles it.** A header with no source of its own belongs to the target that compiles the most sources
  in its folder; a folder in which no target compiles anything is a header group.
- **A type lives where it is defined.** Its first declaration can be a forward declaration in another header; the definition wins.
- **Locals are not symbols.** Inside a function body only references are kept, attributed to the function, and the function's flow.
- **One `main` per program.** Every program's `main` has the same USR; a USR defined in more than one place is a node per definition, named
  after its program (`main · ngen-view`, `main · ngen-code`), its `usr` still the shared one. Each unit's references go to the node of the
  definition it can see.
- **The graph is deterministic.** Symbols are sorted by (file, path, line, USR) before they get ids, so the same code gives the same ids,
  the same layout and byte-identical `layout --json`.

## The layout

The layout is computed, never authored; each rule is there so a pattern shows:

- **Rows by link order.** A target's row is its longest link path from the top; programs are pinned to the top row, so the libraries sink
  to where their dependents put them. Header groups take part through the includes into them. Every link points down. A row wider than
  `maxRowWidth` wraps onto more lines in the same order.
- **Order within a row** by eight sweeps of the barycentre of the neighbours above and below, ties broken by name.
- **Drawn links.** A link another path already covers (`ngen-view` → `log`, when `ngen-view` → `renderer` → `log`) is hidden until its
  target is selected, or *All links* is on: the transitive reduction is what draws by default.
- **Chips** are packed in masonry columns inside their box. A chip shows its file's types and free functions as bars, header first and then
  by line; a bar's width is `min(196, 18 + 22·log2(lines + 1))` world units, so size reads at any zoom.
- **Fan-in** shows as the thickness of a chip's left edge: the number of files that include it.

## The canvas

The zoom chooses what a box, chip and bar show. Below 0.5 it is **Targets** (boxes with their name above them when the header is too small,
chips as miniatures); below 0.8 **Files** (chip names and extensions, bars as colour); from 0.8 **Symbols** (bar names and line counts). Text
has a smallest size (11 pixels for a bar's name, 10 for a chip's), so names read from the bottom of their level up; 0.8 is the zoom at which
an 11-pixel name fits in its bar's row. Box labels stay on the canvas: one at the right edge moves left. The toolbar's buttons jump to 0.2,
0.65 and 1.0.

- Drag pans, the wheel zooms about the cursor, a click selects, F fits, C opens the selection's code, Escape clears the selection.
- A double click opens what it is on, one pane at a time (`openNode`): a function with steps its flow pane, another symbol its code, a target
  or a file is framed. A function's code opens with C, *Show code* or the View menu; the drawer, once open, follows the flow.
- Back and forward go through what was selected, as a browser through pages (`selectionhistory.*`, kept in `CanvasState::history`): the
  toolbar's arrows, the mouse's back and forward buttons, Alt+Left and Alt+Right. A new selection drops what was ahead; 200 are kept.
- The minimap (bottom right) shows every box and the view; drag in it to move.
- The selection draws its edges: a target's links out in blue and in in yellow; a file's includes; a symbol's references, from and to the
  files they are used in, and its bases in purple. A class stands for its members: selecting it draws its own references and every member's
  (`edgesWithMembers`), those between its members left out, and the inspector's USES and USED BY list them with the members they go
  through ("via addPass").
- The canvas draws a file's types and free functions, not their members. At Symbols, the selected class's members unfold under its row, in
  the order they are declared (at most 40, then "+N more members"); a click on one selects it, a double click opens it.
  They stay unfolded while a member is selected. A class under its chip's "+N more" unfolds with its own row first.
- The outline (left) lists find results and the targets by row; the inspector (right) shows the selection's properties and every edge as a
  list to click through; the code drawer under the canvas shows a node's code, a tab per file it is in (`codeFilesOf`): a file's header and source; a
  symbol's definition, its declaration when that is elsewhere, and the files its members are defined in, so a class opens at its header with
  its source a tab away. A symbol's lines are highlighted.
- The panes are windows in a Dear ImGui dockspace (the `docking` branch): Outline, Canvas, Flow, Code and Inspector. Dragged by its tab a pane
  docks elsewhere, beside another or as a tab with it, or floats; the gaps between them resize. Every pane but the canvas closes by its tab's
  close button, and the toolbar's *View* shows or hides each one and resets the layout. The window starts with the outline left, the
  inspector right and the canvas between them; the flow pane (340 pixels) and the drawer (320) dock under the canvas as they open, the
  drawer lowest. ImGui drops a dock node whose only window closes, so a pane docked when it closed docks there again when it opens
  (`CodeWindow::dockClosedPanes`); one that floated floats again. The layout is not kept between runs.

## Flow and threads

A function's **flow** is what it does, in order: its **steps**. The walk that finds references also records, per function defined in the
project, a `FlowItem` for each call to a project function (line, the code of the call, the callee), each loop and branch with its head (`for
(…)`, `if (…)`, `else if (…)`), each `return` inside one, each lambda (with the function it is passed to), each thread start, each call through
a function pointer or `std::function` (an *indirect* step), and each `//` comment directly above a statement, as a block the statements up to
the next blank line belong to (a comment above `{ … }` names that block alone). Calls libclang shows only as a `MemberRefExpr` (a discarded
result, a call in an `if` condition) are calls, and a call in a loop's or branch's head (its condition, a `for`'s init and increment, a
range-`for`'s range) is marked as that head's; calls a macro makes, and calls in a macro's arguments, are not. Loops, branches and blocks
with no call in them are left out. A virtual call runs the override the object's class has when the walk knows that class (a local reference
bound to an object, `ViewHooks& hooks = uiHooks;`, or an object of the class itself), and every override otherwise; overrides come from
`clang_getOverriddenCursors`.

A flow reads the same for every function, `main` included, as its **flow outline** (`outlineOf`): calls by name in **groups**, numbered from 1
through the whole function, which is what `step <n>` takes. The code stays in the code drawer. A group is a loop, a branch, an else, a
comment-led block or a lambda; it is headed by its comment's first sentence (or what comes before the comment's first colon), or in words
when it has none: Repeats, Sometimes, Otherwise, Otherwise sometimes, Given to `<function>`. A block around one loop, branch or lambda with no
comment of its own is that one, under the block's heading; an else whose branch calls nothing in the project is headed as that branch would
have been. The calls in a loop's or branch's head decide it rather than being rows: they show on the group's hover ("Decided by …"). A
`return` before the end of the function or lambda is a *stops here* row. The **main loop** is the loop at the top level, or inside comment-led
blocks at the top level, with the most calls; when a function has one, the top-level groups it is not in start closed and the pane opens
scrolled to it.

**Threads** are found from each program's `main`: the main thread reaches every function its calls reach, a thread start's entry and the
lambda passed to the job system (`JobSystem::submit`, `parallelFor`) are left to their own threads, and every `std::thread` or `std::jthread`
started (constructed, or put into a container of threads) is a thread of its own, named by the literal given to `profile::registerThread`
in what it runs, or after its entry function. The job system's workers (`JobSystem::workerLoop`) are one thread, *Workers*, that reaches
every job. Each function has the set of threads that reach it, as a bit per thread.

A **hand-off** is work passed from one thread to another through a member: a function only thread A reaches writes it (`=`, `+=`, `++`, a non-const
method, an element assigned), a function only thread B reaches reads or takes it (a lookup such as `find`, `std::move`, `std::exchange` leaving
nothing, `swap`), and both do so under a lock they share (a `lock_guard`, `unique_lock` or `scoped_lock` declared earlier in the block) or through
atomics. Hand-offs are inferred, never proven, and say so wherever they are shown. Those through a function most of the program's threads run (the
profiler's, the log's) are *shared*: counted and listed in the inspector, left off the flow pane and the canvas.

On the canvas and under it (`ui/flowpane.*`, `ui/flowlayer.*`; the state in `CanvasState`, the moves in `flownav.*`):

- **Follow** (toolbar, `follow`) draws the selected function's calls as edges to where they land: at Targets to the target boxes, thicker for
  more calls; at Files and Symbols to the callees' rows, with the calls' numbers beside them. A call made only before or after the
  main loop is dashed. A callee that is under its chip's "+N more" gets a row unfolded below the chip's bars.
- **The flow pane** (a double click on a function, *Open flow*, `flow <name>`), docked under the canvas and over the code drawer, shows a function's
  flow in columns, one per call level. The first column is the function opened; stepping into a call (a click on it; Enter or Right for the selected
  step; `step in`) opens its callee in a column to the right, in place of any columns there, joined to the call by a line, and flies the canvas to the
  callee's row in 15 frames (the same frames every run). Each column shows its function, where it is defined, its library and the threads it runs on,
  its flow outline: the groups, each opened or closed by a click, and the calls with their numbers, the callee's name with its class and library, the
  threads a call hands work to (`to Render`) and the thread a thread start starts. Two columns fit side by side, the pane scrolling sideways to keep the
  focused one in sight; a drag sideways anywhere in the columns scrolls them. The trail above the columns names each one; a click on it, on a column, or
  Left (`column <n>`) focuses a column, and the keys, the canvas's Follow edges and the commands act on the focused column. Choosing another step in a
  column closes the columns right of it, as they showed the old step's callee. Backspace (`back`) closes the last column, Up and Down move through the
  calls, Escape or its tab's close button closes the pane; with Alt held the arrows go back and forward instead. A selected step draws its edge
  brightest on the canvas, with a marker at the canvas's edge when its callee is off screen. The code drawer, when open, follows the focused column's
  function and highlights the step.
- **Threads** (toolbar, `threads on`) paints the program's threads on the canvas: a band along each chip's bottom with a part per thread that
  runs its code, ticks left of each row at Symbols, a pill at each thread's entry, a badge with the count of hand-offs on each writer's row,
  and, for the selection or the open flow, a dashed line from writer to reader. The program is the selected function's, or the one stepped
  in from, or the one with most threads. A legend names the threads.
- **The inspector**, for a function: FLOW (its calls and groups, its main loop, Open flow, Follow), STEP (the step selected in its flow pane column),
  CALLED FROM (the functions whose steps call it), RUNS ON (its threads per program) and HAND-OFFS (each it writes or reads, with the members and the
  lock); for a program: THREADS (each with its entry, and a button that shows them on the canvas) and HAND-OFFS.

## The index cache

Parsing every unit takes about 30 s; reading them back takes well under a second. Each unit's result is kept in `.ngen-code/<platform>-<config>/`
in the working directory (`indexcache.*`), one binary file per unit named by the hash of its source path, and each index uses an entry only
when it is current:

- **The key** is the cache format's version, libclang's version, the compiler's path, the project root, the source and every compile
  argument. A changed flag, define or include path in `build.cpp` changes it.
- **The dependencies** are every file under the project root the unit read (its source, the project's headers, `external/`'s headers), each
  with the FNV-1a hash of its contents (`src/asset/assethash.h`). An entry is stale when any of them changed or went away. Contents, not
  times: a `touch` or a checkout that leaves a file as it was parses nothing.

Each file is hashed once per index, whichever unit asks first. A unit with errors is not stored, so a failure is never served from the
cache. Entries are written to a temporary file and renamed, so two ngen-code processes can share the folder. A stale entry is overwritten;
nothing is ever deleted, and a source that left the build leaves its entry behind (the folder can be removed at any time).

Headers outside the project root (the system's, the compiler's) are not checked: libclang's version stands for them. After a system
update that changes them without changing libclang, `--fresh` (or `reindex fresh`) parses every unit and stores them again.

Reindex in the window uses the cache too, so after an edit it parses only the units that read the changed files.

## Spawning commands

`ngen-build` is run through a **spawner**, a child forked first thing in `main` (`spawner.*`). A child forked from the window, after the SDL
renderer has opened the GPU, closes the GPU's device file when it execs, and the kernel driver blocks that close until the GPU queue is
empty, which it never is while the window draws. The spawner has no device open; it runs each command and sends back the output. Nothing
else forks: the compiler for libclang is found on `PATH` in-process (`resolveOnPath`), and its absolute path is what lets libclang's driver
find its builtin headers and the C++ library.

## Runtime access

Every command is an RPC method, and the console commands are the same methods, run by `--script`. `ngen-introspect` lists ngen-code as kind
`code`.

| Record | Holds |
|---|---|
| `code.index` | variant, libclang's version, counts of targets, header groups, files, symbols and edges by kind, units done and with errors (the first error of each), the index cache (folder, units from it and parsed, stale entries, bytes read and written), timings of import, units (wall and work), merge and layout |
| `code.canvas` | centre, zoom, detail, viewport, visible boxes, chips and edges, draw and frame time, the drawer's node, file and files, the class whose members are unfolded and how many, the panes as drawn (name, docked, width, height) and whether the outline and the inspector are open, the history (where in it, how long, what back and forward would select) |
| `code.selection` | the selected node, its parent and children, its edge counts by kind and direction, a class's counts with its members' rolled up (`with_members`), and its code files |
| `code.flow` | the flow pane: open or not, its columns left to right (function, selected step) and the focused one; for the focused column the function, its calls, its groups (row, heading, kind, calls, the calls in its head, open or not), the program and the threads it runs on, the selected step (its number, code, line, targets and the threads it hands work to, inferred); the function followed |
| `code.threads` | the threads overlay: on or off, the program it shows, its threads (name, entry, functions reached), the count of hand-offs and of shared ones (inferred) |

| Method | Console command | Does |
|---|---|---|
| `code.find {query, limit?}` | `find <query>` | Nodes whose full name contains the query, best first |
| `code.node {name}` | — | One node: kind, parent, paths, lines, declaration and definition |
| `code.edges {name, kind, direction, members?}` | — | A node's edges of one kind, with the files and their owners; with `members`, a class's members' edges rolled up, each with the members it goes through |
| `code.source {name}` | — | A symbol's source lines |
| `code.layout` | — | The layout: boxes, chips, edges and which are drawn by default |
| `code.select {name?}` | `select [name]` | Select a node; no name or an empty one clears |
| `code.canvas.set {x?, y?, zoom?}` | `zoom targets\|files\|symbols\|<n>`, `look x,y,zoom` | Move the view |
| `code.canvas.frame {name?}` | `frame [name]` | Frame a node, or everything |
| `code.drawer.open {name, file?}` | `drawer <name>` | Open the code drawer on a symbol or a file, at one of its files (a path or a file name) |
| `code.drawer.file {file}` | `drawer-file <file>` | Show another of the drawer's files: a class's source, a file's header |
| `code.drawer.close` | `drawer-close` | Close it |
| `code.links.covered {show}` | — | The *All links* switch |
| `code.history.back`, `code.history.forward` | `go-back`, `go-forward` | Select what was selected before or after the one shown, and fly to it |
| `code.pane {name, open?}` | `pane outline\|inspector [open\|close]` | Show or hide the outline or the inspector; without `open`, toggle it |
| `code.layout.reset` | `layout-reset` | Put every pane back where it starts |
| `code.reindex {fresh?}` | `reindex [fresh]` | Import and index again, through the cache; `fresh` parses every unit |
| `code.screenshot {path}` | `screenshot <path>` | Write the next frame as PNG |
| `code.record {name, file?}` | `record <record> [file]` | Append a record to a file as one JSON line, or log it |
| `code.flow {name}` | — | A function's flow: steps (with each call's number), groups, the main loop, member uses, the threads that run it |
| `code.flow.open {name}` | `flow <name>` | Open the flow pane on a function, its only column, follow it and fly there |
| `code.flow.close` | `flow-close` | Close the flow pane |
| `code.flow.step {number?, index?, in?}` | `step <n>`, `step #<index>`, `step in`, `step <n> in` | Select a call of the focused column by its number or its step index, opening the groups it is in; with `in`, open its callee in a column to the right |
| `code.flow.group {row, open?}` | `group <row> [open\|close]` | Open or close a group of the focused column, by its row in the record; without `open`, toggle it |
| `code.flow.back` | `back` | Close the last column and focus the one before it |
| `code.flow.focus {column}` | `column <n>` | Focus a column, from 1 at the left |
| `code.follow {name?}` | `follow [name]` | Follow a function's calls without the flow pane; no name stops |
| `code.threads {program}` | — | A program's threads and hand-offs |
| `code.threads.show {show, program?}` | `threads on [program]`, `threads off` | The threads overlay |

A name is `#<id>`, a full name (`FrameGraph::addPass`, `src/renderer/framegraph`, `renderer`) or a short one; a short name that several
nodes share resolves to a target, then a header group, a file, a type, a function, a method, an alias, a variable and a field.

The log category is `Code`: `CodeIndexStarted`, `CodeUnitFailed` (a warning per unit that did not parse), `CodeIndexFinished`,
`CodeLayoutFinished`, `CodeIndexFailed`, `CodeSelected`, `CodeFound`, `CodeRecord`, `CodeHistoryMoved`, `CodeFlowFinished` (functions with a flow, calls, thread
starts, programs with threads, hand-offs), `CodeFlowOpened`, `CodeFlowSteppedIn`, `CodeFollowed`.

## Command line

Run from the repository root; the variant is the binary's own (`_out/<platform>/<config>/`), or `--platform=` and `--config=`.

```sh
./ngen-cli code                                   # the window
./ngen-cli code index                             # index and print the counts, the cache, timings and failed units
./ngen-cli code index --fresh                     # parse every unit past the cache, and store them again
./ngen-cli code find addPass
./ngen-cli code node FrameGraph
./ngen-cli code edges FrameGraph::addPass references in
./ngen-cli code edges GeometryPass references out members   # a class with its members' uses, each via the members
./ngen-cli code edges src/renderer/framegraph includes out --json
./ngen-cli code source FrameGraph::compile
./ngen-cli code layout --json                     # deterministic: two runs are byte-identical
./ngen-cli code flow "main · ngen-view"           # the outline: groups and numbered calls, with where each lands and the code
./ngen-cli code threads ngen-view                 # the threads, their entries and the hand-offs (inferred)
SDL_VIDEODRIVER=offscreen ./ngen-cli code --script=canvas.script   # headless, frames counted from when the index is ready
```

| Option | Does |
|---|---|
| `--json` | Answer a query as JSON |
| `--targets=FILE` | Read a `--dump-targets` output from a file instead of running ngen-build |
| `--only=TEXT` | Index only the units whose source path contains the text (every target is still a box) |
| `--fresh` | Parse every unit past the index cache, and store them again |
| `--no-cache` | Neither read nor write `.ngen-code/` |
| `--frames=N` | Quit N frames after the index is ready |
| `--screenshot=PATH` | Write the last frame as PNG |
| `--script=FILE` | Run console commands at frames counted from when the index is ready; `quit` ends the run |
| `--select=NAME` | Select a node when the index is ready |

## Limits

- One variant at a time; the window does not compare variants.
- A start with the cache current shows the graph after about 0.3 s: `ngen-build --dump-targets` about 0.1 s, the units tens of
  milliseconds, the merge under 0.1 s (release). A cold start parses every unit (about 30 s for ngen on 24 threads).
- Macros, templates' instantiations and code in `external/` are not symbols; a reference from a template is to the template.
- The code drawer colours keywords, not libclang's tokens.
- **Flow.** A lambda's calls are steps where the lambda is written, as if it ran there; a callback's are not followed to where it is called.
  An indirect call has no callee. A call in a macro's arguments is not a step. A loop's or branch's head is its text, not its meaning.
- **Threads.** A thread named at runtime from a variable is named after its entry function: `RpcServer`'s two threads show as
  `RpcServer::ioLoop · start` (*RPC I/O* when ngen-view runs) and `RpcServer::ioLoop · startWithoutListening` (*Asset I/O*), and Tracy's
  and the stall watch's as their entries. The workers are one thread, *Workers*, where ngen-view's profiler has *Worker 0* to *Worker N*.
  The `GPU` track of the profiler is not a thread.
- **Hand-offs** don't tell objects apart: two objects of one class are one, so `RpcServer`'s hand-offs on the endpoint's thread also show
  on the asset client's, and the other way round. Some are incidental rather than work passed: a read for a record, a shut-down the threads'
  join orders, two consumers of one queue.
- **Hand-offs** are attributed per function, not per access: a function both threads reach is on neither side, so work passed through a
  function every thread runs is missed unless it is the writer's or the reader's alone. A lock held by a caller, and a hand-off through a
  condition variable or a lock-free queue alone, are not seen. A callback is counted on the thread that registers it: `AssetClient` hands
  `State::onMessage` to its `RpcServer` in a lambda, so it shows on Main, and `Scene › Main: AssetClient::take › State::onMessage` is in fact
  Scene › Asset I/O. They are inferred and can be wrong; the inspector names the members and the lock for checking by hand.
