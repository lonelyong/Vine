# Review 37 — a full-screen pass' declared imports: three promises, one slot order

Dated: 2026-11-28. Non-authoritative: this page records the review that produced the current design; the normative
text is `.ai/design/graphics-rendering.md` F13 / F14, `.ai/design/vk-backend.md` §3.1.6 and `gfx_backend_vk`'s
`ContentAbi.hpp` / `FrameHead::DrawPlan` / `ContentCaches::resolveImports` / `ContentDraw::recordFullscreen`.

Scope: the half review 36 recorded as backlog `T82` and did not decide — what a full-screen pass' `byTexture`
declaration binds — read as ONE rule against the shipped recorder, after the depth slot closed the "what does a
full-screen program receive" question for the source's pictures.

## 1. The defect

Three SDK statements said the import is sampled:

- `FullscreenPass::resolveInputTextures`: "Imported textures in the same input list are bound at the sampler
  bindings the program declares beyond the source's attachments";
- `ImageSource`'s imported note (before review 36 corrected one sentence of it);
- the SDK's own case `PassChainTest.AFullscreenPassKeepsImportedTextureInputsForItsProgram`, whose comment names
  binding 1 as the imported texture's slot.

The shipped recorder had no slot for any of it. `recordFullscreen` built its five sampler slots from the source's
colour views, the depth picture and the 1x1 white stand-in, and never looked at the pass' inputs; the frame head
resolved the pass' inputs only for producer edges and the shadow search. **Measured (2026-11-28)**:

| block | declaration | sampled (before) |
|---|---|---|
| a one-colour source, no depth | green texel as the pass' `ImportedTexture` | `(255,255,255,255)` — the stand-in |
| the same behind a D32F depth picture (import at 2) | same | `(255,255,255,255)` |
| the four-colour G-buffer + one import (no room) | same | the draw ran, nothing was reported |

The third row is the quieter half: an ABI span with no room for a declaration dropped it without a word, which is
the class of defect reviews 33–36 keep finding at this seam (a capability stated by a constant and unreachable
because the recorder decides what is bound).

The trigger is the first host full-screen effect that needs a LUT, a noise or a mask texture — exactly the K8-era
post-processing shape the shipped demo will grow. `G8` does not gate this: the capability is already declared by the
SDK (the input list accepts it, the docs promise it, the SDK case states its binding), so the fix is to make the
declaration mean what it says, not to add a new capability.

## 2. Witness

`VkDeferredTest.AFullscreenProgramReadsItsImportedTextureAfterTheSourcePictures` (tests/test_vk/DeferredTest.cpp),
four blocks around one 1x1 green texel and one 2x2 edge texture:

1. a colour-only source (one colour attachment, no depth): the import is declared and the program copies binding 1 -
   `C = 1`, so the first binding after the picture set is 1;
2. a source that attaches D32F: the depth picture takes binding 1 (review 36's rule), so the import moves to
   binding 2 - the slot is the picture set's answer, not a constant;
3. a declared `ClampToEdge` sampler sampled at uv (1.25, 1.25): the declared state reads an EDGE texel (green), while
   the backend's default (Repeat) wraps to texel 0 (red) - the sampler state belongs to the INPUT (`F12`);
4. the canonical G-buffer (four colours + depth) with one import declared: no binding is left in the five-sampler
   span, the draw still runs (its program reads attachment 0), and the dropped import is reported once
   (`vk.content.screen_import_skipped`).

Red-first: blocks 1 and 2 read `(255,255,255,255)`, block 4 counted 0 reports. Green after the fix: blocks 1 and 2
read `(0,255,0,255)`, block 3 reads the edge texel `(0,255,0,255)`, block 4 counts exactly one report.

## 3. Fix

- **The value the head resolves**: `FrameHead::DrawPlan` gains `imports` (a `SlotBinding` array) and `import_count`.
  `ContentCaches::resolveImports` walks `FrameDescription::Pass::inputs`, takes the `ImportedTexture` entries in
  declaration order, and for each: uploads it through `ContentImages::viewFor` on the frame's command buffer (the
  head, because a buffer-to-image copy is not legal inside a rendering instance), borrows the image entry for the
  frame (`builds.borrow`), and builds the declared `Sampler` when the input names one (else the backend's input
  sampler). A texture that is not complete, or one the cache cannot serve, is an ABSENT SLOT (the material path's
  rule) and the refusal names the cause.
