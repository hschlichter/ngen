# Plan: asset scanner

**Status. Landed.**

The *asset scanner* finds what is under the roots a project names, before anything is opened, and keeps it current as the *asset catalog*:
every file with its type, and for each USD layer what it says about itself, read without packing it. The editor's *Asset Browser* pane browses
the catalog and opens a USD layer as the scene. The second of four plans on the `test-runner` branch, after
[plan_scene_switching.md](plan_scene_switching.md) and before [plan_test_runner.md](plan_test_runner.md) and
[plan_editor_tests.md](plan_editor_tests.md), which list their tests from it.

## Current state

- **The asset server knows what it was asked for.** Its cache holds what it packed (`asset.cache`, paged), and its `FileWatcher`
  (`src/asset/server/filewatcher.h`) watches the directories of the source files a client was sent, reporting only those files
  (`src/asset/README.md`, "Change notices"). Nothing lists what could be asked for.
- **`pack.cpp` lists types, not assets** ("Any file with one of these extensions can be requested; no asset is listed here"): shader, texture,
  exr, usd, copy.
- **Only `ngen-packer-usd` and the editor link OpenUSD** (`build.cpp`); the asset server doesn't, and runs packers as programs (`runProcess`,
  `src/asset/server/packjobs.h`).
- **Clients guess or are told.** The editor's File > Open takes a typed path; the test plans glob `assets/tests/*/expect.json`; an agent lists
  directories with `fd`.
- **A layer pack holds some of what a layer says about itself** (`src/asset/pack/scenepacktypes.h`: `defaultPrim`, `upAxis`, `metersPerUnit`,
  sublayers, placements), but only once the file is packed, which packs its meshes and materials too.
- **The word *discovery* is taken**: `.ngen-discovery/` is how processes find each other's endpoints (`GLOSSARY.md`).

## Scope

In:
- **The asset scanner and its catalog** in the asset server: every file under the roots `pack.cpp` names, with its type (a pack rule's name, or
  none), size and modification time, kept current as files are added, changed and removed.
- **USD facts** for each USD file, read by a scanner program with OpenUSD's Sdf, layer by layer (no stage, no composition): the layer's `doc`,
  `defaultPrim` and the `kind` it authors on it, `upAxis`, `metersPerUnit`, and the sublayers, references and payloads it names.
- Methods, a record and a topic to read the catalog.
- **The editor's Asset Browser**, a pane of its own: the roots as a tree, a file's facts, and Open for a USD layer, which opens it as the scene.

Out:
- **Packing anything because of the scan.** The scanner never queues a pack and never writes to the pack cache.
- **File > Open** stays as it is: a typed path.
- **Opening a file that isn't USD**: the Asset Browser shows its facts only.
- **Who uses what** (the references between layers as a graph, the layers nothing references): a follow-up, from the USD facts.
- **Deciding what a file is by guessing**: a scene and an asset are told apart by what is authored (the default prim's `kind`), or not at all.
- What a test is: the catalog lists `expect.json` as a file; the runner knows what it means ([plan_test_runner.md](plan_test_runner.md)).

## Decisions

Locked with Henrik on 2026-12-27.

1. **The names.** The *asset scanner* (`AssetScanner`) walks the roots, follows their changes and has USD files read; the *asset catalog* is its
   result, what clients read (the record `catalog`, the methods `asset.catalog*`, the topic `asset.catalog.changed`); the *Asset Browser* is
   the editor's pane that browses it. Rejected: *discovery* (taken), *index* (the scene's index and the GPU scene's indices), *Asset Browser*
   for the server's part too (a UI's name for data).
2. **The scanner is part of the asset server**, not a program of its own: it shares the server's root, and the catalog is current while the
   server runs. Rejected: each tool scanning for itself (the rules repeated in each).
3. **The roots are authored in `pack.cpp`**, beside the pack rules, as the project's description of what its asset server serves: directories
   to scan, relative to the server's working directory, and paths under them to leave out. No roots, no catalog. Rejected: a file at the
   server's root (`assetscanner.json`: a second place a project describes its server); the whole root minus excludes (the repository's `src/`,
   `external/` and `_out/` scanned until excluded).
