# Bug: the deferred path's background colour has two owners, so the same scene presents two different blacks

- **Status**: Fixed (2026-12-03, review 41 `V6` / batch `R41-2`). One owner: the LIGHTING PASS' clear. The deferred
  lighting program writes nothing where the G-buffer's write mask says no geometry was drawn (`discard` replaces the
  literal `vec3(0.06)`), so the attachment keeps the pass' clear value - alpha included, the same answer a forward pass'
  untouched pixel gives - and the recipe states that clear (`clear_enabled = true` on the lighting pass in BOTH shapes:
  the window pass and the composite writer), which is what makes it honoured on every frame rather than only when the
  target is fresh. No block, binding or ABI changed: the value never enters the shader. Witnesses:
  `VkDeferredTest.ABackgroundPixelKeepsTheLightingPassesClearColour` (the corner reads the pass' stated opaque black; a
  stated `(0.2, 0.4, 0.6)` reads its bytes; the lit centre is unchanged) and
  `RenderAreaTest.TheAreaDoesNotTouchTheClearPolicyOfItsPicture` (the deferred picture pass states the clear it owns; the
  area invents nothing).
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics` (built-in programs) + `src/plugins/gfx_backend_vk`
- **Files**: `src/viz/graphics/shaders/builtin_deferred_lighting.frag` (the background branch),
  `src/viz/graphics/src/RenderPass.cpp` (`kDefaultClearColor`), `src/viz/graphics/src/BuiltinPipeline.cpp`
  (`buildDeferredPath` / the composite)

## Symptom and impact

A pixel no geometry wrote is shaded by the forward path as the pass' clear colour - `Color(51, 51, 51)`
converted to linear, about 0.0331 - and by the deferred path as the lighting program's literal
`vec3(0.06)`, about sRGB 68. Switching `ShadingPath` therefore changes the background as well as the
shading, and a host that states its own `clear_color` sees it in forward and not in deferred.

The difference is 18 steps of an 8-bit channel, i.e. visible side by side, and it is the kind of
difference a screenshot comparison attributes to the wrong pass.

## Root cause

The deferred composite is a full-screen pass that writes EVERY pixel, including the ones the G-buffer says
nothing was drawn in; the background branch therefore picks a colour inside the shader. The clear colour
lives in the attachment policy (`RenderPass::clearColor`, `PassDesc::clear_color`) and never reaches the
lighting program. One fact (the picture's empty colour) has two owners: the pass that clears and the
shader that shades.

## Suggested fix

One owner: the pass' clear colour. State it where the full-screen program can read it (the existing
parameter block gains the value, or the composite clears the background first and the shader outputs
alpha 0 there), and delete the literal. The path that does not need the value (forward) keeps reading the
clear directly; both paths then answer from the same declaration.

## Verification plan

- `tests/test_vk/DeferredTest.cpp`: one frame on each path with `clear_color = (0.2, 0.4, 0.6)`, read the
  same background pixel, assert equality within the store's precision. Today the deferred pixel is 0.06
  linear and the forward pixel is the stated colour.
- A second case with the default clear pins `#333333.toLinear()`, so the default is not silently changed
  by a future edit of the constant.

## Design constraints

Touches **G1** (one fact, two owners), **G4** (the host's stated clear is part of the pass' contract) and
**G12** (the picture a path produces should be readable from the declaration, not from the shader text).
