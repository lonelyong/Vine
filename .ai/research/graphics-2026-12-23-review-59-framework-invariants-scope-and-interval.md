# Review 59 — graphics module: framework invariants, scope ownership and the frame interval

Dated: 2026-12-23. Non-authoritative: this page records the review and the fix shapes; the normative text is
`.ai/design/graphics-*.md` and each public header.

Status (2026-12-23): all accepted findings are fixed in this batch. No function signature, type layout or public
ABI changed; no `gfx_backend_vk` file changed. One host-visible diagnostic code was registered
(`engine.device.refused_from_frame`) for the existing void `setDevice()` verb's re-entrant refusal.
`test_graphics` grew from 826 to 832 cases (832 pass).

Scope: `src/viz/graphics/sdk/vine/graphics/**` and `src/viz/graphics/src/**` (excluding the Vulkan backend), plus
`tests/test_graphics/**`. This pass reads the framework-level contracts across the composition root, the session
shape, the chain/view ownership relation and the frame pump, and fixes the places where one fact had two homes or
one lifecycle rule had an exception.

## 1. Findings fixed

### 1.1 Session-wide invariants (plan / shape)

- **F1 (P2, semantics / shape) — a scoped plan could contradict a surviving transient declaration.**
  `validatePlan` checks one plan against its own rows, but a transient identity is session-wide (one compile table
  keyed by the identity alone) while a scoped plan only speaks for one owner's rows. A scoped declaration with the
  same identity and another shape or extent than a surviving sibling row was accepted; the compile then replaced
  and released the old target while the sibling still drew into it, every frame. `SessionShape::applyPlan` now
  validates the RESULTING shape: after `validatePlan`, `appendSurvivingTransientConflicts` checks each incoming
  transient row against the rows this apply does not replace (other owners' rows, plus a Merge's unstated own rows)
  and refuses with `TransientConflict` before anything is removed or replaced. One problem per contradicting plan
  row; equal shape and extent across scopes is still the shared target.
  Test: `PlanTest.AScopedPlanCannotContradictASurvivingTransientDeclaration` (cross-owner Merge, same-owner Merge,
  REPLACE against a surviving sibling, and the valid shared case).
- **F2 (P3, structure / one commit) — one restatement naming a row twice committed one shape and remembered another.**
  `PassChain::commit` took the FIRST replacement when building the plan but the LAST when updating the chain's rows,
  so `restyle(style, rows)` with a duplicated row could apply one declaration to the engine while the chain held
  another; the next unrelated `apply()` would publish the difference. Both loops now take the last match for a name:
  one statement produces one plan and one row table.
  Test: `ChainRegistrationTest.ADuplicateRowInOneRestatementStatesTheLastOneEverywhere`.
- **F3 (P3, diagnostics / one home) — an invalid chain commit was reported twice on the engine's one route.**
  `PassRegistry::apply` reaches `RenderEngine::applyPlan`, whose `SessionShape::applyPlan` reports each refused
  problem as `engine.compile.plan_refused`; `PassChain::commit` then translated the same problems into a second
  uncoded `chain pass refused` report on the same route. The chain now only carries the engine's `problems` and
  `refusal` in `ChainOutcome` (as its contract already said); the engine route is the one diagnostic home.
  Test: `ChainRegistrationTest.AnInvalidChainCommitIsReportedOnceOnTheOneRoute`.

### 1.2 Ownership across scopes

- **F4 (P2, lifetime / ownership) — replacing a view-scoped chain with another scope left the old rows drawing.**
  A chain built with a view as its scope files its rows under that view-owned scope and does not clear them in its
  destructor; `SceneView::setChain` took them back only when dropping to null. Replacing it with a self-owned chain
  (built with the default owner) left the view's old rows beside the new chain's rows, so both passes drew. `SceneView`
  is a friend of `PassChain` and reads its scope: when the outgoing chain owns this view's scope and the incoming
  chain does not, the view takes its own scope's rows back before adopting the replacement. A same-scope replacement
  already replaced those rows in the incoming chain's commit, and a self-owned outgoing chain clears its own scope
  when its last handle goes away.
  Test: `SceneViewTest.ReplacingAViewScopedChainWithAnotherScopeTakesTheViewsRowsBack`.

### 1.3 The frame interval owns lifecycle swaps

- **F5 (P2, concurrency / interval) — `setDevice()` waited only for the engine half.**
  The old swap called `waitIdle()` (the engine thread's job) before returning the old driver and replacing `session_`,
  but the content half compiles under that same session guard and may be building a frame on another host thread; it
  also did not keep the interval while it mutated, so a frame could start between the wait and the swap. A call from
  the thread already holding the interval (a hook or diagnostic sink inside a frame, or the engine thread) had no
  answer at all.
  `FramePump::beginLifecycle()` waits under the phase gate for BOTH halves to be idle (`compiling_` and `answering_`
  clear), then claims the interval for the whole swap; `releaseInterval()` and `publishAnswer()` notify the
  condition variable. A call from the interval's own thread is refused as `Refusal::Reentrant` without waiting.
  `RenderEngine::setDevice` holds that lease across its teardown/rebind and reports
  `engine.device.refused_from_frame` once per episode when refused, changing nothing. The phase gate and the
  condition variable are the pump's (no public `RenderEngine` layout change).
  Tests:
  `RenderEngineTest.ADeviceSwapFromInsideTheFrameIntervalChangesNothingAndSaysSoOnce`,
  `RenderEngineTest.ADeviceSwapWaitsForTheContentHalfOfAFrameBeingBuilt` (the existing
  `SwappingTheDeviceWaitsForTheFrameInFlight` covers the engine-half wait).

### 1.4 Clarity corrections in the touched contracts

- `EngineCompile::collectOutputClaims` and `scripts/diagnostic_codes.txt` described `engine.pass.target_invalid` as
  "states two forms at once", but `Target` is closed and can only miss a payload (explicit null target or empty
  transient identity); the compile sentence and registry description now say that.
- `FrameResources::recordPublication`'s header note no longer claims the row keeps the first pass as its subject
  (the row stores the output name and latest target); `session-wide` transient validation and the one-report chain
  contract are stated in `SessionShape.hpp`, `PassChain.hpp`, `RenderEngine.hpp` and the design pages.

## 2. Design pages updated

- `.ai/design/graphics-architecture.md` 2.21: chain scope ownership across replacement, one commit's duplicate-row
  rule, and one diagnostic home for a refused commit.
- `.ai/design/graphics-frame-pipeline.md` 2.8 / 3.6: whole-resulting-shape validation for session-wide transient
  identities (`TransientConflict` across surviving scopes) and the complete plan problem-code list.
- `.ai/design/graphics-threading.md` 2.6: `setDevice()` as an interval verb (`beginLifecycle`): waits for both halves
  from another thread, refuses re-entrantly with `engine.device.refused_from_frame`, keeps the interval for the swap.

## 3. Verified

- `test_graphics`: 832 cases / 85 suites, 832 pass.
- Static gates green: `check_include_hygiene`, `check_api_style`, `check_export_annotations`, `check_ai_docs`,
  `check_design_docs`, `check_doc_symbols`, `check_cross_refs`, `check_comment_blocks`, `check_header_symbols`,
  `check_public_docs`, `check_diagnostic_formats` (127 codes in use and registered), `check_vk_exposure`.