4. **The catalog is live**: the roots' trees are watched, and a file added, changed or removed is in the catalog, and in a topic, within a
   second. Rejected: a walk per request (no topic, so the editor's Tests and Asset Browser panes would ask again to see a change).
5. **A file is typed by the pack rules**: the rule whose extension it has, or `none`. The catalog adds no types of its own.
6. **USD files are read by a scanner program, not packed** (`ngen-scanner-usd`): the server runs it as it runs packers, many files a run (256 as
   built), on the scanner's thread, never in the pack queue, so a client's request never waits behind it. It opens each layer with `SdfLayer::FindOrOpen`
   and prints its facts as JSON; the server keeps them in memory with the file's size and time, and has a file read again when those change.
   Rejected: the editor reading the layers (only the editor would know the facts); OpenUSD linked into the server (its size, start-up and
   crashes in the server).
7. **The facts are the layer's own.** `kind` is what the layer authors on its default prim, not what composition gives it; references and
   payloads are the asset paths the layer names, as authored and resolved against it. What a referenced layer adds is in that layer's facts.
8. **Opening a USD layer opens it as the editor's scene**, as `scene.open` does: a scene, or an asset such as `tree.usda`. Other files are shown
   with their facts.

## Steps

1. **The roots** (`pack.cpp`, `src/asset/pack/packrule.h`):
   ```cpp
   // The directories the asset scanner lists, relative to the asset server's working directory, and the paths under them it leaves out.
   struct ScanRoots {
       std::vector<std::string> roots;
       std::vector<std::string> exclude;
   };
   auto scanRoots(const std::string& config) -> ScanRoots;
   ```
   This repository's: `{.roots = {"assets"}}`. A root outside the server's directory is refused with a warning (`CatalogRootRefused`).
2. **Watching a tree** (`src/asset/server/filewatcher.h`, `filewatcherlinux.cpp`): `auto watchTree(const std::filesystem::path& root, Changed
   changed) -> void;` watches every directory under a root, adds a directory created under it and drops one removed, and reports every file that
   changed under it (not only the files asked for), with the same settling and the same polling when inotify is out of watches. The scanner
   has a `FileWatcher` of its own.
3. **The scanner** (`src/asset/server/assetscanner.h/.cpp`): at start, on a thread of its own, walks the roots and lists each file; then takes
   the watcher's reports. Each change steps the catalog's generation and is published.
   ```cpp
   struct UsdFacts {
       std::string doc;
       std::string defaultPrim;
       std::string kind; // authored on the default prim in this layer: component, assembly, group, subcomponent, or empty
       std::string upAxis;
       double metersPerUnit = 0.0;
       std::vector<std::string> sublayers;
       std::vector<std::string> references;
       std::vector<std::string> payloads;
   };
   struct CatalogEntry {
       std::string path; // relative to the server's directory: an asset id
       std::string type; // a pack rule's name, or "none"
       uint64_t size = 0;
       int64_t modifiedNs = 0;
       std::optional<UsdFacts> usd; // a USD file, once read
       std::string error;           // why the USD file couldn't be read
   };
   ```
4. **The scanner program** (`src/apps/scannerusd.cpp`, `src/asset/scan/usdscan.cpp`; `build.cpp` as `ngen-packer-usd` is, OpenUSD in its
   C++20 file): `ngen-scanner-usd <file>...` prints one JSON line per file (`{path, usd}` or `{path, error}`). The scanner runs it on the USD
   files without facts, 64 at a time, one run at a time, through `runProcess`; a file whose run crashed is read alone, so one broken file
   fails only itself.
5. **Methods and topic** (`assetserver.cpp`, answered on the calls thread as `asset.cache` is):
   - `asset.catalog {offset?, limit?, under?, match?, type?}`: a page of entries, sorted by path, with the generation;
   - `asset.catalog.dir {path}`: one directory's subdirectories (with their file counts) and files, for a tree;
   - `asset.catalog.entry {path}`: one entry;
   - topic `asset.catalog.changed {generation, added, removed, changed}` (paths).
6. **The Asset Browser** (`src/editor/editorassetbrowser.h/.cpp`, `AssetBrowser`; declared and drawn in `editorpanes.cpp` beside Assets): reads
   the catalog through `EditorAssets`' connection to the server (`asset.catalog.dir` for each directory opened, `asset.catalog.entry` for the
   selection), and asks again for what `asset.catalog.changed` names. It shows the roots as a tree with each file's type, a filter and type
   chips; the selected file's size, time and type, and for a USD file its facts, each sublayer, reference and payload selecting that file; and
   Open for a USD file, which opens it through `EditorSession::open`. Methods `assetbrowser.view {select?, filter?, types?}` and
   `assetbrowser.open {path}`, and a record `assetbrowser`.
7. **README and glossary**: `src/asset/README.md` (the scanner and the catalog, the scanner program, where they sit beside packing and change
   notices), `src/editor/README.md` (the Asset Browser), `GLOSSARY.md` (*asset scanner*, *asset catalog*, *Asset Browser*).

## Visibility

- Record `catalog` on the asset server: the roots and excludes from `pack.cpp`, files by type, USD files read, waiting and failed, the scanner
  program's runs and their time, the last walk's time, the generation, the trees watched and polled, and the changes since start.
