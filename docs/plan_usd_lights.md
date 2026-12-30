# UsdLux scene lights and an explicit preview switch

**Status. Draft.**

## Current state

A room with one point light and no sun gets a sun instead of the point light. Placement skips local lights. Two independent defaults can then supply sunlight:

- [Placement](../src/view/placement.cpp) forwards distant lights and collects domes separately. `ViewScene::collectLights` creates `/__DefaultLight` without a distant light.
- [The renderer](../src/renderer/renderer.cpp) selects one distant light. Even an empty list leaves a direction and unit radiance in [LightingInputs](../src/renderer/passes/lightingpass.h).
  [ViewFrame](../src/view/viewframe.cpp) selects a direction separately for the shadow cascades. Neither path treats “no shadow caster” as a complete frame state.

[WorldComposer](../src/world/worldcomposer.cpp) already recognizes distant, sphere, rect, disk, cylinder and dome lights.
The [deferred pass](../shaders/lighting.frag) already has world position, GGX, dome irradiance, reflections and a display transform.
Keep [deferred shading](adr/0007_deferred_shading.md), [one dome](adr/0079_dome_light_sky_and_irradiance.md) and [the PBR model](adr/0121_deferred_metallic_shading_and_display.md).

## Scope

**In**

- Use composed UsdLux prims as the source of scene lighting. Keep OpenUSD in the editor and packer, not in the runtime or renderer.
- Give standalone and hosted views the same explicit preview switch.
- Shade multiple distant lights and point sources. Support the point approximation for an unshaped `SphereLight` with `treatAsPoint = true`.
- Keep one shadow atlas for one eligible distant light. Keep the existing EXR dome path.
- Show which lights contribute, which do not and why. Test edits, composition, shading and mode changes in both hosts.

**Out**

- Material emission, mesh lights, bloom and indirect light from emissive surfaces. A bright bulb and the light it casts are separate authoring decisions.
- Finite area integration, cones, IES profiles, light linking, filters, local shadows and light culling.
- A new editor light rig format, automatic exposure or a change to the calibration of authored sunlight.

### Decisions

**Locked: scene mode is the default in both hosts.** Only scene lights contribute. No automatic sun, camera light or hemisphere fill.
With no active lights, a non-emissive surface is black in the lit view. The clear colour, overlays and material inspection views are not light sources.

**Locked: preview replaces the scene lighting.** It replaces direct light, dome background, diffuse irradiance and reflections together.
Adding a second sun would make the inspection light depend on the scene. The switch belongs to the view, not to the stage or its session layer.
Keep the scene live during preview. A return to scene mode uses the latest edits, not a saved copy of the old lights.

**Locked: preview uses the former default sun and hemisphere fill.**
The sun direction stays fixed relative to the scene's up axis. Shadows stay stationary as the camera moves.

**Locked: preserve authored sun strength.** Keep `color × intensity × 2^exposure` for direct sunlight and the existing angular width for GGX.
Do not silently apply a solid-angle correction to match another renderer. Report the difference from UsdLux explicitly.
See [the sphere comparison](plan_pbr_shading.md) and the [UsdLux definitions](../external/openusd/pxr/usd/usdLux/schema.usda).

The steps below propose an implementation. The open questions at the end identify choices that need agreement before the relevant step.

## Steps

### 1. Separate scene and preview lighting

Ship a usable switch before adding new light types. Keep the current single-sun limit visible until step 3.

- In `src/view/placement.cpp` and `viewscene.h`, remove the synthetic prim and its allocation, release and reset paths.
  Let an empty light list replace a non-empty list through `SceneChanges`. Keep dome assets resident under the normal scene rules.
- In `src/renderer/rendercvars.h` and `passes/lightingpass.cpp`, declare `render.lightingMode` with values `scene` and `preview`.
  Carry the mode in `RenderSnapshot`. Do not change `render.sky.on`, exposure, tone mapping or any authored light when the mode changes.
- Resolve the frame once. Use the same result for cascade fitting in `src/view/viewframe.cpp`, shading in `src/renderer/renderer.cpp` and the debug snapshot.
  Replace the independent selection in `pickShadowLightDirection`. Keep indices relative to the same immutable direct-light list for that frame.

Proposed renderer contract in `src/renderer/renderworld.h` and `rendersnapshot.h`:

```cpp
enum class LightingMode : uint8_t {
    Scene,
    Preview
};

struct FrameLights {
    std::shared_ptr<const std::vector<RenderLight>> direct;
    std::optional<uint32_t> shadowIndex;
    bool useEnvironment = false;
    bool useHemisphere = false;
};

auto resolveLights(const RenderWorld& world, LightingMode mode, glm::vec3 worldUp, bool skyEnabled) -> FrameLights;
```

