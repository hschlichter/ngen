# Editor Scene and Properties panes: easier to navigate and absorb

**Status. Landed.** Built on the branch `editor-tools`, merged into main with it (#26).

## Current state
- Scene (`EditorPanes::drawTree`): each row is `[load/unload] [visible checkbox] name  (Type, instance, not loaded)`; leading widgets shift
  the names, so they don't line up. Type and flags are text in parentheses. Only "not shown" is styled (dimmed).
- Properties (`drawProperties`): path and type as plain text, then one flat `uistyle::beginProperties` grid: Visible, Translate/Rotate/Scale,
  every attribute, the variant sets. Where a value comes from is only in a tooltip; values that aren't bools are text fields holding JSON.
- Data at hand: `EditorPrim` (type, instance, payload, loaded, active, hasChildren, visible, shown), `EditorAttribute` (type, authored,
  layer, specPath, count), `EditorVariantSet`.

## Scope
- In: step 1 restyles both panes with the data that exists; step 2 adds the stage fields the rest needs.
- Out: multi-select, drag-and-drop reparenting, renaming or creating prims, world-space transforms, a separate composition (arcs) pane.

## Step 1: restyle with the data that exists (UI only)
1. `src/uiwidgets/icons.*`: prim-type icons (Xform/Scope group, Mesh, PointInstancer, Material/Shader, light, camera, LOD heuristic,
   unknown), plus Eye, EyeClosed, Payload. Colour by category, from `uistyle` (new named colours there).
2. Scene pane as an `ImGui::BeginTable` tree: name column (icon + tree node, indent guides, full-row selection) | type (dim) | badges
   (instance, payload loaded/unloaded) | visibility eye, right-aligned. Row stripes. A collapsed node with children stays as now.
3. A filter line above the tree: matches name or type; while non-empty, rows are found by the stage's walk and the tree opens to the matches.
4. A right-click menu on a row: Frame, Load/Unload, Show/Hide, Copy path, Select parent.
5. Properties header: icon + name in larger text, the path as breadcrumbs (a click selects that ancestor), the badges.
6. Properties in collapsible sections: Transform, Display, Variants, then the attributes grouped by namespace (`lod:`, `streaming:`, rest).
7. Transform fields with X/Y/Z labels in the gizmo's axis colours. Attribute rows: a fallback value dim, an authored one bright, a small chip
   naming the layer when it isn't the edit target.

## Step 2: what needs the stage (`editorstage.cpp`, OpenUSD)
1. `EditorPrim`: childCount, hasVariants, authoredInEditTarget; badges and child counts in the Scene pane.
2. `EditorAttribute`: allowedTokens, role (color, point, normal); dropdowns for tokens, colour swatches, vec3 drag fields.
3. Clearing an opinion: `EditorSession::clearAttribute`, undoable like the other edits; a reset button on authored rows.
4. A Composition section: the layers holding opinions on the prim, strongest first, the edit target marked.

## Visibility
- `prim.get` / `prim.children` answer the step-2 fields; README RPC table updated.
- New: `prim.clearAttribute {prim, name}` with console `clear <prim> <name>`; `scene.find {text}` (console `find <text>`) answering the
  matching paths, which the filter uses too. The filter's text in the `editor` record.
- The panes are the UI; the editor README's Scene and Properties bullets and GLOSSARY (if a term is added) updated.

## Verification
- On assets/layered and Sponza: screenshots show names aligned at every depth, icons per type, eye and payload columns, sections folding.
- `scene.find {text:"Mesh"}` answers the same paths the filter shows; `editor` record holds the filter text.
- `prim.clearAttribute` on an authored attribute: `prim.get` shows it unauthored, `history` lists the edit, `edit.undo` restores it.
- Log clean apart from the known Sponza translucency messages and GrowthBehind.

## Decisions (2026-12-22)
- The filter and `scene.find` search what is loaded: the composed stage, no payload opened for it. Cheap, and what the tree can show.
- `scene.filter {text}` (console `filter <text>`) sets the Scene pane's filter, so an agent can drive what a human sees; the `editor` record
  holds its text and match count.

## Deferred / follow-ups
- Multi-select and reparenting: when the editor gets prim creation.
- Hover in the tree highlighting the prim in the 3D View: needs a hover the view draws; when the selection outline is reworked.

## Where the code differs

- The Scene table has no Composition column: the chips follow the name in the Name column, so a row without any gives the name the whole
  width. Its Type column is hidden at first (the header's right-click menu shows it); the kind's icon and the row's tooltip tell the type.
  The pane is narrow (340 px), and with four columns the names were cut short.
- `over` is not "authored in the edit target": every prim of a one-layer scene is, so the chip would be on every row. It marks a prim the
  edit target holds an *over* for, an opinion on a prim another layer or a referenced file defines, which is what an edit there makes.
- A `ref` chip (`EditorPrim::references`) was added beside `inst` and `var`; the payload has its own column, as planned.
- A colour is a swatch, which opens the picker, and its numbers as text: three number fields and a swatch didn't fit the value column.
- A drag or a pick in an attribute's field is authored once nothing is held (`ImGui::IsAnyItemActive`), so a colour picked in the picker's
  popup is one edit when let go, as a field's drag is.
- An attribute's row ends in a column of chips the width of the section's widest, then the revert button, so the fields line up.
- Checked on `assets/layered` and `assets/streamtest-world` (payloads, 20 matches for `R_1_`, `scene.find` under 10 ms); not on Sponza,
  which isn't linked in the editor's test directory.

