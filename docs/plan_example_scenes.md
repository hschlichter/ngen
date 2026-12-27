# Plan: example scenes

**Status. In progress.** The first three scenes are written; the rest of the catalog follows, a folder at a time.

## Current state

- **Test scenes are scattered.** `assets/three_cubes.usda`, `assets/layered/` (sublayers, references, a payload, a LOD root, a guide, a texture
  in one scene), `assets/models/` (Kitchen_set, `city/city_NxN`, `lights/`), `assets/Ball/`, and the git-ignored Sponza, streamtest-world and
  Caldera. What a correct run of some of them shows is prose in the `run-headless` skill ("10 draws", "29 textures").
- **Everything needed to look at and check a scene exists**: `ngen-view` and the editor open any scene; `camera-use` goes to its `Camera` prims
  ([plan_viewpoints_as_camera_prims.md](plan_viewpoints_as_camera_prims.md)); `record` in a `--script` and `ngen-cli introspect get` read the
  records a check needs.

## Scope

In:
- **A suite of example scenes in `assets/examples/`**: standalone USD scenes, one folder each, each showing one feature. Adding one is adding
  files.
- **Each scene says what it shows and what a correct run shows**, in its layer `doc`, in terms of the view's existing records.
- **The first three**, one per area, to set the shape: layer strength (composition), base colour (materials), LOD groups (LOD).

Out:
- Engine, cli or editor code for examples: no runner, no script format, no expectation checking, no menu. A scene is used as any scene is.
- The rest of the catalog: follow-ups below, one at a time.
- Changing what the engine supports: a scene that shows a gap says so in its doc, with today's result.

## Decisions

Locked with Henrik on 2026-12-27.

1. **Examples are assets only.** A folder of USD files and textures, opened by the tools as they are. Rejected (built, then removed on
   2026-12-27): `check.script` files with `expect` and `expect-clean` lines decided by the view (exit 3), `ngen-cli examples` running them, and
   the editor's File > Examples menu with an `examples` record. It added engine, cli and editor code around what is content.
2. **The layer `doc` says what a correct run shows**, naming the records and values (the `render` record's draws, the `lodgroups` record's
   levels), so a person or an agent checks a run with the existing `record` and `introspect`. Rejected: a README per folder (the doc travels with
   the scene); nothing beyond the scene (then each use decides again what to check).
3. **Tracked in git, hand-authored USDA**, small textures (at most 1 MB each). A scene that needs more (Sponza, streamtest-world) is a benchmark,
   not an example.
4. **Viewpoints are `Camera` prims under `/Cameras`**, a `Scope` at the root ([ADR 113](adr/0113_viewpoints_are_camera_prims_the_editor_authors.md)).
5. **The name is *example scene***, the folder `assets/examples/`.

## Steps

1. **The folder**: `assets/examples/README.md`, the convention for whoever adds one:
   ```
   assets/examples/<name>/
       scene.usda          the scene; its layer doc says what it shows and what a correct run shows
       *.usda, textures/   what the scene references
   ```
   `<name>` is snake_case by area then subject.
2. **The first three scenes:**
   - `composition_layer_strength`: three sublayers (`weak.usda`, `middle.usda`, `strong.usda`) give visibility, active and variant opinions on the
     same prims; a correct run draws the strongest opinion's result (the `render` record's draws, the `variants` record, the `scene` record's
     layer stack). Camera `/Cameras/Overview`.
   - `material_base_colour`: four quads, a constant colour, a PNG, a JPG and a PNG authored raw (a gap: it packs as sRGB); a correct run has 4
     materials, 3 textured, and each texture's size, mips and format in the `render` record. Camera `/Cameras/Front`.
   - `lod_groups`: one three-level LOD-group asset (`marker.usda`) placed five times at rising distance; a correct run draws [1, 2, 2] per level
     from `/Cameras/Near` and [0, 0, 5] from `/Cameras/Far` (the `lodgroups` record's `gpu.drawingLevel`).

## Visibility

None added: the scenes are content. What they show is read through the existing records (`render`, `scene`, `variants`, `lodgroups`), the view's
windows and the editor's panes, and their viewpoints through the `cameras` record and the Camera window and pane.

## Verification

- Each scene opens headless with no warning or error logged, and its records hold what its doc says, read with `record` at a frame after
  `camera-use` to its camera.
- A screenshot from each camera shows what the doc describes.

## Deferred / follow-ups

- **The catalog**, each a folder added on its own (numbers from the suggestion list):
  - composition: references and payloads (2), variants (3), instancing (4), PointInstancer (5), purposes and visibility (6), arcs the
    engine doesn't compose (7, a gap scene); then `assets/layered/` retires into them;
  - materials: GeomSubset and NodeGraph (9), cutout (10), material instances (11), failures and the texture limit (12), PBR maps (13, gap);
  - lighting: sun sweep (14), dome light pole axes (15), shadow cascades (16), point, spot, rect and disk lights (17, gap);
  - LOD and streaming: streaming root (19), nested roots (20), wrongly authored LOD (21), a 3×3 cell world (22);
  - culling: occlusion (23), frustum (24), meshlets (25), many draws (26);
  - geometry: winding, negative scale, missing normals, faceVarying (27), units and axes (28), precision (29), degenerate and large (30);
  - editor and assets: an edit sandbox (31), a broken scene (32), live changes (33).
- **Benchmarks** (34): Sponza, streamtest-world, Kitchen_set and `city_NxN` with `Camera` prims; when a performance regression needs catching.
