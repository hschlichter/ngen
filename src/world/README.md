# World

The World is the runtime scene: every prim of a scene, composed from its scene packs (`src/asset/README.md`, "Scene packs"), with no USD
in it. `WorldComposer` composes it as USD composes a stage, for what the engine composes; `World::visit` walks it with every prim's full path and resolved state (ngen-worldcheck's fingerprint); ngen-view walks the stage and the contents itself, by their links, to place them (`src/view/README.md`, "The placement tree"). Nothing here fetches:
the caller feeds the composer packs from the asset server.

![USD files (a root layer, its sublayers, a referenced asset, a payload per LOD level, variant sets) packed by ngen-packer-usd into layer packs, composed by WorldComposer into a World of prims and tables, read by ngen-view's placement and by ngen-worldcheck, whose fingerprint is compared with ngen-usdcheck's from OpenUSD.](../../screenshots/world_overview.svg)

| Files | What |
|---|---|
| `world.*` | `World`, `WorldContent`, `Prim` and the tables, `visit` |
| `worldcomposer.*` | `WorldComposer`: layer packs to a `World` |
| `xformops.*` | a prim's local transform from its `xformOpOrder` |
| `fingerprint.h` | the fingerprint line `ngen-worldcheck` and `ngen-usdcheck` print |
| `primpath.*` | prim paths: a child's path, a content's path joined where it is placed, whether a path is at or under another; the view and the tools use the same |
| `loadrules.h` | which payloads load, as `UsdStageLoadRules` decides it; header-only and C++20, so `ngen-usdcheck` decides with the same code |

## What a World holds

- **Every composed prim is an prim**, whatever its type or purpose: scopes, shaders, guides, classes, `over`-only prims, inactive prims
  (without children, as in USD). What is drawn is decided when the World is read (purpose, visibility, LOD levels), not by leaving prims
  out.
- **Instanced content is kept once.** An instance (an instanceable prim with arcs) names a prototype in `World::contents` and has no
  children of its own; instances with the same arcs share one prototype. A prototype's paths are relative to it (`/Top`); `visit` expands
  instances and gives every prim its full path.
- **An prim** has its name, type, parent and children, whether it is defined, abstract (a class) and active, its point count (point-based
  prims), its authored purpose and visibility, its local transform (types that are `UsdGeomXformable`), the mesh asset its geometry is and the
  material asset it is, its variant sets as composed (`variantSets`: each set, the variant selected, the variants its nodes author and whether a
  session opinion selects it), and, for a material, its
  own inputs as composed (`materialInputs`, its interface), and its material binding (the
  bound material instance as a key, `materialInstanceKey`: its pack's asset id and its inputs' values, `<asset>?<input>=<value>&…`, and
  `strongerThanDescendants`). The material uses the referenced pack with the local input values.

  The composer writes numeric components as comma-separated decimal values. Each value keeps enough digits to recover the original number.
  Two distinct input values must not produce the same instance key.

- **Tables** beside the prims, per content: lights (UsdLux's inputs, with UsdLux's fallbacks, "Lights" below; a dome's image, its `texture:format` and its
  pole axis, `Y` for a `DomeLight` and `poleAxis` for a `DomeLight_1`), LOD roots (levels, default index, loaded levels,
  and every heuristic it names, `LodRoot::heuristics`) point instancers (`PointInstancerData`: prototypes,
  and per point its prototype, its transform from `positions`, `orientations` and `scales` as UsdGeomPointInstancer composes them, and whether
  `invisibleIds` hides it; arrays not matching `protoIndices` make no points, as in USD) and payload placements (asset ids, loaded,
  `extentsHint`; `pending` while a loaded payload's layer pack is not held, `failed` once it failed).
- **Scene metadata**: the root layer's up axis and meters per unit, with USD's fallbacks (Y, 0.01) when it authors none; the root layer
  stack's asset ids.
- **`visit`** resolves down the hierarchy: world transforms (`!resetXformStack!` included), visibility (an invisible prim hides its
  subtree), purpose (inherited from the nearest ancestor that authors one), the bound material (the nearest binding, unless an ancestor's is
  `strongerThanDescendants`), and whether the prim is in a LOD level its root doesn't draw, and whether it is under a PointInstancer's prototype beneath the
  instancer (drawn per point, not where it is; it is still visited, as it is a prim of the stage).


### Lights

`Light` (`world.h`) holds a light's inputs as composed, with the schema's fallbacks: an omitted `inputs:intensity` is 50000 on a `DistantLight` and 1 on
the others, `inputs:angle` 0.53°, `inputs:radius` 0.5, `inputs:normalize` and `treatAsPoint` off. An authored 0 or false stays that. `shaped` says ShapingAPI
is applied or its inputs authored; `ignoredInputs` names the inputs authored to something with an effect that the engine doesn't read (a colour temperature
that is on, `inputs:specular` other than 1). Light filters and light linking aren't read and aren't listed. The World says nothing of what a light does: its strength, and which lights the engine draws, are the
view's (`src/view/README.md`, "Lights").

