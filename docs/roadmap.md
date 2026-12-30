# Roadmap

What is planned, open or parked, as of 2026-10-14. One line per item; the linked plans hold the detail. Items marked *parked* were discussed and
set aside on purpose; *trigger* says what would bring an item back. When an item lands it moves to [Landed](#landed) at the end, with its
follow-ups left behind as open items.

## Objective

An engine for developer and AI collaboration.
- **AI builds games on top of the engine's components, without changing the engine.** Engine and game are separate: games are made from
  components, data and gameplay code against stable engine APIs, driven through the same tools a human uses (RPC, editor, `ngen-cli`).
- **Humans and AI edit together in the editor, interactively.** The AI does the broad and bulk work; the human tweaks, steers and decides. Every
  AI edit is an ordinary, undoable editor edit that the human can see, adjust or reject.
- **Everything is async.** A scene opens instantly and its data pops in as it arrives: geometry, textures, shaders, sub-scenes and LODs.
- **Everything is reachable and visible.** ngen is a learning and platform-building exercise too: every part of the engine is reachable at
  runtime by an agent (records, RPC, verbs) and visible to a human in UI tools, including where it sits in the engine's flow. See `AGENTS.md`,
  "Runtime access and visibility".

Items below that follow from the objective rather than from an existing plan are marked *from the objective*.

## Vertical slice

Decided 2026-10-14: the thinnest working version of every piece of the objective first, end to end, then iterate on all of them. Depth before
breadth left two of the objective's three goals with nothing yet. In order; each step is the smallest version that works, and its depth stays in
the sections below.

1. **Streaming, minimal.** Landed (see Landed). Its follow-ups are under Engine features, Streaming.
2. **Meshlets, with occlusion culling.** Landed (see Landed). Its follow-ups are under Rendering, Culling.
3. **Editor, minimal.** Landed (see Landed), with its 3D view and the view's tuning authored through it. Deltas stay in
   [plan_editor_split.md](plan_editor_split.md).
4. **Gameplay framework, minimal.** Entities and components on top of the World, a fixed-timestep game loop, input, and game code apart from the
   engine. How game code is hosted (a module the engine loads, or scripting) and what a component is are the plan's decisions; they shape
   everything after. New plan.
5. **Physics, minimal.** Jolt vendored; the packer reads UsdPhysics colliders and rigid bodies; bodies simulate in the game loop and drive their
   draws' transforms. New plan, on step 4's components.
6. **Animation and skinning, minimal.** UsdSkel skeletons and skinned meshes, time-sampled playback, GPU skinning. New plan.
7. **Rendering, minimal gaps.** UsdLux scene lights, an explicit preview switch and point sources. Spot lights follow.
8. **A first game**, the integration test: a small game (walk Sponza, push physics boxes) built only through the engine's APIs and tools,
   ideally by an AI session over RPC and `ngen-cli` with a human steering in the editor. What it exposes is what the iterations after it work on.

Each step ends with a **visibility pass** over what it touched: what is reachable as records, RPC and verbs, what a window shows, and where in
the engine's flow it sits; gaps are fixed or listed before the next step.

Networking, remote connections, shipping and the other parked items stay parked until step 8 shows a need.

## Direction: the tool architecture

The umbrella is [plan_tool_architecture.md](plan_tool_architecture.md): a USD-free ngen-view fed by packed data, an editor that owns USD, an asset
server that packs, and an introspection tool. What has landed of it is under [Landed](#landed).

1. **Editor split (step 3)** — [plan_editor_split.md](plan_editor_split.md), draft. Deltas and incremental GPU scene. `ngen-editor` as its own
   process landed with [plan_editor.md](plan_editor.md), edits reaching views as saved layers; what is left is the deltas, and the plan needs
   revising for that (it assumes the editor still runs in the view).
   - Open: how unsaved editor edits reach packed data. Trigger: the 200 ms an edit takes to reach the views gets in the way.
   - Fix: the plan still says "build server" in places.
2. **Everything async** — *from the objective.* The view opens a scene and draws its first frame at once, and the scene arrives while it runs,
   with no start-up shaders (since [plan_async_scene.md](plan_async_scene.md), under Landed). What is left:
   - **Off-thread allocation**: large buffers and textures are still made on the render thread, so a load shows hitches (Sponza 80–104 ms,
     Caldera 312 ms at worst). In that plan's Deferred, with its trigger: streaming.
   - **Sub-packs and LOD levels streaming in by residency**: the streaming steps of [plan_streaming_lod.md](plan_streaming_lod.md).

## Engine features

- **LOD with UsdLod** — the USD Level of Detail schema (`LodRootAPI`, distance and screen-size heuristics, overrides, separate imaging,
  physics and audio domains), in OpenUSD since v26.08, which is the vendored version (`libusd_usdLod`; not linked yet). The packer reads LOD
  roots into the scene pack; the view selects levels at runtime; levels stream in on demand.
  Ties into GPU-side LOD selection and meshlets.
- **Streaming** — [plan_streaming_lod.md](plan_streaming_lod.md), design in progress. Load and unload scene data by where the camera is
  and what fits in memory, so a world much larger than memory (Caldera, below) can be opened and moved through; geometry and textures (mip
  levels by screen size). Decided: one system gives both LOD's wanted level and what is resident (the coarsest level always resident as the
  placeholder); UsdLod is the only LOD; the streaming structure is authored with standard USD (payloads as units, `extentsHint` as their bounds,
  load rules for residency), never computed at pack time; budgets per memory kind, priority by on-screen error.
  - Also decided: no grouping beyond payloads; draw whatever is resident as soon as it is (gaps while content arrives are accepted); a payload
    without `extentsHint` is always wanted and reported; every wanted payload is requested with a priority, nearest first, and never cancelled.
  - Open: tuned thresholds, the far-field floor's cost.
  - Next: budgets and priorities (streaming v2 removed the cap; nothing bounds memory until budgets), models streaming, textures streaming,
    each a plan of its own; the follow-ups in [plan_streaming_v2.md](plan_streaming_v2.md)'s Deferred.
  - Follow-ups from districts streaming ([plan_streaming_districts.md](plan_streaming_districts.md), Deferred): off-thread allocation;
    layer packs ahead of meshes. Draws kept across rebuilds and contents orphaned during a first load went with streaming v2's placements
    and releases.
- **Physics** — UsdPhysics schemas (rigid bodies, colliders, joints, scenes; already in the vendored OpenUSD) mapped to physics components by
  the packer, simulated with **Jolt**. Physics is a UsdLod domain of its own.
- **Skinning** — UsdSkel skeletons and skinned meshes; GPU skinning.
- **Animation** — skeletal and transform animation from USD time samples, playback and blending; a fixed timestep for deterministic runs.
- **Gameplay framework** — the layer games are built on: entities and components above the runtime scene, game logic and its update loop,
  input, spawning, game state. The API AI-made games use (see Objective).
- **Networking and multiplayer** — state replication over the entity/component model, client/server, prediction. Shapes the gameplay framework,
  so it is designed with it rather than after it.

## Caldera

Load [Activision's Caldera](https://github.com/Activision/caldera) (Warzone's map as USD: about 17.5 million prims and over 2 billion points over
2×2 miles, Z-up in inches; non-commercial licence). It is the large-scene test for most of the above. The UsdLod-converted fork (branch
`usdlod`) is checked out at `assets/caldera/` (git-ignored) and served by the repo's asset server like any test asset.
- **Load it at all**: payloads and proxies as sub-packs, loaded on demand; the default lightweight view first, detail streamed in (Streaming,
  above).
- **LOD through UsdLod**: the engine's LOD system selects and streams from Caldera's UsdLod roots (the converted branch, under Landed); it
  reads no other LOD convention. The converter's thresholds are a starting point, tuned once the engine draws levels.
- **Shading without textures**: Caldera has no textures or materials. An authored layer adds them: generated materials by prim type, name or
  region (colour palettes, procedural or triplanar shading), so the map reads well. Good work for the AI and human collaboration flow.
- **Scale it exposes**: occlusion culling, meshlets, GPU memory and streaming budgets, packing time on cold caches; lighting, depth range and
  camera framing at kilometre scale (Rendering, below).

## Assets and packing

- **Variant sets in scene packs** — packed as alternative opinions, switched in the view ([plan_scene_pack.md](plan_scene_pack.md), Deferred).
  Trigger: a test scene with a variant set, or a project that uses them.
- **BC7 / BC5 textures** — needs approval for Vulkan's `textureCompressionBC`, a vendored encoder, RHI formats. 4× smaller cache and stream.
- **Mip-level streaming** — now part of **Streaming** (Engine features). Packing side: levels addressable on their own, so the server can send
  the lowest first.
- **An edit while its file's job packs** can be recorded as packed from the new content
  ([plan_asset_change_notices.md](plan_asset_change_notices.md), Deferred). Trigger: a stale asset after a quick double save.
- **Client-side cache** keyed by id and version. Trigger: start-up transfer time, or a remote view.
- **Remote connections and authentication** (beyond loopback). Trigger: a view on another machine or a devkit.
- **Priority** of pack requests, and changing a request's priority; no cancellation: a request no longer needed still completes and is cached,
  and the view ignores it ([plan_streaming_lod.md](plan_streaming_lod.md), decision 7). Trigger: streaming (Engine features).
- **Refuse a second asset server** for the same variant in the same directory.
- **Unified build and asset server** — the likely end state. Trigger: the two keep needing the same state.
- **Long-running packer workers**; **shared content store across variants**; **bundling packed assets for shipping**.
- **`.usdz` packages** through an `ArPackageResolver`. Trigger: a `.usdz` test asset.
- **Asset and reference browsers listing from the server**. Trigger: editor split, or a remote view.
- *Parked:* saves through the asset server (`asset.write`); engine assets vs project assets; running a view without an asset server (offline,
  shipping).

## Rendering

- **More of UsdLux** ([plan_usd_lights.md](plan_usd_lights.md), Deferred): material emission; cones (trigger: a scene needs one); lights with a size (trigger:
  the size must affect highlights or falloff); light culling (trigger: a scene whose light count costs too much, measured from the plan's table).
- **Shadows**: spot/point light shadows; cascade blending / softer techniques. Trigger: a seam PCF doesn't hide.
- **Culling**: meshlets, mesh shaders and two-phase occlusion landed (vertical slice step 2, under Landed). Follow-ups, each with its trigger
  in its plan: per-meshlet history so the first phase's meshlets are tested too, occlusion for the shadow cascades, a single-pass pyramid
  build ([plan_occlusion_culling.md](plan_occlusion_culling.md), Deferred); work items sized to the meshlets drawn rather than twice the live
  ones, culling by authored streaming chunk ([plan_meshlet_performance.md](plan_meshlet_performance.md)); a path without mesh shaders, if a
  target device needs one ([ADR 64](adr/0064_meshlets_on_mesh_shaders.md)); a measurement on an NVIDIA GPU. Cluster LOD: the next item.
- **Cluster LOD** (Nanite-style): a pack-time hierarchy of simplified meshlet groups, chosen per cluster on the GPU, streamed by cluster.
  Deferred on purpose (2026-10-15). It would revisit [plan_streaming_lod.md](plan_streaming_lod.md) decisions 2 (UsdLod is the only LOD)
  and 3 (the streaming structure is authored, not computed). Trigger: much more of the engine in place, with games and other use cases built
  on it that show what LOD they need. Drafted ahead of the trigger in [plan_cluster_lod.md](plan_cluster_lod.md): a DAG for every mesh,
  inside the UsdLod level, whole DAG resident. Decision 3 is unchanged; decision 2 is amended (UsdLod stays the only authored LOD, but LOD is
  now also generated).
- **Frame graph**: transient buffers; cross-frame history resources (TAA); multi-queue/async compute; parallel recording.
- **Cutout follow-ups** (from [plan_cutout_materials.md](plan_cutout_materials.md)): translucency (blended surfaces, sorting; trigger: glass or
  smoke — Sponza's `glass` and `lamp_glass_01_usd` draw opaque, with a packer warning); coverage-preserving opacity mips (trigger: foliage vanishing
  at a distance).
- **Decal follow-ups** ([plan_decal_pass.md](plan_decal_pass.md), Deferred): blended normals (trigger: a raised or cracked decal); a depth bias (trigger: decals
  that flicker on their wall); an order for overlapping decals; projected decals (trigger: bullet holes or footprints).
- **Material model**: factors and more texture maps; per-material sampler state from USD.
- **Incremental GPU updates** for non-transform changes (part of the editor split).
- **Lighting at kilometre scale** — one sun and a hemisphere ambient (an engine sky and ground colour blended by how much a face turns up,
  since 2026-10-13; it replaced a constant that made every face out of the sun one flat colour). Vertical faces out of the sun still look
  alike whichever way they face; a scene with a dome light is lit by its sky's irradiance instead ([plan_sky.md](plan_sky.md)). Shadows end
  at a shadow distance since
  [plan_depth_range.md](plan_depth_range.md); a fade before it is deferred there.
- **Framing Caldera** — framing the whole scene fits a large flat ground disc, so the map frames from about 60 km with the island small in the
  middle. Authored cameras are read (the Camera window, `--camera=/cameras/<name>`; Caldera authors 13, per district, none of the whole
  island). Open: a default camera, the one a `UsdRenderSettings` prim's `camera` names (stage metadata `renderSettingsPrimPath`), which needs
  that metadata and the relationship in the scene pack; and an authored one for Caldera. Also open: a camera's field of view (focal length,
  aperture) and roll.
- **Swapchain format** — the backbuffer takes whatever format the driver lists first: headless runs get UNORM, a window sRGB, so headless
  screenshots don't match the window's brightness. Needs a decision (the imgui colours are corrected for sRGB targets).
- Smaller items with triggers: octahedral normals, front-to-back sort, de-interleaved/16-bit vertex streams, 16-bit indices.

## RHI

Known gaps, all trigger-gated ([src/rhi/README.md](../src/rhi/README.md)):
- single queue and command pool; no async compute or indirect dispatch
- one device allocation per resource (no suballocator)
- no compressed formats (BC7 above brings them)
- one blend state for all attachments; one push constant range per pipeline; blits on layer 0 only
- raw-pointer resources and a Vulkan-shaped descriptor model — revisit with a second backend (D3D12, Metal)

## Tools, build and CI

- **Relocatable install** — ship the OpenUSD shared libraries next to the binaries with an `$ORIGIN`-relative rpath (recommended over a
  monolithic or static build). Only matters until ngen-view stops linking USD.
- **CI**: move run cancellation from the workflow to the `build` job, so a push can't cancel an OpenUSD build before its cache is saved; report
  the lavapipe push-constant bug to Mesa (offered, not done).
- **Introspection follow-ups** ([plan_introspect_tool.md](plan_introspect_tool.md), "Deferred"): profiler zones on the trace stream, session
  recording in the windowed tool, structured asset server events (its messages are text lines today), `get --every` for a record over time.
- **Profiling findings** from the detail plan: the render thread's two per-frame loops over every instance (`SceneBounds`,
  `PackInstanceRecords`, about 10 ms a frame on the streaming test world), `CountEntities` walking the World for a trace message, the asset
  server's deliveries waiting on `watchMutex`.
