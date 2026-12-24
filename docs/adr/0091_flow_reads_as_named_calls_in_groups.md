# 91. ngen-code's flow pane shows calls by name in groups headed in words; the code stays in the code drawer

Date: 2026-12-17

## Status

Accepted

Supersedes [ADR 89](0089_code_flow_from_the_index.md) in one part: the folds (Start-up, the loop, Shut-down).

## Context

The flow pane ([ADR 90](0090_flow_pane_columns_per_call_level.md)) showed each step as code: the call as written with its arguments, loops
and branches by their heads (`if (…)`, `while (!frame.quit)`), the comments with their `//`. A function with a loop was split into folds:
Start-up, the loop and Shut-down for a program's `main`, and Before the loop, the loop and After the loop for any other function. In use,
the code looked out of place in the pane, because the code drawer is where code is read. `main`'s folds read as a special case, not as
the same look every function has. The calls made in a condition (`scene.purposeShown(…)`, `viewcvars::purposeGuide.get()`) were rows of
their own and crowded the calls that do the work.

## Decision

Decided by Henrik on 2026-12-17, from the options presented:

- **Calls by name.** A row is the callee's name, with its class or namespace and its library dimmed, the threads it hands work to, and
  `virtual` or `+N` when the call can land in more than one place. The code of the call stays in the code drawer.
- **Groups headed in words.** Loops, branches, elses, comment-led blocks and lambdas are all one kind of group, which a click opens and
  closes. A group is headed by its comment's first sentence, or the part before the comment's first colon. A group with no comment gets
  a heading in words: Repeats, Sometimes, Otherwise, Given to `<function>`. The comments are the authors' names for these blocks, so
  they head them, as prose without `//`.
- **One list for every function, `main` included.** There are no folds. The main loop is a group like any other. When a function has
  a main loop, the top-level groups it is not in start closed, and the pane opens scrolled to the loop. The calls are numbered from 1
  through the whole function.
- **Calls in a head belong to the head.** The index marks calls made in a loop's or branch's head (the condition, a `for`'s init and
  increment, a range-`for`'s range). They decide the group rather than being rows of it, and they show on the group's hover.

Rejected:
- Headings from the comment only on hover (the comment names the block better than "Sometimes").
- A flat list with a mark beside each call in a loop or branch (it loses the sections the authors wrote).
- Folds with the same names for every function (still a split that one function in a hundred needs).
- Calls in conditions kept as rows (they crowd out the work).

## Consequences

- Easier: every column reads the same way. A function reads by the authors' own section names, and `main` opens on its loop.
- Easier: the pane is shorter where conditions read configuration (`sendSceneInputs` went from 41 rows of code to 28 calls in 11 groups).
- Harder: the code of a call (its arguments, its object) is a click away in the code drawer, not in the pane.
- Harder: `step <n>` counts through the whole function, not within a fold, so earlier numbers changed (`main`'s `sendSceneInputs`
  went from 8 to 65). The `code.flow` record has `groups` in place of `folds`.
- Harder: the index walk changed, and the cache version is 5, so the first start after the change parses every unit.
- Harder: calls in a call's arguments (`viewcvars::purposeGuide.get()` passed to `setPurposeShown`) are still rows of their own.

## Verification

- Sources: `src/code/README.md` ("Flow and threads"), `GLOSSARY.md` ("Flow outline").
- Code:
  - Index: `src/code/clangindex.h` (`FlowItem::condition`), `src/code/clangindex.cpp` (`Scope::inCondition`, set for a loop's or branch's
    head in `visitFlowNode`), `src/code/indexcache.cpp` (`cacheVersion` 5).
  - Outline: `src/code/codeflow.h` (`FlowRow`, `FlowOutline`, `outlineOf`), `src/code/codeflow.cpp` (`OutlineBuilder`, `firstSentence`).
  - Pane: `src/code/ui/flowpane.cpp` (`FlowPane::drawGroup`, `drawCall`); `src/code/canvasstate.h` (`FlowColumn::closed`).
  - Runtime access: `src/code/codecommands.cpp` (`groupsJson`; `code.flow.group` and the `group` console command; `printFlow`).