- **The one slot order**: `recordFullscreen` places `plan.imports[i]` at
  `first_import + i`, `first_import = views.size() + (depth_view != VK_NULL_HANDLE ? 1 : 0)` - the source's colour
  attachments at 0..C-1, its sampleable depth picture at C, the pass' imports after them. A declaration past
  `kFullscreenSamplerBindings` is reported (`vk.content.screen_import_skipped`, the fifth member of the frozen
  `vk.content.screen_*` family) instead of vanishing; the draw that could run still runs.
- **The registration**: `ContentRefusalCause::FullscreenImportSkipped` maps to the new code (the switch has no
  `default`, so the enumerator and the registry move together), and `scripts/diagnostic_codes.txt` registers it.
- **The statements**: `PassDesc::inputs` no longer says "in binding order" (which was true for neither kind: a scene
  pass' material textures come from the draw's material); it states the declaration order and that a full-screen
  pass' imports bind in it. `FullscreenPass::resolveInputTextures`, `ImageSource`'s imported note, `ContentAbi.hpp`
  and `ContentDraw::FullscreenSource` state the same order; `graphics-rendering.md` F13 / F14 / T4 and
  `vk-backend.md` §3.1.6 do too. Two stale `planScreen` spellings (T57 renamed the verb) and the "four
  `vk.content.screen_*` codes" count are corrected in the same pass.

No public signature changed (`FrameHead`, `ContentCaches`, `ContentDraw` are plugin-internal; the SDK headers moved
comments only), so `VN_RENDER_BACKEND_ABI_VERSION` stays `4u`.

**Closed**: backlog `T82` is deleted. Its second half — `byImage` does not narrow — is the DESIGN (the declaration
names the identity the frame orders and reports; the PROGRAM's binding picks the texel, which every in-tree preview
relies on through `fullscreenCopyProgram(n)`), now stated where the list is declared rather than tracked as a gap.

## 4. Mutations (each run separately, restored by rewriting, `grep MUTATION` 0)

| arm | mutated | result |
|---|---|---|
| A1 | the head resolves the import but never sets `present` | **red** — blocks 1/2/3 read the stand-in; block 4 stays green, because the report is the head's count, a separate guard |
| A2 | the head never calls `resolveImports` | **red** — all four blocks, block 4 included (no report without the resolved count) |
| A3 | `first_import` pinned at 1 instead of following the picture set | **red** on block 2 (the depth branch takes binding 1, the import reads the stand-in) and block 4 (1 + 1 fits, so no report); blocks 1/3 stay green |
| A4 | the declared sampler state is ignored (the input sampler is used) | **red** on block 3 only: uv 1.25 wraps to texel 0, `(255,0,0,255)` |

The shape of the battery is the point: one happy binding cannot tell "the import is bound" from "the first slot is
bound", so block 2 moves the slot with the picture set, block 3 varies the declaration's state rather than its
identity, and block 4 is the span's own limit.

## 5. Examined, not changed

- **Narrowing** (`byImage(img#2)` binding only that image) was the other recorded half of `T82`. It would change the
  meaning of `C` for every existing program (the demo's four G-buffer previews each declare one image and sample the
  binding equal to its attachment index), and no consumer relies on it. The declaration's grain stays wiring +
  reporting, the program's binding stays the texel picker (`F13`).
- **A larger span**: `kFullscreenSamplerBindings` is 5, and the canonical G-buffer fills all five, so an import next
  to a full G-buffer source has no binding. Growing the span (bindings past the existing five, or a second set)
  changes the set layout and the program-visible ABI without a consumer today (`G8`); the no-room case is reported so
  the day a host needs it, it sees why.
- **The set cache key** already includes each slot's view and sampler (`FrameScratch::keyOf`), so imports take part
  in set reuse with no second rule; the size of the descriptor pool is unchanged (the imports ride in the five
  sampler bindings the set already declares).

## 6. References

- Code: `FrameHead.hpp` (`DrawPlan::imports`), `ContentCaches.{hpp,cpp}` (`resolveImports`), `Device.cpp`
  (`resolveFrameHead`'s full-screen branch), `ContentDraw.{hpp,cpp}` (`recordFullscreen`), `ContentRefusal.{hpp,cpp}`,
  `ContentAbi.hpp`; `tests/test_vk/DeferredTest.cpp`.
- Design: `graphics-rendering.md` F13 / F14 / T4; `vk-backend.md` §3.1.6 / §3.1.14; `graphics-content-lifecycle.md`
  (the frame-head verb table).
- History: `graphics-2026-11-28-review-36.md` (the depth slot, which recorded `T82`); `T56` / `T57` (the one input
  list and the `Fullscreen` vocabulary); `ADR-2026-11-25-one-input-list-per-pass`.