- **Profiling counters' follow-ups** ([plan_profile_counters.md](plan_profile_counters.md), "Deferred"): CPU heap tracking (trigger: a memory
  growth question the resident plot can't answer); vendor GPU counters (trigger: a GPU-bound pass the zones and pipeline statistics can't
  explain).
- **Frame images' follow-up** ([plan_tracy_frame_images.md](plan_tracy_frame_images.md), "Deferred"): larger images through a config value
  for the width (trigger: 320 pixels too small to recognise a moment).
- **Frame budget overlay's follow-ups** ([plan_pass_budget_overlay.md](plan_pass_budget_overlay.md), "Deferred"): per-pass draws and
  triangles (trigger: content developers ask which pass their meshes cost in); CPU groups as bars (trigger: content that costs mostly CPU);
  the budget line in the Performance window's frame plot.
- **Introspection extras**: GPU crash diagnostics (breadcrumbs, `VK_EXT_device_fault`); scene/USD provenance; per-pass GPU time column;
  zone statistics; a headless performance regression check; the GPU-driven debugging plan.
- **Build system**: static libraries aren't passed on transitively (programs link each library directly); watch mode; Windows; deterministic
  archives (`ar rcsD`); de-duplicated merged `compile_commands.json`.
- **ngen-cli**: `editor` and `introspect` commands when those tools exist; machine-readable target listing.
- **Restructure `src/apps/view.cpp`** — about 1,000 lines mixing start-up, the frame loop, input, editor wiring and RPC; split it into parts
  with clear ownership, keeping `main` thin as the apps folder rule says.
