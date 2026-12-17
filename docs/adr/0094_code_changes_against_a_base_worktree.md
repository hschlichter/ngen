# 94. ngen-code compares the working tree with a base commit indexed in its own worktree, through a cache seeded by the working tree's

Date: 2026-12-17

## Status

Accepted

## Context

ngen-code showed the code as it is on disk. Reading a change, a commit or a branch, meant reading `git diff`: lines, with nothing of what
the change did to the structure the canvas shows (a new include, a call moved, a class's member removed, a thread handing work to another).
The graph of another commit could not be made: libclang resolved the build's project-relative arguments against the process's own working
directory, and the index cache's key held the project root, so a second tree missed every entry and a cold index takes about 30 s. The
base most wanted, this branch against `main`, has no `--dump-targets` to describe its own targets. `external/` holds 9 submodules and an
untracked 360 MB `openusd_build` that a `git worktree add` does not bring.

Builds on [ADR 89](0089_code_flow_from_the_index.md) (the flow is in the index and its cache), [ADR 92](0092_a_class_stands_for_its_members.md)
(a class stands for its members) and [ADR 93](0093_code_panes_dock_on_imgui_docking_branch.md) (the panes dock).

## Decision

Decided with Henrik on 2026-12-17, from the mockups (boards 14 to 17 of the design canvas) and the plan's decisions, with the
recommendations taken.

- **The head is the model on screen; the base is one commit**: HEAD, HEAD~1, the merge base with `main`, or any revision. The canvas and
  the code always show the code on disk, and a change is read against it.
- **The base is indexed whole, with the same pipeline, in a git worktree** at `.ngen-code/base/tree`, detached and moved with
  `git checkout --detach --force`; libclang gets `-working-directory` set to the tree's root. Exact for `build.cpp` changes, added and
  deleted files, removed symbols and removed edges.
- **The index cache's key drops the project root, and the base's cache is seeded by the working tree's.** The arguments and dependencies are
  project-relative and hashed in the tree being indexed, so a unit that reads the same files in both trees comes from the working tree's
  entry. The base's first index parses only the units that read a changed file.
- **The base's targets are its own `--dump-targets`**, run with the working tree's `ngen-build` in the base's tree; when that fails, the
  working tree's targets, kept to the sources the base has. `code.changes` says which.
- **`external/` in the base's tree**: a submodule at the working tree's commit and the untracked folders are symlinks to the working tree's;
  a submodule at another commit is a worktree of its own repository at the base's commit.
- **Nodes match by what names them across commits** (targets and groups by name, files by full name with git's renames, symbols by USR
  and owner); a symbol changed when its lines meet one of git's hunks on its side; a class, file and target changed when a member did.
  Lines and hunks are git's. A flow's calls align by callee, and a removed and an added call to the same callee are one that moved.
- **Only the head's layout is drawn**; what only the base had shows where it has a place: struck-out members in an unfolded class, removed
  calls in the flow pane, removed edges dashed between nodes that still exist, removed files and targets in the Changes pane.

Rejected:

- Any two commits, neither the working tree: a second extra model, and a canvas that is not the code on disk.
- The base's changed files fed to libclang as unsaved files over the working tree's units: no worktree, but blind to `build.cpp` changes,
  and added and deleted files need special cases.
- Lines only, mapped onto the working tree's symbols: no removed symbols, no removed edges, no flow changes.
- A base cache without a seed (a cold 30 s parse for each new base) and one folder shared by both trees (entries are per source: each
  switch parses again).
- A worktree for every submodule: about 450 MB checked out once, and `openusd_build` would still need a link.
- Ghost chips for removed files in the layout: the layout would change with the base.

## Consequences

- Easier: any change reads as structure first: what it added, changed and removed, on the canvas, in the flow pane and the inspector, with
  the lines one click away in the drawer's Diff mode. Agents get the same through `code.changes`, `code.change` and `ngen-code diff`.
- Easier: comparing with a nearby commit costs the units that read a changed file; a new head is compared with the kept base without
  indexing it again.
- Harder: a second tree on disk under `.ngen-code/base/`, and submodule worktrees registered in the submodules' repositories. git refuses
  to check out over a symlinked submodule, so the links are removed before each checkout and made again. The build's globs do not follow
  the symlinked folders, so those folders' sources are taken from the working tree's build.
- Harder: the first comparison after the base's tree moved runs `ngen-build` there to build its project graph (about 10 s). The cache's
  format version went up, so every entry was parsed once again.
- Accepted: a renamed symbol is one removed and one added; includes of `external/` headers are not edges, so a target newly including one
  is not a new reach.

## Verification

- `src/code/basetree.*` (`resolveBase`, `prepareBaseTree`), `src/code/gitdiff.*` (`readLineDiff`, `readFileDiff`, `parseGitDiff`),
  `src/code/codediff.*` (`compareModels`, `ChangeSet`), `src/code/diffjson.*`; `src/code/codeproject.*` (`buildChangeSet`, `BaseCache`,
  `CodeProject::setBase`, `changes`, `diffPending`); `src/code/indexcache.*` (`keyOf` without the root, the seed, `cacheVersion` 6);
  `src/code/clangindex.cpp` (`-working-directory`); `src/code/buildimport.*` (`importBuild` with a root, `rebaseBuildModel`).
- The window: `src/code/ui/changespane.*`, `src/code/ui/changemarks.*`, the canvas's marks (`codecanvas.cpp`), the drawer's Diff mode and
  the inspector's CHANGE section (`codewindow.cpp`), the flow pane's marks (`flowpane.cpp`); `uistyle::addedColor`, `changedColor`,
  `removedColor`.
- Runtime: the `code.changes` record; `code.diff`, `code.diff.clear`, `code.changes.show`, `code.changes.view`, `code.change`,
  `code.drawer.mode`, `code.drawer.hunk`, `code.flow.changed` (`src/code/codecommands.cpp`); `ngen-code diff` (`src/apps/code.cpp`).
- Checked from a clean worktree at 0d313da: `diff head` is empty; `diff 46a50eb` gives git's `--numstat` per file, `drawDrawer` as a
  signature change, `drawSplitter` removed, the 6 includes of `selectionhistory`; two runs are byte-identical; the base's 40 parsed units
  each read a changed file, the other 151 come from the seed; `diff branch` uses the working tree's targets.
- Differs from the plan: the base's cache is `.ngen-code/base/cache/<variant>` (not `.ngen-code/base/<variant>`); includes of `external/`
  headers are not edges, so the plan's seventh include (`codewindow.cpp` › `imgui_internal.h`) and its new reach do not appear; removed
  calls in `CodeWindow::draw` are `uistyle::endPanel` and `drawSplitter` twice, not `beginSplit`: it was a branch's condition, which the flow
  outline counts as its group's head, not as a call, so it goes with one of the two removed groups.
