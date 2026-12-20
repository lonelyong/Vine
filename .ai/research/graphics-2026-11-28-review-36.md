# Review 36 — the full-screen ABI's depth slot: declared by three sentences, bound by none

Dated: 2026-11-28. Non-authoritative: this page records the review that produced the current design; the normative
text is `.ai/design/graphics-rendering.md` F13 / F14, `.ai/design/vk-backend.md` §3.1.6 and
`gfx_backend_vk`'s `ContentAbi.hpp` / `ContentDraw::FullscreenSource`.

Scope: the full-screen ABI's sampler binding list - which picture a fragment stage reads at binding N - read as ONE
RULE against the shipped backend, after review 35 closed the frame table's cost join. The entry point was the
least-examined files sweep (`.ai` mentions per source file) and then the binding table itself, because "what does a
full-screen program actually receive" is answered in four places (a constant, a set layout, a recorder and three
design sentences) and nowhere in one.

## 1. The defect

`kFullscreenSamplerBindings` is 5. Its comment said "the canonical G-buffer's four colour attachments **and its
depth**", `graphics-rendering.md` F14 said "Source colour attachments occupy 0..C-1, **depth follows**", and
`ImageSource` said a full-screen draw "binds the produced source's attachments (**and its depth**) first". The
recorder filled slots 0..N-1 from `TargetObjects::color_views` and set every remaining slot - the depth's included -
to the 1x1 white stand-in. The layout comment in `ContentCaches.cpp` even read "the source's colour attachments at
0..4", a fifth answer to the same question.

**Measured (2026-11-28).** A 64x64 RGBA8 + D32F source is cleared and one triangle writes device depth 0.25 (clip
z = 0.5 under reverse-Z). A full-screen copy at binding 1 of that source answered **r=255 g=255 b=255 a=255** in
both the triangle and the uncovered corner: the stand-in, not the picture. Every counter read healthy and no
diagnostic was emitted - the stand-in is a valid 1x1 image, so the picture is simply wrong.

The trigger is the first host full-screen program that reads the source's depth: a depth preview, an SSAO or fog
pass, a depth-based outline. The SDK already promises the capability in three places (`ImageSource`'s
"every colour attachment, plus its depth while that one is sampleable", `ImageRef::Kind::Depth`, and F14), and the
engine's own tests declare `byImage(depth_image)` inputs at the mock level, so the promise was reachable.

## 2. Witness

`VkDeferredTest.AFullscreenProgramReadsTheSourceDepthAtTheBindingAfterItsColours` (tests/test_vk/DeferredTest.cpp):

1. one-colour + D32F source, written by a TestAndWrite pass (a triangle at clip z = 0.5 and a depth clear), then a
   full-screen copy of **binding 1** - `C = 1`, so "depth follows" means binding 1;
2. the source's depth is read with `readDepthImage` and the copied pixel must be `(byteOf(depth), 0, 0, 255)`,
   because sampling a depth image with a plain sampler answers `(d, 0, 0, 1)`; the uncovered corner must be 0;
3. the frame runs TWICE, so the second one has to state where the depth picture comes back to (the layout round
   trip the colour pictures already pin);
4. a second block repeats it on the canonical FOUR-colour G-buffer through binding 4 - the slot is "after the
   colours", not a fixed number;
5. a driver-message sink asserts the frame is legal-or-not clean (the instrument the validation layer reports on).

Red-first: **r=255 g=255 b=255 a=255** at both blocks (the stand-in), against a source depth of 0.2500. Green after
the fix: **r=64 g=0 b=0 a=255** on both frames and both sources (`byteOf(0.25) == 64`), corner `(0,0,0,255)`.

## 3. Fix

- `ContentDraw::FullscreenSource` gains `depth_view` - the source's sampleable depth picture
  (`TargetObjects::depthPictureView()`, null for a colour-only or borrowing target) - bound at binding
  `views.size()` when the ABI has a slot left (a source with `kFullscreenSamplerBindings` colours fills every
  binding itself).
- `Device`'s full-screen source construction fills it, and the source-sampling loop moves the depth picture to the
  sampled layout before the pass begins, through the same per-image verb the shadow map uses
  (`transitionDepthPicture`) and with the same rewind-log entry (`MovedLayout{depth_picture = true}`), so a frame
  that never reaches the queue puts the record back exactly.
- The constant, the set-layout comment, F13 / F14 and the backend page now state the same rule. F13's "narrow
  binding" and F14's "imported sources fill the remaining bindings" were the RETIRED reference backend's mechanism
  and are corrected in the same pass: the declaration names the wiring identity, the program's binding picks the
  texel, and an imported texture of a full-screen pass is not bound today - recorded as **`T82`** (with the fix
  shape: one declared slot order, a public ABI decision).

No public signature changed: `FullscreenSource` is plugin-internal, and `kFullscreenSamplerBindings` states what it
always said.

## 4. Mutations (each run separately, restored by rewriting, `grep MUTATION` 0)

| arm | mutated | result |
|---|---|---|
| A | the recorder never binds `depth_view` (`slot == depth_slot -> VK_NULL_HANDLE`) | **red** - both blocks read the white stand-in again, the pre-fix picture |
| B | the depth picture is bound but never moved to the sampled layout | **red through the driver sink**: `vkCmdDraw(): Cannot use VkImage ... SHADER_READ_ONLY_OPTIMAL ... doesn't match the previous known layout VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL` (`VUID-vkCmdDraw-imageLayout-00344`); the pixels alone stayed green on lavapipe, which is why the sink is part of the witness |
| C | the depth slot is hard-coded to 1 instead of `views.size()` | **red** only on the four-colour block (binding 4 read the stand-in) - the pair of blocks pins the arithmetic in both directions |

Arm B is the one that taught the instrument: a layout record that disagrees with a descriptor is not a picture fact
on a tolerant driver, so the witness carries the layer's own sentence.

## 5. Examined, no further finding

- `ContentDraw::record`'s content path samples material textures only; the declared produced inputs of a content
  pass are ordering/lifetime facts there, which is why F13's narrowing had no consumer left to break.
- A source whose depth is BORROWED (`RenderTarget::shareDepth`) answers a null `depthPictureView()`, so it is never
  bound; the lender's record is the one a shader's sampling moves, and the lender itself is the sampling source.
- `TargetObjects` creates the depth picture with `SAMPLED` usage in both shapes (single-sampled depth, multisampled
  resolve), so the binding never asks for a capability the image lacks.
- The shadow path already sampled a depth picture with a plain sampler, so the sampler/binding combination was not
  new - only the slot was missing.

## 6. Gates

Build 0 errors / 0 warnings; `test_vk` **273/273** (48 suites, +1 case), `test_graphics` untouched and green;
`grep -rn MUTATION src/ tests/ scripts/` 0; doc gates after the `.ai` edits (numbers in the session log,
`.ai/memory/graphics.md`).
