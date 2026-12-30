# Widgets

`uiwidgets` holds the widgets a tool draws with: a canvas the mouse zooms and drags, a text view whose rows the mouse selects, and icon
buttons. Each draws
with Dear ImGui into the window a tool is in, so ngen-view's windows can use them as well as the tools in the
[app shell](../appshell/README.md). `ngen-code` draws its graph and its treemap on canvases and its code pane in the text view.

## Rules

- **Dear ImGui only.** No SDL, no RPC, no tool code. The look comes from [`src/uistyle`](../uistyle/README.md).
- **A widget's state is a plain struct without ImGui**, in a header of its own: `CanvasCamera` and `TextSelection`. A tool keeps it in its
  state, so the tool's commands read and change it without a window (`ngen-code`'s `code` library includes these headers and no ImGui). The
  widget's drawing part is a class beside it, kept by the tool's window.
- **A widget owns no content.** The canvas takes the input and draws what every canvas shares; the tool draws its world into the canvas's draw
  list. The text view draws the rows' backgrounds and selection; the tool draws each row and makes what is copied.

## Canvas

`Canvas` is a world drawn in screen pixels through a `CanvasView` (world to screen and back, for one frame). The mouse moves the view: the
wheel zooms about the mouse, the right button drags, a left press on the minimap moves the view while held. A left click selects, a double click
opens; the tool says what is under the mouse. `CanvasCamera` keeps the centre and the zoom, a flight under way and a pan a command asked for.

**Lines** are the curves a tool wants a hover and a click on: `CanvasLine`, a cubic Bézier on screen with its near end, the box the near end is
in, its far end, colour and label. The line within the tolerance of the mouse, not over either end, is drawn brighter with its far end outlined;
a tool's command can hold one highlighted instead. A click on it comes back as its index, and the tool opens what the index stands for
(`ngen-code` keeps a `DrawnEdge` beside each). Where a line leaves its near end's box, its label names the far end; the hovered line's tip says
what a click does.

**Labels stay off each other.** `LabelPlacer` keeps the rectangles a frame has drawn labels and corner panels in. The tool covers its corner
panels first, then places its own labels and the lines' labels in the order it wants; a label that would cover another is moved along its line
or left out.

One frame, in order:

| Call | What it does |
|---|---|
| `begin(id, size, background)` | an invisible button over the area, clipped to it and filled |
| the tool's requests | the tool moves the camera: `fitRect`, `frameRect`, `flyTo`, then `stepFlight`, and `takePan` when nothing else moves it |
| `input(camera, MinimapDesc)` | the mouse moves the camera; returns the view, a click (or the line clicked), a double click, the mouse in world units, and whether the keys are the canvas's (not while a popup is open, nor in the frame its Escape closes it) |
| `clearLines`, then the tool draws | the tool draws its world into `drawList()` and calls `addLine` for each line it wants hoverable |
| `hoverLines(tolerance, held)` | finds and highlights the hovered line |
| the tool's overlays and `placeLineLabels(placer)` | the lines' labels, among the tool's own labels |
| `drawLineTip(title, action)` | the hovered line's tip |
| `drawMinimap(items, viewColor)`, `end()` | the minimap's rectangles and the view's frame, bottom right; nothing when `MinimapDesc::shown` is false |

## Text view

`TextView` is a scrolling child window of rows in the monospace font, each one line high with no spacing between them, so the rows drawn match
the height the clipper is given. A drag or a Shift-click selects rows, Escape clears them, Ctrl+C or a right click's menu asks for a copy. A
drag past the view's top or bottom scrolls a line a frame. `TextSelection` keeps the first and last row (from 1; 0 is none), the anchor, and a
key naming what the rows are: a new key clears the selection.

One frame: `begin(id, size)`, `scrollToRow` when the tool moves the view, `rows(count, selection, background, foreground)` (the selection's fill
between the two), `select(selection, key, menu)`, which returns the `CopyRequest`, then `end()`. A tool whose rows have no location names the
right click's two copies itself (`CopyMenu`: the editor's Console copies the lines as shown, or the events as JSON). `drawSelectionBar` draws the count of rows selected and
a Copy button for the tool's toolbar.

## Icons

`Icon` names an icon drawn as lines and shapes into the draw list, in the text colour, at any size, so no font or image file holds it:
`Windows` (two windows), `Overlays` (three stacked layers), `ViewMode` (a sphere half in shadow), `Reconnect` (a circular arrow), `Disconnect` (a plug pulled from its socket), and the
gizmo tools': `Select` (a mouse pointer), `Move` (arrows to the four sides), `Rotate` (an orbit round an upright axis) and `Scale` (a small
box in a large one, an arrow between their corners). A prim's kind: `Xform` (three axes), `Scope` (a folder), `Prim` (a hollow diamond, no
type), `Mesh` (a cube), `Subset` (a square a quarter filled), `Instancer` (four small squares), `Material` (a sphere), `Shader` (a node),
`Light` (a sun), `Camera` (a film camera), `Lod` (three bars, each shorter). States and actions: `Eye`, `EyeClosed`, `Payload` (a box with an
arrow into it) and `Revert` (a curved arrow back). Layers and their changes: `Layer` (a sheet with a folded corner), `EditsLayer` (a sheet
with a pencil), `Save` (a floppy disk), `Target` (a ring round a dot) and `Stale` (a chain link broken in two). A log's list: `Follow` (an arrow down onto a line), `Clear` (a
circle with a line across it), `Details` (a window with a panel along its bottom) and `Close` (a cross).
`drawIcon` draws one in a square; `iconButton(id, icon, tooltip, on)` is a square button the frame's height with the icon in it, drawn pressed
when `on`; `icon(icon, colour)` is the icon as an item in a row of text; `smallIconButton(id, icon, colour, tooltip)` a button with no frame
the text line's height, for a row of a list or a tree. ngen-editor's toolbar uses them for the gizmo tools, its 3D View pane for the view's
toolbar, and its Scene and Properties panes for the prims' kinds, visibility, payloads and removing an opinion. A new icon is a case in `drawIcon`, drawn in the unit square.

## Files

| File | What it holds |
|---|---|
| `canvascamera.h` | `CanvasCamera`, `flyFrameCount`; no ImGui |
| `canvasview.h` | `CanvasView`: a world point or rectangle to screen, and a point back |
| `canvasline.*` | `CanvasLine`, the curve's hit test (`distanceToLine`), where it leaves its box (`exitPoint`), `verticalCurve`, `brighter` |
| `labelplacer.*` | `LabelPlacer` |
| `canvas.*` | `Canvas`, `CanvasInput`, `MinimapDesc`, `MinimapItem` |
| `textselection.h` | `TextSelection`; no ImGui |
| `textview.*` | `TextView`, `CopyRequest`, `CopyMenu`, `drawSelectionBar` |
| `icons.*` | `Icon`, `drawIcon`, `iconButton` |
