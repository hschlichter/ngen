# Code treemap: the source itself as a map you zoom into

**Status. Landed.** Decisions 1–5 locked 2026-12-29, each as recommended. Verification 1–8 passed on 2026-12-30; 9 is by hand. Results and where the
code differs from this plan are at the end.

`ngen-code` gets a second view of the code: a treemap, as WinDirStat draws a disk, in a pane of its own. A file's area follows its line count, and
the file's source text fills its tile. Zoomed out, the pane shows where the code is. Zoomed in, it shows the code, with no switch to another view.

This is an experiment. It is worth keeping if reading and finding code by place on the map turns out to be useful beside the graph.

## Current state

- **The graph shows structure, not size or text.** A symbol's bar grows with the log of its lines, and a chip shows at most ten bars
  (`LayoutRules::maxBars`, `src/code/codelayout.h`). The source is only in the code pane.
- **The canvas is reusable.** `uiwidgets::Canvas` and `CanvasCamera` have zoom about the mouse, pan, flights and the minimap, and hold no tool code
  ([src/uiwidgets/README.md](../src/uiwidgets/README.md)).
- **The model has the lines but not the text.** `mergeModel` reads every file to count its lines and drops what it read (`countLines`,
  `src/code/codeproject.cpp`). A symbol has its path and line range (`Node::definition`).
- **Text can be drawn at any size.** Dear ImGui is 1.92.7 and SDL's renderer backend updates the font atlas while running. `ImFont::GetFontBaked`
  rounds to whole pixel sizes, so a continuous zoom rasterizes one set of glyphs per whole size.
- **The colouring is private to the code pane.** `drawCodeLine` and `isKeyword` are in `src/code/ui/codewindow.cpp`, and draw at ImGui's cursor.

### What a simulation showed

A squarified treemap of `src/` (547 files, 125,000 lines, 5.3 MB), one tile per stem, grouped by folder as a stand-in for targets, at 1600×900:

| Characters per column | Median text size at fit | Lines in files at least 80 % of that size | Median share of a tile its text fills | Zoom to 12 px |
|---|---|---|---|---|
| 100 | 0.34 px | 97 % | 81 % | 35× |
| **120** | 0.31 px | 97 % | 81 % | 39× |
| 160 | 0.27 px | 96 % | 76 % | 45× |

- Area by line count gives nearly every file the same text size, so the whole map becomes readable at one zoom.
- 95 % of the lines are at most 117 characters long. At 120 characters per column, about 5 % are clipped.
- With a header and its source as two tiles, the median fill at 120 is 74 %. One tile per stem is better, and is what the graph calls a file.

## Scope

In:
- A *Treemap* pane: targets and header groups, the files in them as tiles, the source text in the tiles.
- Three levels of detail by the size of the text on screen: Tiles, Lines, Text.
- The selection shared with every other pane, and flights to a node's lines.
- Vendored targets hidden by default, shown by a switch.
- The record, methods, console commands and command line under Visibility.

Out:
- Editing. `ngen-code` reads and shows code.
- Lines for references, includes and Follow, the threads overlay and change marks on the treemap (Deferred).
- Area or colour by anything but lines and symbol kind (Deferred).
- Files the graph does not have: shaders, `build.cpp`, `pack.cpp`, scenes, documentation.

## Decisions

### 1. What a tile is

- **A. A file, its symbols as bands over their lines** (chosen). The code stays in file order. Comments and includes keep their place.
- **B. A symbol.** Large functions stand out more, but a file is cut into pieces, and lines outside symbols need a tile of their own.

**Locked: A** (2026-12-29). A file is the graph's: one stem. Its paths follow each other in the tile, header first, each under a heading row.

### 2. How tiles are grouped

- **A. By target, then file** (chosen). It is the graph's own hierarchy, so a tile, a band and a group are nodes that the other panes know.
- **B. By folder.** It is closer to WinDirStat, but it is a second hierarchy beside the graph's, with groups that are not nodes.

**Locked: A** (2026-12-29).

### 3. Where it lives

