# Terrain: Caldera's ground looking good, near and far, at full map scale

**Status. Draft.** Decisions 1–3 locked 2026-11-22, each as recommended. Decision 4 waits for step 1's numbers, and step 1 can reopen
decision 1.

**The goal is the look.** Caldera's terrain should read as ground up close (detail, normals, roughness), as a landscape from afar (colour
variation, no tiling pattern), and with its clutter (grass, rocks, trees). The stress test is the same work at full scale: all 14 tiles at full
detail, with their clutter, on this machine. Whatever the look needs has to hold there.

## Current state

- **Caldera's terrain is meshes.** 14 tiles (`st_b` … `st_o`) under `st_main`, each with `districtLod = proxy | full`. At `full`, a tile
  (`map_source/prefabs/br/wz_vg/mp_wz_island/superterrrain/season_4/st_*.terrain.usd`) holds:
  - one `height` mesh of quads on a 32-inch grid; `st_e` has 598,087 points and 596,089 quads (about 1.2 million triangles);
  - a clutter `PointInstancer` with purpose `render`; `st_e` has 285,121 points over 46 prototypes, each an instanceable asset with `modelLod`
    variants (all tiles together: 2.5 million points or more);
  - ground patches (worldspawn brushes) and spline-placed road meshes (`st_*.splined_models.usd`) lying on it, with real material names.
  At `proxy`, a tile is one proxy mesh with no UVs and no material.
- **The generated surface** (fork branch `textures`, `tools/texturing/terrain.py`) is a sublayer per tile, `st_*.terrain.surface.usdc`. It adds
  `primvars:st` to `height` in an `over` and binds a material with two render contexts:
  - `mtlx`: a MaterialX network that blends the colour maps of 8 tiled CC0 texture sets through two RGBA masks
    (`materials/terrain/st_*_mask0.png`, `_mask1.png`, 2048², a 16-inch grid of weights), at real-world tiling. It is a weighted sum
    (`ND_image_color3` per layer, `ND_extract_vector4` for its mask channel, `ND_multiply_*`, `ND_add_color3`) into
    `ND_UsdPreviewSurface_surfaceshader`. Only colour is blended. The texture sets' normal and roughness maps exist in
    `materials/textures/` but the network doesn't use them;
  - universal: a `UsdPreviewSurface` with a baked colour map (`materials/terrain/st_*_albedo.jpg`, 2048², about 16 inches per texel).
- **What the engine does with it today.**
  - The height mesh packs like any mesh, split into meshlets and culled (`src/renderer/README.md`, "Meshlets").
  - It draws without UVs, because the packer ignores `primvars:*` in an `over` from another file (`src/asset/pack/usd/usdpacker.cpp:79`,
    `:381`).
  - The material model reads one diffuse colour or texture and a cutout ([plan_preview_surface.md](plan_preview_surface.md) reads the rest).
    No MaterialX.
  - Shading is Lambert with one sun, cascaded shadows and the sky's irradiance. There are no normal maps, no specular and no tone mapping.
  - A `PointInstancer` draws by replay: one draw per shown point per prototype mesh ([ADR 66](adr/0066_variants_and_pointinstancer.md)).
- **Related work.** Cluster LOD ([plan_cluster_lod.md](plan_cluster_lod.md), Draft prototype) builds a cluster DAG for every mesh, the height
  mesh included; the whole DAG is resident whenever the mesh is. The streaming test world authors its terrain as meshes with UVs per tile and
  level ([test_streaming_world.md](test_streaming_world.md) 9.6), and the engine already draws it textured.

## What the look needs, and from where

| Need | From | State |
|---|---|---|
| UVs on the height mesh | the fork's authoring (decision 3) | missing in the engine |
| Colour from afar, without tiling | the baked colour map | readable once UVs arrive |
| Detail up close: 8 layers blended | a layered material (decision 2) | no engine support |
| Normals and roughness per layer | the fork's network (not authored yet); PBR shading ([plan_pbr_shading.md](plan_pbr_shading.md)) | neither exists |
| Light that holds at kilometre scale | one sun, cascades, the sky; tone mapping | tone mapping missing |
| Clutter drawn at full scale | `PointInstancer`; maybe GPU expansion (decision 4) | cost unknown |
| A textured default view | the proxy tiles: UVs and the baked map, authored in the fork | missing |
| Triangles at full scale | meshes, meshlets, cluster LOD (decision 1) | cost unknown |