- **Editor UX** (until the editor split): gizmo plane handles, local space, snapping, multi-select; undo for layer operations; drag coalescing.

## Housekeeping

- Early-exit hang: a failed `Renderer::init` leaves the process stuck and ignoring SIGTERM ([notes.md](../notes.md)).
- Stale docs: [usd_scene_system_status.md](usd_scene_system_status.md) still lists Phase 5 as future work.
  [plan_editor_split.md](plan_editor_split.md) says "build server".
- Plans referenced but never written: `plan_gpu_driven_debugging.md`, `plan_rhi_queues.md`, `plan_shader_introspection.md`.
- Headless runs started in the repo root write window layout to the developer's `imgui.ini`.

## Landed

- **Decals.** Surfaces in UsdPreviewSurface's `presence` mode blend into the surface behind them before lighting and cast no shadow, which makes Sponza's
  dirt soft ([decal pass](plan_decal_pass.md)).
- **UsdLux lighting.** The scene's lights are the only light, with UsdLux's strength: any number of suns and points, one shadowed sun, the dome. Preview
  lighting is a switch of the view ([UsdLux lights](plan_usd_lights.md)).
- **HDR lighting and tone mapping.** The lighting pass applies manual exposure and Khronos PBR Neutral before FXAA.
  GGX uses direct sunlight and prefiltered dome reflections. Non-colour textures use `#raw` or `#raw-normal` ([PBR shading](plan_pbr_shading.md)).