Use an empty list rather than a null pointer for zero lights. Reuse an immutable list until placement or the mode changes.
Do not keep a span into mutable view state on the render thread.

- In scene mode, `render.sky.on` gates the selected dome. A missing, disabled or pending dome supplies no substitute light.
  In preview, gate all dome contributions even if the image upload completes during the frame.
- Without a caster, skip cascade fitting and shadow draws. Remove the single-cascade fallback for this case.
  Supply a valid neutral shadow binding, bypass sampling and guard cascade debug views against zero cascades. Clear stale sun and shadow statistics.
- Keep `render.ambient.sky` and `render.ambient.ground` for preview only. Apply this rule to GGX and the Lambert comparison.
  Change `material_pbr_maps` to test indirect occlusion with a known dome, not synthetic fill in scene mode.
- Add the mode control, direct count, dome state and shadow owner from Visibility. Add `lighting_modes` and run the zero-light and dome checks below.

### 2. Carry UsdLux values through packing, composition and placement

The editor edits USD. The packer preserves opinions. World resolves defaults after composition. Placement converts to renderer units once.

- Check `src/asset/pack/usd/engineattributes.h` and `usdpacker.cpp`. The shared filter accepts `inputs:*` but not the bare attribute `treatAsPoint`.
  Add that name to the filter. Keep omitted values distinct from explicit zero and false. Bump the USD rule in `pack.cpp` to invalidate old outputs.
  Reuse the generic attribute representation. Change the binary format version only if its layout changes.
- In `src/world/world.h` and `worldcomposer.cpp`, extend `Light` with `bool treatAsPoint`, `float radius` and `bool normalize`.
  Retain the shape, colour, intensity, exposure, angle, shadow enable and shadow colour. Distinguish shaping from a plain sphere before classifying a point.
  Preserve the applied API information and unsupported authored controls needed for diagnostics.
- Check fallbacks against the project's OpenUSD schema and an independent stage query. Do not copy one intensity default to every shape.
  `LightAPI` defaults to 1, but `DistantLight` overrides it with 50000. The sphere radius defaults to 0.5 and `treatAsPoint` defaults to false.
  Show both the composed input and the renderer interpretation when they differ.
- In `src/view/placement.cpp`, use the composed instance path and transform, not the prototype path or local transform.
  Convert positions to metres with the existing `unitScale`. A distant light emits along local −Z. Normalize the transformed +Z axis for the direction toward it.
  Report a degenerate direction instead of normalizing a zero vector.
- Preserve an inspection entry for a recognized but unsupported light. Do not turn a sphere with a cone, a disk, a rectangle or a cylinder into an isotropic point.
  Use the existing placement lifetime for variant changes, payload unload, visibility edits and removals. Remove stale entries and reset their diagnostics.
- Extend `src/view/primquery.cpp` and the Lights window with the new inputs. Verify a change through `prim.setAttribute`, repack, reload and undo.
  Keep the existing editor edit target and undo rules. No parallel runtime authoring API.

### 3. Accumulate direct light in the deferred pass

- Reuse `RenderLight` and `LightType::Point`. Select one shadow owner from the active distant lights with shadows enabled.
  A light without shadows still contributes direct light. Neither a point nor a dome can own the cascades.
- In `src/renderer/passes/lightingpass.{h,cpp}`, replace the single direction and colour with a count, shadow index and direct-light data.
  Keep the camera, cascade, dome and display inputs once per frame. Use a distinct sentinel for no caster, not index zero.

Proposed GPU element, with the same offsets in C++ and `shaders/lighting.frag`:

```cpp
struct alignas(16) GpuDirectLight {
    glm::vec4 directionOrPosition;
    glm::vec4 strengthAndRadiusSin;
};

static_assert(sizeof(GpuDirectLight) == 32);
static_assert(offsetof(GpuDirectLight, strengthAndRadiusSin) == 16);
```

Use `w = 0` for a unit direction and `w = 1` for a position in metres. The second vector holds RGB strength and the sine of the angular radius.
Use zero angular radius for a point. Keep the shadow tint with the single caster. Document the selected buffer and its lifetime in the renderer README.

- In `shaders/lighting.frag`, reconstruct world position once. Evaluate [directGgx](../shaders/brdf.glsl) per light with the render camera, not the culling camera.
  For a point, use `delta = position - worldPos` and inverse square distance. Guard direction and attenuation at the source. Never normalize a zero vector.
- Accumulate diffuse and specular separately in linear space. Apply the shadow factor only to the owner's term. Sum direct light in Lambert mode too.
  Evaluate dome or preview indirect light once. Apply material occlusion only to indirect light. Apply exposure and tone mapping once after the sum.