## Scope

In:
- Measure Caldera's terrain in the engine, one tile and then all 14 at full detail, clutter on and off.
- The authoring fixes in the Caldera fork: UVs in each tile's own layer, and UVs and the baked map on the proxy tiles.
- The baked colour map drawing on every tile, as the first visible result.
- Decide each row of the table above, and start a plan of its own for each row that needs engine work.

Out (each becomes its own plan when decided):
- The layered material (decision 2).
- PBR shading and tone mapping: [plan_pbr_shading.md](plan_pbr_shading.md).
- GPU-side expansion of `PointInstancer` points (decision 4).
- A heightfield, clipmap or virtual-texture system (decision 1, Deferred with its trigger).
- Physics on the terrain (no physics yet).

## Decisions

### 1. A terrain system, or terrain as meshes

- **A. Terrain stays meshes** (chosen). Caldera and the test world both author terrain as meshes. Meshlets cull them, and cluster LOD
  reduces them with distance. The look comes from the material and the lighting, not from the geometry's representation.
- **B. A heightfield system** (clipmaps or CDLOD, with a virtual texture). It suits continuous, editable or physics-queried terrain. Caldera
  authors no heightfields, so the engine would derive them from meshes. That breaks "authored, not computed" and
  [ADR 65](adr/0065_test_world_over_caldera.md) (the engine adapts to what is authored).

**Locked: A** (2026-11-22). Step 1 reopens it if 14 tiles at full detail don't fit or don't run.

### 2. The layered material

The look up close needs the 8 layers blended, each with colour, normal and roughness, at real-world tiling.

- **A. A bounded set of MaterialX's standard nodes, translated into an engine layered material** (chosen). The packer reads the
  `outputs:mtlx:surface` network when it uses only the nodes the engine supports. The set starts with what the fork's network uses
  (`ND_image_color3`, `ND_image_vector4`, `ND_texcoord_vector2`, `ND_extract_vector4`, `ND_multiply_*`, `ND_add_color3`,
  `ND_UsdPreviewSurface_surfaceshader`), plus `ND_mix_*` and the normal-map nodes once normals are blended. It packs them into a material form of the engine's: up to 8 layers with their texture sets and tiling, and
  their mask channels. A network outside the set is reported, and the universal `outputs:surface` is read instead. This stays generic: it reads
  standard USD and MaterialX, as any scene may author them, and names no dataset.
- **B. MaterialX shader generation** (MaterialXGenGlsl to SPIR-V per material at pack time). This is fully general, but it brings a large
  dependency and a pipeline per material, against the engine's one bindless geometry pipeline per bucket.
- **C. An `ngen` render context**: the fork authors an engine-specific shader (`outputs:ngen:surface`). It is the least work for the engine,
  but nothing else could read it, and other scenes wouldn't benefit.

**Locked: A** (2026-11-22), with B in Deferred. Up close, the blended layers draw. From afar, the layers average out and the baked map's variation takes over: a
blend by distance, decided in that plan.

### 3. UVs authored in a sidecar

- **A. The fork writes `primvars:st` into the tile's own layer** (chosen). `terrain.py` already rewrites the tile's layer to add the
  sublayer. This is an authoring fix, as ADR 65 asks. The sidecar keeps only the material.
- **B. The packer reads primvars from an `over`.** A mesh pack would then depend on more than the file that defines it. That reverses the
  packer's rule (`src/asset/README.md`, "a mesh is packed from the file that defines it") and its cache keying.
- **C. Planar projection in the shader** from world XY needs no UVs. It is a new material input the engine invents, which no USD reader would
  understand.

**Locked: A** (2026-11-22).

### 4. Clutter

