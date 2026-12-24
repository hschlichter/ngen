# Code diff: what a change does to the graph

**Status. Landed.** Decisions 1–10 locked 2026-12-17 as recommended (direction from review of the mockups: "go with the recommendations").
Built and verified 2026-12-17 (Results, below); recorded as [ADR 94](adr/0094_code_changes_against_a_base_worktree.md).

`ngen-code` shows the code as it is. This plan adds what a change did to it: pick a base commit, and the canvas, the outline, the code pane,
the flow pane and the inspector show what was added, changed and removed since then, by target, file, symbol, edge and call. A change is
read the way the code is: on the graph first, as structure (new includes, new calls, a class's members), and as lines only when a function
is opened.

Mockups (private claude.ai artifact, real numbers from commit 0d313da against 46a50eb): https://claude.ai/artifact/SVoRWQZNu96oUvppVQCmwB,
boards 14–17 ("Changes: a diff on the graph").

Builds on [plan_code_browser.md](plan_code_browser.md) (the index, its cache, the canvas) and [plan_code_flow.md](plan_code_flow.md) (flows,
threads, hand-offs), and on ADR [92](adr/0092_a_class_stands_for_its_members.md) (a class stands for its members) and
[93](adr/0093_code_panes_dock_on_imgui_docking_branch.md) (docked panes).

## Current state

- **One model, from the working tree.** `CodeProject` (`src/code/codeproject.h`) holds one immutable `CodeModel` (graph, layout, flows,
  stats), made by `buildCodeModel` from `./_out/ngen-build --dump-targets` run in the working directory, then libclang per unit.
- **Compile arguments are relative.** `--dump-targets` gives each source's arguments with project-relative paths (`-Isrc/code/ui`,
  `-Iexternal/imgui`, the source last as `src/code/ui/codecanvas.cpp`) and the root once, as `project_root` (observed: a dump of
  linux-vulkan/release). `indexUnit` passes them to libclang without a working directory (`src/code/clangindex.cpp`, `indexUnit`), so they
  resolve against the process's own: indexing a tree other than the working directory is not possible today.
- **The index cache is keyed by the root.** `IndexCache::keyOf` hashes the cache format, libclang's version, the compiler's path, the project
  root, the source and its arguments; an entry is one file per source path (`<folder>/<source hash>.unit`), valid while every dependency's
  content hash matches. A second tree in another folder misses every entry, and in the same folder the two trees would overwrite each other's
  entries. A cold index parses every unit, about 30 s for ngen on 24 threads (`src/code/README.md`, "Command line").
- **`main` predates `--dump-targets`.** `--dump-targets` came in 63714d9, which is not an ancestor of `main` (0a56b67); the base of "this
  branch against main" cannot describe its own targets.
- **Two trees outside git.** `external/` holds 9 submodules and `external/openusd_build` (360 MB, built, not tracked), which non-vendored
  targets include (`-Iexternal/openusd_build/...`). A `git worktree add` checks out neither.
- **Commands run through the spawner.** ngen-code runs shell commands with `runCommand` (`src/code/spawner.h`), a child forked before the GPU
  device is opened; `git` runs the same way.
- **Node ids are per model.** Two models number their nodes independently. Symbols carry clang's USR; targets, groups and files their full
  name. The per-program `main`s share one USR and differ by their target (`plan_code_flow.md`, decision on one node per program).

## Scope

In:
- A base commit, indexed in its own worktree under `.ngen-code/base/`, through a cache seeded by the head's.
- The comparison of the base's model with the shown one: files with their line counts and hunks (from git), symbols (added, changed,
  removed, a changed signature), edges (includes, links, references, inheritance), flows (calls added, removed and moved), threads and
  hand-offs, and the includes a target makes for the first time.
- The UI of boards 14–17: a **Changes** toolbar switch and compare menu, a **Changes** pane (by target, Lines and Structure views), change
  marks on the canvas, a **Diff** mode in the code pane, change marks and *Changed only* in the flow pane, change sections in the inspector.