- **A. A pane, as a tab beside Canvas** (chosen). The two dock side by side, and a selection in one shows in the other.
- **B. A mode of the Canvas pane.** One view less to keep, but the graph and the map are never seen together.

**Locked: A** (2026-12-29). The treemap has its own camera.

### 4. Whether the treemap follows a selection made elsewhere

- **A. It flies to the selection when another pane or a command made it.** Click a class in the graph, and the map beside it shows its code. A
  selection made in the treemap moves nothing.
- **B. It only marks the selection.** This is the rule for the canvas today: `followSelection` does not move the camera.

**Locked: A** (2026-12-29), because showing the code of what you click is most of the value of having the two side by side. The canvas keeps its
rule.

### 5. What the text's size and clipping follow

- **A. 120 characters per column; a longer line is clipped at its column's edge.** The code pane shows the whole line.
- **B. Wrap long lines.** Nothing is lost, but a row is no longer a line, and the layout then needs the text and not only the line counts.

**Locked: A** (2026-12-29). The width is one number in the layout's rules, so it is cheap to change after seeing it.

## Steps

### 1. Keep the source text in the model

`src/code/sourcetext.h`, `.cpp` in the `code` library, no ImGui:

```cpp
// One file's text as it was when it was indexed, and where each line starts in it.
struct SourceText {
    std::string text;
    std::vector<uint32_t> lineStarts;

    auto lineCount() const -> uint32_t;
    // A line from 1, without its line break; empty past the end.
    auto line(uint32_t number) const -> std::string_view;
};
```

`CodeModel` gets `std::unordered_map<std::string, SourceText> sources`, by project-relative path. `mergeModel` fills it from the read that
`countLines` does now. A base's model (`IndexOptions::layout` false) keeps only the counts. Expected cost: about 6 MB, plus the vendored files.

### 2. The layout

`src/code/treemaplayout.h`, `.cpp` in the `code` library: plain data, deterministic, made on the index thread after `layoutGraph`.

```cpp
struct TreemapRules {
    // The world's shape. Its size follows from the lines, so that text is about fontSize world units tall in every tile.
    float aspect = 16.0f / 9.0f;
    uint32_t columnChars = 120;
    float fontSize = 15.0f;
    float charWidth = 9.0f;
    float lineHeight = 18.0f;
    bool vendored = false;
};

// A file: a rectangle its rows fill in columns, top to bottom, then left to right.
struct TreemapTile {
    NodeId file = 0;
    NodeId owner = 0;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    // The largest scale of the rules' text at which every row fits, and the columns and rows per column it gives.
    float textScale = 1.0f;
    uint32_t columns = 1;
    uint32_t rowsPerColumn = 1;
    // Rows: for each of the file's paths, its heading, then its lines.
    uint32_t rows = 0;
    std::vector<TreemapPath> paths;
    // The symbols defined in the file, by first row, an outer one before those inside it.
    std::vector<TreemapBand> bands;
};

auto layoutTreemap(const CodeGraph& graph, const std::unordered_map<std::string, SourceText>& sources, const TreemapRules& rules) -> TreemapLayout;
// The rows a node covers in its tile, and the rectangles they are in: one per column they touch.
auto placeOf(const CodeGraph& graph, const TreemapLayout& layout, NodeId node) -> std::optional<TreemapPlace>;
// The innermost node at a world point: a symbol, a file, a target, or the root.
auto nodeAt(const TreemapLayout& layout, float x, float y) -> NodeId;
```

- **Squarified** at both levels, groups in the world and files in their group. The order is by lines, largest first, ties broken by name.
- **A group has a heading strip**, sized so that its name reads when the whole map is in view.
- **A band is found by path, not by parent.** A method defined in a `.cpp` is a child of its class, whose own lines are in the header. A band
  is therefore made from each symbol whose `definition.path` is one of the tile's paths.
- **Two layouts are kept** in `CodeModel`, without and with the vendored targets, so the switch does not lay out again.
- `charWidth` and `lineHeight` are Cousine's at 15 px, because the library has no font. The pane compares them with the font it draws with, once,
  and logs a warning if they differ.

