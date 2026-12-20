# Bug: a transient without an extent is built in logical pixels, while the declaration states device pixels

- **Status**: Fixed (2026-12-02, review 41 `V3` / batch `R41-1`). `EngineFrame::deviceSize()` is the one
  logical-to-device conversion of a frame's area (`toDeviceSize`, truncating like the rest of the module), and both
  `SessionShape::resolveTransientTarget` and `buildFrameValue`'s pass draw size read it - so "the frame's area" means
  device pixels everywhere a size is stated.
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics`
- **Files**: `src/viz/graphics/src/EngineCompile.cpp` (`SessionShape::resolveTransientTarget`),
  `src/viz/graphics/src/EngineFrame.hpp` (the area's size), `sdk/vine/graphics/Target.hpp` (`Extent`),
  `src/viz/graphics/src/BuiltinPipeline.cpp` (`offscreenExtent`, the recipe's own rule)

## Symptom and impact

A pass declares `Target::transient("blur")` with no extent, meaning "the frame's area". On a surface with
`pixel_ratio = 2` the target is built at the LOGICAL size, i.e. half the device extent every other
off-screen path uses. Every texel then covers two device pixels; the picture is soft, and no diagnostic,
counter or size comparison says why.

The built-in recipe does not hit it because `offscreenExtent` multiplies by the ratio, and `PassChain::resize`
does the same for a named target; the transient path is the one that forgot, so the inconsistency appears
only for a host-declared transient.

## Root cause

`EngineFrame::width` / `height` are documented LOGICAL pixels (the surface the frame was laid out on);
`Target::extent` is documented DEVICE pixels; `resolveTransientTarget` uses the former for "unset". The
same function's compile already computes `device_width` / `device_height` from `frame_->pixel_ratio` for
the picture-shape check, so the unit conversion exists in the same unit of work.

## Suggested fix

Use the device extent the frame was laid out on - the compile's own `device_width` / `device_height`, or a
device-extent field beside the logical one so the conversion is made once at the frame's head - and keep
the 1x1 fallback for an unsized surface. The rounding must be the one `PixelGeometry.hpp`'s
`toDeviceSize` uses, so a transient and a pane cannot disagree by a texel.

## Verification plan

- `tests/test_graphics/FrameResourcesTest.cpp` / an engine compile case: a frame with
  `pixel_ratio = 2`, a logical 320x200 area and a transient with no extent resolves a 640x400 target.
  With the ratio ignored the target is 320x200 and the case fails.
- A second case at `pixel_ratio = 1.5` pins the rounding (the same result as `toDeviceSize`).

## Design constraints

Touches **G4** (the unit is in the type but not in the code that reads the type), **G10** (a half-size
target is a silent quality cut, paid on every frame) and **G12** (two conversions of one fact in one
compile path).
