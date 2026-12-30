# UsdPreviewSurface read in full: texture transforms, scale and bias, every input packed

**Status. Landed.** [ADR 118](adr/0118_resolve_material_inputs_per_instance.md) records the decision.

## Current state

**First delivery.** Scene pack format 6 and USD rule 12 store authored inputs. The pack uses a list of typed `PackMaterialValue` entries
instead of the fixed fields in the original sketch. This preserves the difference between absent inputs, explicit zeros, and interface defaults.

**Instance resolution.** The `materials` record lists resolved values by instance key. The Assets window shows authored and resolved inputs.
Use `view.material.get` or the `material` console command with an asset id or an instance key.

**Sponza.** A headless run of `assets/main_sponza/NewSponza_Main_USD_Zup_003.usda` showed 28 material packs and 29 rendered textures.
The roughness and metallic inputs each had 24 RGB connections that selected red. The log showed GPU buffer growth warnings but no validation errors.

**Local bindings and diagnostics.** USD rule 15 checks the UV names of local subset and mesh materials before the default names.
The subset test checks that `detail` wins over constant `st`. The input error test checks a cycle, an unknown node and a missing UV set.

**Texture sampling.** The 80-byte GPU material stores colour scale and bias, two UV rows, and separate opacity scale and bias.
The shaders use the same transform for colour, cutout, depth, shadows and debug views. The UV test checks the albedo and picks with both prepass settings.

**Wrap modes.** The `material_wrap` test uses one GPU image, four materials and three sampler slots.
It checks colour and opacity with different wrap modes, the fallback for `black` and the result after a live sampler change.

**Defaults and capacity.** The `defaults` object shows shader values separately from authored `inputs`.
The slot test fills 1022 material slots, checks the next image for overflow, then releases a slot and checks the recovered pixel.

The view still uses Lambert lighting. [PBR shading](plan_pbr_shading.md) covers the lighting changes.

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
- MaterialX networks and other render contexts (`outputs:mtlx:surface`). Read only the universal `outputs:surface`.

- Translucency (opacity below 1 without a threshold). Reported, as today.

## Decisions

### 1. PBR now, or packing first

- **A. Pack every input now, shade the PBR ones in their own plan** (chosen). This plan changes the packer, the pack format and the
  material instance. A PBR plan changes the renderer: G-buffer layout, tangents or a derivative tangent frame, GGX specular for the sun,
  specular from the sky (a prefiltered map), tone mapping, linear textures. The two halves have separate verification. With A, the format
  changes once, and the PBR plan starts with every input already in the packs.
- **B. One plan for both.** One landing, but large, and its verification mixes "the right data arrives" with "the shading is right".
- **C. Only the transform and scale/bias now.** Smallest, but the format changes again for PBR.

**Locked: A** (2026-11-22). Check the packed Sponza inputs before [PBR shading](plan_pbr_shading.md) changes the image.


### 2. How an input is packed

- **A. One general form per input** (chosen): a constant, or a texture reference with its channel, colour space, scale, bias, wrap
  modes, fallback, primvar and 2D transform. Each value can name the material input it is connected to, so it resolves per instance. Every
  input of the specification uses the same form.
- **B. Fields per input as today** (`baseColorTexture`, `opacityChannel`, …). Simple for two inputs, hard to read for fifteen.

**Locked: A** (2026-11-22).

### 3. Where the per-instance values are applied

The `material_instances` test will vary tint and UV scale independently of the texture file.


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
       std::string sourceColorSpace = "auto"; // auto, raw, or sRGB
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

   `scenepack.cpp` writes and reads the new format. `ngen-packdump` prints it. Change the USD rule version in `pack.cpp` from 11 to 12.

   Preserve an authored zero separately from an absent value. Resolve missing values from shader defaults. Keep the connection name for each
   supported interface input, including `ior`, `opacityThreshold`, and `useSpecularWorkflow`.

2. **The packer** (`usdpacker.cpp`). `packMaterial` reads each input through one function that follows a connection to a texture, then the
   texture's `st` to a transform, then to a primvar reader, through node graphs. A value connected to a material input names that input. A node
   that isn't one of the specification's (another `info:id`), a second transform in the chain, or a primvar the mesh doesn't author gets a
   diagnostic per material. Stop on a connection cycle and include the path in the diagnostic. Store diagnostics in the pack for cached loads.

   Sponza connects `outputs:rgb` to 24 scalar roughness and 24 scalar metallic inputs (`NewSponza_Main_USD_Zup_003.usda:9152–9157`).
   The `material_subsets_nodegraph` fixture connects `outputs:r` to roughness.

   Do not treat the RGB output code as a scalar channel index.

3. **The primvar a material reads.** The mesh pack keeps every `texCoord2f` primvar's name, and packs the one the bound materials name, else the
   first of today's list. A mesh whose subsets' materials name different primvars keeps the first and warns. (Several UV sets per vertex are
   Deferred.)

