# Plan: test scenes

**Status. In progress.** The suite has 34 test scenes. Live changes remain out of scope.

## Current state

- **Test scenes are scattered.** `assets/three_cubes.usda`, `assets/layered/` (sublayers, references, a payload, a LOD root, a guide, a texture
  in one scene), `assets/models/` (Kitchen_set, `city/city_NxN`, `lights/`), `assets/Ball/`, and the git-ignored Sponza, streamtest-world and
  Caldera. What a correct run of some of them shows is prose in the `run-headless` skill ("10 draws", "29 textures").
- **Everything needed to look at and check a scene exists**: `ngen-view` and the editor open any scene; `camera-use` goes to its `Camera` prims
  ([plan_viewpoints_as_camera_prims.md](plan_viewpoints_as_camera_prims.md)); `record` in a `--script` and `ngen-cli introspect get` read the
  records a check needs.

## Scope

In:
- **A suite of test scenes in `assets/tests/`**: standalone USD scenes, one folder each, each showing one feature. Adding one is adding
  files.
- **Each scene says what it shows and what a correct run shows**, in its layer `doc`, in terms of the view's existing records.
- **The first three**, one per area, to set the shape: layer strength (composition), base colour (materials), LOD groups (LOD); then the
  catalog, a step per area.

Out:
- Engine, cli or editor code for test scenes: no runner, no script format, no expectation checking, no menu. A scene is used as any scene is.
- Fixing what the scenes find: each problem below is a change of its own.
- Changing what the engine supports: a scene that shows a gap says so in its doc, with today's result.

## Decisions

Locked with Henrik on 2026-12-27.

1. **Test scenes are assets only.** A folder of USD files and textures, opened by the tools as they are. Rejected (built, then removed on
   2026-12-27): `check.script` files with `expect` and `expect-clean` lines decided by the view (exit 3), `ngen-cli examples` running them, and
   the editor's File > Examples menu with an `examples` record. It added engine, cli and editor code around what is content.
2. **The layer `doc` says what a correct run shows**, naming the records and values (the `render` record's draws, the `lodgroups` record's
   levels), so a person or an agent checks a run with the existing `record` and `introspect`. Rejected: a README per folder (the doc travels with
   the scene); nothing beyond the scene (then each use decides again what to check).
3. **Tracked in git, USDA a person or an agent can read**, small textures (at most 1 MB each). A scene may be written by a script, and is
   committed as its output, not as the script: the files are what the tools read. Generated or not, it reads as if written by hand: whole
   numbers or short decimals, a row of a grid per line, comments naming rows and parts, a mesh defined once and referenced where it repeats,
   and no more copies than the feature needs. A scene that needs more (Sponza, streamtest-world) is a benchmark, not a test scene.
4. **Viewpoints are `Camera` prims under `/Cameras`**, a `Scope` at the root ([ADR 113](adr/0113_viewpoints_are_camera_prims_the_editor_authors.md)).
5. **The name is *test scene***, the folder `assets/tests/`. Renamed on 2026-12-27 from *example scene* and `assets/examples/`, with
   Henrik: the scenes are the foundation for testing that the engine works, each doc saying what a correct run shows; *test scene* was
   already the glossary's and the `run-headless` skill's word for the scenes a run is checked on; and *example* also names the RHI example
   programs and the `examples` build target. The name brings no runner: one would be a plan of its own.

## Steps

