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
build.cpp ─▶ ngen-build --dump-targets ─▶ BuildModel ─▶ libclang, one job per unit ─▶ merge ─▶ CodeGraph ─▶ layout ─▶ canvas
```

1. **Import** (`buildimport.*`): `./_out/ngen-build -p <platform> -c <config> --dump-targets` prints one variant's targets as JSON: kind,
   sources, links (aliases resolved), and each source's compile arguments, the same as `compile_commands.json` without `-MMD`, `-MF` and
   `-o` (`src/build/README.md`). A target is vendored when all its sources are under `external/`; vendored targets are boxes but are not
   indexed.
2. **Index** (`clangindex.*`): each source of a non-vendored target is parsed once with libclang (`clang_parseTranslationUnit2FullArgv`) with
   its own compile arguments, as one background job (`src/jobs/README.md`). The walk keeps symbols declared in the project (not in
   `external/` or `_out/`), keyed by USR, and the references, includes and bases that point at them. A unit whose inputs have not changed
   comes from the index cache instead (below).
3. **Merge** (`codeproject.cpp`): the units' results become one `CodeGraph`: a symbol seen by many units is one node, and an edge seen many
   times is one edge.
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
- **Locals are not symbols.** Inside a function body only references are kept, attributed to the function.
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

- Drag pans, the wheel zooms about the cursor, a click selects, a double click frames a box or file or opens a symbol's code, F fits.
- The minimap (bottom right) shows every box and the view; drag in it to move.
- The selection draws its edges: a target's links out in blue and in in yellow; a file's includes; a symbol's references, from and to the
  files they are used in, and its bases in purple.
- The outline (left) lists find results and the targets by row; the inspector (right) shows the selection's properties and every edge as a
  list to click through; the code drawer under the canvas shows a symbol's source with its lines highlighted.
- The panels resize: drag the gap between the outline, the canvas and the inspector (a `uistyle::beginSplit` table), or the gap above the
  drawer (a splitter, as in ngen-view's Hierarchy window). The drawer's height is kept while it is closed; the canvas and the drawer keep
  60 pixels each.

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
| `code.canvas` | centre, zoom, detail, viewport, visible boxes, chips and edges, draw and frame time, the drawer's symbol and height |
| `code.selection` | the selected node, its parent and children, and its edge counts by kind and direction |

| Method | Console command | Does |
|---|---|---|
| `code.find {query, limit?}` | `find <query>` | Nodes whose full name contains the query, best first |
| `code.node {name}` | — | One node: kind, parent, paths, lines, declaration and definition |
| `code.edges {name, kind, direction}` | — | A node's edges of one kind, with the files and their owners |
| `code.source {name}` | — | A symbol's source lines |
| `code.layout` | — | The layout: boxes, chips, edges and which are drawn by default |
| `code.select {name?}` | `select [name]` | Select a node; no name or an empty one clears |
| `code.canvas.set {x?, y?, zoom?}` | `zoom targets\|files\|symbols\|<n>`, `look x,y,zoom` | Move the view |
| `code.canvas.frame {name?}` | `frame [name]` | Frame a node, or everything |
| `code.drawer.open {name, height?}` | `drawer <name>` | Open the code drawer on a symbol, at a height in pixels |
| `code.drawer.close` | `drawer-close` | Close it |
| `code.links.covered {show}` | — | The *All links* switch |
| `code.reindex {fresh?}` | `reindex [fresh]` | Import and index again, through the cache; `fresh` parses every unit |
| `code.screenshot {path}` | `screenshot <path>` | Write the next frame as PNG |
| `code.record {name, file?}` | `record <record> [file]` | Append a record to a file as one JSON line, or log it |

A name is `#<id>`, a full name (`FrameGraph::addPass`, `src/renderer/framegraph`, `renderer`) or a short one; a short name that several
nodes share resolves to a target, then a header group, a file, a type, a function, a method, an alias, a variable and a field.

The log category is `Code`: `CodeIndexStarted`, `CodeUnitFailed` (a warning per unit that did not parse), `CodeIndexFinished`,
`CodeLayoutFinished`, `CodeIndexFailed`, `CodeSelected`, `CodeFound`, `CodeRecord`.

## Command line

Run from the repository root; the variant is the binary's own (`_out/<platform>/<config>/`), or `--platform=` and `--config=`.

```sh
./ngen-cli code                                   # the window
./ngen-cli code index                             # index and print the counts, the cache, timings and failed units
./ngen-cli code index --fresh                     # parse every unit past the cache, and store them again
./ngen-cli code find addPass
./ngen-cli code node FrameGraph
./ngen-cli code edges FrameGraph::addPass references in
./ngen-cli code edges src/renderer/framegraph includes out --json
./ngen-cli code source FrameGraph::compile
./ngen-cli code layout --json                     # deterministic: two runs are byte-identical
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
