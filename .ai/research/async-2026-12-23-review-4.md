# async review 4: explicit single consumption, value boundaries and composition names

> **Status**: draft, non-authoritative - a working record. The changes below landed in the same
> batch; the normative text is `.ai/design/async-design.md` §2.19 (with the §2.13 correction).
> **Last verified**: 2026-12-23, tree `5f4234c6` plus the review-3 and review-4 batches.
> **Scope**: `src/base/async/sdk/vine/async/**` (35 headers), `tests/test_async/AsyncTest.cpp`, against
> `.ai/design/async-design.md`, `.ai/memory/async.md` and reviews 1-3.
> **Sources**: `TaskCompletionSource.hpp`, `AsyncQueue.hpp`, `SharedTask.hpp`, `Cancellation.hpp`,
> `Concepts.hpp`, `detail/Composition.hpp`, `detail/BlockingDrive.hpp`, `tests/test_async/AsyncTest.cpp`.

## 1. Why this round

Review 3 closed the state-lifetime holes around `Scope`, `SharedTask`, `AsyncQueue` and the blocking drive. This
follow-up pass looks at structure, naming and the body of the same module: where a public template's value boundary
was implicit, where a detail name still belonged to the older `When` vocabulary rather than `CompositionState`, where
a local shadowed a promise field, and where a helper parameter forced an avoidable move of a result or queue element.
The batch keeps the public API/ABI unchanged and does not add a new abstraction.

## 2. Changes

### R1 (medium, measured): a move-only source gave its second consumer a moved-from value

- **Where**: `detail::TaskCompletionSourceAwaiter::await_resume()` returned `std::move(*state_->value)` for every
  non-copy-constructible `T`, without locking or clearing the optional.
- **Probe before**: two tasks from `TaskCompletionSource<std::unique_ptr<int>>`, completed with `42`; first read `42`,
  second printed `second: -1`.
- **Why**: the move-only restriction was documented as "one consumer", but a second consumer was neither rejected nor
  synchronised, so it silently observed a moved-from object (and two concurrent ready consumers raced on the slot).
- **Fix**: lock the state for a move-only `T`, check that the optional is engaged, move the value out, reset the
  optional and return; a later consumer throws `std::logic_error`. A throwing move also resets the slot in the catch
  path. Copy-constructible values keep their per-consumer copy.
- **Test**: `TaskCompletionSourceTest.MoveOnlyValueThrowsOnSecondConsumer`.

### R2 (low, compile boundary): public value templates lacked their stated value constraints

- **Where**: `TaskCompletionSource<T>` accepted any `T` until `std::optional<T>` failed; `AsyncQueue<T>` accepted
  `void` until `std::deque<T>` failed; `withCancellation<T>` was unconstrained unlike its
  `withEnvironmentToken<StorableValue T>` sibling.
- **Fix**: `TaskCompletionSource<T>` is constrained by `StorableValue` (its explicit `void` specialization still
  satisfies the constraint), `AsyncQueue<T>` by `ProducedValue` (non-void storable), and `withCancellation<T>` by
  `StorableValue`. `Concepts.hpp`'s `ProducedValue` note now names both producing surfaces.
- **Acceptance**: the `TaskCompletionSourceAcceptsResult` / `AsyncQueueAcceptsElement` `static_assert`s in
  `tests/test_async/AsyncTest.cpp` reject references, arrays and `AsyncQueue<void>` at the boundary.

### R3 (low, naming / warnings): composition detail names and a shadowed promise field

- **Where**: `detail::WhenBaton` / `detail::WhenCancelCallback` were shared by every composition state while the
  surrounding mechanism is named `CompositionState` / `deferCompositionWake` / `finishComposition`; and
  `WaitTask::FinalAwaiter::await_suspend()` used a local `event` that shadowed `promise_type::event` under Clang
  `-Wshadow`.
- **Fix**: rename the shared detail types to `CompositionBaton` and `CompositionCancelCallback` (the
  `whenAll`/`whenAny`-specific `WhenMode` / `WhenState` / `WhenChild` / `WhenAny*` names stay); rename the local share
  to `wait_event`. Both are detail-only names.
- **Verification**: Clang 23 and GCC 16 `-Wall -Wextra -Wshadow -Wpedantic` include-all header check is clean for
  `async/`.

### R4 (low, main body): avoidable moves on completion and enqueue paths

- **Where**: `completeWithValue()` took `T` by value and moved it into the optional; `QueuePushAwaiter`'s constructor
  took `T` by value and moved it into `value_`; `runSharedTask()` wrapped the awaited value in a local optional before
  moving it into the cache.
- **Fix**: `completeWithValue()` and `QueuePushAwaiter` take `T&&` so the caller's move lands directly in the slot;
  `runSharedTask()` stores the awaited value directly and moves it into the cache once. Each path removes one move
  (and one potential throwing-move point) without widening the type requirement or changing a public signature. The
  throwing-move sweeps (exception located on each move position) still report the failure as the task's error.
- **Note**: `TaskCompletionSourceBase`'s `set*` and `trySet*` still call the shared `complete*` helpers rather than
  `set*` delegating through `trySet*`, because routing through the by-value `trySetResult(T)` would add a move. §2.13
  and the memory note were corrected to describe the helper seam.

## 3. Checked and cleared

- Copy-constructible `TaskCompletionSource` values still copy to every consumer; the completion publication reaches
  `await_resume()` through the mutex acquisition in `await_ready()` or through the completing thread's resume.
- `resumeWaitersOneByOne`, `resumeSharedWaiters`, the queue hand-off order, the timer wake paths and the composition
  finalizer handshake remain as reviewed; the new constraints do not alter any valid specialization.
- `SharedTask` still accepts a move-constructible-only value after caching the awaited value directly; the move-only
  compile case remains green.
- `BlockingDrive`'s shared `WaitEvent` ownership is unchanged by the local rename.
- No public API or ABI signature/layout changed; naming changes are confined to `detail`.

## 4. Evidence

```
# R1 standalone probe, before fix
second: -1
# after fix (regression case): second consumer throws std::logic_error

# Debug suite (rebuilt)
./build/bin/test_async --gtest_brief=1
212 tests from 33 test suites ran; PASSED 212.

# test_asyncqt (Debug)
./build/bin/test_asyncqt --gtest_brief=1
2 tests from 1 test suite ran; PASSED 2.

# ASan + TSan (build-asan / build-tsan)
211/211 pass in each with --gtest_filter=-AsyncQueueTest.AThrowingMoveFailsThePushInsteadOfTerminating
(the same pre-existing Clang 23 coroutine-parameter cleanup report review 3 recorded).

# Header warning check (Clang 23 and GCC 16)
-Wall -Wextra -Wshadow -Wpedantic: no async/ warnings.
```

## 5. Record updates

- Design: new §2.19, T25-T26, §2.13 wording corrected, current composition names updated, §9.2/§10.2 links.
- Memory: structure/naming follow-up bullet, concept and contract notes.
- Bug record: `async-tcs-move-only-silent-moved-from.md`.
