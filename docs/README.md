# docs index

Plans, design docs, and retrospectives for ngen. Plans follow the format described in `../CLAUDE.md` ("Plan documents"); new plans get a line here when
created, and the annotations below get updated when a plan lands or is superseded.

Annotations: **(landed)** — implemented, code is in `src/`; **(in progress)** — current work; **(superseded by X)** — kept as a record, read X
instead; **(historical)** — describes a direction the project moved away from. Docs without an annotation have not been re-checked against the code — update
them here as you touch them.

**Start here for what's next:** [roadmap.md](roadmap.md) — a one-page list of planned, open and parked work, consolidated from the plans below,
the library READMEs and `notes.md`.

**Why it is built this way:** [adr/](adr/README.md) — architecture decision records: the decisions the plans below made, one per file in the
order they were made, superseded ones kept, each checked against the code.

**Reviews:** [reviews/](reviews/README.md) — review artifacts (HTML pages, one per change, published as claude.ai artifacts) and how to make one.

## Build system

Current truth for the build framework is [`../src/build/README.md`](../src/build/README.md); the plans below are how it got there.

- [plan_build_system.md](plan_build_system.md) — original build-system plan (superseded by v2)
- [plan_build_system_v2.md](plan_build_system_v2.md) — corrective revision (superseded by v3)
- [plan_build_system_v3.md](plan_build_system_v3.md) — Target/Project/Extension restructure (superseded by v4 for structure; bootstrap sections carry over)
- [plan_build_system_v4.md](plan_build_system_v4.md) — core-vs-language-module boundary; current shape of the build description
- [plan_custom_build_backend.md](plan_custom_build_backend.md) — in-process runner backend replacing ninja (landed)
- [plan_unified_runner.md](plan_unified_runner.md) — one runner library for self-build and project build (landed)
- [plan_remove_ninja_from_bootstrap.md](plan_remove_ninja_from_bootstrap.md) — (superseded, not implemented — record of the path not taken)
- [plan_per_source_target.md](plan_per_source_target.md) — per-source compile flags
- [plan_per_source_target_phase4.md](plan_per_source_target_phase4.md) — user-facing API for per-source flags
- [plan_fuzzy_target_matching.md](plan_fuzzy_target_matching.md) — fuzzy CLI target matching (landed)
- [plan_build_documentation.md](plan_build_documentation.md) — plan for writing `build/build_system.md` (landed)
- [build_concept.md](build_concept.md) — early concept sketch (historical)
- [build_system_design_target_graph_project_model.md](build_system_design_target_graph_project_model.md) — concept explainer: Target / Graph / Project model
- [build_system_extension_type.md](build_system_extension_type.md) — concept explainer: the extension type

## Renderer and frame graph

