# PBR shading and tone mapping: UsdPreviewSurface's metallic workflow, normal maps, specular from the sun and the sky

**Status. Landed.** Decisions 1–6 locked 2026-11-22, each as recommended. Follows [plan_preview_surface.md](plan_preview_surface.md), which packs every input this plan shades.

## Current state

**Display.** Manual exposure and Khronos PBR Neutral now run in the lighting pass. GGX and Neutral are on by default.
The `lighting_pbr_exposure` test checks the sky, a white card, a tinted highlight, a buffer preview and the exposure view.

With tone mapping off, linear 0.18 gives byte 118 in both `sceneColor` and the backbuffer.
One stop gives byte 162. Neutral gives bytes 30, 105 and 252 at −2, 0 and +4 stops.

**Sky reflections.** The EXR rule packs `#specular` independently of the source image.
Seven levels preserve directional variation at roughness one. The last level measures 8 × 4 instead of 1 × 1.

The `lighting_pbr_dome` test checks a white dome, a quarter turn between coloured patches, half occlusion and removal of the dome.
The Lambert reference and metallic captures use the stored sRGB values of `sceneColor`.

Two independent packs of the patch produced identical bytes. Each reflection texture uses 699008 bytes before the header.
The Sponza wall card used the dome from `lighting_dome` and the same camera and sun as the map check.
The `render` record showed two RGB9E5 textures and four material textures. The `skyReflections` flag followed `render.sky.on`.

**Locked.** Apply material occlusion only to indirect light. Cascades already shadow the sun.

**Map verification.** The portable `material_pbr_maps` scene checks shared channels, regular and mirrored UVs, degenerate UVs and ambient light.
`material_failures` checks a missing normal map with an authored fallback.
`material_pbr_spheres` checks that the renderer releases the UNORM images after a scene change.

The Sponza wall check references `/root/mtl/arch_stone_wall_01_usd` on one card.
The camera faces negative Z from (0, 0, 10). The sun has intensity 3 and a Y rotation of 60 degrees.

With GGX on, both normal map settings use one sRGB image and three UNORM images.
The screenshot difference has a normalized RMS of 0.02356. This check covers the wall material, not the memory cost of the full scene.

**Direct light with constant inputs.** `render.specular` defaults to off until the texture and sky paths are ready.
The sphere test checks the material target, normals, direct diffuse and specular light, and both lit modes.
The USD packer now emits outward-facing sphere triangles.

Sponza uses the default camera and the default settings except for the comparison switch.
Both modes show 407 instances, 28 materials and 29 GPU textures.
The Lambert screenshot matches the previous baseline byte for byte.

At `/root/mtl/arch_stone_wall_01_usd`, GGX uses the constant IOR of 1.1.
The roughness and metallic maps still use the default scalar values.

### Integration checks

**PR 33 review.** The `material_pbr_faces` scene checks opaque and cutout back faces and a mapped normal at a grazing angle.
The mesh inside the variant uses the material's second UV set and a raw EXR. The failure and map scenes check fallback values and invalid interface inputs.

**Final checks.** The Frame Graph window showed the RGBA8 UNORM material target and its preview.
At zero stops with tone mapping and GGX off, the 2560 × 1440 `three_cubes` PNG matched the build from `323de3e` byte for byte.
Both files had SHA-256 `e132d3783d6e79518d45d50e965efc8f6f7edd079b359b6b2bb1143a8aa6e790`.

The picking and dome tests check both depth paths after a GPU capture. The roughness view gave the same value at −4 and +4 stops.
The map test failed when it expected two raw normal textures instead of one.

The final CLI run passed 42 tests with one known timeout in `broken_outside_reference`. All 263 checks passed across nine editor tests.

**Sponza.** The default camera was at (51.55966, −52.16271, 34.38586), yaw −135°, pitch −20°.
GGX, normal maps and Neutral were on at zero stops. The 2560 × 1440 headless run took 19.58 seconds with a warm cache.
The GPU pools grew during loading. Vulkan validation reported no errors.

