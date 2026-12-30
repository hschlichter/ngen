# 121. Shade metallic materials and apply PBR Neutral in the deferred lighting pass

Date: 2026-12-30

## Status

Accepted

Amended by [ADR 125](0125_sum_direct_lights_from_a_storage_buffer.md): GGX is evaluated per direct light and summed; the lights' strength is [ADR 124](0124_take_light_strength_from_usdlux.md)'s.

## Context

[Deferred shading](0007_deferred_shading.md) separated geometry from lighting.
The [dome](0079_dome_light_sky_and_irradiance.md) supplied diffuse irradiance but no reflections.
The existing Lambert calculation could not show the roughness, metal colour or normal maps of [material instances](0118_resolve_material_inputs_per_instance.md).

## Decision

The project owner chose the metallic workflow and manual exposure for this release.

- The geometry pass stores roughness, metallic, occlusion and dielectric F0 in `gbuffer.material` (RGBA8 UNORM).
  It derives a tangent frame from position and UV derivatives. Degenerate UVs retain the vertex normal.
- The lighting pass uses GGX, correlated Smith visibility and Schlick Fresnel. It keeps the authored sun radiance and divides diffuse light by π.
  Material occlusion affects indirect light only. The shadow map already attenuates direct sunlight.
- The EXR packer filters seven reflection levels into a separate [texture form](0119_pack_each_texture_form_as_an_independent_asset.md).
  The shader samples a level by roughness and applies the Karis environment BRDF approximation.
- Manual exposure scales lit surfaces and sky radiance before Khronos PBR Neutral and FXAA. Diagnostic views and buffer previews bypass both display controls.
  The sRGB target encodes the output. The lighting shader encodes it only for UNORM display targets.

Rejected:

- Stored tangents would increase vertex bandwidth. Reconsider them if baked maps show seams.
- A separate display pass would need an HDR target. Reconsider it for bloom, automatic exposure or temporal AA.
- Scaling sunlight to match the old Lambert brightness would hide the change in light units. Keep the old path for comparison instead.

## Consequences

The extra attachment costs four bytes per pixel. The lighting pass can inspect each channel without another geometry pass.
The display image cannot supply unclipped radiance to later effects. Manual exposure stays constant when the camera moves.

## Verification

- [Shading plan](../plan_pbr_shading.md) and [renderer](../../src/renderer/README.md).
- `src/renderer/passes/geometrypass.cpp`, `shaders/surface.glsl`, `shaders/brdf.glsl` and `shaders/lighting.frag` implement the material and light calculations.
- `src/apps/packerexr.cpp` filters reflections. `shaders/tonemap.glsl` implements `pbrNeutral` and `displayColour`.
- `material_pbr_spheres`, `material_pbr_maps`, `lighting_pbr_dome` and `lighting_pbr_exposure` check GPU samples in the CLI and editor.
- Differences from the initial plan: the map fixture combines channel and normal checks. AgX, camera exposure and scene luminance measurement remain separate work.