Moved here from the sections above when they landed, newest first; the plan holds what was built.

- **The editor responsive on the stream world** — [plan_editor_responsiveness.md](plan_editor_responsiveness.md),
  [plan_view_incremental_repack.md](plan_view_incremental_repack.md), [ADR 102](adr/0102_editor_stage_loads_nothing_and_works_on_its_own_thread.md),
  [ADR 103](adr/0103_composer_keeps_what_a_changed_pack_does_not_reach.md). The editor opens with no payload loaded (22.3 s and 16.5 GB to 73 ms
  and 200 MB) and opens and loads payloads on the stage's own thread, queuing calls meanwhile; its transforms preview in the views at once.
  A changed layer pack composes again only the contents it reaches, so an edit shows in the view 355 ms after it is saved instead of 1.1 s.
- **The view's tuning authored through the editor** — [plan_editor_tuning.md](plan_editor_tuning.md),
  [ADR 101](adr/0101_editor_authors_attributes_where_their_strongest_opinion_is.md). *Author* in the view's LOD and Streaming inspectors (or
  `view.lod.author`) has the editor write an override where its heuristic is authored, a referenced asset's file included, with undo; the view
  drops the override when the saved layer holds it. The editor edits the engine's attributes (`prim.setAttribute`) and variant selections
  (`prim.setVariant`) in Properties; a variant picked in an attached view is an edit. The view's windows stay in its frame
  ([plan_view_windows.md](plan_view_windows.md) superseded).
