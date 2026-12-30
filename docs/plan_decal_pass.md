# Decal pass: blended surface detail in the G-buffer

**Status. Landed.** Decision: [ADR 126](adr/0126_blend_presence_surfaces_into_the_g_buffer.md). What differs from the steps is under "As built".

## Current state

- Sponza's dirt is a soft mask, but its USD authors `opacityThreshold = 0.1`, so ngen cuts it out: 57% coverage at full strength, with hard edges.
- Intel's glTF of the same scene blends the mask at 0.35, about 12% on average. ngen has no blended path ([ADR 56](adr/0056_cutout_buckets.md)), and
  cutouts also cast mask-shaped shadows onto the wall they lie on.
- A material pack holds one file's `def Material`. An override on its shader from another layer has no effect, so `sponza_lit` needs its own material.

## Scope

**In**

- Mesh decals that blend their surface into the one behind them, before lighting.
- One test scene, and Sponza's dirt.

**Out**

- Glass and other sorted transparency, projected decal boxes, blending normals, decals on top of glass.

### Decisions

**Locked 2026-12-30: the marker is USD's own.** A UsdPreviewSurface with `opacityMode = "presence"` and `opacityThreshold = 0` is a decal. USD has no
"decal" as such, but defines `presence` as opacity fading the whole surface. Glass is the default mode, `transparent`, so the two can't be confused.
Rejected: an `ngen:decal` attribute, which only this engine would read.

**Accepted with it.** Every `presence` surface is a decal: it needs a solid surface behind it and vanishes against the sky. Soft leaves or hair in this
mode would look wrong; they stay cutouts, or wait for a sorted pass.

**Locked 2026-12-30: colour, roughness, metalness and occlusion are blended**, since `presence` fades the whole surface and the RHI's one blend state
allows it. The wall keeps its normal and its F0.

**Locked 2026-12-30: a click goes through a decal to the wall.** Decals stay selectable in the World window.

**Locked 2026-12-30: decals cast no shadow.**

## Steps

1. **Read the mode.** `MaterialDesc::decal` (`src/scene/material.h`), set in `viewscene.cpp` for `presence` with threshold 0; the opacity is read for decals
   too. `transparent` surfaces stay solid with a packer warning.
2. **Sort them apart.** `DrawLists::bucketCount` 4 → 6 with single- and double-sided decal buckets, in `instancecull.comp` and `meshlet.glsl` too. Decals are in
   no cascade list; `DepthPrepass`, `GeometryPass`, `ShadowPass` and `DebugViewPass` draw the four solid buckets.
3. **Draw them.** `src/renderer/passes/decalpass.{h,cpp}` and `shaders/decal.frag`, after the last geometry pass and before lighting, both occlusion phases.
   Depth test `GreaterOrEqual`, no depth write. It blends the RGB of `gbuffer.albedo` and `gbuffer.material` and keeps their alphas (the mip level and F0).
   In a fading LOD group a decal's opacity is scaled by the fade's share.
4. **Fix Sponza.** `assets/sponza_lit/scene.usda` gets `/root/mtl/DirtDecal` with the same textures, opacity scale 0.35, `presence` and threshold 0, bound to
   the three `decals_*` meshes. The original files stay untouched.
5. **Document.** The renderer, asset and view READMEs, `GLOSSARY.md`, the ADR, the roadmap and the diagrams.

## Visibility

- `render.decals` (`cvar render.decals on|off`), and the Decals checkbox in Render Debug, to compare with and without. No new RPC method: `cvar.set` covers it.
- The `render` record's `scene.decalMaterials` and `scene.decalInstances`, also in Render Debug's Scene lines. The `culling` record's draw lists
  `camera.*.decal` and `camera.late.*.decal`. `view.material.get` and Assets show `opacityMode` and `opacity` as shaded in a decal.
- The GPU Scene window counts decals per cascade under their own cull reason ("casts no shadow") and names the flag. `DecalPass` is in the Frame Graph
  window, the capture tool and the profiler; the frame debugger lists its draws.

## Verification

- `assets/tests/material_decal` (108 checks): decals at opacity 0, 0.25 and 1, one by a scaled mask and three groups inside an LOD blend band give the exact mix of
  base colour, roughness, metalness and occlusion in the G-buffer, with the wall's normal and F0. A floating decal leaves the wall lit where a solid square
  leaves a shadow. A pick returns the wall. The same material in the `transparent` mode isn't a decal.
- The test's image is pixel-identical with `render.prepass` on and with `render.culling.occlusion` off.
- The full suite passes with `--validation`. The 70 screenshots of the tests that were there before are pixel-identical to those of the build before.
- Sponza from its six cameras, day and night, beside Intel's renders: soft stains, no hard patches. Still frames are pixel-identical (no flicker from
  the overlapping decals); the decals change 21.7% of camera 3's pixels, where the cutouts changed 20.4%.
- GPU times below.

At 2560×1440 on an AMD Radeon 890M, release, medians of 7 samples, in ms:

| Camera | `DecalPass` | `GeometryPass`, cutout → decal | `ShadowPass`, cutout → decal | GPU frame, cutout → decal |
|---|---|---|---|---|
| `PhysCamera001` | 0.74 | 7.00 → 5.98 | 3.14 → 3.05 | 15.95 → 15.64 |
| `PhysCamera003` | 0.47 | 6.30 → 5.75 | 2.89 → 2.76 | 15.72 → 14.85 |
| `PhysCamera005` | 0.48 | 5.73 → 5.03 | 3.64 → 2.65 | 15.07 → 14.08 |

## As built

- The packer's code changed after all: its warning "The engine draws translucent materials as opaque" is no longer given for `presence`. The cache key
  includes the packer, so every USD file packs again once; the packs' format and the rule's version are unchanged.
- The pass is in the frame only while the scene has a decal, so other scenes pay nothing for it.
- A decal in a cascade has a cull code of its own (`B`), as the culling tools would otherwise show it as culled for no reason.
- A decal whose textures are still uploading doesn't show, where a cutout draws opaque.
- A fourth surface uses Sponza's dirt material: one face of `master_material`, Intel's swatch mesh. Nothing lies behind it, so it keeps the cutout.

### After review

- **Fades dither.** Step 3 scaled a decal's opacity by the fade's share. With the decal in both levels, the wall came through halfway: 25% of it at
  opacity 1. Now each pixel keeps one level's decal, as solid surfaces do.
- **Every decal in the frustum is in the first phase's draw lists.** In the late ones, two overlapping decals blended in the other order for the frame in
  which one came into view.
- **A decal waits for all its textures**, the roughness, metalness and occlusion ones too, and for its mask's slot when the texture array is full.
- **The normal map isn't loaded**, and `view.material.get` shows a decal's `normal` and `ior` as packed, not shaded.
- **The counts.** A cascade counts decals neither drawn nor culled. With `render.decals` off the camera's drawn instances leave them out.

## Deferred / follow-ups

- **Blending normals.** Trigger: a decal that is raised or cracked.
- **A depth bias.** Trigger: a scene whose decals lie exactly level with the surface and flicker.
- **Projected decals.** Trigger: bullet holes or footprints made at runtime.
- **A sorted pass for glass and smoke.** Trigger: on the [roadmap](roadmap.md).
- **An order for overlapping decals.** They blend in draw order, which nothing in the scene controls. Trigger: overlapping decals of different materials.
