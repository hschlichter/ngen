# 123. Light a view with the scene's lights only; preview lighting is an explicit switch

Date: 2026-12-30

## Status

Accepted

## Context

The view added a default sun to a scene without a distant light, and the renderer lit faces out of the sun with a hemisphere fill when there was no
[dome](0079_dome_light_sky_and_irradiance.md). A room with one lamp got a sun, and an author could not tell the engine's light from the scene's. Two places
chose a light independently: the main thread for the shadow cascades, the renderer for shading.

## Decision

Henrik locked these in the plan and on 2026-12-30:

- Scene mode is the default in a window and in a hosted view. Only the lights the scene authors contribute. Without any, a surface is black in the lit view.
- Preview is `render.lightingMode preview`: the former default sun and hemisphere fill, in place of all of the scene's lighting, the dome included.
  A second sun on top would make the inspection light depend on the scene.
- The switch belongs to the view. It makes no edit and no undo entry, and the scene's lights stay placed and follow edits meanwhile.
- `resolveLights` decides a frame's lighting once, on the main thread. The cascades, the lighting pass, the gizmos and the records read that one result.
- A scene without lights offers the switch in the view and never takes it by itself.

Rejected:

- An automatic preview for scenes without lights: a scene would change its look when its first light is authored, and a missing light would go unseen.
- A preview rig as prims in a session layer: it would show in the stage, the history and the saves.

## Consequences

- What a scene looks like is what it authors, and a missing light is seen at once.
- A scene without lights is black until someone turns preview on. That includes most of the scenes under `assets/tests/`.
- A frame without a shadow caster is a complete state: no cascades and no shadow draws, not a fallback sun.

## Verification

- Sources: [plan_usd_lights.md](../plan_usd_lights.md), `src/view/README.md` ("Lights").
- Code: `src/renderer/framelights.cpp` (`resolveLights`, `previewSun`), `src/view/viewframe.cpp` (`fitCascades`), `src/ui/lightswindow.cpp`
  (`drawLightingMarker`), `src/editor/editortoolpanes.cpp` (`drawViewToolbar`).
- Tests: `lighting_modes`.
- Differs from plan: the resolved lights travel in the snapshot alone. `SceneChanges` only says that they changed.
