# Code browser: ngen's code as one graph on a canvas

**Status. Landed.** Decisions 1–5 locked 2026-12-16, each as recommended. Phases A and B built on 2026-12-16; verification 1–6 passed, 7 was
handed over by hand, and the browser merged into main (#25). Results and where the code differs from this plan are at the end.

`ngen-code` is a standalone program for reading and understanding ngen's C++. It shows the code as one graph on a canvas you can drag and zoom:
targets, files, types and functions, and the links, includes and references between them. The build's own model of the project is its
foundation. Editing is out. Patterns are not computed; they show because one deterministic layout and one drawing rule apply at every zoom.

Mockups (private claude.ai artifact, real data from this repository): https://claude.ai/artifact/SVoRWQZNu96oUvppVQCmwB. The second artboard is
an interactive canvas; the others are the same canvas opened at a position.

## Current state

- **No tool shows the code's structure.** The build knows targets, their sources and their links (`build.cpp`), but only `--list` shows any of
  it, and only the root targets' names and kinds (`src/build/framework/inspect.hpp`).
- **The IR has no targets.** `--dump-graph` prints edges only (`src/build/ir/schema.hpp:36`, `kFormatVersion` 3). A target can be rebuilt from
  AR and LINK edges, but its name, its kind and aliases are lost: `rhi-backend` (`build.cpp:204`) does not appear.
- **Compile commands exist per source.** `cxx::compile_command` (`src/build/framework/cxx/commands.hpp:51`) builds them, and
  `--compile-commands` writes `compile_commands.json` from the IR. No `compile_commands.json` exists in this worktree.
- **libclang matches the compiler.** `clang++` is the toolchain (`build.cpp:38`) and is clang 23.1.7. `/usr/lib/libclang.so.23.1.7` and
  `/usr/include/clang-c` come from the same LLVM install, as do `clang-format`, `clang-tidy` and `clangd`.
- **A windowed tool to copy exists.** `ngen-introspect` is SDL's renderer, Dear ImGui and `uistyle` with no engine code
  (`src/apps/introspect.cpp`, `build.cpp:631`). It takes `--frames` and `--screenshot`, so its window can be checked headless.
- **What the mockup's text scan found** (inferred counts, not libclang): 239 project files, 1,105 top-level types and functions, 51 link edges
  left of 158 after transitive reduction, and 10 rows by link depth.

## Scope

In:
- `ngen-build --dump-targets`: the project's targets as JSON, with each source's compile arguments.
- A `code` library with no ImGui. It holds the graph model, the import of the build's targets, a libclang index (files, includes, declarations,
  references) and the layout.
- `ngen-code`: a command line that answers queries without a window, and a window with the canvas, an outline, an inspector and a code drawer.
- Four levels of detail chosen by zoom: Targets, Files, Symbols, and Code in a drawer.
- Records, RPC methods, console commands and log events for everything the window shows and does.
- One variant: the one the binary was built for (`_out/<platform>/<config>/`), as the asset server picks its variant.

Out:
- Editing source. The browser reads only.
- A dependency matrix, and a pattern finder or pattern tab. Both were tried in the first mockups and rejected.
- Symbols of vendored code (`external/`). Vendored targets show as boxes with their files.
- Shaders, `pack.cpp` and scenes as nodes.
- Live reindexing while files change, and an index cache (Deferred).

## Decisions

### 1. Where the program lives

- **A. In this repository** (chosen): `src/code/` with its program in `src/apps/code.cpp`, built by `build.cpp`. It reuses `uistyle`, `rpc`,
  `log`, `jobs` and the build framework, and it follows the project's rules (runtime access, layering, READMEs).
- **B. A repository of its own.** It could then browse any C++ project. It would copy or vendor `uistyle`, the RPC core and the log, and it
  would still need ngen's build model.

**Locked: A** (2026-12-16), because the request is about ngen's code and the build model is ngen's. B becomes worth it only if the tool is
pointed at another project.

### 2. Where the build model comes from

- **A. `--dump-targets` in the build framework** (chosen). The graph stage already holds every `Target` with its `cxx::Target` extension. It
  prints them as JSON: name, kind, sources, include paths, defines, links, aliases, and each source's compile arguments from
  `cxx::compile_command`. The dump and the IR use the same function, so their compile arguments cannot differ. The IR format is not changed, so
  nobody needs to bootstrap again for the IR. The bootstrap needs one rebuild, because it forwards the new flag.