- [frame_graph_implementation_plan.md](frame_graph_implementation_plan.md) — ngen frame graph, phases 1–3 (landed — see phase summaries)
- [frame_graph_phase1_summary.md](frame_graph_phase1_summary.md) — retrospective: dynamic rendering, core types, compilation
- [frame_graph_phase2_summary.md](frame_graph_phase2_summary.md) — retrospective: resource pools, transient textures
- [frame_graph_phase3_summary.md](frame_graph_phase3_summary.md) — retrospective: lifetime tracking, memory aliasing
- [frame_graph_next.md](frame_graph_next.md) — future frame-graph phases with "when needed" trigger conditions
- [plan_gpu_driven.md](plan_gpu_driven.md) — umbrella: GPU-driven rendering in five stages (graph buffers, geometry pool, bindless, indirect, GPU culling) (landed)
- [plan_frame_graph_buffers.md](plan_frame_graph_buffers.md) — stage 1: buffer resources in the frame graph, persistent GPU instance buffer with delta upload (landed)
- [plan_geometry_pool.md](plan_geometry_pool.md) — stage 2: one vertex, position and index pool for all meshes; `GpuScene` owns scene GPU tables (landed)
- [plan_bindless_materials.md](plan_bindless_materials.md) — stage 3: texture array, GPU material table, one geometry descriptor set per frame slot (landed)
- [plan_indirect_draws.md](plan_indirect_draws.md) — stage 4: indirect draws from CPU-built command lists, one call per bucket per view (landed)
- [plan_gpu_culling.md](plan_gpu_culling.md) — stage 5: compute culling with ordered compaction, visibility readback, CPU culling deleted (landed)
- [plan_cutout_materials.md](plan_cutout_materials.md) — UsdPreviewSurface opacity cut against its threshold: packed opacity source, cutout buckets and pipelines in the geometry, prepass, shadow and debug passes; fixes Sponza's opaque decals and picking through them (landed)
- [plan_depth_range.md](plan_depth_range.md) — reversed-Z with an infinite far plane for the camera, one projection instead of four copies of the range, a shadow distance for the cascades, fly speed from framing; Caldera opens visibly (landed)
- [plan_meshlets.md](plan_meshlets.md) — vertical slice step 2, first half: welded meshes split into meshlets at pack time (meshoptimizer), task and mesh shaders in every mesh pass, per-meshlet frustum and cone culling, the indexed path removed (landed)
- [plan_occlusion_culling.md](plan_occlusion_culling.md) — vertical slice step 2, second half: two-phase occlusion culling against a depth pyramid, per instance and per meshlet; in the geometry pass by default since plan_meshlet_performance, in the depth prepass when it is on (landed)
- [plan_meshlet_performance.md](plan_meshlet_performance.md) — the meshlet and occlusion path measured and squeezed on the test world: workgroup skipping, a parallel scan, group boxes, occlusion in the geometry pass, meshlet packs, a slim culling record; 68.9 → 15.3 ms at `flight_10` (landed)
- [plan_meshlet_culling_visibility.md](plan_meshlet_culling_visibility.md) — meshlet culling counted and shown: drawn means after meshlet culling everywhere, meshlets tested against the frame's final depth in the geometry pass, a `meshletcull` debug view, the work-item growth bug (landed)
- [plan_subset_bounds.md](plan_subset_bounds.md) — each subset instance culled by its own subset's box, cascades drawn per subset, the meshlet capture decoded (landed)
- [plan_cluster_lod.md](plan_cluster_lod.md) — cluster LOD (CLOD, Nanite-style): every mesh packed as a cluster DAG (meshoptimizer's `clusterlod.h`), clusters selected per meshlet in the task shader by projected error from the main camera, inside a UsdLod level, whole DAG resident (draft; a prototype run, apart from the roadmap's order)
- [basic_lighting_pass_plan.md](basic_lighting_pass_plan.md) — (superseded by v2)
- [basic_lighting_pass_plan_v2.md](basic_lighting_pass_plan_v2.md) — deferred G-buffer + lighting pass (landed)
- [plan_threaded_rendering.md](plan_threaded_rendering.md) — dedicated render thread with snapshots (landed)
- [plan_incremental_gpu_upload.md](plan_incremental_gpu_upload.md) — incremental mesh/instance uploads (superseded by plan_async_scene.md)
- [plan_async_scene.md](plan_async_scene.md) — ngen-view never waits for its scene: a scene thread composes and diffs, identity by asset, an incremental GPU scene (pool suballocator, texture slots, instance slots), non-blocking uploads within a per-frame budget, placeholders, scripts count frames from when the scene is resident (landed)
- [plan_imgui_integration.md](plan_imgui_integration.md) — ImGui as a frame-graph pass (landed)
- [debug_renderer_implementation_plan.md](debug_renderer_implementation_plan.md) — debug line rendering (landed)
- [plan_sky.md](plan_sky.md) — the dome light drawn and lighting the scene: EXR through tinyexr, RGB9E5, SH irradiance from the dome replacing the hemisphere ambient (landed)

## Scene and USD