**Authoring for a game.** Set `inputs:normalize = 1`. Intensity then sets how bright a light is, and its angle or radius only how large it looks and
how soft its highlight is. Without it, UsdLux multiplies by the light's size: a sun of intensity 3 at 0.53° arrives as 0.0002, and doubling a lamp's radius makes
it four times as bright. A lamp is a `SphereLight` with `treatAsPoint = 1`. Turn `inputs:shadow:enable` off on every sun but the one that casts shadows.

## Composition

![The index of /World/Tree as a tree of nodes in strength order: the root node, a reference with a variant under it, and a payload; one attribute resolved by the first opinion, and a child's index.](../../screenshots/world_prim_index.svg)

`WorldComposer` follows USD's prim indexing (`pxr/usd/pcp`), so a World has the prims, types and opinions a USD stage of the same files
has:

- **A prim's index is a tree of nodes**, each a site (a prim path in a layer stack) that contributes opinions. The root node is the root
  layer stack at the prim's path; a reference or payload adds the index of its target, in the target file's layer stack, under the node
  whose spec authors it. Opinions are read from the nodes in strength order (the tree depth first, a node before its children; in a node,
  its layers strongest first), per attribute: the first opinion wins.
- **Siblings are ordered as USD orders them**: variants before references, references before payloads, an arc authored deeper in namespace before one
  coming from an ancestor, then in authored order. Arcs authored on several layers of a stack are taken strongest layer first, each once.
- **A child's index** is its parent's with every node's path extended by the child's name, plus the arcs authored at the child's path. A
  reference to a prim that isn't a root prim brings its ancestors' arcs too.
- **Namespace mapping**: a node maps its target's path to the authoring prim's; relationship targets (material bindings, LOD heuristics)
  are mapped through the nodes above the spec that authors them. An internal reference maps paths outside its target unchanged, as in USD,
  so a binding to a material outside the referenced prim still resolves.
- **The default prim**: a reference or payload naming no prim targets the target file's `defaultPrim`.
- **Variant sets**, as Pcp composes them: a prim's sets are those any node of its index authors (`variantSetNames`); each set's selection is
  the strongest `variants` opinion for it anywhere in the index, so a referencing layer's selection beats the asset's own, and a stronger
  sublayer's beats a weaker one's. The selected variant is a node under the one that authors the set, at its variant path
  (`/asset{shape=a}`), and its own arcs and sets compose with it (nested sets, a reference inside a variant). A reference's target leaves
  its own sets to the prim composed; the target's ancestors choose theirs where they are. A set with no selection composes no variant (no
  fallbacks), and a selection naming a variant that isn't authored is a message. The variant nodes are kept nodes of an instance, so
  instances with different selections have different prototypes.
- **Session variant selections** (`setVariantSelection`, the view's session opinions): the strongest selection of a set for a prim by its
  full path, as a session layer's `variants` opinion is. They apply to the stage's own prims and to LOD levels outside prototypes; one below an
  instance is ignored and reported, as USD ignores session opinions there. A selection on an instance prim itself gives it a prototype of its
  own. Changing one drops every kept content, as a changed pack does, since a selection below a kept content's root doesn't change its key.
- **Instancing**, as USD's `Pcp_ChildNodeIsInstanceable`: an instanceable prim is an instance when an arc authored on it brings specs. Its
  prototype keeps only those nodes (with specs, in the subtree of an arc authored on the instance) and composes once for every instance with
  the same ones; every other node is inert below the instance: the local layer stack, and arcs from the instance's ancestors (a model file's
  own children of a prim it references in). The instance itself keeps all its opinions.
- **Not composed**, as the packer reports: inherits, specializes, relocates, layer offsets. A prim inheriting from a class
  has the class's children and opinions in USD and not here.

