# Bug: the light overflow is never reported, although the header and the design page promise one report per episode

- **Status**: Open
- **Found**: 2026-12-02
- **Module**: `src/plugins/gfx_backend_vk` + `src/viz/graphics`
- **Files**: `src/plugins/gfx_backend_vk/src/internal/ContentDraw.cpp` (four `(void)packLightBlock(...)`
  calls), `sdk/vine/graphics/LightAbi.hpp` (`kMaxLights`'s note, `packLightBlock`'s `@return`),
  `.ai/design/graphics-scene.md` (the scene's light note), `sdk/vine/graphics/RenderDiagnostic.hpp`
  (`ChannelIgnored`)

## Symptom and impact

A scene announces more typed lights than the block has slots (9+ today). The draw represents the first
eight and silently drops the rest: the picture is darker than the scene, and neither the diagnostics nor a
counter says a light was left out. A host that lights a product with nine lamps cannot tell why the ninth
does nothing.

The contract is explicit twice: `kMaxLights`'s note says "the extra ones reported (a `ChannelIgnored`
warning, once per episode - a backend reports the difference `packLightBlock` returns)", and
`graphics-scene.md` repeats it. `ChannelIgnored` has no producer anywhere in the tree (the enum member and
the two documents are its only occurrences), so the promise has no mechanism.

## Root cause

The four draw sites discard the return value (`(void)vn::graphics::packLightBlock(...)`), and no other
layer compares the announced count with the packed count. The packer itself is correct: its return counts
every announced light the block represents, including an announced ambient (the synthesized 0.15 fill is
the only thing excluded).

## Suggested fix

At the two real draw sites (the content block and the full-screen block), compare the number of announced
typed lights with the returned count minus the announced ambient, and report one `ChannelIgnored` per
episode through the diagnostic's existing episode rule. No new API and no new category: the count and the
category already exist, and the sentence names how many were dropped and the slot count.

## Verification plan

- `tests/test_graphics/LightBlockTest.cpp`: ten typed lights, no ambient - `packLightBlock` returns 8 and
  the announced count is 10, so the difference is 2 (pins the arithmetic the report uses).
- A backend case (or the existing content-draw fixture): the same ten lights draw one frame and report one
  `ChannelIgnored`; the second frame reports none (the episode rule); dropping to eight announces none.

## Design constraints

Touches **G4** (a documented answer that no code produces is a false contract), **G11** (a dropped light is
invisible in the picture and in the log today) and **G8** (the mechanism to add is the comparison, not a
new light-selection API - that is `S7`).