- Methods `asset.catalog`, `asset.catalog.dir`, `asset.catalog.entry`; topic `asset.catalog.changed`.
- The editor's Asset Browser pane, its method `assetbrowser.view` (as built; `assetbrowser.open` was built and then removed, `scene.open` being
  the same), and its record `assetbrowser` (the directories open, the selection, the filter, the catalog's generation it shows).
- The log (category `Asset`, as built: the log's rule adds a category only when none fits, and `Asset` is the asset server's): `CatalogRootsRead`,
  `CatalogScanned` (files, USD files, directories, ms), `CatalogChanged` (added, removed, changed), `CatalogUsdRead` (once the files waiting are
  read: files, runs, failed, ms), `CatalogUsdFailed` (path, error), `CatalogRootRefused`.
- Console command, as built: `assetbrowser-view`.

## Verification

- With `pack.cpp`'s roots at `assets`: the `catalog` record's counts by type equal `fd --no-ignore` over `assets/` by extension, and the walk's
  time is logged.
- Every USD file under `assets/tests/` has facts: each test scene's `scene.usda` its `doc` and `defaultPrim`, `composition_references_payloads`
  its references and payloads, `composition_layer_strength` its sublayers. A layer that can't be read has its error, and the others in its run
  have their facts. (As built: `broken_scene`'s layer reads, since what it names isn't opened, so a broken layer is written for the check.)
- No packing: after the scan with no client connected, the `packs` record has no packer run and the `cache` record is as before; the
  `assets` record lists nothing asked for.
- Live: a USD file written under `assets/tests/` with `kind = "component"` on its default prim appears with that kind, a change to its `doc`
  shows, and its removal takes it out, each within a second and with an `asset.catalog.changed` to a subscriber (as built, a second one names the
  file in `read` when its facts are read); a directory created under a root and a file in it appear too.
- A view opening a scene while the scanner reads USD files is answered as fast as with the scanner idle (the `requests` record's times), since
  the scanner program never runs in the pack queue.
- A server built with no roots lists nothing, says so in its `catalog` record, and serves assets as before.
- The editor's Asset Browser lists the test scenes in a tree, shows a scene's doc, and Open opens it as the scene (the editor's `editor`
  record names it, and the hosted view's `status.scene` its edits layer).

## Outcome

Built as planned, server half then editor half. What the build added or changed:
- **One OpenUSD thread in the scanner program** (`WorkSetConcurrencyLimit(1)`). Measured on 512 Caldera layers: 0.23 s on one core, against
  0.5 s and 3.4 s of CPU on OpenUSD's default threads. So **256 files a run**, not 64: a run's start-up (about 60 ms) was most of a 64-file run.
- **Roots follow links to directories**, each directory once, so `assets/caldera` and `assets/streamtest-world` are in this repository's
  catalog. Names starting with `.` are left out, as `fd` leaves them out.
- **The topic has `read`** for USD files whose facts arrived, apart from `changed` (on disk), and `walked: true` once the walk at start finished;
  the answers carry `walked` too.
- **`asset.catalog.entry` has a waiting USD file read next**: on a fresh server Caldera's 108,891 layers come first in path order, and a test
  scene selected in the Asset Browser waited 100 s for its facts.
- **`globMatch`** moved to `src/asset/server/globmatch.h`, shared by the test aid's delays and `asset.catalog`'s `match`.
- **The Asset Browser's answers count by generation**: a change can be heard before an answer made before it, so an answer is current only when
  its generation is the change's or later.
- **A review against what the engine had** took out what the first build repeated:
  - `ngen-scanner-usd` reads a layer's metadata, resolves asset paths and walks prim specs with the USD packer's code, moved to
    `src/asset/pack/usd/usdlayer.*` (`readLayerHeader`, `resolveAssetId`, `forEachSpec`);
  - the roots are walked once: the scanner's walk has the watcher watch each directory it lists (`FileWatcher::watchDirectory`), where the
    watcher first walked the trees itself (`watchTree`) and the scanner again;
  - `assetbrowser.open`, its console command and `AssetBrowserOpened` are gone, `scene.open` being the same;
  - the browser's answers come through `EditorAssets::call` on the main thread, not a queue of its own;
  - any change makes everything the browser holds not current, where it first worked out the folders a change names;
  - the scanner's types come from the server's `ruleByExtension`, its run is listed by the server's `runListed` as packers are, `splitLines`
    is the server's, and the editor's `toggleChip`, error colour and `shortBytes` are shared (`uistyle`, `editortext.h`).
- **A second review** fixed what the first build got wrong:
  - an overflow of inotify's events drops every watch before the roots are walked again (a directory replaced meanwhile was left with a dead
    watch), and logs it; a watched directory replaced (a link pointed elsewhere, a directory renamed over it) is watched again as what is
    there now;
  - the watcher's thread reads the disk without the catalog's lock; the scanner's thread is joined before its watcher is stopped, and the
    watcher started before the thread; a directory that can't be read further ends its listing instead of throwing;
  - a crashed run reads the first file it didn't print alone and the rest in one run, not each alone; a scanner program that can't start
    leaves the files waiting and says so once (`programError` in the record);
  - `asset.catalog.changed` carries counts, not paths;
  - the browser reads answers into rows once, draws only the rows in view (`ImGuiListClipper`), opens a selection's folders only below a
    root, holds a failed listing until the next change, and scrolls only to a file selected outside the tree;
  - the method registry leaves out a parameter given as `null`, as its check already took it;
  - the Assets pane's cache calls go through `EditorAssets::call`; `asset.cache` and `asset.catalog` share their paging (`pageparams.h`);
    the USD programs share their exit (`exitWithoutUsdTeardown`); the panes share `copyText`, `clockText` and `dateText`;
  - whether the Assets, Asset Browser and Console panes' details are open is kept in the layout file (`PaneSet::keepValue`).

Checked on 2026-12-28, the server in the repository root, the editor windowed with a layout file of its own:
- **Counts**: 141,890 files, the same as `fd --no-ignore -L -t f . assets`; 116,963 USD (63,915 `.usd`, 45,552 `.usda`, 7,496 `.usdc`), 2,741
  textures (2,157 `.jpg`, 584 `.png`), 2 `exr`, 2 `copy`, 22,182 `none`. The walk takes 0.3 s and watches 7,111 directories; the USD files
  are read in 104 s, 85 s of CPU, 457 runs, none failed.
- **Facts**: all 33 test scenes' `scene.usda` have their doc, `defaultPrim` `World`, up axis `Y` and units 1; `composition_references_payloads`
  names `crate.usda` and `tower.usda`, `composition_layer_strength` its three sublayers, `broken_outside_reference` the path as authored
  (`../../../../outside.usda`). A layer written broken has the parser's error, and the other file in its run its facts.
- **No packing**: after the scan, the `packs` record has no task, `status.packerRuns` is 0, and the `cache` record's counts are as before.
- **Live**: a layer written with `kind = "component"`, its doc changed, its removal, and a directory created with two files and removed, each in
  the catalog and on the topic about 100 ms after; the same through `--watch=poll` in a scratch directory, within the poll's second.
- **Requests not slowed**: Sponza's requests answered in 1.9–2.0 s each while the scanner read, and 1.7–2.9 s with it idle (the same
  requests; the time is the server's own for those assets, not the scanner's).
- **Roots**: `../outside` and `missing` refused with `CatalogRootRefused`, `assets` listed; no roots lists nothing and says so.
- **Stop**: SIGINT during the read stops the server in 100 ms, no `ngen-scanner-usd` left.
- **The Asset Browser**: the tree opened to a selected scene with its doc; Open (then `assetbrowser.open`) opened
  `composition_layer_strength/scene.usda` and `strong.usda` (the editor record's scene, the hosted view's `status.scene` its edits layer); the
  filter `crate` matched 640, 500 listed; a file added under an open folder was listed and its facts shown, its removal shown as not listed; a
  restart of the server had the browser list everything again.
- **After the review**, in a scratch directory whose `assets` links this repository's: the USD packer's output byte-identical for seven layers
  and their 18 mesh and material packs (against the cache); `ngen-scanner-usd`'s facts equal to the first build's for the 62 layers under
  `assets/tests/`; 141,890 files listed, 6,712 directories watched (the 6,711 `fd` lists and the root; the first build watched hidden ones
  too); a file added and changed, a nested directory created with files, a file written into the new directory, and its removal, each in the
  catalog (watches 6,712 to 6,714 and back); the same through `--watch=poll`, each reported once; `ngen-scanner-usd` in `status.packers`
  while it runs; the editor's open folders current after a change; SIGINT during the read stopping the server with no scanner left.

## Deferred / follow-ups

- **The facts kept between runs** (a file in the server's cache directory, by path, size and time): when reading a large tree's USD files at
  every start is too slow. With Caldera and the stream test world linked under `assets/`, it is 104 s of one core at every server start, the
  facts of a file nobody asked for arriving last.
- **Who uses what**: the references between layers as a graph, and the layers nothing references; when composing scenes from assets in the
  editor starts.
- **A picker in the view** reading the catalog; when the view is used without the editor.
- **Opening other files** from the Asset Browser (a texture in a viewer); when one is wanted.
- **Thumbnails** of scenes and assets; when the Asset Browser needs them.

## Open questions

- None.