- **B. Rebuild targets from the IR.** It needs no build change, but names, kinds and aliases are lost (Current state).
- **C. Parse `build.cpp` as text**, as the mockup did. It is fragile: the `rhiExample` lambda, globs and variant gating are code.

**Locked: A** (2026-12-16). It keeps the framework standard-library-only and self-contained (`src/build/README.md`), and the dump is useful
without `ngen-code`.

### 3. The C++ front end

- **A. libclang from the system LLVM** (chosen). It is the same clang that compiles ngen, so a file parses as it compiles. It gives resolved
  includes (`clang_getInclusions`), declarations with USRs, references to them, tokens for colouring, and diagnostics. It is a system
  dependency, as SDL3 (`pkg-config`, `build.cpp:35`), `clang-format` and `clang-tidy` are. It is not a submodule: vendoring LLVM is not practical.
- **B. clangd over LSP.** It is the same front end in another process with its own index. The browser would talk JSON-RPC to it and get less
  control over what is indexed: an LSP request is per position, not a whole-project walk.
- **C. tree-sitter** (vendorable, small). It parses syntax only: no resolved includes, no types and no references across files. The links
  between symbols, which are the point of the graph, would be guesses.

**Locked: A** (2026-12-16). Consequence: with no target named, the build builds everything (ADR 80), so every build needs libclang. On this
machine it is there.
If another machine needs to build ngen without it, `ngen-code` can become a target that is built only when named.

### 4. The layout

- **A. The project's own layered layout** (chosen), the one the mockup uses:
  - rows by longest link path;
  - transitive reduction of the drawn links;
  - row order by barycentre sweeps;
  - file chips packed in each box by folder, then name;
  - ties broken by name, so the same input gives the same positions.

  It is 249 lines in the mockup's Python (layout and drawing data). The patterns depend on these rules, so owning them matters.
- **B. Graphviz (`dot`) as a library.** It is a mature layered layout with edge routing. It knows nothing of boxes that contain chips, and its
  ordering heuristics are not ours to tune.
- **C. OGDF, vendored.** It is a large C++ library with many layouts. It is the most capable option and the heaviest to vendor.

**Locked: A** (2026-12-16), with B as the fallback for edge routing if the drawn edges become unreadable.

### 5. How the window draws

- **A. SDL's renderer and Dear ImGui, as `ngen-introspect` does** (chosen). The canvas is an `ImDrawList` with culling; the mockup draws at
  most a few thousand rectangles at once.
- **B. Vulkan through the RHI.** It is only needed if the canvas outgrows ImGui's draw lists, and it would pull the RHI into a reading tool.

**Locked: A** (2026-12-16).

## Steps

Two phases, each observable on its own: phase A gives the graph from the command line and RPC, and phase B draws it.

### Phase A: the graph

1. **`--dump-targets`** (`src/build/framework/inspect.hpp`, `src/build/ir/main.hpp`, forwarded by `src/build/bootstrap.cpp`). It prints one JSON
   document for the chosen variant:

   ```json
   {
     "format": 1,
     "variant": "linux-vulkan/debug",
     "project_root": "/home/…/ngen-code",
     "targets": [
       {
         "name": "renderer",
         "kind": "static-library",
         "sources": ["src/renderer/framegraph.cpp"],
         "include": ["src/rhi/vulkan"],
         "public_include": ["src/renderer"],
         "defines": [],
         "links": ["log", "profile", "jobs", "rhi-backend"],
         "compile": {
           "src/renderer/framegraph.cpp": ["clang++", "-c", "-std=c++23"]
         }
       },
       {
         "name": "rhi-backend",
         "kind": "alias",
         "selects": ["rhivulkan"]
       }
     ]
   }
   ```

   `compile` holds each source's arguments from `cxx::compile_command`, without `-MMD`, `-MF` and `-o`.