- Records, RPC methods, console commands and command-line verbs for all of it.

Out:
- Comparing two commits neither of which is the working tree (decision 1).
- Side by side in the code pane (decision 9; deferred).
- Symbol renames: a renamed function is one removed and one added.
- Symbols in vendored targets: their files are compared by path and lines only, as they are indexed.
- Staging, committing or any other change to the repository from the tool: ngen-code reads git, it does not write to it (the base
  worktree is its own).
- Blame, history of a symbol over many commits.

## Decisions

### 1. What is compared

- **A (recommended).** The head is always the model on screen, from the working tree; the base is a commit. The compare menu offers: *Working
  tree against HEAD* (uncommitted changes), *The last commit* (base `HEAD~1`: the last commit and anything uncommitted), *This branch against
  main* (base `git merge-base HEAD main`) and *A commit…* (any revision `git rev-parse` resolves).
- B. Any two commits. Needs a second extra model, and the canvas would show a layout that is not the code on disk.

I lean A because the canvas, the code pane and the flows always show the code as it is on disk, and a change is read against it. Locked: A.

### 2. How the base's graph is made

- **A (recommended).** Index the base with the same pipeline, in a git worktree at `.ngen-code/base/tree`, detached at the base. Moving the
  base is `git checkout --detach --force <rev>` in that worktree, which rewrites only the files that differ.
- B. Feed the base's contents of changed files (`git show <rev>:<path>`) to libclang as unsaved files over the head's units. No worktree,
  but misses changes to `build.cpp` (new targets, new arguments), and files added or deleted need special cases.
- C. Lines only (`git diff`), mapped onto the head's symbols by line ranges. Cheap, but has no removed symbols, no removed edges and no
  flow diff: the structure the mockups show.

I lean A: it is exact, it reuses everything, and the cost is a second tree on disk. Locked: A.

### 3. The base's cache

- **A (recommended).** The cache key drops the project root (the arguments and dependencies are project-relative, so the root adds nothing
  but a miss); the base keeps its own folder (`.ngen-code/base/<variant>`), and reads the head's folder as a read-only seed when it has no
  entry of its own. A unit whose dependencies are the same at the base comes from the head's entry, so even the first base index parses only
  the units that read a changed file.
- B. Own folder, no seed: the first base index is a cold parse (about 30 s).
- C. One shared folder: entries are per source, so the base and the head overwrite each other's and every switch parses again.

Locked: A.

### 4. The base's build model

