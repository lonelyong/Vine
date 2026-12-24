# async review 5: a move-only value boundary, constructor exception specs and contract notes

> **Status**: draft, non-authoritative - a working record. The changes below landed in the same
> batch; the normative text is `.ai/design/async-design.md` §2.20.
> **Last verified**: 2026-12-24, tree `416648ec` plus this batch.
> **Scope**: `src/base/async/sdk/vine/async/**` (35 headers), `tests/test_async/AsyncTest.cpp`, against
> `.ai/design/async-design.md`, `.ai/memory/async.md`, `.ai/backlog/async.md` and reviews 1-4.
> **Sources**: `Concepts.hpp`, `AsyncConditionVariable.hpp`, `Scheduler.hpp`, `SharedTask.hpp`,
> `TaskCompletionSource.hpp`, `WithTimeout.hpp`, `RunToCompletion.hpp`, `detail/WaiterQueue.hpp`,
> `AsyncReaderWriterLock.hpp`, `detail/Composition.hpp`, `tests/test_async/AsyncTest.cpp`.

## 1. Why this round

Review 4 tightened the public value boundaries (`TaskCompletionSource<T>`, `AsyncQueue<T>`,
`withCancellation<T>`) while the concept behind them still admitted types that no producing surface
could move. The prior exception-specification audit fixed `AsyncQueue`'s constructor but left the
baseline `noexcept` on `AsyncConditionVariable`'s allocating shared-state constructor. Finally, the
mechanical `[[nodiscard]]` sweep removed the one marker design 2.16/D15 explicitly kept, and several
public notes still omitted preconditions or contradicted design 2.16. The batch changes one concept,
one constructor's exception specification and contract comments; no public layout or ABI changes and
no runtime behavior changes on valid inputs.

## 2. Findings and changes

### R1 (medium, measured): `StorableValue` admitted immovable types

- **Where**: `Concepts.hpp` required only `std::destructible<T>` plus the shape exclusions.
- **Probe before**: an `ImmovableValue` with deleted copy and move satisfied `StorableValue` and
  `TaskAcceptsResult<ImmovableValue>`; defining a coroutine that returns it failed deep in
  `detail/TaskPromise.hpp:53` (`std::optional::emplace` has no matching call).
- **Why**: every producing surface moves its value into and out of the result/element slot (`Task`
  promise and awaiter, `SharedTask` cache, `Generator::yield_value`, `AsyncQueue`, and
  `TaskCompletionSource`), so the template boundary promised a type it could not carry.
- **Fix**: `StorableValue` requires `std::move_constructible<T>` for the non-void form (`void` stays
  explicitly accepted); `ProducedValue` inherits the stronger boundary. `Task.hpp`'s class note and
  the `StorableValue` concept doc name the move requirement.
- **Acceptance**: `ImmovableValue` `static_assert`s reject `StorableValue`, `ProducedValue`,
  `Task<T>`, `TaskCompletionSource<T>`, `AsyncQueue<T>` and `Generator<T>` at the boundary.

### R2 (medium, by reading; compile-time probe): `AsyncConditionVariable`'s allocating constructor was `noexcept`

- **Where**: `AsyncConditionVariable.hpp:211` had `AsyncConditionVariable() noexcept = default;`
  with a member initializer `state_{ std::make_shared<detail::ConditionVariableState>() }`.
- **Probe before**: `static_assert(noexcept(AsyncConditionVariable{}))` compiled true.
- **Why**: `std::make_shared` allocates; under `noexcept` an allocation failure calls
  `std::terminate` instead of reaching the caller. This is the same defect class review 3 fixed for
  `AsyncQueue` (`async-queue-noexcept-failures.md`).
- **Fix**: an explicit constructor initializes the shared state without `noexcept` and documents
  the allocation; the redundant default member initializer is removed.
- **Acceptance**: `static_assert(!std::is_nothrow_default_constructible_v<AsyncConditionVariable>)`
  in `tests/test_async/AsyncTest.cpp`.

### R3 (low, misuse guard): `resumeOn()` lost its `[[nodiscard]]`

- **Where**: `Scheduler.hpp`; `resumeOn()` is the only public awaitable/Task-returning entry in the
  module without the marker after the mechanical sweep removed it in `7218189a`.