- **The editor's 3D view** — [plan_editor_view_pixels.md](plan_editor_view_pixels.md), after [plan_editor_view.md](plan_editor_view.md);
  [ADR 99](adr/0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md), [ADR 100](adr/0100_headless_view_renders_offscreen.md).
  The editor's 3D View pane is an ngen-view in its own process (`--host`), with its own ImGui in the frame. Its frames reach the editor as pixels
  in shared memory, byte-identical to a standalone view's, and the editor shows them as an SDL texture; input goes over RPC. A crash, kill or
  hang in the view leaves the editor standing with the last frame, and *Reconnect* starts a new one at the same camera. `ngen-view --headless`
  renders with no window and no SDL video driver. A first version shared GPU images across processes; it was replaced before it was
  committed.

- **Editor, minimal** (vertical slice step 3) — [plan_editor.md](plan_editor.md); [ADR 98](adr/0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md).
  `ngen-editor` in the app shell: the USD stage with Scene, Properties, Layers and History panes, transform and visibility edits with exact
  undo, autosave, and the selection it owns. A view started with `--editor=<port>` attaches: its gizmo edits and selections go to the editor,
  and an edit reaches every view as a saved, repacked layer, which drops the view's local opinion. A view crash leaves the editor's state.

- **Frame budget overlay** — [plan_pass_budget_overlay.md](plan_pass_budget_overlay.md); [ADR 85](adr/0085_frame_budget_overlay.md). A
  draggable viewport overlay for content developers (View menu, Ctrl+B, `ui.overlay.budget`): the GPU's frame graph passes summed by group in
  plain words, as bars against `profile.budget.frameMs`, each group's passes beneath, the whole frame and GPU frame in the header and the
  frame's draws and triangles below. ImGui's font atlas changes are now uploaded under a lock, so glyphs added mid-run are no longer lost.