- **A (recommended).** The base's own `--dump-targets`, run with the head's `./_out/ngen-build` in the base worktree (it builds the base's
  `build.cpp` into the worktree's `_out/`). When that fails (a base before 63714d9, such as `main` today), the head's build model is used
  instead: its arguments are relative, so they apply in the base's tree; a source the base does not have is dropped, and a source only the
  base has (deleted since) takes the arguments of another source of its target. `code.changes` says which model the base used.
- B. The base's own model only; bases without `--dump-targets` fail. *This branch against main* would not work until this branch is merged.

Locked: A.

### 5. `external/` in the base worktree

- **A (recommended).** A submodule whose commit is the same at the base and the head, and every folder under `external/` git does not
  track (`openusd_build`), is a symbolic link to the head's checkout. A submodule whose commit differs gets a worktree of its own repository
  (`git -C external/<name> worktree add --detach`) at the base's commit. Inferred: clang reports a file by the path it was found through,
  so the links keep paths project-relative; the self-diff check (Verification) proves it, and if it fails every submodule gets a worktree.
- B. A worktree for every submodule: exact without the inference, but checks out about 450 MB once (openusd 291 MB), and
  `openusd_build` still needs a link.

Locked: A.

### 6. How nodes are matched, and what "changed" means

- Targets and header groups by name, files by full name (a stem), with git's renames (`-M`) mapping an old path to a new one; symbols by USR
  and the target they are in (so each program's `main` is its own); nodes without a USR by full name and kind.
- A symbol **changed** when its definition's lines meet a hunk: the head's definition against the hunks' new lines, the base's against their
  old lines. Lines that only moved (an edit above them) are not a change. A class, struct or file changed when one of its members did (a
  class stands for its members, ADR 92).
- A removed and an added symbol with the same full name, kind and target are one symbol whose **signature changed** (an overload's USR
  changes with its parameters).
- An edge matches by its kind and the matched nodes at both ends.

### 7. Where removed things show

- **A (recommended).** The layout is the head's, unchanged and deterministic. Removed symbols show where there is a place for them: as
  struck-out rows in an unfolded class at their old position, as struck-out rows in the flow pane, in the Changes pane and the inspector.
  Removed edges between nodes that still exist draw dashed red. Removed files and targets are listed in the Changes pane only.
- B. Ghost chips for removed files in the layout: the layout would differ by base, and nodes would move when the base moves.

Locked: A.

### 8. How flows are compared

A function in both models: its numbered calls (the flow outline's `calls`) as two sequences keyed by callee (or the call's text when the
callee is not a project function), aligned by longest common subsequence. Unaligned calls are added or removed; a removed and an added call
with the same key are one call that **moved**. Groups align the same way by kind and heading; a group whose heading changed is changed.
Threads match by name, hand-offs by program, threads, writer and reader.

### 9. The code pane

- **A (recommended).** *Current* and *Diff*: Diff is the file's unified diff against the base (`git diff -U3 <base> -- <path>`), with old
  and new line numbers, opened at the selected symbol's hunk; `n` and `p` step through hunks.
- B. Also *Side by side*. Worth it for large rewrites, but a second text layout to build and keep aligned.

Locked: A; side by side deferred.

### 10. Lines come from git

`git diff -M --numstat <base>` for line counts and `git diff -M -U0 <base>` for hunks, both against the working tree; untracked files that a
unit reads (`git ls-files --others --exclude-standard`) count as all added. The base's line counts and hunks are git's, so they match `git
diff` byte for byte.

## Steps

1. **Index any tree.** `indexUnit` adds `-working-directory=<projectRoot>` to libclang's arguments, so relative arguments resolve against the
   indexed tree. `IndexOptions` gains `root` (empty: the working directory); `importBuild` runs `--dump-targets` there
   (`cd <root> && <ngen-build>`), with the ngen-build of the working directory.

2. **The cache without the root, with a seed.** `IndexCache::keyOf` drops `root`; the cache format's version goes up, so old entries are
   stale once. The constructor takes a seed folder:

   ```cpp
   IndexCache(std::filesystem::path folder, std::filesystem::path seed, std::string projectRoot, std::string compiler, std::string libclang);
   ```

   `load` reads `folder`, then `seed` when `folder` has no entry or a stale one; `store` writes `folder` only. `hits()` counts both;
   `seedHits()` counts the seed's.

3. **The base worktree** (`src/code/basetree.h/.cpp`, new):

   ```cpp
   struct BaseTree {
       std::string revision;
       std::string label;
       std::filesystem::path root;
       // Submodules linked to the head's checkout, and those checked out at the base's commit.
       std::vector<std::string> linked;
       std::vector<std::string> checkedOut;
   };

   // Resolves `revision` (a commit, HEAD~1, or "branch" for the merge base with main), and makes or moves the worktree under `folder`.
   auto prepareBaseTree(const std::filesystem::path& folder, const std::string& revision) -> std::expected<BaseTree, std::string>;
   ```

   It runs `git rev-parse --verify <rev>^{commit}`, `git worktree add --detach` once and `git checkout --detach --force` after, then
   decision 5 for `external/` (`git ls-tree <rev> external/<name>` against `git -C external/<name> rev-parse HEAD`). Every command goes
   through `runCommand`. Logs `CodeBasePrepared`.

4. **The base's model.** `buildCodeModel` with `root` set to the base tree, the cache folder `.ngen-code/base/<variant>` and the head's as
   seed; when `--dump-targets` fails there, `rebaseBuildModel(const BuildModel& head, const std::filesystem::path& root)` (decision 4) and
   `IndexStats` records `buildModelFrom` (`base` or `head`). The base's layout is not built: nothing draws it.

5. **Lines from git** (`src/code/gitdiff.h/.cpp`, new):

   ```cpp
   struct Hunk {
       uint32_t oldStart = 0;
       uint32_t oldCount = 0;
       uint32_t newStart = 0;
       uint32_t newCount = 0;
   };

   struct FileDiff {
       std::string path;
       // The path at the base when git found a rename; else equal to path.
       std::string oldPath;
       uint32_t added = 0;
       uint32_t removed = 0;
       bool untracked = false;
       std::vector<Hunk> hunks;
   };

   auto readLineDiff(const std::string& revision) -> std::expected<std::vector<FileDiff>, std::string>;
   // The unified diff of one file, for the code pane.
   auto readFileDiff(const std::string& revision, const std::string& path) -> std::expected<std::string, std::string>;
   ```

6. **The comparison** (`src/code/codediff.h/.cpp`, new), pure over two models and the line diff, so the CLI, the RPC methods and the window
   share it:

   ```cpp
   enum class Change : uint8_t {
       None,
       Added,
       Changed,
       Removed,
   };

   struct NodeChange {
       Change change = Change::None;
       // The node in the head's model and in the base's; rootNode where it has none.
       NodeId head = rootNode;
       NodeId base = rootNode;
       uint32_t linesAdded = 0;
       uint32_t linesRemoved = 0;
       bool signature = false;
   };

   struct EdgeChange {
       Change change = Change::Added;
       EdgeKind kind = EdgeKind::Includes;
       // Ends in the head's model for an added edge, in the base's for a removed one.
       NodeId from = rootNode;
       NodeId to = rootNode;
   };

   struct CallChange {
       Change change = Change::None;
       // Step indices in the head's flow and in the base's; -1 where it has none.
       int32_t headStep = -1;
       int32_t baseStep = -1;
       bool moved = false;
   };

   struct FlowChange {
       NodeId function = rootNode;
       std::vector<CallChange> calls;
       uint32_t added = 0;
       uint32_t removed = 0;
       uint32_t moved = 0;
   };

   struct HandOffChange {
       Change change = Change::Added;
       // The program target in the head's model; the hand-off's index in its ProgramThreads, in the head's or the base's.
       NodeId program = rootNode;
       uint32_t handOff = 0;
   };

   struct NewReach {
       NodeId target = rootNode;
       NodeId file = rootNode;
       // The files of the target that include it.
       std::vector<NodeId> from;
   };

   struct ChangeSet {
       std::string revision;
       std::string label;
       std::shared_ptr<const CodeModel> base;
       std::vector<FileDiff> lines;
       // Keyed by the head's node; removed nodes are by the base's.
       std::unordered_map<NodeId, NodeChange> changed;
       std::vector<NodeChange> removed;
       std::vector<EdgeChange> edges;
       std::unordered_map<NodeId, FlowChange> flows;
       std::vector<HandOffChange> handOffs;
       // Files a target includes that none of its files included at the base, outside its own files and new ones.
       std::vector<NewReach> reaches;
   };

   auto compareModels(std::shared_ptr<const CodeModel> base, const CodeModel& head, std::vector<FileDiff> lines) -> ChangeSet;
   auto changeOf(const ChangeSet& changes, NodeId head) -> Change;
   ```

7. **`CodeProject` holds the base.** `setBase(revision)` starts steps 3–6 on the index thread, `clearBase()` drops it, `poll()` takes a
   finished `ChangeSet` as it takes a model; a reindex of the head compares again against the kept base without indexing it again.
   `changes()` returns the current one, or null.

8. **Runtime access** (`codecommands.cpp`): the record, methods and console commands under Visibility; `ngen-code diff` on the command line
   (`src/apps/code.cpp`).

9. **The canvas** (`src/code/ui/codecanvas.cpp`): with changes shown, a chip gets a stripe in its change's colour and its `+N −M`, rows and
   symbol bars of changed symbols take the colour, unchanged chips and boxes dim; an unfolded class shows its members' marks and its removed
   members as struck-out rows at their old place. A selected node draws its added edges dashed green and its removed ones dashed red. Every
   mark pairs its colour with a glyph (`+`, `~`, `−`) so nothing is read by hue alone; the colours go to `src/uistyle/` (added `#73c991`,
   changed `#e2c08d`, removed `#f2777a`).

10. **The Changes pane** (`src/code/ui/changespane.h/.cpp`, new): a pane (ADR 93) docked as a tab with the outline, with the compare
    choices, then the change by target, file and symbol with counts (*Lines*), or the graph's change (*Structure*: targets' links, files,
    includes, symbols by kind, vendored moves, new reaches). A row selects and flies like the outline's. The toolbar gets the *Changes*
    switch and the compare menu (`codewindow.cpp`, `drawToolbar`); the status line names the base.

11. **The code pane's Diff mode** (`codewindow.cpp`, `drawDrawer`): *Current* | *Diff*, per file tab, with its `+N −M`; Diff reads
    `readFileDiff` once per file and base and opens at the selected symbol's first hunk; `n`, `p` and the arrows step through hunks.

12. **The flow pane** (`src/code/ui/flowpane.cpp`): rows of a function with a `FlowChange` get their glyph; removed calls are struck-out
    rows at their base position, moved ones say where from; the column head shows `+N −M calls`; *All calls* | *Changed only*.

13. **The inspector** (`codewindow.cpp`, `drawInspector`): a *Changes* section for the selected node: its line counts per path, its changed
    symbols (a file or a class), includes added and removed, calls added and removed (a function), what uses it and whether that changed too.

14. **Documentation.** `src/code/README.md` (a "Changes" section: where the base comes from, the worktree, the seeded cache, matching, and
    where it sits in the flow: after the head's index, before the canvas draws), the runtime tables, the command line and the limits;
    `GLOSSARY.md` (*base*, *change* in ngen-code, *Changes pane*); an ADR on landing (the base indexed in its own worktree, the cache keyed
    without the root and seeded by the head's).

## Visibility

Records:
- `code.changes` (new): shown or not; the base (revision, label, how resolved), its tree (root, submodules linked and checked out), its
  build model (`base` or `head`), its index (units, from its cache, from the seed, parsed, and which units were parsed); files changed
  (path, old path, added, removed, untracked, hunks) and the text files outside the graph; counts of nodes added, changed and removed by
  kind; edges added and removed by kind; flows changed (function, calls added, removed, moved); threads and hand-offs added and removed;
  new reaches; the view (*Lines* or *Structure*).
- `code.selection`: the selected node's change (status, signature, lines added and removed, calls added and removed, edges added and
  removed by kind).
- `code.flow`: each row's change, the focused column's counts, *Changed only*.
- `code.canvas`: the panes as drawn include `changes`; the code pane's mode and hunk.

| Method | Console command | Does |
|---|---|---|
| `code.diff {base}` | `diff <rev>\|head\|last\|branch` | Compare against a base: a revision, HEAD, HEAD~1 or the merge base with main |
| `code.diff.clear` | `diff off` | Drop the base |
| `code.changes.show {show}` | `changes on\|off` | Show or hide the change marks, keeping the base |
| `code.changes.view {view}` | `changes-view lines\|structure` | The Changes pane's view |
| `code.change {name}` | — | One node's change: status, lines, hunks, edges and calls added and removed |
| `code.drawer.mode {mode}` | `drawer-mode current\|diff` | The code pane's mode |
| `code.drawer.hunk {step?, index?}` | `hunk next\|prev\|<n>` | Step through the open file's hunks |
| `code.flow.changed {only}` | `flow-changed on\|off` | *Changed only* in the flow pane |
| `code.pane {name: "changes"}` | `pane changes` | The Changes pane, as the other panes |

Command line: `ngen-code diff <base> [--json]` (the summary: files, counts by kind, flows, hand-offs, reaches) and `ngen-code diff <base>
<name> [--json]` (one node's change).

Log, category `Code`: `CodeBasePrepared` (revision, worktree made or moved, submodules linked and checked out), `CodeDiffStarted`,
`CodeDiffFinished` (base units parsed, from the seed, counts of changes), `CodeDiffFailed`.

Windows: the Changes pane, the toolbar's switch and menu, the canvas marks, the code pane's Diff mode, the flow pane's marks, the
inspector's Changes section. Gap, stated: the base's layout is not built, so nothing shows the base's graph as it was laid out.

## Verification

From this branch at 0d313da with a clean tree:

1. **Self-diff is empty.** `ngen-code diff HEAD --json`: no files, no nodes, no edges, no flows, no hand-offs changed. This proves the base
   tree, its links into `external/` and the matching agree with the head (decision 5's inference).
2. **The last commit.** `ngen-code diff 46a50eb --json`:
   - per path, `added` and `removed` equal `git diff --numstat 46a50eb` (byte-identical after sorting by path); 14 paths in the graph in 10
     file nodes, 6 text files and the `external/imgui` submodule listed outside it;
   - added functions and methods exactly `beginPane`, `buildLayout`, `dockClosedPanes`, `noteSelection`, `goBack`, `goForward`, `backNode`,
     `forwardNode`, `goTo`, `openNode`, `paneParser`; removed exactly `CodeWindow::drawSplitter`; added type `PaneDrawn`; `CodeWindow::draw`
     changed, `drawDrawer` changed with `signature`;
   - added includes exactly the 7 (`code.cpp`, `codecommands.cpp`, `codewindow.cpp` → `selectionhistory.h`; `codewindow.cpp` →
     `imgui_internal.h`; `selectionhistory.h` → `canvasstate.h`, `codeproject.h`; `selectionhistory.cpp` → `log.h`); no link edge changed;
   - `CodeWindow::draw`'s flow adds `buildLayout`, `dockClosedPanes`, `beginPane` and removes `beginSplit`, `drawSplitter`; `runWindow`'s adds
     `noteSelection`;
   - the reaches name `codeui` → `external/imgui/imgui_internal.h`.
3. **The cache.** A second `diff 46a50eb` parses 0 base units. The first `diff 46a50eb` after `rm -rf .ngen-code/base` parses only the units
   whose dependencies include a path `git diff --name-only 46a50eb` lists (the record's parsed units against that set), the rest from the seed.
4. **Branch against main.** `ngen-code diff branch --json` succeeds with `build_model: "head"`; every file of `src/code/` is added; no
   `CodeUnitFailed` for a unit both trees have.
5. **Determinism.** Two runs of item 2 are byte-identical.
6. **The window, headless** (`--script`): `diff 46a50eb`, `select CodeWindow::draw`, `drawer-mode diff`, `flow CodeWindow::draw`,
   `flow-changed on`, then `record code.changes`, `record code.selection`, `record code.flow`, `screenshot`. The records hold item 2's numbers
   for the node; the screenshot shows the Changes pane, the stripes and the Diff mode. The log has `CodeBasePrepared`, `CodeDiffFinished`
   and no warning or error.
7. **ngen-view** is not touched: it builds, and a 120-frame headless run of `three_cubes.usda` with validation exits 0.

Unverified by these: mouse and keyboard in the panes (a script cannot send them), and the look of the marks beyond the screenshot.

## Open questions

None; the decisions above are locked.

## Deferred / follow-ups

- **Side by side** in the code pane: when reading large rewrites in the unified diff proves hard.
- **Two commits neither of which is the working tree**: when reviewing others' branches without checking them out becomes a use.
- **Runtime surface added by a change** (RPC methods, console commands and records a change registers, read from the registration calls'
  string arguments; board 16's "records and commands"): when the visibility pass of a change should be checked by the tool.
- **The base's layout** (the graph as it was, side by side or animated into the head's): when the structural view leaves questions the
  marks on the head's layout cannot answer.
- **Symbol renames** (a removed and an added symbol with the same body): when renames make the change lists noisy.

## Results (2026-12-17)

Run on linux-vulkan/release from a scratch worktree at 0d313da with real submodule checkouts (`git diff --stat 46a50eb`: 21 files,
+614 −149), with the working tree's `ngen-code`.

1. **Self-diff.** `diff head --json`: no nodes, edges, flows, threads or hand-offs; the only file is `external/openusd_build`, untracked in
   the scratch tree because it is a symlink there (in a real checkout it is ignored).
2. **The last commit.** `diff 46a50eb`: each path's `added` and `removed` equal `git diff --numstat 46a50eb` (21 of 21); 14 paths in the
   graph, the 6 documents, `external/imgui` and the symlink outside it. Added: `beginPane`, `buildLayout`, `dockClosedPanes`, `noteSelection`,
   `goBack`, `goForward`, `backNode`, `forwardNode`, `goTo`, `openNode`, `paneParser`, `PaneDrawn` and its fields (and `mostKept`, a
   variable the plan did not list); removed: `CodeWindow::drawSplitter`; `drawDrawer` changed with `signature`; `CodeWindow::draw` changed.
   Includes added: 6, not 7 (below). No link changed. `CodeWindow::draw`'s flow adds `buildLayout`, `dockClosedPanes`, `beginPane`,
   `closeFlow`, removes `uistyle::endPanel` and `drawSplitter` twice, moves `drawStatus`; `runWindow`'s adds `noteSelection`.
3. **The cache.** The first run after the base's cache was new parsed 40 base units, each of which reads a path `git diff --name-only`
   lists or a file of the moved `external/imgui` (checked against each entry's dependencies); 151 came from the seed. The second run parsed
   0.
4. **Branch against main.** `diff branch --json` exits 0 with `build_model: "head"`; `code`, `codeui` and `ngen-code` are added targets, every
   `src/code/` file added; no unit failed.
5. **Determinism.** Two runs of item 2 are byte-identical.
6. **The window, headless**: the script `diff 46a50eb`, `drawer CodeWindow::draw`, `drawer-mode diff`, `flow CodeWindow::draw`,
   `flow-changed on`, records and two screenshots. `code.changes` holds item 2's counts and the base's index (40 cached, 151 from the seed, 0
   parsed: the base's cache was warm); `code.selection` has `CodeWindow::draw` changed, +48 −49, with its calls; `code.flow` has *Changed
   only* on, calls +4 −3, 1 moved; `code.canvas` has the drawer in Diff mode at hunk 3 of 7, then 4 after `hunk next`, and the Changes pane
   among the panes. The screenshots show the Changes pane (Lines, then Structure), the chips' stripes and counts with the rest dimmed, the
   unfolded class's marks, the Diff mode and the flow pane's marks. The log has `CodeBasePrepared` and `CodeDiffFinished` and no warning.
7. **ngen-view**: below, in the change's final check.

Where the code differs from the plan:
- The base's cache is `.ngen-code/base/cache/<variant>`, beside the worktree at `.ngen-code/base/tree`.
- Includes of `external/` headers are not edges (the walk keeps the project's files only), so item 2's seventh include
  (`codewindow.cpp` › `imgui_internal.h`) and the reach `codeui` › `imgui_internal.h` do not appear.
- `beginSplit` is not a removed call: it was a branch's condition, which the flow outline counts as the group's head; the branch is one of
  the two removed groups.
- `--script`'s frame clock waits while a comparison is made, so a script's commands after `diff` see the changes (not in the plan).
- The mono font has no minus sign: the Diff mode marks removed lines with a hyphen, as git does.

Changed after review (2026-12-17): the toolbar's *Compare* menu and *Changes* switch are gone; the base is chosen in the Changes pane,
which the toolbar's *Changes* button opens, and its *Marks* hides the marks. The toolbar's *View* menu became a button per pane at its right
end, and the level-of-detail buttons were removed.
