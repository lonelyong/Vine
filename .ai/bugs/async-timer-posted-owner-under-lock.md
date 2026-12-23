# Bug: `TimerService` destroyed a posted wake's owner under the timer mutex

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `detail/TimerService.hpp`

## Symptom

By reading, `TimerService::run()` moved a `PostedWake` out of `posted_`, ran its action with the mutex unlocked,
then re-locked and only destroyed the local `PostedWake` at the end of the block. Its `owner` is a
`std::shared_ptr<void>` to state such as an `AsyncQueueState<T>` (whose destructor destroys queued `T` values), an
owned `Task` frame, or a scope/composition state. Running that destructor under `mutex_` breaks the
"no user code under a lock" rule: a `T` destructor that releases a task with a `SleepAwaiter` calls
`TimerService::abandon()`, which blocks on the same mutex, and the timer thread self-deadlocks.

## Root cause

The owner reset was left to the end-of-scope destruction after `lock.lock()`; the action had already finished, so
the owner was unused but its lifetime was not released before re-acquiring the lock.

## Fix

`wake.owner.reset()` is called immediately after `wake.action(...)` returns and before `lock.lock()`. The action
still runs with the mutex released and the owner alive; only the destruction moves outside the lock.

## Verification

- By-reading argument; no deterministic deadlock probe was added.
- `test_async` 211/211 passes (the queue, scope and composition wake paths exercise the posted action path).