- Show the summed direct terms in `diffuse` and `specular` views. Keep albedo, normal, material channels, picking and cutout coverage independent of the light list.
  Extend the Frame Graph and Render Debug inspection paths. Run `lighting_multiple_suns` and `lighting_point` before accepting the change.

Check the GPU list against the record by index. For a storage buffer, declare the read in the frame graph and keep a valid empty binding.
Expose its element layout through `src/renderer/gpuschema.cpp`. Retire old storage after the last frame that references it.

### 4. Check the full editing and inspection path

- In `src/editor/viewpane.cpp`, put the preview switch in the 3D View controls. Send the setting only to that hosted view. Read its current value after a reconnect.
  Keep the light's authored values in the existing prim inspector. Distinguish a view option from an edit that changes the stage.
- In `src/tools/overlays.cpp`, extend `tools.overlay.lightGizmos` with point positions. Distinguish a preview direction from an authored light.
  Keep gizmos out of numeric captures. Verify the record, console, RPC and UI paths below for each light state.
- Update the READMEs for asset, world, view, renderer, rendertools, tools and editor with each affected step. Add new engine terms to `GLOSSARY.md`.
  At landing, record the decisions in `docs/adr/`, update its index and check the consequences in ADRs 7, 79 and 121.
  Update the plan status, [index](README.md) and [roadmap](roadmap.md) only after verification.

## Visibility

The following names describe the proposed public contract. Add each control and its inspection path in the step that first changes its behaviour.

| Surface | Contract |
|---|---|
| `lights` record, `view.light.list`, `lights` console command | Mode, scene revision, rendered frame, direct count, environment state, shadow owner and entries by full instance path. |
| `view.prims.get`, `prim <path>` | Composed light inputs even for an unsupported or hidden prim. Do not invent a prim for preview. |
| `cvar.get`, `cvar.set`, `cvar.reset` | Read or set `render.lightingMode`. Console: `cvar render.lightingMode preview` or `cvar render.lightingMode scene`. Reset selects scene. |
| `scene`, `environment` | Keep `scene.lights` as the placed direct-light count. Show the selected scene dome and its assets independently of the preview switch. |
| `render.scene` | Report the active direct count in `lights`, plus mode, shadow index and active dome state. Keep `hasSun`, `sunDirection` and `sunRadiance` for the primary distant light. |
| `view.window`, `window lights` | Open the Lights window. Show the path from USD inputs through placement to the current frame. |
| Editor | Use `prim.get`, `prim.setAttribute` (`attr`) and `edit.undo` (`undo`) for stage edits. The preview switch uses the hosted view's cvar, not the edit history. |

Each entry shows source, shape, state, reason, colour, intensity, exposure, effective strength, position or direction, GPU index and shadow status.
Show the point hint, radius, normalization and ignored controls where relevant. Identify preview by source, with no USD path.
Keep scene entries visible as inactive during preview. A pending dome differs from an unsupported dome.

In `src/view/scenecommands.cpp`, expose the placement information and the last matching frame result. Never join indices from different scene revisions.
Extend `src/rendertools/renderdebug.h` and `renderdebugjson.cpp` with the frame result. For the legacy sun fields, report the caster or, without a caster, the first active distant light. Clear both vectors without a sun.
Remove the world-up fallback text from `src/ui/renderdebugwindow.cpp`.

Add `src/ui/lightswindow.{h,cpp}`, register it with ViewUI, the menu and `uicommands.cpp`, and check the source list in `build.cpp`.
Show a visible **Preview lighting** marker in both hosts. In a dark scene, offer the switch instead of changing the mode.
Log `LightUnsupported` once per path and reason per scene revision. Keep `DomeLightIgnored` for dome exclusions. A deliberate mode switch is not a warning.

## Verification

Add portable scenes under `assets/tests/` with `scene.usda` and `expect.json`. Run each with `./ngen-cli test <names> --validation` and the editor's `tests.run`.
Read `tests.result` for every scene. Run the full CLI suite to catch old assumptions about the default sun.

Wait for `view.waitReady` and capture the new frame before comparing renderer records. Use `capture.request` away from edges, with FXAA effects outside the sample.
For sums and ratios, set exposure to zero, disable tone mapping, avoid clipping and decode stored sRGB before comparison.
Store numeric expected samples with quantization tolerances in the fixture. Reset every changed cvar before the next test.