- [plan_for_a_layer_aware_usd_scene_system_modern_c_engine.md](plan_for_a_layer_aware_usd_scene_system_modern_c_engine.md) — deep design for the layer-aware USD scene system (Model A: USD is the scene)
- [plan_usd_scene_system_implementation.md](plan_usd_scene_system_implementation.md) — implementation phases (phases 0–4 landed — see status doc)
- [usd_scene_system_status.md](usd_scene_system_status.md) — what is actually built; phase completion table
- [plan_usd_lights.md](plan_usd_lights.md) — UsdLux scene lighting, an explicit preview switch, multiple distant lights and point sources (landed)
- [plan_decal_pass.md](plan_decal_pass.md) — UsdPreviewSurface's `presence` opacity mode blended into the G-buffer before lighting; fixes the hard patches of Sponza's dirt (landed)
- [usd_payloads_and_variants.md](usd_payloads_and_variants.md) — reference notes on payloads and variants
- [plan_terrain.md](plan_terrain.md) — terrain: Caldera's ground looking good near and far at full map scale, the stress test the same work; measured first, then what the look needs (UVs fixed in the fork, the baked map, a layered material from MaterialX's standard nodes, PBR, clutter at scale); leans to terrain as meshes, no heightfield system (draft)
- [plan_preview_surface.md](plan_preview_surface.md) — PBR materials, part 1: pack `UsdPreviewSurface` inputs and inspect resolved instances (landed).
- [plan_pbr_shading.md](plan_pbr_shading.md) — PBR materials, part 2: GGX lighting, raw textures, normal maps, sky reflections, tone mapping, and numeric GPU checks (landed).
- [usd_driven_scene_system_architecture_modern_c_engine.md](usd_driven_scene_system_architecture_modern_c_engine.md) — Model A vs Model B discussion behind the chosen design
- [architecture_preview_vs_authoring.md](architecture_preview_vs_authoring.md) — preview vs authoring edit flow (no layer writes during preview)
- [plan_prim_creation.md](plan_prim_creation.md) — prim creation UI + procedural shape meshes (landed)
- [plan_background_scene_updates.md](plan_background_scene_updates.md) — scene updates off the main thread
- [plan_incremental_transform_updates.md](plan_incremental_transform_updates.md) — fast path for transform-only changes
- [GLTF_PLAN.md](GLTF_PLAN.md) — (historical — glTF was the intermediate format, replaced by USD)
- [usd_scene_format_integration_modern_c_engine.md](usd_scene_format_integration_modern_c_engine.md) — import-only USD model (historical — not the chosen direction)
- [scene_system_architecture_modern_c_engine.md](scene_system_architecture_modern_c_engine.md) — early generic scene-system notes (historical)

## Editor and UI

