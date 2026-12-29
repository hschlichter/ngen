# 118. Pack authored material inputs and resolve each instance in the view

Date: 2026-12-29

## Status

Accepted

## Context

A USD material can supply many instances with different inputs. The old pack kept only colour and cutout data.
Sponza also connects grayscale RGB outputs to scalar roughness and metallic inputs.

[ADR 28](0028_bindless_sampler_array.md) fixes the array at 1024 combined image samplers.
[ADR 56](0056_cutout_buckets.md) separates opaque and cutout draws.

## Decision

The project chose separate packing and shading steps on 2026-11-22. The implementation uses these rules:

- Keep authored values and connections in the pack. Resolve the composed interface values in the view, where each mesh has its binding.
- Keep shader defaults separate so an absent value differs from an explicit zero.
- For a scalar input that reads RGB, select red and report the conversion. This preserves the grayscale maps in Sponza.
- Keep one UV stream per mesh. If a binding requests a different set, report both names and use the packed set.
- Keep the transform, scale and bias in the GPU material so instances can share images.
- Assign slots by image and both wrap modes. The mesh shader passes the material index to the fragment shader.

Rejected:

- Fixed fields for only colour and opacity lose the other surface inputs.
- A separate image for each tint duplicates image data.
- Strict rejection of RGB connections removes scalar maps from 24 Sponza materials.

## Consequences

The renderer can use new surface inputs without another network traversal. The view can inspect data that the renderer does not yet shade.
The material entry grows from 16 to 80 bytes.

One image can use several slots. A UV fallback can put a texture in the wrong position.
If colour and opacity transforms differ, both use the colour transform and the view logs a warning.

## Verification

- Source: [Preview Surface plan](../plan_preview_surface.md) and OpenUSD's `usdShaders/shaders/shaderDefs.usda`.
- `packMaterial` in `src/asset/pack/usd/usdpacker.cpp` records connections. `ViewScene::resolveMaterial` in `src/view/viewscene.cpp` applies interface values.
- `GpuScene::assignSlots` in `src/renderer/gpuscene.cpp` assigns the slots. `shaders/material.glsl` defines the GPU layout.
- `material_defaults`, `material_instances`, `material_uv_transform`, `material_wrap` and `material_slot_limit` check defaults, sharing, samples and recovery after overflow.

**Differs from plan.** Format 6 introduced the typed input list. Format 7 added the UV names.
The opacity scale and bias use the spare floats beside the two UV rows.
