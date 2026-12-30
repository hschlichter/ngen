# Scene types

The plain types the renderer and ngen-view share for what is drawn. No USD, no runtime scene: the runtime scene is the World
(`src/world/README.md`), which ngen-view flattens into these (`src/view/README.md`). The USD scene that used to live here is in
`src/editor/` (`src/editor/README.md`).

![ngen-view's ViewScene keeps its meshes, materials and textures in AssetLibraries by handle and hands them to the renderer as SceneChanges, with Transform, AABB, Frustum and Ray as the vocabulary both sides share.](../../screenshots/scene_overview.svg)

The view passes the UV transform and the independent colour and opacity scales and biases to the renderer in `MaterialDesc`.
The same descriptor carries roughness, metallic, occlusion and index of refraction (IOR).
The scalar maps select individual channels. The normal map uses RGB.
The view sets `TextureDesc::form` from the asset ID and packed format. It uses `generated` for textures that have no source file.
The renderer keeps this value after it releases the upload data.

`MaterialDesc::bindings()` lists the texture handles and wrap modes for scene retention and GPU slot allocation.
The renderer converts IOR to dielectric reflectance at normal incidence (F0).
These values belong to the material instance. Two instances can use the same texture handle with different sampling parameters.

The `baseColorAddress` and `opacityAddress` fields of `MaterialDesc` select repeat, clamp or mirror separately for S and T.
The two inputs can share one `TextureHandle` with different address modes.

| Files | What |
|---|---|
| `assetlibrary.h` | `AssetLibrary`: entries kept across rebuilds by key (an asset id), immutable, with handles never reused; new content is a new entry |
| `mesh.h` | `MeshDesc` (vertices, 32-bit indices, submesh ranges, the meshlets with their vertex indices and triangles, which the renderer draws, `doubleSided`) and `MeshLibrary`, one per mesh asset, keyed by `MeshHandle` |
| `material.h` | `MaterialDesc` (base colour factor and texture, the cutout opacity: threshold, constant, channel, its texture or the base colour's), `TextureDesc` (its format: RGBA8 sRGB or UNORM with every level, or a dome's RGB9E5 sky with irradiance or its seven reflection levels), `MaterialLibrary` and `TextureLibrary` |
| `scenetypes.h` | `Transform` (position, rotation, scale, as the gizmos edit it), `AABB`, `Frustum`, `Ray`, and `LightDesc` (only the unbuilt editor uses it) |
| `scenehandles.h` | the 1-based handles: `MeshHandle`, `MaterialHandle`, `TextureHandle`, `PrimHandle` (a light's or the sky's prim; an instance holds its prim as a plain index), `LayerHandle` (only the editor's) |
