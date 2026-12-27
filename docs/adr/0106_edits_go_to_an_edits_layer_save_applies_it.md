# 106. Edits go to an edits layer over the scene; saving applies it to the scene's layers

Date: 2026-12-23

## Status

Accepted

Supersedes the part of [ADR 98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md) where the editor authors into the edit
target, the scene's root by default.

## Context

[ADR 98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md) has edits reach the views as saved layers: the editor authors into
the edit target, the scene's root by default, autosave saves it, and the asset server repacks it. On Sponza the root is a 437 MB `.usda`:
hiding one prim saved it on the main thread in 2.3 s, the asset server hashed it once per asset id made from it (145 times, 92 s), and the
view showed the change 9 s after that. Every edit of a large scene stalled the editor and repacked the whole scene.
[ADR 58](0058_editor_process_owns_usd.md) left open how an unsaved edit becomes packed data, and ruled out a packing fast path in the editor.
The editor's README already described editing a scene that mustn't be written through a small layer sublayering it, made by hand.

## Decision

Decided with Henrik on 2026-12-23 ([plan_editor_edits_layer.md](../plan_editor_edits_layer.md)).

- **Every scene is opened through an edits layer**, `.ngen-editor/edits/<the scene's id>`: a layer in the editor's own state that sublayers
  the scene and is the edit target. Every scene, not only large or read-only ones, so edits behave the same everywhere. In the editor's
  state, not beside the scene, so the asset folder is written only by Apply (Sponza's is a link into another checkout).
- **The hosted view opens the edits layer**, so an unsaved edit becomes packed data the way a saved one does: the asset server repacks the
  small layer. This settles ADR 58's open question without a fast path.
- **Saving means applying.** Apply moves each opinion into the layer of the scene's layer stack that holds the strongest opinion below the
  edits layer, or the scene's root for a new one: the same rule `prim.setAttribute` follows, kept to the layer stack. It checks that every
  moved field composes to the value it had, and keeps nothing if one doesn't. Autosave writes only the edits layer.
- **A clear below the edits layer is recorded there**: the edits layer authors the value that shows once the opinion is gone, marked as a
  clear, and Apply removes the opinion from its layer.
- **Apply and Discard are edits in the history**, undoable: Apply captures what it changes in each layer it writes and the edits layer.
- **Edits inside referenced assets stay direct** to the asset's file, as ADR 98 has them.
- **The asset server hashes a changed file once per change notice**, however many asset ids were made from it.
- Rejected:
  - only large or read-only scenes getting an edits layer: two behaviours for one edit, and the choice of which is a heuristic;
  - the edits layer beside the scene: it writes into the asset folder, which may be shared or another checkout;
  - autosave applying: every edit would again write and repack the scene's own files;
  - a clear removing the opinion from its layer at once: the scene's file written per edit, which the edits layer exists to avoid.

## Consequences

- Easier:
  - an edit of any scene costs a save and repack of a file of a few hundred bytes: on Sponza a hide shows in the view about 100 ms after it
    is made, and the scene's file is neither saved, hashed nor repacked;
  - what is not yet in the scene's layers is listed (`scene.pending`, the Changes pane, the toolbar's count), and can be dropped (Discard).
- Harder:
  - "saved" now means applied: an edit shown in the views may not be in the scene's files yet;
  - an edits layer outlives a scene changed on disk: its opinions on paths the scene no longer has are stale, listed and left by Apply;
  - two editors on one scene share its edits layer;
  - Apply writes the scene's large files, on the stage's thread (3 s for Sponza's), and the asset server repacks the scene then.

## Verification

- Sources: [plan_editor_edits_layer.md](../plan_editor_edits_layer.md); ADR 58, ADR 98.
- Code:
  - `EditorStage::beginOpen` and `prepareEditsLayer`, `pendingEdits`, `applyEdits`, `discardEdits`, `restoreApplied`, `clearAttribute` and
    `Impl::clearBelowEdits`, `Impl::moveOpinion`, `describeAttributeOn` (`src/editor/editorstage.cpp`);
  - `EditorSession::open`, `editsLayerFor`, `viewSceneId`, `applyEdits`, `discardEdits`, `save`, `saveOnThread`, `EditorEdit::Kind::Apply`
    and `Discard` (`src/editor/editorsession.*`);
  - `scene.apply`, `scene.discard`, `scene.pending` (`src/editor/editorcommands.cpp`); `EditorPanes::drawChanges`, the Changes pane (`src/editor/editorpanes.cpp`);
  - `AssetCache::FileHashes`, `AssetCache::upToDate` (`src/asset/server/assetcache.*`), `AssetServer::onFilesChanged`;
  - ngen-view's `--bookmarks` (`src/apps/view.cpp`), which the editor passed so its view kept the scene's bookmarks; gone with the bookmarks
    ([ADR 113](0113_viewpoints_are_camera_prims_the_editor_authors.md)).
- Checked on `assets/layered`: six edits listed by `scene.pending` with destinations `override.usda`, `base.usda` and `root.usda` as the rule
  says, the three layers unchanged until Apply; Apply moved nine opinions, a clear of `base.usda`'s `purpose` removed it there; undo put back
  all three layers with the same content (USD drops their comments when it saves them) and the nine opinions; Discard and its undo; Save
  applied and saved the same files as Apply.
- Checked on a copy of Sponza: a hide was packed as the 678-byte edits layer in 62 ms with one file hashed in 0 ms; Apply wrote the scene once,
  hashed both files once (489 ms) and repacked the scene; undo put `sponza.usda` back byte for byte (`cmp`).
- Checked on Sponza reached through a link (`assets/<name>` linking into another checkout): the edits layer names it through the link and the
  view composes its 1170 prims. Naming it by the file's real path, as the first version did, left the asset server's directory, and the packer
  dropped the sublayer.
- Differs from plan:
  - the edits layer is made before the stage opens, from the scene's metadata read alone: made on the stage's thread, it wasn't there when
    the view, started at once, asked for it;
  - a clear with no weaker opinion authors the schema's fallback in the edits layer, not a value block: a blocked attribute reads as having
    no value, which changes what composes, and Apply refused it;
  - stale opinions: Apply leaves them in the edits layer and Discard drops them (the plan's open question);
  - an edit to a layer other than the edits layer saves on the stage's thread with autosave, not on the main thread.
