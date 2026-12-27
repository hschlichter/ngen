# 113. Viewpoints are `Camera` prims, which the editor authors; camera bookmarks are gone

Date: 2026-12-27

## Status

Accepted

Supersedes the part of [ADR 24](0024_one_verb_set_for_flags_and_scripts.md) that keeps camera bookmarks in a text file next to the scene.

## Context

Two mechanisms said where to look in a scene. The scene's `Camera` prims: the view lists them and moves to one (`camera-use`, `--camera=/path`,
`view.camera.use`), and scenes bring them (Kitchen_set). And camera bookmarks: named poses in `<scene>.cameras.txt` beside the scene, which
the view wrote on each change (`bookmark-add`, `view.camera.bookmark.*`, `--bookmarks`), kept apart from USD by ADR 24 because "they are
viewer state, not scene content".

The test scenes, then called example scenes ([plan_test_scenes.md](../plan_test_scenes.md)), need viewpoints a script moves to and the editor shows, and two ways
to write one meant two ways to read one. Only the editor writes USD ([ADR 104](0104_tools_that_change_the_scene_are_the_editors.md)), so a
viewpoint in USD is one the editor authors.

## Decision

Decided with Henrik on 2026-12-27 ([plan_viewpoints_as_camera_prims.md](../plan_viewpoints_as_camera_prims.md)).

- **One mechanism: `Camera` prims.** A viewpoint is scene content, shared with whoever opens the scene, and a script, the view's Camera window
  and the editor's Camera pane read the same list. The view's `cameras` record has them, each with its path, the pose it places the camera at,
  and its transform in the stage's frame and units.
- **The editor authors them**, as edits with undo: `camera.add` defines `/Cameras/<name>` where the 3D View's camera is (`view.camera.get`'s
  `transform`, the inverse of `Camera::place`, the position divided by the stage's metres per unit); Apply moves it into the scene's layer.
  A standalone view lists and goes to cameras but adds none.
- **`/Cameras` is a `Scope` at the root**, beside the default prim: a scene referenced elsewhere doesn't bring its viewpoints along, and with no
  transform above it a camera's `xformOp:transform` is its world transform.
- **`camera.remove` removes a camera from every layer of the scene's own layer stack that holds it** (the edits layer, the scene's, its
  sublayers), as one edit; one a reference or payload brings is refused, naming that file. The plan had it remove only what the edit target
  defines; but the edit target is the edits layer ([ADR 106](0106_edits_go_to_an_edits_layer_save_applies_it.md)), and Apply moves a camera
  out of it, so a camera added and applied could never have been removed.
- Rejected:
  - bookmarks as the one mechanism, dropping `Camera` prims: loses the cameras scenes bring;
  - keeping both: two lists to read, and a viewpoint in one invisible to a reader of the other;
  - `/Cameras` under the default prim: a scene's viewpoints in every scene that places it;
  - deactivating (`active = false`) a camera a weaker layer or a reference brings, in place of refusing: the composer would have to honour it
    for cameras, and it hides what a file the editor doesn't own says;
  - removing only from the edit target: an applied camera could not be removed.

## Consequences

- Easier: a scene carries its viewpoints wherever it goes, and a test scene's script and the editor's Camera pane use the same ones; an
  agent reads them as a record.
- Easier: adding a viewpoint is an edit like any other: undo, the Changes pane, Apply.
- Harder: a person with only a view can't save a viewpoint; an ad-hoc pose stays `camera x,y,z,yaw,pitch`, `--camera=…` and *Copy as flag*.
- Harder: a camera added stays in the scene's file once applied, beside its content; the view reads no lens (focal length, aperture), so
  every camera shows the view's 45°.

## Verification

- Sources: [plan_viewpoints_as_camera_prims.md](../plan_viewpoints_as_camera_prims.md); ADRs 24, 104 and 106.
- Code: `Camera::transform` (`src/view/camera.*`); the `cameras` record, `view.camera.get`'s `transform` and `view.camera.list`
  (`src/view/cameracommands.cpp`); `EditorStage::cameraPath`, `addCamera`, `cameraLayers`, `removePrim`, and `pruneEmptyOvers` dropping the
  empty defs Apply and Discard leave (`src/editor/editorstage.cpp`); `EditorSession::addCamera`, `removeCamera`, `applyRemoval` and the edit
  kinds `CameraAdd`, `CameraRemove` (`src/editor/editorsession.*`); `camera.add`, `camera.remove` and `addCameraAtView`
  (`src/editor/editortoolcommands.cpp`); `ViewControls::request` (main-thread answers); `EditorPanes::drawCamera`.
- Differs from plan: removal from every layer of the scene's own stack, not the edit target only (above); `EditorStage::cameraLayers` returns
  its error as an optional and the layers through an out-parameter, as the stage compiles as C++20 for OpenUSD and has no `std::expected`.
- Checked: on a Y-up scene in metres and a Z-up one in centimetres, `camera.add` at the view's pose and `camera-use` back to it gave the same
  position, yaw and pitch, the transform authored in the stage's units (cm); undo, redo, Apply into the scene's layer with the edits layer left
  empty; `camera-remove` of the applied camera and its undo; a camera in both the edits layer and the scene's removed from both; a discarded
  camera leaving nothing; a camera a reference brings refused, naming the file; a fresh headless view listing the applied camera in its
  `cameras` record and going to it; no `.cameras.txt` written.
