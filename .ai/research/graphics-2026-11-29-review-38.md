# Review 38 — the SDK stated a retired backend's window clear, and the shipped rule had no witness

Dated: 2026-11-29. Non-authoritative: this page records the review that produced the current design; the normative
text is `graphics-rendering.md` §2.10, `vk-backend.md` §2.7 / §7 `D15` / §8 `T24`, and the SDK's
`AttachmentPolicy` note in `FrameDescription.hpp` with `PassDesc::clear_depth`.

Scope: `AttachmentPolicy` — the type whose note is where a host (and a backend author) reads what a pass' clear does
to its target — read as ONE contract against the shipped recorder, after reviews 34/36/37 each found a capability
stated in the SDK that the backend did not deliver.

## 1. The defect

The class note stated a window mechanism the shipped backend does not have, in four statements that disagree with
one another and with the tree:

| statement in `AttachmentPolicy`'s note (before) | shipped behaviour |
|---|---|
| "An OFF-SCREEN target expresses every combination of the two dimensions through its render-pass variants." | There is no render-pass object any more (`BC-39`; `ADR-2026-11-23` D4 step 2): each pass opens a dynamic-rendering instance and the ops are fields of `VkRenderingAttachmentInfo` (`DynamicRendering.cpp`). |
| "The WINDOW is one render pass instance per frame." | One instance **per pass** — `WindowTarget::beginPass` opens it, `endPass` closes it. |
| "a LATER pass can still clear the depth inside its own rectangle (a scissored clear)" | A clear is a load op over the **whole attachment**: the instance's render area is the target's extent (`DynamicRendering.cpp`), and `PassDesc::clear_depth` said so ("a clear is a LOAD OPERATION ON THE WHOLE ATTACHMENT ... not confined to this pass' viewport or scissor"). |
| "a later pass that asks for a COLOUR clear is refused and reported, because the frame's colour has already been written" | It **clears**. `Device.cpp` answers `preserve = window_written`, `resolveAttachmentOps` states Clear whenever the pass' `clear_color` is set, and `WindowTarget::beginPass` documents exactly that ("a later pass keeps what the earlier one wrote unless it asks to reset an attachment"). No report is produced, and none should be: the request is one the backend serves. |
| (not stated in the SDK at all) | The frame's **first** window pass clears BOTH attachments whatever it states — the acquired image holds nothing a pass may keep (`preserve = false`; even a stated per-attachment `Load` is coerced to `Clear`). |

The paragraph was the retired vsg backend's mechanism, which `vsg-backend.md` `F7` still records as history
(历史登记): a shared frame render pass, a scissored `vkCmdClearAttachments` for a later pass' depth, and
`UnsupportedRequest` for its colour clear. The same note also named a class that no longer exists
(`FrameRecorder::setClearPolicy` — `grep` matches only that comment), and its HUD examples said "inside my
rectangle", which the shipped clear cannot do.

This is the review-23 class again, one layer lower: not a design page describing a retired backend, but the **SDK
type that owns the contract** doing it — and doing it against a second SDK statement (`PassDesc::clear_depth`), so
the two homes answered "what does a clear cover" differently (`G1` / `G4` / `G6`). A backend author following the
note would build a second window rule (a refusal with a report) for a question the engine answers with ONE rule for
both target kinds; a host following it would not know that a later colour clear works, nor that a first pass cannot
keep the acquired image's content.

## 2. Witness

`VkWindowPresentTest.ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy` (tests/test_vk/WindowPresentTest.cpp),
three blocks on a real host window with a pixel read after each frame:

1. **a later pass keeps the picture**: pass 1 clears magenta and draws the green triangle, pass 2 states
   `AttachmentPolicy::depthOnly()` and draws nothing — centre green, corner magenta;
2. **a later pass' colour clear clears**: six frames of "pass 1 magenta + triangle, pass 2 clears WHITE" — centre
   and corner white (the triangle is gone), so the stated dimension is honoured rather than refused; six frames
   also leave EVERY swapchain image holding this picture, which is what makes block 3 exact;
3. **a first pass cannot keep the acquired image**: the frame's only pass states "keep the colour"
   (`clear_color = false`, an opaque black `color`) and draws the triangle — centre green, corner BLACK, i.e. the
   first pass cleared although it said not to.

The case is green from the start, because the **behaviour was already right** — the false half was the contract
statement. The "red first" half is therefore the mutation battery below plus the text itself: the stale claims are
gone (`grep` for "scissored clear" / "one render pass instance" / "refused and reported" in the SDK finds nothing),
and each arm of the shipped rule reddens its own block.

## 3. Fix

