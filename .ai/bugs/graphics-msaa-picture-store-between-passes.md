# Bug: a multisampled picture's sample buffers are stored DontCare by every pass, and the next pass Loads them

- **Status**: Fixed (2026-12-02, review 41 `V1` / batch `R41-1`). The frame head settles one fact over its CLAIMED
  passes - "a later pass writes the same target" (`PassTarget::hasLaterWriter`) - and `TargetObjects::beginPass`
  states the `picture` / `depth_picture` roles only for the last writer (`resolvesSampleBuffers`). Every earlier pass
  therefore stores its sample buffers (its own layout records too), and the tail's resolve is still the only reader,
  so its `DontCare` store is still earned. No seam field was added: the fact is derived from the compiled frame value,
  because a new `FrameDescription::Pass` field is a layout change and would bump `VN_RENDER_BACKEND_ABI_VERSION`.
  Witnesses: `AttachmentOpsTest.OnlyTheFramesLastWriterResolvesTheSampleBuffers` (the rule; the old rule reddens it),
  `AttachmentOpsTest.AResolvedRoleDoesNotStoreItsSampleBuffers` (what the instance states, read through a stub table),
  `VkMsaaTest.ASecondPassIntoOneMultisampledPictureKeepsWhatTheFirstDrew` (the pixels: red corner, triangle centre) and
  `PassChainTest.TheForwardRecipesThreePassesShareOneMultisampledPicture` (the shipped recipe IS three passes into one
  picture, so the defect was reachable from it and not only from a hand-built frame).
- **Residual (fixed 2026-12-29)**: a later FRAME's first pass still LOADed the samples the previous frame's last writer
  discarded, because the load asked `PassTarget::holdsPicture()` (the set's frame-spanning `fresh` flag); that half was
  backlog `T89`, closed with a frame-scoped write ledger (`FrameRecording::targetWritten` / `noteTargetWritten`) read by
  `FrameDriver::recordPass` for multisampled sets. Witness:
  `VkMsaaTest.AFirstPassOfAFrameDoesNotLoadSamplesAnEarlierFrameDiscarded`.
- **Found**: 2026-12-02
- **Module**: `src/plugins/gfx_backend_vk` + `src/viz/graphics`
- **Files**: `DynamicRendering.cpp` (`beginRendering`), `TargetObjects.cpp` (`beginPass`), `Device.cpp`
  (the `preserve` / `resolveAttachmentOps` call), `BuiltinPipeline.cpp` (`buildForwardPath`),
  `tests/test_vk/MsaaTest.cpp`

## Symptom and impact

With `BuiltinPipelineDesc::samples > 1` and a background or transparent scene, the recipe declares three
passes into ONE multisampled `picture` (`main`, then `background`, then `forward_transparent`). The first
pass resolves into the single-sampled picture and stores the sample buffers `DontCare`; the next pass
loads those sample buffers (its `clear_enabled` is false, so the group rule answers `Load`). What the
second pass blends onto is therefore undefined content, not the first pass' colour.

An immediate-mode driver usually keeps the bytes anyway, so a desktop run looks right and the suite stays
green: `MsaaTest`'s fixture is a single pass. A tiler, or any driver that honours the store op, loses the
first pass' colour and the depth it wrote (the depth survives, because an unread multisampled depth keeps
`Store`), so the background/transparent content lands on garbage.

## Root cause

Two rules answer two halves of one question, and neither sees the frame:

- the STORE is derived per pass: `DynamicRendering::beginRendering` sets
  `colour_resolved = !attachments.picture.empty()` and stores `DontCare` whenever it is true.
  `TargetObjects::beginPass` fills `attachments.picture` with the resolve target for EVERY pass of a
  multisampled target, so the condition is true on every pass, not only the last one;
- the LOAD is derived per target: `Device.cpp` passes `preserve = target.holdsPicture()`, true for a
  later pass, and `resolveAttachmentOps` turns "keep what is there" into `LoadOp::Load`.

The fact both rules need - "is this pass the last writer of this target in this frame" - is a property of
the compiled frame (the engine knows the pass order and the target each pass writes), not of a single
`beginRendering` call. The backend currently assumes "a resolving pass is the last writer", which the
forward recipe violates.

## Suggested fix

State the last-writer fact where the frame is compiled and let the store rule read it. One shape: the
plan/`FrameDescription` pass entry carries "nothing later loads this target" (derived from the execution
order and the declared target identities), `Device` hands it to `resolveAttachmentOps`, and the store
downgrade happens only for the last writer. A second shape - resolve once at the tail into the picture -
is the same fact stated as a scheduling rule. Do not special-case `isMultisampled()` in the backend: the
rule is "a store may be dropped only when nothing later reads it", and it holds for a single-sampled
target with a later `Load` too.

## Verification plan

- Unit (`tests/test_vk/AttachmentOpsTest.cpp`): a non-last pass into a target with a resolve states
  `StoreOp::Store`; the last writer states `DontCare`. This fails today for every pass.
- Device (`tests/test_vk/MsaaTest.cpp`): one 4× target, pass A clears red, pass B (`clear_enabled=false`)
  writes a triangle that covers part of it, read back the resolved picture: the uncovered pixel is still
  red. On lavapipe the pixel may pass before the fix, which is why the unit case is the red-first one.
- Recipe-level: `buildForwardPath` with `samples = 4`, `background` and `transparent` both stated, one
  frame, assert the background is drawn over the opaque picture and not over undefined samples.

## Design constraints

Touches **G1** (two rules answer "may this be discarded", so the answer is not one), **G10** (the
`DontCare` is a real bandwidth saving on a tiler, but it has to be earned by a frame fact, not assumed)
and **G11** (the defect is invisible on the development driver and shows only as a wrong pixel on
another).
