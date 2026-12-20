# Bug: the light overflow is never reported, although the header and the design page promise one report per episode

- **Status**: Fixed (2026-12-03, review 41 `V5` / batch `R41-2`). The recorder is the party that packs the block, so it
  answers the two counts (`ContentDraw::LightCounts`): the enabled non-ambient lights the draw announced, and how many of
  them `packLightBlock`'s count says the block represents (an announced ambient light sits on neither side - it fills the
  ambient field - and a positional light nobody placed lands in the difference like one the block had no room for).
  `Device` reports ONE `ChannelIgnored` per driver episode (`FrameDriver::lights_report`, re-armed by a frame whose draws
  all fit) with the new code `vk.content.lights_ignored` and a sentence naming carried / announced / capacity.
  It is NOT a refusal: the draw is recorded and `content_refused` stays clear, so a persistent overflow cannot hold the
  refused-content episode open. Witnesses: `VkContentDrawTest.ALightOverflowIsReportedOncePerEpisode` (ten typed lights
  plus one ambient: one Warning naming "8 of the 10" and "8 slots"; the second frame none; eight lights end the episode;
  the next overflow reports again; `ContentSkipped` stays 0) and `LightBlockTest.OnlyEightLightsGetSlots` (the SDK half:
  ten announced, eight represented).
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
