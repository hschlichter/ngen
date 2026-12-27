# Editor Changes and Layers panes: what Apply will do, and the layer stack as a stack

**Status. Landed.** Built on the branch `editor-tools`, merged into main with it (#26).

## Current state
- Changes (`EditorPanes::drawChanges`): a line "N edits not applied" with Apply and Discard, then a three-column table: the prim's full path
  (cut short in the 340 px pane), the field with its value as raw JSON (`visibility "invisible"`, `thresholds [0.4]`), and the destination's
  file name. Stale opinions and errors are text in the last column. Nothing says what the value was before, and an opinion can't be dropped
  on its own.
- Layers (`drawLayers`): a table of a radio button (the edit target), the layer's full name (cut short: `.ngen-editor/edits/assets/layered/r`)
  with `(edits)`, `(asset)` and `(edited, not saved)` as text, and a Save button per row that saves every layer; then "Saves: N". The stack
  is flat: a sublayer of a sublayer looks like one of the root's.
- Data at hand: `EditorPending` (path, field, property, value, clear, layer, stale, error), `EditorLayer` (name, identifier, dirty,
  editTarget, inLayerStack, edits). The Scene and Properties panes' pass ([plan_editor_scene_properties.md](plan_editor_scene_properties.md))
  gave the style: kind icons in their colours, chips, tables with a tooltip per row, sections that fold, dim for what is inherited.

## Scope
- In: both panes restyled; the value an opinion replaces (before → after); dropping one opinion; the layer stack's nesting; how many
  pending opinions go to each layer.
- Out: applying part of the edits layer (Apply stays whole, so its compose check covers everything moved); muting, adding, removing or
  reordering layers; a diff of a layer's file.

## Decisions to make
1. **Changes grouped by prim** (a row per prim, its opinions under it), or by destination layer (a section per file Apply writes). I lean
   by prim, with each opinion's destination as a chip and the files Apply writes in the header: a person thinks of what they edited, and
   the files are one line.
2. **Drop one opinion** (`scene.discard {prim?, field?}`, a revert button per row, one undoable edit). I lean yes: a stray edit otherwise
   costs every other one.
3. **Before → after**: the value the edits layer's opinion hides (the next weaker opinion's, or the fallback), read on the stage. I lean
   yes: "visibility inherited → invisible" says what Apply changes in the file.
4. **The edit target in Layers**: a radio column per row (now), or a marker on the target row and *Set as edit target* in the row's
   right-click menu. I lean the menu: the target is the edits layer nearly always, and a column of radio buttons makes a rare choice the
   pane's loudest control.

## Steps
1. Stage (`editorstage.*`): `EditorPending::before` (JSON; null for the fallback), the value composed without the edits layer's opinion;
   `EditorLayer::depth` (0 for the edits layer and the root's sublayer list walked depth first, as `SdfLayer::GetSubLayerPaths` nests) and
   `EditorLayer::parent`; `EditorStage::discardEdit(path, field, EditorApplied&)` removing one opinion as `discardEdits` removes all.
2. Session and RPC: `EditorSession::discardEdits(std::optional<std::pair<path, field>>)`; `scene.discard {prim?, field?}` (console
   `discard [<prim> [<field>]]`); `scene.pending` answers `before`; the `editor` record's layers gain `depth`, `parent` and `pending` (the
   opinions Apply moves into each).
3. Icons (`src/uiwidgets/icons.*`): `Layer` (a sheet), `EditsLayer` (a sheet with a pencil), `Save` (a down arrow into a tray), `Target` (a
   ring with a dot), `Stale` (a broken link).
4. Changes pane:
   - Header: the count in large text, Apply (accent) and Discard; under it, dim, "Apply writes override.usda, base.usda".
   - A table, a prim a row: its kind's icon and colour, its name (the path in the tooltip, a click selects it), the number of opinions;
     under it, one row per opinion: the field named as in Properties (`visibility`, `lod:thresholds`, `variant shape`), before → after as
     Properties formats values (numbers to 3 places, vectors as `(x, y, z)`, tokens bare, a colour as a swatch, a long array as its length),
     a `cleared` chip in the removed colour for a clear, the destination as a chip, and a revert button.
   - Stale opinions in a folded section of their own, dim with the stale icon; an opinion Apply refuses in the error colour with its reason.
   - Empty: "No changes: edits land in the edits layer and wait here until Save applies them", and the edits layer's path, dim.
5. Layers pane:
   - A row per layer, indented by `depth` with guides: the icon (`EditsLayer` in the changed colour for the edits layer, `Layer` for the rest),
     the file name, its folder dim; chips: `edits`, `root`, `target` (with the Target icon), `N pending` (opinions Apply moves into it), and a
     dot in the changed colour while unsaved, with a Save icon button on that row (saving that layer only).
   - The row's tooltip: the identifier, its parent, what each chip means. Right-click: Set as edit target, Save, Copy path, Show its changes
     (filters Changes to that layer).
   - Files outside the stack that an attribute edit wrote to, in a section of their own ("Referenced files edited").
   - "Saves: N" moves to the tooltip of the pane's header line.
6. Docs: `src/editor/README.md` (the two panes, `scene.discard`'s params, `before`), `REFERENCE.md`, `GLOSSARY.md` if a term is added.

## Visibility
- RPC and console: `scene.discard {prim?, field?}` (`discard [<prim> [<field>]]`); `scene.pending` answers `before`.
- Records: `editor` layers gain `depth`, `parent`, `pending`; `history` shows a one-opinion discard with its prim and field.
- UI: the two panes (steps 4 and 5).

## Verification
- On `assets/layered` with the six edits of the edits-layer run: screenshots show the prims grouped with their kind icons, before → after
  for each (`visibility inherited → invisible`, `thresholds [0.25] → [0.4]`), the clear's chip, and "Apply writes" naming the three files.
- `scene.discard {prim: "/World/Shown", field: "visibility"}` drops that opinion only: `scene.pending` lists five, `history` has the
  discard, `edit.undo` brings it back.
- Layers shows `override.usda` and `base.usda` indented under the root if they are its sublayers, the edits layer on top with its chips,
  and a pending count per layer matching `scene.pending`'s destinations; the `editor` record's `depth` and `pending` match.
- No warnings in the editor's log.

## Deferred / follow-ups
- Muting and reordering layers: when a scene needs a layer turned off to debug it.
- Applying part of the edits layer: if a person needs to keep some edits pending while saving others.

## Where the code differs

- A change is two lines, the field, then before → after under it, for every change: on one line when it fit, the rows were uneven, and in
  the 340 px pane few fit. The first column isn't clipped, so the second line runs on under the empty destination column.
- The arrow between the values is drawn (`valueArrow`), not a glyph: the embedded font may not have one.
- The edit target is an icon in a narrow column of its own, on the target's row only, not a chip: it lines up, and the other rows are quiet.
- The scene's root layer sits at the edits layer's depth, its sublayers one in: nested under the edits layer, the whole scene was indented.
- The Layers pane's header line ("N layers, strongest first") holds the saves count in its tooltip.
- A list of tokens shows joined (`translate, rotateXYZ, scale`) when short, else by its count; `-0` shows as `0`.
- Checked on `assets/layered` with the nine changes of six edits: before → after matched the files, the per-layer counts matched the
  destinations (3, 3, 3), one field's and one prim's discard and their undo, the console form, and a field without a prim refused.
