# Plan: asset scanner

**Status. Draft.**

The *asset scanner* finds what is under the asset server's root before anything is opened, and keeps it as the *asset catalog*: the files in
the directories a project names, their types, and in time what each USD layer says about itself. The second of four plans on the `test-runner` branch, after
[plan_scene_switching.md](plan_scene_switching.md) and before [plan_test_runner.md](plan_test_runner.md) and
[plan_editor_tests.md](plan_editor_tests.md), which list their tests from it.

## Current state

- **The asset server knows what it was asked for.** Its cache holds what it packed (`asset.cache`, paged since a 117,400-file cache went over
  a connection's limit), and it watches the source files of assets a client was sent (`server/filewatcher.h`, `src/asset/README.md`, "Change
  notices"). Nothing lists what could be asked for.
- **`pack.cpp` lists types, not assets** ("Any file with one of these extensions can be requested; no asset is listed here"): shader, texture,
  exr, usd, copy.
- **Clients guess or are told.** The editor's File > Open takes a typed path, with no browser (`src/editor/README.md`, "Known gaps"); the test
  plans glob `assets/tests/*/expect.json` themselves; an agent lists directories with `fd`.
- **A layer pack already holds most of what a USD layer says about itself** (`src/asset/pack/scenepacktypes.h`): `defaultPrim`, `upAxis`,
  `metersPerUnit`, sublayers, placements (references and payloads) and warnings; not the layer's `doc` or its default prim's kind.
- **The word *discovery* is taken**: `.ngen-discovery/` is how processes find each other's endpoints (`GLOSSARY.md`).

## Scope

In:
- **The asset scanner and its catalog**: every file under the roots a project names, with its type (a pack rule's name, or none), size and
  modification time, kept current by the file watcher.
- **Layer facts** for each USD file in it, from its layer pack: the layer's `doc`, `defaultPrim` and its USD `kind`, `upAxis`, `metersPerUnit`,
  sublayers, references and payloads. Filled for files already packed, and for the rest in the background, after what clients ask for.
- Methods, a record and a topic to read it; the editor's Assets pane and File > Open read it.

Out:
- **Packing anything a client didn't ask for**, but the background layer facts (Decision 4).
- **Who uses what** (the references between layers as a graph, the layers nothing references): a follow-up, from the layer facts.
- **Deciding what a file is by guessing**: a scene and an asset are told apart by what is authored (the default prim's `kind`), or not at all.
- What a test is: the catalog lists `expect.json` as a file; the runner knows what it means (plan_test_runner.md).

## Decisions

Locked with Henrik on 2026-12-27: the scanner is part of the asset server; the roots it scans are authored in `pack.cpp`; files now, layer
facts in the background.

1. **The names: the *asset scanner* makes the *asset catalog*** (named by Henrik, 2026-12-27). The scanner is what walks the roots, follows
   their changes and describes USD layers (`AssetScanner`); the catalog is its result, what clients read: the record `catalog`, the methods
   `asset.catalog*`, the topic `asset.catalog.changed`. Rejected: *discovery* (taken), *index* (the scene's index, `SceneIndex`, and the GPU
   scene's indices).
2. **The roots are authored in `pack.cpp`**, beside the pack rules, as the project's description of what its asset server serves: a
   `scanRoots(config)` giving the directories to scan, relative to the server's working directory, and the paths under them to leave out
   (decided by Henrik, 2026-12-27: the scanner is part of the asset server, and `pack.cpp` is the asset server's). No roots, no catalog.
   Rejected: a file at the server's root (`assetscanner.json`: a second place a project describes its server); the whole root minus excludes
   (the repository's `src/`, `external/` and `_out/` are scanned until excluded). It accepts that a project serving another directory layout
   builds its server with its own `pack.cpp`, as it already does for its pack rules.
3. **The scanner is part of the asset server**, not a program of its own (decided by Henrik, 2026-12-27): it shares the server's file watcher,
   its root and its pack queue, and the catalog is current while the server runs. Rejected: `ngen-scanner`, a program the server runs as it
   runs packers, which could also write a catalog with no server running; until something needs that.
4. **A file is typed by the pack rules**: the rule whose extension it has, or `none`. The catalog adds no types of its own.
5. **Layer facts come from layer packs.** A USD file already packed has them at once; the rest are packed one at a time, after every client
   request, and only while `asset.catalog.describe` is on (default on). Packing a USD file packs its meshes and materials too, so a large tree
   (Caldera) takes minutes the first time; the record shows the progress and turning it off stops it after the current file. See Open questions
   for a lighter packer mode.
6. **The USD packer adds `doc` and `kind` to the layer pack** (the layer's `doc`, the default prim's `kind`: `component`, `assembly`, `group`,
   `subcomponent` or none), a version step of the `usd` rule.

## Steps

1. **The roots** (`pack.cpp`, `src/asset/pack/packrule.h`): `struct ScanRoots { std::vector<std::string> roots; std::vector<std::string>
   exclude; };` and `auto scanRoots(const std::string& config) -> ScanRoots;`, this repository's `{.roots = {"assets"}}`. `AssetScanner`
   (`src/asset/server/assetscanner.h/.cpp`) takes them at start; a root outside the server's directory is refused with a warning.
2. **The scan**: walk the roots on a thread of the server's (the File Watcher's or one of its own), list each file (`CatalogEntry {path, type,
   size, modified}`), and watch the roots' directories so the catalog follows adds, removes and changes (`filewatcherlinux.cpp` gains watching
   a tree, not only a source's directory). Each change steps the catalog's generation.
   ```cpp
   struct CatalogEntry {
       std::string path;       // relative to the server's root: an asset id
       std::string type;       // a pack rule's name, or "none"
       uint64_t size = 0;
       int64_t modifiedNs = 0;
       std::optional<LayerFacts> layer; // USD files, once described
   };
   ```
3. **Layer facts**: the `usd` packer writes `doc` and `kind` into the layer pack (`src/asset/pack/usd/usdpacker.cpp`, `scenepacktypes.h`);
   the catalog reads a USD file's facts from its cached layer pack, and queues the files without one behind client requests (`packjobs.cpp`),
   while describing is on.
4. **Methods** (`assetserver.cpp`, answered on the calls thread as `asset.cache` is): `asset.catalog {offset, limit, type?, under?, match?,
   generation?}` (a page, sorted by path; unchanged when the caller's generation is current), `asset.catalog.entry {path}`,
   `asset.catalog.describe {on}`; the topic `asset.catalog.changed {generation, added, removed, changed}`.
5. **The editor**: the Assets pane gets a Catalog tab (the tree by root, type and kind columns, a layer's facts beside it, and Open for a USD
   layer); File > Open lists the catalog's USD layers with their `doc`'s first line and kind, and still takes a typed path
   (`src/editor/editorassets.cpp`, `editorpanes.cpp`).
6. **README**: `src/asset/README.md` (the catalog, its file, where the scan and describing sit beside packing and streaming),
   `src/editor/README.md`; `GLOSSARY.md` gains *asset scanner* and *asset catalog*.

## Visibility

- Record `catalog` on the asset server: the roots and excludes from `pack.cpp`, files by type, layers described and waiting, describing on or off,
  the last scan's time, the generation, and the changes since start.
- Methods `asset.catalog`, `asset.catalog.entry`, `asset.catalog.describe`; topic `asset.catalog.changed`; the server's console gains
  `catalog` and `catalog-describe on|off` if it has a console (it answers methods; `ngen-cli introspect call` reaches them either way).
- The editor's Assets pane Catalog tab and File > Open; its `assets.view` record names the tab.
- The log (category `Scanner`): `CatalogScanned` (files, ms), `CatalogChanged` (added, removed, changed), `CatalogDescribed` (path, ms), `CatalogRootsRead`.

## Verification

- With `pack.cpp`'s roots at `assets`: the `catalog` record's counts by type equal `fd` over `assets/` by extension (with Sponza and
  Caldera present, `.git` and the excludes left out), and the scan's time is logged.
- A file added, changed and removed under `assets/tests/` appears, changes and goes in `asset.catalog` within a second each, with one
  `asset.catalog.changed` each to a subscriber.
- `asset.catalog.entry` for each test scene's `scene.usda` gives its `doc` and `defaultPrim`; `composition_instancing/tree.usda` gives kind
  `component` once the scene sets it (the test scenes' assets gain `kind` where they are assets).
- With describing on and nothing asked by a client, every USD file under `assets/tests/` is described; a view opening a scene meanwhile is
  served first (its assets' `asset.request` answers are not behind the describing; the server's queue record shows the order).
- A server built with no roots lists nothing, says so in its `catalog` record, and serves assets as before.
- The editor's File > Open lists the test scenes with their docs and opens one.

## Deferred / follow-ups

- **Who uses what**: the references between layers as a graph, and the layers nothing references; when composing scenes from assets in the
  editor starts.
- **A picker in the view** (the World window's Open, plan_scene_switching.md) reading the catalog; when the view is used without the editor.
- **Thumbnails** of scenes and assets; when the editor's catalog view needs them.

## Open questions

- **A describe-only mode for the USD packer**, writing the layer pack without meshes and materials, would make describing a large tree cheap;
  but then a file has two kinds of pack result. I lean to not adding it until describing Caldera is too slow in use.
