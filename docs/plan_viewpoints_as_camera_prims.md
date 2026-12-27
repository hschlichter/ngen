# Plan: viewpoints are USD Camera prims; camera bookmarks go

**Status. Landed.**

## Current state

Two mechanisms say where to look in a scene:

- **`Camera` prims.** The composer keeps them (`src/world/worldcomposer.cpp`), the view lists them (`ViewScene::cameras()`,
  `view.camera.list`, the Camera window) and moves to one (`camera-use`, `--camera=/path`, `view.camera.use`), taking its position and the
  direction it looks, its local -Z (`Camera::place`); roll, focal length and aperture aren't read, so the view's 45° field of view stays.
  Scenes bring them (Kitchen_set), and only the editor can author one, as it alone writes USD.
- **Camera bookmarks.** Named poses (position, yaw, pitch) in `<scene>.cameras.txt` beside the scene (`CameraBookmarks`,
  `src/view/camera.*`), written by the view on each change: `bookmark-add`, `bookmark-go`, `bookmark-remove`, `view.camera.bookmarks` and
  `view.camera.bookmark.*` (`src/view/cameracommands.cpp`), the Camera window's Bookmarks (`src/ui/camerawindow.cpp`), `--bookmarks`
  (`src/apps/view.cpp`), which the editor passes so its view keeps the scene's file (`ViewProcess`, `ViewPane`), and the editor's Camera
  pane, which lists, adds, goes to and removes them through the view (`ViewControls`, `EditorPanes::drawCamera`).

[ADR 24](adr/0024_one_verb_set_for_flags_and_scripts.md) put bookmarks in a text file because "they are viewer state, not scene content".
No `.cameras.txt` exists in the repository or the working tree today, so nothing is migrated.

Decided with Henrik on 2026-12-27:
- **One mechanism, `Camera` prims**; a new viewpoint is authored by the editor.
- **`camera.remove` removes a camera from every layer of the scene's own layer stack that holds it** (the edits layer, the scene's, its
  sublayers), as one edit, and refuses one a reference or payload brings, naming that file. First decided as "only where the edit target
  defines it"; changed during the implementation, because the edit target is the edits layer and Apply moves a camera out of it, so a camera
  added and applied could never have been removed. Rejected: deactivating a camera (`active = false`), which the composer would have to
  honour for cameras, and which hides a camera a file the editor doesn't own brought.
- **`/Cameras` is a `Scope` at the root**, beside the default prim: the default prim stays untouched and `Scope` has no transform, so a
  camera's `xformOp:transform` is its world transform. Rejected: under the default prim, which would bring the cameras along wherever the
  scene is referenced, a scene's viewpoints into every scene that places it.
- **The scene's cameras are a record** of the view, `cameras`, so they read as every other state does (`introspect.get`).

## Scope

In:
- The editor authors and removes cameras: `camera.add` defines `/Cameras/<name>`, a `Camera` at the hosted view's pose, as an edit like any
  other (undo, the edits layer, Apply); `camera.remove` removes one it can.
- The editor's Camera pane lists the scene's cameras with Go and Remove, and adds the current view as a camera.
- Bookmarks are removed: `CameraBookmarks`, `<scene>.cameras.txt`, `--bookmarks`, `bookmark-*`, `view.camera.bookmarks` and
  `view.camera.bookmark.*`, the Camera window's Bookmarks, the editor's bookmark polling.
- The docs, the skill and the example scenes plan say cameras, not bookmarks.

Out:
- Reading a camera's focal length, aperture or roll in the view: the packer doesn't keep them; a follow-up.
- Adding a camera from a standalone ngen-view: it has no OpenUSD and writes no scene. It lists and goes to the scene's cameras; an ad-hoc
  pose stays `camera x,y,z,yaw,pitch`, `--camera=…` and the Camera window's *Copy as flag*.
- Removing a camera a reference or payload brings: refused (above).

## Steps

1. **The pose to author** (`src/view/cameracommands.cpp`): `view.camera.get` gains `transform`, the main camera's world matrix in the
   stage's frame and units (metres back to the stage's units by `metersPerUnit`, the up axis as authored), with -Z the direction it looks
   and its Y the camera's up, so `Camera::place` of it gives the same pose.
   **The `cameras` record** (`src/view/cameracommands.cpp`, which registers its first record; the view's others are in `scenecommands.cpp`): the scene's cameras in scene order,
   each `{path, x, y, z, yaw, pitch, transform}`, the pose as `view.camera.use` places it and the transform as authored, in the stage's frame
   and units. `view.camera.list` answers the same list.
2. **The edits** (`src/editor/editorsession.*`, `src/editor/editorstage.*`, `src/editor/editorcommands.cpp`):
   ```cpp
   // EditorSession: the edit kinds CameraAdd and CameraRemove (with each layer's specs before and after, `removedFrom`).
   auto addCamera(const std::string& name, const glm::mat4& transform) -> std::expected<std::string, std::string>; // the prim's path
   auto removeCamera(const std::string& camera) -> std::optional<std::string>; // a path, or a name under /Cameras
   // EditorStage (C++20, for OpenUSD: no std::expected, so errors are optionals as elsewhere in the stage).
   static auto cameraPath(const std::string& name) -> std::string;
   auto addCamera(const std::string& path, const glm::mat4& transform) -> std::optional<std::string>;
   auto cameraLayers(const std::string& path, std::vector<std::string>& layers) const -> std::optional<std::string>;
   auto removePrim(const std::string& layer, const std::string& path) -> std::optional<std::string>;
   ```
   `camera.add {name}` asks the hosted view for `view.camera.get` and authors its `transform` (`addCameraAtView`, through
   `ViewControls::request`, whose answer runs on the main thread); `camera.add {name, transform}` takes one given. `camera.remove {camera}`.
   Console: `camera-add <name>`, `camera-remove <camera>`. Names are USD identifiers (anything else becomes `_`). Apply and Discard drop the
   prims the edits layer defines that they leave empty (`pruneEmptyOvers`), so an applied or discarded camera leaves no `def` behind; the
   pending list shows a matrix as 4 rows of 4.
3. **The editor's Camera pane** (`src/editor/editortoolpanes.cpp`, `src/editor/viewcontrols.*`): a *Cameras* section in place of
   *Bookmarks*: the view's `view.camera.list` (polled as the bookmarks were), each with *Use* (`view.camera.use`) and *x*
   (`camera.remove`; when it is refused, the reason shows under the list: knowing which can be removed would take a call per camera), and a
   name field with *Add current* (`camera.add`).
4. **Removal** (`src/view/camera.*`, `cameracommands.cpp`, `src/ui/camerawindow.*`, `src/ui/viewui.*`, `src/view/viewframe.h`,
   `src/apps/view.cpp`, `src/editor/viewprocess.*`, `src/editor/viewpane.*`, `src/apps/editor.cpp`): bookmarks and their file go; the Camera
   window keeps its list of the scene's cameras.
5. **Docs**: `src/view/README.md` (Cameras; the bookmarks bullet goes), `src/editor/README.md` (the Camera pane, `camera.add`,
   `camera.remove`), `REFERENCE.md`, the `run-headless` skill (`bookmark-go` becomes `camera-use`), `GLOSSARY.md` if it names bookmarks.
   An ADR: viewpoints are `Camera` prims, superseding ADR 24's bookmark text file; ADRs 104 and 106 name what changed (`view.camera.bookmark*`,
   `--bookmarks`).

