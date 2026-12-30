# View

The `view` library is ngen-view's runtime: the scene it shows, the camera, picking, and the frame with the hooks the tools and the UI join it by. It
includes nothing of the tools (`src/tools/README.md`) or the UI (`src/ui/`), so the engine's methods and records answer without them. The program's
`main` is `src/apps/view.cpp`: arguments, wiring, the window's input and the loop. The LOD and Streaming tools and the debug camera, described here,
live in `src/tools`.

![A flight over the streaming test world in the LOD level view: each LOD root's drawn level colours what it draws, finer near the camera, as levels load and switch](../../screenshots/view_hero.gif)

## The scene

The view shows a scene composed from its packs, with nothing of USD in it (`src/world/README.md`). `ViewScene` (`viewscene.*`) owns a scene thread
that holds the composer, the packs and the libraries, and nothing about it waits:

- **Requests** (`open`, `setLodLevel`, `setPurposeShown`, `refresh`, `setLocalTransform`, the session opinions, `queryPrim`) return at once and are
  taken in order.
- **A scene update** takes the requests and the asset server's answers, composes with the layer packs held, requests what is missing, and runs a
  placement pass.
- **It publishes** a `SceneSnapshot`, which the main thread takes once a frame and every query reads, and the changes for the renderer.

**What draws while things arrive**: a prim draws once its mesh is on the GPU. A texture still uploading samples white, an opacity texture draws
opaque, a missing material uses the display colour. An asset that arrives again unchanged keeps its library entry and isn't uploaded again.

**Ready** means everything wanted is loaded, uploaded and drawn: the scene thread has nothing queued, requested, unplaced or unpublished (so a
moving camera's levels count), and the render thread has applied every change with no upload or pipeline pending. `ViewFrame::updateReadiness`
checks once a frame and logs `SceneReady`.

**The start**: until the scene is first ready, the camera frames what has arrived (`--camera-frame=/prim`) unless moved by hand. `--camera` sets a
pose before the first frame, or a camera the scene authors once the scene names it (`StartCameraPlaced`, `StartCameraNotFound`), so what loads
first is what that camera sees. Script frames, `--frames` and `--screenshot` count from the first ready (`--no-wait-ready` from start-up), and
methods that change what is drawn (`view.lod.set`, `view.purposes`, `view.repack`, `view.waitReady`) answer once the scene is ready again.

### How a scene reaches the screen

![The five stages from the asset server's stream through the scene thread, the main thread and the GPU scene to a ready scene, with the record that shows each](../../screenshots/view_scene_to_screen.svg)

1. **Asset client**: requested, received, failed, in flight (the `assets` record).
2. **Scene thread**: requests, scene updates, composes and placement passes, assets in flight, packs held, library entries (`scenethread`).
3. **Scene changes**: what a pass changed, taken by the main thread and handed to the render thread.
4. **GPU scene**: changes drawn, the tables, the upload queue and the geometry pool (`gpuscene`). The budgets are cvars,
   `render.upload.budgetMiB` and `render.geometry.limitMiB`.
5. **Readiness**: ready or loading, the script's hold, the last load's frames (`scenethread`).

The log follows it: `SceneRequested`, `PacksComposed`, `SceneAssetsReceived`, `ContentComposed`, `PlacementsChanged`, `ResidencyChanged`,
`LevelsSwitched`, `LevelsUnloaded`, `AssetsRefreshRequested`, `SceneReady`, and `SceneAssetFailed` or `CompositionMessage` warnings.

### Opening another scene

A view opens any number of scenes, one after another. `view.scene.open {scene, camera?}` (`scene-open`) replaces the open scene, and
`view.scene.close` (`scene-close`) opens the empty one; with no scene argument a view starts empty. Both are `ViewScene::open`:

- the scene thread makes a new composer and drops the packs, streaming state and LOD choices; another scene also drops the session opinions;
- the next pass releases every placement, so every library entry leaves the renderer; a late answer for the old scene is released the same way;
- the call answers when the new scene is ready;
- the camera stays, or goes to `camera` once the new scene names it, as `--camera` does. Until then the scene loads its default levels, never
  what the old camera position would load.

The selection, settings and windows stay. Slot lists keep the longest scene's length and reuse freed slots, so `culling.instances` counts dead
slots too; `scene.meshInstances` counts live instances.

### The placement tree

![A worked placement tree: the stage, prototypes at USD instances, a LOD group, a streaming root with a drawn and an undrawn level, a point instancer, and the instance slots they take in RenderWorld](../../screenshots/view_placement_tree.svg)

What is drawn is a tree of placements (`placement.h`): a content of the World (the stage, a prototype at an instance, a LOD level at its root) at a
world transform, with the purpose and material binding it inherits there, or a `PointInstancer`'s points. A placement owns its prims' instances and
its children: the instances and point instancers in it, and a placement per loaded level of each LOD root, of which only the drawn level draws.

- **LOD roots**: a streaming root (levels as payloads) has a placement per loaded level. A LOD-group root (levels in place) is a *group*
  (`RenderLodGroup`): every level is placed, its instances tagged with the group and level, and the renderer draws the level the group picks each
  frame (`src/renderer/README.md`, "LOD groups"). A camera move changes nothing on the CPU for a group.
- **Passes**: after a compose, a level evaluation, arrivals or a gizmo move, a pass places the stage again. A placement is rebuilt only when its
  content, transform, inherited state or awaited assets changed, and a pass enters a placement only when something below it waits or changed
  (`pending`). Each content is walked once per version and inherited state (`ContentWalk`).
- **Instances**: `RenderWorld` holds a slot per instance (a prim's submesh). A rebuilt placement keeps its slots, so an unchanged draw sends
  nothing. The slots a pass touched are its `SceneChanges`, which the renderer applies (`src/renderer/README.md`, "Scene data on the GPU").
- **Libraries**: `MeshLibrary`, `MaterialLibrary` and `TextureLibrary` keep one entry per asset, shared by every instance. An entry is held while
  a placement uses it, drawn or not, so a root switching to a loaded level uploads nothing; what nothing uses leaves at once.
- **Off the main thread**: published snapshots share unchanged parts with the one before, and a snapshot the main thread lets go of is freed on
  the scene thread, so `update` and `takeChanges` swap pointers and wait on nothing large.

### What is drawn

- **Prims** that are active, defined, not abstract, visible, in a drawn LOD level, with a mesh, and of a shown purpose: `default` and `render`
  always, `guide` and `proxy` when on (`scene.purposes.guide`, `scene.purposes.proxy`, `view.purposes`).
- **Point instancers**: each visible point draws its prototype at the instancer's transform times the point's; its draws are named
  `<prototype>#<id>`.
- **Materials**: a material instance per pack and set of input values (`resolveMaterial`): a mesh's bound material or each `GeomSubset`'s, unless an
  ancestor's binding is `strongerThanDescendants`. A mesh with no material gets one per display colour.

  The scene thread resolves material inputs once per instance key in each placement pass. It applies the composed values to surface inputs and texture parameters.
  If a numeric value has an incorrect size or nonfinite components, the view keeps the authored default and reports a diagnostic.

  The view converts the USD scale, rotation and translation to two affine rows for the mesh coordinates `(u, 1-v)`.
  It uses the opacity transform when only opacity has a texture. If two transforms differ, it logs `MaterialTransformConflict` and uses the colour transform.

  The view resolves `wrapS` and `wrapT` per input. Missing modes and `useMetadata` mean repeat.
  The view also uses repeat for `black` and reports the substitution in the material diagnostic.

- **Transforms** in float, scaled to metres by `metersPerUnit`; the camera's up is the scene's up axis. A prim's transform and bounds for the queries
  are found in the published tree (`findTransform`, `PlacementBounds`).
- **Lights**: a scene is lit by the lights it authors and by nothing else; without any, the lit view is black. `scenelights.*` turns each light as
  composed into what the renderer takes, or into the reason it doesn't light: see "Lights" below. The first drawn dome light with an HDR lat-long
  image becomes the sky (`RenderWorld::environment`); others are logged once (`DomeLightIgnored`).
  The view requests the dome image and its `#specular` form. The `environment` record shows `reflectionAsset`, `reflectionSize`, `reflectionLevels` and `reflections`.
  Use `cvar render.specular on` and `cvar render.sky.on on` to see reflections. The RPC method `cvar.set` controls both settings.
- **Names**: instances and lights carry a prim index; `primPath` gives its path, for the debuggers and dumps.

The `instancers`, `variants` and `payloads` records list the point instancers, the prims with variant sets and the prims with payloads reached while
drawing.


## Lights

Every light of the World goes one way: the composer's `Light` (USD's inputs, `src/world/README.md`) → `interpretLight` (`scenelights.cpp`) in the
placement pass → `RenderWorld::lights`, sorted by instance path → `resolveLights` (`src/renderer/framelights.*`), once a frame on the main thread →
`RenderSnapshot::lights`, which the cascades, the lighting pass, the gizmos and the records all read.

**What lights.** Each light has a state (`SceneLightState`), shown with its reason in the `lights` record and the Lights window:

| State | Lights |
|---|---|
| direct | a `DistantLight`; a `SphereLight` with `treatAsPoint = 1` and no shaping, as a point |
| dome | the one dome that is the sky: the first by instance path that can be |
| pending | a dome whose image is on its way; the domes after it wait, so another doesn't stand in for it |
| excluded | one that can't light as authored: a strength that isn't finite, no direction, a point without area or normalization, a dome that isn't the sky |
| unsupported | a `SphereLight` with a size or shaping, a `RectLight`, a `DiskLight`, a `CylinderLight` |

The last two are logged once per path and reason (`LightUnsupported`, `DomeLightIgnored`). A finite light never lights as a point by itself: the author says so.

**Strength** is UsdLux's: `L = color × intensity × 2^exposure`, times a scale for the light's size (`RenderLight::strengthScale`). It is the light
arriving at a surface that faces the source:

| Light | `inputs:normalize` off (USD's fallback) | on |
|---|---|---|
| distant, half angle θ | `L × π sin²θ` to 90°, `L × π (2 − sin²θ)` above, `L` at 0 | `L` |
| point, radius r, distance d, metres | `L × π r² / d²` | `L / (4 d²)` |

A point's falloff stops at `max(d, r, 0.01 m)`, so nothing close to a lamp gets brighter than on its surface. The radius takes the largest axis of the
light's scale; the record notes when the scale isn't uniform. Domes ignore `inputs:normalize`. What an author should set is in `src/world/README.md`.

**Preview lighting** (`render.lightingMode preview`) replaces all of it, the sky and its reflections too, with a fixed sun and a hemisphere fill
(`render.ambient.*`), to look at an object or an unlit scene. It is the view's setting: nothing in the stage changes, the scene's lights stay
placed and follow edits, and they show as inactive. A marker says it is on, with a button back; a scene without a light to draw offers the switch and
never takes it by itself. Scene is the default in a window and in a hosted view.

- **Look at it**: the Lights window (View menu, `window lights`), the `lights` record, `view.light.list`, the console's `lights`; `view.prims.get` for a
  light's composed inputs, drawn or not. The gizmos (`tools.overlay.lightGizmos`) show suns' directions and points' positions, the preview's in blue.
- **Set it**: `cvar render.lightingMode preview`, View > Preview Lighting, the marker, the Lights window, the light button on the editor's 3D View.
- **The record** answers from a frame drawn after the request. `rendered` is what that frame's lighting pass was given; `current` is false while it is of
  earlier lights or another mode; `revision` counts changes of the lights, not of the rest of the scene. A light's `index` is its place in the GPU list
  (`capture.request` of `directLights`), `null` while it doesn't light. `inFrame` says it lit that frame, the dome as the sky included.

## LOD and streaming

Every LOD root reached while drawing is in the `lod` record: its levels, heuristics, and the level it defaults to, wants, draws and has loaded.

**The LOD heuristic**: each root selects the level its imaging heuristic picks from the camera (`lodMeasure`, `pickLodLevel`). A distance is UsdLod's,
in the stage's units; a screen size is its extent's sphere as a fraction of the window, regardless of where the camera looks. A root naming several
prefers distance unless told otherwise (`lod-prefer`, `view.lod.heuristic`). Inside a blend band a streaming root wants the finer level; elsewhere
going coarser waits for a 20% margin (`lodHysteresis`), so a camera at a threshold doesn't flip a root. A level set by hand (`lod`, `view.lod.set`)
wins until `lod-reset`; with the heuristic off (`lod-heuristic off`) every root wants its default. The scene thread evaluates when the camera moved or
levels changed, and relinks without recomposing (`WorldComposer::relink`). `ResidencyChanged` logs each change.

**Residency** is decided by where the camera is and what is authored, never by time. A root's streaming heuristic gives its state, the finest level
that must be resident (`streamingState`): finer at once inside the load radii, coarser only past the unload radii. That level and every coarser one
are resident, so every level is a ready fallback both ways. A level selected finer than the state isn't loaded early: it draws late.

![A streaming root from above with its imaging thresholds, load radii and unload radii per level boundary, and the state the camera gets at four places](../../screenshots/view_residency_radii.svg)

**Switching levels**: a root draws the finest loaded level, not finer than it wants, whose placement waits for nothing: linked, with every mesh,
material and texture held or failed (`PlacementWait`, counted up the tree). Until then it keeps a coarser ready level; with none it draws its
coarsest loaded level as it fills in, or nothing (a hole), never a finer one. So a district appears whole. `LevelsSwitched` logs the switches.

**Unloading**: a level that leaves the resident set is let go at once: its placement, the contents no level reaches, the library entries and the
mesh packs no placement names. A resident level not drawn stays placed undrawn, holding its GPU entries. `LevelsUnloaded` logs it.

![A level's states from not resident to drawn, the level its root draws when the selected one is ready, late or missing, and what unloading releases](../../screenshots/view_level_lifecycle.svg)

**Measured, never acted on** (`measureStreaming`): per root which levels are ready, each level's lead (seconds from ready to wanted), late, holes
and reloads; totals since the scene opened or `view.streaming.reset`. **The authoring contract** (`checkLodAuthoring`): a threshold per boundary,
each imaging threshold within its load radius, each load radius within its unload radius, a child inside its parent. Findings are reported, not
corrected. The `streaming` record has both, per root and in total. The `lodgroups` record (`view.lodgroups {path}`) has every LOD group's slots per
level, what the GPU picked, and a check of each pick against the CPU's heuristic.

### The LOD tool

![The LOD Level view on Eldermark: each LOD root's drawn level as a colour at half strength over the lit image, the plants near the camera in the colours of fine levels and the hills behind in coarser ones](../../screenshots/engine_eldermark_debug_lod_01.png)

`src/tools/lodtool.*` (`LodToolState`), drawn by the LOD window (`src/ui/lodwindow.*`, Ctrl+L):

- **The list**: every streaming root drawn and every LOD group placed, with filters, a level picker per row, *Set shown*; a click selects, a
  double click frames.
- **The inspector** (`view.lod.inspect {root}`, the `lodtool` record): the root's kind, heuristics with thresholds authored and in force, its
  measure now, and every level's triangles and draws.
- **Tuning**, session-only debug settings over every root (`view.lod.tuning`): a bias (`lod-bias`), the hysteresis (`lod-hysteresis`) and blending
  (`lod-blending`), logged as `LodTuningChanged`. A root's own thresholds and radii are authored in USD, read-only here; the editor's LOD and
  Streaming panes edit them.
- **Layers** (`tools.lod.*`, `lod-show`): the LOD Level view (`view lodlevel`: each root's drawn level as a colour, or with
  `tools.lod.colorByDepth` its depth), labels, the heuristic gizmo (a ring per threshold), and the pop flash for a group that switched without a fade.

### The Streaming tool

![The Streaming window's Map tab beside the debug camera's picture of Eldermark: 396 roots, 471 levels resident, none late and no holes; the map shows the roots from above in their state's colour, drawn green and prefetched teal, with the camera at the centre; the picture shows the roots' bounds as green boxes and the main camera's frustum in orange](../../screenshots/engine_eldermark_streaming_map_01.png)

`src/tools/streamingtool.*` (`StreamingToolState`), drawn by the Streaming window (`src/ui/streamingwindow.*`, Ctrl+S). It adds no rule; it shows
the `streaming` record and sets the debug settings.

- **The overview**: the measured totals, a legend, a strip chart of the last 600 frames (assets in flight, roots late, holes), counter reset and
  a camera flight.
- **Roots**: every streaming root drawn in its state (hole, late, refused by a budget, requested, prefetched, drawn), with filters and the
  inspector (`view.streaming.inspect {root}`, the `streamingtool` record): why it is resident, its radii, levels and findings.
- **The map**: the roots from above in their state's colour, with the camera; hovering a root draws its next load and unload rings.
- **Layers** (`tools.streaming.*`, `streaming-show`): bounds, load and unload rings, labels, and the streaming view (`debugview streaming`): every
  draw in its root's state's colour.

## Cameras

A scene's `Camera` prims are its viewpoints, its one way of saying where to look. `--camera=/path`, `camera-use` and `view.camera.use` move the view
to one; the Camera window lists them; the `cameras` record and `view.camera.list` give each in scene order with its pose and its transform in the
stage's frame and units. The view reads a camera's position and direction only; its 45° field of view stays. The view writes no USD: the editor
adds cameras (`camera.add`, `src/editor/README.md`) from `view.camera.get`'s `transform`.

The camera (`camera.*`) takes a `CameraMove` the application maps its keys to, and leaves the projection to the renderer (`projection.h`).
**Flying a path** (`fly <prefix> <m/s>`, `view.camera.fly`, `fly-stop`) moves through the cameras whose paths start with the prefix, in path order;
a script holds its clock, and the call answers at the last camera (`FlightStarted`, `FlightDone`). It is a test driver for streaming: it moves the
camera and decides nothing.

### Camera modes

`ground.*` (`CameraModesState`, the Camera window, the View menu), for the camera that has the controls:

- **Orbit**: hold Left Alt, right-drag turns around the surface under the cursor (a depth pick), the wheel dollies toward it.
  `camera-orbit` and `view.camera.orbit` turn by angles.
- **Following the ground** (G, `camera-follow`, `view.camera.follow`, `view.camera.followHeight`): the eye kept 1.8 m above the highest drawn
  surface under it, by a ray through the render geometry the main thread holds (`groundBelow`); Q and E change the height. `fly` suspends it.
  The `status` record's `cameraModes` has the hit and what was tested.

### The debug camera

![The debug camera above and behind the main camera on Eldermark: the main camera's frustum drawn in orange around the castle, the terrain it looks at, and the corner axis gizmo of the camera rendered from](../../screenshots/engine_eldermark_debug_culling_01.png)

`src/tools/debugcamera.*` (Ctrl+D, `debug-camera on|off|place`, `view.camera.debug`): a second camera to watch the main camera from. The main camera
stays the player: everything that places the camera moves it, and it drives residency, LOD, culling and the shadow cascades. While on, the view
renders, picks and drags gizmos from the debug camera; each of LOD, culling and shadows can be switched to it (`debug-camera lod|cull|shadows
main|debug`). It starts 15 m behind and 10 m above the main camera. C hands the keys to the main camera. The main camera's frustum, eye and trail
are drawn (`debug-camera trail`). The `debugcamera` record has its pose and trail; its switches are the cvars `tools.debugcamera.*`.

## Selection, picking and gizmos

![Picking: a click's capture watch on gbuffer.instance after the geometry pass that writes it last, read back a few frames later and mapped through instancePath to the selected prim](../../screenshots/view_picking.svg)

The selection is a prim's full path, instances expanded. A click picks on the GPU (`viewpicking.*`): the geometry pass writes each pixel's instance
into `gbuffer.instance` (a decal doesn't: a click takes the surface it lies on), the click reads that texel back a few frames later and maps it to its prim (`instancePath`); nothing there deselects.
`pick <x> <y>` and `view.pick` pick at a pixel; `select` and `view.select` select by path. Z deselects, R selects the parent, F frames.

**A gizmo drag** is the view's own opinion on the prim's local transform (`setLocalTransform`), never saved: the placements holding the prim are
rebuilt with it. `translate` and `view.translate` do the same. Each opinion carries a sequence number; when a layer pack refreshed after it arrives
changed for that prim (`WorldComposer::lastChange`), the opinion is dropped in the same pass (`LocalOpinionsDropped`), so the layer's value shows
without a move. An opinion lasts until a layer changes its prim, another scene opens, or the view closes.

### Notices

The view knows nothing of an editor. It tells whoever subscribed (`rpc.subscribe`, `src/rpc/README.md`) what it changed by its own hand, and takes
generic methods any client calls (`ViewNotices`, `viewnotices.*`). The editor hosting the view is that client (`src/editor/README.md`):

- `view.selection.changed {prim}`: a selection by a click, key, the World window or `view.pick`. One set by `view.select` isn't told back, so two
  quick selections can't chase each other.
- `view.gizmo.released {prim, matrix}`: a drag ended, or `view.translate` moved a prim; the editor authors it.
- `view.gizmo.tool {tool?}` (`gizmo-tool`): set by the client; a view starts on Select, so on its own it only shows and debugs.
- `view.setLocalTransform {prim, matrix}`: a client's preview, held as a gizmo drag is.

The `notices` record has what was published and the opinions held and dropped; `rpc.subscriptions` lists subscribers. The log has `RpcSubscribed` and
`GizmoToolChanged`.

## Windows

### The World window

![The World window (then named Hierarchy) over the castle: a tower revealed under its region's and tile's LOD levels, and the inspector with its variant set, prototype and transforms](../../screenshots/engine_eldermark_hierarchy_01.png)

The World lives on the scene thread, so the main thread reads it by asking: `ViewScene::queryPrim` posts a `PrimQuery`, answered from the World as
that update composed it, a frame or two later (`primquery.*`). Per prim: type, specifier, state, purpose, LOD role, payload state, variant sets,
transforms, bindings, a material's and a light's inputs, a LOD root's levels, an instancer's points, and the composer's messages. `view.prims.get`
also gives what the view draws under the prim.

The window (`src/ui/worldwindow.*`, Ctrl+H, `view.world.inspect`, `view.world.select`, the `worldwindow` record) selects by clicking, drawn or not;
several selected frame together. It sets the session opinions on composition, which compose the scene again and hold while the same scene opens
again: payload load rules (`view.payload.load/unload/reset/policy`, `--unloaded`) and variant selections (`view.variant.set/reset`). Variants show
read-only otherwise: the editor authors them in USD. The `sessionopinions` record lists them; the log has `VariantSelectionSet`,
`VariantSelectionReset`, `LoadRuleSet`, `LoadRulesReset` and `LoadPolicySet`. Console: `world-inspect`, `world-select`.

### The Assets window

Scene → Assets (`window assets`, Ctrl+A) lists every asset the view requested (`AssetClient::log()`): state, packed or cached, size, and times
(Total, Server, and the Rest: queue and streaming).

- **Material inputs** in the Assets window shows authored inputs and resolved instances. Each instance lists the paths of the prims that use it.
  The scene snapshot keeps the resolved values with the binding. The `materials` record lists one entry per instance key in key order.

  Use `view.material.get {asset}` or `material <asset>` with a pack id for authored inputs and all live instances.
  Use an instance key instead for its resolved inputs and prim paths.
  Interface fields show the original `authoredValue` beside the resolved `value` when the pack contains a default.

  The `defaults` object lists the Preview Surface defaults that apply when an input has no authored value or connection.
  The Assets window shows these values under **Shader defaults**. An explicit zero remains in `inputs`.

  A bound Preview Surface without diffuse colour uses linear grey 0.18. An unbound mesh uses its display colour.
  An explicit white material stays white even if the mesh has a display colour.

  If the requested UV set differs from the packed set, the view uses the packed coordinates.
  The scene logs `MaterialUvFallback` once per mesh, material key and pair of UV names.
  The Assets window and `uvFallbacks` in the instance record show each affected prim and both names.

  An empty `packed` name means the mesh has no named UV stream. The renderer uses the vertex coordinates in the pack.

  The view logs `MaterialInputUnsupported` for each input with a network error when it receives a new or changed material pack.
  A cache hit gives the same diagnostic. The RGB to red conversion is informational and does not trigger a warning.

  The `materials` record, `view.material.get` and Assets show the selected form as `textureId`.
  The view requests raw colour and mask textures by this ID. The GPU samples their stored values without an sRGB conversion.

  With `render.specular` on, constant IOR, roughness, metallic and occlusion affect lighting.
  The `render.normalmaps` switch controls the normal input in this mode. The `materials` record, `view.material.get` and Assets show the active inputs as shaded.

  The opacity is shaded in a cutout (`opacityThreshold` above 0) and in a decal (`opacityMode` `presence`, no threshold); otherwise it is only packed.
  `opacityMode` is shaded in a decal.

  The view requests each distinct texture ID once per material. The first active texture supplies the UV transform.
  A missing map uses its authored fallback after scale and bias. This also applies to diffuse colour and the selected opacity channel.
  The Assets window and the log identify the failed asset.

  An invalid interface value adds a diagnostic but keeps the authored default and the texture.
  A `packed` input is available for inspection but does not affect lighting. An `unsupported` connection includes a diagnostic.
- **Go to** (double click, `goto-asset`, `view.gotoAsset`) frames the prims using the asset, nearest first (`ViewScene::primsUsing`).
- **Selected prim's assets** (`assets-of`, `view.assetsOf`) selects every asset the selection uses (`ViewScene::assetsUnder`).
- **Repack** (`repack`, `view.repack`) has the server repack the selection or the scene, and the view fetches and rebuilds.
- **Edits reach the view by themselves**: on `asset.changed` (`src/asset/README.md`, "Change notices") the view requests the changed ids again
  (`ViewScene::refresh`); shaders reload their pipelines. Only what changed is uploaded; a changed row is stale until its new version arrives.

### Keys

The toggles go through ImGui's shortcut routing (`ViewUI::toggleShortcuts`), so they work over a window and never while typing. Ctrl+P, Ctrl+C,
Ctrl+S, Ctrl+L, Ctrl+A and Ctrl+H open the Performance, Camera, Streaming, LOD, Assets and World windows; Ctrl+W closes the focused one. 1 to 5 are the
wireframe, triangle size, overdraw, instance and streaming views; Ctrl+1 and Ctrl+2 the buffer and shadow overlays; Ctrl+3 and Ctrl+4 the mip and LOD
level views; Ctrl+B the frame budget (`src/profile/README.md`); Ctrl+5 the plain lit image and back. The menus show each key.

The render settings are cvars (`src/cvar/README.md`, `src/renderer/rendercvars.h`): the `cvars` record, `cvar.get/set/reset`, `cvar <name>
<value>`, the Cvars window, and the short console commands (`view`, `debugview`, `shadow`, `sampler`, `ambient`, `prepass`, `aa`, `gpuscene`).

## The frame

![ViewFrame's steps in the order the main loop calls them, with the ViewHooks points between them and the tools and the UI joining at each](../../screenshots/view_frame_hooks.svg)

`ViewFrame` (`viewframe.*`) is one frame of the engine. `src/apps/view.cpp`'s loop calls its steps in order, with the commands and the hooks
between them:

| Step | What it does | Then the hooks |
|---|---|---|
| `pacing.waitForFrame` | waits until the frame is due ("Pacing") | |
| `updateScene` | change notices; the latest snapshot; framing until first ready | `afterScene` |
| `runFrameCommands` | the script's due lines, then the endpoint's calls ("Commands") | |
| `advanceTime` | the frame's time, the flight | |
| `resetCameras` | every use takes the main camera | `cameras`: the debug camera takes over |
| `setViewport`, `sendSceneInputs` | the projection; the LOD camera, purposes and budgets to the scene and render threads | |
| `updateReadiness`, `answerReadyWaiters` | ready or not; the waiting methods answered | |
| input | SDL's events, each to the hooks first (`event`), then the view's controls | |
| `moveCamera` | keys, orbit, following the ground | |
| `cull`, `serviceReadbackRequests`, `countLodPops`, `fitCascades` | culling, the LOD groups' readback, the shadow cascades | `afterCamera` |
| `drawCameraModes` | the camera modes' lines | `debugDraw` (before) |
| `renderTools.startFrame`, `readBack`, `dumps.*` | readbacks and render-tools requests (`src/rendertools/README.md`) | `wantReadbacks`, `takeReadbacks`, `drawUi` |
| `buildSnapshot`, submit | the frame for the render thread | `fillSnapshot` (before submit) |
| `plotFrame` | the frame's numbers as profiler plots | |

**The hooks**: `ViewHooks` (`viewhooks.h`) is how the layers above join the frame; each does nothing unless overridden. The tools implement them
(`ToolsHooks`) and the UI wraps the tools' (`UiHooks`). Without hooks the frame is the engine's alone.

**The cameras**: `FrameCameras` names the camera each use takes (render, controls, LOD and streaming, culling, cascades): the main camera
(`ViewFrame::cam`) unless the `cameras` hook takes one over.

**In the profiler** the frame is `MainFrame`, each step a zone, each hook `Hooks.<hook>`, the submit `SubmitSnapshot` (group Wait). The scene
thread's loop is `SceneUpdate`, with `Idle` while it waits.

## Pacing

`FramePacing` (`framepacing.*`) decides when the next frame starts, the same for a window's view and a hosted one. While a reason holds the view
active, and for `view.fps.idleAfter` seconds (1) after, a frame starts as soon as the last was submitted, capped at `view.fps.max` when set. With
no reason the view **idles** at `view.fps.idle` frames a second (1; 0 never idles).

| Reason | Holds while |
|---|---|
| `focus` | the window has keyboard focus (a hosted view: the editor's 3D View pane) |
| `hover` | the mouse is over the window (a hosted view: over the pane's image) |
| `input` | an input event arrived, or a held key moves the camera |
| `call` | a method not marked `reads` ran (`src/rpc/README.md`) |
| `scene` | the scene thread works or published, the scene isn't ready, or assets changed |
| `flight` | the camera flies |
| `waiting` | a call waits on frames (ready waiters, readbacks, dumps) |
| `script` | a `--script` has lines left, or `--frames` counts |

- **The idle wait** sleeps on SDL's event queue. Input ends it, and so do the RPC endpoint queueing a call (`FramePacing::wake`; reads are answered
  without a frame, `RpcEndpoint::drainWoken`), the scene thread publishing, and the asset client hearing of changes. After a wait the time step
  starts at 0 (`ViewFrame::restartTime`).
- **Vsync** (`view.vsync`, off): in a window the swapchain presents with vsync; a hosted view caps its rate at the editor's display rate
  (`Writer::displayRate`). A headless view isn't paced.
- **The script's clock** (`ScriptClock`): a script's frames count only while nothing holds it (first ready, a method waiting for ready, a flight). A
  camera move doesn't hold it: follow it with `wait-ready`.

The `status` record's `pacing` has the state (`active`, `idle`, `unpaced`), the reasons, the cvars and counts per reason and wake; `view.status` has
the state and reasons. The wait is a `FramePacingWait` zone, so an idle frame reads as a wait. The log has `FramePacingStarted`.

## Commands

Every engine method, console command and record is registered by domain over a `ViewContext` (`viewcommands.h`) into the `RpcRegistry`, the
`ConsoleCommands` table and the `RpcRecords` (`src/rpc/README.md`). They run at the top of each frame, before the camera moves; an answer that needs a
readback or a ready scene waits and is given frames later.

| File | Methods | Console commands | Records |
|---|---|---|---|
| `cameracommands.cpp` | `view.camera.set/get/orbit/list/use/fly/fly.stop/frame` | `camera`, `camera-frame`, `camera-use`, `camera-orbit`, `camera-follow`, `fly`, `fly-stop` | `cameras` |
| `scenecommands.cpp` | `view.material.get`, `view.scene.open/close`, `view.select/transform/translate/pick/purposes/waitReady/repack/gotoAsset/assetsOf/quit` | `material`, `scene-open`, `scene-close`, `select`, `translate`, `pick`, `purposes`, `repack`, `goto-asset`, `assets-of`, `wait-ready`, `quit` | `status`, `scene`, `scenethread`, `gpuscene`, `instancers`, `variants`, `payloads`, `assets`, `materials` |
| `hierarchycommands.cpp` | `view.prims.get/children`, `view.variant.set/reset`, `view.payload.load/unload/reset/policy` | `prim`, `prims`, `variant`, `variant-reset`, `load`, `unload`, `load-reset`, `load-policy` | `sessionopinions` |
| `lodcommands.cpp` | `view.lod.set/reset/heuristic/tuning`, `view.lodgroups`, `view.streaming.reset` | `lod`, `lod-*`, `streaming-reset` | `lod`, `streaming`, `lodgroups` |
| `cvarcommands.cpp` | `cvar.get/set/reset` | `cvar`, `cvar-reset` and the short forms | `config` |
| `displaycommands.cpp` | `view.inspect/dumpTexture/screenshot`, `capture.request`, `introspect.frame/gpuscene`, `renderdoc.capture` | `inspect`, `dump-texture`, `screenshot`, `capture`, `dump-frame`, `dump-gpuscene`, `renderdoc-capture` | `culling`, `pipelines`, `render`, `memory`, `counters` |
| `profilecommands.cpp` | `introspect.profile`, `introspect.plot`, `profile.reset` | `dump-profile`, `profile-reset` | `profile`, `zones`, `plots`, `jobs` |
| `viewcommands.cpp` | `introspect.record` | `record` | |
| `hostcommands.cpp` | `view.host.input` | | `status`'s `host` |

The tools add theirs over the same context (`src/tools/toolcommands.*`: the debug camera, the LOD and Streaming inspections), and the UI its own
(`src/ui/uicommands.*`: `view.window`, `view.world.*`, `view.ui.windows`, `view.ui.window`, `view.status`, the `windows` and `worldwindow` records).
Leaving either out leaves the engine's surface whole.

## Headless and hosted

### Headless

`ngen-view --headless` has no window: the renderer draws to an offscreen swapchain (`RhiDevice::createOffscreenSwapchain`) of three images at
2560x1440, and everything else runs as in a window, so a screenshot is byte for byte a window's. The loop keeps the keys and mouse from SDL's events
itself (`WindowInput`). This is how agents and scripts run the view; it needs no SDL video driver.

### A hosted view

`ngen-view --host=<fd>` is the editor's 3D View: headless, with the shared frames' memfd as that fd (`src/editor/README.md`). The differences are in
`HostedView` (`hostedview.*`):

- **Each frame is published** to the shared frames (`src/sharedframes/README.md`) by `FramePublisher`, the last render extension: a readback of the
  backbuffer, copied into a slot with the frame's number, camera, last input, the mouse cursor and whether text input is wanted.
- **Its size is the editor's**, read from the shared frames' header (1280 by 720 until the editor says).
- **Input** comes as `view.host.input {events, seq}`, turned into SDL events, so ImGui, the controls, gizmos and picking take them unchanged.
- **It keeps its own rate** ("Pacing"); the editor shows the newest frame. Its focus and hover are the editor pane's.
- **It ends with the editor**: when its parent is no longer the editor's pid in the header, it logs `HostClosed` and quits.
- **Its UI is debugging over the editor's picture**: no menu bar or status bar, a dark see-through style with the teal accent the editor frames it
  in (`ViewUI::setHosted`, `uistyle::applyHosted`). The editor opens its windows (`view.ui.windows`, `view.ui.window`) and shows `view.status`. The
  Ctrl chords are the editor's; flying, picking, gizmo drags and 1 to 5 stay.

The `status` record's `host` has the shared frames' sizes, frames published and unpublished, input, and the editor's pid. Zones: `HostWaitFrame`,
`HostCopyFrame`. Log: `HostFramesOpened`, `HostClosed`, `HostFrameUnpublished`, the error `HostFramesFailed`.

## Files

| File | What |
|---|---|
| `viewscene.*`, `placement.*` | `ViewScene` and its scene thread; the placement tree |
| `viewframe.*`, `viewhooks.h` | `ViewFrame`, one frame; `ViewHooks` |
| `framepacing.*` | `FramePacing` |
| `camera.*`, `cameraflight.*`, `ground.*` | the camera, flights through the scene's cameras, the camera modes |
| `viewpicking.*`, `viewnotices.*` | picking; the notices |
| `scenelights.*` | what a light of the scene is to the renderer, and the report the `lights` record and the Lights window show |
| `primquery.*`, `assetgoto.*` | reading the World for the World window; going to an asset |
| `hostedview.*` | a hosted view's frames, size and input |
| `*commands.cpp`, `viewcommands.h`, `viewdumps.*` | the `viewcommands` library: methods, console commands, records, dumps |