- **Frame images in Tracy** — [plan_tracy_frame_images.md](plan_tracy_frame_images.md); [ADR 84](adr/0084_tracy_frame_images.md). While a
  Tracy server is connected, every presented frame, UI included, shows under its main-thread frame in Tracy's timeline as a 320-pixel-wide
  image, read back in its own frame and handed over at the slot's next fence, so nothing waits. Tracy only; `profile.tracy.frameImages` turns
  them off.

- **Profiling counters** — [plan_profile_counters.md](plan_profile_counters.md); [ADR 83](adr/0083_profile_plots_and_gpu_memory.md).
  `PROFILE_PLOT` feeds the built-in collector (a time series for the history window, in the `plots` record, `introspect.plot` and the dump)
  and Tracy. ngen-view plots 47 values a frame: frame times, GPU busy (portable, and amdgpu's driver figure), resident memory, the GPU scene's
  tables and uploads, the frame's commands, each GPU heap, culling, streaming and the asset client. The GPU's allocations are Tracy's "GPU"
  memory pool; the Performance window shows a few guide plots.

- **Detailed profiling** — [plan_profile_detail.md](plan_profile_detail.md); [ADR 82](adr/0082_detailed_profiling.md). Every zone is a site
  with its file, line, group (its colour) and level; the collector keeps the last 10 seconds (configurable) of everything; `profile` is a
  foundation library, so the asset server and the packers are profiled too, and every thread is visible. Zones reach down to loops and library
  calls by a coverage rule (80% of every zone over 0.05 ms per frame, or 1 ms per call, accounted for by its children), the GPU to its draws,
  named for what they draw. Tracy's client starts by hand: in the view and the asset server, and in short-lived tools with `NGEN_TRACY=1`.

- **Tracy** — [plan_tracy.md](plan_tracy.md); [ADR 81](adr/0081_tracy_as_second_sink.md). Tracy is a second sink inside the profile
  collector: every existing CPU zone, zone value, frame mark and thread name, and the GPU lane from the zones the renderer already calibrates,
  with no call site changed. Debug and release, on demand (nothing recorded until a Tracy server connects, about 30 ns per zone until then);
  not in gamerelease. The built-in collector stays the source of every record and window. Follow-ups (call-site source locations, plots,
  locks, memory, the asset server, starting Tracy at runtime) are in the plan's Deferred section.

- **Meshlets, with occlusion culling** (vertical slice step 2) — [plan_meshlets.md](plan_meshlets.md),
  [plan_meshlet_culling_visibility.md](plan_meshlet_culling_visibility.md), [plan_occlusion_culling.md](plan_occlusion_culling.md),
  [plan_meshlet_performance.md](plan_meshlet_performance.md); [ADR 64](adr/0064_meshlets_on_mesh_shaders.md). The USD packer splits meshes
  into meshlets of at most 64 vertices and 124 triangles (meshoptimizer), each with a bounding sphere and a normal cone; every mesh pass draws
  them with task and mesh shaders, one indirect call per region, and the vertex path is gone. Culling runs per instance (group boxes, frustum,
  render LOD), then per meshlet (frustum, normal cone), and two-phase occlusion culls both against a depth pyramid, by default inside the
  geometry pass. At the test world's `flight_10` the frame went from 48.8 ms to 15.2 ms (AMD 890M, 2560×1440) and the camera draws 4.95 M
  triangles where whole instances drew 13.98 M. The `meshlet` and `meshletcull` debug views, meshlet and occlusion counts in the `culling`
  record, the Culling window. The Engine Map nodes the step named weren't built: the Engine Map was removed
  ([ADR 62](adr/0062_runtime_access_and_visibility.md)). What was learned: [meshlets_learnings.md](meshlets_learnings.md).

- **The sky** — [plan_sky.md](plan_sky.md). A scene's dome light is drawn as its sky and lights the scene with its irradiance in place of the
  hemisphere ambient. `ngen-packer-exr` reads OpenEXR (tinyexr) into an E5B9G9R9 texture packed with 9 spherical-harmonic coefficients of its
  irradiance; the World keeps a dome's image, format and pole axis; placement makes `RenderWorld::environment`; the lighting pass draws the
  lat-long where nothing is and evaluates the irradiance at the normal. The `environment` record, `render.sky.on`, the sky in the Render
  Debug window, the inspector and `dump-texture`.

- **Streaming v2** — [plan_streaming_v2.md](plan_streaming_v2.md), on the streaming test world ([test_streaming_world.md](test_streaming_world.md)).
  Streaming simplified for a world authored to stream: a tree of placements of complete contents replaces whole-world extract and diff, so a
  switch costs what it changes; one content store, linked only when complete; no cap; a level is ready when its placement waits for nothing
  (counts by kind, summed up the tree); the unload delay is the level's, and what no level reaches or no placement uses is released at once;
  the heuristic evaluates the placed streaming roots only. Per-asset LOD went to the GPU on the way ([plan_render_lod.md](plan_render_lod.md)).
  The `streaming` record's waits per level and kept levels, `ContentComposed`, `view.transform`, the Engine Map's Placement.

- **Districts streaming** — [plan_streaming_districts.md](plan_streaming_districts.md). The vertical slice's first step: UsdLod's
  screen-size heuristic picks each LOD root's level from the camera (no frustum, a 20% band, hand-set levels win, a cap of 2 roots finer
  until budgets), levels load as contents of their own and switch whole once complete, and what isn't drawn or reached unloads after 10 s,
  the coarsest level never. Composition and extract keep their contents across rebuilds, so a switch relinks instead of composing again. A
  flight over Caldera is repeatable, never shows a root without a level, and releases memory behind it. The `streaming` record, the LOD
  window's heuristic, cap and unload delay, `LevelsWanted`/`LevelsSwitched`/`LevelsUnloaded`.