The clutter is part of the look, so it has to draw at full scale. Replay per point at 2.5 million points or more may not hold. Without UsdLod,
every prototype also draws at `modelLod = lod0`. The options, decided after step 1:
- **A. GPU-side expansion of points**: the instancer's points go to the GPU as a table, and culling expands them into draws. A renderer plan
  of its own.
- **B. Replay per point, as now**, if step 1 shows it holds.
- **C. Fewer points**, authored in the fork. This changes the data to suit the engine, which ADR 65 rules out unless the data is wrong.

**Open** until step 1's numbers are in. A is the likely outcome.

## Steps

1. **Measure.** Use the Hierarchy window's variant switch ([plan_hierarchy_window.md](plan_hierarchy_window.md)), or a test layer if it
   hasn't landed. Open `caldera.usda` with `st_e` at `full`, then all 14 tiles at `full` with the districts at `proxy`. For each, record:
   - pack time, the triangle and meshlet counts of `height`, and GPU memory (`render`, `memory`, `assets`);
   - frame time with the clutter on and off (the `render` purpose; the `instancers` record for points shown), and the slots it takes in the
     GPU scene (`gpuscene`);
   - with the cluster LOD prototype, if it has landed: the triangles drawn at a fixed camera.

   The numbers go into this plan, under "Measurements", with the script and camera, so a rerun can compare. The 14-tile run is watched for
   memory: GPU buffers on this machine are system RAM (31 GB).
2. **UVs and the proxy surface, in the Caldera fork** (`tools/texturing/terrain.py`). `primvars:st` moves into each tile's own layer. The
   proxy tiles get UVs over the same extent and the baked map as their material. The packer no longer warns for the 14 `height` meshes. The
   network also blends each layer's normal and roughness maps, so Storm shows the target look before the engine's layered material exists.
3. **The baked map draws.** Nothing in the engine changes. Each tile's material resolves to its `st_*_albedo.jpg`, at `proxy` and at `full`.
4. **Lock decision 4, and confirm decision 1,** from the numbers and the first look, with the user. Each row of the table that needs engine work gets its
   plan: the layered material, GPU point expansion if chosen. PBR shading is [plan_pbr_shading.md](plan_pbr_shading.md) either way.

## Visibility

- Steps 1–3 add nothing. Step 1 reads the existing records (`render`, `memory`, `assets`, `instancers`, `gpuscene`) and windows. The terrain
  material in step 3 shows in the Assets window and the texture inspector like any other.
- The plans that step 4 starts state their own records and windows. The layered material, for one, must show each layer and mask in the
  material view from [plan_preview_surface.md](plan_preview_surface.md).

## Verification

1. Step 1's numbers are recorded for one tile and for all 14, each with its script and camera.
2. After steps 2–3, a headless run of `caldera.usda`:
   - the log has no "an over authors geometry" warning for `height`;
   - at `proxy`, the `render` record's textures include all 14 `st_*_albedo.jpg` at 2048×2048;
   - at `full` for `st_e`, a screenshot from a camera above it (recorded with step 1's numbers) shows the coloured ground, not one flat colour.
3. three_cubes and Sponza screenshots stay byte-identical.
4. The look itself is judged by you, against the same camera rendered by Storm (`usdrecord`, which draws the MaterialX blend), at each step
   that changes it.

## Measurements

None yet (step 1).

## Open questions

- Does the cluster LOD prototype land before step 1? Its numbers change decision 1's cost.
- Do the ground patches and road meshes that lie on the terrain need blending into it (decals, depth bias), or does their own material suffice?
  This is answered by the first look in step 3.

## Deferred / follow-ups

- **A heightfield terrain system** (decision 1, B). Trigger: a game needs editable or deformable terrain, physics needs heightfield queries, or
  a world's terrain must stream continuously beyond memory.
- **MaterialX shader generation** (decision 2, B). Trigger: scenes whose MaterialX networks fall outside the supported node set often enough
  to matter.
- **Seams between tiles.** Trigger: visible cracks between tiles at different detail.
