# View

The `view` library, ngen-view's runtime: the scene it shows (`viewscene.*`, its placement tree in `placement.*`), picking (`viewpicking.*`),
the camera (`camera.*`: pose, flying, orbit, dolly, the height kept while following; it takes a `CameraMove` the application maps its keys
onto, and leaves the projection to the renderer's `projection.h`), its flight through the scene's cameras (`cameraflight.*`), the camera
modes (`ground.*`), "go to asset" (`assetgoto.*`), and the frame (`viewframe.*`) with the hooks the tools and the UI join it by
(`viewhooks.h`, "The frame", below). A view the editor hosts has its frames, size, pacing and input in `HostedView` (`hostedview.*`, "A
hosted view", below). It includes nothing of the tools (`src/tools/README.md`) or the UI. ngen-view's engine commands are the
`viewcommands` library ("Commands", below). The program's `main` is `src/apps/view.cpp`: arguments, wiring, the window's input and the loop;
its UI is `ViewUI` (`src/ui/viewui.*`). The tools' sections below (the LOD and Streaming tools, the debug camera) describe code in `src/tools`.

![A flight over the streaming test world in the LOD level view: each LOD root's drawn level colours what it draws, finer near the camera, as levels load and switch](../../screenshots/view_hero.gif)

## The frame

![ViewFrame's steps in the order the main loop calls them, with the ViewHooks points between them and the tools and the UI joining at each](../../screenshots/view_frame_hooks.svg)

`ViewFrame` (`viewframe.*`) is one frame of the engine: the main camera and its modes, the selection, the scene's inputs, readiness, culling,
the shadow cascades and the snapshot. `src/apps/view.cpp`'s loop calls its steps in order, with the commands and the hooks between them:

| Step | What it does | Then the hooks |
|---|---|---|
| `pacing.waitForFrame` (`framepacing.*`) | waits until the frame is due ("Pacing", below); answers the calls that come while it waits | |
| `updateScene` | the asset server's change notices (shaders reload, the scene's assets fetched again); the scene thread's latest snapshot; the camera framing what has arrived until the scene is first ready | `afterScene`: the tools' rows, the Camera window's list |
| `runFrameCommands` (`viewcommands`) | the script's due lines while nothing holds its clock, then the endpoint's calls ("Commands", below) | |
| `advanceTime` | the frame's time, the loading frames, the flight; a camera the commands moved ends the framing | |
| `resetCameras` | every camera the frame uses is the main camera | `cameras`: the debug camera takes over what it drives |
| `setViewport`, `sendSceneInputs` | the projection; the LOD camera, the purposes, the upload limits and the scene's changes to the scene thread and the render thread | |
| `updateReadiness`, `answerReadyWaiters` (`viewcommands`) | ready or not, `SceneReady`; the methods waiting for it answered | |
| input (`view.cpp`) | SDL's events (a hosted view's are the editor's), each to the hooks first (`event`: ImGui, F12, the gizmos, C), then to the view's controls (`look`, `wheel`, `startOrbit`, `pick`, Z, R, F, G) | |
| `moveCamera` | the keys as a camera move; orbiting; following the ground | |
| `cull`, `serviceReadbackRequests` (`viewcommands`), `countLodPops`, `fitCascades` | culling's frustum and latest readback, the LOD-group records it answers, the shadow cascades and the scene's bounds they are fitted to (`SceneBoundsCache`, handed to the renderer in the snapshot) | `afterCamera`: the debug camera's trail, the LOD rows' live state, the Culling window's numbers |
| `drawCameraModes` | the camera modes' lines, after the hooks' | `debugDraw` (before it): the overlays and the tools' layers |
| `renderTools.startFrame` (`rendertools`) | what the render tools handed back since the last frame into `results()`, and a new `request()` (`src/rendertools/README.md`) | `wantReadbacks`: the windows' capture watches and render-tools requests |
| `dumps.wantReadbacks` (`viewcommands`) | the dumps' capture watches and render-tools requests | |
| `readBack` | picking's watch added; the watches sent with the snapshot when they changed; the captures that came back taken, picking's first | |
| `dumps.takeReadbacks` (`viewcommands`) | the dumps' captures and render-tools results | `takeReadbacks`: the windows' captures, the frame debug capture, the counters |
| | | `drawUi`: the windows drawn, and what they asked for carried out |
| `buildSnapshot`, submit | the frame for the render thread; the render tools' requests added to it (`RenderTools::fillSnapshot`) | `fillSnapshot` (before submit): the tools' layers, the gizmos' lines and ImGui's draw data, each as its render extension's data |
| `plotFrame` | the frame's numbers as profiler plots (`src/profile/README.md`, "Plots") | |

**In the profiler** (`src/profile/README.md`) the frame is `MainFrame` (group Frame) on the Main track: each step is a zone of its own (the
detail ones `AdvanceTime`, `ResetCameras`, `SendSceneInputs`, `CountLodPops`, `DrawCameraModes`, `ReadBack`), each hook call one named
`Hooks.<hook>`, the readbacks together `Readbacks`, and the submit `SubmitSnapshot` (group Wait: it waits for a free render slot). The loop
hands `profile.history.seconds`, `profile.gpu.detail`, `profile.stall.seconds` and `profile.budget.frameMs` to the collector in
`sendSceneInputs` when they change. The scene thread's loop is a
`SceneUpdate` with its requests, asset arrivals, compose, level evaluation and publish inside, and `Idle` slices while it waits.

**The hooks.** `ViewHooks` (`viewhooks.h`) is how the layers above the engine join the frame, at the points above; each does nothing unless
overridden. The tools implement them (`ToolsHooks`, `src/tools/README.md`) and the UI wraps the tools' (`UiHooks`, `src/ui/uihooks.*`), so the
loop holds one. Without hooks the frame is the engine's alone: the main camera renders with nothing drawn over it but the camera modes, and
every engine method and record still answers.

**The cameras.** `FrameCameras` names the camera each use takes: rendered from, moved by the controls, measured from by LOD and streaming,
culled from, fitted to by the cascades. Each is the main camera (`ViewFrame::cam`) unless the `cameras` hook takes it over, once a frame
after the commands, so a command that turns the debug camera on shows the frame it runs, and one from the UI the next.

## Pacing

`FramePacing` (`framepacing.*`) decides when the next frame starts, at the top of the main loop, the same for a window's view and a hosted
one. While a reason holds the view active, and for `view.fps.idleAfter` seconds (1) after the last one, a frame starts as soon as the last
was submitted, or at most `view.fps.max` a second when that is set (0, no cap, by default). With none, the view **idles**: `view.fps.idle`
frames a second (1; 0 never idles).

**Vsync** (`view.vsync`, off by default) makes the active rate follow the display the frames are shown on. In a window the swapchain does it:
on, it presents with vsync and waits for the display; off, a frame is shown as soon as it is done, and may tear (`RhiSwapchain::setVsync`; the
renderer recreates the swapchain when the cvar changes, `SwapchainVsync`). A hosted view's frames are shown by the editor, which writes its
display's refresh rate into the shared frames (`Writer::displayRate`); with vsync on, the pacing caps the active rate at it, as
`view.fps.max` caps it (the lower of the two wins). The cap isn't locked to the editor's refresh: now and then a frame is shown twice or
skipped. A headless view ignores it.

| Reason | Holds while |
|---|---|
| `focus` | the window has the keyboard focus (a hosted view's: the editor's 3D View pane) |
| `hover` | the mouse is over the window (a hosted view's: over the pane's image) |
| `input` | an input event arrived, or a key held moves the camera |
| `call` | a call to a method not marked `reads` ran (`src/rpc/README.md`) |
| `scene` | the scene thread works or published a snapshot the frame hasn't taken, the scene isn't ready, or the asset server said assets changed |
| `flight` | the camera flies to a target |
| `waiting` | a call waits on frames: ready waiters, LOD group requests, dumps and screenshots (`ViewDumps::pending`) |
| `script` | a `--script` has lines left, or `--frames` counts |

Focus and hover are SDL's window events (`SDL_EVENT_WINDOW_FOCUS_GAINED`/`_LOST`, `SDL_EVENT_WINDOW_MOUSE_ENTER`/`_LEAVE`); a hosted view
gets them from the editor as `view.host.input`'s `focus`, `blur`, `enter` and `leave`, so the view has no rule of the editor's. A play mode
will be one more reason.

**The idle wait** sleeps on SDL's event queue (`SDL_WaitEventTimeout`) until the next idle frame is due. Input ends it. Other threads end it
by pushing an event of the pacing's own (`FramePacing::wake`), which the frame's input drops:

- the RPC endpoint, when it queues a call (`RpcEndpoint::setOnQueued`). The wait drains the calls at once (`RpcEndpoint::drainWoken`, past
  one drain's 2 ms while they are reads, up to 16 ms), so a call never waits for an idle frame; it ends only when a drained call wasn't a
  read, or one waits on frames. Calls a drain leaves queued wake the next wait again, so reads that keep coming don't hold off the idle
  frames. The editor's reads twice a second (`cvar.get`,
  `view.status`) and an agent's records render nothing;
- the scene thread, when it publishes a snapshot (`ViewScene::setPublishedCallback`);
- the asset client, when the asset server says assets changed (`AssetClient::setChangedCallback`).

After an idle wait the frame's time step starts over (`ViewFrame::restartTime`: its `dt` is 0), so what moves with time doesn't jump by the
wait. A headless view isn't paced: it has no window and no host, and its scripts count frames.

The `status` record's `pacing` has the state (`active`, `idle`, `unpaced`), the reasons of the last frame, the time since the last reason,
focus and hover, the cvars, `displayRate` (a hosted view's editor's) and `capFps` (the active cap in effect, 0 for none), the frames active and idle, the frames each reason held (`reasonFrames`), the waits' ends by kind (`wakes`:
input, call, scene, waiting, tick) and the calls answered while idle (`idleCalls`), the waits they woke (`idleCallWakes`) and how many of
those rendered (`idleCallsRendered`);
`view.status` has the state and the reasons. The Performance window shows a line of it, the editor's 3D View line says `idle`. The wait is a
`FramePacingWait` zone (group Wait), so an idle frame reads as a wait, not as a slow frame. The log has `FramePacingStarted`.

**The script's clock** (`ScriptClock`, `viewcommands.h`): a script's frames count only while nothing holds it (the scene first being ready, a method
answering when the scene is ready, a flight); `--frames` quits after the last. The `scenethread` record shows it (`scriptHeld`, `scriptFrame`). A
script line that moves the camera doesn't hold it: what the new view needs streams in while the frames count, so a script that wants it
loaded follows the move with `wait-ready`.

## Commands

What an agent reaches without the tools or the UI: every method, console command and record of the engine, registered by domain over a
`ViewContext` (`viewcommands.h`: references into the `ViewFrame` and to what the main loop owns) into the `RpcRegistry`, the `ConsoleCommands` table and the `RpcRecords`
(`src/rpc/README.md`). They run at the top of each frame, before the camera moves: a script's due lines through `ConsoleCommands::run`, then the
endpoint's calls; an answer that needs a readback or the scene to be ready waits in `readbackRequests` or `readyWaiters` and is given frames later.

| File | Methods | Console commands | Records |
|---|---|---|---|
| `cameracommands.cpp` | `view.camera.set/get/orbit/list/use/fly/fly.stop/frame` | `camera`, `camera-frame`, `camera-use`, `camera-orbit`, `camera-follow`, `fly`, `fly-stop` | `cameras` |
| `scenecommands.cpp` | `view.scene.open/close`, `view.select/transform/translate/pick/purposes/waitReady/repack/gotoAsset/assetsOf/quit` | `scene-open`, `scene-close`, `select`, `translate`, `pick`, `purposes`, `repack`, `goto-asset`, `assets-of`, `wait-ready`, `quit` | `status`, `scene`, `scenethread`, `gpuscene`, `instancers`, `variants`, `payloads`, `assets` |
| `hierarchycommands.cpp` | `view.prims.get/children`, `view.variant.set/reset`, `view.payload.load/unload/reset/policy` | `prim`, `prims`, `variant`, `variant-reset`, `load`, `unload`, `load-reset`, `load-policy` | `sessionopinions` |
| `lodcommands.cpp` | `view.lod.set/reset/heuristic/tuning`, `view.lodgroups`, `view.streaming.reset` | `lod`, `lod-*`, `streaming-reset` | `lod`, `streaming`, `lodgroups` |
| `cvarcommands.cpp` | `cvar.get/set/reset` | `cvar`, `cvar-reset` and the short forms (`view`, `debugview`, `overlay`, `cull`, `sampler`, `shadow`, `prepass`, `aa`, `ambient`, `gpuscene`) | `config` |
| `displaycommands.cpp` | `view.inspect/dumpTexture/screenshot`, `capture.request`, `introspect.frame/gpuscene`, `renderdoc.capture` | `inspect`, `dump-texture`, `screenshot`, `capture`, `dump-frame`, `dump-gpuscene`, `renderdoc-capture` | `culling`, `pipelines`, `render`, `memory`, `counters` |
| `profilecommands.cpp` | `introspect.profile`, `introspect.plot`, `profile.reset` | `dump-profile`, `profile-reset` | `profile`, `zones`, `plots`, `jobs` |
| `viewcommands.cpp` | `introspect.record` | `record` | |
| `hostcommands.cpp` | `view.host.input` (a hosted view's input) | | `status`'s `host` |

The tools add theirs over the same context (`src/tools/toolcommands.*`: the debug camera, the LOD and Streaming inspections) and the UI its own
(`src/ui/uicommands.*`: `view.window`, `window`, which can also open a window at a tab (`src/ui/tabrequest.*`), the `windows` record; `view.world.*` and the
`worldwindow` record; `view.ui.windows`, `view.ui.window` and `view.status` for an editor hosting the view), so leaving either out leaves the engine's surface
whole. A method's camera is the main camera unless it names the debug camera, which the tools provide (`ViewContext::debugCamera`).

## The scene: `ViewScene`

The view shows a scene composed from its packs, with nothing of USD in it (`src/world/README.md`). Nothing about it waits.

**The scene thread.** `ViewScene` owns a thread, which owns the composer, the packs and the libraries.
- **Requests.** It takes requests in order: `open`, `setLodLevel`, `setPurposeShown`, `refresh` (Repack and change notices),
  `setLocalTransform` (gizmo drags and `translate`), the session opinions on composition (`setVariantSelection`, `setLoadRule`,
  `setLoadPolicy`, and their resets) and `queryPrim` ("The World window", below). Each returns at once.
- **Arrivals.** It takes what the asset server answered (`AssetClient::takeAnswered`, woken by the client).
- **Per scene update**, one round over the requests and arrivals it took, it composes with the layer packs held (one that hasn't arrived is a
  gap), requests the packs it names and lacks, and runs a placement pass, which requests the meshes, materials and textures the placements want and lack.
- **Publishing.** It publishes a `SceneSnapshot`, which the main thread takes once a frame (`update`) and all queries read, and the changes for
  the renderer.
- **Unchanged arrivals.** An asset fetched again that arrives with the same version keeps its library entry, so nothing is uploaded again.

**What draws while things arrive.** A prim draws once its mesh is on the GPU. A material whose texture is still uploading samples white. A
cutout whose opacity texture is still uploading draws opaque. A material that hasn't arrived uses the display colour.

**Ready.** The scene is ready when everything it wants is loaded, uploaded and drawn:
- the scene thread has nothing queued, requested or unplaced, no camera posted it hasn't evaluated, and no scene update it took and hasn't
  published (so a moved camera's levels count: while the camera moves, the scene isn't ready);
- the render thread has applied all scene changes in a frame it finished, with no upload or pipeline pending.

`ViewFrame::updateReadiness` checks once a frame, and logs `SceneReady` when it becomes true, with the time since start and the longest frame while
loading.

Until the scene is first ready the camera frames what has arrived (`--camera-frame=/prim`: what is drawn at and under that prim, once something is), unless it
is moved by hand. The start camera, `--camera`, isn't a script line: a pose is set before the first frame, and a camera the scene authors as soon as the scene
names it (`StartCameraPlaced`; `StartCameraNotFound` at the scene first being ready when it never does), so what loads first is what that camera sees
(`ViewFrame::startCamera`, the `status` record's `startCamera` and `framing`). Script frames, `--frames` and `--screenshot` count only while nothing waits for
the scene to be ready, so a script sees the scene loaded:
- **The start.** Counting starts when the scene is first ready; `--no-wait-ready` counts from start-up instead, to measure loading.
- **Methods that change what is drawn** (`view.lod.set`, `view.purposes`, `view.repack`) answer once the scene is ready again, and a script
  holds its count until they have.
- **`wait-ready`** (`view.waitReady`) waits the same way.

### Opening another scene

A view opens any number of scenes, one after another, in a window, headless or hosted; with no scene argument it starts with the empty scene.
`view.scene.open {scene, camera?}` (console `scene-open <path> [camera]`) opens a scene in place of the one open, and `view.scene.close`
(`scene-close`) opens the empty scene. Both are the start-up's `ViewScene::open`, and what goes with the scene before goes the way an edit takes
away what it removes:
- **The scene thread** takes the request in order (`applyOpen`): a new composer for the new root layer, and the packs held, the streaming state,
  the LOD levels given to the composer and the heuristic's choices dropped; the session opinions (variants, load rules, gizmo moves, levels set by
  hand) too when the scene is another one.
- **The next placement pass** releases every placement, so every library entry leaves the renderer. An answer to the scene before's requests that
  arrives later is placed by no one and released by the pass, as a level's that unloaded before its answer came; the new scene asking for the same
  id takes it.
- **The answer** waits for ready as `view.waitReady` does: the open posted keeps the scene thread from idle until it has applied it. With another
  open after it, it answers when that one is ready; the `status` record names the scene open.
- **The camera** stays where it is, or with `camera` goes to that camera the new scene authors, as `--camera` does at start-up
  (`ViewFrame::openScene`): the scene thread forgets the camera it had with the scene before, the new scene is evaluated without one, and the
  view places the camera from the new scene's first snapshot that names it, then posts it. Until then what streams in is the scene's default
  levels, never what the old camera position would load; a scene that doesn't author it logs `StartCameraNotFound` once it is ready.

The camera, the selection and the view's settings (cvars, windows) stay, and the tools rebuild from the new scene's snapshots. The instance and
LOD-group slot lists keep the longest scene's length, as after an edit that removes prims: the released slots are reused, lowest first. `culling.instances`
counts slots, the dead ones too; `scene.meshInstances` counts the live instances, so a scene's count is the same however it was opened. A root layer that fails shows as any failed asset does
(`SceneAssetFailed`, the `assets` record).

### The placement tree

What is drawn is a tree of placements (`placement.h`): a placement is a content of the World (the stage, a prototype at an instance, a LOD
level at its root; `src/world/README.md`) at a world transform, with the state it inherits there (purpose, the material binding in force),
or a `PointInstancer`'s points. It owns the instances of its own prims and its children: the USD instances and point instancers in it, and a
placement per loaded level of each LOD root in it, of which only the drawn level draws. A content never changes once linked, so neither
do its instances: only where it is placed.

![A worked placement tree: the stage, prototypes at USD instances, a LOD group, a streaming root with a drawn and an undrawn level, a point instancer, and the instance slots they take in RenderWorld](../../screenshots/view_placement_tree.svg)

- **LOD roots.** A streaming root (its levels are payloads; `src/world/README.md` "Loading") is a placed root with a placement per loaded
  level, as below. A LOD-group root (levels in place) is a *group* where it is placed (`RenderLodGroup`, slots in `RenderWorld::lodGroups`
  taken and freed with its placement, as instance slots): the bounding sphere of its heuristic's extent placed by the root's transform, as the
  heuristic measures it, its thresholds (up to 8 levels; levels past them aren't drawn), its default, and a forced level (hand-set by its full
  path, else its default while the heuristic is off or it has no usable heuristic). Every level is walked and placed, its instances tagged with
  the group and their level, and a USD instance or point instancer under a level passes the tag to its instances; the renderer draws the level the
  group picks each frame (`src/renderer/README.md`, "LOD groups"). A camera move changes nothing here. A LOD-group root has no placed root,
  no row in the `lod` and `streaming` records and no CPU evaluation; `lod` and `lod-reset` on its path and `lod-heuristic` change its group's
  forced level. A level holding it is ready once every level's meshes are held, as all of them are placed. The `lodgroups` record (next
  frames: it asks the renderer for every group's state) has the groups and their slots per level, what the GPU picked, and a check of every
  pick against this heuristic at the camera the GPU measured from (`check.differ` 0 but on a threshold's edge); `view.lodgroups {path}`
  lists the groups under a path. The LOD window lists every group beside the streaming roots ("The LOD tool" below); the Culling window
  counts the slots of levels not drawn.
- **Walks.** A content is walked once per version and inherited state: the walk keeps, in walk order, the prims that draw, light, frame,
  root LOD or have variant sets, with transforms relative to the content's root, and where its instances and levels sit (`ContentWalk`).
  Every placement of the content uses the kept walk; one with a gizmo's move under it is walked afresh, with the move.
- **Passes.** After a compose, a relink, a level evaluation, arrivals or a gizmo's move, a pass places the stage as the World is now. A
  placement is built again only when its content was composed again, it moved, its inherited state changed, a gizmo moved something in it, or
  an asset it waited for arrived; else it is kept as it is. A LOD root switching levels removes one level's draws and adds the other's. A
  pass looks only where something can change: a placement counts what it and everything below it wait for (`pending`: assets not held, and
  roots not drawing the level they want or whose loaded levels aren't linked yet), and a pass goes into a placement only when that count
  isn't 0, a root under it changed its desired level, or a gizmo moved something under it; a placed content composed again makes it look
  everywhere. A purpose shown or hidden, or a mesh, material or texture repacked, places the tree afresh.
- **Instances.** `RenderWorld` holds a slot per instance (a prim's submesh). A placement built again puts its instances back in the slots and prim indices
  it had, in order, so a draw that didn't change sends nothing; others take the lowest free slot. A placement draws what is held and is
  built again as the assets it waits for arrive, so a scene opens progressively; a material not held yet draws with the display colour
  until it arrives.
- **Changes.** The slots a pass touched, against what they held, are its `SceneChanges`; the main loop takes them (`takeChanges`) and hands
  them to the renderer, which changes only that on the GPU (`src/renderer/README.md`, "Scene data on the GPU"). `PlacementsChanged`
  logs each pass that changed something: placements built, slots added, removed and updated, its time.
- **Requests.** A placement asks for the meshes, materials and textures its prims want and lack when it is built, drawn or not (a level
  loading is placed undrawn), so what a level needs is requested as soon as the level is linked.
- **Libraries.** `MeshLibrary`, `MaterialLibrary` and `TextureLibrary` keep one entry per mesh asset, per material (or display colour) and per
  texture asset, shared by every instance using it. An entry whose asset arrives again with new content is a new entry with a new handle. An
  entry is held while a placement uses it: the slots drawing it, and an undrawn placement (a level loading, a resident level coarser or finer
  than the one drawn) holding the entries its prims would draw with (`heldMeshes`, `heldMaterials`), so a root switching to a loaded
  level, finer or coarser, uploads nothing. The uses are counted as they change, so no pass looks at every slot; what no placement uses
  leaves the libraries and the renderer at once. A placement no longer drawn gives up its slots and holds their entries without being built
  again.
- **Shared with the main thread.** The scene thread's tree and lists are shared with what it published: a placement or a chunk of slots
  (`ChunkedList`) a published snapshot holds is copied before it changes, so publishing copies no slots. `PlacedScene` holds the slots, the
  tree, the prim paths and the assets per prim; what the queries derive from them (the records, the prims per asset, the slots per prim) is
  gathered from it on the first query. The rest a snapshot carries that seldom changes (the asset ids, the layer stack, the World's LOD
  levels, the hand-set levels, the tuning) is shared with the snapshot before until it changes, so a snapshot published for a camera move
  copies, and later frees, little more than the LOD choices.
- **Freed off the main thread.** A snapshot the main thread lets go of (`update` takes the next) goes back to the scene thread, which frees
  it on its next wake without publishing; one the main thread never took is freed after the lock, and a `SceneChanges` joins the pending
  one by moving its lists when that is empty. So `update` and `takeChanges` swap pointers under the lock and wait on nothing large.

- **What is drawn**: prims that are active, defined and not abstract, visible (an invisible ancestor hides its subtree), not in a LOD
  level their root doesn't draw, with a mesh asset, and of a purpose that is shown: `default` and `render` always, `guide` and `proxy`
  when turned on (the cvars `scene.purposes.guide` and `scene.purposes.proxy`: the `purposes` console command, `view.purposes`, which
  answers once the change is drawn, the View menu).
- **Point instancers**: each visible point of a `PointInstancer` draws its prototype at the instancer's world transform times the point's.
  The prototype's walk (rooted at the prototype, in the instancer's content) is kept once and used per point; a point's draws have a path
  of their own, `<prototype>#<id>`, and no transform for the queries. A prototype beneath its instancer draws only through it. A level
  waits for its prototypes' meshes as for its own. An instancer is one placement, its points' draws its own.
- **Materials**: a material is a material instance, named by its binding's key (`parseMaterialInstanceKey`): the pack, and the values of the
  inputs its textures take their files from
  (`resolveMaterial`), so one pack used with different inputs is one material instance per set of values. A mesh's bound material, and each `GeomSubset`'s own
  binding for its submesh, unless an ancestor's binding is `strongerThanDescendants`. A material's texture, else its base colour, else the mesh's
  display colour; a constant colour is a 1x1 texture. A mesh with no material bound gets one per display colour, shared. A cutout material's opacity
  texture is fetched with its base colour texture and counts as used by its instances (`primsUsing`).
- **Transforms**: in float, parent times local, then scaled to metres by the root layer's `metersPerUnit`, as the view always drew; the
  camera's up is the scene's up axis. A prim's transform for the queries (`transform`, selection, the gizmo) is found in the published tree
  (`findTransform`): the deepest drawn placement at or above the path that holds it, the prim's transform in its walk, placed. A gizmo's
  move is the view's session opinion of the prim; the placements holding it are built again in the same scene update, and what is under it moves.
  A path's bounds (`bounds`: the selection's box and gizmo, framing, go-to) walk the published tree down to the path, not every instance:
  each placement's whole bounds are kept from one snapshot to the next (`PlacementBounds`), since a node once published is never changed in
  place, so while the camera moves only the placements a snapshot replaced are walked again. On Eldermark with `/World/Regions` selected:
  10 ms for the first walk; flying at 30 m/s, typically under 0.2 ms for each snapshot after (median 0.09 ms), and a few ms for a snapshot
  that streams in a lot (90th percentile 1.3 ms, 7 ms at most).
- **Cameras**: every `Camera` prim reached while drawing, by full path with its world transform (`cameras()`): a scene's viewpoints, its one
  way of saying where to look. The Camera window lists them and moves the view to one on a click; `--camera=/path`, the `camera-use` console
  command and `view.camera.use` do the same. The `cameras` record and `view.camera.list` list them in scene order, each with the pose it
  places the camera at (x, y, z, yaw, pitch) and its transform in the stage's frame and units (4 rows of 4, as USD writes a matrix). The
  view takes a camera's position and the direction it looks (its local -Z); roll, focal length and aperture aren't read (the packer doesn't
  keep them), so the view's 45° field of view stays. The view adds none: it writes no USD. The editor adds one where its view's camera is
  (`camera.add`, `src/editor/README.md`), from `view.camera.get`'s `transform`, the main camera as such a transform (`Camera::transform`,
  the inverse of `Camera::place`): the view's world is the stage's scaled by its metres per unit, so the position is divided by it.
- **The default light**: when the scene has no distant light, one is added, upper-front-right in the scene's frame (intensity 1, colour
  (1, 0.95, 0.88), angle 0.53).
- **The sky**: a drawn dome light takes a prim as a distant light does, and its image is asked for as a material's texture is. After each
  pass the first dome in prim order whose image is held as an HDR lat-long with its irradiance (`.exr`, `src/asset/README.md`) becomes
  `RenderWorld::environment` (`collectEnvironment`): the image's texture handle, its scale (color × intensity × 2^exposure), the rotation from
  world directions into the image's frame (the dome's own rotation, then its pole axis onto +Z: `Z`, `Y`, or the stage's up axis for
  `scene`), and the irradiance. A second dome, a format other than `latlong`, or an image that isn't HDR is logged once
  (`DomeLightIgnored`); a change of sky logs `EnvironmentChanged`. The `environment` record shows the dome as authored, its image, whether
  the renderer drew it, and the light it casts on a surface facing up and facing down; `render.sky.on` turns it off.
- **Changing what is drawn**: `setLodLevel` (the `lod` console command, `view.lod.set`), `resetLodLevel` (`lod-reset`, `view.lod.reset`: back to the
  root's default) and `setPurposeShown` are requests: the scene thread composes, fetches what the change needs and rebuilds, and the
  renderer uploads the changes over the next frames within its budget.
- **LOD roots**: every LOD root reached while drawing (`lodRoots()`, the `lod` record): its levels and each level's payloads, its
  heuristics (every one it names, the one used marked), the level it defaults to, wants and draws, the levels loaded, and whether its level was
  set by hand.
- **The LOD heuristic**: every LOD root reached selects the level its imaging heuristic picks from the camera (`lodMeasure`, `pickLodLevel`), the level it
  draws. A root naming several measures by the view's preference (`lod-prefer distance|screen|authored`, `view.lod.heuristic {prefer}`, the LOD window;
  distance first by default): a distance is UsdLod's, to the heuristic's center or the nearest point of its bounding box, in the stage's units like its
  thresholds; a screen size is its extent's bounding sphere over the view window at depth 1, as a fraction of the window, which unlike USD's reference query
  ignores the frustum, so what is near stays loaded whichever way the camera looks. Inside an authored blend band (`blendThresholds`) a streaming root wants
  the finer level (LOD groups fade, src/renderer/README.md); at a boundary without one, going coarser waits for a margin (`lodHysteresis`, 20% until the
  tuning changes it; for a distance the same margin, as a size falls with its square), so a camera at a threshold doesn't flip a root. The view's LOD tuning
  applies here and to the groups ("The LOD tool"). A level set by hand (`lod`, the LOD window) wins until `lod-reset`; with the heuristic off
  (`lod-heuristic off`, `view.lod.heuristic`, the LOD window's toggle) every other root wants its default; a root without a usable heuristic
  (`heuristicChosen`, src/world/README.md "Loading") wants its default ("no usable imaging heuristic"). Every root the heuristic picks finer goes finer: what
  fits in memory is the budgets' to decide, not a count of roots. The roots evaluated are the streaming roots of drawn placements, kept as placements are
  built and released (`placedRoots`), so an evaluation costs per placed root and walks no tree. The main thread posts the camera (`setCamera`) once it has
  been placed, not while it follows the scene loading; the scene thread evaluates when it moved, after a pass that drew roots not drawn before and when levels
  changed, and gives the composer only what changed, which links the levels again without composing the stage (`WorldComposer::relink`). `ResidencyChanged`
  logs each change of selected and resident levels.
- **Residency**: what is loaded is decided by where the camera is and what is authored, never by time. A root's streaming heuristic (domain
  `streaming`: its thresholds the load radii, `streaming:unloadThresholds` the unload radii; src/world/README.md "Loading") gives its state, the
  finest level that must be resident (`streamingState`): finer at once by the load radii, coarser only past the unload radii, the previous state
  its hysteresis. The state's level and every coarser one are resident (`WorldComposer::setResidentLevels`), so every authored level is a ready
  fallback both ways: coming closer a root steps through its levels, moving away the coarser level is loaded before the finer one stops being
  selected. A root's children are placed, and so evaluated, only while its finest level is resident. A level set by hand is resident too; a root
  without a streaming heuristic keeps the level selected and every coarser one. Nothing covers for the authoring: a level selected finer than
  the state isn't loaded early, it draws late. A root no longer placed forgets its state and the composer its resident levels.

  ![A streaming root from above with its imaging thresholds, load radii and unload radii per level boundary, and the state the camera gets at four places](../../screenshots/view_residency_radii.svg)

- **The authoring contract** (`checkLodAuthoring`, src/world/README.md): per root, with the thresholds in force, against the streaming root
  nearest above it: a threshold per level boundary, each imaging threshold at or before its load radius, each load radius at or before its
  unload radius, a child's imaging thresholds and unload radii inside its parent's first imaging threshold and load radius. A finding is
  reported (the `streaming` record's `findings`, with the values), not corrected.
- **Streaming measured** (`SceneStreaming`, `measureStreaming` after each scene update): per root, which levels are ready (placed and waiting for
  nothing), each level's lead (seconds from ready to desired; 0 when desired before it was ready), late (drawing coarser than desired) or a
  hole (drawing nothing), its reloads; totals since the scene opened or `view.streaming.reset` (`streaming-reset`): late and holes now, late
  switches, holes, root-seconds drawn coarser, loads, reloads and releases, the leads' count, minimum and median, mesh packs that arrived with
  no placement naming them any more (`arrivedUnwanted`: asked for by a level no longer resident; requests aren't cancelled), and authoring
  findings. Time is measured here and never acted on.
- **The `streaming` record** has per root the imaging pick (`desired`, its heuristic, measure, thresholds and why), its streaming heuristic
  (measure, load and unload radii in force), `state`, `resident` and why, `drawn`, `late`, `hole`, `reloads`, per level its name, whether it is
  requested, loaded, ready and drawn, what its placement waits for and its lead, and its authoring findings; whether its extent is in the view's
  frustum (what USD's query would go by); the measured totals.
- **Flying a camera path** (`fly <camera path prefix> <speed m/s>`, `view.camera.fly`; `fly-stop`): the camera moves through the scene's
  cameras whose paths start with the prefix, in path order, at the speed in metres a second of each frame's time, eye and direction
  interpolated; a script holds its clock while it flies, and the call answers at the last camera (`FlightStarted`, `FlightDone`). A test
  driver for streaming: it moves the camera and decides nothing. Its numbers depend on the build, the asset server's cache and the machine,
  so a flight compares the engine with itself under the same conditions.
- **The debug camera** (`src/tools/debugcamera.*`, its state `DebugCameraState` in the tools' `ToolsState`, the Camera window's Debug camera section,
  `debug-camera on|off|place`, `view.camera.debug`): a second camera to watch the main camera from. `cam` stays the main camera (the player): everything that
  places the camera (`camera`, `camera-use`, `fly`, `--camera`, the scene's cameras: "Cameras", above) moves it, and it drives what is
  decided from a viewpoint: residency, the LOD heuristic and LOD groups (`RenderSnapshot::lodEye`; the LOD and Streaming inspectors and the Streaming map
  measure from the same camera, `lodCamera` in `debugcamera.h`), culling and the shadow cascades. While the debug camera is on, the view renders from it (and
  picks, drags gizmos and places labels through it; the lighting picks each pixel's shadow cascade by its depth from the shadow camera, not the one rendered
  from), and each of the three can be switched to it: `debug-camera lod|cull|shadows main|debug` (the cvars `tools.debugcamera.lod`, `.cull`, `.shadows`; the
  Camera window's switches), all main by default. Turned on, it is placed 15 m behind and 10 m above the main camera, looking at it. The keys and mouse move
  it; C (`debug-camera control main|debug`, `tools.debugcamera.controlMain`) hands them to the main camera while the view stays. The main camera is drawn in
  it: its frustum to the shadow distance, a box at its eye with its forward axis, and its trail, a point every 2 m it moved (the last 500;
  `debug-camera trail on|off|clear`). `camera <pose> debug` and `view.camera.set/get {camera: "debug"}` place and read it; the `debugcamera` record holds its
  pose and trail, the `cvars` record its switches (`tools.debugcamera.*`, on with `tools.debugcamera.on`); `view.camera.debug` places it and clears the trail.
  The corner axis gizmo shows and turns the camera rendered from: the tools draw it and hit-test it on the main thread (`Axis3DGizmo`, `src/tools`) and turn
  the camera.
- **Camera modes** (`ground.*`, their state `CameraModesState` held by the `ViewFrame`, the Camera window's mode section, the View menu): for the camera that
  has the controls.
  - *Orbit*: while Left Alt is held, right-drag turns around a pivot (yaw around the up axis through it, pitch around the camera's right,
    the distance kept, `Camera::orbit`) and the wheel moves toward it (`Camera::dolly`); WASD carry the pivot along. The pivot is the
    surface under the cursor when Alt went down: a depth pick (`ViewPicking::requestDepth`, the `depth` texel after the pass that writes it last)
    turned into a world point a few frames later, and until then (or over the sky) the point at the last pivot's distance along the cursor
    ray. `camera-orbit x,y,z yaw pitch [debug]` and `view.camera.orbit` turn a camera by angles.
  - *Following the ground* (G, `camera-follow on|off|height <m>`, the cvars `view.camera.follow` and `view.camera.followHeight`): the eye kept a height (1.8 m
    by default) above the highest drawn surface under it, set each frame with no smoothing; WASD move across the ground by yaw, Q/E change the height. The
    ground is the render geometry the main thread holds: a ray down from the height above the eye (so ground that rose by up to the height since the last
    frame is found) through the instances whose bounds hold the camera across the up axis, the chunks of 4,096 instances skipped by the bounds
    `SceneBoundsCache` keeps for the shadow cascades, and every triangle of the instances left, brute force (`groundBelow`); the meshes are kept from
    `SceneChanges` as they pass to the renderer (`GroundMeshes`). Ground cover and roofs lift the camera, and every level of a LOD group counts; with nothing
    drawn under the camera it holds its height. `fly` suspends it for the main camera, orbiting for either. Ground from collision geometry waits for physics.
    The `status` record's `cameraModes` has the hit, its prim and what was tested (chunks, instances, triangles, milliseconds); the overlay draws a line from
    the eye to the hit and the orbit's pivot.
- **Switching levels**: a root draws the finest loaded level, not finer than the one it desires, whose placement waits for nothing: linked,
  which the composer does only once it is complete, and every mesh, material pack and texture its prims want (under their own purpose)
  held or failed, through the instances and point instancers in it; a LOD root inside it counts by its coarsest level. Each placement
  counts what it waits for by kind (`PlacementWait`) as it is built, summed up the tree, so nothing walks a level to judge it. Until then
  the root keeps drawing a coarser level that waits for nothing; while no loaded level at or coarser than the selected one is ready, it
  draws its coarsest loaded level, filling in as its pieces arrive; with no loaded level at or coarser than the selected one it draws nothing
  (a hole, counted), never a finer level. A root's level placements are synced before it picks, so it switches in the pass the last
  piece arrives, and a district appears whole, with its materials, instead of model by model. `LevelsSwitched` logs the roots whose drawn
  level changed, once per pass; the `streaming` record's `waiting` and the LOD window's tooltip on a loading row count what the desired level
  waits for (meshes, materials and textures not held, levels still composing and so not linked). GPU uploads aren't part of it: a switched
  level's new meshes are uploaded over the next frames within the upload budget.
- **Unloading**: a level taken out of its root's resident levels (past its unload radius, or its root no longer placed) is let go at once,
  and everything follows: its placement is released, the composer releases the contents no level reaches any more, the library entries no
  placement uses leave the libraries and the renderer, and a mesh's pack goes once no placement names it. While resident and not drawn, a
  level is placed undrawn and holds its library and GPU entries, so switching to it draws at once. Layer packs and material and texture packs
  stay held. `LevelsUnloaded` logs each scene update that let something go (levels, contents, mesh packs), and the `streaming` and `scenethread`
  records and the LOD window (a loaded level's tooltip: the resident levels and why) show what was unloaded.

  ![A level's states from not resident to drawn, the level its root draws when the selected one is ready, late or missing, and what unloading releases](../../screenshots/view_level_lifecycle.svg)

- **The LOD tool** (`src/tools/lodtool.*`: its rows, inspection and requests in `LodToolState`, which the application owns in `ToolsState` and the tools'
  hooks fill; the LOD window `src/ui/lodwindow.*` draws it and keeps only its scroll): one place for LOD inspection, switching and the debug settings, both
  kinds.
  - *The list*: every streaming root drawn and every LOD group placed (`buildLodRows` per snapshot: the roots' rows each time, the groups'
    only when the instances, the tuning, the hand-set levels, the preference or the heuristic's state changed; a group's desired, drawn, fade
    and measure from the readback each frame while the window or a layer is shown, so the frames read every group's state back then: 16
    bytes a group). Filters by path, kind, under the selection, not drawing what it wants, fading. A level picker per row (`lod`,
    `lod-reset` on a group's path force its level), "Set shown", click selects, double-click frames.
  - *The inspector* (`inspectLodRoot`, `view.lod.inspect {root}`, the `lodtool` record for the root at or above the selection): kind,
    authored root, state and why; every heuristic it authors, used or why not, its thresholds authored and in force, its measure from the
    camera now and the level it would pick under the tuning; every level's triangles and draws (a group's from its slots; a streaming
    root's drawn level only).
  - *Tuning*: debug settings over every root, session opinions kept until the view closes, never saved (`LodTuning`, a `TuningRequest`):
    a bias (`lod-bias`: every root picks as if that many times closer, applied to the thresholds, a distance's times it, a screen size's
    over its square); the hysteresis (`lod-hysteresis`, the GPU pick's push constant); blending (`lod-blending on|off`, off drops every
    band). All in `view.lod.tuning`, the window's header and fields. `tunedLodHeuristic` is what the CPU pick, the groups' records
    (`lodGroupOf`) and the records use. `LodTuningChanged` logs a change. A root's own thresholds, blend thresholds and radii are authored in
    USD: the view shows them read-only, and the editor's LOD and Streaming panes edit them (`src/editor/README.md`); a saved change reaches
    the view as a changed layer pack. The `lod`, `streaming`, `lodgroups` and `lodtool` records carry the tuning.
  - *Layers* (the cvars `tools.lod.*`: `lod-show labels|gizmo|gizmo-all|flash on|off`, the window): the LOD Level view (`view lodlevel`: at half strength over
    the lit image, the drawn level of the nearest LOD root, or with `lod-show color depth` (`tools.lod.colorByDepth`) how many LOD roots deep it is, since a
    level's index means a different resolution at each depth (a region's `medium` and a tile's `simplified` are both 5 m terrain); the window's swatches and
    labels follow, the gizmo and the inspector's levels stay by level; a LOD group at a forced level striped, one drawing another level than it wants
    checkered); labels over the roots (name, drawn level, fade, measure; a click selects); the heuristic gizmo of the selected or every shown root
    (`DebugDraw`: the distance's center or box, a ring per threshold at the distance it is reached, a screen size's from the view's window, in the colour of
    the level beyond it, a faint ring where a band ends); the pop flash (a group whose drawn level changed without a fade flashes white for half a second,
    over any view: `src/renderer/README.md`, "LOD groups"; the `lodgroups` record's `popped`, `flashing`, `popsSeen`). A streaming root shows its level, label
    and gizmo; its flags and flash are LOD groups' only, as its state is the CPU's.
- **The Streaming tool** (`src/tools/streamingtool.*`: its rows, totals, inspection, history and requests in `StreamingToolState`, owned by the application in
  `ToolsState` and filled by the tools' hooks; the Streaming window `src/ui/streamingwindow.*`, `window streaming`, keeps its scroll and the map's pan and
  zoom): residency seen and steered; it adds no rule, it shows the `streaming` record's data and sets the debug settings.
  - *Rows* (`buildStreamingRows`, once per snapshot while the window, a layer or the streaming view is on): every streaming root drawn, its
    selected, drawn and resident levels, state, streaming measure and radii in force (metres for a distance), its state for the colours
    (`StreamingRootState`, worst first: a hole, late, refused by a budget, a resident level still requested, a finer level prefetched,
    drawn as selected; findings marked apart), and its streaming bounds in world metres.
  - *The window*: an overview (the measured totals, the legend, a strip chart of the last 600 frames: assets in flight, roots late, holes),
    the measurement controls (reset counters, fly a camera path at a speed, stop), the layers, and two tabs: the roots (filters: path,
    late, holes, prefetching, findings, under the selection; click selects, double-click frames) with the inspector of the selected root,
    and the map (the roots from above in their state's colour, finer over coarser, the camera and where it looks; hovering a root draws its
    next boundary's load and unload rings around its bounds; drag pans, the wheel zooms, a click selects).
  - *The inspector* (`inspectStreamingRoot`, `view.streaming.inspect {root}`, the `streamingtool` record for the root at or above the
    selection): its residency and why (`stateWhy`: which radius the camera is inside or past, or the previous state holding it finer), every
    heuristic it names by domain with its thresholds authored and in force and its measure, its levels (requested, loaded, ready, drawn,
    lead), its findings, its parent and children; its load and unload radii as authored, read-only (the editor's Streaming pane edits them).
  - *Layers* (the cvars `tools.streaming.*`: `streaming-show bounds|rings|rings-all|labels on|off`, the window): each root's bounds in its
    state's colour (yellow with findings); the selected or every shown root's load (solid) and unload (faint) radii per boundary, its bounds
    grown by the radius in the plane across the up axis; labels under the windows (name, drawn / selected, state, its name; a click
    selects); and the streaming view (`debugview streaming`): every draw in its streaming root's state's colour at half strength over the lit image, a root with findings
    striped yellow, grey under none. Each instance carries its streaming root's slot (`RenderMeshInstance::streamRoot`, taken by the root while
    it is drawn, `streamRootSlot`); the main thread gives the renderer each slot's state while the view is on (`src/renderer/README.md`,
    the debug views).
- **Point instancers and variants reached**: every PointInstancer reached while drawing (`instancers()`, the `instancers` record): its
  points and those shown, its prototypes, and the prims its points drew; every prim with variant sets (`variantPrims()`, the `variants`
  record): each set and the variant it composed to (`Prim::variantSets`). A LOD root in a point's prototype draws its default
  level and has no row in `lodRoots()`: the heuristic doesn't choose per point (the composer says so once per instancer).
- **Payload placements**: every prim with payloads reached while drawing (`payloads()`, the `payloads` record): its asset ids, whether
  they are loaded, and its `extentsHint` in world metres. A level not loaded isn't reached, so what is under it isn't listed; its root's
  `levelPayloads` name the level's own payloads. Each instance carries the drawn level of the nearest LOD root above it,
  which the `lodlevel` view colours by. The LOD window lists the roots with a level picker per row, "Set shown" for every row its filter
  shows (default, coarsest or one level), a click to select a root and a double-click to frame it; it highlights the root at or above the
  selection, and marks a root still loading the level it wants.
- **Names**: instances and lights carry a prim index; `primPath` turns it into the prim's full path, for the render debugger, the
  frame debugger, the GPU scene window and the dumps.

The log shows the steps:
- `SceneRequested`;
- `PacksComposed`, once every layer pack named has been answered (packs, prims, prototypes), and again after a layer pack arrives changed,
  with the contents that compose composed and those the change released (`invalidated`; the rest are kept, `src/world/README.md`, "A pack
  that changes", so a pass places only what changed);
- `SceneAssetsReceived`, once the meshes, materials and textures wanted have been answered;
- `ContentComposed`, per prototype or level content the composer completes (the composes it took);
- `PlacementsChanged`, per pass that changed something (placements built, slots added, removed and updated, time);
- `ResidencyChanged`, `LevelsSwitched` and `LevelsUnloaded`, as streaming roots change the level they select and the levels resident, the
  level they draw, and let levels go;
- `AssetsRefreshRequested`;
- `SceneReady`;
- and `SceneAssetFailed` or `CompositionMessage` warnings.

## How a scene reaches the screen

![The five stages from the asset server's stream through the scene thread, the main thread and the GPU scene to a ready scene, with the record that shows each](../../screenshots/view_scene_to_screen.svg)

From the asset server to the screen, stage by stage in the order data flows:
1. **Asset client**: requested, received (packed or from the server's cache), failed, in flight.
2. **Scene thread**: requests posted and applied, scene updates, composes and placement passes (count, whether one is needed, the placements and
   those drawn, the last changing pass's time, placements built and slots added, removed and updated, walks built and kept), assets in flight
   by kind, packs held, library entries, idle.
3. **Scene changes**: what a placement pass changed, which the main thread takes each frame and hands to the render thread.
4. **GPU scene** (render thread): scene changes submitted and drawn, the tables, the upload queue (queued, budget, the last SceneUpload pass)
   and the geometry pool (use against capacity and limit, meshes waiting for room).
5. **Readiness**: ready or loading, the script's hold, and the last load's frames and longest frame.

Their numbers are the `assets` record (stage 1), the `scenethread` record (stages 2 and 5) and the `gpuscene` record (stage 4), which the
render thread publishes after every frame. The upload budget and the geometry pool's limit are cvars,
`render.upload.budgetMiB` and `render.geometry.limitMiB` (the `gpuscene budget=…,limit=…` console command sets them), handed to the render thread when
they change; lowering the limit stops growth, it doesn't shrink the pool.

The render settings (the shadow cascades, the sampler, the hemisphere ambient, anti-aliasing, the prepass, the buffer and debug views and
overlays) are cvars (`src/cvar/README.md`, `src/renderer/rendercvars.h`): the `cvars` record, `cvar.get/set/reset`,
the `cvar <name> <value>` console command, and the Cvars window; the older console commands (`view`, `debugview`, `shadow`, `sampler`, `ambient`,
`prepass`, `aa`, `gpuscene`) set the same values. The main thread reads them to fill the frame's `RenderSnapshot`. `view.camera.set` takes
an optional `speed`.

## What arrived: the Assets window

Scene → Assets (or `window assets`) lists every asset the view requested from `AssetClient::log()`: its state, whether the server packed it
or served its cache, its size, and its times. Total is request to arrival; Server is the server's own time (the cache check, and packing when
it ran); Rest is the difference, waiting in the server's queue and streaming. A filter by id and by state, sorting by any column, and a
failed asset's errors on hover. The `assets` record carries the same list next to the totals.

**Going to an asset.** A double-click, or Go to in the row's menu, moves the camera to the prims using the asset: the nearest first, then the next
at each go-to ("prim 3 of 412"), each framed and selected; Frame all frames every one at once. The prims using an asset are those whose
instances use it (`ViewScene::primsUsing`, the Prims column): a mesh's prims, a material's or a texture's users, the prims drawing the meshes a USD
file defines. A file that only overrides or arranges others, and a shader, draw nothing. The `goto-asset <id> [all]` console command and
`view.gotoAsset` do the same and answer with the prim.

The other way, **Selected prim's assets** selects the rows of every asset the prim selected in the view uses, and everything drawn under it
(`ViewScene::assetsUnder`): its meshes, the USD files defining them, its materials and their textures; Show selected only narrows the list to
them, ready for Repack selected. `assets-of [prim]` and `view.assetsOf` answer with the list (the selection when no prim is given).

**Repacking.** Rows select as in a file list: click, Ctrl+click to add or remove one, Shift+click for a range as sorted and filtered, Ctrl+A
or Select shown for every row shown. Repack selected (or the row's menu) has the asset server repack the selection even when its cache is up
to date; Repack scene does it for every asset of the scene (`ViewScene::assetIds`: layer packs, meshes, materials, textures). The view
fetches what was repacked, fetches again the meshes and materials of a repacked USD file, and rebuilds its scene, so an edit to a source shows
without a restart (`ViewScene::refresh` with `force`, the `repack <id>... | scene` console command and `view.repack`, which answers once the scene is ready
again; the log has `AssetsRefreshRequested`). What arrives unchanged keeps its library entry and isn't uploaded again. A shader's repack
refreshes only the server's cache.

**Edits reach the view by themselves.** The asset server tells the view when a source of something it received changes (`asset.changed`,
`src/asset/README.md`, "Change notices"). Each frame the view takes the changed ids: shaders are requested again and their pipelines recreated
when they arrive (`src/renderer/README.md`, "Pipelines"); the scene's assets go through `ViewScene::refresh` without `force`, the same path as
Repack (`AssetsRefreshRequested` with `forced: false`). Only what changed is uploaded: an edit to a prim's display colour changes its mesh pack
(the colour is in it), so that one mesh, its material and the material's colour texture. The Assets window marks a changed row stale until
its new version arrives; the `assets` record has `stale` and `changes`.

## The World window

![The World window (then named Hierarchy) over the castle: a tower revealed under its region's and tile's LOD levels, and the inspector with its variant set, prototype and transforms](../../screenshots/engine_eldermark_hierarchy_01.png)

The World lives on the scene thread, so the main thread reads it by asking: `ViewScene::queryPrim` posts a `PrimQuery` (a full path, whether the prim's
details are wanted, a page of its children), the scene thread answers it from the World as that update composed it, after composing and placing and before
publishing, and `update()` runs the answer's callback on the main thread a frame or two later. `primquery.*` is the reading itself: paths with instances
expanded (a prim inside an instance is an instance proxy, its prototype's) and LOD levels stepped into, as `World::visit` gives them; per prim its type,
specifier, state, purpose, LOD role, payload, variant sets, children count and, with details, assets, its local and world transforms, the visibility and
purpose in force, the binding in force and where it comes from, a material's inputs, a light's inputs, a LOD root's levels (default, loaded, wanted, drawn)
and heuristics, a PointInstancer's prototypes and points, an instance's prototype, and the composer's messages for its path. `view.prims.get` adds what the
view draws under the prim (`drawn`: world bounds in metres, drawn prims and mesh instances, `ViewScene::drawnUnder`, and the assets used), which the window
shows too. A payload's state (`payloadState`) is the World's against the session load rules in force: loaded; loading (the rules load it and the World doesn't
yet, or it is loaded and its layer pack is on its way, `PayloadPlacement::pending`); unloading (the rules don't load it and the World still does); unloaded;
failed (its pack failed). Loading and unloading by a rule last until the scene thread composes again; "loaded" is the composition, not the meshes and textures
under it, which the Assets and Streaming windows follow.

`view.prims.get` and `view.prims.children` answer through it (`prim` and `prims` log their answer as a line, `PrimQueried`, as `pick` logs what it picked),
and so does the World window (`src/ui/worldwindow.*`, Ctrl+H, `view.world.inspect` and `view.world.select`; `world-inspect`, `world-select`; the `worldwindow`
record). A prim clicked in its tree becomes the selection, drawn or not; several selected there (Ctrl and Shift click, box select) are the frame's
`selectionGroup`, which F and Frame Selected frame together (`ViewFrame::framePaths`), and the window's load rule combo applies to every one of them whose
payload the rules decide (`view.payload.load/unload/reset` take `paths` for the same). Its variant rows show the selection in force, read-only: the editor's
Properties pane selects a variant in USD; a session selection (`view.variant.set/reset`, which take `paths` too) shows with a Reset. A prim with a payload is
named in its state's colour (the window's header has the legend), and `view.prims.*` give the state as `payloadState`. The session opinions on composition,
variant selections and payload load rules (`src/world/README.md`), are requests like any other: each composes the scene again (a variant selection also places
it afresh, as the composer forgets what it kept), they hold while the same scene opens again, and the open policy holds across opens (`--unloaded`,
`view.payload.policy`). The `sessionopinions` record lists them; the `variants` record marks a set a session opinion selects; the log has
`VariantSelectionSet`, `VariantSelectionReset`, `LoadRuleSet`, `LoadRulesReset` and `LoadPolicySet`.

## Selection, picking and gizmos

The selection is a prim's full path (instances expanded), so a prim inside an instance is that instance's. A click picks on the GPU (`viewpicking.*`): the
geometry pass writes each pixel's instance index + 1 into `gbuffer.instance`, the click asks for that one texel after the last pass that writes it (the second
phase's geometry pass with occlusion), and a few frames later the instance under the cursor maps to its prim (`instancePath`); nothing drawn there deselects.
The `pick <x> <y>` console command and `view.pick` do the same at a framebuffer pixel and answer with the path; `select` and `view.select` select by path, any
prim with something drawn at or under it (as R, selecting the parent, gives). Keys: Z deselects, R selects the parent, F frames the selection; the Edit menu
has the same. The gizmo tool is set by a client, the editor hosting the view ("Notices").

![Picking: a click's capture watch on gbuffer.instance after the geometry pass that writes it last, read back a few frames later and mapped through instancePath to the selected prim](../../screenshots/view_picking.svg)

The window and view toggles have keys too (`ViewUI::toggleShortcuts`), each pressed again to turn it off. Ctrl+D turns the debug camera on and off. They go
through ImGui's shortcut routing, so they work with the cursor over a window, never while typing in a field, and a focused window's own chord wins (the Assets
window's Ctrl+A selects all there). Ctrl+H opens and closes the World window; while it has the focus, ImGui's keyboard navigation runs in it alone (the arrows
move through its tree and the inspector's controls and values, Tab switches between them, Ctrl+C in the inspector copies a value instead of toggling the
Camera window; `worldwindow` record, `keyboardPane`). Ctrl+P, Ctrl+C, Ctrl+S, Ctrl+L and Ctrl+A open and close the Performance, Camera, Streaming, LOD and
Assets windows, and Ctrl+W closes the focused window (`uistyle::beginWindow`); 1 to 5 the wireframe, triangle size, overdraw, instance and streaming debug
views; Ctrl+1 and Ctrl+2 the buffer and shadow overlays; Ctrl+B the frame budget overlay (`src/profile/README.md`, "At runtime"); Ctrl+3 and Ctrl+4 the mip
level and LOD level views; Ctrl+5 turns every view and overlay off for the plain lit image, and pressed again restores them. The menus show each key. The
camera's keys are in "Camera modes" and "The debug camera" (G, C, Left Alt). A hosted view keeps only 1 to 5 of these ("A hosted view").

A gizmo drag is the view's own opinion on the prim's local transform (`setLocalTransform`), never saved: the placements holding the prim are
built again in the next pass, walking it afresh with the opinion, and what is drawn under it moves with them; every later pass applies it too.
The `translate` console command and `view.translate` offset a local position the same way; `view.transform` answers a drawn prim's local and
world transforms.

Each opinion carries a sequence number. A refresh of a layer pack (a change notice, or Repack) notes the sequence when it is asked for; when
that layer pack arrives changed, the opinions at or below the noted sequence on the prims whose specs it changed (`WorldComposer::lastChange`)
are dropped in the same pass that composes the new pack (`LocalOpinionsDropped`), so the layer's value shows. The prim's path in the layer is
its composed path, since an editor authors into a layer of the root layer stack. When the layer's own fields changed, every opinion at or
below the sequence goes. An opinion set since, a drag still under way, stays, and so does one on a prim the layer didn't change: its edit is
in another layer, or still on the way. So an opinion lasts until a layer of the scene changes its prim, until another scene opens, or until
the view closes.

### Notices: what the view changed by its own hand

Editing the scene for real is `ngen-editor`'s (`src/editor/README.md`). The view has no link to an editor and knows nothing of one: it tells
whoever subscribed to its topics (`rpc.subscribe`, `src/rpc/README.md`) what it changed by its own hand, and takes the generic methods any
client calls (`ViewNotices`, `src/view/viewnotices.*`, held by `ViewFrame`). The editor hosting the view is that client:

- `view.selection.changed {prim}`: the selection changed by a click, a key, the World window or `view.pick`. A selection set with `view.select`
  isn't told: its caller set it, so a client setting the view's selection never hears it back, and two quick selections can't chase each
  other. `view.select {prim, ifDrawn?}` fails for a prim with nothing drawn at or under it, or with `ifDrawn` deselects;
- `view.gizmo.released {prim, matrix}`: a gizmo drag ended, or `view.translate` moved a prim, with the prim's new local transform (16 numbers,
  column-major). The view holds it as a local opinion; the editor authors and saves it, and the saved layer drops the opinion as above, with
  nothing moving, since the layer holds what the opinion did;
- the gizmo tool (`view.gizmo.tool {tool?}`, select, translate, rotate or scale, answering `{tool}`; `gizmo-tool <name>`) is set by a client:
  the editor sets it from its toolbar. A view starts on Select, so a view on its own shows and debugs, and a click selects;
- `view.setLocalTransform {prim, matrix}`: a local opinion a client sets, as a gizmo drag does. The editor sends every transform it edits,
  undoes or redoes, and a Properties field while it is dragged, so the prim moves at once, before its layer is saved, repacked and composed;
  the changed layer pack drops it as above. Visibility, attributes and variants have no preview and show when the layer arrives.

Thresholds, radii and variant selections are the editor's to author (its LOD, Streaming and Properties panes); the view sends none. The
`notices` record has the selections and releases published, the selections set by `view.select`, the notifications delivered, and the
opinions held and dropped; `rpc.subscriptions` lists who is subscribed. The log has `RpcSubscribed`, `RpcUnsubscribed` and `GizmoToolChanged`.

### Headless

`ngen-view --headless` has no window: the device has no surface (an `RhiWindow` without `createSurface`), and the renderer draws to an
offscreen swapchain (`RhiDevice::createOffscreenSwapchain`): three images the device owns, at the window's size, 2560x1440. Everything in the
frame above runs as in a window, so a screenshot is byte for byte a window's. SDL runs only its event queue, so `SIGTERM` still quits the view.
With no window SDL keeps no keyboard or mouse state, so the loop keeps the keys held and the mouse from the events (`WindowInput`), and
`ImGuiBackendVulkan` gives ImGui the events itself, with the frame's size as the display (`setDisplaySize`). This is how agents and scripts
run the view; it needs no SDL video driver.

### A hosted view

`ngen-view --host=<fd>` is the editor's 3D View: the editor starts it, with the shared frames' memfd as that fd, and shows the frames it
renders (`src/editor/README.md`). It is headless, as above, with these differences, all in `HostedView` (`hostedview.*`):

- **Each frame is copied into the shared frames** (`src/sharedframes/README.md`). `HostedView`'s render extension, `FramePublisher`, runs last,
  after the UI's: it copies the backbuffer into a readback buffer at the end of the frame's commands, waits for the frame's fence right after the
  submit (`Renderer::waitForFrame`), and copies the pixels into the slot it holds and publishes it, with the frame's number, its camera, the
  last input it took, the mouse cursor ImGui asks for and whether a text field wants typed text.
- **Its size is the editor's.** The editor writes the size of its pane into the shared frames' header; the main loop gives a new one to the
  swapchain (`followSize`, `RhiOffscreenSwapchain::resize`). Before the editor says, 1280 by 720.
- **Input** comes from the editor over RPC: `view.host.input {events, seq}` (`hostcommands.cpp`) turns the pane's mouse, keys and typed text,
  in the frame's pixels, into SDL events and pushes them onto SDL's queue. The frame polls them as a window's, so ImGui, the controls, the
  gizmos and picking take them unchanged. Typed text is kept until a frame has polled it, since SDL's queue doesn't copy it: once no text event
  is left queued, as a call answered while the view idles pushes its events behind the poll sentinel the idle wait left, and the next frame
  polls them.
- **It keeps its own rate.** It is paced as any view ("Pacing", above), never by the editor: it publishes each frame it renders, and the
  editor shows the newest and skips the rest. Its focus and hover are the editor's pane's, sent as `view.host.input` events.
- **The view ends with the editor.** The editor writes its pid into the frames' header (`Header::readerPid`); when the view's parent (`getppid`) is no longer
  that pid, the loop logs `HostClosed` and quits, so an editor that ended while the view started is seen too. The editor stops a view with `view.quit`, as any
  view's.
- **The editor finds it by its pid** in the discovery files, connects to its endpoint and subscribes to its topics, so selections and gizmo
  releases take the path above. The editor passes `--camera` for the camera of the last frame it showed.
- **Its UI is the engine's debugging over the editor's picture.** `ViewUI::setHosted` drops the menu bar and the status bar, and `uistyle::applyHosted` gives
  the windows a near-black, slightly see-through look with a teal accent, rgb(64, 170, 200), the colour the editor frames the picture in, so what is the
  view's reads apart from the editor around it. The editor's 3D View opens the windows from its line (`view.ui.windows` lists those the menu bar opens,
  `{windows: [{name, title, menu, open}], hosted}`; `view.ui.window {name, open}` opens one) and the 3D View's line shows `view.status`
  (`{frameMs, fps, gpuMs, trianglesDrawn, trianglesScene, cameraSpeed, cpuMemoryBytes, gpuMemoryBytes, assets {connected, requested, packed, cached, failed, inFlight, bytes}, scene, ready, text, pacing {state, reasons}}`,
  `text` the status bar's line). The Ctrl chords (the windows', Ctrl+W, Ctrl+B, Ctrl+D, Ctrl+1 to 5) are the editor's; flight, picking, gizmo drags and 1 to 5
  stay. The View menu's overlays and views are reached through cvars (`view`, `debugview`, `overlay`) and 1 to 5.

The `status` record's `host` has the hosted view's side: the shared frames' largest size and the size rendered, frames published and taken,
frames rendered and not published (`unpublished`: larger than the shared frames, or no readback buffer; the first is logged as
`HostFrameUnpublished`), input events and the last input seq, and the editor's pid and whether it is gone. Its time is in the profiler's zones: `HostWaitFrame` (the
frame's fence) and `HostCopyFrame` (the copy). The log has `HostFramesOpened`,
`HostClosed` and the error `HostFramesFailed`.