- **Async scene** — [plan_async_scene.md](plan_async_scene.md). ngen-view never waits for its scene. A scene thread composes, extracts and
  diffs as assets arrive, and publishes snapshots and change lists. Meshes, materials and textures are kept per asset across rebuilds, and the
  GPU scene changes piece by piece: pool ranges, texture slots, material entries, instance slots, uploads a budget per frame. Pipelines are made
  as their shaders arrive; a broken one no longer stops the view. Scripts count frames from when the scene is resident (`wait-resident`,
  `--no-wait-resident`), and the asset server has a `--delay` test aid. First frame 30–40 ms after start on Sponza and Caldera.
- **Depth range for large scenes** — [plan_depth_range.md](plan_depth_range.md). The camera uses reversed-Z with no far plane, so scenes of
  any size draw and nothing is clipped at a distance. Shadows end at a shadow distance (200 m by default), and framing sets the fly speed. One
  `cameraProjection` replaces four copies of the range, and frustum planes, corners and gizmo rays follow the convention. Caldera draws with no
  camera flag.
- **Asset change notices** — [plan_asset_change_notices.md](plan_asset_change_notices.md). The asset server watches the sources of what each
  client received (inotify on directories, polling as the fallback and `--watch=poll`) and sends `asset.changed`; clients request again, and
  nothing packs without a request. ngen-view reloads changed shaders in place (pipelines recreated, old ones retired, a broken shader keeps the
  old ones) and fetches and rebuilds changed scene assets through the blocking Repack path.
