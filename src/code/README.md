# Code browser

`ngen-code` shows ngen's C++ code as one graph on a canvas that you drag and zoom. Targets are boxes, files are chips in the boxes, and
symbols are bars in the chips. Links, includes, references and bases are edges. The graph starts from the build's targets, not from
folders. The layout follows only the structure, so its patterns show: the fan of examples, the passes, the packers, the hub headers.

![ngen-code at Targets detail: every target in its row by link order, renderer selected with its links out in blue and in in yellow](../../screenshots/code_targets.png)

`ngen-code` reads and shows code; it does not edit code. It has a window (SDL renderer and Dear ImGui, as `ngen-introspect`) and a command
line for agents.

## Where it sits

`ngen-code` is a developer tool beside the engine, not part of its frame. It reads the build's description of the project and the sources.
It reads nothing at runtime: no process, no asset, no record of another program.

```
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│                          build.cpp                          │
│                                                             │
└──────────────────────────────┬──────────────────────────────┘
                   ngen-build --dump-targets
                               │
                               ▼
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│                   BuildModel (buildimport)                  │
│                                                             │
└──────────────────────────────┬──────────────────────────────┘
                       one job per unit
                               │
                               ▼
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│ Index: libclang or the index cache (clangindex, indexcache) │
│                                                             │
└──────────────────────────────┬──────────────────────────────┘
                               │
                               │
                               ▼
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│                     Merge (codeproject)                     │
│                                                             │
└──────────────────────────────┬──────────────────────────────┘
                               │
                               │
                               ▼
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│        CodeGraph and FlowModel (codegraph, codeflow)        │
│                                                             │
└──────────────────────────────┬──────────────────────────────┘
                               │
                               │
                               ▼
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│                   layoutGraph (codelayout)                  │
│                                                             │
└──────────────────────────────┬──────────────────────────────┘
                               │
                               │
                               ▼
┌─────────────────────────────────────────────────────────────┐
│                                                             │
│                    Canvas and panes (ui/)                   │
│                                                             │
└─────────────────────────────────────────────────────────────┘
```

1. **Import** (`buildimport.*`). `ngen-build -p <platform> -c <config> --dump-targets` prints one variant's targets as JSON: kind, sources,
   links with aliases resolved, and each source's compile arguments. The arguments are those of `compile_commands.json` without `-MMD`,
   `-MF` and `-o` (`src/build/README.md`). A target with all its sources under `external/` is *vendored*: it is a box, but it is not indexed.
2. **Index** (`clangindex.*`). One background job per source (`src/jobs/README.md`) parses the unit with libclang and the unit's own compile
   arguments. The walk keeps the symbols declared in the project (not in `external/` or `_out/`), keyed by USR. It also keeps the
   references, includes and bases that point at them, and each function's flow. A unit whose inputs did not change comes from the index cache.
3. **Merge** (`codeproject.cpp`). The units' results become one `CodeGraph`. A symbol that many units see is one node, and an edge seen many
   times is one edge. The merge resolves the flows to nodes, then finds the threads and hand-offs (`codeflow.*`, `FlowModel`).
4. **Layout** (`layoutGraph`) computes rows, order and sizes, once per index.
5. **Canvas** (`ui/`) draws the layout at the zoom's level of detail, the selection's edges, and the changes against a base.

`CodeProject::reindex` runs the index on a thread of its own. The window keeps drawing and shows progress. `CodeProject::poll` takes the
new model when the thread is done.

## The graph

`CodeGraph` (`codegraph.h`) holds nodes and edges only. Each node except the project has one parent. *Contains* is that parent, not an edge.

```
┌───────────────────────────────────────┐
│                                       │
│             Project (ngen)            │
│                                       │
└───────────────────────────────────────┘
                    │
                    ├───────────────────────────────────────┐
                    ▼                                       ▼
┌───────────────────────────────────────┐   ┌───────────────────────────────┐
│                                       │   │                               │
│                 Target                │   │          HeaderGroup          │
│                                       │   │                               │
└───────────────────┬───────────────────┘   └───────────────┬───────────────┘
                    │                                       │
                    ├───────────────────────────────────────┘
                    ▼
┌───────────────────────────────────────┐
│                                       │
│                  File                 │
│                                       │
└───────────────────────────────────────┘
                    │
                    ├───────────────────────────────────────┐
                    ▼                                       ▼
┌───────────────────────────────────────┐   ┌───────────────────────────────┐
│                                       │   │                               │
│       Class, Struct, Union, Enum      │   │ Function, Variable, TypeAlias │
│                                       │   │                               │
└───────────────────┬───────────────────┘   └───────────────────────────────┘
                    │
                    │
                    ▼
┌───────────────────────────────────────┐
│                                       │
│ Method, Field, TypeAlias, nested type │
│                                       │
└───────────────────────────────────────┘
```

| Node | Is |
|---|---|
| Project | the root, `ngen` |
| Target | a library or program from the build |
| HeaderGroup | a folder of headers in which no target compiles a source (`src/rhi`, `src/scene`) |
| File | one *stem*: `framegraph.h` and `framegraph.cpp` are one file, `src/renderer/framegraph` |
| Class, Struct, Union, Enum | a type defined in the project, in its file or in the type it is nested in |
| Function, Method, Field, Variable, TypeAlias | a named declaration outside function bodies, in its file or its type |

| Edge | From → to | Source |
|---|---|---|
| Links | target → target | the build's links, aliases resolved to what the variant selects |
| Includes | file → file | `clang_getInclusions`, between project files; a stem's own header is left out |
| References | symbol → symbol, with the file that uses it | calls, uses of a declaration, member and type references |
| Inherits | type → base type | base specifiers |

