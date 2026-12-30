# Test scenes

Each folder here is a *test scene*: a small, standalone USD scene that shows one feature of the engine and says what a correct run of it
shows, the foundation for testing that the engine works. Open it as any scene (`./ngen-cli view assets/tests/<name>/scene.usda`, or in the
editor) to look at the feature, or to verify it.

```
assets/tests/<name>/
    scene.usda          the scene; its layer doc says what it shows and what a correct run shows
    expect.json         the test: what the doc says a correct run shows, as steps and record values ngen-test checks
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

## Tests

A scene's `expect.json` makes it a test: `./ngen-cli test <name>` opens the scene in a headless view, takes the steps, and compares the records
with what the file expects (the format in `src/testrunner/README.md`); the editor's Tests pane runs them in its 3D View. To add one:

1. Take every value the doc states that a record holds, from each camera the doc names: the first as the test's `camera`, which the scene opens
   at, the others a step `view.camera.use` and `view.waitReady`, each followed by a check of the record. A value only the pixels show waits for
   its record. A screenshot step keeps the picture.

   If a method returns the value, put `expect` on the call itself. Use the same paths and comparisons as for records.
   See `picking_instances/expect.json` for a pick result and a GPU sample from `capture.request`.
2. Allow each warning the doc says is logged, by its event type and count (`log.allow`); every other warning or error fails the test.
3. For a problem the doc names, state the correct value and mark it `"known"` with the problem's title: it reports known, and fixed once it
   passes. Don't state today's wrong value.
4. Reset what a step changes (purposes, variants, cvars): it stays in the view for the next test. A scene that a known problem keeps from
   opening or finishing marks the whole test `"known"`, with a time limit that ends it soon.
5. Run it (`./ngen-cli test <name> --validation`): it passes or is known, and a value changed by hand fails it.
