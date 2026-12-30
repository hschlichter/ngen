# 124. Take a light's strength from UsdLux, and light only what the engine can draw

Date: 2026-12-30

## Status

Accepted

## Context

The engine took `color × intensity × 2^exposure` as a sun's strength, as if every light authored `inputs:normalize = 1`. UsdLux's fallback is off, and its
intensity fallback for a `DistantLight` is 50000, so under that rule a sun that omits them would arrive about 15000 times too bright. The editor made a special rule for
an omitted intensity impossible: a clear below the edits layer authors the fallback as a value. Points were about to need the same definition.

## Decision

Henrik locked these on 2026-12-30:

- A light's strength is UsdLux's, with its size counted unless `inputs:normalize` is on. The table is in `src/view/README.md`, "Lights".
- The composer keeps the inputs as authored, with the schema's fallbacks. `interpretLight` is the one place that turns them into the renderer's units.
- A `SphereLight` lights as a point only when it says `treatAsPoint = 1` and has no shaping. A light with a size is reported as unsupported, with its reason.
- A point's falloff stops at its radius, and at 1 cm at least.
- The reference is UsdLux's definition and what a game needs, not another renderer's picture.

Rejected:

- Keeping the old rule: a value and its omission would light differently, and radius would mean nothing for a point.
- A fixed 1 cm clamp: surfaces close to a lamp would get extremely bright.
- Drawing a light with a size as a point: it would look supported and be wrong near the light.

## Consequences

- Assets from other tools light with the strength UsdLux defines for them.
- An unnormalized sun's angle changes its strength. Games should author `inputs:normalize = 1` (`src/world/README.md`).
- Scenes written for the old rule go dark until they get `inputs:normalize = 1`. Those in this repository have it.
- The USD pack format carries `treatAsPoint`: every USD file repacks once (rule version 18).

## Verification

- Sources: [plan_usd_lights.md](../plan_usd_lights.md), UsdLux's `generatedSchema.usda` for the fallbacks.
- Code: `src/view/scenelights.cpp` (`interpretLight`, `distantScale`, `pointScale`), `src/world/worldcomposer.cpp` (the light's inputs, `ignoresLightInput`),
  `src/asset/pack/usd/engineattributes.h`.
- Tests: `lighting_strength`, `lighting_point`, `lighting_local_lights_unsupported`.
