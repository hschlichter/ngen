# 119. ngen-code: a treemap pane whose tiles hold the source, sized so that all of it reads at one zoom

Date: 2026-12-29

## Status

Accepted

## Context

`ngen-code`'s canvas shows structure: targets, files, symbols and their edges. It does not show how much code there is where, and the source
itself is in another pane ([ADR 93](0093_code_panes_dock_on_imgui_docking_branch.md)). Henrik asked to experiment with a treemap as WinDirStat has,
with one difference: zooming in ends at the source.

A treemap's rectangles have any size and shape, and source is a long, narrow strip. The two fit when a tile's area follows its line count and its
text flows in columns: then the text has nearly the same size in every tile. A simulation on `src/` before the plan showed that 97 % of the
lines come within 20 % of the median size or above it.

## Decision

Decided with Henrik on 2026-12-29, from the options in the plan.

- **A tile is a file, its symbols bands over their lines.** A file is the graph's: one stem, header first. The code stays in file order.
- **Tiles are grouped by target**, the graph's own hierarchy, so a tile, a band and a group are nodes that every pane knows.
- **It is a pane with its own camera**, as a tab beside the canvas, and shares the selection.
- **It flies to a selection made elsewhere.** The canvas keeps its rule: its camera does not follow.
- **120 characters per column, longer lines clipped.** A row is a line, so the layout needs only line counts. The code pane shows a line whole.
- **The model keeps the source text** as it was indexed, so the text and the symbols' lines agree.

Rejected:

- A tile per symbol: a file is cut into pieces, and the lines outside symbols have no place.
- Grouping by folder: a second hierarchy, whose groups are not nodes.
- A mode of the canvas: the graph and the map would never be seen together, and seeing both is most of the value.
- Wrapping long lines: a row would no longer be a line.

## Consequences

- Easier: where the code is shows at a glance, and reading it is a zoom away. Selecting on the graph shows the source beside it.
- Harder: two cameras to keep in mind. A file of a few lines has smaller text than the rest. Empty space at group headings and column ends shows at
  reading zoom.
- The map has the graph's limits: no shaders, no `build.cpp`, and not `src/build/`, which no target compiles.
- The model holds the source, 9 MB with the vendored files.

## Verification

- [Plan](../plan_code_treemap.md). `src/code/treemaplayout.*` (`layoutTreemap`, `fitText`, `pointAt`, `rowsOf`), `src/code/sourcetext.*`,
  `src/code/treemapstate.h`, `src/code/ui/codetreemap.*`; `keepTreemapPlace` in `src/code/canvasremap.*`; the `code.treemap` record and
  `code.treemap.*` methods in `src/code/codecommands.cpp`.
- Differs from the plan: the world is 4:3, not 16:9, which wasted more of a docked pane. A third party's file that a project target compiles
  (`imgui_freetype.cpp` in `uistyle`) counts as vendored here.