2. **The graph model** (`src/code/codegraph.h`, `.cpp`):

   ```cpp
   using NodeId = uint32_t;

   enum class NodeKind : uint8_t {
       Target,
       HeaderGroup,
       File,
       Namespace,
       Class,
       Struct,
       Union,
       Enum,
       Function,
       Method,
       Field,
       Variable,
       TypeAlias,
   };

   enum class EdgeKind : uint8_t {
       Contains,
       Links,
       Includes,
       References,
       Inherits,
   };

   struct SourceRange {
       NodeId file = 0;
       uint32_t beginLine = 0;
       uint32_t endLine = 0;
   };

   struct Node {
       NodeId id = 0;
       NodeKind kind = NodeKind::File;
       NodeId parent = 0;
       std::string name;
       // Qualified for symbols, project-relative for files.
       std::string fullName;
       // clang's USR for symbols; empty for targets, groups and files.
       std::string usr;
       SourceRange range;
       bool vendored = false;
   };

   struct Edge {
       NodeId from = 0;
       NodeId to = 0;
       EdgeKind kind = EdgeKind::Contains;
       // How many references or includes the edge stands for.
       uint32_t count = 1;
   };

   class CodeGraph {
   public:
       auto node(NodeId id) const -> const Node&;
       auto find(std::string_view name) const -> std::vector<NodeId>;
       auto children(NodeId id) const -> std::span<const NodeId>;
       auto edges(NodeId id, EdgeKind kind, Direction direction) const -> std::span<const Edge>;
       // References between two nodes' subtrees, as the canvas draws them when zoomed out.
       auto aggregated(NodeId from, NodeId to, EdgeKind kind) const -> uint32_t;
   };
   ```

3. **The build import** (`src/code/buildimport.*`). It runs `_out/ngen-build --dump-targets -p <platform> -c <config>` in the working
   directory, or reads a file given with `--targets`. Ownership rules:
   - a source belongs to the target that compiles it;
   - a header belongs to the target that compiles the `.cpp` of the same stem;
   - any other header belongs to its folder's header group (today `src/rhi` and `src/scene`);
   - a target whose sources are under `external/` is vendored.

4. **The libclang index** (`src/code/clangindex.*`). Each translation unit is parsed with its target's arguments, as background jobs on the
   `jobs` workers, with one `CXIndex` per worker. From each unit it collects:
   - includes between project files;
   - declarations in project files, keyed by USR;
   - references from a declaration's body to project declarations;
   - base classes;
   - error diagnostics.

   Headers are seen once per unit that includes them, so results merge by USR and by file. A unit with errors keeps what it parsed, and its first
   diagnostic goes to the `code.index` record.

5. **The layout** (`src/code/codelayout.*`). Decision 4, A, as plain data:

   ```cpp
   struct LayoutBox {
       NodeId node = 0;
       float x = 0.0f;
       float y = 0.0f;
       float width = 0.0f;
       float height = 0.0f;
       uint32_t row = 0;
   };

   struct LayoutEdge {
       NodeId from = 0;
       NodeId to = 0;
       EdgeKind kind = EdgeKind::Links;
       // False when another path through the rows already covers the link.
       bool drawnByDefault = true;
       std::array<glm::vec2, 4> curve;
   };

   struct CodeLayout {
       std::vector<LayoutBox> boxes;
       std::vector<LayoutEdge> edges;
       float worldWidth = 0.0f;
       float worldHeight = 0.0f;
   };

   auto layoutGraph(const CodeGraph& graph, const LayoutRules& rules) -> CodeLayout;
   ```

   The drawing rule from the mockup is part of the layout:
   - a target is a box;
   - a file is a chip, its miniature one bar per symbol;
   - a bar is coloured by kind, and its length grows with the log of the symbol's lines;
   - a thick left edge marks fan-in.

   This needs `glm` in the `code` library, which is vendored already; plain floats are the alternative.

6. **Commands and the program's command line.**
   - `src/code/codecommands.*` registers the methods, console commands and records (Visibility) on an `RpcRegistry`, and `RpcEndpoint` serves
     them.
   - `src/apps/code.cpp` with no window: `ngen-code index`, `find <name>`, `node <name>`, `edges <name> <kind> in|out` and `layout`, each with
     `--json`.
   - `build.cpp` gets the `code` library (links `rpc`, `rpccore`, `log`, `jobs`, `profile`, `-lclang`) and `ngen-code`.
   - `src/apps/cli.cpp` gets `./ngen-cli code [args]`.

### Phase B: the canvas

