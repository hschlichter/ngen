# PBR shading and tone mapping: UsdPreviewSurface's metallic workflow, normal maps, specular from the sun and the sky

**Status. Draft.** Decisions 1–6 locked 2026-11-22, each as recommended. Follows [plan_preview_surface.md](plan_preview_surface.md), which packs every input this plan shades.

## Current state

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
  The sun's surroundings clip ([plan_sky.md](plan_sky.md), Out). The backbuffer is sRGB in a window and UNORM headless, so headless screenshots
  are darker than the window ([roadmap.md](roadmap.md), "Swapchain format").
- **What scenes author.** Sponza's 28 materials use the metallic workflow (`useSpecularWorkflow = 0`) with roughness, metallic and normal maps.
  Its emissive and clearcoat are 0. Caldera's generated library has colour, normal, roughness and occlusion maps per class. The streaming test
  world authors normal, roughness and metallic ([test_streaming_world.md](test_streaming_world.md) 9.7). After
  [plan_preview_surface.md](plan_preview_surface.md), every one of these is in the material packs, marked "packed, not shaded".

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

### 1. The G-buffer

- **A. One RGBA8 target more, `gbuffer.material`: roughness, metallic, occlusion, and a spare** (chosen). The albedo target and the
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

**Locked: A** (2026-11-22). The maps in the three scenes are tiling material maps, not baked against a mesh. B is Deferred, with seams on a baked map as its
trigger.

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

All three are a few lines of shader. The cvar offers A, B and `none`, so a comparison with Storm can turn it off.

The place:
- **A. At the end of the lit path in `lighting.frag`** (chosen). The debug views and overlays that the lighting pass draws are left
  untouched, FXAA gets display-referred input as it expects, and no pass is added. `sceneColor` stops holding HDR values.
- **B. A pass of its own between lighting and AA.** `sceneColor` stays HDR for later effects (bloom, automatic exposure, temporal AA), but the
  debug views written into `sceneColor` would need to bypass it.

**Locked: A for both** (2026-11-22), with "move to a pass of its own" as the trigger-bound follow-up when the first HDR effect arrives.

### 6. Exposure

- **A. A manual exposure in stops**, `render.exposure`, 0 by default (chosen). It is the camera's authored `exposure`
  (`UsdGeomCamera`) when the view renders through a scene camera that authors one.
- **B. Automatic exposure** from a luminance histogram. Deferred: it needs an HDR buffer (decision 5, B) and decides nothing that a manual value
  can't while the scenes are lit by one sun.

**Locked: A** (2026-11-22).

## Steps

1. **Raw textures** (`src/apps/packertexture.cpp`, `src/asset/pack/mipchain.h`, `pack.cpp`). The id form `<file>#raw` selects averaging in
   stored values and a UNORM flag in the packed texture. `#raw-normal` also renormalises each mip. `ViewScene::resolveMaterial` requests the
   form from each input's `sourceColorSpace` and its use. `auto` follows USD's rule: an 8-bit image is sRGB. A data input (normal, roughness,
   metallic, occlusion) that resolves to sRGB is shaded as authored and warned about. Sponza authors its 73 data maps `raw` and leaves its base
   colours `auto`, so it shows no warning. `GpuScene` creates the texture as `R8G8B8A8_UNORM` when flagged. The cutout's re-encode
   (`cutout.glsl`) goes, as the mask arrives raw.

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

   It shares the colour texture's UV transform (the case in all three scenes). An input with its own transform is reported (Deferred in
   [plan_preview_surface.md](plan_preview_surface.md)).

3. **The geometry pass** (`geometrypass.cpp`, `gbuffer.frag`, `gbuffercutout.frag`). The `gbuffer.material` target (RGBA8 UNORM) is added. The
   fragment shaders sample the PBR inputs, build the cotangent frame, and write the mapped normal and the material.

4. **The prefiltered sky** (`src/apps/packerexr.cpp`, `packedtexture.h`). The packer writes `<file>#specular`, the GGX-prefiltered mips,
   importance-sampled from the image. `RenderWorld::environment` names it. The lighting pass binds it at binding 8.

5. **The BRDF** (`lighting.frag`, a new `brdf.glsl`):
   - the sun: (diffuse × (1 − F) × (1 − metallic) + GGX specular) × radiance × N·L × shadow, with roughness clamped from below by the sun's
     angular size (`DistantLight` `angle`);
   - the sky: diffuse from the SH as today, and specular from the prefiltered image at the reflected direction and roughness, times the
     analytic environment BRDF;
   - occlusion multiplies both sky terms, not the sun's;
   - without a sky, the hemisphere ambient lights the diffuse only.

