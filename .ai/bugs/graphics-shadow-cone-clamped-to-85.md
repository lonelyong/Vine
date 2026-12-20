# Bug: the shadow camera clamps a spot cone to 85° while the light accepts 90°, so a wide spot lights but never casts

- **Status**: Fixed (2026-12-03, review 41 `V7` / batch `R41-2`). One ceiling, `kMaxSpotConeDegrees = 85` (`Light.hpp`):
  `Light::setInnerConeAngle` / `setOuterConeAngle` clamp to it, and `spotShadowMatrix` clamps its half-angle to the same
  constant, so a cone that lights is always a cone the map covers (at the widest cones the 1.02 margin is eaten by the
  clamp exactly where the light is at zero strength). The ceiling is 85 and not 90 because a 90-degree half-angle is a
  hemisphere whose perspective map would be a 180-degree field of view - a degenerate projection
  (`Camera::setPerspective` validates nothing). Witness:
  `PassChainTest.ASpotAtTheConeCeilingIsAConeItsShadowCameraCovers` (an 88-degree request states the ceiling, and a
  receiver just inside the light's OWN cone projects inside the fit; a 90-degree request states the same ceiling). The
  GPU path is exercised through the recipe's directional cases (`ShadowTest`); the fit is the cause this record fixes.
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics`
- **Files**: `src/viz/graphics/src/ChainPresets.cpp` (the shadow pass' light camera),
  `src/viz/graphics/src/Light.cpp` (`outer_cone_degrees_`'s clamp), `sdk/vine/graphics/Light.hpp`

## Symptom and impact

`Light::setOuterConeAngle` accepts up to 90°, and the shading uses the stated cone, so a spot with an
88° outer angle lights the hemisphere it describes. The shadow pass builds its perspective camera with
`std::clamp(light.outerConeAngle() * 1.02, 0.5, 85.0)`, so the map covers only the inner 85°: the ring
between 85° and 88° is lit by a light that can never receive a shadow, and the shadow's edge does not
match the light's edge.

85° is not a device limit and not a projection limit: a perspective shadow camera with a 90° half-angle
(180° field of view) is degenerate, but the light's own ceiling is 90°, so the fit's ceiling is a second,
smaller rule invented in the fit.

## Root cause

Two ceilings for one fact: the light states what a cone may be, and the shadow fit states a different
maximum. The `* 1.02` margin is a separate, legitimate guard (it keeps the receiver inside the map), but
it is applied BEFORE the clamp, so even a 90° light is cut to 85°.

## Suggested fix

Clamp to the light's ceiling (90°), not to 85°, and let the 1.02 margin fit inside a valid perspective
field of view (91.8° is valid). If a smaller ceiling is genuinely needed for shadow-map quality, state it
once - either lower `Light`'s maximum to the same number or put the limit in a named constant both read -
so "the lit cone" and "the shadowed cone" cannot disagree.

## Verification plan

- `tests/test_vk/ShadowTest.cpp`: a spot with an 88° outer angle, a receiver at about 87° off the axis,
  one frame with and one without the shadow pass; the receiver's colour differs (it is dimmed) today the
  difference is zero because the camera never saw it.
- A second case at the light's maximum (90°) pins the boundary.

## Design constraints

Touches **G1** (one fact, two ceilings) and **G4** (the light's stated cone is part of its contract with
the picture).
