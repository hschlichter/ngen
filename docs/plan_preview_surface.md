# UsdPreviewSurface read in full: texture transforms, scale and bias, every input packed

**Status. Draft.** Decisions 1–3 locked 2026-11-22, each as recommended.

## Current state

- **The packer reads three inputs.** `packMaterial` (`src/asset/pack/usd/usdpacker.cpp:871-929`) reads the surface shader's `diffuseColor`
  (a constant, or the file of a `UsdUVTexture` it connects to), `opacity` and `opacityThreshold`. Everything else is dropped without a report.
- **What it drops, which scenes author.**
  - `UsdTransform2d` between the primvar reader and the texture: the texture tiles once per UV unit, whatever the transform says.
  - `scale` and `bias` on `UsdUVTexture`: a tint or a remap is lost. A normal map's `scale (2,2,2,1)` and `bias (-1,-1,-1,0)` too.
  - `varname` on `UsdPrimvarReader_float2`: the mesh pack takes the first of `st`, `st0`, `st1`, `UVMap` (`usdpacker.cpp:629`), whatever the
    material reads.
  - `wrapS`, `wrapT` and `fallback` on the texture; the sampler is global.
  - `normal`, `roughness`, `metallic`, `occlusion`, `emissiveColor`, `specularColor`, `useSpecularWorkflow`, `clearcoat`,
    `clearcoatRoughness`, `ior`, `displacement`.
