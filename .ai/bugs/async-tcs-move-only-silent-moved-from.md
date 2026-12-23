# Bug: a second `TaskCompletionSource` consumer silently received a moved-from move-only value

- **Module**: `src/base/async`
- **Status**: Fixed
- **Files**: `TaskCompletionSource.hpp`, `tests/test_async/AsyncTest.cpp`

## Symptom

A `TaskCompletionSource<T>` completed with a move-only value, such as `std::unique_ptr<int>`, gives the value to the
first task that is awaited. A second task obtained from `task()` then reads the same `std::optional<T>` after it has
been moved from, so it silently returns an empty or otherwise moved-from value instead of reporting that the single
value is already gone. A standalone probe printed `second: -1` for two tasks from a
`TaskCompletionSource<std::unique_ptr<int>>`.

## Root cause

`TaskCompletionSourceAwaiter::await_resume()` branched only on `std::is_copy_constructible_v<T>`: copy-constructible
values were copied per task, while every other value was returned with `return std::move(*state_->value)` without a
lock, without clearing the slot, and without checking whether an earlier consumer had already taken it. The class
comments documented the limitation rather than making the second consume a reported failure; concurrent ready tasks
consuming the one value were also unsynchronised.

## Fix

- For a move-only `T`, `await_resume()` locks the state mutex, verifies the optional is still engaged, moves the value
  out, and resets the optional before returning.
- A later consumer finds the empty slot and throws `std::logic_error`
  (`async::TaskCompletionSource: move-only result already consumed`).
- If the move constructor throws, the slot is still reset in the catch path, so the one value cannot be attempted a
  second time and the failure reaches the first task as its error.
- Copy-constructible values keep the lock-free per-task copy; their publication is already ordered by the completion
  and `await_ready()`'s mutex acquisition.

## Verification

- `TaskCompletionSourceTest.MoveOnlyValueThrowsOnSecondConsumer`: the first task receives the `unique_ptr` payload and
  the second task throws `std::logic_error`.
- The existing copyable-value case `TaskCompletionSourceTest.EveryValueTaskReceivesItsOwnCopy` still passes.
- Debug `test_async` 212/212; ASan and TSan `test_async` 211/211 excluding the pre-existing Clang 23
  coroutine-parameter cleanup report on `AThrowingMoveFailsThePushInsteadOfTerminating`.
