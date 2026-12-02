# Bug: one transient identity declared with two shapes releases the first pass' target during the compile

- **Status**: Fixed (2026-12-02, review 41 `V2` / batch `R41-1`). The plan refuses the shape: `validatePlan` compares
  every transient declaration of one identity (attachment shape and extent) and answers `transient-conflict`, naming
  the identity and both passes. `TransientShape` / `Extent` carry `operator==`, so "the same target" has one definition
  in the plan and in the compile's own reuse rule.
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics`
- **Files**: `src/viz/graphics/src/FrameResources.cpp` (`resolveTransient`),
  `src/viz/graphics/src/EngineCompile.cpp` (`SessionShape::resolveTransientTarget`),
  `src/viz/graphics/src/Plan.cpp` (`validatePlan`), `sdk/vine/graphics/Target.hpp`

## Symptom and impact

Two passes declare the same transient identity with different shapes (or a shape that produces a
different extent). The compile resolves the first pass' target, then the second declaration replaces the
table row: `FrameResources::resolveTransient` moves the old target out and calls `releaseRenderTarget` on
it after the lock. The first pass still holds that target (`detail::PassNode::resolveTarget`), and the
frame then records its draws against an object the device was told to forget.

The visible cost is a target created and released every frame, and on a backend that frees immediately
(the shipped `vk` device may, because the call is between frames) the first pass draws into freed
attachments. Nothing is reported: the plan is accepted, the frame compiles, and the picture depends on
what the allocator does with the reuse.

## Root cause

The transient table is keyed by identity alone (`transient.identity == identity`), and a shape or size
change is treated as "replace", not as a contradiction. `Target`'s own note says a transient is shared
"with every pass declaring the same identity and shape", so two shapes are outside the contract - but
`validatePlan` checks `Target::isValid` per pass and never compares two declarations of one identity.

## Suggested fix

Refuse the plan. One `PassProtocolViolation` naming the identity, the two passes and the two shapes is the
answer the identity's definition implies, and it keeps "one identity, one target" true without a new
mechanism. Keying the table by (identity, shape) would also stop the release, but it would leave two
targets under one name and make `transient()` ambiguous for the host and the diagnostics; that is the
larger change and should not be made without a consumer.

## Verification plan

- `tests/test_graphics/FrameResourcesTest.cpp`: two declarations of `"temp"` with `RGBA8` and `RGBA16F`
  are refused by the plan with one problem; the same shape twice resolves one target and
  `transientTargetCount()` stays 1 across frames (it is 2 or churns today).
- A device case is not needed: the refusal is a plan rule, and the existing `FrameResourcesTest` covers
  the table's reuse.

## Design constraints

Touches **G1** (the identity's definition says what it shares; the implementation has a second answer),
**G4** (a contradiction must be refused, not resolved silently) and **G10** (the release of a target a
draw still names is the cost the silence buys).
