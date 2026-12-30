# ngen glossary

The words the engine, its code and its documents use, each in a line or two, grouped by the part of the engine they belong to. It is for a
quick look-up: the library README named under each heading is where a term is explained in full. [`REFERENCE.md`](REFERENCE.md) is the
companion cheat sheet for commands, flags, console commands, methods and records.

Several common words mean different things in different parts of the engine (*level*, *pack*, *slot*, *group*, *view*, *record*…).
[Words with more than one meaning](#words-with-more-than-one-meaning) at the end lists them side by side.

- [Programs](#programs)
- [Build](#build)
- [Assets and packing](#assets-and-packing)
- [USD and composition](#usd-and-composition)
- [LOD and streaming](#lod-and-streaming)
- [The view's runtime](#the-views-runtime)
- [Cameras, selection and tools](#cameras-selection-and-tools)
- [Renderer](#renderer)
- [RHI](#rhi)
- [Runtime access: RPC, records, log, profile, cvars](#runtime-access-rpc-records-log-profile-cvars)
- [Project and process](#project-and-process)
- [Words with more than one meaning](#words-with-more-than-one-meaning)

## Programs

Every program's `main` is in `src/apps/` (the build system's and the RHI examples' are the exceptions). Binaries land in `_out/<platform>/<config>/`.

- **ngen-view** — the viewer: composes a world from packs, streams and LODs it by the camera, draws it GPU-driven. Links no OpenUSD. Often
  just "the view".
- **ngen-asset-server** — packs source files on request and streams the packed bytes over RPC. Rooted at its working directory. The view exits
  at start-up without one. Often "the asset server" or "the server".
- **ngen-introspect** — lists, reads and calls every running ngen process, and merges their logs; a window and a command line.
- **ngen-code** — the code browser: the code as one graph on a canvas, from the build's targets to files and symbols, indexed with libclang;
  a window and a command line (`src/code/README.md`).
- **ngen-cli** — the front door: build, run the view and asset server, pack, introspect, for the *set variant*. `./ngen-cli` in the repository
  root is a symlink to the set variant's cli.
- **ngen-build** — the self-hosted build system's orchestrator (`_out/ngen-build`). It builds and runs `ngen-build-graph` (the project graph,
  `build.cpp`) and `ngen-build-run` (the runner).
- **ngen-pack** — asks the asset server to pack everything a scene can reach (every LOD level and variant), to fill the cache ahead of a view.
- **ngen-packdump** — prints scene packs as JSON.
- **ngen-test** — runs the *tests* in one headless view it starts, or a running one (`--view`); writes `test-results.json`
  (`src/testrunner/README.md`).
- **ngen-worldcheck** / **ngen-usdcheck** — print a scene's *fingerprint* from the engine's World and from OpenUSD, to compare as files.
- **ngen-packer-\*** — one packer program per asset type: `usd`, `texture`, `exr`, `shader`, `copy`. Run by the asset server, never by hand.
- **ngen-example-\*** — the RHI example programs, one feature each, with `--check --validation`.
- **ngen-editor** — the USD editor process (`src/editor/`): the stage, edits with undo, saving. Its 3D View pane shows a *hosted view*, which
  it drives through the view's methods and *topics*; the view knows nothing of an editor.
- **Headless view** — `ngen-view --headless`: no window and no SDL video, rendering into an *offscreen swapchain*; how agents and scripts
  run the view (`src/view/README.md`).
- **Hosted view** — an ngen-view started by the editor with `--host=<fd>`: headless, copying each frame, its own ImGui UI drawn in, into the
  *shared frames* the editor shows in its 3D View pane; input from the pane over RPC (`view.host.input`), as SDL events. A crash in it leaves
  the editor standing (`HostedView`, `src/view/README.md`). Its UI has no menu or status bar and the darker hosted style
  (`uistyle::applyHosted`); the editor's 3D View pane opens its windows (`view.ui.windows`, `view.ui.window`) and sets its overlays and
  view mode (`cvar.set`) from its line, and the editor shows its status on that line (`view.status`). Inside its frame is the running engine, for
  debugging; outside it, the editor.
- **Pacing**, **idle** (ngen-view) — when the next frame starts (`FramePacing`). A view is *active* while a *pacing reason* holds (focus,
  hover, input, a call that isn't a read, the scene's work, a flight, a call waiting on frames, a script) and for `view.fps.idleAfter`
  after; otherwise it is *idle* and renders `view.fps.idle` frames a second, woken at once by input, a changing call or the scene. A
  headless view isn't paced. Not the scene thread's `Idle` zone, nor `ViewScene::idle()` (nothing left to compose), nor a job worker's
  `Idle` slices (`src/view/README.md`, "Pacing"). A tool in the app shell idles the same way (`ShellPacing`): with no input, typing,
  changing call or tool reason it draws `idleFps` frames a second (10), set by `app.pacing` (`src/appshell/README.md`, "Idle").
- **Shared frames** (`src/sharedframes`) — the memory a hosted view and the editor share: a memfd with three slots of pixels that go round as a
  triple buffer. The view's `Writer` publishes, the editor's `Reader` takes the newest.
- **App shell** (`src/appshell`) — what a windowed tool runs in: the window and its backend, the frame loop, the RPC endpoint, `--script`,
  screenshots, the *panes* and their layout kept between runs, back and forward, and the methods every tool answers (`app.*`, the record
  `app.window`). `ngen-code`, `ngen-introspect` and `ngen-editor` run in it; ngen-view keeps its own loop. Its backend draws with SDL's
  renderer; a tool shows pixels from elsewhere as a texture it fills (`Shell::createTexture`).
- **Widgets** (`src/uiwidgets`) — what a tool draws with: the canvas (zoomed and dragged, with a minimap and *canvas lines*) and the text view
  (rows selected and copied). Dear ImGui only.

## Build

`src/build/README.md`; the project's own description is the root `build.cpp`.

- **Bootstrap / seed** — the one `c++` command that compiles `src/build/bootstrap.cpp` into `_out/ngen-build`. Re-run when the bootstrap or
  the IR format changes.
- **Base** (ngen-code) — the commit the working tree is compared with: HEAD, HEAD~1, the merge base with main or any revision. Checked out
  in a git worktree under `.ngen-code/base/tree` and indexed there; not a class's base.
- **Change** (ngen-code) — what a change did against the base: a node, edge, call, thread or hand-off *added*, *changed* or *removed*,
  marked in its colour with its glyph (`+`, `~`, `−`). A symbol changed when its lines meet a hunk; a class, file or target when a member did.
- **Changes pane** (ngen-code) — the pane that chooses the base and lists the changes, by target, file and symbol (*Lines*) or by what they
  did to the graph (*Structure*); a tab with the Outline.
- **Build log** — the runner's record of each edge's inputs and outputs by content hash; `_out/<platform>/<config>/.ngen-buildlog` (project)
  and `_out/.system/.ngen-buildlog` (self-build).
- **Canvas line** (the widgets) — a curve on a canvas that a hover highlights and a click opens, with its near end, the box that end is in,
  its far end and a label (`uiwidgets::CanvasLine`). A click returns its index; the tool opens what the index stands for.
- **Code graph** — `ngen-code`'s `CodeGraph`: targets, header groups, files (one per *stem*: `.h` and `.cpp` together) and symbols as nodes;
  links, includes, references and inheritance as edges. Built from `--dump-targets` and libclang.
- **Config** (build configuration) — `debug`, `release` or `gamerelease`; with the platform it names a variant. `gamerelease` compiles out
  the RPC endpoint (`NGEN_INTROSPECTION`) and Tracy's client.
- **Detail** (ngen-code) — what the canvas shows at a zoom: *Targets*, *Files* or *Symbols*.
- **Drawn edge** (ngen-code) — a line the canvas drew this frame for the selection or Follow, as a *canvas line*, which a hover highlights
  and a click opens: a link, include or base jumps to its far end; a reference or a Follow call opens a flow at the call (`DrawnEdge`,
  `code.canvas`'s `edges`).
- **Entry function** (ngen-code) — the function a thread starts in: the program's `main` for the main thread, the callable given to a
  `std::thread`/`std::jthread`, `JobSystem::workerLoop` for the workers.
- **Exit label** (the widgets) — the label where a *canvas line* leaves the box its near end is in, naming the far end; for ngen-code's
  *drawn edges* "to log", "from ui".
- **Flow** (ngen-code) — what a function does, in order: its *steps*, from the libclang walk. The flow pane shows it as its *flow outline*:
  calls by name in groups headed in words (loops, branches, comment-led blocks), numbered through the function, a column per call level as
  calls are stepped into; *Follow* draws its calls as edges to where they land.
- **Pane** (the app shell) — one of a tool's docked windows, declared to the shell (`appshell::PaneDesc`). Dragged by its tab it docks
  elsewhere or floats; a closable one closes, and opens again where it was. Open until closed, empty or not; where they are is kept between
  runs in the tool's layout file (`.ngen-code/layout.ini`, `.ngen-introspect/layout.ini`). `ngen-code`'s are Outline, Changes, Canvas, Flow
  (the flow pane), Code (the code drawer) and Inspector, all but the canvas closable; `ngen-introspect`'s are Processes, Record and Log;
  `ngen-editor`'s are Scene, 3D View, Properties, Changes, Layers, History, LOD, Streaming, Camera, Assets, Console and Processes
  (`src/editor/README.md`).
- **Processes** — two panes by that name. `ngen-introspect`'s lists the processes with an endpoint, to read their records and logs.
  ngen-editor's lists the processes of its directory (its view, the asset server and its running packers, the other tools) and those it
  expects that don't run, with what each costs as the OS counts it (CPU %, memory, GPU %, GPU memory; `src/procstat`). *GTT* there is
  system memory the GPU has mapped; on an APU, *VRAM* is system memory set aside for the GPU.
- **Hand-off** (ngen-code) — work passed from one thread to another through a member: written in a function only one thread runs, read or
  taken in one only the other runs, under a common lock or atomically. Inferred from the code, not proven.
- **Edge** — one command in the IR: a compile, archive, link, tool run or phony.
- **Extension** (`ExtensionMap`) — how a language module (`build::cxx`) or an auxiliary (`Tool`, `Alias`, `Phony`) attaches to the
  language-agnostic core types.
- **Fuzzy target matching** — a target name resolves by exact edge name, else by substring of source stems, else by substring of other edges.
- **Global tool** — a `Tool` that works on the source tree rather than a variant (`format`, `tidy`); runs only when named.
- **Flow outline** (ngen-code) — how a flow reads in the flow pane and the commands, the same for every function: its calls by name,
  numbered from 1 through the function, in *groups* (a loop, a branch, an else, a comment-led block, a lambda) headed by the comment's first
  sentence or in words (Repeats, Sometimes, Otherwise); the calls in a loop's or branch's head decide the group rather than being rows.
- **Flow step** (ngen-code) — one item of a flow: a call, a loop or branch, a `return`, a lambda, a thread start, an indirect call, or a
  comment-led block. Not a `ViewFrame` *step*.
- **Index cache** (ngen-code) — each unit's libclang result in `.ngen-code/<platform>-<config>/`, used while its arguments and the contents of
  every file it read are unchanged. The base's has its own folder and reads the working tree's as a *seed*.
- **IR** — the frozen binary build graph per variant (`build.ngenir`), commands fully baked into shell strings.
- **ObjectFile** — one translation unit as its own graph node (`cxx::ObjectFile`).
- **Platform** — a toolchain and OS target, `linux-vulkan`.
- **Project graph** — `build.cpp`, a C++ program written against the header-only framework; compiled into `ngen-build-graph`.
- **Runner** — `ngen::run::execute`: dirty detection, scheduling, the build log. One runner does the self-build and the project build.
- **Set variant** — the variant `ngen-cli` uses, stored in `_out/set`. Shared with the human's session: agents don't change it unless asked.
- **Stem** (ngen-code) — a source path without its extension; `framegraph.h` and `framegraph.cpp` are one file node.
- **Target** — a library, program, tool, alias or phony a build can name; with no target, every target except global tools is built.
- **Variant** — a (platform, config) pair, `linux-vulkan/debug`; each has its own output folder, binaries, asset server and cache.

## Assets and packing

`src/asset/README.md`.

- **Asset** — engine-ready data the asset server serves: a shader, a texture, a layer pack, a mesh, a material.
- **Asset Browser** — ngen-editor's pane that browses the asset catalog: the roots as a tree, a file's facts, and Open for a USD layer, which
  opens it as the editor's scene. The editor's name for it; the data is the catalog.
- **Asset catalog** — every file under the roots `pack.cpp` names (`scanRoots`), each with its type (a pack rule's name, or `none`), size and
  time, and each USD layer's facts; kept current while the asset server runs. What the `catalog` record, the `asset.catalog` methods and the
  topic `asset.catalog.changed` give. Lists what can be asked for; packs nothing.
- **Asset id** — the source path relative to the asset server's working directory, forward slashes (`shaders/gbuffer.mesh`,
  `assets/textures/brick.png`). Never changes when the content does. A scene argument to the view is an asset id.
- **Asset step** — one thing the asset server did with an asset id, numbered in the server's order: queued, waiting, checking, packing, up
  to date, packed, failed, delayed, streaming, sent, held, changed. The server's `assets` record keeps each asset's last 32; `asset.activity`
  carries each as it happens; ngen-editor's Assets pane lists them.
- **Asset scanner** — the asset server's part that walks the catalog roots, follows their changes through a file watcher of its own, and has
  `ngen-scanner-usd` read each USD layer's facts (`AssetScanner`). Not *discovery*, which is how processes find each other.
- **AssetClient** — the engine side of the stream: `request`, `find`, `take`, `takeChanged`, `log`. The rest of the engine uses it directly.
- **Cache** — `.ngen-assets/<platform>/<config>/` in the server's directory: packed files by asset id, and `.ngen-assetcache` recording what
  each was packed from.
- **Change notice** (`asset.changed`) — the server telling a client that the sources of assets it received changed. The client marks them
  *stale* and decides whether to request them again; the server packs nothing for a notice.
- **Content hash** — the FNV-1a 64 hash of an asset's packed file, 16 hex digits: what tells one content of an asset id from another. A client
  sends the hashes it holds (`have`) and gets `sent: false` when current.
- **Depfile** — the Make-format list of every file a packer read; with the job key, what the up-to-date check compares.
- **Discovery** — `.ngen-discovery/<kind>-<pid>.json` files an endpoint writes in its working directory, so processes in the same directory find
  each other. See [RPC](#runtime-access-rpc-records-log-profile-cvars).
- **Form** (asset) — an independent asset from the same source file. Each form has its own pack job and cache record.
- **Fragment** — the part of an asset ID after `#`. It names a form such as `raw` or a sub-asset such as a USD mesh.
- **Job** — one run of a packer for one source file; one job per file at a time, shared by every request for any of its ids.
- **Job key** — a rule's name, version, parameters and packer name; part of the up-to-date check.
- **Layer pack** — one USD file's own opinions, as written (no composition), in the scene pack format. The asset whose id is the file.
- **Material pack** — the authored inputs of a `UsdPreviewSurface`, including constants, texture parameters, and interface connections.
- **Packed, not shaded** — an input that the pack stores but the renderer does not use. The `materials` record calls this state `packed`.
- **Mesh pack** — a prim's geometry: welded vertices, 32-bit indices, submeshes per `GeomSubset`, meshlets, bounds.
- **Pack** (verb) — turn a source file into its engine-ready form; the process inside the asset system. **Pack** (noun) — a packed file,
  usually a scene pack (layer, mesh or material pack). Other engines call the process *cooking*, and mean by a pack an archive of many assets
  (`.pak`); here a pack is one file.
- **Packed texture** — the `NGTX` format: a 28-byte header, an optional irradiance block, every mip level.
- **Packer** — a standalone program for one asset type, run with a fixed argument contract (`--source`, `--out`, `--depfile`, `--param`).
- **Pack rule** — an entry in the root `pack.cpp`: extensions, packer, parameters and a version to bump on a format change. Compiled into the
  asset server.
- **Catalog root** — a directory, relative to the asset server's directory, whose files the asset catalog lists; authored in `pack.cpp`.
- **Repack** — ask the server to pack assets again even when its cache is up to date (`force`); the view's Assets window, the editor's Assets pane and
  `repack` console command.
- **Scene pack** — the binary `NGPK` format for layer, mesh and material packs: a header, a string table and typed sections.
- **USD facts** — what a USD layer says about itself, read from the layer alone without packing it: its doc, default prim, the kind authored
  on it, up axis, units, and the sublayers, references and payloads it names. In the asset catalog, from `ngen-scanner-usd`.
- **Sub-asset** — an asset a file's job writes besides the file itself, with the id `<file>#<fragment>`: a USD file's meshes and materials
  are `<file>#<prim path>`.

## USD and composition

`src/world/README.md` for the World and how it composes; the USD terms are OpenUSD's.

- **Apply** (ngen-editor) — moving the *edits layer*'s opinions into the scene's layers, each into the layer holding the strongest opinion
  below it (the root for a new one), checked to compose the same; one undoable edit. Saving applies; autosave doesn't.
- **Arc** — a composition arc: a sublayer, reference, payload, variant (and in USD inherits, specializes, relocates, which the engine doesn't
  compose).
- **Compose round** — one `WorldComposer::compose()`: compose from the packs held, return the packs named and not held. The caller fetches them,
  `addPack`s them and composes again until nothing is needed; each round goes one level of arcs deeper.
- **Content** (`WorldContent`) — a separately composed, immutable piece of the World: the stage, a prototype, or a LOD level. Kept across
  composes at a stable index, with a `version` that changes each time it is composed. A changed layer pack releases only the contents
  whose *sites* it changed at or under (`src/world/README.md`, "A pack that changes").
- **Default prim** — the prim a reference or payload naming no prim targets.
- **Edit target** (ngen-editor) — the layer the editor authors edits into: the *edits layer* unless another of the layer stack is set. With
  *autosave* (on by default) each edit, undo and redo saves it at once, so the asset server repacks it and every view shows the edit. An
  attribute edit whose *strongest opinion* is in a referenced asset's file goes to that file instead.
- **Edits layer** (ngen-editor) — `.ngen-editor/edits/<scene id>`: a small layer the editor makes over every scene it opens, sublayering it;
  the edit target and what the hosted view opens. Its opinions are *pending* (the Changes pane lists them) until *Apply* moves them into the scene's layers; one on a path
  the scene no longer has a prim at is *stale*. Not the same as the edit target, which can be set to another layer.
- **Fallback** — the value a schema gives an attribute no layer authors. ngen-editor's Properties pane draws it dim with a `fallback` chip;
  `prim.clearAttribute` removing the last opinion brings it back.
- **Fingerprint** — one line per prim (path, type, point count, optionally its world matrix) printed by `ngen-worldcheck` and `ngen-usdcheck`.
- **Gap** — an arc to a pack not held yet, composed as nothing for now; the content is composed again once the pack arrives.
- **Instance / instanceable** — an instanceable prim with arcs that bring specs; it names a shared *prototype* and has no children of its own.
- **Layer** — one USD file. **Root layer** — the scene's file. **Layer stack** — a layer and its sublayers, strongest first.
- **Linked** — a content is linked (an instance's `prototype`, a level stand-in's `linkedContent`) only once it is complete; until then it is
  -1 and nothing reads it.
- **Material instance** — a material pack with one set of values for its inputs; one pack used with different inputs is one material
  instance per set of values. Its **key** (`materialInstanceKey`) is the pack's asset id plus the values (`<asset>?<input>=<value>&…`), and is
  what a binding names.
- **Opinion** — a value a layer authors for an attribute or metadata; the strongest wins. ngen-editor's Properties pane lists the layers
  holding one on the selected prim (Composition, `prim.get`'s `opinions`) and removes an attribute's strongest (`prim.clearAttribute`).
- **Over** — a prim spec that adds opinions to a prim without defining it (USD's `over` specifier, beside `def` and `class`). An edit in
  ngen-editor makes one in the edit target when the prim is defined elsewhere; the Scene pane marks such a prim with an `over` chip
  (`EditorPrim::over`).
- **Payload** — an arc whose target loads separately; in the engine, payloads under LOD levels are what streams.
- **Pcp** — OpenUSD's prim cache population, the composition engine `WorldComposer` follows.
- **PointInstancer / point** — a prim that draws prototypes at per-point transforms; each visible point draws its prototype.
- **Prim** — a node in USD's namespace, named by its path (`/World/Tree`). In the World, one composed prim (`Prim`, by `PrimId` in its
  content), whatever its type or purpose. A `PrimHandle` is something else: the view's handle of a prim it draws or lights with. An *entity*
  is a gameplay object, which the engine doesn't have yet.
- **Prim index** — a prim's tree of nodes in strength order, each a *site* (a prim path in a layer stack) contributing opinions.
- **Prototype** — the content shared by instances with the same arcs; its paths are relative to it.
- **Purpose** — `default`, `render`, `proxy` or `guide`; `guide` and `proxy` draw only when turned on (`scene.purposes.*`).
- **Relink / resolution** — deciding after composing which level contents LOD roots link to, without composing the stage again
  (`WorldComposer::relink`).
- **Release** — a kept content the resolution no longer reaches is emptied in place at once.
- **Session opinion** — a value the view holds over the scene for this run only: a gizmo drag, `translate`, the LOD tuning, a variant
  selection or a payload load rule (composed as a session layer's would be). Never saved. A gizmo drag, `translate` or an editor's *preview*
  (a *local opinion*) lasts until a changed layer pack of the scene arrives, which holds the edit once an editor saved it.
- **Preview** (ngen-editor) — a transform the editor edited, sent to the views it hosts (`view.setLocalTransform`) as a local opinion, so they
  show it before its layer is saved, repacked and composed.
- **Queued call** (ngen-editor) — an edit, selection or load made while the editor's stage is busy on its own thread (opening, loading
  payloads) or aimed inside a payload not loaded: made once the stage is back; its RPC answers `{queued: true, loading}`.
- **Load rule** — which payloads outside LOD levels load, by prim path: `All` (the prim and its descendants), `Only` (the prim alone),
  `None`; the most specific at or above a prim decides, as `UsdStageLoadRules` (`src/world/loadrules.h`). A session opinion of the view.
- **Open policy** — whether a payload no load rule covers loads (load all, the default) or not (load none, `--unloaded`).
- **Payload state** — a payload as the World window and `view.prims.*` show it: loaded, loading, unloading, unloaded or failed; the World's
  composition against the load rules in force (`payloadState`, `src/view/primquery.h`). Not the residency of a streaming LOD level.
  What USD keeps in a stage's session layer; the view holds no layer for it.
- **Spec** — a prim's opinions in one layer (`def`, `over`, `class`).
- **Stage** — USD's composed scene. In the World, the stage is the content holding the root layer stack's prims.
- **Stand-in** — the prim in a LOD root's content for one of its levels, linked to the level's own content.
- **Table** (World) — data beside the prims, per content: lights, LOD roots, point instancers, payload placements. Other engines would
  not call these components: a component is a gameplay object's part, and that framework is a roadmap step.
- **USD / OpenUSD** — the scene format the worlds are authored in; OpenUSD (`pxr`) is linked only by the USD packer, `ngen-usdcheck` and
  `ngen-editor`.
- **Variant set / variant / selection** — named alternatives on a prim; the strongest `variants` opinion selects one. A set with no selection
  composes no variant.
- **World** — the runtime scene: every prim composed from layer packs, with no USD in it. `World::visit` walks it with full paths.
- **WorldComposer** — composes layer packs into a World as Pcp composes a stage.
- **World window** — ngen-view's UI window that browses the World's prims (instances expanded), inspects one, and sets load rules on it; it
  shows variant selections, which the editor authors (`src/ui/worldwindow.*`, `view.world.*`, the `worldwindow` record). Was the
  *Hierarchy window*.

## LOD and streaming

`src/world/README.md` ("Loading"), `src/view/README.md` (residency, switching, the LOD and Streaming tools), `src/renderer/README.md`
("LOD groups").

A *level* in this section, and wherever the engine says level without another word before it, is a LOD level. The engine has no level in the
sense of a map; that is a scene.

- **Authoring contract** — what a streaming world's thresholds must satisfy (a threshold per level boundary, imaging threshold ≤ load radius ≤
  unload radius, a child inside its parent). Checked by `checkLodAuthoring`; a violation is a *finding*, reported, never corrected.
- **Blend band / blend thresholds** — UsdLod's `blendThresholds`: a range past a threshold where a LOD group cross-fades to the next
  level; a streaming root inside one wants the finer level.
- **Bias** — a tuning factor: every root picks as if that many times closer.
- **Cell** — the test world's word for a streaming root's area. **Region** (1 km, levels `full`, `medium` and `proxy`) and **tile** (250 m,
  levels `full`, `medium` and `simplified`) are its two cell sizes, with asset LOD roots inside tiles. A cell's coarse levels (`proxy`,
  `simplified`: merged, reduced stand-ins for everything in the cell) are what other engines call HLODs.
- **Desired level** — the level a root's imaging heuristic picks from the camera (or a hand-set level). What a root *wants*; the level it
  draws is its *drawn level*.
- **Distance heuristic / screen-size heuristic** — UsdLod's two ways to measure a root: distance to a centre or box, or the extent's
  bounding sphere as a fraction of the view window. The view's *preference* picks one when a root names both.
- **Domain** — what a heuristic decides: `imaging` (which level is drawn) or `streaming` (which levels are resident; the engine's own domain
  token).
- **Drawn level** — the level a root actually draws: the finest loaded and *ready* level not finer than the desired one.
- **Fade / dither** — a LOD group inside a blend band draws both levels, split per pixel by a 4×4 Bayer pattern.
- **Forced level** — a LOD group's level set by hand (`lod`), or its default while the heuristic is off or unusable.
- **Heuristic** — a `LODDistanceHeuristic` or `LODScreenSizeHeuristic` prim a root names in `lod:heuristics`, with thresholds and a domain.
- **Hole** — a root that draws nothing because no loaded level at or coarser than the desired one is ready.
- **Hysteresis** — a margin before going coarser at a threshold, so a camera on the boundary doesn't flip a root (20% by default). For
  residency, the previous streaming state is the hysteresis.
- **Late** — a root drawing coarser than it desires, because the finer level isn't ready yet. **Lead** — seconds a level was ready before it
  was desired.
- **Load radius / unload radius** — a streaming heuristic's thresholds (load) and `streaming:unloadThresholds` (unload): a level becomes
  resident inside its load radius and stops past its unload radius.
- **LOD group** — a LOD root whose levels are composed in place (no payloads), where it is placed: the GPU picks its level per placement
  each frame (`RenderLodGroup`). Such a root is a *LOD-group root*. Unity's word for the same thing.
- **LOD level** — one child of a LOD root, finest first; level 0 is the finest. Never a map: what other engines call a level is a scene here.
- **LOD root** — a prim with `LODRootAPI`; its levels are its defined, active children. Either a *streaming root* or a *LOD-group root*,
  decided by whether its levels have payloads.
- **LOD tag** — the drawn level plus flags written to the normal target's alpha, which the LOD Level view colours.
- **LOD tuning** — the view's debug settings over every LOD root, session opinions: bias, hysteresis and blending (`view.lod.tuning`);
  kept until the view closes. A root's own thresholds and radii are authored in USD, by the editor.
- **Pop** — a LOD group's drawn level changing without a fade; counted and flashed white for half a second.
- **Prefetched** — a finer level resident ahead of being drawn.
- **Ready** — a level whose placement waits for nothing: linked, and every mesh, material and texture its prims want held or failed.
- **Residency** (of a level) — whether a level is loaded, decided only by camera position and authored radii, never by time. The *streaming
  state* level and every coarser level are resident. A resident level is asked for; it is *ready* once it has arrived. The scene's own state is *ready*
  ([the view's runtime](#the-views-runtime)).
- **Streaming root** — a LOD root whose levels are payloads; each level is a content of its own, loaded and released by residency.
- **Streaming state** — a root's finest level that must be resident: finer at once by load radii, coarser only past unload radii.
- **Switching levels** — a root starting to draw another level; it happens in the pass the last piece of the new level arrives, so a district
  appears whole.
- **Test world / streamtest world / Eldermark** — the generated 10 km × 10 km world authored to stream (regions, tiles, payloaded levels,
  authored cameras); `assets/streamtest-world/world/root.usda`, not in the repository.
- **UsdLod** — the USD LOD schemas (`LODRootAPI`, heuristics, `ComputeLOD`); the engine's only LOD convention.
- **Unloading** — a level leaving its root's resident levels is let go at once, with its placement, contents, library entries and mesh packs.

## The view's runtime

`src/view/README.md`.

- **Arrival** — an asset the server answered, taken by the scene thread.
- **Direct light** — a light that shines on surfaces from a direction or a point, summed in the lighting pass (a `DistantLight`, a point); not the sky,
  whose light is *indirect*.
- **Empty scene** — what a view shows with no scene open: no prims, no lights. A view started with no scene argument starts with it;
  `view.scene.close` opens it.
- **Framing** — until the scene is first ready, the camera frames what has arrived, unless moved by hand.
- **Handle** — a 1-based index into a library (`MeshHandle`, `MaterialHandle`, `TextureHandle`, `PrimHandle`); never reused.
- **Held** — a library entry a placement uses (drawn or an undrawn resident LOD level), so switching to it uploads nothing.
- **Hooks** (`ViewHooks`) — the points in `ViewFrame` where the tools (`ToolsHooks`) and the UI (`UiHooks`, wrapping the tools') join the frame:
  `afterScene`, `cameras`, `event`, `afterCamera`, `debugDraw`, `wantReadbacks`, `takeReadbacks`, `drawUi`, `fillSnapshot`.
- **Instance** (`RenderMeshInstance`) — one prim's submesh as drawn: a slot in `RenderWorld`, a record in the GPU's instance buffer. Not a USD
  instance; where both could be meant the text says "USD instance". A *draw* is a draw call: one per draw list.
- **Instance slot** — an instance's index in `RenderWorld` and the GPU instance buffer; an instance keeps its slot while it exists.
- **Library** (`AssetLibrary`: `MeshLibrary`, `MaterialLibrary`, `TextureLibrary`) — one immutable entry per asset; new content is a new entry
  with a new handle.
- **Light strength** — the light arriving at a surface that faces the source (for a point, at one metre): colour × intensity × 2^exposure × what the
  light's size and `inputs:normalize` make of it (*strength scale*). USD's *intensity* is only one factor of it.
- **Lighting mode** (`render.lightingMode`) — what lights a view: *scene*, the lights the scene authors, or *preview*.
- **Main thread** — runs `ViewFrame`'s steps, the commands, the tools and the UI; never waits for the scene or render threads.
- **Placement** — a content placed at a world transform with the state it inherits there (or a PointInstancer's points); owns its prims'
  instances.
- **Placement pass** — after a compose, relink, level evaluation, arrivals or a gizmo move, placing the stage as the World is now; rebuilds only
  the placements whose inputs changed.
- **Placement tree** — the placements as a tree: the stage, prototypes at instances, a placement per loaded level of each streaming root.
- **Point** (light) — a `SphereLight` with `treatAsPoint = 1`: light from its center, whose falloff stops at its radius. Not a PointInstancer's point.
- **Preview lighting** — a fixed sun and hemisphere fill in place of all of the scene's lighting, to look at a scene by. The view's, not the stage's.
- **Ready** (the scene) — everything the scene wants is loaded, uploaded and drawn, on both the scene and render threads (`SceneReady`): every
  resident level is ready and on screen. It comes and goes as the camera moves. Script frames count only while nothing waits for it.
- **Scene changes** (`SceneChanges`) — what a placement pass changed (instance slots added, removed and updated, meshes, materials, textures,
  lights, LOD groups); the main thread hands it to the render thread, which changes only that on the GPU.
- **Scene update** — one round of the scene thread: the requests and arrivals it took, a compose, a placement pass, and a publish.
- **Scene thread** — `ViewScene`'s thread: owns the composer, the packs and the libraries; composes, places and publishes.
- **`SceneSnapshot`** — what the scene thread publishes; the main thread takes the latest once a frame and every query reads it.
- **Script** — `--script=<file>`, lines of `<frame> <command> [args]`; frames count from the scene first being ready. The *script clock* holds while
  something waits (readiness, a flight).
- **Shadow owner** — the light the shadow cascades are fitted to: the first distant light with shadows on and a strength other than zero, by instance path. No other light casts shadows.
- **Sky / environment** — the scene's dome light as the lit view's background, diffuse light and reflections (`RenderWorld::environment`).
- **Step** — one call of `ViewFrame`'s fixed order: `updateScene`, `runFrameCommands`, `advanceTime`, …, `buildSnapshot`, `plotFrame`.
- **`ViewContext`** — what the engine's methods, console commands and records are registered over: references into the `ViewFrame` and the main loop.
- **`ViewFrame`** — one frame of the engine as a fixed order of steps, called by `src/apps/view.cpp`'s loop.
- **`ViewScene`** — the scene the view shows: the World composed from packs and flattened into the renderer's inputs.
- **Walk** (`ContentWalk`) — a content walked once per version and inherited state; every placement of it reuses the walk.

## Cameras, selection and tools

`src/view/README.md`, `src/tools/README.md`.

- **Camera modes** — *orbit* (Left Alt, around the surface under the cursor) and *following the ground* (G, eye height above the drawn
  surface).
- **Culling camera** — the camera culling and occlusion use: the main camera, or the debug camera when `tools.debugcamera.cull` hands it over,
  or the frozen frustum.
- **Debug camera** — a second camera to watch the main camera from; it renders, the main camera still decides (LOD, residency, culling,
  cascades) unless switched.
- **Flight** — `fly <prefix> <speed>`: the camera moving through the scene's authored cameras in path order; a test driver for streaming.
- **Frozen frustum** — culling held at one camera matrix while the camera moves on.
- **Gizmo** — the transform handles on the selection (translate, rotate, scale) and the corner axis gizmo; drawn by `GizmoRender`. The transform handles show
  while the tool isn't Select; the editor hosting the view picks it (`view.gizmo.tool`).
- **LOD camera** (`lodCamera`) — the camera LOD and streaming are decided from; the main camera unless switched.
- **LOD tool / Streaming tool** — the tools' data and state for LOD and streaming inspection, switching and tuning (`LodToolState`,
  `StreamingToolState`); their windows are the LOD and Streaming windows.
- **Main camera** — `ViewFrame::cam`, the player's camera; everything that places the camera moves it.
- **Overlay** (viewport) — lines and shapes drawn over the view: grid, origin, bounds, frusta, light gizmos, the LOD and streaming layers.
- **Picking** — a click reads the `gbuffer.instance` texel under the cursor back from the GPU and maps the instance to its prim, a few frames
  later.
- **Selection** — a prim's full path, instances expanded.
- **Tool** — a part of `src/tools`: data built from the engine, state in a plain struct (`ToolsState`), viewport layers; no UI.
- **Tool state / requests** — what a tool's hooks fill and its window reads; *requests* are fields the window sets and the hooks apply and clear.
- **Viewport layer** — a tool's drawing in the viewport (labels, rings, the heuristic gizmo), switched by `tools.<tool>.*` values.
- **Window** — an ImGui window in `src/ui` that draws a tool's or the engine's state; every window's data is also a record.

## Renderer

`src/renderer/README.md`, `src/rendertools/README.md`.

- **At-start / first-use pipeline** — a pipeline whose shaders are requested at start-up, or the first time it is asked for (the debug views).
- **Bucket** — one of six pipeline groups per view: single-sided, double-sided, the same two for cutout materials, and the same two for decals. The
  first four are the *solid* buckets.
- **Capture / capture watch** (`CaptureService`, `CaptureWatch`) — a copy of any frame-graph resource after a pass, read back after the fence;
  picking, the GPU Scene window and dumps use it.
- **Cascades / shadow atlas** — cascaded shadow maps (three by default) as tiles of one atlas, fitted on the main thread.
- **Cull code** — per instance and view, the frustum plane that rejected it, or `B` (a decal in a cascade), `C` (occluded), `D` (LOD-group level not drawn), `E` (visible), `F` (not tested).
- **`CullResult`** — culling's readback handed to the main thread: counts per view, meshlet counts, triangles.
- **Culling** — per instance (frustum, then occlusion), then per meshlet in the task shader (frustum, normal cone, occlusion).
- **Cutout material** — a material with `opacityThreshold > 0`: drawn where its opacity reaches the threshold, through `discard`, no blending.
- **Debug view** — what `DebugViewPass` draws (`debugview` console command): wireframe, triangle size, overdraw, instance, mesh, material and primitive ids,
  UV, streaming, meshlet, meshlet culling.
- **Decal** — a mesh whose material is in UsdPreviewSurface's `presence` opacity mode with no threshold: `DecalPass` blends it into the surface behind it, in
  the G-buffer. It casts no shadow and isn't picked.
- **Deferred shading** — the geometry pass writes the G-buffer; a fullscreen lighting pass shades it.
- **Deletion queue** — the renderer's deferred destroys, each held until the frame that last used the resource has passed its fence.
- **Depth pyramid / HZB** — occlusion's hierarchical depth: each level the farthest depth of the 2×2 below.
- **Draw list** — the instances one (view, bucket) pair draws: 6 views × 6 buckets = 36 draw lists, each drawn with one
  `drawMeshTasksIndirect`.
- **Draw log** — per-draw records read back while the render debugger asks; lags a frame-context cycle.
- **Draw record** (`DrawRecord`) — one per drawn instance per draw list: instance, meshlets, first work item.
- **Frame context** — the per-frame resources (command buffer, fence, UBO, staging, culling and readback buffers), one per swapchain image;
  everything the CPU shows about the GPU arrives one cycle of frame contexts late.
- **Frame graph** — a frame's passes and resources: orders passes, culls unused ones, pools transient textures and records every barrier.
- **F0** — the fraction of light that a surface reflects at normal incidence. For a dielectric in air, F0 is ((IOR − 1) / (IOR + 1))².
- **G-buffer** — the geometry pass writes albedo, normals, material values, instance id and depth; the decal pass blends into the first and the third.
- **Exposure** — a scale factor for light. Each positive stop doubles the linear radiance before tone mapping.
- **Tone mapping** — conversion of a range of scene radiance to display values. Khronos PBR Neutral compresses highlights towards white.
- **Prefiltered sky** — a dome image with a different GGX roughness at each mip level. The lighting pass samples it along the reflection direction.
- **GGX** — a distribution of microscopic surface normals. The renderer uses it to calculate the width and intensity of specular highlights.
- **Geometry pool** — one vertex buffer, one position buffer and the meshlet buffers for every mesh; ranges per mesh, grows by doubling.
- **GPU-driven** — the only path: persistent GPU tables, visibility and draw lists made on the GPU, one indirect call per draw list.
- **GPU scene** (`GpuScene`) — the scene's GPU tables: geometry pool, mesh table, material table, texture array, instance buffer, LOD groups.
- **Imported / transient resource** — a frame-graph resource from outside the graph (backbuffer, persistent buffers; all buffers are imported),
  or a texture the graph allocates and pools for the frame.
- **Instance** (GPU) — one instance slot's record in the instance buffer (`GpuInstanceRecord`, 128 bytes, with a 48-byte culling record after the
  draw records). Not a USD instance.
- **Meshlet** — at most 64 vertices and 124 triangles of one submesh, with a bounding sphere and a normal cone; the unit the renderer draws
  and culls.
- **Meshlet pack** — survivors of the task shader packed into one mesh workgroup (up to 64 vertices and 124 triangles). Not an asset pack.
- **Mesh shader / task shader** — the mesh shading stages: the task shader culls 32 meshlets and packs the survivors; the mesh shader emits a
  pack's triangles. Every mesh pass draws this way; there is no vertex-shader path.
- **Occlusion culling, two-phase** — the first phase draws what showed last frame (the *history*), builds the depth pyramid, and the second
  phase draws what the pyramid newly shows (view 5). Runs in the geometry pass by default, in the depth prepass when it is on.
- **Ordered compaction** — culling's reduce-then-scan that writes draw records in instance order, so output is deterministic (no atomic appends).
- **Pass** — a node of the frame graph (`SceneUpload`, `InstanceCull`, `ShadowPass`, `GeometryPass`, `LightingPass`, `AAPass`, …).
- **Pipeline registry** — creates every pipeline from shader ids; nothing waits for a shader, a pass stays out until its pipelines are
  ready, and shaders hot-reload on change notices.
- **Readback** — GPU data copied into a host-visible buffer and read after the slot's fence.
- **Render extension** (`RenderExtension`) — how what isn't the renderer's core joins its frame at fixed hooks: `RenderTools`, `GizmoRender`,
  `UiRender`. Their per-frame data rides in `RenderSnapshot::extensions`.
- **Render thread** — owns the GPU: takes one snapshot a frame, applies scene changes within the upload budget, builds, records, submits,
  presents.
- **Render tools** — the renderer's instrumentation as a render extension: debug snapshots, the frame debugger, counters, the texture
  inspector and dumps, screenshots, Tracy frame images. Free when off.
- **`RenderSnapshot`** — the main thread's per-frame hand-off to the render thread: camera, view modes, culling frustum, cascades, debug lines,
  extensions' data. One slot with back-pressure.
- **`RenderWorld`** — the renderer's scene input: instance slots, LOD groups, lights, environment.
- **Reversed-Z** — camera depth `near / distance`, 1 at the near plane and 0 at infinity; no far plane.
- **Texture form** — the purpose of a texture and its mip filter. A raw scalar map and a raw normal map use different filters but the same GPU format.
- **Texture reference** — a material input that names an image, its channel, UV source, transform, wrap modes, scale and bias.
- **Tangent frame** — A tangent frame maps a normal from texture coordinates to world space. The surface normal and the U and V directions define the frame.
- **Texture slot** — an index for an image and its S and T wrap modes in the array of 1024 combined image samplers.
  Slot 0 holds the fallback. Slot 1 holds white for pending uploads.
- **Upload budget** — bytes of queued scene uploads a frame takes (`render.upload.budgetMiB`, 64 MiB).
- **View** (culling) — 0 the camera, 1–4 the shadow cascades, 5 the camera's second occlusion phase.
- **View mode** — what the lighting pass shows (`view` console command, `--view`): lit, albedo, normals, depth, shadow views, worldpos,
  mip level, cascades, LOD level, hzb.
- **Work item** — one `{instance, meshlet}` pair in a draw list; a task workgroup takes 32 consecutive ones.

## RHI

`src/rhi/README.md`.

- **Backend** — the one graphics API implementation linked per platform (`src/rhi/vulkan/`); the only code that includes that API.
- **Barrier / state** — synchronisation as resource-state transitions (`RhiTextureState`, `RhiBufferState`); the backend derives layouts,
  stages and accesses. The caller tracks state.
- **Desc** — a `*Desc` struct with defaults, filled with designated initializers, that `RhiDevice::createX` takes.
- **Frame pacing** — command buffers, fences and semaphores per frame context and per swapchain image; the integrator's, not the RHI's.
- **GPU zone** — a named, nested timestamp range on a command buffer (`beginGpuZone`/`endGpuZone`); the profiler's GPU track.
- **Integrator** — whatever sits on the RHI (the engine, an example); provides the window, frame pacing, uploads, deferred destruction.
- **Lavapipe** — Mesa's software Vulkan driver, which CI runs the RHI examples on.
- **RHI** — render hardware interface: a thin, header-only abstraction that executes and never schedules, waits or caches.
- **`RhiWindow`** — the window layer's contract with the RHI (instance extensions, `createSurface`); no window system code under `src/rhi/`.
  Without `createSurface` the device has no surface.
- **Offscreen swapchain** (`RhiOffscreenSwapchain`) — a swapchain with no window: three images the device owns, sized by `resize`. A headless
  view renders into one; a hosted view also reads each frame back.

## Runtime access: RPC, records, log, profile, cvars

`src/rpc/README.md`, `src/introspect/README.md`, `src/log/README.md`, `src/profile/README.md`, `src/cvar/README.md`.

- **Console command** — a script line's and the command line's word (`camera`, `lod`, `record`) that maps to a method; script lines and live
  calls run the same code. ngen-view has no console window: a script and `ngen-cli introspect call` are its console. ngen-editor's Console pane
  shows the log of the editor, its hosted view and the asset server, and runs the editor's console commands.
- **Cvar** — a console variable: a typed setting (`cvar::Bool`, `Int`, `Float`, `Enum`, `Vec3`) declared in code by its owner with a dotted
  name (`render.shadow.cascades`), a default and a description. Read and set through the `cvars` record, the `cvar.*` methods, the `cvar`
  console command and the Cvars window. Its *group* is the name's first two parts.
- **Endpoint** (`RpcEndpoint`) — one per long-running process: an RPC server, a discovery file, main-thread dispatch, the log stream and
  the *topics*.
- **Event** (log) — `LOG_EVENT` / `LOG_WARNING` / `LOG_ERROR` with a category (`Scene`, `Render`, `Engine`, `Asset`), a CamelCase
  type, a stable name, a text and fields.
- **Frame budget** — the frame time content is measured against (`profile.budget.frameMs`, 16.7 ms); the frame budget overlay (Ctrl+B) shows
  the GPU's passes by group as bars against it.
- **Group** (profile) — a zone's colour and category: Frame, Scene, Assets, Jobs, Ui, Tools, Render, Culling, Geometry, Shadow, Lighting, Post,
  Upload, Io, Wait.
- **Introspection** — reading and driving a running process from outside: records, methods and the log through `ngen-introspect`.
- **Level** (profile) — *guide* zones (the overview, shown by default) or *detail* zones (everything finer); both always recorded.
- **Log** — a process's flow and messages (not data) as structured events, always on, printed to its console and streamed over RPC to
  subscribers. The console is the log. (Until November 2026 the engine called it the trace; a *trace* elsewhere is a timing capture, which
  here is the profile.)
- **Method** — a JSON-RPC method named `area.verb` (`view.camera.set`) with typed parameters; `rpc.describe` lists them.
- **Plot** — a value over time sampled where produced (frame times, uploads, GPU busy), kept with the zones and sent to Tracy.
- **Record** — one named piece of a process's data as JSON (`status`, `culling`, `streaming`, …), read with `introspect.get`. Data is a
  record, never a log event. `record <name> <file>` writes one at an exact frame.
- **Responder** (`RpcResponder`) — how a handler answers, at once or frames later (a screenshot, a readback).
- **Ring** — a process's always-on buffer of its last 65,536 log events.
- **RPC** — JSON-RPC 2.0 over loopback TCP, frames with optional binary attachments; how processes and agents talk.
- **Severity** — how much a log event matters: `info` (flow), `warning` (worked around), `error` (failed). A clean run has no warnings or
  errors.
- **Source location** — a profiler marker: its name, file, line, function, group and level. Tracy's word.
- **Topic** — a notification an endpoint sends to the connections subscribed to it (`rpc.subscribe {topics}`): what the process changed by
  its own hand, such as ngen-view's `view.selection.changed` and `view.gizmo.released`. `RpcEndpoint::publish` sends it. The log is a stream of
  its own (`log.subscribe`), not a topic.
- **Track** — one thread's zones in the profiler (Main, Render, Scene, Worker N, RPC I/O, …), plus the GPU track.
- **Tracy** — the external profiler, a second sink inside the collector for whole sessions; nothing in the engine reads back from it.
- **Zone** — a timed CPU or GPU range from a marker (`PROFILE_ZONE`, `PROFILE_GPU_ZONE`); frame-graph passes, RPC calls, jobs and render
  extension hooks get one by themselves.

## Project and process

`AGENTS.md`, `docs/README.md`.

- **ADR** — an architecture decision record in `docs/adr/`, Nygard format, numbered in decision order; superseded records are kept.
- **Plan** — `docs/plan_<topic>.md`: status, current state, scope, steps, visibility, verification. *Landed*, *in progress*, *superseded*.
- **Review** — a review artifact in `docs/reviews/`.
- **Roadmap** — `docs/roadmap.md`: planned, open and parked work. Items *parked* with a *trigger* that would bring them back.
- **Runtime access and visibility** — the standing rule that everything is reachable by an agent (records, methods, console commands) and visible to a
  human (a window, view or overlay).
- **Test** — an `expect.json` beside a *test scene*: the steps to take in a view (method calls), the record values a correct run shows (a path
  and a comparison each) and the warnings its log may hold; its name is its folder's. A check marked *known* names the engine problem it fails
  by and reports *known* while it fails and *fixed* once it passes (`src/testrunner/README.md`). Run by *ngen-test*, or in the editor's Tests pane
  through its hosted view (`tests.run`). Not an RHI *example*'s `--check`.
- **Test scene** — a small, standalone USD scene in `assets/tests/<name>/` showing one feature, whose layer doc says what a correct run shows in
  the view's records; its viewpoints are `Camera` prims under `/Cameras` (`assets/tests/README.md`). First called *example scene*. Older ones:
  `assets/three_cubes.usda` (smoke test), `assets/layered/root.usda` (composition). The large scenes are *benchmarks*, git-ignored: Intel's New
  Sponza (materials), the test world (streaming), Caldera (large; no longer the streaming target).
- **Vertical slice** — the roadmap's order of work: the thinnest working version of every piece (streaming, meshlets, editor, gameplay,
  physics, animation, rendering gaps, a first game) before depth.
- **Visibility pass** — the check at the end of each vertical-slice step over what it touched: records, methods, console commands, windows, and where it
  sits in the engine's flow.

## Words with more than one meaning

| Word | Meanings |
|---|---|
| base | a class's base (an *inherits* edge); the base a change is compared with in `ngen-code` |
| batch | an upload batch (`UploadBatch`); a batch of events on the log stream. The scene thread's round is a *scene update* |
| bucket | a culling bucket (single/double-sided × opaque/cutout/decal); nothing else |
| cell, region, tile | test-world streaming areas; *region* is also a copy region of the RHI (a range of a buffer or a texture), *tile* a shadow-atlas cascade tile |
| component | a future gameplay component; a UI or software component in prose. The World's data beside its prims is its *tables* |
| Changes pane | `ngen-code`'s pane of changes against a base (lines and structure); `ngen-editor`'s pane of the opinions in the edits layer, not yet applied to the scene's layers |
| content | a World content (stage, prototype, level); "content developers" means the people authoring worlds |
| flow | where a change sits in the engine's flow (the order its steps run in, in a library README); a function's flow in `ngen-code` (its calls, loops and branches in order) |
| frame | the main thread's `ViewFrame`; a render frame on a frame context; an RPC frame (length-prefixed message); a script's frame number |
| graph | the frame graph (passes and resources); the project graph (`build.cpp`) and the IR's build graph; the code graph (`ngen-code`) |
| group | a LOD group (a LOD root placed, its level picked on the GPU); a profile group (zone colour); a cvar group (name prefix); a workgroup of 256 culling slots (group box) |
| history | occlusion culling's per-instance visibility from last frame; the profiler's seconds of zones (`profile.history.seconds`); a tool's selections, back and forward (`app.history.*`) |
| hooks | `ViewHooks` (main-thread frame steps); `RenderExtension` hooks (render-thread frame points) |
| instance | a USD instance (shares a prototype); an instance the renderer draws (one prim's submesh, `RenderMeshInstance`) and its GPU record; a point of a PointInstancer is neither |
| level | a LOD level; a mip level; a profile level (guide/detail); a depth pyramid level |
| log | the log (a process's events, `LOG_EVENT`); the build log (`.ngen-buildlog`); the draw log (per-draw records); `AssetClient::log` (what a client asked for and received) |
| pack | to pack (the process); a pack (a packed scene file: layer, mesh, material pack); a meshlet pack (task shader output) |
| pass | a frame-graph pass (GPU work); a placement pass (scene thread) |
| phase | occlusion culling's first and second phase |
| ready | a LOD level ready (its placement waits for nothing); the scene ready (every resident level ready, uploaded and drawn) |
| record | an RPC record (named JSON data); a GPU instance, culling or draw record; an asset cache record; the `record` console command |
| residency | a LOD level's residency (asked for by the camera's position); a LOD group's residency mask (which levels' meshes are in the geometry pool) |
| resident | a LOD level asked for by the camera's position; the process's resident memory (`profile::residentBytes`) |
| root | a LOD root; the root layer; the asset server's working directory (asset ids are relative to it) |
| slot | an instance slot; a texture slot; a streaming root's slot (streaming view); one of the three frames in the shared frames |
| snapshot | `SceneSnapshot` (scene thread → main); `RenderSnapshot` (main → render); a debug snapshot (render tools → main) |
| state | a resource state (RHI barriers); a streaming state (finest resident level); a tool's state struct; an asset's state in the asset server, its last step |
| notice | a change notice (`asset.changed`, the asset server telling a client its sources changed); the view's notices (what it changed by its own hand and publishes on its topics: selections, gizmo releases; the `notices` record) |
| outline | ngen-code's Outline pane, the targets by row; a function's flow outline in `ngen-code`'s flow pane |
| step | one call of `ViewFrame`'s fixed order; a flow step in `ngen-code` (a call, loop, branch… of a function; its calls numbered through the function); an asset step, what the asset server did with an asset |
| tag | the LOD tag (normal alpha); a GPU zone's tag (its source location's id) |
| tool | a program in the app shell (`appshell::Tool`: ngen-code, ngen-editor, ngen-introspect); a part of `src/tools` (LOD, Streaming, debug camera, gizmos); the gizmo tool (move, rotate, scale, `view.gizmo.tool`); "the tools" in prose, every program but ngen-view |
| variant | a build variant (platform/config); a USD variant (of a variant set) |
| view | ngen-view; the `view` library; a hosted view (the editor's 3D View); a culling view (camera, cascades, phase 2); a view mode (`view` console command) or debug view (`debugview` console command); a canvas's camera for one frame (`uiwidgets::CanvasView`) |
| version | a World content's version (each compose); a pack rule's version; the IR and scene-pack format versions |