- **Where it shows.** Caldera's generated library (`materials/caldera_materials.usda`, 5,357 materials) puts all the variety in two inputs the
  packer drops. Each named material references a class material and sets `inputs:tint` (5,311 distinct values, connected to the colour
  texture's `scale`) and `inputs:uvScale` (0.02 to 208, median 1.19, connected to a `UsdTransform2d`). In the engine, all of them collapse to
  about 60 class looks, most at the wrong texture scale. Sponza and the streaming test world author normal, roughness and metallic maps
  ([test_streaming_world.md](test_streaming_world.md) 9.7) that are never read.
- **What exists to build on.** A material's own inputs compose per use: the World keys a material instance by its pack and its inputs' values
  (`materialInstanceKey`, `src/world/README.md`), and a texture `file` connected to an input already resolves per instance
  (`baseColorTextureInput`). `MaterialPack` is in `src/asset/pack/scenepacktypes.h:149`, the format at version 5 (`:12`). `GpuMaterial` is
  16 bytes (`src/renderer/gpuscene.h:118`). Shading is Lambert diffuse with one directional light and the sky's irradiance
  (`shaders/lighting.frag`). The G-buffer holds albedo and a vertex normal (`src/renderer/README.md`, "Passes").

## Scope

In:
- The packer reads every input of the `UsdPreviewSurface` specification and the networks that feed them: `UsdUVTexture` (all inputs),
  `UsdTransform2d` and `UsdPrimvarReader_float2`, through node graphs, and through connections to the material's own inputs. One format change.
- The renderer applies what changes the current look: the texture transform, `scale` and `bias` on the colour and opacity textures, the
  primvar the material names, and the wrap modes.
- Every input it packs but doesn't shade is visible as such (Visibility).
- What the packer can't read is reported per material, as for other unsupported USD.

Out:
- Shading the PBR inputs (normal, roughness, metallic, occlusion, specular, emissive, clearcoat). They are packed here and shaded by
  [plan_pbr_shading.md](plan_pbr_shading.md)
  (Decision 1, Deferred).
- Raw (linear) textures, in [plan_pbr_shading.md](plan_pbr_shading.md), and BC compression ([roadmap](roadmap.md), "Assets and packing").
- MaterialX networks and other render contexts (`outputs:mtlx:surface`). The universal `outputs:surface` stays what is read. MaterialX is a
  decision in [plan_terrain.md](plan_terrain.md).
- Translucency (opacity below 1 without a threshold). Reported, as today.

## Decisions

### 1. PBR now, or packing first

- **A. Pack every input now, shade the PBR ones in their own plan** (chosen). This plan changes the packer, the pack format and the
  material instance. A PBR plan changes the renderer: G-buffer layout, tangents or a derivative tangent frame, GGX specular for the sun,
  specular from the sky (a prefiltered map), tone mapping, linear textures. The two halves have separate verification. With A, the format
  changes once, and the PBR plan starts with every input already in the packs.
- **B. One plan for both.** One landing, but large, and its verification mixes "the right data arrives" with "the shading is right".
- **C. Only the transform and scale/bias now.** Smallest, but the format changes again for PBR.

**Locked: A** (2026-11-22), with [plan_pbr_shading.md](plan_pbr_shading.md) right after it. Three scenes already author PBR inputs (Caldera's library, Sponza, the test world), and the terrain's
look needs normal and roughness maps ([plan_terrain.md](plan_terrain.md)).

### 2. How an input is packed

- **A. One general form per input** (chosen): a constant, or a texture reference with its channel, colour space, scale, bias, wrap
  modes, fallback, primvar and 2D transform. Each value can name the material input it is connected to, so it resolves per instance. Every
  input of the specification uses the same form.
- **B. Fields per input as today** (`baseColorTexture`, `opacityChannel`, …). Simple for two inputs, hard to read for fifteen.

**Locked: A** (2026-11-22).

### 3. Where the per-instance values are applied

The texture transform, scale and bias vary per material instance (Caldera's tints and scales do).

- **A. In `GpuMaterial`** (chosen). The entry grows from 16 to 80 bytes: the colour texture's scale and bias and its 2×3 UV transform beside
  today's fields. `gbuffer.frag` and `cutout.glsl` apply them. One entry per material instance, as now.
- **B. Baked into textures at pack time.** It breaks sharing (one texture per tint) and can't express a transform.

**Locked: A** (2026-11-22).

## Steps

1. **Pack types** (`src/asset/pack/scenepacktypes.h`), format version 6:

   ```cpp
   struct PackUvTransform {
       std::array<float, 2> scale = {1.0f, 1.0f};
       float rotation = 0.0f; // degrees, as UsdTransform2d
       std::array<float, 2> translation = {0.0f, 0.0f};
       std::string scaleInput; // the material input each comes from, or empty
       std::string rotationInput;
       std::string translationInput;
   };

   struct PackTextureRef {
       std::string assetId;
       std::string fileInput;
       uint8_t channel = 0;      // 0 r, 1 g, 2 b, 3 a, 4 rgb
       bool raw = false;         // sourceColorSpace raw
       std::array<float, 4> scale = {1.0f, 1.0f, 1.0f, 1.0f};
       std::array<float, 4> bias = {0.0f, 0.0f, 0.0f, 0.0f};
       std::array<float, 4> fallback = {0.0f, 0.0f, 0.0f, 1.0f};
       std::string scaleInput;
       std::string biasInput;
       std::string wrapS = "useMetadata";
       std::string wrapT = "useMetadata";
       std::string primvar = "st";
       PackUvTransform transform;
   };

   struct PackMaterialInput {
       bool authored = false;
       std::array<float, 4> constant = {0.0f, 0.0f, 0.0f, 0.0f};
       std::string constantInput;
       std::optional<PackTextureRef> texture;
   };

   struct MaterialPack {
       PackMaterialInput diffuseColor;
       PackMaterialInput emissiveColor;
       PackMaterialInput specularColor;
       PackMaterialInput metallic;
       PackMaterialInput roughness;
       PackMaterialInput clearcoat;
       PackMaterialInput clearcoatRoughness;
       PackMaterialInput opacity;
       PackMaterialInput normal;
       PackMaterialInput occlusion;
       PackMaterialInput displacement;
       float opacityThreshold = 0.0f;
       float ior = 1.5f;
       bool useSpecularWorkflow = false;
   };
   ```

   `scenepack.cpp` writes and reads it; `ngen-packdump` prints it whole.

2. **The packer** (`usdpacker.cpp`). `packMaterial` reads each input through one function that follows a connection to a texture, then the
   texture's `st` to a transform, then to a primvar reader, through node graphs. A value connected to a material input names that input. A node
   that isn't one of the specification's (another `info:id`), a second transform in the chain, or a primvar the mesh doesn't author gets a
   warning per material. The material README section in `src/asset/README.md` is rewritten.

3. **The primvar a material reads.** The mesh pack keeps every `texCoord2f` primvar's name, and packs the one the bound materials name, else the
   first of today's list. A mesh whose subsets' materials name different primvars keeps the first and warns. (Several UV sets per vertex are
   Deferred.)

4. **Material instances** (`ViewScene::resolveMaterial`, `src/view/viewscene.cpp:1533`). An instance's input values override the connected
   transform, scale and bias, as they override a connected file today. Wrap modes become a sampler choice per texture: repeat, clamp or
   mirror (`useMetadata` and `black` read as repeat, with a warning for `black`).

5. **Renderer** (`src/renderer/gpuscene.h`, `shaders/gbuffer.frag`, `shaders/cutout.glsl`). `GpuMaterial` becomes:

   ```cpp
   struct GpuTextureTransform {
       std::array<float, 4> row0 = {1.0f, 0.0f, 0.0f, 0.0f}; // xyz: the first row of the 2x3 UV matrix
       std::array<float, 4> row1 = {0.0f, 1.0f, 0.0f, 0.0f};
   };

   struct GpuMaterial {
       uint32_t baseColorTexture = 0;
       uint32_t opacityTexture = 0;
       uint32_t opacityInfo = 0; // channel, raw, wrap modes
       float opacityThreshold = 0.0f;
       std::array<float, 4> baseColorScale = {1.0f, 1.0f, 1.0f, 1.0f};
       std::array<float, 4> baseColorBias = {0.0f, 0.0f, 0.0f, 0.0f};
       GpuTextureTransform baseColorTransform;
   };
   static_assert(sizeof(GpuMaterial) == 80);
   ```

   The opacity texture shares the colour texture's transform when both come from the same chain, which is the common case. A different one is
   reported and uses the colour texture's (Deferred). Wrap modes select one of three samplers in a small array.

6. **Documentation.** `src/asset/README.md` (material packs), `src/renderer/README.md` ("Scene data on the GPU", the material table),
   `GLOSSARY.md` (*texture reference*, *packed, not shaded*).

## Visibility

- **Method** `view.material.get {asset}`: a material pack's inputs, and for an instance key also the values its inputs set. Each input says
  whether the renderer shades it.
- **Console command** `material <asset>`, the same.
- **Window.** The Assets window shows a selected material's inputs, with the unshaded ones marked "packed, not shaded". The Hierarchy window's
  inspector ([plan_hierarchy_window.md](plan_hierarchy_window.md)) links a prim's bound material to it.
- **Log.** The packer's warnings per material, in the server's log.
- `ngen-packdump` prints every input of a material pack.

## Verification

1. **Pack.** `ngen-packdump` of `materials/caldera_materials.usda#/Materials/classes/asphalt` shows the colour, normal, roughness and occlusion
   textures with their scale, bias and transform, and the transform's scale names `uvScale`.
2. **Instances.** `view.material.get` for two Caldera materials of one class gives different tints and UV scales.
3. **Caldera.** A screenshot of `map_source/prefabs/br/wz_vg/mp_wz_island/commercial/hotel_01.usd` matches Storm's (`usdrecord`, same camera)
   in texture scale and tint, judged side by side, not by bytes. The packer logs no warnings for the generated library.
4. **No regressions.** Sponza's `render` record still shows its 29 textures. The three_cubes and Sponza screenshots stay byte-identical, since
   neither authors a transform or a scale (checked when step 2 lands; a difference is explained or fixed).
5. **Reports.** A test material with an unknown `info:id` and one with a primvar the mesh lacks each log one warning naming the material.

## Deferred / follow-ups

- **PBR shading and tone mapping**: [plan_pbr_shading.md](plan_pbr_shading.md) shades the packed normal, roughness, metallic and occlusion
  inputs, with raw textures, specular from the sun and the sky, and tone mapping. Trigger: this plan lands.
- **Several UV sets per vertex.** Trigger: a scene whose materials on one mesh read different primvars.
- **An opacity texture with its own transform.** Trigger: a scene that authors one.
- **`displacement`.** Packed, never shaded. Trigger: a renderer feature that uses it (tessellation or parallax).
