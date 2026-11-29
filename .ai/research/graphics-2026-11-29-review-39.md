# Review 39 — the one-area-one-picture rule was justified by a clear rule the backend does not have

Dated: 2026-11-29. Non-authoritative: this page records the review that produced the current text; the normative
statements are `RenderArea.hpp`'s class note, `docs/guides/graphics.md` (§3.11's area bullet) and
`docs/guides/render-views.md` (intro and §6).

Scope: the homes review 38 did not read. Review 38 corrected `AttachmentPolicy`'s note and `vk-backend.md`, i.e. the
SDK's contract for what a pass' clear does; the **user-facing guides** and the **area's own note** justify a different
rule ("one area, one picture") with the same retired mechanism ("the backend keeps only the first clear"). A guide is
a contract home too: a host that reads it plans around a backend behaviour that does not exist.

## 1. The defect

| statement (before) | shipped behaviour |
|---|---|
| `RenderArea.hpp`, class note: "the swapchain's ONE clear means the presenting pass is whose clear policy the frame starts with" | There is no one-clear arbitration: each pass states its own load ops, and the frame's FIRST window pass clears both attachments **whatever it states** (review 38; `resolveAttachmentOps` coerces a stated `Load` on a set nothing was written into). The shipped deferred chain's presenting pass is `present` — a `DrawKind::Fullscreen` copy that states **no clear at all** (`ChainBuilder.cpp`, `setWindowPass(present_desc.name)`), so the frame's window clear cannot come from it. |
| `docs/guides/render-views.md`, intro: "一帧里两条都画默认帧缓冲的 pass 会互相擦 …（第二条清屏公告被后端丢掉 …）" | Two window passes are ordinary — the shipped chains run `present` plus HUD overlays, and review 38's witness blocks run three. Nothing is dropped: a later pass' clear **clears** (witness block 2). What the area owns is **which pass is the picture**: `presentingPass()` / `presentedView()`, hence input routing (`routedView()`) and the size. |
| `docs/guides/graphics.md` §3.11 bullet: "一帧里两条都画默认帧缓冲的 pass 会互相擦 …（后端只认每个附件的第一条清屏公告）。所以第二条呈现被拒 + 报一次" | The conclusion is right for the wrong reason: a second **presentation of the area** is refused and reported once (`RenderAreaTest.OneAreaDrawsOnePicture`, `PassProtocolViolation`), because the area has ONE owner of "whose picture this is" — not because the backend drops a clear. |
| `docs/guides/render-views.md` §6, "两块并排": "清屏只有一条（`clear_enabled = false` 关掉其余的，或者只让第一条清）" | The advice is a consequence, not a backend rule: a clear is a load op over the **whole attachment** (review 38), so a later pass' clear wipes the earlier pass' half. The backend does not pick "the first"; the host states `clear_enabled = false` on every later pass. |

