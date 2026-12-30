# 119. Pack each texture form as an independent asset

Date: 2026-12-29

## Status

Accepted

## Context

The [packer contract](0038_one_packer_program_per_type.md) lets a job write several outputs.
Colour, data and normal textures need different mip filters.
For Sponza, packing all three forms of each image increased the packed size from 8 GiB to 24 GiB.

## Decision

The project owner chose one job per requested form after the Sponza measurement.

- A rule lists the fragments that name independent forms. The server rejects other fragments for that rule.
- The full asset ID identifies the job, output and cache record. The source path excludes the fragment so all forms track the same file.
- Rules without forms keep the secondary output contract. A USD layer and its meshes and materials still share one job.

Rejected: writing every form on the first request saves a decode when two forms share a source.
It also triples storage even when the scene uses only one form per image.

## Consequences

The cache stores only the requested forms. A source change invalidates each form independently.
A request for another form of the same image costs another decode.

## Verification

- [PBR shading plan](../plan_pbr_shading.md): the texture cache measurement and the decision.
- `AssetServer::pack` and `runPacker` in `src/asset/server/assetserver.cpp` separate job identity from source path.
- `materialTextureId` in `src/asset/pack/scenepack.cpp` selects the same form for the view and `ngen-pack`.
- `material_cutout` checks two forms of one image. `material_base_colour` checks UNORM texels. `material_pbr_unsupported` checks both data IDs.