- **`AttachmentPolicy`'s note now states the shipped contract**: ONE rule answers both target kinds (a pass keeps an
  attachment when an earlier pass put a picture there and this pass does not reset the dimension), and the kinds
  differ in ONE input — an off-screen set holds what an earlier pass wrote, while the window's acquired image holds
  nothing until the frame's first window pass writes it (so that pass clears both whatever it states) and, after
  that, the frame's earlier window passes are the picture a later pass keeps unless it resets the dimension. A later
  colour clear is a stated dimension like any other and clears. A backend that cannot honour a request still reports
  it (`DiagnosticCategory::UnsupportedRequest`); a pass that needs a picture no target keeps states it differently
  (a previous frame's depth needs an off-screen target).
- **The whole-attachment clear has one home**: the note states it as the definition of a clear, and
  `PassDesc::clear_depth` keeps only the author-facing consequence ("a pass that must reset depth inside its
  rectangle writes depth there instead of clearing") with a pointer. The HUD sentences in the note and in
  `depthOnly()` no longer imply a scissored clear.
- **The stale symbol is gone**: the note's reader reference is backend-neutral again (the retired
  `FrameRecorder::setClearPolicy` named nothing in the tree).
- **The design pages**: `vk-backend.md` §2.7 gains the two-target-kind input (`holdsPicture()` /
  `FrameRecording::window_written`), the first-pass force-clear and the never-refused later colour clear; §7 gains
  `D15` (the scissored clear is NOT carried over — no consumer, and the load op covers the whole attachment); §8
  gains `T24`. `graphics-rendering.md` §2.10's HUD phrase drops "inside its rectangle".

No public signature changed (comments only), so `VN_RENDER_BACKEND_ABI_VERSION` stays `4u`.

## 4. Mutations (each run separately, restored by rewriting, `grep MUTATION` 0)

| arm | mutated | result |
|---|---|---|
| A1 | `preserve = false` for a window (`window_written` ignored) | **red** — block 1: the later depth-only pass clears over the picture; centre and corner read white where green/magenta were asserted |
| A2 | `preserve = true` for a window | **red** — block 3: the first pass loads the acquired image, corner reads white (block 2's picture) instead of black; blocks 1/2 stay green, because a stated colour clear clears either way |
| A3 | the group colour clear is dropped when preserving (`preserve ? Load : Clear`, the retired rule) | **red** — block 2: centre green `(0,255,0)` and corner magenta `(255,0,255)`, the triangle and the clear both kept; also `AttachmentOpsTest.TheGroupSpellingAnswersEveryAttachment` red (the pure rule's `preserve=true` + clear policy must answer Clear) |

## 5. Examined, not changed

- **Implementing the refusal** (making the old sentence true): rejected. It would answer "what does this attachment
  load" by target kind for a request the backend serves exactly (one instance per pass), and a colour clear is a
  write the author asked for, not a mistake (`G1` / `G6`). No consumer asks for a refusal (`G8`).
- **A scissored clear** (making the other half true): rejected — the load op covers the whole attachment; the SDK's
  alternative (write depth inside the rectangle) exists and is what a HUD uses; no consumer needs the rectangle
  scope today. Recorded as `D15` so it is not re-litigated.
- **The pure rule** is already pinned without a device: `AttachmentOpsTest.TheGroupSpellingAnswersEveryAttachment`
  (preserve + clear policy → Clear), `ADepthOpIsIndependentOfTheColours` (`clear_color = false` + preserve → Load)
  and `AStatedLoadOnAFreshSetFallsBackToClear` (the safety net). The new case is the DEVICE half — that the window
  feeds `window_written` (not `holdsPicture()`) into that rule.

## 6. References

- Code: `src/viz/graphics/sdk/vine/graphics/FrameDescription.hpp` (`AttachmentPolicy`), `PassDesc.hpp`
  (`clear_enabled` / `clear_depth`); `Device.cpp` (`preserve`), `DynamicRendering.{hpp,cpp}`
  (`resolveAttachmentOps`), `WindowTarget.{hpp,cpp}` (`beginPass`); `tests/test_vk/WindowPresentTest.cpp`,
  `tests/test_vk/AttachmentOpsTest.cpp`.
- Design: `vk-backend.md` §2.7 / `D15` / `T24`; `graphics-rendering.md` §2.10.
- History: `vsg-backend.md` `F7` (历史登记 — the retired mechanism this note described);
  `graphics-2026-11-28-review-23.md` (living pages stating the retired backend), `ADR-2026-11-23` D4 step 2
  (dynamic rendering), `ADR-2026-11-24-per-attachment-load-store` (the per-attachment ops).