- **Why**: design §2.16 and D15 keep the marker on `resumeOn()` because discarding the returned
  awaitable silently skips the scheduler hop (the same fact as `scheduleOn` and `sleepFor`).
- **Fix**: restore `[[nodiscard]]` on `resumeOn()`; every other public awaitable/Task/guard return
  was checked and remains marked where the misuse-guard rule requires it.

### R4 (low, contract notes): missing or stale preconditions and failure modes

- **Where**: `WithTimeout.hpp` (all four `task` parameters omitted the non-empty requirement that
  `TaskEnvironment::setToken()` asserts in debug and dereferences in release), `RunToCompletion.hpp`
  (`pump()` was not documented as non-throwing, although a throw unwinds the blocking drive and
  destroys the in-flight task frame), `TaskCompletionSource.hpp` (`setException(exception_ptr)`
  omitted `@throws std::invalid_argument`), `SharedTask.hpp` (`isCompleted()` claimed `value()` may
  be read for every task, including `void`; `value()` omitted its throws), and `AsyncReaderWriterLock`
  / `detail/WaiterQueue.hpp` (`forEach` declared unconditional `noexcept` while invoking an arbitrary
  callback).
- **Fix**: state the missing contracts in the owning headers; qualify `SharedTask::isCompleted()`'s
  note as design 2.16 already claimed; give `WaiterQueue::forEach` a conditional `noexcept` and mark
  the lock's `granted_` assignment lambda `noexcept`. Also replace the review 4 float wording
  "cooperative cancellation" for `withTimeout`'s default with the actual `CancelPolicy::Destroy`.

### R5 (record drift): design §6.2 pointed at a backlog item that did not exist

- **Where**: `.ai/design/async-design.md` §6.2 said the `TimerService` queue OOM exposure was
  "currently owed to the backlog"; `.ai/backlog/async.md` had only A1-A4.
- **Fix**: add backlog A5 (zero-allocation timer wake queues, with a trigger condition) and link
  §6.2 to it.

## 3. Checked and cleared

- `resumeWaitersOneByOne`, `resumeSharedWaiters`, the composition finalizer handshake and the granted-reader
  hand-off remain as reviewed; the new constraints do not alter any valid specialization.
- `AsyncQueue` push/pop handoff ordering, `Scope` batch outcome preservation and the blocking drive's
  shared `WaitEvent` ownership remain unchanged.
- The `WaiterQueue::forEach` conditional `noexcept` keeps the reader-writer lock's grant loop
  non-throwing at its call site.
- No public API shape, memory layout or ABI changed; removing `noexcept` from
  `AsyncConditionVariable()` widens the caller's contract only.

## 4. Evidence

```
# R1 compile probe, before fix:
static_assert(vn::async::StorableValue<ImmovableValue>);       // passed
static_assert(Accepts<ImmovableValue>);                        // passed
# after fix:
static_assert(!vn::async::StorableValue<ImmovableValue>);      // passed
static_assert(!TaskAcceptsResult<ImmovableValue>);             // passed
# Task<ImmovableValue> coroutine probe before fix:
TaskPromise.hpp:53:21: error: no matching member function for call to 'emplace'

# R2 compile probe, before fix:
static_assert(noexcept(vn::async::AsyncConditionVariable{}));   // passed
# after fix:
static_assert(!noexcept(vn::async::AsyncConditionVariable{}));  // passed

# Debug suite (rebuilt)
./build/bin/test_async --gtest_brief=1
212 tests from 33 test suites ran; PASSED 212.

# test_asyncqt (Debug)
./build/bin/test_asyncqt --gtest_brief=1
2 tests from 1 test suite ran; PASSED 2.

# ASan + TSan (build-asan / build-tsan)
211/211 pass in each with --gtest_filter=-AsyncQueueTest.AThrowingMoveFailsThePushInsteadOfTerminating
(the same pre-existing Clang 23 coroutine-parameter cleanup report review 3 recorded).

# Header warning check (Clang 23)
-Wall -Wextra -Wshadow -Wpedantic -fsyntax-only include-each: no async/ warnings.
```

## 5. Record updates

- Design: new §2.20, T27-T28, §2.13/§2.16 corrections, §6.2 links A5, §9.2/§10.2 links.
- Memory: boundary/contract pass bullet, value-constraint contract note, header count wording.
- Backlog: A5.
- Bug record: `async-condition-variable-noexcept-constructor.md`.