The renderer drew 407 instances with 25 sRGB and 71 UNORM textures at 4096 × 4096, plus three single pixels.
The PNG SHA-256 was `6d4309e12aefda1e77f38a5d732a705aed56e30eeb92f66640a52d52f6bbf201`.
The default camera shows the exterior.

The final `render` record showed 25 colour, 48 raw, 23 raw normal and three generated textures. The screenshot matched the baseline byte for byte.

For `arch_stone_wall_01_usd`, the material record showed sRGB base colour, raw roughness and metallic, and a raw normal map.
The last roughness mip was 178. On the wall card, the full albedo and instance captures matched byte for byte with normal maps off and on.
The normal captures differed.

**Storm.** The sphere comparison used `/Cameras/Front`, a 45° vertical field of view and 16:9 aspect ratio.
Storm used a temporary camera override and no camera light. The ngen run used zero ambient light and no tone mapping.

The sphere fixture sets `inputs:normalize = 1` on the sun. Without this setting, Storm scales intensity by the solid angle and the image is black.
Storm matched its earlier image with the light override pixel for pixel. The ngen image did not change.

Both renderers showed wider highlights as roughness increased and tinted metal reflections.
This comparison checks the highlight shape, not identical light calibration.

### Texture cache measurement

The release packer processed the 96 distinct images from the Sponza material record in sequence.
Each run used an empty output directory. The operating system could cache the source files.

| Outputs per image | Payload with headers | Elapsed | CPU | Peak RSS per process |
|---|---:|---:|---:|---:|
| Colour | 8 GiB | 21.8 s | 38.4 s | 243 MiB |
| Colour, raw and normal | 24 GiB | 30.0 s | 73.4 s | 307 MiB |
| Requested form only | 8 GiB | 25.8 s | 43.3 s | 307 MiB |

The per-form run used the 96 distinct texture IDs from Sponza's material record: 25 colour, 48 raw and 23 normal.
The view used 28 sRGB textures and one UNORM texture. That measurement preceded the map implementation.

All 96 colour packs matched the baseline byte for byte. All three forms had identical level zero data.
The 96 images use 6 GiB per copy of level zero.

The wall roughness map had a mean of 177.555. Rounding ties upward at each level gave 179 at the last level.
Rounding raw RGB ties to the even byte gave 178. The wall normal map ended at (128, 128, 255, 255).

**Locked.** Use one pack job per requested form. The three-chain prototype tripled storage and nearly doubled CPU time.
Keep the existing job for all outputs of a USD layer.

The `materials` record, `view.material.get` and Assets show the selected form as `textureId`.
The view requests raw colour and mask textures by this ID. The GPU samples their stored values without an sRGB conversion.

### Before implementation

- **Shading is Lambert.** `shaders/lighting.frag` shades albedo × (the sun's radiance × N·L × shadow + the sky's irradiance ÷ π), or the
  hemisphere ambient without a sky. There is no specular term anywhere. The sun is the first shadow-casting `DistantLight`, its radiance
  colour × intensity × 2^exposure (`src/renderer/renderworld.h:154`). The sky is a lat-long RGB9E5 image with 9 SH coefficients of irradiance,
  computed when it is packed (`src/renderer/README.md`, "The sky").
- **The G-buffer** (`src/renderer/passes/geometrypass.cpp`): albedo RGBA8 UNORM (alpha: the sampled mip level, for the mip view), normal
  RGBA16F (the vertex normal; alpha: the LOD tag), instance R32_UINT, depth. There is no roughness, metallic or occlusion.
- **Textures are all RGBA8 sRGB**, their mips averaged in linear colour (`src/asset/README.md`, `ngen-packer-texture`). A `raw` cutout mask is
  re-encoded in the shader to undo the decode (`src/renderer/README.md`, "Cutout materials"). The roadmap holds "Linear (non-colour) textures"
  with the trigger "first normal/roughness map" ([roadmap.md](roadmap.md), "Assets and packing").
- **No tone mapping.** The lit image (`sceneColor`, float) goes through FXAA (`AAPass`, RGBA16F) and is clamped when blitted to the backbuffer.
  The offscreen swapchain already uses `B8G8R8A8_SRGB` (`src/rhi/vulkan/rhiswapchainoffscreenvulkan.h:38`). Windows prefer sRGB
  (`rhiswapchainvulkan.cpp:53`). Neither path needs a second encode.