| Check | Pass condition |
|---|---|
| `lighting_modes`: no lights | In both hosts, scene mode starts with zero direct lights, no sun, no dome and no shadow owner. A white card is black in lit mode and white in albedo. |
| Preview round trip | Preview lights the card. A return to scene restores the original pixels and counts. No synthetic USD path, edit history entry or layer change appears. |
| Preview isolation | With the same geometry and camera, preview pixels match with and without a coloured sun and EXR dome. The background, diffuse and mirror samples all match. |
| Live edit | Change sun exposure by one stop during preview. Preview stays identical. Scene mode shows twice the previous linear direct signal. Undo restores the original value. |
| `lighting_dome`, `lighting_pbr_dome` | A dome alone supplies diffuse light and reflections with zero direct lights. Disabling the dome removes both and adds no sun. Repeat before and after the image arrives. |
| `lighting_sun`, `lighting_multiple_suns` | Keep the three existing sun variant checks. Red and green suns together give the sum of their separate linear diffuse and specular samples. A third, indirect sample stays unchanged. |
| Shadow ownership | An occluder removes only the caster’s contribution. Disable its shadows and verify the next eligible owner. Disable all shadows and verify full direct light, no shadow draws and valid debug views. |
| `lighting_point` | With no sun or dome, a point lights a facing card. At 2 m the linear diffuse signal is one quarter of the signal at 1 m. A coincident sample remains finite. |
| Composition | Equivalent metre and centimetre scenes match. Two instances of one light have distinct paths and positions. Hiding, unloading or changing a variant removes exactly the affected entry. |
| Schema defaults | Compare omitted intensity, explicit zero, false and authored overrides with OpenUSD. Verify `treatAsPoint` survives packing and editor undo. Check effective strength separately from the input. |
| `lighting_local_lights_unsupported` | Keep the dim sun. Report the finite sphere, spot, rect, disk and cylinder by path. None contributes as a point. Only the expected diagnostics occur. |
| Regression | Check `material_pbr_maps`, `material_pbr_spheres`, `lighting_pbr_exposure`, cutouts and picking. Direct light ignores occlusion. A light change leaves G-buffer channels and pick results unchanged. |

For the editor edit check, use a disposable copy of the scene and the editor RPC methods. Do not edit the fixture on disk.
Keep that check separate from the shared view steps. The CLI runner has no editor session.

Check the Lights window, Render Debug, gizmos and editor controls against the same records. Compare a frame before and after an empty-list update.
Verify a second hosted view stays in scene mode when the first enters preview. Check validation output and the event log for unexpected warnings and errors.

**Local integration only.** Use `assets/main_sponza/NewSponza_Main_USD_Zup_003.usda`. Do not add a dependency on it to portable tests.
Check the light inventory first. With no authored lights, expect dark non-emissive surfaces in scene mode and visible materials in preview.
Compare the same camera and material buffers in both modes. Keep the memory limits from the [transfer checks](plan_asset_transfer_budget.md).

## Open questions

1. **Schema defaults and units, before step 2.** UsdLux specifies the distant intensity fallback and normalization separately.
   Combining 50000 with ngen's current sun calibration can saturate a scene. Keeping 1 instead conceals the schema value.
   I recommend showing the true fallback and the effective value separately. Agree on the conversion for omitted intensity before changing rendered output.
   Keep the locked interpretation for explicitly authored sun strength.
2. **Point strength, before step 3.** `treatAsPoint` is a hint, not a unit conversion. A punctual convention is simple but ignores sphere area.
   A far-field sphere approximation preserves a size dependence but needs rules for scale, zero radius and `inputs:normalize`.
   I recommend treating the RGB strength as the incident signal at 1 m for hinted points.
   This ignores radius. Report that approximation and any unsupported normalization. Agree on a near-source guard before implementation.
3. **Shadow priority, before step 3.** The first eligible light in placement order is cheap but can change after a reload.
   I recommend stable instance-path order until an author needs explicit priority. Test two eligible suns across a reload.
4. **GPU storage, before step 3.** A fixed uniform array is small but needs an overflow policy. A storage buffer needs per-frame uploads and lifetime tracking.
   I recommend a growable storage buffer and a simple loop over active lights. Verify zero lights and a count above 16. Never silently truncate the list.

## Deferred / follow-ups

- **Emission:** plan `UsdPreviewSurface.emissiveColor` separately once the scene and preview paths work. Compare an HDR attachment with a separate pass.
  Test a visible bulb without direct light, then add a UsdLux point to illuminate its surroundings. Do not infer a light from a bright material.
- **Spot and area lights:** add shaping when a scene needs a cone. Add finite emitters when source size must affect highlights or falloff.
  Treat `UsdLuxMeshLightAPI` as an explicit lighting feature, not a prerequisite for visible emission.
- **Scale:** profile the direct loop with representative light counts before choosing tiled or clustered lists. Add local shadows when an occlusion test needs them.
- **Broader UsdLux support:** prioritize colour temperature, diffuse and specular weights, linking, filters and other dome formats from authored scene needs.
  Expose unsupported inputs before claiming parity. A new light type needs a portable fixture and the same inspection path.
