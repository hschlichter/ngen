# Plan: example scenes

**Status. Draft.**

## Current state

- **Test scenes are scattered and unchecked.** `assets/three_cubes.usda`, `assets/layered/` (sublayers, references, a payload, a LOD root,
  a guide, a texture in one scene), `assets/models/` (Kitchen_set, `city/city_NxN` made by `generate_city.py`, `lights/`), `assets/Ball/`,
  and the git-ignored Sponza, streamtest-world and Caldera. The `run-headless` skill lists what a correct run of some of them shows ("10
  draws", "29 textures"), as prose an agent checks by hand.
- **The pieces of a check exist.** A `--script` runs session commands at frames (`src/session/sessionscript.h`); `record <name> <file>`
  (`introspect.record`, `src/view/viewcommands.cpp`) appends a record at an exact frame; `wait-ready` waits for the scene;
  `--headless` renders without a window; `--fail-on-validation` exits 2. A scene's `Camera` prims are the viewpoints a script moves to
  (`camera-use /path`, `view.camera.use`) and the view's Camera window lists. What is missing is the comparison: nothing says what a record
  must hold, and nothing runs a set of scenes and says which passed.
- **The editor opens a scene by typing its path** (File, *Open*, `scene.open`). Nothing lists scenes to look at.

## Scope

In:
- **A suite of example scenes in `assets/examples/`**, one folder each, each showing one feature and checking it. Adding one is adding files:
  no code, no build change.
- **Expectations as script lines**: a session command, `expect`, that tests a record's value at a frame, so a scene's check is its script.
- **A runner**, `ngen-cli examples`, that runs every example's check headless and says which passed.
- **The editor lists the examples** (File, *Examples*), with what each shows.
- **The first three examples**, one per area, to prove the format: layer strength (composition), base colour (materials), LOD groups (LOD).

Out:
- The rest of the catalog: follow-ups below, one at a time, each only files.
- Comparing screenshots: the runner writes them for a person to look at; a pixel check is deferred (below).
- Running the suite in CI: deferred (below).
- Changing what the engine supports: a scene that shows a gap (point lights, normal maps) records today's result, and its expectations
  change when the feature lands.

## Decisions

Locked with Henrik on 2026-12-27: the five below, the name *example scene*, and exit code 3.

1. **The check is the script.** `check.script` beside the scene holds the commands and the `expect` lines between them, at the frames they
   apply to. Alternative: a separate `expect.json` with record values, compared by the runner after the run against the records the script
   wrote. I lean towards the script: one file to read, the expectation next to the camera move or toggle it is about, and the view already
   has every record live, so the comparison happens where the data is and works for an agent's session too (`view.expect`).
2. **The view decides, the runner collects.** A failed `expect` is an error event (`ExpectFailed`) and makes the view exit 3. The runner
   reads exit codes and the files the view wrote; it has no rules of its own. Alternative: the runner evaluates; then a person running the
   script by hand gets no verdict.
3. **No pixel comparison yet.** Screenshots differ between GPUs and drivers (lavapipe, RADV); byte-identical images hold only on one
   machine. Records (draw counts, LOD levels drawn, textures, culled instances) are what the checks test; screenshots are for people.
4. **Tracked in git, hand-authored USDA**, small textures (at most 1 MB each). A scene that needs more (Sponza, streamtest-world) is a
   benchmark, not an example: a later follow-up names those by path, and the runner skips one whose scene is missing.
5. **A layer `doc` string says what an example shows**, in `scene.usda`'s layer metadata, where the editor reads it with OpenUSD. One place
   for it: the editor's menu and the runner both read it.
6. **Viewpoints are `Camera` prims in the scene**, under `/Cameras`, which a script moves to with `camera-use` and the Camera window lists:
   the scene's one way of saying where to look. No `.cameras.txt` beside an example. The camera bookmark files go in their own plan
   ([plan_viewpoints_as_camera_prims.md](plan_viewpoints_as_camera_prims.md)), so the examples don't depend on them.
7. **The name is *example scene*** (`assets/examples/`, `ngen-cli examples`), with a glossary entry beside the RHI's examples.
8. **A failed expectation exits 3**, after `--fail-on-validation`'s 2: a script tells a broken check apart from a validation error.

## Steps

1. **The folder** (`assets/examples/README.md`, the convention, written for whoever adds one):
   ```
   assets/examples/<name>/
       scene.usda               the scene; its layer `doc` says what it shows and what to look at; its viewpoints as Camera prims
                                under /Cameras
       check.script             session commands and expect lines; ends with `quit`
       textures/, *.usda        what the scene references
   ```
   `<name>` is snake_case by area then subject: `composition_layer_strength`, `material_base_colour`, `lod_groups`.
2. **`expect`** (`src/view/viewcommands.cpp`, `src/view/viewcommands.h`; RPC `view.expect`, console `expect`):
   ```
   expect <record> <json-pointer> <op> <value>     op: == != < <= > >= contains
   expect-clean [<event type>...]                  no warning or error logged so far, but these types
   ```
   The record is taken at the line's frame, as `record` takes it; `<value>` is JSON (`10`, `"lit"`, `true`, `[1,2]`). It answers
   `{passed, actual}`, and logs `ExpectPassed` (an event) or `ExpectFailed` (an error, with record, pointer, op, expected and actual). The
   view counts both (`status.expectations: {passed, failed, last}`) and exits 3 at the end of a run in which one failed, after
   `--fail-on-validation`'s 2. `expect-clean` reads the log ring's counts by severity (`src/log/`), so a run that warns fails unless the
   script names the warning it expects.
3. **The runner** (`src/apps/cli.cpp`): `ngen-cli examples [name...] [--keep]`:
   - finds `assets/examples/*/check.script` in the working directory, or the names given;
   - needs the set variant's asset server running in that directory, as `view` does, and says so when there is none;
   - runs each in turn: `ngen-view --headless --fail-on-validation --script <check.script> <scene.usda>`, its output to
     `_out/examples/<name>/view.log`, with a timeout (120 s);
   - prints one line per example: name, pass or fail, the failed expectations (from the log), seconds; exits 1 when any failed.
   Records and screenshots the script writes go under `_out/examples/<name>/` (the script names the paths).
4. **The editor** (`src/editor/editorpanes.cpp`, `src/editor/editorstage.cpp`): File, *Examples*, lists `assets/examples/*/scene.usda`
   by name with its `doc` as the tooltip; a click opens it as `scene.open` does. An `examples` record (name, path, doc) and
   `editor.examples` (the record) for an agent.
5. **The first three examples:**
   - `composition_layer_strength`: three sublayers each set a cube's `displayColor` and a sphere's translate; an override layer on top. Expects:
     the colour and position of the strongest opinion (`scene` record), the layer stack (`variants`/`scene`), 3 draws.
   - `material_base_colour`: a row of quads, a constant colour, a PNG, a JPG and an EXR texture, sRGB and linear side by side. Expects: the
     `render` record's texture count and formats, the material count, `expect-clean`.
   - `lod_groups`: one object with three coloured LOD levels, placed at five distances along a line; cameras `/Cameras/Near` and
     `/Cameras/Far`. Expects: the levels drawn per placement (`lodgroups` record) from each camera, and a different level after
     `camera-use /Cameras/Far`.
6. **Docs**: `GLOSSARY.md` (*example scene*, beside the RHI's *examples*), `src/view/README.md` (`expect`, exit 3), `README.md`'s ngen-cli
   table and `REFERENCE.md` (`ngen-cli examples`, `expect`, `view.expect`, the `examples` record), `src/editor/README.md` (the menu), the
   `run-headless` skill (examples first, before ad-hoc scenes).

## Visibility

- **Methods and commands**: `view.expect` and the console's `expect` and `expect-clean`; `editor.examples`; `ngen-cli examples`.
- **Records**: the view's `status` record gains `expectations` (passed, failed, the last failure); the editor's `examples` record.
- **Log**: `ExpectPassed`, `ExpectFailed` (error), and the runner's per-example line.
- **Windows**: the editor's File, *Examples* menu, with each example's `doc`. Gap: the view's windows don't show expectations; a run is
  headless and its verdict is the log and the exit code, so none is planned.

## Verification

- `./ngen-cli examples` runs the three examples and prints three passes; it exits 0.
- A changed expectation (`lod_groups` expecting level 0 at the far camera) fails: the line names the example, the record, the pointer,
  the expected and the actual value; `ExpectFailed` is in `_out/examples/lod_groups/view.log`; the cli exits 1 and the view 3.
- `expect-clean` fails a run that warns (a texture path broken on purpose in a copy) and passes when the script names that warning.
- An agent's `ngen-cli introspect call view view.expect '{...}'` on a running view answers `{passed, actual}`.
- The editor's File, *Examples* lists the three with their `doc` tooltips; opening one shows it in the 3D View; the `examples` record
  lists them.
- Adding a fourth example folder (copied from one of the three, renamed) is picked up by `ngen-cli examples` and the editor's menu without a
  build.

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
- **Benchmarks** (34): Sponza, streamtest-world, Kitchen_set and `city_NxN` with `Camera` prims and records to compare between builds; when a
  performance regression needs catching, not only correctness.
- **CI**: run the suite on lavapipe in the `build` job, as the RHI examples run; when the suite is stable and its time on a runner known
  (packing every example's assets on a cold cache is the cost).
- **Pixel checks**: hashes of lavapipe's screenshots, as `src/rhi/examples/screenshots.sha256` does; when a rendering change must be caught
  that no record shows.
- **Results in the editor**: the *Examples* menu showing each one's last result from `_out/examples/`; when the suite is run often enough
  that a person wants it without the terminal.