- **Integration scene.** Use `assets/main_sponza/NewSponza_Main_USD_Zup_003.usda` for both packing and shading.
  All 28 materials use the metallic workflow. Of these, 24 connect roughness, metallic, and normal maps.

  One material has white emission (line 11182). Sponza uses constant occlusion, so the small RGB fixture below tests the occlusion channel.


**Entry condition.** First complete [the material pack plan](plan_preview_surface.md). `materials` must show each resolved input and its source
before lighting changes. Keep the deferred pass split from [ADR 7](adr/0007_deferred_shading.md).


## Scope

In:
- UsdPreviewSurface's metallic workflow: base colour, metallic, roughness, `ior` (F0 for dielectrics), normal maps, occlusion.
- The BRDF: Lambert diffuse plus GGX specular (Trowbridge-Reitz distribution, height-correlated Smith visibility, Schlick Fresnel), as the
  UsdPreviewSurface specification describes it.
- Specular from the sun, shadowed by the cascades, and from the sky through a prefiltered image.
- Raw (linear) textures as their own packed form: linear mips, uploaded UNORM, with normal maps renormalised per mip.
- Tone mapping and exposure, and output to sRGB whatever the backbuffer's format.
- Debug views, cvars, records and a Render Debug section for all of the above (Visibility).

Out:
- The specular workflow (`useSpecularWorkflow = 1`). Reported per material and shaded as metallic 0 (Deferred).
- `emissiveColor`, `clearcoat`, `clearcoatRoughness`, `displacement`. Packed, not shaded, as before (Deferred).
- Point, spot and area lights ([plan_usd_lights.md](plan_usd_lights.md)). The BRDF here is the one they will use.
- Automatic exposure, bloom, temporal AA. Each is Deferred with its trigger.
- Screen-space or ray-traced reflections and ambient occlusion.
- BC5/BC7 compression. Raw textures make BC5 possible later, but it stays on the roadmap.

## Decisions

### Sun calibration

**Locked.** Use `baseColor / π` for direct Lambert diffuse in PBR mode. Keep the authored sun radiance unchanged.
With `render.specular` off, keep the old diffuse scale for comparisons.

### 1. The G-buffer

- **A. One RGBA8 target more, `gbuffer.material`: roughness, metallic, occlusion, and dielectric F0** (chosen). The albedo target and the
  normal target keep their layout. The normal target holds the mapped normal instead of the vertex normal. It adds 4 bytes per pixel, written by
  the opaque and cutout geometry pipelines.
- **B. Pack it into the existing targets**: roughness and metallic into the albedo alpha and the normal's spare precision. No new target, but
  the mip view and the LOD tag lose their channels, and the debug views get harder to read.
- **C. Octahedral normals in RG16** and the material in BA16, replacing the normal target. Compact, but the normal's encoding changes for every
  reader at once.

**Locked: A** (2026-11-22). Bandwidth on this APU is the cost to watch, and the counters show it.

### 2. The tangent frame for normal maps

- **A. Derived per pixel from screen-space derivatives** (chosen): a cotangent frame from the position and UV derivatives in
  `gbuffer.frag`. The vertex format (44 bytes) and the meshlets stay as they are, and cluster LOD's simplification needs no tangent attribute.
  It can differ from a baking tool's frame on baked maps.
- **B. MikkTSpace tangents at pack time** (vendored `mikktspace.c`), a `vec4` per vertex: 60-byte vertices, exact for maps baked against the
  mesh. It costs 36% more vertex memory, and every tool that welds or simplifies must carry the tangent.

**Locked: A** (2026-11-22). Check the derived frame on Sponza and the mirrored UV fixture. Revisit B if a baked normal map shows seams.


### 3. Raw textures

- **A. A raw form of a texture as its own packed asset** (chosen): the same file requested as `<file>#raw`. The texture packer averages
  its mips in stored values, renormalises them when the material names it as a normal map, and marks it UNORM. The view requests the form each
  material input needs, from `sourceColorSpace`. A file used both ways is packed twice.
