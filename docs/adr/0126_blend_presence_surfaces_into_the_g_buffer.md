# 126. Blend presence-mode surfaces into the G-buffer as decals

Date: 2026-12-30

## Status

Accepted

Amends [ADR 56](0056_cutout_buckets.md): four buckets per view become six, and a decal casts no shadow.

## Context

Dirt on a wall is a mesh with a soft mask, lying on another mesh. The renderer could only cut it out at a threshold, which gives hard patches at full
strength and mask-shaped shadows. [Deferred shading](0007_deferred_shading.md) shades one surface per pixel, so a blended surface has to be mixed
into it before lighting, or shaded apart and sorted.

UsdPreviewSurface's `opacityMode` tells two kinds of opacity apart. In `presence` the opacity fades the whole surface, reflections included. In
`transparent`, the default, the reflections stay at opacity 0, as on glass.

## Decision

Henrik locked these on 2026-12-30:

- A material with `opacityMode = "presence"` and no threshold is a decal. There is no engine attribute for it.
- `DecalPass` draws the decals after the last geometry pass and before lighting. It blends base colour, roughness, metalness and occlusion by the
  opacity. The surface behind keeps its normal, F0, instance and depth.
- Decals have two buckets of their own (single- and double-sided), which only `DecalPass` draws. They are in no shadow cascade.
- A pick takes the surface behind a decal.

Rejected:

- An `ngen:decal` attribute: other USD tools would not know it, and USD already says what is meant.
- Blending the lit colour in a forward pass: every light would be shaded twice where a decal lies.
- Alpha-to-coverage or dither: noise where the mask is soft, and the shadows stay.

## Consequences

- Soft masks look soft, and cost less than cut out: no `discard` in the geometry pass and no shadow draws.
- Decals work with every light the lighting pass has, and cost nothing there.
- A `presence` surface with nothing solid behind it can't be seen. Leaves and hair stay cutouts.
- Overlapping decals blend in draw order. Decals exactly level with another mesh can z-fight, as there is no depth bias.
- Glass still draws opaque.
- The culling passes keep 36 draw lists and their counters instead of 24.

## Verification

- Sources: [plan_decal_pass.md](../plan_decal_pass.md), `src/renderer/README.md` ("Decals"), `external/openusd/docs/spec_usdpreviewsurface.rst`
  (`opacityMode`).
- Code: `src/view/viewscene.cpp` (`isDecal`), `src/renderer/passes/decalpass.cpp` (`DecalPass`), `shaders/decal.frag`, `src/renderer/drawlists.h`
  (`decalBucket`), `shaders/instancecull.comp` (`bucketOf`, `planeNoShadow`).
- Tests: `material_decal`.
- Differs from plan: the packer's warning about translucent materials changed too, so USD files packed again once.