- [plan_frame_graph_debug_window.md](plan_frame_graph_debug_window.md) — frame-graph pass/resource inspector (landed)
- [plan_frame_graph_node_view.md](plan_frame_graph_node_view.md) — graph node view with live thumbnails (landed)
- [plan_layer_browser.md](plan_layer_browser.md) — USD layer stack window (landed)
- [plan_undo_redo.md](plan_undo_redo.md) — undo stack over USD edits (landed)
- [plan_translate_gizmo.md](plan_translate_gizmo.md) — translate gizmo (landed)
- [plan_rotate_gizmo.md](plan_rotate_gizmo.md) — rotate gizmo (landed)
- [plan_coordinate_gizmo.md](plan_coordinate_gizmo.md) — 3D axis orientation gizmo (landed)
- [plan_imgui_godot_style.md](plan_imgui_godot_style.md) — the tools' ImGui style, with embedded DroidSans and Cousine fonts rasterized by FreeType, in `src/uistyle/` (landed)
- [plan_imgui_property_grid.md](plan_imgui_property_grid.md) — labels on the left: a property grid in `uistyle` for the settings windows (Render Debug's View tab, Culling, Camera, LOD) (landed)
- [plan_imgui_number_fields.md](plan_imgui_number_fields.md) — number fields as spin sliders: drag to change, click to type, a thin bar for a ranged value, in `uistyle` (landed)
- [plan_hierarchy_window.md](plan_hierarchy_window.md) — the Hierarchy window: the World's prims browsed and inspected, variant selections and payload load rules (after `UsdStageLoadRules`) as session opinions, checked against OpenUSD; generic, for any USD scene (landed)
- [plan_editor.md](plan_editor.md) — `ngen-editor` in the app shell: the USD stage, Scene, Properties, Layers and History panes, transform and visibility edits with undo, save and autosave, the editor-owned selection; the prototype in the `editor` worktree brought over (landed)
- [plan_editor_view.md](plan_editor_view.md) — the editor's 3D View pane: ngen-view in its own process renders into images the editor owns (external memory, a swapchain from the host, a Unix-socket link), so a view crash leaves the editor standing; Reconnect replays the camera and console lines (superseded by plan_editor_view_pixels.md)
- [plan_editor_view_pixels.md](plan_editor_view_pixels.md) — the 3D View pane's frames as pixels in shared memory (a memfd triple buffer), shown as an SDL texture, the view controlled over RPC; no GPU sharing, no Vulkan in the editor; `ngen-view --headless` renders offscreen (landed)
- [plan_view_windows.md](plan_view_windows.md) — ngen-view's windows drawn from records through a view link: in-process in the view, over RPC as editor panes; the texture windows stay view-only (superseded by plan_editor_tuning.md)
- [plan_editor_tuning.md](plan_editor_tuning.md) — the view's LOD and streaming tuning and its variant selections authored through the editor (*Author* in the view's inspectors, `prim.setAttribute`, `prim.setVariant`), the view's windows staying in its frame (landed)
- [plan_editor_responsiveness.md](plan_editor_responsiveness.md) — the editor on the stream world: no payload loaded at open, opening and loading on the stage's own thread, calls queued meanwhile, panes reading the stage only when it changed, transforms previewed in the views (landed)
- [plan_view_incremental_repack.md](plan_view_incremental_repack.md) — a changed layer pack composes again only the contents it reaches (the sites each content read), so the view places only what changed; `ngen-worldcheck --swap` (landed)
- [plan_editor_tools.md](plan_editor_tools.md) — the tools that change the scene in the editor only (LOD, Streaming, Camera and Assets panes, a menu bar and toolbar, the gizmo mode), ngen-view keeping its debugging windows; the boundary between the two made visible (landed)
- [plan_editor_scene_properties.md](plan_editor_scene_properties.md) — the editor's Scene and Properties panes made easier to read: prim-type icons, the tree as a table with badges and a filter (`scene.find`, `scene.filter`), Properties in sections with where each value comes from, typed fields and clearing an opinion (`prim.clearAttribute`) (landed)
- [plan_view_editor_link_removal.md](plan_view_editor_link_removal.md) — the view loses its editor link (`--editor`, `view.editor.*`): the editor finds the view it hosts by pid, subscribes to its selection changes and gizmo releases (`rpc.subscribe`, a generic subscription on every endpoint) and drives it with the view's own methods (landed)
- [plan_editor_edits_layer.md](plan_editor_edits_layer.md) — edits go to a small edits layer over the scene, in `.ngen-editor/edits/`; Save applies its opinions to the scene's layers, undoable; the asset server hashes a changed file once (landed)
- [plan_editor_changes_layers_panes.md](plan_editor_changes_layers_panes.md) — the editor's Changes and Layers panes made easier to read: opinions grouped by prim with before → after, dropping one opinion (`scene.discard {prim, field}`), the layer stack nested with chips and a pending count per layer (landed)
- [plan_editor_console_pane.md](plan_editor_console_pane.md) — the editor's Console pane made easier to read: process and severity chips with counts, the connection churn hidden, aligned monospace lines with selection and copy, a selected line's fields, commands and answers as pairs, Tab completion (landed)
- [plan_editor_assets_pane.md](plan_editor_assets_pane.md) — the editor's Assets pane as a live list of every asset's way through the asset server (requested, queued, packing, packed or up to date, sent), each asset's timeline, clients by name; the server's `assets` record and `asset.activity` topic (landed)
- [plan_editor_processes_pane.md](plan_editor_processes_pane.md) — an editor pane listing the processes in its directory and the ones it expects that aren't running, each with its state, uptime, CPU %, memory, GPU % and GPU memory read from the OS (`src/procstat`), and the asset server's packers with each run's cost (landed)
- [plan_view_frame_pacing.md](plan_view_frame_pacing.md) — the hosted view runs free of the editor's rate (no lockstep, so no 30 fps lock below 60), and every view with a window or a host drops to 1 fps when no reason holds it active (focus, hover, input, a changing call, the scene working, flight, waiting calls, a script); reads marked in the RPC registry and answered while idle (landed)
- [plan_appshell_idle.md](plan_appshell_idle.md) — the app shell's tools (the editor, ngen-code, ngen-introspect) draw 10 frames a second when no input, typing, changing call or the tool's own reason holds them active; calls answered in the wait, `app.pacing` and `app.window.pacing` (landed)
- [plan_viewpoints_as_camera_prims.md](plan_viewpoints_as_camera_prims.md) — one way to say where to look: `Camera` prims, which the editor authors from the hosted view's pose (`camera.add`, `camera.remove`, an edit with undo); camera bookmarks and `<scene>.cameras.txt` go (supersedes ADR 24's bookmark file; landed, ADR 113)
- [plan_view_vsync.md](plan_view_vsync.md) — `view.vsync`, off by default: a window's view presents with or without vsync, and a hosted view caps its active rate at the editor's display rate, which the editor writes into the shared frames; the editor lingers 100 ms on its view's frames (landed)

## Infrastructure

