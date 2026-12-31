# ADR-2026-12-31: Presentation declarations answer by outcome, not by bool

- Status: accepted and implemented (2026-12-31)
- Date: 2026-12-31
- Related: `../design/graphics-architecture.md` 2.7 / 4.4 / F18,
  `../design/appfw-render-view.md` 2.3 / 3.1.4; `src/viz/graphics/sdk/vine/graphics/RenderArea.hpp`,
  `src/viz/graphics/src/RenderArea.cpp`, `scripts/diagnostic_codes.txt`,
  `tests/test_graphics/RenderAreaTest.cpp`.

## Background

`RenderArea::present(SceneView&)` and `present(sptr<RenderPass>)` returned `bool`, with `false` folding two opposite
facts: "the requested picture is already the presentation" (an idempotent no-op; the area still draws it) and "the
request was refused" (foreign engine, no chain, unregistered pass, another presentation, dead engine). A host could not
tell whether it still had a picture without re-querying `hasPresentation()` / `presentedView()`, and the same bool also
hid a real hole: a view whose chain named no window pass was declared successfully (`true`) even though `passOf(view)`
was null and nothing could present the area.

## Options

| Option | Benefit | Cost |
|---|---|---|
| A. Keep `bool` | No caller changes | Idempotent success and every refusal stay one value (`G4`); a chain with no window pass still slips through |
| B. Throw for every refusal | No outcome type | Most refusals are recoverable host state (bind the view to this engine, adopt a chain, register the pass, dismiss the current picture), not caller bugs; a host may legally probe `present` while setting up a UI |
| C. **`PresentationOutcome` (`Declared` / `AlreadyPresented` / `Refused` + `Refusal`), refuse a chain with no window pass** | The same picture is not called a failure; each refusal names the caller move; the missing-window-pass case is refused and reported once | New public value type and a new diagnostic code (`engine.present.no_window_pass`); callers that want the old bool use `declared()` / `operator bool` |

## Decision

Chose **C**.

1. `PresentationOutcome` carries `Status::{Declared, AlreadyPresented, Refused}` and a closed `Refusal` (`None`,
   `EngineGone`, `ForeignArea`, `ForeignView`, `NoChain`, `NoPresentingPass`, `UnregisteredPass`, `NoPass`,
   `AnotherPresentation`). `declared()`, `alreadyPresented()`, `refused()` and `explicit operator bool()` (equal to
   `declared()`, matching the old true answer) are the reads.
2. `present(view)` checks the engine lease, the area's engine ownership, the view's engine, the view's chain and its
   live window pass BEFORE the idempotent check, so a declaration whose chain lost its presenting pass is refused as
   `UnregisteredPass` / `NoPresentingPass` instead of being reported as already presented. The same view, or a view
   whose window pass is the pass already presented by the area, answers `AlreadyPresented` and changes nothing.
3. `present(pass)` checks the engine lease, area ownership, pass registration, then whether the same pass (or a view
   presenting that pass) is already the picture; a second different picture is `Refused` / `AnotherPresentation` and is
   reported once. A null handle answers `Refused` / `NoPass` without a diagnostic.
4. A view whose chain exists but names no window pass is refused as `NoPresentingPass` and reported once through the
   new `engine.present.no_window_pass` diagnostic code; a successful presentation re-arms every refusal episode.
5. `dismiss` stays `bool`: its only false is "this view/pass was not the presentation", one precondition with one
   caller move (nothing to drop).

## Consequences

- A host can tell an idempotent declaration from a refusal and can branch on the refusal without parsing a diagnostic.
- The existing `if (area->present(...))` spelling keeps meaning "this call newly declared", because `operator bool`
  is `declared()`; tests and guides use the named predicates where the distinction matters.
- The missing-window-pass case no longer returns success with an empty `presentingPass()`.
- No backend ABI change (`RenderArea` is not in the backend contract closure); the SDK's source ABI changes for a host
  that stored the old `bool` return.

## Evidence

- `RenderAreaTest.PresentingAViewDeclaresWhatItDraws` (`Declared` then `AlreadyPresented` for the same view/pass),
  `RenderAreaTest.AViewWithNoPipelineIsRefusedOutLoud` (`NoChain`),
  `RenderAreaTest.AViewWhoseChainNamesNoWindowPassIsRefusedOutLoud` (`NoPresentingPass`, one report),
  `RenderAreaTest.AViewOnAnotherEngineIsRefusedOutLoud` (`ForeignView`),
  `RenderAreaTest.APassThatIsNotInTheFrameCannotPresentTheArea` (`UnregisteredPass` / `NoPass`),
  `RenderAreaTest.OneAreaDrawsOnePicture` (`AnotherPresentation`),
  `RenderAreaTest.AnAreaOutlivingItsEngineAnswersNothingInsteadOfCallingIntoIt` (`EngineGone`);
  `test_graphics`, `test_gui`.
