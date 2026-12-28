# 114. The asset server keeps an asset catalog of the roots `pack.cpp` names, live, with USD facts a scanner program reads without packing

Date: 2026-12-28

## Status

Accepted

## Context

The asset server knew what it had been asked for (its cache, each asset's steps) and nothing of what could be asked for: `pack.cpp` lists
types, not assets ([ADR 57](0057_asset_change_notices.md) watches only the sources of what a client received). The editor's File > Open took a
typed path, the planned test runner was to glob `assets/tests/*/expect.json`, and an agent listed directories with `fd`. Opening scenes and
assets from a browser, and listing tests, need the files under the project's asset directories and, for a USD layer, what it is (its doc, its
default prim and kind, the files it names) before it is opened.

The asset server links no OpenUSD; only the USD packer and the editor do. Packing a USD file to learn its doc packs its meshes and materials
too.

## Decision

Decided with Henrik on 2026-12-27 ([plan_asset_scanner.md](../plan_asset_scanner.md)).

- **The asset scanner is part of the asset server** (`AssetScanner`), and its result is the **asset catalog**: it shares the server's root, and
  the catalog is current while the server runs. The editor's pane that browses it is the **Asset Browser**; the server's part keeps its data
  names (`catalog` record, `asset.catalog*` methods, `asset.catalog.changed` topic).
- **The roots are authored in `pack.cpp`** (`scanRoots`), beside the pack rules, as the project's description of what its server serves. No
  roots, no catalog.
- **The catalog is live**: each directory the scanner's walk lists is watched (`FileWatcher::watchDirectory`, a watcher of the scanner's own),
  and a change is in the catalog and on the topic within a second.
- **A file is typed by the pack rules**: the name of the rule whose extension it has, or `none`.
- **A USD layer's facts are read by a program, not packed**: `ngen-scanner-usd` opens each layer with Sdf alone (no stage, nothing it names
  opened) and prints JSON; the server runs it 256 files a run, one run at a time on the scanner's thread, never in the pack queue. The facts are
  the layer's own: `kind` is what it authors on its default prim, not what composition gives it.
- **Opening a USD layer from the Asset Browser opens it as the editor's scene**, as `scene.open` does; File > Open is unchanged, and other
  files are shown only.
- Rejected:
  - *discovery* as the name (taken by `.ngen-discovery/`), *index* (the scene's and the GPU scene's), *Asset Browser* for the server's part;
  - a scanner program of its own, or each tool scanning for itself: the rules and roots repeated in each;
  - a file at the server's root naming the roots (`assetscanner.json`): a second place the project describes its server;
  - the whole working directory minus excludes: the repository's `src/`, `external/` and `_out/` scanned until excluded;
  - a walk per request: no topic, so a pane would ask again to see a change;
  - OpenUSD linked into the server: its size, start-up and crashes in the server;
  - the editor reading the layers: only the editor would know the facts;
  - packing the USD files to read their facts: packs their meshes and materials too, and writes to the cache.

## Consequences

- Easier: a client lists what there is (the editor's Asset Browser, the test runner's `asset.catalog {match: "expect.json"}`, an agent) and
  hears of changes; a USD layer's doc and arcs are known before it is opened.
- Easier: a broken layer fails only itself: a run that crashes has its files read again one at a time.
- Harder: the facts are read again at every server start. With Caldera and the stream test world linked under `assets/`, that is 104 s of one
  core (85 s of CPU), files a client asks for first; keeping them between runs is a follow-up.
- Harder: the scanner watches every directory under the roots, 6,712 here, inotify watches beside those of the change notices.

## Verification

- Sources: [plan_asset_scanner.md](../plan_asset_scanner.md); [ADR 57](0057_asset_change_notices.md).
- Code: `ScanRoots` and `scanRoots` (`src/asset/pack/packrule.h`, `pack.cpp`); `AssetScanner` (`src/asset/server/assetscanner.*`);
  `FileWatcher::watchDirectory` (`src/asset/server/filewatcher.h`, `filewatcherlinux.cpp`); `UsdFacts` (`src/asset/scan/usdfacts.h`),
  `scanUsdLayer` and `startUsdScan` (`src/asset/scan/usdscan.*`), with what it shares with the USD packer (`readLayerHeader`, `resolveAssetId`,
  `forEachSpec`, `src/asset/pack/usd/usdlayer.*`), `ngen-scanner-usd` (`src/apps/scannerusd.cpp`); `AssetServer::runListed`; the methods and the `catalog` record in
  `AssetServer` (`src/asset/server/assetserver.cpp`); `AssetBrowser` and `registerAssetBrowserCommands` (`src/editor/editorassetbrowser.*`),
  `EditorAssets::call` and `takeCatalogChanges`.
- Differs from plan: 256 files a run, not 64, with OpenUSD on one thread (`WorkSetConcurrencyLimit(1)`: many threads cost eight times the CPU
  for half the time); the log's category is `Asset`, not a new `Scanner`; the topic carries `read` (facts arrived) apart from `changed`, and
  `walked` once; `asset.catalog.entry` has a waiting USD file read next.
- Documented in `src/asset/README.md`, "The asset catalog", and `src/editor/README.md`, "The tools".