These rules place a node:

- **A file belongs to the target that compiles it.** A header without its own source belongs to the target that compiles the most sources in
  its folder.
- **A type lives where it is defined.** If its first declaration is a forward declaration in another header, the definition still decides.
- **Locals are not symbols.** In a function body, the walk keeps only the references, attributed to the function, and the flow.
- **Each program has its own `main`.** All `main` functions share one USR. A USR defined in more than one place gets one node per
  definition, named after its program (`main · ngen-view`). Each unit's references go to the definition that the unit can see.
- **The graph is deterministic.** Symbols are sorted by file, path, line and USR before they get ids. As a result, the same code gives the
  same ids, the same layout and a byte-identical `layout --json`.

## The layout

The layout is computed, never authored. Each rule makes a pattern visible.

- **Rows by link order.** A target's row is its longest link path from the top. Programs are pinned to the top row, so each library sinks to
  where its dependents put it. Header groups take part through the includes into them. Every link points down. A row wider than
  `maxRowWidth` wraps onto more lines, in the same order.
- **Order in a row.** Eight sweeps order each row by the barycentre of its neighbours above and below. Name breaks ties.
- **Drawn links.** By default the canvas draws the transitive reduction. A link that another path covers (`ngen-view` → `log`, through
  `renderer`) shows only when its target is selected or *All links* is on.
- **Chips.** Chips are packed in masonry columns in their box. A chip shows its file's types and free functions as bars: header first, then
  by line. A bar is `min(196, 18 + 22·log2(lines + 1))` world units wide, so its size reads at any zoom.
- **Fan-in.** The thickness of a chip's left edge is the number of files that include it.

## The canvas

The zoom sets the level of detail:

| Zoom | Detail | A box, chip and bar show |
|---|---|---|
| below 0.5 | Targets | box names (above the box when its header is too small); chips as miniatures |
| 0.5 to 0.8 | Files | chip names and extensions; bars as colour |
| 0.8 and above | Symbols | bar names and line counts |

Text has a minimum size: 11 pixels for a bar's name, 10 for a chip's. At zoom 0.8, an 11-pixel name fits in its bar's row. A box label at
the canvas's right edge moves left. The canvas leaves out a box label that would cover another label, the breadcrumb, the level of detail
or the threads legend.

