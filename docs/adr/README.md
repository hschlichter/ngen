# Architecture decision records

The architecture decisions behind ngen, one per file, in the order they were made. Each record uses Michael Nygard's format — Status, Context,
Decision, Consequences — plus a short Verification section saying where the decision is in the code today and where the code differs from the plan
that made it. See [ADR 77](0077_record_architecture_decisions.md) for why and how.

The plans in `docs/` are how the engine got here, step by step; these records pull out the decisions those plans made, including the ones later
reversed. A superseded record is kept and says what replaced it. The first 76 records were extracted from `docs/` on 2026-11-04 and checked
against the code at `d83048c`; dates are when the decision was made, taken from the git history of the plan that made it.

Status values: **Accepted** — holds in the code; **Accepted, not implemented** — decided, not built yet; **Proposed** — a draft plan's decision, not
locked; **Superseded by N** — replaced, kept as a record.

## Log

| ADR | Date | Decision | Status |
|---|---|---|---|
| [1](0001_gltf_as_first_scene_format.md) | 2026-03-31 | glTF (cgltf) as the first scene format | Superseded by 3, 6 |
| [2](0002_thin_backend_agnostic_rhi.md) | 2026-04-01 | Thin backend-agnostic RHI, backends in sibling folders | Accepted |
| [3](0003_openusd_vendored_not_tinyusdz.md) | 2026-04-02 | Full OpenUSD as a vendored submodule, not tinyusdz | Accepted |
| [4](0004_renderer_takes_engine_native_inputs_no_hydra.md) | 2026-04-02 | The renderer takes engine-native flat inputs, no Hydra | Accepted |
| [5](0005_frame_graph.md) | 2026-04-03 | A frame graph owns pass ordering, culling, barriers and transients | Accepted |
| [6](0006_usd_stage_is_the_scene.md) | 2026-04-06 | The USD stage is the scene in ngen-view (Model A) | Superseded by 52 |
| [7](0007_deferred_shading.md) | 2026-04-12 | Deferred shading: G-buffer and a lighting pass | Accepted |
| [8](0008_render_thread_with_snapshots.md) | 2026-04-12 | A render thread fed by snapshots, one-slot back-pressure | Accepted |
| [9](0009_preview_vs_authoring_edits.md) | 2026-04-13 | Preview vs authoring edits | Accepted |
| [10](0010_observation_bus.md) | 2026-04-22 | An observation bus (JSONL) for agent verification | Superseded by 47, 48 |
| [11](0011_build_described_in_cpp.md) | 2026-04-25 | The build is a C++ program written against a reusable framework | Accepted |
| [12](0012_ninja_executor_and_staged_bootstrap.md) | 2026-04-25 | Ninja as executor behind a multi-stage bootstrap | Superseded by 15, 17 |
| [13](0013_language_agnostic_build_core.md) | 2026-05-02 | A language-agnostic build core with a `build::cxx` extension | Accepted |
| [14](0014_translation_units_as_graph_nodes.md) | 2026-05-03 | Every translation unit is a build graph node | Accepted |
| [15](0015_custom_runner_and_binary_ir.md) | 2026-05-03 | A custom runner fed by a binary IR replaces Ninja | Accepted |
| [16](0016_fuzzy_target_matching.md) | 2026-05-03 | Targets resolved by exact name, then fuzzy substring | Accepted |
| [17](0017_one_runner_one_command_seed.md) | 2026-05-13 | One runner for self-build and project build, one `c++` seed | Accepted |
| [18](0018_no_project_defaults_in_build_system.md) | 2026-05-18 | No project defaults: platform and config always required | Superseded by 80 |
| [19](0019_rhi_executes_engine_schedules.md) | 2026-09-19 | The RHI executes, the engine schedules | Accepted |
| [20](0020_no_window_layer_in_rhi.md) | 2026-09-19 | No window layer in the RHI (`RhiWindow`) | Accepted |
| [21](0021_rhi_example_programs.md) | 2026-09-19 | The RHI is verified by example programs with analytic checks | Accepted |
| [22](0022_cpu_frustum_culling.md) | 2026-09-20 | CPU frustum culling on the main thread | Superseded by 29 |
| [23](0023_profiling_markers.md) | 2026-09-20 | Profiling markers as their own system, ready for Tracy | Accepted |
| [24](0024_one_verb_set_for_flags_and_scripts.md) | 2026-09-20 | One verb set for flags and scripts: headless sessions | Accepted |
| [25](0025_vulkan_13_baseline.md) | 2026-09-25 | Vulkan 1.3 baseline with required features, no fallbacks | Accepted |
| [26](0026_gpu_driven_only_path.md) | 2026-09-25 | GPU-driven is the only path | Accepted |
| [27](0027_frame_graph_buffers_imported_only.md) | 2026-09-25 | Frame-graph buffers are imported only | Accepted |
| [28](0028_bindless_sampler_array.md) | 2026-09-25 | Bindless materials as a fixed sampler array | Accepted |
| [29](0029_gpu_culling_ordered_compaction.md) | 2026-09-25 | GPU culling with ordered compaction | Accepted |
| [30](0030_cascaded_shadow_atlas.md) | 2026-09-25 | Cascaded shadows in one atlas with hardware compare | Accepted |
| [31](0031_introspection_principles.md) | 2026-09-26 | Introspection: dump parity, one capture service, own debugger plus RenderDoc | Accepted |
| [32](0032_build_system_in_src_std_only.md) | 2026-09-29 | The build system lives in `src/build/`, standard library only | Accepted |
| [33](0033_ngen_cli_front_door.md) | 2026-09-29 | `ngen-cli` is the front door, the variant in `_out/set` | Accepted |
| [34](0034_process_split.md) | 2026-09-29 | Process split: USD-free view, editor, asset server, introspection tool | Accepted |
| [35](0035_json_rpc_over_loopback_tcp.md) | 2026-09-29 | RPC: JSON-RPC 2.0 over loopback TCP with binary attachments | Accepted |
| [36](0036_one_endpoint_per_process.md) | 2026-09-29 | One endpoint per process, discovery files, no broker | Accepted |
| [37](0037_packing_inside_build_system.md) | 2026-09-29 | Packing inside the build system (`pack_rule`) | Superseded by 42 |
| [38](0038_one_packer_program_per_type.md) | 2026-09-29 | One packer program per asset type, with a fixed contract | Accepted |
| [39](0039_asset_ids_are_paths.md) | 2026-09-29 | Asset ids are paths; the version is the content hash | Accepted |
| [40](0040_program_mains_in_src_apps.md) | 2026-09-29 | Every program's `main` in `src/apps/` | Accepted; the shared shell's place superseded by 96 |
| [41](0041_pipeline_registry.md) | 2026-09-29 | A pipeline registry: nothing waits for a shader | Accepted |
| [42](0042_separate_asset_server.md) | 2026-10-01 | A separate `ngen-asset-server`; the build stays one-shot | Accepted |
| [43](0043_packed_data_streamed_over_rpc.md) | 2026-10-01 | Packed data streamed over RPC; the view needs a server | Accepted |
| [44](0044_no_project_root.md) | 2026-10-02 | No project root: tools are rooted at their working directory | Accepted |
| [45](0045_asset_system_is_a_lower_layer.md) | 2026-10-02 | The asset system is a lower layer, used through `AssetClient` | Accepted |
| [46](0046_records_and_ngen_introspect.md) | 2026-10-03 | Records on every endpoint, and `ngen-introspect` | Accepted |
| [47](0047_trace_library.md) | 2026-10-03 | A trace library: always on, one clock, streamed over RPC | Accepted |
| [48](0048_trace_is_flow_data_is_record.md) | 2026-10-06 | The trace is flow and messages; data is a record | Accepted |
| [49](0049_streaming_and_lod_one_system.md) | 2026-10-11 | Streaming and LOD are one system | Accepted |
| [50](0050_usdlod_only_lod_convention.md) | 2026-10-11 | UsdLod is the only LOD convention | Accepted |
| [51](0051_streaming_structure_authored.md) | 2026-10-12 | The streaming structure is authored, not computed | Accepted |
| [52](0052_view_renders_layer_packs.md) | 2026-10-12 | ngen-view renders layer packs and links no OpenUSD | Accepted |
| [53](0053_worldcomposer_composes_as_pcp.md) | 2026-10-12 | `WorldComposer` composes packs as USD's Pcp does | Accepted |
| [54](0054_async_scene_and_incremental_gpu_scene.md) | 2026-10-13 | A scene thread and an incremental GPU scene: the view never waits | Accepted |
| [55](0055_reversed_z_infinite_far.md) | 2026-10-13 | Reversed-Z with an infinite far plane | Accepted |
| [56](0056_cutout_buckets.md) | 2026-10-13 | Cutout materials in their own buckets and pipelines | Accepted |
| [57](0057_asset_change_notices.md) | 2026-10-13 | Asset change notices: the server notifies, the client requests again | Accepted |
| [58](0058_editor_process_owns_usd.md) | 2026-10-13 | `ngen-editor` owns USD; changes reach views as deltas | Proposed; the editor owning USD and the selection, and gizmo edits as local opinions, accepted in 98; how an unsaved edit becomes packed data settled by 106 |
| [59](0059_districts_streaming.md) | 2026-10-15 | Districts streaming: kept contents and a whole-world extract | Superseded by 67 |
| [60](0060_time_based_unload_delay.md) | 2026-10-15 | A time-based unload delay | Superseded by 70 |
| [61](0061_switch_when_complete.md) | 2026-10-15 | Switch only when the finer level is complete; no frustum in the heuristic | Accepted |
| [62](0062_runtime_access_and_visibility.md) | 2026-10-15 | Runtime access and visibility as a standing rule | Accepted |
| [63](0063_engine_map_and_scene_flow_windows.md) | 2026-10-15 | Engine Map and Scene Flow windows | Superseded by 62 |
| [64](0064_meshlets_on_mesh_shaders.md) | 2026-10-15 | Meshlets on `VK_EXT_mesh_shader` with occlusion culling | Accepted |
| [65](0065_test_world_over_caldera.md) | 2026-10-16 | A test world authored to stream, over fitting Caldera | Accepted |
| [66](0066_variants_and_pointinstancer.md) | 2026-10-16 | Variant sets and PointInstancer in the World | Accepted |
| [67](0067_placement_tree.md) | 2026-10-16 | Streaming v2: a placement tree of immutable contents | Accepted |
| [68](0068_render_lod_on_gpu.md) | 2026-10-19 | Render LOD: inline levels picked on the GPU, payload levels stream | Accepted |
| [69](0069_lod_heuristics_and_dither_fade.md) | 2026-10-25 | Both LOD heuristics; dither cross-fade over the authored band | Accepted |
| [70](0070_residency_from_streaming_radii.md) | 2026-10-30 | Residency from the authored streaming radii, with no time | Accepted |
| [71](0071_requests_never_cancelled_no_budgets.md) | 2026-10-30 | Requests are never cancelled; budgets set aside | Accepted |
| [72](0072_main_camera_decides.md) | 2026-10-31 | The main camera decides; the debug camera observes | Accepted |
| [73](0073_ground_following_naive_ray.md) | 2026-10-31 | Ground following with a naive ray; collision waits for physics | Accepted |
| [74](0074_configuration_values.md) | 2026-10-31 | Configuration: typed values declared by their owner | Accepted |
| [75](0075_engine_layering.md) | 2026-10-31 | Engine layering, the tools apart from the UI | Accepted |
| [76](0076_viewframe_steps_and_hooks.md) | 2026-11-01 | The frame loop as `ViewFrame` steps and `ViewHooks` | Accepted |
| [77](0077_record_architecture_decisions.md) | 2026-11-04 | Record architecture decisions | Accepted |
| [78](0078_render_extensions.md) | 2026-11-05 | Render extensions: what isn't the renderer's core joins its frame | Accepted |
| [79](0079_dome_light_sky_and_irradiance.md) | 2026-11-05 | The dome light as the sky, its irradiance computed when packed | Accepted |
| [80](0080_build_without_targets_builds_everything.md) | 2026-11-07 | No project defaults; a build without targets builds everything | Accepted |
| [81](0081_tracy_as_second_sink.md) | 2026-11-09 | Tracy as a second sink inside the profile collector | Accepted |
| [82](0082_detailed_profiling.md) | 2026-11-09 | Detailed profiling: sites, history by time, profile as a foundation library | Accepted |
| [83](0083_profile_plots_and_gpu_memory.md) | 2026-11-09 | Profile plots, GPU usage from two sources, GPU memory as a Tracy pool | Accepted |
| [84](0084_tracy_frame_images.md) | 2026-11-09 | Frame images in Tracy only, from the render tools | Accepted |
| [85](0085_frame_budget_overlay.md) | 2026-11-11 | A frame budget overlay from the profiler's numbers; ImGui textures uploaded under a lock | Accepted |
| [86](0086_allocations_off_the_render_thread.md) | 2026-11-12 | Large allocations off the render thread: tables grow ahead on background jobs, and what doesn't fit waits | Accepted |
| [87](0087_industry_terms_for_engine_concepts.md) | 2026-11-15 | The engine takes the game engine industry's word where one exists | Accepted |
| [88](0088_session_opinions_on_composition.md) | 2026-12-08 | Variant selections and payload load rules are session opinions the composer applies; the main thread reads the World through queries | Accepted |
| [89](0089_code_flow_from_the_index.md) | 2026-12-16 | ngen-code shows a function's flow on the graph, extracted in the index pass; threads and hand-offs are inferred from the code | Accepted; the flow card superseded by 90, the folds by 91 |
| [90](0090_flow_pane_columns_per_call_level.md) | 2026-12-16 | ngen-code's flow is read in a pane under the canvas, one column per call level | Accepted; its place under the canvas superseded by 93 |
| [91](0091_flow_reads_as_named_calls_in_groups.md) | 2026-12-17 | ngen-code's flow pane shows calls by name in groups headed in words; the code stays in the code drawer | Accepted |
| [92](0092_a_class_stands_for_its_members.md) | 2026-12-17 | ngen-code: a selected class stands for its members, unfolds them on the canvas, and opens in its header and its source | Accepted |
| [93](0093_code_panes_dock_on_imgui_docking_branch.md) | 2026-12-17 | ngen-code's panes dock, on Dear ImGui's docking branch; a double click opens one pane | Accepted; the layout not saved superseded by 95 |
| [94](0094_code_changes_against_a_base_worktree.md) | 2026-12-17 | ngen-code compares the working tree with a base commit indexed in its own worktree, through a cache seeded by the working tree's | Accepted |
| [95](0095_code_layout_kept_between_runs.md) | 2026-12-17 | ngen-code keeps its panes' layout between runs; every pane opens on its own | Accepted |
| [96](0096_tools_in_an_app_shell_with_shared_widgets.md) | 2026-12-21 | Windowed tools run in an app shell and draw with shared widgets; the shell draws through a backend, SDL's renderer for now | Accepted |
| [97](0097_app_names_every_tool_answers.md) | 2026-12-21 | Every tool in the app shell answers the same names: `app.*` for its window, `introspect.record` for a record at a frame | Accepted |
| [98](0098_editor_owns_the_stage_edits_reach_views_as_saved_layers.md) | 2026-12-21 | `ngen-editor` owns the stage in the app shell; edits reach views as saved layers; views attach with `--editor` | Accepted; the attach superseded by 105, the edit target by 106 |
| [99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md) | 2026-12-21 | The editor's 3D view is an ngen-view in its own process; its frames reach the editor as pixels in shared memory, its control over RPC | Accepted; superseded in part by 104 (menu and status bars), 105 (the link), 109 (pacing), 111 (no asset server started) |
| [100](0100_headless_view_renders_offscreen.md) | 2026-12-21 | A headless ngen-view renders into images of its own, with no window and no SDL video driver | Accepted |
| [101](0101_editor_authors_attributes_where_their_strongest_opinion_is.md) | 2026-12-22 | The editor authors an attribute where its strongest opinion is, a referenced asset's file included; a view's LOD tuning is authored through it | Accepted; the view-side flow superseded by 104 |
| [102](0102_editor_stage_loads_nothing_and_works_on_its_own_thread.md) | 2026-12-22 | The editor's stage opens with no payload loaded and works on a thread of its own; calls wait in a queue; transforms preview in the views | Accepted |
| [103](0103_composer_keeps_what_a_changed_pack_does_not_reach.md) | 2026-12-22 | The composer keeps the contents a changed layer pack doesn't reach, by the sites each content read | Accepted |
| [104](0104_tools_that_change_the_scene_are_the_editors.md) | 2026-12-22 | The tools that change the scene are the editor's; ngen-view keeps the windows that show what the runtime does; the boundary between them made visible | Accepted |
| [105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md) | 2026-12-23 | The view knows no editor: the editor subscribes to its hosted view's topics and drives it through the view's own methods | Accepted |
| [106](0106_edits_go_to_an_edits_layer_save_applies_it.md) | 2026-12-23 | Edits go to an edits layer over the scene; saving applies it to the scene's layers | Accepted |
| [107](0107_asset_server_tells_each_assets_steps_on_a_topic.md) | 2026-12-23 | The asset server keeps each asset's steps in a record and tells them on a topic (`asset.activity`); clients name themselves (`asset.hello`) | Accepted |
| [108](0108_process_cost_is_read_from_the_os_by_pid.md) | 2026-12-23 | What a process costs is read from the OS by pid (`src/procstat`); the asset server counts each packer run (`packers`, `cpuMs`, `maxRssBytes`) | Accepted |
| [109](0109_view_paces_itself_idles_without_a_reason.md) | 2026-12-23 | A view paces itself: no lockstep with the editor, and idle at a frame a second when no reason holds it active (`FramePacing`, `view.fps.*`, methods marked `reads`) | Accepted |
| [110](0110_app_shell_tools_idle_without_input.md) | 2026-12-23 | The app shell's tools idle without input: a few frames a second, woken by input and calls (`ShellPacing`, `app.pacing`, `Tool::wantsFrame`) | Accepted; superseded in part by 112 |
| [111](0111_editor_starts_an_asset_server_when_its_directory_has_none.md) | 2026-12-26 | The editor starts an asset server at its start when its directory has none, and never stops it | Accepted |
| [112](0112_view_vsync_hosted_view_caps_at_editors_display_rate.md) | 2026-12-27 | `view.vsync`: a window presents with vsync, a hosted view caps at its editor's display rate (shared frames), and the editor lingers 100 ms on its view's frames | Accepted |
| [113](0113_viewpoints_are_camera_prims_the_editor_authors.md) | 2026-12-27 | Viewpoints are `Camera` prims the editor authors (`camera.add`, `camera.remove`, `/Cameras` at the root); camera bookmarks are gone | Accepted |
| [114](0114_asset_catalog_in_the_asset_server_usd_facts_read_not_packed.md) | 2026-12-28 | The asset server keeps a live asset catalog of the roots `pack.cpp` names, with USD layers' facts `ngen-scanner-usd` reads without packing; the editor's Asset Browser opens a USD layer as the scene | Accepted |
| [115](0115_tests_are_expect_json_run_through_a_view_s_methods_and_records.md) | 2026-12-28 | A test is an `expect.json` beside a test scene (steps as method calls, record paths with comparisons, allowed warnings, known problems marked), run by `ngen-test` in one view through the methods and records any caller uses: `log.mark`, `view.scene.open {camera}`, the `culling` record from a frame after the request | Accepted |
| [116](0116_the_editor_runs_tests_in_its_hosted_view_opening_each_scene.md) | 2026-12-28 | The editor runs the tests in its hosted view (Tests pane, `tests.*`), each test opening its scene in the editor through its edits layer at the test's camera; a scene with edits refused; the view started again with no scene after a hang | Accepted |
| [117](0117_check_rpc_replies_in_test_steps.md) | 2026-12-29 | Test steps check RPC replies with the same comparisons as records | Accepted |
| [118](0118_resolve_material_inputs_per_instance.md) | 2026-12-29 | Pack authored material inputs and resolve each instance in the view | Accepted |
| [119](0119_pack_each_texture_form_as_an_independent_asset.md) | 2026-12-29 | Pack each texture form as an independent asset | Accepted |
| [120](0120_bound_active_asset_transfers_across_clients.md) | 2026-12-30 | Bound active asset transfers across clients | Superseded by 122 |
| [121](0121_deferred_metallic_shading_and_display.md) | 2026-12-30 | Shade metallic materials and apply PBR Neutral in the deferred lighting pass | Accepted |
| [122](0122_limit_transfer_shares_and_retry_changed_packs.md) | 2026-12-30 | Limit each client's share of active transfers and retry changed packs | Accepted |
| [123](0123_light_a_view_with_the_scenes_lights_only.md) | 2026-12-30 | Light a view with the scene's lights only; preview lighting is an explicit switch of the view (`render.lightingMode`) | Accepted |
| [124](0124_take_light_strength_from_usdlux.md) | 2026-12-30 | Take a light's strength from UsdLux, `inputs:normalize` and size included, and report the lights the engine can't draw | Accepted |
| [125](0125_sum_direct_lights_from_a_storage_buffer.md) | 2026-12-30 | Sum any number of direct lights from a growable storage buffer; the first shadowed sun by instance path has the cascades | Accepted |
| [126](0126_blend_presence_surfaces_into_the_g_buffer.md) | 2026-12-30 | Blend presence-mode surfaces into the G-buffer as decals | Accepted |