### 3. The colouring, shared

`src/code/ui/codeline.h`, `.cpp`: `drawCodeLine` and `isKeyword` move out of `codewindow.cpp`. The new signature takes a draw list, a font, a size, a
position and a clip rectangle. The code pane calls it and looks the same as before.

### 4. The pane

`src/code/ui/codetreemap.h`, `.cpp` in the `codeui` library: `CodeTreemap`, a `uiwidgets::Canvas` that draws the layout. Its state is
`TreemapState` in `src/code/treemapstate.h`, a member of `CanvasState`: the camera, the requests, the vendored switch and what was last drawn.

Each tile takes its detail from the height of its text's rows on screen:

| Detail | Row height | A tile shows |
|---|---|---|
| Tiles | below 2 px | its name where it fits, and its symbols as bands in their kind's colour; bands under a pixel tall are left out |
| Lines | 2 to 9 px | each line as a bar from its indent to its end, over a faint band |
| Text | 9 px and above | the source, coloured as in the code pane, over a faint band, with line numbers in the gutter |

- Only rows on screen are drawn. The number of rows drawn therefore has a bound from the viewport, not from the code.
- A breadcrumb, top left, names the target, the file and the innermost symbol at the middle of the view.
- A hover names the node and its lines. The selection is outlined, and its band is brighter.

| Input | Does |
|---|---|
| Wheel, right-button drag, minimap | As on the canvas |
| Click | Selects the innermost node: a symbol, else its file, else its target |
| Double click | A target or a file: frames it. A symbol: flies to its first line at a size that reads |
| F, C, Escape | As on the canvas: fit, open the selection's code, clear the selection |

`CodeWindow::declarePanes` declares *Treemap* at `PaneDock::Centre`, closed at the start, coming to the front when it opens. A new model maps its
nodes in `remapCanvas`, as it does the canvas's.

### 5. Commands

In `src/code/codecommands.*`: the record, methods and console commands under Visibility, and the `treemap` query for the command line.

### 6. Documentation

- `src/code/README.md`: a *The treemap* section with a screenshot, the record, the methods, the log event and the limits.
- `GLOSSARY.md`: **Treemap tile**, **Band** and **Text column**, and the treemap's levels under **Detail**. *Tile* is also a cell of the test world, and
  a *column* is also one call level in the flow pane.
- `docs/adr/`: a record for the decisions when the plan lands.

## Visibility

- **Window.** The *Treemap* pane in `ngen-code`, with its button at the toolbar's right end and a *Vendored* switch.
- **Record** `code.treemap`: whether the pane is open; centre, zoom, viewport; tiles, bands, lines drawn as bars and lines drawn as text in the last
  frame; tiles drawn at each detail; the node at the middle of the view, its path and line; the vendored switch; the layout's groups, tiles and
  rows, and its median text scale; draw time.
- **Record** `code.index` gets the treemap's layout time and the bytes of source kept.
- **Overlays**, added after the plan landed: the picker and legend in the pane, record `code.overlay`, method `code.treemap.overlay`, console command
  `treemap-overlay`, and `ngen-code overlay`. `src/code/README.md` ("Overlays") has them.

| Method | Console command | Does |
|---|---|---|
| `code.treemap.set {x?, y?, zoom?}` | `treemap-look x,y,zoom` | Sets the view's centre and zoom |
| `code.treemap.frame {name?, line?}` | `treemap-frame [name]` | Frames a target or a file, flies to a symbol or a file's line; no name fits everything |
| `code.treemap.at {x, y}` | — | The node, path and line at a world point |
| `code.treemap.vendored {show}` | `treemap-vendored on\|off` | The vendored switch |
| `code.treemap.layout` | — | The groups and tiles with their rectangles, columns and text scale |

- `app.pane` (`pane treemap [open|close]`) opens and closes the pane, as it does the others.
- **Command line.** `ngen-code treemap [--json]` prints the layout, as `ngen-code layout` prints the graph's.
- **Log.** `CodeTreemapFinished` (category `Code`): groups, tiles, rows, median text scale, time.
- **Where it sits.** Beside `layoutGraph` on the index thread, then a pane beside the canvas. The README's pipeline drawing gets it.