![ngen-code at Symbols detail: codeui's files as chips, the class CodeCanvas selected with its members unfolded under its row and its references drawn, its members in the inspector, and the code pane at its header](../../screenshots/code_symbols.png)

| Input | Does |
|---|---|
| Right-button drag | Pans |
| Wheel | Zooms about the cursor |
| Click | Selects |
| Double click | Opens what it is on, in one pane (`openNode`): a function with steps in the flow pane, another symbol in the code pane; frames a target or a file |
| F | Fits the whole graph |
| C, *Show code*, toolbar *Code* | Opens the selection's code |
| Escape | Clears the selection |
| Toolbar arrows, mouse back and forward, Alt+Left, Alt+Right | Go back and forward through earlier selections (`selectionhistory.*`, `CanvasState::history`); a new selection drops those ahead; 200 are kept |
| Drag in the minimap (bottom right) | Moves the view |

**A selection draws its edges.**

- A target draws its links: out in blue, in in yellow.
- A file draws its includes.
- A symbol draws its references, from and to the files that use them, and its bases in purple.
- A class stands for its members (`edgesWithMembers`). It draws its own references and those of each member, except those between its
  members. The inspector's USES and USED BY list them with the member they go through ("via addPass").

**A class unfolds its members.** The canvas draws a file's types and free functions, not their members. At Symbols detail, the selected
class's members unfold under its row, in declaration order. At most 40 show, then "+N more members". A click on a member selects it, and a
double click opens it. The members stay unfolded while one of them is selected. A class under its chip's "+N more" unfolds with its own row
first.

### Panes

The panes are windows in a Dear ImGui dockspace (the `docking` branch): Outline, Changes, Canvas, Flow, Code and Inspector.

- **Outline** (left) lists the find results and the targets by row. Against a base, it lists the changed targets first under CHANGED, and
  shows each changed row's glyph, colour and line counts.
- **Inspector** (right) shows the selection's properties, and each edge as a list to click through.
- **Code pane** (the *drawer* in the code and the commands) shows a node's code, one tab per file (`codeFilesOf`). A file has its header and
  its source. A symbol has its definition, its declaration when that is elsewhere, and the files that define its members. As a result, a
  class opens at its header, with its source one tab away. The symbol's lines are highlighted.
- **Flow pane** and **Changes pane**: see Flow and threads, and Changes.

The code pane selects whole lines by a drag, or by a click and a Shift-click. Ctrl+C, *Copy* or the right-click menu copies them for a
chat (`codeexcerpt.*`): `src/code/ui/codewindow.cpp:230-234`, then the lines in a fenced block (a `diff` block in Diff mode). *Copy
location* copies only the first line.

**Docking.** You drag a pane by its tab to dock it beside another pane, as a tab with it, or to float it. The gaps between panes resize.
Each pane except the canvas closes by its tab's close button. The buttons at the toolbar's right end show or hide each pane (lit while shown).
*Reset* puts them all back.

- At the start, the outline (with the Changes pane as a tab) is left, the inspector right, and the canvas between them.
- The flow pane and the code pane dock under the canvas when they open, the code pane lowest.
- A closed pane opens again where it was docked, or floats if it floated (`CodeWindow::dockClosedPanes`).
- A pane stays open until you close it. An empty pane says what fills it.

**Following the selection.** Once a frame, `followSelection` updates the open flow pane and code pane to a new selection. A selection made in
the flow pane does not count. The camera does not move.

```
┌───────────────────────────────────────────────┐
│                                               │
│                 New selection                 │
│                                               │
└───────────────────────┬───────────────────────┘
                        │
                        │
                        ▼
◇───────────────────────────────────────────────◇
│                                               │
│    Flow pane open, and the node has a flow?   ├──────────────────────────┐
│                                               │                          │
◇───────────────────────┬───────────────────────◇                         no
                       yes                                                 │
                        │                                                  │
                        ▼                                                  ▼
┌───────────────────────────────────────────────┐     ◇────────────────────────────────────────◇
│                                               │     │                                        │
│ Focus the column that shows it, else openFlow ├────►│ Code pane open, and the node has code? │
│                                               │     │                                        │
└───────────────────────────────────────────────┘     ◇────────────────────┬───────────────────◇
                                                                           │
                                                                           │
                                                                           │
┌───────────────────────────────────────────────┐                          │
│                                               │                          │
│                    showCode                   │◄──────────yes────────────┘
│                                               │
└───────────────────────────────────────────────┘
```

Focusing an existing column keeps the columns stepped into. The code pane also follows the flow pane's focused column.

**The layout is kept between runs** in `.ngen-code/layout.ini` (`layoutsettings.*`): Dear ImGui's ini file plus a `[NgenCode][Panes]`
section that lists the open panes. A run with `--script` or `--frames` keeps no layout unless `--layout=PATH` names a file, so a scripted
run always starts from the same layout.

## Flow and threads

A function's **flow** is what it does, in order: its **steps**. The walk that finds references also records a `FlowItem` per step, for each
function defined in the project.

| Step | Recorded |
|---|---|
| Call to a project function | its line, the code of the call, the callee |
| Loop, branch | its head (`for (…)`, `if (…)`, `else if (…)`) |
| `return` inside a loop or branch | where it stops |
| Lambda | the function it is passed to |
| Thread start | the thread's entry |
| Indirect call (a function pointer, `std::function`) | no callee |
| `//` comment directly above a statement | a block: the statements up to the next blank line, or the `{ … }` under it |

- A call that libclang shows only as a `MemberRefExpr` (a discarded result, a call in an `if` condition) is a call.
- A call in a loop's or branch's head (the condition, a `for`'s init and increment, a range-`for`'s range) belongs to that head.
- Calls that a macro makes, and calls in a macro's arguments, are not steps.
- Loops, branches and blocks without calls are left out.
- A virtual call runs every override (`clang_getOverriddenCursors`). If the walk knows the object's class, it runs only that class's
  override. The walk knows the class of an object of the class itself, and of a local reference bound to one (`ViewHooks& hooks = uiHooks;`).

**The flow outline** (`outlineOf`) shows every flow the same way, `main` included: calls by name, in groups. The calls are numbered from 1
through the whole function; `step <n>` takes that number. The code stays in the code pane.

- A **group** is a loop, a branch, an else, a comment-led block or a lambda. Its heading is its comment's first sentence, or the text before
  the comment's first colon.
- A group without a comment has a heading in words: Repeats, Sometimes, Otherwise, Otherwise sometimes, Given to `<function>`.
- The calls in a loop's or branch's head are not rows. They show on the group's hover ("Decided by …").
- A `return` before the end of the function or lambda is a *stops here* row.
- The **main loop** is the top-level loop with the most calls (also inside top-level comment-led blocks). If a function has one, the other
  top-level groups start closed, and the pane opens scrolled to the main loop.

**Threads** are found from each program's `main`:

```
┌───────────────────────────────┐
│                               │
│        A program's main       │
│                               │
└───────────────────────────────┘
                │
                ▼─────────────────────────────────────────────────▼────────────────────────────────────────────────▼
┌───────────────────────────────┐   ┌──────────────────────────────────────────────────────────┐   ┌──────────────────────────────┐
│                               │   │                                                          │   │                              │
│ Main: what main's calls reach │   │ One thread per std::thread start: what its entry reaches │   │ Workers: what the jobs reach │
│                               │   │                                                          │   │                              │
└───────────────────────────────┘   └──────────────────────────────────────────────────────────┘   └──────────────────────────────┘
```

A thread start is a `std::thread` or `std::jthread` that is constructed or put into a container of threads. Its entry and the functions it
reaches belong to the new thread, not to the thread that started it. The literal given to `profile::registerThread` in what it runs names
the thread; without one, its entry function does. The job system's workers (`JobSystem::workerLoop`) are one thread, *Workers*, that reaches
every lambda passed to `JobSystem::submit` or `parallelFor`. Each function holds the set of threads that reach it, as a bit per thread.

A **hand-off** is work passed from one thread to another through a member:

```
┌──────────────────────────────────────────────────────┐
│                                                      │
│           A function only thread A reaches           │
│                                                      │
└───────────────────────────┬──────────────────────────┘
    writes: =, +=, ++, a non-const method, an element
                            │
                            ▼
┌──────────────────────────────────────────────────────┐
│                                                      │
│                      The member                      │
│                                                      │
└───────────────────────────┬──────────────────────────┘
  reads or takes: find, std::move, std::exchange, swap
                            │
                            ▼
┌──────────────────────────────────────────────────────┐
│                                                      │
│           A function only thread B reaches           │
│                                                      │
└──────────────────────────────────────────────────────┘
```

Both functions must use the member under a lock they share (a `lock_guard`, `unique_lock` or `scoped_lock` declared earlier in the block),
or through atomics. Hand-offs are inferred, never proven, and every place that shows one says so. A hand-off through a function that most of
the program's threads run (the profiler's, the log's) is *shared*. The inspector counts and lists shared hand-offs; the flow pane and the
canvas leave them out.

![The flow pane stepped from RenderThread::threadLoop into Renderer::render and then Renderer::renderFrame: two columns of calls in groups, renderFrame's hand-offs to Main, Workers and the RPC threads, and Follow's edges on the canvas to where renderFrame's calls land](../../screenshots/code_flow.png)

On the canvas and under it (`ui/flowpane.*`, `ui/flowlayer.*`; the state in `CanvasState`, the moves in `flownav.*`):

**Follow** (toolbar, `follow`) draws the selected function's calls as edges to where they land. At Targets detail, an edge goes to a target
box and is thicker for more calls. At Files and Symbols detail, an edge goes to the callee's row, with the call numbers beside it. A call
made only before or after the main loop is dashed. A callee under its chip's "+N more" gets a row unfolded below the chip's bars.

**The flow pane** shows a function's flow in columns, one per call level. A double click on a function, *Open flow*, `flow <name>`, or a
selection while the pane is open fills it. The first column is the function that was opened. Each column shows:

- the function, where it is defined, its library and the threads it runs on;
- its flow outline: groups that a click opens or closes, and numbered calls;
- per call, the callee's name with its class and library, the threads the call hands work to (`to Render`), and the thread a thread start
  starts.

Stepping into a call opens its callee in a new column to the right, in place of any columns there. The canvas flies to the callee's row
in 15 frames, the same number every run. Two columns fit side by side; the pane scrolls sideways to keep the focused column in sight.

| Input | Does |
|---|---|
| Click on a call, Enter or Right on the selected step (`step in`) | Steps into the call |
| Click on a column or the trail, Left (`column <n>`) | Focuses a column; the keys, Follow and the commands act on the focused column |
| Up, Down | Move through the calls |
| Backspace (`back`) | Closes the last column |
| Alt+Left, Alt+Right | Back and forward through selections |
| Sideways drag in the columns | Scrolls them |
| Escape | Empties the pane; the tab's close button closes it |

A selected step draws its edge brightest on the canvas. If its callee is off screen, a marker shows at the canvas's edge. The open code pane
follows the focused column's function and highlights the step.

**Threads** (toolbar, `threads on`) paints one program's threads on the canvas:

- a band along each chip's bottom, one part per thread that runs the file's code;
- at Symbols detail, ticks left of each row;
- a pill at each thread's entry;
- a badge with the number of hand-offs on each writer's row;
- for the selection or the open flow, a dashed line from writer to reader;
- a legend with the threads, top right.

The program is the selected function's, else the one stepped in from, else the one with the most threads.

![The threads of ngen-view on the canvas at Targets detail: a pill at each thread's entry (Main, Scene, Render, Workers, Log I/O, the RPC threads, the profiler's) and the legend](../../screenshots/code_threads.png)

**The inspector** shows these sections:

- For a function: FLOW (calls, groups, main loop, *Open flow*, *Follow*), STEP (the step selected in its column), CALLED FROM, RUNS ON
  (threads per program) and HAND-OFFS (each with its members and lock).
- For a program: THREADS (each with its entry, and a button that shows them on the canvas) and HAND-OFFS.

## The index cache

Parsing every unit takes about 30 s; reading them back takes well under a second. `indexcache.*` keeps each unit's result in
`.ngen-code/<platform>-<config>/` in the working directory, one binary file per unit, named by the hash of its source path.

```
┌───────────────────────────────────────────────────────────┐
│                                                           │
│                      A unit to index                      │
│                                                           │
└─────────────────────────────┬─────────────────────────────┘
                              │
                              │
                              ▼
◇───────────────────────────────────────────────────────────◇
│                                                           │
│ Own entry current: key and every dependency's hash equal? ├───────────────┐
│                                                           │               │
◇─────────────────────────────┬─────────────────────────────◇              yes
                             no                                             │
                              │                                             │
                              ▼                                             ▼
◇───────────────────────────────────────────────────────────◇     ┌──────────────────┐
│                                                           │     │                  │
│              Seed folder has a current entry?             ├─yes►│ IndexCache::load │
│                                                           │     │                  │
◇─────────────────────────────┬─────────────────────────────◇     └──────────────────┘
                             no
                              │
                              ▼
┌───────────────────────────────────────────────────────────┐
│                                                           │
│                    indexUnit: libclang                    │
│                                                           │
└─────────────────────────────┬─────────────────────────────┘
                              │
                              │
                              ▼
◇───────────────────────────────────────────────────────────◇
│                                                           │
│                      Unit has errors?                     │
│                                                           │
◇─────────────────────────────┬─────────────────────────────◇
                             no
                              │
                              ▼
┌───────────────────────────────────────────────────────────┐
│                                                           │
│                     IndexCache::store                     │
│                                                           │
└───────────────────────────────────────────────────────────┘
```

- **The key** is the cache format's version, libclang's version, the compiler's path, the source and every compile argument. Paths are
  relative to the project root, so a unit of another tree (a base's worktree) has the same key. A changed flag, define or include path in
  `build.cpp` changes the key.
- **The dependencies** are the files under the project root that the unit read: its source, the project's headers, `external/`'s headers.
  Each has the FNV-1a hash of its contents (`src/asset/assethash.h`) in the tree being indexed. The cache compares contents, not times, so a
  `touch` or a checkout that leaves a file as it was parses nothing. Each file is hashed once per index.
- **A seed** is another tree's cache folder, read-only. A base's cache is seeded by the working tree's (see Changes).

A unit with errors is not stored, so the cache never serves a failure. Two `ngen-code` processes can share the folder, because each entry
is written to a temporary file and then renamed. Nothing is deleted; you can remove the folder at any time.

Headers outside the project root (the system's, the compiler's) are not checked; libclang's version stands for them. If a system update
changes them without changing libclang, `--fresh` (or `reindex fresh`) parses every unit and stores them again. *Reindex* in the window
also uses the cache, so after an edit it parses only the units that read the changed files.

## Changes

The window and the command line compare the working tree (the *head*, the model on screen) with a *base*. The base is `HEAD` (what is not
committed), `HEAD~1` (`last`), the merge base with `main` (`branch`), or any revision. The comparison is between two graphs, not only lines:
targets, files and symbols added, changed and removed, their edges, each function's calls, the threads and the hand-offs.

![Changes against an earlier commit: the Changes pane by target, folder, file and symbol; changed chips and rows marked on the canvas with the rest dimmed; the flow pane's added call tinted; the code pane in Diff mode at CodeWindow::drawOutline's changed signature; its CHANGE in the inspector](../../screenshots/code_changes.png)

```
┌──────────────────────────────────────────────────────────────┐   ┌───────────────────────────────────────┐   ┌──────────────────┐
│                                                              │   │                                       │   │                  │
│                    resolveBase: a commit                     │   │ git diff -M -U0 base: files and hunks │   │ The head's model │
│                                                              │   │                                       │   │                  │
└───────────────────────────────┬──────────────────────────────┘   └───────────────────┬───────────────────┘   └─────────┬────────┘
                                │                                                      │                                 │
                                │                                                      │                                 │
                                ▼                                                      │                                 │
┌──────────────────────────────────────────────────────────────┐                       │                                 │
│                                                              │                       │                                 │
│            prepareBaseTree: .ngen-code/base/tree             │                       │                                 │
│                                                              │                       │                                 │
└───────────────────────────────┬──────────────────────────────┘                       │                                 │
                                │                                                      │                                 │
                                │                                                      │                                 │
                                ▼                                                      │                                 │
┌──────────────────────────────────────────────────────────────┐                       │                                 │
│                                                              │                       │                                 │
│ The base's model: dump-targets and index there, seeded cache │                       │                                 │
│                                                              │                       │                                 │
└───────────────────────────────┬──────────────────────────────┘                       │                                 │
                                │                                                      │                                 │
                                ├──────────────────────────────────────────────────────┴─────────────────────────────────┘
                                ▼
┌──────────────────────────────────────────────────────────────┐
│                                                              │
│                   compareModels (codediff)                   │
│                                                              │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│                                                              │
│                 ChangeSet: canvas and panes                  │
│                                                              │
└──────────────────────────────────────────────────────────────┘
```

The comparison runs after the head's index and before the canvas draws:

```
┌────────┐                            ┌─────────────┐                ┌─────────────┐
│ Window │                            │ CodeProject │                │ Diff thread │
└────┬───┘                            └──────┬──────┘                └──────┬──────┘
     │                                       │                              │
     │        poll: a new head model         │                              │
     │───────────────────────────────────────▶                              │
     │                                       │                              │
     │                                       │  startDiff: buildChangeSet   │
     │                                       │╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌▷
     │                                       │                              │
     │                                       │          ChangeSet           │
     │                                       ◁╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌│
     │                                       │                              │
     │       poll: takes the ChangeSet       │                              │
     │───────────────────────────────────────▶                              │
     │                                       │                              │
     │  panes draw with it from this frame   │                              │
     ◀╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌│                              │
     │                                       │                              │
┌────┴───┐                            ┌──────┴──────┐                ┌──────┴──────┐
│ Window │                            │ CodeProject │                │ Diff thread │
└────────┘                            └─────────────┘                └─────────────┘
```

`BaseCache` keeps the base's model, so a new head model is compared again without indexing the base again. `--script`'s frame count waits
while a comparison runs.

1. **The base's tree** (`basetree.*`). `resolveBase` turns `head`, `last`, `branch` or a revision into a commit. `prepareBaseTree` makes or
   moves a detached git worktree at `.ngen-code/base/tree` in the working directory. In its `external/`:
   - a submodule at the head's commit, and an untracked folder (`openusd_build`), is a symlink to the head's;
   - a submodule at another commit is a worktree of the submodule's repository at that commit;
   - a commit that the repository lacks is linked, with a warning (`CodeBaseSubmoduleMissing`).

   git refuses to check out over a symlinked submodule, so the links are removed before a checkout and made again after it.
2. **The base's model.** The base is indexed as the head is, rooted at the base tree (`IndexOptions::root`), without a layout. Its targets
   come from its own `ngen-build --dump-targets`. If the base's build is older than `--dump-targets`, `rebaseBuildModel` uses the head's
   targets, kept to the sources the base has.
3. **The base's cache** is `.ngen-code/base/cache/<variant>`, seeded by the head's cache. Only a unit that reads a changed file is parsed:
   against the last commit of a change to the window, 40 of 191 units.
4. **Lines** (`gitdiff.*`). `git diff -M -U0 <base>` runs against the working tree. Each untracked file that is not ignored counts as all
   added. Line counts and hunks are git's, so they equal `git diff --numstat`.
5. **The comparison** (`compareModels`) is a pure function of the two models and the lines:
   - Nodes match by their names across commits: targets and header groups by name, files by full name with git's renames followed, symbols by
     USR and their owner's name (so each program's `main` matches its own).
   - A symbol is **changed** when a hunk meets its definition or declaration on its side: the head's lines against the hunks' new lines, the
     base's lines against the old ones. Lines that only moved are not a change.
   - A removed symbol and an added symbol with the same full name, kind and owner are one symbol whose **signature** changed.
   - A class, a file or a target is changed when one of its members is changed.
   - Edges match by kind and their matched ends. A changed link marks its target.
   - A flow's calls align by callee (longest common subsequence). A removed and an added call to the same callee are one call that **moved**.
     Groups align by kind and heading.
   - Threads match by name. Hand-offs match by program, threads, writer and reader.
   - A **new reach** is a file that a target includes when none of its files included it at the base.

Changes show on the head's layout, which does not change with the base. What only the base had shows only where it has a place.

- **Canvas.**
  - A changed box or chip has a stripe in its change's colour; a chip also has its glyph and `+N −M`. A changed symbol's row is tinted.
  - Boxes and chips that the change did not touch are dimmed.
  - An unfolded class shows a member that only the base had as a struck-out row.
  - The selection's edges that the change added or removed are dashed in that change's colour.
- **Changes pane** (`ui/changespane.*`), a tab beside the outline. It shows the base to compare with and the comparison's progress, then one
  of two views:
  - *Lines*: by target, then folder, file and symbol, with line counts. A file is named by its changed files (`flownav.h, flownav.cpp`),
    with each path's counts in its tooltip. Removed symbols are struck out. Files outside the graph are listed apart.
  - *Structure*: nodes by kind; links, includes and bases one by one; files added and removed; submodules moved; flows; threads; hand-offs;
    new reaches.

  A click on a row selects the node, flies to it and turns the code pane to Diff mode.
- **Code pane's Diff mode** shows the whole file with its changes in place (`git diff` with context longer than the file), removed lines
  between the others. The pane opens at the node's first change; `n` and `p` step through the changes. *Changes only* shows git's hunks
  instead (`git diff -U3`).
- **Flow pane.** A changed call or group has its glyph and a tinted row. A moved call says which call it was at the base. A removed call is
  struck out where it was. *Changed only* leaves out the rest.
- **Inspector.** A CHANGE section: the node's lines per path (each with a *Diff* button), its changed and removed members, its edges and
  calls added and removed, and how many of its users changed too.
- **Toolbar.** *Changes* opens the pane, where you choose the base. The pane's *Marks* hides the marks and keeps the base. The status line
  names the base and its line counts.

Colours are `uistyle`'s: added `#73c991`, changed `#e2c08d`, removed `#f2777a`. A glyph always goes with the colour.

## Spawning commands

`ngen-code` runs `ngen-build` through a **spawner** (`spawner.*`), a child process forked first in `main`.

```
┌────────────────┐                                           ┌─────────┐      ┌────────────┐
│ ngen-code main │                                           │ Spawner │      │ ngen-build │
└────────┬───────┘                                           └────┬────┘      └──────┬─────┘
         │                                                        │                  │
         │  startSpawner: fork, before any thread or GPU device   │                  │
         │────────────────────────────────────────────────────────▶                  │
         │                                                        │                  │
         ├───┐                                                    │                  │
         │   │ open the SDL renderer and its GPU device           │                  │
         ◀───┘                                                    │                  │
         │                                                        │                  │
         │                   a command to run                     │                  │
         │────────────────────────────────────────────────────────▶                  │
         │                                                        │                  │
         │                                                        │  fork and exec   │
         │                                                        │──────────────────▶
         │                                                        │                  │
         │                                                        │     output       │
         │                                                        ◀╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌│
         │                                                        │                  │
         │                        output                          │                  │
         ◀╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌╌│                  │
         │                                                        │                  │
┌────────┴───────┐                                           ┌────┴────┐      ┌──────┴─────┐
│ ngen-code main │                                           │ Spawner │      │ ngen-build │
└────────────────┘                                           └─────────┘      └────────────┘
```

A child forked from the window closes the GPU's device file when it execs. The kernel driver blocks that close until the GPU queue is empty,
and the queue is never empty while the window draws. The spawner has no device open, so its children exec at once. Nothing else forks.
`resolveOnPath` finds the compiler for libclang on `PATH` in-process. Its absolute path lets libclang's driver find its builtin headers and
the C++ library.

## Runtime access

Each command is an RPC method. The console commands call the same methods, and `--script` runs console commands. `ngen-introspect` lists
`ngen-code` as kind `code`.

| Record | Holds |
|---|---|
| `code.index` | variant; libclang's version; counts of targets, header groups, files, symbols and edges by kind; units done and with errors (the first error of each); the index cache (folder, units from it and parsed, stale entries, bytes read and written); times of import, units (wall and work), merge and layout |
| `code.canvas` | the view: centre, zoom, detail, viewport, `pan_pending`, visible boxes, chips and edges, draw and frame time; the panes as drawn (name, docked, size) and which are open; the layout file and whether this run restored it; the code pane: node, file, files, mode, *Changes only*, current change or hunk and their count, selected lines and their location; the unfolded class and its member count; whether change marks show; the history (position, length, what back and forward select) |
| `code.selection` | the selected node, its parent and children, its edge counts by kind and direction, a class's counts with its members' (`with_members`), its code files; against a base, its change (as `code.change`) |
| `code.flow` | the flow pane: open or not, its columns (function, selected step), the focused column; for the focused column: the function, calls, groups (row, heading, kind, calls, calls in its head, open), the program and threads, the selected step (number, code, line, targets, hand-offs, inferred); the function followed; against a base: each column's calls added, removed and moved, the focused column's changed steps and rows and removed calls, *Changed only* |
| `code.threads` | the threads overlay: on or off, the program, its threads (name, entry, functions reached), the number of hand-offs and of shared ones (inferred) |
| `code.changes` | marks shown, the pane open and its view, the base asked for, pending or not, the stage (preparing, indexing, comparing), the base's units done, an error; the changes: the base (revision, label, worktree, submodules linked, checked out and missing, its build model), the base's index (units from its cache, from the seed and parsed, which were parsed), files with lines and hunks and those outside the graph, nodes by change and kind, the targets' files' symbols changed and removed, edges by kind, flows (calls added, removed, moved), threads, hand-offs (inferred), new reaches |

| Method | Console command | Does |
|---|---|---|
| `code.find {query, limit?}` | `find <query>` | Nodes whose full name contains the query, best first |
| `code.node {name}` | — | One node: kind, parent, paths, lines, declaration and definition |
| `code.edges {name, kind, direction, members?}` | — | A node's edges of one kind, with files and owners; with `members`, a class's members' edges too, each with the members it goes through |
| `code.source {name}` | — | A symbol's source lines |
| `code.layout` | — | Boxes, chips, edges, and which edges draw by default |
| `code.select {name?}` | `select [name]` | Selects a node; no name clears |
| `code.canvas.set {x?, y?, zoom?}` | `zoom targets\|files\|symbols\|<n>`, `look x,y,zoom` | Sets the view's centre and zoom |
| `code.canvas.pan {dx?, dy?}` | `pan dx,dy` | Moves the view by screen pixels, right and down. It waits until a pending fit, frame or flight ends, so `frame` then `pan` moves from the framed view |
| `code.canvas.frame {name?}` | `frame [name]` | Frames a node; no name frames everything |
| `code.drawer.open {name, file?}` | `drawer <name>` | Opens the code pane on a symbol or file, at one of its files (a path or a file name) |
| `code.drawer.file {file}` | `drawer-file <file>` | Shows another of the code pane's files |
| `code.drawer.select {first?, last?}` | `drawer-select <first>[-<last>]` | Selects lines, counted in the rows shown (the diff's rows in Diff mode); none clears |
| `code.drawer.copy` | `drawer-copy` | Returns the selected lines as Ctrl+C copies them, `{location, text}`, from the frame after a selection |
| `code.drawer.close` | `drawer-close` | Closes the code pane |
| `code.drawer.mode {mode, changes_only?}` | `drawer-mode current\|diff [whole\|changes]` | Sets the code pane's mode; Diff shows the whole file or only git's hunks |
| `code.drawer.hunk {step?, index?}` | `hunk next\|prev\|<n>` | In Diff mode, steps to a change (or hunk, with *Changes only*) |
| `code.links.covered {show}` | — | The *All links* switch |
| `code.history.back`, `code.history.forward` | `go-back`, `go-forward` | Selects the previous or next selection and flies to it |
| `code.pane {name, open?}` | `pane outline\|inspector\|changes\|flow\|code [open\|close]` | Shows or hides a pane; without `open`, toggles it |
| `code.layout.reset` | `layout-reset` | Puts every pane back where it starts |
| `code.reindex {fresh?}` | `reindex [fresh]` | Imports and indexes again through the cache; `fresh` parses every unit |
| `code.screenshot {path}` | `screenshot <path>` | Writes the next frame as PNG |
| `code.record {name, file?}` | `record <record> [file]` | Appends a record to a file as one JSON line, or logs it |
| `code.flow {name}` | — | A function's flow: steps (with call numbers), groups, main loop, member uses, threads |
| `code.flow.open {name}` | `flow <name>` | Opens the flow pane on a function as its only column, follows it, flies there |
| `code.flow.close` | `flow-close` | Closes the flow pane |
| `code.flow.step {number?, index?, in?}` | `step <n>`, `step #<index>`, `step in`, `step <n> in` | Selects a call in the focused column by number or step index, opening its groups; with `in`, steps into it |
| `code.flow.group {row, open?}` | `group <row> [open\|close]` | Opens or closes a group of the focused column by its row in the record; without `open`, toggles it |
| `code.flow.back` | `back` | Closes the last column |
| `code.flow.focus {column}` | `column <n>` | Focuses a column, from 1 at the left |
| `code.flow.changed {only}` | `flow-changed on\|off` | The flow pane's *Changed only* |
| `code.follow {name?}` | `follow [name]` | Follows a function's calls without the flow pane; no name stops |
| `code.threads {program}` | — | A program's threads and hand-offs |
| `code.threads.show {show, program?}` | `threads on [program]`, `threads off` | The threads overlay |
| `code.diff {base}` | `diff <revision>\|head\|last\|branch\|off` | Compares with a base on a thread of its own (`code.changes` says when it is done); `off` drops it |
| `code.diff.clear` | — | Drops the base and its changes |
| `code.changes.show {show}` | `changes on\|off` | Shows or hides the change marks; keeps the base |
| `code.changes.view {view}` | `changes-view lines\|structure` | The Changes pane's view |
| `code.change {name}` | — | One node's change: status, lines, hunks, members, edges and calls added and removed, its users; also a node only the base has |

A name is `#<id>`, a full name (`FrameGraph::addPass`, `src/renderer/framegraph`, `renderer`) or a short name. If several nodes share a short
name, it resolves in this order: target, header group, file, type, function, method, alias, variable, field.

The log category is `Code`:

| Event | When |
|---|---|
| `CodeIndexStarted`, `CodeIndexFinished`, `CodeIndexFailed` | An index starts, ends, fails |
| `CodeUnitFailed` | A unit did not parse (warning) |
| `CodeLayoutFinished` | The layout is done |
| `CodeFlowFinished` | Flows are done: functions with a flow, calls, thread starts, programs with threads, hand-offs |
| `CodeSelected`, `CodeFound`, `CodeRecord`, `CodeHistoryMoved` | A selection, a find, a record, a move through the history |
| `CodeFlowOpened`, `CodeFlowSteppedIn`, `CodeFollowed` | The flow pane opens, steps in; Follow starts |
| `CodeDiffStarted`, `CodeDiffFinished`, `CodeDiffFailed` | A comparison starts, ends (counts of changes; the base's units from its cache, the seed and parsed), fails |
| `CodeBasePrepared` | The base worktree is made or moved: submodules linked, checked out and missing |
| `CodeBaseSubmoduleMissing` | A submodule commit is missing (warning) |
| `CodeBuildModelRebased` | The base took the head's targets |
| `CodeLayoutRestored`, `CodeLayoutSaved` | The pane layout is read or written |
| `CodeCopied` | Lines are copied from the code pane, with their location |

## Command line

Run it from the repository root. The variant is the binary's own (`_out/<platform>/<config>/`), or `--platform=` and `--config=`.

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
./ngen-cli code diff last                         # the changes against HEAD~1: files, targets, files and symbols, edges, flows
./ngen-cli code diff branch --json                # against the merge base with main; deterministic: two runs are byte-identical
./ngen-cli code diff head CodeWindow::draw        # one node's change against HEAD
SDL_VIDEODRIVER=offscreen ./ngen-cli code --script=canvas.script   # headless, frames counted from when the index is ready
```

| Option | Does |
|---|---|
| `--json` | Answers a query as JSON |
| `--targets=FILE` | Reads a `--dump-targets` output from a file instead of running ngen-build |
| `--only=TEXT` | Indexes only the units whose source path contains the text; every target is still a box |
| `--fresh` | Parses every unit past the index cache, and stores them again |
| `--no-cache` | Neither reads nor writes `.ngen-code/` |
| `--frames=N` | Quits N frames after the index is ready |
| `--screenshot=PATH` | Writes the last frame as PNG |
| `--script=FILE` | Runs console commands at frames counted from when the index is ready; the count waits while a comparison runs; `quit` ends the run |
| `--select=NAME` | Selects a node when the index is ready |
| `--layout=PATH` | Keeps the pane layout in this file (default `.ngen-code/layout.ini`; none with `--script` or `--frames`) |

## Limits

- **Variants.** One variant at a time; the window does not compare variants.
- **Start time.** With the cache current, the graph shows after about 0.3 s: `ngen-build --dump-targets` about 0.1 s, the units tens of
  milliseconds, the merge under 0.1 s (release). A cold start parses every unit, about 30 s for ngen on 24 threads.
- **Symbols.** Macros, template instantiations and code in `external/` are not symbols. A reference from a template goes to the template.
- **Code pane.** It colours keywords, not libclang's tokens.
- **Flow.** A lambda's calls are steps where the lambda is written, as if it ran there. A callback is not followed to where it is called. An
  indirect call has no callee. A call in a macro's arguments is not a step. A loop's or branch's head is its text, not its meaning.
- **Thread names.** A thread named at runtime from a variable is named after its entry function. `RpcServer`'s two threads show as
  `RpcServer::ioLoop · start` (*RPC I/O* in ngen-view) and `RpcServer::ioLoop · startWithoutListening` (*Asset I/O*). Tracy's thread and the
  stall watch's show as their entries. The workers are one thread, *Workers*; ngen-view's profiler has *Worker 0* to *Worker N*. The
  profiler's `GPU` track is not a thread.
- **Hand-offs.**
  - They do not tell objects apart: two objects of one class are one. `RpcServer`'s hand-offs on the endpoint's thread therefore also show on
    the asset client's thread, and the other way round.
  - Some are incidental, not work passed: a read for a record, a shutdown that the threads' join orders, two consumers of one queue.
  - They are found per function, not per access. A function that both threads reach is on neither side. Work passed through a function that
    every thread runs is therefore missed, unless it is the writer's or the reader's alone.
  - A lock held by a caller is not seen. Neither is a hand-off through only a condition variable or a lock-free queue.
  - A callback counts on the thread that registers it. `AssetClient` hands `State::onMessage` to its `RpcServer` in a lambda, so it shows on
    Main: `Scene › Main: AssetClient::take › State::onMessage` is in fact Scene › Asset I/O.
  - They are inferred and can be wrong. The inspector names the members and the lock, so you can check them by hand.
- **Changes.**
  - The working tree is compared with one commit, never two commits with each other.
  - Only the head's graph is laid out. Files and targets that only the base had are listed, not drawn.
  - A renamed symbol is one removed and one added.
  - Includes of `external/` headers are not edges, so a target that newly includes one has no new reach.
  - A moved submodule is listed outside the graph; its symbols are not indexed.
  - The first comparison with a base that moved the worktree runs `ngen-build` there: its project graph, about 10 s.