Children are ordered by the strongest spec that names them, then the weaker ones'. USD orders a prim's children the same way when one spec
names them all, which is where order matters (a LOD root's levels).

## Loading: payloads and LOD levels

Which payloads load outside LOD levels is the load rules' (`loadrules.h`, `setLoadRule`, `setLoadPolicy`), as `UsdStageLoadRules` decides it:
rules by prim path (`All`: the prim and its descendants; `Only`: the prim alone; `None`), the most specific at or above a prim deciding, and
the open policy (load all, as by default, or load none, `--unloaded`) for a prim no rule covers. A prim no rule loads still loads when a rule
below it loads something, so that what is below can be reached. In the stage's own content each payload prim is decided by its own path, not
by its parent's decision; an instance's interior loads as the rules give the instance's descendants (no rule applies inside an instance, and
one there is reported). A streaming LOD level's payloads are residency's, never the rules': a rule inside a level is reported and ignored.
`ngen-usdcheck` loads with the same rules, so the fingerprints compare.

Every payload the rules load loads, except those under a LOD root's levels that aren't loaded. A LOD root (a prim with `LODRootAPI`) has as levels, finest first, the
children UsdLod counts as LOD items: defined, active and not abstract (an `over` naming a child isn't a level, and doesn't shift the indices). UsdLod
also asks them to be loaded; here loading a level is the engine's, so a level counts loaded or not, and a child defined only by its payload counts.
`ngen-usdcheck` counts them the same way.

![The two kinds of LOD root side by side: a streaming root whose levels are payloads, each a linked content of its own, and a LOD-group root whose levels are composed in place and picked per placement by the GPU.](../../screenshots/world_lod_root_kinds.svg)

**Two kinds of root, from what is authored** (`LodRoot::streams`):
- **Streaming**: a level has a payload. A root wants a level, `lod:default:index` until `setLodLevel` sets one for its path, and loads the
  levels the reader sets for it (`setResidentLevels`: ngen-view's residency), else the desired one and its coarsest. `visit` draws the finest loaded
  level not finer than the desired one, else the coarsest loaded one; a level the reader hasn't made resident isn't loaded, so it falls back to
  a coarser one. Whether a loaded level has everything it draws is the reader's to judge (ngen-view's, `src/view/README.md`, "Switching
  levels"). Each level is a content of its own (below).
- **LOD groups**: no level has a payload (levels that are references or inline, as an asset's `lod0`… into its one geometry file). Every
  level is composed in place with the root's content, as USD composes it, and is loaded (`LodRoot::loaded` holds them all); which one draws
  is the renderer's, per placement, and `visit` walks them as children. Loading, linking, `setLodLevel` and the sections below concern
  streaming roots.

A root keeps every heuristic its `lod:heuristics` names (`LodRoot::heuristics`, in authored order), each as UsdLod's queries read it
(`LodHeuristic`): a `LODDistanceHeuristic`'s `center` and, when its `boundingVolume` names a boundable with a valid extent, that box; a
`LODScreenSizeHeuristic`'s extent (its `boundingVolume`'s, else its own `extent`, else UsdLod's -1..1) and `projectionMethod`; `thresholds` and
`blendThresholds` as authored, and its domain (`lod:domain`, `LodDomain`): `imaging` decides what is drawn, `streaming` (a domain token of the
world's own; UsdLod has no residency) what is resident: its thresholds are the load radii and `streaming:unloadThresholds` (a custom attribute,
one per load threshold, on its coarser side) the unload radii. One the engine doesn't read says why (`unusable`: another type, `physics` or
`audio` (the engine has neither) or another domain, no thresholds, thresholds out of order for its kind, unload thresholds that don't match the
load ones, bounds that aren't finite). Which one measures a root is the reader's, per domain: `chooseLodHeuristic` picks by a preference
(distance first, screen size first, or the first usable one, as UsdLod has a renderer choose); a root with no usable imaging one keeps its
default. `streamingState` is a streaming heuristic's state for a root: the finest level that must be resident, finer at once by the load
thresholds, coarser than the previous state only past the unload thresholds. `checkLodAuthoring` checks the streaming authoring contract for a
root against the root above it: a threshold per level boundary, each imaging distance threshold at or before its load radius, each load radius
at or before its unload radius, a child's imaging thresholds and unload radii inside its parent's first imaging threshold and load radius; it
reports, it corrects nothing. `pickLodLevel` is UsdLod's `ComputeLOD` for both kinds, with its blend bands (inside one: the finer level and the next one's share), and
hysteresis at a boundary without a band, against the level desired before; the view and the GPU's pick follow it. `ngen-worldcheck` and
`ngen-usdcheck` print every root's heuristics (`--lod-heuristics`, unload thresholds included), `ngen-worldcheck --lod-authoring` the contract's
findings over the roots it reaches, and `ngen-usdcheck --lod-picks` gives UsdLod's fractional level for given cameras. A level's own authored visibility is for readers that don't select LOD (UsdLod's recommendation is the default level visible, the others
invisible): the level the engine draws is shown whatever it authors, and visibility below it applies as usual (`Prim::lodItem`).

