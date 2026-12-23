# Bug: spawning the next child erased an unjoined `Scope` failure

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `Scope.hpp`, `tests/test_async/AsyncTest.cpp`

## Symptom

A `Scope` whose child failed reported success from `join()` when another child was spawned before the join:

```cpp
async::Scope scope;
scope.spawn(failTask()); // throws synchronously, so pending drops back to zero before returning
scope.spawn(noop());
scope.join().result();   // returned normally instead of rethrowing the first failure
```

## Root cause

`Scope::spawn()` treated `pending == 0` as the start of a fresh batch and unconditionally cleared
`state_->first_exception`. A child that finished before the next spawn — synchronously, or on another thread
before the caller spawned again — brought the pending count to zero while its outcome had not been observed
by any `join()`, so the next spawn erased the failure.

## Impact and verification

- Standalone probe before the fix: `spawn(fail()); spawn(ok()); join()` returned normally; a direct
  `spawn(fail()); join()` threw `boom`.
- The existing `ScopeTest.JoinRethrowsChildFailure` joined before spawning again, so it never covered the
  completed-but-unjoined batch.
- The contract says a child may be spawned after a previous join and that a fresh batch starts there; an
  unobserved failure must not disappear merely because the next child is added.

## Fix

`ScopeState::outcome_reported` records that a `join()` has observed the completed batch's outcome; `joinScope()`
sets it when it reads `first_exception`. `Scope::spawn()` still resets the completion event, stop source and
`detached_` at `pending == 0`, but clears `first_exception` only when `outcome_reported` is true.

## Verification

- Added `ScopeTest.AChildFailureSurvivesTheNextSpawnUntilJoin`: the unjoined failure is rethrown by `join()`,
  and a batch spawned after that reported join starts clean (`EXPECT_NO_THROW`).
- Probe after the fix prints `join threw: boom`; `test_async` 211/211 passes.