## Verification

Headless, with `SDL_VIDEODRIVER=offscreen ./ngen-cli code --script=…`, records written by the script, and the log read for warnings and errors.

1. `ngen-code treemap --json` run twice is byte-identical.
2. In that output, no two tiles overlap, each tile is inside its group, and each tile's `columns × rowsPerColumn` is at least its `rows`.
3. Its tiles are exactly the graph's files that have lines and are not vendored. Each tile's rows equal its lines plus one per path.
4. At least 90 % of the lines are in tiles whose text scale is at least 80 % of the median. The simulation gave 97 % by folder.
5. After `treemap-frame FrameGraph::compile`, `code.treemap` has that symbol at the middle of the view, and the screenshot shows its source as
   text. `code.treemap.at` for that point gives a line inside `code.node`'s range for it.
6. Screenshots at the three details show bands, line bars and text.
7. In a release build at 1600×900, the pane's draw time is under 4 ms at each detail.
8. The code pane's screenshot is the same before and after step 3.
9. By hand: zooming from the whole map to one function feels continuous, with the pane beside the canvas and the canvas's clicks moving the map.

## Deferred / follow-ups

- **Change marks.** Landed on 2026-12-30, after the plan (below).
- **Other measures.** Landed on 2026-12-30 as overlays: length, branching, types, usage, churn. Next: the profiler's times from a running view, threads
  and locks, line age, struct size and padding.
- **References on the map.** Landed with them, as the Relations overlay.
- **Other files.** Shaders, `build.cpp`, documentation. When the graph gets them as nodes.
- **libclang's tokens for colour.** When keyword colouring is not enough, for the code pane too.

## Results

Built on 2026-12-30. Numbers are from `linux-vulkan/release` on this tree: 66 groups, 314 tiles, 112,891 rows.

| Check | Result |
|---|---|
| 1. `treemap --json` twice | byte-identical |
| 2. Tiles inside their groups, no overlaps, every row fits | no exceptions, with and without vendored targets |
| 3. Tiles and rows against the graph and the files on disk | equal; the 46 files without a tile are all under `external/` |
| 4. Lines at 80 % of the median text size or above | 96.5 % |
| 5. `treemap-frame FrameGraph::compile` | the middle of the view is `framegraph.cpp:235`, in `FrameGraph::compile` |
| 6. Screenshots of the three details | bands, line bars, text |
| 7. Draw time at 1584 × 865, eleven zooms | 0.02 to 0.19 ms |
| 8. The code pane before and after step 3 | no pixel differs |
| 9. The feel of the zoom, clicks on the canvas moving the map | by hand; a selection by command moves it |

The debug build ran the same scripts without an assertion, after one it found was fixed (a file's name a pixel or two too wide for its tile).

Differences from the plan:

- The world is 4:3, not 16:9: a docked pane is nearer to square.
- The font advances 8 pixels at size 15, and whole pixels at every size, so the text could not simply be scaled. The pane places each character
  on the grid at the sizes where the advance does not match (`GridText`). It does this at every size, so there is no warning to log.
- A third party's file in a project target (`imgui_freetype.cpp` in `uistyle`) counts as vendored on the map.
- The view stays on its line when the map is laid out anew (`keepTreemapPlace`). The plan did not have it.
- `MinimapDesc::shown` is new in the widgets: no minimap while the whole map is in view.
- The open question about `src/build/ir/xxhash.h` fell away. No target compiles `src/build/`, so the graph, and the map with it, does not have it.

Changed after the first version was used, on 2026-12-30:

- **The code shows earlier.** Line bars start at rows of 0.7 pixels (they started at 2) and text at 5 (it started at 9). From 2 pixels a line is a
  bar per word.
- **The headings are tight.** The strip is 54 units high, not 900, and the gap around a tile 12, not 24. Zoomed out, a group's name is drawn over its
  corner.
- **Changes against a base are marked** (`treemapchanges.*`): the changed lines, the counts, the untouched dimmed.
