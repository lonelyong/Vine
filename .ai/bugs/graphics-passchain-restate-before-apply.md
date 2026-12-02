# Bug: PassChain::restate writes the row before apply(), so a refused commit leaves the chain stating a shape the engine does not hold

- **Status**: Fixed (2026-12-02, review 41 `V4` / batch `R41-1`). `restate` hands the candidate shape over first
  (`PassChain::commit(replacement, index)` builds the plan from the rows WITH the candidate declaration) and writes the
  row only when the engine applied it - one writer for a row, no rollback path, and `false` means "nothing happened".
- **Found**: 2026-12-02
- **Module**: `src/viz/graphics`
- **Files**: `src/viz/graphics/src/PassChain.cpp` (`restate`, `apply`, `setPassEnabled`,
  `setShadingMode`), `src/viz/graphics/src/PassRegistry.cpp` (`apply`)

## Symptom and impact

`setPassEnabled(role, false)` or `setShadingMode(...)` during a frame reaches `restate`, which writes the
new declaration into the chain's row and then asks `apply()` to commit. When the registry refuses - the
frame gate answers Busy, or the plan is invalid - the call returns `false`, but the row keeps the new
declaration. The host saw "nothing happened"; a later, unrelated `apply()` (a resize, an overlay edit, the
next frame's commit) publishes the change.

The result is the one shape a boolean must never have: the return value describes the past (the commit was
refused) and the object describes the future (the change is pending). A UI switch that reports "failed"
and then takes effect is the visible form.

## Root cause

`restate` mutates before it commits:

```cpp
row->declaration = desc;
return apply();
```

`PassRegistry::apply` already takes the plan as a VALUE and answers `PlanResult`, so the engine can refuse
without touching the rows; only `restate`'s ordering defeats that.

## Suggested fix

Build a candidate row table (the existing rows with this one replaced), hand its plan to the registry, and
write the row only when `result.applied()` is true - or restore the old declaration on refusal. The first
shape keeps one writer for a row and needs no rollback path; it is the same "the rows are the shape, apply
copies them out" rule `apply()`'s own note states, moved one step earlier.

## Verification plan

- `tests/test_graphics/PassChainTest.cpp`: make `apply()` refuse (an invalid plan, or the frame gate held),
  call `setPassEnabled(role, false)`, assert it returns false AND `pass(role)->isEnabled()` is unchanged;
  then make the plan valid and call `apply()` again, assert the pass is still enabled (it is disabled today
  by the leaked row).
- The same case through `setShadingMode`, because it reaches `restate` by the other verb.

## Design constraints

Touches **G4** (`false` must mean "nothing happened") and **G11** (a pending change nobody scheduled is
the hardest state to observe).
