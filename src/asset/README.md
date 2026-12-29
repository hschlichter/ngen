# Assets

The asset system gets engine-ready data to the engine. Something requests an asset by id from `ngen-asset-server`; the server packs it if its cached
packed form is out of date, and streams the packed bytes over RPC to whoever asked. No client reads the server's files.

![Source files in the server's working directory, each packed by the packer its extension's rule names into the cache, streamed over RPC to the clients' AssetClients, with change notices back when a source changes; asset ids are paths and versions content hashes.](../../screenshots/asset_overview.svg)

**Packing** is the process inside it: one packer program per asset type turns a source file (shaders, textures, USD files) into its engine-ready
form, under the rules in the root `pack.cpp`. **Scanning** is the other: the asset scanner lists every file under the roots `pack.cpp` names as the
asset catalog, with each USD layer's own facts read by `ngen-scanner-usd`, and packs nothing ("The asset catalog", below).

| | |
|---|---|
| `assetclient.*` | `AssetClient`, the engine side of the stream |
| `assethash.h` | the content hash of a packed asset |
| `server/` | `ngen-asset-server`: requests, the cache (`assetcache.*`), the stream, running packers (`packjobs.*`), and the asset scanner (`assetscanner.*`) |
| `scan/` | what the asset scanner reads of a USD layer (`usdfacts.h`) and how `ngen-scanner-usd` reads it (`usdscan.*`, OpenUSD's Sdf, with what it shares with the USD packer in `pack/usd/usdlayer.*`) |
| `pack/` | packing: `packrule.h` (the rule type `pack.cpp` fills in), `packer.h` (what every packer program shares), the packed texture format (`packedtexture.*`) and the mip filter (`mipchain.*`), which the renderer uses too, the scene pack format (`scenepacktypes.h`, `scenepack.*`), and the USD packer (`usd/`) |

The asset system is separate from the build system. `ngen-build` builds the asset server and the packers as ordinary programs, and knows nothing
else about assets.

## Asset ids

An asset's id is its source path relative to the asset server's working directory, with forward slashes, as USD names assets: `shaders/gbuffer.mesh`,
`assets/textures/brick.png`.
A file can define more assets than itself: a packer may write **sub-assets**, each its own asset with the id `<file>#<fragment>`, packed by
the file's job. A USD file's meshes and materials are `assets/layered/base.usda#/World/Group/Own`: the file, `#`, the prim path in it.
The id never changes when the asset's content does. The asset's **content hash** is the hash of its packed file (FNV-1a 64, `assethash.h`), sent as
16 hex digits.

## Rules: `pack.cpp`

The root `pack.cpp` holds the project's pack rules, as `build.cpp` holds the build. It is compiled into `ngen-asset-server`, so a rule change takes
effect when the server is rebuilt and restarted. A rule (`pack/packrule.h`) names the file extensions it packs, the packer program, the parameters it
passes, and a version to bump when the output format changes:

```cpp
auto packRules(const std::string& config) -> std::vector<PackRule> {
    std::vector<PackRule> rules;
    rules.push_back(PackRule{
        .name = "shader",
        .extensions = {".vert", ".frag", ".comp", ".geom", ".task", ".mesh"},
        .packer = "ngen-packer-shader",
        .params = {
            {"optimize", config == "debug" ? "0" : "1"},
            {"debug_info", config == "gamerelease" ? "0" : "1"},
        },
        .version = 1,
    });
    return rules;
}
```

No asset is listed anywhere: any file with a rule's extension can be requested. An extension belongs to one rule; two rules claiming the same one
stop the server at start-up.

`pack.cpp` also names the directories the asset scanner lists (`scanRoots`, below "The asset catalog"): what the project's server serves, not a
list of assets.

## The asset server

`ngen-asset-server` (`src/apps/assetserver.cpp`, `server/`) is one binary per variant, `_out/<platform>/<config>/ngen-asset-server`. It is started
by hand and runs until Ctrl-C or SIGTERM:

```sh
./ngen-cli asset-server &                          # the set variant's
./_out/linux-vulkan/debug/ngen-asset-server &      # any variant's
./ngen-cli asset-server --watch=poll &             # poll the watched sources instead of inotify
./ngen-cli asset-server '--delay=assets/x/*.png:3000' &   # a test aid: hold answers for matching ids 3 s after packing
```

`--delay=<id pattern>:<ms>` (repeatable; `*` matches any run of characters) holds the answer for matching ids that long after packing, so a test
can see what a client does while an asset is missing. The server logs each pattern as a warning at start-up and each held answer, so a run
with it can't be mistaken for a normal one. `asset.delay.set {pattern, ms}` changes them while the server runs (0 ms removes a pattern), and
the `status` record lists them under `delays`.

**Its working directory is the root.** Asset ids are relative to it, packers run in it, the cache is `.ngen-assets/` in it, and it registers in
`.ngen-discovery/` in it, as kind `asset` with its variant as the label; a view running in the same directory finds it. Nothing depends on where
the binaries are, except that the packers sit next to the server. It takes its variant (and so the rules' configuration) from the folder its binary
is in, `_out/<platform>/<config>/`. It uses nothing from `src/build/`: its own cache, its own job runner, and the RPC core.

![One asset.request from AssetClient through the server and a packer process to asset.data chunks and asset.ready, and a later edit's asset.changed](../../screenshots/asset_request.svg)

- **`asset.request`** `{ids: [...], have: {id: hash}, force}` answers at once with `{request}`. With `force: true` the server packs the
  assets even when its cache is up to date, each file's job once per request: the other ids of a file it forced (its meshes and materials)
  come from what that job wrote, and still say `packed: true`. Then each asset is answered on its own as it finishes:
  - `asset.data` `{request, id, hash, offset, total}` notifications, each with up to 1 MiB of the packed file as the frame's attachment, in order
  - then `asset.ready` `{request, id, hash, size, sent, packed, ms}`; `ms` is the server's time for it (the cache check, and packing when it
    ran, waiting for its file's job included); `packed` is true when a packer ran for it, false when the cache was up to
    date. An asset whose held hash (`have`) is current gets `asset.ready` with `sent: false`
    and no data.
  - or `asset.failed` `{request, id, errors, ms}`: no rule for the extension, no such file, an id outside the project, the packer's output when it
    failed, or a `<file>#<fragment>` id the file's job didn't write
- **`asset.changed`** `{ids: [...]}`, a notification the server sends by itself: the sources of these assets, which the connection received,
  changed (below, "Change notices").
- **`asset.cache`** `{ids}` answers the cache's entries for these asset ids (a sub-asset's is its file's, once), each with its packer, inputs,
  packed file and sub-assets listed; `{text, offset, limit}` a page of the entries whose id holds the text, case ignored, sorted by id, at most
  `limit` (500 by default, 5000 at most) from `offset`, each with its sub-assets counted (`subAssetCount`, as a layer of a large world has
  thousands), and `total` and `matched`. Either with `since`, the `generation` of an earlier answer, answers `{generation, unchanged: true}`
  when the cache didn't change. The `cache` record is the cache in numbers: a cache of a large world holds over a hundred thousand files
  with over a million sub-assets, hundreds of megabytes as JSON.
- **The calls thread.** `introspect.list`, `introspect.get`, `asset.cache`, the `asset.catalog` methods, `introspect.plot` and `introspect.profile` are answered on a thread
  of their own ("Calls" in the profiler, `AnswerCall` its zone), in arrival order, not on the I/O thread: they build JSON for a while, and
  the I/O thread reads every request and streams every client's assets meanwhile. `asset.request`, `asset.hello` and `asset.delay.set` are
  answered on the I/O thread.
- **`asset.hello`** `{process, pid}` answers `{connection}`: a client names itself, first on its connection (`AssetClient::connect` takes the
  program's name). The `clients` record, the steps below and the log (`client 4 is ngen-view 3195136`) say it in place of the connection's
  number; a client that doesn't is `client <connection>`.
- **Sub-assets.** An id with a `#` is served by its file's job: the rule is the file's, and the file is packed (once, for every id of it in
  flight) when it is out of date. One file is packed by one job at a time.
- **Bulk and shared.** A request's assets are packed in parallel on one worker per hardware thread. An id already being packed, for any client, is
  not packed twice; the result goes to every request that asked.
- **Streaming and flow control.** Chunks of different assets interleave, so a large asset doesn't hold back small ones requested with it. At most
  8 MiB of pack data is queued on a connection; the next chunk goes out as the queue drains, so a slow client is never dropped for a full queue.
- **Nothing packs without a request.** The server packs nothing at start-up and nothing by itself. An edit is packed by the next request for
  the asset; the server tells the clients that hold it that one is due (below). To have a whole scene packed ahead of a view, a client asks
  for all of it: `ngen-pack` (below).
- **Change notices.** For every asset a connection was answered for (sent, held or failed), the server watches the files it was packed from:
  the record's packer and inputs, the source and its depfile's files. It watches their directories (`server/filewatcher.h`, inotify on Linux),
  so a save through a rename is seen; a directory inotify can't watch (out of watches) is polled once a second, and `--watch=poll` polls them
  all. Changes are gathered for 100 ms and checked with the cache's up-to-date test, so a touch or a save of the same bytes says nothing.
  A changed file is hashed once per notice (`AssetCache::FileHashes`), however many asset ids were made from it: a USD file's 145 on Sponza
  took 92 s hashed once each, and takes 0.5 s.
  Each connection holding an asset that is out of date gets one `asset.changed` with those ids, every id of the file it holds (a USD file's
  layer pack, meshes and materials together). A connection whose last answer for an id was a failure is also told when the source goes back to
  what the cache holds (a broken edit undone). The server packs nothing for a notice: a client that still wants the asset requests it. A
  connection is watched until it closes. The log has `AssetChanged` (files, assets, clients told, files hashed and the check's time, `ms`) and a
  line for changes that tell nobody.
- **Each asset's steps.** The server keeps, for every asset id asked for since it started (up to 20,000, the longest unasked going first),
  the steps it took, in the order the server took them, each numbered (`seq`, one count for the server) with its time, the client and request it
  was for, and what it says:
  - `queued` for a worker (`forced` for a repack), or `waiting` on the same id already queued for another request;
  - `checking` (a worker checks the cache, or waits for its file's job), then `packing` (`packer`) when it runs one;
  - `up to date`, `packed` (`ms`, `hash`, `packer`) or `failed` (the last error); when a packer ran, its CPU time (`cpuMs`, user and system,
    from `wait4`) and peak resident memory (`maxRssBytes`);
  - `delayed` (`ms`) while the test aid holds its answer;
  - per client: `streaming` (`bytes`, as it is queued to the connection), then `sent`; `held` when the client had that hash; `failed` when its
    packed file can't be read;
  - `changed` (`files`) when its sources changed on disk after a client received it.

  The `assets` record gives each asset's state (its last step), its last pack's `outcome`, packer and size, and its last 32 steps, newest
  asset first, with the newest `seq` and the clients' names. The topic **`asset.activity`** carries each step as the server takes it
  (`{seq, unixMs, id, state, connection, request, client, pid, detail}`), in `seq` order; a client subscribes with `rpc.subscribe`
  (`src/rpc/README.md`, "Topics"), then reads the record, and drops the steps the record already had. A request's flow in steps is the server's
  flow: `onAssetRequest` and `subscribe` (queued, waiting), a pack worker (checking, packing, the outcome, delayed), `deliver` and `pump` (streaming,
  sent, held), the file watcher (changed). ngen-editor's Assets pane shows them as they happen.
- **The log.** The server's log is its log (`server/assetlog.h`), printed one timestamped line per event like every process's: its
  rules and cache at start-up, clients connecting and leaving, each request with its asset count, per asset whether it was up to date, packed (time, the packer's CPU time and peak memory, size, inputs, hash) or failed
  (with the packer's output), and per request a summary when it is done (time, assets sent and bytes, held, failed). Redirect it to a file to keep
  it: `./ngen-cli asset-server > /tmp/asset-server.log 2>&1 &`. Every line is a log event (category `Asset`, type `Message`, the line in
  `text`), streamed like any process's log (`src/log/README.md`), so `ngen-introspect` shows it next to the view's events. A request
  that fails (refused, no rule, no such file, the packer failed, and the packer's output) is a warning, on stderr; the rest is info, on stdout.
- **The profiler** (`src/profile/README.md`): the server's threads are tracks (Main, RPC I/O, Log I/O, Pack N, File Watcher, Cache Saver,
  Scanner);
  a request (`AssetRequest`), a pack task (`Pack`, and inside it a zone named after the rule), the wait for a packer process (`PackerRun`, group
  Wait), the cache's records and saves, deliveries and pumping are zones. It has the `profile` and `zones` records and answers
  `introspect.profile` (a Chrome trace of its history), and starts Tracy's client at launch. A packer is profiled too (a zone per stage: read,
  write, the USD packer's specs, meshes, materials and meshlets), but runs for milliseconds and starts Tracy only when `NGEN_TRACY=1` is set
  in the server's environment, which its packers inherit; its zones reach nothing else.
- **Records** (`introspect.list`, `introspect.get`; [`src/introspect/README.md`](../introspect/README.md)): `status` (pid, variant, clients,
  tasks running and queued, `packerRuns`, the number of packer processes run so far, and `packerCpuMs`, their CPU time; `packers`, the packer
  processes running now (`pid`, `asset`, `packer`, `ms` so far), each listed from its spawn until `wait4` reaps it, and the asset scanner's
  run of `ngen-scanner-usd` among them (its first file and how many more as `asset`); `catalogUsdLeft`, the USD files the catalog has still to read; `watchedDirectories` and
  `polledDirectories`, `changeNotices` sent, `callsAnswered` and `callsQueued` on the calls thread, and `rpc`: the messages too large to send
  (`tooLarge`) and the connections closed by why (`closed`: `peer`, `stopped`, `queueFull`, `writeFailed`, `badFrame`); each message not sent
  is logged as `RpcNotSent`, each connection the server closed on its own as `RpcDisconnected`, a warning with its reason), `rules`, `cache` (the cache in numbers: its `records`, `subAssets`, the packed
  files' `outputBytes`, the records `byPacker` and its `generation`; `asset.cache` gives the entries), `requests` (in flight and recently finished) and `clients` (bytes
  queued and peak queued, assets waiting to stream, `received`, the assets it is watched for, and the `process` and `pid` it named), `assets`
  (each asset's steps, above), `catalog` (the asset catalog, below), and `packs`: the pack tasks, one per asset
  id in flight, running (`checking` the cache or waiting for its file's job, `packing` while its packer runs) and `queued` for a worker, each
  with its request, whether it is forced, its packer, when it was queued (`queuedUnixMs`), how long it waited and has run; the last 200 that ran a packer or
  failed (`ms`, `packed` with the content hash, or the failure's last message); and how many were `packed`, `failed` and answered `upToDate`
  from the cache since the server started. ngen-editor's Assets pane shows the steps and the cache, its Processes pane the server and its
  running packers with what each costs (`src/editor/README.md`, "The tools"). For example
  `./ngen-cli introspect get asset packs`.

## The asset catalog

The **asset scanner** (`server/assetscanner.*`, `AssetScanner`) lists every file under the directories `pack.cpp` names, before anything asks
for one, and keeps the list current while the server runs: that list is the **asset catalog**. It tells a client what there is to ask for, which
the server otherwise knows only once asked (the cache, the steps). The scanner packs nothing and writes nothing to the cache: listing a file and
packing it are separate, and only a request packs.

![The asset catalog: pack.cpp's scanRoots names the roots; the asset server's Scanner thread walks them once at start, every file typed by the pack rules, and its own FileWatcher watches each directory the walk lists, settling changes 100 ms and walking again after an overflow; the catalog holds each file's path, type, size and time, a USD file's state and facts, and a generation stepped at each change; USD files wait in path order, the one asset.catalog.entry asks for first, and go 256 at a time, one run at a time and never in the pack queue, to ngen-scanner-usd, a process that reads each layer alone with Sdf on one thread and prints a JSON line of facts per file; clients read it through asset.catalog, asset.catalog.dir and asset.catalog.entry and the topic asset.catalog.changed: the editor's Asset Browser, and ngen-test and the Tests pane listing the tests](../../screenshots/asset_catalog.svg)

```cpp
auto scanRoots(const std::string& config) -> ScanRoots {
    return ScanRoots{
        .roots = {"assets"},
        .exclude = {},
    };
}
```

- **The roots** (`scanRoots` in `pack.cpp`, `ScanRoots` in `pack/packrule.h`) are directories relative to the server's working directory, as asset
  ids are, and `exclude` paths under them to leave out. A root that isn't a directory below the server's directory is refused (`CatalogRootRefused`,
  a warning) and the others listed. No roots, no catalog: the methods answer empty, and the server serves assets as before.
- **What is listed.** Every file under a root, links to directories followed (each directory once, however many paths reach it), with its
  **type**, the name of the pack rule whose extension it has or `none`, its size and its modification time. A file or directory whose name
  starts with `.` is left out, as is anything under an `exclude`. The path is the file's asset id.
- **Live.** The scanner's thread walks the roots once at start, and has a `FileWatcher` of its own watch each directory it lists, before
  listing it (`watchDirectory`: every file in it is reported, and every directory created or removed in it), through inotify, or polled once a
  second when inotify is out of watches (`--watch=poll` polls them all). A file added, changed or removed, a directory created (walked and
  watched the same way) or removed (its files and watches with it), is in the catalog after the watcher's 100 ms of settling, on the watcher's
  thread, the disk read without the catalog's lock. A directory watched that is replaced (a link pointed elsewhere, a directory renamed over
  it) is watched again as what is there now. If inotify's events overflow, every watch is dropped and the roots are walked and watched again.
  Each change steps the catalog's `generation`.
- **USD facts.** A USD file is read for what it says about itself, by `ngen-scanner-usd` (`src/apps/scannerusd.cpp`, `scan/usdscan.*`): the layer
  alone, with OpenUSD's Sdf (`SdfLayer::FindOrOpen`), no stage, nothing it names opened. Its facts (`scan/usdfacts.h`, `UsdFacts`) are the layer's
  `doc`, `defaultPrim`, the `kind` authored on the default prim in this layer (not what composition gives it), `upAxis`, `metersPerUnit`, and the
  `sublayers`, `references` and `payloads` its prim specs name (in variants too), each an asset id resolved against the layer's folder as the USD
  packer resolves it (the two share `pack/usd/usdlayer.*`: the layer's metadata, `resolveAssetId`, `forEachSpec`), or the path as authored when it
  doesn't resolve below the server's directory; and OpenUSD's `warnings` while reading it. A layer that can't be read has an `error` in place of
  facts.
- **How they are read.** The scanner's thread runs the program on the USD files waiting, 256 a run (`usdFilesPerRun`), one run at a time, as the
  server runs a packer (listed in the `status` record's `packers` while it runs), but never in the pack queue: a client's request never waits behind
  it. The program prints one JSON line per file and runs OpenUSD on one thread (`WorkSetConcurrencyLimit(1)`): on Caldera's layers, many threads cost
  eight times the CPU for half the time. A run that crashes has the first file it didn't print read alone, as the file it crashed on, and the files
  after it in a run of their own, so a broken file fails only itself. Facts are kept in memory with the file's size and time; a change to either has
  the file read again, and facts read from a file that changed during the run are dropped. Files are read in path order, but one `asset.catalog.entry`
  asks for is read next. On this repository's `assets/` (Caldera and the stream test world linked in) the walk lists 141,890 files and watches 6,712
  directories in about 1 s, and the 116,963 USD files are read in 104 s, 85 s of CPU.
- **Methods**, answered on the calls thread:
  - `asset.catalog {offset?, limit?, under?, match?, type?}`: a page of entries sorted by path (500 by default, 5000 at most), those under a
    directory, of a type, or matching a pattern (`*` any run; with a slash it is matched against the whole path, without one against the file's
    name: `{match: "expect.json"}`), with `total`, `matched`, `generation` and `walked` (the walk at start finished). Entries carry `path`,
    `type`, `size`, `modifiedNs`, and for a USD file its `state` (`waiting`, `read` or `failed`) and `error`; their facts come from
    `asset.catalog.entry`.
  - `asset.catalog.dir {path}`: one directory's files (as above) and subdirectories, each with the files under it; `""` lists the roots.
  - `asset.catalog.entry {path}`: one entry with its `usd` facts, or `entry: null` when the catalog doesn't list it.
- **The topic `asset.catalog.changed`** `{generation, added, removed, changed, read}` (counts): how many files were added, removed or changed
  on disk, and how many USD files had their facts (or error) read; `walked: true` once, when the walk at start finished (everything before it
  is new). A client subscribes with `rpc.subscribe` and asks again for what it shows; the answers carry the `generation` they were made at.
  ngen-editor's Asset Browser does (`src/editor/README.md`). The paths are in the log's `CatalogChanged`.
- **The `catalog` record**: the roots, excludes and those refused, the program, whether the walk at start finished and its time, the
  `generation`, the files and the files `byType`, the USD files read, waiting, reading and failed, the program's runs with their time and CPU
  time, `programError` when it can't be started (no USD file is read then, until the server restarts), the directories watched and polled,
  and the files added, removed and changed since the walk.
- **The log**: `CatalogRootsRead` (the roots), `CatalogScanned` (files, USD files, directories watched, ms), `CatalogChanged` (added, removed,
  changed), `CatalogUsdRead` once the USD files waiting are all read (files, runs, failed, ms), `CatalogUsdFailed` (the file and why), and
  `CatalogRootRefused`; category `Asset`. The scanner's thread is `Scanner` in the profiler, with `CatalogWalk`, `ScannerRun` (group Wait) and
  `CatalogChange` zones.

The catalog is the server's view of its roots, beside two others: the cache holds what was packed, and change notices tell a client that what
it holds changed. The scanner's watcher and the change notices' watcher are separate instances, so each reports what it was asked for.

## The cache

`.ngen-assets/<platform>/<config>/` in the server's working directory is its cache: packed files at `<asset id>`, and `.ngen-assetcache`, which records
per asset what it was packed
from (`server/assetcache.*`):
- the job key: the rule's name, version, parameters and packer name
- the packer binary
- the source and every file in the packer's depfile
- the packed file

![The up-to-date check: the job key, then per recorded file size and mtime, then the content hash; any mismatch repacks](../../screenshots/asset_cache_check.svg)

A job's sub-assets are kept in its record, each with its packed file: they share the job's packer and inputs, and are up to date when
those are and their own file is. When the file is packed again, its new list replaces the old one.

The cache file is rewritten through a temporary file and a rename at most once a second while records change, and when the server stops.
A record lost to a crash in between only means that asset is packed again.

Each file is recorded with its size, modification time and content hash. An asset is up to date when its job key matches and every recorded file
still has the same contents; unchanged size and modification time skip re-hashing. So a request repacks an asset when its source, a file it
includes, the packer binary or its rule changed, and otherwise streams the cached file.

## The packer contract

A packer is a standalone program (`src/apps/packer<type>.cpp`) run with the same arguments by every job, with no shell:

```
<packer> --rule <name> --rule-version <n> --asset <id> --source <id> --out <cache>/<id> --depfile <cache>/<id>.d [--param key=value]...
```

It reads `--source`, writes the packed asset to `--out`, and writes a Make-format depfile listing every file it read to `--depfile`. It exits
nonzero, with a message on stdout or stderr, when it fails. What it prints on stdout when it succeeds is a warning, in the server's log.
`pack/packer.h` parses the arguments.

A packer with sub-assets writes each to `subAssetPath(out, fragment)` (`<out>#<fragment>`, `/` replaced by `.`) and lists them in
`<out>.outputs`, one `<id>\t<file>` line each (`writeSubAssets`). The server records what the list names, and only that.

| Program | Packs | Output |
|---|---|---|
| `ngen-packer-shader` | GLSL with `glslc`: `optimize` (0 = `-O0`, 1 = `-O`) and `debug_info` (1 = `-g`); glslc's depfile gives the `#include`s | SPIR-V |
| `ngen-packer-texture` | `.png .jpg .jpeg`: decoded with stb_image, the full mip chain built with `pack/mipchain.h` (2×2 box filter, colour averaged in linear space), written as a packed texture (`pack/packedtexture.h`): a 28-byte `NGTX` header (version 2, format, width, height, mip levels, irradiance floats) and every level, level 0 first, tightly packed | RGBA8 sRGB, all mips |
| `ngen-packer-exr` | `.exr` (a dome light's lat-long sky): decoded with tinyexr (`external/tinyexr`, through stb's zlib; the only packer that links it) to linear RGB, written as a packed texture with one level and its irradiance as a lat-long dome: 9 spherical-harmonic coefficients per channel, convolved with the cosine lobe, in the image's frame (pole +Z, UsdLux's lat-long), in the irradiance block after the header | `Rgb9e5` (HDR, Vulkan's E5B9G9R9), one level, irradiance |
| `ngen-packer-usd` | `.usda .usdc .usd`, one job per file (below) | a layer pack, and a mesh or material pack per prim that defines one |
| `ngen-packer-copy` | `.hdr`: the source's bytes, unchanged, for assets the engine still reads in their source format. A clone (`FICLONE`) where the filesystem has one (btrfs, XFS), so the cache shares the source's blocks; a byte copy elsewhere | the source |

![The packed texture format: the 28-byte NGTX header, the optional 27-float irradiance block, the levels, and the Rgb9e5 texel's bits](../../screenshots/asset_packed_texture.svg)

## Scene packs

`ngen-packer-usd` (`src/apps/packerusd.cpp`, `pack/usd/usdpacker.*`) packs one USD file, and reads nothing from any other: its depfile names the
file alone, so editing one file of a scene repacks that file only. A file's outputs are:

![One USD file packed by ngen-packer-usd into its layer pack, mesh and material packs, the outputs list and the depfile; other files are named as asset ids](../../screenshots/asset_usd_outputs.svg)

- **The layer pack**, the file's own asset: the opinions the file authors, read as written (Sdf, no composition). Its up axis, meters per unit,
  default prim and sublayers (asset ids), and per prim spec: its path, specifier, type, API schemas, `active`, `instanceable`, kind, the attributes
  the engine reads (`xformOp:*` and `xformOpOrder`, `visibility`, `purpose`, `extent`, `extentsHint`, `lod:*`, `streaming:*` (a streaming heuristic's unload thresholds), `thresholds`, `blendThresholds`,
  `projectionMethod`, `center` (a distance heuristic's), `inputs:*` outside shading prims, a material's own `inputs:*` (its interface), and a PointInstancer's `positions`,
  `orientations`/`orientationsf`, `scales`, `protoIndices`, `ids` and `invisibleIds`), the relationships (`material:binding*`, `lod:heuristics`,
  `boundingVolume`, `prototypes`), its references and payloads (asset id and prim path; an empty id is a reference inside the file), the number of
  `points` it authors, and the mesh and material assets it defines. Asset paths are resolved to asset ids, against the file's folder. Each prim's
  `variantSetNames` and `variants` selections are kept, and a spec inside a variant is a prim spec of its own at its variant path (`/asset{shape=a}`,
  `/asset{shape=a}Geom`), nested variants included. The attribute names are `isEngineAttribute` (`pack/usd/engineattributes.h`), which
  ngen-editor shares: the attributes a layer pack keeps are the ones it edits (`src/editor/README.md`).
- **A mesh pack per prim the file defines with geometry** (`def` of `Mesh`, `Cube`, `Sphere`, `Cylinder`, `Cone`): triangles with position,
  normal, display colour and texture coordinate (44-byte vertices), 32-bit indices, one submesh per `GeomSubset` (named by its path) and one for
  the faces no subset holds, the display colour, and the bounds. Then its meshlets (`pack/meshletbuild.cpp`, meshoptimizer, vendored): vertices
  bitwise identical are welded into one, each submesh's triangles are ordered for the vertex cache and split into meshlets of at most 64 vertices
  and 124 triangles, a submesh's meshlets a range of the mesh's, so a meshlet never mixes materials. A meshlet is its vertex indices (32-bit,
  into the mesh's vertices), its triangles (one 32-bit word each, three meshlet-local indices in the low bytes), a bounding sphere and a normal
  cone (meshoptimizer's 8-bit form). The renderer draws and culls meshlets (`src/renderer/README.md`, "Meshlets"); the index list stays for the
  CPU. Both steps are deterministic: a repack gives the same bytes.
- **A material pack per `def Material` that authors its surface network** (one whose network comes through a reference to another file is that file's
  material, as a mesh is the file's that defines it): the `UsdPreviewSurface` diffuse colour, constant or from a `UsdUVTexture` file (an asset id),
  and, when `opacityThreshold > 0`, the cutout opacity: a constant, or the texture file with the channel its output names (`r`, `g`, `b`, `a`; `rgb`
  reads `r`) and whether it is authored `raw`, and the threshold. Opacity below 1 with threshold 0 is translucency, which the engine doesn't draw: the
  material packs opaque, with a warning. A texture whose `file` is connected to one of the material's own inputs names that input
  (`baseColorTextureInput`, `opacityTextureInput`), its file the input's default here: the value where the material is used sets it.

Meshes and materials are read through a stage of the file alone: a copy of the layer with every sublayer and every reference and payload to
another file removed, so composition inside the file (internal references, node graphs) still applies and nothing outside it is read. One
defined inside a variant is read from such a stage with that variant selected (a session layer selects it), and its asset id is its variant
path (`<file>#/asset{shape=a}Geom`).

What the engine doesn't support is reported, not packed: a warning per prim in the layer pack, and on stdout, so in the server's log. Inherits,
specializes, relocates, layer offsets, collection-based bindings, time samples without a default value, value types the format has no
form for, asset paths that don't resolve, and an `over` that authors geometry (a mesh is packed from the file that defines it).

The format (`pack/scenepack.h`) is binary and little-endian: a 32-byte header (`NGPK`, the kind, the format version, the section count, and the
offsets of the string table and the section table), a string table, and a table of typed sections. Readers check every offset and index, and
return an error rather than read past the bytes. A change to the format bumps `scenePackFormatVersion` and the `usd` rule's version.

![The scene pack format: the 32-byte NGPK header, the string table, the section table's 24-byte entries, and the section ids per kind](../../screenshots/asset_scene_pack.svg)

`ngen-packdump` (`src/apps/packdump.cpp`) prints scene packs as JSON, from files or, with `--id`, fetched from its variant's asset server, which
packs them when needed; `--vertices` adds every vertex and index:

```sh
./_out/linux-vulkan/release/ngen-packdump --id assets/layered/root.usda assets/layered/base.usda
./_out/linux-vulkan/release/ngen-packdump --id 'assets/layered/base.usda#/World/Looks/Checker'
```

`ngen-pack` (`src/apps/pack.cpp`, `./ngen-cli pack <scene>...`) fills the cache with everything a scene can reach, so a view opens it without
waiting for packers. It is an ordinary client: from the root layer it follows what each pack names, requesting it in batches of 512 until
nothing new turns up. What a pack names is the format's to say, so it sits with it: `namedAssets` (`pack/scenepack.h`) lists a layer pack's
sublayers, references and payloads, meshes, materials and asset-valued attributes (such as a material input's texture), and a material
pack's textures; a change to what the format can name changes it in the same place. Nothing is composed, so every LOD level and every variant is packed, not only what a view would
reach. Each asset streams back as for a view (the bytes are dropped once read); the server's log and records show it as any client. It
prints its progress per batch and, at the end, the assets by kind, packed and from the cache, and every failure with the server's errors;
it exits 1 when one failed. The streamtest world: 2,745 assets (593 layers, 2,058 meshes, 24 materials, 70 textures) in 9.5 s from a
mostly warm cache, 8.3 GiB streamed.

```sh
./ngen-cli pack assets/streamtest-world/world/root.usda
```

`assets/layered/` is the test scene for what a single-file scene doesn't show: sublayers, references (one instanced, one inside the file), a
payload, a UsdLod root with payload levels, bindings on a parent and a child, visibility, a guide, a texture, and two arcs that warn.

## The client

`AssetClient` (`assetclient.h`, the `assetclient` library) is the engine side. `connect(variant)` finds the asset server of that variant and project
through discovery, and fails when none is running. `request(ids)` sends one `asset.request`; `wait(ids)` blocks until every request for each has been answered (`pending(id)` says
whether one isn't yet); `find(id)` returns the bytes and hash, as a shared pointer that keeps the content alive; newer content replaces it
when it is ready, and a failed request keeps it. `take(id)` moves them out of the client (a later request streams them again), `stats()` counts what
the client requested, received (packed or cached), failed and has in flight, and the bytes received (ngen-view's status bar shows them),
`log()` every id it requested, in order, with its state, how it arrived, its size, the times of its last request, first data and arrival,
and the server's time for it (ngen-view's Assets window and `assets` record show it), and
`errors(id)` gives
the reasons it failed. A new request for an id clears an earlier failure. `takeChanged()` returns the ids the server said changed
(`asset.changed`) since the last call; the client marks them stale in its log and requests nothing by itself.

ngen-view connects at start-up and exits with an error naming the server command when there is none. Once its renderer's passes have
registered their pipelines it requests their start-up shaders in one request, loads the scene meanwhile, and waits for them before the first
frame; the debug views' shaders are requested when a debug view is first turned on (`src/renderer/README.md`, "Pipelines"). The scene's packs,
meshes, materials and textures come through the same client (`src/view/README.md`). Each frame it takes the changed ids: shaders reload in the
renderer, the scene's assets are fetched again and the scene rebuilt.

`assetid.h` turns a relative path into an asset id (normalised; empty for an absolute path or one that climbs above the server's directory). The
view uses it for its scene argument, which is an id, and the USD resolver for every asset path.

## Adding a packer

1. Write `src/apps/packer<type>.cpp` on `pack/packer.h`: parse the arguments, read the source, write the packed asset to `--out` and the files read to
   `--depfile`.
2. Add a program target linking the `packer` library in `build.cpp`, and make `ngen-asset-server` depend on it.
3. Add a rule for its extensions in `pack.cpp`.
4. If it writes sub-assets, list them as the contract says; the server picks them up from the list.