- [plan_tool_architecture.md](plan_tool_architecture.md) — umbrella in four steps: RPC, assets and `ngen-asset-server`, editor split with deltas, `ngen-introspect` with all introspection windows; USD-free view on layer packs, sub-packs, variants, components (draft)
  - [plan_rpc.md](plan_rpc.md) — step 1: RPC core (nlohmann/json, frames, JSON-RPC, TCP, discovery), engine method registry, ngen-view endpoint with every session verb and dump, `ngen-rpc` (landed)
  - [plan_pack_rules.md](plan_pack_rules.md) — step 2a: `pack_rule` in build.cpp, one packer program per type, path asset ids, one packed file per asset, depfile caching and reverse index; proven on shaders and a core pack (landed; container and requests dropped)
  - [plan_async_shaders.md](plan_async_shaders.md) — step 2: renderer pipeline registry, start-up shaders from registrations, debug view shaders on first use; hot reload deferred (landed)
  - [plan_build_into_src.md](plan_build_into_src.md) — move `build/` to `src/build/`, framework stays std-only and self-contained (landed)
  - [plan_apps_folder.md](plan_apps_folder.md) — every program's main in `src/apps/<name>.cpp`, shared windowed-tool shell in `src/apps/tool/` (landed; the shell, never made there, superseded by plan_tool_ui.md)
  - [plan_asset_transfer_budget.md](plan_asset_transfer_budget.md) — bound active pack bytes across clients and reserve space for small assets (landed).
  - [plan_asset_server.md](plan_asset_server.md) — step 2: `ngen-asset-server`, separate from the build system; rules by extension in the root `pack.cpp`, request-driven packing with its own cache, packed data streamed to clients, the view needs a server (landed)
  - [plan_asset_copy.md](plan_asset_copy.md) — step 2: USD layers and textures streamed from the asset server by a copy packer, through a USD asset resolver; no data transformed yet (landed)
  - [plan_texture_packer.md](plan_texture_packer.md) — step 2: `ngen-packer-texture` decodes and mip-maps textures once, at pack time; RGBA8 sRGB with the full chain, the view uploads what arrives (landed)
  - [plan_texture_batch.md](plan_texture_batch.md) — step 2: a scene's textures requested in one batch, so the asset server packs them in parallel (landed)
  - [plan_status_bar.md](plan_status_bar.md) — ngen-view status bar (fps, frame and GPU time, CPU and GPU memory, asset counts); screenshots without UI unless `--show-ui` (landed)
  - [plan_status_bar_links.md](plan_status_bar_links.md) — the status bar's sections open their windows when clicked (landed)
  - [plan_build_server.md](plan_build_server.md) — step 2: build server as the default path (only the build path starts it), `--no-server`, RPC builds, request-driven packing by extension with no pack targets, packed data streamed to clients, the view needs a server, graph and helper reload, variant lock (superseded by plan_asset_server.md)
  - [plan_editor_split.md](plan_editor_split.md) — step 3: deltas and incremental GPU scene in the view (phase A), then `ngen-editor` as its own process with USD, view gizmos as local opinions, editor-owned selection (phase B) (draft)
  - [plan_introspect_tool.md](plan_introspect_tool.md) — step 4, reshaped: `ngen-introspect` queries every process's data and gathers every trace; a trace library replaces the observation bus; agents verify through the tool; the view keeps its windows (landed)
  - [plan_scene_pack.md](plan_scene_pack.md) — step 2, the scene half: `ngen-packer-usd` packs each USD file into a layer pack plus its mesh and material assets (one job per file, several outputs), `src/world/` composes the packs, ngen-view renders from them (end result by purpose, GPU picking) and links no OpenUSD; no USD editing until `ngen-editor` (landed)
  - [plan_streaming_lod.md](plan_streaming_lod.md) — design: how streaming and LOD fit together (one residency system, UsdLod roots as the only LOD, authored payloads as the streaming units, budgets), measured on Caldera; requirements for the scene pack format (in progress: revised 2026-10-12, open questions remain)
  - [plan_streaming_districts.md](plan_streaming_districts.md) — districts stream: the screen-size heuristic picks each LOD root's level from the camera, levels load and unload, composition and extract reuse cached content (landed)
  - [plan_streaming_v2.md](plan_streaming_v2.md) — streaming simplified for a world authored to stream: placements of complete contents instead of whole-world extracts, readiness and unloading by counting, no cap; built on the test world ([test_streaming_world.md](test_streaming_world.md)) (landed)
  - [plan_render_lod.md](plan_render_lod.md) — render LOD: a UsdLod root whose levels aren't payloads keeps every level and the GPU picks the level per instance per frame (a LOD group table, a selection pass before culling); streaming covers only roots with payload levels; lands before streaming v2 step 5 (landed)
  - [plan_lod_blending.md](plan_lod_blending.md) — both UsdLod heuristics read, distance first by a view-wide preference; render-LOD levels cross-fade with complementary dither over the authored `blendThresholds` band, in the cutout buckets; the band replaces the hysteresis where authored (landed)
  - [plan_lod_tool.md](plan_lod_tool.md) — the LOD window as the tool for all LOD: every root (render-LOD groups included) listed, an inspector of heuristics, levels and live state, forced levels, the heuristic preference, thresholds per heuristic, bias and hysteresis tuned as view-local opinions, all through RPC; viewport layers (level view with state, labels, gizmo, pop flash); built up in use (landed)
  - [plan_streaming_domain.md](plan_streaming_domain.md) — residency from the world's `streaming` domain (authored load and unload radii, every coarser level resident), no time in residency (the unload delay removed), drawing as the spec (coarser fallback only), the authoring contract checked, streaming measured (late draws, lead, reloads) and a `fly` verb (landed)
  - [plan_streaming_tool.md](plan_streaming_tool.md) — the Streaming window (overview, roots, inspector, configuration, measurement), a top-down map, bounds/rings/labels overlays and a `streaming` view mode, the Engine Map's Residency node (landed)
  - [plan_debug_camera.md](plan_debug_camera.md) — a debug camera to render from while the main camera keeps deciding residency, LOD and (optionally) culling; the main camera's frustum, body and trail drawn; input handed to either; the main camera drives LOD and streaming, culling and shadows, each switchable (landed)
  - [plan_camera_modes.md](plan_camera_modes.md) — orbit while Left Alt is held (around the surface under the cursor, from the pick's depth) and ground following over the render geometry, a naive ray down with no acceleration structure; ground from collision deferred to Physics; on the debug camera plan (landed)
  - [plan_streaming_spikes.md](plan_streaming_spikes.md) — no frame over 16.7 ms of main- or render-thread work while streaming: large allocations on background jobs with growth ahead, instance growth copied on the GPU instead of repacked, bounds from the placement tree, the scene-changes lock narrowed, the job system as a library with frame and background jobs and a parallel loop, spikes counted in the `profile` record (landed)
  - [plan_streaming_budgets.md](plan_streaming_budgets.md) — GPU geometry, GPU texture and CPU pack budgets and a request limit; roots granted a coarser state by priority when the wanted set doesn't fit, coarser levels requested first, a margin at the edge instead of time (draft, set aside: no observed need)
  - [plan_variants_pointinstancer.md](plan_variants_pointinstancer.md) — variant sets composed as Pcp does and `PointInstancer` as a World component drawn per point, for the streaming test world; landed before streaming v2 step 4 (landed)
  - [plan_caldera_usdlod.md](plan_caldera_usdlod.md) — a converter in a Caldera fork that rewrites its `districtLod`/`modelLod` variant sets into UsdLod roots (levels as payloads, screen-size heuristics), verified level for level (landed)
  - [plan_asset_change_notices.md](plan_asset_change_notices.md) — the asset server watches the inputs of what each client received (inotify on directories, polling as fallback) and sends `asset.changed`; clients request again; shader hot reload in the pipeline registry, scene assets through the view's rebuild (landed)
- [plan_configuration.md](plan_configuration.md) — `src/config/`, a library beside profile and trace: typed values declared in code by the system they configure, one record, `config.*` methods and verb, a Configuration window; the render settings moved out of the UI as its proof (in progress: built)
- [plan_lean_pass.md](plan_lean_pass.md) — the Engine Map and Scene Flow windows removed; the engine apart from its tools: layers as libraries, settings into configuration, the tools' data out of the UI, `viewcommands.cpp` split by domain, a frame loop of engine steps with one tools hook, the renderer's tools out of its core, instrumentation paid for only when used (landed)
- [plan_ngen_cli.md](plan_ngen_cli.md) — `ngen-cli` front door: `set` variant in `_out/set`, forwards to ngen-build and ngen-view (landed)
- [plan_job_system.md](plan_job_system.md) — minimal thread-pool job system (landed)
- [plan_async_asset_system.md](plan_async_asset_system.md) — cooked-asset cache and async loading (superseded by plan_tool_architecture.md)
- [plan_observability.md](plan_observability.md) — observation bus design (landed — usage reference is [`../obs.md`](../obs.md))
- [plan_introspection.md](plan_introspection.md) — umbrella: debugging and introspection for learning — names and memory, frame capture, frame debugger, GPU scene inspector, counters, views, RenderDoc; shader introspection deferred (landed)
  - [plan_debug_names_and_memory.md](plan_debug_names_and_memory.md) — RHI debug names on every object, allocation registry, Memory window (landed)
  - [plan_renderdoc.md](plan_renderdoc.md) — RenderDoc in-app API: capture from menu or verb, open in qrenderdoc (landed)
  - [plan_frame_capture.md](plan_frame_capture.md) — capture service: any graph resource after any pass, typed buffer schemas, Capture window (landed)
  - [plan_frame_debugger.md](plan_frame_debugger.md) — barriers with Vulkan details, command log, descriptor contents, `dump-frame` (landed)
  - [plan_gpu_scene_inspector.md](plan_gpu_scene_inspector.md) — GPU scene tables joined to prims, cull reasons per view, compaction view (landed)
  - [plan_gpu_counters.md](plan_gpu_counters.md) — pipeline statistics per pass, GPU zones per indirect call, Counters window (landed)
  - [plan_debug_views.md](plan_debug_views.md) — wireframe, triangle size, overdraw, ID and UV views with cursor readout (landed)
- [plan_render_observations.md](plan_render_observations.md) — render-category observations
- [plan_rhi_examples.md](plan_rhi_examples.md) — minimal RHI example programs under `src/rhi/examples/`, starting with a triangle (landed)
- [plan_rhi_compute.md](plan_rhi_compute.md) — compute pipelines, storage descriptors, buffer barriers (landed)
- [plan_compute_aa_pass.md](plan_compute_aa_pass.md) — FXAA as the first frame-graph compute node, replacing the placeholder blit AA pass (landed)
- [plan_gpu_timestamps.md](plan_gpu_timestamps.md) — GPU timestamp queries in the RHI, per-pass GPU time in the frame graph debugger (landed)
- [plan_performance_window.md](plan_performance_window.md) — profiling marker API and Performance window with CPU/GPU timeline; Tracy deferred (landed)
  - [plan_tracy.md](plan_tracy.md) — Tracy as a second sink inside the profile collector: every existing zone, frame, thread and the GPU lane, on demand in debug and release (landed)
  - [plan_profile_detail.md](plan_profile_detail.md) — history kept by time (10 s, configurable), zone groups as colours and guide/detail levels, the instrumentation pass on CPU and GPU, every thread visible; `profile` a foundation library linked by every program, the asset server and packers profiled; round 2: zones as sites with file and line, draws named for what they draw, coverage down to the code (landed)
  - [plan_profile_counters.md](plan_profile_counters.md) — plots through the profile system: renderer stats, GPU usage, process and GPU memory, the GPU allocations as a Tracy memory pool (landed)
  - [plan_tracy_frame_images.md](plan_tracy_frame_images.md) — a small image of every frame in Tracy while connected, from a per-slot downscale and readback in rendertools (landed)
  - [plan_pass_budget_overlay.md](plan_pass_budget_overlay.md) — a viewport overlay for content developers: the frame graph's passes by group as bars against a frame budget (landed)
- [plan_render_debug_window.md](plan_render_debug_window.md) — Render Debug window: scene tables, per-pass draw counters, view modes, device info (landed)
- [plan_agent_introspection.md](plan_agent_introspection.md) — screenshots, camera flags and window, scripted sessions, render debug and profile dumps (landed)
- [plan_frustum_culling.md](plan_frustum_culling.md) — per-instance AABB frustum culling on the main thread, frozen-frustum debug overlay (landed; the CPU culling was replaced by plan_gpu_culling.md)
- [plan_texture_mipmaps.md](plan_texture_mipmaps.md) — CPU mip chains at upload, anisotropic sampler (landed)
- [plan_geometry_pass_cost.md](plan_geometry_pass_cost.md) — back-face culling, 16-bit normal target, depth prepass toggle (landed)
- [plan_mip_debug.md](plan_mip_debug.md) — mip level buffer view and live sampler controls (landed)
- [plan_texture_inspector.md](plan_texture_inspector.md) — per-level texture previews in the Render Debug window, level dumps, blit mip regions (landed)
- [plan_position_stream.md](plan_position_stream.md) — position-only vertex buffer for the shadow pass and depth prepass (landed)
- [plan_shadow_cascades.md](plan_shadow_cascades.md) — cascaded shadow atlas, per-cascade culling, hardware compare PCF (landed)
- [plan_rhi_validation.md](plan_rhi_validation.md) — `ngen-test-rhi` RHI validation program (superseded by plan_rhi_examples.md)
- [observability_api_design_engine_agnostic.md](observability_api_design_engine_agnostic.md) — earlier abstract obs design (historical — the concrete design deliberately diverged)
- [plan_terminology.md](plan_terminology.md) — the glossary's terms moved to the game engine industry's words: trace → log, configuration value → cvar, draw → instance, region → draw list, entity → prim, scene resident → ready and the rest of the reviewed list; pack and gamerelease kept (landed)

## Developer tools

- [plan_test_scenes.md](plan_test_scenes.md) — a suite of test scenes in `assets/tests/` (first called example scenes): standalone USD scenes, one feature each, whose layer doc says what a correct run shows in the view's records; assets only, no engine, cli or editor code; the problems they found (in progress, with checks for payload and variant changes and GPU picking)
- [plan_scene_switching.md](plan_scene_switching.md) — a running view opens and closes scenes any number of times (`view.scene.open`, `view.scene.close`), everything of a scene released; the editor switches its hosted view's scene instead of restarting it; the first of four test plans (landed)
- [plan_asset_scanner.md](plan_asset_scanner.md) — the asset scanner, part of the asset server: what is under the asset server's root before anything is opened, as the asset catalog: the files under the roots `pack.cpp` names, their types, kept current by watching each directory the walk lists, and each USD layer's doc, default prim, kind, units, sublayers, references and payloads, read by `ngen-scanner-usd` without packing; `asset.catalog*` methods, a `catalog` record and topic, and the editor's Asset Browser pane, which opens a USD layer as the scene (landed)
- [plan_test_runner.md](plan_test_runner.md) — `expect.json` beside a test scene: steps as method calls, record values with comparisons, the log's allowed warnings; the `testrunner` library and `ngen-test`, one headless view for every test, no test code in the view (landed)
- [plan_test_call_results.md](plan_test_call_results.md) — compare RPC replies in `expect.json`, including numeric GPU samples for PBR tests (landed)
- [plan_editor_tests.md](plan_editor_tests.md) — the editor's Tests pane: lists and runs the test scenes' tests through the hosted view, opening each scene in the editor; checks, log and screenshots per test; `tests.*` methods and record (landed)
- [plan_code_browser.md](plan_code_browser.md) — `ngen-code`: ngen's C++ as one graph on a canvas you drag and zoom (targets, files, symbols, code), built on a `--dump-targets` build model and libclang; patterns show through one deterministic layout, not a pattern finder (landed)
- [plan_code_flow.md](plan_code_flow.md) — following a function's flow on `ngen-code`'s canvas: steps in order, stepping into calls, the threads a program starts and the hand-offs between them; graph first, no timings (landed)
- [plan_code_diff.md](plan_code_diff.md) — what a change does to `ngen-code`'s graph: a base commit indexed in its own worktree through a cache seeded by the head's, compared by file, symbol, edge, call and hand-off, and shown on the canvas, a Changes pane, the code pane's Diff mode and the flow pane (landed)
- [plan_tool_ui.md](plan_tool_ui.md) — the windowed tools' UI in layers: an app shell (`appshell`: window, loop, panes, layout, history, the shared `app.*` commands) and widgets (`uiwidgets`: canvas, text view) that `ngen-code` and `ngen-introspect` share (landed)

## Generic references (engine-agnostic)

- [frame_graph_generic_guide.md](frame_graph_generic_guide.md) — frame-graph reference for any engine
- [render_graph_architecture_modern_c_engine.md](render_graph_architecture_modern_c_engine.md) — render-graph architecture notes
- [render_graph_best_of_practical_distillation.md](render_graph_best_of_practical_distillation.md) — render-graph practice distillation
- [render_graph_resource_system_modern_c_renderer.md](render_graph_resource_system_modern_c_renderer.md) — render-graph resource system notes
- [debug_renderer_architecture_modern_c_renderer.md](debug_renderer_architecture_modern_c_renderer.md) — debug renderer architecture notes
- [modern_multi_backend_renderer_architecture_c.md](modern_multi_backend_renderer_architecture_c.md) — multi-backend RHI architecture notes