## By area

- **Build:** 11, 12, 13, 14, 15, 16, 17, 18, 32, 33, 40
- **RHI:** 2, 19, 20, 21, 25, 64, 100
- **Renderer:** 5, 7, 8, 22, 26, 27, 28, 29, 30, 41, 55, 56, 68, 78, 79, 118, 121, 123, 125, 126
- **Scene, USD and world:** 1, 3, 4, 6, 9, 52, 53, 54, 58, 66, 88, 98, 101, 102, 103, 104, 105, 106, 118, 124
- **Tools, RPC and assets:** 34, 35, 36, 37, 38, 39, 42, 43, 44, 45, 57, 89, 90, 91, 92, 93, 94, 95, 96, 97, 99, 107, 108, 109, 110, 111, 112, 114, 115, 116, 117, 119, 120, 122
- **Streaming, LOD and camera:** 49, 50, 51, 59, 60, 61, 65, 67, 69, 70, 71, 72, 73, 113
- **Observability, configuration and layering:** 10, 23, 24, 31, 46, 47, 48, 62, 63, 74, 75, 76, 78, 81, 82, 83, 84, 85

## Adding a record

A new architecture decision gets the next number and a file `NNNN_snake_case_title.md` here, plus a row in the log above. Copy the shape of an
existing record. When a decision replaces an earlier one, the new record says "Supersedes N" under its status, and the old record's status becomes
"Superseded by N" — the old record is otherwise left as it was. A plan that makes an architecture decision records it here when it lands.