A LOD root inside a prototype loads, in the prototype, every level any of its instances wants; which level each instance wants and draws
is state of the instance (`World::lodLevels`, by the root's full path), outside the prototype. USD instead gives instances with different
loaded levels different prototypes.

**A level is a content of its own.** A LOD root's children are stand-in prims, one per level; each is linked (`Prim::linkedContent`) to
a content in `World::contents` whose prim 0 is the level prim itself, composed loaded or not (a loaded level's payload brings opinions
for the level prim too), with everything under it. `visit` walks a level as that content. Which levels load is decided after composing, by
linking (resolution): so changing a level never changes the content its root is in, only which level content its stand-in links to.

**Only LOD levels and prototypes are contents** (`WorldContent::kind`), besides the stage. A prim with payloads that isn't a level is part of
the content it sits in, loaded with it, as USD loads it: a pack arriving for it recomposes that content. A world that puts thousands of
payloads in one level pays for it in that level's composition rounds.

## Composed content is kept across composes

![World::stage linking to World::contents: instances to a shared prototype, LOD level stand-ins to level contents, -1 until a content is complete, a released content emptied in place, a version per content.](../../screenshots/world_contents.svg)

The stage is composed again every compose; prototypes and level contents are kept in one store (`World::contents`, at stable indices) and
reused by key: a prototype by its kept nodes, a level by its prim index (every node's site, arc and namespace mapping) and whether it loads.
**A content is linked only once it is complete**, composed with every pack it named held (or failed): until then an instance's `prototype`
and a level stand-in's `linkedContent` are -1, so nothing that reads the World sees a partial content. An instance whose prototype isn't
complete yet leaves the content it is in incomplete too, so that one isn't linked either; a LOD root whose levels are all still composing
draws nothing. A content composed while a pack it named wasn't held (a gap) is composed again, in place, the next time it is reached;
one that had every pack is reused as it is, since a pack arriving later is one it didn't name. Layer stacks are kept too, as the kept
contents' indexes point at them, and rebuilt in place when one missed a sublayer or a pack changed. A pack that changes keeps every content
the change can't reach ("A pack that changes", below). `stats()` says what the last compose composed, kept, reached, released and completed
(each content with the composes it took), what changed packs released before it, and how long the stage, the resolution and the bindings
took.

Every content has a `version`, new each time it is composed: a reader can keep what it derived from a content by version. After each compose
and relink, a kept content the resolution didn't reach is let go at once (`stats().released`): emptied in place (its index stays, a new
version, no prims) and composed again if it is reached later. A content being composed (incomplete, composed this round) and the
prototypes it uses yet are held, so a level waiting for packs doesn't compose its prototypes again every round. Which levels stay loaded is
the caller's (`setResidentLevels`).

Material bindings are resolved every compose, in their own content first and then anywhere in the World by full path, as a target may be in
another content (a level's material outside the level). A level in a prototype names its prototype's prims at the path of the instance the
prototype was composed for; those are looked up in the prototype, as that instance's own content may not be linked yet.

## A pack that changes

`addPack` of an id already held (a repack, an edit saved by ngen-editor) compares the new pack's specs with the old one's (`PackPrim`'s
`operator==`): the changed paths are those whose spec differs, is new or is gone, with the parents of the new and gone ones, whose children
changed. Each kept content records the sites it read while it was composed (`ContentInfo::sites`): per layer stack, the paths of the non-inert
nodes of every prim it composed, each covering the paths under it (a variant's specs, `/asset{shape=a}Geom`, count as under its prim).
A content is reached when a layer of one of its stacks changed at or under one of its sites; it is released in place, as an unreached one
is, and so is every content that uses a released prototype, since only the content composing an instance composes its prototype again. A
released level is composed again by the resolution, which links every level each compose. Everything else is kept with its version, so the
view places nothing again that didn't change.

- An ancestor's change doesn't reach a content: what an ancestor's spec can change below it (its arcs, its variant selections, its
  instanceable flag) changes the nodes the content is found by, its key, so the stage, composed every time, finds a new content.
- An instance's opinions its prototype doesn't keep are inert nodes and add no site, so editing one instance doesn't compose its prototype
  again.
- A reference or payload whose target prim isn't in its layer stack yet adds the target's site too (`Node::missed`): the content read it and
  found nothing, so adding the prim there later reaches the content and the arc composes.
- A change to a layer's own fields (sublayers, default prim, up axis, meters per unit) drops every kept content, as any content may read them
  (`stats().allDropped`).

`lastChange()` gives the changed paths of the last `addPack` that replaced a pack, for a caller with its own state by prim: ngen-view drops
its local opinions on those prims. `stats().invalidated` counts what changed packs released before a compose; ngen-view's `PacksComposed` and `scenethread` record show it.
`ngen-worldcheck --swap` checks it against a fresh compose ("Checking a World against USD", below). In the profiler: `AddLayerPack`, with
`Invalidate` under it.

## Composing in rounds

![compose() in rounds: each returns the packs it names and lacks, the caller fetches them from the asset server and addPacks them, a pack that can't be had is markFailed, until nothing is needed.](../../screenshots/world_compose_rounds.svg)

`compose()` composes from the packs held and returns the layer packs it names and doesn't hold: sublayers, references, and the payloads it
loads. An arc to a pack that isn't held yet composes as a gap. The caller fetches what is needed, `addPack`s it and composes again until
nothing is needed; each round goes one level of arcs deeper. A pack the server couldn't provide is `markFailed`, and its arcs compose as if
they weren't authored. `messages()` lists what the last compose couldn't compose: a reference to a file with no default prim, a target
that isn't there, an arc cycle, a binding to a prim that isn't there.

In the profiler (`src/profile/README.md`, group Scene, on the scene thread that calls it): `WorldCompose` and `WorldRelink`, and under them
`ComposeOnce`, `Resolve` (a `ResolveLodRoot` per streamed LOD root reached), `UpdatePrototypeLevels`, `ComposePrototype`, `ResolveHeuristics`,
`ResolvePrototypes`, `FinishCompose` (`GatherMessages`, `ResolveBindings`) and `ReleaseUnreached`.

## Checking a World against USD

`ngen-worldcheck` (`src/apps/worldcheck.cpp`) composes a scene from its packs, fetched from its variant's asset server, and prints its
fingerprint; `ngen-usdcheck` (`src/apps/usdcheck.cpp`, linking OpenUSD) opens the same scene with OpenUSD, loads the same payloads, and
prints USD's. The two are compared as files:

```sh
./_out/linux-vulkan/release/ngen-usdcheck --transforms --output /tmp/usd.txt assets/layered/root.usda
./_out/linux-vulkan/release/ngen-worldcheck --transforms --output /tmp/world.txt assets/layered/root.usda
cmp /tmp/usd.txt /tmp/world.txt
```

`--swap <id>=<other id>` composes the scene, then adds the other asset's layer pack as the id's, as a repack does, composes again and prints
that; `--replace <id>=<other id>` composes with the other pack in place of the id's from the start. The two print the same when the
composer keeps only what a changed pack doesn't reach; stderr says what the swap released and composed again:

```sh
./_out/linux-vulkan/release/ngen-worldcheck --transforms --swap assets/layered/model.usda=assets/layered/model_edited.usda --output /tmp/swap.txt assets/layered/root.usda
./_out/linux-vulkan/release/ngen-worldcheck --transforms --replace assets/layered/model.usda=assets/layered/model_edited.usda --output /tmp/fresh.txt assets/layered/root.usda
cmp /tmp/swap.txt /tmp/fresh.txt
```

A fingerprint (`fingerprint.h`) is one line per prim, instances expanded, sorted: its path, its type and its point count (0 unless it is
point-based), and with `--transforms` its world matrix. `--lod <root path>=<level>` sets a LOD root's level before composing, in both tools;
`--variant <prim path>:<set>=<variant>` sets a session variant selection (a session layer's, in `ngen-usdcheck`), and `--load`,
`--load-only`, `--unload` and `--unloaded` add load rules and the open policy, in both tools; `--instancing` prints instance and prototype
counts instead; `--instancers` prints every PointInstancer's points instead, a line each: the
instancer and the point's id, its prototype, whether it is shown, and its world matrix (USD's from `ComputeInstanceTransformsAtTime`, as
authored: a half-precision quaternion isn't normalized, in either). Both run in the asset server's directory; `ngen-usdcheck` reads the files from
disk there. A prim the packer warned about (an inherit, an `over` authoring geometry) differs where the warning says it does.
