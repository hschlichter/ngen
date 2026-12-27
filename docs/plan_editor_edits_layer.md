# The editor's edits layer: edits go to a small layer over the scene; Save applies it to the scene's layers

**Status. Landed.** Built on the branch `editor-tools`, merged into main with it (#26).

## Current state
- Edits go to the edit target layer, the scene's root by default, and autosave saves it (`EditorSession::apply`, `saveLayer`). On Sponza the
  root is a 437 MB `.usda`: hiding one prim saves it on the main thread in 2.3 s, the asset server hashes it once per asset id made from it
  (145 times, 92 s, `AssetServer::onFilesChanged` → `AssetCache::upToDate`), and the view composes the change 9 s after that.
- The editor's README already describes a scene that mustn't be written edited through a small layer that sublayers it, made by hand.
- The view has no editor link after [plan_view_editor_link_removal.md](plan_view_editor_link_removal.md): every view of an editor is its
  hosted view, which the editor starts with the scene id it chooses.

## Scope
- In: the asset server hashing a changed file once per notice; an edits layer for every scene the editor opens; Apply (on Save) moving its
  opinions into the scene's layers, undoable; Discard; clears of opinions below the edits layer; the pending opinions as a record, RPC and UI.
- Out: edits inside referenced assets (they stay direct to the asset's file, as today); time samples; several edits layers; merging edits
  layers of two editors.

## Decisions
Decided with Henrik on 2026-12-23:
- Every scene gets an edits layer, not only large or read-only ones, so edits behave the same everywhere.
- The edits layer lives in the editor's state, `.ngen-editor/edits/<the scene's id>` (git-ignored), not beside the scene: the asset folder is
  never written but by Apply, and Sponza's is a link into another checkout.
- Save means Apply; autosave keeps writing only the edits layer. "Saved" means "in the scene's layers"; the pending count shows what isn't.
- Apply puts each opinion into the layer of the scene's layer stack holding the strongest opinion below the edits layer, or the scene's root
  for a new one; the same rule as `prim.setAttribute`, kept to the layer stack (an opinion across a reference goes to the root, which wins).
- A clear of an opinion below the edits layer is recorded there as a clear: the edits layer authors the value that shows once the opinion is
  gone, and Apply removes the opinion from its layer.
- Apply is one undoable edit: it captures the specs it changes in each destination layer and in the edits layer.

## Steps
1. Asset server: `AssetCache::upToDate(id, jobKey, FileHashes* hashes)`, `using FileHashes = std::unordered_map<std::string, std::optional<uint64_t>>`;
   `unchanged` hashes a file whose stat changed once per `FileHashes`. `onFilesChanged` passes one for the whole notice.
2. `EditorStage`: `beginOpen(scene, editsLayer)` makes the edits layer when it isn't there (`subLayers = [@<relative path to the scene>@]`,
   the scene's `upAxis`, `metersPerUnit` and `defaultPrim`), opens the stage on it and makes it the edit target. `EditorLayer::edits` marks it.
   `EditorSession::open` names it from the scene id; `sceneId()` stays the scene, `viewSceneId()` is the edits layer, which `ViewProcess` starts the view on.
3. Attribute edits: `attribute()` names the edits layer as where an edit goes when the strongest opinion is in the scene's layer stack; one in a
   referenced asset's file stays there.
4. Clears: `EditorStage::clearAttribute` on an opinion outside the edits layer authors in the edits layer the value the next weaker opinion
   gives (a value block when only the fallback is left) and marks the spec (`customData = {ngen:clear = 1}`). A clear of the edits layer's
   own opinion removes it, as today.
5. `EditorStage::pendingEdits() -> std::vector<EditorPending>`: per opinion in the edits layer its prim, field (an attribute, a relationship,
   `visibility`, `variantSelection:<set>`, ...), value, whether it is a clear, and its destination layer; `stale` when no prim on the stage is
   at its path.
6. `EditorStage::applyEdits() -> std::optional<std::string>`: copies each opinion into its destination with `SdfCopySpec` of the field (an
   over created where the destination has no spec, the destination's specifier kept), removes the cleared opinions, empties the edits layer
   (its sublayers kept), and checks every touched field composes to the same value as before; a field that doesn't is an error and nothing
   is kept (the specs captured before are put back).
7. `EditorSession`: `EditorEdit::Kind::Apply` with a list of spec snapshots before and after, one per destination layer and touched prim (at
   the highest ancestor the destination has no spec for), and the edits layer's. `save()` is Apply then saving every dirty layer;
   `discard()` is an edit that empties the edits layer. Apply's big save runs on the stage's thread (`EditorStage::beginSave`), its calls queued meanwhile.
8. Panes: the Layers pane shows the edits layer on top (pending count, Apply, Discard, the stale ones listed); the toolbar shows
   "N edits not applied"; Properties gives a value from the edits layer an `edit` chip.
9. Docs: `src/editor/README.md` ("The scene", edits and saving), `src/asset/README.md` (the hashing), `REFERENCE.md`, `GLOSSARY.md` (Edits layer,
   Apply, against Edit target), an ADR for the edits layer and the view's lost editor link, superseding ADR 98's attach and settling ADR 58's
   "how an unsaved edit becomes packed data".

## Visibility
- RPC and console: `scene.apply` (`apply`), `scene.discard` (`discard`), `scene.pending` (`pending`): the pending opinions and their destinations.
  `scene.save` applies.
- Records: the editor record gains `editsLayer`, `pending`, `stale`; `history` shows `apply` and `discard` entries with their counts.
- Log: `EditsLayerMade`, `EditsApplied` (opinions, layers written, ms), `EditsDiscarded`, `ApplyFailed` (the field that composed differently).
- UI: Layers pane, toolbar, Properties chip (step 8).

## Verification
- On a copy of Sponza: hiding the lion head shows in the hosted view in under 1 s; the asset server's log repacks only the edits layer; the
  scene's file is untouched (same mtime).
- `scene.pending` lists the hide with the scene's root as its destination; `scene.apply` writes the root once, the edits layer has no prim
  spec after, `pending` is 0, and the lion head stays hidden in the view.
- The asset server hashes the scene once for the apply's notice (its log: one hash, not one per asset).
- `edit.undo` after the apply puts the root file back byte for byte (`cmp` with a copy made before) and the hide back in the edits layer.
- On `assets/layered`: a value authored in `override.usda`, edited, then applied lands in `override.usda`; one authored only in `base.usda`
  lands in `base.usda`; a new one lands in the root. A clear of a `base.usda` value shows the fallback, then Apply removes it from `base.usda`.
- No warnings in the editor's, view's or asset server's logs on these runs.

## Open questions
- An edits layer whose scene changed on disk: its stale opinions are listed; should Apply refuse while any is stale, or drop them? As built,
  Apply leaves them in the edits layer, listed, and Discard drops them (ADR 106).

## Deferred / follow-ups
- Edits inside referenced assets through the edits layer (per-placement overrides): when an asset's placements need different values.
- Time samples in the edits layer: when the editor edits animation.