- **Cutout materials** — [plan_cutout_materials.md](plan_cutout_materials.md). UsdPreviewSurface opacity with `opacityThreshold > 0` is packed
  (constant or texture channel, raw flag, threshold) and drawn through four buckets per view, with cutout pipelines that discard in the geometry
  pass, depth prepass, shadow pass and debug views; prims with a cutout submesh cast shadows per submesh. Sponza's decals draw as dirt, not quads,
  and picks go through them.
- **Async shaders** — [plan_async_shaders.md](plan_async_shaders.md). `PipelineRegistry` creates every pipeline from requests the passes
  register (descriptions with shader ids). Start-up shaders go out in one request derived from the registrations and pack while the scene
  loads; the debug views' shaders are requested the first time a view is turned on, and the lit image shows until they arrive. A `pipelines`
  record and a Render Debug tab show each pipeline's state. Hot reload, reflection and off-thread creation are deferred.
- **Scene pack (step 2, the scene half)** — [plan_scene_pack.md](plan_scene_pack.md). `ngen-packer-usd` packs each USD file in one job: a
  layer pack of its opinions plus a mesh or material asset per prim, `file.usd#/prim`. `src/world/` composes the packs as USD composes a stage
  (layer stack, references and payloads, instancing, UsdLod roots), checked byte for byte against OpenUSD with `ngen-worldcheck` and
  `ngen-usdcheck` up to Caldera's `map_capital` at full detail. ngen-view renders from packs, with screenshots byte-identical to the USD view,
  links no OpenUSD, picks on the GPU, and moves entities with gizmos as local opinions; the USD editor code waits in `src/editor/`, unbuilt.
- **Caldera in UsdLod** — [plan_caldera_usdlod.md](plan_caldera_usdlod.md). A converter in a Caldera fork (branch `usdlod` of
  `hschlichter/caldera`) rewrites Caldera's `districtLod` and `modelLod` variant sets into UsdLod roots: levels as payloads, a screen-size
  heuristic per root, instanceable models kept instanced through a class prim. 45 district and tile roots, 2,563 model roots; verified to
  compose the same geometry and instancing, level for level.

- **OpenUSD v26.08** — the submodule moved from v26.03, rebuilt with the same minimal flags; it brings the UsdLod schema. three_cubes and
  Sponza load the same (prims, meshes, instances, textures). Its headers still don't compile as C++23, so `usd*.cpp` stay C++20. CI's
  OpenUSD cache key follows the submodule commit, so CI rebuilds it once.

- **Introspection tool (step 4)** — [plan_introspect_tool.md](plan_introspect_tool.md). `ngen-introspect` shows every process's records and
  merged trace, in a window or on the command line; `src/trace/` replaced the observation bus. The trace is flow and messages (levels, text,
  printed on the console), data is records; start-up reads as a timeline; agents verify with records and `ngen-introspect trace`.
- **Scenes and textures through the asset server (step 2)** — [plan_asset_copy.md](plan_asset_copy.md),
  [plan_texture_packer.md](plan_texture_packer.md), [plan_texture_batch.md](plan_texture_batch.md). USD layers and textures stream from the
  asset server through a USD asset resolver; textures are decoded and mip-mapped at pack time and requested in one batch per scene.
- **Asset server (step 2)** — [plan_asset_server.md](plan_asset_server.md), after [plan_pack_rules.md](plan_pack_rules.md).
  `ngen-asset-server` with rules by extension in `pack.cpp`, request-driven packing with its own cache, packed data streamed to clients;
  shaders packed through it.
- **RPC (step 1)** — [plan_rpc.md](plan_rpc.md). RPC core, the engine method registry, every view verb as a method.
