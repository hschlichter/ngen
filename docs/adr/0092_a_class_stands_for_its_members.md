# 92. ngen-code: a selected class stands for its members, unfolds them on the canvas, and opens in its header and its source

Date: 2026-12-17

## Status

Accepted

## Context

Selecting `GeometryPass` on the canvas looked incomplete. The class drew 18 references out and 7 in, the uses written in its declaration,
while its method `addPass` alone uses 87 symbols; `addPass` itself had no row, because the canvas draws a file's types and free functions,
not their members; and the code drawer opened the header, since a class's definition is its declaration and a file opened at its first path.
The data was in the graph: members are children of their class, with their own edges and definitions. The views did not reach it.

## Decision

Decided with Henrik on 2026-12-17, from three fixes proposed after the `GeometryPass` question.

- **A class stands for its members.** Selecting a symbol with members draws its references and every member's, to and from the files they
  are in; edges between its own members are left out (`edgesWithMembers`). The inspector's USES and USED BY list them the same way, each
  with the members it goes through ("via addPass"). A class is read as a unit; a member is still selected on its own.
- **Members unfold on the canvas.** At Symbols, the selected class's members unfold under its row, in declaration order, at most 40 and then
  "+N more members"; they stay unfolded while one of them is selected. A click selects a member, a double click opens its code and its
  flow. A class under its chip's "+N more" unfolds with its own row first. The layout is unchanged: the rows are drawn over the chips below,
  as the flow layer draws its unfolded rows.
- **The drawer has a tab per file** (`codeFilesOf`): a file's header and source; a symbol's definition, its declaration when elsewhere, and
  the files its members are defined in, each at the first member there. A class opens at its header with its source a tab away.

Rejected:

- Members in the layout, every class growing a row per method: chips would be several times taller and the canvas's level of detail would
  no longer read at a glance; one class at a time, on demand, keeps it.
- Unfolding at deep zoom without a selection: every class on screen would cover the chips below it.
- Opening a class's source instead of its header: a class with methods in several files has no single source, and the header is where it is
  declared; tabs show both.

## Consequences

- Easier: a class's selection shows what the class touches, a method is a click away on the canvas, and a file's or class's source is a
  tab away in the drawer.
- Harder: the class's rolled-up counts differ from its own (`code.selection` carries both, `edges` and `with_members`); a reader must know
  which one a view shows. The unfolded rows cover the chips under the class until the selection moves.

## Verification

- `src/code/codegraph.*`: `withMembers`, `edgesWithMembers`, `codeFilesOf`.
- `src/code/ui/codecanvas.*`: `MemberPanel`, `updateMemberPanel`, `memberAt`; the symbol's edges from `edgesWithMembers` when it has
  children.
- `src/code/ui/codewindow.cpp`: the inspector's rolled-up USES and USED BY; the drawer's file tabs, through `drawerCodeFile`.
- `src/code/canvasstate.h`: `drawerFile`, `showCode`, `unfoldedClass`, `unfoldedMembers`.
- `src/code/codecommands.cpp`: `code.edges {members}`, `code.drawer.open {file}`, `code.drawer.file` (`drawer-file`), the `code.canvas`
  record's `drawer_file`, `drawer_files` and `unfolded`, and `code.selection`'s `with_members` and `code_files`.
- Checked on `GeometryPass`: 129 references out from 16 files with its members against its own 18, 5 in; 11 members unfolded; the drawer's
  tabs `geometrypass.h` and `geometrypass.cpp`, `addPass` opening at `geometrypass.cpp:92`.