The first three are the review-23/38 class again at a layer below the SDK: a **user guide** and the area's own note
describing the retired vsg backend's arbitration (one clear per frame, taken from the presenting pass) while the
shipped engine answers "which picture" (the area) and "what does this pass clear" (each pass' policy) as two
separate questions. A host reading the guides would conclude that a later window pass may not clear (so it would
avoid the mechanism review 38's witness shows working) and would attribute the area's refusal to the renderer
instead of to the declaration it must fix (`G1` / `G4`).

## 2. Witness

No new witness: the behaviour and its tests were right, the statements were not. The corrected text cites the
witnesses that pin it:

- `RenderAreaTest.OneAreaDrawsOnePicture` — a second view and a host pass are both refused, `presentingPass()` stays
  the first, one `PassProtocolViolation` per episode, and `dismiss` arms the next report.
- `RenderAreaTest.APresentationWhosePassLeavesTheFrameStopsPresenting` — "declared" is not "drawn".
- `VkWindowPresentTest.ALaterWindowPassKeepsOrResetsTheColourByItsOwnPolicy` (review 38) — a later window pass keeps
  the picture unless it resets a dimension; a later colour clear clears; a first pass cannot keep the acquired
  image's content.

The one measurable claim the note made was checked against the tree rather than assumed: the deferred chain's
presenting pass states no clear (`ChainBuilder.cpp`: `present_desc.kind = DrawKind::Fullscreen`, no
`clear_enabled`, so `RenderPass::attachmentPolicy()` answers nullopt), while the frame still starts with a clear —
the forced first-window-pass clear. "The presenting pass is whose clear policy the frame starts with" is therefore
false in the shipped demo itself.

## 3. Fix (landed, statement-only)

- `RenderArea.hpp` class note: the area owns **which pass is the picture** — which view (if any) routes the input,
  which size the view reads, which pass `presentingPass()` names — and says nothing about clearing; the frame's
  first window pass clears whatever it states, and the chain is what puts a clearing pass first.
- `docs/guides/graphics.md` §3.11: the bullet states that several passes may draw one window (overlays do), that the
  window's first pass clears unconditionally, and that the area's one answer is the picture's identity; the
  multi-picture recipe keeps the shipped clear rule (whole-attachment load op).
- `docs/guides/render-views.md` intro: the same correction (several window passes are ordinary; the silent failure
  the rule prevents is the inferred presentation, not a dropped clear).
- `docs/guides/render-views.md` §6 "两块并排": "only the first pass clears" is stated as the host's consequence of
  the whole-attachment rule, not as backend arbitration.
- No code change; `VN_RENDER_BACKEND_ABI_VERSION` untouched (no SDK declaration changed - one class note only).

## 4. Examined, not changed

- **`T80`** (attachment load/store's group + per-attachment spellings) stays trigger-gated. `ADR-2026-11-24`
  decision 2 makes the group the default and a stated entry the override, with ONE resolution point
  (`resolveAttachmentOps`) and a witness (`AttachmentOpsTest.TheGroupSpellingAnswersEveryAttachment`). "One storage"
  in the peers' shape means the clear value travelling **with** the per-attachment op (a colour value and a depth
  value are different types), which is an ADR amendment plus an ABI revision - not a drive-by in a statement batch.
- **`T81`** (bytecode shader input) needs the measurement its trigger names (glslang's share of start-up); not run
  in this round.
- **`appfw-render-view.md`'s "no second answer for clearing, order or presenting"** reads as "the framework does not
  arbitrate a composition the app owns" (C4) and matches the shipped model - kept. The two guide passages above
  claimed *backend* arbitration ("drops the second clear"), which is the statement that was wrong.
- **`PassTarget::holdsPicture()`** answers false for a window by design; its one caller branches on the kind
  (`Device.cpp`: `isWindow() ? recording.window_written : holdsPicture()`). Kept, as the header already states the
  trap ("the window half uses `window_written` instead").

## 5. Gates and probes run

- `grep -rn "后端只认\|后端丢掉\|被后端丢掉\|swapchain's ONE clear" src/ docs/` -> 0 matches (the remaining hits
  under `.ai/` are the quotations on this page and in the memory record - the statements themselves, reproduced).
- Doc gates: `check_ai_docs.py --strict`, `check_design_docs.py`, `check_cross_refs.py`, `check_doc_symbols.py`.
- Static gates: `check_api_style.py`, `check_public_docs.py`, `check_export_annotations.py`,
  `check_include_hygiene.py`, `check_diagnostic_formats.py`, `check_geom_layering.py`.
- No build and no suite run: the change is comments and guides only (no behaviour, no declaration).

## 6. Next candidate

`T80` (needs an `ADR-2026-11-24` amendment if the peers' single-storage shape is wanted), `T81` (measure first),
and the trigger-gated resource items (`T67`, `T69`, `T74`, `T75`, `T78`, `T79`).

## References

- Code: `src/viz/graphics/sdk/vine/graphics/RenderArea.hpp`, `src/viz/graphics/src/RenderArea.cpp`,
  `src/viz/graphics/src/ChainBuilder.cpp` (`present_desc`, `setWindowPass`), `tests/test_graphics/RenderAreaTest.cpp`,
  `tests/test_vk/WindowPresentTest.cpp` (review 38's case).
- Guides: `docs/guides/graphics.md` §3.11, `docs/guides/render-views.md` intro / §6.
- Review 38: `.ai/research/graphics-2026-11-29-review-38.md` (`AttachmentPolicy`, `D15`, `T24`);
  review 23: `.ai/research/graphics-2026-11-28-review-23.md` (design pages stating the retired backend).
- Decisions: `ADR-2026-11-23` (the reference backend's retirement), `ADR-2026-11-24-per-attachment-load-store.md`.
