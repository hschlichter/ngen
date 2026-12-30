# 125. Sum any number of direct lights from a storage buffer, with one shadow owner

Date: 2026-12-30

## Status

Accepted

## Context

[Deferred shading](0007_deferred_shading.md) shaded one directional light from the pass's uniform buffer. [The metallic model](0121_deferred_metallic_shading_and_display.md)
kept that. Scenes author several suns and points, and the shadow atlas holds the cascades of one light.

## Decision

Henrik locked these on 2026-12-30:

- The frame's direct lights go to `lighting.frag` in a storage buffer that grows (`BufferGrowth`, `Behind::GrowNow`), 32 bytes a light. The shader loops over all
  of them for every pixel and sums diffuse and specular apart.
- The shadow owner is the first distant light with shadows on, by instance path; one with a strength of zero is passed over. The shadow factor applies to its term alone.
- Indirect light is evaluated once, after the sum. Material occlusion applies to it only.

Rejected:

- An array in the uniform buffer: it needs a maximum, and a rule for the lights past it.
- The strongest sun as the shadow owner: shadows would jump between lights during an intensity edit.
- Placement order: freed prim indices are taken again, so a reload could change the owner.
- Tiled or clustered lists now: no scene has the lights to measure them with.

## Consequences

- No light is left out, and the list in a capture is the list in the `lights` record, by index.
- The cost grows with every light on every pixel. At 2560×1440 on an AMD Radeon 890M the pass takes 0.25 ms for one sun, 0.45 ms with 16 points and 1.0 ms with 64.
- Points and the other suns shine through walls. Shadows for them are a later step.

## Verification

- Sources: [plan_usd_lights.md](../plan_usd_lights.md), `src/renderer/README.md` ("Lights").
- Code: `src/renderer/directlights.cpp` (`DirectLights`, `gpuDirectLight`), `src/renderer/framelights.cpp` (`resolveLights`), `src/view/placement.cpp` (`collectLights`),
  `shaders/lighting.frag`.
- Tests: `lighting_multiple_suns`, `lighting_point`.
- Differs from plan: the LOD groups' table uploads through a staging buffer; the lights are written straight into a mapped buffer per frame context, being few.