## Visibility

- **Methods and commands**: `camera.add`, `camera.remove` and the console's `camera-add`, `camera-remove` (the editor); `view.camera.get`'s
  `transform` (the view). Removed: `view.camera.bookmarks`, `view.camera.bookmark.add/remove/go`, `bookmark-add/go/remove`, `--bookmarks`.
- **Records**: the view's new `cameras` record (path, pose, transform per camera); a camera is a prim, so the editor's `prim.get` and
  `scene.find Camera` show it too, and `view.camera.list` answers the record's list. The editor's `hostedview` record lists the view's
  cameras in place of its bookmarks.
- **Windows**: the editor's Camera pane (*Cameras*: Go, Remove, Add current), the Scene pane (`/Cameras`), Changes and History (the edits);
  the view's Camera window (the scene's cameras, no bookmarks).
- **Log**: the edits' events as for any edit (`EditApplied` and the rest).

## Verification

- In the editor on a copy of `assets/three_cubes.usda`: `camera-add near` shows an edit in Changes; within a second the view's
  `view.camera.list` has `/Cameras/near`; moving the camera away and `camera-use /Cameras/near` gives back the pose it was added at (position
  within 1 mm, yaw and pitch within 0.01°).
- The same on a Z-up scene in centimetres (a copy of a Z-up test scene with `metersPerUnit = 0.01`): the round trip holds, and the prim's
  translate is in centimetres.
- Undo removes `/Cameras/near` from the view's list; redo brings it back; Apply writes it into the scene layer, and a fresh view of the
  scene lists it.
- `ngen-cli introspect get view cameras` lists `/Cameras/near` with the same pose as `view.camera.list`, and its `transform` equals the
  prim's `xformOp:transform` from the editor's `prim.get`.
- `camera-remove near` removes it; removing a camera the scene references from another file fails with a message naming the file, and the
  camera stays in `cameras`.
- `rg -i bookmark src` finds nothing; no `.cameras.txt` is written by a view or the editor run (`fd -H -I cameras.txt`).
- Logs clean of warnings and errors.

Checked on 2026-12-27, with test scenes made for the run and removed after (a copy of `three_cubes.usda`; a Z-up scene with
`metersPerUnit = 0.01` referencing a file with a camera):
- Y-up, metres: the view set to (1, 2, 8) yaw -100 pitch -12, `camera.add near`; within 1.5 s the view's `cameras` record had
  `/Cameras/near` at that pose; moved away, `view.camera.use` gave back exactly (1, 2, 8, -100, -12). The record's `transform` and the
  editor's `prim.get` matrix were the same numbers.
- Undo emptied the view's list, redo brought it back; Apply wrote `def Scope "Cameras"` with `def Camera "near"` into the scene's file and
  left the edits layer empty.
- `camera-remove near` (the console line) removed it from the scene's file and the view; undo put it back. A camera re-added over the applied
  one (in both layers) was removed from both, the history entry naming both. A camera added and discarded left nothing in the edits layer.
- Z-up, centimetres: the view at (-2, -6, 1.5) yaw 30 pitch -8 added as `/Cameras/overview` with its translation (-200, -600, 150) in
  centimetres; the round trip was exact. `camera.remove /World/Ref/Cam` failed with "comes from assets/scratch_cameras/rig.usda (a
  reference or payload): remove it in that file", and the camera stayed.
- After Apply, a fresh `ngen-view --headless` on the scene listed both cameras in its `cameras` record and `camera-use /Cameras/overview`
  placed it there (exit 0).
- `rg -i bookmark src` finds nothing; no `.cameras.txt` anywhere. The editor's log had no warnings or errors but the refused removal and
  two calls of mine to methods that don't exist.

## Deferred / follow-ups

- **A camera's lens in the view**: focal length and aperture read by the packer and used for the field of view; when a scene's authored
  framing must match (a shot, a comparison with another renderer).
- **Adding a camera from a standalone view**: through an editor, or a session opinion the view keeps for the run; when someone works in a
  view with no editor and misses it.