6. **Tone mapping and output** (`lighting.frag`, `blitpass.cpp`). The lit path ends with exposure, then the operator. The blit writes sRGB
   explicitly when the backbuffer is UNORM, so headless and windowed screenshots match.

7. **Documentation.** `src/renderer/README.md` (G-buffer, "The sky", a "Shading" section with the BRDF and its references, tone mapping),
   `src/asset/README.md` (raw textures, the specular sky). `GLOSSARY.md`: *raw texture*, *exposure*, *tone mapping*, *prefiltered sky*. The
   roadmap's "HDR lighting + tone mapping", "Linear (non-colour) textures" and "Swapchain format" items point here and move to Landed with it.
   On landing, an ADR for the shading model, raw textures and tone mapping.

## Visibility

- **Cvars** (with the `cvar` console command and `cvar.set`): `render.exposure` (stops), `render.tonemap` (`neutral`, `agx`, `none`),
  `render.specular` (on, off: Lambert as before, for comparison), `render.normalmaps` (on, off).
- **Debug views** (`view` console command, the Render Debug window): roughness, metallic, occlusion, mapped normal against vertex normal, diffuse
  only, specular only, and exposure in false colour (pre-tone-map luminance in stops, so over- and under-exposure show).
- **Records.** `render` gains the operator, the exposure and its source (cvar or camera), and per texture its form (colour, raw, raw normal).
  `environment` gains the prefiltered sky's asset, size and levels. `config` holds the cvars.
- **Windows.** The Render Debug window gets a Tone mapping section: the operator's curve over the luminance range with the current exposure
  marked, and the scene's pre-tone-map luminance range. The material view ([plan_preview_surface.md](plan_preview_surface.md)) flips the
  inputs this plan shades from "packed, not shaded" to shaded. The texture inspector shows a raw texture's values unconverted.
- **Where it sits in the flow**, in the README and the Render Debug section: material inputs in the geometry pass, the BRDF and tone mapping in
  the lighting pass, the sRGB encode in the blit.

## Verification

1. **A test scene** `assets/pbr/spheres.usda`: a grid of spheres, metallic 0 and 1 across, roughness 0 to 1 down, one plane with a tiling
   normal map, the sun, and a dome with a constant-colour EXR. It is checked in with this plan.
2. **White furnace.** With `render.tonemap none`, the sun off and the constant dome at radiance 1: every white sphere's centre pixel reads
   1.0 within 5% (energy kept by the environment BRDF approximation), read from `dump-texture` of `sceneColor`.
3. **Against Storm.** `usdrecord` of `spheres.usda` and an ngen screenshot with `render.tonemap none`, same camera, judged side by side: the
   highlight sizes follow roughness, and metals take their base colour.
4. **Raw textures.** `ngen-packdump` of a Sponza roughness map `#raw` shows a UNORM flag. Its smallest mip equals the plain average of the stored
   values, within 1. The `render` record lists Sponza's normal and roughness maps as raw.
5. **Tone mapping.** On the streaming test world at its default camera, the sky around the sun has no 255-valued pixels in the screenshot,
   where it has today. A headless screenshot and a windowed one of the same frame match (the sRGB encode).
6. **No warnings, no validation errors** in the log of each run. The new `GeometryPass` target shows in the frame graph window and the
   `pipelines` record.
7. **Baselines.** The byte-identical three_cubes and Sponza screenshots get new baselines, recorded in the run-headless skill, with
   `render.specular off` and `render.tonemap none` reproducing today's within rounding.

## Open questions

- Should the sun's specular be shadowed by the cascades alone, or also by the material occlusion? The plan leaves occlusion for the sky
  terms only, as most engines do. Pushback welcome.

## Deferred / follow-ups

- **A tone-mapping pass of its own** (decision 5, B). Trigger: bloom, automatic exposure or temporal AA.
- **Automatic exposure** (decision 6, B). Trigger: a scene that goes between interior and exterior light.
- **MikkTSpace tangents** (decision 2, B). Trigger: a baked normal map that shows seams with the derived frame.
- **The specular workflow.** Trigger: a scene that authors `useSpecularWorkflow = 1`.
- **Emissive.** Trigger: a scene that authors a non-zero `emissiveColor`. It adds an emissive target or a lighting input.
- **Clearcoat.** Trigger: a scene that authors a non-zero `clearcoat`.
- **Specular occlusion from the depth** (screen-space). Trigger: interiors whose corners shine with sky light.