7. **The canvas** (`src/code/ui/codecanvas.*`, library `codeui`, which links `code`, `uistyle` and `imgui`):
   - Pan by dragging. The wheel zooms about the cursor, and Fit all frames the graph.
   - The level of detail follows the zoom: below 0.7 Targets, below 1.2 Files, otherwise Symbols. The mockup's thresholds are the start.
     (Lowered after the prototype to below 0.5 Targets, below 0.8 Files: symbol names showed too late. See the end.)
   - Only what is on screen is drawn.
   - A click selects a node; a double-click zooms to it, or opens the code drawer for a symbol.
   - A selection draws its edges across the canvas: links out in the accent colour, links in yellow. Includes are drawn for a file, and
     references for a symbol, summed per chip or box when zoomed out.
   - A minimap (click to jump) and a breadcrumb (target › file › symbol).

8. **Panels and the window** (`src/code/ui/codewindow.*`, its shell in `src/apps/code.cpp` after `src/apps/introspect.cpp`):
   - Outline: targets by row, and the encoding legend.
   - Inspector: the selected node, its edges by kind with counts, and its children.
   - Code drawer: the file's text, coloured by libclang's token kinds, with the symbol's range marked.
   - Flags: `--frames`, `--screenshot`, `--script` (console command lines, as ngen-view's) and `--select <name>`.
   - A header line in the window says where it sits: it reads the build's targets and libclang's index of the binary's variant.

9. **Documentation.**
   - Add `src/code/README.md`: the flow from `build.cpp` through `--dump-targets` and the index to the layout and the canvas, the ownership rules,
     the layout rules and the drawing rule.
   - Update the build README for `--dump-targets`.
   - Update the root `README.md`: a link to the new README, and `ngen-code` in the ngen-cli section.
   - Add `src/code/` to `AGENTS.md`'s folder structure.
   - `GLOSSARY.md`: add `ngen-code` to Programs and *Code graph* and *Detail* (Targets, Files, Symbols, Code). Add *graph* to the words with more
     than one meaning: the frame graph, the project graph and the code graph.
   - On landing, add an ADR: the code browser is built on the build's target model and libclang.

## Visibility

- **Records:**
  - `code.index`: the variant, counts of targets, files, symbols and edges by kind, the parse time, and the units that failed with their first
    diagnostic.
  - `code.canvas`: centre, zoom, detail, visible boxes, chips and edges, and the last frame's time.
  - `code.selection`: the selected node and its edge counts by kind.
- **RPC methods:**
  - `code.find {query, kind?}`
  - `code.node {name}`
  - `code.edges {name, kind, direction}`
  - `code.select {name}`
  - `code.canvas.set {x, y, zoom}`
  - `code.canvas.frame {name}`
  - `code.drawer.open {name}`
  - `code.reindex`
  - `code.screenshot {path}`
- **Console commands:** `find`, `select`, `frame`, `zoom`, `drawer`, `reindex`, `screenshot`. They are the same methods; `--script` runs them.
- **Log events:** `CodeIndexStarted`, `CodeUnitFailed`, `CodeIndexFinished`, `CodeLayoutFinished`.
- **Window:** ngen-code's window. `ngen-introspect` lists ngen-code as one more process, with its records.
- **Gap, named:** the window has no console line of its own. The console commands are reachable by `--script` and RPC only.

## Verification

1. **The dump.**
   - `--dump-targets` names every target that `--list` names, plus every library and the `rhi-backend` alias.
   - For every source, the arguments equal that file's entry in `compile_commands.json` from `--compile-commands`, apart from `-MMD`, `-MF`
     and `-o`. A script compares them.
2. **The index.** `ngen-code index --json` on linux-vulkan/debug reports:
   - no failed units;
   - every project source a target compiles;
   - for five named files, includes that match the project files in their `-MM` output.
3. **References.**
   - `ngen-code edges FrameGraph::addPass references in` lists 19 files: 17 in renderer, 1 in tools, 1 in ui.
   - Text search finds 22, because `GizmoPass::addPass` and `EditorUIPass::addPass` share the name. The index must not count those 3.
4. **The layout.**
   - Two runs of `ngen-code layout --json` are byte-identical.
   - Every link edge points to a lower row.
5. **The log.** A clean run logs `CodeIndexFinished` and `CodeLayoutFinished`, with no warnings or errors.
6. **The canvas, headless.** A `--script` frames renderer, zooms to Files with `framegraph.h` selected, then to Symbols with `FrameGraph`'s
   drawer open, and screenshots each:
   - The `code.canvas` record gives detail Targets, Files and Symbols in turn.
   - The last frame time is under 16 ms at Fit all.
7. **The canvas by hand** (handed to you): dragging, wheel zoom and selection feel right, and the five patterns of the mockup's last artboard
   are visible: the examples, the passes, the packers, the hubs and the rows.

## Open questions

Each was settled for the prototype with the default below; pushback welcome.

- **Programs without links sit in the bottom row.** Settled: programs are pinned to the top row.
- **Which links are drawn by default?** Settled: the transitive reduction; a covered link draws when its target is selected, or with *All
  links* on.
- **The first detail's name.** Settled: Targets.

## Deferred / follow-ups

- ~~**An index cache** in `.ngen-code/` in the working directory.~~ Triggered and built; see "The index cache" at the end.
- ~~**A faster import.**~~ Done 2026-12-16: the graph stage is compiled with `-O2` (`src/build/bootstrap.cpp`). `--dump-targets` went from
  1,190 ms to 89 ms with identical output, a no-op `ngen-build` from 3.5 s to 0.22 s, and the emitted IR is byte-identical apart from its
  timestamp; compiling the stage takes 8.1 s instead of 2.8 s when `build.cpp` changes. A warm ngen-code start went from 1.5 s to 0.27 s.
- **Reindexing on change.** Trigger: the browser is kept open while editing.
- **Layout stability across changes** (positions kept when the code changes). Trigger: a changed file moving its neighbours makes the canvas
  hard to follow.
- **Runtime links:** RPC methods, records, console commands and cvars as nodes, linked to the code that registers them. Trigger: the first
  question "where is this method handled?" answered with the browser.
- **Other variants**, and the differences between them. Trigger: a second platform.
- **Editing.** Trigger: you ask for it.
- **Graphviz for edge routing** (decision 4, B). Trigger: drawn edges unreadable at Targets detail.

## Prototype results (2026-12-16)

Run on linux-vulkan/debug and linux-vulkan/release, 24 threads.

1. **The dump.** 230 sources, each with arguments equal to its `compile_commands.json` entry apart from `-MMD`, `-MF` and `-o` (a script
   compared them all). All 34 `--list` targets are in the dump, among 61 entries: 31 programs, 26 static libraries, 2 tools, 1 alias, 1 phony.
2. **The index.** 186 units, 0 with errors; 57 targets (4 vendored), 3 header groups, 281 files, about 8,570 symbols, 773 includes,
   30,559 references, 46 inherits. Parse 26–39 s wall (600–800 s of work), merge under 1 s, layout 2 ms. The includes of five files
   (`framegraph`, `viewscene`, `codecanvas`, `assetserver`, `hierarchywindow`) equal the project files in clang's `-H` include tree, nested
   includes attributed to their includer.
3. **References.** `edges FrameGraph::addPass references in`: 21 edges from 19 files, renderer 17, tools 1, ui 1.
4. **The layout.** Two `layout --json` runs are byte-identical; every link points to a lower row; 10 rows, 91 of 260 links drawn by default.
5. **The log.** A clean run logs `CodeIndexStarted`, `CodeIndexFinished` and `CodeLayoutFinished`, and no warnings or errors.
6. **The canvas, headless.** A script framed renderer, then `framegraph` at Files, then `FrameGraph` at Symbols with the drawer open:
   `code.canvas` gave targets 0.08, targets 0.55, files 0.85, symbols 1.6; the frame at Fit all took 5.8 ms (debug), drawing 0.6 ms.
   `ngen-introspect list` shows the process as kind `code` with its three records; `code.edges`, `code.node`, `code.reindex` and
   `code.screenshot` answered over RPC, and a Reindex while the window draws finished with no errors.
7. **By hand:** with you.

**The index cache's trigger is met:** indexing takes 26–39 s, over the 10 s in Deferred. Built the same day; see "The index cache".

## Where the code differs from this plan

- **Files are stems.** `framegraph.h` and `framegraph.cpp` are one file node; contains is each node's parent, not an edge.
- **A header without a source** belongs to the target that compiles the most sources in its folder; only folders in which no target
  compiles anything are header groups (`src/rhi`, `src/scene`, `src/rhi/examples/common`). Folders as groups made 17 groups and put the
  renderer's own headers outside it.
- **A type lives where it is defined**, not at its first declaration: `class FrameGraph;` in `framegraphbuilder.h` had put `FrameGraph` there.
- **Long rows wrap.** The 31 programs in the top row are wider than the rest of the graph, so a row wraps at 7,000 units.
- **Box names above the boxes** at Targets detail, where the header is too small for its name; larger boxes win when labels collide.
- **libclang gets the compiler's absolute path** as the first argument, found on `PATH` in-process. With `clang++` alone its driver found
  neither its builtin headers nor the C++ library, and every unit failed.
- **A spawner process runs `ngen-build`.** A child forked from the window after SDL opened the GPU blocked in the kernel (`drm_sched_entity_flush`)
  when it exec'd, until the GPU went idle, which it does not while the window draws. The spawner is forked first in `main`.
- **`--dump-targets` lists tools and phony targets** with their dependencies, so it names everything `--list` names.
- **More methods** than Visibility lists: `code.source`, `code.layout`, `code.links.covered`, `code.drawer.close` and `code.record`, with
  console commands `look`, `drawer-close` and `record`.
- **The code drawer colours keywords**, not libclang's tokens.
- **The session script** comes from linking the `session` library, unchanged.

## The index cache (2026-12-16)

Built from Deferred once its trigger was met. Decisions, taken as recommended:

- **One entry per unit**, not one for the whole index: an edit parses only the units that read the changed files. Alternative: one file for
  the merged graph, faster to load but invalidated by any edit.
- **Contents, not times**: an entry holds the FNV-1a hash of every file under the project root its unit read (`external/` included).
  Alternative: size and modification time, cheaper but wrong after a checkout that restores times, and stale after a `touch`. Hashing the
  files a warm index reads takes well under a second.
- **Binary with a string table per entry**, not JSON: 27.6 MB for 187 units, read back in 32 ms (release) on the workers.
- **Not checked:** headers outside the project root; libclang's version stands for them, and `--fresh` is the way past it.

Code: `src/code/indexcache.*`; `UnitResult::dependencies` from the walk; `IndexOptions::cacheFolder` and `fresh`; `code.index`'s `cache`;
`code.reindex {fresh}`, `reindex [fresh]`, `--fresh`, `--no-cache`; the inspector's *Index cache* row. `.ngen-code/` is in `.gitignore`.

Results (linux-vulkan, 24 threads):

1. **Startup.** Release window, cold: the graph after 37.7 s. Warm: after 1.5 s; units 32 ms, import about 1.2 s, merge about 0.2 s. Debug
   command line, warm: units 141 ms, import 1.2 s, merge 0.3 s.
2. **Same answers.** `layout --json` with the cache and with `--no-cache` are byte-identical, and so are `edges FrameGraph::addPass references
   in`, `node FrameGraph` and `edges src/renderer/framegraph includes out`.
3. **Invalidation.** `touch src/code/spawner.h`: 0 units parsed. One line added to it: 3 parsed, exactly the three sources that include it
   (`spawner.cpp`, `buildimport.cpp`, `code.cpp`), 184 from the cache.
4. **The log** of both window runs has no warnings or errors; `CodeIndexFinished` says how many units came from the cache.

## After the prototype: levels of detail and Fit all (2026-12-16)

- **Symbol names from zoom 0.8**, not 1.2, and Files from 0.5, not 0.7. Names have a smallest size (11 pixels for a bar's, 10 for a chip's),
  so they read at the bottom of their level; at 0.8 an 11-pixel name fits in its 12.8-pixel bar row. The detail buttons jump to 0.2, 0.65
  and 1.0.
- **Fit all was right; a label was not.** In a narrow, tall window (niri's tiling) the top row's rightmost label ran past the canvas edge and
  read as a fit that cut the graph off. The world bounds and the fit's zoom check out (1081 / 7332 × 0.97 = 0.143); labels now move left to
  stay on the canvas.
- **`code.select` without a name clears**, as `select` with no argument always meant to.
