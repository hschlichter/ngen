# Test scenes

Each folder here is a *test scene*: a small, standalone USD scene that shows one feature of the engine and says what a correct run of it
shows, the foundation for testing that the engine works. Open it as any scene (`./ngen-cli view assets/tests/<name>/scene.usda`, or in the
editor) to look at the feature, or to verify it.

```
assets/tests/<name>/
    scene.usda          the scene; its layer doc says what it shows and what a correct run shows
    *.usda, textures/   what the scene references
```

`<name>` is snake_case, by area then subject: `composition_layer_strength`, `material_base_colour`, `lod_groups`.

- USDA a person or an agent can read, tracked in git; textures small (at most 1 MB each). A scene that needs more is a benchmark, not a
  test scene.
- A scene may be written by a script; commit its output, not the script. Generated or not, it reads as if written by hand: whole numbers or
  short decimals, a row of a grid per line, comments naming rows and parts, a mesh defined once and referenced where it repeats, and no more
  copies than the feature needs.
- The root layer's `doc` says what the scene shows, where to look, and what a correct run shows in the view's records (the `render` record's
  draws, the `lodgroups` record's levels, …), so a run can be checked with `record` in a script or `ngen-cli introspect get`.
- Viewpoints are `Camera` prims under `/Cameras`, a `Scope` at the root: `camera-use /Cameras/<name>` goes to one, and the view's Camera
  window and the editor's Camera pane list them.
- A scene that shows a gap (something the engine doesn't do yet) says so in its doc, with today's result.
- A scene that shows an engine problem (something the engine does wrong) says so in its doc, with today's result and what a correct
  run shows; the problem is fixed in a change of its own.