1. **The folder**: `assets/tests/README.md`, the convention for whoever adds one:
   ```
   assets/tests/<name>/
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

3. **The rest of composition**: `composition_references_payloads` (default-prim, named-prim and internal references; a payload with
   `extentsHint`; the `payloads` record), `composition_variants` (selections where referenced, a nested set, a second set; the `variants`
   record), `composition_instancing` (instanceable references sharing one prototype), `composition_point_instancer` (orientations, scales, ids,
   `invisibleIds`; the `instancers` record), `composition_purposes_visibility` (purposes drawn on request, inherited purpose and visibility).

4. **Materials and the composition gap scene**: `composition_unsupported` (inherits, specializes, a layer offset and an over authoring geometry,
   beside OpenUSD's result; a gap scene), `material_subsets_nodegraph`, `material_cutout`, `material_instances` (a library material's texture
   input set where it is used), `material_failures` (a missing and a corrupt texture, a binding to nothing; three warnings expected) and
   `material_pbr_unsupported` (a gap scene). Left out: a scene over the 1,024-texture limit, which needs 1,025 texture files in git; it waits
   for a texture the packer can generate, or a limit the renderer can be asked to lower.

5. **Lighting**: `lighting_sun` (time of day as a variant set on the light), `lighting_dome` (an EXR sky, its pole axis as a variant set),
   `lighting_shadow_cascades` (a 200 m corridor, thin poles, a grazing ramp) and `lighting_local_lights_unsupported` (a gap scene).

6. **LOD and streaming**: `lod_streaming_root` (payload levels, imaging thresholds, load and unload radii; hysteresis at a camera between a
   load and an unload radius), `lod_nested_roots` (towers that are roots inside a block's level), `lod_authoring_errors` (four broken
   authorings beside a correct one; the findings and unusable heuristics expected) and `streaming_cells` (a 3x3 world and a flight path).

7. **Culling**: `culling_occlusion` (a wall and 500 boxes, 100 instanced columns of five), `culling_frustum` (a ring around the camera),
   `culling_meshlets` (one sheet of three meshlets, referenced facing toward the camera and away: normal cone culling) and
   `culling_many_draws` (64 unique meshes beside 64 instanced points).

8. **Geometry**: `geometry_topology` (triangles, quads and n-gons, leftHanded, a mirrored wedge, normals computed flat and smooth, a hole),
   `geometry_units_axes` (Z-up and centimetre assets referenced into a Y-up stage in metres, with and without the correcting transform),
   `geometry_precision` (1 mm plates at the origin and 100 km out, a 1 mm cube, a 1 km slab) and `geometry_degenerate` (faces of no area, a
   128-triangle fan round one vertex).

9. **Editor and assets**: `editor_sandbox` (a box, a variant set, a ball and an empty override sublayer to edit, apply and discard),
   `broken_scene` (a missing sublayer, reference, prim and payload, a translate of the wrong type, a type a reference's is overridden by;
   four warnings expected) and `broken_outside_reference` (a reference above the asset server's directory, on its own because it hangs).
   Live changes (33) is deferred: a file changing while it is open is a sequence of edits, not a scene.

10. **State changes and picking.** In `composition_references_payloads`, unload and reload Tower. Check its load state, draw paths, and bounds.
    In `composition_variants`, switch Sphere to the cube shape and reset it. Check the selection and which shade draws. Add `picking_instances`
    with two placements of one prototype and a cube behind the first placement. Check the expanded paths and the background through
    `status.selected` after `view.pick`.

## Problems found

Engine problems a scene shows, to fix in their own change; the scene's doc says today's result until then.

- **A reference outside the asset server's directory hangs composition.** The packer warns that it doesn't resolve and keeps the placement
  with an empty asset id (`toPlacement`, `usdpacker.cpp`), which the composer reads as an internal reference (`worldcomposer.cpp`, `internal =
  placement.assetId.empty()`), to the default prim when no prim is named. In `broken_outside_reference` that prim holds the reference, so
  composing never ends: the view warns that the scene has been in ComposeOnce for 5 s and never gets ready, and `ngen-worldcheck` doesn't
  return. Inferred from the code: the cycle. Fix: the packer drops a placement it can't resolve (or marks it), and the composer refuses a
  reference cycle with an error. With the next, fix first.
- **A streaming level loaded again is never placed when its pack is shared.** In `streaming_cells` (nine roots whose levels are the same two
  payload files), `camera-use` /Cameras/Path/P4, P0, P4, each with `wait-ready`: Cell_2_2's lod0 is unloaded at P0 and loaded again at P4,
  but never placed (`streaming` record: `loaded` true, `ready` false, `waiting` null), so the cell draws lod1 for good (`lateNow` 1, 300
  frames later still), while `wait-ready` answers ready and `scenethread` is idle. A root with a file of its own (`lod_streaming_root`)
  reloads and draws. Inferred: the level's request is answered from the pack other cells still hold, and nothing places the level again.
  With the hang above, fix first.
- **`displayColor` isn't composed.** The packer bakes `primvars:displayColor` into the mesh pack from the file that defines the mesh, with only
  the defining variant selected (`usdpacker.cpp`, the mesh pack; `placement.cpp`, `resolveBinding`), so a selection made elsewhere (a nested
  `color` variant selected where the asset is referenced) or an `over` from another layer is lost, without a warning. `composition_variants`'
  BlueSphere draws red (OpenUSD: blue), `scene.materials` 4 instead of 5. Fix: make `displayColor` a composed attribute the view reads from the
  World, the mesh pack keeping only geometry; it changes the pack format and the binding, so it starts with a plan. Henrik chose this fix on
  2026-12-27, to follow the scene generation.
- **A layer pack's warnings reach no one after packing.** The packer warns for what it doesn't pack (inherits, specializes, layer offsets, an
  over that authors geometry, relocates, unresolved paths, …), but the warnings are kept in the layer pack and printed only to the packer's
  stdout when it packs; the view doesn't log or record them, so a scene served from the cache opens with no warning.
  `composition_unsupported` shows it: four warnings in its pack (`ngen-packdump --id`), none in the view's log. Fix: the view logs a layer
  pack's warnings as it composes (a `CompositionMessage` each, as the composer's own messages are) and lists them in a record; small, own change.
- **A single-sided surface facing the sun casts no shadow.** The shadow pass culls back faces (`shadowpass.cpp`, the `cullback` pipelines),
  and from the light a face turned towards the sun is culled, so only faces turned away from it reach the shadow map: closed meshes hide it,
  cards don't. `material_cutout` shows it: Opaque and Cutout cast nothing, CutoutDouble does; Opaque turned round casts. Fix: decide whether
  the shadow pass culls front faces on purpose (against acne) and, if so, draw single-sided meshes there without culling; investigate first.
- **PBR inputs and local lights are dropped without a word.** A `UsdPreviewSurface`'s normal, roughness, metallic and emissive inputs aren't
  read, nor sphere, rect, disk and cylinder lights (known gaps), and neither the packer nor the view says so; `material_pbr_unsupported` and
  `lighting_local_lights_unsupported` show it (the view's `lights` is 1, the sun). Fix: the packer warns per input it drops, as it does for
  translucency; with the layer pack warnings reaching the view (above), the view shows them.
- **The cascade splits are in no record.** Where each shadow cascade ends (`ShadowCascade::splitFar`) and its texel size reach only the
  lighting pass; the culling record counts per cascade, and the `cascades` view mode shows them as colour. `lighting_shadow_cascades` can't
  state them. Fix: the render record lists each cascade's far distance and texel size; small, own change.
- **A scene past the GPU scene's first capacities warns as it opens.** `GrowthBehind` (`buffergrowth.cpp`) is a warning: instances,
  culling commands and the vertex pool start small (256 instances) and grow ahead of need, and what doesn't fit waits a frame or so. Opening
  `culling_occlusion` (502 instances) logs 3, `culling_many_draws` (129) 2, so a clean run of such a scene isn't free of
  warnings. Fix: decide whether growth while a scene opens is a warning (it is designed and recovers) or flow, an event; small.
- **A mirrored mesh draws inside out.** A transform with a negative determinant (a scale of -1) turns a mesh's winding, and nothing turns
  it back (no determinant test in the view or the renderer), so back-face culling keeps the inside. `geometry_topology`'s Mirrored shows it.
  Fix: a mirrored instance swaps its front face (a per-instance flag the geometry pass and the shadow pass read, or its own bucket).
- **`holeIndices` is dropped without a word.** `geometry_topology`'s Holes draws its hole. Fix: the packer leaves hole faces out of the
  triangles; small.
- **A referenced prim's geometry is drawn under a type that overrides it.** `broken_scene`'s TypeOverride, a `def Xform` referencing a
  `Cube`, composes as an Xform in OpenUSD (and in `ngen-worldcheck`), but the view draws the cube: geometry comes from the weaker spec's mesh
  pack whatever the composed type. Fix: the composer emits geometry only for a prim whose composed type is the mesh's.
- **A transform op of the wrong type is dropped without a word.** `broken_scene`'s BadType (`string xformOp:translate`) stands at the origin,
  as in OpenUSD, but nothing warns. Fix: a layer pack warning, with the others.
- **Raw colour textures pack as sRGB.** `sourceColorSpace = "raw"` is honoured only for opacity; `material_base_colour`'s raw quad shows darker
  than authored.
- **What some scenes show is in no record, only in their pixels.** A check reads the records and the log; these outcomes were found in
  screenshots, so a scene's doc can't state them as values. The fix records the fact behind the pixels, not the pixels, as pixels depend on
  the GPU and the resolution; each item is small and can be its own change, ahead of the problem it shows:
  - *A material's values.* The `render` record's draws give a material's index and its texture slot; nothing gives its base colour factor,
    opacity threshold or which of its inputs it ignored (`MaterialDesc`). `composition_variants`' BlueSphere drawn red (`displayColor`)
    and `material_pbr_unsupported`'s dropped inputs show only as colour; that `material_instances`' Blue and BlueAgain share a material shows,
    as the same index, but not what it holds. Fix: a material list in the `render` record, each material's factors, textures and ignored
    inputs, and the prims bound to it.
  - *An instance's facing.* Whether an instance's transform mirrors it (a negative determinant) and whether its mesh is double-sided aren't
    recorded, nor how each pass culls it. `geometry_topology`'s Mirrored drawn inside out and `material_cutout`'s single-sided cards casting no
    shadow show only in pixels. Fix: per draw, the face culled (back, front, none) and whether the instance is mirrored.
  - *How a mesh was built.* The `render` record's `meshes` give vertices, triangles and meshlets, by mesh index only. Whether its normals were
    authored, or computed flat or smooth, and which faces the packer dropped or kept (holes, faces of no area) aren't recorded.
    `geometry_topology`'s FlatNormals against SmoothNormals and its Holes show only in pixels. Fix: per mesh, its prim, its normals' source
    and its faces authored, dropped (with why) and kept.
  - Already listed above: the cascade splits, and a layer pack's warnings (which `ngen-packdump` shows and the view doesn't). The texture
    colour space is recorded: the `render` record's `textures` give each `format` (`R8G8B8A8_SRGB` for the raw quad's texture).

## Visibility

None added: the scenes are content. What they show is read through the existing records (`render`, `scene`, `variants`, `lodgroups`), the view's
windows and the editor's panes, and their viewpoints through the `cameras` record and the Camera window and pane.
Step 10 uses the `payloads`, `variants`, `render`, and `status` records. It uses the existing payload and variant methods, `view.pick`, and their
console commands. The Tests pane shows the checks, and the 3D View shows the scene.

## Verification

- Each scene opens headless with no warning or error logged, and its records hold what its doc says, read with `record` at a frame after
  `camera-use` to its camera.
- A screenshot from each camera shows what the doc describes.
- The three tests in step 10 pass with `./ngen-cli test` and `--validation`. An incorrect expected pick path makes `picking_instances` fail.

## Deferred / follow-ups

- **Live changes** (33): a scene file changing while the view has it open. A sequence of edits rather than a scene; when the asset server's
  file watching needs a fixture, as a short `--script` beside a test scene.
- **The texture limit** (12): a scene over the 1,024-texture limit; when the packer can generate a texture or the limit can be lowered.
- **`assets/layered/` and `assets/three_cubes.usda` retire** into the test scenes, and the `run-headless` skill's list keeps only
  `assets/tests/` and the benchmarks; when the skill's checks that name them (`layered`'s 10 draws) are moved to a test scene.
- **Benchmarks** (34): Sponza, streamtest-world, Kitchen_set and `city_NxN` with `Camera` prims; when a performance regression needs catching.