- **B. One pack, uploaded UNORM when raw.** Its mips were averaged as colour, which bends normals and roughness in the distance.
- **C. sRGB everywhere, decoded in the shader**, as the cutout mask does today. 8-bit sRGB loses precision in low values, which is where
  roughness and normal components live.

**Locked: A** (2026-11-22). It is the roadmap's "the request must carry intent", with an id form instead of a rule.

### 4. Specular from the sky

- **A. Prefiltered when the dome is packed** (chosen). `ngen-packer-exr` writes a second texture, the lat-long prefiltered for GGX at
  roughness levels, one per mip (base 512×256, RGB9E5), beside the image and its SH. The BRDF's scale and bias come from an analytic
  approximation (Karis's), so there is no lookup texture. It is deterministic and follows how the SH is made today.
- **B. Prefiltered on the GPU when the dome arrives**: no packer change, but a compute pass and its timing at load.
- **C. Specular from the SH**: no new data, but it is only right for very rough surfaces.

**Locked: A** (2026-11-22).

### 5. Tone mapping: operator and place

The operator:
- **A. Khronos PBR Neutral** (chosen): base colours below about 0.8 pass almost unchanged, and highlights roll off to white. Screenshots
  of today's scenes change little outside the clipped areas. Material colours stay comparable with Storm, which applies no tone mapping by
  default.
- **B. AgX**: a filmic look, desaturating bright colours. It changes every screenshot more.
- **C. ACES (fitted)**: well known, with strong contrast and hue shifts.

The cvar offers Neutral and `none`. Use `none` for comparison with Storm.

The place:
- **A. At the end of the lit path in `lighting.frag`** (chosen). The debug views and overlays that the lighting pass draws are left
  untouched, FXAA gets display-referred input as it expects, and no pass is added. `sceneColor` stops holding HDR values.
- **B. A pass of its own between lighting and AA.** `sceneColor` stays HDR for later effects (bloom, automatic exposure, temporal AA), but the
  debug views written into `sceneColor` would need to bypass it.

**Locked: A for both** (2026-11-22), with "move to a pass of its own" as the trigger-bound follow-up when the first HDR effect arrives.

### 6. Exposure

- **A. A manual exposure in stops**, `render.exposure`, 0 by default (chosen). Camera exposure is a separate follow-up.
- **B. Automatic exposure** from a luminance histogram. Deferred: it needs an HDR buffer (decision 5, B) and decides nothing that a manual value
  can't while the scenes are lit by one sun.

**Locked: A** (2026-11-22).

## Steps

The numbers below group the work by component. Use this delivery order:

1. **Direct light.** Implement the constant inputs from steps 2 and 3 and the sun from step 5. Compare a dielectric with a metal under the same sun.
   Check F0 and roughness through `capture.request`. Leave the old Lambert path available for comparison.

2. **Texture inputs.** Complete steps 1 to 3. Check raw data, normal direction, masks, and texture release after a scene change.

3. **Sky light.** Complete steps 4 and 5. Check reflected direction, roughness levels, and the fallback without a dome.

4. **Display.** Complete steps 6 and 7. Check exposure, tone mapping, debug views, and both test hosts.

### Implementation by component

1. **Raw textures** (`src/apps/packertexture.cpp`, `src/asset/pack/mipchain.h`, `pack.cpp`). The id form `<file>#raw` selects averaging in
   stored values and a UNORM flag in the packed texture. `#raw-normal` also renormalises each mip. `ViewScene::resolveMaterial` requests the
   form from each input's `sourceColorSpace` and its use. `auto` follows USD's rule: an 8-bit image is sRGB. A data input (normal, roughness,
   metallic, occlusion) that resolves to sRGB gets a diagnostic. Sponza marks 73 texture nodes as `raw`. `GpuScene` creates the texture as `R8G8B8A8_UNORM` when flagged. The cutout's re-encode
   (`cutout.glsl`) goes, as the mask arrives raw.

   Add UNORM to `PackedTextureFormat` and its reader, `TextureFormat` in `src/scene/material.h`, the view decoder, and `GpuScene`.
   Change the texture and EXR rule versions in `pack.cpp` when each output changes. Test the same source as colour and data in one scene.

   The texture rule declares the independent forms `raw` and `raw-normal`. Each form uses the same source path and a separate cache entry.

   Use `#raw-normal` for conventional unsigned XYZ maps. Average signed vectors, normalize, and encode again. Use +Z for a zero vector.

   Apply the authored scale and bias once at sampling. For other encodings use `#raw` and report the mip limitation.


2. **Materials on the GPU** (`src/renderer/gpuscene.h`). `GpuMaterial` gains the normal, roughness, metallic and occlusion textures and
   their channels, scale and bias, the constants, and the dielectric F0 from `ior`:

   ```cpp
   struct GpuMaterialPbr {
       uint32_t normalTexture = 0;
       uint32_t roughnessTexture = 0;
       uint32_t metallicTexture = 0;
       uint32_t occlusionTexture = 0;
       uint32_t channels = 0;        // 2 bits each: roughness, metallic, occlusion
       float roughness = 0.5f;       // the constants, used when there is no texture
       float metallic = 0.0f;
       float occlusion = 1.0f;
       float normalScale = 1.0f;     // the normal map's xy scale after its bias
       float f0 = 0.04f;             // ((ior - 1) / (ior + 1))^2
       float pad0 = 0.0f;
       float pad1 = 0.0f;
   };
   ```

   Extend this sketch with per-input scale and bias. Sponza authors both on `arch_stone_wall_01_Normal` (lines 9267–9270).

   Use the first active transform even without a colour map. Report different transforms as in [the material pack plan](plan_preview_surface.md).

   Use one list of texture dependencies throughout `src/view/placement.cpp:766–801,1801` and `src/renderer/gpuscene.cpp:582–598`.
   Use it for requests, retention, release, upload notifications, and material updates. Deduplicate identical handles within a material.

   A pending map uses the resolved scalar or neutral normal, not a white normal. A failed map uses the authored fallback and reports the asset id.
   Keep the same slot for one packed texture with several channel selections and identical sampling state.


3. **The geometry pass** (`geometrypass.cpp`, `gbuffer.frag`, `gbuffercutout.frag`). The `gbuffer.material` target (RGBA8 UNORM) is added. The
   fragment shaders sample the PBR inputs, build the cotangent frame, and write the mapped normal and the material.

   Use location 3 for the new target. Keep the instance id at location 2 for picking. Store roughness, metallic, occlusion, and dielectric F0
   in RGBA so the lighting pass can read all four. Bind this target at 8 in `lightingpass.cpp` and `lighting.frag`.

   Update attachment formats, clears, graph reads, and both geometry phases. The late phase must load the first phase's results.
   At 2560 × 1440 the target adds 14.06 MiB per image before alignment. Compare GPU time and memory at the same camera.

   Pass world position and a flat material index from `shaders/gbuffer.mesh`. Compute derivatives before discard or divergent branches.
   Account for the mesh pack's V flip and mirrored UVs. Fall back to the vertex normal for a degenerate frame.


4. **The prefiltered sky** (`src/apps/packerexr.cpp`, `packedtexture.h`). The packer writes `<file>#specular` on request with the GGX-prefiltered mips,
   importance-sampled from the image. `RenderWorld::environment` names it. The lighting pass binds it at binding 9.

   Keep the original dome for the background and SH. Use the same pole axis, rotation, and radiance for the reflection.
   Sample level `roughness * (levelCount - 1)` with a matching bake schedule. Bind a valid fallback until the image arrives.


5. **The BRDF** (`lighting.frag`, a new `brdf.glsl`):
   - the sun: (diffuse × (1 − F) × (1 − metallic) + GGX specular) × radiance × N·L × shadow, with roughness clamped from below by the sun's
     angular size (`DistantLight` `angle`);
   - the sky: diffuse from the SH as today, and specular from the prefiltered image at the reflected direction and roughness, times the
     analytic environment BRDF;
   - occlusion multiplies both sky terms, not the sun's;
   - without a sky, the hemisphere ambient lights the diffuse only.

   Use the render camera for the view vector, not the camera that fits the cascades. Use `alpha = roughness²` for GGX with a positive floor
   for finite highlights. Use `F0 = mix(dielectricF0, baseColor, metallic)` and `baseColor / π` for Lambert diffuse.

   Check the sun's calibration separately. The current direct term omits `1 / π` (`lighting.frag:286–289`). Do not hide a change in light units
   with an exposure adjustment. Keep `render.specular off` as the original Lambert comparison.


6. **Tone mapping and output** (`lighting.frag`, `blitpass.cpp`). Apply exposure and then the operator to lit surfaces and the sky before FXAA.
   Bypass both for diagnostic views. Keep the hardware encode on sRGB targets.

   `BlitToBackbuffer` uses a transfer blit, not a fragment shader. Only a UNORM display fallback needs an explicit conversion path.
   Verify one encode with a linear grey patch. Do not change the standard headless or hosted path.


7. **Documentation.** `src/renderer/README.md` (G-buffer, "The sky", a "Shading" section with the BRDF and its references, tone mapping),
   `src/asset/README.md` (raw textures, the specular sky). `GLOSSARY.md`: *raw texture*, *exposure*, *tone mapping*, *prefiltered sky*. The
   roadmap items for HDR lighting and linear textures move to Landed with this work. Record the shading, raw texture, and tone mapping decisions
   in an ADR when the change lands.

## Visibility

- **Cvars** (with the `cvar` console command and `cvar.set`): `render.exposure` (stops), `render.tonemap` (`neutral`, `none`),
  `render.specular` (on, off: Lambert as before, for comparison), `render.normalmaps` (on, off).
- **Debug views** (`view` console command, the Render Debug window): roughness, metallic, occlusion, mapped normal against vertex normal, diffuse
  only, specular only, and exposure in false colour (pre-tone-map luminance in stops, so over- and under-exposure show).
- **Records.** `render` gains the operator, the exposure and its source (cvar or camera), and per texture its form (colour, raw, raw normal).
  `environment` gains the prefiltered sky's asset, size and levels. `cvars` holds the settings. `materials` shows the resolved values and the texture form for each input.
- **Windows.** Render Debug shows the grey response at the current exposure. The material view ([plan_preview_surface.md](plan_preview_surface.md)) flips the
  inputs this plan shades from "packed, not shaded" to shaded. The texture inspector shows a raw texture's values unconverted.
- **Where it sits in the flow**, in the README and the Render Debug section: material inputs in the geometry pass, the BRDF and tone mapping in
  the lighting pass, the sRGB encode in the blit.

## Verification

**Automated checks ship with each step.** Complete [RPC result checks](plan_test_call_results.md) before the first shading change.
Use `expect.json` to check the resolved material, then `capture.request` with `pass: "+"` to check the actual GPU values.
A screenshot alone cannot pass a numeric check.

| Delivery | Scene under `assets/tests/` | Automatic checks |
|---|---|---|
| Direct light | `material_pbr_spheres` | Material channels, F0, centre and off-centre highlights, no diffuse light on a metal |
| Maps | `material_pbr_unsupported`, `material_base_colour` | Normal decode, roughness, raw and sRGB formats, explicit status of emission |
| Channel selection | `material_pbr_maps` | Distinct RGB channels from one image, scale and bias, and one shared raw slot |
| Normal mapping | `material_pbr_maps` | Neutral, tilted, mirrored, and degenerate UV cases with normal maps on and off |
| Asset failure | `material_failures` | Missing normal map, authored fallback, exact warning count, and no effect on a neighbouring material |
| Sky | `lighting_pbr_dome` | White reference, rotated bright patch, roughness levels, indirect occlusion, and no dome |
| Display | `lighting_pbr_exposure` | Zero and one stop, Neutral curve samples, and unchanged diagnostic colours |

Use small independent assets, fixed cameras, and pixel coordinates away from triangle edges. Check each sample against an independent value or range,
not another call or an image from the renderer under test. Restore changed settings and selections.

Run the new scenes alone and in the full suite with `./ngen-cli test --validation`. Run them through `tests.run` in the editor too.
For each delivery, change one expected value to prove the test fails, then restore it.

Sponza is the integration check for each delivery. Keep its local files out of the portable suite. Record the camera, settings, and material paths
with the integration results.

1. **Direct light.** Add `assets/tests/material_pbr_spheres/{scene.usda,expect.json}` with a fixed camera, a sun, and a grid of spheres.
   Use metallic 0 and 1, roughness 0.1, 0.5, and 1, and IOR 1.5. Check the `materials` record and `gbuffer.material` at each centre.
   Each channel must match `(roughness, metallic, 1, 0.04)` within `1/255`.

   With the sun behind the camera and no ambient, check that the smooth sphere has a brighter centre and a narrower highlight.
   A coloured metal must tint its reflection. Its diffuse-only sample must be zero within `1/255`.

2. **Sky light.** Under a white dome of unit radiance, disable the sun and tone mapping and set exposure to zero.
   Capture `sceneColor` before AA. Compare a white diffuse reference against `E / π = 1` within 2% in the Lambert path.

   Check the metallic samples against independent reference values for the chosen environment BRDF, within 0.02 per channel.
   Do not expect every rough metal to return 1. Single-scattering GGX loses energy at high roughness.

   Add a directional dome check with a bright patch. Rotate the dome by 90 degrees and check the new reflection direction.
   A constant dome cannot expose an incorrect reflection direction.

3. **Against Storm.** Compare `usdrecord` of `material_pbr_spheres/scene.usda` with an ngen screenshot at the same camera with tone mapping off.
   Highlight sizes must follow roughness. Metals must tint the reflection.
4. **Sponza.** Inspect `assets/main_sponza/textures/arch_stone_wall_01_Roughness.png#raw` with `ngen-packdump`. Expect UNORM and a final mip
   within one byte of the average stored value.

   Check `arch_stone_wall_01_usd` in `materials`. Roughness and metallic must use `#raw`, normal must use `#raw-normal`, and base colour must use sRGB.
   Verify the GPU formats through `render`.

   Capture the same wall from a fixed camera with normal maps on and off. The mapped normal must change on textured relief.
   Albedo and instance IDs must stay the same. Restore the settings afterward.

5. **Display.** With tone mapping off, one exposure stop must double an unclipped `sceneColor` value within 1%.
   Check the Neutral curve against reference samples. Linear 0.18 must give an sRGB byte of 118 ± 1 in headless and hosted captures.
   Exposure must not change the roughness view.

6. **Maps.** Update `material_pbr_unsupported` to author `raw` on both data textures. Give the normal texture RGB scale 2 and bias −1.
   Check the resolved state and texture formats in `expect.json`. A neutral map must preserve the geometric normal within 0.01.

   Use a tilted normal to check the sign of the V axis. A degenerate UV triangle must produce a finite normal.
   Test a single RGB texture with distinct occlusion, roughness, and metallic values. Expect one raw image and three correct channel values.

7. **Regressions.** Remove the `known` marker in `material_base_colour` only after its UNORM check passes. Run the full suite with validation.
   Check `material_cutout`, `picking_instances`, and `lighting_dome` with both depth paths. Check the Frame Graph window for the new target.

   Compare `three_cubes` with the old Lambert path at zero exposure and no tone mapping. Sponza needs a new baseline because raw masks and
   normal maps change samples. Record timings and texture counts separately from the image checks.

## Deferred / follow-ups

- Defer AgX until a scene needs a filmic comparison. Measure the scene luminance range when automatic exposure needs a histogram.

- **Camera exposure.** Manual exposure stays in effect after camera selection and movement.
  Add camera exposure when `status` can identify the camera that controls it.

- **Emission.** Keep emission separate from sky reflections. HDR emission needs another input to the deferred lighting pass.

- **A tone-mapping pass of its own** (decision 5, B). Trigger: bloom, automatic exposure or temporal AA.
- **Automatic exposure** (decision 6, B). Trigger: a scene that goes between interior and exterior light.
- **MikkTSpace tangents** (decision 2, B). Trigger: a baked normal map that shows seams with the derived frame.
- **The specular workflow.** Trigger: a scene that authors `useSpecularWorkflow = 1`.
- **Clearcoat.** Trigger: a scene that authors a non-zero `clearcoat`.
- **Specular occlusion from the depth** (screen-space). Trigger: interiors whose corners shine with sky light.