4. **Material instances** (`ViewScene::resolveMaterial`, `src/view/viewscene.cpp:1665`). Resolve each connection from the composed instance,
   then use the authored fallback. `worldcomposer.cpp` stores numbers as comma-separated text through `valueText`.

   Check arity, finite values, and precision through `materialInstanceKey` and `parseMaterialInstanceKey` in `src/world/world.cpp`.
   Do not merge instances that differ only in tint, roughness, or UV scale.

   Apply `UsdTransform2d` in USD coordinates. The mesh pack already stores `(u, 1-v)` (`usdpacker.cpp:670`). Convert the matrix to this basis
   once, including translation and rotation.

   Resolve repeat, clamp, and mirror independently for S and T. Use repeat for `useMetadata` and report the repeat fallback for `black`.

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

   The 80-byte sketch lacks independent opacity scale and bias. Add both before fixing the stride. Use the opacity transform if it is the only
   texture. Report distinct transforms before applying the shared colour transform.

   Preserve the combined sampler array from [ADR 28](adr/0028_bindless_sampler_array.md). A slot must distinguish the image and both wrap modes.
   Different samplers can share the image. Count slots against the 1,024 limit, including the fallback and pending slots.

   Share one GLSL material declaration across `meshlet.glsl`, `gbuffercutout.frag`, `cutout.frag`, and `debugview.frag`.
   Match `GpuMaterial`, `materialRecord`, and `src/renderer/gpuschema.cpp` by offset and stride.

   Use the same UV and mask calculation for geometry, depth, shadow, and debug draws. Keep opaque shaders free of discard as in
   [ADR 56](adr/0056_cutout_buckets.md).

6. **Documentation.** Describe material packs in `src/asset/README.md`, instance resolution in `src/view/README.md`, and handles in
   `src/scene/README.md`. Update the material table in `src/renderer/README.md`. Define *texture reference* and *packed, not shaded* in `GLOSSARY.md`.

## Visibility

- **Record** `materials`: one entry per live material instance, with its key, bound prim paths, pack id, and diagnostics. For each input show
  the source, authored value, resolved value, texture id, channel, colour space, and state (`default`, `shaded`, `packed`, or `unsupported`).
  Publish the data from the same scene snapshot that supplies the draws.
- **Method** `view.material.get {asset}`: a material pack's inputs, and for an instance key also the values its inputs set. Each input says
  whether the renderer shades it.
- **Console command** `material <asset>`, the same.
- **Window.** The Assets window shows a selected material's inputs, with the unshaded ones marked "packed, not shaded". The World window's
  inspector ([plan_hierarchy_window.md](plan_hierarchy_window.md)) links a prim's bound material to it.
- **Log.** Show each unsupported network once per material when the view consumes the pack. Check the same messages on a cache hit.
- `ngen-packdump` prints every input of a material pack.

## Verification

Add each `expect.json` change with the code it checks. Run the tests alone, in the full suite with `--validation`, and through the editor's `tests.run`.
Prove each new comparison can fail with a wrong expected value, then restore the correct value.

- Add `material_uv_transform` with an asymmetric texture, translation, rotation, and nonuniform scale. Check the transformed sample colours at fixed pixels
  through [RPC result checks](plan_test_call_results.md). Include repeat, mirror, and clamp samples outside the unit square.
- Extend `material_subsets_nodegraph` with a channel connection through a node graph. Check the resolved channel and bound prim in `materials`.
- Add `material_input_errors` with a connection cycle, an unknown node, and a missing UV set. Check the fallback values and diagnostic paths.

- In `material_pbr_unsupported/expect.json`, check the normal file, roughness channel R, metallic 1, and emission `(1, 0.5, 0.1)` by bound prim.
  The PBR inputs must report `packed`, not `shaded`. Neither data map needs a GPU slot yet.
  The roughness fixture uses RGB to test the Sponza conversion. The node graph fixture tests an explicit R connection.
- In `material_instances`, give two instances different tint and UV scale and repeat the first instance. Check two resolved keys for the three uses.
- In `material_cutout`, check a known solid pixel and a hole through `view.pick` and `status.selected`, with and without the depth prepass.
  Reset the selection and the cvar. Keep the existing draw bucket checks.
- Run a second time without a repack. The records and diagnostic counts must match.

- Check `view.material.get` for two uses of the same image in `material_instances`. The tints and UV scales must differ.
- An unknown `info:id` and a missing primvar must each produce one warning that names the material.

Use Sponza for integration checks. Keep the small tests independent of the local download.

1. **Pack.** Inspect `assets/main_sponza/NewSponza_Main_USD_Zup_003.usda#/root/mtl/arch_stone_wall_01_usd` with `ngen-packdump`.
   Check the base colour, roughness, metalness, and normal files against lines 9196–9268 of the source.

2. **Resolve.** Check IOR 1.1 and the three raw data maps through `view.material.get`. Check the normal map scale `(2, 2, 2, 1)` and bias
   `(-1, -1, -1, 0)`. The maps must report `packed` until the shading plan uses them.

3. **No regressions.** Before PBR shading, the Sponza `render` record must still show 29 textures. Compare screenshots from the same camera
   before and after the pack change. The colour and cutout images must remain byte-identical.

### RGB into a scalar

**Locked.** Read R when a scalar input uses `outputs:rgb`. Report the conversion in the material pack and the view.
Strict rejection loses maps on 24 Sponza materials. ImageMagick reported grayscale for all 47 distinct images across 48 connections.

### UV sets across layers

**Locked.** Keep one UV stream per mesh. If a material requests a different set, use the packed set and report both names.
This keeps the texture visible without extra vertex data, but the texture can appear in the wrong position.

Scene pack format 7 and USD rule 13 store the UV names. The `material_instances` test binds a material that requests `st` to a mesh from another layer.
Only `/World/BlueAgainTile` uses `detail` instead. The test checks the affected prim and exactly one warning.

## Deferred / follow-ups

- **PBR shading and tone mapping**: [plan_pbr_shading.md](plan_pbr_shading.md) shades the packed normal, roughness, metallic and occlusion
  inputs, with raw textures, specular from the sun and the sky, and tone mapping. Trigger: this plan lands.
- **Several UV sets per vertex.** Trigger: a scene whose materials on one mesh read different primvars.
- **An opacity texture with its own transform.** Trigger: a scene that authors one.
- **`displacement`.** Packed, never shaded. Trigger: a renderer feature that uses it (tessellation or parallax).
