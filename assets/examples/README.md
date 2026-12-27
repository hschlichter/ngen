# Example scenes

Each folder here is an *example scene*: a small, standalone USD scene that shows one feature of the engine. Open it as any scene
(`./ngen-cli view assets/examples/<name>/scene.usda`, or in the editor) to look at the feature, or to verify it.

```
assets/examples/<name>/
    scene.usda          the scene; its layer doc says what it shows and what a correct run shows
    *.usda, textures/   what the scene references
```

`<name>` is snake_case, by area then subject: `composition_layer_strength`, `material_base_colour`, `lod_groups`.

- Hand-authored USDA, tracked in git; textures small (at most 1 MB each). A scene that needs more is a benchmark, not an example.
- The root layer's `doc` says what the scene shows, where to look, and what a correct run shows in the view's records (the `render` record's
  draws, the `lodgroups` record's levels, …), so a run can be checked with `record` in a script or `ngen-cli introspect get`.
- Viewpoints are `Camera` prims under `/Cameras`, a `Scope` at the root: `camera-use /Cameras/<name>` goes to one, and the view's Camera
  window and the editor's Camera pane list them.
- A scene that shows a gap (something the engine doesn't do yet) says so in its doc, with today's result.
