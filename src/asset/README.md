# Assets

The asset system gets engine-ready data to the engine. A client requests an asset by id from `ngen-asset-server`; the server packs it if its cached
packed form is out of date and streams the bytes over RPC. No client reads the server's files.

![Source files in the server's working directory, each packed by the packer its extension's rule names into the cache, streamed over RPC to the clients' AssetClients, with change notices back when a source changes; asset ids are paths and versions content hashes.](../../screenshots/asset_overview.svg)

- **Packing** turns a source file (shader, texture, USD layer) into its engine-ready form, one packer program per type, under the rules in the root
  `pack.cpp`. Only a request packs.
- **Scanning** lists every file under the roots `pack.cpp` names as the asset catalog, with each USD layer's facts, and packs nothing ("The asset
  catalog").

The asset system uses nothing from `src/build/`: `ngen-build` builds the server and the packers as ordinary programs.

## The asset server

```sh
./ngen-cli asset-server &                          # the set variant's
./_out/linux-vulkan/debug/ngen-asset-server &      # any variant's
./ngen-cli asset-server --watch=poll &             # poll the watched sources instead of inotify
```

`ngen-asset-server` (`src/apps/assetserver.cpp`, `server/`) runs until Ctrl-C or SIGTERM. **Its working directory is the root**: asset ids are
relative to it, packers run in it, the cache is `.ngen-assets/` in it, and it registers in `.ngen-discovery/` as kind `asset`, labelled with its
variant. A view in the same directory finds it. It takes its variant from its binary's folder (`_out/<platform>/<config>/`); the packers sit next to
it.

## Asset ids

An asset's id is its source path relative to the server's working directory, with forward slashes: `shaders/gbuffer.mesh`,
`assets/textures/brick.png`. `assetid.h` makes one from a path (empty for an absolute path or one above the root).

A form is an independent asset from the same source file. Each form has its own pack job and cache record.
The server passes the full ID as `--asset` and the file path as `--source`.
The `rules` record lists the allowed fragments in `forms`. Rules with forms do not produce secondary outputs.

- **Sub-assets**: a packer may write more assets from one file, each with the id `<file>#<fragment>`. A USD file's meshes and materials are
  `assets/layered/base.usda#/World/Group/Own`. A sub-asset is served by its file's job.
- **Content hash**: the id never changes with the content; the hash of the packed file does (FNV-1a 64, `assethash.h`, sent as 16 hex digits).

## A request

![One asset.request from AssetClient through the server and a packer process to asset.data chunks and asset.ready, and a later edit's asset.changed](../../screenshots/asset_request.svg)

- **`asset.request`** `{ids, have: {id: hash}, force}` answers `{request}` at once. Each asset is then answered on its own as it finishes:
  - `asset.data` `{request, id, hash, offset, total}` notifications, up to 1 MiB of the packed file each, as the frame's attachment;
  - then `asset.ready` `{request, id, hash, size, sent, packed, ms}`: `packed` when a packer ran, `sent: false` when `have` held the current hash;
  - or `asset.failed` `{request, id, errors, ms}`: no rule, no such file, an id outside the root, the packer's output, a missing sub-asset.
- **`force: true`** packs even when the cache is up to date, each job once per request.
- **`asset.hello`** `{process, pid}` names the client; the records and the log say `ngen-view 3195136` in place of a connection number.
- **Parallel and shared**: a request's assets pack on one worker per hardware thread. An id already being packed for any client is not packed twice,
  and each form has its own job.
- **Streaming**: chunks of different assets interleave, so a large asset doesn't hold back small ones. At most 8 MiB is queued per connection; the next
  chunk goes as the queue drains, so a slow client is never dropped.
- **Nothing packs without a request**, not at start-up and not on a change. To fill the cache for a whole scene, run `ngen-pack` ("Scene packs").

### Transfer memory

After a cache check or pack job, the server queues the file path, size and hash, not the file contents.
The transfer thread alternates between two queues. All connections share 8 MiB for packs up to 1 MiB and 256 MiB for larger packs.
Each client can reserve 4 MiB for small packs and 128 MiB for large packs. The worker skips requests that exceed the available share.
A pack above 128 MiB reserves that client's large share. The worker copies it to a temporary file in 1 MiB chunks.

The worker checks the size and hash before the first chunk. On a mismatch, the server checks the cache again under the same request.
After three retries it reports `asset.failed` and tracks the failure for change notices.
An active transfer keeps its own copy until the last chunk enters the RPC queue or the client disconnects.

The `clients` record separates pending file sizes (`pendingBytes`) from reserved memory (`activeBytes`, `peakActiveBytes`) and socket queues (`queuedBytes`, `peakQueuedBytes`).
Each row repeats the server totals (`serverActiveBytes`, `serverPeakActiveBytes`) and limits (`smallBudgetBytes`, `largeBudgetBytes`).
The client limits are `clientSmallBudgetBytes` and `clientLargeBudgetBytes`. Temporary storage for oversized packs is outside the memory budget.
These limits exclude packer processes, completed files in the client and GPU uploads.

### Change notices

For every asset a connection was answered for, the server watches the files it was packed from: the packer, the source and its depfile's files
(`server/filewatcher.h`, inotify on Linux, polled once a second where inotify is out of watches or with `--watch=poll`).

- Changes settle for 100 ms and pass the cache's up-to-date check, so a touch or a save of the same bytes says nothing. A changed file is hashed once
  per notice, however many ids were made from it.
- Each connection holding an out-of-date asset gets one **`asset.changed`** `{ids}`, with every id of the file it holds. A connection whose last answer
  was a failure is also told when the source goes back to what the cache holds.
- The server packs nothing for a notice: a client that still wants the asset requests it. The log has `AssetChanged`.

## The cache

`.ngen-assets/<platform>/<config>/` holds the packed files at `<asset id>` and `.ngen-assetcache`, which records per asset what it was packed from
(`server/assetcache.*`): the job key (the rule's name, version, forms, parameters and packer), the packer binary, the source and every file in its depfile,
and the packed file, each with size, time and content hash.

![The up-to-date check: the job key, then per recorded file size and mtime, then the content hash; any mismatch repacks](../../screenshots/asset_cache_check.svg)

An asset is up to date when its job key matches and every recorded file has the same contents; unchanged size and time skip the hash. So an asset
repacks when its source, an included file, the packer or its rule changes. Sub-assets share their file's record. The cache file is rewritten
through a rename at most once a second and at stop; a record lost to a crash only means a repack.

## Rules: `pack.cpp`

The root `pack.cpp` holds the pack rules, as `build.cpp` holds the build. It is compiled into the server, so a change takes effect when the server is
rebuilt and restarted. A rule (`pack/packrule.h`) names its extensions, its packer, the parameters it passes and a version to bump when the output
changes:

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

No asset is listed: any file with a rule's extension can be requested. Two rules claiming one extension stop the server at start-up. `pack.cpp` also
names the catalog's roots (`scanRoots`, "The asset catalog").

## Packers

A packer is a standalone program (`src/apps/packer<type>.cpp`, on `pack/packer.h`), run with no shell:

```
<packer> --rule <name> --rule-version <n> --asset <id> --source <path> --out <cache>/<id> --depfile <cache>/<id>.d [--param key=value]...
```

It reads `--source`, writes the packed asset to `--out` and a Make-format depfile of every file it read to `--depfile`, and exits nonzero with a
message when it fails; output on success is logged as a warning. Sub-assets go to `subAssetPath(out, fragment)` and are listed in `<out>.outputs`
(`writeSubAssets`); the server records only what the list names.

| Program | Packs | Output |
|---|---|---|
| `ngen-packer-shader` | GLSL with `glslc`: `optimize` (`-O0` or `-O`), `debug_info` (`-g`); glslc's depfile gives the includes | SPIR-V |
| `ngen-packer-texture` | `.png .jpg .jpeg` with stb_image; the full mip chain (`pack/mipchain.h`, 2×2 box in linear space) as a packed texture (`pack/packedtexture.h`) | RGBA8 sRGB, `#raw` and `#raw-normal` UNORM, all mips |
| `ngen-packer-exr` | `.exr`, a dome light's lat-long sky, with tinyexr; the source with irradiance or `#specular` with seven levels | `Rgb9e5` |
| `ngen-packer-usd` | `.usda .usdc .usd`, one job per file ("Scene packs") | a layer pack, mesh and material packs |
| `ngen-packer-copy` | `.hdr`: the bytes unchanged, a clone (`FICLONE`) where the filesystem has one | the source |

The material record reports an sRGB data texture as a diagnostic. The packer preserves the authored colour space.

Material inputs use the plain EXR ID even for raw values because RGB9E5 is already linear. RGB9E5 has no alpha channel.
The USD packer reads UV set names from the material on the mesh's own stage, including the selected variants.

The EXR rule packs two forms independently. The source ID gives the original image and its diffuse irradiance.
The `#specular` form contains seven RGB9E5 levels from 512 × 256 to 8 × 4.
The last level retains directional variation even at maximum roughness.

The first level resamples the source. For each later level, the packer evaluates 256 Hammersley samples of the GGX distribution per texel.
The filter uses roughness equal to the level index divided by six. It weights directions above the horizon by their cosine and normalizes the sum.

The default texture uses sRGB. The two UNORM forms use the same source bytes at level zero.
A source edit invalidates all forms. The next request for a form rebuilds only that form.

- `#raw` averages stored RGB values and rounds ties to the even byte.
- `#raw-normal` averages signed XYZ vectors and normalizes each result. A zero vector becomes positive Z.

Use `ngen-packer-texture --self-test` to check the filters.
`ngen-packdump --id '<image>#raw'` shows the format, dimensions, level count, payload bytes and final RGBA8 texel.

![The packed texture format: the 28-byte NGTX header, the optional 27-float irradiance block, the levels, and the Rgb9e5 texel's bits](../../screenshots/asset_packed_texture.svg)

**Adding a packer**: write `src/apps/packer<type>.cpp` on `pack/packer.h`; add a program target linking `packer` in `build.cpp` and make
`ngen-asset-server` depend on it; add a rule in `pack.cpp`; list sub-assets as above.

## Scene packs

`ngen-packer-usd` (`src/apps/packerusd.cpp`, `pack/usd/usdpacker.*`) packs one USD file and reads no other: its depfile names the file alone, so
editing one file of a scene repacks that file only.

![One USD file packed by ngen-packer-usd into its layer pack, mesh and material packs, the outputs list and the depfile; other files are named as asset ids](../../screenshots/asset_usd_outputs.svg)

- **The layer pack**, the file's own asset: the opinions the file authors, read as written (Sdf, no composition). Its up axis, meters per unit,
  default prim and sublayers, and per prim spec: path, specifier, type, API schemas, `active`, `instanceable`, kind; the attributes the engine reads
  (`isEngineAttribute`, `pack/usd/engineattributes.h`, which ngen-editor shares): `xformOp:*`, `xformOpOrder`, `visibility`, `purpose`, `extent`,
  `extentsHint`, `lod:*`, `streaming:*`, `thresholds`, `blendThresholds`, `projectionMethod`, `center`, `inputs:*`, `treatAsPoint`, and a PointInstancer's
  `positions`, `orientations`/`orientationsf`, `scales`, `protoIndices`, `ids`, `invisibleIds`; the relationships (`material:binding*`,
  `lod:heuristics`, `boundingVolume`, `prototypes`); references and payloads; the `points` count; and the meshes and materials it defines. Variant
  selections are kept, and a spec inside a variant is a prim spec at its variant path (`/asset{shape=a}Geom`). Asset paths become asset ids.
- **A mesh pack per prim the file defines with geometry** (`Mesh`, `Cube`, `Sphere`, `Cylinder`, `Cone`): 44-byte vertices, 32-bit indices, a
  submesh per `GeomSubset` plus one for the rest, display colour and bounds, and meshlets (`pack/meshletbuild.cpp`, meshoptimizer: at most 64
  vertices and 124 triangles, never mixing materials, with a bounding sphere and a normal cone; `src/renderer/README.md`, "Meshlets").
  Deterministic: a repack gives the same bytes.
  The mesh pack stores one UV stream. `ngen-packdump` shows its name in `uvSet` and the authored `texCoord2f[]` names in `uvSets`.

  The packer reads local materials before meshes. It tries the UV names from bound face subsets first, then the mesh binding.
  If none resolve, it tries `st`, `st0`, `st1`, `UVMap`, then other texture coordinate names in alphabetical order.
- **A material pack per `def Material` that authors its network.** Each surface input keeps its name, USD type, authored value, and any material
  interface connection. An absent input has no entry. An explicit zero stays zero.

  For a `UsdUVTexture`, the pack keeps the source output and effective channel separately. A scalar input connected to `outputs:rgb` uses red.
  The input diagnostic reports that conversion.

  The packer warns about a translucent material the engine draws opaque: an opacity without a threshold, unless `opacityMode` is `presence`, which
  the renderer blends as a decal (`src/renderer/README.md`, "Decals").

  The packer tracks visited input and output paths when it follows connections. A repeated path stops the search.
  The material pack keeps the diagnostic and the authored input value for a cycle or an unknown texture shader.

  Texture parameters include the file, colour space, wrap modes, fallback, scale, bias, one `UsdTransform2d`, and the primvar name when present.
  The `transform:` prefix distinguishes transform parameters from texture parameters. The packer follows node graph outputs.

  `ngen-packdump` shows these fields under `inputs`. `ngen-pack` follows each distinct texture dependency.
  The view still requests only colour and cutout images for rendering.

Meshes and materials are read through a stage of the file alone, with references to other files removed, so composition inside the file still
applies. What the engine doesn't support is reported, not packed: a warning per prim (inherits, specializes, relocates, layer offsets, collection
bindings, time samples without a default, unresolved asset paths, an `over` that authors geometry).

The format (`pack/scenepack.h`) is binary and little-endian: a 32-byte `NGPK` header, a string table and typed sections. Readers check every offset.
A format change bumps `scenePackFormatVersion` and the `usd` rule's version.

![The scene pack format: the 32-byte NGPK header, the string table, the section table's 24-byte entries, and the section ids per kind](../../screenshots/asset_scene_pack.svg)

- **`ngen-packdump`** (`src/apps/packdump.cpp`) prints scene and texture packs as JSON, from files or fetched by `--id`; `--vertices` adds the vertices.
- **`ngen-pack`** (`./ngen-cli pack <scene>...`) fills the cache with everything a scene can reach, so a view opens it without waiting for packers.
  An ordinary client, it follows what each pack names (`namedAssets`, `pack/scenepack.h`) in batches of 512 until nothing new turns up. Nothing is
  composed, so every LOD level and variant is packed. It exits 1 when one fails. The streamtest world: 2,745 assets in 9.5 s from a mostly warm
  cache.

```sh
./_out/linux-vulkan/release/ngen-packdump --id 'assets/layered/base.usda#/World/Looks/Checker'
./ngen-cli pack assets/streamtest-world/world/root.usda
```

`assets/layered/` is the test scene for sublayers, references, payloads, a UsdLod root, bindings, a texture and two arcs that warn.

## The asset catalog

![The asset catalog: pack.cpp's scanRoots names the roots; the asset server's Scanner thread walks them once at start, every file typed by the pack rules, and its own FileWatcher watches each directory the walk lists, settling changes 100 ms and walking again after an overflow; the catalog holds each file's path, type, size and time, a USD file's state and facts, and a generation stepped at each change; USD files wait in path order, the one asset.catalog.entry asks for first, and go 256 at a time, one run at a time and never in the pack queue, to ngen-scanner-usd, a process that reads each layer alone with Sdf on one thread and prints a JSON line of facts per file; clients read it through asset.catalog, asset.catalog.dir and asset.catalog.entry and the topic asset.catalog.changed: the editor's Asset Browser, and ngen-test and the Tests pane listing the tests](../../screenshots/asset_catalog.svg)

The **asset scanner** (`server/assetscanner.*`) keeps the **asset catalog**: every file under the roots `pack.cpp` names, before anything asks for one,
kept current while the server runs. It tells a client what there is to ask for. It packs nothing and writes nothing to the cache.

```cpp
auto scanRoots(const std::string& config) -> ScanRoots {
    return ScanRoots{
        .roots = {"assets"},
        .exclude = {},
    };
}
```

- **Roots** (`ScanRoots`, `pack/packrule.h`) are directories below the server's directory, with `exclude` paths left out; one outside is refused
  (`CatalogRootRefused`). No roots, no catalog.
- **Each file** has its path (its asset id), **type** (the pack rule its extension matches, or `none`), size and time. Dot files and excluded paths are
  left out; links to directories are followed, each directory once.
- **Live**: the `Scanner` thread walks the roots at start, and its own `FileWatcher` watches each directory it lists. Changes are in the catalog
  after 100 ms of settling; an inotify overflow walks again. Each change steps the catalog's `generation`.
- **USD facts** come from `ngen-scanner-usd` (`src/apps/scannerusd.cpp`, `scan/usdscan.*`), which reads each layer alone with Sdf: `doc`,
  `defaultPrim`, the `kind` authored on it, `upAxis`, `metersPerUnit`, and the `sublayers`, `references` and `payloads` it names, as asset ids
  (`scan/usdfacts.h`, resolved as the USD packer does through `pack/usd/usdlayer.*`). A layer that can't be read has an `error`.
- **How they are read**: USD files wait in path order and go 256 at a time to one run of the program, which is listed among the `status` record's
  `packers` but never enters the pack queue. A file `asset.catalog.entry` asks for goes first. A crash fails only the file it crashed on. On this
  repository's `assets/` the walk lists 141,890 files in about 1 s, and 116,963 USD files are read in 104 s.

![The Asset Browser beside the 3D View: the catalog's tree opened to assets/tests/composition_references_payloads, each file with its type as a chip (usd, none) and its size, scene.usda selected; under the splitter its details: the usd chip, size and time, Open, the layer's doc, and its default prim World, kind not authored, up axis Y, meters per unit 1, the crate.usda it references and the tower.usda payload; the 3D View shows the scene's crates and tower](../../screenshots/editor_asset_browser.png)

| Method or topic | What |
|---|---|
| `asset.catalog {offset?, limit?, under?, match?, type?}` | a page of entries by path; `match` is `*` any run, matched against the file's name, or the whole path with a slash (`{match: "expect.json"}`) |
| `asset.catalog.dir {path}` | one directory's files and subdirectories; `""` lists the roots |
| `asset.catalog.entry {path}` | one entry with its USD facts |
| `asset.catalog.changed` | topic: counts added, removed, changed and read, and `generation`; `walked: true` once the first walk is done |

The `catalog` record has the roots, the walk, the counts by type and USD state, the program's runs and the watched directories. The log has
`CatalogScanned`, `CatalogChanged`, `CatalogUsdRead`, `CatalogUsdFailed` (category `Asset`). ngen-editor's Asset Browser and the tests' lists read
it.

## The client

`AssetClient` (`assetclient.h`) is the engine side:

- `connect(variant)` finds the server through discovery, and fails when none runs;
- `request(ids)` sends one `asset.request`; `wait(ids)` blocks until each is answered; `pending(id)` says whether it isn't;
- `find(id)` returns the bytes and hash as a shared pointer; newer content replaces it when ready, and a failure keeps it; `take(id)` moves them out;
- `takeChanged()` returns the ids the server said changed since the last call; the client requests nothing by itself;
- `stats()`, `log()` and `errors(id)` say what it requested, received and failed (ngen-view's status bar, Assets window and `assets` record).

ngen-view connects at start-up and exits naming the server command when there is none. It requests its start-up shaders and its scene's packs
through the client (`src/view/README.md`), and each frame takes the changed ids: shaders reload, the scene's assets are fetched again.

## Watching the server

### Each asset's steps

![The Assets pane: the asset server's line (pid, port, idle, 6 packer runs) and a chip per client; the Activity tab with the in progress, failed, changed, packed and from cache chips and a filter; the editor_sandbox edits layer selected among the assets sent from the cache; its details under the splitter: sent by ngen-packer-usd, 1 KB packed from the edits layer's file, Repack and Copy id, and its steps newest first (sent, streaming, packed in 239 ms, packing, checking)](../../screenshots/editor_pane_assets.png)

The server keeps, for every asset id asked for since it started (up to 20,000), the steps it took, each numbered (`seq`) with its time, client,
request and what it says:

- `queued` (`forced` for a repack), or `waiting` on the same id queued for another request;
- `checking`, then `packing` when a packer runs;
- `up to date`, `packed` (`ms`, `hash`, the packer's `cpuMs` and `maxRssBytes`) or `failed`;
- `delayed` while the test aid holds it (below);
- per client: `streaming`, then `sent`; `held` when the client had that hash;
- `changed` when its sources changed after a client received it.

The `assets` record has each asset's state and last 32 steps. The topic **`asset.activity`** carries each step as it is taken; a client subscribes
(`rpc.subscribe`, `src/rpc/README.md`, "Topics"), then reads the record and drops the steps it already had. ngen-editor's Assets pane shows them.

### Records, log and profiler

| Record | What |
|---|---|
| `status` | pid, variant, clients, tasks, `packerRuns` and `packerCpuMs`; `packers` running now (pid, asset, ms) including the scanner's runs; `catalogUsdLeft`; watched directories; calls answered; `rpc` messages not sent and connections closed by why |
| `rules` | the pack rules |
| `cache` | the cache in numbers: records, sub-assets, bytes, by packer, `generation`; `asset.cache` gives the entries |
| `requests` | requests in flight and recently finished |
| `clients` | each client's queue, assets waiting and received, the assets watched for it, its name |
| `assets` | each asset's steps |
| `packs` | pack tasks running and queued, the last 200 that ran a packer or failed, totals |
| `catalog` | the asset catalog |

`asset.cache` answers cache entries by id, or a page by text (`{text, offset, limit}`, at most 5000), and `{generation, unchanged: true}` when given an
unchanged `since`. It, the `asset.catalog` methods and `introspect.*` are answered on a calls thread of their own, so the I/O thread keeps streaming.

**The log** (category `Asset`) is one line per event: rules and cache at start-up, clients, requests, each asset up to date, packed or failed (with
the packer's output, a warning), a summary per request. It streams like any process's (`src/log/README.md`).

**The profiler** has the threads (Main, RPC I/O, Log I/O, Pack N, File Watcher, Cache Saver, Scanner) and the zones `AssetRequest`, `Pack`, `PackerRun`
and the cache's. Packers start Tracy only with `NGEN_TRACY=1`.

For example `./ngen-cli introspect get asset packs`. ngen-editor's Assets pane shows the steps and the cache, and its Processes pane the server and
its running packers (`src/editor/README.md`, "The tools").

### The test aid

`--delay=<id pattern>:<ms>` holds the answer for matching ids that long after packing, so a test can see a client with an asset missing. It is logged
as a warning at start-up and per held answer; `asset.delay.set {pattern, ms}` changes it while running, and the `status` record lists it under
`delays`.

```sh
./ngen-cli asset-server '--delay=assets/x/*.png:3000' &
```

## Files

| | |
|---|---|
| `assetclient.*`, `assetid.h`, `assethash.h` | `AssetClient`; asset ids; the content hash |
| `server/` | `ngen-asset-server`: requests, the cache (`assetcache.*`), the stream, packer runs (`packjobs.*`), the file watcher, the asset scanner (`assetscanner.*`) |
| `scan/` | the USD facts (`usdfacts.h`) and how `ngen-scanner-usd` reads them (`usdscan.*`) |
| `pack/` | `packrule.h` (the rule type), `packer.h` (what every packer shares), the packed texture (`packedtexture.*`) and mip filter (`mipchain.*`), the scene pack format (`scenepacktypes.h`, `scenepack.*`), the USD packer (`usd/`) |
